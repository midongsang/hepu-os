#!/usr/bin/env python3
"""Headless QEMU boot smoke gate (OPS-1).

Boots a built HepuOS raw image, waits for the desktop-started marker on COM1,
fails fast on kernel PANIC/halt, and writes the full serial log for CI artifact
upload. Only needs Python stdlib and qemu-system-x86_64.
"""
import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time

DEFAULT_MARKER = "[DESKTOP64] Hepu Desktop started via desk_registry"
BAD_MARKERS = ("PANIC-", "System halted (kernel fault")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("log")
    ap.add_argument("--marker", default=DEFAULT_MARKER)
    ap.add_argument("--timeout", type=float, default=180.0)
    ap.add_argument("--settle", type=float, default=3.0)
    ap.add_argument("--qemu", default=os.environ.get("QEMU64", "qemu-system-x86_64"))
    args = ap.parse_args()

    sockdir = tempfile.mkdtemp(prefix="hepu-smoke-")
    sockpath = os.path.join(sockdir, "serial.sock")
    datadir = os.environ.get("QEMU_DATADIR", "")
    cmd = [args.qemu]
    if datadir:
        cmd += ["-L", datadir]
    cmd += [
        "-rtc", "base=localtime",
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % args.image,
        "-m", "1024",
        "-smp", "2",
        "-display", "none",
        "-vga", "std",
        "-serial", "unix:%s,server=on,wait=on" % sockpath,
        "-nic", "none",
    ]
    qemu_out = open(args.log + ".qemu.txt", "wb")
    proc = subprocess.Popen(cmd, stdout=qemu_out, stderr=subprocess.STDOUT)
    text = bytearray()
    marker_seen = False
    bad_seen = ""
    try:
        deadline = time.time() + min(args.timeout, 30.0)
        sock = None
        while time.time() < deadline:
            if proc.poll() is not None:
                break
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(0.2)
                s.connect(sockpath)
                sock = s
                break
            except OSError:
                time.sleep(0.1)
        if sock is None:
            with open(args.log, "wb") as f:
                f.write(bytes(text))
            print("SMOKE FAIL: serial socket not ready", flush=True)
            return 1

        start = time.time()
        sock.settimeout(0.2)
        while time.time() - start < args.timeout:
            if proc.poll() is not None:
                break
            try:
                data = sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                break
            text.extend(data)
            s = text.decode("utf-8", "replace")
            if not bad_seen:
                for bad in BAD_MARKERS:
                    if bad in s:
                        bad_seen = bad
                        break
            if not bad_seen and s.count("[Stage2_64] Starting...") >= 3:
                bad_seen = "boot loop (stage2 restarted >=3 times)"
            if not marker_seen and args.marker in s:
                marker_seen = True
                settle_end = time.time() + args.settle
            if bad_seen:
                break
            if marker_seen and time.time() >= settle_end:
                break
        sock.close()
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        qemu_out.close()
        with open(args.log, "wb") as f:
            f.write(bytes(text))

    tail = bytes(text[-1200:]).decode("utf-8", "replace")
    if bad_seen:
        print("SMOKE FAIL: %s detected on serial" % bad_seen, flush=True)
        print(tail, flush=True)
        return 1
    if not marker_seen:
        print("SMOKE FAIL: boot marker not seen within %.0fs: %s" % (args.timeout, args.marker), flush=True)
        print(tail, flush=True)
        try:
            qerr = open(args.log + ".qemu.txt", "r", errors="replace").read()[-1000:]
        except OSError:
            qerr = ""
        if qerr:
            print("--- qemu ---\n" + qerr, flush=True)
        return 1
    print("SMOKE PASS: marker seen: %s" % args.marker, flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
