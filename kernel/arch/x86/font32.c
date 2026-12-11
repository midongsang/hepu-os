/* ============================================================================
 * 32 位桌面字体: 点阵 + 按字号缩放 + 抗锯齿
 *
 * 为什么不是 TrueType:
 *   点阵字体的价值是"零依赖的确定性" —— 不碰文件系统、不碰 FPU、不碰
 *   字形缓存, 启动早期和回退文本模式时它是唯一能画字的字体。64 位桌面
 *   的结构本身就是 "TTF 已加载 -> TrueType, 否则 -> 点阵", 点阵是兜底层。
 *   32 位原先的问题不是"用了点阵", 而是只保留了最原始那一档:
 *   scale 固定 1、无抗锯齿、size 参数被 (void) 丢掉。
 *
 * 本文件把 32 位拉回和 64 位同一档的兜底:
 *   scale = size/16 (clamp 1..4), scale>=2 且 2 倍缩放时做 2x2 超采样抗锯齿。
 *   算法与 64 位 arch/x86_64/font64.c 的 font_render_glyph/aa_calc_alpha 同构,
 *   但函数名加 f32_ 前缀, 避免与 kernel/font/ 里的 font_render_glyph 冲突
 *   (重名会让编译器报 conflicting types, 本轮已经踩过一次)。
 * ==========================================================================*/
#include <stdint.h>
#include <stddef.h>
#include "font8x16.h"

extern uint16_t gfx_width;
extern uint16_t gfx_height;
extern int gfx_pitch;
extern int gfx_bpp;
extern uint8_t *framebuffer;
extern void gfx_putpixel_rgb(int x, int y, uint32_t rgb);

#define F32_MAX_SCALE 4

/* 取字形某一位。hepu_font8x16 是 32 位那套一维表(ch*16 + row),
 * 每行高位在左(与 64 位 font8x16[c][r] 的位序一致)。 */
static inline int f32_bit(uint32_t cp, int col, int row)
{
    if (cp >= 128 || col < 0 || col >= 8 || row < 0 || row >= 16) return 0;
    const uint8_t *g = &hepu_font8x16[cp * 16 + row];
    return (*g >> (7 - col)) & 1;
}

/* 2x2 超采样覆盖率。只在 scale==2 时用(与 64 位一致: 更大倍数做了也救不回来) */
static uint8_t f32_alpha(uint32_t cp, int col, int row)
{
    int sc = col >> 1, sr = row >> 1;
    int count = 0;
    for (int dy = 0; dy < 2; dy++)
        for (int dx = 0; dx < 2; dx++)
            count += f32_bit(cp, sc + dx, sr + dy);
    return (uint8_t)((count * 255) / 4);
}

static void f32_draw_cp(int x, int y, uint32_t cp, uint32_t color, int scale)
{
    int aa = (scale == 2);   /* 与 64 位一致: 只有 2 倍走抗锯齿 */
    int gw = 8 * scale, gh = 16 * scale;

    for (int row = 0; row < gh; row++) {
        int py = y + row;
        if (py < 0 || py >= (int)gfx_height) continue;
        for (int col = 0; col < gw; col++) {
            int px = x + col;
            if (px < 0 || px >= (int)gfx_width) continue;

            uint8_t a = aa ? f32_alpha(cp, col, row)
                           : (f32_bit(cp, col / scale, row / scale) ? 255 : 0);
            if (a == 0) continue;

            if (a == 255) { gfx_putpixel_rgb(px, py, color); continue; }

            /* 半透明像素: 与目标缓冲做 alpha 混合。
             * 32bpp 下每像素 4 字节, 行跨距用 gfx_pitch(已含 bpp)。 */
            if (gfx_bpp == 16) {
                extern uint32_t gfx_getpixel_rgb(int, int);
                uint32_t bg = gfx_getpixel_rgb(px, py);
                int r = (color >> 16) & 0xFF, g = (color >> 8) & 0xFF, b = color & 0xFF;
                int br = (bg >> 16) & 0xFF, bg_ = (bg >> 8) & 0xFF, bb = bg & 0xFF;
                int nr = (r * a + br * (255 - a)) / 255;
                int ng = (g * a + bg_ * (255 - a)) / 255;
                int nb = (b * a + bb * (255 - a)) / 255;
                gfx_putpixel_rgb(px, py, ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | nb);
                continue;
            }
            if (gfx_bpp != 32 || !framebuffer) continue;
            int pitch_px = gfx_pitch / 4;
            uint32_t *buf = (uint32_t *)framebuffer;
            uint32_t bg = buf[py * pitch_px + px];
            int r = (color >> 16) & 0xFF, g = (color >> 8) & 0xFF, b = color & 0xFF;
            int br = (bg >> 16) & 0xFF, bg_ = (bg >> 8) & 0xFF, bb = bg & 0xFF;
            int nr = (r * a + br * (255 - a)) / 255;
            int ng = (g * a + bg_ * (255 - a)) / 255;
            int nb = (b * a + bb * (255 - a)) / 255;
            gfx_putpixel_rgb(px, py, ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | nb);
        }
    }
}


