import os, sys, time
sys.path.insert(0, '/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
orig_popen = gt.subprocess.Popen
def popen_smp2(cmd, *a, **kw):
    if isinstance(cmd, list) and cmd and 'qemu-system-x86_64' in str(cmd[0]) and '-smp' not in cmd:
        cmd = [cmd[0], '-smp', '2'] + cmd[1:]
    return orig_popen(cmd, *a, **kw)
gt.subprocess.Popen = popen_smp2
img, out, mode = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(out, exist_ok=True)
g = gt.Guest(img, out, os.environ['QEMU64'], boot_wait=12, key_delay=0.12)
try:
    if mode == 'base100':
        g.q.click(512, 400); time.sleep(2.5)
        g.shot('01-100-idle')
        g.q.click(25, 90); time.sleep(1.2)       # sidebar collapsed tab at x10..44,y50..128
        g.shot('02-100-sidebar-apps')
        g.q.click(940, 24); time.sleep(1.0)      # gear -> control center
        g.shot('03-100-cc-quick')
        g.q.click(700, 174); time.sleep(0.8)     # CC devices tab
        g.shot('04-100-cc-devices')
        g.q.click(700, 222); time.sleep(0.8)     # CC audio tab
        g.shot('05-100-cc-audio')
        g.q.click(940, 24); time.sleep(0.6)      # close CC
        g.q.click(940, 650); time.sleep(1.0)     # weather card -> sidebar weather tab
        g.shot('06-100-sidebar-weather')
    elif mode == 'custom100':
        g.q.click(512, 400); time.sleep(2.5)
        g.shot('01-custom-idle')
        g.q.click(45, 105); time.sleep(1.2)      # sidebar collapsed tab at x30..64,y64..142
        g.shot('02-custom-sidebar-apps')
        g.q.click(940, 28); time.sleep(1.0)      # gear with bar_height=40
        g.shot('03-custom-cc-quick')
        g.q.click(642, 182); time.sleep(0.8)     # CC x594,w420 -> devices tab
        g.shot('04-custom-cc-devices')
        g.q.click(642, 232); time.sleep(0.8)     # audio tab
        g.shot('05-custom-cc-audio')
        g.q.click(940, 28); time.sleep(0.6)      # close CC
        g.q.click(928, 640); time.sleep(1.0)     # weather card x848..1008,y578..708
        g.shot('06-custom-sidebar-weather')
    elif mode == 'base200':
        g.q.click(512, 400); time.sleep(2.5)
        g.shot('01-200-idle')
        g.q.click(50, 180); time.sleep(1.5)      # logical (25,90) -> sidebar open
        g.shot('02-200-sidebar-apps')
        g.q.click(840, 48); time.sleep(1.5)      # logical (420,24) gear icon -> control center
        g.shot('03-200-cc-quick')
        g.q.click(380, 350); time.sleep(1.2)     # logical devices tab
        g.shot('04-200-cc-devices')
        g.q.click(380, 446); time.sleep(1.2)     # logical audio tab
        g.shot('05-200-cc-audio')
        g.q.click(840, 48); time.sleep(0.8)      # close CC
        g.q.click(864, 560); time.sleep(1.5)     # weather card -> compact weather sidebar
        g.shot('06-200-sidebar-weather')
    print('OK', mode)
finally:
    g.close()
