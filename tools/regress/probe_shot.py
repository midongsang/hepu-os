#!/usr/bin/env python3
"""probe_shot.py —— 起 QEMU 跑镜像里的 autorun 探针，按时间点抓屏并落串口

用法：
    python3 tools/regress/probe_shot.py <img> <log> [抓屏时间秒,逗号分隔] [总时长秒]

行为：
  - 等到串口出现 "lock ok"（内核进桌面/探针拉起）后开始计时
  - 到每个时间点抓一张 /tmp/probe_<秒>.ppm
  - 结束把串口全文写到 <log>.serial.txt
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
        except Exception:
            time.sleep(0.2)
    raise SystemExit("no conn " + path)


def main():
    img = sys.argv[1]
    log = sys.argv[2]
    shots = [float(x) for x in (sys.argv[3].split(",") if len(sys.argv) > 3 else ["30"])]
    total = float(sys.argv[4]) if len(sys.argv) > 4 else max(shots) + 20
    marker = sys.argv[5] if len(sys.argv) > 5 else "lock ok"

    sock, mon, qmp = short_sock("ps"), short_sock("pm"), short_sock("pq")
    lf = open(log, "w")
    cmd = qemu_cmd(img, "2", "unix:%s,server=on,wait=on" % sock, mon, log)
    # P0-5: 持久化门禁需要写盘时设置 HEPU_SNAPSHOT=off；其余门禁默认保持 snapshot=on。
    if os.environ.get("HEPU_SNAPSHOT", "on") == "off":
        cmd = [c.replace("snapshot=on", "snapshot=off") for c in cmd]
    cmd += ["-qmp", "unix:%s,server=on,wait=off" % qmp]
    p = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT,
                         env=dict(os.environ, QEMU_AUDIO_DRV="none"))
    time.sleep(0.5)
    ser = Serial(sock)
    m = dial(mon)
    q = dial(qmp)
    f = q.makefile("rwb", buffering=0)
    f.readline()
    f.write((json.dumps({"execute": "qmp_capabilities"}) + "\n").encode())
    while f.readline().strip() == b"":
        pass

    t0 = time.time()
    while time.time() - t0 < 120 and marker not in ser.text:
        time.sleep(0.3)
    print("[probe] boot marker at %.1fs" % (time.time() - t0), flush=True)

    base = time.time()
    for s in shots:
        while time.time() - base < s:
            time.sleep(0.5)
        out = "/tmp/probe_%d.ppm" % int(s)
        m.sendall(("screendump %s\n" % out).encode())
        time.sleep(1.0)
        print("[probe] shot %.0fs -> %s" % (s, out), flush=True)

    while time.time() - base < total:
        time.sleep(0.5)

    open(log + ".serial.txt", "w").write(ser.text)
    p.terminate()
    print("[probe] serial -> %s.serial.txt" % log)


if __name__ == "__main__":
    main()