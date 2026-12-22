#!/usr/bin/env python3
"""H0 安全基线门禁：主机 RSA 探针 + QEMU ring3 负向探针。

用法：
  python3 tools/probes/h0_security_gate.py --img /tmp/hepu64_h0.img \
      --workdir /tmp/hepu64_h0_run --rsa build_x86_64/h0_rsa_probe \
      --expect baseline

--expect baseline：要求当前 HEAD 的已知缺口全部按预期复现（VULN）；
--expect secure  ：要求 H1-H4 修复后同一批探针全部被拒（SECURE / NX 杀进程）。

每个 ring3 探针单独启动一次 QEMU：当前 64 位内核在一次 exec 进程退出后
立即再 exec 会因地址空间回收/页表分配问题复位（H0 前置观察，另行跟踪），
独立启动可保证 H0 基线本身可重复且不依赖该缺陷是否修复。
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "regress"))
import gate64  # noqa: E402


def log(msg):
    print("[h0-gate] " + msg, flush=True)


def parse_h0_verdicts(text):
    return dict(re.findall(
        r"\[H0\] probe=([A-Za-z0-9_]+)(?: rc=-?\d+)? verdict=([A-Za-z0-9_]+)", text))


def parse_rsa_verdicts(text):
    return dict(re.findall(
        r"\[H0-RSA\] probe=([A-Za-z0-9_]+)(?: rc=-?\d+)? verdict=([A-Za-z0-9_]+)", text))


def check_rsa(path, expect):
    try:
        cp = subprocess.run([path], capture_output=True, text=True, timeout=120)
    except Exception as exc:
        return {"pass": False, "error": str(exc)}, ""
    out = cp.stdout + cp.stderr
    verdicts = parse_rsa_verdicts(out)
    if expect == "baseline":
        want = {"rsa_verify_valid": "OK",
                "rsa_verify_tail_bytes": "VULN",
                "rsa_verify_short_ff": "VULN"}
    else:
        want = {"rsa_verify_valid": "OK",
                "rsa_verify_tail_bytes": "SECURE",
                "rsa_verify_short_ff": "SECURE"}
    ok = all(verdicts.get(k) == v for k, v in want.items())
    m = re.search(r"\[H0-RSA\] RESULT: VULN count=(\d+)", out)
    count = int(m.group(1)) if m else -1
    want_count = 2 if expect == "baseline" else 0
    want_rc = 1 if expect == "baseline" else 0
    ok = ok and count == want_count and cp.returncode == want_rc
    return {"pass": ok, "verdicts": verdicts, "rc": cp.returncode,
            "vuln_count": count, "want": want}, out


def run_one(img, workdir, command, timeout):
    """启动一次干净 QEMU，进入 pre-desktop serial shell，执行单条命令。"""
    os.makedirs(workdir, exist_ok=True)
    sockpath = gate64.short_sock("h0ser")
    proc, mon, qlog = gate64.boot_common(
        img, 1, workdir, "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        serial = gate64.Serial(sockpath)
        deadline = time.time() + 30
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                entered = True
                break
        if not entered:
            return {"pass": False, "error": "serial shell bypass not entered",
                    "serial_tail": serial.text[-3000:]}, serial.text
        if not serial.wait_for(gate64.PROMPT, 5):
            return {"pass": False, "error": "kernel shell prompt not found",
                    "serial_tail": serial.text[-3000:]}, serial.text
        serial.drain(quiet=0.5)
        mark = serial.mark()
        serial.send(" " + command + "\r")
        end = time.time() + timeout
        body = None
        while time.time() < end:
            cand = serial.since(mark)
            echo = cand.rfind(command)
            if echo >= 0 and cand.find(gate64.PROMPT, echo + len(command)) >= 0:
                body = cand
                break
            time.sleep(0.05)
        return {"body": body}, serial.text
    finally:
        if serial is not None:
            serial.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()


def run_qemu(img, workdir, expect):
    os.makedirs(workdir, exist_ok=True)
    serials = {}
    want_v = "VULN" if expect == "baseline" else "SECURE"

    # 1) 文件权限 + MAP_PHYS ring3 探针
    r, s = run_one(img, os.path.join(workdir, "ring3"),
                   "exec /bin/sec_h0_probe.elf", 60)
    serials["ring3"] = s
    body = r.get("body")
    if body is None:
        ring = {"pass": False, "error": r.get("error", "sec_h0_probe timeout"),
                "serial_tail": (s or "")[-3000:]}
    else:
        ring_verdicts = parse_h0_verdicts(body)
        expected_names = ["file_open_trunc", "file_unlink", "file_mkdir",
                          "file_rename", "file_access_w", "map_phys"]
        ring_ok = all(ring_verdicts.get(n) == want_v for n in expected_names)
        if expect == "baseline":
            ring_ok = ring_ok and "VULN count=6 errors=0 total=6" in body
            ring_ok = ring_ok and "file_open_trunc_after exists=0" in body
        else:
            ring_ok = ring_ok and "VULN count=0 errors=0 total=6" in body
            ring_ok = ring_ok and "file_open_trunc_after exists=1" in body
        if "verdict=ERROR" in body:
            ring_ok = False
        ring = {"pass": ring_ok, "verdicts": ring_verdicts,
                "want": {n: want_v for n in expected_names},
                "body": body[-4000:]}

    # 2) 栈 / .data 执行探针（会被 NX 杀死，必须按进程是否存活/异常判定）
    nx = {}
    for name, path in (("nx_stack_exec", "/bin/sec_h0_stack.elf"),
                       ("nx_data_exec", "/bin/sec_h0_data.elf")):
        r, s = run_one(img, os.path.join(workdir, name), "exec " + path, 25)
        serials[name] = s
        body = r.get("body")
        if body is None:
            nx[name] = {"pass": False,
                        "error": r.get("error", "timeout"),
                        "serial_tail": (s or "")[-1500:]}
            continue
        v = parse_h0_verdicts(body).get(name)
        killed = any(m in body for m in (
            "exited due to exception",
            "[EXCEPTION] user-mode fault handled",
            "terminated by exception",
        ))
        if expect == "baseline":
            ok = (v == "VULN" and "rc=42" in body)
        else:
            ok = (v is None and killed)
        nx[name] = {"pass": ok, "verdict": v, "exception": killed,
                    "body": body[-2000:]}

    ok = ring.get("pass") and all(v.get("pass") for v in nx.values())
    return {"pass": ok, "ring3": ring, "nx": nx}, serials


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--rsa", required=True)
    ap.add_argument("--expect", choices=("baseline", "secure"), default="baseline")
    args = ap.parse_args()
    os.makedirs(args.workdir, exist_ok=True)

    rsa, rsa_text = check_rsa(args.rsa, args.expect)
    with open(os.path.join(args.workdir, "h0_rsa.txt"), "w",
              encoding="utf-8") as f:
        f.write(rsa_text)
    log("rsa pass=%s" % rsa.get("pass"))

    qemu, serials = run_qemu(os.path.abspath(args.img), args.workdir,
                             args.expect)
    for name, text in serials.items():
        with open(os.path.join(args.workdir, "serial-%s.txt" % name), "w",
                  encoding="utf-8", errors="replace") as f:
            f.write(text or "")
    summary = {"expect": args.expect, "rsa": rsa, "qemu": qemu,
               "result": "PASS" if (rsa.get("pass") and qemu.get("pass")) else "FAIL"}
    with open(os.path.join(args.workdir, "summary.json"), "w",
              encoding="utf-8") as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    log("ring3 pass=%s nx_stack=%s nx_data=%s" % (
        qemu.get("ring3", {}).get("pass"),
        qemu.get("nx", {}).get("nx_stack_exec", {}).get("pass"),
        qemu.get("nx", {}).get("nx_data_exec", {}).get("pass")))
    if summary["result"] != "PASS":
        log("FAIL: " + json.dumps(summary, ensure_ascii=False)[:2000])
        print("H0-GATE: FAIL")
        return 1
    print("H0-GATE: PASS (%s)" % args.expect)
    return 0


if __name__ == "__main__":
    sys.exit(main())