/* ============================================================================
 * TrueType 路径
 *
 * 结构对齐 64 位: TTF 已加载 -> 走 TTF; 否则 -> 上面的点阵兜底。
 * 64 位用的是 42 KB 的 DejaVuSans-Subset(kernel/arch/x86_64/font_data.c),
 * 不是目录里那份 757 KB 的完整版 —— 后者塞不进内核。32 位沿用同一份数据
 * (font_data32.c 就是它的拷贝), 这样两边字形来源完全一致。
 *
 * 光栅化直接编译 64 位 ttf64.c: 输出平台无关的 alpha 位图, 只有两处
 * extern(vga_puts/vga_put_hex)用于溢出告警。它内部用 float 做贝塞尔细分,
 * 所以 kernel_init 里补了 fninit + 清 CR0.EM/TS。
 * ==========================================================================*/

extern int  ttf64_init(const uint8_t *data, uint32_t size);
extern int  ttf64_render_char(uint32_t ch, int pixel_size, uint8_t *bitmap,
                              int *w, int *h, int *x, int *y);
extern int  ttf64_get_char_advance(uint32_t ch, int pixel_size);
extern void ttf64_get_metrics(int pixel_size, int *ascent, int *descent, int *line_gap);
extern int  ttf64_init_term(const uint8_t *data, uint32_t size);
extern int  ttf64_render_char_term(uint32_t ch, int pixel_size, uint8_t *bitmap,
                                   int *w, int *h, int *x, int *y);
extern int  ttf64_get_term_advance(uint32_t ch, int pixel_size);
extern void ttf64_get_term_metrics(int pixel_size, int *ascent, int *descent, int *line_gap);
extern int  ttf64_term_selftest(void);
extern void ttf64_term_unload(void);

static int g_f32_ttf_loaded = 0;
static uint16_t g_f32_ttf_size = 16;
static int g_f32_ttf_ascent = 12;

/* 单字形位图暂存。最大字号 64px 也是 64x64, 256x256 足够且不必动态分配。 */
static uint8_t g_f32_ttf_bm[256 * 256];

int f32_ttf_init(const uint8_t *data, uint32_t size)
{
    if (ttf64_init(data, size) != 0) return -1;
    g_f32_ttf_loaded = 1;
    return 0;
}

int f32_ttf_is_loaded(void) { return g_f32_ttf_loaded; }

/* P2: 32 位 UI 合并字体（DejaVu ASCII + 中文轮廓）从 rootfs 读取，
 * 不再把 149KB 数组编进内核。必须在 ext2 挂载后调用。 */
int f32_ui_load_from_file(void)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max);
    extern void serial_puts(uint16_t port, const char *s);
    static uint8_t ui_data[200 * 1024];
    int n = ext2_64_read_file("/fonts/HepuUI32.ttf", ui_data, sizeof(ui_data));
    if (n <= 0) {
        serial_puts(0x3F8, "[FONT32] UI font missing, bitmap fallback\n");
        return -1;
    }
    if (f32_ttf_init(ui_data, (uint32_t)n) != 0) {
        serial_puts(0x3F8, "[FONT32] UI font rejected, bitmap fallback\n");
        return -1;
    }
    serial_puts(0x3F8, "[FONT32] UI TrueType loaded from /fonts\n");
    return 0;
}

