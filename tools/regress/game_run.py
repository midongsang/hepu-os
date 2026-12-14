#!/usr/bin/env python3
"""M2-05 取证：跑一个现成 SDL 程序，看到事件循环就立刻抓屏。

用法: game_run.py <img> <log> [秒数]
判据: 串口出现 "[SEL]" 或 "SDL" 相关行即认为进了事件循环，立刻 screendump，
      再等 2 秒收尾。抓屏落 <log>.ppm。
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
    secs = float(sys.argv[3]) if len(sys.argv) > 3 else 40.0

    sock = short_sock("m205g")
    mon = short_sock("m205gm")
    qmp = short_sock("qmp")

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

    shot_at = None
    end = time.time() + secs
    while time.time() < end:
        time.sleep(0.3)
        if shot_at is None and ("[SEL]" in ser.text or "SDL" in ser.text):
            try:
                mconn.sendall(b"screendump /tmp/game.ppm\n")
                time.sleep(0.8)
                # 第二张：等程序画几帧之后再抓，避免抓到 SetVideoMode 刚清屏的黑帧
                time.sleep(2.0)
                mconn.sendall(b"screendump /tmp/game2.ppm\n")
                time.sleep(0.8)
                shot_at = time.time()
                print("[ok] screendump at %.1fs (triggered by event loop)"
                      % (shot_at - (end - secs)))
            except Exception as e:
                print("[warn] screendump failed: %s" % e)
        if shot_at and time.time() - shot_at > 3:
            break

    try:
        p.terminate()
        p.wait(timeout=10)
    except Exception:
        p.kill()

    out = ser.text
    open(log + ".serial.txt", "w").write(out)
    print("---- serial tail ----")
    print("\n".join(out.splitlines()[-12:]))
    print("[shot] %s" % ("yes" if shot_at else "no"))


if __name__ == "__main__":
    main()
