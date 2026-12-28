#include "../ulib.h"
struct fbbit { unsigned int off,len,msb; };
struct fbvar {
    unsigned int xres,yres,xres_virtual,yres_virtual,xoffset,yoffset,bpp,grayscale;
    struct fbbit red,green,blue,transp;
    unsigned int nonstd,activate,height,width,accel_flags,pixclock;
    unsigned int lm,rm,um,dm,hs,vs,sync,vmode,rotate,colorspace,reserved[4];
};
static void out(const char *s){int n=0;while(s[n])n++;write(1,s,n);}
static void dec(long v){char b[24];int i=0;if(v<0){write(1,"-",1);v=-v;}if(!v)b[i++]='0';while(v){b[i++]=(char)('0'+v%10);v/=10;}while(i)write(1,&b[--i],1);}
static long freepg(void){ unsigned long long si[8]; syscall1(SYS_LNX64_SYSINFO,(uint64_t)si); return (long)(si[1]>>12); }
static void getinfo(const char *tag, int fd, struct fbvar *g){
    int r=syscall3(SYS_IOCTL,(uint64_t)fd,0x4600,(uint64_t)g);
    out("[GFXBB] ");out(tag);out(" r=");dec(r);out(" ");dec(g->xres);out("x");dec(g->yres);out(" bpp=");dec(g->bpp);out("\n");
}
static void meminfo(const char *tag){ out("[GFXBB] ");out(tag);out(" free_pg=");dec(freepg());out("\n"); }
static int putmode(int fd, unsigned w, unsigned h, const char *tag){
    struct fbvar vi; unsigned i;
    for(i=0;i<sizeof(vi);i++) ((unsigned char*)&vi)[i]=0;
    vi.xres=w;vi.yres=h;vi.xres_virtual=w;vi.yres_virtual=h;vi.bpp=32;vi.activate=0;
    int r=syscall3(SYS_IOCTL,(uint64_t)fd,0x4601,(uint64_t)&vi);
    out("[GFXBB] ");out(tag);out(" put_r=");dec(r);out("\n");
    return r;
}
int main(void){
    struct fbvar vi, g;
    int fail=0;
    int fd=open("/dev/fb0",2);
    out("[GFXBB] fd=");dec(fd);out("\n");
    if(fd<0)return 1;
    getinfo("get0",fd,&vi);
    if(vi.xres!=1920 || vi.yres!=1080 || vi.bpp!=32) fail++;
    meminfo("mem0");
    int pids[3]; int nc=0; const unsigned long cbytes=61UL*1024*1024;
    for(int i=0;i<3;i++){
        int p=fork();
        if(p==0){
            long r=syscall6(SYS_MMAP,0,cbytes,3,0x22,(uint64_t)-1,0);
            if(r<=0){ out("[GFXBB] child mmap fail=");dec(r);out("\n"); exit(2); }
            volatile unsigned char *m=(volatile unsigned char*)r;
            for(unsigned long off=0; off<cbytes; off+=4096) m[off]=1;
            out("[GFXBB] child ");dec(i);out(" touched 61M\n");
            for(;;) sleep(1000);
        } else if(p>0) pids[nc++]=p;
        else { out("[GFXBB] fork failed\n"); break; }
    }
    out("[GFXBB] children=");dec(nc);out("\n");
    int reached=0;
    for(int t=0;t<400;t++){
        if(freepg()<=1900){ reached=1; break; }
        sleep(100);
    }
    out("[GFXBB] lowmem_reached=");dec(reached);out("\n");
    meminfo("mem1");
    int r1=putmode(fd,1920,1091,"lowmem_put1920x1091");
    getinfo("lowmem_get",fd,&g);
    if(r1>=0 || g.xres!=1920 || g.yres!=1080) fail++;
    out("[GFXBB] checks_fail=");dec(fail);out("\n");
    out(fail ? "[GFXBB] RESULT: FAIL\n" : "[GFXBB] RESULT: PASS\n");
    return fail ? 1 : 0;
}
void _start(void){exit(main());}
