import os, sys, time
sys.path.insert(0, '/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
orig_popen = gt.subprocess.Popen
def popen_smp2(cmd, *a, **kw):
    if isinstance(cmd, list) and cmd and 'qemu-system-x86_64' in str(cmd[0]) and '-smp' not in cmd:
        cmd = [cmd[0], '-smp', '2'] + cmd[1:]
    return orig_popen(cmd, *a, **kw)
gt.subprocess.Popen = popen_smp2
img, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
g = gt.Guest(img, out, os.environ['QEMU64'], boot_wait=12, key_delay=0.12)
try:
    g.q.click(512, 400); time.sleep(2.5)
    g.key('f12'); time.sleep(2.0)
    g.q.click(270, 48); time.sleep(1.0)
    g.q.click(622, 340); time.sleep(2.0)
    g.key('f9'); time.sleep(1.5)
    g.key('f9'); time.sleep(2.5)
    g.shot('01-200-2w-tasks-tall')
    g.q.click(800, 120); time.sleep(0.5)
    g.key('2'); time.sleep(0.8)
    g.shot('02-200-2w-tasks-devices')
    print('OK TINY_TALL')
finally:
    g.close()
