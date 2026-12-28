#!/usr/bin/env python3
import os, socket, subprocess, sys, time, shutil
sys.path.insert(0, "/home/user/Doubao/chats/38462344005044482/hepu-os/tools/regress")
from gate64 import Serial  # reuse serial socket reader

CHAT = "/home/user/Doubao/chats/38462344005044482"
IMGDIR = os.environ.get("SVC_IMGDIR", CHAT + "/devrun/logs/svc-probe-fix-2026-12-29")
IMG = IMGDIR + "/hepu.img"
RUN = os.environ.get("SVC_RUN", "/tmp/svc-probe-fix-run")
EXPECT_NO_FAULT = os.environ.get("SVC_EXPECT_NO_FAULT", "1") == "1"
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
rc = 1
try:
    serial = Serial(SER)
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
    # Fresh OVMF NVRAM auto-boots default 64-bit entry; wait for kernel shell prompt.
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
        print(serial.text[-4000:])
        sys.exit(1)
    if not serial.wait_for("hepu@os:~$", 8):
        print("FAIL: no kernel shell prompt")
        print(serial.text[-4000:])
        sys.exit(1)
    # Let the background monitor drive the 3 backoff retries to ACTIVE.
    time.sleep(12)
    serial.drain(quiet=0.5)
    mark = serial.mark()
    serial.send(" service status svc-probe\r")
    time.sleep(2)
    serial.send(" service list\r")
    time.sleep(2)
    body = serial.since(mark)
    full = serial.text
    reg_ok = "svc-probe" in body and "TEST PROBE (switch-gated): 3 starts fail, then healthy" in body
    healthy_ok = "svc-probe" in body and ("active  healthy" in body or "ACTIVE  HEALTHY" in body)
    faults = [x for x in ("PANIC", "STACK SMASH", "EXCEPTION") if x in full]
    print("registered:", reg_ok)
    print("fault_markers:", faults)
    print("tail:")
    print(body[-3000:])
    if EXPECT_NO_FAULT:
        if reg_ok and healthy_ok and not faults:
            print("SVC PROBE FIX PASS")
            rc = 0
        else:
            print("SVC PROBE FIX FAIL")
    else:
        # Negative control: unfixed kernel should hit garbage status_func during monitor tick.
        if faults:
            print("SVC PROBE PREFIX FAULT OBSERVED")
            rc = 0
        else:
            print("SVC PROBE PREFIX NO FAULT (unexpected)")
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