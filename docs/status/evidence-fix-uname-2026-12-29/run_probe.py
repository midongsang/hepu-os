#!/usr/bin/env python3
import os, socket, subprocess, sys, time, shutil
sys.path.insert(0, "/home/user/Doubao/chats/38462344005044482/hepu-os/tools/regress")
from gate64 import Serial

CHAT = "/home/user/Doubao/chats/38462344005044482"
IMGDIR = os.environ.get("UNAME_IMGDIR", CHAT + "/devrun/logs/uname-fix-2026-12-29")
IMG = IMGDIR + "/hepu.img"
RUN = os.environ.get("UNAME_RUN", "/tmp/uname-probe-fix-run")
EXPECT = os.environ.get("UNAME_EXPECT", "PASS")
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
    serial.send(" exec /bin/uname_probe.elf\r")
    end = time.time() + 120
    body = ""
    while time.time() < end:
        body = serial.since(mark)
        if "RESULT:" in body or "FAIL" in body or "exited" in body:
            # give a moment for the prompt/exit line
            if "[UNAME-PROBE]" in body and ("PASS" in body or "FAIL" in body or "exit" in body):
                break
        if any(x in serial.text for x in ("PANIC", "STACK SMASH", "EXCEPTION")):
            break
        time.sleep(0.2)
    print(body[-4000:])
    faults = [x for x in ("PANIC", "STACK SMASH", "EXCEPTION") if x in serial.text]
    print("fault_markers:", faults)
    if EXPECT == "PASS":
        if "[UNAME-PROBE] RESULT: PASS" in body and "[UNAME buf=" not in body and not faults:
            print("UNAME FIX PASS"); rc = 0
        else:
            print("UNAME FIX FAIL")
    else:
        if ("[UNAME-PROBE] RESULT: FAIL" in body) and not faults:
            print("UNAME PREFIX FAIL OBSERVED"); rc = 0
        else:
            print("UNAME PREFIX NO FAIL (unexpected)")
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