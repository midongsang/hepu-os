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
    g.q.click(130, 24); time.sleep(1.0)
    g.q.click(472, 273); time.sleep(2.0)
    g.shot('00-100-float')
    g.key('f9'); time.sleep(1.5)
    g.key('f9'); time.sleep(2.5)
    g.shot('01-100-tile3-processes')
    g.q.click(800, 392); time.sleep(0.6)
    g.key('2'); time.sleep(0.8)
    g.shot('02-100-devices-top')
    g.key('s'); time.sleep(0.5)
    g.shot('03-100-devices-scroll')
    g.key('1'); time.sleep(0.5)
    g.key('p'); time.sleep(0.5)
    g.type_text('105'); time.sleep(0.4)
    g.key('enter'); time.sleep(0.8)
    g.shot('04-100-confirm-pid')
    g.q.click(820, 613); time.sleep(0.5)
    print('OK TASKS_100')
finally:
    g.close()
