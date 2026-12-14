#!/usr/bin/env python3
"""M2-05 输入 e2e：现成程序在事件循环里，注入一个键，看它是否收到并处理。

graywin 的语义很好用：它的 `case SDL_KEYDOWN` 直接落穿到 `case SDL_QUIT`，
也就是「按任意非特殊键 → 退出」。所以判据是：
  shot1（注入前）= 程序画面
  shot2（注入后）= 桌面锁屏（程序退出、桌面接管）

用法: key_quit_run.py <img> <log> [键] [总秒数]
输出: /tmp/kq1.ppm /tmp/kq2.ppm，串口落 <log>.serial.txt
"""
import json
import os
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
    key = sys.argv[3] if len(sys.argv) > 3 else "a"
    secs = float(sys.argv[4]) if len(sys.argv) > 4 else 80.0

    sock = short_sock("m205k")
    mon = short_sock("m205km")
    qmp = short_sock("qmpk")

    lf = open(log, "w")
    cmd = qemu_cmd(img, "2", "unix:%s,server=on,wait=on" % sock, mon, log)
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

    t0 = time.time()
    end = t0 + secs
    ok = False
    while time.time() < end:
        time.sleep(0.2)
        if "[SEL]" in ser.text:
            time.sleep(3.0)
            mconn.sendall(b"screendump /tmp/kq1.ppm\n")
            time.sleep(0.8)
            print("[ok] shot1 at %.1fs, sending key %r" % (time.time() - t0, key))
            mon_cmd("sendkey " + key)
            time.sleep(2.5)
            mconn.sendall(b"screendump /tmp/kq2.ppm\n")
            time.sleep(0.8)
            ok = True
            break

    try:
        p.terminate()
        p.wait(timeout=10)
    except Exception:
        p.kill()

    out = ser.text
    open(log + ".serial.txt", "w").write(out)
    print("\n".join(out.splitlines()[-10:]))
    print("[shot] %s" % ("yes" if ok else "no"))


if __name__ == "__main__":
    main()