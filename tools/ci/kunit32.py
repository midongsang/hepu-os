#!/usr/bin/env python3
"""32 位 KUnit 快速门禁：multiboot 直启 kernel.elf，等 [KTEST] RESULT 后判定。

只依赖 Python 标准库和 qemu-system-i386。任何 KUNIT-FAIL / KUNIT-FAIL-SUITE /
RESULT: FAIL / cases_failed>0 / 超时未出结果都返回非 0。
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
import time

GOOD = b"[KTEST] RESULT: ALL PASS"
BAD_RESULT = b"[KTEST] RESULT: FAIL"
BAD_SUITE = b"[KUNIT-FAIL-SUITE]"
BAD_CASE = b"[KUNIT-FAIL]"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("kernel", help="build_v250/kernel.elf")
    ap.add_argument("log", help="serial log output path")
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("--qemu", default=os.environ.get("QEMU32", "qemu-system-i386"))
    args = ap.parse_args()

    if not os.path.exists(args.kernel):
        print("KUNIT32 FAIL: kernel not found: %s" % args.kernel, flush=True)
        return 2
    log_dir = os.path.dirname(os.path.abspath(args.log))
    os.makedirs(log_dir, exist_ok=True)
    if os.path.exists(args.log):
        os.remove(args.log)

    cmd = [args.qemu]
    datadir = os.environ.get("QEMU_DATADIR", "")
    if datadir:
        cmd += ["-L", datadir]
    cmd += [
        "-kernel", args.kernel,
        "-m", "256", "-smp", "1",
        "-display", "none", "-nic", "none", "-monitor", "none",
        "-no-reboot",
        "-append", "hepu.kunit=1",
        "-serial", "file:" + args.log,
    ]
    qout = open(args.log + ".qemu.txt", "wb")
    proc = subprocess.Popen(cmd, stdout=qout, stderr=subprocess.STDOUT)
    data = b""
    try:
        deadline = time.time() + args.timeout
        while time.time() < deadline:
            if os.path.exists(args.log):
                with open(args.log, "rb") as f:
                    data = f.read()
            if GOOD in data or BAD_RESULT in data or BAD_SUITE in data:
                time.sleep(0.2)
                if os.path.exists(args.log):
                    with open(args.log, "rb") as f:
                        data = f.read()
                break
            if proc.poll() is not None:
                break
            time.sleep(0.1)
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        qout.close()

    text = data.decode("utf-8", "replace")
    bad = []
    if BAD_SUITE.decode() in text or BAD_CASE.decode() in text:
        bad.append("KUNIT-FAIL")
    if BAD_RESULT.decode() in text:
        bad.append("RESULT: FAIL")
    m = re.search(r"cases_failed=(\d+)", text)
    if m and int(m.group(1)) != 0:
        bad.append("cases_failed=%s" % m.group(1))
    if not bad and GOOD.decode() not in text:
        bad.append("missing [KTEST] RESULT: ALL PASS")

    summary = [l for l in text.splitlines()
               if any(k in l for k in ("[KTEST] RESULT", "[KUNIT-FAIL", "cases_failed=", "KUNIT] result:"))]
    print("KUNIT32: " + ("FAIL: " + ", ".join(bad) if bad else "PASS"), flush=True)
    for line in summary[-12:]:
        print("  " + line, flush=True)
    if bad:
        tail = "\n".join(text.splitlines()[-20:])
        print("--- serial tail ---\n" + tail, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
