#!/usr/bin/env python3
"""P2 多核基线探针：运行 G3 门禁并采样 QEMU 每个 vCPU 线程的宿主 CPU 时间。

用法:
  python3 tools/perf_smp_probe.py --img /path/hepu-g2.img --smp 2 \
      --workdir /tmp/hepu_perf_smp2 --out /tmp/hepu_perf_smp2/probe.json

原理:
  - 启动 tools/gate_xash_desktop.py 作为子进程跑完整桌面→Xash→退出流程；
  - 通过 workdir 找到 QEMU 进程，QMP query-cpus-fast 取得每个 vCPU 的宿主 TID；
  - 每 interval 秒读取 /proc/<qemu>/task/<tid>/stat 的 utime+stime，按串口阶段归档；
  - 输出每阶段 vCPU0/vCPU1 占单核百分比、总占用、QEMU 线程数、RSS。

口径: 百分比以「一个宿主逻辑核」为 100%；TCG vCPU 线程可接近 100%，
不代表真机性能，仅用于定位哪个 vCPU 在忙、忙在哪个阶段。
"""
import argparse
import csv
import json
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

CLK = os.sysconf("SC_CLK_TCK")
PHASES = [
    ("boot_to_desktop", "desktop_frame1"),
    ("desktop_to_xorg", "xorg ready"),
    ("xorg_to_xash", "launching xash3d"),
    ("map_load", "Scoring will not start"),
    ("gameplay", "xash exited rc=0"),
    ("quit_restore", "desktop restored"),
]
PHASE_NAMES = ["boot_to_desktop", "desktop_to_xorg", "xorg_to_xash",
               "map_load", "gameplay", "quit_restore", "after_restore"]


def read_stat(qemu_pid, tid):
    try:
        # 必须走 /proc/<qemu>/task/<tid>/stat；直接读 /proc/<tid>/stat 在部分
        # 环境下会返回线程组聚合值，导致两个 vCPU 读数恒等。
        s = Path(f"/proc/{qemu_pid}/task/{tid}/stat").read_text()
    except OSError:
        return None
    rp = s.rfind(")")
    parts = s[rp + 2:].split()
    return int(parts[11]), int(parts[12])  # utime, stime


def read_status(pid):
    out = {"threads": 0, "rss_kb": 0}
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("Threads:"):
                out["threads"] = int(line.split()[1])
            elif line.startswith("VmRSS:"):
                out["rss_kb"] = int(line.split()[1])
    except OSError:
        pass
    return out


def find_qemu(workdir):
    needle = str(workdir).encode()
    for ent in os.listdir("/proc"):
        if not ent.isdigit():
            continue
        try:
            cmd = Path(f"/proc/{ent}/cmdline").read_bytes()
        except OSError:
            continue
        if b"qemu-system" in cmd and needle in cmd:
            return int(ent)
    return None


def qmp_query_cpus(sock_path):
    if not Path(sock_path).exists():
        return None
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(3)
        s.connect(str(sock_path))
        f = s.makefile("rwb", buffering=0)
        f.readline()
        f.write(b'{"execute":"qmp_capabilities"}\n')
        f.readline()
        f.write(b'{"execute":"query-cpus-fast"}\n')
        line = f.readline()
        s.close()
        d = json.loads(line)
        cpus = d.get("return", [])
        return {int(c["cpu-index"]): int(c["thread-id"]) for c in cpus
                if "thread-id" in c and "cpu-index" in c}
    except Exception:
        return None


