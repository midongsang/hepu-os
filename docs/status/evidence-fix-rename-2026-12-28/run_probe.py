#!/usr/bin/env python3
import os, socket, subprocess, sys, time, shutil
sys.path.insert(0, "/home/user/Doubao/chats/38462344005044482/hepu-os/tools/regress")
from gate64 import Serial  # reuse serial socket reader

CHAT = "/home/user/Doubao/chats/38462344005044482"
IMGDIR = os.environ.get("RENAME_IMGDIR", CHAT + "/devrun/logs/rename-fix-2026-12-28")
IMG = IMGDIR + "/hepu.img"
RUN = os.environ.get("RENAME_RUN", "/tmp/rename-probe-run")
os.makedirs(RUN, exist_ok=True)
SER = RUN + "/ser.sock"
MON = RUN + "/mon.sock"
VARS = RUN + "/VARS.fd"
LOG = RUN + "/qemu.log"
for p in (SER, MON):
    try: os.unlink(p)
    except FileNotFoundError: pass
shutil.copyfile(CHAT + "/.vm-assets/OVMF_VARS_4M.fd", VARS)
qemu = CHAT + "/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64"
cmd = [
    qemu,
    "-L", CHAT + "/.toolchain/pkg/datadir",
    "-rtc", "base=localtime",
    "-drive", "if=pflash,format=raw,readonly=on,file=" + CHAT + "/.vm-assets/OVMF_CODE_4M.fd",
    "-drive", "if=pflash,format=raw,file=" + VARS,
    "-drive", "format=raw,file=" + IMG + ",file.locking=off,snapshot=on",
    "-m", "1024", "-smp", "2", "-display", "none", "-vga", "std",
    "-nic", "none",
    "-monitor", "unix:%s,server=on,wait=off" % MON,
    "-serial", "unix:%s,server=on,wait=on" % SER,
]
logf = open(LOG, "wb")
proc = subprocess.Popen(cmd, stdout=logf, stderr=logf, env=os.environ.copy())
serial = None
try:
    serial = Serial(SER)
    # connect monitor and send menu key '1' a few times during UEFI boot
    mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    deadline = time.time() + 10
    while True:
        try:
            mon.connect(MON); break
        except OSError:
            if time.time() > deadline: raise
            time.sleep(0.1)
    mon.settimeout(0.2)
    try: mon.recv(4096)
    except Exception: pass
    def key(k):
        try: mon.sendall(("sendkey %s\n" % k).encode())
        except OSError: pass
    # Fresh OVMF NVRAM auto-boots default 64-bit entry; wait for kernel shell prompt
    # while sending CR so the pre-desktop serial shell bypass is hit.
    deadline = time.time() + 55
    entered = False
    while time.time() < deadline:
        serial.send("\r")
        time.sleep(0.08)
        if "hepu@os:~$" in serial.text:
            entered = True
            break
    if not entered:
        print("FAIL: serial shell not entered")
        print(serial.text[-4000:])
        sys.exit(1)
    if not serial.wait_for("hepu@os:~$", 8):
        print("FAIL: no kernel shell prompt")
        print(serial.text[-4000:])
        sys.exit(1)
    serial.drain(quiet=0.5)
    mark = serial.mark()
    serial.send(" exec /bin/rename_probe.elf\r")
    end = time.time() + 25
    while time.time() < end:
        body = serial.since(mark)
        if "[RENAME-PROBE] RESULT: PASS" in body:
            print("RENAME PROBE PASS")
            print(body[-2000:])
            # check no panic/stack smash
            if any(x in serial.text for x in ("PANIC", "STACK SMASH", "EXCEPTION")):
                print("FAIL: kernel fault markers in full log")
                print(serial.text[-2000:])
                sys.exit(1)
            # run hello regression
            mark2 = serial.mark()
            serial.send(" exec /bin/hello.elf\r")
            end2 = time.time() + 15
            while time.time() < end2:
                if "hello" in serial.since(mark2).lower() and "hepu@os:~$" in serial.since(mark2):
                    print("HELLO REGRESSION OK")
                    break
                time.sleep(0.05)
            else:
                print("WARN: hello output/prompt not observed")
            sys.exit(0)
        if "RESULT: FAIL" in body:
            print("RENAME PROBE FAIL")
            print(body[-3000:])
            sys.exit(1)
        time.sleep(0.05)
    print("FAIL: rename probe timeout")
    print(serial.since(mark)[-4000:])
    sys.exit(1)
finally:
    try:
        if serial:
            open(os.path.join(RUN, "serial.txt"), "w").write(serial.text)
            serial.close()
    except Exception: pass
    try:
        proc.terminate(); proc.wait(timeout=3)
    except Exception:
        try: proc.kill()
        except Exception: pass
    logf.close()