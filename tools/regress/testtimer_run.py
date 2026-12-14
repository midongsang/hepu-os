#!/usr/bin/env python3
"""M2-05 取证：跑 SDL 自带 testtimer，验证 timers + stdio 链路。

用法: testtimer_run.py <img> <log> [seconds]
期望串口出现 "Waiting 10 seconds" 与 "Timer 1000 : param = 0"。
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
    secs = float(sys.argv[3]) if len(sys.argv) > 3 else 45.0

    sock = short_sock("m205s")
    mon = short_sock("m205m")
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

    end = time.time() + secs
    while time.time() < end:
        time.sleep(0.5)
    buf = ser.text
    try:
        mconn.sendall(b"screendump /tmp/testtimer.ppm\n")
        time.sleep(1.0)
    except Exception:
        pass
    try:
        p.terminate()
        p.wait(timeout=10)
    except Exception:
        p.kill()

    out = buf
    print("---- serial tail ----")
    print("\n".join(out.splitlines()[-25:]))
    import re as _re
    ok_timer = bool(_re.search(r"(?m)^Timer \d+ : param", out))
    ok_wait = "Waiting 10 seconds" in out
    print("\n[check] Waiting-line=%s Timer-callback=%s" % (ok_wait, ok_timer))
    print("[RESULT] %s" % ("PASS" if (ok_wait and ok_timer) else "FAIL"))
    open(log + ".serial.txt", "w").write(out)


if __name__ == "__main__":
    main()
