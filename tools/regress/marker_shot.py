#!/usr/bin/env python3
"""M2-05 取证（按标记抓屏）：等串口出现指定标记，再抓屏。

和 game_run.py 的区别：判据不是「进了事件循环」（`[SEL]` 出现时屏幕上
可能还是刚清屏的黑帧），而是程序自己打的「我已经画完了」标记。

用法: marker_shot.py <img> <log> <marker> [总秒数] [抓屏前延迟秒]
输出: /tmp/shot1.ppm（见到标记后立刻）、/tmp/shot2.ppm（再加 1.5 秒）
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
    img, log, marker = sys.argv[1], sys.argv[2], sys.argv[3]
    secs = float(sys.argv[4]) if len(sys.argv) > 4 else 40.0
    delay = float(sys.argv[5]) if len(sys.argv) > 5 else 0.6

    sock = short_sock("m205m")
    mon = short_sock("m205mm")
    qmp = short_sock("qmpx")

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

    t0 = time.time()
    end = t0 + secs
    done = False
    while time.time() < end:
        time.sleep(0.2)
        if marker in ser.text:
            time.sleep(delay)
            mconn.sendall(b"screendump /tmp/shot1.ppm\n")
            time.sleep(0.8)
            time.sleep(1.5)
            mconn.sendall(b"screendump /tmp/shot2.ppm\n")
            time.sleep(0.8)
            done = True
            print("[ok] marker %r at %.1fs" % (marker, time.time() - t0))
            break

    try:
        p.terminate()
        p.wait(timeout=10)
    except Exception:
        p.kill()

    out = ser.text
    open(log + ".serial.txt", "w").write(out)
    print("\n".join(out.splitlines()[-14:]))
    print("[shot] %s" % ("yes" if done else "no"))


if __name__ == "__main__":
    main()