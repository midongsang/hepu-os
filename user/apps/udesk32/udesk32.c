/* ============================================================================
 * P3：32 位用户态桌面最小闭环
 *
 * 链路：SYS_FB_DESC -> SYS_FB_ACQUIRE（MAP_PHYS 映射 LFB + 接管前台）
 *       -> ring3 直接写像素 -> SYS_INPUT_POLL 轮询键盘/鼠标 -> ESC 退出
 *       -> SYS_FB_RELEASE 交还前台。
 *
 * 这不是把 hpdesk 全量搬过来，而是先证明“用户态能拿到可写 LFB、能收到输入、
 * 主循环能持续提交像素”这条最小链成立。程序本身走 32 位 int 0x80 ABI。
 * ========================================================================== */

#include <stdint.h>

/* 同一份桌面源码同时服务 32 位 int 0x80 ABI 与 64 位 syscall ABI。
 * 32 位构建走 libhepu 的 hepu_* 封装；64 位构建只替换最薄的一层
 * syscall/头文件适配，桌面绘制和输入主循环完全共用。 */
#ifdef HEPU_UDESK_64
#include "../../ulib.h"
#include "input_uapi.h"

typedef struct {
    uint64_t phys;
    uint32_t width, height, pitch, bpp, format, flags;
} hepu_fb_desc_t;
#define HEPU_FB_FLAG_DOUBLE_BUFFERED 0x1u
#define HEPU_FB_FLAG_ACQUIRE_32BPP    0x2u
#define hepu_input_event_t input_uapi_event_t
#define HEPU_INPUT_KEY     INPUT_UAPI_KEY
#define HEPU_INPUT_MOUSE   INPUT_UAPI_MOUSE

static inline int hepu_print(const char *s)
{
    puts(s);
    return 0;
}
static inline int hepu_fb_desc(hepu_fb_desc_t *d)
{
    return (int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)d) < 0 ? -1 : 0;
}
static inline uint64_t hepu_fb_acquire(uint32_t len)
{
    return syscall1(SYS_FB_ACQUIRE, (uint64_t)len);
}
static inline int hepu_fb_release(void)
{
    return (int)syscall0(SYS_FB_RELEASE);
}
static inline int hepu_fb_flip(void)
{
    return (int)syscall0(SYS_FB_FLIP);
}
static inline uint32_t hepu_input_poll(hepu_input_event_t *ev, uint32_t force)
{
    return (uint32_t)syscall2(SYS_INPUT_POLL, (uint64_t)(uintptr_t)ev,
                              (uint64_t)force);
}
static inline void hepu_sleep(uint32_t ms)
{
    /* 64 位 sys_sleep 已是 PIT 毫秒 deadline + sti;hlt;cli，tick 到达后返回。 */
    syscall1(SYS_SLEEP, (uint64_t)ms);
}

#define UDESK_ARCH_LABEL  "64"
#define UDESK_START_MSG   "[UDESK] start: 64-bit user desktop\n"
#define UDESK_DOCK_LABEL  "HEPU 64"
#else
#include <hepu/fb.h>
#include <hepu/input.h>
#include <hepu/syscall.h>
#define UDESK_ARCH_LABEL  "32"
#define UDESK_START_MSG   "[UDESK] start: 32-bit user desktop\n"
#define UDESK_DOCK_LABEL  "HEPU 32"
#endif

#define COLOR_BG       0x00101828u   /* BGRX8888 */
#define COLOR_TOPBAR   0x00283858u
#define COLOR_ACCENT   0x004080C0u
#define COLOR_WINDOW   0x00303848u
#define COLOR_TITLE    0x00504838u
#define COLOR_BORDER   0x00A08868u
#define COLOR_TEXT     0x00E8E8F0u
#define COLOR_MUTED    0x0090A0B0u
#define COLOR_KEY      0x0040C060u
#define COLOR_CURSOR   0x00FFFFFFu
#define COLOR_CURSOR2  0x00000000u

static volatile uint32_t *g_fb;
static uint32_t g_w, g_h, g_stride;

/* 5x7 点阵，bit4 是最左列。只覆盖桌面用到的 ASCII 32..90。 */
static const uint8_t g_font[96][7] = {
    [' ' - 32] = {0,0,0,0,0,0,0},
    ['0' - 32] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1' - 32] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2' - 32] = {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    ['3' - 32] = {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    ['4' - 32] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5' - 32] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    ['6' - 32] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    ['7' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8' - 32] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9' - 32] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    ['A' - 32] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B' - 32] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C' - 32] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D' - 32] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    ['E' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G' - 32] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    ['H' - 32] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I' - 32] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J' - 32] = {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    ['K' - 32] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L' - 32] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M' - 32] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    ['N' - 32] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O' - 32] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P' - 32] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q' - 32] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R' - 32] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S' - 32] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T' - 32] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U' - 32] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V' - 32] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W' - 32] = {0x11,0x11,0x11,0x15,0x15,0x15,0x0A},
    ['X' - 32] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    ['Y' - 32] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    ['-' - 32] = {0,0,0,0x1F,0,0,0},
};

