/* M2-04b：SDL 1.2 输入探针。
 *
 * 目的：证明 SDL 的 fbcon 后端能在 Hepu 上收到真实键鼠 ——
 *   1. SDL_Init(SDL_INIT_VIDEO) 走通（含 tty 键盘 K_MEDIUMRAW 初始化）
 *   2. QEMU 注入的按键变成 SDL_KEYDOWN（sym=SDLK_a）
 *   3. QEMU 注入的相对位移变成 SDL_MOUSEMOTION（x/y 真的变了）
 *
 * 输出格式固定，方便脚本 grep：`[SDLI] ...`。
 */
typedef unsigned int u32;
typedef struct { int x, y, w, h; } Rect;
typedef struct { u32 flags; void *format; int w, h; unsigned short pitch, pad; void *pixels; int offset; } Surf;
/* SDL 1.2 的事件 type 是 Uint8，不是 int —— 早先按 int 读会把
 * which/state 拼进 type，永远匹配不上 SDL_KEYDOWN。 */
/* SDL 1.2 的 SDL_KeyboardEvent：type/which/state/pad1/pad2 共 5 字节，
 * 后面的 SDL_keysym 按 4 字节对齐，所以 keysym 从偏移 8 开始 ——
 * keysym 自己是 {Uint8 scancode; SDLKey sym(int); Uint16 mod; Uint32 unicode}。
 * 早先按"scancode 紧跟 pad2"排（偏移 6）会全读到 0，看着像 SDL 没给键。 */
typedef struct { unsigned char type, which, state, pad0;
                 unsigned char keysym_scancode, kpad1, kpad2, kpad3;
                 int sym; unsigned short mod, mpad; unsigned int unicode; } Keysym;
typedef struct { unsigned char type, which, state, pad0;
                 unsigned short x, y, xrel, yrel; } MouseMotion;
typedef union { unsigned char type; Keysym key; MouseMotion motion; unsigned char pad[64]; } Event;

extern int SDL_Init(u32 flags);
extern int open(const char *path, int flags, ...);
extern int read(int fd, void *buf, unsigned len);
extern int select(int nfds, void *r, void *w, void *e, void *t);
extern int SDL_VideoInit(const char *driver);
extern void *SDL_SetVideoMode(int w, int h, int bpp, u32 flags);
extern int SDL_PollEvent(Event *ev);
extern void SDL_PumpEvents(void);
extern int SDL_ShowCursor(int);
extern int SDL_FillRect(void *dst, Rect *rect, u32 color);
extern int SDL_Flip(void *screen);
extern int SDL_ShowCursor(int toggle);
extern const char *SDL_GetError(void);
extern int c_write(int fd, const void *buf, unsigned len);
extern void c_exit(int code);

#define SDL_INIT_VIDEO 0x00000020u
#define SDL_KEYDOWN 2
#define SDL_MOUSEMOTION 4
#define SDLK_a 97

static void put(const char *s) { int n = 0; while (s[n]) n++; c_write(1, s, n); }
static void dec(int v) {
    char b[12]; int n = 0; unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
    if (v < 0) put("-");
    if (!u) { put("0"); return; }
    while (u) { b[n++] = (char)('0' + u % 10); u /= 10; }
    while (n) { char c = b[--n]; c_write(1, &c, 1); }
}

