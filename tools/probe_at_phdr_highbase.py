#!/usr/bin/env python3
# ============================================================================
# probe_at_phdr_highbase.py —— 非零链接基址 ET_DYN 的 AT_PHDR 探针
#
# 做两件事：
#   1. 用同一份无 libc 源码编两个 ET_DYN：
#        - normal：普通 static-pie（头段在 vaddr 0，代码在 0x1000）
#        - highbase：-Wl,-Ttext=0x10000000（头段在 0，代码在 0x10000000）
#   2. 把两个探针注入镜像的 ext2 根分区，启动 QEMU，从 pre-desktop
#      串口 shell 执行，读回 AT_PHDR / AT_PHENT / AT_PHNUM / PTYPE。
#
# 预期（当前内核）：
#   normal   -> PROBE RESULT=OK
#   highbase -> PROBE RESULT=BAD
#
# 用法：
#   python3 tools/probe_at_phdr_highbase.py
#   QEMU64=/path/to/qemu-system-x86_64 \
#   IMAGE=dist/v0.69.1/hepu64_single.img \
#   python3 tools/probe_at_phdr_highbase.py --out-dir /tmp/atphdr
# ============================================================================
import argparse
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SRC = os.path.join(ROOT, "tools", "probes", "at_phdr_highbase.c")
DEFAULT_IMAGE = os.path.join(ROOT, "dist", "v0.69.1", "hepu64_single.img")
PROMPT = b"hepu@os:~$"
SHELL_MARK = b"[INIT] serial shell (pre-desktop) entered"


def die(msg):
    print("PROBE: FAIL: " + msg)
    sys.exit(1)


def build(src, out, highbase):
    cmd = [
        "gcc", "-static-pie", "-nostdlib", "-fno-stack-protector",
        "-Wl,-e,_start", "-o", out,
    ]
    if highbase:
        cmd += ["-Wl,-Ttext=0x10000000"]
    cmd.append(src)
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        die("gcc failed:\n" + p.stdout[-3000:])
    return p.stdout