/* 绘制单个码位, 返回 advance(像素, 含左右侧承)。
 * 对比度增强与 64 位 gfx64_put_ttf 一致: 核心笔画(>=192)加实、边缘(<=64)弱化、
 * 中段拉伸 —— 消除小字号"发灰、笔画淡"的粗糙感。 */
static int g_f32_term_loaded = 0;
static int g_f32_term_mode = 0;
static int g_f32_term_ascent = 12;
/* 32 位没有稳定的大块 kheap，终端字体直接放 BSS；只加载一次，指针在
 * ttf64 的 g_term_font 里长期有效。 */
static uint8_t g_f32_term_data[3400000];

static uint32_t f32_term_icon_color(uint32_t cp, uint32_t fallback)
{
    if (cp >= 0xF07B && cp <= 0xF07E) return 0x00E8B45C; /* folder */
    if (cp == 0xF115) return 0x00E8B45C;                  /* folder-open */
    if (cp == 0xF15B || cp == 0xF15C || cp == 0xF0F6) return 0x0079B8FF; /* file */
    if (cp == 0xF121 || cp == 0xF126) return 0x0066D9EF; /* code */
    if (cp == 0xE0A0 || cp == 0xE0A1 || cp == 0xE0A2) return 0x00D98CFF; /* git */
    if (cp == 0xF00C || cp == 0xF14A || cp == 0xF058) return 0x007EE787; /* check */
    if (cp == 0xF00D || cp == 0xF057 || cp == 0xF071) return 0x00FF7B72; /* fail/warn */
    if (cp >= 0xE0B0 && cp <= 0xE0B7) return 0x005FD7C6;   /* powerline */
    if (cp >= 0xE000 && cp <= 0xF8FF) return 0x009CDCFE;   /* nerd default */
    return fallback;
}

/* 按 face 渲染一个码位；term=1 时走 OpenMono 等宽 face，否则走 UI/CJK face。
 * 返回 1=已绘制，0=缺字/空字形。advance 由调用方处理，终端路径固定 cell。 */
static int f32_blit_ttf(int x, int y, uint32_t cp, uint32_t color, int term,
                        int *out_bx, int *out_w)
{
    int w = 0, h = 0, bx = 0, by = 0;
    int render_ok;
    if (term) {
        if (cp >= 0xE000 && cp <= 0xF8FF)
            color = f32_term_icon_color(cp, color);
        render_ok = ttf64_render_char_term(cp, g_f32_ttf_size, g_f32_ttf_bm, &w, &h, &bx, &by);
    } else {
        render_ok = ttf64_render_char(cp, g_f32_ttf_size, g_f32_ttf_bm, &w, &h, &bx, &by);
    }
    if (render_ok != 0 || w <= 0 || h <= 0 || w > 256 || h > 256) return 0;

    int base_y = y + (term ? g_f32_term_ascent : g_f32_ttf_ascent);
    int base_x = x + bx;
    int r = (color >> 16) & 0xFF, g = (color >> 8) & 0xFF, b = color & 0xFF;
    int pitch_px = gfx_pitch / 4;
    uint32_t *buf = (uint32_t *)framebuffer;

    /* 垂直偏移必须是 baseline - by + row。by 是字形的 yMin(相对基线,
     * 通常为负), 漏掉 -by 会让整行字整体上移, 压到上一行。 */
    for (int row = 0; row < h; row++) {
        int py = base_y - by + row;
        if (py < 0 || py >= (int)gfx_height) continue;
        for (int col = 0; col < w; col++) {
            int px = base_x + col;
            if (px < 0 || px >= (int)gfx_width) continue;

            uint8_t a = g_f32_ttf_bm[row * w + col];
            if (a == 0) continue;
            /* 对比度增强(与 64 位同式) */
            if (a <= 64) a = (uint8_t)(a * 3 / 4);
            else if (a >= 192) a = 255;
            else a = (uint8_t)(128 + (a - 64) * 127 / 128);

            if (a == 255) { gfx_putpixel_rgb(px, py, color); continue; }
            if (gfx_bpp == 16) {
                extern uint32_t gfx_getpixel_rgb(int, int);
                uint32_t bg = gfx_getpixel_rgb(px, py);
                int br = (bg >> 16) & 0xFF, bg_ = (bg >> 8) & 0xFF, bb = bg & 0xFF;
                int nr = (r * a + br * (255 - a)) / 255;
                int ng = (g * a + bg_ * (255 - a)) / 255;
                int nb = (b * a + bb * (255 - a)) / 255;
                gfx_putpixel_rgb(px, py, ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | nb);
                continue;
            }
            if (gfx_bpp != 32 || !framebuffer) continue;

            uint32_t bg = buf[py * pitch_px + px];
            int br = (bg >> 16) & 0xFF, bg_ = (bg >> 8) & 0xFF, bb = bg & 0xFF;
            int nr = (r * a + br * (255 - a)) / 255;
            int ng = (g * a + bg_ * (255 - a)) / 255;
            int nb = (b * a + bb * (255 - a)) / 255;
            gfx_putpixel_rgb(px, py, ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | nb);
        }
    }
    if (out_bx) *out_bx = bx;
    if (out_w) *out_w = w;
    return 1;
}

