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
    g.q.click(944, 24); time.sleep(0.8)
    g.q.click(660, 52+54+48+21); time.sleep(0.5)
    g.q.click(770, 52+306+18); time.sleep(3.0)
    g.q.click(787, 88); time.sleep(1.2)  # maximize settings
    g.q.click(90, 203); time.sleep(1.0)  # PANELS nav
    g.shot('01-panels-12rows')
    g.q.click(963, 398); time.sleep(1.5) # CONTROL CENTER off
    g.shot('02-cc-off')
    g.q.click(963, 364); time.sleep(1.5) # DYNAMIC ISLAND off
    g.shot('03-island-cc-off')
    g.q.click(963, 398); time.sleep(0.8) # CC back on
    g.q.click(963, 364); time.sleep(1.2) # island back on
    g.shot('04-back-on')
    g.q.click(90, 335); time.sleep(1.0)  # DISPLAY nav
    g.shot('05-display-auto')
    g.q.click(702, 447); time.sleep(1.2) # AUTO
    g.shot('06-display-auto-clicked')
    g.q.click(894, 447); time.sleep(3.0) # 150%
    g.shot('07-scale150')
    print('OK B2')
finally:
    g.close()
