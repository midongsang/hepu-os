import os, re, sys, time
sys.path.insert(0, '/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
orig_popen = gt.subprocess.Popen
def popen_smp2(cmd, *a, **kw):
    if isinstance(cmd, list) and cmd and 'qemu-system-x86_64' in str(cmd[0]) and '-smp' not in cmd:
        cmd = [cmd[0], '-smp', '2'] + cmd[1:]
    return orig_popen(cmd, *a, **kw)
gt.subprocess.Popen = popen_smp2

img, out, mode = sys.argv[1], sys.argv[2], sys.argv[3]
scale = 2 if mode == '200' else 1
os.makedirs(out, exist_ok=True)
g = gt.Guest(img, out, os.environ['QEMU64'], boot_wait=12, key_delay=0.12)
ser = os.path.join(out, 'serial.log')

def text_all():
    try:
        return open(ser, 'r', errors='ignore').read()
    except OSError:
        return ''
def off():
    try: return os.path.getsize(ser)
    except OSError: return 0
def wait_new(token, start, timeout=15.0):
    dl = time.time() + timeout
    while time.time() < dl:
        with open(ser, 'r', errors='ignore') as f:
            f.seek(start)
            t = f.read()
        if token in t:
            time.sleep(0.35)
            return t
        time.sleep(0.08)
    raise RuntimeError('timeout waiting %r from %d; tail=%r' % (token, start, text_all()[-1200:]))

def shot(name):
    g.shot(name)
    print('SHOT', name, flush=True)

def last_win():
    t = text_all()
    ms = re.findall(r'\[DESK-SHELL\] CONNECT .*?win=(\d+) .*?size=(\d+)x(\d+) .*?at=(-?\d+),(-?\d+)', t)
    if not ms:
        raise RuntimeError('no CONNECT yet')
    wid, w, h, x, y = map(int, ms[-1])
    return dict(win=wid, w=w, h=h, x=x, y=y)

def close_latest(expect_title=None):
    iw = last_win()
    x = (iw['x'] + iw['w'] - 16) * scale
    y = (iw['y'] + 14) * scale
    o = off(); g.q.click(x, y)
    wait_new('[DESK-SHELL] CLOSE', o, 8)
    time.sleep(0.8)

def launcher_open():
    g.q.click(130 * scale, 24 * scale)
    time.sleep(0.8)

def launch_via_search(name, title, expect=None):
    o = off()
    launcher_open()
    g.type_text(name)
    time.sleep(0.45)
    g.key('enter')
    t = wait_new('layout app=%s ' % title, o, 12)
    if expect and expect not in t:
        raise RuntimeError('expected %r in %r' % (expect, t[-800:]))
    time.sleep(2.0)
    m = re.search(r'\[DESK-SHELL\] layout app=%s .*?$' % re.escape(title), text_all(), re.M)
    print('APP', title, m.group(0) if m else '(no layout)', flush=True)

def drag(x1, y1, x2, y2, steps=5):
    g.q.move(x1, y1); time.sleep(0.15)
    g.q.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': True, 'button': 'left'}}])
    time.sleep(0.2)
    for i in range(1, steps + 1):
        g.q.move(int(x1 + (x2 - x1) * i / steps), int(y1 + (y2 - y1) * i / steps))
        time.sleep(0.08)
    time.sleep(0.15)
    g.q.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': False, 'button': 'left'}}])
    time.sleep(0.45)

try:
    g.q.click(512, 400)
    time.sleep(2.5)
    if mode == '100':
        # 1) app spec/dock/launcher order is initialized by main
        if '[DESK-SHELL] app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7' not in text_all():
            raise RuntimeError('app spec init log missing or wrong')
        shot('01-100-idle')
        # 2) sidebar order (same derivation as launcher)
        g.q.click(25, 90); time.sleep(1.0)
        shot('02-100-sidebar-order')
        g.q.click(25, 90); time.sleep(0.7)
        # 3) launcher grid order + direct tile click: col2 row0 must be Settings now (idx=3)
        o = off(); launcher_open()
        shot('03-100-launcher-order')
        g.q.click(472, 273)  # row0 col2 -> Settings after rank reorder
        t = wait_new('layout app=SETTINGS ', o, 12)
        if 'launcher click launch idx=3 name=Settings' not in t:
            raise RuntimeError('launcher col2 row0 did not map to Settings: %r' % t[-1000:])
        time.sleep(2.0)
        shot('04-100-settings-600x560')
        # F8 must be denied for Settings (fullscreen_modes=0)
        o = off(); g.key('f8')
        t = wait_new('fullscreen denied', o, 5)
        if 'app=SETTINGS' not in t or 'reason=no-fullscreen-cap' not in t:
            raise RuntimeError('Settings F8 denial missing: %r' % t[-600:])
        shot('05-100-settings-f8-denied')
        m = re.search(r'layout app=SETTINGS .*?win=(\d+) .*?actual=(\d+)x(\d+)', text_all())
        print('CHECK settings actual', m.groups() if m else None)
        if not m or m.group(2) != '600' or m.group(3) != '560':
            raise RuntimeError('Settings default not 600x560')
        close_latest()
        # 4) launcher row1 col0 must now be Tasks (idx=2)
        o = off(); launcher_open(); g.q.click(318, 365)
        t = wait_new('layout app=TASKS ', o, 12)
        if 'launcher click launch idx=2 name=Tasks' not in t:
            raise RuntimeError('launcher row1 col0 did not map to Tasks: %r' % t[-1000:])
        time.sleep(1.8)
        shot('06-100-tasks-680x480')
        # maximize button -> MAX, restore
        iw = last_win()
        o = off(); g.q.click(iw['x'] + iw['w'] - 40, iw['y'] + 14)
        t = wait_new('maximize win=', o, 5)
        if 'on=1' not in t:
            raise RuntimeError('maximize on=1 missing')
        time.sleep(1.2)
        shot('07-100-tasks-maximized')
        sm = re.search(r'snap win=\d+ mode=MAX x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)', t)
        mx, my, mw, mh = map(int, sm.groups())
        o = off(); g.q.click(mx + mw - 40, my + 14)
        t = wait_new('maximize win=', o, 5)
        if 'on=0' not in t:
            raise RuntimeError('maximize on=0 missing')
        close_latest()
        # 5) Calculator: default 340x440 + drag corner below min -> 300x440
        launch_via_search('calculator', 'CALCULATOR')
        shot('08-100-calculator-340x440')
        iw = last_win()
        if iw['w'] != 340 or iw['h'] != 440:
            raise RuntimeError('Calculator default wrong: %r' % iw)
        o = off()
        drag(iw['x'] + iw['w'] - 2, iw['y'] + iw['h'] + 28 - 3,
             iw['x'] + 120, iw['y'] + 170)
        t = wait_new('resize end', o, 6)
        rm = re.search(r'resize end win=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)', t)
        rx, ry, rw, rh = map(int, rm.groups())
        print('RESIZE calc', rx, ry, rw, rh)
        if rw != 300 or rh != 380:
            raise RuntimeError('Calculator min clamp failed: %dx%d' % (rw, rh))
        shot('09-100-calculator-min-300x380')
        o = off(); g.key('f8')
        t = wait_new('fullscreen denied', o, 5)
        if 'app=CALCULATOR' not in t:
            raise RuntimeError('Calculator F8 denial missing')
        # close resized calc
        o = off(); g.q.click(rx + rw - 16, ry + 14)
        wait_new('[DESK-SHELL] CLOSE', o, 8); time.sleep(0.8)
        # 6) Terminal: default 720x460, F8 allowed, cancel, drag min -> 480x300
        launch_via_search('terminal', 'TERMINAL')
        time.sleep(0.6)
        shot('10-100-terminal-720x460')
        o = off(); g.key('f8')
        t = wait_new('fullscreen win=', o, 5)
        if 'on=1' not in t:
            raise RuntimeError('Terminal fullscreen on=1 missing')
        time.sleep(0.8)
        shot('11-100-terminal-fullscreen')
        o = off(); g.key('f8')
        t = wait_new('fullscreen win=', o, 5)
        if 'on=0' not in t:
            raise RuntimeError('Terminal fullscreen exit missing')
        time.sleep(0.7)
        iw = last_win()
        o = off()
        drag(iw['x'] + iw['w'] - 2, iw['y'] + iw['h'] + 28 - 3,
             iw['x'] + 80, iw['y'] + 120)
        t = wait_new('resize end', o, 6)
        rm = re.search(r'resize end win=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+)', t)
        rx, ry, rw, rh = map(int, rm.groups())
        print('RESIZE term', rx, ry, rw, rh)
        if rw != 480 or rh != 300:
            raise RuntimeError('Terminal min clamp failed: %dx%d' % (rw, rh))
        shot('12-100-terminal-min-480x300')
        o = off(); g.q.click(rx + rw - 16, ry + 14)
        wait_new('[DESK-SHELL] CLOSE', o, 8); time.sleep(0.8)
        # 7) remaining builtin defaults
        remaining = [
            ('editor', 'EDITOR', '13-100-editor-820x560', 820, 560),
            ('files', 'FILES', '14-100-files-780x500', 780, 500),
            ('notes', 'NOTES', '15-100-notes-560x460', 560, 460),
            ('about', 'ABOUT', '16-100-about-620x440', 620, 440),
            ('system', 'SYSTEM TOOLS', '17-100-systools-760x500', 760, 500),
        ]
        for q, title, fn, ew, eh in remaining:
            launch_via_search(q, title)
            iw = last_win()
            if iw['w'] != ew or iw['h'] != eh:
                raise RuntimeError('%s default wrong %r expected %dx%d' % (title, iw, ew, eh))
            shot(fn)
            close_latest()
        # 8) Dock hover order (labels/icons order same as dock_order)
        g.q.move(512, 745); time.sleep(1.0)
        shot('18-100-dock-order')
        g.q.move(512, 400); time.sleep(0.4)
        print('OK 100', flush=True)
    elif mode == '200':
        if '[DESK-SHELL] app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7' not in text_all():
            raise RuntimeError('app spec init missing at 200')
        shot('01-200-idle')
        g.q.click(50, 180); time.sleep(1.2)
        shot('02-200-sidebar-order')
        g.q.click(50,180); time.sleep(0.8)
        o = off(); launcher_open()
        shot('03-200-launcher-order')
        # launch Settings through search then verify screen-clamped layout + F8 deny
        g.type_text('settings'); time.sleep(0.5); g.key('enter')
        t = wait_new('layout app=SETTINGS ', o, 12); time.sleep(2.0)
        m = re.search(r'layout app=SETTINGS .*?min=(\d+)x(\d+) actual=(\d+)x(\d+)', text_all())
        print('200 settings', m.groups() if m else None)
        if not m or int(m.group(3)) > 488 or int(m.group(4)) > 258:
            raise RuntimeError('200 Settings layout overflow')
        shot('04-200-settings-compact')
        o = off(); g.key('f8')
        t = wait_new('fullscreen denied', o, 5)
        if 'app=SETTINGS' not in t: raise RuntimeError('200 Settings F8 not denied')
        shot('05-200-settings-f8-denied')
        close_latest()
        # all other builtins at 200 must clamp within logical screen, no crash
        apps = [
            ('terminal', 'TERMINAL', '06-200-terminal', 488, 258),
            ('tasks', 'TASKS', '07-200-tasks', 488, 258),
            ('editor', 'EDITOR', '08-200-editor', 488, 258),
            ('files', 'FILES', '09-200-files', 488, 258),
            ('notes', 'NOTES', '10-200-notes', 488, 258),
            ('calculator', 'CALCULATOR', '11-200-calculator', 488, 258),
            ('about', 'ABOUT', '12-200-about', 488, 258),
            ('system', 'SYSTEM TOOLS', '13-200-systools', 488, 258),
        ]
        for q, title, fn, maxw, maxh in apps:
            launch_via_search(q, title)
            iw = last_win()
            if iw['w'] > maxw or iw['h'] > maxh:
                raise RuntimeError('%s 200 overflow %r' % (title, iw))
            lm = re.search(r'layout app=%s .*?min=(\d+)x(\d+) actual=(\d+)x(\d+)' % re.escape(title), text_all())
            print('200 layout', title, lm.groups() if lm else None, flush=True)
            shot(fn)
            if title == 'TERMINAL':
                o = off(); g.key('f8')
                t = wait_new('fullscreen win=', o, 5)
                if 'on=1' not in t: raise RuntimeError('200 Terminal F8 not allowed')
                time.sleep(0.8)
                shot('06b-200-terminal-fullscreen')
                o = off(); g.key('f8'); wait_new('fullscreen win=', o, 5); time.sleep(0.6)
            close_latest()
        print('OK 200', flush=True)
    else:
        raise SystemExit('unknown mode')
finally:
    g.close()
