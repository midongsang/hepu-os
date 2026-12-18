import os,sys,time,subprocess,socket,struct
sys.path.insert(0,'/home/user/Doubao/chats/38452875115179010/hepu-os/tools/regress')
import gate64
R='/home/user/Doubao/chats/38452875115179010'
os.environ['LD_LIBRARY_PATH']=R+'/.toolchain/pkg/root2/lib/x86_64-linux-gnu:'+R+'/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu'
os.environ['QEMU_MODULE_DIR']=R+'/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu'
Q=os.environ['QEMU64']; DD=R+'/.toolchain/pkg/datadir'
img='/home/user/hepu-cache/m2f1.img'
port=45601; lport=45602
sock=gate64.short_sock('ser'); mon=gate64.short_sock('mon')
sock='/tmp/ra6.ser'
if os.path.exists(sock): os.unlink(sock)
log=open('/tmp/ra6_qemu.log','wb')
# bind host UDP before QEMU binds its localaddr
hs=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
hs.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
hs.bind(('127.0.0.1',port)); hs.settimeout(0.2)
cmd=[Q,'-L',DD,'-rtc','base=localtime','-drive','format=raw,file=%s,file.locking=off,snapshot=on'%img,
     '-m','1024','-smp','1','-display','none','-vga','std','-monitor','unix:%s,server=on,wait=off'%mon,
     '-serial','unix:%s,server=on,wait=on'%sock,
     '-netdev','socket,id=n1,udp=127.0.0.1:%d,localaddr=127.0.0.1:%d'%(port,lport),
     '-device','e1000,netdev=n1,mac=52:54:00:aa:bb:01']
p=subprocess.Popen(cmd,stdout=log,stderr=subprocess.STDOUT,env=os.environ.copy())
s=None
def csum(data):
    if len(data)%2: data+=b'\0'
    s=0
    for i in range(0,len(data),2): s+=(data[i]<<8)|data[i+1]
    while s>>16: s=(s&0xffff)+(s>>16)
    return (~s)&0xffff
def ra_frame(dst_mac, src_ip, dst_ip, prefix, flags=0xC0):
    rmac=bytes.fromhex('525400aabbfe')
    ra=bytearray(16)
    ra[0]=134; ra[1]=0; ra[4]=64; ra[5]=0
    struct.pack_into('>H',ra,6,1800)
    # SLLA opt
    opt=bytes([1,1])+rmac
    # PIO
    pio=bytes([3,4,64,flags])+struct.pack('>II',86400,14400)+b'\0\0\0\0'+prefix
    ra=bytes(ra)+opt+pio
    pseudo=src_ip+dst_ip+struct.pack('>I',len(ra))+b'\0\0\0'+bytes([58])
    ck=csum(pseudo+ra)
    ra=ra[:2]+struct.pack('>H',ck)+ra[4:]
    ip6=bytes([0x60,0,0,0])+struct.pack('>H',len(ra))+bytes([58,255])+src_ip+dst_ip
    fr=dst_mac+rmac+b'\x86\xdd'+ip6+ra
    return fr
try:
    s=gate64.Serial(sock)
    t0=time.time()
    while time.time()-t0<35:
        s.send('\r'); time.sleep(0.1)
        if '[INIT] serial shell (pre-desktop) entered' in s.text: break
    print('entered', '[INIT] serial shell (pre-desktop) entered' in s.text)
    s.wait_for(gate64.PROMPT,6); time.sleep(1.5)
    def cmd(c,timeout=8):
        m=s.mark(); s.send(c+'\r'); end=time.time()+timeout
        while time.time()<end:
            if gate64.PROMPT in s.since(m): break
            time.sleep(0.05)
        out=s.since(m); print('===CMD',c,'===\n'+out); return out
    def drain():
        frames=[]
        while True:
            try:
                d,a=hs.recvfrom(4096); frames.append(d)
            except socket.timeout: break
        return frames
    frames=drain()
    print('frames from guest before RA:',len(frames))
    for f in frames[:10]:
        if len(f)>=54 and f[12:14]==b'\x86\xdd':
            nx=f[20]; print(' guest ipv6 next=',nx,'dst=',f[38:54].hex())
    cmd('ipv6')
    # 1) unicast RA to guest link-local
    gll=bytes.fromhex('fe80000000000000505400fffeaabb01')
    rll=bytes.fromhex('fe80000000000000505400fffeaabbfe')
    gmac=bytes.fromhex('525400aabb01')
    f1=ra_frame(gmac,rll,gll,socket.inet_pton(socket.AF_INET6,'2001:db8:1::'))
    hs.sendto(f1,('127.0.0.1',lport)); time.sleep(0.5)
    cmd('ipv6')
    # 2) multicast RA to ff02::1 with second prefix
    allnodes=bytes.fromhex('ff020000000000000000000000000001')
    f2=ra_frame(bytes.fromhex('333300000001'),rll,allnodes,socket.inet_pton(socket.AF_INET6,'2001:db8:2::'))
    hs.sendto(f2,('127.0.0.1',lport)); time.sleep(0.5)
    cmd('ipv6')
    open('/tmp/ra6.txt','w').write(s.text)
finally:
    hs.close()
    if s: s.close()
    p.kill(); p.wait()
