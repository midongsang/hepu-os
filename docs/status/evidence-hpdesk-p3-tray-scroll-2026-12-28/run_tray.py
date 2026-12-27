import os, re, sys, time
sys.path.insert(0, '/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
orig = gt.subprocess.Popen
def popen_smp2(cmd, *a, **kw):
    if isinstance(cmd, list) and cmd and 'qemu-system-x86_64' in str(cmd[0]) and '-smp' not in cmd:
        cmd = [cmd[0], '-smp', '2'] + cmd[1:]
    return orig(cmd, *a, **kw)
gt.subprocess.Popen = popen_smp2
img, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
g = gt.Guest(img, out, os.environ['QEMU64'], boot_wait=12, key_delay=0.12)
ser = os.path.join(out, 'serial.log')
def txt():
    try:
        return open(ser, 'r', errors='ignore').read()
    except OSError:
        return ''
def count(tok):
    return txt().count(tok)
def wait(tok, start=0, timeout=20, n=1):
    dl = time.time() + timeout
    while time.time() < dl:
        t = txt()
        if t[start:].count(tok) >= n:
            return t
        time.sleep(0.1)
    raise RuntimeError('timeout waiting %r x%d from %d tail=%r' % (tok, n, start, txt()[-1400:]))
def wait_count(tok, before, timeout=25):
    dl = time.time() + timeout
    while time.time() < dl:
        if count(tok) > before:
            return
        time.sleep(0.1)
    raise RuntimeError('timeout count %r > %d tail=%r' % (tok, before, txt()[-1400:]))
def shot(name):
    g.shot(name); print('SHOT', name, flush=True)
def launch_ext(letter):
    idn = 'tray' + letter.lower()
    before_ready = count('[HELLO-GUI] READY')
    g.q.click(130, 24); time.sleep(0.9)
    g.type_text(idn); time.sleep(0.45)
    g.key('enter')
    wait('external app clicked id=%s' % idn, timeout=10)
    wait_count('[HELLO-GUI] READY pid=', before_ready, timeout=25)
    time.sleep(0.45)
    m = re.findall(r'\[DESK-SHELL\] CONNECT .*?win=(\d+).*?count=(\d+) ws=(\d+)', txt())
    print('LAUNCH', letter, idn, 'wins=%s' % (str(m[-1]) if m else None), flush=True)
    if not m: raise RuntimeError('no CONNECT after launch')
    return int(m[-1][0]), int(m[-1][2])
def switch_ws(combo, frm, to):
    for attempt in range(5):
        o = len(txt())
        g.hmp.cmd('sendkey %s' % combo)
        dl = time.time() + 2.5
        while time.time() < dl:
            if ('workspace switch from=%d to=%d' % (frm, to)) in txt()[o:]:
                time.sleep(0.5)
                print('SWITCH', combo, frm, '->', to, 'attempt', attempt + 1, flush=True)
                return
            time.sleep(0.08)
    raise RuntimeError('workspace switch %s %d->%d failed; tail=%r' % (combo, frm, to, txt()[-800:]))
def wheel(button, n=1, x=644, y=300):
    g.q.move(x, y); time.sleep(0.15)
    for _ in range(n):
        g.q.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': True, 'button': button}}])
        time.sleep(0.08)
        g.q.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': False, 'button': button}}])
        time.sleep(0.5)
try:
    g.q.click(512, 400); time.sleep(3.0)
    if 'registry apps=14' not in txt():
        wait('registry apps=14', timeout=10)
    # 2 windows on workspace 2 (ws=1)
    switch_ws('ctrl-2', 0, 1)
    wm, _ = launch_ext('M')
    wn, _ = launch_ext('N')
    # 12 windows on workspace 1 (ws=0)
    switch_ws('ctrl-1', 1, 0)
    wins = {}
    for L in 'ABCDEFGHIJKL':
        wid, ws = launch_ext(L)
        wins[L] = (wid, ws)
    # sanity: 14 running windows
    total_conn = len(re.findall(r'\[DESK-SHELL\] CONNECT .*?win=\d+', txt()))
    print('CONNECTS total=%d' % total_conn, flush=True)
    if total_conn != 14:
        raise RuntimeError('expected 14 CONNECTs got %d' % total_conn)
    time.sleep(1.0)
    shot('01-desktop-14-windows')
    # open tray pill
    o = len(txt())
    g.q.click(760, 24); time.sleep(1.0)
    wait('topbar click=tray open=1 running=14', o, timeout=10)
    time.sleep(0.8)
    shot('02-tray-top-1-12-of-14')
    # wheel down -> scroll 1
    o = len(txt()); wheel('wheel-down', 1)
    wait('tray wheel delta=-1 scroll=1', o, timeout=10)
    time.sleep(0.6); shot('03-tray-wheel-scroll-1')
    # wheel down -> scroll 2 (max)
    o = len(txt()); wheel('wheel-down', 1)
    wait('tray wheel delta=-1 scroll=2', o, timeout=10)
    time.sleep(0.6); shot('04-tray-wheel-scroll-2-of-14')
    # extra wheel down clamps at 2
    o = len(txt()); wheel('wheel-down', 1)
    wait('tray wheel delta=-1 scroll=2', o, timeout=10)
    # click bottom row k=11 (ws1 window M win_id wm) while scroll=2
    # panel x=464..824, row y = 50+48+11*42 .. +36 => click (644, 578)
    o = len(txt())
    g.q.click(644, 578); time.sleep(1.2)
    t = wait('tray focus win=%d title=HELLO-GUI ws=1' % wm, o, timeout=10)
    if 'workspace switch from=0 to=1' not in t[o:]:
        raise RuntimeError('expected cross-workspace switch in %r' % t[o:])
    print('CROSS_WS_FOCUS win=%d ws=1 ok' % wm, flush=True)
    time.sleep(1.0)
    shot('05-tray-focus-cross-ws1-raised')
    # back to workspace 1 (ws=0), reopen tray (scroll should reset 0)
    switch_ws('ctrl-1', 1, 0)
    o = len(txt())
    g.q.click(760, 24); time.sleep(1.0)
    wait('topbar click=tray open=1 running=14', o, timeout=10)
    time.sleep(0.7); shot('06-tray-reopen-reset-top')
    # keyboard scrolling test: down -> 1, down -> 2, down clamp 2, up -> 1, up -> 0, up clamp 0
    for expect in (1, 2):
        o = len(txt()); g.key('down'); wait('tray key scroll=%d' % expect, o, timeout=10)
    o = len(txt()); g.key('down'); wait('tray key scroll=2', o, timeout=10)
    time.sleep(0.5); shot('07-tray-key-scroll-2')
    for expect in (1, 0):
        o = len(txt()); g.key('up'); wait('tray key scroll=%d' % expect, o, timeout=10)
    o = len(txt()); g.key('up'); wait('tray key scroll=0', o, timeout=10)
    # ESC close
    o = len(txt()); g.key('escape')
    wait('overlay close key=ESC', o, timeout=10)
    time.sleep(0.8); shot('08-tray-esc-closed')
    # final error scan
    bad = [ln for ln in txt().splitlines() if re.search(r'PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault', ln)]
    print('ERR_COUNT', len(bad), flush=True)
    if bad: raise RuntimeError('kernel errors: %r' % bad[:3])
    print('OK TRAY', flush=True)
finally:
    g.close()
