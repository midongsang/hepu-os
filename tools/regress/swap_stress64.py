#!/usr/bin/env python3
"""SWAP-01 单探针压力：只启动到 pre-desktop shell，反复跑 swap_test。

不替代 gate64，只用于把 swap 低频失败从其余探针里隔离出来。
用法：
  QEMU64=... python3 tools/regress/swap_stress64.py \
      --img /tmp/hepu64.img --runs 30 --workdir /tmp/swap_stress
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate64  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--runs", type=int, default=20)
    ap.add_argument("--workdir", required=True)
    args = ap.parse_args()

    os.makedirs(args.workdir, exist_ok=True)
    sockpath = os.path.join(args.workdir, "serial.sock")
    proc, mon, qlog = gate64.boot_common(
        args.img, args.smp, args.workdir,
        "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        serial = gate64.Serial(sockpath)
        deadline = time.time() + 30
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                break
        else:
            print("SWAP-STRESS: FAIL: serial shell not entered", flush=True)
            return 1
        if not serial.wait_for(gate64.PROMPT, 5):
            print("SWAP-STRESS: FAIL: shell prompt not found", flush=True)
            return 1
        serial.drain(quiet=0.5)

        def kcmd(cmd, timeout=30):
            m = serial.mark()
            serial.send(" " + cmd + "\r")
            end = time.time() + timeout
            while time.time() < end:
                body = serial.since(m)
                echo = body.rfind(cmd)
                if echo >= 0 and body.find(gate64.PROMPT, echo + len(cmd)) >= 0:
                    return body
                time.sleep(0.05)
            return None

        fails = 0
        for i in range(1, args.runs + 1):
            out = kcmd("exec /bin/swap_test.elf", 30)
            if out is None:
                print("SWAP-STRESS: run %d TIMEOUT" % i, flush=True)
                fails += 1
                break
            # 串口是多核共享的，residentd/logd 的输出会插进探针输出中间，
            # 不能匹配带 "[SWAP] " 前缀的整串；只看结果行本身。
            if "RESULT: FAIL" in out:
                print("SWAP-STRESS: run %d FAIL" % i, flush=True)
                print(out[-2500:], flush=True)
                fails += 1
                break
            if "RESULT: PASS" not in out:
                print("SWAP-STRESS: run %d UNKNOWN (no result line)" % i, flush=True)
                print(out[-2500:], flush=True)
                fails += 1
                break
            print("SWAP-STRESS: run %d PASS" % i, flush=True)
        print("SWAP-STRESS: %d/%d passed" % (args.runs - fails, args.runs), flush=True)
        return 0 if fails == 0 else 1
    finally:
        if serial is not None:
            try:
                with open(os.path.join(args.workdir, "serial-full.txt"), "w",
                          encoding="utf-8", errors="replace") as sf:
                    sf.write(serial.text)
            except OSError:
                pass
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            pass
        qlog.close()


if __name__ == "__main__":
    sys.exit(main())