def elf_layout(path):
    p = subprocess.run(["readelf", "-h", "-l", path],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        die("readelf failed: " + p.stdout[-1000:])
    return p.stdout


def mbr_ext2(image):
    with open(image, "rb") as f:
        mbr = f.read(512)
    for i in range(4):
        e = mbr[446 + i * 16:446 + (i + 1) * 16]
        if len(e) == 16 and e[4] == 0x83:
            start = struct.unpack("<I", e[8:12])[0]
            count = struct.unpack("<I", e[12:16])[0]
            if start and count:
                return start, count
    die("image has no ext2 (0x83) partition")


def copy_range(src, dst, offset, length):
    with open(src, "rb") as fi, open(dst, "wb") as fo:
        fi.seek(offset)
        left = length
        while left:
            chunk = fi.read(min(left, 4 * 1024 * 1024))
            if not chunk:
                die("short read while extracting ext2")
            fo.write(chunk)
            left -= len(chunk)


def write_range(src, dst, offset):
    with open(src, "rb") as fi, open(dst, "r+b") as fo:
        fo.seek(offset)
        while True:
            chunk = fi.read(4 * 1024 * 1024)
            if not chunk:
                break
            fo.write(chunk)


def debugfs(rootfs, command, check=True):
    p = subprocess.run(["debugfs", "-w", "-R", command, rootfs],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if check and p.returncode != 0:
        die("debugfs failed (%s):\n%s" % (command, p.stdout[-2000:]))
    return p.stdout


def inject(rootfs, files):
    for src, dst in files:
        debugfs(rootfs, "rm " + dst, check=False)  # 不存在会报错，忽略
        debugfs(rootfs, "write %s %s" % (src, dst))


def connect(path, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(path)
            s.settimeout(0.05)
            return s
        except (FileNotFoundError, ConnectionRefusedError, OSError):
            time.sleep(0.05)
    die("serial socket not ready: " + path)


def read_available(s, buf):
    while True:
        try:
            d = s.recv(8192)
            if not d:
                return buf
            buf += d
        except socket.timeout:
            return buf
        except OSError:
            return buf


def enter_shell(s):
    buf = b""
    end = time.time() + 45
    while time.time() < end:
        try:
            s.sendall(b"\r")
        except OSError:
            pass
        time.sleep(0.08)
        buf = read_available(s, buf)
        if SHELL_MARK in buf and PROMPT in buf:
            time.sleep(0.4)
            buf = read_available(s, buf)
            return buf
    die("pre-desktop serial shell not entered; tail:\n" +
        buf.decode("utf-8", "replace")[-3000:])


def run_cmd(s, cmd, timeout=30):
    s.sendall((" " + cmd + "\r").encode())
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        time.sleep(0.05)
        buf = read_available(s, buf)
        if b"PROBE RESULT=OK" in buf or b"PROBE RESULT=BAD" in buf:
            time.sleep(0.4)
            buf = read_available(s, buf)
            return buf
    return buf


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", default=os.environ.get("IMAGE", DEFAULT_IMAGE))
    ap.add_argument("--qemu", default=os.environ.get("QEMU64", ""))
    ap.add_argument("--out-dir", default="")
    ap.add_argument("--expect-high", choices=["bad", "ok", "any"], default="bad")
    args = ap.parse_args()

    qemu = args.qemu or shutil.which("qemu-system-x86_64")
    if not qemu:
        die("qemu-system-x86_64 not found; set QEMU64=/path/to/qemu-system-x86_64")
    if not os.path.exists(args.image):
        die("image not found: " + args.image)
    if not os.path.exists(SRC):
        die("source not found: " + SRC)

    work = tempfile.mkdtemp(prefix="hepu-atphdr-")
    img = os.path.join(work, "probe.img")
    rootfs = os.path.join(work, "rootfs.ext2")
    high = os.path.join(work, "at_phdr_highbase.elf")
    normal = os.path.join(work, "at_phdr_normal.elf")
    serial = os.path.join(work, "serial.sock")
    monitor = os.path.join(work, "monitor.sock")
    qlog_path = os.path.join(work, "qemu.log")
    qlog = open(qlog_path, "wb")
    proc = None
    try:
        print("PROBE: build")
        build(SRC, normal, False)
        build(SRC, high, True)
        high_layout = elf_layout(high)
        normal_layout = elf_layout(normal)

        print("PROBE: inject into %s" % args.image)
        shutil.copyfile(args.image, img)
        start, count = mbr_ext2(img)
        copy_range(img, rootfs, start * 512, count * 512)
        inject(rootfs, [
            (high, "/bin/at_phdr_highbase.elf"),
            (normal, "/bin/at_phdr_normal.elf"),
        ])
        write_range(rootfs, img, start * 512)

        cmd = [qemu]
        datadir = os.environ.get("QEMU_DATADIR", "")
        if datadir:
            cmd += ["-L", datadir]
        cmd += [
            "-rtc", "base=localtime",
            "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % img,
            "-m", "1024", "-smp", "2",
            "-display", "none", "-vga", "std",
            "-monitor", "unix:%s,server=on,wait=off" % monitor,
            "-serial", "unix:%s,server=on,wait=on" % serial,
            "-nic", "none",
        ]
        print("PROBE: boot qemu")
        proc = subprocess.Popen(cmd, stdout=qlog, stderr=subprocess.STDOUT)

        s = connect(serial)
        try:
            boot = enter_shell(s)
            high_out = run_cmd(s, "exec /bin/at_phdr_highbase.elf")
            normal_out = run_cmd(s, "exec /bin/at_phdr_normal.elf")
        finally:
            s.close()

        high_bad = b"PROBE RESULT=BAD" in high_out
        high_ok = b"PROBE RESULT=OK" in high_out
        normal_ok = b"PROBE RESULT=OK" in normal_out
        print("PROBE: highbase=%s normal=%s" %
              ("BAD" if high_bad else "OK" if high_ok else "NO-RESULT",
               "OK" if normal_ok else "BAD"))

        if args.out_dir:
            os.makedirs(args.out_dir, exist_ok=True)
            with open(os.path.join(args.out_dir, "serial_boot.txt"), "wb") as f:
                f.write(boot)
            with open(os.path.join(args.out_dir, "serial_highbase.txt"), "wb") as f:
                f.write(high_out)
            with open(os.path.join(args.out_dir, "serial_normal.txt"), "wb") as f:
                f.write(normal_out)
            with open(os.path.join(args.out_dir, "readelf_highbase.txt"), "w") as f:
                f.write(high_layout)
            with open(os.path.join(args.out_dir, "readelf_normal.txt"), "w") as f:
                f.write(normal_layout)
            shutil.copyfile(qlog_path, os.path.join(args.out_dir, "qemu.log"))

        expected_high = {"bad": high_bad, "ok": high_ok, "any": high_bad or high_ok}[args.expect_high]
        if not (expected_high and normal_ok):
            print("PROBE: FAIL (expected high=%s, normal=OK)" % args.expect_high)
            print("---- highbase tail ----")
            print(high_out.decode("utf-8", "replace")[-2000:])
            print("---- normal tail ----")
            print(normal_out.decode("utf-8", "replace")[-2000:])
            sys.exit(1)
        print("PROBE: PASS (high=%s, normal=OK)" %
              ("BAD" if high_bad else "OK"))
    finally:
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        qlog.close()
        if not args.out_dir:
            shutil.rmtree(work, ignore_errors=True)
        else:
            print("PROBE: raw logs in " + args.out_dir)


if __name__ == "__main__":
    main()
