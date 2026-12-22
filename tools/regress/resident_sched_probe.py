#!/usr/bin/env python3
"""OPEN-06 常驻用户态调度 spike 探针。

在 SMP2 的 pre-desktop serial shell 里执行 `resident`：
  1. 内核在 AP 上创建 residentd 线程并 hepu_exec /bin/resident.elf；
  2. 用户 ELF 每秒打印 tick，证明 AP 上的用户态上下文持续运行；
  3. 再执行 `hepu gui`，证明 BSP 桌面主循环仍能启动并与 AP 用户态共存。

这不是产品门禁，只验证最小可行性；失败时保留完整串口。
"""
import argparse
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gate64 import PROMPT, Serial, boot_common  # noqa: E402


def wait_prompt(serial, mark, timeout=12.0):
    end = time.time() + timeout
    while time.time() < end:
        body = serial.since(mark)
        if PROMPT in body:
            return body
        time.sleep(0.05)
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--expect-refused", action="store_true",
                    help="单核边界：resident 必须拒绝且 shell 仍可用")
    args = ap.parse_args()

    os.makedirs(args.workdir, exist_ok=True)
    sockpath = os.path.join(args.workdir, "serial.sock")
    proc, mon, qlog = boot_common(args.img, args.smp, args.workdir,
                                  "unix:%s,server=on,wait=on" % sockpath)
    serial = None
    try:
        serial = Serial(sockpath)
        deadline = time.time() + 30
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                break
        else:
            raise RuntimeError("serial shell bypass not entered")
        if not serial.wait_for(PROMPT, 5):
            raise RuntimeError("kernel shell prompt not found")
        serial.drain(quiet=0.5)

        m = serial.mark()
        serial.send(" resident\r")
        out = wait_prompt(serial, m, 12)
        if out is None:
            raise RuntimeError("resident command prompt timeout")
        if args.expect_refused:
            if "[RESIDENT] refused: single CPU (no AP)" not in out:
                raise RuntimeError("single-CPU refusal missing")
            with open(os.path.join(args.workdir, "resident-refused.txt"), "w",
                      encoding="utf-8") as f:
                f.write(out)
            m = serial.mark()
            serial.send(" echo shell-alive\r")
            out = wait_prompt(serial, m, 8)
            if out is None or "shell-alive" not in out:
                raise RuntimeError("shell not responsive after refusal")
            print("RESIDENT-SCHED: PASS (single-CPU refusal, shell alive)")
            return 0
        for needle in (
            "[RESIDENT] spawn pid=",
            "[RESIDENT] command accepted pid=",
            "[RESIDENT] launching user ELF on AP",
            "[RESIDENT] start",
        ):
            if needle not in out:
                raise RuntimeError("resident startup missing %r" % needle)
        with open(os.path.join(args.workdir, "resident-start.txt"), "w",
                  encoding="utf-8") as f:
            f.write(out)

        # 至少两个 tick（探针每 2 秒打印一次），确认它没有在 exec 后停住。
        end = time.time() + 7
        while time.time() < end and serial.text.count("[RESIDENT] tick") < 2:
            time.sleep(0.1)
        if serial.text.count("[RESIDENT] tick") < 2:
            raise RuntimeError("resident ticks < 2")

        # gui 在预桌面 shell 里仍是 STUB；resident 不应改变服务表。
        m = serial.mark()
        serial.send(" service status gui\r")
        out = wait_prompt(serial, m, 8)
        if out is None or "gui  active  stub" not in out:
            raise RuntimeError("gui status changed unexpectedly")

        # 从 BSP shell 进入桌面；resident 继续在 AP 打 tick。
        m = serial.mark()
        serial.send(" hepu gui\r")
        end = time.time() + 25
        desk = False
        while time.time() < end:
            body = serial.since(m)
            if "[DESKTOP64] Desktop running with mouse support" in body:
                desk = True
                break
            if "panic" in body.lower() or "exception" in body.lower():
                raise RuntimeError("desktop panic while resident runs")
            time.sleep(0.1)
        if not desk:
            raise RuntimeError("desktop did not start while resident runs")

        # P3-1：串口 tick 降为每 30s 一次低频心跳；桌面启动后最多等 35s
        # 要求出现至少一次新 tick，确认 AP 上 resident 仍在推进。
        desk_mark = serial.mark()
        end = time.time() + 35
        tick_after = ""
        while time.time() < end:
            tick_after = serial.since(desk_mark)
            if "[RESIDENT] tick" in tick_after:
                break
            time.sleep(0.2)
        body = serial.since(m)
        if "[RESIDENT] tick" not in tick_after:
            raise RuntimeError("resident stopped after desktop started (no 30s heartbeat within 35s)")
        if "[SERVICES] gui active healthy" not in serial.text:
            raise RuntimeError("gui service did not upgrade to healthy")

        with open(os.path.join(args.workdir, "resident-desktop.txt"), "w",
                  encoding="utf-8") as f:
            f.write(body)

        print("RESIDENT-SCHED: PASS")
        print("  spawn/exec/user tick + desktop coexistence verified")
        return 0
    except Exception as e:
        print("RESIDENT-SCHED: FAIL: %s" % e)
        if serial is not None:
            print("---- serial tail ----")
            print(serial.text[-6000:])
        return 1
    finally:
        if serial is not None:
            serial.close()
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
        qlog.close()


if __name__ == "__main__":
    sys.exit(main())
