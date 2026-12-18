#!/usr/bin/env python3
"""P0-4 网络配置/诊断一致性与 socket errno 门禁（QEMU user-net + e1000）。

流程：启动宿主 HTTP 服务 -> QEMU 串口 shell -> https 触发 DHCP ->
ifconfig / ifconfig eth0 / ifconfig -a / ifconfig wlan9 / route / route -n /
netstat 校验 10.0.2.15/24、网关 10.0.2.2、MAC 与 DHCP 租约一致（且不能出现
旧字节序 bug 的 15.2.0.10）-> 运行 /bin/errno_test64.elf 要求 RESULT: PASS。

用法：python3 tools/regress/netdiag_qemu.py <img> <workdir>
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

HOST_PORT = 18086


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
        print("usage: netdiag_qemu.py <img> <workdir>")
        return 2
    img, workdir = sys.argv[1], sys.argv[2]
    os.makedirs(workdir, exist_ok=True)
    stop = threading.Event()
    th = threading.Thread(target=serve, args=(stop,), daemon=True)
    th.start()

    sockpath = short_sock("ndser")
    monpath = short_sock("ndmon")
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
            print("NETDIAG-GATE: FAIL shell not entered")
            print(serial.text[-3000:])
            return 1
        serial.drain(quiet=0.5)

        def kcmd(command, timeout=25):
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

        def show(label, out, limit=1600):
            print("---- %s ----" % label)
            print(out if out is not None else "<timeout>")
            if out is not None and len(out) > limit:
                pass

        checks = []

        def expect(label, text, needles=(), forbid=()):
            ok = text is not None
            if ok:
                for n in needles:
                    if n not in text:
                        ok = False
                        break
            if ok:
                for f in forbid:
                    if f in text:
                        ok = False
                        break
            checks.append((label, ok))
            print("[NETDIAG] %s %s" % ("ok  " if ok else "FAIL", label))
            return ok

        out = kcmd("ifconfig", 10)
        show("ifconfig (boot state)", out)
        expect("boot DHCP/ifconfig no byte-order bug", out,
               forbid=("15.2.0.10",))

        out = kcmd("https http://10.0.2.2:%d/" % HOST_PORT, 35)
        show("https trigger", (out or "")[-700:])
        expect("DHCP+HTTP trigger", out, needles=("HTTP 200",))

        out = kcmd("ifconfig", 10)
        show("ifconfig", out)
        expect("ifconfig matches DHCP lease",
               out,
               needles=("eth0: flags=4163", "inet 10.0.2.15", "netmask 255.255.255.0",
                        "broadcast 10.0.2.255", "gateway 10.0.2.2", "ether 52:54:00:",
                        "RX packets", "TX packets"),
               forbid=("15.2.0.10",))

        out = kcmd("ifconfig eth0", 10)
        show("ifconfig eth0", out)
        expect("ifconfig eth0 query", out, needles=("inet 10.0.2.15", "netmask 255.255.255.0"))

        out = kcmd("ifconfig -a", 10)
        show("ifconfig -a", out)
        expect("ifconfig -a query", out, needles=("eth0:", "gateway 10.0.2.2"))

        out = kcmd("ifconfig wlan9", 10)
        show("ifconfig wlan9", out)
        expect("ifconfig unknown dev error", out, needles=("Device not found",))

        out = kcmd("route", 10)
        show("route", out)
        expect("route table",
               out,
               needles=("Kernel IP routing table", "0.0.0.0", "10.0.2.2", "10.0.2.0",
                        "255.255.255.0", "UG", "eth0"),
               forbid=("15.2.0.10",))

        out = kcmd("route -n", 10)
        show("route -n", out)
        expect("route -n", out, needles=("10.0.2.2", "10.0.2.0", "255.255.255.0"))

        out = kcmd("netstat", 10)
        show("netstat", out)
        expect("netstat matches DHCP lease",
               out,
               needles=("IP:      10.0.2.15", "Netmask: 255.255.255.0", "Gateway: 10.0.2.2"),
               forbid=("15.2.0.10",))

        out = kcmd("exec /bin/errno_test64.elf", 40)
        show("errno probe", out)
        expect("errno probe PASS", out, needles=("[ERRNO] RESULT: PASS",),
               forbid=("[ERRNO] FAIL",))

        ok = all(x[1] for x in checks)
        print("NETDIAG-GATE: %s" % ("PASS" if ok else "FAIL"))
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
