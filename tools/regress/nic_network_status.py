#!/usr/bin/env python3
"""启动 P1-5 镜像，在 e1000/rtl8139/none 三种网卡配置下检查 network 服务口径。

用法:
  python3 tools/regress/nic_network_status.py --img build_x86_64/p15/p15-3part.img \
      --nic e1000 --workdir /tmp/hepu_nic_probe

判据:
  e1000/rtl8139: service status network -> active healthy,
         desc=E1000/RTL8139 network backend; list -> healthy=2
  none:  service status network -> active stub, service list -> healthy=1
"""
import argparse, os, socket, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CHAT = os.path.dirname(ROOT)
TC = os.path.join(CHAT, ".toolchain/pkg/root2")
DD = os.path.join(CHAT, ".toolchain/pkg/datadir")
QEMU = os.environ.get("QEMU64", os.path.join(TC, "usr/bin/qemu-system-x86_64"))


def wait_sock(path, timeout=20):
    end = time.time() + timeout
    while time.time() < end:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(path)
            return s
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.1)
    raise RuntimeError("socket not ready: %s" % path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True)
    ap.add_argument("--nic", choices=("e1000", "rtl8139", "none"), default="e1000")
    ap.add_argument("--workdir", required=True)
    args = ap.parse_args()
    os.makedirs(args.workdir, exist_ok=True)
    ser = os.path.join(args.workdir, "serial.sock")
    mon = os.path.join(args.workdir, "monitor.sock")
    for p in (ser, mon):
        try: os.unlink(p)
        except FileNotFoundError: pass
    env = os.environ.copy()
    env["LD_LIBRARY_PATH"] = os.path.join(TC, "usr/lib/x86_64-linux-gnu") + ":" + \
                             os.path.join(TC, "lib/x86_64-linux-gnu")
    env["QEMU_MODULE_DIR"] = os.path.join(TC, "usr/lib/x86_64-linux-gnu/qemu")
    cmd = [QEMU, "-L", DD, "-rtc", "base=localtime",
           "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % os.path.abspath(args.img),
           "-m", "1024", "-smp", "1", "-display", "none", "-vga", "std"]
    if args.nic != "none":
        cmd += ["-netdev", "user,id=n0", "-device", "%s,netdev=n0" % args.nic]
    cmd += ["-monitor", "unix:%s,server=on,wait=off" % mon,
            "-serial", "unix:%s,server=on,wait=on" % ser, "-nic", "none"]
    proc = subprocess.Popen(cmd, stdout=open(os.path.join(args.workdir, "qemu.log"), "wb"),
                            stderr=subprocess.STDOUT, env=env)
    s = None
    buf = bytearray()
    try:
        s = wait_sock(ser)
        s.settimeout(0.15)
        def read(sec):
            end = time.time() + sec
            while time.time() < end:
                try: buf.extend(s.recv(65536))
                except socket.timeout: pass
        end = time.time() + 35
        while time.time() < end:
            s.sendall(b"\r")
            read(0.08)
            if b"[INIT] serial shell (pre-desktop) entered" in buf:
                break
        if b"[INIT] serial shell (pre-desktop) entered" not in buf:
            print("NIC-PROBE: FAIL: shell bypass not entered")
            return 2
        read(0.8)

        def cmd(c):
            s.sendall(b" ")
            time.sleep(0.05)
            for ch in c:
                s.sendall(ch.encode())
                time.sleep(0.02)
            s.sendall(b"\r")
            time.sleep(0.7)
            read(1.5)

        m = len(buf)
        cmd("service status network")
        cmd("service list")
        out = bytes(buf[m:]).decode("utf-8", "replace")
        with open(os.path.join(args.workdir, "service.txt"), "w", encoding="utf-8") as f:
            f.write(out)
        print(out)
        if args.nic != "none":
            ok = ("network  active  healthy" in out and
                  "desc=E1000/RTL8139 network backend" in out and
                  "healthy=2" in out)
        else:
            ok = ("network  active  stub" in out and "healthy=1" in out)
        print("NIC-PROBE %s: %s" % (args.nic, "PASS" if ok else "FAIL"))
        return 0 if ok else 1
    finally:
        if s:
            s.close()
        with open(os.path.join(args.workdir, "serial.txt"), "wb") as f:
            f.write(buf)
        proc.terminate()
        try: proc.wait(timeout=10)
        except subprocess.TimeoutExpired: proc.kill()


if __name__ == "__main__":
    sys.exit(main())
