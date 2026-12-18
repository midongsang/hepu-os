#!/usr/bin/env python3
"""P0-2 非阻塞 connect 真机路径门禁（QEMU user-net + e1000）。

启动宿主机 127.0.0.1:18082 的临时 TCP 服务（QEMU slirp 下 guest 访问
10.0.2.2:18082 即宿主机回环），QEMU 以 `-nic user,model=e1000` 启动 64 位
镜像，先在 shell 用 https 命令触发 DHCP（同时完成一次 HTTP GET，证明链路
已通），再执行 /bin/nbconn_test64.elf，要求输出 `[NBCONN] RESULT: PASS`。

用法：python3 tools/regress/nbconn_qemu.py <img> <workdir>
"""
import os
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from gate64 import Serial, short_sock, PROMPT, QEMU, DATADIR  # noqa: E402

HOST_PORT = 18082


def serve(stop):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", HOST_PORT))
    srv.listen(8)
    srv.settimeout(0.2)
    while not stop.is_set():
        try:
            c, _ = srv.accept()
        except socket.timeout:
            continue
        except OSError:
            break
        try:
            c.settimeout(1.0)
            try:
                c.recv(4096)
            except OSError:
                pass
            c.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK")
        except OSError:
            pass
        finally:
            c.close()
    srv.close()


def main():
    if len(sys.argv) < 3:
        print("usage: nbconn_qemu.py <img> <workdir>")
        return 2
    img, workdir = sys.argv[1], sys.argv[2]
    os.makedirs(workdir, exist_ok=True)
    stop = threading.Event()
    th = threading.Thread(target=serve, args=(stop,), daemon=True)
    th.start()

    sockpath = short_sock("nbser")
    monpath = short_sock("nbmon")
    qlog = open(os.path.join(workdir, "qemu.log"), "wb")
    cmd = [QEMU]
    if DATADIR:
        cmd += ["-L", DATADIR]
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % img,
        "-m", "1024",
        "-smp", "1",
        "-display", "none",
        "-vga", "std",
        "-monitor", "unix:%s,server=on,wait=off" % monpath,
        "-serial", "unix:%s,server=on,wait=on" % sockpath,
        "-nic", "user,model=e1000",
    ]
    proc = subprocess.Popen(cmd, stdout=qlog, stderr=qlog, env=os.environ.copy())
    serial = None
    try:
        serial = Serial(sockpath)
        deadline = time.time() + 30
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                entered = True
                break
        if not entered or not serial.wait_for(PROMPT, 5):
            print("NBCONN-GATE: FAIL shell not entered")
            print(serial.text[-3000:])
            return 1
        serial.drain(quiet=0.5)

        def kcmd(command, timeout=20):
            m = serial.mark()
            serial.send(" " + command + "\r")
            end = time.time() + timeout
            while time.time() < end:
                body = serial.since(m)
                echo = body.rfind(command)
                if echo >= 0 and body.find(PROMPT, echo + len(command)) >= 0:
                    return body
                time.sleep(0.05)
            return None

        out = kcmd("https http://10.0.2.2:%d/" % HOST_PORT, 30)
        print("---- https trigger ----")
        print((out or "<timeout>")[-800:])
        out = kcmd("exec /bin/nbconn_test64.elf", 35)
        print("---- nbconn ----")
        print(out if out is not None else "<timeout>")
        ok = out is not None and "[NBCONN] RESULT: PASS" in out
        print("NBCONN-GATE: %s" % ("PASS" if ok else "FAIL"))
        return 0 if ok else 1
    finally:
        stop.set()
        try:
            if serial is not None:
                with open(os.path.join(workdir, "serial-full.txt"), "w",
                          encoding="utf-8", errors="replace") as sf:
                    sf.write(serial.text)
                serial.close()
        except OSError:
            pass
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()


if __name__ == "__main__":
    sys.exit(main())