#!/usr/bin/env python3
"""HepuOS P0 性能基线控制器（2027-01-01）。

测量并输出 JSON：
  - 启动：QEMU 启动到桌面主循环（host 墙钟 ms）、[BOOT] 分阶段周期增量；
  - 桌面应用冷启动：F12 Terminal / F11 Files / Ctrl+E Editor（launch -> COMMIT first frame）；
  - 文件 I/O、syscall、fork/wait、exec：串口 shell 执行镜像内 /bin/perf_probe.elf。

用法（需先把 /bin/perf_probe.elf 注入镜像副本；脚本不修改镜像，QEMU 用 snapshot=on）：
  python3 tools/perf_baseline.py --img /tmp/hepu-perf-base.img \
      --out /tmp/perf-out --runs 3
环境：QEMU64、QEMU_DATADIR、LD_LIBRARY_PATH 与 gate64.py 相同。
"""
import argparse
import hashlib
import json
import os
import re
import socket
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

QEMU = os.environ.get("QEMU64", "qemu-system-x86_64")
DATADIR = os.environ.get("QEMU_DATADIR", "")
PROMPT = "hepu@os:~$"

BOOT_RE = re.compile(r"\[BOOT\] (\S+) cycles=0x([0-9A-Fa-f]+)")
LAUNCH_RE = re.compile(r"\[DESK-SHELL\] launch pid=(\d+) target=(\S+)")
COMMIT_RE = re.compile(r"\[DESK-SHELL\] COMMIT first frame app_pid=(\d+)")
CLOSE_RE = re.compile(r"\[DESK-SHELL\] CLOSE app_pid=(\d+)")
PERF_RE = re.compile(r"\[PERFIO\] (.*)")


