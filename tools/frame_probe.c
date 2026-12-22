/*
 * HepuOS P3-0：Xash3D / SDL2 帧提交探针（32 位 LD_PRELOAD 共享库）
 *
 * 目的：不修改 Xash/Mesa 源码，在 Xash 每次调用 SDL_GL_SwapWindow 时记录：
 *   [FRAMESTAT] n=<序号> t_ms=<相对首帧> period_ms=<距上一次 swap 入口> swap_ms=<本次 swap 耗时>
 * 通过 stderr 输出到串口（xash-session.sh 的 stderr 继承串口），由门禁串口日志
 * 离线计算 FPS、帧间隔 p50/p95 与 swap 耗时。
 *
 * 构建（宿主只有 x86_64 gcc/multilib 缺失时也可用，见 build_frame_probe.sh）：
 *   gcc -m32 -O2 -fPIC -shared -nostdlib -fno-stack-protector -fno-builtin \
 *       -Wl,-z,notext -o xash-frame-probe.so frame_probe.c
 * 依赖：客机 32 位 glibc（dlsym/dlopen/clock_gettime/write），不依赖 libc 启动文件。
 */
typedef struct { int tv_sec; int tv_nsec; } ts32_t;

extern int clock_gettime(int clk_id, ts32_t *tp);
extern void *dlsym(void *handle, const char *symbol);
extern void *dlopen(const char *filename, int flags);
extern int write(int fd, const void *buf, unsigned long count);

#define CLOCK_MONOTONIC 1
#define RTLD_NEXT ((void *)-1)
#define RTLD_LAZY 1
#define RTLD_GLOBAL 0x100

typedef void (*swap_fn)(void *window);

static swap_fn g_real_swap;
static int g_have_first;
static ts32_t g_first, g_prev, g_now;
static unsigned int g_frame_no;

static int fmt_u32(char *p, unsigned int v)
{
    char tmp[10];
    int n = 0, i;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v);
    for (i = 0; i < n; i++) p[i] = tmp[n - 1 - i];
    return n;
}

static char *append_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    return p;
}

static char *append_kv(char *p, const char *key, unsigned int v)
{
    p = append_str(p, key);
    p += fmt_u32(p, v);
    return p;
}

static unsigned int ms_between(const ts32_t *a, const ts32_t *b)
{
    /* 返回 b - a 的毫秒数（a、b 为先后两个时间点）。全部 32 位运算，避免
     * 在 -nostdlib 下引入 64 位除法辅助函数。 */
    int ds = b->tv_sec - a->tv_sec;
    int dn = b->tv_nsec - a->tv_nsec;
    if (dn < 0) { ds -= 1; dn += 1000000000; }
    if (ds < 0) return 0;
    return (unsigned int)ds * 1000u + (unsigned int)(dn / 1000000);
}

static swap_fn resolve_swap(void)
{
    swap_fn fn = (swap_fn)dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
    if (!fn) {
        void *h = dlopen("libSDL2-2.0.so.0", RTLD_LAZY | RTLD_GLOBAL);
        if (h) fn = (swap_fn)dlsym(h, "SDL_GL_SwapWindow");
    }
    return fn;
}

void SDL_GL_SwapWindow(void *window)
{
    if (!g_real_swap) g_real_swap = resolve_swap();

    clock_gettime(CLOCK_MONOTONIC, &g_now);
    if (!g_have_first) {
        g_first = g_now;
        g_have_first = 1;
        g_frame_no = 0;
    }
    g_frame_no++;

    unsigned int period_ms = g_frame_no > 1 ? ms_between(&g_prev, &g_now) : 0;
    unsigned int t_ms = ms_between(&g_first, &g_now);
    g_prev = g_now;

    if (g_real_swap) g_real_swap(window);

    ts32_t done;
    clock_gettime(CLOCK_MONOTONIC, &done);
    unsigned int swap_ms = ms_between(&g_now, &done);

    char buf[128];
    char *p = buf;
    p = append_str(p, "[FRAMESTAT] ");
    p = append_kv(p, "n=", g_frame_no);
    p = append_str(p, " ");
    p = append_kv(p, "t_ms=", t_ms);
    p = append_str(p, " ");
    p = append_kv(p, "period_ms=", period_ms);
    p = append_str(p, " ");
    p = append_kv(p, "swap_ms=", swap_ms);
    *p++ = '\n';
    write(2, buf, (unsigned long)(p - buf));
}