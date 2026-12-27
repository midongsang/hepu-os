import os, sys, time
REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '../../..'))
sys.path.insert(0, os.path.join(REPO, 'tools'))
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
ser = os.path.join(out, 'serial.log')
def off():
    try: return os.path.getsize(ser)
    except OSError: return 0
def wait_new(token, start, timeout=15.0):
    dl = time.time() + timeout
    while time.time() < dl:
        try:
            with open(ser, 'r', errors='ignore') as f:
                f.seek(start); t = f.read()
        except OSError:
            t = ''
        if token in t:
            time.sleep(0.35)
            return True
        time.sleep(0.1)
    print('WARN timeout waiting', token, 'from', start)
    return False
try:
    if mode == 'base100':
        ix, iy, inx, iny, outx, outy = 512, 24, 512, 70, 300, 300
    elif mode == 'base200':
        ix, iy, inx, iny, outx, outy = 512, 48, 512, 140, 200, 500
    elif mode == 'custom100':
        ix, iy, inx, iny, outx, outy = 512, 28, 512, 80, 300, 300
    else:
        raise SystemExit('unknown mode ' + mode)
    g.q.click(512, 400); time.sleep(2.5)
    g.shot('01-idle')
    o = off(); g.q.click(ix, iy)                 # click topbar clock island -> expand
    wait_new('island t=100 target=100', o)
    g.shot('02-expanded')
    time.sleep(2.0)                              # let island live stats settle
    g.shot('03-expanded-live')
    o = off(); g.q.click(inx, iny)               # click inside expanded island -> collapse
    wait_new('island t=0 target=0', o)
    g.shot('04-collapsed-click')
    o = off(); g.q.click(ix, iy)                 # expand again
    wait_new('island t=100 target=100', o)
    o = off(); g.q.click(outx, outy)             # click outside -> collapse
    wait_new('island t=0 target=0', o)
    g.shot('05-collapsed-outside')
    o = off(); g.q.click(ix, iy)                 # expand again
    wait_new('island t=100 target=100', o)
    o = off(); g.key('esc')                      # ESC -> collapse
    wait_new('island t=0 target=0', o)
    g.shot('06-collapsed-esc')
    o = off(); g.q.click(ix, iy)                 # reopen after ESC
    wait_new('island t=100 target=100', o)
    g.shot('07-expanded-again')
    print('OK', mode)
finally:
    g.close()
