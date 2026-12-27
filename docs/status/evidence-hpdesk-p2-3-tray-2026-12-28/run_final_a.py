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
    g.shot('01-desktop-tray-idle')
    g.key('f11'); time.sleep(3)
    g.key('f12'); time.sleep(3)
    g.shot('02-tray-pill-running')
    g.q.click(792, 24); time.sleep(1.2)
    g.shot('03-tray-panel')
    # click Files row (row1)
    g.q.click(600, 52+48+42+21); time.sleep(1.2)
    g.shot('04-tray-focus-files')
    # close Terminal? not necessary; open control center gear
    g.q.click(944, 24); time.sleep(1.0)
    g.shot('05-cc-quick')
    g.q.click(660, 52+54+48+21); time.sleep(0.8)
    g.shot('06-cc-devices')
    g.q.click(660, 52+54+96+21); time.sleep(0.8)
    g.shot('07-cc-audio')
    g.q.click(770, 52+154+18); time.sleep(0.8)
    g.shot('08-cc-audio-muted')
    print('OK FINAL A')
finally:
    g.close()
