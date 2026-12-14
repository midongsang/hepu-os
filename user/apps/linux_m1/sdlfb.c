/* M2-02：不带头文件的 SDL 1.2 探针。只声明用到的 ABI，
 * 用 fbcon 后端开 640x480x32，填色并 Flip。 */
typedef unsigned int u32;
typedef struct { int x, y, w, h; } Rect;
extern int SDL_Init(u32 flags);
extern int SDL_putenv(const char *kv);
extern int SDL_VideoInit(const char *driver);
extern void *SDL_SetVideoMode(int w, int h, int bpp, u32 flags);
extern int SDL_FillRect(void *dst, Rect *rect, u32 color);
extern int SDL_Flip(void *screen);
extern void SDL_Quit(void);
extern const char *SDL_GetError(void);
extern char *SDL_VideoDriverName(char *buf, int maxlen);
extern int c_write(int fd, const void *buf, unsigned len);
extern void c_exit(int code);
static void put(const char *s){int n=0; while(s[n])n++; c_write(1,s,n);} 
static void hex(u32 v){char b[11];b[0]='0';b[1]='x';for(int i=0;i<8;i++){int d=(v>>(28-4*i))&15;b[2+i]=d<10?'0'+d:'a'+d-10;}b[10]=0;put(b);} 

int main(void)
{
    SDL_putenv("SDL_VIDEODRIVER=fbcon");
    SDL_putenv("SDL_VIDEO_FBCON_DEVICE=/dev/fb0");
    put("[SDL] init video\n");
    if (SDL_VideoInit("fbcon") != 0) {
        put("[SDL] FAIL init: "); put(SDL_GetError()); put("\n"); c_exit(1);
    }
    char drv[32]; SDL_VideoDriverName(drv, 32);
    put("[SDL] driver="); put(drv); put("\n");
    void *s = SDL_SetVideoMode(640, 480, 32, 0 /* SWSURFACE */);
    put("[SDL] mode="); hex((u32)(unsigned long)s); put("\n");
    if (!s) { put("[SDL] FAIL mode: "); put(SDL_GetError()); put("\n"); c_exit(2); }
    Rect all = {0,0,640,480};
    if (SDL_FillRect(s, &all, 0x00FF8000u) != 0) {
        put("[SDL] FAIL fill: "); put(SDL_GetError()); put("\n"); c_exit(3);
    }
    SDL_Flip(s);
    put("[SDL] filled, holding\n");
    for (;;) { }
}
