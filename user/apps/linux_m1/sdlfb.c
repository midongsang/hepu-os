/* M2-02：SDL 1.2 + fbcon 探针。不链接 glibc；libc 符号由 rawlibc.c 提供，
 * 系统调用走 fb32_sys.S 的裸 int 0x80。目标：真实 QEMU 里出一帧。 */
typedef unsigned int u32;
typedef struct { int x, y, w, h; } Rect;
typedef struct { u32 flags; void *format; int w,h; unsigned short pitch, pad; void *pixels; int offset; } Surf;
extern int SDL_VideoInit(const char *driver);
extern void *SDL_SetVideoMode(int w, int h, int bpp, u32 flags);
extern int SDL_FillRect(void *dst, Rect *rect, u32 color);
extern int SDL_Flip(void *screen);
extern int SDL_ShowCursor(int toggle);
extern const char *SDL_GetError(void);
extern char *SDL_VideoDriverName(char *buf, int maxlen);
extern int c_write(int fd, const void *buf, unsigned len);
extern void c_exit(int code);

static void put(const char *s) { int n=0; while(s[n]) n++; c_write(1, s, n); }
static void hex(u32 v) {
    char b[11]; b[0]='0'; b[1]='x';
    for (int i=0;i<8;i++) { int d=(v>>(28-4*i))&15; b[2+i]=d<10?'0'+d:'a'+d-10; }
    b[10]=0; put(b);
}

int main(void)
{
    put("[SDL] init video\n");
    if (SDL_VideoInit("fbcon") != 0) {
        put("[SDL] FAIL init: "); put(SDL_GetError()); put("\n"); c_exit(1);
    }
    char drv[32]; SDL_VideoDriverName(drv, 32);
    put("[SDL] driver="); put(drv); put("\n");

    void *s = SDL_SetVideoMode(640, 480, 32, 0);
    if (!s) { put("[SDL] FAIL mode: "); put(SDL_GetError()); put("\n"); c_exit(2); }
    { Surf *sf=s; put("[SDL] mode="); hex((u32)(unsigned long)s);
      put(" w="); hex(sf->w); put(" h="); hex(sf->h);
      put(" flags="); hex(sf->flags); put(" pitch="); hex((u32)sf->pitch); put("\n"); }

    /* 默认光标会画在 (0,0)，截屏证据里会多一个白点；首帧验证先藏起来。 */
    SDL_ShowCursor(0);

    if (SDL_FillRect(s, 0, 0x00FF8000u) != 0) {
        put("[SDL] FAIL fill: "); put(SDL_GetError()); put("\n"); c_exit(3);
    }
    if (SDL_Flip(s) != 0) {
        put("[SDL] FAIL flip: "); put(SDL_GetError()); put("\n"); c_exit(4);
    }
    put("[SDL] filled, holding\n");
#ifndef SDLFB_EXIT_AFTER_FRAME
    for (;;) { }
#else
    /* M2-03：只出一帧就退出，用来验"退出后桌面模式恢复"。 */
    c_exit(0);
#endif
}
