#!/usr/bin/env python3
"""P1-5 冒烟：锁屏时区换算 + 无密码首启单击直达桌面 + 有账户文案/登录分流。

用法:
  python3 tools/ci/p1_5_timezone_smoke.py /path/to/hepu64_single.img
环境变量:
  QEMU64       qemu-system-x86_64 路径（默认 PATH 中查找）
  QEMU_DATADIR 传给 qemu -L 的 BIOS 数据目录（可省略）

断言（串口 + QMP 点击）：
  1. /system.conf utc_offset_min=480 生效，ring3 锁屏日志的 local == utc + 480
     （日期/星期/时分秒同快照换算）；
  2. 无账户（无密码）时锁屏 hint=enter-desktop，单击锁屏直接解锁到桌面；
  3. 已配置账户时锁屏 hint=signin，单击只进入登录页，不会直接解锁。
"""
import argparse
import datetime as dt
import hashlib
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

FIXED_UTC = "2026-12-21T03:45:00"   # 03:45 UTC -> 11:45 UTC+8, Monday
ABS_MAX = 0x7FFF
P1_SYSTEM_CONF = "oobe_done=1\nlang=en\nutc_offset_min=480\nlock=1\n"


def inject_config(image: str, work: str) -> None:
    """把 /system.conf（无 /account.conf）写入镜像第一个 MBR 分区。"""
    with open(image, "rb") as f:
        mbr = f.read(512)
    assert mbr[510:512] == b"\x55\xaa", "MBR signature missing"
    lba, sectors = struct.unpack_from("<II", mbr, 446 + 8)
    assert lba > 0 and sectors > 0, "bad first partition entry"
    part = os.path.join(work, "root.ext2")
    with open(image, "rb") as f:
        f.seek(lba * 512)
        data = f.read(sectors * 512)
    with open(part, "wb") as f:
        f.write(data)

    def debugfs(*args: str) -> None:
        subprocess.run(["debugfs", "-w", *args], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, check=False)

    sysconf = os.path.join(work, "system.conf")
    with open(sysconf, "w", encoding="ascii") as f:
        f.write(P1_SYSTEM_CONF)
    debugfs("-R", "rm /system.conf", part)
    debugfs("-R", "rm /account.conf", part)
    rc = subprocess.run(["debugfs", "-w", "-R",
                         "write %s /system.conf" % sysconf, part],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if rc.returncode != 0:
        raise RuntimeError("debugfs write /system.conf failed: %r" % rc.stdout)

    # OOBE（S3b-2+）默认在无账户首启时抢占锁屏。本用例只测「无密码锁屏 +
    # 单击直达桌面」，因此用官方开关 skip_oobe=1 显式跳过首启向导。
    hsqml = os.path.join(work, "config.hsqml")
    dump = subprocess.run(["debugfs", "-R",
                           "dump /etc/hepushell/config.hsqml %s" % hsqml, part],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if dump.returncode != 0 or not os.path.exists(hsqml):
        raise RuntimeError("debugfs dump config.hsqml failed: %r" % dump.stdout)
    with open(hsqml, "r", encoding="utf-8") as f:
        cfg = f.read()
    if "skip_oobe" not in cfg:
        raise RuntimeError("config.hsqml has no skip_oobe key")
    import re as _re
    cfg = _re.sub(r"skip_oobe\s*:\s*[0-9]+", "skip_oobe: 1", cfg, count=1)
    if "skip_oobe: 1" not in cfg:
        raise RuntimeError("failed to set skip_oobe: 1")
    with open(hsqml, "w", encoding="utf-8") as f:
        f.write(cfg)
    debugfs("-R", "rm /etc/hepushell/config.hsqml", part)
    rc = subprocess.run(["debugfs", "-w", "-R",
                         "write %s /etc/hepushell/config.hsqml" % hsqml, part],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if rc.returncode != 0:
        raise RuntimeError("debugfs write config.hsqml failed: %r" % rc.stdout)

    with open(part, "rb") as f:
        data = f.read()
    with open(image, "r+b") as f:
        f.seek(lba * 512)
        f.write(data)
    os.unlink(part)


def set_account(image: str, work: str) -> None:
    with open(image, "rb") as f:
        mbr = f.read(512)
    lba, sectors = struct.unpack_from("<II", mbr, 446 + 8)
    part = os.path.join(work, "root.ext2")
    with open(image, "rb") as f:
        f.seek(lba * 512)
        data = f.read(sectors * 512)
    with open(part, "wb") as f:
        f.write(data)
    pw = "hepu123"
    h = hashlib.sha256(pw.encode()).hexdigest()
    acc = os.path.join(work, "account.conf")
    with open(acc, "w", encoding="ascii") as f:
        f.write("user=dev\nrole=2\nhash=%s\nadminhash=%s\n" % (h, h))
    subprocess.run(["debugfs", "-w", "-R", "rm /account.conf", part],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    rc = subprocess.run(["debugfs", "-w", "-R",
                         "write %s /account.conf" % acc, part],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if rc.returncode != 0:
        raise RuntimeError("debugfs write /account.conf failed: %r" % rc.stdout)
    with open(part, "rb") as f:
        data = f.read()
    with open(image, "r+b") as f:
        f.seek(lba * 512)
        f.write(data)
    os.unlink(part)


class Qmp:
    def __init__(self, path: str):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.s.settimeout(3)
        self._read()
        self._cmd({"execute": "qmp_capabilities"})
        self.s.settimeout(None)

    def _read(self):
        buf = b""
        while True:
            try:
                chunk = self.s.recv(4096)
            except socket.timeout:
                return None
            if not chunk:
                return None
            buf += chunk
            for line in buf.split(b"\r\n"):
                if not line.strip():
                    continue
                try:
                    return json.loads(line)
                except json.JSONDecodeError:
                    continue

    def _cmd(self, obj):
        self.s.sendall((json.dumps(obj) + "\r\n").encode())
        for _ in range(8):
            r = self._read()
            if r is not None and ("return" in r or "error" in r):
                return r
        return None

    def click(self, x: int, y: int, sw: int = 1024, sh: int = 768) -> None:
        def axis(name, px, span):
            v = int(round(px * ABS_MAX / (span - 1))) if span > 1 else 0
            return {"type": "abs", "data": {"axis": name, "value": max(0, min(ABS_MAX, v))}}
        self._cmd({"execute": "input-send-event", "arguments": {"events": [
            axis("x", x, sw), axis("y", y, sh)]}})
        time.sleep(0.5)
        for down in (True, False):
            self._cmd({"execute": "input-send-event", "arguments": {"events": [
                {"type": "btn", "data": {"down": down, "button": "left"}}]}})
            time.sleep(0.2)

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


def wait_for(fn, timeout: float, what: str):
    end = time.time() + timeout
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(0.2)
    raise AssertionError("timeout waiting for " + what)


def read_text(path: str) -> str:
    try:
        with open(path, "rb") as f:
            return f.read().decode("utf-8", "replace")
    except FileNotFoundError:
        return ""


def parse_clock(text: str):
    m = re.search(r"\[TZ\] lock clock utc=([0-9-]+ [0-9:]+) local=([0-9-]+ [0-9:]+) "
                  r"wd=(\d+) offset=(-?\d+) hint=(\S+)", text)
    if not m:
        return None
    utc = dt.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S")
    local = dt.datetime.strptime(m.group(2), "%Y-%m-%d %H:%M:%S")
    return {"utc": utc, "local": local, "wd": int(m.group(3)),
            "offset": int(m.group(4)), "hint": m.group(5)}


def check_clock(text: str, want_hint: str) -> dict:
    assert "[TZ] utc_offset_min=480 source=/system.conf" in text, \
        "utc_offset_min=480 not loaded from system.conf"
    assert "[LOCK] booting to lock screen" in text, "lock screen did not start"
    assert "[LOCK] boot lock deferred: OOBE active" not in text, \
        "unexpected OOBE: test fixture should set skip_oobe=1"
    if want_hint == "enter-desktop":
        assert "[OOBE] skipped by /etc/hepushell/config.hsqml (skip_oobe=1)" in text, \
            "skip_oobe fixture not applied"
        assert "auth status=none" in text, "expected no configured account"
    else:
        assert "auth status=configured" in text, "configured account not detected"
    c = wait_for(lambda: parse_clock(text), 0.01, "clock parse")
    want_wd = c["local"].isoweekday() % 7 + 1
    assert c["offset"] == 480, c
    assert c["local"] == c["utc"] + dt.timedelta(minutes=c["offset"]), c
    assert c["local"].date() == dt.date(2026, 12, 21), c
    assert (c["local"].hour, c["local"].minute) == (11, 45), c
    assert c["local"].second == c["utc"].second, c
    assert c["wd"] == want_wd, c
    assert c["hint"] == want_hint, c
    print("[P1-5] clock utc=%s local=%s wd=%d offset=%d hint=%s" % (
        c["utc"], c["local"], c["wd"], c["offset"], c["hint"]), flush=True)
    return c


def boot(qemu: str, datadir: str, image: str, work: str, tag: str):
    log = os.path.join(work, tag + ".log")
    mon = os.path.join(work, tag + ".mon")
    qmp = os.path.join(work, tag + ".qmp")
    for p in (log, mon, qmp):
        try:
            os.unlink(p)
        except FileNotFoundError:
            pass
    cmd = [qemu]
    if datadir:
        cmd += ["-L", datadir]
    cmd += [
        "-rtc", "base=" + FIXED_UTC,
        "-drive", "format=raw,file=%s,file.locking=off,snapshot=on" % image,
        "-m", "1024", "-smp", "2", "-vga", "std", "-display", "none",
        "-monitor", "unix:%s,server,nowait" % mon,
        "-qmp", "unix:%s,server,nowait" % qmp,
        "-serial", "file:%s" % log,
        "-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-tablet",
        "-nic", "none",
    ]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)

    def ready():
        if proc.poll() is not None:
            raise AssertionError("QEMU exited early: %s" % proc.stderr.read().decode("utf-8", "replace")[-500:])
        t = read_text(log)
        if "PANIC-" in t:
            raise AssertionError("kernel PANIC on serial")
        if "[LOCK] booting to lock screen" in t and parse_clock(t):
            return t
        return None
    try:
        text = wait_for(ready, 150, "lock screen marker (%s)" % tag)
        q = wait_for(lambda: Qmp(qmp) if os.path.exists(qmp) else None, 20, "QMP socket")
        return proc, q, log
    except Exception:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        raise


def stop(proc) -> None:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


def scenario_no_password(qemu, datadir, image, work):
    inject_config(image, work)
    proc, q, log = boot(qemu, datadir, image, work, "no-pass")
    try:
        check_clock(read_text(log), "enter-desktop")
        q.click(512, 384)
        def done():
            t = read_text(log)
            if "state: lock -> desktop (unlock fade done)" in t:
                return t
            return None
        text = wait_for(done, 15, "no-password single click unlock")
        assert "state: lock -> unlocking (no password, click)" in text
        assert "state: lock -> login" not in text
        print("[P1-5] no-password: click -> desktop PASS", flush=True)
    finally:
        q.close()
        stop(proc)


def scenario_with_password(qemu, datadir, image, work):
    set_account(image, work)
    proc, q, log = boot(qemu, datadir, image, work, "with-pass")
    try:
        check_clock(read_text(log), "signin")
        q.click(512, 384)
        text = wait_for(lambda: read_text(log) if "state: lock -> login (click)" in read_text(log) else None,
                        15, "configured-account click -> login")
        assert "state: lock -> unlocking (no password" not in text
        time.sleep(2.5)
        text = read_text(log)
        assert "unlock fade done" not in text, "configured account must not unlock without password"
        print("[P1-5] account: click -> login (no bypass) PASS", flush=True)
    finally:
        q.close()
        stop(proc)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--qemu", default=os.environ.get("QEMU64", "qemu-system-x86_64"))
    ap.add_argument("--datadir", default=os.environ.get("QEMU_DATADIR", ""))
    args = ap.parse_args()
    if not shutil.which(args.qemu) and not os.path.exists(args.qemu):
        print("SMOKE FAIL: qemu not found: %s" % args.qemu, flush=True)
        return 2
    work = tempfile.mkdtemp(prefix="hepu-p15-")
    try:
        test_img = os.path.join(work, "p15.img")
        subprocess.run(["cp", "--sparse=always", args.image, test_img], check=True)
        scenario_no_password(args.qemu, args.datadir, test_img, work)
        scenario_with_password(args.qemu, args.datadir, test_img, work)
    except Exception as e:
        print("SMOKE FAIL: %s" % e, flush=True)
        for name in os.listdir(work):
            if name.endswith(".log"):
                print("--- %s tail ---\n%s" % (name, read_text(os.path.join(work, name))[-1500:]), flush=True)
        return 1
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("P1-5 TIMEZONE SMOKE: PASS", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())