#!/usr/bin/env python3
"""P1-5 /cfg /data 目标盘验收驱动（64 位文本 shell）。

用法：p15_cfg_data.py <img> <workdir> create|check
- create：首次启动，自动 mkfs P2/P3，mkdir/write/cat/stat
- check ：同一镜像重启，验证 /cfg 文件保留、/data 可写
串口 shell 从 COM1 注入；逐字符发送，避免 UART ring/行缓冲丢字。
"""
import os
import socket
import struct
import subprocess
import sys
import threading
import time

PROMPT = "hepu@os:~$"
QEMU = os.environ.get("QEMU64", "qemu-system-x86_64")


class Serial:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 15
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("serial socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        self.text = ""
        self.lock = threading.Lock()
        self.stop = False
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def _read(self):
        while not self.stop:
            try:
                data = self.sock.recv(8192)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            with self.lock:
                self.text += data.decode("utf-8", "replace")

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        self.sock.sendall(data)

    def mark(self):
        with self.lock:
            return len(self.text)

    def since(self, mark):
        with self.lock:
            return self.text[mark:]

    def wait_for(self, needle, timeout=10, mark=None):
        deadline = time.time() + timeout
        while time.time() < deadline:
            body = self.since(mark) if mark is not None else self.text
            if needle in body:
                return body
            time.sleep(0.05)
        return None

    def close(self):
        self.stop = True
        try:
            self.sock.close()
        except OSError:
            pass


class Monitor:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 10
        while True:
            try:
                self.sock.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if time.time() > deadline:
                    raise RuntimeError("monitor socket not ready: %s" % path)
                time.sleep(0.05)
        self.sock.settimeout(0.1)
        try:
            self.sock.recv(4096)
        except socket.timeout:
            pass

    def quit(self):
        try:
            self.sock.sendall(b"quit\n")
        except OSError:
            pass

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def extract_output(body, cmd):
    start = body.find(cmd)
    if start < 0:
        return None
    end = body.find(PROMPT, start + len(cmd))
    if end < 0:
        return None
    out = body[start + len(cmd):end].replace("\r", "").strip("\n")
    return out


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    img, work, phase = sys.argv[1], sys.argv[2], sys.argv[3]
    if phase not in ("create", "check", "mount", "fsck", "accounts", "accounts-reboot"):
        raise SystemExit("phase must be create|check|mount|fsck|accounts|accounts-reboot")
    os.makedirs(work, exist_ok=True)
    if phase == "fsck":
        # 故意把 P1 ext2 超级块的 s_free_blocks_count 改大 13，验证内核
        # fsck --fix 能按位图重算并写回；只改计数，不动数据块。
        with open(img, "r+b") as f:
            f.seek(446)
            p1 = f.read(16)
            lba = struct.unpack("<I", p1[8:12])[0]
            sb_off = lba * 512 + 1024
            f.seek(sb_off + 12)
            old = struct.unpack("<I", f.read(4))[0]
            f.seek(sb_off + 12)
            f.write(struct.pack("<I", old + 13))
        print("[p15] corrupted P1 s_free_blocks_count: %d -> %d" % (old, old + 13))
    serial_path = os.path.join(work, "serial.sock")
    monitor_path = os.path.join(work, "monitor.sock")
    qemu_log = open(os.path.join(work, "qemu.log"), "wb")

    cmdline = [QEMU]
    datadir = os.environ.get("QEMU_DATADIR")
    if datadir:
        cmdline += ["-L", datadir]
    cmdline += ["-rtc", "base=localtime",
               "-drive", "format=raw,file=%s,file.locking=off,snapshot=off" % img,
               "-m", "1024", "-smp", "1", "-display", "none", "-vga", "std",
               "-monitor", "unix:%s,server=on,wait=off" % monitor_path,
               "-serial", "unix:%s,server=on,wait=on" % serial_path,
               "-nic", "none"]
    proc = subprocess.Popen(cmdline, stdout=qemu_log, stderr=qemu_log,
                            env=os.environ.copy())
    serial = None
    try:
        serial = Serial(serial_path)
        deadline = time.time() + 50
        entered = False
        while time.time() < deadline:
            serial.send("\r")
            time.sleep(0.08)
            if "[INIT] serial shell (pre-desktop) entered" in serial.text:
                entered = True
                break
        if not entered:
            raise RuntimeError("serial shell not entered")
        if not serial.wait_for(PROMPT, 10):
            raise RuntimeError("shell prompt not found")

        def run(cmd):
            mark = serial.mark()
            # 串口 shell 逐字符读 UART ring；整行灌入会丢字符。启动后
            # 首次注入偶尔丢命令首字符，先发一个空格填充（shell 会忽略）。
            serial.send(" ")
            time.sleep(0.05)
            for ch in cmd:
                serial.send(ch)
                time.sleep(0.02)
            serial.send("\r")
            deadline = time.time() + 20
            while time.time() < deadline:
                body = serial.since(mark)
                out = extract_output(body, cmd)
                if out is not None:
                    return out
                time.sleep(0.05)
            raise RuntimeError("timeout waiting for command: %s" % cmd)

        outputs = {}
        if phase == "create":
            cmds = [
                "mkdir /cfg/p15",
                "mkdir /cfg/mntprobe",
                "write /cfg/mntprobe/only.txt MNT_ONLY_2026",
                "write /cfg/p15/keep.txt CFG_KEEP_2026",
                "cat /cfg/p15/keep.txt",
                "stat /cfg/p15/keep.txt",
                "mkdir /data/p15",
                "write /data/p15/free.txt DATA_FREE_2026",
                "cat /data/p15/free.txt",
                "stat /data/p15/free.txt",
            ]
        elif phase == "check":
            cmds = [
                "cat /cfg/p15/keep.txt",
                "cat /data/p15/free.txt",
                "write /data/p15/after_reboot.txt DATA_AFTER_REBOOT",
                "cat /data/p15/after_reboot.txt",
                "stat /data/p15/after_reboot.txt",
                "write /cfg/p15/cfg2.txt CFG_REBOOT_OK",
                "cat /cfg/p15/cfg2.txt",
            ]
        elif phase == "fsck":
            cmds = [
                "fsck --fix",
                "fsck --fix",
                "cat /cfg/p15/keep.txt",
                "cat /data/p15/free.txt",
            ]
        elif phase == "accounts":
            cmds = [
                "users",
                "groups",
                "groupadd staff",
                "groupadd temp",
                "groupdel temp",
                "useradd alice alicepw staff",
                "useradd bob bobpw",
                "useradd alice again",
                "usercheck alice alicepw",
                "usercheck alice wrong",
                "users",
                "groups",
                "service status heartbeat",
                "service list",
            ]
        elif phase == "accounts-reboot":
            cmds = [
                "users",
                "groups",
                "userdel bob",
                "users",
                "groupdel staff",
                "userdel alice",
                "groupdel staff",
                "usercheck alice alicepw",
                "users",
                "groups",
            ]
        else:  # mount: P2/P3 通过 VFS 别名挂到 /mnt，不依赖 /cfg//data 前缀
            cmds = [
                "exec /bin/vfs_test64.elf",
                "mkdir /mnt2",
                "exec /bin/p15_mount_test.elf",
                "mkdir /mnt4",
                "mkfs hd0p4",
                "mount hd0p4 /mnt4",
                "write /mnt4/p4.txt P4_MKFS_OK",
                "cat /mnt4/p4.txt",
                "mkfs partition4",
                "umount /mnt4",
                "mkdir /mnt",
                "mount hd0p2 /mnt",
                "ls /mnt",
                "ls /",
                "cat /mnt/mntprobe/only.txt",
                "cat /mnt/p15/keep.txt",
                "umount /mnt",
                "mkfs hd0p2",
                "mount",
                "mount hd0p3 /mnt",
                "cat /mnt/p15/free.txt",
                "umount /mnt",
            ]

        for i, c in enumerate(cmds):
            key = c if c not in outputs else "%s#%d" % (c, i)
            outputs[key] = run(c)
            print("--- %s\n%s" % (key, outputs[key]))

        boot = serial.text
        for needle in ("[MKFS] P0x2 (HEPU_CFG) rc=0x0",
                       "[MKFS] P0x3 (HEPU_DATA) rc=0x0",
                       "[MOUNT-OK] P0x2 rc=0x0 mounted",
                       "[MOUNT-OK] P0x3 rc=0x0 mounted"):
            if needle not in boot and phase == "create":
                raise AssertionError("missing boot marker: %s" % needle)

        if phase == "accounts":
            assert "alice" in outputs["useradd alice alicepw staff"]
            assert "bob" in outputs["useradd bob bobpw"]
            assert "already exists" in outputs["useradd alice again"]
            assert "OK role=1" in outputs["usercheck alice alicepw"]
            assert "FAILED" in outputs["usercheck alice wrong"]
            assert "alice" in outputs["users#10"] and "bob" in outputs["users#10"]
            assert "staff" in outputs["groups#11"]
            assert "temp" not in outputs["groups#11"]
        elif phase == "accounts-reboot":
            assert "alice" in outputs["users"] and "bob" in outputs["users"]
            assert "staff" in outputs["groups"]
            assert "'bob' deleted" in outputs["userdel bob"]
            assert "alice" in outputs["users#3"] and "bob" not in outputs["users#3"]
            assert "still has members" in outputs["groupdel staff"]
            assert "'alice' deleted" in outputs["userdel alice"]
            assert "'staff' deleted" in outputs["groupdel staff#6"]
            assert "FAILED" in outputs["usercheck alice alicepw"]
            assert "alice" not in outputs["users#8"] and "bob" not in outputs["users#8"]
            assert "staff" not in outputs["groups#9"]
        elif phase == "fsck":
            assert "corrected superblock free counts" in outputs["fsck --fix"]
            assert "[FSCK] RESULT: CLEAN" in outputs["fsck --fix"]
            # 第二次应幂等：不再改写，只报一致。
            assert "free counts already consistent" in outputs["fsck --fix#1"]
            assert outputs["cat /cfg/p15/keep.txt"] == "CFG_KEEP_2026"
            assert outputs["cat /data/p15/free.txt"] == "DATA_FREE_2026"
        elif phase == "create":
            assert "Created directory" in outputs["mkdir /cfg/p15"]
            assert "Created directory" in outputs["mkdir /cfg/mntprobe"]
            assert "Wrote 13 bytes" in outputs["write /cfg/mntprobe/only.txt MNT_ONLY_2026"]
            assert "Wrote 13 bytes" in outputs["write /cfg/p15/keep.txt CFG_KEEP_2026"]
            assert outputs["cat /cfg/p15/keep.txt"] == "CFG_KEEP_2026"
            assert "Size: 13 bytes" in outputs["stat /cfg/p15/keep.txt"]
            assert "Created directory" in outputs["mkdir /data/p15"]
            assert "Wrote 14 bytes" in outputs["write /data/p15/free.txt DATA_FREE_2026"]
            assert outputs["cat /data/p15/free.txt"] == "DATA_FREE_2026"
            assert "Size: 14 bytes" in outputs["stat /data/p15/free.txt"]
        elif phase == "mount":
            assert "[VFS] RESULT: PASS" in outputs["exec /bin/vfs_test64.elf"]
            assert "[P15M] RESULT: PASS" in outputs["exec /bin/p15_mount_test.elf"]
            assert "formatted ext2 HEPU_P4" in outputs["mkfs hd0p4"]
            assert "mount: 'hd0p4' -> '/mnt4' OK" in outputs["mount hd0p4 /mnt4"]
            assert "Wrote 10 bytes" in outputs["write /mnt4/p4.txt P4_MKFS_OK"]
            assert outputs["cat /mnt4/p4.txt"] == "P4_MKFS_OK"
            assert "refused" in outputs["mkfs partition4"]
            assert "umount: '/mnt4' OK" in outputs["umount /mnt4"]
            assert "mkfs: refused" in outputs["mkfs hd0p2"]
            assert "mount: 'hd0p2' -> '/mnt' OK" in outputs["mount hd0p2 /mnt"]
            assert "mntprobe/" in outputs["ls /mnt"]
            assert "mntprobe" not in outputs["ls /"]
            assert outputs["cat /mnt/mntprobe/only.txt"] == "MNT_ONLY_2026"
            assert "umount: '/mnt' OK" in outputs["umount /mnt"]
            assert "/mnt" not in outputs["mount"]
            assert "mount: 'hd0p3' -> '/mnt' OK" in outputs["mount hd0p3 /mnt"]
            assert outputs["cat /mnt/p15/free.txt"] == "DATA_FREE_2026"
            assert "umount: '/mnt' OK" in outputs["umount /mnt"]
        else:
            assert outputs["cat /cfg/p15/keep.txt"] == "CFG_KEEP_2026"
            assert outputs["cat /data/p15/free.txt"] == "DATA_FREE_2026"
            assert "Wrote 17 bytes" in outputs["write /data/p15/after_reboot.txt DATA_AFTER_REBOOT"]
            assert outputs["cat /data/p15/after_reboot.txt"] == "DATA_AFTER_REBOOT"
            assert "Size: 17 bytes" in outputs["stat /data/p15/after_reboot.txt"]
            assert "Wrote 13 bytes" in outputs["write /cfg/p15/cfg2.txt CFG_REBOOT_OK"]
            assert outputs["cat /cfg/p15/cfg2.txt"] == "CFG_REBOOT_OK"

        with open(os.path.join(work, "serial.txt"), "w", encoding="utf-8") as f:
            f.write(serial.text)
        print("P15 PHASE %s PASS" % phase)
        return 0
    finally:
        if serial:
            try:
                with open(os.path.join(work, "serial.txt"), "w", encoding="utf-8") as f:
                    f.write(serial.text)
            except OSError:
                pass
            serial.close()
        try:
            mon = Monitor(monitor_path)
            mon.quit()
            mon.close()
        except Exception as exc:
            print("monitor quit failed: %s" % exc)
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            # HMP quit 偶发不生效；SIGTERM 走 QEMU 正常退出路径并刷新块设备。
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        print("QEMU_EXIT %s" % proc.returncode)
        qemu_log.close()


if __name__ == "__main__":
    sys.exit(main())
