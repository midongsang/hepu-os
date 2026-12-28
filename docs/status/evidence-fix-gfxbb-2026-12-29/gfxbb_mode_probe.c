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
static void getinfo(const char *tag, int fd, struct fbvar *g){
    int r=syscall3(SYS_IOCTL,(uint64_t)fd,0x4600,(uint64_t)g);
    out("[GFXBB] ");out(tag);out(" r=");dec(r);out(" ");dec(g->xres);out("x");dec(g->yres);out(" bpp=");dec(g->bpp);out("\n");
}
static int putmode(int fd, unsigned w, unsigned h, const char *tag){
    struct fbvar vi; unsigned i;
    for(i=0;i<sizeof(vi);i++) ((unsigned char*)&vi)[i]=0;
    vi.xres=w;vi.yres=h;vi.xres_virtual=w;vi.yres_virtual=h;vi.bpp=32;vi.activate=0;
    int r=syscall3(SYS_IOCTL,(uint64_t)fd,0x4601,(uint64_t)&vi);
    out("[GFXBB] ");out(tag);out(" put_r=");dec(r);out("\n");
    return r;
}
static int check(int fd, unsigned w, unsigned h, const char *tag){
    struct fbvar g; int r=syscall3(SYS_IOCTL,(uint64_t)fd,0x4600,(uint64_t)&g);
    out("[GFXBB] ");out(tag);out(" r=");dec(r);out(" ");dec(g.xres);out("x");dec(g.yres);out(" bpp=");dec(g.bpp);out("\n");
    return (r==0 && g.xres==w && g.yres==h && g.bpp==32) ? 0 : 1;
}
int main(void){
    int fail=0;
    int fd=open("/dev/fb0",2);
    out("[GFXBB] fd=");dec(fd);out("\n");
    if(fd<0)return 1;
    fail += check(fd,1920,1080,"get0");
    if(putmode(fd,1920,1200,"put1920x1200")!=0) fail++;
    fail += check(fd,1920,1200,"get1920x1200");
    if(putmode(fd,1600,900,"put1600x900")!=0) fail++;
    fail += check(fd,1600,900,"get1600x900");
    if(putmode(fd,1920,1080,"put1920x1080")!=0) fail++;
    fail += check(fd,1920,1080,"get1920x1080");
    out("[GFXBB] checks_fail=");dec(fail);out("\n");
    out(fail ? "[GFXBB] RESULT: FAIL\n" : "[GFXBB] RESULT: PASS\n");
    return fail ? 1 : 0;
}
void _start(void){exit(main());}
