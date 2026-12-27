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
    g.shot('00-boot')
    g.q.click(512, 400); time.sleep(2.5)
    # Settings System/Battery/Input
    g.q.click(944, 24); time.sleep(0.8)
    g.q.click(660, 52+54+48+21); time.sleep(0.5)
    g.q.click(770, 52+306+18); time.sleep(3.0)
    g.q.click(787, 88); time.sleep(1.2)
    g.q.click(90, 247); time.sleep(1.0); g.shot('01-system')
    g.q.click(90, 423); time.sleep(1.0); g.shot('02-battery')
    g.q.click(90, 467); time.sleep(1.0); g.shot('03-input')
    # close Settings via Alt+F4? use title close approximate top-right after max? use f11/f12 overlays might sit above.
    print('OK P3 SETTINGS')
finally:
    g.close()
