#!/usr/bin/env python3
"""H0 安全基线门禁：主机 RSA 探针 + QEMU ring3 负向探针。

用法：
  python3 tools/probes/h0_security_gate.py --img /tmp/hepu64_h0.img \
      --workdir /tmp/hepu64_h0_run --rsa build_x86_64/h0_rsa_probe \
      --expect baseline

--expect baseline：要求当前 HEAD 的已知缺口全部按预期复现（VULN）；
--expect h1      ：要求 H1 文件权限项 SECURE、H1 正向/属性检查 PASS，
                   同时 MAP_PHYS / NX / RSA 仍保持 H0 基线 VULN；
--expect h2      ：要求 H1 + H2 均成立：MAP_PHYS 返回 EPERM、拒绝进入能力
                   审计环，NX / RSA 仍按基线 VULN；
--expect h3      ：要求 H1 + H2 + H3 均成立：栈/.data 执行与 .text 写入
                   均被页保护 #PF(0x15/0x7) 杀死，RSA 仍按基线 VULN；
--expect h4      ：要求 H1 + H2 + H3 + H4 均成立：在 h3 基础上 RSA 验签
                   定长/最短填充断言与 CSPRNG 随机加密填充全部翻绿；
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


def parse_h1_checks(text):
    return dict(re.findall(
        r"\[H1\] check=([A-Za-z0-9_]+) verdict=([A-Za-z0-9_]+)", text))


def parse_h2_checks(text):
    return dict(re.findall(
        r"\[H2\] check=([A-Za-z0-9_]+) verdict=([A-Za-z0-9_]+)", text))


def check_rsa(path, expect):
    try:
        cp = subprocess.run([path], capture_output=True, text=True, timeout=120)
    except Exception as exc:
        return {"pass": False, "error": str(exc)}, ""
    out = cp.stdout + cp.stderr
    verdicts = parse_rsa_verdicts(out)
    rsa_fixed = expect in ("h4", "secure")
    if not rsa_fixed:
        want = {"rsa_verify_valid": "OK",
                "rsa_verify_tail_bytes": "VULN",
                "rsa_verify_short_ff": "VULN"}
    else:
        want = {"rsa_verify_valid": "OK",
                "rsa_verify_tail_bytes": "SECURE",
                "rsa_verify_short_ff": "SECURE",
                "rsa_encrypt_valid": "OK",
                "rsa_encrypt_randomized": "OK",
                "rsa_encrypt_too_long": "SECURE",
                "rsa_encrypt_csprng_fail": "SECURE"}
    ok = all(verdicts.get(k) == v for k, v in want.items())
    m = re.search(r"\[H0-RSA\] RESULT: VULN count=(\d+)", out)
    count = int(m.group(1)) if m else -1
    want_count = 0 if rsa_fixed else 2
    want_rc = 0 if rsa_fixed else 1
    ok = ok and count == want_count and cp.returncode == want_rc
    return {"pass": ok, "verdicts": verdicts, "rc": cp.returncode,
            "vuln_count": count, "want": want}, out


def run_shell_session(img, workdir, commands):
    """启动一次干净 QEMU，进入 pre-desktop serial shell，按顺序执行多条命令。
    返回每条命令的 body 列表（失败项为 None）和完整串口文本。

    同一 boot 内连续 exec 也是回归点：MAP_PHYS 借用页若被退出/munmap 误还给 PMM，
    第二个 exec 会拿到被污染的低地址页表并复位（OPEN-EXEC-01）。
    """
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
            return [None] * len(commands), serial.text, "serial shell bypass not entered"
        if not serial.wait_for(gate64.PROMPT, 5):
            return [None] * len(commands), serial.text, "kernel shell prompt not found"
        serial.drain(quiet=0.5)
        bodies = []
        for command, timeout in commands:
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
            bodies.append(body)
            if body is None:
                break
        return bodies, serial.text, None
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
    want_v = "VULN" if expect == "baseline" else "SECURE"
    want_map = "VULN" if expect in ("baseline", "h1") else "SECURE"
    commands = [
        ("exec /bin/sec_h0_probe.elf", 60),
        ("exec /bin/sec_h0_stack.elf", 30),
        ("exec /bin/sec_h0_data.elf", 30),
    ]
    if expect in ("h3", "h4", "secure"):
        commands.append(("exec /bin/sec_h3_textwrite.elf", 30))
    bodies, serial_text, boot_err = run_shell_session(
        img, os.path.join(workdir, "session"), commands)
    bodies = bodies + [None] * (len(commands) - len(bodies))

    # 1) 文件权限 + MAP_PHYS ring3 探针
    body = bodies[0]
    if body is None:
        ring = {"pass": False,
                "error": boot_err or "sec_h0_probe timeout/reset",
                "serial_tail": (serial_text or "")[-3000:]}
    else:
        ring_verdicts = parse_h0_verdicts(body)
        file_names = ["file_open_trunc", "file_unlink", "file_mkdir",
                      "file_rename", "file_access_w"]
        want_ring = {n: want_v for n in file_names}
        want_ring["map_phys"] = want_map
        ring_ok = all(ring_verdicts.get(n) == v for n, v in want_ring.items())
        h1_checks = parse_h1_checks(body)
        h2_checks = parse_h2_checks(body)
        if expect == "baseline":
            ring_ok = ring_ok and "VULN count=6 errors=0 total=6" in body
            ring_ok = ring_ok and "file_open_trunc_after exists=0" in body
        elif expect == "h1":
            ring_ok = ring_ok and "VULN count=1 errors=0 total=6" in body
            ring_ok = ring_ok and "file_open_trunc_after exists=1" in body
            ring_ok = ring_ok and "[H1] setup rc=0" in body
            ring_ok = ring_ok and "[H1] RESULT: fails=0 total=5" in body
            want_h1 = {n: "PASS" for n in (
                "own_rw", "rootfile_denied", "create_denied",
                "traverse_denied", "sticky")}
            ring_ok = ring_ok and all(h1_checks.get(k) == v
                                      for k, v in want_h1.items())
        else:
            ring_ok = ring_ok and "VULN count=0 errors=0 total=6" in body
            ring_ok = ring_ok and "file_open_trunc_after exists=1" in body
            ring_ok = ring_ok and "[H1] setup rc=0" in body
            ring_ok = ring_ok and "[H1] RESULT: fails=0 total=5" in body
            want_h1 = {n: "PASS" for n in (
                "own_rw", "rootfile_denied", "create_denied",
                "traverse_denied", "sticky")}
            ring_ok = ring_ok and all(h1_checks.get(k) == v
                                      for k, v in want_h1.items())
            # h2 及后续 secure：MAP_PHYS 必须 EPERM 并进入审计环
            ring_ok = ring_ok and "map_phys child_rc=-7" in body
            want_h2 = {"map_phys_eperm": "PASS", "map_phys_audit": "PASS"}
            ring_ok = ring_ok and all(h2_checks.get(k) == v
                                      for k, v in want_h2.items())
        if "verdict=ERROR" in body:
            ring_ok = False
        ring = {"pass": ring_ok, "verdicts": ring_verdicts,
                "h1_checks": h1_checks, "h2_checks": h2_checks,
                "want": want_ring, "body": body[-4000:]}

    # 2) 栈 / .data 执行探针（会被 NX 杀死，必须按进程是否存活/异常判定）
    nx = {}
    for i, (name, _path) in enumerate((("nx_stack_exec", "/bin/sec_h0_stack.elf"),
                                       ("nx_data_exec", "/bin/sec_h0_data.elf")), 1):
        body = bodies[i]
        if body is None:
            nx[name] = {"pass": False,
                        "error": boot_err or "timeout/reset after previous exec",
                        "serial_tail": (serial_text or "")[-1500:]}
            continue
        v = parse_h0_verdicts(body).get(name)
        killed = any(m in body for m in (
            "exited due to exception",
            "[EXCEPTION] user-mode fault handled",
            "terminated by exception",
        ))
        errs = []
        if expect in ("baseline", "h1", "h2"):
            ok = (v == "VULN" and "rc=42" in body)
        else:
            # H3：必须因页保护 #PF 被杀：栈/.data 取指 error=0x15（P=1/U=1/I-D=1），
            # .text 写保护 error=0x7（P=1/U=1/W=1）。
            errs = [int(x, 16) for x in re.findall(
                r"\[EXCEPTION\] vector=(?:14|0xE) error=0x([0-9A-Fa-f]+)", body)]
            ok = (v is None and killed and 0x15 in errs)
        nx[name] = {"pass": ok, "verdict": v, "exception": killed,
                    "pf_errors": [hex(x) for x in errs],
                    "body": body[-2000:]}

    # 2b) .text 写入探针（H3 W^X 的写侧；writes to RX page -> #PF error=0x7）
    write_text = {}
    if expect in ("h3", "h4", "secure"):
        body = bodies[3] if len(bodies) > 3 else None
        if body is None:
            write_text = {"pass": False,
                          "error": boot_err or "timeout/reset after previous exec",
                          "serial_tail": (serial_text or "")[-1500:]}
        else:
            v = parse_h0_verdicts(body).get("write_text")
            killed = any(m in body for m in (
                "exited due to exception",
                "[EXCEPTION] user-mode fault handled",
                "terminated by exception",
            ))
            errs = [int(x, 16) for x in re.findall(
                r"\[EXCEPTION\] vector=(?:14|0xE) error=0x([0-9A-Fa-f]+)", body)]
            ok = (v is None and killed and 0x7 in errs)
            write_text = {"pass": ok, "verdict": v, "exception": killed,
                          "pf_errors": [hex(x) for x in errs],
                          "body": body[-2000:]}

    # 3) 同 boot 连续 exec 复位回归：后续命令正文里不能出现 Stage2 重启横幅
    seq_reset = any("[Stage2_64] Starting" in (b or "") for b in bodies[1:])
    seq_ok = all(b is not None for b in bodies[1:]) and not seq_reset
    ok = ring.get("pass") and all(v.get("pass") for v in nx.values()) and seq_ok
    if expect in ("h3", "h4", "secure"):
        ok = ok and write_text.get("pass", False)
    result = {"pass": ok, "ring3": ring, "nx": nx,
              "seq_exec_no_reset": seq_ok}
    if expect in ("h3", "h4", "secure"):
        result["write_text"] = write_text
    return result, serial_text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--rsa", required=True)
    ap.add_argument("--expect", choices=("baseline", "h1", "h2", "h3", "h4", "secure"), default="baseline")
    args = ap.parse_args()
    os.makedirs(args.workdir, exist_ok=True)

    rsa, rsa_text = check_rsa(args.rsa, args.expect)
    with open(os.path.join(args.workdir, "h0_rsa.txt"), "w",
              encoding="utf-8") as f:
        f.write(rsa_text)
    log("rsa pass=%s" % rsa.get("pass"))

    qemu, serial_text = run_qemu(os.path.abspath(args.img), args.workdir,
                                 args.expect)
    with open(os.path.join(args.workdir, "serial-session.txt"), "w",
              encoding="utf-8", errors="replace") as f:
        f.write(serial_text or "")
    summary = {"expect": args.expect, "rsa": rsa, "qemu": qemu,
               "result": "PASS" if (rsa.get("pass") and qemu.get("pass")) else "FAIL"}
    with open(os.path.join(args.workdir, "summary.json"), "w",
              encoding="utf-8") as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    log("ring3 pass=%s nx_stack=%s nx_data=%s write_text=%s seq_exec=%s" % (
        qemu.get("ring3", {}).get("pass"),
        qemu.get("nx", {}).get("nx_stack_exec", {}).get("pass"),
        qemu.get("nx", {}).get("nx_data_exec", {}).get("pass"),
        qemu.get("write_text", {}).get("pass"),
        qemu.get("seq_exec_no_reset")))
    if summary["result"] != "PASS":
        log("FAIL: " + json.dumps(summary, ensure_ascii=False)[:2000])
        print("H0-GATE: FAIL")
        return 1
    print("H0-GATE: PASS (%s)" % args.expect)
    return 0


if __name__ == "__main__":
    sys.exit(main())