static int f32_put_ttf(int x, int y, uint32_t cp, uint32_t color)
{
    int bx = 0, w = 0;
    if (!f32_blit_ttf(x, y, cp, color, 0, &bx, &w))
        return g_f32_ttf_size / 2;

    int adv = ttf64_get_char_advance(cp, g_f32_ttf_size);
    /* 与渲染定位同一取整规则: advance 至少要覆盖字形右缘(bx 可能为负),
     * 否则小字号下窄字会互相压住。 */
    int right_edge = bx + w + 1;
    if (adv < right_edge) adv = right_edge;
    return adv > 0 ? adv : w;
}

static int f32_put_ttf_term(int x, int y, uint32_t cp, uint32_t color)
{
    return f32_blit_ttf(x, y, cp, color, 1, 0, 0);
}

int f32_term_available(void) { return g_f32_term_loaded; }

void f32_set_terminal_face(int face)
{
    if (face && !g_f32_term_loaded) return;
    g_f32_term_mode = face ? 1 : 0;
}

int f32_get_terminal_face(void) { return g_f32_term_mode; }

/* 32 位从根分区加载完整 OpenMono Nerd。BSS 缓冲只读一次；失败时保持
 * UI face，不影响桌面其他文字。 */
int f32_term_load_from_disk(void)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max);
    extern void serial_puts(uint16_t port, const char *s);
    static int done = 0;
    if (done) return g_f32_term_loaded ? 0 : -1;
    done = 1;

    int n = ext2_64_read_file("/fonts/OpenMonoNerd-Regular.ttf",
                              g_f32_term_data, (uint32_t)sizeof(g_f32_term_data));
    if (n <= 0) {
        serial_puts(0x3F8, "[FONT32] OpenMono Nerd not found, terminal uses UI font\n");
        return -1;
    }
    if (ttf64_init_term(g_f32_term_data, (uint32_t)n) == 0 && ttf64_term_selftest() == 0) {
        g_f32_term_loaded = 1;
        serial_puts(0x3F8, "[FONT32] OpenMono Nerd loaded from /fonts\n");
        return 0;
    }
    ttf64_term_unload();
    serial_puts(0x3F8, "[FONT32] OpenMono Nerd rejected, terminal uses UI font\n");
    return -1;
}

/* 终端测宽严格按 cell，与 f32_draw_string 的 terminal 路径一致。 */
int f32_term_string_width(const char *str, uint16_t size)
{
    if (!g_f32_term_loaded || !str || size == 0) return 0;
    int cell = ttf64_get_term_advance('M', (int)size);
    if (cell < 4) cell = 4;
    int w = 0;
    const unsigned char *p = (const unsigned char *)str;
    while (*p) {
        uint32_t cp;
        if (p[0] < 0x80) { cp = p[0]; p += 1; }
        else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((uint32_t)(p[0]&0x1F)<<6)|(p[1]&0x3F); p += 2; }
        else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((uint32_t)(p[0]&0x0F)<<12)|((uint32_t)(p[1]&0x3F)<<6)|(p[2]&0x3F); p += 3;
        }
        else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = ((uint32_t)(p[0]&0x07)<<18)|((uint32_t)(p[1]&0x3F)<<12)|
                 ((uint32_t)(p[2]&0x3F)<<6)|(p[3]&0x3F); p += 4;
        }
        else { cp = p[0]; p += 1; }
        if (cp == '\n') continue;
        w += cell;
    }
    return w;
}

