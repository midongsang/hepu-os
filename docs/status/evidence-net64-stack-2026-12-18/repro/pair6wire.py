import os,sys,time,subprocess
sys.path.insert(0,'/home/user/Doubao/chats/38452875115179010/hepu-os/tools/regress')
import gate64
R='/home/user/Doubao/chats/38452875115179010'
os.environ['LD_LIBRARY_PATH']=R+'/.toolchain/pkg/root2/lib/x86_64-linux-gnu:'+R+'/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu'
os.environ['QEMU_MODULE_DIR']=R+'/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu'
Q=os.environ['QEMU64']; DD=R+'/.toolchain/pkg/datadir'
img='/home/user/hepu-cache/m2f1.img'
port=45679
logs=[open('/tmp/w6a.log','wb'),open('/tmp/w6b.log','wb')]
sc=[]; ps=[]
for tag,net,mon,mac in [('a','listen=127.0.0.1:%d'%port,'/tmp/w6a.mon','52:54:00:aa:bb:01'),
                        ('b','connect=127.0.0.1:%d'%port,'/tmp/w6b.mon','52:54:00:aa:bb:02')]:
    s='/tmp/w6%s.ser'%tag
    if os.path.exists(s): os.unlink(s)
    cmd=[Q,'-L',DD,'-rtc','base=localtime','-drive','format=raw,file=%s,file.locking=off,snapshot=on'%img,
         '-m','1024','-smp','1','-display','none','-vga','std','-monitor','unix:%s,server=on,wait=off'%mon,
         '-serial','unix:%s,server=on,wait=on'%s,'-netdev','socket,id=n1,%s'%net,
         '-device','e1000,netdev=n1,mac=%s'%mac]
    p=subprocess.Popen(cmd,stdout=logs[-1] if tag=='b' else logs[0],stderr=subprocess.STDOUT,env=os.environ.copy())
    ps.append(p); sc.append(s); time.sleep(0.5)
sers=[]
try:
    for s in sc: sers.append(gate64.Serial(s))
    t0=time.time()
    while time.time()-t0<35:
        for ss in sers: ss.send('\r')
        time.sleep(0.1)
        if all('[INIT] serial shell (pre-desktop) entered' in ss.text for ss in sers): break
    for ss in sers: ss.wait_for(gate64.PROMPT,6)
    time.sleep(1.0)
    ma=sers[0].mark(); mb=sers[1].mark()
    sers[1].send('exec /bin/net6_wire_srv64.elf\r')
    time.sleep(1.0)
    sers[0].send('exec /bin/net6_wire_cli64.elf\r')
    end=time.time()+40
    while time.time()<end:
        if gate64.PROMPT in sers[0].since(ma) and gate64.PROMPT in sers[1].since(mb): break
        time.sleep(0.1)
    print('===== SERVER (B) =====')
    print(sers[1].since(mb))
    print('===== CLIENT (A) =====')
    print(sers[0].since(ma))
    open('/tmp/w6a.txt','w').write(sers[0].text); open('/tmp/w6b.txt','w').write(sers[1].text)
finally:
    for ss in sers:
        try: ss.close()
        except: pass
    for p in ps: p.kill(); p.wait()
