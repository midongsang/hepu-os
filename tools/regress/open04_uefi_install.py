import os, sys, time, socket, subprocess, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate64 as g
ROOT=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CHAT=os.path.dirname(ROOT)
src=sys.argv[1]; dst=sys.argv[2]; wd=sys.argv[3]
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
 '-drive','if=ide,index=0,media=disk,format=raw,file=%s,file.locking=off'%src,
 '-drive','if=ide,index=1,media=disk,format=raw,file=%s,file.locking=off'%dst,
 '-monitor','unix:%s,server=on,wait=off'%mon,
 '-serial','unix:%s,server=on,wait=on'%sock,'-net','none']
proc=subprocess.Popen(cmd,stdout=qlog,stderr=qlog,env=os.environ.copy())
def hmp(command, wait=0.15):
    try:
        ms=socket.socket(socket.AF_UNIX); ms.settimeout(0.5); ms.connect(mon)
        ms.recv(65536); ms.sendall((command+'\n').encode()); time.sleep(wait); ms.close()
    except Exception: pass
serial=None
try:
    serial=g.Serial(sock)
    # HepuBoot UEFI 菜单默认可能记忆为保护模式(文本)；在倒计时内送 '1' 选 64 位图形模式。
    for _ in range(20):
        hmp('sendkey 1',0.12); time.sleep(0.25)
    deadline=time.time()+60
    while time.time()<deadline:
        serial.send('\r'); time.sleep(0.08)
        if '[INIT] serial shell (pre-desktop) entered' in serial.text: break
    if '[INIT] serial shell (pre-desktop) entered' not in serial.text:
        # UEFI 固件串口输出会把进入标记冲掉; 只要出现内核 shell 提示符就继续。
        if not serial.wait_for(g.PROMPT,10):
            print('NO_SHELL'); print(serial.text[-4000:]); sys.exit(2)
    serial.wait_for(g.PROMPT,5); serial.drain(quiet=0.5)
    serial.send(' exec /bin/install64.elf\r')
    start=time.time(); done=False; last=0
    while time.time()-start < 3000:
        time.sleep(0.5)
        if time.time()-last>20:
            print('progress %.0fs target=%s'%(time.time()-start, os.path.getsize(dst)), flush=True); last=time.time()
        if '安装完成，即将重启' in serial.text:
            done=True; time.sleep(3); break
        if '安装失败' in serial.text or 'ERROR: 目标' in serial.text:
            break
        if proc.poll() is not None:
            break
    print('INSTALL_DONE=',done,'elapsed=%.1f'%(time.time()-start),'qemu_rc=',proc.poll())
    print(serial.text[-5000:])
    open(os.path.join(wd,'install-serial.txt'),'w').write(serial.text)
finally:
    try: serial.close()
    except Exception: pass
    try: proc.terminate(); proc.wait(timeout=5)
    except Exception:
        try: proc.kill()
        except Exception: pass
    qlog.close()
