#!/usr/bin/env python3
"""OPEN-06 /cfg/services.conf 持久化探针。

模式：
  persist  service stop/disable residentd -> reset -> 检查 inactive；
           enable -> reset -> 检查 late boot 自动 active。
  corrupt  写入非法配置 -> reset -> 检查整份回退默认，residentd 仍 late boot。
  bootsvc  disable network -> 检查当前 boot 立即停 network 及依赖者；
           reset -> 检查仍 inactive；enable -> reset -> 检查全部 BOOT 服务恢复。
  disable-live  residentd active 时直接 disable，检查当前 boot 立即 inactive；
           reset 后仍 disabled；enable + reset 后 late boot 恢复。

镜像要求：除根分区外还要有一个 ext2 P2(/cfg)。可用 --prepare-from 从
make_single_img64.sh 生成的单分区镜像复制并自动补 P2。
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "regress"))
from gate64 import Serial, Hmp, boot_common, PROMPT  # noqa: E402

P2_SECTORS = 32768  # 16 MiB，探针只需要放一个小配置文件


def prepare_cfg_image(src, dst):
    """复制单分区镜像，在 P1 之后补一个 ext2 P2，返回 dst。"""
    shutil.copyfile(src, dst)
    with open(dst, "rb") as f:
        mbr = f.read(512)
    p1_start, p1_sectors = struct.unpack_from("<II", mbr, 446 + 8)
    p2_lba = ((p1_start + p1_sectors + 2047) // 2048) * 2048
    if p2_lba + P2_SECTORS > os.path.getsize(dst) // 512:
        raise RuntimeError("image too small for P2: lba=%d sectors=%d" % (p2_lba, P2_SECTORS))

    # P2 的 CHS 用 0xFE/0xFF/0xFF 表示 LBA 超出 CHS 范围，与现有 MBR 写法一致。
    entry = bytes([0x00, 0xFE, 0xFF, 0xFF, 0x83, 0xFE, 0xFF, 0xFF])
    entry += struct.pack("<II", p2_lba, P2_SECTORS)
    with open(dst, "r+b") as f:
        f.seek(446 + 16)
        f.write(entry)

    tmp = tempfile.NamedTemporaryFile(prefix="hepu-cfg-p2-", suffix=".ext2", delete=False)
    try:
        tmp.write(b"\0" * (P2_SECTORS * 512))
        tmp.close()
        subprocess.run(["mkfs.ext2", "-F", "-L", "HEPU_CFG", tmp.name],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        with open(tmp.name, "rb") as fsrc, open(dst, "r+b") as fdst:
            fdst.seek(p2_lba * 512)
            shutil.copyfileobj(fsrc, fdst)
    finally:
        try:
            os.unlink(tmp.name)
        except OSError:
            pass
    return dst


def wait_shell(serial, timeout=35):
    mark = serial.mark()
    deadline = time.time() + timeout
    while time.time() < deadline:
        serial.send("\r")
        time.sleep(0.08)
        if "[INIT] serial shell (pre-desktop) entered" in serial.since(mark):
            if serial.wait_for(PROMPT, 5, mark):
                serial.drain(quiet=0.5)
                return mark
    return None


def kcmd(serial, cmd, timeout=10):
    mark = serial.mark()
    serial.send(" " + cmd + "\r")
    deadline = time.time() + timeout
    while time.time() < deadline:
        body = serial.since(mark)
        echo = body.rfind(cmd)
        if echo >= 0 and body.find(PROMPT, echo + len(cmd)) >= 0:
            return body
        time.sleep(0.05)
    return None


def check(cond, msg, serial=None):
    if cond:
        print("ok: " + msg)
        return
    print("SERVICES-CONFIG: FAIL: " + msg)
    if serial is not None:
        print("---- serial tail ----")
        print(serial.text[-6000:])
    raise SystemExit(1)


def reset(hmp):
    hmp.sock.sendall(b"system_reset\n")
    time.sleep(0.3)


def status_active(serial, name):
    out = kcmd(serial, "service status " + name)
    if out and ("%s  active" % name) in out:
        return out
    deadline = time.time() + 8
    while time.time() < deadline:
        time.sleep(0.2)
        out = kcmd(serial, "service status " + name)
        if out and ("%s  active" % name) in out:
            return out
    return out


def run_persist(serial, hmp):
    check(wait_shell(serial) is not None, "first boot serial shell", serial)
    out = status_active(serial, "residentd")
    check(out and "residentd  active" in out and "healthy" in out,
          "residentd auto started", serial)
    kcmd(serial, "service stop residentd")
    out = kcmd(serial, "service status residentd")
    check(out and "residentd  inactive" in out, "residentd stopped", serial)

    out = kcmd(serial, "service disable residentd")
    check(out and "config saved" in out, "disable residentd persisted", serial)
    out = kcmd(serial, "cat /cfg/services.conf")
    check(out and "residentd 0 late" in out, "config has residentd 0 late", serial)
    kcmd(serial, "sync")

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #1 shell", serial)
    out = kcmd(serial, "service status residentd")
    check(out and "residentd  inactive" in out,
          "residentd stayed disabled after reboot", serial)
    out = kcmd(serial, "service list")
    check(out and "residentd  inactive  unknown  enabled=0" in out,
          "service list shows residentd enabled=0", serial)
    out = kcmd(serial, "ps")
    check(out is not None and "residentd" not in out,
          "no residentd process after disabled reboot", serial)

    out = kcmd(serial, "service enable residentd")
    check(out and "config saved" in out, "enable residentd persisted", serial)
    out = kcmd(serial, "cat /cfg/services.conf")
    check(out and "residentd 1 late" in out, "config has residentd 1 late", serial)
    out = kcmd(serial, "service start residentd")
    check(out is not None, "manual start after enable", serial)
    out = status_active(serial, "residentd")
    check(out and "healthy" in out, "residentd active after manual start", serial)

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #2 shell", serial)
    out = status_active(serial, "residentd")
    check(out and "healthy" in out, "residentd auto started after enabled reboot", serial)


def run_corrupt(serial, hmp):
    check(wait_shell(serial) is not None, "first boot serial shell", serial)
    out = kcmd(serial, "write /cfg/services.conf badline")
    check(out and "Wrote" in out, "write corrupt config", serial)

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot shell", serial)
    out = kcmd(serial, "cat /cfg/services.conf")
    check(out and "badline" in out, "corrupt file remains on disk", serial)
    out = status_active(serial, "residentd")
    check(out and "healthy" in out, "defaults kept residentd late boot", serial)
    out = kcmd(serial, "service list")
    check(out and "residentd  active  healthy  enabled=1" in out,
          "invalid config fell back to enabled=1", serial)
    check("[SERVICES] config invalid" in serial.text,
          "boot logged config invalid fallback", serial)


def run_bootsvc(serial, hmp):
    check(wait_shell(serial) is not None, "first boot serial shell", serial)
    out = kcmd(serial, "service disable network")
    check(out and "config saved" in out, "disable network persisted", serial)
    out = kcmd(serial, "service list")
    check(out and "services=7 active=3 healthy=2" in out,
          "network + dependants stopped immediately", serial)
    for needle in ("network  inactive  stub  enabled=0",
                   "wifi  inactive", "bluetooth  inactive", "gui  inactive",
                   "audio  active", "residentd  active  healthy  enabled=1"):
        check(out and needle in out, "immediate disable: " + needle, serial)

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #1 shell", serial)
    out = kcmd(serial, "service list")
    check(out and "services=7 active=3 healthy=2" in out,
          "network + dependants inactive after reboot", serial)
    for needle in ("network  inactive  stub  enabled=0",
                   "wifi  inactive", "bluetooth  inactive", "gui  inactive",
                   "audio  active", "residentd  active  healthy  enabled=1"):
        check(out and needle in out, "after disable: " + needle, serial)

    out = kcmd(serial, "service start network")
    check(out and "refused" in out and "disabled" in out,
          "manual start refused while disabled", serial)
    out = kcmd(serial, "service enable network")
    check(out and "config saved" in out, "enable network persisted", serial)

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #2 shell", serial)
    out = kcmd(serial, "service list")
    check(out and "services=7 active=7 healthy=2" in out,
          "network enable restored full boot set", serial)


def run_disable_live(serial, hmp):
    check(wait_shell(serial) is not None, "first boot serial shell", serial)
    out = status_active(serial, "residentd")
    check(out and "residentd  active" in out and "healthy" in out,
          "residentd active before disable", serial)

    out = kcmd(serial, "service disable residentd")
    check(out and "[SVC] disable residentd: ok (rc=0)" in out and "config saved" in out,
          "disable residentd returned ok and persisted", serial)
    out = kcmd(serial, "service status residentd")
    check(out and "residentd  inactive" in out,
          "residentd stopped immediately by disable", serial)
    out = kcmd(serial, "ps")
    check(out is not None and "residentd" not in out,
          "no residentd process immediately after disable", serial)
    out = kcmd(serial, "cat /cfg/services.conf")
    check(out and "residentd 0 late" in out, "config has residentd 0 late", serial)
    kcmd(serial, "sync")

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #1 shell", serial)
    out = kcmd(serial, "service status residentd")
    check(out and "residentd  inactive" in out,
          "residentd stayed disabled after reboot", serial)
    out = kcmd(serial, "service list")
    check(out and "residentd  inactive  unknown  enabled=0" in out,
          "service list shows residentd enabled=0 after reboot", serial)
    out = kcmd(serial, "ps")
    check(out is not None and "residentd" not in out,
          "no residentd process after disabled reboot", serial)

    out = kcmd(serial, "service enable residentd")
    check(out and "config saved" in out, "enable residentd persisted", serial)
    out = kcmd(serial, "cat /cfg/services.conf")
    check(out and "residentd 1 late" in out, "config has residentd 1 late", serial)

    reset(hmp)
    check(wait_shell(serial) is not None, "reboot #2 shell", serial)
    out = status_active(serial, "residentd")
    check(out and "healthy" in out, "residentd auto started after enabled reboot", serial)


MODES = {"persist": run_persist, "corrupt": run_corrupt, "bootsvc": run_bootsvc,
         "disable-live": run_disable_live}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--img", required=True, help="包含 ext2 P2(/cfg) 的测试镜像")
    ap.add_argument("--prepare-from", help="可选：从单分区基础镜像复制并补 P2")
    ap.add_argument("--mode", required=True, choices=MODES.keys())
    ap.add_argument("--workdir", required=True)
    ap.add_argument("--smp", type=int, default=2)
    args = ap.parse_args()

    if args.prepare_from:
        prepare_cfg_image(args.prepare_from, args.img)

    os.makedirs(args.workdir, exist_ok=True)
    sock = os.path.join(args.workdir, "serial.sock")
    for path in (sock, os.path.join(args.workdir, "monitor.sock")):
        try:
            os.unlink(path)
        except OSError:
            pass

    proc, mon, qlog = boot_common(args.img, args.smp, args.workdir,
                                  "unix:%s,server=on,wait=on" % sock)
    serial = hmp = None
    try:
        serial = Serial(sock)
        hmp = Hmp(mon)
        MODES[args.mode](serial, hmp)
        with open(os.path.join(args.workdir, "serial.txt"), "w") as f:
            f.write(serial.text)
        print("SERVICES-CONFIG: PASS (%s)" % args.mode)
        return 0
    finally:
        if hmp:
            try:
                hmp.close()
            except Exception:
                pass
        if serial:
            try:
                serial.close()
            except Exception:
                pass
        try:
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            pass
        try:
            qlog.close()
        except Exception:
            pass


if __name__ == "__main__":
    raise SystemExit(main())
