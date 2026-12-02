import os, sys, time, subprocess, shutil, socket
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate64 as g
ROOT=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CHAT=os.path.dirname(ROOT)
img=sys.argv[1]; wd=sys.argv[2]
os.makedirs(wd, exist_ok=True)
varsfd=os.path.join(wd,'VARS.fd'); shutil.copy(os.path.join(CHAT,'.vm-assets/OVMF_VARS_4M.fd'), varsfd)
sock=os.path.join(wd,'serial.sock'); mon=os.path.join(wd,'monitor.sock')
qlog=open(os.path.join(wd,'qemu.log'),'wb')
cmd=[g.QEMU]
if g.DATADIR: cmd += ['-L', g.DATADIR]
cmd += [
 '-drive','if=pflash,format=raw,readonly=on,file=%s'%os.path.join(CHAT,'.vm-assets/OVMF_CODE_4M.fd'),
 '-drive','if=pflash,format=raw,file=%s'%varsfd,
 '-m','2048','-smp','1','-machine','pc','-display','none','-vga','std',
 '-drive','if=ide,index=0,media=disk,format=raw,file=%s,file.locking=off'%img,
 '-monitor','unix:%s,server=on,wait=off'%mon,
 '-serial','unix:%s,server=on,wait=on'%sock,'-net','none']
proc=subprocess.Popen(cmd,stdout=qlog,stderr=qlog,env=os.environ.copy())
serial=None
def hmp(cmdline, wait=0.3):
    s=socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(3)
    try:
        s.connect(mon); s.sendall((cmdline+'\n').encode()); time.sleep(wait)
        try: s.recv(4096)
        except Exception: pass
    finally: s.close()
try:
    serial=g.Serial(sock)
    # HepuBoot UEFI 菜单默认可能记忆为保护模式(文本)；在倒计时窗口内反复送 '1'
    # 选 64 位图形模式。送完即停，避免进入桌面后误输入。
    for _ in range(20):
        hmp('sendkey 1',0.12); time.sleep(0.25)
    deadline=time.time()+90; booted=False
    while time.time()<deadline:
        if '[DESKTOP64] Desktop running with mouse support' in serial.text or '[Hepu Desktop] Initialized' in serial.text:
            booted=True; break
        if 'PANIC' in serial.text or 'EXCEPTION' in serial.text: break
        time.sleep(0.2)
    print('BOOTED=',booted,'elapsed=%.1f'%(90-(deadline-time.time())), flush=True)
    if booted:
        time.sleep(1.5)
        # 原厂 rootfs 预置 hepu/hepu123；space 进登录页，输入密码后回车解锁。
        hmp('sendkey space',0.4)
        time.sleep(0.8)
        for k in 'hepu123':
            hmp('sendkey '+k,0.12); time.sleep(0.18)
        hmp('sendkey ret',0.4)
        for _ in range(20):
            if 'unlock fade done' in serial.text: break
            time.sleep(0.5)
        time.sleep(1.5)
        hmp('screendump %s/standalone.ppm'%wd,0.8)
    print(serial.text[-4000:])
    open(os.path.join(wd,'standalone-serial.txt'),'w').write(serial.text)
finally:
    try: serial.close()
    except Exception: pass
    try: proc.terminate(); proc.wait(timeout=5)
    except Exception:
        try: proc.kill()
        except Exception: pass
    qlog.close()
