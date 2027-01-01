#include "/home/user/Doubao/chats/38462344005044482/hepu-os/user/ulib.h"
static void out(const char *s){int n=0;while(s[n])n++;if(n)write(1,s,n);}
static void out_num(long v){char b[32];int i=0;if(v<0){out("-");v=-v;}if(!v)b[i++]='0';while(v>0){b[i++]=(char)('0'+v%10);v/=10;}while(i>0)write(1,&b[--i],1);}
static void out_hex(uint64_t v){const char*h="0123456789abcdef";char b[16];for(int i=15;i>=0;i--){b[i]=h[v&15];v>>=4;}write(1,b,16);}
static unsigned char g_buf[65536];
static uint64_t fnv_update(uint64_t h,const unsigned char*p,long n){for(long i=0;i<n;i++){h^=p[i];h*=1099511628211ULL;}return h;}
static long read_all_hash(const char *path,long chunk,uint64_t *hash,long *total){
    int fd=open(path,0); if(fd<0)return -1; uint64_t h=1469598103934665603ULL; long tot=0;
    for(;;){ long r=read(fd,g_buf,chunk); if(r<0){close(fd);return -2;} if(r==0)break; h=fnv_update(h,g_buf,r); tot+=r; if(tot>16*1024*1024)break; }
    close(fd); *hash=h; *total=tot; return 0;
}
int main(void){
    const char *tmp="/verify_read.tmp";
    syscall1(SYS_UNLINK,(uint64_t)tmp);
    int fd=open(tmp,0x40|1); if(fd<0){out("[VERIFY] FAIL create\n");return 1;}
    uint64_t wh=1469598103934665603ULL;
    for(int i=0;i<16;i++){
        for(int j=0;j<65536;j++) g_buf[j]=(unsigned char)((i*37+j*31+7)&0xff);
        wh=fnv_update(wh,g_buf,65536);
        if(write(fd,g_buf,65536)!=65536){out("[VERIFY] FAIL write\n");return 1;}
    }
    close(fd);
    long chunks[]={65536,4096,8192,12345};
    for(int k=0;k<4;k++){
        uint64_t rh=0; long tot=0; long rc=read_all_hash(tmp,chunks[k],&rh,&tot);
        out("[VERIFY] chunk="); out_num(chunks[k]); out(" rc="); out_num(rc); out(" len="); out_num(tot);
        out(" hash="); out_hex(rh); out(" expect="); out_hex(wh); out((rc==0 && tot==1048576 && rh==wh)?" OK\n":" FAIL\n");
    }
    uint64_t fh=0; long ft=0; long frc=read_all_hash("/bin/udesk64.elf",65536,&fh,&ft);
    out("[VERIFY] udesk rc="); out_num(frc); out(" len="); out_num(ft); out(" hash="); out_hex(fh); out("\n");
    uint64_t ch=0; long ct=0; long crc=read_all_hash("/fonts/HepuCJK.ttf",65536,&ch,&ct);
    out("[VERIFY] cjk rc="); out_num(crc); out(" len="); out_num(ct); out(" hash="); out_hex(ch); out("\n");

    const char *flist[]={"/bin/files_gui.elf","/bin/terminal_gui.elf","/bin/editor_gui.elf","/bin/hello.elf","/usr/share/wallpapers/wallpaper.png"};
    for(int fi=0;fi<5;fi++){uint64_t hh=0;long tt=0;long rr=read_all_hash(flist[fi],65536,&hh,&tt);out("[VERIFY] file=");out(flist[fi]);out(" rc=");out_num(rr);out(" len=");out_num(tt);out(" hash=");out_hex(hh);out("\n");}

    const char *big="/verify_big.tmp";
    syscall1(SYS_UNLINK,(uint64_t)big);
    int bfd=open(big,0x40|1);
    if(bfd<0){out("[VERIFY] FAIL big create\n");return 1;}
    uint64_t bh=1469598103934665603ULL;
    for(int i=0;i<160;i++){
        for(int j=0;j<65536;j++) g_buf[j]=(unsigned char)((i*53+j*17+11)&0xff);
        bh=fnv_update(bh,g_buf,65536);
        if(write(bfd,g_buf,65536)!=65536){out("[VERIFY] FAIL big write i=");out_num(i);out("\n");return 1;}
    }
    close(bfd);
    { uint64_t rh=0; long tot=0; long rc=read_all_hash(big,65536,&rh,&tot);
      out("[VERIFY-BIG] len="); out_num(tot); out(" hash="); out_hex(rh); out(" expect="); out_hex(bh);
      out((rc==0 && tot==10485760 && rh==bh)?" OK\n":" FAIL\n"); }
    syscall1(SYS_UNLINK,(uint64_t)big);
    syscall1(SYS_UNLINK,(uint64_t)tmp);
    out("[PERFIO] done\n");
    return 0;
}
void _start(void){exit(main());}
