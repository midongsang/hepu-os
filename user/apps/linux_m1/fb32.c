/* M2-01：32 位 Linux 程序用 fbdev ABI 打开 /dev/fb0、ioctl 取几何、mmap 显存，
 * 直接画满屏。没有 glibc：只用 int 0x80，验证的是内核 ABI 而不是库。 */
typedef unsigned int u32;
typedef unsigned short u16;

extern int c_open(const char *path);
extern int c_ioctl(int fd, unsigned req, void *arg);
extern void *c_mmap2(void *addr, u32 len, int prot, int flags, int fd, u32 pgoff);
extern int c_write(int fd, const void *buf, unsigned len);
extern void c_exit(int code);

static char msg[256];
static void put(const char *s) { int n=0; while(s[n]) n++; c_write(1, s, n); }
static void hex(u32 v) {
    char b[11]; b[0]='0'; b[1]='x';
    for (int i=0;i<8;i++) { int d=(v>>(28-4*i))&15; b[2+i]=d<10?'0'+d:'a'+d-10; }
    b[10]=0; put(b);
}

void _start(void)
{
    u8:;
    int fd = c_open("/dev/fb0");
    put("[FB32] open="); hex((u32)fd); put("\n");
    if (fd < 0) { c_exit(1); }

    unsigned char vi[160], fi[80];
    for (int i=0;i<160;i++) vi[i]=0;
    for (int i=0;i<80;i++) fi[i]=0;
    int rv = c_ioctl(fd, 0x4600, vi);
    int rf = c_ioctl(fd, 0x4602, fi);
    u32 *v = (u32 *)vi;
    u32 xres=v[0], yres=v[1], bpp=v[6];
    u32 line = *(u32 *)(fi + 48);
    u32 smem = *(u32 *)(fi + 16);
    put("[FB32] v="); hex((u32)rv); put(" f="); hex((u32)rf);
    put(" x="); hex(xres); put(" y="); hex(yres); put(" bpp="); hex(bpp);
    put(" pitch="); hex(line); put(" smem="); hex(smem); put("\n");
    if (rv || rf) { c_exit(2); }

    u32 len = line * yres;
    void *fb = c_mmap2(0, len, 3, 1, fd, 0);
    put("[FB32] mmap="); hex((u32)(unsigned long)fb); put("\n");
    if ((long)fb < 0) { c_exit(3); }

    /* 上半屏红、下半屏绿；16bpp 用 RGB565，其它按 32bpp XRGB。 */
    for (u32 y=0; y<yres; y++) {
        unsigned char *row = (unsigned char *)fb + y*line;
        for (u32 x=0; x<xres; x++) {
            if (bpp == 16) {
                u16 c = (y < yres/2) ? 0xF800 : 0x07E0;
                ((u16 *)row)[x] = c;
            } else {
                u32 c = (y < yres/2) ? 0x00FF0000u : 0x0000FF00u;
                ((u32 *)row)[x] = c;
            }
        }
    }
    put("[FB32] filled, holding\n");
    for (;;) { }
}