static void putpix(int x, int y, uint32_t color)
{
    if (x < 0 || y < 0 || (uint32_t)x >= g_w || (uint32_t)y >= g_h) return;
    g_fb[(uint32_t)y * g_stride + (uint32_t)x] = color;
}

static void fill_rect(int x, int y, int w, int h, uint32_t color)
{
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            putpix(xx, yy, color);
}

static void draw_char(int x, int y, char c, int scale, uint32_t color)
{
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c < 32 || c > 90) return;
    const uint8_t *g = g_font[c - 32];
    for (int row = 0; row < 7; row++)
        for (int col = 0; col < 5; col++)
            if (g[row] & (1u << (4 - col)))
                fill_rect(x + col * scale, y + row * scale, scale, scale, color);
}

static void draw_text(int x, int y, const char *s, int scale, uint32_t color)
{
    int cx = x;
    while (*s) {
        if (*s == ' ') cx += 6 * scale;
        else {
            draw_char(cx, y, *s, scale, color);
            cx += 6 * scale;
        }
        s++;
    }
}

/* 光标保存区：画之前把像素存下来，移动/退出时按原像素还原。
 * 最大 12x12，现场只用一个尺寸，不做动态分配。 */
#define CUR_W 12
#define CUR_H 14
static uint32_t g_cursor_save[CUR_W * CUR_H];
static int g_cursor_x = -1, g_cursor_y = -1;

static void cursor_restore(void)
{
    if (g_cursor_x < 0) return;
    for (int y = 0; y < CUR_H; y++)
        for (int x = 0; x < CUR_W; x++)
            putpix(g_cursor_x + x, g_cursor_y + y,
                   g_cursor_save[y * CUR_W + x]);
}

static void cursor_paint(int x, int y)
{
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if ((uint32_t)(x + CUR_W) >= g_w) x = (int)g_w - CUR_W - 1;
    if ((uint32_t)(y + CUR_H) >= g_h) y = (int)g_h - CUR_H - 1;

    cursor_restore();
    g_cursor_x = x;
    g_cursor_y = y;
    for (int yy = 0; yy < CUR_H; yy++)
        for (int xx = 0; xx < CUR_W; xx++)
            g_cursor_save[yy * CUR_W + xx] =
                g_fb[(uint32_t)(y + yy) * g_stride + (uint32_t)(x + xx)];

    /* 10x10 白框 + 内部黑十字，保证在深色/浅色背景上都看得见 */
    for (int yy = 0; yy < 10; yy++)
        for (int xx = 0; xx < 10; xx++) {
            int border = (xx == 0 || xx == 9 || yy == 0 || yy == 9);
            int cross  = (xx == 4 || xx == 5 || yy == 4 || yy == 5);
            putpix(x + xx + 1, y + yy + 1,
                   border ? COLOR_CURSOR : (cross ? COLOR_CURSOR2 : COLOR_CURSOR));
        }
}

static void draw_scene(void)
{
    fill_rect(0, 0, (int)g_w, (int)g_h, COLOR_BG);

    /* 顶栏 */
    fill_rect(0, 0, (int)g_w, 36, COLOR_TOPBAR);
    fill_rect(0, 36, (int)g_w, 2, COLOR_ACCENT);
    draw_text(18, 11, "HEPU USER DESKTOP", 2, COLOR_TEXT);
    draw_text((int)g_w - 76, 12, UDESK_ARCH_LABEL, 2, COLOR_ACCENT);

    /* 中央窗口 */
    int wx = (int)g_w / 2 - 260;
    int wy = (int)g_h / 2 - 170;
    fill_rect(wx + 10, wy + 10, 520, 300, 0x00080C12u); /* 阴影 */
    fill_rect(wx, wy, 520, 300, COLOR_WINDOW);
    fill_rect(wx, wy, 520, 34, COLOR_TITLE);
    fill_rect(wx, wy, 520, 2, COLOR_BORDER);
    fill_rect(wx, wy + 298, 520, 2, COLOR_BORDER);
    fill_rect(wx, wy, 2, 300, COLOR_BORDER);
    fill_rect(wx + 518, wy, 2, 300, COLOR_BORDER);
    draw_text(wx + 14, wy + 10, "USER WINDOW", 2, COLOR_TEXT);

    draw_text(wx + 24, wy + 64, "FB DESC + ACQUIRE OK", 2, COLOR_TEXT);
    draw_text(wx + 24, wy + 98, "LFB WRITE FROM RING 3", 2, COLOR_MUTED);
    draw_text(wx + 24, wy + 132, "INPUT POLL ACTIVE", 2, COLOR_TEXT);
    draw_text(wx + 24, wy + 166, "MOUSE + KEYBOARD", 2, COLOR_MUTED);
    draw_text(wx + 24, wy + 220, "PRESS ESC TO EXIT", 2, COLOR_ACCENT);

    /* 底部 dock */
    int dock_w = 300;
    int dx = (int)g_w / 2 - dock_w / 2;
    fill_rect(dx, (int)g_h - 64, dock_w, 38, 0x00202834u);
    fill_rect(dx, (int)g_h - 64, dock_w, 2, COLOR_BORDER);
    draw_text(dx + 18, (int)g_h - 51, UDESK_DOCK_LABEL, 2, COLOR_TEXT);
}

