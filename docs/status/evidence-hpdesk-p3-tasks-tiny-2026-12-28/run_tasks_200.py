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
    g.key('f11'); time.sleep(2.0)
    g.key('f12'); time.sleep(2.0)
    g.q.click(270, 48); time.sleep(1.0)
    g.q.click(622, 340); time.sleep(2.0)
    g.key('f9'); time.sleep(1.8)
    g.key('f9'); time.sleep(2.5)
    g.shot('01-200-tile3-processes')
    g.q.click(850, 398); time.sleep(0.5)
    g.key('2'); time.sleep(0.8)
    g.shot('02-200-tile3-devices-top')
    g.key('s'); time.sleep(0.6)
    g.shot('03-200-tile3-devices-scroll')
    g.key('1'); time.sleep(0.6)
    for _ in range(3):
        g.key('s'); time.sleep(0.25)
    g.shot('04-200-tile3-row-selected')
    g.key('k'); time.sleep(0.8)
    g.shot('05-200-tile3-confirm-row')
    g.q.click(775, 626); time.sleep(0.5)
    g.shot('06-200-tile3-cancelled-status')
    g.key('p'); time.sleep(0.6)
    g.shot('07-200-tile3-pid-input')
    g.type_text('105'); time.sleep(0.5)
    g.shot('08-200-tile3-pid-typed')
    g.key('enter'); time.sleep(0.8)
    g.shot('09-200-tile3-confirm-pid')
    g.q.click(775, 626); time.sleep(0.5)
    g.shot('10-200-tile3-pid-cancelled-status')
    print('OK TASKS_200')
finally:
    g.close()