def phase_of(serial_text):
    idx = 0
    for i, (_, marker) in enumerate(PHASES):
        if marker in serial_text:
            idx = i + 1
    return PHASE_NAMES[idx]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--mem", type=int, default=2048)
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--out", default="")
    ap.add_argument("--interval", type=float, default=2.0)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--gate-py", default="")
    ap.add_argument("--extra-gate-arg", action="append", default=[])
    args = ap.parse_args()

    here = Path(__file__).resolve().parent
    gate_py = Path(args.gate_py) if args.gate_py else here / "gate_xash_desktop.py"
    workdir = Path(args.workdir)
    workdir.mkdir(parents=True, exist_ok=True)
    out = Path(args.out) if args.out else workdir / "perf_probe.json"
    csv_path = out.with_suffix(".csv")
    gate_log = workdir / "gate_stdout.log"

    cmd = [sys.executable, str(gate_py), "--img", os.path.abspath(args.img),
           "--smp", str(args.smp), "--mem", str(args.mem),
           "--workdir", str(workdir)] + args.extra_gate_arg
    t0 = time.monotonic()
    with open(gate_log, "w") as glog:
        proc = subprocess.Popen(cmd, stdout=glog, stderr=subprocess.STDOUT)

        qemu_pid = None
        vcpu_tids = None
        prev = {}  # tid -> (ticks)
        prev_t = None
        prev_phase = None
        rows = []
        phase_stats = {p: {"duration_s": 0.0, "busy_s": {}, "samples": 0}
                       for p in PHASE_NAMES}
        serial_path = workdir / "serial.log"

        while proc.poll() is None and time.monotonic() - t0 < args.timeout:
            now = time.monotonic()
            if qemu_pid is None:
                qemu_pid = find_qemu(workdir)
            if qemu_pid is not None:
                if vcpu_tids is None:
                    vcpu_tids = qmp_query_cpus(workdir / "qmp.sock")
                st = read_status(qemu_pid)
                ticks = {}
                if vcpu_tids:
                    for idx, tid in vcpu_tids.items():
                        v = read_stat(qemu_pid, tid)
                        if v is not None:
                            ticks[idx] = v[0] + v[1]
                phase = phase_of(serial_path.read_text(errors="ignore")
                                 if serial_path.exists() else "")
                row = {"t": round(now - t0, 2), "phase": phase,
                       "qemu_threads": st["threads"], "rss_kb": st["rss_kb"]}
                for idx in sorted(ticks):
                    row[f"vcpu{idx}_ticks"] = ticks[idx]
                rows.append(row)
                if prev_t is not None and ticks and prev and phase == prev_phase:
                    dt = now - prev_t
                    ps = phase_stats[phase]
                    ps["duration_s"] += dt
                    ps["samples"] += 1
                    for idx, val in ticks.items():
                        if idx in prev:
                            d = (val - prev[idx]) / CLK
                            ps["busy_s"].setdefault(str(idx), 0.0)
                            ps["busy_s"][str(idx)] += max(0.0, d)
                if ticks:
                    prev = ticks
                    prev_t = now
                    prev_phase = phase
            time.sleep(max(0.2, args.interval))

        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    gate_rc = proc.returncode

    with open(csv_path, "w", newline="") as f:
        if rows:
            keys = sorted({k for r in rows for k in r})
            w = csv.DictWriter(f, fieldnames=keys)
            w.writeheader()
            w.writerows(rows)

    for p, ps in phase_stats.items():
        ps["vCPU_pct"] = {}
        for idx, busy in ps["busy_s"].items():
            ps["vCPU_pct"][idx] = round(100.0 * busy / ps["duration_s"], 1) if ps["duration_s"] > 0 else 0.0
    total_dur = sum(ps["duration_s"] for ps in phase_stats.values())
    overall_busy = {}
    for ps in phase_stats.values():
        for idx, b in ps["busy_s"].items():
            overall_busy[idx] = overall_busy.get(idx, 0.0) + b
    overall_pct = {i: round(100.0 * b / total_dur, 1) if total_dur else 0
                   for i, b in overall_busy.items()}

    summary = {}
    sp = workdir / "summary.json"
    if sp.exists():
        try:
            summary = json.loads(sp.read_text())
        except Exception:
            pass
    serial_text = ""
    try:
        serial_text = (workdir / "serial.log").read_text(errors="ignore")
    except OSError:
        pass
    guest_smpstat = {}
    m = re.search(r"\[SMPSTAT\]([^\r\n]*)", serial_text)
    if m:
        for k, v in re.findall(r"(\w+)=(0x[0-9A-Fa-f]+|\d+)", m.group(1)):
            try:
                guest_smpstat[k] = int(v, 0)
            except ValueError:
                pass
    uthreads = re.findall(r"\[UTHREAD\] created tid=(0x[0-9A-Fa-f]+|\d+)(?: owner=(0x[0-9A-Fa-f]+|\d+))?", serial_text)
    fork_cpus = {}
    for v in re.findall(r"\[FORKDBG\] cpu=(0x[0-9A-Fa-f]+|\d+)", serial_text):
        try:
            k = str(int(v, 0))
        except ValueError:
            k = v
        fork_cpus[k] = fork_cpus.get(k, 0) + 1
    thread_summary = {
        "uthread_created": len(uthreads),
        "uthread_tids": [t for t, _ in uthreads],
        "forkdbg_cpu_counts": fork_cpus,
    }

    # P3-0：解析 Xash 帧探针（tools/frame_probe.c）写入串口的 [FRAMESTAT] 行。
    # period_ms 是相邻两次 SDL_GL_SwapWindow 入口间隔，swap_ms 是本次 swap 耗时。
    def _ms_stats(vals):
        if not vals:
            return {"count": 0}
        s = sorted(vals)
        n = len(s)
        hi = lambda p: s[min(n - 1, max(0, (p * n + 99) // 100 - 1))]
        return {
            "count": n,
            "min_ms": s[0],
            "p50_ms": hi(50),
            "p95_ms": hi(95),
            "max_ms": s[-1],
            "mean_ms": round(sum(s) / n, 1),
        }

    frame_re = re.compile(r"\[FRAMESTAT\]\s+n=(\d+)\s+t_ms=(\d+)\s+period_ms=(\d+)\s+swap_ms=(\d+)")
    frame_rows = []
    score_pos = serial_text.find("Scoring will not start")
    exit_pos = serial_text.find("xash exited rc=0")
    for fm in frame_re.finditer(serial_text):
        n_, t_, p_, s_ = (int(x) for x in fm.groups())
        pos = fm.start()
        if score_pos != -1 and pos > score_pos:
            phase = "gameplay" if (exit_pos == -1 or pos < exit_pos) else "other"
        else:
            phase = "map_load"
        frame_rows.append({"n": n_, "t_ms": t_, "period_ms": p_,
                           "swap_ms": s_, "phase": phase})
    framestat = {"frames": len(frame_rows)}
    if frame_rows:
        per_all = [r["period_ms"] for r in frame_rows[1:]]
        sw_all = [r["swap_ms"] for r in frame_rows]
        span_ms = frame_rows[-1]["t_ms"] - frame_rows[0]["t_ms"]
        framestat.update({
            "span_ms": span_ms,
            "fps_mean": round(1000.0 * (len(frame_rows) - 1) / span_ms, 3) if span_ms > 0 else None,
            "period_ms": _ms_stats(per_all),
            "swap_ms": _ms_stats(sw_all),
        })
        by_phase = {}
        for ph in ("map_load", "gameplay"):
            rs = [r for r in frame_rows if r["phase"] == ph]
            if not rs:
                continue
            sp_m = rs[-1]["t_ms"] - rs[0]["t_ms"]
            by_phase[ph] = {
                "frames": len(rs),
                "span_ms": sp_m,
                "fps_mean": round(1000.0 * (len(rs) - 1) / sp_m, 3) if sp_m > 0 else None,
                # 阶段首帧的 period 跨阶段（含等待/切阶段），不计入阶段帧间隔。
                "period_ms": _ms_stats([r["period_ms"] for r in rs[1:]]),
                "swap_ms": _ms_stats([r["swap_ms"] for r in rs]),
            }
        framestat["by_phase"] = by_phase

    result = {
        "gate_result": summary.get("result", "UNKNOWN"),
        "gate_rc": gate_rc,
        "gate_duration_seconds": summary.get("duration_seconds"),
        "smp": args.smp,
        "mem": args.mem,
        "host_nproc": os.cpu_count(),
        "sampled_seconds": round(total_dur, 1),
        "overall_vCPU_pct_of_one_core": overall_pct,
        "phases": phase_stats,
        "guest_smpstat": guest_smpstat,
        "thread_summary": thread_summary,
        "framestat": framestat,
        "gate_metrics": summary.get("metrics", {}),
        "gate_checks": summary.get("checks", []),
        "csv": str(csv_path),
        "gate_log": str(gate_log),
    }
    out.write_text(json.dumps(result, ensure_ascii=False, indent=2))
    print(f"[PERF_SMP] workdir={workdir} gate={result['gate_result']} "
          f"duration={result['gate_duration_seconds']}s sampled={result['sampled_seconds']}s")
    for p in PHASE_NAMES:
        ps = phase_stats[p]
        if ps["samples"]:
            pct = ", ".join(f"cpu{i}={v}%" for i, v in sorted(ps["vCPU_pct"].items()))
            print(f"  {p:18s} {ps['duration_s']:6.1f}s  {pct}")
    print(f"  overall            {total_dur:6.1f}s  " +
          ", ".join(f"cpu{i}={v}%" for i, v in sorted(overall_pct.items())))
    if guest_smpstat:
        print("[PERF_SMP] guest " + " ".join(f"{k}={v}" for k, v in guest_smpstat.items()))
    print(f"[PERF_SMP] uthread_created={thread_summary['uthread_created']} "
          f"forkdbg_cpu={fork_cpus}")
    if framestat.get("frames"):
        fp = framestat["period_ms"]
        fs = framestat["swap_ms"]
        print(f"[PERF_SMP] frames={framestat['frames']} span={framestat['span_ms']/1000.0:.1f}s "
              f"fps_mean={framestat['fps_mean']} period_p50={fp.get('p50_ms')}ms "
              f"period_p95={fp.get('p95_ms')}ms swap_p50={fs.get('p50_ms')}ms "
              f"swap_p95={fs.get('p95_ms')}ms")
        for ph, v in framestat.get("by_phase", {}).items():
            print(f"  frames[{ph}] n={v['frames']} span={v['span_ms']/1000.0:.1f}s "
                  f"period_p50={v['period_ms'].get('p50_ms')}ms "
                  f"period_p95={v['period_ms'].get('p95_ms')}ms "
                  f"swap_p50={v['swap_ms'].get('p50_ms')}ms "
                  f"swap_p95={v['swap_ms'].get('p95_ms')}ms")
    else:
        print("[PERF_SMP] frames=0 (no [FRAMESTAT] lines; frame probe not loaded?)")
    return 0 if gate_rc == 0 else 1


if __name__ == "__main__":
    sys.exit(main())