static void draw_key_flash(void)
{
    fill_rect((int)g_w - 52, 48, 26, 26, COLOR_KEY);
    fill_rect((int)g_w - 48, 52, 18, 18, 0x00102018u);
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    hepu_print(UDESK_START_MSG);

    hepu_fb_desc_t desc;
    if (hepu_fb_desc(&desc) != 0) {
        hepu_print("[UDESK] FAIL fb_desc\n");
        return 1;
    }
    /* ACQUIRE 返回的缓冲格式:
     *   双缓冲 -> 后台 32bpp XRGB 紧排(width*4), 由 flag 明示;
     *   单缓冲 -> 直接写 LFB, 必须自己就是 32bpp。
     * 不能再用扫描输出的 bpp 卡双缓冲 —— 16bpp 屏下后台仍是 32bpp。 */
    int acquire_32 = (desc.flags & HEPU_FB_FLAG_DOUBLE_BUFFERED) &&
                     (desc.flags & HEPU_FB_FLAG_ACQUIRE_32BPP);
    if (!desc.phys || !desc.width || !desc.height ||
        !(acquire_32 || (desc.bpp == 32 && desc.pitch >= desc.width * 4))) {
        hepu_print("[UDESK] FAIL fb_desc contract\n");
        return 1;
    }

    g_w = desc.width;
    g_h = desc.height;
    g_stride = acquire_32 ? desc.width : desc.pitch / 4;

    char *msg = "[UDESK] fb_desc ok\n";
    hepu_print(msg);

    uint32_t virt = hepu_fb_acquire(0);
    if (!virt || virt == (uint32_t)-16) {
        hepu_print(virt == (uint32_t)-16 ? "[UDESK] FAIL fb_acquire EBUSY\n"
                                        : "[UDESK] FAIL fb_acquire\n");
        return 1;
    }
    g_fb = (volatile uint32_t *)(uintptr_t)virt;
    hepu_print("[UDESK] fb_acquire ok, owner=this pid\n");

    draw_scene();
    /* 64 位 framebuffer 可能是双缓冲：ACQUIRE 交出的是后台缓冲，
     * 必须 FLIP 才会上屏；32 位单缓冲下这里是空操作。 */
    hepu_fb_flip();
    hepu_print("[UDESK] scene submitted to LFB\n");

    hepu_input_event_t ev;
    uint32_t first = 1;
    uint32_t frames = 0;
    while (1) {
        uint32_t n = hepu_input_poll(&ev, first);
        first = 0;
        if (n == (uint32_t)-1) {
            hepu_print("[UDESK] FAIL input poll\n");
            break;
        }
        if (n == 1) {
            if (ev.type == HEPU_INPUT_KEY) {
                if (ev.code == 27) {
                    hepu_print("[UDESK] ESC received, release owner\n");
                    break;
                }
                hepu_print("[UDESK] key event\n");
                cursor_restore();
                draw_key_flash();
                cursor_paint(g_cursor_x < 0 ? ev.x : g_cursor_x,
                            g_cursor_y < 0 ? ev.y : g_cursor_y);
                hepu_fb_flip();
            } else {
                cursor_paint(ev.x, ev.y);
                hepu_fb_flip();
            }
        }
        frames++;
        hepu_sleep(12);
        if (frames == 3)
            hepu_print("[UDESK] main loop alive, input active\n");
    }

    cursor_restore();
    hepu_fb_release();
    hepu_print("[UDESK] release done, kernel present resumed\n");
    return 0;
}


#ifdef HEPU_UDESK_64
/* user.ld 的 ENTRY(_start)；64 位不需要 32 位的 crt0。 */
void _start(void)
{
    exit(main(0, 0));
}
#endif
