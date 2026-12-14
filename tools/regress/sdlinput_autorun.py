#!/usr/bin/env python3
"""M2-04b / M2-04c 取证：跑 /bin/m1_sdlinput.elf，注入键鼠，等 SDL 事件。

用法: sdlinput_run.py <img> <log> [smp]
环境: 需要 QEMU64 / QEMU_DATADIR / QEMU_MODULE_DIR / LD_LIBRARY_PATH / PATH
      （见 tools/fix_qemu_env.sh）。

为什么不用 HMP 的 mouse_move：`-display none` 下没有"当前鼠标"，HMP 的
`mouse_move` 只回一句 OK 但不产生 PS/2 包。必须走 QMP input-send-event。
"""
import json
import os
import re
import socket
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gate64 import Serial, qemu_cmd, short_sock  # noqa: E402


def dial(path, tries=80):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    for _ in range(tries):
        try:
            s.connect(path)
            return s
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.2)
    raise SystemExit("cannot connect " + path)


def main():
    img, log = sys.argv[1], sys.argv[2]
    smp = sys.argv[3] if len(sys.argv) > 3 else "2"

    sock = short_sock("m204s")
    mon = short_sock("m204m")
    qmp = short_sock("qmp")

    lf = open(log, "w")
    cmd = qemu_cmd(img, smp, "unix:%s,server=on,wait=on" % sock, mon, log)
    cmd += ["-qmp", "unix:%s,server=on,wait=off" % qmp]
    p = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT,
                         env=dict(os.environ, QEMU_AUDIO_DRV="none"))
    time.sleep(0.5)
    ser = Serial(sock)

    mconn = dial(mon)
    qconn = dial(qmp)
    f = qconn.makefile("rwb", buffering=0)
    f.readline()

    def qmp_cmd(obj):
        f.write((json.dumps(obj) + "\n").encode())
        while True:
            line = f.readline()
            if not line:
                return {}
            msg = json.loads(line)
            if "return" in msg or "error" in msg:
                return msg

    qmp_cmd({"execute": "qmp_capabilities"})

    def mon_cmd(c):
        mconn.sendall((c + "\n").encode())
        time.sleep(0.6)

    def rel(dx, dy):
        ev = []
        if dx:
            ev.append({"type": "rel", "data": {"axis": "x", "value": dx}})
        if dy:
            ev.append({"type": "rel", "data": {"axis": "y", "value": dy}})
        return qmp_cmd({"execute": "input-send-event", "arguments": {"events": ev}})

    def btn(down):
        return qmp_cmd({"execute": "input-send-event", "arguments": {"events": [
            {"type": "btn", "data": {"down": down, "button": "left"}}]}})

    def wait_for(pattern, timeout=300, nudge=False):
        end = time.time() + timeout
        nxt = 0
        while time.time() < end:
            if re.search(pattern, ser.text, re.S):
                return True
            if nudge and time.time() > nxt:
                try:
                    ser.send(b"\r")
                except Exception:
                    pass
                nxt = time.time() + 2
            time.sleep(0.3)
        return False

    try:
        # 探针固定挂在启动路径上（根分区 /sdlinput_autorun），不依赖串口
        # 抢窗口进 shell，也不依赖桌面交互。
        if not wait_for(r"\[SDLI\] ready", 600):
            print("[fail] probe not ready")
            return 1
        print("[ok] SDL ready")
        time.sleep(1.5)

        mon_cmd("sendkey a")
        time.sleep(0.8)
        mon_cmd("sendkey b")
        time.sleep(0.8)
        for _ in range(4):
            rel(40, 20)
            time.sleep(0.7)
        btn(True)
        time.sleep(0.2)
        btn(False)
        time.sleep(1.5)

        qmp_cmd({"execute": "screendump", "arguments": {"filename": log + ".ppm"}})
        got = wait_for(r"\[SDLI\] RESULT", 90)
        print("[ok] screen dumped" if got else "[warn] no RESULT")
        lines = [l for l in ser.text.splitlines() if "SDLI" in l]
        for l in lines[-25:]:
            print("  " + l.strip())
        return 0 if got else 1
    finally:
        lf.close()
        p.terminate()
        try:
            p.wait(5)
        except Exception:
            p.kill()
        with open(os.path.splitext(log)[0] + ".serial.txt", "w") as sf:
            sf.write(ser.text)


if __name__ == "__main__":
    sys.exit(main())
