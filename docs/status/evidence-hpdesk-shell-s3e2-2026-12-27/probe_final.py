import sys, time
sys.path.insert(0,'/tmp/s3e')
from qprobe import G
img, wd, sc = sys.argv[1], sys.argv[2], sys.argv[3]
if sc == 'offline': net = ['-nic','none']
elif sc in ('unreachable','stale'): net = ['-nic','user,model=e1000,restrict=on']
else: net = ['-nic','user,model=e1000']
names = {
 'online': ('01-desktop-en-online.png','02-sidebar-en-online.png'),
 'zh200': ('03-desktop-200zh-online.png','04-sidebar-200zh-online.png'),
 'offline': ('05-desktop-en-offline.png','06-sidebar-en-offline.png'),
 'unreachable': ('07-desktop-en-unreachable.png','08-sidebar-en-unreachable.png'),
 'stale': ('09-desktop-en-stale.png','10-sidebar-en-stale.png'),
}
g=G(img, wd, boot_wait=22.0, extra_net=net)
try:
    target = 'weather data=none state=fail' if sc in ('unreachable','stale') else ('weather data=ok state=ok' if sc in ('online','zh200') else None)
    if target:
        for i in range(15):
            time.sleep(3)
            if target in g.tail(1500): break
    else:
        time.sleep(3)
    time.sleep(1.2)
    g.shot('/tmp/s3e2/final/'+names[sc][0])
    if sc == 'zh200': g.click(844, 622)
    else: g.click(934, 688)
    time.sleep(1.4)
    g.shot('/tmp/s3e2/final/'+names[sc][1])
    with open('/tmp/s3e2/final/%s-serial-filter.txt'%sc,'w') as f:
        for line in open(g.serial, errors='replace'):
            if any(k in line for k in ('WEATHER','weather','DESK-SHELL','DHCP64','PANIC','EXCEPTION','STACK SMASH')):
                f.write(line)
    print(sc, 'done')
finally:
    g.close()
