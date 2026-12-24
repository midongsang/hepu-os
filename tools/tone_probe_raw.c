/* C3 OSS /dev/dsp 验收探针（freestanding x86_64，无 libc）：440Hz 三角波 1s */
typedef unsigned long u64; typedef long i64; typedef unsigned int u32; typedef unsigned short u16; typedef unsigned char u8; typedef short i16;
static inline i64 sc(i64 n, i64 a, i64 b, i64 c) {
    i64 r; register i64 r10 __asm__("r10") = 0;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory"); return r;
}
static int slen(const char *s){ int n=0; while(s[n]) n++; return n; }
static void puts_raw(const char *s){ sc(1, 1, (i64)s, slen(s)); }
static void puthex(u64 v){ char b[20]; const char *h="0123456789abcdef"; b[0]='0'; b[1]='x'; int i; for(i=0;i<16;i++) b[2+i]=h[(v>>(60-4*i))&15]; b[18]='\n'; b[19]=0; puts_raw(b); }
static void putint(int v){ char b[16]; int i=15; b[i--]='\n'; if(v==0) b[i--]='0'; int neg=0; if(v<0){neg=1;v=-v;} while(v>0){b[i--]='0'+v%10;v/=10;} if(neg)b[i--]='-'; puts_raw(b+i+1); }
static int open_dsp(void){ return (int)sc(2, (i64)"/dev/dsp", 1 /*O_WRONLY*/, 0); }
static int ioctl4(int fd, u32 req, int *arg){ return (int)sc(16, fd, (i64)req, (i64)arg); }
#define IOCTL(fd,req,v) do { int _r=ioctl4(fd,req,&v); (void)_r; } while(0)
static const u32 R_SPEED=0xC0045002u, R_CH=0xC0045006u, R_FMT=0xC0045005u,
 R_GETFMTS=0x8004500Bu, R_GETBLKSIZE=0xC0045004u, R_SETFRAG=0xC004500Au,
 R_SYNC=0x5001u, R_GETOSPACE=0x8010500Cu;
static u8 buf[4096];
void _start(void){
    puts_raw("[TONE] start\n");
    int fd = open_dsp();
    if(fd < 0){ puts_raw("[TONE] open /dev/dsp failed rc="); putint(fd); puts_raw("[TONE] FAIL\n"); sc(60, 1,0,0); }
    int v=0; v=4096; IOCTL(fd,R_SETFRAG,v);
    v=4096; { int r=ioctl4(fd,R_GETBLKSIZE,&v); puts_raw("[TONE] blksize rc="); putint(r); putint(v); }
    v=44100; { int r=ioctl4(fd,R_SPEED,&v); puts_raw("[TONE] speed rc="); putint(r); putint(v); }
    v=2; { int r=ioctl4(fd,R_CH,&v); puts_raw("[TONE] channels rc="); putint(r); }
    v=0x10; { int r=ioctl4(fd,R_FMT,&v); puts_raw("[TONE] fmt rc="); putint(r); putint(v); }
    const u32 SR=44100, FRAMES=44100;
    u32 phase=0, step=(u32)(((u64)440<<32)/SR);
    u32 done=0; i64 total=0;
    while(done < FRAMES){
        u32 nf = FRAMES-done; if(nf > 1024) nf=1024;
        u16 *p=(u16*)buf;
        for(u32 f=0; f<nf; f++){
            u32 tri = (phase>>16);
            int t = (tri & 0x8000) ? (0x7FFF - (int)(tri & 0x7FFF)) : (int)(tri & 0x7FFF);
            i16 s=(i16)((t-16384)*3/4);
            p[f*2]=(u16)s; p[f*2+1]=(u16)s;
            phase += step;
        }
        i64 want=(i64)nf*4, off=0;
        while(off<want){
            i64 w=sc(1, fd, (i64)(buf+off), want-off);
            if(w<=0){ puts_raw("[TONE] write failed rc="); putint((int)w); puts_raw("[TONE] FAIL\n"); sc(60,2,0,0); }
            off += w;
        }
        total += want; done += nf;
    }
    puts_raw("[TONE] wrote="); putint((int)total);
    int sr=ioctl4(fd,R_SYNC,&v); puts_raw("[TONE] sync rc="); putint(sr);
    sc(3, fd, 0, 0);
    if(total==176400 && sr==0){ puts_raw("[TONE] PASS\n"); sc(60,0,0,0); }
    puts_raw("[TONE] FAIL\n"); sc(60,3,0,0);
}