class TimedSerial:
    def __init__(self, path, t0):
        self.t0 = t0
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 10
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("serial socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        self.lock = threading.Lock()
        self.raw = ""
        self.partial = ""
        self.lines = []  # list[(t_sec, text)]
        self.stop = False
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        while not self.stop:
            try:
                data = self.sock.recv(8192)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            now = time.monotonic() - self.t0
            text = data.decode("utf-8", "replace")
            with self.lock:
                self.raw += text
                buf = self.partial + text
                parts = re.split(r"\r\n|\n|\r", buf)
                self.partial = parts.pop()
                for ln in parts:
                    self.lines.append((now, ln))

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        deadline = time.time() + 10.0
        off = 0
        while off < len(data):
            try:
                off += self.sock.send(data[off:])
            except socket.timeout:
                if time.time() >= deadline:
                    raise
                time.sleep(0.05)

    def snapshot_lines(self):
        with self.lock:
            return list(self.lines)

    def snapshot_raw(self):
        with self.lock:
            return self.raw

    def wait_line(self, pattern, start=0, timeout=30.0, regex=False):
        deadline = time.time() + timeout
        rx = re.compile(pattern) if regex else None
        while time.time() < deadline:
            lines = self.snapshot_lines()
            for i in range(start, len(lines)):
                ts, text = lines[i]
                if rx:
                    m = rx.search(text)
                    if m:
                        return i, ts, text, m
                elif pattern in text:
                    return i, ts, text, None
            time.sleep(0.03)
        return None

    def wait_raw(self, needle, timeout=30.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.snapshot_raw():
                return time.monotonic() - self.t0
            time.sleep(0.03)
        return None

    def drain(self, quiet=0.4, limit=3.0):
        start = time.time()
        last = -1
        last_change = time.time()
        while time.time() - start < limit:
            n = len(self.snapshot_raw())
            if n != last:
                last = n
                last_change = time.time()
            elif time.time() - last_change >= quiet:
                return
            time.sleep(0.05)

    def close(self):
        self.stop = True
        try:
            self.sock.close()
        except OSError:
            pass


class Hmp:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 10
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("monitor socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        try:
            self.sock.recv(4096)
        except socket.timeout:
            pass

    def key(self, name, delay=0.12):
        self.sock.sendall(("sendkey %s\n" % name).encode())
        time.sleep(delay)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def short_sock(tag):
    path = "/tmp/hepu-perf-%s-%d.sock" % (tag, os.getpid())
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    return path


def qemu_cmd(img, smp, serial_arg, monitor, log):
    cmd = [QEMU]
    if DATADIR:
        cmd += ["-L", DATADIR]
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % img,
        "-m", "1024", "-smp", str(smp), "-display", "none", "-vga", "std",
        "-monitor", "unix:%s,server=on,wait=off" % monitor,
        "-serial", serial_arg,
        "-nic", "none",
    ]
    return cmd


def start_qemu(img, smp, outdir, tag):
    mon = short_sock("mon-" + tag)
    ser = short_sock("ser-" + tag)
    qlog = open(os.path.join(outdir, "qemu-%s.log" % tag), "wb")
    cmd = qemu_cmd(img, smp, "unix:%s,server=on,wait=on" % ser, mon, qlog)
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, stdout=qlog, stderr=qlog, env=os.environ.copy())
    return proc, mon, ser, qlog, t0


def stop_qemu(proc, qlog):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    qlog.close()


def parse_boot_cycles(lines):
    phases = []
    prev = 0
    for _, text in lines:
        m = BOOT_RE.search(text)
        if m:
            val = int(m.group(2), 16)
            phases.append({"phase": m.group(1), "cumulative": val,
                           "delta": val - prev, "delta_m": round((val - prev) / 1e6, 2)})
            prev = val
    return phases


def run_desktop(img, smp, outdir):
    proc, mon, serpath, qlog, t0 = start_qemu(img, smp, outdir, "desk")
    serial = None
    hmp = None
    result = {"ok": False}
    try:
        serial = TimedSerial(serpath, t0)
        hmp = Hmp(mon)
        hit = serial.wait_line("[UDESK] main loop alive, input active", timeout=90)
        if not hit:
            result["error"] = "desktop main loop marker not found"
            return result
        boot_line_idx, boot_ts, _, _ = hit
        lines = serial.snapshot_lines()
        result["boot_to_desktop_ms"] = round(boot_ts * 1000.0, 1)
        result["boot_phases"] = parse_boot_cycles(lines)
        time.sleep(0.8)

        apps = [
            ("Terminal", "f12", "/bin/terminal_gui.elf"),
            ("Files", "f11", "/bin/files_gui.elf"),
            ("Editor", "ctrl-e", "/bin/editor_gui.elf"),
        ]
        app_results = []
        for name, key, target in apps:
            # QEMU HMP sendkey 偶发丢键（Editor 的 ctrl-e 在 5 轮里出现过一次）：
            # 首次等 3 秒仍无 launch 就补发一次，计时从真正触发的那次起算。
            lh = None
            attempts = 0
            for attempt in range(2):
                attempts = attempt + 1
                start_idx = len(serial.snapshot_lines())
                t_key = time.monotonic() - t0
                hmp.key(key)
                lh = serial.wait_line(r"\[DESK-SHELL\] launch pid=(\d+) target=%s(?:\s|$)" % re.escape(target),
                                      start=start_idx, timeout=3 if attempt == 0 else 17,
                                      regex=True)
                if lh:
                    break
            if not lh:
                app_results.append({"app": name, "ok": False, "error": "launch marker not seen",
                                    "attempts": attempts})
                continue
            lidx, lts, ltext, lm = lh
            pid = lm.group(1)
            got_target = target
            ch = serial.wait_line(r"\[DESK-SHELL\] COMMIT first frame app_pid=(\d+)",
                                  start=lidx, timeout=30, regex=True)
            if not ch:
                app_results.append({"app": name, "ok": False, "pid": int(pid),
                                    "error": "COMMIT first frame not seen",
                                    "target": got_target, "attempts": attempts})
                continue
            cidx, cts, ctext, cm = ch
            app_results.append({
                "app": name, "ok": True, "launch_pid": int(pid),
                "app_pid": int(cm.group(1)), "target": got_target,
                "hmp_to_launch_ms": round((lts - t_key) * 1000.0, 1),
                "launch_to_first_frame_ms": round((cts - lts) * 1000.0, 1),
                "total_ms": round((cts - t_key) * 1000.0, 1),
                "attempts": attempts,
            })
            # 不关闭窗口：三个应用互不相同，单实例不会干扰后续冷启动；
            # Ctrl+W 在 QEMU HMP 下未观察到桌面修饰键事件，基线不依赖它。
            time.sleep(0.5)
        result["apps"] = app_results
        result["ok"] = all(a.get("ok") for a in app_results) and len(app_results) == len(apps)
        return result
    finally:
        if serial:
            write_timed_serial(outdir, "desk", serial.snapshot_lines(), t0)
            serial.close()
        if hmp:
            hmp.close()
        stop_qemu(proc, qlog)


def parse_perfio(lines):
    raw_lines = []
    for ts, text in lines:
        if "[PERFIO]" in text:
            raw_lines.append((ts, text[text.index("[PERFIO]"):]))
    cases = {}
    for _, text in raw_lines:
        m = PERF_RE.search(text)
        if not m:
            continue
        body = m.group(1).strip()
        if not body or body in ("start", "done") or body.startswith("FAIL"):
            continue
        fields = {}
        # 串口可能把 [RESIDENT] tick 等内核行插进探针行中间；只取完整
        # key=数字 对，避免把 "7000[RESIDENT]" 当成字符串值导致统计崩溃。
        for k, v in re.findall(r"(\w+)=(-?\d+)", body):
            fields[k] = int(v)
        if "case=" in body:
            cm = re.search(r"case=(\S+)", body)
            if cm:
                fields["case"] = cm.group(1)
        case = fields.get("case")
        if case:
            cases.setdefault(case, []).append(fields)
    return raw_lines, cases


def run_io(img, smp, outdir):
    proc, mon, serpath, qlog, t0 = start_qemu(img, smp, outdir, "io")
    serial = None
    result = {"ok": False}
    try:
        serial = TimedSerial(serpath, t0)
        deadline = time.time() + 30
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.snapshot_raw():
                entered = True
                break
        if not entered:
            result["error"] = "serial shell bypass not entered"
            return result
        if serial.wait_raw(PROMPT, timeout=5) is None:
            result["error"] = "kernel shell prompt not found"
            return result
        serial.drain(quiet=0.5)
        serial.send(" exec /bin/perf_probe.elf\r")
        done = serial.wait_line("[PERFIO] done", timeout=90)
        raw_lines, cases = parse_perfio(serial.snapshot_lines())
        if any("FAIL" in t for _, t in raw_lines):
            result["error"] = "perf probe reported FAIL"
            result["perfio_lines"] = [t for _, t in raw_lines]
            return result
        if not done:
            result["error"] = "perf probe timeout"
            result["perfio_lines"] = [t for _, t in raw_lines]
            return result
        result["cases"] = cases
        result["perfio_lines"] = [t for _, t in raw_lines]
        result["ok"] = all(k in cases for k in ("4k", "1m", "files100", "getpid", "openreadclose", "forkwait", "exec_hello"))
        return result
    finally:
        if serial:
            write_timed_serial(outdir, "io", serial.snapshot_lines(), t0)
            serial.close()
        stop_qemu(proc, qlog)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def write_timed_serial(outdir, tag, lines, t0):
    with open(os.path.join(outdir, "serial-%s.ts.log" % tag), "w", encoding="utf-8") as f:
        for ts, text in lines:
            f.write("%8.3f  %s\n" % (ts, text))


def run_once(img, smp, outdir, run_idx):
    os.makedirs(outdir, exist_ok=True)
    # 分目录保存每轮 QEMU 日志与串口
    sub = os.path.join(outdir, "run%d" % (run_idx + 1))
    os.makedirs(sub, exist_ok=True)
    desktop = run_desktop(img, smp, sub)
    # 重新取串口时间线（run_desktop 已关闭 socket，这里只保留 result 中的摘要）
    io_res = run_io(img, smp, sub)
    return {"run": run_idx + 1, "desktop": desktop, "io": io_res}


def median_case(cases, case, field):
    vals = [c[field] for c in cases.get(case, []) if isinstance(c.get(field), int)]
    return statistics.median(vals) if vals else None


def summarize(runs):
    ok_runs = [r for r in runs if r["desktop"].get("ok") and r["io"].get("ok")]
    out = {"runs_ok": len(ok_runs), "runs_total": len(runs)}
    if not ok_runs:
        return out
    out["boot_to_desktop_ms"] = {
        "values": [r["desktop"]["boot_to_desktop_ms"] for r in ok_runs],
        "median": round(statistics.median(r["desktop"]["boot_to_desktop_ms"] for r in ok_runs), 1),
    }
    phase_vals = {}
    for r in ok_runs:
        for p in r["desktop"].get("boot_phases", []):
            phase_vals.setdefault(p["phase"], []).append(p["delta"])
    out["boot_phase_delta_median_m"] = {k: round(statistics.median(v) / 1e6, 2) for k, v in phase_vals.items()}
    app_med = {}
    for name in ("Terminal", "Files", "Editor"):
        vals = []
        for r in ok_runs:
            for a in r["desktop"].get("apps", []):
                if a.get("app") == name and a.get("ok"):
                    vals.append(a["launch_to_first_frame_ms"])
        if vals:
            app_med[name] = {"values": vals, "median": round(statistics.median(vals), 1)}
    out["app_launch_to_first_frame_ms"] = app_med
    io = {}
    for case in ("4k", "1m"):
        for field in (("open_us", "write_us", "fsync_us", "reopen_us", "read_us") if case == "4k"
                      else ("open_us", "write_us", "fsync_us", "reopen_us", "read_us")):
            vals = [median_case(r["io"]["cases"], case, field) for r in ok_runs]
            vals = [v for v in vals if v is not None]
            if vals:
                io.setdefault(case, {})[field] = round(statistics.median(vals), 1)
    for case, fields in (
        ("files100", ("create_write_close_us", "unlink_us")),
        ("getpid", ("total_us",)),
        ("openreadclose", ("total_us",)),
        ("forkwait", ("total_us",)),
        ("exec_hello", ("total_us",)),
    ):
        for field in fields:
            vals = [median_case(r["io"]["cases"], case, field) for r in ok_runs]
            vals = [v for v in vals if v is not None]
            if vals:
                io.setdefault(case, {})[field] = round(statistics.median(vals), 1)
    out["io_median"] = io
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--runs", type=int, default=1)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    runs = []
    for i in range(args.runs):
        print("== perf run %d/%d ==" % (i + 1, args.runs), flush=True)
        r = run_once(args.img, args.smp, args.out, i)
        runs.append(r)
        print(json.dumps(r, ensure_ascii=False, indent=2), flush=True)
        # 每轮结束落盘，避免后轮失败丢前轮
        with open(os.path.join(args.out, "raw_runs.json"), "w", encoding="utf-8") as f:
            json.dump(runs, f, ensure_ascii=False, indent=2)
    summary = summarize(runs)
    meta = {
        "image": os.path.abspath(args.img),
        "image_sha256": sha256_file(args.img),
        "smp": args.smp,
        "qemu": QEMU,
        "runs": args.runs,
        "summary": summary,
    }
    with open(os.path.join(args.out, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(meta, f, ensure_ascii=False, indent=2)
    print("== summary ==")
    print(json.dumps(meta, ensure_ascii=False, indent=2))
    return 0 if summary["runs_ok"] == args.runs else 1


if __name__ == "__main__":
    sys.exit(main())