/* UTF-8 解码 + 逐字推进。非 ASCII(cp>=128) 当前没有字形, 跳过但留出宽度,
 * 避免汉字把后面的排版挤乱(与原先 16px 的推进量保持兼容)。 */
void f32_draw_string(int x, int y, const char *str, uint32_t color, uint16_t size)
{
    if (!str || (gfx_bpp != 32 && gfx_bpp != 16)) return;

    /* 终端 face：OpenMono Nerd 已加载时所有字符按同一 cell 推进，空格
     * 也用 cell（不能用 UI 字体的半角宽度），保证 ls/图标对齐。 */
    if (g_f32_term_mode && g_f32_term_loaded && size > 0) {
        g_f32_ttf_size = size;
        int asc, desc, gap;
        ttf64_get_metrics(size, &asc, &desc, &gap);
        if (asc > 0) g_f32_ttf_ascent = asc;
        ttf64_get_term_metrics(size, &asc, &desc, &gap);
        if (asc > 0) g_f32_term_ascent = asc;
        int cell = ttf64_get_term_advance('M', (int)size);
        if (cell < 4) cell = 4;

        int cx = x;
        while (*str) {
            uint32_t cp;
            const unsigned char *p8 = (const unsigned char *)str;
            if (p8[0] < 0x80) { cp = p8[0]; str += 1; }
            else if ((p8[0] & 0xE0) == 0xC0 && p8[1]) {
                cp = ((uint32_t)(p8[0] & 0x1F) << 6) | (p8[1] & 0x3F); str += 2;
            } else if ((p8[0] & 0xF0) == 0xE0 && p8[1] && p8[2]) {
                cp = ((uint32_t)(p8[0] & 0x0F) << 12) |
                     ((uint32_t)(p8[1] & 0x3F) << 6) | (p8[2] & 0x3F); str += 3;
            } else if ((p8[0] & 0xF8) == 0xF0 && p8[1] && p8[2] && p8[3]) {
                cp = ((uint32_t)(p8[0] & 0x07) << 18) |
                     ((uint32_t)(p8[1] & 0x3F) << 12) |
                     ((uint32_t)(p8[2] & 0x3F) << 6) | (p8[3] & 0x3F); str += 4;
            } else { cp = p8[0]; str += 1; }

            if (cp == '\n') { cx = x; continue; }
            if (cp == ' ') { cx += cell; continue; }
            int drawn = f32_put_ttf_term(cx, y, cp, color);
            /* OpenMono 没有 CJK；中文仍用 UI 字体兜底，但推进仍按 cell，
             * 避免后续 ASCII 列错位。 */
            if (!drawn && cp >= 128) f32_blit_ttf(cx, y, cp, color, 0, 0, 0);
            cx += cell;
        }
        return;
    }

    /* TTF 已加载 -> 走 TTF(字号真实生效、边缘由光栅化器决定);
     * 否则走点阵兜底。与 64 位 font64_draw_string 的分支逻辑一致。 */
    if (g_f32_ttf_loaded && size > 0) {
        g_f32_ttf_size = size;
        int asc, desc, gap;
        ttf64_get_metrics(size, &asc, &desc, &gap);
        if (asc > 0) g_f32_ttf_ascent = asc;

        int cx = x;
        while (*str) {
            uint32_t cp;
            const unsigned char *p8 = (const unsigned char *)str;
            if (p8[0] < 0x80) { cp = p8[0]; str += 1; }
            else if ((p8[0] & 0xE0) == 0xC0 && p8[1]) {
                cp = ((uint32_t)(p8[0] & 0x1F) << 6) | (p8[1] & 0x3F); str += 2;
            } else if ((p8[0] & 0xF0) == 0xE0 && p8[1] && p8[2]) {
                cp = ((uint32_t)(p8[0] & 0x0F) << 12) |
                     ((uint32_t)(p8[1] & 0x3F) << 6) | (p8[2] & 0x3F); str += 3;
            } else if ((p8[0] & 0xF8) == 0xF0 && p8[1] && p8[2] && p8[3]) {
                cp = ((uint32_t)(p8[0] & 0x07) << 18) |
                     ((uint32_t)(p8[1] & 0x3F) << 12) |
                     ((uint32_t)(p8[2] & 0x3F) << 6) | (p8[3] & 0x3F); str += 4;
            } else { cp = p8[0]; str += 1; }

            if (cp == ' ') { cx += g_f32_ttf_size / 2; continue; }
            cx += f32_put_ttf(cx, y, cp, color);
        }
        return;
    }

    int scale = size / 16;
    if (scale < 1) scale = 1;
    if (scale > F32_MAX_SCALE) scale = F32_MAX_SCALE;

    int cur_x = x;
    while (*str) {
        uint32_t cp;
        const unsigned char *p8 = (const unsigned char *)str;
        if (p8[0] < 0x80) { cp = p8[0]; str += 1; }
        else if ((p8[0] & 0xE0) == 0xC0 && p8[1]) {
            cp = ((uint32_t)(p8[0] & 0x1F) << 6) | (p8[1] & 0x3F); str += 2;
        } else if ((p8[0] & 0xF0) == 0xE0 && p8[1] && p8[2]) {
            cp = ((uint32_t)(p8[0] & 0x0F) << 12) |
                 ((uint32_t)(p8[1] & 0x3F) << 6) | (p8[2] & 0x3F); str += 3;
        } else if ((p8[0] & 0xF8) == 0xF0 && p8[1] && p8[2] && p8[3]) {
            cp = ((uint32_t)(p8[0] & 0x07) << 18) |
                 ((uint32_t)(p8[1] & 0x3F) << 12) |
                 ((uint32_t)(p8[2] & 0x3F) << 6) | (p8[3] & 0x3F); str += 4;
        } else { cp = p8[0]; str += 1; }

        if (cp < 128) {
            f32_draw_cp(cur_x, y, cp, color, scale);
            cur_x += 8 * scale;
        } else {
            /* 无 CJK 字形: 留一格宽度, 不画 */
            cur_x += 16;
        }
    }
}

