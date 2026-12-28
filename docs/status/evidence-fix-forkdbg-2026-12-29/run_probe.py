#!/usr/bin/env python3
import os, socket, subprocess, sys, time, shutil
sys.path.insert(0, "/home/user/Doubao/chats/38462344005044482/hepu-os/tools/regress")
from gate64 import Serial

CHAT = "/home/user/Doubao/chats/38462344005044482"
IMGDIR = os.environ.get("FORK_IMGDIR", CHAT + "/devrun/logs/forkdbg-fix-2026-12-29")
IMG = IMGDIR + "/hepu.img"
RUN = os.environ.get("FORK_RUN", "/tmp/forkdbg-probe-fix-run")
EXPECT = os.environ.get("FORK_EXPECT", "PASS")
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
    qemu, "-L", CHAT + "/.toolchain/pkg/datadir", "-rtc", "base=localtime",
    "-drive", "if=pflash,format=raw,readonly=on,file=" + CHAT + "/.vm-assets/OVMF_CODE_4M.fd",
    "-drive", "if=pflash,format=raw,file=" + VARS,
    "-drive", "format=raw,file=" + IMG + ",file.locking=off,snapshot=on",
    "-m", "1024", "-smp", "2", "-display", "none", "-vga", "std", "-nic", "none",
    "-monitor", "unix:%s,server=on,wait=off" % MON,
    "-serial", "unix:%s,server=on,wait=on" % SER,
]
logf = open(LOG, "wb")
proc = subprocess.Popen(cmd, stdout=logf, stderr=logf, env=os.environ.copy())
serial = None
rc = 1
try:
    serial = Serial(SER)
    mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    deadline = time.time() + 10
    while True:
        try: mon.connect(MON); break
        except OSError:
            if time.time() > deadline: raise
            time.sleep(0.1)
    mon.settimeout(0.2)
    try: mon.recv(4096)
    except Exception: pass
    deadline = time.time() + 60
    entered = False
    while time.time() < deadline:
        serial.send("\r")
        time.sleep(0.08)
        if "hepu@os:~$" in serial.text:
            entered = True
            break
    if not entered:
        print("FAIL: serial shell not entered")
        print(serial.text[-4000:]); sys.exit(1)
    time.sleep(1)
    serial.drain(quiet=0.5)
    mark = serial.mark()
    serial.send(" exec /bin/forkdbg_probe.elf\r")
    end = time.time() + 120
    body = ""
    while time.time() < end:
        body = serial.since(mark)
        if "RESULT:" in body or "FAIL" in body or "exited" in body:
            # give a moment for the prompt/exit line
            if "[FORK-PROBE]" in body and ("PASS" in body or "FAIL" in body):
                break
        if any(x in serial.text for x in ("PANIC", "STACK SMASH", "EXCEPTION")):
            break
        time.sleep(0.2)
    print(body[-4000:])
    faults = [x for x in ("PANIC", "STACK SMASH", "EXCEPTION") if x in serial.text]
    print("fault_markers:", faults)
    noise = [x for x in ("[FORKDBG]", "[SYSCALL] fork() called", "[SYSCALL] fork: cloned", "[SYSCALL] fork() created child pid") if x in serial.text]
    print("debug_noise:", noise)
    if EXPECT == "PASS":
        if "[FORK-PROBE] RESULT: PASS" in body and not noise and not faults:
            print("FORKDBG FIX PASS"); rc = 0
        else:
            print("FORKDBG FIX FAIL")
    else:
        if "[FORK-PROBE] RESULT: PASS" in body and len(noise) == 4 and not faults:
            print("FORKDBG PREFIX NOISE OBSERVED"); rc = 0
        else:
            print("FORKDBG PREFIX NOISE MISSING (unexpected)")
    sys.exit(rc)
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