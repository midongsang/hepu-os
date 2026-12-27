import os, re, sys, time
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
ser = os.path.join(out, 'serial.log')
def txt():
    try: return open(ser, 'r', errors='ignore').read()
    except OSError: return ''
def wait(tok, start=0, timeout=20):
    dl = time.time() + timeout
    while time.time() < dl:
        if tok in txt()[start:]: return
        time.sleep(0.1)
    raise RuntimeError('timeout %r tail=%r' % (tok, txt()[-1000:]))
def shot(name):
    g.shot(name); print('SHOT', name, flush=True)
try:
    g.q.click(512, 400); time.sleep(2.5)
    wait('ui_scale=200%', timeout=10)
    shot('01-idle-200')
    o = len(txt()); g.q.click(868, 48); time.sleep(1.2)
    wait('topbar click=gear control_center=1 page=0', o, timeout=10)
    g.q.move(50, 300); time.sleep(0.8); shot('02-cc-quick-200')
    o = len(txt()); g.q.click(380, 346); time.sleep(1.0)
    wait('cc page=1 name=DEVICES', o, timeout=10)
    g.q.move(50, 300); time.sleep(0.8); shot('03-cc-devices-200')
    o = len(txt()); g.q.click(380, 442); time.sleep(1.0)
    wait('cc page=2 name=AUDIO', o, timeout=10)
    g.q.move(50, 300); time.sleep(0.8); shot('04-cc-audio-200')
    bad = [ln for ln in txt().splitlines() if re.search(r'PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault', ln)]
    print('ERR_COUNT', len(bad), flush=True)
    if bad: raise RuntimeError('kernel errors: %r' % bad[:3])
    print('OK CC200', flush=True)
finally:
    g.close()