/* 与 draw 的推进量严格一致, 否则居中/右对齐会偏。 */
int f32_string_width(const char *str, uint16_t size)
{
    if (!str) return 0;
    if (g_f32_ttf_loaded && size > 0) {
        int w = 0;
        const unsigned char *p = (const unsigned char *)str;
        while (*p) {
            uint32_t cp;
            if (p[0] < 0x80) { cp = p[0]; p += 1; }
            else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((uint32_t)(p[0]&0x1F)<<6)|(p[1]&0x3F); p += 2; }
            else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
                cp = ((uint32_t)(p[0]&0x0F)<<12)|((uint32_t)(p[1]&0x3F)<<6)|(p[2]&0x3F); p += 3;
            }
            else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { p += 4; w += size / 2; continue; }
            else { w += size / 2; p += 1; continue; }

            if (cp == ' ') { w += size / 2; continue; }
            int adv = ttf64_get_char_advance(cp, size);
            w += adv > 0 ? adv : size;
        }
        return w;
    }
    int scale = size / 16;
    if (scale < 1) scale = 1;
    if (scale > F32_MAX_SCALE) scale = F32_MAX_SCALE;

    int w = 0;
    const unsigned char *p = (const unsigned char *)str;
    while (*p) {
        if (p[0] < 0x80)               { w += 8 * scale; p += 1; }
        else if ((p[0] & 0xE0) == 0xC0 && p[1]) { w += 16; p += 2; }
        else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) { w += 16; p += 3; }
        else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { w += 16; p += 4; }
        else                           { w += 16; p += 1; }
    }
    return w;
}
