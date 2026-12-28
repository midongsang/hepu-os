#!/usr/bin/env python3
import os, socket, subprocess, sys, time, shutil
sys.path.insert(0, "/home/user/Doubao/chats/38462344005044482/hepu-os/tools/regress")
from gate64 import Serial
CHAT="/home/user/Doubao/chats/38462344005044482"
IMGDIR=os.environ.get("NETPROBE_IMGDIR", CHAT+"/devrun/logs/netprobe-fix-2026-12-29")
RUN=os.environ.get("NETPROBE_RUN", "/tmp/netprobe-fix-run")
os.makedirs(RUN, exist_ok=True)
for p in (RUN+"/ser.sock", RUN+"/mon.sock"):
    try: os.unlink(p)
    except FileNotFoundError: pass
shutil.copyfile(CHAT+"/hepu-os/dist/v0.69.1/gate3/uefi/run-1/OVMF_VARS.fd", RUN+"/VARS.fd")
qemu=CHAT+"/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64"
cmd=[qemu,"-L",CHAT+"/.toolchain/pkg/datadir","-rtc","base=localtime",
 "-drive","if=pflash,format=raw,readonly=on,file="+CHAT+"/.vm-assets/OVMF_CODE_4M.fd",
 "-drive","if=pflash,format=raw,file="+RUN+"/VARS.fd",
 "-drive","format=raw,file="+IMGDIR+"/hepu.img,file.locking=off,snapshot=on",
 "-m",os.environ.get("QEMU_MEM","1024"),"-smp","2","-display","none","-vga","std","-nic","none",
 "-monitor","unix:"+RUN+"/mon.sock,server=on,wait=off",
 "-serial","unix:"+RUN+"/ser.sock,server=on,wait=on"]
logf=open(RUN+"/qemu.log","wb")
proc=subprocess.Popen(cmd,stdout=logf,stderr=logf,env=os.environ.copy())
serial=None; rc=1
try:
    serial=Serial(RUN+"/ser.sock")
    mon=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM)
    dl=time.time()+10
    while True:
        try: mon.connect(RUN+"/mon.sock"); break
        except OSError:
            if time.time()>dl: raise
            time.sleep(0.1)
    mon.settimeout(0.2)
    try: mon.recv(4096)
    except Exception: pass
    # Boot menu: pick option 1 (64-bit graphical) instead of pressing Enter early.
    t0=time.time()
    while time.time()-t0 < 2.5:
        serial.send("1"); time.sleep(0.1)
    dl=time.time()+90; entered=False
    while time.time()<dl:
        serial.send("\r"); time.sleep(0.12)
        if "hepu@os:~$" in serial.text: entered=True; break
    if not entered:
        print("FAIL: serial shell not entered"); print(serial.text[-4000:]); sys.exit(1)
    time.sleep(1); serial.drain(quiet=0.5); mark=serial.mark()
    serial.send(" exec /bin/gfxbb_probe.elf\r")
    end=time.time()+120; body=""
    while time.time()<end:
        body=serial.since(mark)
        if "[GFXBB] RESULT:" in body:
            time.sleep(0.5); body=serial.since(mark); break
        if any(x in serial.text for x in ("PANIC","STACK SMASH","EXCEPTION")): break
        time.sleep(0.2)
    print(body[-3000:])
    faults=[x for x in ("PANIC","STACK SMASH","EXCEPTION") if x in serial.text]
    print("fault_markers:", faults)
    if "[GFXBB] RESULT: PASS" in body and not faults:
        print("GFXBB TEST PASS"); rc=0
    else:
        print("GFXBB TEST FAIL")
    sys.exit(rc)
finally:
    try:
        if serial:
            open(RUN+"/serial.txt","w").write(serial.text)
            serial.close()
    except Exception: pass
    try: proc.terminate(); proc.wait(timeout=3)
    except Exception:
        try: proc.kill()
        except Exception: pass
    logf.close()