int main(void)
{
    put("[SDLI] init\n");
    if (SDL_VideoInit("fbcon") != 0) {
        put("[SDLI] FAIL videoinit: "); put(SDL_GetError()); put("\n"); c_exit(1);
    }
    void *s = SDL_SetVideoMode(640, 480, 32, 0);
    if (!s) { put("[SDLI] FAIL mode: "); put(SDL_GetError()); put("\n"); c_exit(2); }
    { Surf *sf = s; put("[SDLI] mode w="); dec(sf->w); put(" h="); dec(sf->h);
      put(" pitch="); dec(sf->pitch); put("\n"); }
    SDL_ShowCursor(0);
    SDL_FillRect(s, 0, 0x00101030u);
    SDL_Flip(s);
    put("[SDLI] ready\n");

    /* 直接测一遍 tty 通道：SDL 若没接上，这里至少能分清是内核问题还是 SDL 问题。 */
    int tfd_g = -1;
    {
        int tfd = open("/dev/tty", 2 /* O_RDWR */);
        tfd_g = tfd;
        put("[SDLI] tty fd="); dec(tfd); put("\n");
        if (tfd >= 0) {
            unsigned char set[128], tv[8];
            for (int i = 0; i < 128; i++) { set[i] = 0; }
            for (int i = 0; i < 8; i++) tv[i] = 0;
            set[tfd / 8] = (unsigned char)(1u << (tfd % 8));
            int r = select(tfd + 1, set, 0, 0, tv);
            put("[SDLI] tty select r="); dec(r);
            put(" bit="); dec((set[tfd / 8] >> (tfd % 8)) & 1); put("\n");
            if (r > 0 && (set[tfd / 8] & (1u << (tfd % 8)))) {
                unsigned char b[16];
                int n = read(tfd, b, 16);
                put("[SDLI] tty read n="); dec(n); put("\n");
            }
        }
    }

    int got_key = 0, got_motion = 0, moved = 0;
    int last_x = -1, last_y = -1;
    /* 主循环要轮转足够多圈让注入的 3~6 个事件都进来；大约 30 秒上限。 */
    for (long spin = 0; spin < 200000000L; spin++) {
        /* 前 5 轮：先直接看 tty 有没有数据，分清"内核没收到键"和"SDL 没取走"。 */
        if (spin < 5) {
            unsigned char set2[128], tv2[8];
            for (int i = 0; i < 128; i++) set2[i] = 0;
            for (int i = 0; i < 8; i++) tv2[i] = 0;
            set2[tfd_g / 8] = (unsigned char)(1u << (tfd_g % 8));
            int r2 = select(tfd_g + 1, set2, 0, 0, tv2);
            if (r2 > 0) {
                unsigned char bb[16];
                int n2 = read(tfd_g, bb, 16);
                put("[SDLI] raw n="); dec(n2); put(" b0="); dec(n2 > 0 ? bb[0] : -1); put("\n");
            }
        }
        Event ev;
        SDL_PumpEvents();
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_KEYDOWN) {
                put("[SDLI] KEYDOWN sym="); dec(ev.key.sym);
                put(" scancode="); dec(ev.key.keysym_scancode);
                put(" mod="); dec(ev.key.mod); put("\n");
                if (!got_key) got_key = 1;
            } else if (ev.type == SDL_MOUSEMOTION) {
                /* SDL 的 motion 事件自带 xrel/yrel，就是这一包的相对位移；
                 * 不要再拿 x - last_x 算，第一次事件会被当成基准得出 0。 */
                int dx = ev.motion.xrel, dy = ev.motion.yrel;
                if (dx || dy) moved = 1;
                put("[SDLI] MOUSEMOTION x="); dec(ev.motion.x);
                put(" y="); dec(ev.motion.y);
                put(" dx="); dec(dx); put(" dy="); dec(dy); put("\n");
                last_x = ev.motion.x; last_y = ev.motion.y;
                if (!got_motion) got_motion = 1;
            }
        }
        if (got_key && moved) break;
        if ((spin % 50000L) == 0) {
            /* 每 20 万圈报一次，确认事件泵真的在转 */
            if (spin == 0 || spin == 50000L || spin == 100000L || spin == 150000L) {
                put("[SDLI] spin="); dec((int)(spin / 50000L));
                put(" key="); dec(got_key); put(" motion="); dec(got_motion); put("\n");
            }
        }
        /* 让出 CPU：桌面/其它进程还要跑，纯自旋会把整机拖慢。 */
        { extern int usleep(unsigned); usleep(2000); }
    }

    put("[SDLI] RESULT: ");
    if (got_key && moved) put("PASS\n");
    else { put("FAIL key="); dec(got_key); put(" motion="); dec(got_motion);
           put(" moved="); dec(moved); put("\n"); }
    c_exit((got_key && moved) ? 0 : 1);
    return 0;
}