/* ============================================================================
 * 赫普OS - Hepu Desktop 桌面环境实现
 * 复现 Quickshell 核心功能
 * V0.10.160
 * ========================================================================== */

#include "hs_ui.h"
#include "hpdesk.h"
#include "spinlock.h"
#include "arch_port.h"
#include "hs_icons_data.h"   /* V0.57.0: 系统图标位图集(32x32 1bit) */
#include "hs_battery_glyph.h" /* 顶栏电池轮廓层: 由用户 2026-11-11 图标批次的线性横版电池生成 */
#ifdef __x86_64__
#include "firmware_info.h"
#include "acpi_battery.h"
#endif
#include "png64.h"
#include "jpeg64.h"

extern void vga_printf(const char *fmt, ...);
#include "l10n64.h"
#include "rtc64_api.h"
#include "hsqml.h"
#include "hs_apps.h"
#include "hs_simple_apps.h"
#include "hs_systools.h"
#include "hsinput.h"
#include "hs_ime.h"
#include "../../shared/desktop/desk_api.h"

/* 启动器/标题栏早于实现位置使用，统一在文件顶部声明。 */
static int hs_text_width(const char *s, int size);
static const char *hs_app_display_name(const char *name);
static void hs_launch_app_index(int idx);   /* I2: 启动器/侧栏统一启动 */

/* 内核堆释放: 文件内壁纸回滚路径先于局部 extern 声明调用, 顶部前置原型消除隐式声明 */
extern void kfree(void *ptr);

/* ----------------------------------------------------------------------------
 * 桌面视觉 token（1024x768 逻辑坐标）
 *
 * 只做“新代码/热点区域”的统一入口，不在这轮做全文件替换。目的很具体：
 * 现在同一个 12px 圆角在 Settings、控制中心、通知里各写一遍，改一处就会漂；
 * 顶栏高度也同时存在 32/36 两个口径。后续视觉批次一律先来这里取值。
 * -------------------------------------------------------------------------- */
#define HS_SP_XS     2
#define HS_SP_S      4
#define HS_SP_M      8
#define HS_SP_L      12
#define HS_SP_XL     16
#define HS_SP_2XL    24

#define HS_RADIUS_XS 4
#define HS_RADIUS_S  12
#define HS_RADIUS_M  17
#define HS_RADIUS_L  23
#define HS_RADIUS_XL 28

#define HS_ICON_S    16
#define HS_ICON_M    24
#define HS_ICON_L    32

#define HS_CONTROL_S 32
#define HS_CONTROL_M 40
#define HS_CONTROL_L 48
#define HS_CONTROL_XL 56

#define HS_BAR_HEIGHT_DEFAULT 32
#define HS_WEATHER_PAD 24

/* V0.13.10: 缺失接口恢复 — 切换器渲染前向声明 */
static void hs_switcher_render(void);

/* V0.13.39: 设置页使用 */
static void hs_itoa(int v, char *buf);

/* V0.13.14: 统一矢量图标引擎前向声明(窗口标题栏先于定义使用) */
static void hs_icon_settings(int x, int y, int size, uint32_t color);
void hs_icon_folder(int x, int y, int size, uint32_t color);
void hs_icon_doc(int x, int y, int size, uint32_t color);
static void hs_icon_terminal(int x, int y, int size, uint32_t color);
static void hs_icon_task(int x, int y, int size, uint32_t color);
static void hs_icon_browser(int x, int y, int size, uint32_t color);
static void hs_icon_editor(int x, int y, int size, uint32_t color);
static void hs_icon_calc(int x, int y, int size, uint32_t color);
static void hs_icon_store(int x, int y, int size, uint32_t color);
static void hs_icon_info(int x, int y, int size, uint32_t color);
void hs_icon_media(int x, int y, int size, uint32_t color);
void hs_icon_file(int x, int y, int size, uint32_t color);
static void hs_icon_bmp(int x, int y, int size, uint32_t color, const uint32_t *bits);
void hs_scrollbar_draw(int x, int track_y, int track_h, int offset, int max_scroll);

/* 窗口标题栏图标：统一使用用户提供的 32x32 线性图标位图集（hs_icons_data.h）。
 * 之前标题栏走一套自绘矢量图标，和侧边栏的应用抽屉不是同一套造型，用户能直接
 * 看出不一致。这里按应用标题映射到同一套图标，尺寸缩小到标题栏的 18px。 */
static const uint32_t *hs_window_icon_bits(const char *title)
{
    if (!title) return hs_ico_menu;
    if (strcmp(title, "Terminal") == 0)       return hs_ico_menu_bar;
    if (strcmp(title, "Files") == 0)          return hs_ico_home_v2;
    if (strcmp(title, "Browser") == 0)        return hs_ico_search;
    if (strcmp(title, "Settings") == 0)       return hs_ico_settings;
    if (strcmp(title, "Editor") == 0)         return hs_ico_mail;
    if (strcmp(title, "Calculator") == 0)     return hs_ico_add;
    if (strcmp(title, "Notes") == 0)          return hs_ico_doc_list;
    if (strcmp(title, "Task Manager") == 0)   return hs_ico_clock;
    if (strcmp(title, "App Store") == 0)      return hs_ico_grid_all;
    if (strcmp(title, "Device Manager") == 0) return hs_ico_sliders;
    if (strcmp(title, "Disk Manager") == 0)   return hs_ico_download;
    if (strcmp(title, "Log Viewer") == 0)     return hs_ico_read;
    if (strcmp(title, "Image") == 0)          return hs_ico_photo;
    if (strcmp(title, "Viewer") == 0)         return hs_ico_photo;
    if (strcmp(title, "About") == 0)          return hs_ico_person;
    return hs_ico_menu;
}

/* V0.13.10: 天气数据 (真实网络拉取, 渲染层消费) */
static char g_weather_temp[8];
static char g_weather_desc[24];
static int g_weather_ok = 0;

/* V0.13.10: 窗口切换器状态 (Alt+Tab LRU 卡片) */
static int g_sw_active = 0;
static int g_sw_sel = 0;
static int g_sw_count = 0;
static int g_sw_order[HS_MAX_WINDOWS];

/* 外部函数 */
/* ============================================================================
 * 绘制出口: 统一走当前桌面表面(desk_surface_t), 不再直接调 gfx64_*
 *
 * 为什么要有这一层: hpdesk 之前直接调 29 种 gfx64_* 函数 —— 那是"64 位自研的
 * 图形后端", 32 位靠 compat 层同名同签名硬凑。结果是"换一个桌面"必须先有
 * 另一套 gfx64_*, 用户自己想写个桌面根本接不进来。走 desk_surface_t 之后,
 * 后端由注册表决定, hpdesk 只是一份"桌面实现", 和其他人写的桌面地位相同。
 *
 * 取表面用懒加载: init 阶段(dsk_start 调 backend->init 时)已经置为运行态,
 * 所以第一次绘制就能拿到。万一拿不到(老路径 hpdesk_init 直调), 兜底回 gfx64_*,
 * 保证不炸 —— 这些兜底分支在新代码里不会再走到。
 * ========================================================================== */
/* 兜底路径要用的后端原语, 先声明再定义包装层(它们的正式 extern 在下面) */
extern uint32_t gfx64_get_pixel(int x, int y);
extern void    *gfx64_get_framebuffer(void);
extern int      gfx64_get_width(void);
extern int      gfx64_get_height(void);

static desk_surface_t *g_hs_s;
static desk_surface_t *hs_surf(void)
{
    if (!g_hs_s) g_hs_s = desk_active_surface();
    return g_hs_s;
}

static void hs_put_pixel(int x, int y, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->put_pixel(s, x, y, c); }
static uint32_t hs_get_pixel(int x, int y)
{ desk_surface_t *s = hs_surf(); return s ? s->get_pixel(s, x, y) : gfx64_get_pixel(x, y); }
static void hs_blend_pixel(int x, int y, uint32_t fg, int a)
{ desk_surface_t *s = hs_surf(); if (s) s->blend_pixel(s, x, y, fg, a); }
static void hs_fill_rect(int x, int y, int w, int h, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_rect(s, x, y, w, h, c); }
static void hs_draw_rect(int x, int y, int w, int h, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->draw_rect(s, x, y, w, h, c); }
static void hs_fill_rounded_rect(int x, int y, int w, int h, int r, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_rounded_rect(s, x, y, w, h, r, c); }
static void hs_draw_rounded_rect(int x, int y, int w, int h, int r, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->draw_rounded_rect(s, x, y, w, h, r, c); }
static void hs_fill_circle(int cx, int cy, int r, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_circle(s, cx, cy, r, c); }
static void hs_draw_line_aa(int x0, int y0, int x1, int y1, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->draw_line_aa(s, x0, y0, x1, y1, c); }
/* 这里要注意两个签名的差异: hpdesk 侧一直是 gfx64_fill_polygon(xs, ys, n, c)
 * 传两个数组, 而表面接口用交错数组 pts[2i]/pts[2i+1] —— 因为后端实现
 * (两个数组) 和调用方 (可以是任意桌面) 各有各的方便, 在接口层统一成一种,
 * 转换放在这里做一次, 不让每个桌面都写一遍。 */
static void hs_fill_polygon(const int *xs, const int *ys, int n, uint32_t c)
{
    desk_surface_t *s = hs_surf();
    int pts[64];
    if (!s || n <= 0) return;
    if (n > 32) n = 32;
    for (int i = 0; i < n; i++) { pts[2 * i] = xs[i]; pts[2 * i + 1] = ys[i]; }
    s->fill_polygon(s, pts, n, c);
}
static void hs_fill_round_rect_aa(int x, int y, int w, int h, int r, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_round_rect_aa(s, x, y, w, h, r, c); }
static void hs_fill_round_rect_argb(void *buf, int bw, int bh, int x, int y,
                                    int w, int h, int r, uint32_t c, int corners)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_round_rect_argb(s, buf, bw, bh, x, y, w, h, r, c, corners); }
static __attribute__((unused)) void hs_blur_region(int x, int y, int w, int h, int rad, uint32_t ov, int oa)
{ desk_surface_t *s = hs_surf(); if (s) s->blur_region(s, x, y, w, h, rad, ov, oa); }
static void hs_fill_circle_gradient(int cx, int cy, int r, uint32_t c1, uint32_t c2)
{ desk_surface_t *s = hs_surf(); if (s) s->fill_circle_gradient(s, cx, cy, r, c1, c2); }
static void hs_draw_circle(int cx, int cy, int r, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->draw_circle(s, cx, cy, r, c); }
static void hs_draw_arc(int cx, int cy, int r, int a0, int a1, uint32_t c)
{ desk_surface_t *s = hs_surf(); if (s) s->draw_arc(s, cx, cy, r, a0, a1, c); }
static void hs_target_begin(void *buf, int w, int h, int ox, int oy)
{ desk_surface_t *s = hs_surf(); if (s) s->target_begin(s, buf, w, h, ox, oy); }
static void hs_target_end(void)
{ desk_surface_t *s = hs_surf(); if (s) s->target_end(s); }
static void hs_set_target_front(void)
{ desk_surface_t *s = hs_surf(); if (s) s->set_target_front(s); }
static void hs_set_target_back(void)
{ desk_surface_t *s = hs_surf(); if (s) s->set_target_back(s); }
/* §5-4 附: 前台已交给用户进程时, 内核不再提交任何像素 —— 否则就是两个写者。
 * owner 为 -1 表示前台在内核手里(常态), 这一行判断为假, 绘制路径与以前逐字节一致。
 * 检查放函数入口而不是散布到调用点: present 的调用点很多, 散着改迟早漏一处。 */
extern int desk_fb_owner_pid(void);
static void hs_present(void)
{ if (desk_fb_owner_pid() >= 0) return; desk_surface_t *s = hs_surf(); if (s) s->present(s); }
static void hs_present_region(int x, int y, int w, int h)
{ if (desk_fb_owner_pid() >= 0) return; desk_surface_t *s = hs_surf(); if (s) s->present_region(s, x, y, w, h); }
static void hs_clip_set(int x, int y, int w, int h)
{ desk_surface_t *s = hs_surf(); if (s) s->clip_set(s, x, y, w, h); }
static void hs_clip_disable(void)
{ desk_surface_t *s = hs_surf(); if (s) s->clip_disable(s); }
/* 两个签名不一样要当心: hpdesk 侧一直是 gfx64_blend_image(src, sw, sh, dx, dy, op)
 * (源在前), 而表面接口按"目标在前"排成 (x, y, src, sw, sh, alpha)。这里不是简单
 * 转发, 是重排 —— 之前 gfx64_blend_image 的转发壳就是因为参数整体错位,
 * 把 x 当成了 framebuffer 地址, 导致混合被静默跳过(顶栏半透明从来没生效过)。 */
static void hs_blend_image(void *src, int sw, int sh, int dx, int dy, int op)
{
    desk_surface_t *s = hs_surf();
    if (s) s->blend_image(s, dx, dy, (const uint8_t *)src, sw, sh, op);
}
static void hs_blend_image_sub(void *src, int sw, int sh, int sx, int sy,
                               int w, int h, int dx, int dy, int op)
{ desk_surface_t *s = hs_surf(); if (s) s->blend_image_sub(s, src, sw, sh, sx, sy, w, h, dx, dy, op); }
static int hs_get_width(void)
{ desk_surface_t *s = hs_surf(); return s ? s->width : gfx64_get_width(); }
static int hs_get_height(void)
{ desk_surface_t *s = hs_surf(); return s ? s->height : gfx64_get_height(); }
static uint8_t *hs_get_framebuffer(void)
{ desk_surface_t *s = hs_surf(); return s ? s->framebuffer(s) : (uint8_t *)gfx64_get_framebuffer(); }

extern void gfx64_fill_rect(int x, int y, int w, int h, uint32_t color);
extern void gfx64_put_pixel(int x, int y, uint32_t color);
extern void gfx64_draw_rect(int x, int y, int w, int h, uint32_t color);
extern void gfx64_fill_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color);
extern void gfx64_draw_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color);
extern void vg_stroke_round_rect(int x, int y, int w, int h, int r, int width, uint32_t color);
extern void gfx64_fill_round_rect_aa(int x, int y, int w, int h, int radius, uint32_t color);
extern void gfx64_blur_region(int x, int y, int w, int h, int blur_radius, uint32_t overlay_color, int overlay_alpha);
extern void gfx64_fill_circle_gradient(int cx, int cy, int r, uint32_t c1, uint32_t c2);
extern uint32_t gfx64_get_pixel(int x, int y);
extern void font64_draw_string(void *fb, int fw, int fh,
                               int x, int y, const char *str,
                               uint32_t color, uint16_t size);
/* 锁屏溶解: 字体层临时 alpha, 调用后必须恢复 255。 */
extern void font64_set_alpha(int alpha);
#ifdef __x86_64__
extern int gfx64_measure_text(const char *str, int size);
#endif
extern void *gfx64_get_framebuffer(void);
extern int gfx64_get_width(void);
extern int gfx64_get_height(void);
extern void vga_puts(const char *s);

/* SMP渲染锁：防止多CPU同时渲染导致竞争 */
/* V0.55.1: 这里的 g_render_lock 从未被任何代码加/解锁, 属残留死代码, 已移除。
 * 桌面为单线程渲染(中断不上桌面 API), 当前无需互斥; 若将来做多线程渲染需重新引入。 */

/* 字符串函数兼容 */
extern int strcmp(const char *s1, const char *s2);
extern char *strstr(const char *h, const char *n);
extern char *strcpy(char *dst, const char *src);
#define str_cmp strcmp
#define str_cpy strcpy

/* RTC 原始 UTC 接口（仅诊断日志用；界面展示统一走 rtc64_api.h 的本地时间）。 */
extern uint8_t rtc64_get_seconds(void);
extern uint8_t rtc64_get_minutes(void);
extern uint8_t rtc64_get_hours(void);
extern uint8_t rtc64_get_day(void);
extern uint8_t rtc64_get_month(void);
extern uint16_t rtc64_get_year(void);

/* 解析 system.conf 里的整数键：匹配行首 "key="，允许前后空白与负号。 */
static int hs_conf_parse_int(const char *buf, int len, const char *key, int *out)
{
    int klen = 0;
    while (key[klen]) klen++;
    int i = 0;
    while (i < len) {
        int ls = i;
        while (i < len && buf[i] != '\n' && buf[i] != '\r') i++;
        int le = i;
        while (i < len && (buf[i] == '\n' || buf[i] == '\r')) i++;
        while (ls < le && (buf[ls] == ' ' || buf[ls] == '\t')) ls++;
        if (le - ls <= klen) continue;
        int match = 1;
        for (int k = 0; k < klen; k++) {
            if (buf[ls + k] != key[k]) { match = 0; break; }
        }
        if (!match) continue;
        int p = ls + klen;
        while (p < le && (buf[p] == ' ' || buf[p] == '\t')) p++;
        if (p >= le || buf[p] != '=') continue;
        p++;
        while (p < le && (buf[p] == ' ' || buf[p] == '\t')) p++;
        int neg = 0;
        if (p < le && (buf[p] == '-' || buf[p] == '+')) {
            neg = (buf[p] == '-');
            p++;
        }
        if (p >= le || buf[p] < '0' || buf[p] > '9') continue;
        int v = 0;
        while (p < le && buf[p] >= '0' && buf[p] <= '9') {
            v = v * 10 + (buf[p] - '0');
            p++;
        }
        *out = neg ? -v : v;
        return 1;
    }
    return 0;
}

/* 诊断日志用：手写日期时间串，避开 64 位 vga_printf 不支持 %0Nd 宽度。 */
static void hs_dt_text(char *out, int y, int mo, int d, int h, int mi, int s)
{
    int n = 0;
    out[n++] = (char)('0' + (y / 1000) % 10);
    out[n++] = (char)('0' + (y / 100) % 10);
    out[n++] = (char)('0' + (y / 10) % 10);
    out[n++] = (char)('0' + y % 10);
    out[n++] = '-';
    out[n++] = (char)('0' + (mo / 10) % 10);
    out[n++] = (char)('0' + mo % 10);
    out[n++] = '-';
    out[n++] = (char)('0' + (d / 10) % 10);
    out[n++] = (char)('0' + d % 10);
    out[n++] = ' ';
    out[n++] = (char)('0' + (h / 10) % 10);
    out[n++] = (char)('0' + h % 10);
    out[n++] = ':';
    out[n++] = (char)('0' + (mi / 10) % 10);
    out[n++] = (char)('0' + mi % 10);
    out[n++] = ':';
    out[n++] = (char)('0' + (s / 10) % 10);
    out[n++] = (char)('0' + s % 10);
    out[n] = 0;
}

/* P1-5: 从 /system.conf 读取 utc_offset_min（旧键 tz_min 兼容），缺省 +480。 */
static void hs_tz_init(void)
{
    char buf[256];
    int n = ext2_64_read_file("/system.conf", (uint8_t *)buf, (uint32_t)sizeof(buf) - 1);
    if (n < 0) n = 0;
    buf[n] = 0;
    int off = 480;
    const char *src = "default";
    int v = 0;
    if (n > 0 && hs_conf_parse_int(buf, n, "utc_offset_min", &v)) {
        off = v;
        src = "system.conf";
    } else if (n > 0 && hs_conf_parse_int(buf, n, "tz_min", &v)) {
        off = v;
        src = "system.conf(tz_min legacy)";
    }
    rtc64_set_utc_offset_min(off);
    vga_printf("[TZ] utc_offset_min=%d source=%s\n",
               rtc64_get_utc_offset_min(), src);
}

/* 桌面上的日期标签原来写死字面量 "October 15, Thursday" —— 时间走 RTC 是真的,
 * 日期却是常量, 32/64 都一样。这里按本地 RTC 实值拼 "November 16, Sunday"。
 * 手写拼接而不用 snprintf: 32 位兼容层没有格式化输出。 */
static void hs_date_label(char *out, int max)
{
    static const char *MON[] = {
        "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    static const char *WD[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
    };
    /* 中文日期：月份/星期名不在 L10N_STR_* 表里（那是整句文案），
     * 这里按当前语言选表。l10n64_get_lang(): 0=zh, 1=en。 */
    static const char *MON_ZH[] = {
        "1月", "2月", "3月", "4月", "5月", "6月",
        "7月", "8月", "9月", "10月", "11月", "12月"
    };
    /* M4: 改用"星期X"。早期注释称"星"缺字已过时：cjk16 3,755 字与
     * font_cjk_big.h 均含 U+661F 星、U+671F 期；TTF 缺字时点阵兜底。 */
    static const char *WD_ZH[] = {
        "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"
    };
    extern int l10n64_get_lang(void);
    int zh = (l10n64_get_lang() == 0);
    rtc64_local_time_t lt;
    rtc64_local_get_time(&lt);
    int mo = (int)lt.month, d = (int)lt.day, w = (int)lt.weekday;
    if (mo < 1 || mo > 12) mo = 1;
    if (d < 1 || d > 31) d = 1;
    if (w < 1 || w > 7) w = 1;
    int n = 0;
    if (zh) {
        /* "11月18日 星期三" —— 中文按 月/日/星期 顺序，不用逗号 */
        for (const char *q = MON_ZH[mo - 1]; *q && n < max - 1; q++) out[n++] = *q;
        if (d >= 10 && n < max - 2) out[n++] = (char)('0' + (d / 10));
        if (n < max - 1) out[n++] = (char)('0' + (d % 10));
        if (n < max - 3) {
            out[n++] = (char)0xE6; out[n++] = (char)0x97; out[n++] = (char)0xA5; /* 日 */
        }
        if (n < max - 1) out[n++] = ' ';
        for (const char *q = WD_ZH[w - 1]; *q && n < max - 1; q++) out[n++] = *q;
    } else {
        const char *mn = MON[mo - 1];
        const char *wn = WD[w - 1];
        for (const char *q = mn; *q && n < max - 1; q++) out[n++] = *q;
        if (n < max - 1) out[n++] = ' ';
        if (d >= 10 && n < max - 2) out[n++] = (char)('0' + (d / 10));
        if (n < max - 1) out[n++] = (char)('0' + (d % 10));
        if (n < max - 1) out[n++] = ',';
        if (n < max - 1) out[n++] = ' ';
        for (const char *q = wn; *q && n < max - 1; q++) out[n++] = *q;
    }
    out[n] = 0;
}

/* 内存 */
extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);

/* SMP */
extern uint32_t smp_get_cpu_count(void);

/* PIT 毫秒计数 (窗口打开动画, 对齐 Clavis 200ms) */
extern uint64_t pit64_get_ticks(void);

/* 自适应缩放辅助函数（基准1024x768，纯整数运算避免FPU状态问题）
 * g_ui_scale_pct: 用户选择的界面缩放百分比(100/125/150/200), 与分辨率解耦。
 * 物理像素 = 逻辑像素 * (screen_w/1024) * (pct/100)
 * 把缩放做成显式因子后, 分辨率变了不会再顺带改变"组件相对大小",
 * 用户也能在设置里单独放大界面(字体是矢量光栅化, 放大是重画不是拉伸)。 */
int g_ui_scale_pct = 100;

/* 给桌面运行时(desk_runtime.c)读的缩放提示: 它是 COMMON 层, 不该直接
 * 引用 g_ui_scale_pct 这个 hpdesk 私有全局, 所以由 hpdesk 自己导出。 */
uint32_t desk_scale_hint(void)
{
    return (uint32_t)g_ui_scale_pct;
}
/* 1=缩放跟随分辨率自动(默认), 0=用户在 Display 页手动选过档位 */
int g_disp_scale_auto = 1;
int g_disp_scale_auto_pct = 100;
/* 物理 = 逻辑 * (pct/100), 与分辨率无关 —— 这就是 Windows 的 DIP 语义:
 * 1 DIP 在 150% 下就是 1.5 物理像素, 逻辑画布 = 屏宽/1.5(1920 屏上是 1280)。
 * 旧式 (v * screen_w / 1024 * pct / 100) 把基准分辨率重复乘了一次,
 * 150% 在 1920 屏上实际放大 2.81 倍, 逻辑画布被压到 682x512,
 * 侧栏(500逻辑)+天气卡 根本装不下 —— 200% 装不下的是同一个错。 */
static int hs_sx(int v) { return (v * g_ui_scale_pct) / 100; }
static int hs_sy(int v) { return (v * g_ui_scale_pct) / 100; }
static int hs_s(int v)  {
    int sx = (v * g_ui_scale_pct) / 100;
    int sy = (v * g_ui_scale_pct) / 100;
    return (sx < sy) ? sx : sy;
}

/* 供其他模块(hs_apps.c / hs_systools64.c)使用的缩放入口。
 * hs_sx/hs_sy 是 hpdesk.c 内的 static, 跨文件拿不到;
 * 窗口创建尺寸必须和桌面的缩放语义同源, 否则两套 DPI 会打架。 */
int hs_ui_sx(int v) { return hs_sx(v); }
int hs_ui_sy(int v) { return hs_sy(v); }

/* 全局实例 */
hpdesk_t g_shell;

/* 渲染帧计数 (动画时基, 桌面循环约 60fps) */
static uint32_t g_frame_no;
int g_hpdesk_trace_frames = 0;
static int g_trace_this_frame = 0;
/* PERF 诊断: 每帧实际走哪条路径 (delta 由 [PERF] 每 300 帧输出) */
static uint32_t g_pd_full, g_pd_full_dirty, g_pd_full_anim, g_pd_dirty, g_pd_cursor, g_pd_skip;

/* 前向声明（定义在后面） */
static int g_sidebar_tab;
static int g_sidebar_collapsed;   /* 侧栏收起: 只留左边缘一条把手 */
static int g_island_expanded;
/* V0.55.0 P0: 灵动岛展开/收起缓动 (ease-out cubic, 0..100) */
static int g_island_t = 0;        /* 当前进度: 0=收起 100=展开 */
static int g_island_target = 0;   /* 目标进度 */
static int hs_ease_out_cubic(int p)
{
    if (p <= 0) return 0;
    if (p >= 100) return 100;
    int m = 100 - p;
    return 100 - (m * m * m) / 10000;
}

/* V0.55.0 P0: 弹出浮层滑入缓动 (0..100, 与灵动岛共用 ease-out cubic) */
static int g_menu_t = 0, g_menu_target = 0;
static int g_color_t = 0, g_color_target = 0;

static void hs_pop_tick(int *t, int *target)
{
    if (*t == *target) return;
    int step = 10;
    if (*t < *target) { *t += step; if (*t > *target) *t = *target; }
    else { *t -= step; if (*t < *target) *t = *target; }
}

static void hs_island_tick(void)
{
    if (g_island_t == g_island_target) return;
    int step = 8;   /* ≈120ms @60fps */
    if (g_island_t < g_island_target) {
        g_island_t += step;
        if (g_island_t > g_island_target) g_island_t = g_island_target;
    } else {
        g_island_t -= step;
        if (g_island_t < g_island_target) g_island_t = g_island_target;
    }
    vga_printf("[P0] island t=%d\n", g_island_t);
}
int g_pending_app;

/* V0.55: 侧栏滚动 (对齐 Clavis SidebarFlickable: 垂直滚动+细滚动条)
 * 基准单位(1024x768), 渲染时经 hs_sy 缩放; 仅内容溢出的标签页生效 */
static int g_sidebar_scroll = 0;

/* niri 式横向滚动列: 每工作区独立记录当前/目标横向偏移。 */
static int g_col_scroll[HS_MAX_WORKSPACES];
static int g_snapshot_hide_clock = 0;
static int g_col_scroll_target[HS_MAX_WORKSPACES];
static void hs_columns_ensure_visible(hs_window_t *w);
static int hs_work_top(void);
static int hs_work_bottom(void);
static int hs_columns_tick(void);
static void hs_columns_cycle_focus(int dir);

/* V0.56: 程序化壁纸 (对齐 Clavis Wallpaper 切换 + matugen 壁纸取色)
 * 0=Classic 纯色(默认, 保回归稳定) 1=Dusk 紫橙落日 2=Ocean 青蓝渐变;
 * 切换到非 Classic 后下一帧壁纸绘制完成即采样网格提取源色并应用主题 */
/* V0.59.26: 壁纸选择统一到 g_wp_sel(定义在壁纸加载区), 旧的 g_wallpaper_style 已移除 */
static int g_wallpaper_dirty = 0;
#define WP_IMG_COUNT 3

/* V0.55.0: 桌面背景色预设色板 + 持久化 (Settings/Appearance 页与右键面板共用) */
static int g_color_panel_visible = 0;

static const uint32_t g_color_presets[9] = {
    0xF7F3EA, 0xFAF6EE, 0xE8DFD0,   /* 暖白系 */
    0x1C1B1F, 0x243447, 0x2E3440,   /* 深灰系 */
    0x0B3B4F, 0x1B3A2F, 0x3A1F2B,   /* 冷蓝 / 松绿 / 酒红 */
};

/* 把 "#RRGGBB" 写进配置文件的 Theme.background 行 */
static void hs_save_bg_color(uint32_t c)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
    static char buf[4096];
    static const char hx[] = "0123456789ABCDEF";

    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, 4095);
    if (n <= 0) return;
    buf[n] = 0;

    char hex[8];
    hex[0] = '#';
    hex[1] = hx[(c >> 20) & 0xF];
    hex[2] = hx[(c >> 16) & 0xF];
    hex[3] = hx[(c >> 12) & 0xF];
    hex[4] = hx[(c >> 8) & 0xF];
    hex[5] = hx[(c >> 4) & 0xF];
    hex[6] = hx[c & 0xF];
    hex[7] = 0;

    for (int i = 0; i + 12 < n; i++) {
        if (buf[i] == 'b' && buf[i+1] == 'a' && buf[i+2] == 'c' &&
            buf[i+3] == 'k' && buf[i+4] == 'g' && buf[i+5] == 'r' &&
            buf[i+6] == 'o' && buf[i+7] == 'u' && buf[i+8] == 'n' &&
            buf[i+9] == 'd' && buf[i+10] == ':') {
            int j = i + 10;
            while (j < n && buf[j] != '#' && buf[j] != '\n') j++;
            if (j < n && buf[j] == '#' && j + 7 <= n) {
                for (int k = 0; k < 7; k++) buf[j + k] = hex[k];
                ext2_64_write_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, (uint32_t)n);
            }
            break;
        }
    }
}

/* V0.59.26: 壁纸选择持久化。config.hsqml 里写一行 wallpaper: N (0-5)。
 * 读不到就回 0(默认沿用现在这张 PNG)。 */
static int hs_wp_read_cfg(void)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    static char buf[1024];
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, 1023);
    if (n <= 0) return 0;
    buf[n] = 0;
    for (int i = 0; i + 9 < n; i++) {
        if (buf[i]=='w'&&buf[i+1]=='a'&&buf[i+2]=='l'&&buf[i+3]=='l'&&
            buf[i+4]=='p'&&buf[i+5]=='a'&&buf[i+6]=='p'&&buf[i+7]=='e'&&
            buf[i+8]=='r'&&buf[i+9]==':') {
            int j = i + 10;
            while (j < n && (buf[j] == ' ' || buf[j] == '\t')) j++;
            int v = 0, got = 0;
            while (j < n && buf[j] >= '0' && buf[j] <= '9') { v = v * 10 + (buf[j]-'0'); j++; got = 1; }
            if (got) return (v >= 0 && v <= WP_IMG_COUNT + 2) ? v : 0;
            return 0;
        }
    }
    return 0;
}

static void hs_wp_save_cfg(int sel)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
    static char buf[4096];
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, 4095);
    if (n <= 0) return;
    buf[n] = 0;
    char digit = (char)('0' + sel);
    for (int i = 0; i + 9 < n; i++) {
        if (buf[i]=='w'&&buf[i+1]=='a'&&buf[i+2]=='l'&&buf[i+3]=='l'&&
            buf[i+4]=='p'&&buf[i+5]=='a'&&buf[i+6]=='p'&&buf[i+7]=='e'&&
            buf[i+8]=='r'&&buf[i+9]==':') {
            int j = i + 10;
            while (j < n && (buf[j] == ' ' || buf[j] == '\t')) j++;
            if (j < n && buf[j] >= '0' && buf[j] <= '9') buf[j] = digit;
            else if (j < n && buf[j] == '\n') {
                buf[j] = digit;   /* 空值: 直接补上 */
            }
            ext2_64_write_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, (uint32_t)n);
            return;
        }
    }
    /* 没有 wallpaper 行: 在 background 行后面插一行。
     * 第一版只改"已存在的行", 而默认配置里根本没有这一行, 切换壁纸悄悄不落盘;
     * 第二版插入时把长度算错, 直接吃掉了下一行的 "panel_bg: ..." —— 现在用
     * memmove 搬一次, 插入定长 18 字节, 不再逐字节错位拼接。 */
    for (int i = 0; i + 12 < n; i++) {
        if (buf[i]=='b'&&buf[i+1]=='a'&&buf[i+2]=='c'&&buf[i+3]=='k'&&
            buf[i+4]=='g'&&buf[i+5]=='r'&&buf[i+6]=='o'&&buf[i+7]=='u'&&
            buf[i+8]=='n'&&buf[i+9]=='d'&&buf[i+10]==':') {
            int j = i;
            while (j < n && buf[j] != '\n') j++;      /* j 指向该行行尾 */
            if (j >= n || n + 19 >= 4095) return;
            /* 插在行尾之后: "\n    wallpaper: N" 共 18 字节 */
            char ins[19];
            ins[0] = '\n';
            ins[1] = ' '; ins[2] = ' '; ins[3] = ' '; ins[4] = ' ';
            ins[5] = 'w'; ins[6] = 'a'; ins[7] = 'l'; ins[8] = 'l';
            ins[9] = 'p'; ins[10] = 'a'; ins[11] = 'p'; ins[12] = 'e';
            ins[13] = 'r'; ins[14] = ':'; ins[15] = ' '; ins[16] = digit;
            ins[17] = '\n'; ins[18] = 0;
            int L = 18;
            for (int k = n; k > j; k--) buf[k + L] = buf[k];
            for (int k = 0; k < L; k++) buf[j + 1 + k] = ins[k];
            n += L;
            buf[n] = 0;
            ext2_64_write_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, (uint32_t)n);
            return;
        }
    }
}

/* 壁纸布局持久化：wallpaper_layout: 0..4。模板已含该键；旧配置缺键时
 * 不做插入，保持 hsqml 结构完整，运行时退回默认 Fill。 */
static int hs_wp_layout_read_cfg(void)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    static char lbuf[4096];
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)lbuf, 4095);
    if (n <= 0) return 0;
    lbuf[n] = 0;
    for (int i = 0; i + 18 < n; i++) {
        if (lbuf[i]=='w'&&lbuf[i+1]=='a'&&lbuf[i+2]=='l'&&lbuf[i+3]=='l'&&
            lbuf[i+4]=='p'&&lbuf[i+5]=='a'&&lbuf[i+6]=='p'&&lbuf[i+7]=='e'&&
            lbuf[i+8]=='r'&&lbuf[i+9]=='_'&&lbuf[i+10]=='l'&&lbuf[i+11]=='a'&&
            lbuf[i+12]=='y'&&lbuf[i+13]=='o'&&lbuf[i+14]=='u'&&lbuf[i+15]=='t'&&
            lbuf[i+16]==':' ) {
            int j = i + 17;
            while (j < n && (lbuf[j] == ' ' || lbuf[j] == '\t')) j++;
            if (j < n && lbuf[j] >= '0' && lbuf[j] <= '9')
                return (lbuf[j] - '0' <= 4) ? (lbuf[j] - '0') : 0;
            return 0;
        }
    }
    return 0;
}

static void hs_wp_layout_save_cfg(int v)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
    static char lbuf[4096];
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)lbuf, 4095);
    if (n <= 0) return;
    lbuf[n] = 0;
    for (int i = 0; i + 18 < n; i++) {
        if (lbuf[i]=='w'&&lbuf[i+1]=='a'&&lbuf[i+2]=='l'&&lbuf[i+3]=='l'&&
            lbuf[i+4]=='p'&&lbuf[i+5]=='a'&&lbuf[i+6]=='p'&&lbuf[i+7]=='e'&&
            lbuf[i+8]=='r'&&lbuf[i+9]=='_'&&lbuf[i+10]=='l'&&lbuf[i+11]=='a'&&
            lbuf[i+12]=='y'&&lbuf[i+13]=='o'&&lbuf[i+14]=='u'&&lbuf[i+15]=='t'&&
            lbuf[i+16]==':') {
            int j = i + 17;
            while (j < n && (lbuf[j] == ' ' || lbuf[j] == '\t')) j++;
            if (j < n && (lbuf[j] >= '0' && lbuf[j] <= '9')) {
                lbuf[j] = (char)('0' + (v < 0 ? 0 : (v > 4 ? 4 : v)));
                ext2_64_write_file("/etc/hepushell/config.hsqml", (uint8_t *)lbuf, (uint32_t)n);
            }
            break;
        }
    }
}

/* 侧栏收起状态持久化：把 config.hsqml 里 sidebar_collapsed: 后的单个数字改掉。
 * 键缺失时不做追加（模板里已含），避免在语句中间插入破坏 hsqml。 */
static void hs_save_sidebar_collapsed(int v)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
    static char sbuf[4096];
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)sbuf, 4095);
    if (n <= 0) return;
    sbuf[n] = 0;
    for (int i = 0; i + 17 < n; i++) {
        if (sbuf[i] == 's' && sbuf[i+1] == 'i' && sbuf[i+2] == 'd' && sbuf[i+3] == 'e' &&
            sbuf[i+4] == 'b' && sbuf[i+5] == 'a' && sbuf[i+6] == 'r' && sbuf[i+7] == '_' &&
            sbuf[i+8] == 'c' && sbuf[i+9] == 'o' && sbuf[i+10] == 'l' && sbuf[i+11] == 'l' &&
            sbuf[i+12] == 'a' && sbuf[i+13] == 'p' && sbuf[i+14] == 's' &&
            sbuf[i+15] == 'e' && sbuf[i+16] == 'd' && sbuf[i+17] == ':') {
            int j = i + 18;
            while (j < n && (sbuf[j] == ' ' || sbuf[j] == '\t')) j++;
            if (j < n && (sbuf[j] == '0' || sbuf[j] == '1')) {
                sbuf[j] = v ? '1' : '0';
                ext2_64_write_file("/etc/hepushell/config.hsqml", (uint8_t *)sbuf, (uint32_t)n);
            }
            break;
        }
    }
}

/* 右键菜单: 由 g_ctx(见下) 统一承载, 旧的 g_context_menu_* 那套已下线 */
/* V0.13.39: 通知位置配置 (0=右上 1=左上 2=右下 3=左下) */
static int g_notif_pos = 2;   /* 0=右上 1=左上 2=右下 3=左下; 默认右下 */

/* 窗口拖拽状态（定义在后面） */
/* 右键菜单状态(定义提前: hpdesk_handle_click 在渲染函数之前就要用到) */
#define HS_CTX_MAX 9
static struct {
    int open;
    int x, y, w, h;
    int count;
    int owner;                        /* 0=桌面 1=Files 2=通用窗口 */
    char label[HS_CTX_MAX][28];
    int  id[HS_CTX_MAX];
} g_ctx;

#define HS_CTX_D_REFRESH 0
#define HS_CTX_D_FILES   1
#define HS_CTX_D_SETTING 2
#define HS_CTX_D_TASK    3
#define CUR_ARROW 0
#define CUR_LINK  1
#define CUR_TEXT  2
#define CUR_MOVE  3
#define CUR_SIZE_H 4
#define CUR_SIZE_V 5
#define CUR_SIZE_D 6
#define CUR_WAIT 7
#define CUR_NO   8

static int  hs_ctx_hit_item(int x, int y);
static void hs_ctx_menu_render(void);
void hs_ctx_close(void);
void hs_ctx_open(int x, int y, const char *const *labels, const int *ids, int n, int owner);
void hpdesk_right_click(int x, int y);

static int  hs_window_edge_flags(const hs_window_t *w, int x, int y);
static void hs_window_resize_begin_at(hs_window_t *w, int x, int y, int edges);
static void hs_window_resize_move(int x, int y);
static void hs_window_resize_end(void);

static hs_window_t *g_drag_window;
static int g_drag_offset_x;
static int g_drag_offset_y;
static int g_dragging;

/* OBS-02: 窗口边缘拖拽缩放。g_resize_edges 位: 1=左 2=右 4=上 8=下。 */
static hs_window_t *g_resize_window;
static int g_resizing;
static int g_resize_edges;
static int g_resize_start_x, g_resize_start_y;
static int g_resize_start_wx, g_resize_start_wy;
static int g_resize_start_w, g_resize_start_h;

/* 设置窗口当前页面 */
static int g_content_dirty;   /* 定义在文件后部, 此处前向声明供设置页使用 */
static int g_acct_pw_btn_x = 0, g_acct_pw_btn_y = 0; /* V0.62: 改密码按钮 */
static int g_acct_pw_mode = 0;      /* V0.62: 0=浏览, 1=输入新密码 */
static char g_acct_pw_buf[56];
static int g_acct_pw_len = 0;
static char g_acct_pw_msg[64];
static int g_screensaver_min = 0;      /* V0.62: 屏保超时分钟数, 0=关闭 */
static uint64_t g_last_activity_ts = 0; /* V0.62: 最近一次用户输入时间 */
static int g_screensaver_active = 0;  /* V0.62: 屏保是否已进入 */
static int g_settings_page = 0;  /* 0=Appearance, 1=Panels, 2=System, 3=About, 4=Display, 5=Accounts, 6=Battery */
#define HS_SETTINGS_PAGE_BATTERY 6
#define HS_SETTINGS_PAGE_INPUT 7
#define HS_SETTINGS_NAV_COUNT 8
/* Display 页缩放按钮的渲染位置: 命中测试直接复用, 不另算一套坐标 */
static int g_disp_scale_btn_x = 0, g_disp_scale_btn_y = 0;
/* 分辨率档位(点选后写 ESP 的 HEPBOOT.CFG, 重启生效) */
static int g_disp_ss_btn_x = 0, g_disp_ss_btn_y = 0; /* V0.62: 屏保设置按钮 */
static int g_disp_res_btn_x = 0, g_disp_res_btn_y = 0;
static int g_disp_req_btn_x = 0, g_disp_req_btn_y = 0;
static int g_disp_req_src = 0;  /* 1=LBA32 HPDM, 2=HEPBOOT.CFG resolution= */
static int g_disp_res_w[4] = {1024, 1280, 1920, 2048};
static int g_disp_res_h[4] = {768, 720, 1080, 1536};
/* P2: 1 = 当前图形后端有真实的运行时模式表(Bochs VBE/dispi)；
 * 0 = 只能写 HEPBOOT.CFG 重启生效。UI 文案与点击行为都读这一个开关。 */
static int g_disp_res_live = 0;
static char g_disp_msg[48];

static void hs_disp_refresh_modes(void)
{
    g_disp_res_live = 0;
    g_disp_res_w[0] = 1024; g_disp_res_h[0] = 768;
    g_disp_res_w[1] = 1280; g_disp_res_h[1] = 720;
    g_disp_res_w[2] = 1920; g_disp_res_h[2] = 1080;
    g_disp_res_w[3] = 2048; g_disp_res_h[3] = 1536;
#ifdef __x86_64__
    {
        extern int gfx64_runtime_mode_count(void);
        extern int gfx64_runtime_mode_at(int idx, int *out_w, int *out_h);
        if (gfx64_runtime_mode_count() == 0) {
            /* M70: 无运行时后端（真机 legacy / 无 dispi）时，按钮取引导器
             * 写的固件模式表；表里没有的模式点了也没意义。 */
            volatile unsigned *ml = (volatile unsigned *)0x6100;
            unsigned cnt = ml[0];
            if (cnt > 16) cnt = 0;
            /* M70-5b: 0x6100 是枚举顺序（UEFI GOP 常见升序，legacy 是探测顺序），
             * 直接取前 4 条会漏掉当前分辨率、也可能全是小模式。这里统一
             * "去重 + 当前模式必入 + 按面积降序"，三条路径的列表口径一致。 */
            int tw[17], th[17], tn = 0;
            for (unsigned mi = 0; mi < cnt && tn < 16; mi++) {
                int mw = (int)ml[1 + mi * 2], mh = (int)ml[2 + mi * 2];
                if (mw < 320 || mw > 4096 || mh < 200 || mh > 2304) continue;
                int dup = 0;
                for (int k = 0; k < tn; k++)
                    if (tw[k] == mw && th[k] == mh) dup = 1;
                if (dup) continue;
                tw[tn] = mw; th[tn] = mh; tn++;
            }
            {
                int cw = g_shell.screen_width, ch = g_shell.screen_height;
                if (cw >= 320 && cw <= 4096 && ch >= 200 && ch <= 2304) {
                    int dup = 0;
                    for (int k = 0; k < tn; k++)
                        if (tw[k] == cw && th[k] == ch) dup = 1;
                    if (!dup && tn < 17) { tw[tn] = cw; th[tn] = ch; tn++; }
                }
            }
            for (int i = 1; i < tn; i++) {
                int kw = tw[i], kh = th[i], j = i - 1;
                while (j >= 0 && (long)tw[j] * th[j] < (long)kw * kh) {
                    tw[j + 1] = tw[j]; th[j + 1] = th[j]; j--;
                }
                tw[j + 1] = kw; th[j + 1] = kh;
            }
            for (int got = 0; got < 4 && got < tn; got++) {
                g_disp_res_w[got] = tw[got]; g_disp_res_h[got] = th[got];
            }
        }
        if (gfx64_runtime_mode_count() >= 4) {
            for (int i = 0; i < 4; i++) {
                if (gfx64_runtime_mode_at(i, &g_disp_res_w[i], &g_disp_res_h[i]) != 0) {
                    g_disp_res_live = 0;
                    return;
                }
            }
            g_disp_res_live = 1;
            vga_printf("[DISPLAY] runtime modes available: %dx%d %dx%d %dx%d %dx%d\n",
                       g_disp_res_w[0], g_disp_res_h[0], g_disp_res_w[1], g_disp_res_h[1],
                       g_disp_res_w[2], g_disp_res_h[2], g_disp_res_w[3], g_disp_res_h[3]);
        }
        {   /* M70-5b 诊断: 列表最终口径（当前屏 + 前 4 档） */
            extern void serial_puts(uint16_t, const char *);
            extern void serial_puthex(uint16_t, uint32_t);
            serial_puts(0x3F8, "[DISP] list cw="); serial_puthex(0x3F8, (uint32_t)g_shell.screen_width);
            serial_puts(0x3F8, " ch="); serial_puthex(0x3F8, (uint32_t)g_shell.screen_height);
            serial_puts(0x3F8, " live="); serial_puthex(0x3F8, (uint32_t)g_disp_res_live);
            serial_puts(0x3F8, " m0="); serial_puthex(0x3F8, (uint32_t)g_disp_res_w[0]);
            serial_puts(0x3F8, "x"); serial_puthex(0x3F8, (uint32_t)g_disp_res_h[0]);
            serial_puts(0x3F8, " m1="); serial_puthex(0x3F8, (uint32_t)g_disp_res_w[1]);
            serial_puts(0x3F8, "x"); serial_puthex(0x3F8, (uint32_t)g_disp_res_h[1]);
            serial_puts(0x3F8, "\n");
        }
    }
#endif
}
#define HS_DISP_RES_W 132
#define HS_DISP_RES_GAPX 140
#define HS_DISP_RES_GAPY 32
static const int g_disp_scale_pcts[4] = {100, 125, 150, 200};
#define HS_DISP_BTN_W 64
#define HS_DISP_BTN_GAP 72
static int g_disp_shadow_y = 0;     /* Display 页阴影开关行 */
static int g_disp_cursor_y = 0;     /* Display 页光标主题行 */
static int g_settings_storage_ry = 0; /* V0.13.39: 存储管理行点击区域 */
static int g_settings_reg_ry = 0;    /* V0.13.39: 注册表查看行 */
static int g_settings_assoc_ry = 0;  /* V0.13.39: 文件关联查看行 */
/* M3: Settings/Input 页可点击行（绝对屏幕坐标，渲染时更新）。 */
static int g_settings_ime_mode_ry = 0;
static int g_settings_ime_cand_ry = 0;
static int g_settings_ime_freq_ry = 0;

/* 内置默认配置（hsqml格式） — 对齐 quickshell/Clavis: M3 tonal-spot dark */
static const char *default_config =
"// Hepu Desktop 默认配置 - 对齐 quickshell/Clavis (Material You tonal-spot dark)\n"
"Theme {\n"
"    mode: \"dark\"\n"
"    name: \"clavis-m3\"\n"
"    background: #1C1B1F\n"
"    panel_bg: #211F26\n"
"    panel_fg: #E6E1E5\n"
"    border: #49454F\n"
"    accent: #D0BCFF\n"
"    window_bg: #1C1B1F\n"
"    window_fg: #E6E1E5\n"
"    titlebar_bg: #2B2930\n"
"}\n"
"UI {\n"
"    skip_oobe: 0\n"
"    clock_x: 380\n"
"    clock_y: 200\n"
"    clock_font_size: 48\n"
"    date_font_size: 20\n"
"    weather_margin_right: 140\n"
"    weather_margin_bottom: 160\n"
"    weather_width: 120\n"
"    weather_height: 120\n"
"    weather_temp_font: 36\n"
"    weather_desc_font: 16\n"
"    sidebar_x: 10\n"
"    sidebar_y: 50\n"
"    sidebar_width: 280\n"
"    sidebar_height: 500\n"
"    cc_margin_right: 384\n"
"    cc_y: 108\n"
"    cc_width: 280\n"
"    ui_scale: 100\n"
"    cc_height: 440\n"
"    bar_height: 32\n"
"    island_width: 120\n"
"    island_height: 28\n"
"    island_font_size: 20\n"
"    dock_width: 400\n"
"    dock_height: 64\n"
"    dock_margin_bottom: 12\n"
"    dock_icon_size: 44\n"
"    corner_radius: 10\n"
"    sidebar_collapsed: 1\n"
"    font_small: 12\n"
"    font_normal: 14\n"
"    font_large: 18\n"
"}\n"
"Panel {\n"
"    position: top\n"
"    height: 32\n"
"    Widget { type: workspaces align: left }\n"
"    Widget { type: clock align: right }\n"
"}\n"
"Panel {\n"
"    position: bottom\n"
"    height: 28\n"
"    Widget { type: tasks align: left }\n"
"    Widget { type: systray align: right }\n"
"}\n"
"Panels {\n"
"    top_bar: 1\n"
"    dock: 1\n"
"    sidebar: 1\n"
"    control_center: 1\n"
"    desktop_clock: 1\n"
"    weather: 1\n"
"    dynamic_island: 1\n"
"}\n";

/* V0.55.2: 欢迎引导(OOBE)开关 —— 由 config.hsqml 的 UI.skip_oobe 控制,
 * 置 1 则启动直接进入桌面, 不再弹出首设向导。 */
static int g_skip_oobe = 0;

int hpdesk_skip_oobe(void) { return g_skip_oobe; }

/* 从配置加载主题 */
static void load_theme_from_config(hsqml_node_t *theme)
{
    if (!theme) return;
    /* 读取主题模式 */
    const char *mode = hsqml_get_string(theme, "mode", "light");
    if (str_cmp(mode, "dark") == 0) {
        g_shell.theme = HS_THEME_DARK;
        hs_theme_init(&g_shell.colors, HS_THEME_DARK);
    } else if (str_cmp(mode, "mono") == 0) {
        g_shell.theme = HS_THEME_MONO;
        hs_theme_init(&g_shell.colors, HS_THEME_MONO);
    } else {
        g_shell.theme = HS_THEME_LIGHT;
        hs_theme_init(&g_shell.colors, HS_THEME_LIGHT);
    }
    /* 读取自定义颜色（覆盖主题默认值） */
    g_shell.colors.bg = hsqml_get_color(theme, "background", g_shell.colors.bg);
    g_shell.colors.panel_bg = hsqml_get_color(theme, "panel_bg", g_shell.colors.panel_bg);
    g_shell.colors.panel_fg = hsqml_get_color(theme, "panel_fg", g_shell.colors.panel_fg);
    g_shell.colors.border = hsqml_get_color(theme, "border", g_shell.colors.border);
    g_shell.colors.accent = hsqml_get_color(theme, "accent", g_shell.colors.accent);
    /* 色板描边(a.k.a "当前生效项")原来钉在 theme_source 的初值 Lavender 上,
     * 而界面真正的强调色来自 config 的 Theme.accent —— 两个来源从不同步,
     * 于是设置里描边在紫、界面却是金。这里让描边跟随实际 accent。 */
    g_shell.theme_source = g_shell.colors.accent;
    g_shell.colors.window_bg = hsqml_get_color(theme, "window_bg", g_shell.colors.window_bg);
    g_shell.colors.window_fg = hsqml_get_color(theme, "window_fg", g_shell.colors.window_fg);
    g_shell.colors.titlebar_bg = hsqml_get_color(theme, "titlebar_bg", g_shell.colors.titlebar_bg);
}

/* 从配置加载UI参数 */
static void load_ui_from_config(hsqml_node_t *ui)
{
    if (!ui) return;
    g_shell.ui.clock_x = hsqml_get_number(ui, "clock_x", 380);
    g_shell.ui.clock_y = hsqml_get_number(ui, "clock_y", 200);
    g_shell.ui.clock_font_size = hsqml_get_number(ui, "clock_font_size", 48);
    g_shell.ui.date_font_size = hsqml_get_number(ui, "date_font_size", 20);
    g_shell.ui.weather_margin_right = hsqml_get_number(ui, "weather_margin_right", 140);
    g_shell.ui.weather_margin_bottom = hsqml_get_number(ui, "weather_margin_bottom", 160);
    g_shell.ui.weather_width = hsqml_get_number(ui, "weather_width", 120);
    g_shell.ui.weather_height = hsqml_get_number(ui, "weather_height", 120);
    g_shell.ui.weather_temp_font = hsqml_get_number(ui, "weather_temp_font", 36);
    g_shell.ui.weather_desc_font = hsqml_get_number(ui, "weather_desc_font", 16);
    /* V0.59.3: 默认 10 —— 与顶栏胶囊 margin(hs_sx(10)) 同值。
     * 原来是 12, 150% 下侧栏左边落在 x=18、顶栏左边缘在 15, 扫描线实测差 3px。 */
    g_shell.ui.sidebar_x = hsqml_get_number(ui, "sidebar_x", 10);
    g_shell.ui.sidebar_y = hsqml_get_number(ui, "sidebar_y", 50);
    g_shell.ui.sidebar_width = hsqml_get_number(ui, "sidebar_width", 280);
    g_shell.ui.sidebar_height = hsqml_get_number(ui, "sidebar_height", 500);
    g_shell.ui.cc_margin_right = hsqml_get_number(ui, "cc_margin_right", 384);
    g_shell.ui.cc_y = hsqml_get_number(ui, "cc_y", 108);
    g_shell.ui.cc_width = hsqml_get_number(ui, "cc_width", 280);
    g_ui_scale_pct = (int)hsqml_get_number(ui, "ui_scale", 100);
    if (g_ui_scale_pct < 100) g_ui_scale_pct = 100;
    if (g_ui_scale_pct > 250) g_ui_scale_pct = 250;
    g_shell.ui.cc_height = hsqml_get_number(ui, "cc_height", 440);
    g_shell.ui.bar_height = hsqml_get_number(ui, "bar_height", HS_BAR_HEIGHT_DEFAULT);
    g_shell.ui.island_width = hsqml_get_number(ui, "island_width", 120);
    g_shell.ui.island_height = hsqml_get_number(ui, "island_height", 28);
    g_shell.ui.island_font_size = hsqml_get_number(ui, "island_font_size", 20);
    g_shell.ui.dock_width = hsqml_get_number(ui, "dock_width", 400);
    g_shell.ui.dock_height = hsqml_get_number(ui, "dock_height", 64);
    g_shell.ui.dock_margin_bottom = hsqml_get_number(ui, "dock_margin_bottom", 12);
    g_shell.ui.dock_icon_size = hsqml_get_number(ui, "dock_icon_size", 44);
    g_shell.ui.corner_radius = hsqml_get_number(ui, "corner_radius", 10);
    g_sidebar_collapsed = hsqml_get_number(ui, "sidebar_collapsed", 1);
    g_shell.ui.font_small = hsqml_get_number(ui, "font_small", 12);
    g_shell.ui.font_normal = hsqml_get_number(ui, "font_normal", 14);
    g_shell.ui.font_large = hsqml_get_number(ui, "font_large", 18);
    g_skip_oobe = hsqml_get_number(ui, "skip_oobe", 0);
}

static void load_panel_from_config(hsqml_node_t *panel);   /* 前置声明 */

/* 从配置加载面板组：逐个 Panel{} 子节点应用 */
static void load_panels_from_config(hsqml_node_t *panels)
{
    if (!panels) return;
    int n = hsqml_count_children(panels, "Panel");
    for (int i = 0; i < n; i++) {
        hsqml_node_t *panel = hsqml_get_child(panels, "Panel", i);
        if (panel) load_panel_from_config(panel);
    }
}

/* 从配置加载面板 */
static void load_panel_from_config(hsqml_node_t *panel)
{
    if (!panel) return;

    const char *pos = hsqml_get_string(panel, "position", "top");
    hs_panel_pos_t position = (str_cmp(pos, "bottom") == 0) ? HS_PANEL_BOTTOM : HS_PANEL_TOP;
    int height = hsqml_get_number(panel, "height", HS_PANEL_HEIGHT);

    hs_panel_t *p = (position == HS_PANEL_TOP) ? &g_shell.top_panel : &g_shell.bottom_panel;
    hs_panel_init(p, position, height);

    /* 加载小部件 */
    int widget_count = hsqml_count_children(panel, "Widget");
    for (int i = 0; i < widget_count && p->widget_count < HS_MAX_WIDGETS; i++) {
        hsqml_node_t *widget = hsqml_get_child(panel, "Widget", i);
        if (!widget) continue;

        const char *type = hsqml_get_string(widget, "type", "");
        hs_widget_type_t wtype = HS_WIDGET_CUSTOM;

        if (str_cmp(type, "clock") == 0) wtype = HS_WIDGET_CLOCK;
        else if (str_cmp(type, "cpu") == 0) wtype = HS_WIDGET_CPU;
        else if (str_cmp(type, "memory") == 0) wtype = HS_WIDGET_MEMORY;
        else if (str_cmp(type, "workspaces") == 0) wtype = HS_WIDGET_WORKSPACES;
        else if (str_cmp(type, "battery") == 0) wtype = HS_WIDGET_BATTERY;
        else if (str_cmp(type, "volume") == 0) wtype = HS_WIDGET_VOLUME;
        else if (str_cmp(type, "network") == 0) wtype = HS_WIDGET_NETWORK;

        hpdesk_add_widget(position, wtype);
    }
}

/* 从ext2文件系统读取配置文件 */
static int hs_read_config_file(char *buf, int max_len)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    int n = ext2_64_read_file("/etc/hepushell/config.hsqml", (uint8_t *)buf, (uint32_t)(max_len - 1));
    if (n > 0) buf[n] = 0;
    return n;
}

/* 加载配置: 解析 /etc/hepushell/config.hsqml 并应用 Theme / UI / Panels
 * V0.55.1: 旧实现是空桩(注释写着"完全跳过配置加载"), 于是图形界面写回的
 * 配色与尺寸在重启后完全不生效 —— load_*_from_config 四个函数长期是死代码。
 * 现在真正解析并应用; 无配置文件或解析失败时安全回退到硬编码默认值。 */
static hsqml_result_t g_cfg_res;    /* 静态: 解析结果较大, 不放栈上 */

static int hpdesk_load_config(const char *config)
{
    (void)config;
    static char cfgbuf[4096];
    const char *src;
    int n = hs_read_config_file(cfgbuf, sizeof(cfgbuf));
    if (n > 0) {
        src = cfgbuf;
    } else {
        /* V0.55.1: 配置文件缺失时回退到内置 default_config(此前该常量从未被使用) */
        vga_puts("[Hepu Desktop] config: no file, using built-in defaults\n");
        src = default_config;
    }
    /* 注意: hsqml_parse 成功时返回"根节点数"(正数), 失败返回 -1 或置 error,
     * 不能用 "!=0" 判失败 —— 语义与常见 0=成功 的约定相反。 */
    int pr = hsqml_parse(src, &g_cfg_res);
    if (pr < 0 || g_cfg_res.error || g_cfg_res.root_count <= 0) {
        vga_printf("[Hepu Desktop] config: parse failed rc/roots=%d/%d err=%d line=%d msg=%s n=%d\n",
                   g_cfg_res.root_count, g_cfg_res.node_count, g_cfg_res.error,
                   g_cfg_res.error_line, g_cfg_res.error_msg, n);
        return -1;
    }

    int applied = 0;
    for (int i = 0; i < g_cfg_res.root_count; i++) {
        hsqml_node_t *r = g_cfg_res.roots[i];
        if (!r) continue;
        if (str_cmp(r->type, "Theme") == 0) { load_theme_from_config(r); applied++; }
        else if (str_cmp(r->type, "UI") == 0) { load_ui_from_config(r); applied++; }
        else if (str_cmp(r->type, "Panels") == 0) { load_panels_from_config(r); applied++; }
    }
    vga_printf("[Hepu Desktop] config: %d sections, background=0x%x\n",
               applied, (unsigned)g_shell.colors.bg);
    /* 显示设置(缩放)在配置解析之后覆盖, 优先级高于 config.hsqml 的 ui_scale。
     * 用户没在 Display 页手选过时, 缩放默认跟随分辨率自动。 */
    if (hs_display_load() == 0) {
        int a = hs_display_auto_scale();
        g_ui_scale_pct = a;
        g_disp_scale_auto = 1;
        vga_printf("[DISPLAY] auto scale=%d%% (screen %dx%d)\n",
                   a, g_shell.screen_width, g_shell.screen_height);
        {   /* 图形模式下 vga_printf 看不到, 串口留一份缩放证据 */
            extern void serial_puts(uint16_t, const char *);
            extern void serial_puthex(uint16_t, uint32_t);
            serial_puts(0x3F8, "[SCALE] pct="); serial_puthex(0x3F8, (uint32_t)g_ui_scale_pct);
            serial_puts(0x3F8, " bar_h=");      serial_puthex(0x3F8, (uint32_t)hs_sy(g_shell.ui.bar_height));
            serial_puts(0x3F8, " island=");     serial_puthex(0x3F8, (uint32_t)hs_sx(g_shell.ui.island_width));
            serial_puts(0x3F8, " accent=");     serial_puthex(0x3F8, (uint32_t)g_shell.colors.accent);
            serial_puts(0x3F8, " theme=");      serial_puthex(0x3F8, (uint32_t)g_shell.theme);
            serial_puts(0x3F8, "\n");
        }
    }
    return applied > 0 ? 0 : -1;
}

static void itoa_hs(int value, char *buf);

/* 显示设置持久化: /display.conf (key=value, 与 config.hsqml 分开写, 互不覆盖) */
#define HS_DISPLAY_CFG "/display.conf"
/* M70-5: 引导器写在 0x6200 的 EDID 摘要（stage2 vbe_read_edid）：
 *   +0 "HEDD" +4 w_mm +6 h_mm +8 pref_w +10 pref_h +12 clk(10kHz) +16 flags */
int hs_edid_summary(int *wmm, int *hmm, int *pw, int *ph)
{
    volatile uint32_t *e = (volatile uint32_t *)0x6200;
    if (e[0] != 0x44444548u) return 0;
    uint32_t a = e[1], b = e[2];
    int W = (int)(a & 0xFFFFu), H = (int)((a >> 16) & 0xFFFFu);
    int PW = (int)(b & 0xFFFFu), PH = (int)((b >> 16) & 0xFFFFu);
    if (W < 30 || W > 2000 || H < 30 || H > 2000) return 0;
    if (PW < 640 || PW > 4096 || PH < 480 || PH > 2304) return 0;
    if (wmm) *wmm = W;
    if (hmm) *hmm = H;
    if (pw) *pw = PW;
    if (ph) *ph = PH;
    return 1;
}

int hs_edid_dpi(void)
{
    int wmm, hmm, pw, ph;
    if (!hs_edid_summary(&wmm, &hmm, &pw, &ph)) return 0;
    extern uint32_t math64_isqrt(uint32_t);
    uint32_t px_diag = math64_isqrt((uint32_t)(pw * pw + ph * ph));
    uint32_t mm_diag = math64_isqrt((uint32_t)(wmm * wmm + hmm * hmm));
    if (!mm_diag) return 0;
    return (int)((px_diag * 254u + mm_diag * 5u) / (mm_diag * 10u));
}

/* 自动缩放口径（用户 2026-12-10 确认）：
 * 默认始终 100%，只有 EDID 给出物理尺寸且 DPI > 200 时才自动 150%。
 * 不再按分辨率推 125/200 —— 1080p 及以下的“强制放大”已被明确否掉。 */
int hs_display_auto_scale(void)
{
    int dpi = hs_edid_dpi();
    int best = (dpi > 200) ? 150 : 100;
    g_disp_scale_auto_pct = best;
    {
        extern void serial_puts(uint16_t, const char *);
        extern void serial_puthex(uint16_t, uint32_t);
        serial_puts(0x3F8, "[SCALE] edid dpi=");
        serial_puthex(0x3F8, (uint32_t)dpi);
        serial_puts(0x3F8, " -> ");
        serial_puthex(0x3F8, (uint32_t)best);
        serial_puts(0x3F8, "%\n");
    }
    return best;
}

void hs_display_save(void)
{
    extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
    char buf[96];
    int p = 0;
    const char *k = "scale=";
    while (k[p]) { buf[p] = k[p]; p++; }
    char n[8]; itoa_hs(g_ui_scale_pct, n);
    int j = 0; while (n[j]) { buf[p++] = n[j++]; }
    buf[p++] = '\n';
    const char *k2 = "resolution=";
    j = 0; while (k2[j]) { buf[p++] = k2[j++]; }
    char a[8]; itoa_hs(g_shell.screen_width, a);
    j = 0; while (a[j]) { buf[p++] = a[j++]; }
    buf[p++] = 'x';
    char b[8]; itoa_hs(g_shell.screen_height, b);
    j = 0; while (b[j]) { buf[p++] = b[j++]; }
    buf[p++] = '\n';
    const char *k3 = "shadow=";
    j = 0; while (k3[j]) { buf[p++] = k3[j++]; }
    buf[p++] = g_shell.ui.window_shadow ? '1' : '0';
    buf[p++] = '\n';
    const char *k4 = "cursor=";
    j = 0; while (k4[j]) { buf[p++] = k4[j++]; }
    buf[p++] = g_shell.ui.cursor_theme ? '1' : '0';
    buf[p++] = '\n'; buf[p] = 0;
    int rc = ext2_64_write_file(HS_DISPLAY_CFG, (const uint8_t *)buf, (uint32_t)p);
    vga_printf("[DISPLAY] save %s rc=%d\n", HS_DISPLAY_CFG, rc);
    (void)rc;
}

/* 把 resolution=WxH 写进 ESP 上的 HEPBOOT.CFG。
 * 有 Bochs VBE/dispi 时由 hs_display_apply_res() 立即切模式并同步写这里；
 * 没有 dispi 时这里只负责“写配置 + 提示重启”。
 * 逐行改写而不是整文件覆盖: 原文件里的 timeout/default/kernel_arch/cmdline
 * 必须原样保留, 否则会把引导配置清掉。 */
int hs_display_set_resolution(int ww, int hh)
{
    extern int hs_fat32_read(const char *name83, uint8_t *out, uint32_t max);
    extern int hs_fat32_write(const char *name83, const uint8_t *data, uint32_t len);
    uint8_t in[256], out[256];
    char tail[16];
    const char *key = "resolution=";
    int n, i = 0, p = 0, found = 0;

    n = hs_fat32_read("HEPBOOT CFG", in, sizeof(in) - 8);
    if (n < 0) n = 0;

    while (i < n && p < 200) {
        int ls = i, le, m, is_res = 1, t = 0;
        while (i < n && in[i] != '\n') i++;
        le = i;
        if (i < n) i++;                       /* 吃掉换行 */
        if (le - ls >= 11) {
            for (m = 0; key[m]; m++)
                if (in[ls + m] != (uint8_t)key[m]) { is_res = 0; break; }
        } else {
            is_res = 0;
        }
        if (is_res) {
            /* 命中 resolution 行: 整行换成新的 */
            for (m = 0; key[m]; m++) out[p++] = (uint8_t)key[m];
            itoa_hs(ww, tail);
            for (t = 0; tail[t]; t++) out[p++] = (uint8_t)tail[t];
            out[p++] = 'x';
            itoa_hs(hh, tail);
            for (t = 0; tail[t]; t++) out[p++] = (uint8_t)tail[t];
            out[p++] = '\n';
            found = 1;
        } else {
            for (m = ls; m < le && p < 200; m++) out[p++] = in[m];
            if (i <= n && p < 200) out[p++] = '\n';
        }
    }
    if (!found) {
        int m, t;
        for (m = 0; key[m]; m++) out[p++] = (uint8_t)key[m];
        itoa_hs(ww, tail); for (t = 0; tail[t]; t++) out[p++] = (uint8_t)tail[t];
        out[p++] = 'x';
        itoa_hs(hh, tail); for (t = 0; tail[t]; t++) out[p++] = (uint8_t)tail[t];
        out[p++] = '\n';
    }
    /* 去掉可能的尾部空行 */
    while (p > 0 && out[p - 1] == '\n' && p > 1 && out[p - 2] == '\n') p--;

    if (hs_fat32_write("HEPBOOT CFG", out, (uint32_t)p) == 0) {
        strcpy(g_disp_msg, "Saved. Reboot to apply.");
        vga_printf("[DISPLAY] resolution -> %dx%d written to HEPBOOT.CFG\n", ww, hh);
        return 1;
    }
#ifdef __x86_64__
    /* legacy 单镜像没有 ESP：退回 LBA32 请求扇区，stage2 下次启动优先尝试 */
    { extern int hs_boot_req_display(int w, int h);
      if (hs_boot_req_display(ww, hh) == 0) {
          strcpy(g_disp_msg, "Saved for next boot. Reboot to apply.");
          return 1;
      } }
#endif
    strcpy(g_disp_msg, "Write failed (no ESP, boot sector unwritable)");
    vga_printf("[DISPLAY] resolution write failed\n");
    return 0;
}

/* M70-7c: ESP 上的 HEPBOOT.CFG 也可能带 resolution=，M70-6 只做了 LBA32
 * 的可视化/清除；这里补同一条路径，避免 ESP 用户看不到已保存请求。 */
#ifdef __x86_64__
static int hs_display_cfg_req_read(int *w, int *h)
{
    extern int hs_fat32_read(const char *name83, uint8_t *out, uint32_t max);
    uint8_t b[192];
    int n = hs_fat32_read("HEPBOOT CFG", b, sizeof(b) - 1);
    if (n <= 0) return -1;
    b[n] = 0;
    for (int i = 0; i < n; ) {
        int ls = i, le;
        while (i < n && b[i] != '\n') i++;
        le = i;
        if (i < n) i++;
        if (le - ls < 11) continue;
        const char *k = "resolution=";
        int ok = 1;
        for (int m = 0; k[m]; m++) if (b[ls + m] != (uint8_t)k[m]) { ok = 0; break; }
        if (!ok) continue;
        int p = ls + 11, ww = 0, hh = 0;
        while (p < le && b[p] >= '0' && b[p] <= '9') { ww = ww * 10 + (b[p] - '0'); p++; }
        if (p >= le || b[p] != 'x') continue;
        p++;
        while (p < le && b[p] >= '0' && b[p] <= '9') { hh = hh * 10 + (b[p] - '0'); p++; }
        if (ww < 320 || ww > 4096 || hh < 200 || hh > 2304) continue;
        *w = ww; *h = hh;
        return 0;
    }
    return -1;
}

static int hs_display_cfg_clear(void)
{
    extern int hs_fat32_read(const char *name83, uint8_t *out, uint32_t max);
    extern int hs_fat32_write(const char *name83, const uint8_t *data, uint32_t len);
    uint8_t in[256], out[256];
    int n = hs_fat32_read("HEPBOOT CFG", in, sizeof(in) - 1);
    if (n <= 0) return -1;
    int p = 0;
    for (int i = 0; i < n; ) {
        int ls = i, le;
        while (i < n && in[i] != '\n') i++;
        le = i;
        if (i < n) i++;
        const char *k = "resolution=";
        int is_res = (le - ls >= 11);
        for (int m = 0; is_res && k[m]; m++) if (in[ls + m] != (uint8_t)k[m]) is_res = 0;
        if (is_res) continue;
        for (int m = ls; m < le && p < 240; m++) out[p++] = in[m];
        if (p < 240) out[p++] = '\n';
    }
    while (p > 1 && out[p - 1] == '\n' && out[p - 2] == '\n') p--;
    if (hs_fat32_write("HEPBOOT CFG", out, (uint32_t)p) == 0) {
        vga_printf("[DISPLAY] HEPBOOT.CFG resolution cleared (%d bytes)\n", p);
        return 0;
    }
    return -1;
}
#else
static int hs_display_cfg_req_read(int *w, int *h) { (void)w; (void)h; return -1; }
static int hs_display_cfg_clear(void) { return -1; }
#endif

/* P2: 分辨率点击的唯一入口。有真实运行时模式表就立即切；否则沿用
 * “写 HEPBOOT.CFG + 重启生效”，绝不把重启生效伪装成已切换。 */
static void hs_display_apply_res(int ww, int hh)
{
#ifdef __x86_64__
    if (g_disp_res_live) {
        extern int gfx64_switch_runtime_mode(int w, int h);
        extern void gfx64_clear_all(uint32_t color);
        extern void hs_input_set_screen(int w, int h);
        extern void hpdesk_apply_screen_size(int w, int h);
        extern int desk_surface_get(desk_surface_t *s, uint32_t scale_pct);
        int old_w = g_shell.screen_width, old_h = g_shell.screen_height;
        int rc = gfx64_switch_runtime_mode(ww, hh);
        if (rc == 0) {
            /* 旧 back buffer 保存的是旧 pitch 的一帧；不整屏清掉，切回大分辨率
             * 会读出斜纹/残影。前台也一起清，避免第一帧闪旧画面。 */
            gfx64_clear_all(0x000000);
            hpdesk_apply_screen_size(ww, hh);
            { desk_surface_t *s = hs_surf(); if (s) desk_surface_get(s, (uint32_t)g_ui_scale_pct); }
            hs_input_set_screen(ww, hh);
            int saved = hs_display_set_resolution(ww, hh);
            if (saved) strcpy(g_disp_msg, "Applied now; saved for next boot.");
            else       strcpy(g_disp_msg, "Applied now (boot config not writable).");
            vga_printf("[DISPLAY] live mode %dx%d -> %dx%d rc=0\n",
                       old_w, old_h, ww, hh);
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            return;
        }
        vga_printf("[DISPLAY] live mode %dx%d failed rc=%d\n", ww, hh, rc);
        strcpy(g_disp_msg, "Live switch failed; saved for reboot.");
    }
#endif
    (void)hs_display_set_resolution(ww, hh);
}

/* 返回 1 = 配置文件里有用户显式选择的 scale; 0 = 没有(应走自动) */
int hs_display_load(void)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    char buf[128];
    int n = ext2_64_read_file(HS_DISPLAY_CFG, (uint8_t *)buf, sizeof(buf) - 1);
    if (n <= 0) return 0;
    buf[n] = 0;
    int found = 0;
    /* 解析 scale=<num> / shadow=0|1 */
    for (int i = 0; buf[i]; i++) {
        if (buf[i] == 's' && buf[i + 1] == 'c' && buf[i + 2] == 'a' &&
            buf[i + 3] == 'l' && buf[i + 4] == 'e' && buf[i + 5] == '=') {
            int v = 0, j = i + 6;
            while (buf[j] >= '0' && buf[j] <= '9') { v = v * 10 + (buf[j] - '0'); j++; }
            if (v >= 100 && v <= 250) { g_ui_scale_pct = v; g_disp_scale_auto = 0; }
            vga_printf("[DISPLAY] loaded scale=%d%% (manual)\n", g_ui_scale_pct);
            found = 1;
        }
        if (buf[i] == 's' && buf[i + 1] == 'h' && buf[i + 2] == 'o' &&
            buf[i + 3] == 'a' && buf[i + 4] == 'd' && buf[i + 5] == 'o' &&
            buf[i + 6] == 'w' && buf[i + 7] == '=') {
            g_shell.ui.window_shadow = (buf[i + 8] == '1');
            vga_printf("[DISPLAY] loaded shadow=%d\n", g_shell.ui.window_shadow);
            found = 1;
            i += 8;
        }
        if (buf[i] == 'c' && buf[i + 1] == 'u' && buf[i + 2] == 'r' &&
            buf[i + 3] == 's' && buf[i + 4] == 'o' && buf[i + 5] == 'r' &&
            buf[i + 6] == '=') {
            g_shell.ui.cursor_theme = (buf[i + 7] == '1');
            vga_printf("[DISPLAY] loaded cursor=%d\n", g_shell.ui.cursor_theme);
            found = 1;
            i += 7;
        }
    }
    return found;
}

/* 数字转字符串 */
static void itoa_hs(int value, char *buf)
{
    int i = 0;
    int n = value;
    if (n == 0) { buf[i++] = '0'; buf[i] = 0; return; }
    if (n < 0) { buf[i++] = '-'; n = -n; }
    char tmp[16];
    int j = 0;
    while (n > 0) { tmp[j++] = '0' + n % 10; n /= 10; }
    while (j > 0) buf[i++] = tmp[--j];
    buf[i] = 0;
}

/* 简单字符串拼接 */
static void strcat_hs(char *dst, const char *src)
{
    while (*dst) dst++;
    while (*src) *dst++ = *src++;
    *dst = 0;
}

/* 简单字符串复制 */
static void strcpy_hs(char *dst, const char *src)
{
    while (*src) *dst++ = *src++;
    *dst = 0;
}

/* 简单字符串长度 */
static int strlen_hs(const char *s)
{
    int n = 0;
    while (*s++) n++;
    return n;
}

/* ============================================================================
 * 主题系统
 * ========================================================================== */

void hs_theme_init(hs_theme_colors_t *colors, hs_theme_t theme)
{
    if (theme == HS_THEME_MONO) {
        /* 极简黑白风格 */
        colors->bg = 0x000000;
        colors->panel_bg = 0x000000;
        colors->panel_fg = 0xFFFFFF;
        colors->border = 0x333333;
        colors->accent = 0xFFFFFF;
        colors->window_bg = 0x0A0A0A;
        colors->window_fg = 0xFFFFFF;
        colors->titlebar_bg = 0x1A1A1A;
        colors->workspace_active = 0xFFFFFF;
        colors->workspace_inactive = 0x555555;
    } else if (theme == HS_THEME_DARK) {
        /* 深色主题 — 对齐 Clavis (StatIndet/quickshell) 默认 tonal-spot 青蓝色板 */
        colors->bg = 0x0F1416;              /* m3background */
        colors->panel_bg = 0x1B2023;         /* m3surfaceContainer */
        colors->panel_fg = 0xDEE3E6;         /* m3onSurface */
        colors->border = 0x40484C;           /* m3outlineVariant */
        colors->border_strong = 0x8A9296;    /* m3outline */
        colors->accent = 0x88D0EC;           /* m3primary */
        colors->accent_pressed = 0x004D61;   /* m3primaryContainer */
        colors->window_bg = 0x171C1F;        /* m3surfaceContainerLow */
        colors->window_fg = 0xDEE3E6;        /* m3onSurface */
        colors->text_secondary = 0xBFC8CC;   /* m3onSurfaceVariant */
        colors->titlebar_bg = 0x252B2D;      /* m3surfaceContainerHigh */
        colors->workspace_active = 0x88D0EC; /* m3primary */
        colors->workspace_inactive = 0xBFC8CC; /* m3onSurfaceVariant */
    } else {
        /* 浅色主题（Quickshell风格：浅米色+金色） */
        colors->bg = 0xF0EBE0;          /* 浅米色背景 */
        colors->panel_bg = 0xE8DFD0;    /* 奶油色面板 */
        colors->panel_fg = 0x5C4A32;    /* 深棕文字 */
        colors->border = 0xD4C8B0;      /* 浅棕边框 */
        colors->border_strong = 0xB8A88A;
        colors->accent = 0xC9A96E;      /* 金色强调 */
        colors->accent_pressed = 0xB08A4C;
        colors->window_bg = 0xFAF6EE;   /* 窗口背景 */
        colors->window_fg = 0x3D3226;   /* 窗口文字 */
        colors->text_secondary = 0x8A7A66; /* 次级棕: 纸面上的说明文字 */
        colors->titlebar_bg = 0xE8DFD0; /* 标题栏 */
        colors->workspace_active = 0xC9A96E;   /* 活动工作区-金色 */
        colors->workspace_inactive = 0xB8A88A; /* 非活动-浅棕 */
    }
}

void hpdesk_set_theme(hs_theme_t theme)
{
    g_shell.theme = theme;
    hs_theme_init(&g_shell.colors, theme);
}

/* 强调色上的前景色：亮底用深青字，暗底用亮字（对齐 Clavis onPrimary） */
static uint32_t hs_on_accent(void)
{
    if (g_shell.theme == HS_THEME_MONO) return 0x000000;
    uint32_t c = g_shell.colors.accent;
    int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    int lum = (r * 77 + g * 151 + b * 28) >> 8;
    return (lum > 140) ? 0x003544 : 0xF2F5F7;
}

/* ============================================================================
 * 主题取色器（对齐 quickshell matugen scheme-tonal-spot）
 *
 * 简化版 M3 色板生成：从源色提取 Hue，旋转所有"有色角色"的 Hue，
 * 中性色（bg/panel_bg 等）保持不变。不实现完整 CAM16/HCT 色彩空间，
 * 用 HSL 近似，足以让强调色跟随用户选色。
 * 内核无 SSE，全部使用定点整数。
 * ========================================================================== */

/* RGB → HSL（H:0-360, S:0-256, L:0-255，全部定点整数） */
static void rgb_to_hsl(uint32_t rgb, int *h, int *s, int *l)
{
    int r = (rgb >> 16) & 0xFF;
    int g = (rgb >> 8) & 0xFF;
    int b = rgb & 0xFF;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    *l = (mx + mn) / 2;  /* 0-255 */
    if (mx == mn) { *h = 0; *s = 0; return; }
    int d = mx - mn;
    if (*l <= 127) {
        *s = (d * 256) / (mx + mn + 1);
    } else {
        *s = (d * 256) / (510 - mx - mn + 1);
    }
    if (*s > 256) *s = 256;
    if (mx == r) *h = ((g - b) * 60) / (d + 1) + (g < b ? 360 : 0);
    else if (mx == g) *h = ((b - r) * 60) / (d + 1) + 120;
    else *h = ((r - g) * 60) / (d + 1) + 240;
}

/* HSL → RGB（H:0-360, S:0-256, L:0-255） */
static uint32_t hsl_to_rgb(int h, int s, int l)
{
    if (s == 0) {
        int v = l;
        return ((uint32_t)v << 16) | ((uint32_t)v << 8) | v;
    }
    /* q = L < 0.5 ? L*(1+S) : L+S-L*S */
    int q;
    if (l < 128) {
        q = (l * (256 + s)) >> 8;
    } else {
        q = l + s - ((l * s) >> 8);
    }
    int p = 2 * l - q;
    if (p < 0) p = 0;
    if (p > 255) p = 255;
    if (q > 255) q = 255;
    int hk = ((h % 360) + 360) % 360;
    int tr = hk + 120;
    int tg = hk;
    int tb = hk + 240;

    int r, g, b;
    #define HSL_COMP(t) ({ \
        int _t = ((t) % 360 + 360) % 360; \
        int _v; \
        if (_t < 60) _v = p + ((q - p) * _t) / 60; \
        else if (_t < 180) _v = q; \
        else if (_t < 240) _v = p + ((q - p) * (240 - _t)) / 60; \
        else _v = p; \
        _v; })
    r = HSL_COMP(tr);
    g = HSL_COMP(tg);
    b = HSL_COMP(tb);
    #undef HSL_COMP
    if (r > 255) r = 255;
    if (r < 0) r = 0;
    if (g > 255) g = 255;
    if (g < 0) g = 0;
    if (b > 255) b = 255;
    if (b < 0) b = 0;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

/* 用源色的 Hue 替换目标色的 Hue，保留 S/L */
static uint32_t rotate_hue(uint32_t target, int src_h)
{
    int h, s, l;
    rgb_to_hsl(target, &h, &s, &l);
    return hsl_to_rgb(src_h, s, l);
}

/* 取色器核心：从源色生成 M3 色板（旋转有色角色的 Hue） */
void hs_theme_apply_source_color(uint32_t source)
{
    int src_h, src_s, src_l;
    rgb_to_hsl(source, &src_h, &src_s, &src_l);

    /* 有色角色跟随源色 Hue；中性色不变 */
    g_shell.colors.accent = rotate_hue(g_shell.colors.accent, src_h);
    g_shell.colors.accent_pressed = rotate_hue(g_shell.colors.accent_pressed, src_h);
    g_shell.colors.workspace_active = rotate_hue(g_shell.colors.workspace_active, src_h);
    g_shell.colors.border_strong = rotate_hue(g_shell.colors.border_strong, src_h);
}

/* 预设源色板（对齐 matugen 常用 seed） */
static const uint32_t g_theme_presets[] = {
    0xD0BCFF, /* Lavender (默认, 当前 M3 primary) */
    0xFFB4AB, /* Red */
    0xFFB86C, /* Orange */
    0xFFD680, /* Yellow */
    0xA8DAD8, /* Teal */
    0x90CAF9, /* Blue */
    0xC3B8E8, /* Purple */
    0xF1B6E2, /* Pink */
};
#define HS_THEME_PRESET_COUNT (int)(sizeof(g_theme_presets) / sizeof(g_theme_presets[0]))

/* ============================================================================
 * V0.56: 程序化壁纸 + matugen 式壁纸取色
 * ========================================================================== */
static void hs_wallpaper_vgradient(uint32_t c1, uint32_t c2)
{
    /* 垂直渐变: 逐扫描线 fill_rect (行填充优化, 避免全屏逐像素 put_pixel 开销) */
    int w = g_shell.screen_width, h = g_shell.screen_height;
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int den = h - 1;
    if (den <= 0) den = 1;
    for (int y = 0; y < h; y++) {
        int a = (y * 255) / den, ia = 255 - a;
        uint32_t c = ((uint32_t)((r1 * ia + r2 * a) >> 8) << 16) |
                     ((uint32_t)((g1 * ia + g2 * a) >> 8) << 8) |
                     (uint32_t)((b1 * ia + b2 * a) >> 8);
        hs_fill_rect(0, y, w, 1, c);
    }
}

/* V0.59.26: 壁纸选择 —— 0..2 是内置图片, 3=Dusk 渐变, 4=Ocean 渐变, 5=纯色(色板)。
 * 默认 0 = 现在这张 PNG。用户可在 Settings/Appearance 的 Wallpaper 行循环切换,
 * 也可以直接点 Desktop 色板, 那就等价于切到纯色模式。 */
static const char *g_wp_files[3] = {
    "/usr/share/wallpapers/wallpaper.png",
    "/usr/share/wallpapers/wallpaper-1.png",
    "/usr/share/wallpapers/wallpaper-2.png",
};
/* 五种布局: Fill=居中裁剪填满, Fit=完整入屏留边, Stretch=拉伸变形,
 * Tile=原始尺寸平铺, Center=原始尺寸居中。Panorama 留接口, 不进本轮 UI。 */
enum {
    HS_WP_FILL = 0,
    HS_WP_FIT = 1,
    HS_WP_STRETCH = 2,
    HS_WP_TILE = 3,
    HS_WP_CENTER = 4,
    HS_WP_LAYOUT_COUNT = 5
};
static const char *g_wp_layout_names[HS_WP_LAYOUT_COUNT] = {
    "Fill", "Fit", "Stretch", "Tile", "Center"
};
static int g_wp_layout = HS_WP_FILL;
static int g_wp_sel = 0;
static int g_wp_loaded = -1;      /* 当前已解码成功的图片索引, -1 表示没有 */
static int g_wp_failed_idx = -1;  /* 最近一次读失败的索引, 避免每帧重试 */

static png64_image_t g_wp_png;
static jpeg64_image_t g_wp_jpg;
static int g_wp_is_jpeg = 0;

/* 按索引解码一张内置壁纸。切图时先释放上一张, 避免反复切换把内存吃光。 */
static int hs_wp_load(int idx)
{
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    /* V0.59.27: 1MB —— 512x288 的壁纸放大到 1080p 会糊, 用户放进来的写实图
     * 需要更高分辨率(1024x576 约 530KB), 原 256KB 缓冲读不全。BSS 静态数组,
     * 不计入 1MB 内核体积上限。 */
    static uint8_t wp_raw[2097152];
    if (idx < 0 || idx >= WP_IMG_COUNT) return 0;
    if (g_wp_loaded == idx && g_wp_png.rgba) return 1;
    if (g_wp_failed_idx == idx) return 0;

#ifndef __x86_64__
    /* P2: 32 位预解码壁纸也搬出内核。优先读 rootfs 的原始 RGBA；
     * 不再依赖 png64_decode（它在 32 位会卡死）。 */
#define WP32_RAW_SIZE (384 * 216 * 4)
    static uint8_t wp32_default[WP32_RAW_SIZE + 1];
#endif
    if (g_wp_png.rgba) {
#ifndef __x86_64__
        if (g_wp_png.rgba == wp32_default) g_wp_png.rgba = 0;
        else png64_free(&g_wp_png);
#else
        png64_free(&g_wp_png);
#endif
    }
    if (g_wp_jpg.rgba) { jpeg64_free(&g_wp_jpg); }
    g_wp_is_jpeg = 0;

#ifndef __x86_64__
    if (idx == 0) {
        int rn = ext2_64_read_file(
            "/usr/share/wallpapers/hepu-default-384x216.rgba",
            wp32_default, sizeof(wp32_default));
        {
            extern void serial_puts(uint16_t port, const char *s);
            extern void serial_puthex(uint16_t port, uint32_t v);
            serial_puts(0x3F8, "[WP32] raw read=");
            serial_puthex(0x3F8, (uint32_t)rn);
            serial_puts(0x3F8, " need=331776\n");
        }
        if (rn >= WP32_RAW_SIZE) {
            g_wp_png.width  = 384;
            g_wp_png.height = 216;
            g_wp_png.rgba   = wp32_default;
            g_wp_loaded = idx;
            g_wp_failed_idx = -1;
            vga_printf("[WP32] rootfs wallpaper %dx%d\n", 384, 216);
            return 1;
        }
    }
#endif

    int n = ext2_64_read_file(g_wp_files[idx], wp_raw, sizeof(wp_raw));
    if (n > 8 && png64_decode(wp_raw, n, &g_wp_png) == 0 && g_wp_png.rgba) {
        g_wp_loaded = idx;
        g_wp_failed_idx = -1;
        vga_printf("[PNG64] wallpaper %d ok read=%d %dx%d\n", idx, n,
                   (int)g_wp_png.width, (int)g_wp_png.height);
        return 1;
    }
    g_wp_loaded = -1;
    g_wp_failed_idx = idx;
    return 0;
}

static int hs_wallpaper_png(void)
{
    if (g_wp_sel < 0 || g_wp_sel >= WP_IMG_COUNT) return 0;
    return hs_wp_load(g_wp_sel);
}

/* 壁纸预缩放缓存: 512x288 放大到 2048x1536 需要 300 万次「除法+alpha 混合」,
 * 在 QEMU 上一帧画不完, 截屏就抓到只刷了部分行的水平条纹。
 * 改为启动时算一次整屏 XRGB 缓存, 之后每帧只做整行 memcpy。 */
static uint32_t *g_wp_cache;
static int g_wp_cache_w = -1, g_wp_cache_h = -1;

/* N-1 内存预算: 缓存宽度封顶 1920, 高度仍按屏幕全高(纵向不降精度, 避免二次
 * 失真)。高分辨率(2560x1600)下整屏缓存 = 宽*高*4 字节从内核堆分配, 一张
 * 就是 16.38MB, 把 32MB 内核堆压到只剩 ~8MB; 限宽后缓存横向采样分辨率降到
 * 1920, 渲染时再横向均匀放大到屏幕宽度。源壁纸本身仅 512x288, 横向再降一档
 * 肉眼几乎不可辨, 但堆占用明显下降, 且不动内核静态大数组、不额外占物理内存。 */
#define WP_CACHE_MAX_W 1280

static int hs_wallpaper_build_cache(int w, int h)
{
    uint8_t *src_px = g_wp_is_jpeg ? g_wp_jpg.rgba : g_wp_png.rgba;
    int sw = (int)(g_wp_is_jpeg ? g_wp_jpg.width : g_wp_png.width);
    int sh = (int)(g_wp_is_jpeg ? g_wp_jpg.height : g_wp_png.height);
    if (!src_px || sw <= 0 || sh <= 0) return 0;

    /* 缓存宽封顶 WP_CACHE_MAX_W; 高度保持屏幕全高, 纵向 1:1 不降精度。 */
    int cw = w < WP_CACHE_MAX_W ? w : WP_CACHE_MAX_W;
    if (cw <= 0 || cw > 4096) return 0;

    /* 布局 -> 目标矩形。Fill 是居中裁剪, Fit 是完整入屏留边,
     * Stretch 是直接拉伸, Tile/Center 用源图原始尺寸。 */
    int dw = w, dh = h, dx = 0, dy = 0;
    int stretch = 0, tile = 0;
    if (g_wp_layout == HS_WP_STRETCH) {
        stretch = 1;
    } else if (g_wp_layout == HS_WP_TILE) {
        tile = 1; dw = sw; dh = sh;
    } else if (g_wp_layout == HS_WP_CENTER) {
        dw = sw; dh = sh;
    } else {
        /* Fill/Fit: 比较 w/sw 与 h/sh，避免浮点。 */
        long aw = (long)w * sh;
        long ah = (long)h * sw;
        if (g_wp_layout == HS_WP_FIT) {
            if (aw <= ah) { dw = w; dh = (int)((long)sh * w / sw); }
            else          { dh = h; dw = (int)((long)sw * h / sh); }
        } else {
            if (aw >= ah) { dw = w; dh = (int)((long)sh * w / sw); }
            else          { dh = h; dw = (int)((long)sw * h / sh); }
        }
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (!stretch && !tile) {
        dx = (w - dw) / 2;
        dy = (h - dh) / 2;
    }

    static int xmap_buf[4096];
    for (int cx = 0; cx < cw; cx++) {
        int screen_x = cx * w / cw;                 /* 缓存列 -> 屏幕 x */
        int sx;
        if (stretch) sx = (int)((long)screen_x * sw / w);
        else if (tile) sx = screen_x % sw;
        else sx = (int)((long)(screen_x - dx) * sw / dw);
        xmap_buf[cx] = (sx < 0 || sx >= sw) ? -1 : sx;
    }

    extern void *kmalloc(uint64_t size);
    extern void kfree(void *p);
    /* P2: 换分辨率时旧缓存不释放会让新尺寸的 kmalloc 撞上 32MB 内核堆上限
     * (1920x1080 一次 8.29MB)。先释放旧的，再按新尺寸分配。 */
    if (g_wp_cache) { kfree(g_wp_cache); g_wp_cache = 0; g_wp_cache_w = g_wp_cache_h = 0; }
    uint32_t *c = (uint32_t *)kmalloc((uint64_t)cw * h * 4);
    if (!c) return 0;

    /* Fit/Center 的留边、Tile 之外的未覆盖区域统一用近黑底色，
     * 不跟随浅色主题的 colors.bg，避免出现奶油色信箱边。 */
    uint32_t bg = 0x0b0f12u;
    for (int y = 0; y < h; y++) {
        int sy;
        if (stretch) sy = (int)((long)y * sh / h);
        else if (tile) sy = y % sh;
        else sy = (int)((long)(y - dy) * sh / dh);
        uint32_t *out = c + (uint64_t)y * cw;
        if (sy < 0 || sy >= sh) {
            for (int cx = 0; cx < cw; cx++) out[cx] = bg;
            continue;
        }
        const uint8_t *row = src_px + (uint64_t)sy * sw * 4;
        for (int cx = 0; cx < cw; cx++) {
            int sx = xmap_buf[cx];
            if (sx < 0) { out[cx] = bg; continue; }
            const uint8_t *p = row + sx * 4;
            out[cx] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
        }
    }
    g_wp_cache = c;
    g_wp_cache_w = cw;
    g_wp_cache_h = h;
    return 1;
}

static int hs_wp_fade_active(void);
static void hs_wp_fade_apply(void);

static void hs_wallpaper_render(void)
{
    int w = g_shell.screen_width, h = g_shell.screen_height;
    int cw = w < WP_CACHE_MAX_W ? w : WP_CACHE_MAX_W;
    if (hs_wallpaper_png()) {
        if (!g_wp_cache || g_wp_cache_w != cw || g_wp_cache_h != h) {
            if (!hs_wallpaper_build_cache(w, h)) {
                /* 分配失败也不能留黑屏：用主题底色铺满，下一帧再试。 */
                hs_fill_rect(0, 0, w, h, g_shell.colors.bg);
                return;
            }
        }
        uint32_t *fb = (uint32_t *)hs_get_framebuffer();
        if (!fb) return;
        int ccw = g_wp_cache_w;
        for (int y = 0; y < h; y++) {
            uint32_t *dst = fb + (uint64_t)y * w;
            const uint32_t *src = g_wp_cache + (uint64_t)y * ccw;
            for (int x = 0; x < w; x++) {
                int cx = x * ccw / w;   /* 缓存横向放大到屏幕宽, 纵向 1:1 */
                dst[x] = src[cx];
            }
        }
        hs_wp_fade_apply();
        return;
    }
    if (g_wp_sel == 3) {
        /* Dusk: 紫→橙渐变天空 + 径向渐变落日 */
        hs_wallpaper_vgradient(0x2B1B3D, 0xE8834A);
        hs_fill_circle_gradient(w / 2, h * 3 / 4, hs_s(120), 0xFFD680, 0xE85D4A);
    } else if (g_wp_sel == 4) {
        /* Ocean: 青→蓝渐变 */
        hs_wallpaper_vgradient(0x0B3B4F, 0x123E7C);
    } else {
        hs_fill_rect(0, 0, w, h, g_shell.colors.bg);
    }
    hs_wp_fade_apply();
}

/* matugen 式取色: 采样网格 6x4 (边距 12.5%), 取饱和度最高的像素为源色 */
/* P0: 只把壁纸的某块矩形重铺到当前渲染目标(拖动等局部刷新用) */
static void hs_wallpaper_render_rect(int x, int y, int w, int h)
{
    int sw = g_shell.screen_width, sh = g_shell.screen_height;
    int cw = sw < WP_CACHE_MAX_W ? sw : WP_CACHE_MAX_W;
    /* 非 PNG 壁纸(渐变/纯色)或缓存尺寸不符时退回整屏: 正确性优先 */
    if (!hs_wallpaper_png() || !g_wp_cache || g_wp_cache_w != cw || g_wp_cache_h != sh) {
        hs_wallpaper_render();
        return;
    }
    uint32_t *fb = (uint32_t *)hs_get_framebuffer();
    if (!fb || !w || !h) return;
    int ccw = g_wp_cache_w;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > sw ? sw : x + w, y1 = y + h > sh ? sh : y + h;
    for (int j = y0; j < y1; j++) {
        uint32_t *dst = fb + (uint64_t)j * sw + x0;
        const uint32_t *src = g_wp_cache + (uint64_t)j * ccw;
        for (int i = x0; i < x1; i++) {
            int cx = i * ccw / sw;   /* 与整屏渲染一致的横向放大映射 */
            dst[i - x0] = src[cx];
        }
    }
}

/* 用户在 Settings 里手选过强调色后, 壁纸取色不再覆盖 —— 否则切一次壁纸
 * 就把手动选的色吃掉(theme_source 和 accent 一起被改写)。 */
static int g_accent_manual = 0;
/* 色板里"当前生效强调色"对应的那一格(按色相最近匹配), -1 = 没有匹配 */
static int g_accent_nearest_preset = -1;

static void hs_wallpaper_sample_theme(void)
{
    if (g_accent_manual) return;
    int w = g_shell.screen_width, h = g_shell.screen_height;
    uint32_t best = 0;
    int best_s = 40;                 /* 饱和度门槛: 近中性色不取 */
    for (int gy = 0; gy < 4; gy++) {
        for (int gx = 0; gx < 6; gx++) {
            int x = w / 8 + (w * gx) / 8 + w / 16;
            int y = h / 8 + (3 * h * gy) / 16 + (3 * h) / 32;
            uint32_t px = hs_get_pixel(x, y);
            int hh, ss, ll;
            rgb_to_hsl(px, &hh, &ss, &ll);
            if (ss > best_s) { best_s = ss; best = px; }
        }
    }
    hpdesk_set_theme(g_shell.theme);  /* 重置默认色板再取色, 避免叠加旋转 */
    if (best) {
        hs_theme_apply_source_color(best);
        g_shell.theme_source = best;
        vga_printf("[WALLPAPER] source color #%06x applied\n", best);
    } else {
        /* 采样不到色(纯色/低饱和壁纸)时, 原来只改了 theme_source 描边标记,
         * 没 apply —— Settings 里色板描边停在 Lavender, 而 accent 还是主题
         * 默认值(金), 用户看到的"选了紫、界面却是金"就是这个。这里补上。 */
        g_shell.theme_source = 0xD0BCFF;
        hs_theme_apply_source_color(0xD0BCFF);
    }
}

static int hs_wp_fade_active(void);
static void hs_wp_fade_begin(void);
static void hs_wp_fade_apply(void);

static void hs_wallpaper_cycle(void)
{
    hs_wp_fade_begin();
    /* 循环: 图0 -> 图1 -> 图2 -> Dusk -> Ocean -> 纯色 -> 图0
     * 图片加载失败就跳过, 不让用户点到一个空白桌面。 */
    int total = WP_IMG_COUNT + 3;
    for (int step = 1; step <= total; step++) {
        int sel = (g_wp_sel + step) % total;
        if (sel < WP_IMG_COUNT && !hs_wp_load(sel)) continue;
        g_wp_sel = sel;
        break;
    }
    /* 换了图, 整屏缓存必须作废, 下一次全量重绘会重建 */
    if (g_wp_cache) { kfree(g_wp_cache); g_wp_cache = 0; g_wp_cache_w = g_wp_cache_h = 0; }
    if (g_wp_sel >= WP_IMG_COUNT && g_wp_png.rgba) { png64_free(&g_wp_png); g_wp_loaded = -1; }
    g_content_dirty = 1;
    hs_wp_save_cfg(g_wp_sel);
    vga_printf("[WALLPAPER] sel=%d fade=%d\n", g_wp_sel, hs_wp_fade_active());
}

/* P1-6: 壁纸 Crossfade —— 只淡化壁纸层, 不淡化窗口/文字。
 * 切换时把旧壁纸预缩放缓存的所有权移交给 fade, 新壁纸重建缓存;
 * 随后 16 帧在壁纸绘制末尾按递减 alpha 叠旧缓存, UI 总是最后画新的。 */
#define WP_FADE_FRAMES 16
static uint32_t *g_wp_fade_old;
static int g_wp_fade_ow, g_wp_fade_oh, g_wp_fade_left;

static int hs_wp_fade_active(void) { return g_wp_fade_old && g_wp_fade_left > 0; }

static void hs_wp_fade_free(void)
{
    extern void kfree(void *p);
    if (g_wp_fade_old) { kfree(g_wp_fade_old); g_wp_fade_old = 0; }
    g_wp_fade_left = 0;
    g_wp_fade_ow = g_wp_fade_oh = 0;
}

static void hs_wp_fade_begin(void)
{
    hs_wp_fade_free();
    if (g_wp_sel >= WP_IMG_COUNT || !g_wp_cache) return;
    if (g_wp_cache_h != g_shell.screen_height) return;
    g_wp_fade_old = g_wp_cache;
    g_wp_fade_ow = g_wp_cache_w;
    g_wp_fade_oh = g_wp_cache_h;
    g_wp_cache = 0;            /* 旧缓存交给 fade, 新壁纸重建自己的缓存 */
    g_wp_cache_w = g_wp_cache_h = -1;
    g_wp_fade_left = WP_FADE_FRAMES;
}

static void hs_wp_fade_apply(void)
{
    if (!hs_wp_fade_active()) return;
    uint32_t *fb = (uint32_t *)hs_get_framebuffer();
    int w = g_shell.screen_width, h = g_shell.screen_height;
    if (!fb || !g_wp_fade_old) { hs_wp_fade_free(); return; }
    int left = g_wp_fade_left;
    int a_old = (left * 255) / WP_FADE_FRAMES;   /* 旧壁纸权重 255→0 */
    int a_new = 255 - a_old;
    for (int y = 0; y < h; y++) {
        const uint32_t *oldrow = g_wp_fade_old + (uint64_t)(y * g_wp_fade_oh / h) * g_wp_fade_ow;
        uint32_t *dst = fb + (uint64_t)y * w;
        for (int x = 0; x < w; x++) {
            uint32_t old = oldrow[x * g_wp_fade_ow / w];
            uint32_t nw = dst[x];
            int r = (((old >> 16) & 0xFF) * a_old + ((nw >> 16) & 0xFF) * a_new) >> 8;
            int g = (((old >> 8) & 0xFF) * a_old + ((nw >> 8) & 0xFF) * a_new) >> 8;
            int b = ((old & 0xFF) * a_old + (nw & 0xFF) * a_new) >> 8;
            dst[x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    g_wp_fade_left--;
    if (g_wp_fade_left <= 0) {
        hs_wp_fade_free();
        vga_printf("[WALLPAPER] fade done\n");
    } else g_content_dirty = 1;
}

static void hs_wp_set_layout(int layout)
{
    if (layout < 0 || layout >= HS_WP_LAYOUT_COUNT || layout == g_wp_layout) return;
    g_wp_layout = layout;
    /* 布局改变后整屏缓存作废，下一帧按新布局重建。 */
    if (g_wp_cache) { kfree(g_wp_cache); g_wp_cache = 0; g_wp_cache_w = g_wp_cache_h = 0; }
    g_content_dirty = 1;
    hs_wp_layout_save_cfg(g_wp_layout);
    vga_printf("[WALLPAPER] layout=%s\n", g_wp_layout_names[g_wp_layout]);
}

/* ============================================================================
 * 小部件
 * ========================================================================== */

void hs_widget_clock_render(hs_widget_t *w, int x, int y)
{
    (void)w;
    rtc64_local_time_t lt;
    rtc64_local_get_time(&lt);
    uint8_t h = lt.hour;
    uint8_t m = lt.minute;
    uint8_t s = lt.second;

    char time[32];
    time[0] = '0' + h / 10; time[1] = '0' + h % 10; time[2] = ':';
    time[3] = '0' + m / 10; time[4] = '0' + m % 10; time[5] = ':';
    time[6] = '0' + s / 10; time[7] = '0' + s % 10; time[8] = 0;

    void *fb = hs_get_framebuffer();
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y + 6, time, g_shell.colors.panel_fg, 14);
}

void hs_widget_cpu_render(hs_widget_t *w, int x, int y)
{
    (void)w;
    void *fb = hs_get_framebuffer();
    char buf[32];
    strcpy_hs(buf, "CPU: ");
    char num[8];
    itoa_hs(smp_get_cpu_count(), num);
    strcat_hs(buf, num);
    strcat_hs(buf, " cores");
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y + 6, buf, g_shell.colors.panel_fg, 14);
}

void hs_widget_memory_render(hs_widget_t *w, int x, int y)
{
    (void)w;
    uint64_t total, used, free;
    pmm64_get_stats(&total, &used, &free);

    void *fb = hs_get_framebuffer();
    char buf[32];
    strcpy_hs(buf, "MEM: ");
    char num[8];
    itoa_hs((int)(used / (1024 * 1024)), num);
    strcat_hs(buf, num);
    strcat_hs(buf, "MB");
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y + 6, buf, g_shell.colors.panel_fg, 14);
}

void hs_widget_workspaces_render(hs_widget_t *w, int x, int y)
{
    (void)w;
    void *fb = hs_get_framebuffer();
    int cx = x;

    for (int i = 0; i < HS_MAX_WORKSPACES; i++) {
        uint32_t color = (i == g_shell.current_workspace) ?
                         g_shell.colors.workspace_active :
                         g_shell.colors.workspace_inactive;

        char name[4];
        name[0] = '1' + i;
        name[1] = 0;

        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           cx, y + 6, name, color, 14);
        cx += 16;
    }
}

void hs_widget_update_all(void)
{
    /* 小部件在渲染时实时更新，无需预计算 */
}

/* ============================================================================
 * 面板系统
 * ========================================================================== */

void hs_panel_init(hs_panel_t *panel, hs_panel_pos_t pos, int height)
{
    panel->position = pos;
    panel->height = height;
    panel->widget_count = 0;
}

/* ---------- 面板毛玻璃 (v1: 背景取自壁纸层) ----------
 * 渲染顺序是 壁纸 -> 面板 -> 窗口 -> 合成, 所以面板绘制时 back buffer 里只有
 * 壁纸 —— 这正是毛玻璃该透出的东西(顶栏下方是桌面背景, 不是窗口)。
 *
 * 背景从 framebuffer 取, 不从 surface 取: 壁纸是直写 framebuffer 的, surface 里
 * 此时还没有壁纸, 在 surface 里采样只会得到一块黑。
 *
 * 模糊用分离式两趟(水平一趟 + 垂直一趟), 滑窗实现, 复杂度 O(像素):
 * 逐像素邻域平均是 O(像素 x r^2), 1920x40 + r=10 就是 1.6 亿次读, 每帧都算
 * 会把启动和重绘都拖垮(hpdesk 自己在阴影那段注释里已经否掉了这个写法)。
 *
 * 结果按 (w,h) 缓存, 壁纸/分辨率不变就不重算 —— 面板每帧重绘, 但背景每帧不变,
 * 只有贴图成本。 */
#define PGLASS_RADIUS 10
#define PGLASS_TINT_A 200     /* 面板底色覆盖不透明度, 留 55/255 给壁纸透出 */
static uint32_t *g_pglass_buf;
static int g_pglass_w, g_pglass_h;
static int g_pglass_dirty = 1;

static void hs_panel_glass_invalidate(void) { g_pglass_dirty = 1; }

static int hs_panel_glass_build(int w, int h)
{
    if (w <= 0 || h <= 0 || w > 4096 || h > 256) return 0;
    if (hs_get_framebuffer() == 0) return 0;

    extern void *kmalloc(uint64_t size);
    extern void kfree(void *p);

    if (!g_pglass_buf || g_pglass_w != w || g_pglass_h != h) {
        if (g_pglass_buf) kfree(g_pglass_buf);
        g_pglass_buf = (uint32_t *)kmalloc((uint64_t)w * h * 4);
        if (!g_pglass_buf) { g_pglass_w = g_pglass_h = 0; return 0; }
        g_pglass_w = w; g_pglass_h = h;
    }

    uint32_t *fb  = (uint32_t *)hs_get_framebuffer();
    uint32_t *buf = g_pglass_buf;

    /* 拷贝背景块 */
    for (int py = 0; py < h; py++)
        for (int px = 0; px < w; px++)
            buf[py * w + px] = fb[py * w + px];

    /* 水平一趟。读写必须分离: 写回同一行会让后面滑窗读到已经模糊过的像素,
     * 结果是一列列的拖影。用一行宽度的临时缓冲承接。 */
    {
        uint32_t *tmp = (uint32_t *)kmalloc((uint64_t)w * 4);
        if (!tmp) return 0;
        for (int py = 0; py < h; py++) {
            uint32_t *row = buf + py * w;
            int rr = 0, gg = 0, bb = 0, n = 0;
            for (int k = -PGLASS_RADIUS; k <= PGLASS_RADIUS; k++) {
                int sx = k < 0 ? 0 : (k >= w ? w - 1 : k);
                uint32_t c = row[sx];
                rr += (c >> 16) & 0xFF; gg += (c >> 8) & 0xFF; bb += c & 0xFF; n++;
            }
            for (int px = 0; px < w; px++) {
                tmp[px] = (uint32_t)(((rr / n) << 16) | ((gg / n) << 8) | (bb / n));
                int sxo = px - PGLASS_RADIUS;   if (sxo < 0) sxo = 0; else if (sxo >= w) sxo = w - 1;
                int sxi = px + PGLASS_RADIUS + 1; if (sxi < 0) sxi = 0; else if (sxi >= w) sxi = w - 1;
                uint32_t co = row[sxo], ci = row[sxi];
                rr += (int)((ci >> 16) & 0xFF) - (int)((co >> 16) & 0xFF);
                gg += (int)((ci >> 8)  & 0xFF) - (int)((co >> 8)  & 0xFF);
                bb += (int)(ci & 0xFF)         - (int)(co & 0xFF);
            }
            for (int px = 0; px < w; px++) row[px] = tmp[px];
        }
        kfree(tmp);
    }

    /* 垂直一趟。列方向没有连续临时缓冲可用(列不连续), 直接用 h 长的临时列。 */
    {
        uint32_t *tmp = (uint32_t *)kmalloc((uint64_t)h * 4);
        if (!tmp) return 0;
        for (int px = 0; px < w; px++) {
            int rr = 0, gg = 0, bb = 0, n = 0;
            for (int k = -PGLASS_RADIUS; k <= PGLASS_RADIUS; k++) {
                int sy = k < 0 ? 0 : (k >= h ? h - 1 : k);
                uint32_t c = buf[sy * w + px];
                rr += (c >> 16) & 0xFF; gg += (c >> 8) & 0xFF; bb += c & 0xFF; n++;
            }
            for (int py = 0; py < h; py++) {
                tmp[py] = (uint32_t)(((rr / n) << 16) | ((gg / n) << 8) | (bb / n));
                int syo = py - PGLASS_RADIUS;   if (syo < 0) syo = 0; else if (syo >= h) syo = h - 1;
                int syi = py + PGLASS_RADIUS + 1; if (syi < 0) syi = 0; else if (syi >= h) syi = h - 1;
                uint32_t co = buf[syo * w + px], ci = buf[syi * w + px];
                rr += (int)((ci >> 16) & 0xFF) - (int)((co >> 16) & 0xFF);
                gg += (int)((ci >> 8)  & 0xFF) - (int)((co >> 8)  & 0xFF);
                bb += (int)(ci & 0xFF)         - (int)(co & 0xFF);
            }
            for (int py = 0; py < h; py++) buf[py * w + px] = tmp[py];
        }
        kfree(tmp);
    }

    g_pglass_dirty = 0;
    return 1;
}

/* 把模糊底板贴上屏, 并把面板底色按 alpha 混进去。
 * alpha=200 意味着面板底色仍占主导(用户此前定下的 224 半透明观感), 模糊只在
 * 剩下的 55/255 里透出来 —— 这也是为什么要真模糊: 55/255 的透出量在小图上
 * 看不出来, 但在 1920 宽的顶栏上是一整条, 纯色贴上去等于没效果。 */
static void hs_panel_glass_blit(int x, int y, int w, int h, uint32_t tint, int alpha)
{
    if (!g_pglass_buf || g_pglass_w != w || g_pglass_h != h) {
        hs_fill_rect(x, y, w, h, tint);
        return;
    }
    int tr = (tint >> 16) & 0xFF, tg = (tint >> 8) & 0xFF, tb = tint & 0xFF;
    for (int py = 0; py < h; py++) {
        uint32_t *src = g_pglass_buf + py * w;
        for (int px = 0; px < w; px++) {
            uint32_t c = src[px];
            int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            r = (r * (255 - alpha) + tr * alpha) / 255;
            g = (g * (255 - alpha) + tg * alpha) / 255;
            b = (b * (255 - alpha) + tb * alpha) / 255;
            gfx64_put_pixel(x + px, y + py, (uint32_t)((r << 16) | (g << 8) | b));
        }
    }
}

void hs_panel_render(hs_panel_t *panel)
{
    int y = (panel->position == HS_PANEL_TOP) ? 0 :
            g_shell.screen_height - panel->height;

    /* 面板背景: 毛玻璃(背景取自壁纸层 + 面板底色按 alpha 混入)。
     * build 结果按 (w,h) 缓存, 壁纸不变就不重算; build 失败则退回纯色。 */
    {
        int gw = g_shell.screen_width, gh = panel->height;
        if (g_pglass_dirty || g_pglass_w != gw || g_pglass_h != gh) {
            if (!hs_panel_glass_build(gw, gh))
                hs_fill_rect(0, y, gw, gh, g_shell.colors.panel_bg);
        }
        if (g_pglass_buf && g_pglass_w == gw && g_pglass_h == gh)
            hs_panel_glass_blit(0, y, gw, gh, g_shell.colors.panel_bg, PGLASS_TINT_A);
        else
            hs_fill_rect(0, y, gw, gh, g_shell.colors.panel_bg);
    }

    /* 面板底部/顶部边框 */
    int border_y = (panel->position == HS_PANEL_TOP) ?
                   y + panel->height - 1 : y;
    hs_fill_rect(0, border_y, g_shell.screen_width, 1,
                    g_shell.colors.border);

    /* 渲染小部件（左对齐） */
    int x = 8;
    for (int i = 0; i < panel->widget_count; i++) {
        hs_widget_t *w = &panel->widgets[i];
        w->x = x;
        w->y = y;

        switch (w->type) {
            case HS_WIDGET_CLOCK:
                hs_widget_clock_render(w, x, y);
                x += 80;
                break;
            case HS_WIDGET_CPU:
                hs_widget_cpu_render(w, x, y);
                x += 80;
                break;
            case HS_WIDGET_MEMORY:
                hs_widget_memory_render(w, x, y);
                x += 80;
                break;
            case HS_WIDGET_WORKSPACES:
                hs_widget_workspaces_render(w, x, y);
                x += HS_MAX_WORKSPACES * 16 + 8;
                break;
            default:
                x += 40;
                break;
        }
        x += 16;  /* 小部件间距 */
    }
}

void hpdesk_add_widget(hs_panel_pos_t panel, hs_widget_type_t type)
{
    hs_panel_t *p = (panel == HS_PANEL_TOP) ?
                    &g_shell.top_panel : &g_shell.bottom_panel;

    if (p->widget_count >= HS_MAX_WIDGETS) return;

    hs_widget_t *w = &p->widgets[p->widget_count];
    w->type = type;
    w->x = 0;
    w->y = 0;
    w->width = 60;
    w->height = HS_PANEL_HEIGHT - 4;
    w->text[0] = 0;
    p->widget_count++;
}

/* ============================================================================
 * 启动器
 * ========================================================================== */

/* 启动器: 大小写不敏感前缀匹配 (V0.54.7) */
static int hs_app_match(const char *name, const char *input)
{
    int j = 0;
    while (input[j]) {
        char a = name[j], b = input[j];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b || !name[j]) return 0;
        j++;
    }
    return 1;
}

static int hs_launcher_first_match(void)
{
    if (g_shell.launcher_input[0] == 0) return 0;
    for (int i = 0; i < g_shell.app_count; i++)
        if (hs_app_match(g_shell.apps[i].name, g_shell.launcher_input)) return i;
    return -1;
}

/* V0.55: 启动器滚动窗口 (应用数超过 8 行时跟随选中项) */
static int g_launcher_scroll = 0;

void hs_launcher_render(void)
{
    if (!g_shell.launcher_visible) return;

    int w = 500;
    int h = 350;
    int x = (g_shell.screen_width - w) / 2;
    int y = (g_shell.screen_height - h) / 2 - 50;

    /* 启动器背景（圆角卡片） */
    hs_fill_rounded_rect(x, y, w, h, 16, g_shell.colors.window_bg);
    hs_draw_rounded_rect(x, y, w, h, 16, g_shell.colors.border);

    /* 搜索框 */
    hs_fill_rounded_rect(x + 16, y + 16, w - 32, 40, 8, g_shell.colors.panel_bg);
    hs_draw_rounded_rect(x + 16, y + 16, w - 32, 40, 8, g_shell.colors.accent);

    void *fb = hs_get_framebuffer();

    /* 搜索图标 */
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + 28, y + 26, "~", g_shell.colors.panel_fg, 20);

    /* 输入文字 */
    char prompt[80];
    strcpy_hs(prompt, g_shell.launcher_input);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + 52, y + 26, prompt, g_shell.colors.window_fg, 18);

    /* 光标 */
    int cursor_x = x + 52 + strlen_hs(g_shell.launcher_input) * 10;
    hs_fill_rect(cursor_x, y + 26, 2, 18, g_shell.colors.accent);

    /* 应用网格 (对齐 Clavis SpotlightAppGrid: 6列, cell≈98x96, 图标44+标签, 滚动) */
    int list_y = y + 68;
    int match_idx[HS_MAX_APPS];
    int nm = 0, sel_pos = 0;
    for (int i = 0; i < g_shell.app_count; i++) {
        if (g_shell.launcher_input[0] != 0 &&
            !hs_app_match(g_shell.apps[i].name, g_shell.launcher_input))
            continue;
        if (i == g_shell.selected_app) sel_pos = nm;
        match_idx[nm++] = i;
    }
    const int cols = 6;
    const int rows_vis = 3;
    int pad = hs_sx(18);
    int cell_w = (w - 2 * pad) / cols;
    int cell_h = hs_sy(92);
    int rows = (nm + cols - 1) / cols;
    int sel_row = sel_pos / cols;
    if (sel_row < g_launcher_scroll) g_launcher_scroll = sel_row;
    if (sel_row >= g_launcher_scroll + rows_vis)
        g_launcher_scroll = sel_row - rows_vis + 1;
    {
        int maxs = rows - rows_vis;
        if (maxs < 0) maxs = 0;
        if (g_launcher_scroll > maxs) g_launcher_scroll = maxs;
        if (g_launcher_scroll < 0) g_launcher_scroll = 0;
    }

    for (int r = 0; r < rows_vis; r++) {
        int row = g_launcher_scroll + r;
        if (row >= rows) break;
        for (int c = 0; c < cols; c++) {
            int pos = row * cols + c;
            if (pos >= nm) break;
            int i = match_idx[pos];
            hs_app_t *app = &g_shell.apps[i];
            int cx = x + pad + c * cell_w;
            int cy = list_y + r * cell_h;
            int sel = (i == g_shell.selected_app);

            /* 选中高亮: primaryContainer 底 + primary 描边 */
            if (sel) {
                hs_fill_rounded_rect(cx + 2, cy + 2, cell_w - 4, cell_h - 4, 10,
                                        g_shell.colors.accent_pressed);
                hs_draw_rounded_rect(cx + 2, cy + 2, cell_w - 4, cell_h - 4, 10,
                                        g_shell.colors.accent);
            }

            /* 图标块 */
            int isz = hs_s(44);
            int ix = cx + (cell_w - isz) / 2;
            int iy = cy + hs_sy(10);
            hs_fill_rounded_rect(ix, iy, isz, isz, hs_s(10), g_shell.colors.accent);
            int tl = 0; while (app->icon[tl] && tl < 3) tl++;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               ix + (isz - tl * hs_sx(9)) / 2, iy + hs_sy(12),
                               app->icon, hs_on_accent(), hs_s(18));

            /* 名称标签 (居中, 截断) */
            const char *disp = hs_app_display_name(app->name);
            char label[32];
            int maxc = (cell_w - 8) / hs_sx(7);
            if (maxc > 15) maxc = 15;
            int ln = 0, wide = 0;
            for (int j = 0; disp[j]; j++) {
                if ((unsigned char)disp[j] >= 0x80) { wide = 1; break; }
            }
            if (wide) {
                while (disp[ln] && ln < 31) { label[ln] = disp[ln]; ln++; }
            } else {
                while (disp[ln] && ln < maxc) { label[ln] = disp[ln]; ln++; }
                if (disp[ln] && ln > 2) { label[ln - 2] = '.'; label[ln - 1] = '.'; }
            }
            label[ln] = 0;
            int lw = hs_text_width(label, hs_s(12));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               cx + (cell_w - lw) / 2, cy + cell_h - hs_sy(24),
                               label, g_shell.colors.window_fg, hs_s(12));
        }
    }
}

void hs_launcher_handle_key(int key)
{
    if (key == 27) {  /* ESC */
        g_shell.launcher_visible = 0;
        return;
    }
    if (key == KEY_EXT_UP || key == KEY_EXT_DOWN ||
        key == KEY_EXT_LEFT || key == KEY_EXT_RIGHT) {
        /* 网格导航: 左右 ±1, 上下 ±6 (对齐 SpotlightAppGrid 列数) */
        int dir = (key == KEY_EXT_LEFT) ? -1 :
                  (key == KEY_EXT_RIGHT) ? 1 :
                  (key == KEY_EXT_UP) ? -6 : 6;
        int i = g_shell.selected_app + dir;
        while (i >= 0 && i < g_shell.app_count) {
            if (g_shell.launcher_input[0] == 0 ||
                hs_app_match(g_shell.apps[i].name, g_shell.launcher_input)) {
                g_shell.selected_app = i;
                return;
            }
            i += dir;
        }
        return;
    }
    if (key == '\n' || key == '\r') {  /* Enter */
        /* 启动选中的应用 (内置 -> 窗口; 外部 -> HS_APP_GAME 会话) */
        hs_launch_app_index(g_shell.selected_app);
        g_shell.launcher_visible = 0;
        return;
    }
    if (key == '\b') {  /* Backspace */
        if (g_shell.launcher_cursor > 0) {
            g_shell.launcher_cursor--;
            g_shell.launcher_input[g_shell.launcher_cursor] = 0;
            int m = hs_launcher_first_match();
            g_shell.selected_app = (m >= 0) ? m : 0;
        }
        return;
    }
    if (key >= 0x20 && key < 0x7F && g_shell.launcher_cursor < 63) {
        g_shell.launcher_input[g_shell.launcher_cursor++] = key;
        g_shell.launcher_input[g_shell.launcher_cursor] = 0;
        /* 输入后自动选中所匹配的应用 (V0.54.7) */
        int m = hs_launcher_first_match();
        g_shell.selected_app = (m >= 0) ? m : 0;
    }
}

void hpdesk_toggle_launcher(void)
{
    /* 打开/关闭时重读安装注册表: hepkg 刚安装/卸载的应用能立即出现/消失 */
    hpdesk_registry_reload();
    g_shell.launcher_visible = !g_shell.launcher_visible;
    g_shell.launcher_input[0] = 0;
    g_shell.launcher_cursor = 0;
    g_shell.selected_app = 0;
}

/* ============================================================================
 * 窗口管理
 * ========================================================================== */

/* ============================================================================
 * §5-2 桌面状态 owner (第 2 步: z-order / 焦点)
 *
 * 第 1 步只把"脏矩形"收回 owner: 非 owner 只能置 g_desk_req_dirty, 由主循环消费。
 * 但 z_order[] 与 focus_window 同样是"多步簿记" —— 置顶要先把 id 从 z_order 里
 * 摘掉再追加(重排), 焦点要先清所有窗口的 focus 位再置一个。这些都不是单字原子,
 * 两个核同时改会留下重复 id / 两个 focus=1, 而 g_wm_lock 只保证"不撕裂",
 * 不保证"谁有权改"。所以这一层补的不是锁, 是**准入**。
 *
 * 判据: 非 owner 试图改 z-order/焦点时, 串口立刻出现
 *   [DESKOWN] reject <what> from slot=0xN
 * 并且该次调用被拒绝(状态不变)。owner 上下文调用一律放行。
 * 启动期(owner 尚未认领)放行 —— 那时还没进主循环, 不可能有第二个核在改。
 * ========================================================================== */
static int g_desk_owner_slot = -1;
static volatile uint32_t g_owner_guard_pass = 0;
static volatile uint32_t g_owner_guard_reject = 0;

void hpdesk_claim_owner(void)
{
    if (g_desk_owner_slot >= 0) return;
    extern int process64_current_index(void);
    extern void vga_put_hex(uint64_t v);
    g_desk_owner_slot = process64_current_index();
    vga_puts("[DESKOWN] owner slot=");
    vga_put_hex((uint64_t)(g_desk_owner_slot < 0 ? 0 : g_desk_owner_slot));
    vga_puts(" (dirty+zorder+focus armed)\n");
}

int hpdesk_is_owner(void)
{
    extern int process64_current_index(void);
    if (g_desk_owner_slot < 0) return 0;
    return process64_current_index() == g_desk_owner_slot;
}

/* 窗口层级 / 焦点类入口的准入检查。返回 1 = 允许, 0 = 拒绝。 */
int hpdesk_owner_guard(const char *what)
{
    if (g_desk_owner_slot < 0) return 1;      /* 启动期: 未认领, 放行 */
    if (hpdesk_is_owner()) {
        __atomic_add_fetch(&g_owner_guard_pass, 1, __ATOMIC_RELAXED);
        return 1;
    }
    uint32_t n = __atomic_add_fetch(&g_owner_guard_reject, 1, __ATOMIC_RELAXED);
    if (n == 1) {
        extern int process64_current_index(void);
        extern void vga_put_hex(uint64_t v);
        vga_puts("[DESKOWN] reject ");
        vga_puts(what);
        vga_puts(" from slot=");
        vga_put_hex((uint64_t)(uint32_t)process64_current_index());
        vga_puts("\n");
    }
    return 0;
}

uint32_t hpdesk_owner_guard_stats(uint32_t *rejects)
{
    if (rejects) *rejects = __atomic_load_n(&g_owner_guard_reject, __ATOMIC_RELAXED);
    return __atomic_load_n(&g_owner_guard_pass, __ATOMIC_RELAXED);
}

/* §5-2 第 2 步自检: 在 owner 上下文里真的走一遍 create -> focus -> destroy,
 * 而不是只计数 —— 启动时桌面上本来没有窗口, 光看 pass 恒为 0 证明不了接线。
 * 探针请求屏外 1x1、立刻销毁; 注意 WM 几何钳制会把它放大到最小 200x120 并
 * 拉回屏内(见 hs_window_create_inner), 但它在首帧渲染前就销毁, 不留可见窗口。
 *
 * 判据(显式期望, 不允许静默吞掉):
 *   ok == 1       owner 上下文直探放行
 *   pass >= 2     守卫至少放行 selftest 与 create 两次
 *   reject == 0   无非 owner 调用被误放/误拒
 *   created == 1  探针窗口真的建起来了(旧台账 D-3: 这一步返回 0 却被放过)
 * 任一不满足都打 FAIL 行, fail_code 位掩码给出可观测原因:
 *   0x1 守卫直探被拒 / 0x2 pass 不足 2 / 0x4 存在 reject / 0x8 探针未建成。
 *
 * D-3 实测(2026-11-17, 64 位 UEFI/OVMF, devrun tag d3probe-2026-11-17,
 * 原始串口 devrun/logs/d3probe-2026-11-17/ser64.log):
 *   [DESKOWN] owner slot=0x0 (dirty+zorder+focus armed)
 *   [WM] create owner-probe 200x120
 *   [DESKOWN] selftest PASS pass=00000003 reject=00000000 create_probe=00000001
 * 台账旧描述("create 返回 0, 判据 pass>=1 && reject==0 静默吞掉")已被上一轮
 * 初始化顺序修复推翻: 根因是 BSS 槽位 id=0 而空闲判据 id<0, 自检前窗口表还没
 * 初始化; 现 desktop64_run 在自检前显式调 hs_window_manager_init()。 */
int hpdesk_owner_guard_selftest(void)
{
    extern void vga_put_hex(uint64_t v);
    /* 1) owner 上下文里直探一次: 必须放行(pass +1)。
     * 2) 真的走一次 create + destroy(探针窗口), **参与判定**。 */
    int ok = hpdesk_owner_guard("selftest");
    hs_window_t *w = hs_window_create(HS_WINDOW_FLOATING, "owner-probe", -64, -64, 1, 1);
    int created = 0;
    if (w) { created = 1; hs_window_destroy(w); }
    uint32_t rej = 0;
    uint32_t pass = hpdesk_owner_guard_stats(&rej);

    unsigned fail = 0;
    if (!ok)      fail |= 0x1;
    if (pass < 2) fail |= 0x2;
    if (rej != 0) fail |= 0x4;
    if (!created) fail |= 0x8;
    const char *verdict = (fail == 0) ? "PASS" : "FAIL";

    vga_puts("[DESKOWN] zorder/focus selftest ");
    vga_puts(verdict);
    vga_puts(" pass=");
    vga_put_hex((uint64_t)pass);
    vga_puts(" reject=");
    vga_put_hex((uint64_t)rej);
    vga_puts(" create_probe=");
    vga_put_hex((uint64_t)created);
    vga_puts(" fail_code=");
    vga_put_hex((uint64_t)fail);
    vga_puts("\n");
    /* 同一结果再走一遍串口: vga_puts 写的是文本模式显存, 图形模式下看不见,
     * 回归也只能抓到串口。这条自检必须能被自动化验到, 否则 D-3 那种
     * "绿灯但内部失败"又要靠人眼截图猜。 */
    {
        extern void serial_puts(uint16_t, const char*);
        extern void serial_puthex(uint16_t, uint32_t);
        serial_puts(0x3F8, "[DESKOWN] selftest ");
        serial_puts(0x3F8, verdict);
        serial_puts(0x3F8, " pass=");  serial_puthex(0x3F8, pass);
        serial_puts(0x3F8, " reject="); serial_puthex(0x3F8, rej);
        serial_puts(0x3F8, " create_probe="); serial_puthex(0x3F8, (uint32_t)created);
        serial_puts(0x3F8, " fail_code="); serial_puthex(0x3F8, fail);
        serial_puts(0x3F8, "\n");
    }
    return (fail == 0) ? 0 : -1;
}

/* 全局窗口管理器 */
static hs_window_manager_t g_wm;

/* SB-16: 窗口管理器锁。
 * 当前所有窗口操作（创建/置顶/关闭/焦点）都由 BSP 桌面主循环驱动，
 * 并发窗口尚未打开。这把锁为 SB-25 预埋：窗口槽扫描 + 占位、z_order
 * 重排必须原子，否则两个绘制者会拿到同一个槽或让 z 序出现重复 id。
 * 只锁簿记，不锁窗口内容渲染。 */
static spinlock_t g_wm_lock;

static inline uint64_t wm_lock(void) { return spinlock_lock_irqsave(&g_wm_lock); }
static inline void wm_unlock(uint64_t f) { spinlock_unlock_irqrestore(&g_wm_lock, f); }

void hs_window_manager_init(void)
{
    g_wm.window_count = 0;
    g_wm.focus_window = -1;
    g_wm.z_count = 0;
    g_wm.cascade_index = 0;
    for (int i = 0; i < HS_MAX_WINDOWS; i++) {
        g_wm.windows[i].visible = 0;
        g_wm.windows[i].id = -1;   /* 槽位空闲标记(visible=0 不等于空闲: 最小化/布局隐藏仍占用) */
        g_wm.z_order[i] = -1;
    }
}

/* V0.13.13: 自动级联定位 — x/y 传 -1 时在右侧区域级联排布, 避开左侧系统面板 */
static void hs_window_auto_pos(int *x, int *y, int w, int h)
{
    /* 窗口几何统一到真实屏尺寸(第 1/4 步: 只动 auto_pos)。
     * 旧实现硬编码 1024/768: 窗口宽 1270 时 nx = 1024-1270 = -246, 窗口被甩出屏外,
     * 渲染成一整块压在桌面上的色块。任何 >1024 的屏、任何大体量窗口都会踩这个坑。 */
    int scr_w = g_shell.screen_width > 0 ? g_shell.screen_width : 1024;
    int scr_h = g_shell.screen_height > 0 ? g_shell.screen_height : 768;
    if (*x != -1 && *y != -1) {
        /* 已显式指定坐标: 只做屏内兜底, 不再套 1024 假设 */
        if (*x <= 0) *x = 1;
        if (*x + w > scr_w) *x = scr_w - w;
        if (*y <= 0) *y = 1;
        if (*y + h > scr_h) *y = scr_h - h;
        return;
    }
    /* 默认位置: 屏幕正中。只有新窗口会盖住已有窗口的标题栏时, 才按
     * 24/20px 轻微错开, 保证旧窗口还能拖动; 其余情况一律回到正中心。
     * 旧实现用全局 cascade_index 且只在系统初始化时清零, 开关几次后新窗口
     * 会带着历史偏移量出现, 看起来就是"点开了但不居中"。 */
    int base_x = (scr_w - w) / 2;
    int base_y = (scr_h - h) / 2;
    int nx = base_x, ny = base_y;
    for (int attempt = 0; attempt < 6; attempt++) {
        int cx = base_x + attempt * hs_sx(24);
        int cy = base_y + attempt * hs_sy(20);
        if (cx + w > scr_w) cx = scr_w - w;
        if (cx < 0) cx = 0;
        if (cy + h > scr_h) cy = scr_h - h;
        if (cy < 0) cy = 0;

        int covers_titlebar = 0;
        for (int i = 0; i < g_wm.window_count; i++) {
            hs_window_t *e = &g_wm.windows[i];
            if (e->id < 0 || !e->visible ||
                e->type != HS_WINDOW_FLOATING ||
                e->workspace != g_shell.current_workspace ||
                e->state == HS_WINDOW_STATE_MINIMIZED) continue;
            if (cx < e->x + e->width && cx + w > e->x &&
                cy < e->y + hs_sy(24) && cy + h > e->y) {
                covers_titlebar = 1;
                break;
            }
        }
        nx = cx;
        ny = cy;
        if (!covers_titlebar) break;
    }
    *x = nx;
    *y = ny;
    g_wm.cascade_index = 0;
}

/* 应用窗口策略表：DIP 值。所有应用窗口的默认/最小尺寸从这里取，
 * 不再在 hs_apps.c / hs_systools64.c / hpdesk.c 各写一组常数。 */
static const hs_app_layout_spec_t g_app_layout_specs[] = {
    { HS_APP_NONE,     "Generic",        640, 480, 320, 200, HS_FS_BIT_IMMERSIVE | HS_FS_BIT_CONTENT, 1 },
    { HS_APP_SETTINGS, "Settings",       600, 560, 480, 440, 0,                                      1 },
    { HS_APP_FILES,    "Files",          780, 500, 560, 360, HS_FS_BIT_IMMERSIVE,                   1 },
    { HS_APP_TERMINAL, "Terminal",       720, 460, 480, 300, HS_FS_BIT_IMMERSIVE,                   1 },
    { HS_APP_EDITOR,   "Editor",         820, 560, 600, 400, HS_FS_BIT_IMMERSIVE,                   1 },
    { HS_APP_TASK,     "Task Manager",   680, 480, 560, 360, 0,                                      1 },
    { HS_APP_IMAGE,    "Image",          680, 520, 400, 300, HS_FS_BIT_CONTENT,                     1 },
    { HS_APP_VIEWER,   "Viewer",         600, 480, 420, 320, HS_FS_BIT_IMMERSIVE,                  1 },
    { HS_APP_DEVMGR,   "Device Manager", 720, 520, 600, 400, 0,                                      1 },
    { HS_APP_DISKMGR,  "Disk Manager",   720, 540, 600, 400, 0,                                      1 },
    { HS_APP_LOGVIEW,  "Log Viewer",     780, 540, 600, 400, HS_FS_BIT_IMMERSIVE,                   1 },
};

const hs_app_layout_spec_t *hs_app_layout_spec_get(int app_id)
{
    for (unsigned i = 0; i < sizeof(g_app_layout_specs) / sizeof(g_app_layout_specs[0]); i++) {
        if (g_app_layout_specs[i].app_id == app_id) return &g_app_layout_specs[i];
    }
    return 0;
}

void hs_window_set_app_layout(hs_window_t *win, int app_id)
{
    if (!win) return;
    const hs_app_layout_spec_t *spec = hs_app_layout_spec_get(app_id);
    if (!spec) return;

    win->app_id = app_id;
    win->layout_spec = spec;
    win->min_width = hs_sx(spec->min_w);
    win->min_height = hs_sy(spec->min_h);
    if (win->min_width < hs_sx(320)) win->min_width = hs_sx(320);
    if (win->min_height < hs_sy(200)) win->min_height = hs_sy(200);
    if (win->width < win->min_width) win->width = win->min_width;
    if (win->height < win->min_height) win->height = win->min_height;
    win->content_dirty = 1;

    vga_puts("[WM] layout ");
    vga_puts(spec->title);
    vga_puts(" min=");
    { char nb[16]; hs_itoa(win->min_width, nb); vga_puts(nb); }
    vga_puts("x");
    { char nb[16]; hs_itoa(win->min_height, nb); vga_puts(nb); }
    vga_puts("\n");
}

/* 创建窗口 */
hs_window_t *hs_window_create_inner(hs_window_type_t type, const char *title,
                              int x, int y, int w, int h)
{
    /* 找空闲槽(id==-1)并统计活跃窗口数；仅当活跃窗口真正占满才失败。
     * 修复槽位泄漏: 旧实现用 window_count 线性追加, 关闭不回收, 反复开关 32 次后无法再开窗 */
    int slot = -1, active = 0;
    for (int i = 0; i < HS_MAX_WINDOWS; i++) {
        if (g_wm.windows[i].id >= 0) {
            if (g_wm.windows[i].visible) active++;
        } else if (slot < 0) {
            slot = i;
        }
    }
    if (active >= HS_MAX_WINDOWS || slot < 0) return NULL;

    hs_window_t *win = &g_wm.windows[slot];
    win->id = slot;
    win->app_id = HS_APP_NONE;
    win->layout_spec = 0;
    win->min_width = hs_sx(320);
    win->min_height = hs_sy(200);
    win->type = type;
    win->state = HS_WINDOW_STATE_NORMAL;
    win->fullscreen_mode = HS_FS_NONE;
    win->fs_restore_x = win->fs_restore_y = 0;
    win->fs_restore_w = win->fs_restore_h = 0;
    win->fs_restore_state = HS_WINDOW_STATE_NORMAL;
    win->surface = 0;
    win->surface_w = win->surface_h = 0;
    win->content_dirty = 1;
    win->hover_rel_x = win->hover_rel_y = -1;
    win->hover_inside = 0;

    /* 复制标题 */
    int i = 0;
    while (title && title[i] && i < 63) {
        win->title[i] = title[i];
        i++;
    }
    win->title[i] = 0;

    /* 窗口几何统一入口(单点钳制 + 可观测)。
     * 各 app 传的是物理像素基准值(520x420 等), 内容渲染也按同一基准画,
     * 所以这里不再二次缩放 —— 只做钳制, 并打印实际尺寸, 避免再出现
     * "窗口尺寸改了但内容不缩放, 看起来像没画满"那类问题。
     * 要真正按 DPI 放大窗口, 必须连同该窗口的内容渲染一起改(见 Settings 的做法)。 */
    {
        int max_w = g_shell.screen_width - hs_sx(40);
        int max_h = g_shell.screen_height - hs_sy(80);
        if (max_w > 0 && w > max_w) w = max_w;
        if (max_h > 0 && h > max_h) h = max_h;
        if (w < win->min_width) w = win->min_width;
        if (h < win->min_height) h = win->min_height;
    }
    {
        char nb[16];
        vga_puts("[WM] create ");
        vga_puts(title ? title : "?");
        vga_puts(" ");
        hs_itoa(w, nb);
        vga_puts(nb);
        vga_puts("x");
        hs_itoa(h, nb);
        vga_puts(nb);
        vga_puts("\n");
    }

    /* V0.13.13: 自动级联定位(传 -1 时) */
    hs_window_auto_pos(&x, &y, w, h);
    win->x = x;
    win->y = y;
    win->width = w;
    win->height = h;
    win->prev_x = x;
    win->prev_y = y;
    win->prev_w = w;
    win->prev_h = h;
    win->visible = 1;
    win->focus = 0;
    win->workspace = g_shell.current_workspace;
    win->always_on_top = (type == HS_WINDOW_PANEL || type == HS_WINDOW_POPUP);
    win->bg_color = g_shell.colors.window_bg;
    win->border_color = g_shell.colors.border;
    win->dragging = 0;
    win->render = NULL;
    win->anim_start = g_frame_no;
    win->anim_dur = 12;  /* ≈200ms @60fps, Clavis durations.small */

    /* 维护高水位 window_count(=最大已用槽位下标+1), 兼容 for i<window_count 遍历与 id<window_count 校验 */
    if (slot + 1 > g_wm.window_count) g_wm.window_count = slot + 1;
    /* 添加到 z_order(空闲槽被回收时其 id 已从 z_order 移除, 此处不会产生重复 id) */
    g_wm.z_order[g_wm.z_count++] = win->id;

    /* V0.13.16: 新窗口自动获得焦点(修复平铺/快捷键作用目标缺失) */
    for (int i = 0; i < g_wm.window_count; i++) g_wm.windows[i].focus = 0;
    win->focus = 1;
    g_wm.focus_window = win->id;

    return win;
}

/* SB-16 wrapper：槽扫描 + 占位 + z_order 入表在锁内完成 */
hs_window_t *hs_window_create(hs_window_type_t type, const char *title,
                              int x, int y, int w, int h)
{
    if (!hpdesk_owner_guard("create")) return 0;
    uint64_t wf = wm_lock();
    hs_window_t *r = hs_window_create_inner(type, title, x, y, w, h);
    wm_unlock(wf);
    /* 列布局下新窗口立即进入列, 不再先落在级联位置再等下一次布局。 */
    if (r && r->type == HS_WINDOW_FLOATING &&
        g_shell.workspaces[g_shell.current_workspace].layout == HS_LAYOUT_COLUMNS) {
        hs_layout_apply();
        hs_columns_ensure_visible(r);
    }
    return r;
}

/* 按应用策略表创建：默认尺寸取 DIP，最小尺寸随窗口生效。 */
hs_window_t *hs_window_create_app(int app_id, const char *title)
{
    const hs_app_layout_spec_t *spec = hs_app_layout_spec_get(app_id);
    if (!spec) return 0;
    hs_window_t *w = hs_window_create(HS_WINDOW_FLOATING, title ? title : spec->title,
                                      -1, -1,
                                      hs_sx(spec->default_w), hs_sy(spec->default_h));
    if (w) hs_window_set_app_layout(w, app_id);
    return w;
}

/* 统一回收窗口槽位: 标记 id=-1 并从 z_order 紧凑移除。
 * visible=0 有两种语义: 真正关闭(走本函数回收) vs 最小化/布局隐藏(保留槽位, 不回收) */
static void hs_window_recycle(int id)
{
    if (id < 0 || id >= HS_MAX_WINDOWS) return;
    hs_window_t *w = &g_wm.windows[id];
    if (w->id < 0) return;   /* 已是空闲槽 */
    w->visible = 0;
    w->id = -1;
    int new_z = 0;
    for (int i = 0; i < g_wm.z_count; i++) {
        if (g_wm.z_order[i] != id) g_wm.z_order[new_z++] = g_wm.z_order[i];
    }
    g_wm.z_count = new_z;
    if (g_wm.focus_window == id) g_wm.focus_window = -1;
}

/* 销毁窗口 */
void hs_window_destroy(hs_window_t *win)
{
    if (!win || win->id < 0) return;
    if (!hpdesk_owner_guard("destroy")) return;
    hs_window_recycle(win->id);
}

/* 聚焦窗口 */
void hs_window_focus(hs_window_t *win)
{
    if (!win) return;
    if (!hpdesk_owner_guard("focus")) return;
    for (int i = 0; i < g_wm.window_count; i++) {
        g_wm.windows[i].focus = 0;
    }
    win->focus = 1;
    g_wm.focus_window = win->id;
    hs_window_raise(win);
    /* 列布局下, 焦点切换要把目标列滚进视口。 */
    hs_columns_ensure_visible(win);
}

/* 显示/隐藏窗口 (重新显示的窗口需置顶并接管键盘焦点, 否则会藏在其它窗口后面) */
void hs_window_show(hs_window_t *win)
{
    if (!win) return;
    if (!hpdesk_owner_guard("show")) return;
    win->visible = 1;
    hs_window_focus(win);
}
void hs_window_hide(hs_window_t *win)
{
    if (!win) return;
    if (!hpdesk_owner_guard("hide")) return;
    win->visible = 0;
}

/* ============================================================================
 * 全屏（L6）：与工作区最大化分离
 *
 * 几何约定：x=0, y=-标题栏高度(26 DIP), w=screen_w, h=screen_h+26。
 * 窗口 surface 的 0..25 行落在屏幕外，应用内容仍按 w->y+26 起算，
 * 因此客户区从屏幕 y=0 开始；标题栏/圆角/阴影在全屏态不绘制。
 * ========================================================================== */
static void hs_close_desktop_overlays(void);

static int hs_fs_mode_bit(hs_fullscreen_mode_t mode)
{
    if (mode == HS_FS_IMMERSIVE) return HS_FS_BIT_IMMERSIVE;
    if (mode == HS_FS_CONTENT) return HS_FS_BIT_CONTENT;
    return 0;
}

int hs_window_set_fullscreen(hs_window_t *win, hs_fullscreen_mode_t mode)
{
    if (!win || win->id < 0 || win->type != HS_WINDOW_FLOATING) return 0;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) return 0;
    int bit = hs_fs_mode_bit(mode);
    if (!bit) return 0;
    if (!win->layout_spec || !(win->layout_spec->fullscreen_modes & (unsigned)bit))
        return -1;

    /* P1 约束：同一时刻只允许一个全屏窗口。切换焦点窗口全屏时先退出旧的。 */
    hs_window_t *prev_fs = hs_window_get_fullscreen();
    if (prev_fs && prev_fs != win) hs_window_exit_fullscreen(prev_fs);
    hs_close_desktop_overlays();

    /* 保存普通矩形；若当前是最大化，退出全屏要回到最大化，而不是普通窗口。 */
    if (win->state == HS_WINDOW_STATE_MAXIMIZED) {
        win->fs_restore_state = HS_WINDOW_STATE_MAXIMIZED;
        win->fs_restore_x = win->prev_x;
        win->fs_restore_y = win->prev_y;
        win->fs_restore_w = win->prev_w;
        win->fs_restore_h = win->prev_h;
    } else {
        win->fs_restore_state = HS_WINDOW_STATE_NORMAL;
        win->fs_restore_x = win->x;
        win->fs_restore_y = win->y;
        win->fs_restore_w = win->width;
        win->fs_restore_h = win->height;
    }

    win->anim_dur = 0;
    win->dragging = 0;
    /* 全屏直接画主缓冲，释放普通窗口的离屏 surface，避免 kheap 同时背两块大图。 */
    if (win->surface) { kfree(win->surface); win->surface = 0; }
    win->surface_w = win->surface_h = 0;
    int fs_top = hs_sy(26);
    win->x = 0;
    win->y = -fs_top;
    win->width = g_shell.screen_width;
    win->height = g_shell.screen_height + fs_top;
    win->state = HS_WINDOW_STATE_FULLSCREEN;
    win->fullscreen_mode = mode;
    win->content_dirty = 1;

    /* 直接接管焦点并置顶；不复用 hs_window_focus()，避免列布局把窗口滚回列位置。 */
    for (int i = 0; i < g_wm.window_count; i++) g_wm.windows[i].focus = 0;
    win->focus = 1;
    g_wm.focus_window = win->id;
    hs_window_raise(win);

    vga_printf("[WM] fullscreen enter id=%d mode=%s rect=%dx%d restore=%s\n",
               win->id, mode == HS_FS_CONTENT ? "content" : "immersive",
               win->width, win->height,
               win->fs_restore_state == HS_WINDOW_STATE_MAXIMIZED ? "maximized" : "normal");
    return 1;
}

void hs_window_exit_fullscreen(hs_window_t *win)
{
    if (!win || win->id < 0 || win->state != HS_WINDOW_STATE_FULLSCREEN) return;
    hs_fullscreen_mode_t old = win->fullscreen_mode;

    if (win->fs_restore_state == HS_WINDOW_STATE_MAXIMIZED) {
        win->state = HS_WINDOW_STATE_MAXIMIZED;
        win->x = 0;
        win->y = HS_PANEL_HEIGHT;
        win->width = g_shell.screen_width;
        win->height = g_shell.screen_height - HS_PANEL_HEIGHT * 2;
    } else {
        win->state = HS_WINDOW_STATE_NORMAL;
        win->x = win->fs_restore_x;
        win->y = win->fs_restore_y;
        win->width = win->fs_restore_w;
        win->height = win->fs_restore_h;
    }
    win->fullscreen_mode = HS_FS_NONE;
    win->content_dirty = 1;
    vga_printf("[WM] fullscreen exit id=%d mode=%s rect=%dx%d state=%s\n",
               win->id, old == HS_FS_CONTENT ? "content" : "immersive",
               win->width, win->height,
               win->state == HS_WINDOW_STATE_MAXIMIZED ? "maximized" : "normal");
}

int hs_window_toggle_fullscreen(hs_window_t *win)
{
    if (!win) return 0;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) {
        hs_window_exit_fullscreen(win);
        return 1;
    }
    if (!win->layout_spec || win->layout_spec->fullscreen_modes == 0) return -1;
    /* 内容型优先：Image 这类纯画布窗口默认进内容全屏；
     * 其余有沉浸资格的应用进沉浸全屏。 */
    hs_fullscreen_mode_t mode =
        (win->layout_spec->fullscreen_modes & HS_FS_BIT_CONTENT)
            ? HS_FS_CONTENT : HS_FS_IMMERSIVE;
    return hs_window_set_fullscreen(win, mode);
}

hs_window_t *hs_window_get_fullscreen(void)
{
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (w->visible && w->state == HS_WINDOW_STATE_FULLSCREEN)
            return w;
    }
    return 0;
}

int hs_window_fullscreen_active(void)
{
    return hs_window_get_fullscreen() != 0;
}

/* 供 hsinput 的 ESC→shell 快捷入口判断：全屏时 ESC 必须留给桌面退出全屏。 */
int hpdesk_fullscreen_active(void)
{
    return hs_window_fullscreen_active();
}

/* 最大化/还原 */
void hs_window_maximize(hs_window_t *win)
{
    if (!win || win->type != HS_WINDOW_FLOATING) return;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) hs_window_exit_fullscreen(win);
    win->prev_x = win->x;
    win->prev_y = win->y;
    win->prev_w = win->width;
    win->prev_h = win->height;
    win->x = 0;
    win->y = HS_PANEL_HEIGHT;
    win->width = g_shell.screen_width;
    win->height = g_shell.screen_height - HS_PANEL_HEIGHT * 2;
    win->state = HS_WINDOW_STATE_MAXIMIZED;
}

void hs_window_restore(hs_window_t *win)
{
    if (!win) return;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) {
        hs_window_exit_fullscreen(win);
        return;
    }
    if (win->state != HS_WINDOW_STATE_MAXIMIZED) return;
    win->x = win->prev_x;
    win->y = win->prev_y;
    win->width = win->prev_w;
    win->height = win->prev_h;
    win->state = HS_WINDOW_STATE_NORMAL;
}

/* V0.13.16: 最小化窗口(保留在窗口管理器, 可由Dock/切换器恢复) */
void hs_window_minimize(hs_window_t *win)
{
    if (!win || win->type != HS_WINDOW_FLOATING) return;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) hs_window_exit_fullscreen(win);
    win->state = HS_WINDOW_STATE_MINIMIZED;
    win->visible = 0;
    win->focus = 0;
    if (g_wm.focus_window == win->id) g_wm.focus_window = -1;
}

/* V0.13.16: 最大化/还原切换(标题栏按钮/双击标题栏) */
void hs_window_toggle_maximize(hs_window_t *win)
{
    if (!win || win->type != HS_WINDOW_FLOATING) return;
    if (win->state == HS_WINDOW_STATE_FULLSCREEN) {
        hs_window_exit_fullscreen(win);
        return;
    }
    if (win->state == HS_WINDOW_STATE_MAXIMIZED)
        hs_window_restore(win);
    else
        hs_window_maximize(win);
}

/* 窗口层级 */
void hs_window_raise_inner(hs_window_t *win)
{
    if (!win) return;
    if (!hpdesk_owner_guard("raise_inner")) return;
    /* 从z_order移除并添加到顶部 */
    int new_z = 0;
    for (int i = 0; i < g_wm.z_count; i++) {
        if (g_wm.z_order[i] != win->id) {
            g_wm.z_order[new_z++] = g_wm.z_order[i];
        }
    }
    g_wm.z_order[new_z++] = win->id;
    g_wm.z_count = new_z;
}

/* SB-16 wrapper：z_order 重排整段持锁（两核同时置顶会产生重复 id） */
void hs_window_raise(hs_window_t *win)
{
    uint64_t wf = wm_lock();
    hs_window_raise_inner(win);
    wm_unlock(wf);
}

void hs_window_lower_inner(hs_window_t *win)
{
    if (!win) return;
    if (!hpdesk_owner_guard("lower_inner")) return;
    int new_z = 1;
    int saved = win->id;
    for (int i = 0; i < g_wm.z_count; i++) {
        if (g_wm.z_order[i] != win->id) {
            g_wm.z_order[new_z++] = g_wm.z_order[i];
        }
    }
    g_wm.z_order[0] = saved;
    g_wm.z_count = new_z;
}

/* SB-16 wrapper：z_order 重排整段持锁（两核同时置顶会产生重复 id） */
void hs_window_lower(hs_window_t *win)
{
    uint64_t wf = wm_lock();
    hs_window_lower_inner(win);
    wm_unlock(wf);
}

/* 移动/调整大小 */
void hs_window_move(hs_window_t *win, int x, int y)
{
    if (!win) return;
    win->x = x;
    win->y = y;
}

void hs_window_resize(hs_window_t *win, int w, int h)
{
    if (!win) return;
    if (win->min_width > 0 && w < win->min_width) w = win->min_width;
    if (win->min_height > 0 && h < win->min_height) h = win->min_height;
    if (w > 50) win->width = w;
    if (h > 50) win->height = h;
    win->content_dirty = 1;   /* 尺寸变了 surface 要重建 */
}

/* 获取指定位置的窗口 */
hs_window_t *hs_window_at(int x, int y)
{
    /* 从顶层到底层查找 */
    for (int i = g_wm.z_count - 1; i >= 0; i--) {
        int id = g_wm.z_order[i];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible) continue;
        if (x >= w->x && x < w->x + w->width &&
            y >= w->y && y < w->y + w->height) {
            return w;
        }
    }
    return NULL;
}

/* 获取聚焦窗口 */
hs_window_t *hs_window_get_focused(void)
{
    if (g_wm.focus_window < 0) return NULL;
    return &g_wm.windows[g_wm.focus_window];
}

void hs_window_tile(void)
{
    /* 列布局必须走自己的横向排列, 否则工作区切换会把列压回左右分屏。 */
    if (g_shell.workspaces[g_shell.current_workspace].layout == HS_LAYOUT_COLUMNS) {
        hs_layout_columns();
        hs_columns_ensure_visible(hs_window_get_focused());
        return;
    }
    /* 简单平铺：当前工作区的浮动窗口左右分屏 */
    int visible = 0;
    int indices[HS_MAX_WINDOWS];

    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type == HS_WINDOW_FLOATING &&
            w->workspace == g_shell.current_workspace &&
            w->visible && w->state != HS_WINDOW_STATE_MAXIMIZED) {
            indices[visible++] = i;
        }
    }

    int top = hs_work_top();
    int bottom = hs_work_bottom();
    int avail_h = g_shell.screen_height - top - bottom;
    int avail_y = top;

    if (visible == 1) {
        hs_window_t *w = &g_wm.windows[indices[0]];
        w->x = 0;
        w->y = avail_y;
        w->width = g_shell.screen_width;
        w->height = avail_h;
    } else if (visible >= 2) {
        int half = g_shell.screen_width / 2;
        for (int i = 0; i < visible; i++) {
            hs_window_t *w = &g_wm.windows[indices[i]];
            w->x = (i % 2) * half;
            w->y = avail_y;
            w->width = half;
            w->height = avail_h / ((visible + 1) / 2);
        }
    }
}

/* V0.13.16: 单窗口平铺 (Win+←/→, 参考Windows Snap) */
void hpdesk_tile_focused(int dir)
{
    hs_window_t *w = hs_window_get_focused();
    if (!w || w->type != HS_WINDOW_FLOATING) return;
    int panel_h = HS_PANEL_HEIGHT;
    int avail_h = g_shell.screen_height - panel_h * 2;
    int half = g_shell.screen_width / 2;

    /* 已在对应半边 → 还原 */
    int is_left = (w->x == 0 && w->width == half && w->y == panel_h && w->height == avail_h);
    int is_right = (w->x == half && w->width == half && w->y == panel_h && w->height == avail_h);
    if ((dir < 0 && is_left) || (dir > 0 && is_right)) {
        w->x = w->prev_x;
        w->y = w->prev_y;
        w->width = w->prev_w;
        w->height = w->prev_h;
        return;
    }
    /* 记录原位置并平铺 */
    if (w->state != HS_WINDOW_STATE_MAXIMIZED) {
        w->prev_x = w->x;
        w->prev_y = w->y;
        w->prev_w = w->width;
        w->prev_h = w->height;
    }
    if (dir < 0) { w->x = 0; } else { w->x = half; }
    w->y = panel_h;
    w->width = half;
    w->height = avail_h;
    w->state = HS_WINDOW_STATE_NORMAL;
}

/* V0.57.0: 颜色混合(按百分比向 b 靠拢), 用于悬停底色与投影渐变 */
/* V0.57.0: 百分比文本 —— 旧的固定三位写法("000"/"003"/"009")在侧栏 Info 页上
 * 看着像码表而不是百分比, 改成 "0%"/"3%"/"100%"。 */
static __attribute__((unused)) void hs_pct_str(int v, char *out)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    if (v >= 100) { out[0] = '1'; out[1] = '0'; out[2] = '0'; out[3] = '%'; out[4] = 0; return; }
    if (v >= 10)  { out[0] = (char)('0' + v / 10); out[1] = (char)('0' + v % 10); out[2] = '%'; out[3] = 0; return; }
    out[0] = (char)('0' + v); out[1] = '%'; out[2] = 0;
}

static uint32_t hs_mix_color(uint32_t a, uint32_t b, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg2 = (b >> 8) & 0xFF, bb = b & 0xFF;
    int r = (ar * (100 - pct) + br * pct) / 100;
    int g = (ag * (100 - pct) + bg2 * pct) / 100;
    int bl = (ab * (100 - pct) + bb * pct) / 100;
    return (uint32_t)((r << 16) | (g << 8) | bl);
}

/* V0.59.8: 窗口投影改成真正的 alpha 混合。
 *
 * 之前的路子是"多层不透明色块叠出渐变"：越靠近窗口的色块越深。层数再多也只是骗
 * 眼睛, 层间一定有台阶; 而且基色必须猜(取窗口下方像素), 一旦那点落在别的窗口上
 * 阴影就偏色。0.59.7 把 3 层做到 9 层只是把台阶变细, 问题本身没解决。
 *
 * 现在直接逐像素混黑:
 *   - 只遍历窗口外侧的那一圈(内部跳过, 窗口自己会盖住), 800x640 的窗口约 90k 像素,
 *     和原来 9 次整块圆角填充(每次 50 万像素写)是同一个量级, 甚至更省;
 *   - 每个像素按它到窗口边界的距离算 alpha, 平方衰减 —— 连续, 没有台阶;
 *   - 因为是真的混合, 底下是什么颜色都自然变暗, 不再需要采样基色, 也就不存在偏色;
 *   - 四角用 math64_isqrt 取欧氏距离, 阴影跟着圆角走。
 * 光源假定在上方: 阴影矩形整体下移 6px, 所以上边只露 10px、下边 22px。 */
/* ---------- 阴影贴图 (V0.60.1) ----------
 * 解析距离场只能生成"等距同心环": 角部和边上按同一个速率衰减, 而真阴影的形状是
 * **遮挡体的卷积** —— 窗口的凸角漏光更多, 影子在角上拖得更长。这就是无论怎么调
 * 半径/系数都觉得"假"的数学原因。
 *
 * 所以改成真的做卷积: 把窗口的实心圆角矩形当 mask, 做盒式模糊(中心极限定理: N 遍
 * 盒式模糊逼近高斯), 得到 alpha 图, 再逐像素 blend。
 *
 * 而且按窗口**尺寸**缓存: mask 内容只依赖尺寸, 窗口移动不用重算, 只有改尺寸才重算。
 * 模糊走分离式(水平一趟 + 垂直一趟), 复杂度 O(像素), 不是 gfx64_blur_region 的
 * O(像素 × r²) —— 后者 800x640 + blur10 要 2 亿次像素读, 一次重绘就卡死桌面。
 *
 * 内存: (w+2pad) x (h+2pad) 字节 × 2(工作 + 临时), 900x700 的窗口约 1.6MB, 复用不释放。
 */
#define SH_BLUR_R     24    /* 单遍盒式模糊半径(缩放前); 3 遍 -> std ≈ r*sqrt(3) */
#define SH_PASSES     3
/* V0.59.24 拖动位移拷贝: 记录上一次真正画到屏幕的窗口/阴影位置。
 * 与当前帧同一窗口、同尺寸、同 y、x 只差 dx(<=64) 时, 与上一帧重叠的那一大块
 * 在后台缓冲里已经是对的, 只需刷移动前沿那条 dx 宽窄带。 */
static int g_shd_ok, g_shd_id, g_shd_x, g_shd_y, g_shd_w, g_shd_h;
static int g_wn_ok, g_wn_id, g_wn_x, g_wn_y, g_wn_w, g_wn_h;
static int g_band_blits, g_band_reason;
#define SH_STRENGTH   255   /* 3 遍盒式模糊把边缘削到约 1/4, 这里补回来 */

/* V0.59.24 位移拷贝的安全前提: 拖动窗口不能被别的窗口压住/压到别人。
 * 因为"与上一帧重叠的那一大块已经是对的"这条假设, 只在没有任何其他窗口会在这
 * 块上重画时才成立 —— hs_window_render_all 每帧会把别的窗口也 blend 一遍,
 * 下层窗口的像素会覆盖掉拖动窗口在重叠区的内容, 产生穿透。
 * 这里用最简单的保守判据: 只要有一个可见窗口与拖动窗口(含阴影 pad)相交, 就不走
 * 带路径。窗口数很少, 每帧几次矩形相交判断, 成本可忽略。 */
static void cc_geometry(int *cx, int *cy, int *cw, int *ch);

/* 位移拷贝的安全前提还有一条: 重叠区里"压在拖动窗口之上"的图元必须没变。
 * 面板(顶栏/侧栏/Dock/时钟/岛/天气)是在窗口**之前**绘制的(见 prof5 的 ts3 段
 * 早于 ts4), 所以它们在窗口之下, 不影响重叠区 —— 不必排除。
 * 真正压在窗口之上、且每帧重新 blend 的只有控制中心和通知(都在 ts4 之后画),
 * 它们若与拖动窗口相交, 重叠区就是它们的像素, 窗口移走后本该露出窗口内容却没露。
 * 所以只排除这两块。 */
/* 窗口本体与控制中心/通知卡的相交矩形(并集)。这两块是在窗口**之后**绘制的上层图元,
 * 每帧都会把重叠区盖成它们的样子; 拖动窗口移走后, 那块本该露出窗口内容, 却因为
 * 位移拷贝只刷前沿窄带而没有被重画 —— 所以要单独把这小块补画一次。 */
static int hs_upper_overlap_rect(const hs_window_t *w, int *x0, int *y0, int *x1, int *y1)
{
    int has = 0, ux0 = 0, uy0 = 0, ux1 = 0, uy1 = 0;
    int wx0 = w->x, wy0 = w->y, wx1 = w->x + w->width, wy1 = w->y + w->height;
    if (g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].enabled) {
        int cx = 0, cy = 0, cw = 0, ch = 0;
        cc_geometry(&cx, &cy, &cw, &ch);
        int ix0 = wx0 > cx ? wx0 : cx, iy0 = wy0 > cy ? wy0 : cy;
        int ix1 = wx1 < cx + cw ? wx1 : cx + cw;
        int iy1 = wy1 < cy + ch ? wy1 : cy + ch;
        if (ix1 > ix0 && iy1 > iy0) {
            ux0 = ix0; uy0 = iy0; ux1 = ix1; uy1 = iy1; has = 1;
        }
    }
    {
        int nwd = hs_sx(460), nhd = hs_sy(300);
        int nx = g_shell.screen_width - nwd;
        int ix0 = wx0 > nx ? wx0 : nx, iy0 = wy0 > 0 ? wy0 : 0;
        int ix1 = wx1 < nx + nwd ? wx1 : nx + nwd;
        int iy1 = wy1 < nhd ? wy1 : nhd;
        if (ix1 > ix0 && iy1 > iy0) {
            if (has) {
                if (ix0 < ux0) { ux0 = ix0; } if (iy0 < uy0) { uy0 = iy0; }
                if (ix1 > ux1) { ux1 = ix1; } if (iy1 > uy1) { uy1 = iy1; }
            } else { ux0 = ix0; uy0 = iy0; ux1 = ix1; uy1 = iy1; }
            has = 1;
        }
    }
    if (!has) return 0;
    *x0 = ux0; *y0 = uy0; *x1 = ux1; *y1 = uy1;
    return 1;
}

static int hs_no_other_window_overlap(const hs_window_t *w, int pad)
{
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *o = &g_wm.windows[i];
        if (o == w || !o->visible) continue;
        int ax0 = w->x - pad, ay0 = w->y - pad;
        int ax1 = w->x + w->width + pad, ay1 = w->y + w->height + pad;
        int bx0 = o->x, by0 = o->y;
        int bx1 = o->x + o->width, by1 = o->y + o->height;
        if (ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1) return 0;
    }
    return 1;
}

static uint8_t *sh_mask = 0;
static uint8_t *sh_tmp = 0;
static uint32_t *sh_argb = 0;      /* 预渲染的投影 ARGB(黑底+掩膜 alpha), 供批量合成 */
static uint32_t sh_argb_cap = 0;
static uint32_t sh_cap = 0;
static int sh_mw = 0, sh_mh = 0;
static int sh_kw = -1, sh_kh = -1;      /* 缓存 key: 窗口宽高 */
static int sh_kpk = -1;                  /* 缓存 key: 半径/圆角/pad 指纹 */

/* 圆角矩形内点判定(矩形外一律 0) */
static int sh_in_rounded(long px, long py, long r_x0, long r_y0, long r_x1, long r_y1, long rc)
{
    if (px < r_x0 || px > r_x1 || py < r_y0 || py > r_y1) return 0;
    long cx = px, cy = py;
    if (px < r_x0 + rc) cx = r_x0 + rc; else if (px > r_x1 - rc) cx = r_x1 - rc;
    if (py < r_y0 + rc) cy = r_y0 + rc; else if (py > r_y1 - rc) cy = r_y1 - rc;
    long dx = px - cx, dy = py - cy;
    return (dx * dx + dy * dy) <= rc * rc;
}

/* 水平/垂直盒式模糊(分离式, 滑动窗口 O(像素)) */
static void sh_box_h(const uint8_t *src, uint8_t *dst, int w, int h, int r)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *sr = src + (long)y * w;
        uint8_t *dr = dst + (long)y * w;
        long sum = 0, n = 0;
        for (int i = 0; i <= r && i < w; i++) { sum += sr[i]; n++; }
        for (int x = 0; x < w; x++) {
            dr[x] = (uint8_t)(sum / n);
            int add = x + r + 1, sub = x - r;
            if (add < w) { sum += sr[add]; n++; }
            if (sub >= 0) { sum -= sr[sub]; n--; }
        }
    }
}

static void sh_box_v(const uint8_t *src, uint8_t *dst, int w, int h, int r)
{
    for (int x = 0; x < w; x++) {
        long sum = 0, n = 0;
        for (int i = 0; i <= r && i < h; i++) { sum += src[(long)i * w + x]; n++; }
        for (int y = 0; y < h; y++) {
            dst[(long)y * w + x] = (uint8_t)(sum / n);
            int add = y + r + 1, sub = y - r;
            if (add < h) { sum += src[(long)add * w + x]; n++; }
            if (sub >= 0) { sum -= src[(long)sub * w + x]; n--; }
        }
    }
}

/* 生成 mask: 返回 1 成功, 0 表示内存不够(调用方回退到解析式) */
static int sh_build(int ww, int hh, int pad, int rc, int r, int off)
{
    extern void *kmalloc(uint64_t size);
    extern void kfree(void *ptr);

    int mw = ww + 2 * pad, mh = hh + 2 * pad + off;
    if (mw <= 0 || mh <= 0 || mw > 2048 || mh > 1400) return 0;
    uint32_t need = (uint32_t)mw * (uint32_t)mh;
    uint32_t need4 = need * 4;
    if (need > sh_cap) {
        if (sh_mask) kfree(sh_mask);
        if (sh_tmp) kfree(sh_tmp);
        sh_mask = (uint8_t *)kmalloc((uint64_t)need);
        sh_tmp = (uint8_t *)kmalloc((uint64_t)need);
        sh_cap = (sh_mask && sh_tmp) ? need : 0;
        if (!sh_cap) return 0;
    }
    if (need4 > sh_argb_cap) {
        if (sh_argb) kfree(sh_argb);
        sh_argb = (uint32_t *)kmalloc((uint64_t)need4);
        sh_argb_cap = sh_argb ? need4 : 0;
        if (!sh_argb) return 0;
    }
    /* 实心圆角矩形当遮挡体 */
    for (long y = 0; y < mh; y++) {
        uint8_t *row = sh_mask + y * mw;
        for (long x = 0; x < mw; x++) {
            row[x] = sh_in_rounded(x, y, pad, pad + off, pad + ww - 1, pad + off + hh - 1, rc) ? 255 : 0;
        }
    }
    if (r < 1) r = 1;
    for (int pass = 0; pass < SH_PASSES; pass++) {
        sh_box_h(sh_mask, sh_tmp, mw, mh, r);
        sh_box_v(sh_tmp, sh_mask, mw, mh, r);
    }
    /* 预渲染 ARGB: 窗口内部透明(窗口自己会盖住), 环带写黑底 + 掩膜 alpha,
     * 每帧直接走批量 gfx64_blend_image, 不再逐像素 blend_pixel。 */
    for (long y = 0; y < mh; y++) {
        const uint8_t *row = sh_mask + y * mw;
        uint32_t *arow = sh_argb + y * mw;
        for (long x = 0; x < mw; x++) {
            if (sh_in_rounded(x, y, pad, pad + off, pad + ww - 1, pad + off + hh - 1, rc)) {
                arow[x] = 0;
            } else {
                arow[x] = (uint32_t)row[x] << 24;   /* RGB=0 黑, alpha=掩膜 */
            }
        }
    }
    sh_mw = mw; sh_mh = mh; sh_kw = ww; sh_kh = hh;
    return 1;
}

/* 回退: 解析距离场(内存不够时用, 或者 mask 尺寸超限) */
static void hs_window_shadow_analytic(const hs_window_t *w)
{
    extern void gfx64_blend_pixel(int x, int y, uint32_t fg, int alpha);
    extern uint32_t math64_isqrt(uint32_t v);
    extern int gfx64_get_width(void);
    extern int gfx64_get_height(void);
    int d1 = hs_s(16), a1 = 26;
    int d2 = hs_s(44), a2 = 16;
    int dmax = d2;
    int off = hs_sy(14);
    int x0 = w->x, x1 = w->x + w->width - 1;
    int y0 = w->y + off, y1 = w->y + w->height - 1 + off;
    int ybeg = y0 - dmax, xbeg = x0 - dmax;
    if (ybeg < 0) ybeg = 0;
    if (xbeg < 0) xbeg = 0;
    int ylim = (y1 + dmax < hs_get_height()) ? y1 + dmax : hs_get_height() - 1;
    int xlim = (x1 + dmax < hs_get_width()) ? x1 + dmax : hs_get_width() - 1;
    for (int y = ybeg; y <= ylim; y++) {
        for (int x = xbeg; x <= xlim; x++) {
            if (x >= x0 && x <= x1 && y >= y0 && y <= y1) continue;
            int dx = 0, dy = 0;
            if (x < x0) dx = x0 - x; else if (x > x1) dx = x - x1;
            if (y < y0) dy = y0 - y; else if (y > y1) dy = y - y1;
            int dist;
            if (dx > 0 && dy > 0) dist = (int)math64_isqrt((uint32_t)(dx * dx + dy * dy));
            else dist = dx ? dx : dy;
            int a = 0;
            if (dist < d1) { long u = d1 - dist; a += (int)(u * u * a1 / ((long)d1 * d1)); }
            if (dist < d2) { long u = d2 - dist; a += (int)(u * u * a2 / ((long)d2 * d2)); }
            if (a > 90) a = 90;
            if (a > 0) hs_blend_pixel(x, y, 0x000000, a);
        }
    }
}

/* OBS-03: 窗口本体与投影掩膜必须用同一个圆角半径，否则四个角会错位 1-2px
 * （窗口是尖角、阴影已经削圆，底角看起来"压"在阴影上）。
 * 圆角随窗口短边自适应，公式与投影保持一致。 */
static int hs_window_corner_radius(const hs_window_t *w)
{
    int mn = w->width < w->height ? w->width : w->height;
    int rc = hs_s(g_shell.ui.corner_radius);
    if (rc < 4) rc = 16;
    if (rc > mn / 8) rc = mn / 8;
    if (rc < 5) rc = 5;
    return rc;
}

/* OBS-03: 窗口圆角的统一几何 —— 圆心在 (x+r, y+r)，判定 d2 <= r^2，
 * 与投影掩膜 sh_in_rounded() 完全同一套。逐行/逐列算"圆内最外侧像素"的
 * 水平内缩量，填充与描边共用这张表，所以：
 *   · 窗口背景与边框是同一条曲线（不会露壁纸缝）
 *   · 边框 1px 线逐行连续（不会像 SDF 环带那样在 45 度处断成缺口，
 *     也不会与直边重叠出 2px 粗块）
 *   · 与阴影掩膜的曲线也一致（内缩量逐像素相同）
 * isqrt 只在半径变化时算一遍，建成查表。 */
static int g_inset_r = -1;
static int g_inset_tbl[260];

static int hs_round_inset(int dy, int r)
{
    extern uint32_t math64_isqrt(uint32_t v);
    if (r > 255) r = 255;
    if (dy < 0) dy = -dy;
    if (dy >= r) return 0;
    if (g_inset_r != r) {
        for (int i = 0; i <= r; i++) {
            int v = r * r - i * i;
            if (v < 0) v = 0;
            g_inset_tbl[i] = r - (int)math64_isqrt((uint32_t)v);
        }
        g_inset_r = r;
    }
    return g_inset_tbl[dy];
}

/* 圆角矩形 1px 描边 —— 画"圆内最外侧"那一圈像素 */
static void hs_stroke_round(int x, int y, int w, int h, int r, uint32_t color)
{
    extern void gfx64_put_pixel(int x, int y, uint32_t color);
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r <= 0) {
        extern void gfx64_draw_rect(int x, int y, int w, int h, uint32_t color);
        hs_draw_rect(x, y, w, h, color);
        return;
    }
    for (int yy = 0; yy < h; yy++) {
        int dy = 0;
        if (yy < r)              dy = r - yy;
        else if (yy > h - 1 - r) dy = yy - (h - 1 - r);
        int inset = dy ? hs_round_inset(dy, r) : 0;
        if (w - 2 * inset <= 0) continue;
        hs_put_pixel(x + inset, y + yy, color);
        hs_put_pixel(x + w - 1 - inset, y + yy, color);
    }
    /* 上下两条直边只画中段：圆角区（x < r 或 x > w-1-r）若也按 inset 画，
     * 得到的是从角点出发的 45 度斜线（因为那里边界是圆弧，不是水平线），
     * 会在角外拖出一条斜痕。圆角区的像素已经由上面的逐行左右边界覆盖完了。 */
    for (int xx = r; xx <= w - 1 - r; xx++) {
        hs_put_pixel(x + xx, y, color);
        hs_put_pixel(x + xx, y + h - 1, color);
    }
}

/* OBS-04: 与 hs_stroke_round 同路径的半透明描边，用于窗口外高光。
 * 窗口边界只比壁纸亮 7% 左右，深色壁纸下足以把窗口和背景分开，浅色壁纸下也不刺眼。 */
static void hs_stroke_round_blend(int x, int y, int w, int h, int r,
                                  uint32_t color, int alpha)
{
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int yy = 0; yy < h; yy++) {
        int dy = 0;
        if (yy < r)              dy = r - yy;
        else if (yy > h - 1 - r) dy = yy - (h - 1 - r);
        int inset = dy ? hs_round_inset(dy, r) : 0;
        if (w - 2 * inset <= 0) continue;
        hs_blend_pixel(x + inset, y + yy, color, alpha);
        hs_blend_pixel(x + w - 1 - inset, y + yy, color, alpha);
    }
    for (int xx = r; xx <= w - 1 - r; xx++) {
        hs_blend_pixel(x + xx, y, color, alpha);
        hs_blend_pixel(x + xx, y + h - 1, color, alpha);
    }
}

static inline uint64_t hs_rdtsc(void);
static uint64_t g_cyc_shadow, g_cyc_shadow_build, g_cyc_shadow_blit, g_cyc_title, g_cyc_border;

static int hs_drag_band_enabled(void);
int hs_window_is_dragging(void);

static void hs_window_shadow(const hs_window_t *w)
{
    if (w->width <= 0 || w->height <= 0) return;
    if (!g_shell.ui.window_shadow) return;   /* Display 页可关闭 */

    /* 注意: hs_s() 依赖 g_ui_scale_pct, 而 Settings/任务管理器窗口在 hpdesk_init
     * 里就建好了, 那时缩放还没从配置读出来 —— 早先版本因此把半径算成 1px, mask 糊
     * 成一团废图, 又按尺寸命中了缓存, 于是一直是废的。这里做保底, 并把半径/圆角/
     * pad 一起纳入缓存指纹, 缩放变化后会重建。 */
    /* 随窗口尺寸自适应: 圆角/模糊半径/光源偏移都按短边比例取, 再夹到区间内。
     * 小窗口用 24px 半径会糊成一团, 大窗口用 12px 又干瘪 —— 定值都不合适。 */
    int mn = w->width < w->height ? w->width : w->height;
    int rc = hs_window_corner_radius(w);
    int r = mn / 18;                 /* 短边 1/18 左右的模糊 */
    if (r < 10) r = 10;
    if (r > 40) r = 40;
    if (r > mn / 4) r = mn / 4;      /* 极小窗口别让阴影比窗口还大 */
    int pad = 3 * r + 6;             /* 模糊支撑 3r, 必须 >= 它, 否则边带会切出硬边 */
    /* 光源偏移只做"轻微下移"：off 是遮挡体在 mask 里的下移量，而"窗口内部"一律按
     * 遮挡体判定，所以 off 越大、上/左/右三边被吃掉的就越多 —— 取 rc/2+4(最大 12)
     * 会让三边阴影整圈消失，只剩下方远处一圈，看起来就是"阴影没补上"。
     * 保持 3px 的量，四边都有近场暗部，下方再多一点点即可。 */
    int off = 3;
    int pk = ((rc * 4096 + pad) * 4096 + r) * 512 + off;

    uint64_t sb0 = hs_rdtsc();
    if (sh_kw != w->width || sh_kh != w->height || sh_kpk != pk) {
        if (!sh_build(w->width, w->height, pad, rc, r, off)) {
            hs_window_shadow_analytic(w);   /* 内存不够, 退回解析式 */
            return;
        }
    }
    uint64_t sb1 = hs_rdtsc();
    g_cyc_shadow_build += sb1 - sb0;
    g_cyc_shadow += sb1 - sb0;
    int mx0 = w->x - pad;
    /* 阴影源在 mask 里下移了 off, 但 blit 原点必须对齐真实窗口, 否则窗口正下方
     * 那 off 一段既没阴影、又被当成"窗口内部"跳过, 会出现一条空缝。 */
    int my0 = w->y - pad;

    sh_kpk = pk;
    uint64_t sb2 = hs_rdtsc();
    /* V0.59.24 位移拷贝: 拖动中同一窗口只横向移动且位移 <=64 时, 只刷移动前沿
     * 那一条新出现的窄带 —— 阴影整体平移 dx, 与上一帧重叠的部分已经是对的。
     * 阴影缓冲面积是 (w+2pad)*(h+2pad)(Settings 约 836x811), 而窄带只有
     * dx*(h+2pad)(dx=10 时约 8K), 差两个数量级。 */
    int s_band = 0, s_dx = 0;
    /* 诊断: 哪个条件把位移拷贝挡掉了(1=没在拖 2=无基线 3=换窗口 4=尺寸变
     * 5=y 变了 6=与其它窗口/上层图元相交 7=没有位移 8=位移过大 9=通过) */
    int s_reason = 9;
    if (!g_dragging) s_reason = 1;
    else if (!g_shd_ok) s_reason = 2;
    else if (g_shd_id != w->id) s_reason = 3;
    else if (g_shd_w != w->width || g_shd_h != w->height) s_reason = 4;
    else if (g_shd_y != w->y) s_reason = 5;
    else if (!hs_no_other_window_overlap(w, pad)) s_reason = 6;
    else {
        int d = w->x - g_shd_x;
        int ad = d < 0 ? -d : d;
        if (ad == 0) s_reason = 7;
        else if (!(ad <= 64 && ad <= sh_mw)) s_reason = 8;
        else { s_band = 1; s_dx = d; }
    }
    g_band_reason = s_reason;
    if (s_band && hs_drag_band_enabled()) {
        if (s_dx > 0)
            hs_blend_image_sub(sh_argb, sh_mw, sh_mh, sh_mw - s_dx, 0,
                                  s_dx, sh_mh, mx0 + sh_mw - s_dx, my0, 255);
        else
            hs_blend_image_sub(sh_argb, sh_mw, sh_mh, 0, 0,
                                  -s_dx, sh_mh, mx0, my0, 255);
        g_band_blits++;
    } else {
        hs_blend_image(sh_argb, sh_mw, sh_mh, mx0, my0, 255);
    }
    g_shd_ok = 1; g_shd_id = w->id; g_shd_x = w->x; g_shd_y = w->y;
    g_shd_w = w->width; g_shd_h = w->height;
    uint64_t sb3 = hs_rdtsc();
    g_cyc_shadow_blit += sb3 - sb2;
    g_cyc_shadow += sb3 - sb2;
}

/* OBS-04: 深色壁纸上纯黑投影只剩 2-7% 色阶，窗口边界容易和背景糊在一起。
 * 在窗口外侧 1px 加一道低透明度高光；不改窗口本体/边框，也不依赖壁纸取色。
 * 只在投影开启时画，Display 页关阴影时保持原样。 */
static void hs_window_outer_highlight(const hs_window_t *w)
{
    if (!g_shell.ui.window_shadow) return;
    if (w->width <= 4 || w->height <= 4) return;
    int rc = hs_window_corner_radius(w) + 1;
    hs_stroke_round_blend(w->x - 1, w->y - 1, w->width + 2, w->height + 2,
                          rc, 0xFFFFFF, 20);
}

/* ===== P0 脏区框架 (V0.59.5) =====
 * 拖动这类局部变化不该重铺整屏壁纸(每帧 8MB 拷贝)也不该整帧提交。
 * 这里累积一个脏矩形(并集), 局部路径只重铺这块壁纸、重画可能压在上面的面板与窗口,
 * present 也只提交这块。单矩形并集对"拖一个窗口"足够(两块本来就相邻)。 */
static int g_dirty_x0 = 0, g_dirty_y0 = 0, g_dirty_x1 = -1, g_dirty_y1 = -1;
static uint32_t g_dirty_frames = 0;

static void hs_dirty_add(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    if (g_dirty_x1 < 0) { g_dirty_x0 = x; g_dirty_y0 = y; g_dirty_x1 = x + w; g_dirty_y1 = y + h; return; }
    if (x < g_dirty_x0) g_dirty_x0 = x;
    if (y < g_dirty_y0) g_dirty_y0 = y;
    if (x + w > g_dirty_x1) g_dirty_x1 = x + w;
    if (y + h > g_dirty_y1) g_dirty_y1 = y + h;
}

static int hs_dirty_rect(int *x, int *y, int *w, int *h)
{
    if (g_dirty_x1 < 0) return 0;
    int x0 = g_dirty_x0 < 0 ? 0 : g_dirty_x0;
    int y0 = g_dirty_y0 < 0 ? 0 : g_dirty_y0;
    int x1 = g_dirty_x1 > g_shell.screen_width ? g_shell.screen_width : g_dirty_x1;
    int y1 = g_dirty_y1 > g_shell.screen_height ? g_shell.screen_height : g_dirty_y1;
    if (x1 <= x0 || y1 <= y0) return 0;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
    return 1;
}

static void hs_dirty_reset(void) { g_dirty_x1 = -1; }

/* 该矩形是否与脏区相交; 脏区为空时返回 1(保守: 全画) */
static int hs_dirty_hits(int x, int y, int w, int h)
{
    if (g_dirty_x1 < 0) return 1;
    if (x + w <= g_dirty_x0 || x >= g_dirty_x1) return 0;
    if (y + h <= g_dirty_y0 || y >= g_dirty_y1) return 0;
    return 1;
}

/* 窗口 surface(V0.59.11): 每个窗口一块常驻 ARGB 缓冲(0xAARRGGBB)。
 * 内容先画进这块, 再由合成器 gfx64_blend_image 贴到屏幕。圆角外是"真透明"
 * (alpha=0), 合成时透出壁纸 —— 不再是"贴一块背景补角"。
 * 分配失败返回 0, 调用方退回直接画屏幕的老路径。 */
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);
extern void gfx64_target_begin(void *buf, int w, int h, int ox, int oy);
extern void gfx64_target_end(void);
extern void gfx64_fill_round_rect_argb(void *buf, int bw, int bh, int x, int y, int w, int h,
                                        int r, uint32_t color, int corners);
extern void gfx64_blend_image(void *src, int sw, int sh, int dx, int dy, int opacity);
extern void gfx64_blend_image_sub(void *src, int sw, int sh, int sx, int sy,
                              int w, int h, int dx, int dy, int opacity);
extern void gfx64_clip_set(int x, int y, int w, int h);
extern void gfx64_clip_disable(void);

static int g_surf_reuse, g_surf_repaint;
/* V0.59.17: 当前帧是否走局部脏区路径(面板/控制中心/通知据此决定是否按矩形跳过) */
static int g_in_partial_frame;
/* V0.59.23 诊断: 拖动期间走了多少次局部帧/全量帧, 面板被跳过多少次。
 * 面板段那 21.6% 到底是"每帧全量重画"还是"整块 blend", 由这两个计数决定。 */
static int g_partial_frames, g_full_frames, g_panel_skips __attribute__((unused));
static int g_last_dirty[4];
static uint64_t g_t_drag_start __attribute__((unused));
/* V0.59.13 分段计时: rdtsc 周期数, 定位瓶颈用 */
static inline uint64_t hs_rdtsc(void)
{
    /* 架构移植点：x86 的 rdtsc 收进 arch_ticks()，ARM64 侧换成 CNTVCT_EL0 */
    return arch_ticks();
}

/* P1-4: 32 位跑 hpdesk 时的阶段打点。64 位为空宏, 行为完全不变。 */
#if defined(__i386__)
/* 32 位跑 hpdesk 的阶段打点。这里的诊断价值在"能不能走完一轮渲染",
 * 前两帧就够看出来了; 32 位去掉 hlt 之后帧率很高, 不限次数会把串口刷成
 * 一万多行的洪水, 反过来拖慢桌面 —— 诊断本身变成性能问题就本末倒置了。 */
#define HPD_TRACE(msg) do { \
    static int _hpd_n; \
    if (_hpd_n < 6) { _hpd_n++; \
    extern void serial_puts(uint16_t, const char *); \
    serial_puts(0x3F8, msg); } } while (0)
#else
#define HPD_TRACE(msg) do { } while (0)
#endif
static uint64_t g_cyc_render_all, g_cyc_blend, g_cyc_panel;
/* V0.59.16 二级切分: 把 render_all 与 other 各自再拆一层 */
static uint64_t g_cyc_wall, g_cyc_panels, g_cyc_cc, g_cyc_notify __attribute__((unused)), g_cyc_cursor __attribute__((unused));
static uint64_t g_cyc_memset, g_cyc_content;
static uint64_t g_cyc_bgfill, g_cyc_surfens, g_cyc_cursordraw, g_cyc_ctxmenu, g_cyc_loophdr __attribute__((unused));
static uint64_t g_seg_pre, g_seg_mid, g_seg_post;
static uint64_t g_seg_lp __attribute__((unused)), g_seg_lm __attribute__((unused)), g_seg_lq __attribute__((unused));
/* 拖动帧各阶段时间戳(相对本帧入口) */
static uint64_t g_ts1, g_ts2, g_ts3, g_ts4, g_ts5, g_ts6;
static int g_prof_frames;
extern uint64_t gfx64_prof_present;

static void *hs_window_surface_ensure(hs_window_t *w)
{
#if defined(__i386__)
    /* 32 位 gfx64_target_begin/end 是空实现, 也没有真正的离屏绘制目标:
     * 窗口内容实际落在主 framebuffer, 随后 hs_blend_image 再把全零的
     * surface 贴回去 —— 结果是整窗“透明”, 只剩标题栏和桌面背景。
     * 32 位一律不用窗口 surface, 所有窗口直接画主缓冲, 由桌面帧统一
     * present; Settings、时间胶囊等浮层才不会变成透明。 */
    (void)w;
    return 0;
#endif
    int ww = w->width, hh = w->height;
    if (ww <= 0 || hh <= 0) return 0;
    if (w->surface && w->surface_w == ww && w->surface_h == hh) return w->surface;
    if (w->surface) { kfree(w->surface); w->surface = 0; }
    void *p = kmalloc((uint64_t)ww * hh * 4);
    if (!p) { w->surface_w = w->surface_h = 0; return 0; }
    memset(p, 0, (size_t)ww * hh * 4);
    w->surface = p;
    w->surface_w = ww;
    w->surface_h = hh;
    return p;
}

/* 拖动位移窄带贴图开关。
 *
 * 旧优化假设“窗口新位置背后的后台缓冲里还留着上一帧的窗口内容”，所以横向
 * 拖动时只补窗口前沿 dx 像素宽的窄带，其余部分复用后台缓冲。但现在脏区
 * 刷新路径（hpdesk_repaint_dirty）会先把整块脏区重铺成壁纸，窗口旧位置的
 * 内容已经被壁纸覆盖；只补窄带就会把窗口大部分留成壁纸，表现就是拖动时
 * 窗口内容缺一大块、松手全量重绘才恢复。
 *
 * 在脏区刷新改成“保留背景”之前，窄带路径必须关闭，统一整块贴 surface。 */
static int hs_drag_band_enabled(void) { return 0; }

void hs_window_render_all(void)
{
    uint64_t __ra0 = hs_rdtsc();
    /* 按z_order从底到顶渲染 */
    for (int zi = 0; zi < g_wm.z_count; zi++) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->workspace != g_shell.current_workspace) continue;

        /* 面板窗口不渲染（由面板系统渲染） */
        if (w->type == HS_WINDOW_PANEL) continue;

        /* P0 脏区: 局部刷新时, 与脏区不相交的窗口整窗跳过(含文字栅格, 比绘图更贵)。
         * 外扩 hs_s(96) 覆盖投影(3*R+6, R=24)与圆角外扩, 宁可多画不漏画。 */
        if (g_dirty_x1 >= 0) {
            int pad = hs_s(96);
            if (!hs_dirty_hits(w->x - pad, w->y - pad, w->width + pad * 2, w->height + pad * 2))
                continue;
        }

        /* Clavis 动效: 新窗口 ≈200ms (12帧) cubic-out 滑入 */
        int save_x = w->x, save_y = w->y;
        if (w->anim_dur) {
            uint32_t elapsed = g_frame_no - (uint32_t)w->anim_start;
            if (elapsed >= w->anim_dur) {
                w->anim_dur = 0;
            } else {
                int remain = (int)((w->anim_dur - elapsed) * 100 / w->anim_dur);
                int ease = 100 - remain * remain * remain / 10000;
                w->x -= hs_sx(24) * (100 - ease) / 100;
                w->y += hs_sy(16) * (100 - ease) / 100;
            }
        }

        /* V0.57.0: 投影(仅普通浮动窗口; 最大化/全屏/面板不画)。
         * 拖动中跳过投影和高光：它们每帧都要重新合成一大圈半透明像素，
         * 是单核 TCG 下拖动卡顿的主要来源之一；拖动结束后的整帧重绘会补回。 */
        if (w->type == HS_WINDOW_FLOATING &&
            w->state != HS_WINDOW_STATE_MAXIMIZED &&
            w->state != HS_WINDOW_STATE_FULLSCREEN &&
            !hs_window_is_dragging()) {
            hs_window_shadow(w);
            hs_window_outer_highlight(w);
        }

        /* 窗口背景 */
        /* OBS-03: 浮动窗口走圆角，半径与投影掩膜完全一致；最大化窗口与面板
           保持直角（贴边圆角反而突兀）。
           边框用「外圆角填边框色 + 内缩 1px 圆角填背景色」两笔成形：两笔走
           同一条矢量圆角路径，半径只差 1，所以弧段与直边粗细一致、首尾闭合，
           不会出现「直边粗、弧段细」或「角上露壁纸缝」。 */
        int wrc = 0;
        if (w->type == HS_WINDOW_FLOATING &&
            w->state != HS_WINDOW_STATE_MAXIMIZED &&
            w->state != HS_WINDOW_STATE_FULLSCREEN)
            wrc = hs_window_corner_radius(w);
        /* V0.59.11: 内容画进窗口自己的 ARGB surface, 帧末再合成到屏幕。
         * 底色用"带 alpha 的圆角"写入 —— 圆角外必须真透明, 合成时才透出壁纸。 */
        /* V0.59.12: 鼠标相对窗口的位置变了才可能改变窗口外观(hover 高亮),
         * 绝对位置变化不算 —— 拖动时两者相同, 这类帧可以直接复用 surface。 */
        {
            extern int hs_window_is_dragging(void);
            int rx = g_shell.mouse_x - w->x, ry = g_shell.mouse_y - w->y;
            int inside = (rx >= 0 && rx < w->width && ry >= 0 && ry < w->height);
            /* V0.59.21: 拖动由标题栏发起, 鼠标相对窗口的偏移不变、外观不变; 窗口 x
             * 每帧 +10 会让 rx 每帧都变, 若照常置脏会击穿 surface 复用。拖动期间
             * 不因 hover_rel/inside 变化置脏。 */
            if (!hs_window_is_dragging()) {
                if (rx != w->hover_rel_x || ry != w->hover_rel_y) w->content_dirty = 1;
                if (inside != w->hover_inside) w->content_dirty = 1;
            }
            w->hover_rel_x = rx; w->hover_rel_y = ry; w->hover_inside = inside;
        }

        uint64_t se0 = hs_rdtsc();
        /* L6: 全屏窗口不分配 1920x1106 的离屏 surface(8.5MB, kheap 会 OOM),
         * 直接画主缓冲；全屏本身已覆盖整屏，不需要离屏裁剪。 */
        void *tsurf = (w->state == HS_WINDOW_STATE_FULLSCREEN)
                      ? 0 : hs_window_surface_ensure(w);
        g_cyc_surfens += hs_rdtsc() - se0;
        if (tsurf && !w->content_dirty) {
            /* 内容没变: 直接贴上一帧的 surface, 跳过 memset + 全部绘制 */
            { uint64_t b0 = hs_rdtsc();
              /* V0.59.24 位移拷贝: 拖动中横向连续移动时, 窗口内容整体平移,
               * 与上一帧重叠的部分已经在后台缓冲里, 只需刷前沿那条 dx 宽窄带
               * (宽度 dx 而非整个 w, 高度 h 不变)。 */
              int w_band = 0, w_dx = 0;
              if (g_dragging && g_wn_ok && g_wn_id == w->id &&
                  g_wn_w == w->width && g_wn_h == w->height && g_wn_y == w->y &&
                  hs_no_other_window_overlap(w, 0)) {
                  int d = w->x - g_wn_x;
                  int ad = d < 0 ? -d : d;
                  if (ad > 0 && ad <= 64 && ad <= w->width) { w_band = 1; w_dx = d; }
              }
              if (w_band && hs_drag_band_enabled()) {
                  if (w_dx > 0)
                      hs_blend_image_sub(tsurf, w->width, w->height,
                                            w->width - w_dx, 0, w_dx, w->height,
                                            w->x + w->width - w_dx, w->y, 255);
                  else
                      hs_blend_image_sub(tsurf, w->width, w->height,
                                            0, 0, -w_dx, w->height,
                                            w->x, w->y, 255);
                  g_band_blits++;
                  /* 补画: 窗口本体与上层图元(控制中心/通知卡)相交的那一小块。
                   * 那块在本帧之前显示的是上层图元, 窗口移走后若已离开图元范围, 就该
                   * 露出窗口内容; 只刷前沿条的话这里会缺一块。交集通常只有几十像素宽,
                   * 比整块 445K 像素便宜得多。 */
                  int ox0 = 0, oy0 = 0, ox1 = 0, oy1 = 0;
                  if (hs_upper_overlap_rect(w, &ox0, &oy0, &ox1, &oy1)) {
                      int rx0 = w->x > g_wn_x ? w->x : g_wn_x;
                      int rx1 = (w->x + w->width) < (g_wn_x + w->width)
                                ? (w->x + w->width) : (g_wn_x + w->width);
                      int bx0 = ox0 > rx0 ? ox0 : rx0;
                      int bx1 = ox1 < rx1 ? ox1 : rx1;
                      if (bx1 > bx0) {
                          int by0 = oy0 > w->y ? oy0 : w->y;
                          int by1 = oy1 < (w->y + w->height) ? oy1 : (w->y + w->height);
                          if (by1 > by0)
                              hs_blend_image_sub(tsurf, w->width, w->height,
                                                    bx0 - w->x, by0 - w->y,
                                                    bx1 - bx0, by1 - by0,
                                                    bx0, by0, 255);
                      }
                  }
              } else {
                  hs_blend_image(tsurf, w->width, w->height, w->x, w->y, 255);
              }
              g_wn_ok = 1; g_wn_id = w->id; g_wn_x = w->x; g_wn_y = w->y;
              g_wn_w = w->width; g_wn_h = w->height;
              g_cyc_blend += hs_rdtsc() - b0; }
            g_surf_reuse++;
            continue;
        }
        if (tsurf) {
            { uint64_t m0 = hs_rdtsc();
              memset(tsurf, 0, (size_t)w->width * w->height * 4);
              g_cyc_memset += hs_rdtsc() - m0; }
            { uint64_t b0 = hs_rdtsc();
              hs_fill_round_rect_argb(tsurf, w->width, w->height, 0, 0,
                                       w->width, w->height, wrc, w->bg_color, 15);
              g_cyc_bgfill += hs_rdtsc() - b0; }
            hs_target_begin(tsurf, w->width, w->height, w->x, w->y);
        } else {
            /* L6: 直绘主缓冲时必须先清掉上一阶段(壁纸脏区/面板)遗留的裁剪区,
             * 否则全屏窗口的背景会被裁成一小块甚至完全画不出来。 */
            hs_clip_disable();
            if (wrc > 0) hs_fill_round_rect_aa(w->x, w->y, w->width, w->height, wrc, w->bg_color);
            else hs_fill_rect(w->x, w->y, w->width, w->height, w->bg_color);
        }

        /* 标题栏（普通/最大化浮动窗口；全屏不画标题栏） */
        uint64_t tt0 = hs_rdtsc();
        if (w->type == HS_WINDOW_FLOATING && w->state != HS_WINDOW_STATE_FULLSCREEN) {
            /* 标题栏高度跟随 DPI: 内容已按窗口尺寸放大, 标题栏若留 24 物理像素,
             * 125% 下相对就变窄, 标题与按钮会挤到一起。 */
            int th = hs_sy(24);
            /* OBS-03: 标题栏顶部两角跟随窗口圆角，底部两角保持直角（贴内容区） */
            if (wrc > 0) {
                int trc = wrc < th ? wrc : th;
                if (tsurf) {
                    /* 只圆顶部两角(1|2=3), 底部贴内容区保持直角 */
                    hs_fill_round_rect_argb(tsurf, w->width, w->height, 0, 0,
                                               w->width, th, trc,
                                               g_shell.colors.titlebar_bg, 3);
                } else {
                    hs_fill_round_rect_aa(w->x, w->y, w->width, th, trc,
                                             g_shell.colors.titlebar_bg);
                    if (th > trc)
                        hs_fill_rect(w->x, w->y + trc, w->width, th - trc,
                                        g_shell.colors.titlebar_bg);
                }
            } else {
                hs_fill_rect(w->x, w->y, w->width, th,
                                g_shell.colors.titlebar_bg);
            }
            /* V0.55: 标题栏前景跟随主题, 深色主题下不再不可见 */
            uint32_t tb_fg = g_shell.colors.window_fg;
            int by = w->y + hs_sy(5);
            int bw24 = hs_sx(24), bh20 = hs_sy(20);
            int cfs = w->x + w->width - hs_sx(92);
            int cmin = w->x + w->width - hs_sx(68);
            int cmax = w->x + w->width - hs_sx(44);
            int cclo = w->x + w->width - hs_sx(20);
            int can_fs = (w->layout_spec && w->layout_spec->fullscreen_modes != 0);
            int mx = g_shell.mouse_x, my = g_shell.mouse_y;
            int hov_fs = can_fs && (my >= w->y && my < w->y + th &&
                           mx >= cfs && mx < cfs + bw24);
            int hov_min = (my >= w->y && my < w->y + th &&
                           mx >= cmin && mx < cmin + bw24);
            int hov_max = (my >= w->y && my < w->y + th &&
                           mx >= cmax && mx < cmax + bw24);
            int hov_clo = (my >= w->y && my < w->y + th &&
                           mx >= cclo && mx < cclo + bw24);
            /* 悬停底色(关闭键红色) */
            if (hov_fs)
                hs_fill_rounded_rect(cfs, w->y + hs_sy(2), bw24, bh20, hs_sx(4),
                                        g_shell.colors.panel_bg);
            if (hov_min)
                hs_fill_rounded_rect(cmin, w->y + hs_sy(2), bw24, bh20, hs_sx(4),
                                        g_shell.colors.panel_bg);
            if (hov_max)
                hs_fill_rounded_rect(cmax, w->y + hs_sy(2), bw24, bh20, hs_sx(4),
                                        g_shell.colors.panel_bg);
            if (hov_clo)
                hs_fill_rounded_rect(cclo, w->y + hs_sy(2), bw24, bh20, hs_sx(4), 0xE5484D);
            uint32_t btnc = hov_clo ? 0xFFFFFF : tb_fg;
            /* 全屏: 四角括号 */
            if (can_fs) {
                int fx = cfs + hs_sx(6), fy = by + hs_sy(2);
                int fl = hs_sx(5), ft = hs_sy(1);
                hs_fill_rect(fx, fy, fl, ft, btnc);
                hs_fill_rect(fx, fy, ft, fl, btnc);
                hs_fill_rect(fx + hs_sx(6) - fl, fy, fl, ft, btnc);
                hs_fill_rect(fx + hs_sx(6) - ft, fy, ft, fl, btnc);
                hs_fill_rect(fx, fy + hs_sy(10) - ft, fl, ft, btnc);
                hs_fill_rect(fx, fy + hs_sy(10) - fl, ft, fl, btnc);
                hs_fill_rect(fx + hs_sx(6) - fl, fy + hs_sy(10) - ft, fl, ft, btnc);
                hs_fill_rect(fx + hs_sx(6) - ft, fy + hs_sy(10) - fl, ft, fl, btnc);
            }
            /* 最小化: 水平粗线 */
            hs_fill_rect(cmin + hs_sx(6), by + hs_sy(6), hs_sx(11), hs_sy(2), btnc);
            /* 最大化: 方框; 已最大化时画双层表示还原 */
            hs_draw_rect(cmax + hs_sx(6), by + hs_sy(2), hs_sx(10), hs_sy(10), btnc);
            if (w->state == HS_WINDOW_STATE_MAXIMIZED) {
                hs_draw_rect(cmax + hs_sx(8), by + hs_sy(4), hs_sx(10), hs_sy(10), btnc);
                hs_draw_rect(cmax + hs_sx(10), by + hs_sy(6), hs_sx(6), hs_sy(6), btnc);
            }
            /* 关闭: ×(硬边对角线, 逐像素) */
            {
                int xsz = hs_sx(10);
                for (int i = 0; i <= xsz; i++) {
                    hs_put_pixel(cclo + hs_sx(4) + i, by + hs_sy(2) + i, btnc);
                    hs_put_pixel(cclo + hs_sx(14) - i, by + hs_sy(2) + i, btnc);
                }
            }
        }
        g_cyc_title += hs_rdtsc() - tt0;

        /* 边框（全屏不画，避免屏幕四周出现 1px 边框） */
        { uint64_t bd0 = hs_rdtsc();
        if (w->state != HS_WINDOW_STATE_FULLSCREEN) {
            uint32_t border = w->focus ?
                              g_shell.colors.accent : w->border_color;
            if (wrc > 0)
                hs_stroke_round(w->x, w->y, w->width, w->height, wrc, border);
            else
                hs_draw_rect(w->x, w->y, w->width, w->height, border);
        }
        g_cyc_border += hs_rdtsc() - bd0; }

        /* 标题（跟随主题前景色；全屏不画标题） */
        uint64_t tt2 = hs_rdtsc();
        if (w->state != HS_WINDOW_STATE_FULLSCREEN &&
            (w->type != HS_WINDOW_POPUP || w->title[0])) {
            void *fb = hs_get_framebuffer();
            uint32_t tc = g_shell.colors.window_fg;
            int tx = w->x + 8;
            /* 浮动窗口标题栏左侧应用图标：与侧边栏应用抽屉共用用户图标位图集。 */
            if (w->type == HS_WINDOW_FLOATING) {
                hs_icon_bmp(w->x + hs_sx(4), w->y + hs_sy(3), hs_s(18),
                            tc, hs_window_icon_bits(w->title));
                tx = w->x + hs_sx(26);
            }
            /* 标题过长时截断, 避免压住右侧窗口按钮 */
            char tbuf[40];
            const char *tdisp = hs_app_display_name(w->title);
            int maxc = (w->width - hs_sx(150)) / hs_s(7);   /* 7 = 半角字符宽 */
            if (maxc < 4) maxc = 4;                          /* 4 = 字符列下限 */
            int n = 0;
            while (tdisp[n] && n < maxc && n < 39) { tbuf[n] = tdisp[n]; n++; }
            if (tdisp[n] && n > 1) { tbuf[n - 1] = '.'; tbuf[n] = '.'; n++; }
            tbuf[n] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               tx, w->y + hs_sy(6), tbuf,
                               tc, hs_s(12));
        }
        g_cyc_title += hs_rdtsc() - tt2;

        /* 自定义渲染回调 */
        if (w->render) {
            /* V0.59.8: 窗口内容统一裁剪到窗口矩形。终端/列表这类"内容比窗口高"的
             * 界面以前会画到窗口外(覆盖下面的壁纸/别的窗口), 现在被裁在这里。 */
            hs_clip_set(w->x, w->y, w->width, w->height);
            { uint64_t c0 = hs_rdtsc();
              w->render(w);
              g_cyc_content += hs_rdtsc() - c0; }
            hs_clip_disable();
        }

        /* 合成: surface 贴到屏幕。整体 opacity 255, 透明度由每像素 alpha 决定 */
        if (tsurf) {
            hs_target_end();
            { uint64_t b0 = hs_rdtsc();
              hs_blend_image(tsurf, w->width, w->height, w->x, w->y, 255);
              /* 刚重画了整块 surface, 这一帧是整块贴上去的, 记录位置供下一帧做带 */
              g_wn_ok = 1; g_wn_id = w->id; g_wn_x = w->x; g_wn_y = w->y;
              g_wn_w = w->width; g_wn_h = w->height;
              g_cyc_blend += hs_rdtsc() - b0; }
            w->content_dirty = 0;
            g_surf_repaint++;
        }

        /* 还原动画临时偏移, 保证命中测试用持久坐标 */
        w->x = save_x;
        w->y = save_y;
    }
    g_cyc_render_all += hs_rdtsc() - __ra0;
}

/* 设置窗口渲染回调 */
/* 设置窗口内容按 UI DPI 缩放，不跟窗口外框走；窗口放大只增加留白/可见区域。
 * 渲染与命中测试必须共用这一套公式, 否则点击会落空。 */
static int hs_set_k(hs_window_t *w, int v)
{
    (void)w;
    return hs_sx(v);
}
#define SETK(v) hs_set_k(w, (v))

/* V0.59.6 试点: 左侧导航改用布局容器(hs_ui)。
 * 原来 5 个按钮的位置是 cy + i * SETK(32), 间距 32 这个常数直接写在循环里;
 * 现在容器管排列与间距, paint 回调只拿到"已经算好的矩形", 自己不再加偏移。
 * 视觉结果与旧实现逐像素一致(28 + gap 4 = 32), 但改间距只需改一处。
 * 事件命中仍走原逻辑(g_settings_page 由 hpdesk 输入处理设置), 本步不动。 */
static hs_window_t *g_nav_win = 0;
static hs_ui_box_t *g_nav_root = 0;
static hs_ui_box_t *g_nav_items = 0;
static int g_nav_count = 0;
static int g_settings_nav_open = 0;   /* COMPACT 抽屉是否展开 */
static int g_disp_scroll = 0;         /* 屏幕页纵向滚动，单位物理像素 */
static int g_disp_content_h = 0;      /* 屏幕页内容总高，渲染时实测 */
static int g_disp_view_top = 0;       /* 屏幕页内容视口，滚轮/点击共用 */
static int g_disp_view_bottom = 0;
static int g_disp_scale_open = 0;     /* UI Scale 下拉是否展开 */
static int g_disp_scale_hover = 0;    /* 下拉键盘/鼠标高亮项 */
static int g_disp_adv_open = 0;       /* 高级缩放设置是否展开 */
static int g_disp_adv_link_y = 0;     /* 高级缩放设置链接命中矩形 */
static int g_disp_adv_link_h = 0;

/* 电池面板/电池页的文案跟随系统语言（0=zh, 1=en）。
 * 没进 l10n64 的字符串表: 这组字只在电池面板和电池页出现, 进表要同步改
 * ID 枚举 + zh/en 两张数组三处, 对只有本地两处引用的字不划算。 */
static const char *hs_txt(const char *zh, const char *en)
{
    extern int l10n64_get_lang(void);
    return (l10n64_get_lang() == 0) ? zh : en;
}

/* 壁纸/布局的显示名。g_wp_layout_names 仍保留英文给串口日志和配置键，
 * 界面走这套本地化映射，避免日志与 UI 互相绑架。 */
static const char *hs_wp_layout_text(int i)
{
    switch (i) {
        case HS_WP_FILL:    return hs_txt("填充", "Fill");
        case HS_WP_FIT:     return hs_txt("适应", "Fit");
        case HS_WP_STRETCH: return hs_txt("拉伸", "Stretch");
        case HS_WP_TILE:    return hs_txt("平铺", "Tile");
        case HS_WP_CENTER:  return hs_txt("居中", "Center");
        default:            return hs_txt("填充", "Fill");
    }
}

static const char *hs_wp_sel_text(void)
{
    switch (g_wp_sel) {
        case 0:  return hs_txt("壁纸 1", "Wallpaper 1");
        case 1:  return hs_txt("壁纸 2", "Wallpaper 2");
        case 2:  return hs_txt("壁纸 3", "Wallpaper 3");
        case 3:  return hs_txt("暮色", "Dusk");
        case 4:  return hs_txt("海洋", "Ocean");
        default: return hs_txt("纯色", "Solid");
    }
}

/* 左侧导航的小图标：只画线框，选中态直接换 fg，避免依赖主题底色。 */
static void hs_settings_nav_icon(int page, int x, int y, int size, uint32_t color)
{
    int cx = x + size / 2, cy = y + size / 2;
    int r = size / 2 - 1;
    if (r < 2) r = 2;
    switch (page) {
    case 0: /* Appearance: 调色环 + 三个点 */
        hs_draw_circle(cx, cy, r, color);
        hs_fill_circle(cx - size / 4, cy - size / 8, size / 10, color);
        hs_fill_circle(cx + size / 4, cy - size / 8, size / 10, color);
        hs_fill_circle(cx, cy + size / 4, size / 10, color);
        break;
    case 1: { /* Panels: 2x2 小面板 */
        int h = size / 2 - 1;
        hs_draw_rounded_rect(x, y, h, h, 2, color);
        hs_draw_rounded_rect(x + h + 2, y, h, h, 2, color);
        hs_draw_rounded_rect(x, y + h + 2, h, h, 2, color);
        hs_draw_rounded_rect(x + h + 2, y + h + 2, h, h, 2, color);
        break;
    }
    case 2: /* System: 齿轮环 + 四个齿 */
        hs_draw_circle(cx, cy, r, color);
        hs_fill_rect(cx - 1, y, 2, 3, color);
        hs_fill_rect(cx - 1, y + size - 3, 2, 3, color);
        hs_fill_rect(x, cy - 1, 3, 2, color);
        hs_fill_rect(x + size - 3, cy - 1, 3, 2, color);
        hs_fill_circle(cx, cy, size / 8, color);
        break;
    case 3: /* About: 圆 + i */
        hs_draw_circle(cx, cy, r, color);
        hs_fill_circle(cx, cy - size / 4, size / 12, color);
        hs_fill_rect(cx - 1, cy, 2, size / 3, color);
        break;
    case 4: /* Display: 显示器 + 底座 */
        hs_draw_rounded_rect(x + 1, y + 1, size - 2, size * 2 / 3, 2, color);
        hs_fill_rect(cx - 1, y + size * 2 / 3, 2, size / 6, color);
        hs_fill_rect(cx - size / 4, y + size - 2, size / 2, 1, color);
        break;
    case 5: /* Accounts: 头 + 肩 */
        hs_draw_circle(cx, y + size / 3, size / 4, color);
        hs_draw_arc(cx, y + size - 2, size / 2, 200, 340, color);
        break;
    case 6: /* Battery: 电池 + 电量 */
        hs_draw_rounded_rect(x + 1, y + size / 4, size - 4, size / 2, 2, color);
        hs_fill_rect(x + size - 3, cy - 2, 2, 4, color);
        hs_fill_rect(x + 3, y + size / 4 + 3, size / 3, size / 2 - 6, color);
        break;
    case 7: /* Input: 键盘 + 按键点 */
        hs_draw_rounded_rect(x, y + size / 4, size, size / 2, 2, color);
        for (int row = 0; row < 2; row++)
            for (int col = 0; col < 3; col++)
                hs_fill_rect(x + 3 + col * (size / 3),
                             y + size / 4 + 3 + row * (size / 6), 2, 2, color);
        break;
    default:
        break;
    }
}

static int hs_disp_scale_index(void)
{
    for (int i = 0; i < 4; i++)
        if (g_disp_scale_pcts[i] == g_ui_scale_pct) return i;
    return 0;
}

static void hs_disp_apply_scale(int pct)
{
    g_ui_scale_pct = pct;
    g_disp_scale_auto = 0;   /* 手动选择后不再自动跟随 */
    g_disp_scale_open = 0;
    g_content_dirty = 1;
    hpdesk_mark_dirty();
    extern void hs_display_save(void);
    hs_display_save();
    vga_printf("[SETTINGS] ui scale = %d%%\n", g_ui_scale_pct);
}

/* 下拉几何：字段坐标由渲染时写入；弹层向下优先，底部放不下就向上，
 * 并夹在窗口内。绘制和命中都只调这一处，避免两套坐标。 */
typedef struct {
    int field_x, field_y, field_w, field_h;
    int popup_x, popup_y, popup_w;
    int item_h, pad, count;
} hs_disp_scale_geom_t;

static void hs_disp_scale_geom(hs_window_t *w, hs_disp_scale_geom_t *g)
{
    g->field_x = g_disp_scale_btn_x;
    g->field_y = g_disp_scale_btn_y;
    g->field_w = hs_set_k(w, HS_DISP_RES_W);
    g->field_h = hs_set_k(w, 28);
    g->item_h = hs_set_k(w, 28);
    g->pad = hs_set_k(w, 4);
    g->count = 4;
    int total = g->pad * 2 + g->item_h * g->count;
    int win_bottom = w->y + w->height - hs_set_k(w, 6);
    int below = g->field_y + g->field_h + hs_set_k(w, 4);
    if (below + total <= win_bottom) {
        g->popup_y = below;
    } else {
        g->popup_y = g->field_y - total - hs_set_k(w, 4);
        int win_top = w->y + hs_set_k(w, 38);
        if (g->popup_y < win_top) g->popup_y = win_top;
        if (g->popup_y + total > win_bottom) g->popup_y = win_bottom - total;
    }
    g->popup_x = g->field_x;
    g->popup_w = g->field_w;
}

static void hs_disp_chevron(int cx, int cy, int up, uint32_t color)
{
    if (up) {
        hs_draw_line_aa(cx - 3, cy + 1, cx, cy - 2, color);
        hs_draw_line_aa(cx, cy - 2, cx + 3, cy + 1, color);
    } else {
        hs_draw_line_aa(cx - 3, cy - 1, cx, cy + 2, color);
        hs_draw_line_aa(cx, cy + 2, cx + 3, cy - 1, color);
    }
}

static void hs_disp_switch(hs_window_t *w, int x, int y, int on)
{
    int tw = hs_set_k(w, 38), th = hs_set_k(w, 18);
    int kn = hs_set_k(w, 12);
    int kx = on ? x + tw - kn - hs_set_k(w, 3) : x + hs_set_k(w, 3);
    hs_fill_rounded_rect(x, y, tw, th, th / 2,
                         on ? g_shell.colors.accent : g_shell.colors.panel_bg);
    hs_draw_rounded_rect(x, y, tw, th, th / 2, g_shell.colors.border);
    hs_fill_circle(kx + kn / 2, y + th / 2, kn / 2,
                   on ? hs_on_accent() : g_shell.colors.panel_fg);
}

static void hs_settings_nav_paint(hs_ui_box_t *b);
static void hs_settings_nav_ensure(int count);
static void hs_settings_nav_layout(int cx, int cy, int w_px, int item_h, int gap);

static hs_ui_box_t g_nav_root_storage;
static hs_ui_box_t g_nav_item_storage[8];
static int g_nav_ready = 0;

static void hs_settings_nav_paint(hs_ui_box_t *b)
{
    hs_window_t *w = g_nav_win;    /* SETK 宏需要名为 w 的局部变量 */
    void *fb = hs_get_framebuffer();
    static const int menu[8] = {
        L10N_UI_NAV_APPEARANCE, L10N_UI_NAV_PANELS, L10N_UI_NAV_SYSTEM,
        L10N_UI_NAV_ABOUT, L10N_UI_NAV_DISPLAY, L10N_UI_NAV_ACCOUNTS,
        L10N_UI_NAV_BATTERY, L10N_UI_NAV_INPUT
    };
    int page = b->tag;
    if (page < 0 || page >= HS_SETTINGS_NAV_COUNT) return;
    uint32_t bg = (page == g_settings_page) ? g_shell.colors.accent : g_shell.colors.panel_bg;
    uint32_t fg = (page == g_settings_page) ? hs_on_accent() : g_shell.colors.panel_fg;
    hs_fill_rounded_rect(b->x, b->y, b->w, b->h, SETK(6), bg);
    hs_settings_nav_icon(page, b->x + SETK(8), b->y + SETK(7), SETK(14), fg);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       b->x + SETK(30), b->y + SETK(7), l10n64_ui(menu[page]), fg, SETK(13));
}

static void hs_settings_nav_ensure(int count)
{
    if (count > 8) count = 8;
    hs_ui_init_box(&g_nav_root_storage, HS_UI_COL, 0, 0);
    for (int i = 0; i < count; i++) {
        hs_ui_init_box(&g_nav_item_storage[i], HS_UI_COL, 0, 0);
        g_nav_item_storage[i].tag = i;
        g_nav_item_storage[i].paint = hs_settings_nav_paint;
        hs_ui_add(&g_nav_root_storage, &g_nav_item_storage[i]);
    }
    g_nav_root = &g_nav_root_storage;
    g_nav_items = g_nav_item_storage;
    g_nav_count = count;
    g_nav_ready = 1;
}

static void hs_settings_nav_layout(int cx, int cy, int w_px, int item_h, int gap)
{
    if (!g_nav_root || g_nav_count <= 0) return;
    g_nav_root->gap = gap;
    for (int i = 0; i < g_nav_count; i++) g_nav_items[i].fixed_h = item_h;
    hs_ui_layout(g_nav_root, cx, cy, w_px,
                 g_nav_count * item_h + (g_nav_count - 1) * gap);
}

/* COMPACT（<600 DIP）导航：左上菜单按钮 + 覆盖式抽屉。
 * 菜单/抽屉的几何同时供渲染和命中使用，避免再出现“画在这里、点在那里”。 */
static int hs_settings_is_compact(hs_window_t *w)
{
    if (!w) return 0;
    return hs_ui_classify_width_px(w->width, g_ui_scale_pct) == HS_UI_SIZE_COMPACT;
}

static void hs_settings_menu_geom(hs_window_t *w, int *x, int *y, int *size)
{
    if (x) *x = w->x + hs_set_k(w, 16);
    if (y) *y = w->y + hs_set_k(w, 36);
    if (size) *size = hs_set_k(w, 28);
}

static void hs_settings_drawer_geom(hs_window_t *w, int *x, int *y, int *w_px,
                                    int *item_h, int *gap)
{
    if (x) *x = w->x + hs_set_k(w, 16);
    if (y) *y = w->y + hs_set_k(w, 68);
    if (w_px) *w_px = hs_set_k(w, 120);
    if (item_h) *item_h = hs_set_k(w, 28);
    if (gap) *gap = hs_set_k(w, 4);
}

static void hs_settings_menu_paint(hs_window_t *w, int x, int y, int size, int open)
{
    (void)w;
    uint32_t bg = open ? g_shell.colors.accent : g_shell.colors.panel_bg;
    uint32_t fg = open ? hs_on_accent() : g_shell.colors.panel_fg;
    hs_fill_rounded_rect(x, y, size, size, hs_s(6), bg);
    hs_draw_rounded_rect(x, y, size, size, hs_s(6), g_shell.colors.accent);
    for (int i = 0; i < 3; i++)
        hs_fill_rounded_rect(x + hs_s(7), y + hs_s(9) + i * hs_s(4),
                             hs_s(14), hs_s(2), hs_s(1), fg);
}

/* 返回 1 表示这次点击已被 COMPACT 菜单消费。
 * 菜单按钮永远优先；抽屉打开后，点外部先关抽屉，不穿透到内容。 */
static int hs_settings_compact_nav_click(hs_window_t *w, int x, int y)
{
    if (!hs_settings_is_compact(w)) return 0;
    int bx, by, bs;
    hs_settings_menu_geom(w, &bx, &by, &bs);
    if (x >= bx && x <= bx + bs && y >= by && y <= by + bs) {
        g_settings_nav_open = !g_settings_nav_open;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    if (!g_settings_nav_open) return 0;

    int dx, dy, dw, ih, gap;
    hs_settings_drawer_geom(w, &dx, &dy, &dw, &ih, &gap);
    hs_settings_nav_layout(dx + hs_s(4), dy + hs_s(4), dw - hs_s(8), ih, gap);
    hs_ui_box_t *hit = hs_ui_hit(g_nav_root, x, y);
    int item = (hit && hit != g_nav_root) ? hit->tag : -1;
    if (item >= 0 && item < g_nav_count) {
        g_settings_page = item;
        g_disp_scroll = 0;
        g_disp_scale_open = 0;
        g_disp_adv_open = 0;
        g_settings_nav_open = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    g_settings_nav_open = 0;
    g_content_dirty = 1;
    hpdesk_mark_dirty();
    return 1;
}

/* 控件命中自检: 每个菜单项的中心点必须命中自己, 根矩形之外必须不命中。
 * 这是把"点击判定"从手算下标换成 hs_ui_hit 之后唯一能自动验的判据 ——
 * 鼠标注入在 QEMU 里不可靠, 但命中逻辑本身可以在这里验死。 */
static void hs_settings_nav_hit_selftest(void)
{
    extern void vga_puts(const char *);
    extern void vga_put_hex(uint64_t);
    if (!g_nav_root || !g_nav_items || g_nav_count <= 0) return;
    int bad = 0;
    for (int i = 0; i < g_nav_count; i++) {
        hs_ui_box_t *it = &g_nav_items[i];
        if (hs_ui_hit(g_nav_root, it->x + it->w / 2, it->y + it->h / 2) != it) bad++;
        if (hs_ui_hit(g_nav_root, it->x + 1, it->y + it->h - 2) != it) bad++;
    }
    if (hs_ui_hit(g_nav_root, g_nav_root->x - 1, g_nav_root->y) != 0) bad++;
    if (hs_ui_hit(g_nav_root, g_nav_root->x + g_nav_root->w + 2, g_nav_root->y) != 0) bad++;
    vga_puts("[HSUI] nav hit selftest ");
    vga_puts(bad ? "FAIL bad=" : "PASS items=");
    vga_put_hex((uint64_t)(bad ? bad : g_nav_count));
    vga_puts("\n");
}

/* Settings 内容区几何：渲染和命中都必须从这里取，不能再各自写
 * w->x+156 / w->y+112 这类推导值。 */
typedef struct {
    int cx, cy;
    int rx, ry;
    int content_w;
    int compact;
} hs_settings_geom_t;

static void hs_settings_geom(hs_window_t *w, hs_settings_geom_t *g)
{
    if (!w || !g) return;
    g->cx = w->x + SETK(16);
    g->cy = w->y + SETK(36);
    g->ry = g->cy;
    g->compact = hs_settings_is_compact(w);
    if (g->compact) {
        /* 菜单按钮占 28 + 8 间距；内容铺满剩余宽度，不缩字号。 */
        g->rx = g->cx + SETK(36);
        g->content_w = w->width - SETK(52);
        if (g->content_w < SETK(200)) g->content_w = SETK(200);
    } else {
        g->rx = g->cx + SETK(140);
        g->content_w = w->width - SETK(160);
        if (g->content_w < SETK(300)) g->content_w = SETK(300);
    }
}

/* Appearance 色板：8 个圆点由 hs_ui 横向排列，绘制和命中同树。
 * 旧实现 render 与 click 各算一次 accent_step，改一处就会错位。 */
static hs_window_t *g_swatch_win;
static hs_ui_box_t g_swatch_root_storage;
static hs_ui_box_t g_swatch_item_storage[HS_THEME_PRESET_COUNT];

static void hs_settings_swatch_paint(hs_ui_box_t *b)
{
    hs_window_t *w = g_swatch_win;
    if (!w || !b) return;
    int i = b->tag;
    if (i < 0 || i >= HS_THEME_PRESET_COUNT) return;
    int r = SETK(10);
    hs_fill_circle(b->x + r, b->y + r, r,
                   (i == g_accent_nearest_preset) ? g_shell.colors.accent : g_theme_presets[i]);
    if (i == g_accent_nearest_preset) {
        hs_draw_rounded_rect(b->x - SETK(2), b->y - SETK(2),
                             b->w + SETK(4), b->h + SETK(4),
                             SETK(12), g_shell.colors.panel_fg);
    }
}

static hs_ui_box_t *hs_settings_swatch_build(hs_window_t *w, int content_w)
{
    g_swatch_win = w;
    int step = (content_w - SETK(32)) / (HS_THEME_PRESET_COUNT - 1);
    if (step < SETK(28)) step = SETK(28);
    int gap = step - SETK(20);
    if (gap < 0) gap = 0;

    hs_ui_init_box(&g_swatch_root_storage, HS_UI_ROW, 0, gap);
    g_swatch_root_storage.size_class = hs_ui_classify_width_px(content_w, g_ui_scale_pct);
    for (int i = 0; i < HS_THEME_PRESET_COUNT; i++) {
        hs_ui_init_box(&g_swatch_item_storage[i], HS_UI_COL, 0, 0);
        g_swatch_item_storage[i].fixed_w = SETK(20);
        g_swatch_item_storage[i].fixed_h = SETK(20);
        g_swatch_item_storage[i].tag = i;
        g_swatch_item_storage[i].paint = hs_settings_swatch_paint;
        hs_ui_add(&g_swatch_root_storage, &g_swatch_item_storage[i]);
    }
    return &g_swatch_root_storage;
}

/* 命中与渲染共用同一棵色板树；返回 -1 表示没点中。 */
static int hs_settings_swatch_hit_at(hs_window_t *w, int px, int py)
{
    hs_settings_geom_t geom;
    hs_settings_geom(w, &geom);
    int sw_x = geom.rx;
    int sw_y = geom.cy + SETK(76);
    int sw_cw = geom.content_w;
    hs_ui_box_t *root = hs_settings_swatch_build(w, sw_cw);
    hs_ui_arrange(root, sw_x, sw_y, sw_cw, SETK(20));
    hs_ui_box_t *hit = hs_ui_hit(root, px, py);
    if (hit && hit != root && hit->tag >= 0 && hit->tag < HS_THEME_PRESET_COUNT)
        return hit->tag;
    return -1;
}

/* 色板命中自检：每个圆点中心命中自己，最后一个圆点右侧空白不命中。 */
static void hs_settings_swatch_hit_selftest(hs_window_t *w, int content_w)
{
    extern void vga_puts(const char *);
    extern void vga_put_hex(uint64_t);
    hs_settings_geom_t geom;
    hs_settings_geom(w, &geom);
    int sw_x = geom.rx;
    int sw_y = geom.cy + SETK(76);
    hs_ui_box_t *root = hs_settings_swatch_build(w, content_w);
    hs_ui_arrange(root, sw_x, sw_y, content_w, SETK(20));
    int bad = 0;
    for (int i = 0; i < HS_THEME_PRESET_COUNT; i++) {
        hs_ui_box_t *it = &g_swatch_item_storage[i];
        if (hs_ui_hit(root, it->x + it->w / 2, it->y + it->h / 2) != it) bad++;
    }
    if (hs_ui_hit(root, root->x + root->w - 1, root->y) == &g_swatch_item_storage[HS_THEME_PRESET_COUNT - 1]) bad++;
    vga_puts("[HSUI] swatch hit selftest ");
    vga_puts(bad ? "FAIL bad=" : "PASS items=");
    vga_put_hex((uint64_t)(bad ? bad : HS_THEME_PRESET_COUNT));
    vga_puts("\n");
}

static void hs_bat_hm(int minutes, char *out, int cap)
{
    char tmp[16];
    int q = 0, i = 0, h, m;
    if (!out || cap <= 0) return;
    if (minutes < 0) { out[0] = '-'; out[1] = '-'; out[2] = 0; return; }
    h = minutes / 60;
    m = minutes % 60;
    if (h > 0) {
        itoa_hs(h, tmp);
        while (tmp[i] && q < cap - 1) out[q++] = tmp[i++];
        if (q < cap - 1) out[q++] = 'h';
        i = 0;
        if (m < 10 && q < cap - 1) out[q++] = '0';
    }
    itoa_hs(m, tmp);
    while (tmp[i] && q < cap - 1) out[q++] = tmp[i++];
    if (q < cap - 1) out[q++] = 'm';
    out[q] = 0;
}

/* Settings 内容分组卡：给 Appearance 页一个稳定的视觉容器。
 * 只负责画底和描边，不改变任何 hitbox；颜色全部走主题令牌。 */
static void hs_settings_card(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    hs_fill_rounded_rect(x, y, w, h, hs_s(10), g_shell.colors.titlebar_bg);
    hs_draw_rounded_rect(x, y, w, h, hs_s(10), g_shell.colors.border);
}

static void hs_settings_window_render(hs_window_t *w)
{
    void *fb = hs_get_framebuffer();
    hs_settings_geom_t geom;
    hs_settings_geom(w, &geom);
    int cx = geom.cx, cy = geom.cy;
    /* 字号/行高按 UI DPI 固定；横向不再把 460 宽内容块整体居中，
     * 而是左栏固定、右侧内容铺满剩余宽度，避免 600 窗口四周空一圈。 */

    /* 左侧菜单：REGULAR 以上用固定左栏；COMPACT 收为左上菜单按钮，
     * 展开时抽屉覆盖内容区，不压缩内容宽度。 */
    g_nav_win = w;
    hs_settings_nav_ensure(HS_SETTINGS_NAV_COUNT);
    if (!geom.compact) {
        g_settings_nav_open = 0;
        hs_settings_nav_layout(cx, cy, SETK(120), SETK(28), SETK(4));
        { static int hit_tested = 0; if (!hit_tested) { hit_tested = 1; hs_settings_nav_hit_selftest(); } }
    } else {
        int bx, by, bs;
        hs_settings_menu_geom(w, &bx, &by, &bs);
        hs_settings_menu_paint(w, bx, by, bs, g_settings_nav_open);
    }

    /* 右侧内容 */
    int rx = geom.rx;
    int ry = geom.ry;
    int content_w = geom.content_w;

    if (g_settings_page == 0) {
        /* Appearance：参考 Clavis 的分组卡，而不是整页裸文字。
         * 卡片只做视觉分组，点击仍走原有坐标（Accent/Wallpaper/Desktop 的命中区同步在下方更新）。 */
        int card_x = rx - SETK(12);
        int card_w = content_w;
        hs_settings_card(card_x, cy + SETK(18), card_w, SETK(28));
        hs_settings_card(card_x, cy + SETK(50), card_w, SETK(58));
        hs_settings_card(card_x, cy + SETK(110), card_w, SETK(50));
        hs_settings_card(card_x, cy + SETK(160), card_w, SETK(190));

        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_APPEARANCE), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(g_shell.theme == HS_THEME_DARK ?
                                             L10N_UI_THEME_DARK : L10N_UI_THEME_LIGHT),
                           g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_ACCENT_COLOR), g_shell.colors.panel_fg, SETK(12));
        ry += SETK(22);
        /* 8 个预设色板圆点，点击即应用 */
        {
            int h2 = 0, s2 = 0, l2 = 0, best = 1 << 30, bi = -1;
            rgb_to_hsl(g_shell.colors.accent, &h2, &s2, &l2);
            for (int k = 0; k < HS_THEME_PRESET_COUNT; k++) {
                int h1 = 0, s1 = 0, l1 = 0;
                rgb_to_hsl(g_theme_presets[k], &h1, &s1, &l1);
                int dh = (h1 > h2) ? (h1 - h2) : (h2 - h1);
                if (dh > 180) dh = 360 - dh;
                if (dh < best) { best = dh; bi = k; }
            }
            g_accent_nearest_preset = (best <= 24) ? bi : -1;
        }
        hs_ui_box_t *swatches = hs_settings_swatch_build(w, content_w);
        hs_ui_layout(swatches, rx, ry, content_w, SETK(20));
        { static int tested = 0; if (!tested) { tested = 1; hs_settings_swatch_hit_selftest(w, content_w); } }
        ry += SETK(40);   /* 给 Accent 卡与 Typography 卡留 4px 间隔 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_FONT_LABEL), g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        {
            /* 原来写死 "40px", 不跟 clock_font_size 走; 用户核对缩放时这是最直接的
             * 误导源。改成拼实际配置值。 */
            char cs[48];
            int v = g_shell.ui.clock_font_size, n = 0;
            const char *pre = l10n64_ui(L10N_UI_CLOCK_SIZE);
            for (const char *q = pre; *q && n < 40; q++) cs[n++] = *q;
            if (v >= 100) cs[n++] = (char)('0' + v / 100);
            if (v >= 10) cs[n++] = (char)('0' + (v / 10) % 10);
            cs[n++] = (char)('0' + v % 10);
            cs[n++] = 'p'; cs[n++] = 'x'; cs[n] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, cs, g_shell.colors.panel_fg, SETK(12));
        }
        ry += SETK(36);   /* 给 Typography 卡与 Wallpaper 卡留 4px 间隔 */
        /* V0.56: 壁纸切换行 (点击循环 Classic/Dusk/Ocean) */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_WALLPAPER), g_shell.colors.panel_fg, SETK(12));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx + SETK(84), ry, hs_wp_sel_text(),
                           g_shell.colors.accent, SETK(12));

        /* 五种布局：选中项用强调色，未选项保持可点但低调。 */
        ry += SETK(26);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_LAYOUT), g_shell.colors.panel_fg, SETK(11));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx + SETK(58), ry, hs_wp_layout_text(g_wp_layout),
                           g_shell.colors.accent, SETK(11));
        ry += SETK(22);
        for (int i = 0; i < HS_WP_LAYOUT_COUNT; i++) {
            int bx = rx + i * (hs_set_k(w, 50) + hs_set_k(w, 4));
            int by = ry;
            int on = (i == g_wp_layout);
            hs_fill_rounded_rect(bx, by, SETK(50), SETK(20), SETK(5),
                                 on ? g_shell.colors.accent : g_shell.colors.titlebar_bg);
            hs_draw_rounded_rect(bx, by, SETK(50), SETK(20), SETK(5),
                                 on ? g_shell.colors.accent : g_shell.colors.border);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               bx + SETK(7), by + SETK(5), hs_wp_layout_text(i),
                               on ? hs_on_accent() : g_shell.colors.panel_fg, SETK(9));
        }

        /* V0.55.0: 桌面背景色 3x3 色板 (点击应用并写回 config.hsqml) */
        ry += SETK(34);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_DESKTOP), g_shell.colors.panel_fg, SETK(12));
        for (int i = 0; i < 9; i++) {
            int bx = rx + SETK(76) + (i % 3) * SETK(22);
            /* 原来 by = ry - 4: ry 是文字基线, 色块从基线往上 4px 起, 与
             * "Desktop:" 这一行字重叠。64 位 TTF 字身偏上还能看, 32 位的 8x16
             * 点阵在 100% 下正好被压穿。改为落到基线下方。 */
            int by = ry + SETK(6) + (i / 3) * SETK(22);
            hs_fill_rect(bx, by, SETK(16), SETK(16), g_color_presets[i]);
            uint32_t bc = (g_shell.colors.bg == g_color_presets[i])
                        ? g_shell.colors.panel_fg : g_shell.colors.border;
            hs_draw_rounded_rect(bx, by, SETK(16), SETK(16), SETK(3), bc);
        }
        /* 真实显示参数，填掉卡片下方的空白，也避免 Settings 看起来“只有半页”。 */
        {
            char foot[64], scbuf[8], wbuf[8], hbuf[8];
            int n = 0;
            const char *pre = l10n64_ui(L10N_UI_UI_SCALE);
            for (const char *q = pre; *q; q++) foot[n++] = *q;
            hs_itoa(g_ui_scale_pct, scbuf);
            for (int i = 0; scbuf[i]; i++) foot[n++] = scbuf[i];
            foot[n++] = '%'; foot[n++] = ' '; foot[n++] = '/'; foot[n++] = ' ';
            hs_itoa(g_shell.screen_width, wbuf);
            hs_itoa(g_shell.screen_height, hbuf);
            for (int i = 0; wbuf[i]; i++) foot[n++] = wbuf[i];
            foot[n++] = 'x';
            for (int i = 0; hbuf[i]; i++) foot[n++] = hbuf[i];
            foot[n] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, cy + SETK(368), foot,
                               g_shell.colors.panel_fg, SETK(11));
        }
    } else if (g_settings_page == 1) {
        /* Panels */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_PANELS), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);
        static const int panel_ids[7] = {
            L10N_UI_PANEL_TOP_BAR, L10N_UI_PANEL_ISLAND, L10N_UI_PANEL_DOCK,
            L10N_UI_PANEL_CLOCK, L10N_UI_PANEL_WEATHER, L10N_UI_PANEL_SIDEBAR,
            L10N_UI_PANEL_CONTROL_CENTER
        };
        for (int i = 0; i < 7; i++) {
            int enabled = hs_panel_is_enabled(
                (const char*[]){"top_bar","dynamic_island","dock","desktop_clock",
                                "weather","sidebar","control_center"}[i]);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry + i * SETK(22), enabled ? "[x] " : "[ ] ",
                               enabled ? g_shell.colors.accent : g_shell.colors.panel_fg, SETK(12));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx + SETK(30), ry + i * SETK(22), l10n64_ui(panel_ids[i]), g_shell.colors.panel_fg, SETK(12));
        }
    } else if (g_settings_page == 2) {
        /* System */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_SYSTEM_INFO), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);
        static const int sys_ids[6] = {
            L10N_UI_SYS_OS, L10N_UI_SYS_KERNEL, L10N_UI_SYS_CPU,
            L10N_UI_SYS_MEMORY, L10N_UI_SYS_GRAPHICS, L10N_UI_SYS_FILESYSTEM
        };
        /* V0.56.1: "4 cores" / "2GB" 原是写死文案, 与实际机器无关。
         * 改为读 SMP CPU 数与 PMM 物理内存总量。 */
        extern uint32_t smp_get_cpu_count(void);
        extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
        static char cpu_str[16];
        static char mem_str[16];
        {
            uint32_t nc = smp_get_cpu_count();
            uint64_t mt = 0, mu = 0, mf = 0;
            pmm64_get_stats(&mt, &mu, &mf);
            hs_itoa((int)(nc ? nc : 1), cpu_str);
            int k = strlen(cpu_str);
            strcpy(cpu_str + k, (nc == 1) ? hs_txt(" 核", " core") : hs_txt(" 核", " cores"));
            hs_itoa((int)(mt / (1024ULL * 1024ULL)), mem_str);
            k = strlen(mem_str);
            strcpy(mem_str + k, " MB");
        }
        const char *values[] = {"Hepu OS v" HEPU_OS_VERSION,
#ifdef __i386__
                                hs_txt("32 位 SMP", "32-bit SMP"), cpu_str, mem_str,
#else
                                hs_txt("64 位 SMP", "64-bit SMP"), cpu_str, mem_str,
#endif
                                "VBE 1024x768", "ext2"};
        for (int i = 0; i < 6; i++) {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry + i * SETK(24), l10n64_ui(sys_ids[i]), g_shell.colors.panel_fg, SETK(12));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx + SETK(80), ry + i * SETK(24), values[i], g_shell.colors.accent, SETK(12));
        }
        /* V0.13.39: 语言切换 + 驱动管理入口 */
        ry += SETK(6 * 24 + 10);   /* L8: 缩放后再乘会把 200% 的行距放大 4 倍 */
        hs_fill_rect(rx, ry, w->width - SETK(180), 1, g_shell.colors.border);
        ry += SETK(8);
        extern int l10n64_get_lang(void);
        extern int drv_get_count(void);
        char lb[80];
        strcpy(lb, l10n64_ui(L10N_UI_LANG_LABEL));
        strcpy(lb + strlen(lb), l10n64_get_lang() ? "English " : hs_txt("中文 ", "English "));
        strcpy(lb + strlen(lb), l10n64_ui(L10N_UI_LANG_SWITCH_TAG));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, lb, g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        char db[64];
        strcpy(db, l10n64_ui(L10N_UI_DRIVERS));
        hs_itoa(drv_get_count(), db + strlen(db));
        strcpy(db + strlen(db), hs_txt("  [刷新]", "  [Refresh]"));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, db, g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        /* V0.13.39: 通知位置行 */
        extern int hs_notification_get_pos(void);
        char npb[64];
        strcpy(npb, hs_txt("通知位置：", "Notify Pos: "));
        {
            int p = hs_notification_get_pos();
            strcpy(npb + strlen(npb), p == 0 ? hs_txt("右上角", "Top-Right") :
                   p == 1 ? hs_txt("左上角", "Top-Left") :
                   p == 2 ? hs_txt("右下角", "Bottom-Right") : hs_txt("左下角", "Bottom-Left"));
            strcpy(npb + strlen(npb), hs_txt("  [点击切换]", "  [Click to switch]"));
        }
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, npb, g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        /* V0.13.39: 存储管理区 */
        hs_fill_rect(rx, ry, w->width - SETK(180), 1, g_shell.colors.border);
        ry += SETK(8);
        extern int storage_hal_get_device(void);
        extern int usb64_dev_count(void);
        extern int usb64_mount_usb(void);
        extern int usb64_umount_usb(void);
        char sb[80];
        strcpy(sb, hs_txt("存储：", "Storage: "));
        strcpy(sb + strlen(sb), storage_hal_get_device() ? "USB" : hs_txt("系统磁盘", "System Disk"));
        strcpy(sb + strlen(sb), "  [");
        strcpy(sb + strlen(sb), usb64_dev_count() > 0 ? hs_txt("USB 在线", "USB online") : hs_txt("无 USB", "No USB"));
        strcpy(sb + strlen(sb), "]");
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, sb, g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        char sb2[80];
        strcpy(sb2, storage_hal_get_device()
               ? hs_txt("已挂载 USB ext2  [卸载]", "Mounted on USB ext2  [Unmount]")
               : hs_txt("系统盘 ext2  [挂载 U 盘]", "System disk ext2  [Mount USB]"));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, sb2, g_shell.colors.accent, SETK(12));
        g_settings_storage_ry = ry;
        ry += SETK(24);
        hs_fill_rect(rx, ry, w->width - SETK(180), 1, g_shell.colors.border);
        ry += SETK(8);
        /* V0.13.39: 注册表/文件关联管理 */
        extern int reg64_count(void);
        extern int file_assoc_count(void);
        char rb[80];
        strcpy(rb, hs_txt("注册表：", "Registry: "));
        hs_itoa(reg64_count(), rb + strlen(rb));
        strcpy(rb + strlen(rb), hs_txt("  [查看]", "  [View]"));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, rb, g_shell.colors.panel_fg, SETK(12));
        g_settings_reg_ry = ry;
        ry += SETK(24);
        char ab[80];
        strcpy(ab, hs_txt("文件关联：", "Associations: "));
        hs_itoa(file_assoc_count(), ab + strlen(ab));
        strcpy(ab + strlen(ab), hs_txt("  [查看]", "  [View]"));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, ab, g_shell.colors.panel_fg, SETK(12));
        g_settings_assoc_ry = ry;
    }
    else if (g_settings_page == HS_SETTINGS_PAGE_INPUT) {
        /* M3: 真正的输入法设置页。所有行都读写现有注册表/IME 状态。 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_INPUT_METHOD), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(32);
        {
            char line[80];
            strcpy(line, l10n64_ui(L10N_UI_INPUT_MODE));
            strcpy(line + strlen(line), l10n64_ui(hs_ime_mode() == HS_IME_MODE_ZH ?
                                                 L10N_UI_INPUT_MODE_ZH : L10N_UI_INPUT_MODE_EN));
            strcpy(line + strlen(line), hs_txt("  [点击]", "  [Click]"));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, line, g_shell.colors.panel_fg, SETK(12));
            g_settings_ime_mode_ry = ry;
            ry += SETK(28);
        }
        {
            char line[80];
            strcpy(line, l10n64_ui(L10N_UI_INPUT_CAND));
            hs_itoa(hs_ime_page_size(), line + strlen(line));
            strcpy(line + strlen(line), l10n64_ui(L10N_UI_INPUT_CAND_HINT));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, line, g_shell.colors.panel_fg, SETK(12));
            g_settings_ime_cand_ry = ry;
            ry += SETK(28);
        }
        {
            char line[80];
            strcpy(line, l10n64_ui(L10N_UI_INPUT_FREQ));
            strcpy(line + strlen(line), l10n64_ui(hs_ime_freq_enabled() ?
                                                 L10N_UI_ON : L10N_UI_OFF));
            strcpy(line + strlen(line), hs_txt("  [点击]", "  [Click]"));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, line, g_shell.colors.panel_fg, SETK(12));
            g_settings_ime_freq_ry = ry;
            ry += SETK(28);
        }
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_INPUT_SWITCH_KEY), g_shell.colors.panel_fg, SETK(11));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_INPUT_NOTE),
                           g_shell.colors.panel_fg, SETK(10));
    }
    else if (g_settings_page == 5) {
        /* V0.62: Accounts —— 用户账号与密码管理 */
        extern const char *auth64_user_name(void);
        extern int auth64_current_role(void);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_ACCOUNTS), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);
        {
            char line[64]; int q = 0;
            const char *u = auth64_user_name();
            if (!u || !*u) u = "hepu";
            const char *pre = hs_txt("用户：", "User: ");
            while (*pre && q < 60) line[q++] = *pre++;
            while (*u && q < 60) line[q++] = *u++;
            line[q] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, line, g_shell.colors.panel_fg, SETK(12));
            ry += SETK(22);
        }
        {
            int role = auth64_current_role();
            const char *rs = (role == 2) ? hs_txt("角色：开发者", "Role: Developer")
                            : ((role == 1) ? hs_txt("角色：普通", "Role: Normal")
                                           : hs_txt("角色：（无）", "Role: (none)"));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, rs, g_shell.colors.panel_fg, SETK(11));
            ry += SETK(26);
        }
        /* Change password 按钮 */
        {
            hs_fill_rounded_rect(rx, ry, SETK(150), SETK(28), SETK(6), g_shell.colors.accent);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx + SETK(12), ry + SETK(7), hs_txt("修改密码", "Change password"), 0x2B2930, SETK(11));
            g_acct_pw_btn_x = rx; g_acct_pw_btn_y = ry;
            ry += SETK(40);
        }
        /* 输入模式: 画出可编辑输入框, 已键入字符以掩码圆点回显,
         * 否则进入模式后界面没有任何可见反馈, 无法判断点击是否命中。 */
        if (g_acct_pw_mode) {
            int fh = SETK(28);
            hs_draw_rounded_rect(rx, ry, SETK(150), fh, SETK(6), g_shell.colors.border);
            if (g_acct_pw_len == 0) {
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   rx + SETK(12), ry + SETK(7), hs_txt("输入新密码", "Enter new password"),
                                   g_shell.colors.text_secondary, SETK(11));
            } else {
                for (int i = 0; i < g_acct_pw_len; i++) {
                    int dcx = rx + SETK(14) + i * SETK(12);
                    hs_fill_circle(dcx, ry + fh / 2, SETK(3), g_shell.colors.panel_fg);
                }
            }
            ry += SETK(36);
        }
        if (g_acct_pw_msg[0]) {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, ry, g_acct_pw_msg, g_shell.colors.text_secondary, SETK(10));
            ry += SETK(16);
        }
    } else if (g_settings_page == 4) {
        /* Display：分组式“屏幕”页骨架。
         * P0 只做结构/滚动，不引入下拉与真实模式切换；现有分辨率、缩放、
         * 屏保、阴影、光标交互全部保留，并跟随滚动偏移重算命中位置。 */
        int view_top = geom.ry;
        int view_bottom = w->y + w->height - SETK(16);
        int view_h = view_bottom - view_top;
        if (view_h < SETK(80)) view_h = SETK(80);
        int cw = geom.content_w - SETK(12);
        if (cw < SETK(200)) cw = SETK(200);
        int maxs = g_disp_content_h - view_h;
        if (maxs < 0) maxs = 0;
        if (g_disp_scroll > maxs) g_disp_scroll = maxs;
        if (g_disp_scroll < 0) g_disp_scroll = 0;
        g_disp_view_top = view_top;
        g_disp_view_bottom = view_bottom;
        int y = view_top - g_disp_scroll;

        hs_clip_set(rx, view_top, cw, view_h);

        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("屏幕", "Display"),
                           g_shell.colors.panel_fg, SETK(20));
        y += SETK(28);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y,
                           hs_txt("调整文字大小、分辨率与显示选项。",
                                  "Adjust text size, resolution and display options."),
                           g_shell.colors.text_secondary, SETK(10));
        y += SETK(20);
        hs_fill_rect(rx, y, cw, 1, g_shell.colors.border);
        y += SETK(14);

        /* 缩放与布局 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("缩放与布局", "Scale & layout"),
                           g_shell.colors.panel_fg, SETK(16));
        y += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y + SETK(7), hs_txt("界面缩放", "UI Scale"),
                           g_shell.colors.panel_fg, SETK(12));
        {
            int fw = SETK(HS_DISP_RES_W), fh = SETK(28);
            int fx = rx + cw - fw;
            g_disp_scale_btn_x = fx;
            g_disp_scale_btn_y = y;
            hs_fill_rounded_rect(fx, y, fw, fh, SETK(6), g_shell.colors.panel_bg);
            hs_draw_rounded_rect(fx, y, fw, fh, SETK(6),
                                 g_disp_scale_open ? g_shell.colors.accent
                                                   : g_shell.colors.border);
            char sb[16];
            int q = 0;
            itoa_hs(g_ui_scale_pct, sb);
            while (sb[q]) q++;
            sb[q] = '%'; sb[q + 1] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               fx + SETK(12), y + SETK(7), sb,
                               g_shell.colors.panel_fg, SETK(11));
            hs_disp_chevron(fx + fw - SETK(14), y + SETK(14),
                            g_disp_scale_open, g_shell.colors.text_secondary);
        }
        y += SETK(34);
        /* D3 口径：默认就是 100%，没有 EDID 物理尺寸就不自动放大 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y - SETK(6),
                           hs_txt("默认 100%；仅 DPI>200 时自动 150%。",
                                  "Default 100%; auto 150% only if DPI > 200."),
                           g_shell.colors.text_secondary, SETK(9));
        y += SETK(14);
        /* 4K 在 100% 下字会偏小；只提示，不替用户改缩放。 */
        if (g_ui_scale_pct == 100 &&
            g_shell.screen_width >= 3840 && g_shell.screen_height >= 2160) {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y - SETK(2),
                               hs_txt("4K 屏幕建议 150%，界面会更大。",
                                      "4K: 150% recommended for larger UI."),
                               g_shell.colors.accent, SETK(10));
            y += SETK(16);
        }

        /* 高级缩放设置：真正的展开/收纳，不是假链接 */
        {
            const char *adv = g_disp_adv_open
                ? hs_txt("高级缩放设置  ^", "Advanced scaling  ^")
                : hs_txt("高级缩放设置  v", "Advanced scaling  v");
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y + SETK(2), adv,
                               g_shell.colors.accent, SETK(10));
            g_disp_adv_link_y = y;
            g_disp_adv_link_h = SETK(18);
            y += SETK(20);
            if (g_disp_adv_open) {
                int ph = SETK(54);
                hs_fill_rounded_rect(rx, y, cw, ph, SETK(6), g_shell.colors.panel_bg);
                hs_draw_rounded_rect(rx, y, cw, ph, SETK(6), g_shell.colors.border);
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   rx + SETK(10), y + SETK(8),
                                   hs_txt("缩放由 UI DPI 决定；窗口变大只增加可用空间。",
                                          "Scaling follows UI DPI; larger windows add space only."),
                                   g_shell.colors.text_secondary, SETK(9));
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   rx + SETK(10), y + SETK(24),
                                   hs_txt("真实显示模式切换需要 EDID/CRTC 驱动。",
                                          "Real mode switching needs EDID/CRTC drivers."),
                                   g_shell.colors.text_secondary, SETK(9));
                y += ph + SETK(8);
            }
        }
        y += SETK(8);
        hs_fill_rect(rx, y, cw, 1, g_shell.colors.border);
        y += SETK(14);

        /* 显示器分辨率 */
        char cur[64];
        {
            char b1[16], b2[16];
            itoa_hs(g_shell.screen_width, b1);
            itoa_hs(g_shell.screen_height, b2);
            int q = 0;
            const char *pre = hs_txt("当前：", "Current: ");
            while (pre[q]) { cur[q] = pre[q]; q++; }
            int k = 0; while (b1[k]) cur[q++] = b1[k++];
            cur[q++] = ' '; cur[q++] = 'x'; cur[q++] = ' ';
            k = 0; while (b2[k]) cur[q++] = b2[k++];
            cur[q] = 0;
        }
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("显示器分辨率", "Display resolution"),
                           g_shell.colors.panel_fg, SETK(16));
        y += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, cur, g_shell.colors.accent, SETK(12));
        y += SETK(20);

        /* M70-5: EDID 摘要 —— 首选 timing + 物理尺寸 + DPI */
        {
            int wmm, hmm, pw, ph;
            char mon[120];
            int q = 0;
            const char *pre = hs_txt("显示器：首选 ", "Monitor preferred: ");
            while (pre[q]) { mon[q] = pre[q]; q++; }
            if (hs_edid_summary(&wmm, &hmm, &pw, &ph)) {
                char t[8];
                itoa_hs(pw, t); { int k2 = 0; while (t[k2] && q < 108) mon[q++] = t[k2++]; }
                mon[q++] = 'x';
                itoa_hs(ph, t); { int k2 = 0; while (t[k2] && q < 108) mon[q++] = t[k2++]; }
                mon[q++] = ' '; mon[q++] = ' ';
                itoa_hs(wmm, t); { int k2 = 0; while (t[k2] && q < 108) mon[q++] = t[k2++]; }
                mon[q++] = 'x';
                itoa_hs(hmm, t); { int k2 = 0; while (t[k2] && q < 108) mon[q++] = t[k2++]; }
                const char *mmu = "mm ";
                { int k2 = 0; while (mmu[k2] && q < 110) mon[q++] = mmu[k2++]; }
                int dpi = hs_edid_dpi();
                itoa_hs(dpi, t); { int k2 = 0; while (t[k2] && q < 112) mon[q++] = t[k2++]; }
                const char *du = " DPI";
                { int k2 = 0; while (du[k2] && q < 116) mon[q++] = du[k2++]; }
            } else {
                const char *na = hs_txt("未检测到 EDID（按 100% 显示）", "no EDID (100%)");
                int k2 = 0; while (na[k2] && q < 114) mon[q++] = na[k2++];
            }
            mon[q] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y, mon, g_shell.colors.panel_fg, SETK(11));
            y += SETK(18);
        }

        char modes[160];
        {
            int q = 0;
            if (g_disp_res_live) {
                const char *pre = hs_txt("运行时可用：", "Runtime: ");
                while (pre[q]) { modes[q] = pre[q]; q++; }
                for (int mi = 0; mi < 4 && q < 138; mi++) {
                    char t1[8], t2[8];
                    itoa_hs(g_disp_res_w[mi], t1); itoa_hs(g_disp_res_h[mi], t2);
                    int k1 = 0;
                    while (t1[k1] && q < 142) modes[q++] = t1[k1++];
                    modes[q++] = 'x';
                    k1 = 0;
                    while (t2[k1] && q < 146) modes[q++] = t2[k1++];
                    if (mi < 3) { modes[q++] = ','; modes[q++] = ' '; }
                }
            } else {
                volatile uint32_t *ml = (volatile uint32_t *)0x6100;
                uint32_t cnt = ml[0];
                if (cnt > 16) cnt = 0;
                const char *pre = hs_txt("固件支持：", "Firmware: ");
                while (pre[q]) { modes[q] = pre[q]; q++; }
                int shown = 0;
                uint32_t seen_w[4], seen_h[4];
                for (uint32_t mi = 0; mi < cnt && shown < 4 && q < 100; mi++) {
                    uint32_t mw = ml[1 + mi * 2], mh = ml[2 + mi * 2];
                    if (mw < 100 || mw > 6000 || mh < 100 || mh > 6000) continue;
                    int dup2 = 0;
                    for (int si = 0; si < shown; si++)
                        if (seen_w[si] == mw && seen_h[si] == mh) dup2 = 1;
                    if (dup2) continue;
                    seen_w[shown] = mw; seen_h[shown] = mh;
                    char t1[8], t2[8];
                    itoa_hs((int)mw, t1); itoa_hs((int)mh, t2);
                    int k1 = 0;
                    while (t1[k1] && q < 108) modes[q++] = t1[k1++];
                    modes[q++] = 'x';
                    k1 = 0;
                    while (t2[k1] && q < 112) modes[q++] = t2[k1++];
                    if (shown < 3) { modes[q++] = ','; modes[q++] = ' '; }
                    shown++;
                }
                if (shown == 0 && q < 112) {
                    const char *fb = hs_txt("（固件未提供模式表）",
                                            " (firmware list unavailable)");
                    int k2 = 0;
                    while (fb[k2] && q < 120) modes[q++] = fb[k2++];
                }
            }
            modes[q] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y, modes, g_shell.colors.text_secondary, SETK(10));
        }
        y += SETK(20);
        {
            char cur[48];
            int p2 = 0;
            char t1[8], t2[8], t3[8];
            int cur_bpp = 32;
#ifdef __x86_64__
            { extern int gfx64_present_bpp(void); cur_bpp = gfx64_present_bpp(); }
#endif
            itoa_hs(g_shell.screen_width, t1);
            itoa_hs(g_shell.screen_height, t2);
            itoa_hs(cur_bpp, t3);
            const char *pre2 = hs_txt("当前：", "Current: ");
            while (pre2[p2]) { cur[p2] = pre2[p2]; p2++; }
            int k3 = 0;
            while (t1[k3]) cur[p2++] = t1[k3++];
            cur[p2++] = 'x';
            k3 = 0;
            while (t2[k3]) cur[p2++] = t2[k3++];
            cur[p2++] = ' ';
            k3 = 0;
            while (t3[k3]) cur[p2++] = t3[k3++];
            cur[p2++] = 'b'; cur[p2++] = 'p'; cur[p2++] = 'p'; cur[p2] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y, cur, g_shell.colors.text_secondary, SETK(9));
        }
        y += SETK(18);

        g_disp_res_btn_x = rx;
        g_disp_res_btn_y = y;
        for (int ri = 0; ri < 4; ri++) {
            int col = ri % 2, row = ri / 2;
            int bx = rx + col * SETK(HS_DISP_RES_GAPX);
            int by2 = y + row * SETK(HS_DISP_RES_GAPY);
            int on = (g_disp_res_w[ri] == g_shell.screen_width &&
                      g_disp_res_h[ri] == g_shell.screen_height);
            char rl[16];
            int q = 0, t4 = 0;
            char t3[8];
            hs_fill_rounded_rect(bx, by2, SETK(HS_DISP_RES_W), SETK(26), SETK(6),
                                 on ? g_shell.colors.accent : g_shell.colors.panel_bg);
            itoa_hs(g_disp_res_w[ri], rl);
            while (rl[q]) q++;
            rl[q++] = 'x';
            itoa_hs(g_disp_res_h[ri], t3);
            while (t3[t4] && q < 15) rl[q++] = t3[t4++];
            rl[q] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               bx + SETK(12), by2 + SETK(7), rl,
                               on ? hs_on_accent() : g_shell.colors.panel_fg, SETK(10));
            if (on) {
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   bx + SETK(92), by2 + SETK(9),
                                   hs_txt("当前", "Current"),
                                   hs_on_accent(), SETK(8));
            }
        }
        y += SETK(HS_DISP_RES_GAPY + 26) + SETK(6);
        /* M70-5c: legacy 保存的 LBA32 请求可视化 + 清除，避免它无声地
         * 一直压过 EDID 首选。只有真读到 HPDM 扇区才显示。 */
        g_disp_req_btn_x = 0; g_disp_req_btn_y = 0; g_disp_req_src = 0;
#ifdef __x86_64__
        {
            extern int hs_boot_req_read(int *w, int *h);
            int sw = 0, sh = 0, src = 0;
            if (hs_boot_req_read(&sw, &sh) == 0) src = 1;
            else if (hs_display_cfg_req_read(&sw, &sh) == 0) src = 2;
            if (src) {
                char sl[40]; int q = 0, t = 0;
                const char *pre = "Saved request: ";
                while (pre[q] && q < 30) { sl[q] = pre[q]; q++; }
                char nb[8]; int nu = 0;
                itoa_hs(sw, nb); while (nb[nu] && q < 36) sl[q++] = nb[nu++];
                sl[q++] = 'x';
                itoa_hs(sh, nb); nu = 0; while (nb[nu] && q < 39) sl[q++] = nb[nu++];
                sl[q] = 0;
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   rx, y + SETK(5), sl,
                                   g_shell.colors.text_secondary, SETK(9));
                int bw2 = SETK(72), bh2 = SETK(22);
                int bx2 = rx + cw - bw2;
                hs_fill_rounded_rect(bx2, y, bw2, bh2, SETK(5),
                                     g_shell.colors.panel_bg);
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   bx2 + SETK(9), y + SETK(5),
                                   hs_txt("清除", "Clear"),
                                   g_shell.colors.panel_fg, SETK(9));
                g_disp_req_btn_x = bx2; g_disp_req_btn_y = y;
                g_disp_req_src = src;
                y += SETK(28);
            }
        }
#endif
        /* 点过之后优先显示结果（"已保存，重启生效" / "立即切换成功"），
         * 没点过才显示这条能力说明。 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y,
                           g_disp_msg[0] ? g_disp_msg
                               : (g_disp_res_live
                                   ? hs_txt("立即切换（Bochs VBE）。",
                                            "Applies now (Bochs VBE).")
                                   : hs_txt("重启后生效；当前没有运行时模式切换。",
                                            "Reboot to apply; no runtime switch.")),
                           g_shell.colors.text_secondary, SETK(9));
        y += SETK(22);
        hs_fill_rect(rx, y, cw, 1, g_shell.colors.border);
        y += SETK(14);

        /* 显示方向 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("显示方向", "Display orientation"),
                           g_shell.colors.panel_fg, SETK(16));
        y += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("横向（固定）", "Landscape (fixed)"),
                           g_shell.colors.panel_fg, SETK(12));
        y += SETK(20);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y,
                           hs_txt("旋转需要 CRTC 驱动，当前未接入。",
                                  "Rotation needs a CRTC driver; not wired yet."),
                           g_shell.colors.text_secondary, SETK(9));
        y += SETK(22);
        hs_fill_rect(rx, y, cw, 1, g_shell.colors.border);
        y += SETK(14);

        /* 显示选项 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y, hs_txt("显示选项", "Display options"),
                           g_shell.colors.panel_fg, SETK(16));
        y += SETK(24);

        /* 屏保：标签 + 右侧按钮，保持原有点击语义 */
        {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y + SETK(5), hs_txt("屏幕保护", "Screensaver"),
                               g_shell.colors.panel_fg, SETK(12));
            const char *sv = hs_txt("关闭", "Off");
            if (g_screensaver_min == 1) sv = hs_txt("1 分钟", "1 min");
            else if (g_screensaver_min == 5) sv = hs_txt("5 分钟", "5 min");
            else if (g_screensaver_min == 10) sv = hs_txt("10 分钟", "10 min");
            int bx = rx + cw - SETK(HS_DISP_RES_W);
            hs_fill_rounded_rect(bx, y, SETK(HS_DISP_RES_W), SETK(24), SETK(6),
                                 g_screensaver_min ? g_shell.colors.accent : g_shell.colors.panel_bg);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               bx + SETK(10), y + SETK(6), sv,
                               g_screensaver_min ? hs_on_accent() : g_shell.colors.panel_fg, SETK(10));
            g_disp_ss_btn_x = bx;
            g_disp_ss_btn_y = y;
            y += SETK(32);
        }

        /* 窗口阴影：真实 toggle，不再用 “On/Off” 纯文本冒充开关 */
        {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y + SETK(3), hs_txt("窗口阴影", "Window Shadows"),
                               g_shell.colors.panel_fg, SETK(12));
            const char *sv = g_shell.ui.window_shadow ? hs_txt("开", "On")
                                                      : hs_txt("关", "Off");
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx + cw - SETK(96), y + SETK(4), sv,
                               g_shell.ui.window_shadow ? g_shell.colors.accent
                                                        : g_shell.colors.text_secondary,
                               SETK(9));
            hs_disp_switch(w, rx + cw - SETK(38), y - SETK(2),
                           g_shell.ui.window_shadow);
            g_disp_shadow_y = y;
            y += SETK(28);
        }

        /* 光标主题：同一个 toggle 控件，状态写回 cursor64_set_theme */
        {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y + SETK(3), hs_txt("光标主题", "Cursor Theme"),
                               g_shell.colors.panel_fg, SETK(12));
            const char *cv = g_shell.ui.cursor_theme ? hs_txt("现代", "Modern")
                                                     : hs_txt("经典", "Classic");
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx + cw - SETK(96), y + SETK(4), cv,
                               g_shell.ui.cursor_theme ? g_shell.colors.accent
                                                       : g_shell.colors.text_secondary,
                               SETK(9));
            hs_disp_switch(w, rx + cw - SETK(38), y - SETK(2),
                           g_shell.ui.cursor_theme);
            g_disp_cursor_y = y;
            y += SETK(28);
        }

        /* 刷新率：只读，避免把固件能力说成可调 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, y,
                           hs_txt("刷新率：由固件控制（尚无 EDID/CRTC 驱动）",
                                  "Refresh rate: firmware-controlled (no EDID/CRTC driver)"),
                           g_shell.colors.panel_fg, SETK(11));
        y += SETK(24);

        if (g_disp_msg[0]) {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               rx, y, g_disp_msg,
                               g_shell.colors.text_secondary, SETK(10));
            y += SETK(18);
        }
        y += SETK(16);

        g_disp_content_h = y - view_top + g_disp_scroll;
        maxs = g_disp_content_h - view_h;
        if (maxs < 0) maxs = 0;
        if (g_disp_scroll > maxs) g_disp_scroll = maxs;
        hs_clip_set(w->x, w->y, w->width, w->height);
        if (maxs > 0) {
            hs_scrollbar_draw(w->x + w->width - SETK(8), view_top, view_h,
                              g_disp_scroll, maxs);
        }

        /* 下拉弹层最后画：必须覆盖内容/滚动条，但仍由窗口裁剪。 */
        if (g_disp_scale_open) {
            hs_disp_scale_geom_t dg;
            hs_disp_scale_geom(w, &dg);
            int total = dg.pad * 2 + dg.item_h * dg.count;
            hs_fill_rounded_rect(dg.popup_x, dg.popup_y, dg.popup_w, total,
                                 SETK(6), g_shell.colors.panel_bg);
            hs_draw_rounded_rect(dg.popup_x, dg.popup_y, dg.popup_w, total,
                                 SETK(6), g_shell.colors.accent);
            int cur = hs_disp_scale_index();
            for (int i = 0; i < dg.count; i++) {
                int iy = dg.popup_y + dg.pad + i * dg.item_h;
                int hot = (i == g_disp_scale_hover);
                if (hot) {
                    hs_fill_rounded_rect(dg.popup_x + SETK(3), iy + SETK(2),
                                         dg.popup_w - SETK(6), dg.item_h - SETK(4),
                                         SETK(4), g_shell.colors.accent);
                }
                char lab[16];
                int q = 0;
                itoa_hs(g_disp_scale_pcts[i], lab);
                while (lab[q]) q++;
                lab[q] = '%'; lab[q + 1] = 0;
                font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                                   dg.popup_x + SETK(12), iy + SETK(7), lab,
                                   hot ? hs_on_accent() : g_shell.colors.panel_fg,
                                   SETK(11));
                if (i == cur) {
                    hs_fill_circle(dg.popup_x + dg.popup_w - SETK(14),
                                   iy + dg.item_h / 2, SETK(3),
                                   hot ? hs_on_accent() : g_shell.colors.accent);
                }
            }
        }
    } else if (g_settings_page == HS_SETTINGS_PAGE_BATTERY) {
        /* 电池和电源计划 —— 数字全部来自 hs_status / firmware_info。
         * 读不到可信电量就画 "—" 并写明原因: 不填占位百分比, 也不把
         * DECLARED 当成 100% 或 0%。 */
        int state = g_shell.status.battery_state;
#ifdef __x86_64__
        extern const fi_info_t *fi_get(void);
        const fi_info_t *fi = fi_get();
#endif

        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, hs_txt("电池和电源计划", "Battery & Power Plan"),
                           g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);

#define HS_BAT_ROW(lab, val)                                                     \
        do {                                                                     \
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,  \
                               rx, ry, (lab), g_shell.colors.panel_fg,           \
                               SETK(11));                                        \
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,  \
                               rx + SETK(120), ry, (val),                        \
                               g_shell.colors.panel_fg, SETK(11));               \
            ry += SETK(24);                                                      \
        } while (0)

        /* 状态: 直接对应 ACPI 探测结果, 不掺机型判断 */
        {
            const char *sv;
            if (state == HS_BATTERY_VALID)
                sv = hs_txt("正常（读到可信电量）", "OK (credible reading)");
            else if (state == HS_BATTERY_DECLARED)
                sv = hs_txt("固件声明有电池，电量未读取", "Declared; no reading yet");
            else if (state == HS_BATTERY_ABSENT)
                sv = hs_txt("未检测到电池", "No battery detected");
            else
                sv = hs_txt("未知（ACPI 表未取到）", "Unknown (no ACPI tables)");
            HS_BAT_ROW(hs_txt("状态", "Status"), sv);
        }
        /* 剩余电量: 只有 VALID 有值 */
        {
            char pb[8];
            const char *pv = "--";
            if (state == HS_BATTERY_VALID) {
                int p = g_shell.status.battery_percent;
                if (p < 0) p = 0;
                if (p > 100) p = 100;
                int q = 0;
                if (p >= 100) { pb[q++] = '1'; pb[q++] = '0'; pb[q++] = '0'; }
                else {
                    if (p >= 10) pb[q++] = (char)('0' + p / 10);
                    pb[q++] = (char)('0' + p % 10);
                }
                pb[q++] = '%'; pb[q] = 0;
                pv = pb;
            }
            HS_BAT_ROW(hs_txt("剩余电量", "Remaining"), pv);
        }
        /* 充电: VALID 才谈得上 */
        {
            const char *cv = "--";
            if (state == HS_BATTERY_VALID)
                cv = g_shell.status.battery_charging ? hs_txt("是", "Yes") : hs_txt("否", "No");
            HS_BAT_ROW(hs_txt("充电中", "Charging"), cv);
        }
        /* 健康度: full/design，只在固件两个值都可信时给百分比 */
        {
            char hb[8];
            const char *hv = "--";
            if (state == HS_BATTERY_VALID && g_shell.status.battery_health >= 0 &&
                g_shell.status.battery_health <= 100) {
                int q = 0, h = g_shell.status.battery_health;
                if (h >= 100) { hb[q++] = '1'; hb[q++] = '0'; hb[q++] = '0'; }
                else {
                    if (h >= 10) hb[q++] = (char)('0' + h / 10);
                    hb[q++] = (char)('0' + h % 10);
                }
                hb[q++] = '%'; hb[q] = 0;
                hv = hb;
            }
            HS_BAT_ROW(hs_txt("健康度（满充/设计）", "Health (full/design)"), hv);
        }
        /* 时间: 放电看剩余，充电看充满；速率 0 就 --，不按容量瞎算 */
        {
            int mins = g_shell.status.battery_charging
                       ? g_shell.status.battery_minutes_full
                       : g_shell.status.battery_minutes;
            char tb[16];
            const char *tv = "--";
            if (state == HS_BATTERY_VALID) {
                hs_bat_hm(mins, tb, (int)sizeof(tb));
                tv = tb;
            }
            HS_BAT_ROW(g_shell.status.battery_charging
                       ? hs_txt("预计充满", "Time to full")
                       : hs_txt("预计可用", "Time to empty"), tv);
        }
        /* 交流适配器: ACPI0003._PSR 优先; 没有 _PSR 才退回声明/充电推断 */
        {
            const char *av;
#ifdef __x86_64__
            if (g_shell.status.ac_known)
                av = g_shell.status.ac_online ? hs_txt("在线（_PSR=1）", "Online (_PSR=1)")
                                              : hs_txt("离线（_PSR=0）", "Offline (_PSR=0)");
            else if (g_shell.status.ac_present)
                av = hs_txt("已声明（ACPI0003，_PSR 未读到）", "Declared (ACPI0003, _PSR unread)");
            else if (fi && fi->ac_declared) av = hs_txt("已声明（ACPI0003）", "Declared (ACPI0003)");
            else if (fi && fi->acpi_ok && state == HS_BATTERY_VALID && g_shell.status.battery_charging)
                av = hs_txt("未声明（_BST 报充电中）", "Not declared (_BST charging)");
            else if (fi && fi->acpi_ok) av = hs_txt("未声明", "Not declared");
            else av = hs_txt("未探测", "Not probed");
#else
            av = hs_txt("未探测（32 位无固件探测）", "Not probed (no firmware probe in 32-bit)");
#endif
            HS_BAT_ROW(hs_txt("交流适配器", "AC adapter"), av);
        }
        /* 外形: 只作提示, 明确写上不参与电池判定 */
        {
            const char *fv = hs_txt("未知", "Unknown");
#ifdef __x86_64__
            if (fi) {
                switch (fi->form_factor) {
                    case FI_FORM_DESKTOP: fv = hs_txt("台式机", "Desktop"); break;
                    case FI_FORM_LAPTOP:  fv = hs_txt("笔记本", "Laptop"); break;
                    case FI_FORM_TABLET:  fv = hs_txt("平板", "Tablet"); break;
                    case FI_FORM_OTHER:   fv = hs_txt("其他", "Other"); break;
                    default:              fv = hs_txt("未知", "Unknown"); break;
                }
            }
#endif
            HS_BAT_ROW(hs_txt("外形（仅提示）", "Chassis hint"), fv);
        }
        HS_BAT_ROW(hs_txt("电源计划", "Power plan"),
                   hs_txt("均衡（固定）", "Balanced (fixed)"));
#undef HS_BAT_ROW

        ry += SETK(6);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry,
                           hs_txt("电量来自 ACPI _BST/_BIF（M2 最小 AML）",
                                  "Capacity from ACPI _BST/_BIF (M2 mini AML)"),
                           g_shell.colors.panel_fg, SETK(10));
        ry += SETK(16);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry,
                           hs_txt("电池是否存在由 ACPI PNP0C0A 决定", "Presence comes from ACPI PNP0C0A"),
                           g_shell.colors.panel_fg, SETK(10));
    } else {
        /* About */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_SET_ABOUT), g_shell.colors.panel_fg, SETK(16));
        ry += SETK(30);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
#ifdef __i386__
                           rx, ry, hs_txt("自主开发的 32 位操作系统", "A self-developed 32-bit OS"),
#else
                           rx, ry, hs_txt("自主开发的 64 位操作系统", "A self-developed 64-bit OS"),
#endif
                           g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, hs_txt("灵感来自 Quickshell", "Inspired by Quickshell"),
                           g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, hs_txt("赫普桌面环境", "Hepu Desktop Environment"),
                           g_shell.colors.panel_fg, SETK(12));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, "(c) 2026 Hepu OS Project", g_shell.colors.accent, SETK(12));

        /* M4: 12/16/24/36 四档中文字体样张。新 UI 引入的汉字必须在
         * TTF 子集或 cjk16 点阵中至少命中一个，避免出现空白字。 */
        ry += SETK(12);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, l10n64_ui(L10N_UI_FONT_SPECIMEN),
                           g_shell.colors.panel_fg, SETK(11));
        ry += SETK(18);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, "赫普操作系统", g_shell.colors.panel_fg, SETK(12));
        ry += SETK(18);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, "赫普操作系统", g_shell.colors.panel_fg, SETK(16));
        ry += SETK(24);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, "赫普操作系统", g_shell.colors.accent, SETK(24));
        ry += SETK(32);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           rx, ry, "赫普操作系统", g_shell.colors.panel_fg, SETK(36));
    }

    /* COMPACT 抽屉必须最后画，盖住内容；关闭时不占布局。 */
    if (geom.compact && g_settings_nav_open) {
        int dx, dy, dw, ih, gap;
        hs_settings_drawer_geom(w, &dx, &dy, &dw, &ih, &gap);
        int dh = g_nav_count * ih + (g_nav_count - 1) * gap + hs_s(8);
        hs_fill_rounded_rect(dx, dy, dw, dh, SETK(8), g_shell.colors.panel_bg);
        hs_draw_rounded_rect(dx, dy, dw, dh, SETK(8), g_shell.colors.border);
        hs_settings_nav_layout(dx + SETK(4), dy + SETK(4), dw - SETK(8), ih, gap);
    }
}
#undef SETK

/* 下拉打开时接管键盘：Esc 关闭，上下选，Enter 应用。
 * 返回 1 表示已消费，避免按键继续落到应用/终端。 */
int hpdesk_settings_display_key(int key)
{
    if (g_settings_page != 4 || !g_disp_scale_open) return 0;
    hs_window_t *w = g_nav_win;
    if (!w || !w->visible || !w->focus ||
        w->render != hs_settings_window_render) return 0;
    if (key == 27) {                         /* Esc */
        g_disp_scale_open = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    if (key == 0x90 || key == 0x48) {        /* Up (USB/PS2 归一码) */
        if (g_disp_scale_hover > 0) g_disp_scale_hover--;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    if (key == 0x91 || key == 0x50) {        /* Down (USB/PS2 归一码) */
        if (g_disp_scale_hover < 3) g_disp_scale_hover++;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    if (key == 13 || key == '\n' || key == 0x1C) {
        hs_disp_apply_scale(g_disp_scale_pcts[g_disp_scale_hover]);
        return 1;
    }
    return 1;                                /* 模态：其余键不穿透 */
}

/* 打开 Settings 并切到指定页。
 * 不能走 hpdesk_handle_pending_app(HS_APP_SETTINGS): 那条路径对"已可见"的
 * Settings 不会复用, 会再建一个窗口 —— 从电池面板的入口点一次就多一个 Settings。
 * 这里自己扫窗口表, 已存在就恢复/前置, 不存在才新建。 */
static void hs_settings_show_page(int page)
{
    if (page < 0 || page >= HS_SETTINGS_NAV_COUNT) page = HS_SETTINGS_NAV_COUNT - 1;
    g_settings_page = page;
    g_disp_scale_open = 0;
    g_disp_adv_open = 0;

    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        if (w->render != hs_settings_window_render) continue;
        if (w->state == HS_WINDOW_STATE_MINIMIZED) w->state = HS_WINDOW_STATE_NORMAL;
        hs_window_focus(w);
        hpdesk_mark_dirty();
        return;
    }

    hs_window_t *nw = hs_window_create_app(HS_APP_SETTINGS, "Settings");
    if (nw) {
        nw->render = hs_settings_window_render;
        hs_window_focus(nw);
    }
    hpdesk_mark_dirty();
}

/* ============================================================================
 * 工作区
 * ========================================================================== */

void hpdesk_switch_workspace(int ws)
{
    if (ws < 0 || ws >= HS_MAX_WORKSPACES) return;
    if (!hpdesk_owner_guard("workspace")) return;
    g_shell.current_workspace = ws;
    hs_window_tile();
}

/* ============================================================================
 * 应用注册
 * ========================================================================== */

void hpdesk_add_app(const char *name, const char *command, const char *icon)
{
    if (g_shell.app_count >= HS_MAX_APPS) return;
    hs_app_t *app = &g_shell.apps[g_shell.app_count];
    strcpy_hs(app->name, name);
    strcpy_hs(app->command, command);
    strcpy_hs(app->icon, icon);
    g_shell.app_count++;
}

/* ============================================================================
 * I2: 外部应用注册 (/data/apps/registry.tsv -> 启动器/侧栏)
 * 内置应用仍固定在前 g_builtin_app_count 项; registry 行追加在其后.
 * ========================================================================== */
#define HS_MAX_EXT_APPS 16
#define HS_REG_MAX_BYTES 8192
typedef struct {
    char app_id[32];
    char entry[160];
    char runtime[24];
} hs_ext_app_t;

static hs_ext_app_t g_ext_apps[HS_MAX_EXT_APPS];
static int g_ext_app_count = 0;
static int g_builtin_app_count = 0;
static int g_registry_ready = 0;
static char g_ext_reg_buf[HS_REG_MAX_BYTES];
static char g_pending_ext_id[32];
static int g_launch_req_pending = 0;
static char g_launch_req_id[32];
static char g_launch_req_entry[160];
static char g_launch_req_runtime[24];

/* UTF-8 安全截断复制: 不把一个多字节字符切成半截 */
static void hs_copy_trunc(char *dst, int cap, const char *src)
{
    if (!dst || cap <= 0) return;
    if (!src) { dst[0] = 0; return; }
    int n = 0;
    while (src[n] && n < cap - 1) n++;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    for (int i = 0; i < n; i++) dst[i] = src[i];
    dst[n] = 0;
}

static int hs_id_len(const char *s)
{
    int n = 0; if (!s) return 0; while (s[n]) n++; return n;
}

static int hs_app_id_safe(const char *s)
{
    int n = hs_id_len(s);
    if (n < 1 || n >= 32) return 0;
    if (!((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= '0' && s[0] <= '9'))) return 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}

void hpdesk_registry_reload(void)
{
    if (!g_registry_ready || g_builtin_app_count <= 0) return;
#ifdef __x86_64__
    if (g_shell.app_count > g_builtin_app_count)
        g_shell.app_count = g_builtin_app_count;
    g_ext_app_count = 0;
    if (g_shell.selected_app >= g_shell.app_count) g_shell.selected_app = 0;

    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    int n = ext2_64_read_file("/data/apps/registry.tsv",
                              (uint8_t *)g_ext_reg_buf, sizeof(g_ext_reg_buf) - 1);
    if (n <= 0) {
        vga_puts("[DESKTOP] external apps: registry absent/empty\n");
        return;
    }
    g_ext_reg_buf[n] = 0;
    int pos = 0;
    while (pos < n) {
        int end = pos;
        while (end < n && g_ext_reg_buf[end] != '\n') end++;
        g_ext_reg_buf[end] = 0;
        if (end > pos && g_ext_reg_buf[end - 1] == '\r') g_ext_reg_buf[end - 1] = 0;
        char *line = &g_ext_reg_buf[pos];
        pos = end + 1;
        if (!line[0] || line[0] == '#') continue;

        /* 8 列: app_id name category runtime session entry icon min_memory_mb */
        char *f[8];
        int nf = 0;
        f[nf++] = line;
        for (char *q = line; *q && nf < 8; q++) {
            if (*q == '\t') { *q = 0; f[nf++] = q + 1; }
        }
        if (nf < 6) continue;
        char *app_id = f[0], *name = f[1], *category = f[2];
        char *runtime = f[3], *entry = f[5];
        if (!hs_app_id_safe(app_id) || !entry || entry[0] != '/') continue;
        int elen = hs_id_len(entry), rlen = hs_id_len(runtime);
        if (elen < 2 || elen >= 160 || rlen < 1 || rlen >= 24) continue;
        if (g_shell.app_count >= HS_MAX_APPS || g_ext_app_count >= HS_MAX_EXT_APPS) break;
        int dup = 0;
        for (int e = 0; e < g_ext_app_count; e++) {
            if (strcmp(g_ext_apps[e].app_id, app_id) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        const char *icon = "[A]";
        if (strcmp(category, "game") == 0) icon = "[G]";
        else if (strcmp(category, "tool") == 0) icon = "[T]";
        char nbuf[32];
        hs_copy_trunc(nbuf, sizeof(nbuf), (name && name[0]) ? name : app_id);
        int before = g_shell.app_count;
        hpdesk_add_app(nbuf, app_id, icon);
        if (g_shell.app_count != before + 1) break;
        hs_ext_app_t *ex = &g_ext_apps[g_ext_app_count];
        hs_copy_trunc(ex->app_id, sizeof(ex->app_id), app_id);
        hs_copy_trunc(ex->entry, sizeof(ex->entry), entry);
        hs_copy_trunc(ex->runtime, sizeof(ex->runtime), runtime);
        g_ext_app_count++;
        vga_puts("[DESKTOP] ext app ");
        vga_puts(ex->app_id);
        vga_puts(" name=");
        vga_puts(nbuf);
        vga_puts(" runtime=");
        vga_puts(ex->runtime);
        vga_puts("\n");
    }
    vga_puts("[DESKTOP] external apps registered=");
    { char nb[8]; int k = 0, t = g_ext_app_count;
      if (t == 0) nb[k++] = '0';
      while (t > 0 && k < 7) { nb[k++] = (char)('0' + t % 10); t /= 10; }
      for (int i = 0; i < k / 2; i++) { char c = nb[i]; nb[i] = nb[k-1-i]; nb[k-1-i] = c; }
      nb[k] = 0; vga_puts(nb); }
    vga_puts("\n");
#else
    (void)g_ext_app_count;
#endif
}

int hpdesk_take_external_launch(char *app_id, int app_id_cap,
                                char *entry, int entry_cap,
                                char *runtime, int runtime_cap)
{
    if (!g_launch_req_pending) return 0;
    g_launch_req_pending = 0;
    hs_copy_trunc(app_id, app_id_cap, g_launch_req_id);
    hs_copy_trunc(entry, entry_cap, g_launch_req_entry);
    hs_copy_trunc(runtime, runtime_cap, g_launch_req_runtime);
    return 1;
}

/* 桌面进入全屏外部会话前: 关闭启动器/清待启动请求, 画面标脏待返回重绘 */
void hpdesk_external_session_begin(void)
{
    g_shell.launcher_visible = 0;
    g_pending_app = 0;
    g_launch_req_pending = 0;
    hpdesk_mark_dirty();
}

/* 外部会话退出后: 重新读 registry (期间可能 hepkg 安装/卸载), 强制全屏重绘 */
void hpdesk_external_session_end(void)
{
    g_shell.launcher_visible = 0;
    g_pending_app = 0;
    g_pending_ext_id[0] = 0;
    g_launch_req_pending = 0;
    hpdesk_registry_reload();
    hpdesk_mark_dirty();
    g_hpdesk_trace_frames = 3;
}

/* 内置应用 command -> HS_APP_* 统一映射 (替代启动器/侧栏各自的硬编码表) */
static int hs_app_internal_id(const hs_app_t *a)
{
    const char *c = a ? a->command : "";
    if (strcmp(c, "terminal") == 0) return HS_APP_TERMINAL;
    if (strcmp(c, "files") == 0) return HS_APP_FILES;
    if (strcmp(c, "browser") == 0) return HS_APP_BROWSER;
    if (strcmp(c, "settings") == 0) return HS_APP_SETTINGS;
    if (strcmp(c, "editor") == 0) return HS_APP_EDITOR;
    if (strcmp(c, "calc") == 0) return HS_APP_CALCULATOR;
    if (strcmp(c, "notes") == 0) return HS_APP_NOTES;
    if (strcmp(c, "taskmgr") == 0) return HS_APP_TASK;
    if (strcmp(c, "devmgr") == 0) return HS_APP_DEVMGR;
    if (strcmp(c, "diskmgr") == 0) return HS_APP_DISKMGR;
    if (strcmp(c, "logview") == 0) return HS_APP_LOGVIEW;
    return HS_APP_ABOUT;  /* store / about 保持旧行为: 打开 About 占位 */
}

/* 启动器/侧栏共用: 选中的网格项 -> 内置应用窗口或外部应用会话 */
static void hs_launch_app_index(int idx)
{
    if (idx < 0 || idx >= g_shell.app_count) return;
    vga_puts("[Launcher] Starting: ");
    vga_puts(g_shell.apps[idx].name);
    vga_puts("\n");
    if (idx < g_builtin_app_count) {
        g_pending_app = hs_app_internal_id(&g_shell.apps[idx]);
        return;
    }
    int e = idx - g_builtin_app_count;
    if (e < 0 || e >= g_ext_app_count) return;
    hs_copy_trunc(g_pending_ext_id, sizeof(g_pending_ext_id), g_ext_apps[e].app_id);
    g_pending_app = HS_APP_GAME;
}

/* ============================================================================
 * 面板注册表：配置驱动的模块化面板系统
 * ========================================================================== */

/* 前向声明渲染函数 */
static int g_power_menu_open = 0;  /* V0.62: 顶栏电源按钮弹出的菜单（注销/重启/关机） */
static int g_battery_panel_open = 0; /* 顶栏电池图标展开的电量面板 */
static void hs_top_bar_render(void);
static int hs_text_width(const char *s, int size);
static void hs_poweroff_begin(void);   /* 关机动画入口, 定义在帧循环前 */
static const char *hs_app_display_name(const char *name);
static void hs_dock_render(void);
static void hs_sidebar_render(void);
static void hs_control_center_render(void);
void hs_cc_shadow_paint(void);
void hs_sh_paint(int slot, int x, int y, int w, int h, int rc, int div);
static void hs_desktop_clock_render(void);
static void hs_weather_widget_render(void);
static void hs_dynamic_island_render(void);

void hs_panel_registry_init(void)
{
    g_shell.panel_registry[HS_PANEL_TOP_BAR].name = "top_bar";
    g_shell.panel_registry[HS_PANEL_TOP_BAR].enabled = 1;
    g_shell.panel_registry[HS_PANEL_TOP_BAR].render = hs_top_bar_render;

    g_shell.panel_registry[HS_PANEL_DOCK].name = "dock";
    g_shell.panel_registry[HS_PANEL_DOCK].enabled = 1;
    g_shell.panel_registry[HS_PANEL_DOCK].render = hs_dock_render;

    g_shell.panel_registry[HS_PANEL_SIDEBAR].name = "sidebar";
    g_shell.panel_registry[HS_PANEL_SIDEBAR].enabled = 1;
    g_shell.panel_registry[HS_PANEL_SIDEBAR].render = hs_sidebar_render;

    g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].name = "control_center";
    g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].enabled = 1;
    g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].render = hs_control_center_render;

    g_shell.panel_registry[HS_PANEL_DESKTOP_CLOCK].name = "desktop_clock";
    g_shell.panel_registry[HS_PANEL_DESKTOP_CLOCK].enabled = 1;
    g_shell.panel_registry[HS_PANEL_DESKTOP_CLOCK].render = hs_desktop_clock_render;

    g_shell.panel_registry[HS_PANEL_WEATHER].name = "weather";
    g_shell.panel_registry[HS_PANEL_WEATHER].enabled = 1;
    g_shell.panel_registry[HS_PANEL_WEATHER].render = hs_weather_widget_render;

    g_shell.panel_registry[HS_PANEL_DYNAMIC_ISLAND].name = "dynamic_island";
    g_shell.panel_registry[HS_PANEL_DYNAMIC_ISLAND].enabled = 1;
    g_shell.panel_registry[HS_PANEL_DYNAMIC_ISLAND].render = hs_dynamic_island_render;
}

int hs_panel_set_enabled(const char *name, int enabled)
{
    for (int i = 0; i < HS_PANEL_COUNT; i++) {
        if (str_cmp(g_shell.panel_registry[i].name, name) == 0) {
            g_shell.panel_registry[i].enabled = enabled ? 1 : 0;
            return 0;
        }
    }
    return -1;
}

int hs_panel_is_enabled(const char *name)
{
    for (int i = 0; i < HS_PANEL_COUNT; i++) {
        if (str_cmp(g_shell.panel_registry[i].name, name) == 0) {
            return g_shell.panel_registry[i].enabled;
        }
    }
    return 0;
}

/* 灵动岛矩形: 绘制、阴影和面板包围盒必须共用这一处。
 * 旧实现 render 按顶栏居中算 y，panel_bounds 却读 config 的 island_y，
 * 两者在 150% 下相差十几像素，胶囊层会被静默裁掉一边。 */
static void hs_island_rect(int *ox, int *oy, int *ow, int *oh)
{
    int ww = hs_sx(g_shell.ui.island_width);
    int hh = hs_sy(g_shell.ui.island_height);
    int e = hs_ease_out_cubic(g_island_t);
    int tw = hs_sx(360), th = hs_sy(120);
    int w = ww + (tw - ww) * e / 100;
    int h = hh + (th - hh) * e / 100;
    int x = (g_shell.screen_width - w) / 2;
    int bar_top = hs_sy(8);
    int bar_h = hs_sy(g_shell.ui.bar_height);
    int y = bar_top + (bar_h - h) / 2;
    if (y < bar_top) y = bar_top;
    int max_h = g_shell.screen_height - y - hs_sy(8);
    if (max_h > 0 && h > max_h) h = max_h;
    *ox = x; *oy = y; *ow = w; *oh = h;
}

/* V0.59.17 面板包围盒: 局部脏区帧只重画与脏区相交的面板。
 * 矩形一律取"比实际绘制区域略大"的保守值 —— 多画一像素只是浪费, 少画就是残影。 */
static int hs_panel_bounds(int idx, int *ox, int *oy, int *ow, int *oh)
{
    int sw = g_shell.screen_width, sh = g_shell.screen_height;
    switch (idx) {
    case HS_PANEL_TOP_BAR:
        *ox = 0; *oy = 0;
        *ow = sw; *oh = hs_sy(8) + hs_sy(g_shell.ui.bar_height) + hs_sy(16);
        /* 电源菜单弹在顶栏下方, 三层高; 顶栏层若仍按常态高度分配,
         * 超出层 surface 的两行(Reboot/Shut down)会被静默裁掉。
         * 仅在菜单打开时条件化放大本层包围盒, 常态几何不变。 */
        if (g_power_menu_open) {
            int bar_top = hs_sy(8);
            int bar_h = hs_sy(g_shell.ui.bar_height);
            int mh = hs_sy(34);
            int menu_bottom = bar_top + bar_h + hs_sy(4) - hs_sy(4) + mh * 3 + hs_sy(8);
            if (menu_bottom > *oh) *oh = menu_bottom;
        }
        return 1;
    case HS_PANEL_DYNAMIC_ISLAND: {
        int iw, ih, ix, iy;
        hs_island_rect(&ix, &iy, &iw, &ih);
        *ox = ix - hs_sx(8);
        *oy = iy - hs_sy(8);
        *ow = iw + hs_sx(16); *oh = ih + hs_sy(16);
        return 1;
    }
    case HS_PANEL_DOCK: {
        int dw = hs_sx(g_shell.ui.dock_width), dh = hs_sy(g_shell.ui.dock_height);
        *ox = (sw - dw) / 2 - hs_sx(4);
        *oy = sh - dh - hs_sy(40); if (*oy < 0) *oy = 0;
        *ow = dw + hs_sx(8); *oh = sh - *oy;
        return 1;
    }
    case HS_PANEL_DESKTOP_CLOCK: {
        /* 时钟按 ui.clock_x/clock_y 定位(逻辑坐标), 字号可达 clock_font_size。
         * 宽度取到天气卡左缘, 高度按最大字号留足。 */
        int cx = hs_sx(g_shell.ui.clock_x);
        int cy = hs_sy(g_shell.ui.clock_y);
        int wx = sw - hs_sx(g_shell.ui.weather_margin_right) - hs_sx(380);
        if (cx > wx) cx = wx;
        /* 与 hs_desktop_clock_render 必须用同一套夹取 —— 否则层贴到 cx、
         * 内容画在别处, 时钟会只露出一截(100% 下实测只剩 "lay")。 */
        if (cx > sw / 8) cx = sw / 8;
        if (cx < hs_sx(20)) cx = hs_sx(20);
        /* 层不需要横跨到屏右缘: 时钟+日期最宽约 420 逻辑像素, 取 460 留白。
         * 之前 cw=sw-cx 会给出 1350 宽的层, 2.7MB, 32 位池装不下。 */
        int cw = hs_sx(460);
        if (cx + cw > sw) cw = sw - cx;
        int ch = hs_sy(300) + hs_sy(g_shell.ui.clock_font_size) * 2;
        *ox = cx - hs_sx(12); if (*ox < 0) *ox = 0;
        *oy = cy - hs_sy(20); if (*oy < 0) *oy = 0;
        *ow = cw; *oh = ch;
        if (*oy + *oh > sh) *oh = sh - *oy;
        return 1;
    }
    case HS_PANEL_WEATHER: {
        /* 实测桌面天气卡在右下角(不是右上), 见 docs 里 V0.59.19 的截图。
         *
         * 锚点必须和 hs_weather_widget_render() / 阴影那处 hs_sh_paint(3, ...) 一致：
         * 它们都把 weather_margin_right 当成"卡片左边界到屏右缘的距离"，
         * 即 wx = sw - margin_right，卡片再往右铺 ww 宽。
         * 原来这里按"右边距"理解（sw - ww - margin_right - 24），于是层区域
         * 落在卡片左边一大截，和卡片只有 4px 重叠 —— 台账记的"差 24px"就是它，
         * 实际差的是接近一整张卡宽。阴影/玻璃底因此画在空处。
         * 统一成"卡片矩形 + pad"。 */
        int ww = hs_sx(g_shell.ui.weather_width), wh = hs_sy(g_shell.ui.weather_height);
        int pad = hs_sx(24);
        *ox = sw - hs_sx(g_shell.ui.weather_margin_right) - pad;
        *oy = sh - hs_sy(g_shell.ui.weather_margin_bottom) - pad;
        *ow = ww + pad * 2; *oh = wh + pad * 2;
        if (*ox < 0) *ox = 0;
        if (*oy < 0) *oy = 0;
        if (*oy + *oh > sh) *oh = sh - *oy;
        return 1;
    }
    case HS_PANEL_SIDEBAR: {
        *ox = hs_sx(g_shell.ui.sidebar_x) - hs_sx(8);
        *oy = hs_sy(g_shell.ui.sidebar_y) - hs_sy(8);
        *ow = hs_sx(g_shell.ui.sidebar_width) + hs_sx(16);
        *oh = hs_sy(g_shell.ui.sidebar_height) + hs_sy(16);
        if (*ox < 0) *ox = 0;
        if (*oy < 0) *oy = 0;
        return 1;
    }
    }
    return 0;
}

/* V0.59.18 面板层表面(单层试验: 先只做控制中心, 验证隔离机制本身是否成立) */
typedef struct { void *surf; int w, h, x, y, cap_w, cap_h; int valid; } hs_layer_t;
static hs_layer_t g_ly_cc, g_ly_notify;
static hs_layer_t g_ly_tb, g_ly_island, g_ly_dock, g_ly_clock, g_ly_sidebar;

static void *hs_layer_ensure(hs_layer_t *L, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) return 0;
#if defined(__i386__)
    /* P1-4: 32 位的 kheap 有一个结构性 bug —— 早期某次分配之后, 链表只剩
     * 前 ~101KB 的 9 个 used 块, 后面 31.9MB 再也没回到链表(maxfree=0)。
     * 直接在 kmalloc 上要 691KB 的离屏层必然失败([LY] no surface)。
     * 这里给桌面开一块专用静态池(BSS, 不占 bin 体积), 绕开 kheap。
     * 64 位不受影响 —— 整段在 __i386__ 内。
     *
     * 2026-11-30: 池是静态 BSS, 不能对池指针调 kfree（kheap 会按
     * ptr-HEADER_SIZE 读 magic, 属于误释放）。层记录容量 cap_w/cap_h:
     * 新尺寸不超过容量就复用原 surface, 只更新位置/尺寸; 超过容量才把旧块
     * 交回池分配器回收、再重新分配。时钟宽度/位置抖动、顶栏侧栏定位变化
     * 都不再持续消耗池。 */
    extern uint8_t *hpdesk32_layer_pool_alloc(uint32_t bytes);
    extern void hpdesk32_layer_pool_free(uint8_t *p);
    if (L->surf) {
        if (w <= L->cap_w && h <= L->cap_h) {
            L->w = w; L->h = h; L->x = x; L->y = y; L->valid = 0;
            return L->surf;
        }
        hpdesk32_layer_pool_free(L->surf);
        L->surf = 0;
    }
    void *p = hpdesk32_layer_pool_alloc((uint32_t)((uint32_t)w * (uint32_t)h * 4u));
    if (!p) { L->w = L->h = L->cap_w = L->cap_h = 0; L->valid = 0; return 0; }
    L->surf = p; L->w = w; L->h = h; L->x = x; L->y = y;
    L->cap_w = w; L->cap_h = h; L->valid = 0;
    return p;
#else
    if (L->surf && L->w == w && L->h == h && L->x == x && L->y == y) return L->surf;
    if (L->surf) { kfree(L->surf); L->surf = 0; }
    void *p = kmalloc((uint64_t)w * h * 4);
    if (!p) { L->w = L->h = 0; L->valid = 0; return 0; }
    L->surf = p; L->w = w; L->h = h; L->x = x; L->y = y; L->valid = 0;
    return p;
#endif
}

static void hs_layer_draw_a(hs_layer_t *L, int x, int y, int w, int h,
                           void (*fn)(void), int need_draw, int opacity)
{
    void *s = hs_layer_ensure(L, x, y, w, h);
    if (!s) { if (fn) fn(); return; }
    if (need_draw) {
        memset(s, 0, (size_t)w * h * 4);
        hs_target_begin(s, w, h, x, y);
        fn();
        hs_target_end();
        L->valid = 1;
    }
    /* V0.59.28: 整层不透明度 —— 顶栏用它做成半透明, 让壁纸从后面透出来。
     * 表面本身是 memset 0(全透明) 再画的, 所以合成时逐像素 alpha 是干净的。 */
    hs_blend_image(s, w, h, x, y, opacity);
}

static void hs_layer_draw(hs_layer_t *L, int x, int y, int w, int h,
                         void (*fn)(void), int need_draw)
{
    hs_layer_draw_a(L, x, y, w, h, fn, need_draw, 255);
}

/* 脏区(单矩形)与给定矩形是否相交; 任一无矩形返回 1(保守: 视为相交, 照画) */
static __attribute__((unused)) int hs_dirty_intersects(int x, int y, int w, int h)
{
    if (g_dirty_x1 < 0) return 1;
    if (x >= g_dirty_x1 || y >= g_dirty_y1) return 0;
    if (x + w <= g_dirty_x0 || y + h <= g_dirty_y0) return 0;
    return 1;
}

void hs_panel_render_all(void)
{
    /* L6: 有全屏窗口时隐藏顶栏、灵动岛、Dock、桌面时钟、天气与侧栏。
     * 面板状态本身不改，退出全屏后原样恢复。 */
    if (hs_window_fullscreen_active()) return;
    /* 按层级顺序渲染所有启用的面板（顶部面板优先，避免累积corruption）
     * 控制中心是常驻侧栏，绘制在窗口之上，见 hpdesk_render */
    int order[] = {
        HS_PANEL_TOP_BAR,
        HS_PANEL_DYNAMIC_ISLAND,
        HS_PANEL_DOCK,
        HS_PANEL_DESKTOP_CLOCK,
        HS_PANEL_WEATHER,
        HS_PANEL_SIDEBAR
    };
    for (int i = 0; i < 6; i++) {
        int idx = order[i];
        if (idx == HS_PANEL_DESKTOP_CLOCK && g_snapshot_hide_clock) continue;
        if (!g_shell.panel_registry[idx].enabled || !g_shell.panel_registry[idx].render) continue;
        int px = 0, py = 0, pw = 0, ph = 0;
        if (!hs_panel_bounds(idx, &px, &py, &pw, &ph) || pw <= 0 || ph <= 0) {
            g_shell.panel_registry[idx].render();
            continue;
        }
        /* 浮层阴影(与窗口同一套模糊): 侧边栏 / 时钟胶囊 / 天气卡。
         * 必须在这里(层合成之前)贴到主 fb, 不能进 render 回调 —— 那里是 surface。 */
        if (idx == HS_PANEL_SIDEBAR) {
            if (!g_sidebar_collapsed)
                hs_sh_paint(1, hs_sx(g_shell.ui.sidebar_x), hs_sy(g_shell.ui.sidebar_y),
                            hs_sx(g_shell.ui.sidebar_width), hs_sy(g_shell.ui.sidebar_height),
                            hs_s(14), 24);
        } else if (idx == HS_PANEL_DYNAMIC_ISLAND) {
            /* 与 hs_dynamic_island_render 同一套几何: 居中于顶栏, 展开时连续插值 */
            int iw = hs_sx(g_shell.ui.island_width), ih = hs_sy(g_shell.ui.island_height);
            int e = hs_ease_out_cubic(g_island_t);
            int tw = hs_sx(360), th = hs_sy(120);
            iw = hs_sx(g_shell.ui.island_width) + (tw - hs_sx(g_shell.ui.island_width)) * e / 100;
            ih = hs_sy(g_shell.ui.island_height) + (th - hs_sy(g_shell.ui.island_height)) * e / 100;
            int ix = (g_shell.screen_width - iw) / 2;
            int bar_top = hs_sy(8), bar_h = hs_sy(g_shell.ui.bar_height);
            int iy = bar_top + (bar_h - ih) / 2;
            if (iy < bar_top) iy = bar_top;
            hs_sh_paint(2, ix, iy, iw, ih, hs_s(15), 40);
        } else if (idx == HS_PANEL_WEATHER) {
            int wx = g_shell.screen_width - hs_sx(g_shell.ui.weather_margin_right);
            int wy = g_shell.screen_height - hs_sy(g_shell.ui.weather_margin_bottom);
            hs_sh_paint(3, wx, wy, hs_sx(g_shell.ui.weather_width),
                        hs_sy(g_shell.ui.weather_height), hs_s(g_shell.ui.corner_radius), 22);
        }
        /* V0.59.23 实测: "面板与脏区不相交就跳过" 依然无效, 回退了。
         * 26 个局部帧 × 6 个面板 = 156 次机会, 只有 4 次命中; panelK 34533 -> 35422,
         * 没有下降。原因不在面板而在脏区本身: 拖动时脏区是"旧位置 ∪ 新位置 + pad",
         * 实测 x=308 y=36 w=1421 h=1044 —— 覆盖 77% 屏幕, 顶栏/Dock/侧栏几乎必然相交。
         * 这条负结果解释了 V0.59.13 当年"77809→77505 无效"的实测, 两轮独立数据一致:
         * 在这条拖动路径上做矩形相交判断没有收益, 别再试第三次。
         * 面板 21.6% 的真实构成是"六个面板表面各一块整块 blend", 要从 blend 原语下手。 */
        hs_layer_t *L = 0;
        switch (idx) {
        case HS_PANEL_TOP_BAR:        L = &g_ly_tb; break;
        case HS_PANEL_DYNAMIC_ISLAND: L = &g_ly_island; break;
        case HS_PANEL_DOCK:           L = &g_ly_dock; break;
        case HS_PANEL_DESKTOP_CLOCK:  L = &g_ly_clock; break;
        case HS_PANEL_SIDEBAR:        L = &g_ly_sidebar; break;
        /* 天气卡定位字段(weather_width/margin_right)与实际绘制区域对不上, 纳入层会裁边,
         * 收益仅 0.6%, 保持直绘。 */
        }
        if (L) {
            /* 顶栏半透明(88%), 其余面板保持不透明 */
            /* 顶栏与时钟胶囊同一透明度: 胶囊嵌在顶栏里, 两者 alpha 不一致
             * 会露出一块比顶栏更"实"的补丁。其余面板保持不透明。 */
            int op = (idx == HS_PANEL_TOP_BAR ||
                      idx == HS_PANEL_DYNAMIC_ISLAND) ? 224 : 255;
            hs_layer_draw_a(L, px, py, pw, ph, g_shell.panel_registry[idx].render,
                            !(g_in_partial_frame && L->valid), op);
        }
        else   g_shell.panel_registry[idx].render();
    }
}

/* ============================================================================
 * Quickshell风格UI组件
 * ========================================================================== */

/* 灵动岛：顶部中央胶囊，显示时间 */
static void hs_dynamic_island_render(void)
{
    int island_x, island_y, island_w, island_h;
    hs_island_rect(&island_x, &island_y, &island_w, &island_h);

    hs_fill_rounded_rect(island_x, island_y, island_w, island_h, hs_s(15),
                            g_shell.colors.titlebar_bg);
    hs_draw_rounded_rect(island_x, island_y, island_w, island_h, hs_s(15),
                            g_shell.colors.border);

    rtc64_local_time_t lt;
    rtc64_local_get_time(&lt);
    uint8_t h = lt.hour;
    uint8_t m = lt.minute;
    char time[16];
    time[0] = '0' + h / 10; time[1] = '0' + h % 10; time[2] = ':';
    time[3] = '0' + m / 10; time[4] = '0' + m % 10; time[5] = 0;

    void *fb = hs_get_framebuffer();
    int font_size = hs_s(g_shell.ui.island_font_size);
    int text_w = 5 * font_size / 2;

    if (g_island_t < 50) {
        /* 收起状态：只显示时间 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           island_x + (island_w - text_w) / 2, island_y + (island_h - font_size) / 2,
                           time, g_shell.colors.panel_fg, font_size);
        } else {
        /* 展开状态：时间+日期+天气+系统状态
         * 改为整块在岛内垂直居中: 旧实现固定 +hs_sy(12) 偏移,
         * 放大后文字块比岛还高, 上半被裁。 */
        int f_time = hs_s(28), f_date = hs_s(14), f_stat = hs_s(12);
        int gap1 = hs_sy(6), gap2 = hs_sy(6);
        int blk = f_time + gap1 + f_date + gap2 + f_stat;
        /* font64_draw_string 的 y 是行顶(32 位 f32_put_ttf 内部再加 ascent),
         * 不是基线。整块按行顶排版并垂直居中, 底部至少留 hs_sy(12),
         * 否则状态条会越过圆角面板下沿, 看起来"面板没框住字"。 */
        int pad_y = hs_sy(12);
        int top = island_y + (island_h - blk) / 2;
        if (top < island_y + pad_y) top = island_y + pad_y;
        if (top + blk > island_y + island_h - pad_y)
            top = island_y + island_h - pad_y - blk;
        if (top < island_y + 4) top = island_y + 4;
        int cy = top;
        /* 时间（大字号） */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           island_x + hs_sx(20), cy, time, g_shell.colors.panel_fg, f_time);
        cy += f_time + gap1;
        /* 日期 */
        char dlab[40];
        hs_date_label(dlab, (int)sizeof(dlab));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           island_x + hs_sx(20), cy, dlab, g_shell.colors.text_secondary, f_date);
        /* 右侧天气 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           island_x + island_w - hs_sx(100), cy, "26C Cloudy", g_shell.colors.text_secondary, f_date);
        cy += f_date + gap2;
        /* 系统状态条 (V0.56.2: 原来是写死的 "CPU 35%  MEM 60%", 与任务管理器/Info 页
         * 的真实数据对不上; 改读同一套统计源, 避免同屏两套数值) */
        {
            extern int hs_process_get_cpu_usage(void);
            extern int hs_process_get_mem_usage(void);
            char sbuf[64];
            char num[12];
            int l = 0;
            const char *p = 0;
#define HS_CAT(s) for (p = (s); *p && l < 63; p++) sbuf[l++] = *p;
            HS_CAT("CPU ");
            hs_itoa(hs_process_get_cpu_usage(), num);
            HS_CAT(num);
            HS_CAT("%   MEM ");
            hs_itoa(hs_process_get_mem_usage(), num);
            HS_CAT(num);
            HS_CAT("%   WiFi On");
#undef HS_CAT
            sbuf[l] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               island_x + hs_sx(20), cy, sbuf, g_shell.colors.text_secondary, f_stat);
        }
    }
}

/* ============================================================================
 * 图标绘制函数（简化版，避免浮点运算）
 * ========================================================================== */

/* ============================================================================
 * V0.13.14: 统一矢量图标引擎
 * 全部图标用矢量原语(draw_arc/draw_line_aa/fill_circle/fill_polygon)绘制,
 * 摒弃"矩形段近似"画法; 单色透明底; 支持任意尺寸缩放
 * ========================================================================== */



/* 设置: 齿轮(8 齿 + 齿体圆 + 中心孔) */
/* V0.57.1: 64x64 版位图绘制, 按目标像素做覆盖采样 —— 每个目标像素统计它覆盖到的
 * 源像素里有多少是墨, 过半就点亮。原来的 32->size 直接映射在缩小时会整像素跳过,
 * 2px 宽的线条会成段消失(状态栏 20px 时尤其明显)。同行连续点亮的像素合并成一段再画,
 * 避免 24x24 逐像素调用 576 次 fill_rect。 */
static void hs_icon_bmp64(int x, int y, int size, uint32_t color, uint32_t bg,
                          const uint64_t *bits)
{
    if (!bits || size <= 0) return;
    for (int ty = 0; ty < size; ty++) {
        int sy0 = ty * 64 / size, sy1 = (ty + 1) * 64 / size;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        int run = -1, run_level = 0;
        for (int tx = 0; tx <= size; tx++) {
            int level = 0;
            if (tx < size) {
                int sx0 = tx * 64 / size, sx1 = (tx + 1) * 64 / size;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                int ink = 0, tot = 0;
                for (int sy = sy0; sy < sy1; sy++)
                    for (int sx = sx0; sx < sx1; sx++) {
                        tot++;
                        if ((bits[sy] >> (63 - sx)) & 1u) ink++;
                    }
                /* 4 级覆盖率 + 混色: 1-bit 二值化在 24px 下边缘全是台阶, 用覆盖比例
                 * 分档混背景色, 相当于给位图做了抗锯齿。 */
                if (ink * 4 >= tot * 3) level = 3;
                else if (ink * 2 >= tot) level = 2;
                else if (ink > 0) level = 1;
            }
            if (level != run_level || (level && run < 0)) {
                if (run >= 0) {
                    uint32_t c = (run_level >= 3) ? color
                               : (run_level == 2) ? hs_mix_color(bg, color, 62)
                               : hs_mix_color(bg, color, 30);
                    hs_fill_rect(x + run, y + ty, tx - run, 1, c);
                }
                run = level ? tx : -1;
                run_level = level;
            }
        }
    }
}

/* V0.57.0: 位图图标绘制。数据是 32x32 1bit(bit31=最左), 按 size 缩放,
 * 目标色由调用方给 —— 这样同一套图标在浅/深主题、选中/未选中状态下都能用。
 * V0.63.1: 放大时双线性取样、缩小时面积取样，边缘按覆盖率混色，不再把每个
 * 源像素摊成硬边方块。应用抽屉 72px、控制中心 39px 下都能保持细线连续。 */
static void hs_icon_bmp(int x, int y, int size, uint32_t color, const uint32_t *bits)
{
    if (!bits || size <= 0) return;

    if (size < 32) {
        /* 缩小: 目标像素覆盖多个源像素，取矩形内 ink 比例作为 alpha。 */
        for (int ty = 0; ty < size; ty++) {
            int sy0 = ty * 32 / size, sy1 = (ty + 1) * 32 / size;
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (int tx = 0; tx < size; tx++) {
                int sx0 = tx * 32 / size, sx1 = (tx + 1) * 32 / size;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                int ink = 0, tot = 0;
                for (int py = sy0; py < sy1; py++)
                    for (int px = sx0; px < sx1; px++) {
                        tot++;
                        if ((bits[py] >> (31 - px)) & 1u) ink++;
                    }
                int a = (tot > 0) ? ink * 255 / tot : 0;
                if (a > 0) hs_blend_pixel(x + tx, y + ty, color, a);
            }
        }
        return;
    }

    /* 放大/原尺寸: 以目标像素中心做双线性取样，alpha 即覆盖率。 */
    for (int ty = 0; ty < size; ty++) {
        long u = (long)(2 * ty + 1) * 32 * 256 / (2 * size) - 128;
        int y0, fy;
        if (u <= 0) { y0 = 0; fy = 0; }
        else if (u >= 31 * 256) { y0 = 31; fy = 0; }
        else { y0 = (int)(u >> 8); fy = (int)(u & 255); }
        int y1 = (y0 < 31) ? y0 + 1 : 31;

        for (int tx = 0; tx < size; tx++) {
            long v = (long)(2 * tx + 1) * 32 * 256 / (2 * size) - 128;
            int x0, fx;
            if (v <= 0) { x0 = 0; fx = 0; }
            else if (v >= 31 * 256) { x0 = 31; fx = 0; }
            else { x0 = (int)(v >> 8); fx = (int)(v & 255); }
            int x1 = (x0 < 31) ? x0 + 1 : 31;

            int b00 = (int)((bits[y0] >> (31 - x0)) & 1u);
            int b10 = (int)((bits[y0] >> (31 - x1)) & 1u);
            int b01 = (int)((bits[y1] >> (31 - x0)) & 1u);
            int b11 = (int)((bits[y1] >> (31 - x1)) & 1u);
            int top = b00 * (256 - fx) + b10 * fx;
            int bot = b01 * (256 - fx) + b11 * fx;
            int a = (top * (256 - fy) + bot * fy) >> 8;   /* 0..256 */
            if (a > 255) a = 255;
            if (a > 0) hs_blend_pixel(x + tx, y + ty, color, a);
        }
    }
}

/* Files 类型图标: 单色线性套的统一入口。
 * kind: 0=目录 1=图片 2=视频 3=音频 4=文档 5=其它(未知)。
 * 目录/音频/未知没有语义完全对应的线性图标, 回落到原有矢量描边 —— 宁可少一种细分,
 * 也不拿"造型像但语义不对"的图标硬配(比如用齿轮代表可执行文件)。
 * 图片/视频/文档用第二批线性位图(hs_ico_photo / hs_ico_video / hs_ico_doc_list)。 */
void hs_file_type_icon(int x, int y, int size, uint32_t color, int kind)
{
    switch (kind) {
    case 1: hs_icon_bmp(x, y, size, color, hs_ico_photo);    return;
    case 2: hs_icon_bmp(x, y, size, color, hs_ico_video);    return;
    case 4: hs_icon_bmp(x, y, size, color, hs_ico_doc_list); return;
    case 0: hs_icon_folder(x, y, size, color); return;
    case 3: hs_icon_media(x, y, size, color);  return;
    default: hs_icon_file(x, y, size, color);  return;
    }
}


/* ============================================================================
 * 系统单色矢量图标 (顶栏 / 控制中心)
 *
 * 不是把 32x32 位图放大: 每个 glyph 都按传入 size 用线段/圆环/多边形现画,
 * 因此 16/24/32 下笔画宽度与半径同步缩放。解决旧 hs_icons_data.h 位图在
 * 顶栏 24px 处缩放后线条塌陷、和 32px 位图混用风格不一致的问题。
 * 彩色应用图标仍保留位图/品牌色, 这里只负责"单色系统语义图标"层。
 * ========================================================================== */
static void hs_icon_seg2(int x0, int y0, int x1, int y1, uint32_t c, int t)
{
    int dx = x1 - x0, dy = y1 - y0;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int n = ax > ay ? ax : ay;
    if (n < 1) n = 1;
    for (int i = 0; i <= n; i++)
        hs_fill_rect(x0 + dx * i / n - t / 2, y0 + dy * i / n - t / 2, t, t, c);
}

/* 16 段圆环: 不依赖浮点与三角函数, 任意半径按 1/1000 归一化坐标缩放。 */
static void hs_icon_ring(int cx, int cy, int r, int t, uint32_t c)
{
    static const int ux[17] = {1000,924,707,383,0,-383,-707,-924,-1000,-924,-707,-383,0,383,707,924,1000};
    static const int uy[17] = {0,383,707,924,1000,924,707,383,0,-383,-707,-924,-1000,-924,-707,-383,0};
    for (int i = 0; i < 16; i++)
        hs_icon_seg2(cx + r * ux[i] / 1000, cy + r * uy[i] / 1000,
                     cx + r * ux[i + 1] / 1000, cy + r * uy[i + 1] / 1000, c, t);
}

void hs_draw_icon(int x, int y, int size, uint32_t color, int glyph_id)
{
    if (size <= 4) return;
    int cx = x + size / 2, cy = y + size / 2;
    int r = size / 2 - 1;
    int t = size / 12;
    if (t < 1) t = 1;
    if (t > 3) t = 3;

    switch (glyph_id) {
    case HS_GLYPH_BLUETOOTH: {
        hs_icon_seg2(cx, cy - r, cx, cy + r, color, t);
        hs_icon_seg2(cx, cy - r, cx + r / 2, cy - r / 2, color, t);
        hs_icon_seg2(cx + r / 2, cy - r / 2, cx, cy, color, t);
        hs_icon_seg2(cx, cy, cx + r / 2, cy + r / 2, color, t);
        hs_icon_seg2(cx + r / 2, cy + r / 2, cx, cy + r, color, t);
        break;
    }
    case HS_GLYPH_AIRPLAY: {
        hs_icon_seg2(cx - r, cy - r * 2 / 3, cx + r, cy - r * 2 / 3, color, t);
        hs_icon_seg2(cx - r * 3 / 4, cy, cx + r * 3 / 4, cy, color, t);
        hs_icon_seg2(cx - r / 2, cy + r * 2 / 3, cx + r / 2, cy + r * 2 / 3, color, t);
        break;
    }
    case HS_GLYPH_DND: {
        hs_icon_ring(cx, cy, r * 4 / 5, t, color);
        hs_icon_seg2(cx - r * 3 / 5, cy - r * 3 / 5, cx + r * 3 / 5, cy + r * 3 / 5, color, t);
        break;
    }
    case HS_GLYPH_LOCATION: {
        hs_icon_ring(cx, cy - r / 3, r * 3 / 5, t, color);
        int xs[3] = {cx - r * 3 / 5, cx + r * 3 / 5, cx};
        int ys[3] = {cy + r / 10, cy + r / 10, cy + r * 9 / 10};
        hs_fill_polygon(xs, ys, 3, color);
        hs_fill_circle(cx, cy - r / 3, t + 1, color);
        break;
    }
    case HS_GLYPH_TORCH: {
        hs_fill_rect(cx - r / 2, cy - r / 2, r, r, color);
        int xs[4] = {cx - r * 3 / 4, cx + r * 3 / 4, cx + r / 2, cx - r / 2};
        int ys[4] = {cy - r, cy - r, cy - r / 3, cy - r / 3};
        hs_fill_polygon(xs, ys, 4, color);
        hs_fill_rect(cx - r / 2, cy + r / 2, r, t, color);
        break;
    }
    default:
        break;
    }
}

static void hs_icon_settings(int x, int y, int size, uint32_t color)
{
    int cx = x + size / 2, cy = y + size / 2;
    int r = size * 3 / 10;
    /* 8 个齿(8 方向小方块) */
    for (int i = 0; i < 8; i++) {
        int dx = 0, dy = 0;
        switch (i) {
            case 0: dy = -1; break;
            case 1: dx = 1; dy = -1; break;
            case 2: dx = 1; break;
            case 3: dx = 1; dy = 1; break;
            case 4: dy = 1; break;
            case 5: dx = -1; dy = 1; break;
            case 6: dx = -1; break;
            case 7: dx = -1; dy = -1; break;
        }
        int tw = size / 5, th = size / 5;
        int tx = cx + dx * (r + size / 12) - tw / 2;
        int ty = cy + dy * (r + size / 12) - th / 2;
        hs_fill_rect(tx, ty, tw, th, color);
    }
    hs_fill_circle(cx, cy, r, color);                       /* 齿体圆 */
    hs_fill_circle(cx, cy, size / 5, g_shell.colors.panel_bg); /* 中心孔 */
}

/* 文件夹 */
void hs_icon_folder(int x, int y, int size, uint32_t color)
{
    int w = size - 2;
    int xs[] = { x, x + w, x + w, x };
    int ys[] = { y + size / 3, y + size / 3, y + size - 2, y + size - 2 };
    hs_fill_polygon(xs, ys, 4, color);                      /* 主体 */
    hs_fill_rect(x, y, size / 3, size / 3 - 2, color);      /* 标签 */
}

/* 文档 */
void hs_icon_doc(int x, int y, int size, uint32_t color)
{
    hs_fill_rect(x + 2, y, size - 4, size, color);          /* 页体 */
    /* 折角(用面板底色切出) */
    int xs[] = { x + size - 4, x + size - 4, x + size - size / 4 };
    int ys[] = { y + size / 4, y, y };
    hs_fill_polygon(xs, ys, 3, g_shell.colors.panel_bg);
    hs_draw_line_aa(x + size - 4, y + size / 4, x + size - size / 4, y, color);
}

/* 终端: 外框 + ">" 提示符 + 光标 */
static void hs_icon_terminal(int x, int y, int size, uint32_t color)
{
    hs_draw_rounded_rect(x, y, size, size, 3, color);
    hs_draw_line_aa(x + 3, y + size / 3, x + size / 2, y + size / 2, color);
    hs_draw_line_aa(x + 3, y + size * 2 / 3, x + size / 2, y + size / 2, color);
    hs_draw_line_aa(x + size * 2 / 3, y + size / 2, x + size - 4, y + size / 2, color);
}

/* 任务管理器: 3 根柱 + 基线 */
static void hs_icon_task(int x, int y, int size, uint32_t color)
{
    hs_fill_rect(x + 2, y + size / 2, size / 5, size / 2 - 2, color);
    hs_fill_rect(x + size * 2 / 5, y + size / 4, size / 5, size * 3 / 4 - 2, color);
    hs_fill_rect(x + size * 4 / 5 - size / 5, y + size / 6, size / 5, size * 5 / 6 - 2, color);
    hs_draw_line_aa(x, y + size - 2, x + size, y + size - 2, color);
}

/* V0.13.15: 应用/文件类型矢量图标 */

/* 浏览器: 地球(圆环+经纬) */
static void hs_icon_browser(int x, int y, int size, uint32_t color)
{
    int cx = x + size / 2, cy = y + size / 2, r = size / 2 - 2;
    hs_draw_circle(cx, cy, r, color);
    hs_draw_line_aa(cx - r, cy, cx + r, cy, color);          /* 水平线 */
    hs_draw_arc(cx, cy, r, 90, 270, color);                  /* 竖经线(右半) */
    hs_draw_arc(cx, cy, r * 2 / 3, 70, 290, color);          /* 内纬线 */
}

/* 编辑器: 文档 + 斜笔 */
static void hs_icon_editor(int x, int y, int size, uint32_t color)
{
    hs_fill_rect(x + 4, y, size - 8, size, color);
    hs_draw_line_aa(x + size / 3, y + size / 2, x + size - 4, y + size / 8, color);
    hs_draw_line_aa(x + size - 4, y + size / 8, x + size - size / 5, y + size / 5, color);
}

/* 计算器: 圆角面板 + 按键格 */
static void hs_icon_calc(int x, int y, int size, uint32_t color)
{
    hs_draw_rounded_rect(x, y, size, size, 3, color);
    hs_draw_line_aa(x + 3, y + size / 4, x + size - 3, y + size / 4, color);  /* 屏 */
    int gx[3] = { x + 4, x + size / 2 - 2, x + size - size / 3 + 1 };
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 2; j++)
            hs_fill_rect(gx[i], y + size / 4 + 3 + j * (size / 3), size / 3 - 3, size / 3 - 3, color);
}

/* 应用商店: 购物袋(多边形+提手) */
static void hs_icon_store(int x, int y, int size, uint32_t color)
{
    int xs[] = { x + size / 6, x + size * 5 / 6, x + size - 2, x + 2 };
    int ys[] = { y + size / 4, y + size / 4, y + size - 2, y + size - 2 };
    hs_fill_polygon(xs, ys, 4, color);
    hs_draw_arc(x + size / 2, y + size / 4, size / 5, 180, 360, color);  /* 提手 */
}

/* 关于: 圆 + i */
static void hs_icon_info(int x, int y, int size, uint32_t color)
{
    hs_fill_circle(x + size / 2, y + size / 2, size / 2 - 2, color);
    hs_fill_circle(x + size / 2, y + size / 3, size / 12, 0xFAF6EE);
    hs_fill_rect(x + size / 2 - size / 12, y + size * 2 / 5, size / 6, size / 4, 0xFAF6EE);
}

/* 媒体: 播放三角 + 音符 */
void hs_icon_media(int x, int y, int size, uint32_t color)
{
    int xs[] = { x + 2, x + size / 3, x + 2 };
    int ys[] = { y + 2, y + size / 2, y + size - 2 };
    hs_fill_polygon(xs, ys, 3, color);
    hs_fill_circle(x + size * 3 / 4, y + size / 3, size / 8, color);
    hs_fill_rect(x + size * 3 / 4 - 1, y + size / 3, 3, size / 3, color);
    hs_fill_circle(x + size * 3 / 4, y + size * 3 / 4, size / 8, color);
}

/* 未知文件: 圆角页 + 问号 */
void hs_icon_file(int x, int y, int size, uint32_t color)
{
    hs_draw_rounded_rect(x + 2, y, size - 4, size, 3, color);
    hs_fill_rect(x + size / 3, y + size / 3, size / 3, size / 6, color);
    hs_fill_rect(x + size / 3 + size / 6, y + size / 2, size / 6, size / 8, color);
    hs_fill_rect(x + size / 3, y + size * 3 / 4, size / 3, size / 8, color);
}

/* 顶栏右侧图标槽位: 从右往左 power(0) / gear(1) / speaker(2) / battery(3) / wifi。
 * 绘制和命中都只调这一处 —— 原来两边各写一遍"减 6 减 24"，改间距就得改两处。 */
static int hs_bar_icon_x(int slot)
{
    int size = hs_s(24);
    /* 24px 图标之间留 10px 呼吸位; 原来 6px 在 100% 下几乎并排粘住。 */
    return g_shell.screen_width - hs_sx(10) - hs_sx(14) - size
           - slot * (hs_sx(10) + size);
}

static int hs_bar_icon_y(void)
{
    return hs_sy(8) + (hs_sy(g_shell.ui.bar_height) - hs_s(24)) / 2;
}

/* 电池图标的矩形（只有 ACPI 探到电池才占位）。ABSENT 时返回 0，调用方不得画也不得命中。 */
static int hs_battery_icon_rect(int *px, int *py, int *psz)
{
    if (g_shell.status.battery_state == HS_BATTERY_ABSENT) return 0;
    *px = hs_bar_icon_x(3);
    *py = hs_bar_icon_y();
    *psz = hs_s(24);
    return 1;
}

/* 电池面板几何 —— 绘制与命中共用。
 * 面板贴在电池图标下方, 右缘对齐图标右缘, 再整体钳进屏幕; 右下角是
 * "电池和电源计划" 入口的按钮矩形。 */
typedef struct {
    int x, y, w, h;
    int link_x, link_y, link_w, link_h;
} hs_bat_panel_t;

#define HS_BAT_PANEL_W 250
#define HS_BAT_PANEL_H 130
#define HS_BAT_LINK_W 150
#define HS_BAT_LINK_H 24

static void hs_battery_panel_geom(hs_bat_panel_t *g)
{
    int bx, by, bs;
    g->x = g->y = g->w = g->h = 0;
    g->link_x = g->link_y = g->link_w = g->link_h = 0;
    if (!hs_battery_icon_rect(&bx, &by, &bs)) return;

    int margin = hs_sx(10);
    int w = hs_sx(HS_BAT_PANEL_W);
    int h = hs_sy(HS_BAT_PANEL_H);
    int x = bx + bs - w;
    if (x > g_shell.screen_width - margin - w) x = g_shell.screen_width - margin - w;
    if (x < margin) x = margin;

    g->x = x;
    g->y = hs_sy(8) + hs_sy(g_shell.ui.bar_height) + hs_sy(8);
    g->w = w;
    g->h = h;

    g->link_w = hs_sx(HS_BAT_LINK_W);
    g->link_h = hs_sy(HS_BAT_LINK_H);
    g->link_x = x + w - hs_sx(12) - g->link_w;
    g->link_y = g->y + h - hs_sy(10) - g->link_h;
}

/* 展开面板: 剩余电量 + 状态 + 右下角"电池和电源计划"入口。
 * 没有可信读数就画 "--" 并写明原因, 不把 DECLARED 当 0% 也不当 100%。 */
static void hs_battery_panel_render(void)
{
    hs_bat_panel_t g;
    hs_battery_panel_geom(&g);
    if (g.w <= 0 || g.h <= 0) return;

    void *fb = hs_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    int state = g_shell.status.battery_state;

    hs_fill_rounded_rect(g.x, g.y, g.w, g.h, hs_s(12), g_shell.colors.panel_bg);
    hs_draw_rounded_rect(g.x, g.y, g.w, g.h, hs_s(12), g_shell.colors.border);

    /* 标题: 电池 */
    font64_draw_string(fb, W, H, g.x + hs_sx(14), g.y + hs_sy(10),
                       hs_txt("电池", "Battery"), g_shell.colors.panel_fg, hs_s(14));

    /* 大数字: 只有 VALID 拿 percent, 其余一律 "--" */
    char pct[8];
    const char *big = "--";
    if (state == HS_BATTERY_VALID) {
        int p = g_shell.status.battery_percent;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        int q = 0;
        if (p >= 100) { pct[q++] = '1'; pct[q++] = '0'; pct[q++] = '0'; }
        else {
            if (p >= 10) pct[q++] = (char)('0' + p / 10);
            pct[q++] = (char)('0' + p % 10);
        }
        pct[q++] = '%';
        pct[q] = 0;
        big = pct;
    }
    font64_draw_string(fb, W, H, g.x + hs_sx(14), g.y + hs_sy(34), big,
                       (state == HS_BATTERY_VALID) ? g_shell.colors.accent
                                                   : g_shell.colors.text_secondary,
                       hs_s(26));

    /* 状态行 */
    const char *st;
    if (state == HS_BATTERY_VALID) {
        if (g_shell.status.battery_charging)
            st = hs_txt("充电中", "Charging");
        else if (g_shell.status.battery_percent >= 99)
            st = hs_txt("已充满", "Fully charged");
        else
            st = hs_txt("电池供电", "On battery");
    } else if (state == HS_BATTERY_DECLARED) {
        st = hs_txt("固件已声明电池，电量未读取", "Declared by firmware; no reading yet");
    } else {
        st = hs_txt("未识别到电池状态", "Battery state unknown");
    }
    font64_draw_string(fb, W, H, g.x + hs_sx(14), g.y + hs_sy(74), st,
                       g_shell.colors.text_secondary, hs_s(11));

    /* 右下角入口: 电池和电源计划 */
    hs_fill_rounded_rect(g.link_x, g.link_y, g.link_w, g.link_h, hs_s(6),
                         g_shell.colors.accent);
    font64_draw_string(fb, W, H,
                       g.link_x + hs_sx(12),
                       g.link_y + (g.link_h - hs_s(11)) / 2 - hs_sy(1),
                       hs_txt("电池和电源计划", "Battery & Power Plan"),
                       hs_on_accent(), hs_s(11));
}


/* 顶栏电池图标。
 *
 * 形状取用户 2026-11-11 图标批次里的线性横版电池（assets/icons-status64/p64_battery64.png），
 * 与旁边 wifi/音量/齿轮/电源 同走 hs_icon_bmp64() 覆盖采样，24/36px 下笔画粗细一致。
 * 原素材把"约 69% 电量"直接烧进了像素（机身左 2/3 实心），照贴就是一张会撒谎的图；
 * 所以这里只取它的轮廓层（机身圆角框 + 正极），电量交给 ACPI 状态：
 *   ABSENT          调用方已跳过，不占位
 *   DECLARED/UNKNOWN 轮廓 + 两道短线（有电池设备，但读不到可信电量）
 *   VALID            轮廓 + 按 percent 填充；<=20% 用告警红，其余用前景色保持单色
 * 机型（台式/笔记本）不参与这里的任何判断。 */
static void hs_battery_icon_state(int x, int y, int size, uint32_t fg, uint32_t bg, int state)
{
    hs_icon_bmp64(x, y, size, fg, bg, hs_bat64_outline);

    int mode = hs_battery_ui_mode(state);
    if (mode == 0) return;

    /* 可绘制内区（机身内缘），由生成器按素材实测给出，64 网格 → 目标尺寸 */
    int ix = x + (HS_BAT64_INNER_X * size) / 64;
    int iy = y + (HS_BAT64_INNER_Y * size) / 64;
    int iw = (HS_BAT64_INNER_W * size) / 64;
    int ih = (HS_BAT64_INNER_H * size) / 64;
    if (iw < 2) iw = 2;
    if (ih < 1) ih = 1;

    if (mode == 2) {
        int fill = hs_battery_fill_px(iw, g_shell.status.battery_percent);
        uint32_t color = (g_shell.status.battery_percent <= HS_BATTERY_LOW_PERCENT)
                         ? 0xF44336 : fg;
        if (fill > 0) hs_fill_rect(ix, iy, fill, ih, color);
        return;
    }

    /* 两道短线居中摆放：意思是"有电池、没读数"，不是 0%。 */
    int dh = (ih >= 6) ? 2 : 1;
    int dw = iw / 4;
    if (dw < 2) dw = 2;
    int gap = dw;
    int total = 2 * dw + gap;
    int sx = ix + (iw - total) / 2;
    if (sx < ix) sx = ix;
    int sy = iy + (ih - dh) / 2;
    hs_fill_rect(sx, sy, dw, dh, fg);
    hs_fill_rect(sx + dw + gap, sy, dw, dh, fg);
}

static void hs_top_bar_render(void)
{
    void *fb = hs_get_framebuffer();
    /* 对齐 Clavis: 悬浮圆角胶囊顶栏(外边距 10, 高 36, 圆角 18) */
    int margin = hs_sx(10);
    int bar_top = hs_sy(8);
    int bar_h = hs_sy(g_shell.ui.bar_height);
    int bar_w = g_shell.screen_width - 2 * margin;

    hs_fill_rounded_rect(margin, bar_top, bar_w, bar_h, hs_s(18),
                            g_shell.colors.panel_bg);
    hs_draw_rounded_rect(margin, bar_top, bar_w, bar_h, hs_s(18),
                            g_shell.colors.border);

    /* 左侧工作区指示 */
    int ws_x = margin + hs_sx(16);
    for (int i = 0; i < 4; i++) {
        int dot_w = (i == g_shell.current_workspace) ? hs_sx(20) : hs_sx(8);
        int dot_h = hs_sy(8);
        int dot_y = bar_top + (bar_h - dot_h) / 2;
        uint32_t color = (i == g_shell.current_workspace) ?
                         g_shell.colors.accent : g_shell.colors.border;
        hs_fill_rounded_rect(ws_x, dot_y, dot_w, dot_h, hs_s(4), color);
        ws_x += dot_w + hs_sx(12);
    }

    /* 列布局在顶栏左侧给出真实状态(当前列/总列), 不额外占桌面空间。 */
    if (g_shell.workspaces[g_shell.current_workspace].layout == HS_LAYOUT_COLUMNS) {
        int total = 0, cur = 0;
        hs_window_t *focused = hs_window_get_focused();
        for (int i = 0; i < g_wm.window_count; i++) {
            hs_window_t *w = &g_wm.windows[i];
            if (w->type != HS_WINDOW_FLOATING || !w->visible ||
                w->workspace != g_shell.current_workspace ||
                w->state == HS_WINDOW_STATE_MAXIMIZED) continue;
            if (w == focused) cur = total;
            total++;
        }
        if (total > 0) {
            char a[8], b[8], label[24];
            hs_itoa(cur + 1, a); hs_itoa(total, b);
            int li = 0;
            label[li++]='C'; label[li++]='O'; label[li++]='L'; label[li++]=' ';
            for (int k = 0; a[k] && li < 22; k++) label[li++]=a[k];
            label[li++]='/';
            for (int k = 0; b[k] && li < 22; k++) label[li++]=b[k];
            label[li]=0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               ws_x + hs_sx(4), bar_top + (bar_h - hs_s(10)) / 2,
                               label, g_shell.colors.accent, hs_s(10));
        }
    }

    /* 右侧状态区: 从右到左 power / gear / speaker / battery / Wi-Fi。
     * 全部由 hs_draw_icon 按目标尺寸实时描矢量, 不再混用位图。 */
    int icon_size = hs_s(24);
    int icon_y = hs_bar_icon_y();
    int icon_x;
    uint32_t fg = g_shell.colors.panel_fg;
    /* 用用户 2026-11-11 提供的 assets/icons-status64 同源 64x64 位图，
     * hs_icon_bmp64 做 4 级覆盖采样，不另画一套手绘图。 */
    icon_x = hs_bar_icon_x(0);
    hs_icon_bmp64(icon_x, icon_y, icon_size, fg, g_shell.colors.panel_bg, hs_ico64_power64);
    icon_x = hs_bar_icon_x(1);
    hs_icon_bmp64(icon_x, icon_y, icon_size, fg, g_shell.colors.panel_bg, hs_ico64_gear64);
    icon_x = hs_bar_icon_x(2);
    hs_icon_bmp64(icon_x, icon_y, icon_size, fg, g_shell.colors.panel_bg, hs_ico64_speaker64);
    /* 电池使用 icons-status64 同源的 64x64 电池轮廓位图；是否出现只看
     * ACPI 探测结果，不看"台式机/笔记本"。ABSENT 不画也不留位；
     * DECLARED/UNKNOWN 轮廓 + 两道短线；只有 M2 读到可信电量进入 VALID
     * 后才画填充比例。 */
    int wifi_slot = 3;
    if (g_shell.status.battery_state != HS_BATTERY_ABSENT) {
        icon_x = hs_bar_icon_x(3);
        hs_battery_icon_state(icon_x, icon_y, icon_size, fg, g_shell.colors.panel_bg,
                              g_shell.status.battery_state);
        wifi_slot = 4;
    }
    /* Wi-Fi 与旁边三个同源: 均为用户提供的 64x64 状态图标位图，
     * 由 hs_icon_bmp64 按目标尺寸覆盖采样，不另画矢量。 */
    icon_x = hs_bar_icon_x(wifi_slot);
    hs_icon_bmp64(icon_x, icon_y, icon_size, fg, g_shell.colors.panel_bg, hs_ico64_wifi64);

#ifdef __x86_64__
    /* 参考顶栏的天气温度：只在真实取到温度且屏幕有空间时显示，不用占位符充数。 */
    if (g_weather_ok && g_weather_temp[0] && g_shell.screen_width >= 900) {
        char wt[16];
        int n = 0;
        for (int i = 0; g_weather_temp[i] && n < 10; i++) wt[n++] = g_weather_temp[i];
        wt[n] = 0;
        int tw = hs_text_width(wt, hs_s(14));
        int wx = hs_bar_icon_x(wifi_slot) - hs_sx(10) - tw;
        {
            int wy = bar_top + (bar_h - hs_s(14)) / 2;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               wx, wy, wt, fg, hs_s(14));
            /* DejaVu 的 ° 在部分 TTF 子集里缺字形；用同样色的小圆点补，避免只剩数字。 */
            int dot_x = wx + tw + hs_sx(2);
            hs_fill_circle(dot_x, wy + hs_s(4), hs_s(2), fg);
        }
    }
#endif

    /* V0.62: 电源按钮弹出的菜单 —— 注销 / 重启 / 关机 */
    if (g_power_menu_open) {
        int mw = hs_sx(150);
        int mh = hs_sy(34);
        int mx = g_shell.screen_width - margin - hs_sx(14) - mw;
        int my = bar_top + bar_h + hs_sy(4);
        hs_fill_rounded_rect(mx - hs_sx(4), my - hs_sy(4), mw + hs_sx(8), mh * 3 + hs_sy(8), hs_s(8), g_shell.colors.panel_bg);
        for (int i = 0; i < 3; i++) {
            int iy = my + i * mh;
            uint32_t c = g_shell.colors.panel_fg;
            hs_fill_rounded_rect(mx, iy, mw, mh - hs_sy(4), hs_s(6), g_shell.colors.panel_bg);
            const char *label = (i == 0) ? l10n64_ui(L10N_UI_POWER_LOGOUT) :
                                ((i == 1) ? l10n64_ui(L10N_UI_POWER_REBOOT) : l10n64_tr(L10N_STR_POWER_SHUTDOWN));
            font64_draw_string(gfx64_get_framebuffer(), g_shell.screen_width, g_shell.screen_height,
                               mx + hs_sx(12), iy + (mh - hs_sy(4) - hs_sy(16)) / 2, label, c, 14);
        }
    }
}

/* 桌面大时钟 */
static void hs_desktop_clock_render(void)
{
    /* 锁屏快照取帧时临时隐藏桌面大时钟, 避免锁屏上出现第二只钟。 */
    if (g_snapshot_hide_clock) {
        static int once = 0;
        if (!once) { once = 1; vga_puts("[LOCK] desktop clock suppressed\n"); }
        return;
    }
    void *fb = hs_get_framebuffer();
    int clock_x = hs_sx(g_shell.ui.clock_x);
    int clock_y = hs_sy(g_shell.ui.clock_y);

    /* 时钟区域不得撞进天气卡: clock_x 是 1024 基准逻辑值, 200% 下放大成 1520,
     * 而天气卡左缘在 1488 —— 两者重叠, 日期文本被卡片盖住只露出尾巴 "…ay"。
     * 这里把时钟整体钳在"天气卡左缘减去时钟区域宽"以内。 */
    {
        int wx = g_shell.screen_width - hs_sx(g_shell.ui.weather_margin_right);
        int max_x = wx - hs_sx(380);
        if (clock_x > max_x) clock_x = max_x;
        /* 100% 缩放下窗口宽度从 1035 收到 690(居中时左缘约屏宽 32%), 而
         * clock_x 是按 150% 的版式定的, 落在屏宽中部 —— 窗口一收窄, 时钟就
         * 从左缘露出一半(截图里 13:51 和日期只剩一截)。桌面时钟属于桌面装饰,
         * 统一钳在左侧 1/8 以内, 任何缩放下都不和居中窗口抢位置。 */
        if (clock_x > g_shell.screen_width / 8)
            clock_x = g_shell.screen_width / 8;
        if (clock_x < hs_sx(20)) clock_x = hs_sx(20);
    }

    rtc64_local_time_t lt;
    rtc64_local_get_time(&lt);
    uint8_t h = lt.hour;
    uint8_t m = lt.minute;
    static char time[16];
    time[0] = '0' + h / 10; time[1] = '0' + h % 10; time[2] = ':';
    time[3] = '0' + m / 10; time[4] = '0' + m % 10; time[5] = 0;

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       clock_x, clock_y, time, g_shell.colors.accent, hs_s(g_shell.ui.clock_font_size));

    char date[40];
    hs_date_label(date, (int)sizeof(date));
    /* 日期不得越过天气卡左缘: 200% 下 20 字符按 date_font_size 直接画会溢出卡片,
     * 截图表现为卡片右侧外面露出半截 "...ay"。按可用宽反推字号上限。 */
    {
        int date_x = clock_x + hs_sx(10);
        int avail = clock_x + hs_sx(350) - date_x;
        int len = 0; while (date[len]) len++;
        int ds = hs_s(g_shell.ui.date_font_size);
        int need = (int)(len * 0.55f * ds);
        if (avail > 0 && need > avail) ds = (int)(avail / (len * 0.55f));
        if (ds < hs_s(10)) ds = hs_s(10);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           date_x, clock_y + hs_sy(85), (char*)date,
                           g_shell.colors.panel_fg, ds);
    }
}

/* M4: 天气现象转当前语言标签。中文只使用 cjk16/TTF 已覆盖字：
 * "霾"不在 3,755 字表，映射为"轻雾"；"暴雨"复用"大雨"。 */
static const char *hs_weather_condition_text(void)
{
    if (!g_weather_desc[0]) return l10n64_ui(L10N_UI_WX_CURRENT);
    if (strstr(g_weather_desc, "晴间多云") || strstr(g_weather_desc, "多云转晴")) return l10n64_ui(L10N_UI_WX_PARTLY);
    if (strstr(g_weather_desc, "晴")) return l10n64_ui(L10N_UI_WX_CLEAR);
    if (strstr(g_weather_desc, "多云")) return l10n64_ui(L10N_UI_WX_CLOUDY);
    if (strstr(g_weather_desc, "阴")) return l10n64_ui(L10N_UI_WX_OVERCAST);
    if (strstr(g_weather_desc, "雷")) return l10n64_ui(L10N_UI_WX_THUNDER);
    if (strstr(g_weather_desc, "雨夹雪")) return l10n64_ui(L10N_UI_WX_SLEET);
    if (strstr(g_weather_desc, "暴雨") || strstr(g_weather_desc, "大雨")) return l10n64_ui(L10N_UI_WX_HEAVY_RAIN);
    if (strstr(g_weather_desc, "中雨")) return l10n64_ui(L10N_UI_WX_RAIN);
    if (strstr(g_weather_desc, "小雨")) return l10n64_ui(L10N_UI_WX_LIGHT_RAIN);
    if (strstr(g_weather_desc, "阵雨")) return l10n64_ui(L10N_UI_WX_SHOWERS);
    if (strstr(g_weather_desc, "雨")) return l10n64_ui(L10N_UI_WX_RAIN);
    if (strstr(g_weather_desc, "冰雹")) return l10n64_ui(L10N_UI_WX_HAIL);
    if (strstr(g_weather_desc, "大雪")) return l10n64_ui(L10N_UI_WX_HEAVY_SNOW);
    if (strstr(g_weather_desc, "中雪")) return l10n64_ui(L10N_UI_WX_SNOW);
    if (strstr(g_weather_desc, "小雪")) return l10n64_ui(L10N_UI_WX_LIGHT_SNOW);
    if (strstr(g_weather_desc, "雪")) return l10n64_ui(L10N_UI_WX_SNOW);
    if (strstr(g_weather_desc, "雾")) return l10n64_ui(L10N_UI_WX_FOG);
    if (strstr(g_weather_desc, "霾")) return l10n64_ui(L10N_UI_WX_HAZE);
    if (strstr(g_weather_desc, "沙")) return l10n64_ui(L10N_UI_WX_DUST);
    if (strstr(g_weather_desc, "风")) return l10n64_ui(L10N_UI_WX_WINDY);
    return l10n64_ui(L10N_UI_WX_CURRENT);
}

/* 天气小部件 */
static void hs_weather_widget_render(void)
{
    int wx = g_shell.screen_width - hs_sx(g_shell.ui.weather_margin_right);
    int wy = g_shell.screen_height - hs_sy(g_shell.ui.weather_margin_bottom);
    int ww = hs_sx(g_shell.ui.weather_width);
    int wh = hs_sy(g_shell.ui.weather_height);

    /* 天气卡从整块琥珀改成纸面便签。琥珀只留左上角一条 2px 短线做强调，
     * 否则右下角会出现一块比顶栏还亮的色块，抢掉纸墨路线的主次。 */
    hs_fill_rounded_rect(wx, wy, ww, wh, hs_s(g_shell.ui.corner_radius),
                            g_shell.colors.window_bg);
    hs_draw_rounded_rect(wx, wy, ww, wh, hs_s(g_shell.ui.corner_radius),
                            g_shell.colors.border);
    hs_fill_rounded_rect(wx + hs_sx(14), wy + hs_sy(9), hs_sx(18), hs_sy(2),
                            hs_s(1), g_shell.colors.accent);

    void *fb = hs_get_framebuffer();
    uint32_t fg = g_shell.colors.window_fg;
    uint32_t sec = g_shell.colors.text_secondary;

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       wx + hs_sx(14), wy + hs_sy(16), l10n64_ui(L10N_UI_WX_TITLE),
                       sec, hs_s(11));

    /* V0.56.1: 取数失败/尚未返回时给明确占位。旧实现直接画空字符串,
     * 卡片只剩一块纯色方块, 看不出是"没数据"还是"渲染坏了"。 */
    /* V0.57.0: 取到响应但字段没解析出来时, g_weather_ok 已是 1 而两个字符串还是空串,
     * 卡片就退化成一块纯色方块 —— 看起来像"没接数据"或"渲染坏了"。按字段回退占位。 */
    if (!g_weather_ok || !g_weather_temp[0]) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           wx + hs_sx(14), wy + hs_sy(38), l10n64_ui(L10N_UI_WX_NO_NETWORK),
                           fg, hs_s(12));
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           wx + hs_sx(14), wy + hs_sy(88), l10n64_ui(L10N_UI_WX_CITY_CHANGDE),
                           sec, hs_s(10));
        return;
    }

    const char *tstr = g_weather_temp;
    int tf = hs_s(g_shell.ui.weather_temp_font);
    int tx = wx + hs_sx(14);
    int ty = wy + hs_sy(28);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       tx, ty, (char *)tstr, g_shell.colors.accent, tf);

    /* TTF 子集缺 "°"：和顶栏一样用同色小圆点补出度数。
     * 旧版只画裸 "18"，右下角看起来像没渲染完。 */
    int tw = hs_text_width(tstr, tf);
    hs_fill_circle(tx + tw + hs_sx(2), ty + hs_sy(8), hs_s(2), g_shell.colors.accent);

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       wx + hs_sx(14), wy + hs_sy(64),
                       (char *)hs_weather_condition_text(), fg,
                       hs_s(g_shell.ui.weather_desc_font));

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       wx + hs_sx(14), wy + hs_sy(88), l10n64_ui(L10N_UI_WX_CITY_CHANGDE),
                       sec, hs_s(10));
}

/* 左侧三标签侧边栏 */
/* 侧边栏当前标签（定义在文件开头前向声明处初始化） */

/* 锁屏状态 */
static int g_locked = 0;       /* 0=桌面, 1=锁屏, 2=登录, 3=解锁淡出 */
static int g_lock_reveal_t = 0;       /* 0=锁屏时钟, 100=登录 UI */
static int g_lock_reveal_target = 0;

/* 锁屏动画统一按墙钟时间推进，而不是按渲染帧数。
 * QEMU TCG 下 1080p 全屏混合一帧可能 100~250ms，旧的 step=4 会变成
 * 25 帧 × 每帧 100ms+，肉眼就是 3~5 秒。这里固定 320ms 完成，
 * 帧率低时允许跳帧，但不允许把动画时长拖长。 */
#define LOCK_ANIM_MS 320
static uint64_t g_lock_anim_t0 = 0;
static int g_lock_anim_from = 0;
static int g_lock_fade_mid_logged = 0;

static void hs_lock_anim_begin(int from, int target)
{
    extern uint64_t pit64_get_ms(void);
    g_lock_anim_from = from;
    g_lock_reveal_t = from;
    g_lock_reveal_target = target;
    g_lock_anim_t0 = pit64_get_ms();
    g_lock_fade_mid_logged = 0;
    g_content_dirty = 1;
}

#ifdef __x86_64__
/* cmdline hepu.lock=0 关闭开机锁屏(与保护模式共用 bootopts 解析管道) */
extern int bootopts_lock_disabled(void);

/* 锁屏关闭判定: cmdline hepu.lock=0 或 /system.conf lock=0, 任一为真则不锁;
 * 两者都没有则默认开机锁屏。UEFI 引导器不回传 cfg cmdline, 配置文件是
 * UEFI 路径下的等价开关。 */
static int lock_cfg_disabled(void)
{
    if (bootopts_lock_disabled()) return 1;
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    char lbuf[512];
    int ln = ext2_64_read_file("/system.conf", (uint8_t *)lbuf, sizeof(lbuf) - 1);
    if (ln > 0) {
        lbuf[ln] = 0;
        for (int i = 0; i + 6 <= ln; i++) {
            if (lbuf[i]=='l' && lbuf[i+1]=='o' && lbuf[i+2]=='c' && lbuf[i+3]=='k' &&
                lbuf[i+4]=='=' && lbuf[i+5]=='0') return 1;
        }
    }
    return 0;
}
#else
/* 32 位：有 account.conf 密码才默认锁屏；没有密码的旧镜像保持直进桌面。
 * /system.conf 里显式 lock=0 仍可关闭（与 64 位语义一致）。 */
static int lock_cfg_disabled(void)
{
    extern int auth64_is_configured(void);
    extern int ide_ext2_read_file(const char *dir, const char *name, char *buf, int max);
    extern void serial_puts(uint16_t port, const char *s);

    if (!auth64_is_configured()) {
        serial_puts(0x3F8, "[LOCK] boot lock disabled (32-bit no password)\n");
        return 1;
    }

    {
        char lbuf[512];
        int ln = ide_ext2_read_file("/", "system.conf", lbuf, (int)sizeof(lbuf) - 1);
        if (ln > 0) {
            lbuf[ln] = 0;
            for (int i = 0; i + 6 <= ln; i++) {
                if (lbuf[i]=='l' && lbuf[i+1]=='o' && lbuf[i+2]=='c' && lbuf[i+3]=='k' &&
                    lbuf[i+4]=='=' && lbuf[i+5]=='0') {
                    serial_puts(0x3F8, "[LOCK] boot lock disabled (32-bit system.conf lock=0)\n");
                    return 1;
                }
            }
        }
    }
    serial_puts(0x3F8, "[LOCK] booting to lock screen (32-bit)\n");
    return 0;
}
#endif

static char g_password[32] = {0};
static int g_password_len = 0;
static int g_vkb_visible = 0;  /* V0.13.39: 锁屏虚拟键盘 */
static int g_login_err = 0;     /* 认证失败标记: 登录页显示错误提示, 不退回锁屏 */
static int g_login_acct_idx = 0; /* M67: 登录页当前账户索引, 0=机主/无账户 */

#ifdef __x86_64__
extern int auth64_is_configured(void);
extern const char *auth64_user_name(void);
extern void auth64_session_set(const char *name, int role);
extern void auth64_session_clear(void);
extern int accounts64_user_count(void);
extern const char *accounts64_name_at(int idx);
extern int accounts64_authenticate(const char *name, const char *pass);

/* 登录页账户数：已配置的机主 + /users.conf 里的附加账户。 */
static int hs_login_account_count(void)
{
    int n = auth64_is_configured() ? 1 : 0;
    int extra = accounts64_user_count();
    if (extra < 0) extra = 0;
    return n + extra;
}
static const char *hs_login_account_name(int idx)
{
    int owner = auth64_is_configured() ? 1 : 0;
    if (owner && idx == 0) {
        const char *u = auth64_user_name();
        return (u && u[0]) ? u : "hepu";
    }
    const char *u = accounts64_name_at(idx - owner);
    return u ? u : "hepu";
}
static int hs_login_is_owner(int idx) { return auth64_is_configured() && idx == 0; }
#else
static int hs_login_account_count(void) { return 1; }
static const char *hs_login_account_name(int idx) { (void)idx; return "hepu"; }
static int hs_login_is_owner(int idx) { (void)idx; return 1; }
#endif
/* V0.55.1: 虚拟键盘尚未实现 shift 状态(该变量从未被读写), 已移除声明。 */

/* 登录提交认证: 三分支。
 * ① 未配置账户(首次启动没有 hash) → 放行进桌面;
 * ② 已配置 → auth64 sha256 比对密码;
 * ③ 比对失败 → 留在登录页, 由调用方清空密码并置错误提示(不退回锁屏)。
 * 返回 1=放行解锁, 0=认证失败留在登录页。
 *
 * 注意: auth64_verify_password 在 g_hash 为空时返回 0(失败), 所以必须先判
 * is_configured, 绝不能无条件接上去。32 位没有 auth64 且故意不开锁屏, 走
 * #else 保持旧的直接解锁行为, 否则 32 位链接会断。 */
static int hs_login_submit(void)
{
#ifdef __x86_64__
    if (!g_password[0] && hs_login_account_count() > 0) return 0;
    int count = hs_login_account_count();
    if (count > 0 && g_login_acct_idx >= count) g_login_acct_idx = 0;

    if (count == 0) {
        vga_puts("[LOCK] auth ok (no account configured), starting unlock fade\n");
        auth64_session_clear();
        return 1;
    }
    const char *user = hs_login_account_name(g_login_acct_idx);
    if (hs_login_is_owner(g_login_acct_idx)) {
        if (auth64_verify_password(g_password)) {
            vga_printf("[LOCK] auth ok user=%s (owner), starting unlock fade\n", user);
            auth64_session_clear();
            return 1;
        }
    } else {
        int role = accounts64_authenticate(user, g_password);
        if (role >= 0) {
            vga_printf("[LOCK] auth ok user=%s role=%d, starting unlock fade\n", user, role);
            auth64_session_set(user, role);
            return 1;
        }
    }
    vga_printf("[LOCK] login: auth failed user=%s\n", user);
    return 0;
#else
    extern int auth64_is_configured(void);
    extern int auth64_verify_password(const char *pass);
    extern void serial_puts(uint16_t port, const char *s);

    if (!auth64_is_configured()) {
        vga_puts("[LOCK] auth ok (32-bit no account password), starting unlock fade\n");
        serial_puts(0x3F8, "[LOCK] auth ok (32-bit no account password)\n");
        return 1;
    }
    if (auth64_verify_password(g_password)) {
        vga_puts("[LOCK] auth ok (32-bit), starting unlock fade\n");
        serial_puts(0x3F8, "[LOCK] auth ok (32-bit), starting unlock fade\n");
        return 1;
    }
    vga_puts("[LOCK] login: auth failed (32-bit)\n");
    serial_puts(0x3F8, "[LOCK] login: auth failed (32-bit)\n");
    return 0;
#endif
}

/* 认证通过: 进入解锁淡出(桌面在下面, 登录层按进度退场)。 */
static void hs_login_unlock(void)
{
    g_locked = 3;
    hs_lock_anim_begin(100, 0);
    g_password_len = 0;
    g_password[0] = 0;
    g_vkb_visible = 0;
    g_login_err = 0;
    g_content_dirty = 1;
    vga_puts("[LOCK] state: login -> unlocking (fade)\n");
}

/* 认证失败: 留在登录页(g_locked 仍为 2), 清空已输入密码, 置错误提示 */
static void hs_login_reject(void)
{
    g_password_len = 0;
    g_password[0] = 0;
    g_login_err = 1;
}

/* 是否需要登录口令：已配置账户才走登录页；首启无账户（无密码）时
 * 锁屏单击/任意键直接淡出到桌面，避免“点击解锁”后还要空回车。 */
static int hs_lock_needs_login(void)
{
#ifdef __x86_64__
    return hs_login_account_count() > 0;
#else
    extern int auth64_is_configured(void);
    return auth64_is_configured() != 0;
#endif
}

/* 锁屏态的统一入口：点击/按键共用，保证文案、日志和无密码路径一致。 */
static void hs_lock_begin_login(const char *via)
{
    if (!hs_lock_needs_login()) {
        vga_printf("[LOCK] state: lock -> unlocking (no password, %s)\n",
                   via ? via : "click");
        if (hs_login_submit()) {
            hs_login_unlock();
            return;
        }
    }
    g_locked = 2;
    hs_lock_anim_begin(0, 100);
    g_password_len = 0;
    g_password[0] = 0;
    g_login_err = 0;
    g_content_dirty = 1;
    vga_printf("[LOCK] state: lock -> login (%s)\n", via ? via : "click");
}

/* 锁屏界面：模糊背景+大时钟 */
/* 文本宽度: 64 位用 TTF advance, 32 位回退到 font64 的 8x16 度量。 */
static int hs_text_width(const char *s, int size)
{
#ifdef __x86_64__
    return gfx64_measure_text(s, size);
#else
    extern uint32_t font64_get_string_width(const char *str, uint16_t size);
    return (int)font64_get_string_width(s, (uint16_t)size);
#endif
}

/* ============================================================================
 * 锁屏快照 + 揭示动画
 *
 * 参考 Clavis `Modules/Lock`: 进入锁屏时冻结桌面帧, 降采样后做真模糊, 点击
 * 时钟时时钟/提示溶解, 头像与密码框溶解进入; 认证成功后整层淡出, 露出桌面。
 * 快照只存 1/4 分辨率(480x270 @1920x1080, 约 0.5MB), 避免再吃一张全屏帧。
 * 启动直接进锁屏时没有桌面帧可冻结, 回退到壁纸+暗色玻璃, 不伪造快照。
 * ========================================================================== */
#define LOCK_SNAP_DIV 4

static uint32_t *g_lock_snap = 0;
static int g_lock_snap_w = 0, g_lock_snap_h = 0;

static void hs_lock_snapshot_free(void)
{
    if (g_lock_snap) { kfree(g_lock_snap); g_lock_snap = 0; }
    g_lock_snap_w = g_lock_snap_h = 0;
}

/* 从当前前台帧取 1/4 快照。先做 4x4 盒式降采样, 再做两遍 3x3 模糊:
 * 低分辨率下两遍盒模糊已足够盖掉文字边缘, 又不会把窗口轮廓糊成一片。 */
static void hs_lock_snapshot_capture(void)
{
    uint32_t *fb = (uint32_t *)hs_get_framebuffer();
    int w = g_shell.screen_width, h = g_shell.screen_height;
    if (!fb || w <= 0 || h <= 0) return;

    int sw = w / LOCK_SNAP_DIV;
    int sh = h / LOCK_SNAP_DIV;
    if (sw < 8) sw = 8;
    if (sh < 8) sh = 8;

    hs_lock_snapshot_free();
    g_lock_snap = (uint32_t *)kmalloc((uint64_t)sw * sh * 4);
    if (!g_lock_snap) {
        vga_puts("[LOCK] snapshot alloc failed, fallback wallpaper\n");
        return;
    }

    for (int y = 0; y < sh; y++) {
        int sy0 = y * h / sh;
        int sy1 = (y + 1) * h / sh;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < sw; x++) {
            int sx0 = x * w / sw;
            int sx1 = (x + 1) * w / sw;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            uint64_t r = 0, g = 0, b = 0, n = 0;
            int step_y = (sy1 - sy0) > 4 ? (sy1 - sy0) / 4 : 1;
            int step_x = (sx1 - sx0) > 4 ? (sx1 - sx0) / 4 : 1;
            for (int yy = sy0; yy < sy1; yy += step_y) {
                const uint32_t *row = fb + (uint64_t)yy * w;
                for (int xx = sx0; xx < sx1; xx += step_x) {
                    uint32_t q = row[xx];
                    r += (q >> 16) & 0xFF;
                    g += (q >> 8) & 0xFF;
                    b += q & 0xFF;
                    n++;
                }
            }
            if (!n) n = 1;
            g_lock_snap[y * sw + x] = (uint32_t)((r / n) << 16) |
                                      (uint32_t)((g / n) << 8) |
                                      (uint32_t)(b / n);
        }
    }

    uint32_t *tmp = (uint32_t *)kmalloc((uint64_t)sw * sh * 4);
    if (tmp) {
        for (int pass = 0; pass < 2; pass++) {
            for (int y = 0; y < sh; y++) {
                for (int x = 0; x < sw; x++) {
                    uint64_t r = 0, g = 0, b = 0, n = 0;
                    for (int dy = -1; dy <= 1; dy++) {
                        int yy = y + dy; if (yy < 0) yy = 0; if (yy >= sh) yy = sh - 1;
                        for (int dx = -1; dx <= 1; dx++) {
                            int xx = x + dx; if (xx < 0) xx = 0; if (xx >= sw) xx = sw - 1;
                            uint32_t q = g_lock_snap[yy * sw + xx];
                            r += (q >> 16) & 0xFF; g += (q >> 8) & 0xFF; b += q & 0xFF; n++;
                        }
                    }
                    tmp[y * sw + x] = (uint32_t)((r / n) << 16) |
                                      (uint32_t)((g / n) << 8) | (uint32_t)(b / n);
                }
            }
            for (int i = 0; i < sw * sh; i++) g_lock_snap[i] = tmp[i];
        }
        kfree(tmp);
    }

    g_lock_snap_w = sw;
    g_lock_snap_h = sh;
    vga_printf("[LOCK] snapshot %dx%d blur=2\n", sw, sh);
}

/* 所有进入锁屏的路径共用: 先冻结桌面, 再切状态。 */
static void hs_lock_enter(void)
{
    if (g_locked != 0) return;
    /* 桌面自己的大时钟如果留在快照里, 会和锁屏中央时钟形成两个时钟。
     * 面板注册表每帧会被重初始化, 所以不能用 enabled 临时关; 用绘制层标志,
     * 强制重画一帧后再取快照, 随后立即恢复标志并切进锁屏。 */
    g_snapshot_hide_clock = 1;
    vga_printf("[LOCK] snapshot prep hide=%d dirty=%d\n", g_snapshot_hide_clock, g_content_dirty);
    g_content_dirty = 1;   /* 强制全量重画, 否则 hpdesk_render 会走跳帧路径 */
    hpdesk_render();
    hs_lock_snapshot_capture();
    g_snapshot_hide_clock = 0;
    g_locked = 1;
    g_lock_reveal_t = 0;
    g_lock_reveal_target = 0;
    g_lock_anim_t0 = 0;
    g_lock_anim_from = 0;
    g_lock_fade_mid_logged = 0;
    g_password_len = 0;
    g_password[0] = 0;
    g_vkb_visible = 0;
    g_login_err = 0;
    g_login_acct_idx = 0;
#ifdef __x86_64__
    auth64_session_clear();   /* 注销回到机主身份，防止附加账户会话泄漏到下一次桌面 */
#endif
    g_content_dirty = 1;
    vga_puts("[LOCK] state: desktop -> lock (snapshot frozen)\n");
}

/* 每帧按时间推进揭示/解锁进度；解锁淡出到 0 后正式回到桌面。 */
static void hs_lock_tick(void)
{
    if (g_lock_reveal_t == g_lock_reveal_target) return;
    extern uint64_t pit64_get_ms(void);
    uint64_t now = pit64_get_ms();
    if (g_lock_anim_t0 == 0) {
        g_lock_anim_t0 = now;
        g_lock_anim_from = g_lock_reveal_t;
    }
    uint64_t elapsed = now - g_lock_anim_t0;
    int target = g_lock_reveal_target;
    int t;
    if (elapsed >= LOCK_ANIM_MS) {
        t = target;
    } else {
        /* elapsed<320, span<=100，乘积只有 3.2 万；保持 32 位运算，
         * 避免 32 位内核链接 __divdi3。 */
        int span = target - g_lock_anim_from;
        t = g_lock_anim_from + (int)((int32_t)span * (int32_t)elapsed / (int32_t)LOCK_ANIM_MS);
    }
    if (t < 0) t = 0;
    if (t > 100) t = 100;
    if (t != g_lock_reveal_t) g_content_dirty = 1;
    g_lock_reveal_t = t;
    if (g_locked == 2 && g_lock_reveal_t == 100 && g_lock_reveal_target == 100) {
        vga_puts("[LOCK] reveal done (login ui)\n");
    }
    if (g_locked == 3 && !g_lock_fade_mid_logged && g_lock_reveal_t <= 52) {
        g_lock_fade_mid_logged = 1;
        vga_puts("[LOCK] fade mid (desktop 52% visible)\n");
    }
    if (g_locked == 3 && g_lock_reveal_t == 0) {
        g_locked = 0;
        hs_lock_snapshot_free();
        g_content_dirty = 1;
        vga_puts("[LOCK] state: login -> desktop (unlock fade done)\n");
    }
    if (g_lock_reveal_t == g_lock_reveal_target) g_lock_anim_t0 = 0;
}

/* 1/4 快照按最近邻放大 + 固定暗色玻璃。alpha<255 时与当前桌面帧混合,
 * 用于认证成功后的整层淡出。 */
static void hs_lock_backdrop_render_alpha(int alpha)
{
    int w = g_shell.screen_width, h = g_shell.screen_height;
    if (alpha <= 0) return;

    if (g_lock_snap && g_lock_snap_w > 0 && g_lock_snap_h > 0) {
        uint32_t *fb = (uint32_t *)hs_get_framebuffer();
        if (!fb) return;
        for (int y = 0; y < h; y++) {
            int sy = y * g_lock_snap_h / h;
            if (sy >= g_lock_snap_h) sy = g_lock_snap_h - 1;
            const uint32_t *srow = g_lock_snap + sy * g_lock_snap_w;
            for (int x = 0; x < w; x++) {
                int sx = x * g_lock_snap_w / w;
                if (sx >= g_lock_snap_w) sx = g_lock_snap_w - 1;
                uint32_t q = srow[sx];
                int r = ((int)((q >> 16) & 0xFF) * 97 + 10 * 158) / 255;
                int g = ((int)((q >> 8) & 0xFF) * 97 + 24 * 158) / 255;
                int b = ((int)(q & 0xFF) * 97 + 32 * 158) / 255;
                uint32_t out = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                if (alpha >= 250) fb[(uint64_t)y * w + x] = out;
                else hs_blend_pixel(x, y, out, alpha);
            }
        }
        return;
    }

    /* 无快照(开机直接进锁屏): 纸面回退。壁纸只留 10% 作为极浅的纸纹,
     * 不再压成深色玻璃 —— 黑墨开机之后第一屏应当是纸, 不是第二块黑屏。 */
    uint32_t base = 0xFFF0EBE0u;
    if (!hs_wallpaper_png()) {
        hs_fill_rect(0, 0, w, h, 0xF0EBE0);
        return;
    }
    uint8_t *src = g_wp_is_jpeg ? g_wp_jpg.rgba : g_wp_png.rgba;
    int sw = (int)(g_wp_is_jpeg ? g_wp_jpg.width : g_wp_png.width);
    int sh = (int)(g_wp_is_jpeg ? g_wp_jpg.height : g_wp_png.height);
    if (!src || sw <= 0 || sh <= 0) {
        hs_fill_rect(0, 0, w, h, g_shell.colors.bg);
        return;
    }

    int dw = w, dh = (int)((long)sh * w / (long)sw);
    if (dh < h) { dh = h; dw = (int)((long)sw * h / (long)sh); }
    int dx = (w - dw) / 2, dy = (h - dh) / 2;

    for (int y = 0; y < h; y += 2) {
        int sy = (y - dy) * sh / dh;
        int bh = (y + 2 <= h) ? 2 : 1;
        for (int x = 0; x < w; x += 2) {
            int sx = (x - dx) * sw / dw;
            int bw = (x + 2 <= w) ? 2 : 1;
            uint32_t out = base;
            if (sx >= 0 && sx < sw && sy >= 0 && sy < sh) {
                const uint8_t *q = src + (uint64_t)sy * sw * 4 + sx * 4;
                /* 24/255 的壁纸 + 231/255 的纸白: 只保留一点原来的明暗纹理,
                 * 避免锁屏变成一张完全平的死白纸。 */
                int r = ((int)q[0] * 24 + 240 * 231) / 255;
                int g = ((int)q[1] * 24 + 235 * 231) / 255;
                int b = ((int)q[2] * 24 + 224 * 231) / 255;
                out = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            }
            uint32_t *row = (uint32_t *)hs_get_framebuffer() + (uint64_t)y * w + x;
            for (int yy = 0; yy < bh; yy++)
                for (int xx = 0; xx < bw; xx++)
                    row[yy * w + xx] = out;
        }
    }
}

/* 圆角矩形/圆的 alpha 版本, 只给锁屏认证层使用; 普通绘制仍走不透明快速路径。 */
static void hs_fill_round_alpha(int x, int y, int w, int h, int r, uint32_t c, int alpha)
{
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int yy = 0; yy < h; yy++) {
        int dy = 0;
        if (yy < r) dy = r - yy;
        else if (yy > h - 1 - r) dy = yy - (h - 1 - r);
        int inset = dy ? hs_round_inset(dy, r) : 0;
        for (int xx = inset; xx < w - inset; xx++)
            hs_blend_pixel(x + xx, y + yy, c, alpha);
    }
}

static void hs_fill_circle_alpha(int cx, int cy, int r, uint32_t c, int alpha)
{
    if (r <= 0 || alpha <= 0) return;
    for (int yy = -r; yy <= r; yy++) {
        for (int xx = -r; xx <= r; xx++) {
            if (xx * xx + yy * yy <= r * r)
                hs_blend_pixel(cx + xx, cy + yy, c, alpha);
        }
    }
}

static void hs_lock_text_alpha(void *fb, int x, int y, const char *s,
                               uint32_t color, int size, int alpha)
{
    if (alpha <= 0 || !s) return;
    font64_set_alpha(alpha);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y, s, color, (uint16_t)size);
    font64_set_alpha(255);
}

/* 大时钟/日期/底部提示, alpha 由揭示进度驱动。 */
static void hs_lock_clock_render(int alpha)
{
    if (alpha <= 0) return;
    void *fb = hs_get_framebuffer();

    rtc64_local_time_t lt;
    rtc64_local_get_time(&lt);
    uint8_t hh = lt.hour;
    uint8_t mm = lt.minute;
    static int lock_clock_logged;
    if (!lock_clock_logged) {
        lock_clock_logged = 1;
        char utcs[24], locs[24];
        hs_dt_text(utcs, (int)rtc64_get_year(), (int)rtc64_get_month(),
                   (int)rtc64_get_day(), (int)rtc64_get_hours(),
                   (int)rtc64_get_minutes(), (int)rtc64_get_seconds());
        hs_dt_text(locs, (int)lt.year, (int)lt.month, (int)lt.day,
                   (int)lt.hour, (int)lt.minute, (int)lt.second);
        int need_login = hs_lock_needs_login();
        vga_printf("[TZ] lock clock utc=%s local=%s wd=%d offset=%d hint=%s\n",
                   utcs, locs, (int)lt.weekday, rtc64_get_utc_offset_min(),
                   need_login ? "signin" : "enter-desktop");
    }
    char time[16];
    time[0] = '0' + hh / 10; time[1] = '0' + hh % 10; time[2] = ':';
    time[3] = '0' + mm / 10; time[4] = '0' + mm % 10; time[5] = 0;
    int clock_size = hs_s(64);
    if (clock_size > 72) clock_size = 72;
    int clock_y = hs_sy(200);

    /* 纸面锁屏的品牌锚点: HEPU 字标放在大时钟上方, 版本号退到左下角。
     * 不抢时钟的主视觉, 但第一眼能看出这是 HepuOS 而不是任何一张壁纸。 */
    const char *mark = "HEPU";
    int mark_size = hs_s(15);
    int mark_w = hs_text_width(mark, mark_size);
    hs_lock_text_alpha(fb, (g_shell.screen_width - mark_w) / 2,
                       clock_y - hs_sy(56), mark, 0x3D3226, mark_size, alpha);

    int time_w = hs_text_width(time, clock_size);
    int clock_x = (g_shell.screen_width - time_w) / 2;
    hs_lock_text_alpha(fb, clock_x, clock_y, time, 0x3D3226, clock_size, alpha);

    char date[40];
    hs_date_label(date, (int)sizeof(date));
    int date_size = hs_s(20);
    int date_w = hs_text_width(date, date_size);
    hs_lock_text_alpha(fb, (g_shell.screen_width - date_w) / 2,
                       clock_y + clock_size + hs_sy(22), date, 0xC9A96E, date_size, alpha);

    extern const char *l10n64_tr(int id);
    const char *hint = l10n64_tr(hs_lock_needs_login() ? L10N_STR_LOCK_HINT
                                                        : L10N_STR_LOCK_HINT_NOPASS);
    int hint_size = hs_s(14);
    int hint_w = hs_text_width(hint, hint_size);
    hs_lock_text_alpha(fb, (g_shell.screen_width - hint_w) / 2,
                       g_shell.screen_height - hs_sy(80), hint, 0x8A7A66, hint_size, alpha);

    hs_lock_text_alpha(fb, hs_sx(40), g_shell.screen_height - hs_sy(40),
                       "HEPU OS " HEPU_OS_VERSION, 0x8A7A66, hs_s(11), alpha);
}

static void hs_lock_screen_render(void)
{
    int t = g_lock_reveal_t;
    if (t < 0) t = 0;
    if (t > 100) t = 100;
    hs_lock_backdrop_render_alpha(255);
    hs_lock_clock_render(255 - t * 255 / 100);
}

/* 登录认证 UI(头像/用户名/输入框/按钮/错误提示/右下角按钮/虚拟键盘)。
 * alpha 用于锁屏揭示与解锁淡出; hit 区域保持原几何, 不因动画偏移。 */
static void hs_login_ui_render(int alpha)
{
    if (alpha <= 0) return;
    void *fb = hs_get_framebuffer();
    int center_x = g_shell.screen_width / 2;
    int slide = (100 - alpha * 100 / 255) * hs_sy(14) / 100;

    int avatar_size = hs_s(96);
    int avatar_x = center_x - avatar_size / 2;
    int avatar_y = hs_sy(180) + slide;

    /* 登录页也留一个纸面品牌锚点，避免头像一出现就像通用登录模板。 */
    const char *mark = "HEPU";
    int mark_w = hs_text_width(mark, hs_s(12));
    hs_lock_text_alpha(fb, center_x - mark_w / 2, avatar_y - hs_sy(28),
                       mark, 0x8A7A66, hs_s(12), alpha);

    hs_fill_circle_alpha(avatar_x + avatar_size / 2, avatar_y + avatar_size / 2,
                         avatar_size / 2, g_shell.colors.accent, alpha);
    hs_lock_text_alpha(fb, avatar_x + hs_sx(33), avatar_y + hs_sy(25), "H",
                       hs_on_accent(), hs_s(48), alpha);

    int acct_n = hs_login_account_count();
    if (acct_n > 0 && g_login_acct_idx >= acct_n) g_login_acct_idx = 0;
    const char *username = hs_login_account_name(g_login_acct_idx);
    int name_w = hs_text_width(username, hs_s(20));
    hs_lock_text_alpha(fb, center_x - name_w / 2, avatar_y + avatar_size + hs_sy(20),
                       username, g_shell.colors.panel_fg, hs_s(20), alpha);
    if (acct_n > 1) {
        const char *hint = "TAB 切换账户";
        int hint_w = hs_text_width(hint, hs_s(11));
        hs_lock_text_alpha(fb, center_x - hint_w / 2, avatar_y + avatar_size + hs_sy(43),
                           hint, 0x8A7A66, hs_s(11), alpha);
    }

    int input_w = hs_sx(240);
    int input_h = hs_sy(36);
    int input_x = center_x - input_w / 2;
    int input_y = avatar_y + avatar_size + hs_sy(60);
    hs_fill_round_alpha(input_x, input_y, input_w, input_h, hs_s(8),
                        g_shell.colors.titlebar_bg, alpha);
    hs_stroke_round_blend(input_x, input_y, input_w, input_h, hs_s(8),
                          g_shell.colors.accent, alpha);

    int dot_y = input_y + (input_h - hs_sy(10)) / 2;
    for (int i = 0; i < g_password_len; i++) {
        hs_fill_round_alpha(input_x + hs_sx(20) + i * hs_sx(18), dot_y,
                            hs_s(10), hs_s(10), hs_s(5), g_shell.colors.panel_fg, alpha);
    }

    int btn_w = hs_sx(100);
    int btn_h = hs_sy(32);
    int btn_x = center_x - btn_w / 2;
    int btn_y = input_y + input_h + hs_sy(20);
    hs_fill_round_alpha(btn_x, btn_y, btn_w, btn_h, hs_s(8), g_shell.colors.accent, alpha);
    extern const char *l10n64_tr(int id);
    hs_lock_text_alpha(fb, btn_x + hs_sx(28), btn_y + hs_sy(8),
                       l10n64_tr(L10N_STR_LOGIN_BTN), hs_on_accent(), hs_s(16), alpha);

    hs_lock_text_alpha(fb, center_x - hs_sx(80), btn_y + btn_h + hs_sy(30),
                       l10n64_tr(L10N_STR_ESC_LOCK), 0x888888, hs_s(12), alpha);

    if (g_login_err) {
        hs_lock_text_alpha(fb, center_x - hs_sx(130), btn_y + btn_h + hs_sy(58),
                           l10n64_tr(L10N_STR_LOGIN_ERROR), 0xCC4444, hs_s(13), alpha);
    }

    /* 右下角 关机键 + 虚拟键盘键 */
    {
        int kb_x = g_shell.screen_width - hs_sx(200);
        int kb_y = g_shell.screen_height - hs_sy(120);
        hs_fill_round_alpha(kb_x, kb_y, hs_sx(88), hs_sy(34), hs_s(8),
                            g_shell.colors.titlebar_bg, alpha);
        hs_stroke_round_blend(kb_x, kb_y, hs_sx(88), hs_sy(34), hs_s(8),
                              g_shell.colors.accent, alpha);
        hs_lock_text_alpha(fb, kb_x + hs_sx(14), kb_y + hs_sy(8),
                           l10n64_tr(L10N_STR_VKB_BTN), g_shell.colors.panel_fg, hs_s(16), alpha);
        int po_x = kb_x + hs_sx(104);
        hs_fill_round_alpha(po_x, kb_y, hs_sx(88), hs_sy(34), hs_s(8), 0x7E443C, alpha);
        hs_stroke_round_blend(po_x, kb_y, hs_sx(88), hs_sy(34), hs_s(8),
                              g_shell.colors.accent, alpha);
        hs_lock_text_alpha(fb, po_x + hs_sx(20), kb_y + hs_sy(8), "PWR",
                           0xF0EBE0, hs_s(16), alpha);
    }

    /* 登录页保留和锁屏一致的版本脚注, 不是只出现在锁屏上。 */
    hs_lock_text_alpha(fb, hs_sx(40), g_shell.screen_height - hs_sy(40),
                       "HEPU OS " HEPU_OS_VERSION, 0x8A7A66, hs_s(11), alpha);

    if (g_vkb_visible) {
        static const char *vkb_rows[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
        static const int vkb_row_n[] = {10, 10, 9, 7};
        int kb_w = hs_sx(640);
        int kb_h = hs_sy(4 * 38 + 10);
        int kb_x = center_x - kb_w / 2;
        int kb_y = g_shell.screen_height - kb_h - hs_sy(16);
        hs_fill_round_alpha(kb_x - hs_sx(6), kb_y - hs_sy(6), kb_w + hs_sx(12),
                            kb_h + hs_sy(12), hs_s(12), 0x22201C, alpha);
        for (int r = 0; r < 4; r++) {
            int key_w = (kb_w - (vkb_row_n[r] - 1) * hs_sx(4)) / vkb_row_n[r];
            int row_x = kb_x + (kb_w - vkb_row_n[r] * key_w - (vkb_row_n[r] - 1) * hs_sx(4)) / 2;
            for (int c = 0; c < vkb_row_n[r]; c++) {
                int kx = row_x + c * (key_w + hs_sx(4));
                int ky = kb_y + r * hs_sy(38);
                hs_fill_round_alpha(kx, ky, key_w, hs_sy(32), hs_s(6),
                                    g_shell.colors.titlebar_bg, alpha);
                hs_lock_text_alpha(fb, kx + (key_w - hs_sx(14)) / 2, ky + hs_sy(7),
                                   vkb_rows[r] + c, g_shell.colors.panel_fg, hs_s(16), alpha);
            }
        }
        int bsw = hs_sx(76);
        int bsx = kb_x + kb_w - bsw;
        int bsy = kb_y + 3 * hs_sy(38);
        hs_fill_round_alpha(bsx, bsy, bsw, hs_sy(32), hs_s(6),
                            g_shell.colors.accent_pressed, alpha);
        hs_lock_text_alpha(fb, bsx + hs_sx(8), bsy + hs_sy(7), "DEL",
                           g_shell.colors.panel_fg, hs_s(16), alpha);
    }
}

/* 登录页: 时钟溶解 + 认证 UI 淡入。 */
static void hs_login_screen_render(void)
{
    int t = g_lock_reveal_t;
    if (t < 0) t = 0;
    if (t > 100) t = 100;
    hs_lock_backdrop_render_alpha(255);
    hs_lock_clock_render(255 - t * 255 / 100);
    hs_login_ui_render(t * 255 / 100);
}

/* 认证成功后的淡出覆盖层: 桌面已经画在下面, 登录层按 alpha 退场。 */
static void hs_unlock_overlay_render(void)
{
    int t = g_lock_reveal_t;
    if (t <= 0) return;
    if (t > 100) t = 100;
    hs_lock_backdrop_render_alpha(t * 255 / 100);
    hs_login_ui_render(t * 255 / 100);
}

/* V0.59.2: 通用细滚动条。
 * 之前只有侧栏 Apps 页手绘了一处滑块, 其余窗口(终端/文件管理器/任务管理器)
 * 全靠滚轮或键盘滚, 屏幕上没有任何"还能往下滚"的提示, 用户看窗口以为内容
 * 就这么多。抽成公共函数后每个窗口调用同一份画法, 粗细/颜色/圆角一致。
 *
 * thumb 高度按 视口/(视口+可滚量) 折算, 最小 16px 基准, 否则内容一长滑块
 * 会细到看不见。 */
void hs_scrollbar_draw(int x, int track_y, int track_h, int offset, int max_scroll)
{
    if (max_scroll <= 0 || track_h <= 8) return;
    void *fb = hs_get_framebuffer();
    (void)fb;
    int W = g_shell.screen_width, H = g_shell.screen_height;
    (void)W; (void)H;
    int bw = hs_sx(3);
    hs_fill_rounded_rect(x, track_y, bw, track_h, hs_s(2), g_shell.colors.border);
    int thumb_h = track_h * track_h / (track_h + hs_sy(max_scroll));
    int min_h = hs_sy(16);
    if (thumb_h < min_h) thumb_h = min_h;
    if (thumb_h > track_h) thumb_h = track_h;
    int span = track_h - thumb_h;
    int thumb_y = track_y + (max_scroll > 0 ? span * offset / max_scroll : 0);
    if (thumb_y < track_y) thumb_y = track_y;
    if (thumb_y > track_y + span) thumb_y = track_y + span;
    hs_fill_rounded_rect(x, thumb_y, bw, thumb_h, hs_s(2), g_shell.colors.accent);
}

/* V0.55: 侧栏内容高度(基准单位) — 内容超出可视区的高度即可滚动量 */
static int hs_sidebar_max_scroll(int tab)
{
    int content;
    if (tab == 0) {
        /* Apps: 标题 35 + 行数*88 (行高对齐 Clavis cell 间距) */
        int rows = (g_shell.app_count + 2) / 3;
        content = 35 + rows * 88;
    } else if (tab == 1) {
        content = 35 + 28 + 28 + 40 + 24 + 20 + 20 + 20;  /* Weather 固定行 */
    } else {
        content = 40 + 70 + 24 + 18 + 30 + 40;            /* Weather 固定行 */
    }
    int visible = g_shell.ui.sidebar_height - 52 - 12;    /* 内容顶 52, 底留 12 */
    int maxs = content - visible;
    return maxs > 0 ? maxs : 0;
}

/* V0.55: 侧栏滚轮 — 指针在侧栏内且当前页可滚动时消费, 返回 1 */
static int hs_sidebar_handle_wheel(int wheel)
{
    if (!hs_panel_is_enabled("sidebar")) return 0;
    int sx = hs_sx(g_shell.ui.sidebar_x);
    int sy = hs_sy(g_shell.ui.sidebar_y);
    int sw = hs_sx(g_shell.ui.sidebar_width);
    int sh = hs_sy(g_shell.ui.sidebar_height);
    /* 高倍缩放下外框会超出屏幕(150% 时 sy=150 + sh=1500 > 1536),
     * 导致面板底部被裁、内容被迫滚动、并挤压底部 dock。外框必须钳制在屏内。
     * 宽度同理: 侧栏 + Quick Controls 两栏在高倍缩放下会重叠。 */
    {
        int max_sh = g_shell.screen_height - sy - hs_sy(16);
        if (max_sh > 0 && sh > max_sh) sh = max_sh;
        int max_sw = g_shell.screen_width * 2 / 5;
        if (max_sw > 0 && sw > max_sw) sw = max_sw;
    }
    if (g_shell.mouse_x < sx || g_shell.mouse_x > sx + sw ||
        g_shell.mouse_y < sy || g_shell.mouse_y > sy + sh)
        return 0;
    int maxs = hs_sidebar_max_scroll(g_sidebar_tab);
    if (maxs <= 0) return 0;
    g_sidebar_scroll += (wheel < 0) ? 24 : -24;
    if (g_sidebar_scroll > maxs) g_sidebar_scroll = maxs;
    if (g_sidebar_scroll < 0) g_sidebar_scroll = 0;
    return 1;
}

/* V0.56.2: Apps 页图标网格的单元位置。
 * 渲染与点击必须用同一套公式 —— 否则会出现"看得见却点不到"的错位。
 * 返回 1 表示该单元完全落在可视区域内(可点击/可绘制)。 */
/* M4: 内部应用名固定为英文（窗口匹配/命令依赖），显示名按语言映射。
 * 中文短名已控制在 4–5 字内，避免侧栏 48px 图标 tile 下压字。 */
static const char *hs_app_display_name(const char *name)
{
    static const char *names[] = {
        "Terminal", "Files", "Browser", "Settings", "Editor",
        "Calculator", "Notes", "Task Manager", "App Store", "About",
        "Device Manager", "Disk Manager", "Log Viewer"
    };
    if (!name) return "";
    for (int i = 0; i < 13; i++) {
        if (strcmp(name, names[i]) == 0) return l10n64_ui(L10N_UI_APP_TERMINAL + i);
    }
    return name;
}

/* 应用名: 短名一行; 带空格且总长 >10 时拆两行(如 Task Manager / Device Manager),
 * 每行按图标 tile 中心对齐, 不再截成 "Task Manag" 或在 120px 单元格里互相压字。 */
static void hs_app_label_draw(int ax, int ay, const char *name)
{
    const char *disp = hs_app_display_name(name);
    char l1[32], l2[32];
    int n1 = 0, n2 = 0, len = 0, sp = -1;
    while (disp[len]) { if (disp[len] == ' ') { sp = len; break; } len++; }
    if (sp >= 0) { while (len < 48 && disp[len]) len++; }
    if (sp > 0 && len > 10) {
        for (int i = 0; i < sp && n1 < 31; i++) l1[n1++] = disp[i];
        for (int i = sp + 1; disp[i] && n2 < 31; i++) l2[n2++] = disp[i];
    } else {
        for (int i = 0; disp[i] && n1 < 31; i++) l1[n1++] = disp[i];
    }
    l1[n1] = 0; l2[n2] = 0;

    int fs = hs_s(10);
    int tw = hs_text_width(l1, fs);
    font64_draw_string(hs_get_framebuffer(), g_shell.screen_width, g_shell.screen_height,
                       ax + hs_s(24) - tw / 2, ay + hs_sy(54), l1,
                       g_shell.colors.panel_fg, (uint16_t)fs);
    if (l2[0]) {
        tw = hs_text_width(l2, fs);
        font64_draw_string(hs_get_framebuffer(), g_shell.screen_width, g_shell.screen_height,
                           ax + hs_s(24) - tw / 2, ay + hs_sy(54) + hs_sy(16), l2,
                           g_shell.colors.panel_fg, (uint16_t)fs);
    }
}

static int hs_apps_cell_pos(int i, int *ax, int *ay)
{
    int sx = hs_sx(g_shell.ui.sidebar_x);
    int sy = hs_sy(g_shell.ui.sidebar_y);
    int sh = hs_sy(g_shell.ui.sidebar_height);
    /* tab_y(12) + 40(内容起点) + 35(标题 "Applications" 占位) */
    int content_y = sy + hs_sy(12) + hs_sy(40) + hs_sy(35);

    int scroll = hs_sy(g_sidebar_scroll);
    int clip_top = content_y;
    int clip_bot = sy + sh - hs_sy(8);
    int row_h = hs_sy(88);

    int x = sx + hs_sx(20) + (i % 3) * hs_sx(80);
    int y = content_y + (i / 3) * row_h - scroll;
    if (ay) *ay = y;
    if (ax) *ax = x;
    return (y >= clip_top && y + hs_sy(70) <= clip_bot);
}

static void hs_sidebar_render(void)
{
    int sx = hs_sx(g_shell.ui.sidebar_x);
    int sy = hs_sy(g_shell.ui.sidebar_y);
    int sw = hs_sx(g_shell.ui.sidebar_width);
    int sh = hs_sy(g_shell.ui.sidebar_height);

    /* 外框必须落在屏内。注意: 命中测试函数里此前已有一份同样的钳制, 但渲染
     * 这一份之前漏了 —— 150% 时面板仍是 150+1500=1650 > 1536, 底部被屏裁,
     * 只是没有滚动条所以看不出来。两处必须用一致的公式。 */
    {
        int max_sh = g_shell.screen_height - sy - hs_sy(16);
        if (max_sh > 0 && sh > max_sh) sh = max_sh;
        int max_sw = g_shell.screen_width * 2 / 5;
        if (max_sw > 0 && sw > max_sw) sw = max_sw;
    }

    /* 收起态：只画贴左边缘的一条圆角把手（点它展开）。面板本身仍 enabled，
     * 因此不需要动 panel_registry，也不用担心 F7 全隐与折叠两种状态打架。 */
    if (g_sidebar_collapsed) {
        void *fbc = hs_get_framebuffer();
        int hw = hs_sx(16), hh = hs_sy(104);
        int hx = sx, hy = sy + sh / 2 - hh / 2;
        /* 把手继承主题表面色，不再固定浅紫。之前浅紫和纸面/深色主题都对不上，
         * 截图里左侧会像一条突兀的色块；现在与标题栏同色，边框和箭头走主题前景。 */
        hs_fill_rounded_rect(hx, hy, hw, hh, hs_s(7),
                                g_shell.colors.titlebar_bg | 0xFF000000u);
        hs_draw_rounded_rect(hx, hy, hw, hh, hs_s(7),
                                g_shell.colors.border | 0xFF000000u);
        font64_draw_string(fbc, g_shell.screen_width, g_shell.screen_height,
                           hx + hs_sx(5), hy + hh / 2 - hs_sy(9), ">",
                           g_shell.colors.panel_fg, hs_s(15));
        return;
    }

    /* 渲染侧探针: 第 60 帧打一次(避开首帧 pct 尚未稳定的阶段)。
     * 首帧 [GEOM] 按配置算出 200% / 侧栏 819x1272 / 底 1472, 但截图里面板底边
     * 只到 y~1105 —— 说明渲染时的 pct 与该帧不同。这里把渲染函数自己的
     * pct 与四个边界一起打出来, 三组数字对齐后差异才有解释。 */
    {
        static int probed = 0;
        if (!probed && g_frame_no >= 60) {
            probed = 1;
            vga_printf("[GEOM-RENDER] frame=%d pct=%d sidebar sx=%d sy=%d sw=%d sh=%d bottom=%d\n",
                       g_frame_no, g_ui_scale_pct, sx, sy, sw, sh, sy + sh);
        }
    }

    /* 侧边栏背景（毛玻璃效果） */
    hs_fill_rounded_rect(sx, sy, sw, sh, hs_s(g_shell.ui.corner_radius), g_shell.colors.window_bg);
    hs_draw_rounded_rect(sx, sy, sw, sh, hs_s(g_shell.ui.corner_radius), g_shell.colors.border);

    void *fb = hs_get_framebuffer();

    /* 标签栏 */
    int tab_y = sy + hs_sy(12);
    int tab_w = (sw - hs_sx(24) - hs_sx(28)) / 2;
    static const int tabs[2] = {L10N_UI_WX_APPS, L10N_UI_WX_TAB_WEATHER};
    for (int i = 0; i < 2; i++) {
        int tx = sx + hs_sx(12) + i * tab_w;
        /* V0.57.0: 悬停反馈 —— 未选中的标签在指针下轻微染上强调色 */
        int tab_hov = (g_shell.mouse_x >= tx && g_shell.mouse_x < tx + tab_w - hs_sx(4) &&
                       g_shell.mouse_y >= tab_y && g_shell.mouse_y < tab_y + hs_sy(28));
        uint32_t sel = g_shell.colors.accent;
        {
            /* 壁纸采样在深色壁纸下会给出很暗的 accent, 选中块与面板底几乎同色,
             * 深色字压深色底 -> 150% 实测整块"消失"。这里对过暗的 accent 亮化,
             * 并按其最终亮度选字色, 保证选中态始终可分辨。 */
            int r0 = (sel >> 16) & 0xFF, g0 = (sel >> 8) & 0xFF, b0 = sel & 0xFF;
            int lum0 = (r0 * 77 + g0 * 151 + b0 * 28) >> 8;
            if (lum0 < 80) sel = hs_mix_color(sel, 0xFFFFFF, 55);
        }
        uint32_t bg = (i == g_sidebar_tab) ? sel
                     : (tab_hov ? hs_mix_color(g_shell.colors.panel_bg, g_shell.colors.accent, 28)
                                : g_shell.colors.panel_bg);
        uint32_t fg = g_shell.colors.panel_fg;
        if (i == g_sidebar_tab) {
            int r1 = (sel >> 16) & 0xFF, g1 = (sel >> 8) & 0xFF, b1 = sel & 0xFF;
            int lum1 = (r1 * 77 + g1 * 151 + b1 * 28) >> 8;
            fg = (lum1 > 140) ? 0x003544 : 0xF2F5F7;
        }
        /* 色板里的 accent 是 6 位色(alpha 字节 0), 而 vg 填充走 alpha 混合:
         * alpha=0 被当作全透明, 选中块整块不落像素 —— 文字却按"亮底"选了深色,
         * 结果 150% 下整个 tab 像消失。这里统一补不透明位。 */
        hs_fill_rounded_rect(tx, tab_y, tab_w - hs_sx(4), hs_sy(28), hs_s(8),
                                bg | 0xFF000000u);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           tx + (tab_w - hs_sx(4) - hs_sx(32)) / 2, tab_y + hs_sy(7),
                           l10n64_ui(tabs[i]), fg, hs_s(14));
    }

    /* 收起按钮：tab 行最右端一枚小方块「<」 */
    {
        int bw = hs_sx(20), bh = hs_sy(20);
        int bx = sx + sw - hs_sx(26);
        int byy = tab_y + hs_sy(4);
        int hov = (g_shell.mouse_x >= bx && g_shell.mouse_x < bx + bw &&
                   g_shell.mouse_y >= byy && g_shell.mouse_y < byy + bh);
        hs_fill_rounded_rect(bx, byy, bw, bh, hs_s(6),
                                (hov ? hs_mix_color(g_shell.colors.panel_bg, g_shell.colors.accent, 28)
                                     : g_shell.colors.panel_bg) | 0xFF000000u);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           bx + hs_sx(7), byy + hs_sy(2), "<",
                           g_shell.colors.panel_fg, hs_s(13));
    }

    /* 内容区域 */
    int content_y = tab_y + hs_sy(40);

    /* V0.59.0: 侧栏去掉 Info 标签页。
     * 里面放的是 Uptime / 进程数 / 网络 / 版本 / 规格 / 内存 / 磁盘 ——
     * 这组数据在任务管理器里本来就有位置（曲线、进程表、内核服务都在那儿），
     * 在侧栏再单开一页等于同一组数据维护两份，而且侧栏版既没有曲线也没有明细。
     * 这些行已整体搬到任务管理器顶部的系统摘要条。 */
    if (g_sidebar_tab == 0) {
            /* 应用抽屉 (V0.55: 真实注册应用列表 + Clavis 式垂直滚动) */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_APPLICATIONS), g_shell.colors.panel_fg, hs_s(18));
        content_y += hs_sy(35);

        int clip_top = content_y;                 /* 网格视口顶 (标题固定) */
        int clip_bot = sy + sh - hs_sy(8);        /* 侧栏底内边距 */
        for (int i = 0; i < g_shell.app_count; i++) {
            int ax = 0, ay = 0;
            /* 无裁剪原语: 整行剔除 — 行不完全落在视口内时跳过 */
            if (!hs_apps_cell_pos(i, &ax, &ay)) continue;
            /* V0.57.0: 悬停高亮 —— 指针在单元内时垫一层淡强调色底座 */
            if (g_shell.mouse_x >= ax && g_shell.mouse_x < ax + hs_s(48) &&
                g_shell.mouse_y >= ay && g_shell.mouse_y < ay + hs_sy(70)) {
                /* 底座比图标大一圈(每边 6px)并加外描边, 否则底座会被图标完全盖住看不出变化 */
                hs_fill_rounded_rect(ax - hs_s(6), ay - hs_s(6), hs_s(60), hs_s(60),
                                        hs_s(14),
                                        hs_mix_color(g_shell.colors.panel_bg, g_shell.colors.accent, 26));
                hs_draw_rounded_rect(ax - hs_s(6), ay - hs_s(6), hs_s(60), hs_s(60),
                                        hs_s(14), g_shell.colors.accent);
            }
            /* V0.13.15: 应用矢量图标(白, 透明底) */
            hs_fill_rounded_rect(ax, ay, hs_s(48), hs_s(48), hs_s(10), g_shell.colors.accent);
            uint32_t ic = 0xFDF8EF;
            /* V0.57.0: 改用统一线性图标位图集(hs_icons_data.h)。
             * 映射按语义尽量贴近, 注释写在每行后面 —— 有错配的地方是"造型可用但语义近似",
             * 不是照着应用名字硬配的。 */
            {
                const uint32_t *ico = hs_ico_menu;
                switch (i) {
                    case 0:  ico = hs_ico_menu_bar; break;  /* Terminal: 命令行横幅 */
                    case 1:  ico = hs_ico_home_v2;  break;  /* Files: 主目录 */
                    case 2:  ico = hs_ico_search;   break;  /* Browser: 检索 */
                    case 3:  ico = hs_ico_settings; break;  /* Settings: 齿轮 */
                    case 4:  ico = hs_ico_mail;     break;  /* Editor: 文档/信件 */
                    case 5:  ico = hs_ico_add;      break;  /* Calculator: 运算 */
                    case 6:  ico = hs_ico_doc_list; break;  /* Notes: 带字文档 */
                    case 7:  ico = hs_ico_clock;    break;  /* Task Manager: 性能时钟 */
                    case 8:  ico = hs_ico_grid_all; break;  /* Store: 应用网格 */
                    case 9:  ico = hs_ico_sliders;  break;  /* Info: 参数面板 */
                    case 10: ico = hs_ico_settings; break;
                    case 11: ico = hs_ico_download; break;  /* Disk Manager: 存储 */
                    default: ico = hs_ico_menu;     break;
                }
                hs_icon_bmp(ax + hs_s(8), ay + hs_s(8), hs_s(32), ic, ico);
            }
            hs_app_label_draw(ax, ay, g_shell.apps[i].name);
        }

        /* Clavis StyledScrollBar: 内容溢出时右缘细 accent 滑块 */
        {
            int maxs = hs_sidebar_max_scroll(1);
            if (maxs > 0) {
                int track_y = clip_top;
                int track_h = clip_bot - clip_top;
                int tx = sx + sw - hs_sx(6);
                hs_fill_rounded_rect(tx, track_y, hs_sx(3), track_h, hs_s(2), g_shell.colors.border);
                int thumb_h = track_h * track_h / (track_h + hs_sy(maxs));
                int thumb_y = track_y + (track_h - thumb_h) * g_sidebar_scroll / maxs;
                hs_fill_rounded_rect(tx, thumb_y, hs_sx(3), thumb_h, hs_s(2), g_shell.colors.accent);
            }
        }
    } else {
        /* 天气标签：只渲染真实抓取到的温度/天气现象。
         * 旧实现硬编码 26C / Cloudy / Humidity 65% / Wind 12km/h / 五天预报，
         * 在无网络时也照常显示，等于假数据；现改为无数据即明确空状态。 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_TITLE), g_shell.colors.panel_fg, hs_s(18));
        content_y += hs_sy(42);

        if (g_weather_ok && g_weather_temp[0]) {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y, g_weather_temp,
                               g_shell.colors.accent, hs_s(64));
            int tw = hs_text_width(g_weather_temp, hs_s(64));
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20) + tw + hs_sx(4),
                               content_y + hs_sy(10), "C",
                               g_shell.colors.panel_fg, hs_s(24));
            content_y += hs_sy(78);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y,
                               (char *)hs_weather_condition_text(),
                               g_shell.colors.panel_fg, hs_s(16));
            content_y += hs_sy(30);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_SOURCE),
                               g_shell.colors.text_secondary, hs_s(10));
        } else {
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_NO_READING),
                               g_shell.colors.panel_fg, hs_s(20));
            content_y += hs_sy(32);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_UNAVAILABLE),
                               g_shell.colors.text_secondary, hs_s(12));
            content_y += hs_sy(20);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               sx + hs_sx(20), content_y, l10n64_ui(L10N_UI_WX_CHECK_NETWORK),
                               g_shell.colors.text_secondary, hs_s(12));
        }
    }
}

/* 右侧控制中心（对照 Clavis ControlCenterWindow 的导航栏 + 分页结构） */
static int g_cc_page = 0;
/* 控制中心默认收起, 由顶栏右上角齿轮切换 */
static int g_cc_open = 0;

/* L6: 进入全屏时收起所有桌面浮层，避免它们在全屏画面上残留或拦截退出后的第一次点击。 */
static void hs_close_desktop_overlays(void)
{
    g_ctx.open = 0;
    g_cc_open = 0;
    g_power_menu_open = 0;
    g_battery_panel_open = 0;
}

#define CC_RAIL_W 104        /* 导航栏宽度 */
#define CC_PAD    16         /* 内容区内边距 */

static void cc_geometry(int *cx, int *cy, int *cw, int *ch)
{
    /* 宽度跟随 hs_sx() 缩放, 与左侧 sidebar 同一基准(280), 两栏在高 DPI 下等宽。
     * 高度与内部纵向坐标保持基准像素, 避免卡片被压扁重叠。 */
    int w = hs_sx(g_shell.ui.cc_width);
    /* 高度必须与宽度同源缩放, 否则面板被拉成宽扁条(150% 实测 787x440) */
    int h = hs_sy(g_shell.ui.cc_height);
    if (w < hs_sx(280)) w = hs_sx(280);
    if (h < hs_sy(320)) h = hs_sy(440);
    int max_w = g_shell.screen_width * 3 / 5;
    if (max_w > 0 && w > max_w) w = max_w;
    int max_h = g_shell.screen_height * 19 / 20;
    if (max_h > 0 && h > max_h) h = max_h;

    /* 两栏不得重叠: 侧栏被外框钳制(屏宽 2/5)后右缘可能比 QC 的 cx 更靠右,
     * 200% 时实测侧栏右缘 867 > QC 左缘 832, QC 压进侧栏 35px。 */
    {
        int sb_x = hs_sx(g_shell.ui.sidebar_x);
        int sb_w = hs_sx(g_shell.ui.sidebar_width);
        int sb_cap = g_shell.screen_width * 2 / 5;
        if (sb_cap > 0 && sb_w > sb_cap) sb_w = sb_cap;
        int min_cx = sb_x + sb_w + hs_sx(24);
        /* 右缘与顶栏同一 margin(hs_sx(10)), 否则 QC 会浮在页面中间、和右上状态栏
         * 差出 20 多逻辑像素, 看起来像两套布局(实测 150%: QC 右缘 1853 / 顶栏 1892)。 */
        int cx_try = g_shell.screen_width - w - hs_sx(10);
        if (cx_try < min_cx) {
            cx_try = min_cx;
            w = g_shell.screen_width - cx_try - hs_sx(10);
            if (w < hs_sx(200)) w = hs_sx(200);
        }
        *cx = cx_try;
    }
    *cw = w;
    *ch = h;
    if (*cx < 0) *cx = 0;
    /* 纵向对齐顶栏: 上沿 = 顶栏下沿 + 同一间距, 不再读固定 cc_y(96)。
     * 原来 QC 顶在 y=195 而顶栏底 64, 中间空 131, 像两套互不相关的布局。 */
    *cy = hs_sy(8) + hs_sy(g_shell.ui.bar_height) + hs_sy(8);
    /* 先压高度再兜底挪位置: 面板变高后若把 cy 往上推, 会盖住右上通知卡 */
    if (*cy + h > g_shell.screen_height) {
        h = g_shell.screen_height - *cy - hs_sy(8);
        if (h < hs_sy(300)) h = hs_sy(300);
        *ch = h;
    }
    if (*cy + *ch > g_shell.screen_height) *cy = g_shell.screen_height - *ch;
    if (*cy < 0) *cy = 0;

    /* 右上/右下通知常驻时, 控制中心从其下方起算, 否则面板标题会被通知卡压住
     * (150% 实测: 通知区 65~195, QC 顶 162)。 */
    {
        int nvis = 0;
        if (!g_shell.cc.toggles[3]) {
            for (int i = 0; i < g_shell.notifications.count; i++)
                if (g_shell.notifications.notifications[i].visible) nvis++;
        }
        if (nvis > 3) nvis = 3;
        /* 只有右上通知(0)会和 QC 顶部抢位置; 右下(2)通知在屏幕底部, 不影响 */
        int top_side = (g_notif_pos == 0);
        if (top_side && nvis > 0) {
            int nb = hs_sy(g_shell.ui.bar_height) + hs_sy(8) +
                     nvis * (hs_sy(64) + hs_sy(10));
            if (*cy < nb + hs_sy(8)) *cy = nb + hs_sy(8);
            if (*cy + *ch > g_shell.screen_height) {
                *ch = g_shell.screen_height - *cy - hs_sy(8);
                if (*ch < hs_sy(300)) *ch = hs_sy(300);
            }
        }
    }
}

/* 控制中心布局: 绘制与命中共用一套矩形。旧代码 render 用 cy+38 / 42 步长,
 * 点击却用 cy+48 / 46 步长, 150% 下卡片和命中区差十几像素, 点了没反应。 */
typedef struct {
    int cx, cy, cw, ch;
    int rail_w, pad, rx, rw;
    int nav_x, nav_y0, nav_w, nav_h, nav_step;
    int cards_x, cards_y, gap, card_w, card_h;
    int volume_y, brightness_y, slider_h;
    int devices_y0, device_h, device_step;
    int audio_vol_y, audio_bright_y, note_y, audio_toggle_y, audio_toggle_size;
} hs_cc_layout_t;

static void cc_layout_get(hs_cc_layout_t *L)
{
    cc_geometry(&L->cx, &L->cy, &L->cw, &L->ch);
    L->rail_w = hs_sx(CC_RAIL_W);
    L->pad = hs_sx(CC_PAD);
    L->nav_x = L->cx + hs_sx(8);
    L->nav_y0 = L->cy + hs_sy(10);
    L->nav_w = L->rail_w - hs_sx(16);
    L->nav_h = hs_sy(34);
    L->nav_step = hs_sy(42);
    L->rx = L->cx + L->rail_w + L->pad;
    L->rw = L->cw - L->rail_w - L->pad * 2;
    L->gap = hs_sx(8);
    L->card_w = (L->rw - 2 * L->gap) / 3;
    L->card_h = L->card_w;
    L->cards_x = L->rx;
    L->cards_y = L->cy + hs_sy(38);
    L->slider_h = hs_sy(52);
    L->volume_y = L->cards_y + 2 * L->card_h + L->gap + hs_sy(6);
    L->brightness_y = L->volume_y + hs_sy(58);
    L->devices_y0 = L->cy + hs_sy(38);
    L->device_h = hs_sy(44);
    L->device_step = hs_sy(50);
    L->audio_vol_y = L->cy + hs_sy(52);
    L->audio_bright_y = L->cy + hs_sy(160);
    L->note_y = L->cy + hs_sy(276);
    L->audio_toggle_y = L->cy + hs_sy(300);
    L->audio_toggle_size = hs_sy(80);
}

#ifdef __x86_64__
extern int hs_audio_is_ready(void);
extern void hs_audio_set_volume(int vol);
extern int e1000_available(void);
extern int e1000_link_status(void);
#else
static int hs_audio_is_ready(void) { return 0; }
static void hs_audio_set_volume(int vol) { (void)vol; }
#endif

/* 当前只有一个开关有真实后端: DND 直接抑制通知弹窗。
 * 其余五项没有驱动, UI 必须显示 N/A 并拒绝点击, 而不是翻一个内存变量。 */
static int cc_toggle_available(int i)
{
    return i == 3;
}

static const char *cc_toggle_reason(int i)
{
    switch (i) {
    case 0: return "No WiFi adapter";
    case 1: return "No Bluetooth adapter";
    case 2: return "No radio backend";
    case 4: return "No location provider";
    case 5: return "No torch device";
    default: return "";
    }
}

static int cc_audio_available(void)
{
#ifdef __x86_64__
    return hs_audio_is_ready();
#else
    return 0;
#endif
}

static int cc_brightness_available(void)
{
    /* 当前没有任何面板背光驱动；亮度条只能显示 N/A。 */
    return 0;
}

static const char *cc_eth_status(void)
{
#ifdef __x86_64__
    if (!e1000_available()) return "No driver";
    return e1000_link_status() ? "Up" : "Down";
#else
    return "No driver";
#endif
}

/* 开关卡片：开启态用强调色填充，关闭态用次要表面 */
/* 粗线段: 用 fill_rect 采样绘制。
 * 不用 gfx64_draw_line_aa —— 实测它在面板层表面上下文里画不出像素,
 * WiFi 两个弧完全缺失, 只剩中间那个点。 */
static void cc_seg(int x0, int y0, int x1, int y1, uint32_t c, int t)
{
    int dx = x1 - x0, dy = y1 - y0;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int n = ax > ay ? ax : ay;
    if (n < 1) n = 1;
    for (int i = 0; i <= n; i++)
        hs_fill_rect(x0 + dx * i / n - t / 2, y0 + dy * i / n - t / 2, t, t, c);
}

/* 控制中心开关图标(简笔手绘, 不依赖位图资源):
 * 0 WiFi  1 BT  2 Air  3 DND  4 Loc  5 Torch */
static __attribute__((unused)) void cc_icon_draw(int kind, int cx, int cy, int r, uint32_t fg, uint32_t bg)
{
    int t = hs_s(3);
    switch (kind) {
    case 0: /* WiFi: 底部圆点 + 两道上凸折线 */
        hs_fill_circle(cx, cy + r / 2, t, fg);
        /* 内层弧(更平缓, 避免看起来像屋顶) */
        cc_seg(cx - r * 3 / 5, cy + r / 3, cx, cy - r / 8, fg, t);
        cc_seg(cx, cy - r / 8, cx + r * 3 / 5, cy + r / 3, fg, t);
        /* 外层弧 */
        cc_seg(cx - r, cy + r / 3, cx, cy - r * 2 / 5, fg, t);
        cc_seg(cx, cy - r * 2 / 5, cx + r, cy + r / 3, fg, t);
        break;
    case 1: /* Bluetooth: 中竖线 + 右侧菱形折线(经典 ᛒ 形) */
        cc_seg(cx, cy - r, cx, cy + r, fg, t);
        cc_seg(cx, cy - r, cx + r / 2, cy - r / 2, fg, t);
        cc_seg(cx + r / 2, cy - r / 2, cx, cy, fg, t);
        cc_seg(cx, cy, cx + r / 2, cy + r / 2, fg, t);
        cc_seg(cx + r / 2, cy + r / 2, cx, cy + r, fg, t);
        break;
    case 2: /* Air: 三条长短横线 */
        hs_fill_rect(cx - r, cy - r * 2 / 3, r * 2, t, fg);
        hs_fill_rect(cx - r * 3 / 4, cy, r * 3 / 2, t, fg);
        hs_fill_rect(cx - r / 2, cy + r * 2 / 3, r, t, fg);
        break;
    case 3: /* DND: 月牙 */
        hs_fill_circle(cx, cy, r, fg);
        hs_fill_circle(cx + r / 2, cy - r / 3, r, bg);
        break;
    case 4: /* Loc: 定位针 */
        hs_fill_circle(cx, cy - r / 3, r * 2 / 3, fg);
        hs_fill_circle(cx, cy - r / 3, r / 3, bg);
        {
            int xs[3] = {cx - r * 2 / 3, cx + r * 2 / 3, cx};
            int ys[3] = {cy, cy, cy + r};
            hs_fill_polygon(xs, ys, 3, fg);
        }
        break;
    case 5: /* Torch: 机身 + 光束 */
        hs_fill_rect(cx - r / 2, cy - r / 2, r, r, fg);
        {
            int xs[4] = {cx - r * 3 / 4, cx + r * 3 / 4, cx + r / 2, cx - r / 2};
            int ys[4] = {cy - r, cy - r, cy - r / 2, cy - r / 2};
            hs_fill_polygon(xs, ys, 4, fg);
        }
        break;
    default:
        break;
    }
}

/* 方形开关卡片: 图标居中, 名称在下。不可用项降亮度并标 N/A。 */
static void cc_toggle_card(void *fb, int x, int y, int w, int h,
                           int on, const char *label, int icon_kind,
                           int available)
{
    if (!available) on = 0;
    uint32_t bg = on ? g_shell.colors.accent : g_shell.colors.titlebar_bg;
    uint32_t fg = on ? hs_on_accent() : g_shell.colors.panel_fg;
    if (!available) fg = g_shell.colors.text_secondary;
    hs_fill_rounded_rect(x, y, w, h, hs_s(HS_RADIUS_S), bg);
    if (!on) hs_draw_rounded_rect(x, y, w, h, hs_s(HS_RADIUS_S),
                                  available ? g_shell.colors.border
                                            : g_shell.colors.text_secondary);

    int icx = x + w / 2;
    int icy = y + h / 2 - hs_sy(12);
    {
        int isz = hs_s(26);
        if (icon_kind == 0) {
            /* Wi-Fi 与顶栏同用用户提供的 64x64 状态图标位图, 不另画一套。 */
            hs_icon_bmp64(icx - isz / 2, icy - isz / 2, isz, fg, bg, hs_ico64_wifi64);
        } else {
            int glyph = HS_GLYPH_BLUETOOTH;
            if (icon_kind == 2) glyph = HS_GLYPH_AIRPLAY;
            else if (icon_kind == 3) glyph = HS_GLYPH_DND;
            else if (icon_kind == 4) glyph = HS_GLYPH_LOCATION;
            else if (icon_kind == 5) glyph = HS_GLYPH_TORCH;
            hs_draw_icon(icx - isz / 2, icy - isz / 2, isz, fg, glyph);
        }
    }

    int cw = hs_s(9), fs = hs_s(13);
    int tw_ = (int)strlen(label) * cw;
    int lx = x + (w - tw_) / 2;
    if (lx < x + hs_sx(4)) lx = x + hs_sx(4);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       lx, y + h - hs_sy(30), label, fg, fs);

    if (!available) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           x + hs_sx(6), y + hs_sy(6), "N/A",
                           g_shell.colors.text_secondary, hs_s(9));
    }
}

/* 滑块卡片: 标题 + 百分比 + 轨道。没有后端的滑块显示 N/A 且不可拖动。 */
static void cc_slider_card(void *fb, int x, int y, int w, int h,
                           const char *label, int val, int available,
                           const char *na_reason)
{
    uint32_t title_fg = available ? g_shell.colors.panel_fg
                                  : g_shell.colors.text_secondary;
    hs_fill_rounded_rect(x, y, w, h, hs_s(10), g_shell.colors.titlebar_bg);
    hs_draw_rounded_rect(x, y, w, h, hs_s(10),
                         available ? g_shell.colors.border
                                   : g_shell.colors.text_secondary);

    char vb[8];
    if (!available) {
        vb[0] = 'N'; vb[1] = '/'; vb[2] = 'A'; vb[3] = 0;
    } else {
        int p = 0;
        if (val >= 100) {
            vb[p++] = '1'; vb[p++] = '0'; vb[p++] = '0';
        } else if (val >= 10) {
            vb[p++] = '0' + val / 10; vb[p++] = '0' + val % 10;
        } else {
            vb[p++] = '0' + val;
        }
        vb[p++] = '%';
        vb[p] = 0;
    }

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + hs_sx(14), y + hs_sy(12), label, title_fg, hs_s(13));
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + w - hs_sx(52), y + hs_sy(12), vb,
                       g_shell.colors.text_secondary, hs_s(12));

    int tx = x + hs_sx(14);
    int tw = w - hs_sx(28);
    int ty = y + h - hs_sy(22);
    int fill = available ? tw * val / 100 : 0;
    int barh = hs_sy(8);
    if (available) {
        hs_fill_rounded_rect(tx, ty, tw, barh, hs_s(4), g_shell.colors.border);
        if (fill > hs_sx(8))
            hs_fill_rounded_rect(tx, ty, fill, barh, hs_s(4), g_shell.colors.accent);
        hs_fill_circle(tx + fill - hs_sx(8), ty + barh / 2, hs_s(7),
                       g_shell.colors.accent);
    } else if (na_reason && na_reason[0]) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           x + hs_sx(14), ty, na_reason,
                           g_shell.colors.text_secondary, hs_s(9));
    }
}

/* 把颜色按比例压暗(保留 k%, 用于绘制浮层投影的阶梯暗边)。
 * 面板底色本身接近纯黑, 直接给纯黑投影在深色壁纸上看不出来,
 * 所以用"面板色 × 系数"而非固定黑色, 保证在任何主题下都能拉开层次。 */
static __attribute__((unused)) uint32_t hs_dim(uint32_t c, int k)
{
    int r = (int)((c >> 16) & 0xFF) * k / 100;
    int g = (int)((c >> 8) & 0xFF) * k / 100;
    int b = (int)(c & 0xFF) * k / 100;
    return (uint32_t)(0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b);
}

/* ===== 控制中心阴影: 与窗口阴影同一套做法 =====
 * 窗口那边是"预渲染整块 ARGB(黑底+掩膜 alpha), 每帧一次 blend_image",
 * 这里照搬: 遮挡体 = 圆角矩形, box blur 出掩膜, 环带写 alpha, 内部透明。
 * 两点必须注意:
 * 1) 必须画在层合成之前(直接写主 fb)。层的 render 回调跑在 surface 上下文里,
 *    gfx64_blend_image 认的是 gfx_target/front_buffer, 不认 surface,
 *    在回调里调它会把阴影画到错误的坐标。
 * 2) 缓存独立于窗口那份。两边尺寸不同, 共用会每帧互相顶掉 key、反复重建,
 *    重建是 O(mw*mh*passes), 比贴图贵两个数量级。 */
typedef struct {
    uint32_t *argb;
    uint8_t *mask;
    uint8_t *tmp;
    uint32_t cap;
    uint32_t acap;
    int mw, mh;
    int kw, kh, kpk;
} hs_shc_t;

#define HS_SHC_N 4
/* 0=控制中心 1=侧边栏 2=时钟胶囊 3=天气卡 */
static hs_shc_t g_shc[HS_SHC_N];

static int hs_shc_build(hs_shc_t *c, int ww, int hh, int pad, int rc, int r, int off)
{
    extern void *kmalloc(uint64_t size);
    extern void kfree(void *ptr);

    int mw = ww + 2 * pad, mh = hh + 2 * pad + off;
    if (mw <= 0 || mh <= 0 || mw > 2048 || mh > 1400) return 0;
    uint32_t need = (uint32_t)mw * (uint32_t)mh;
    uint32_t need4 = need * 4;
    if (need > c->cap) {
        if (c->mask) kfree(c->mask);
        if (c->tmp) kfree(c->tmp);
        c->mask = (uint8_t *)kmalloc((uint64_t)need);
        c->tmp = (uint8_t *)kmalloc((uint64_t)need);
        c->cap = (c->mask && c->tmp) ? need : 0;
        if (!c->cap) return 0;
    }
    if (need4 > c->acap) {
        if (c->argb) kfree(c->argb);
        c->argb = (uint32_t *)kmalloc((uint64_t)need4);
        c->acap = c->argb ? need4 : 0;
        if (!c->argb) return 0;
    }
    for (long y = 0; y < mh; y++) {
        uint8_t *row = c->mask + y * mw;
        for (long x = 0; x < mw; x++)
            row[x] = sh_in_rounded(x, y, pad, pad + off,
                                   pad + ww - 1, pad + off + hh - 1, rc) ? 255 : 0;
    }
    if (r < 1) r = 1;
    for (int pass = 0; pass < SH_PASSES; pass++) {
        sh_box_h(c->mask, c->tmp, mw, mh, r);
        sh_box_v(c->tmp, c->mask, mw, mh, r);
    }
    for (long y = 0; y < mh; y++) {
        const uint8_t *row = c->mask + y * mw;
        uint32_t *arow = c->argb + y * mw;
        for (long x = 0; x < mw; x++) {
            if (sh_in_rounded(x, y, pad, pad + off,
                              pad + ww - 1, pad + off + hh - 1, rc))
                arow[x] = 0;
            else
                arow[x] = (uint32_t)row[x] << 24;
        }
    }
    c->mw = mw; c->mh = mh; c->kw = ww; c->kh = hh;
    return 1;
}

/* 给矩形 (x,y,w,h) 贴一块缓存的模糊阴影。div = 短边/模糊半径。
 * 同一槽位尺寸不变就一直命中缓存, 每帧只做一次 blend_image。 */
void hs_sh_paint(int slot, int x, int y, int w, int h, int rc, int div)
{
    if (slot < 0 || slot >= HS_SHC_N) return;
    if (w <= 0 || h <= 0) return;
    int mn = w < h ? w : h;
    int r = mn / div;
    if (r < 10) r = 10;
    if (r > 34) r = 34;
#if defined(__i386__)
    /* P1-4: 32 位堆只有 32MB, 阴影缓存按 pad=3*r+6 算面积, 侧栏那张要 3MB,
     * 三个面板叠起来直接把堆吃空, 连带离屏层都分配不到([LY] no surface)。
     * 半径减半 -> 面积降到 1/4, 视觉上阴影小一点但仍然在。 */
    r = (r + 1) / 2;
    if (r < 4) r = 4;
#endif
    int off = 4;                  /* 轻微下移, 四边仍有近场暗部 */
    int pad = 3 * r + 6;
    int pk = ((rc * 4096 + pad) * 4096 + r) * 512 + off;
#if defined(__i386__)
    /* P1-4: 32 位先不做阴影。理由不是"画不出来", 是"画得太慢":
     * 阴影是 3*r+6 的 pad 外加 SH_PASSES 遍框式模糊, 侧栏那档 864x1014 要跑
     * 约 87 万像素 x 若干遍, 在 QEMU 的 TCG 下把首帧拖过 70 秒。
     * 64 位照旧走完整阴影 —— 这段只在 __i386__ 里。 */
    (void)slot; (void)x; (void)y; (void)w; (void)h; (void)rc; (void)div;
    return;
#endif
    hs_shc_t *c = &g_shc[slot];
    if (c->kw != w || c->kh != h || c->kpk != pk) {
        if (!hs_shc_build(c, w, h, pad, rc, r, off)) return;
        c->kpk = pk;
    }
    hs_blend_image(c->argb, c->mw, c->mh, x - pad, y - pad, 255);
}

void hs_cc_shadow_paint(void)
{
    if (!g_cc_open) return;
    int cx, cy, cw, ch;
    cc_geometry(&cx, &cy, &cw, &ch);
    hs_sh_paint(0, cx, cy, cw, ch, hs_s(12), 30);
}

static void cc_device_row(void *fb, int x, int y, int w, int h,
                          const char *label, const char *status, int active)
{
    hs_fill_rounded_rect(x, y, w, h, hs_s(10), g_shell.colors.titlebar_bg);
    hs_draw_rounded_rect(x, y, w, h, hs_s(10), g_shell.colors.border);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + hs_sx(14), y + (h - hs_s(12)) / 2, label,
                       g_shell.colors.panel_fg, hs_s(12));
    int sw = hs_text_width(status, hs_s(10));
    uint32_t sc = active ? g_shell.colors.accent : g_shell.colors.text_secondary;
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + w - hs_sx(14) - sw, y + (h - hs_s(10)) / 2,
                       status, sc, hs_s(10));
    hs_fill_circle(x + w - hs_sx(7), y + h / 2, hs_s(3),
                   active ? g_shell.colors.accent : g_shell.colors.border);
}

static void hs_control_center_render(void)
{
    if (!g_cc_open) return;
    hs_cc_layout_t L;
    cc_layout_get(&L);

    /* 面板本体: 阴影由 hs_cc_shadow_paint() 在层合成前画到主 fb。 */
    hs_fill_rounded_rect(L.cx, L.cy, L.cw, L.ch, hs_s(12), g_shell.colors.window_bg);
    hs_draw_rounded_rect(L.cx, L.cy, L.cw, L.ch, hs_s(12), g_shell.colors.border);

    void *fb = hs_get_framebuffer();

    /* 导航栏（Clavis NavigationRail） */
    static const int nav[3] = {L10N_UI_CC_QUICK, L10N_UI_CC_DEVICES, L10N_UI_CC_AUDIO};
    for (int i = 0; i < 3; i++) {
        int nx = L.nav_x;
        int ny = L.nav_y0 + i * L.nav_step;
        uint32_t bg = (i == g_cc_page) ? g_shell.colors.accent : g_shell.colors.window_bg;
        uint32_t fg = (i == g_cc_page) ? hs_on_accent() : g_shell.colors.panel_fg;
        if (i != g_cc_page)
            hs_fill_rounded_rect(nx, ny, L.nav_w, L.nav_h, hs_s(8), g_shell.colors.titlebar_bg);
        else
            hs_fill_rounded_rect(nx, ny, L.nav_w, L.nav_h, hs_s(8), bg);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           nx + hs_sx(12), ny + hs_sy(12), l10n64_ui(nav[i]), fg, hs_s(13));
    }

    static const int toggles[6] = {
        L10N_UI_CC_WIFI, L10N_UI_CC_BT, L10N_UI_CC_AIR,
        L10N_UI_CC_DND, L10N_UI_CC_LOC, L10N_UI_CC_TORCH
    };

    if (g_cc_page == 0) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           L.rx, L.cy + hs_sy(12), l10n64_ui(L10N_UI_CC_QUICK_CONTROLS),
                           g_shell.colors.panel_fg, hs_s(15));
        for (int i = 0; i < 6; i++) {
            int tx = L.cards_x + (i % 3) * (L.card_w + L.gap);
            int ty = L.cards_y + (i / 3) * (L.card_h + L.gap);
            cc_toggle_card(fb, tx, ty, L.card_w, L.card_h,
                           g_shell.cc.toggles[i], l10n64_ui(toggles[i]), i,
                           cc_toggle_available(i));
        }
        cc_slider_card(fb, L.rx, L.volume_y, L.rw, L.slider_h,
                       l10n64_ui(L10N_UI_CC_VOLUME), g_shell.cc.volume, cc_audio_available(),
                       l10n64_ui(L10N_UI_CC_NO_AC97));
        cc_slider_card(fb, L.rx, L.brightness_y, L.rw, L.slider_h,
                       l10n64_ui(L10N_UI_CC_BRIGHTNESS), g_shell.cc.brightness, cc_brightness_available(),
                       l10n64_ui(L10N_UI_CC_NO_BACKLIGHT));
    } else if (g_cc_page == 1) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           L.rx, L.cy + hs_sy(12), l10n64_ui(L10N_UI_CC_DEVICES),
                           g_shell.colors.panel_fg, hs_s(15));
        static const int label_ids[6] = {
            L10N_UI_CC_ETHERNET, L10N_UI_CC_AUDIO_LABEL, L10N_UI_CC_DND,
            L10N_UI_CC_WIFI, L10N_UI_CC_BT, L10N_UI_CC_BACKLIGHT
        };
        const char *stats[6];
        int act[6];
        const char *eth = cc_eth_status();
        stats[0] = (eth[0] == 'U') ? hs_txt("已连接", "Up") :
                   ((eth[0] == 'D') ? hs_txt("未连接", "Down") : l10n64_ui(L10N_UI_CC_NO_DRIVER));
        act[0] = (eth[0] == 'U');
        stats[1] = cc_audio_available() ? l10n64_ui(L10N_UI_CC_READY) : l10n64_ui(L10N_UI_CC_NO_AC97);
        act[1] = cc_audio_available();
        stats[2] = l10n64_ui(g_shell.cc.toggles[3] ? L10N_UI_ON : L10N_UI_OFF);
        act[2] = g_shell.cc.toggles[3];
        stats[3] = l10n64_ui(L10N_UI_CC_NO_ADAPTER);
        act[3] = 0;
        stats[4] = l10n64_ui(L10N_UI_CC_NO_ADAPTER);
        act[4] = 0;
        stats[5] = l10n64_ui(L10N_UI_CC_NO_DRIVER);
        act[5] = 0;
        for (int i = 0; i < 6; i++) {
            int ry = L.devices_y0 + i * L.device_step;
            cc_device_row(fb, L.rx, ry, L.rw, L.device_h,
                          l10n64_ui(label_ids[i]), stats[i], act[i]);
        }
    } else {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           L.rx, L.cy + hs_sy(12), l10n64_ui(L10N_UI_CC_AUDIO_DISPLAY),
                           g_shell.colors.panel_fg, hs_s(15));
        cc_slider_card(fb, L.rx, L.audio_vol_y, L.rw, hs_sy(96),
                       l10n64_ui(L10N_UI_CC_VOLUME), g_shell.cc.volume, cc_audio_available(),
                       l10n64_ui(L10N_UI_CC_NO_AC97));
        cc_slider_card(fb, L.rx, L.audio_bright_y, L.rw, hs_sy(96),
                       l10n64_ui(L10N_UI_CC_BRIGHTNESS), g_shell.cc.brightness, cc_brightness_available(),
                       l10n64_ui(L10N_UI_CC_NO_BACKLIGHT));
        const char *note;
        if (!cc_audio_available() && !cc_brightness_available())
            note = hs_txt("无音频或背光硬件。", "No audio or backlight hardware.");
        else if (!cc_audio_available())
            note = hs_txt("无 AC'97 音频设备。", "No AC'97 audio device.");
        else if (!cc_brightness_available())
            note = hs_txt("无背光控制器。", "No backlight controller.");
        else
            note = hs_txt("音量写入 AC'97 主衰减。", "Volume writes AC'97 master attenuation.");
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           L.rx, L.note_y, note,
                           g_shell.colors.panel_fg, hs_s(10));
        cc_toggle_card(fb, L.rx, L.audio_toggle_y, L.audio_toggle_size,
                       L.audio_toggle_size, g_shell.cc.toggles[3], l10n64_ui(L10N_UI_CC_DND), 3, 1);
        cc_toggle_card(fb, L.rx + hs_sy(90), L.audio_toggle_y, L.audio_toggle_size,
                       L.audio_toggle_size, g_shell.cc.toggles[5], hs_txt("手电", "Torch"), 5,
                       cc_toggle_available(5));
    }
}

/* 把点击横坐标换算成滑块百分比 */
static void cc_slider_set(int x, int tx, int tw, int *dst)
{
    int v = (x - tx) * 100 / tw;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    *dst = v;
}

/* 控制中心点击处理；命中面板区域即消费点击（面板绘制在窗口之上）。
 * 所有矩形都从 cc_layout_get() 取，和 render 共用一套几何。 */
static int hs_control_center_handle_click(int x, int y)
{
    /* 关闭状态不得按“面板矩形”吞点击：150% 下 Settings 右侧够不到面板，
     * 100% 下 Center 布局 chip 正好落进这块矩形，表现为点不动。 */
    if (!g_cc_open) return 0;
    hs_cc_layout_t L;
    cc_layout_get(&L);
    if (x < L.cx || x > L.cx + L.cw || y < L.cy || y > L.cy + L.ch) return 0;

    /* 导航栏切页 */
    for (int i = 0; i < 3; i++) {
        int ny = L.nav_y0 + i * L.nav_step;
        if (x >= L.nav_x && x <= L.nav_x + L.nav_w &&
            y >= ny && y <= ny + L.nav_h) {
            g_cc_page = i;
            return 1;
        }
    }

    if (g_cc_page == 0) {
        for (int i = 0; i < 6; i++) {
            int tx = L.cards_x + (i % 3) * (L.card_w + L.gap);
            int ty = L.cards_y + (i / 3) * (L.card_h + L.gap);
            if (x >= tx && x <= tx + L.card_w && y >= ty && y <= ty + L.card_h) {
                if (!cc_toggle_available(i)) {
                    vga_printf("[CC] %s unavailable: %s\n", "toggle", cc_toggle_reason(i));
                    return 1;
                }
                g_shell.cc.toggles[i] = !g_shell.cc.toggles[i];
                vga_printf("[CC] dnd=%s\n", g_shell.cc.toggles[i] ? "on" : "off");
                return 1;
            }
        }
        int vol_ty = L.volume_y + L.slider_h - hs_sy(22);
        if (y >= vol_ty - hs_sy(12) && y <= vol_ty + hs_sy(20)) {
            if (!cc_audio_available()) {
                vga_puts("[CC] volume unavailable: No AC'97 device\n");
                return 1;
            }
            cc_slider_set(x, L.rx + hs_sx(14), L.rw - hs_sx(28),
                          &g_shell.cc.volume);
#ifdef __x86_64__
            hs_audio_set_volume(g_shell.cc.volume);
#endif
            vga_printf("[CC] volume=%d\n", g_shell.cc.volume);
            return 1;
        }
        int bright_ty = L.brightness_y + L.slider_h - hs_sy(22);
        if (y >= bright_ty - hs_sy(12) && y <= bright_ty + hs_sy(20)) {
            vga_puts("[CC] brightness unavailable: No backlight driver\n");
            return 1;
        }
    } else if (g_cc_page == 1) {
        /* Devices 页只做真实状态清单；只有 DND 这一行有可操作后端。 */
        int dnd_y = L.devices_y0 + 2 * L.device_step;
        if (x >= L.rx && x <= L.rx + L.rw &&
            y >= dnd_y && y <= dnd_y + L.device_h) {
            g_shell.cc.toggles[3] = !g_shell.cc.toggles[3];
            vga_printf("[CC] dnd=%s\n", g_shell.cc.toggles[3] ? "on" : "off");
        }
        return 1;
    } else {
        int vol_ty = L.audio_vol_y + hs_sy(96) - hs_sy(22);
        if (y >= vol_ty - hs_sy(12) && y <= vol_ty + hs_sy(24)) {
            if (!cc_audio_available()) {
                vga_puts("[CC] volume unavailable: No AC'97 device\n");
                return 1;
            }
            cc_slider_set(x, L.rx + hs_sx(14), L.rw - hs_sx(28),
                          &g_shell.cc.volume);
#ifdef __x86_64__
            hs_audio_set_volume(g_shell.cc.volume);
#endif
            vga_printf("[CC] volume=%d\n", g_shell.cc.volume);
            return 1;
        }
        int bright_ty = L.audio_bright_y + hs_sy(96) - hs_sy(22);
        if (y >= bright_ty - hs_sy(12) && y <= bright_ty + hs_sy(24)) {
            vga_puts("[CC] brightness unavailable: No backlight driver\n");
            return 1;
        }
        if (x >= L.rx && x <= L.rx + L.audio_toggle_size &&
            y >= L.audio_toggle_y && y <= L.audio_toggle_y + L.audio_toggle_size) {
            g_shell.cc.toggles[3] = !g_shell.cc.toggles[3];
            vga_printf("[CC] dnd=%s\n", g_shell.cc.toggles[3] ? "on" : "off");
            return 1;
        }
        if (x >= L.rx + hs_sy(90) &&
            x <= L.rx + hs_sy(90) + L.audio_toggle_size &&
            y >= L.audio_toggle_y && y <= L.audio_toggle_y + L.audio_toggle_size) {
            vga_puts("[CC] torch unavailable: No torch device\n");
            return 1;
        }
    }
    return 1;
}

/* 右键菜单渲染 */
static int g_menu_file_mode __attribute__((unused)) = 0;   /* V0.13.39: 1=文件管理器右键菜单 */

/* ============================================================================
 * V0.55.0: 桌面配色面板 — 图形化更换桌面背景色, 并持久化到 config.hsqml
 * 此前背景色只能靠改代码/手改配置文件, 这里点选预设色块即时生效并写回配置
 * ========================================================================== */
#define HS_COLOR_PANEL_W 320
#define HS_COLOR_PANEL_H 340

static void hs_color_panel_geometry(int *px, int *py)
{
    *px = (g_shell.screen_width - HS_COLOR_PANEL_W) / 2;
    *py = (g_shell.screen_height - HS_COLOR_PANEL_H) / 2;
    if (*px < 0) *px = 0;
    if (*py < 0) *py = 0;
}

static void hs_color_panel_render(void)
{
    if (!g_color_panel_visible) return;
    int x, y;
    hs_color_panel_geometry(&x, &y);
    /* P0: 弹出滑入 */
    y += (int)(12 * (100 - hs_ease_out_cubic(g_color_t)) / 100);
    void *fb = hs_get_framebuffer();

    hs_fill_rounded_rect(x, y, HS_COLOR_PANEL_W, HS_COLOR_PANEL_H, 12,
                            g_shell.colors.window_bg);
    hs_draw_rounded_rect(x, y, HS_COLOR_PANEL_W, HS_COLOR_PANEL_H, 12,
                            g_shell.colors.border);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + 20, y + 18, "Desktop Color", g_shell.colors.window_fg, 18);

    /* 当前色小预览 */
    hs_fill_rect(x + HS_COLOR_PANEL_W - 56, y + 16, 36, 20, g_shell.colors.bg);
    hs_draw_rounded_rect(x + HS_COLOR_PANEL_W - 56, y + 16, 36, 20, 3,
                            g_shell.colors.border);

    for (int i = 0; i < 9; i++) {
        int cx = x + 20 + (i % 3) * 96;
        int cy = y + 56 + (i / 3) * 92;
        hs_fill_rect(cx, cy, 80, 80, g_color_presets[i]);
        uint32_t bc = (g_shell.colors.bg == g_color_presets[i])
                    ? g_shell.colors.accent : g_shell.colors.border;
        hs_draw_rounded_rect(cx, cy, 80, 80, 6, bc);
    }
}

static int hs_color_panel_handle_click(int x, int y)
{
    if (!g_color_panel_visible) return 0;
    int px, py;
    hs_color_panel_geometry(&px, &py);
    if (x < px || x > px + HS_COLOR_PANEL_W ||
        y < py || y > py + HS_COLOR_PANEL_H) {
        g_color_panel_visible = 0;      /* 点面板外关闭 */
        return 1;
    }
    for (int i = 0; i < 9; i++) {
        int cx = px + 20 + (i % 3) * 96;
        int cy = py + 56 + (i / 3) * 92;
        if (x >= cx && x <= cx + 80 && y >= cy && y <= cy + 80) {
            g_shell.colors.bg = g_color_presets[i];
            g_wp_sel = 5;               /* 纯色桌面(色板) */
            hs_save_bg_color(g_color_presets[i]);
            g_content_dirty = 1;  /* 同上: 强制全量重绘 */
            g_color_panel_visible = 0;
            return 1;
        }
    }
    return 1;
}

/* Hepu Desktop鼠标点击处理（由desktop64主循环调用） */
static int g_files_drag_consumed;   /* Files 拖拽已消费本次按下-抬起 */

void hpdesk_handle_click(int x, int y)
{
    /* 候选浮层已经消费了这次按下；抬起也必须吞掉，否则会点到它盖住的
     * 抽屉图标/下层窗口。 */
    if (hs_ime_mouse_release()) return;
    /* 拖拽已消费这次按下-抬起: 不能再走点击/双击路径(否则会��接打开源文件) */
    if (g_files_drag_consumed) { g_files_drag_consumed = 0; return; }

    hpdesk_mark_dirty();   /* P0: 交互发生, 内容需重绘 */

    /* 解锁淡出期间不再接受点击, 避免穿透到桌面。 */
    if (g_locked == 3) return;

    /* 锁屏: 点击任意位置进入登录页(鼠标解锁路径), 不落到桌面窗口交互。
     * 优先级: 锁屏/登录态优先于 OOBE —— 向导在这两层既不渲染也不抢点击。 */
    if (g_locked == 1) {
        hs_lock_begin_login("click");
        return;
    }

    /* 桌面态: 未完成的首启向导模态拦截点击(登录页 g_locked==2 不放行到这里) */
    if (g_locked == 0) {
        extern int hs_oobe_active(void);
        extern int hs_oobe_handle_click(int x, int y);
        if (hs_oobe_active()) { hs_oobe_handle_click(x, y); return; }
    }

    /* 右键菜单开着: 无论点哪儿都先归菜单, 点空白则关闭 */
    if (g_ctx.open) {
        int idx = hs_ctx_hit_item(x, y);
        int owner = g_ctx.owner, cid = (idx >= 0) ? g_ctx.id[idx] : -1;
        hs_ctx_close();
        if (idx >= 0 && owner == 0) {
            if (cid == HS_CTX_D_REFRESH) hpdesk_mark_dirty();
            else if (cid == HS_CTX_D_FILES) g_pending_app = HS_APP_FILES;
            else if (cid == HS_CTX_D_SETTING) g_pending_app = HS_APP_SETTINGS;
            else if (cid == HS_CTX_D_TASK) g_pending_app = HS_APP_TASK;
        } else if (idx >= 0 && owner == 1) {
            extern void hs_files_menu_action(int id);
            hs_files_menu_action(cid);
        } else if (idx >= 0 && owner == 2) {
            /* 通用窗口菜单: 0=Close */
            if (cid == 0) {
                for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
                    int wid = g_wm.z_order[zi];
                    if (wid < 0 || wid >= g_wm.window_count) continue;
                    hs_window_t *w2 = &g_wm.windows[wid];
                    if (!w2->visible || w2->type != HS_WINDOW_FLOATING) continue;
                    if (x < w2->x || x > w2->x + w2->width || y < w2->y || y > w2->y + w2->height) continue;
                    hs_window_hide(w2);
                    break;
                }
            }
        }
        return;
    }

    /* 全屏时系统栏已隐藏：跳过配色面板/侧栏/Dock 等桌面层命中，
     * 只保留窗口内容层（以及上方已经处理过的控制中心 OVERLAY）。 */
    if (!hs_window_fullscreen_active()) {
    /* V0.55.0: 桌面配色面板优先接管点击 */
    if (hs_color_panel_handle_click(x, y)) return;

    /* 控制中心绘制在窗口之上，优先接管该区域点击 */
    if (!g_locked && g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].enabled && 1) {
        if (hs_control_center_handle_click(x, y)) return;
    }

    /* V0.13.39: 登录界面点击(虚拟键盘/关机/登录) */
    if (g_locked == 2) {
        /* 虚拟键盘键 */
        if (g_vkb_visible) {
            static const char *vkb_rows[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
            static const int vkb_row_n[] = {10, 10, 9, 7};
            int center_x = g_shell.screen_width / 2;
            int kb_w = hs_sx(640);
            int kb_h = hs_sy(4 * 38 + 10);
            int kb_x = center_x - kb_w / 2;
            int kb_y = g_shell.screen_height - kb_h - hs_sy(16);
            if (y >= kb_y && y <= kb_y + kb_h) {
                /* Backspace 键 */
                int bsw = hs_sx(76);
                int bsx = kb_x + kb_w - bsw;
                int bsy = kb_y + 3 * hs_sy(38);
                if (x >= bsx && x <= bsx + bsw && y >= bsy && y <= bsy + hs_sy(32)) {
                    if (g_password_len > 0) { g_password_len--; g_password[g_password_len] = 0; }
                    return;
                }
                for (int r = 0; r < 4; r++) {
                    int key_w = (kb_w - (vkb_row_n[r] - 1) * hs_sx(4)) / vkb_row_n[r];
                    int row_x = kb_x + (kb_w - vkb_row_n[r] * key_w - (vkb_row_n[r] - 1) * hs_sx(4)) / 2;
                    for (int c = 0; c < vkb_row_n[r]; c++) {
                        int kx = row_x + c * (key_w + hs_sx(4));
                        int ky = kb_y + r * hs_sy(38);
                        if (x >= kx && x <= kx + key_w && y >= ky && y <= ky + hs_sy(32)) {
                            if (g_password_len < 31) {
                                g_login_err = 0;
                                g_password[g_password_len++] = vkb_rows[r][c];
                                g_password[g_password_len] = 0;
                            }
                            return;
                        }
                    }
                }
                return;
            }
        }
        /* 右下角 VKB / PWR 按钮 */
        {
            int kb_x = g_shell.screen_width - hs_sx(200);
            int kb_y = g_shell.screen_height - hs_sy(120);
            if (x >= kb_x && x <= kb_x + hs_sx(88) && y >= kb_y && y <= kb_y + hs_sy(34)) {
                g_vkb_visible = !g_vkb_visible;
                return;
            }
            int po_x = kb_x + hs_sx(104);
            if (x >= po_x && x <= po_x + hs_sx(88) && y >= kb_y && y <= kb_y + hs_sy(34)) {
                hs_poweroff_begin();
            }
        }
        /* 用户名区域：点击切换账户（机主与 /users.conf 附加账户） */
        {
            int center_x = g_shell.screen_width / 2;
            int avatar_y = hs_sy(180);
            int name_y = avatar_y + hs_s(96) + hs_sy(10);
            int n = hs_login_account_count();
            if (n > 1 && x >= center_x - hs_sx(150) && x <= center_x + hs_sx(150) &&
                y >= name_y && y <= name_y + hs_sy(60)) {
                g_login_acct_idx = (g_login_acct_idx + 1) % n;
                g_password_len = 0;
                g_password[0] = 0;
                g_login_err = 0;
                g_content_dirty = 1;
                vga_printf("[LOCK] login account -> %s\n", hs_login_account_name(g_login_acct_idx));
                return;
            }
        }
        /* 登录按钮 */
        {
            int center_x = g_shell.screen_width / 2;
            int input_h = hs_sy(36);
            int avatar_size = hs_s(96);
            int avatar_y = hs_sy(180);
            int input_y = avatar_y + avatar_size + hs_sy(60);
            int btn_w = hs_sx(100);
            int btn_h = hs_sy(32);
            int btn_x = center_x - btn_w / 2;
            int btn_y = input_y + input_h + hs_sy(20);
            if (x >= btn_x && x <= btn_x + btn_w && y >= btn_y && y <= btn_y + btn_h) {
                if (hs_login_submit()) {
                    hs_login_unlock();
                    vga_puts("[LOCK] state: login -> unlocking (button click)\n");
                } else {
                    hs_login_reject();
                }
                return;
            }
        }
        return;
    }

    }

    /* 下拉打开时点 Settings 窗口外先收起；本次点击继续交给目标窗口。 */
    if (g_disp_scale_open && g_nav_win && g_nav_win->visible &&
        (x < g_nav_win->x || x > g_nav_win->x + g_nav_win->width ||
         y < g_nav_win->y || y > g_nav_win->y + g_nav_win->height)) {
        g_disp_scale_open = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
    }

    /* 点击窗口内容 → 提升到最顶层并获得焦点（按 z 序取最顶层命中窗口） */
    hs_window_t *top_win = 0;
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        if (x >= w->x && x <= w->x + w->width &&
            y >= w->y && y <= w->y + w->height) {
            top_win = w;
            break;
        }
    }
    if (top_win && !top_win->focus) hs_window_focus(top_win);

    /* M68: 关闭按钮必须在应用内容派发之前处理。P2-3 把任务管理器点击
     * 提前到关闭按钮循环之前后，hs_taskmgr_click() 会把标题栏 X 也吞掉，
     * 任务管理器从此关不掉。这里先统一处理最顶层窗口的关闭区。 */
    if (top_win) {
        int close_x = top_win->x + top_win->width - 20;
        int close_y = top_win->y + 4;
        if (x >= close_x && x <= close_x + 16 && y >= close_y && y <= close_y + 16) {
            hs_window_recycle(top_win->id);
            return;
        }
    }

    /* M68 P2-3: 任务管理器内容区（标签/进程行/End Task）在命中测试之后、
     * 其他应用分发之前处理，避免再被标题栏/系统工具分支吞掉。 */
    if (top_win && strcmp(top_win->title, "Task Manager") == 0) {
        extern int hs_taskmgr_click(int x, int y);
        if (hs_taskmgr_click(x, y)) return;
    }
    /* M68 P2-7: Calculator 是按钮型应用，命中与绘制共用 calc_btn_*。 */
    if (top_win && hs_simple_apps_click(x, y)) return;

    /* 窗口关闭按钮检测（从顶层窗口开始） */
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        int close_x = w->x + w->width - 20;
        int close_y = w->y + 4;
        if (x >= close_x && x <= close_x + 16 && y >= close_y && y <= close_y + 16) {
            hs_window_recycle(w->id);
            return;
        }
        /* 系统工具窗口点击 (标签切换/挂载/fsck) — 仅最顶层窗口 */
        if (w == top_win) {
            if (hs_systools_click(x, y)) return;
        }
        /* V0.13.39: 文件管理器窗口点击 (选中/双击) — 仅最顶层窗口 */
        if (w == top_win) {
            extern int hs_files_hit(int x, int y);
            extern void hs_files_click(int x, int y);
            if (hs_files_hit(x, y)) { hs_files_click(x, y); return; }
        }
        /* 设置窗口左侧菜单点击 */
        if (w == top_win && w->render == hs_settings_window_render && w->visible) {
            hs_settings_geom_t sgeom;
            hs_settings_geom(w, &sgeom);
            int disp_hit = (g_settings_page == 4) &&
                           x >= sgeom.rx &&
                           x <= w->x + w->width - hs_set_k(w, 8) &&
                           y >= sgeom.ry &&
                           y <= w->y + w->height - hs_set_k(w, 16);
            /* 下拉展开时是点击模态：点条目应用，点字段/外部只关闭，
             * 不让第一次点外部顺带触发下面的行操作。 */
            if (g_settings_page == 4 && g_disp_scale_open) {
                hs_disp_scale_geom_t dg;
                hs_disp_scale_geom(w, &dg);
                int total = dg.pad * 2 + dg.item_h * dg.count;
                if (x >= dg.popup_x && x <= dg.popup_x + dg.popup_w &&
                    y >= dg.popup_y + dg.pad && y <= dg.popup_y + total - dg.pad) {
                    int idx = (y - (dg.popup_y + dg.pad)) / dg.item_h;
                    if (idx >= 0 && idx < dg.count)
                        hs_disp_apply_scale(g_disp_scale_pcts[idx]);
                    return;
                }
                g_disp_scale_open = 0;
                g_content_dirty = 1;
                hpdesk_mark_dirty();
                return;
            }
            /* COMPACT 菜单按钮/抽屉优先于内容；打开时点外部先关闭。 */
            if (hs_settings_compact_nav_click(w, x, y)) return;
            /* M4: System 页语言行必须独立于左侧导航命中。
             * 旧实现把语言/驱动/通知/存储/注册表行判定嵌在 "点击 System 导航项"
             * 分支里，而导航项与内容行的 y 不可能同时命中，实际点不到。
             * 语言行 baseline = cy + 30(标题) + 6*24(六行) + 10(分隔) + 8
             * = w->y + 228（100% 缩放）。 */
            if (g_settings_page == 2) {
                int lang_y = sgeom.ry + hs_set_k(w, 30) +
                             6 * hs_set_k(w, 24) + hs_set_k(w, 10) +
                             hs_set_k(w, 8);
                int content_x = sgeom.rx;
                if (x >= content_x && y >= lang_y && y <= lang_y + hs_set_k(w, 24)) {
                    extern int l10n64_get_lang(void);
                    extern int l10n64_set_lang(int lang);
                    extern int reg64_set(const char *k, const char *v);
                    extern int reg64_save(void);
                    int nl = l10n64_get_lang() ? 0 : 1;
                    l10n64_set_lang(nl);
                    reg64_set("sys.lang", nl ? "en" : "zh");
                    reg64_save();
                    g_content_dirty = 1;
                    vga_puts("[SETTINGS] language switched (independent row hit)\n");
                    return;
                }
            }
            /* 第三层试点: 点击走控件命中, 不再手算子项下标。
             * 原来这里是 (y - menu_y)/SETK(32) + 宽度判断 —— 命中区与绘制区来自
             * 两套算法, 改间距就得两处同步。现在命中与绘制共用同一棵 hs_ui 树。 */
            if (!sgeom.compact && g_nav_root) {
                hs_settings_nav_layout(w->x + hs_set_k(w, 16), w->y + hs_set_k(w, 36),
                                       hs_set_k(w, 120), hs_set_k(w, 28), hs_set_k(w, 4));
                hs_ui_box_t *hit_item = hs_ui_hit(g_nav_root, x, y);
                int item = (hit_item && hit_item != g_nav_root) ? hit_item->tag : -1;
                if (item >= 0 && item < g_nav_count) {
                    g_settings_page = item;
                    g_disp_scroll = 0;
                    g_disp_scale_open = 0;
                    g_disp_adv_open = 0;
                    { extern void vga_put_hex(uint64_t);
                      vga_puts("[SETTINGS] nav page=");
                      vga_put_hex((uint64_t)item);
                      vga_puts("\n"); }
                    /* V0.13.39: System tab 内可点击操作 (语言切换 / 驱动刷新) */
                    if (item == 2 && g_settings_page == 2) {
                        int lang_y = w->y + hs_set_k(w, 36) + 6 * hs_set_k(w, 24) +
                                     hs_set_k(w, 18);
                        int drv_y = lang_y + hs_set_k(w, 24);
                        if (y >= lang_y && y <= lang_y + hs_set_k(w, 20)) {
                            extern int l10n64_get_lang(void);
                            extern int l10n64_set_lang(int lang);
                            extern int reg64_set(const char *k, const char *v);
                            extern int reg64_save(void);
                            int nl = l10n64_get_lang() ? 0 : 1;
                            l10n64_set_lang(nl);
                            reg64_set("sys.lang", nl ? "en" : "zh");
                            reg64_save();
                            vga_puts("[SETTINGS] language switched\n");
                            return;
                        }
                        if (y >= drv_y && y <= drv_y + hs_set_k(w, 20)) {
                            extern int drv_mgr_update(void);
                            vga_puts("[SETTINGS] refresh driver repo...\n");
                            int dn = drv_mgr_update();
                            if (dn > 0) {
                                char nb[64];
                                strcpy(nb, "Repo: ");
                                hs_itoa(dn, nb + strlen(nb));
                                strcpy(nb + strlen(nb), " drivers");
                                hs_notification_send("Driver Store", nb, 0, 5000);
                            } else {
                                hs_notification_send("Driver Store", "Refresh failed (network required)", 1, 5000);
                            }
                            return;
                        }
                        {
                            int npy = drv_y + hs_set_k(w, 24);
                            if (y >= npy && y <= npy + hs_set_k(w, 20)) {
                                extern void hs_notification_set_pos(int pos);
                                extern int hs_notification_get_pos(void);
                                int np = (hs_notification_get_pos() + 1) & 3;
                                hs_notification_set_pos(np);
                                vga_puts("[SETTINGS] notify pos changed\n");
                                return;
                            }
                        }
                        /* V0.13.39: 存储管理行点击 (挂载/卸载U盘) */
                        {
                            int sry = g_settings_storage_ry;
                            if (sry && y >= sry && y <= sry + hs_set_k(w, 20)) {
                                extern int storage_hal_get_device(void);
                                extern int usb64_mount_usb(void);
                                extern int usb64_umount_usb(void);
                                int on_usb = storage_hal_get_device() == 1;
                                int rc = on_usb ? usb64_umount_usb() : usb64_mount_usb();
                                vga_puts(rc == 0 ? "[SETTINGS] storage switched\n" : "[SETTINGS] storage switch failed\n");
                                return;
                            }
                        }
                        /* V0.13.39: 注册表/文件关联查看 */
                        {
                            int rry = g_settings_reg_ry;
                            if (rry && y >= rry && y <= rry + hs_set_k(w, 20)) {
                                extern int reg64_count(void);
                                extern const char *reg64_key_at(int i);
                                extern const char *reg64_value_at(int i);
                                vga_puts("== Registry ==\n");
                                int n = reg64_count();
                                for (int i = 0; i < n; i++) {
                                    const char *k = reg64_key_at(i);
                                    const char *v = reg64_value_at(i);
                                    if (k && v) {
                                        vga_puts("  ");
                                        vga_puts(k);
                                        vga_puts("=");
                                        vga_puts(v);
                                        vga_puts("\n");
                                    }
                                }
                                vga_puts("== end ==\n");
                                return;
                            }
                            int ary = g_settings_assoc_ry;
                            if (ary && y >= ary && y <= ary + 20) {
                                extern int file_assoc_count(void);
                                vga_puts("== File Associations ==\n");
                                int n = file_assoc_count();
                                for (int i = 0; i < n; i++) vga_puts("  (app.assoc.*)\n");
                                vga_puts("  default: txt/md/log->notes c/h/sh/py/json->editor\n");
                                vga_puts("  png/ico->imageviewer\n");
                                vga_puts("== end ==\n");
                                return;
                            }
                        }
                    }
                    return;
                }
            }
            /* M3: Input 页行点击 */
            if (g_settings_page == HS_SETTINGS_PAGE_INPUT) {
                if (y >= g_settings_ime_mode_ry && y <= g_settings_ime_mode_ry + hs_set_k(w, 20)) {
                    hs_ime_set_mode(hs_ime_mode() == HS_IME_MODE_ZH ? HS_IME_MODE_EN : HS_IME_MODE_ZH);
                    vga_puts("[SETTINGS] ime mode toggled\n");
                    return;
                }
                if (y >= g_settings_ime_cand_ry && y <= g_settings_ime_cand_ry + hs_set_k(w, 20)) {
                    int n = hs_ime_page_size();
                    n = (n == 9) ? 7 : ((n == 7) ? 5 : 9);
                    hs_ime_set_page_size(n);
                    vga_puts("[SETTINGS] ime candidates changed\n");
                    return;
                }
                if (y >= g_settings_ime_freq_ry && y <= g_settings_ime_freq_ry + hs_set_k(w, 20)) {
                    hs_ime_set_freq_enabled(!hs_ime_freq_enabled());
                    vga_puts("[SETTINGS] ime frequency toggled\n");
                    return;
                }
            }
            /* V0.62: Accounts 页 Change password 点击 → 进入输入模式 */
            if (g_settings_page == 5 && g_acct_pw_btn_x > 0 &&
                x >= g_acct_pw_btn_x && x <= g_acct_pw_btn_x + hs_set_k(w, 150) &&
                y >= g_acct_pw_btn_y && y <= g_acct_pw_btn_y + hs_set_k(w, 28)) {
                g_acct_pw_mode = 1;
                g_acct_pw_len = 0;
                g_acct_pw_buf[0] = 0;
                g_acct_pw_msg[0] = 0;
                vga_puts("[ACCT] password input mode on\n");
                {
                    extern void serial_puts(uint16_t port, const char *s);
                    serial_puts(0x3F8, "[ACCT] password input mode on\n");
                }
                g_content_dirty = 1;
                return;
            }
            /* V0.62: 屏保超时点击 —— Off/1/5/10 循环 */
            if (disp_hit && g_disp_ss_btn_x > 0 &&
                x >= g_disp_ss_btn_x && x <= g_disp_ss_btn_x + hs_set_k(w, HS_DISP_RES_W) &&
                y >= g_disp_ss_btn_y && y <= g_disp_ss_btn_y + hs_set_k(w, 24)) {
                if (g_screensaver_min == 0) g_screensaver_min = 1;
                else if (g_screensaver_min == 1) g_screensaver_min = 5;
                else if (g_screensaver_min == 5) g_screensaver_min = 10;
                else g_screensaver_min = 0;
                g_content_dirty = 1;
                return;
            }
            /* Display 页: 清除 LBA32 保存的显示请求 */
            if (disp_hit && g_disp_req_btn_x > 0 &&
                x >= g_disp_req_btn_x && x <= g_disp_req_btn_x + hs_set_k(w, 72) &&
                y >= g_disp_req_btn_y && y <= g_disp_req_btn_y + hs_set_k(w, 22)) {
#ifdef __x86_64__
                extern int hs_boot_req_clear(void);
                int crc = (g_disp_req_src == 2) ? hs_display_cfg_clear()
                                                : hs_boot_req_clear();
                strcpy(g_disp_msg, crc == 0 ? "Saved request cleared; auto next boot."
                                            : "Clear failed (boot config unwritable).");
#else
                strcpy(g_disp_msg, "Clear is 64-bit legacy only.");
#endif
                g_content_dirty = 1;
                return;
            }
            /* Display 页: 分辨率档位点击 -> 写 HEPBOOT.CFG(重启生效) */
            if (disp_hit && y >= g_disp_res_btn_y) {
                int rx_ = x - g_disp_res_btn_x;
                int ry_ = y - g_disp_res_btn_y;
                int gw_ = hs_set_k(w, HS_DISP_RES_GAPX);
                int gv_ = hs_set_k(w, HS_DISP_RES_GAPY);
                int bw_ = hs_set_k(w, HS_DISP_RES_W);
                int bh_ = hs_set_k(w, 26);
                if (rx_ >= 0 && ry_ >= 0 && gw_ > 0 && gv_ > 0) {
                    int col = rx_ / gw_, row = ry_ / gv_;
                    if (col < 2 && row < 2 &&
                        (rx_ % gw_) <= bw_ && (ry_ % gv_) <= bh_) {
                        int idx = row * 2 + col;
                        hs_display_apply_res(g_disp_res_w[idx], g_disp_res_h[idx]);
                        g_content_dirty = 1;
                        return;
                    }
                }
            }
            /* Display 页: UI Scale 下拉字段，点击展开/收起 */
            if (disp_hit && g_disp_scale_btn_x > 0 &&
                x >= g_disp_scale_btn_x &&
                x <= g_disp_scale_btn_x + hs_set_k(w, HS_DISP_RES_W) &&
                y >= g_disp_scale_btn_y &&
                y <= g_disp_scale_btn_y + hs_set_k(w, 28)) {
                g_disp_scale_open = !g_disp_scale_open;
                g_disp_scale_hover = hs_disp_scale_index();
                vga_printf("[SETTINGS] scale dropdown = %d click=%d,%d\n",
                           g_disp_scale_open, x, y);
                g_content_dirty = 1;
                hpdesk_mark_dirty();
                return;
            }
            /* Display 页: 高级缩放设置展开/收纳 */
            if (disp_hit && g_disp_adv_link_y > 0 &&
                x >= sgeom.rx &&
                x <= w->x + w->width - hs_set_k(w, 8) &&
                y >= g_disp_adv_link_y &&
                y <= g_disp_adv_link_y + g_disp_adv_link_h) {
                g_disp_adv_open = !g_disp_adv_open;
                vga_printf("[SETTINGS] advanced scaling = %d (link_y=%d click=%d,%d)\n",
                           g_disp_adv_open, g_disp_adv_link_y, x, y);
                g_content_dirty = 1;
                hpdesk_mark_dirty();
                return;
            }
            /* Display 页: 窗口投影开关 */
            if (disp_hit && g_disp_shadow_y > 0 &&
                y >= g_disp_shadow_y - 4 && y <= g_disp_shadow_y + 22 &&
                x >= w->x + hs_set_k(w, 16) && x <= w->x + w->width - hs_set_k(w, 16)) {
                g_shell.ui.window_shadow = g_shell.ui.window_shadow ? 0 : 1;
                g_content_dirty = 1;
                extern void hs_display_save(void);
                hs_display_save();
                vga_printf("[SETTINGS] window shadow = %d\n", g_shell.ui.window_shadow);
                return;
            }

            /* Display 页: 光标主题切换 */
            if (disp_hit && g_disp_cursor_y > 0 &&
                y >= g_disp_cursor_y - 4 && y <= g_disp_cursor_y + 22 &&
                x >= w->x + hs_set_k(w, 16) && x <= w->x + w->width - hs_set_k(w, 16)) {
                g_shell.ui.cursor_theme = g_shell.ui.cursor_theme ? 0 : 1;
                { extern void cursor64_set_theme(int t);
                  cursor64_set_theme(g_shell.ui.cursor_theme); }
                g_content_dirty = 1;
                extern void hs_display_save(void);
                hs_display_save();
                vga_printf("[SETTINGS] cursor theme = %d\n", g_shell.ui.cursor_theme);
                return;
            }

            /* V0.54.7: Appearance 页色板点击 — 取色器应用源色 */
            if (g_settings_page == 0) {
                hs_settings_geom_t geom;
                hs_settings_geom(w, &geom);
                int sw_x = geom.rx;
                int preset = hs_settings_swatch_hit_at(w, x, y);
                if (preset >= 0) {
                    hpdesk_set_theme(g_shell.theme);  /* 重置为当前主题默认色板 */
                    hs_theme_apply_source_color(g_theme_presets[preset]);
                    g_shell.theme_source = g_theme_presets[preset];
                    g_accent_manual = 1;
                    vga_puts("[SETTINGS] theme source color applied\n");
                    return;
                }
                /* V0.56: Wallpaper 行点击循环壁纸 (Clock Size 后 ry = cy+176) */
                {
                    int wp_y = geom.cy + hs_set_k(w, 176);
                    if (x >= sw_x && x <= sw_x + hs_set_k(w, 150) && y >= wp_y && y <= wp_y + hs_set_k(w, 20)) {
                        hs_wallpaper_cycle();
                        return;
                    }
                }
                /* 五种布局选择：与 render 的 chip 矩形同源。
                 * Layout 标签在 cy+202，chip 再下移 22。 */
                {
                    int ly = geom.cy + hs_set_k(w, 224);
                    for (int i = 0; i < HS_WP_LAYOUT_COUNT; i++) {
                        int bx = sw_x + i * (hs_set_k(w, 50) + hs_set_k(w, 4));
                        if (x >= bx && x <= bx + hs_set_k(w, 50) &&
                            y >= ly && y <= ly + hs_set_k(w, 20)) {
                            hs_wp_set_layout(i);
                            return;
                        }
                    }
                }
                /* V0.55.0: 桌面背景色 3x3 色板点击 */
                for (int i = 0; i < 9; i++) {
                    int bx = sw_x + hs_set_k(w, 76) + (i % 3) * hs_set_k(w, 22);
                    int by = geom.cy + hs_set_k(w, 264) + (i / 3) * hs_set_k(w, 22);
                    if (x >= bx && x <= bx + hs_set_k(w, 16) && y >= by && y <= by + hs_set_k(w, 16)) {
                        g_shell.colors.bg = g_color_presets[i];
                        g_wp_sel = 5;
                        hs_save_bg_color(g_color_presets[i]);
                        /* 必须强制全量重绘: 局部路径只重铺脏区壁纸, 屏幕其余部分会留着
                         * 旧底色, 表现为"设置里选了 A 桌面还是 B"或出现色块接缝。 */
                        g_content_dirty = 1;
                        vga_puts("[SETTINGS] desktop color applied\n");
                        return;
                    }
                }
            }
        }
    }
    /* 灵动岛点击切换展开/收起: 命中用与绘制同一套动画矩形。 */
    int island_x, island_y, island_w, island_h;
    hs_island_rect(&island_x, &island_y, &island_w, &island_h);
    if (x >= island_x && x <= island_x + island_w && y >= island_y && y <= island_y + island_h) {
        g_island_expanded = !g_island_expanded;
        g_island_target = g_island_expanded ? 100 : 0;   /* P0: 触发缓动 */
        hpdesk_mark_dirty();
        return;
    }

    /* 侧边栏标签点击切换 */
    int sx = hs_sx(g_shell.ui.sidebar_x);
    int sy = hs_sy(g_shell.ui.sidebar_y);
    int sw = hs_sx(g_shell.ui.sidebar_width);
    /* 侧栏收起/展开命中（必须先判，否则会落到下面的 tab 区域里） */
    {
        int shh = hs_sy(g_shell.ui.sidebar_height);
        int sww = hs_sx(g_shell.ui.sidebar_width);
        int max_sh = g_shell.screen_height - sy - hs_sy(16);
        if (max_sh > 0 && shh > max_sh) shh = max_sh;
        int max_sw = g_shell.screen_width * 2 / 5;
        if (max_sw > 0 && sww > max_sw) sww = max_sw;
        if (g_sidebar_collapsed) {
            int hw = hs_sx(14), hh = hs_sy(96);
            int hy = sy + shh / 2 - hh / 2;
            if (x >= sx && x <= sx + hw && y >= hy && y <= hy + hh) {
                g_sidebar_collapsed = 0;
                hs_save_sidebar_collapsed(0);
                hpdesk_mark_dirty();
                return;
            }
        } else if (hs_panel_is_enabled("sidebar")) {
            int bw = hs_sx(20), bh = hs_sy(20);
            int bx = sx + sww - hs_sx(26);
            int byy = sy + hs_sy(12) + hs_sy(4);
            if (x >= bx && x <= bx + bw && y >= byy && y <= byy + bh) {
                g_sidebar_collapsed = 1;
                hs_save_sidebar_collapsed(1);
                hpdesk_mark_dirty();
                return;
            }
        }
    }
    int tab_y = sy + hs_sy(12);
    int tab_h = hs_sy(28);
    int tab_w = (sw - hs_sx(24) - hs_sx(28)) / 2;
    if (y >= tab_y && y <= tab_y + tab_h) {
        for (int i = 0; i < 2; i++) {
            int tx = sx + hs_sx(12) + i * tab_w;
            if (x >= tx && x <= tx + tab_w - hs_sx(4)) {
                g_sidebar_tab = i;
                g_sidebar_scroll = 0;   /* V0.55: 切页重置滚动 */
                /* V0.57.0: 切页必须显式请求重绘 —— 按需合成下不然页面外观不变,
                 * 看起来就像"点了标签没反应"。 */
                hpdesk_mark_dirty();
                return;
            }
        }
    }

    /* V0.56.2: Apps 页图标点击。
     * 之前该页只有渲染没有命中测试 —— 图标看得见, 点上去毫无反应,
     * 这是"鼠标点了没反应"的真实缺陷之一。坐标复用渲染所用的
     * hs_apps_cell_pos(), 避免两套公式漂移。 */
    if (g_sidebar_tab == 0 && hs_panel_is_enabled("sidebar")) {
        for (int i = 0; i < g_shell.app_count; i++) {
            int ax = 0, ay = 0;
            if (!hs_apps_cell_pos(i, &ax, &ay)) continue;
            if (x >= ax - hs_sx(4) && x <= ax + hs_s(48) + hs_sx(4) &&
                y >= ay - hs_sy(4) && y <= ay + hs_sy(70)) {
                hs_launch_app_index(i);
                hpdesk_mark_dirty();
                return;
            }
        }
    }

    /* Dock 图标点击启动应用。
     *
     * 命中区必须和 hs_dock_render() 的“放大态”一致：鼠标靠近 Dock 时图标会
     * 向上放大，Dock 背景也会向上长高。旧实现只按未放大的 dock_y/icon_size
     * 判定，点放大图标的上半部会落在 dock_y 之上，直接被当成桌面点击 ——
     * 表现就是“Dock 看得见、点不动”。 */
    int dock_h = hs_sy(g_shell.ui.dock_height);
    int dock_w = hs_sx(g_shell.ui.dock_width);
    int dock_x = (g_shell.screen_width - dock_w) / 2;
    int hover_zone = hs_sy(100);
    int dock_visible = (g_shell.mouse_y > g_shell.screen_height - hover_zone);
    if (dock_visible && dock_w > 0) {
        int icon_count = 8;
        int base_size = hs_s(g_shell.ui.dock_icon_size);
        int spacing = (dock_w - icon_count * base_size) / (icon_count + 1);
        int range = hs_sx(110);
        int max_extra = 0;
        for (int i = 0; i < icon_count; i++) {
            int slot_cx = dock_x + spacing + i * (base_size + spacing) + base_size / 2;
            int d = x - slot_cx;
            if (d < 0) d = -d;
            int extra = (d < range) ? (range - d) * (base_size / 2) / range : 0;
            if (extra > max_extra) max_extra = extra;
        }
        int dock_y = g_shell.screen_height - dock_h
                     - hs_sy(g_shell.ui.dock_margin_bottom) - max_extra;
        int hit_h = dock_h + max_extra;
        if (y >= dock_y && y <= dock_y + hit_h) {
            /* 以图标中心最近者为准；放大后图标会互相重叠，不能用先命中者。 */
            int best = -1, best_dist = 0x7FFFFFFF;
            for (int i = 0; i < icon_count; i++) {
                int slot_cx = dock_x + spacing + i * (base_size + spacing) + base_size / 2;
                int d = x - slot_cx;
                if (d < 0) d = -d;
                int extra = (d < range) ? (range - d) * (base_size / 2) / range : 0;
                int sz = base_size + extra;
                if (d <= sz / 2 && d < best_dist) {
                    best = i;
                    best_dist = d;
                }
            }
            if (best >= 0) {
                /* 图标映射：T=终端 F=文件 B=浏览器 S=设置 E=编辑器 C=计算器 N=记事本 A=关于 */
                int app_map[] = {HS_APP_TERMINAL, HS_APP_FILES, HS_APP_BROWSER,
                                 HS_APP_SETTINGS, HS_APP_EDITOR, HS_APP_CALCULATOR,
                                 HS_APP_NOTES, HS_APP_ABOUT};
                g_pending_app = app_map[best];
                hpdesk_mark_dirty();
                return;
            }
        }
    }

}
/* 底部Dock栏 */
static void hs_dock_render(void)
{
    int dock_h = hs_sy(g_shell.ui.dock_height);
    int dock_w = hs_sx(g_shell.ui.dock_width);
    int dock_x = (g_shell.screen_width - dock_w) / 2;

    /* 悬停检测：鼠标接近底部时完全显示Dock，否则只显示小把手 */
    int hover_zone = hs_sy(100);  /* 底部100像素为触发区 */
    int dock_visible = (g_shell.mouse_y > g_shell.screen_height - hover_zone);

    int handle_h = hs_sy(6);  /* 隐藏状态下的小把手高度 */
    int dock_y;

    if (dock_visible) {
        /* 完全显示 */
        dock_y = g_shell.screen_height - dock_h - hs_sy(g_shell.ui.dock_margin_bottom);
    } else {
        /* 只显示底部小把手 */
        dock_y = g_shell.screen_height - handle_h - hs_sy(4);
        dock_h = handle_h;
        /* 小把手更窄 */
        dock_w = hs_sx(120);
        dock_x = (g_shell.screen_width - dock_w) / 2;
    }

    /* Dock背景（毛玻璃效果; 悬停放大时同步变高, 对齐 Clavis bandThickness） */
    int icon_count = 8;
    int base_size = hs_s(g_shell.ui.dock_icon_size);
    int spacing = (dock_w - icon_count * base_size) / (icon_count + 1);
    int range = hs_sx(110);
    int max_extra = 0;
    if (dock_visible) {
        for (int i = 0; i < icon_count; i++) {
            int slot_cx = dock_x + spacing + i * (base_size + spacing) + base_size / 2;
            int d = g_shell.mouse_x - slot_cx;
            if (d < 0) d = -d;
            int extra = (d < range) ? (range - d) * (base_size / 2) / range : 0;
            if (extra > max_extra) max_extra = extra;
        }
        dock_y -= max_extra;
        dock_h += max_extra;
    }
    hs_fill_rounded_rect(dock_x, dock_y, dock_w, dock_h, hs_s(g_shell.ui.corner_radius), g_shell.colors.window_bg);
    hs_draw_rounded_rect(dock_x, dock_y, dock_w, dock_h, hs_s(g_shell.ui.corner_radius), g_shell.colors.border);

    if (!dock_visible) {
        /* 隐藏状态：只画一个小指示条 */
        int indicator_w = hs_sx(40);
        int indicator_x = dock_x + (dock_w - indicator_w) / 2;
        hs_fill_rounded_rect(indicator_x, dock_y + 1, indicator_w, handle_h - 2, hs_s(2), g_shell.colors.accent);
        return;
    }

    /* 应用图标 (对齐 Clavis DockSurface: 悬停放大, 线性衰减, 底边对齐)。
     * 图标与应用抽屉同一套语义映射，禁止再用字母占位。 */
    const uint32_t *icons[] = {
        hs_ico_menu_bar, hs_ico_home_v2, hs_ico_search, hs_ico_settings,
        hs_ico_mail, hs_ico_add, hs_ico_doc_list, hs_ico_grid_all
    };
    int baseline = dock_y + dock_h - hs_sy(8);

    for (int i = 0; i < icon_count; i++) {
        int slot_cx = dock_x + spacing + i * (base_size + spacing) + base_size / 2;
        int d = g_shell.mouse_x - slot_cx;
        if (d < 0) d = -d;
        int extra = (d < range) ? (range - d) * (base_size / 2) / range : 0;
        int sz = base_size + extra;
        int ix = slot_cx - sz / 2;
        int iy = baseline - sz;

        /* 图标背景 */
        hs_fill_rounded_rect(ix, iy, sz, sz, hs_s(10), g_shell.colors.accent);

        int icon_sz = sz * 3 / 4;
        hs_icon_bmp(ix + (sz - icon_sz) / 2, iy + (sz - icon_sz) / 2,
                    icon_sz, hs_on_accent(), icons[i]);
    }
}

/* 鼠标更新：跟踪位置 */
/* V0.57.0: 悬停目标编号 —— 0..2 侧栏标签, 100+i Apps 图标, -1 无。
 * 用途: 只有在悬停目标变化时才请求重绘, 既保住按需渲染的收益(不再全屏 60fps 重画),
 * 又让悬停高亮真的能出现 —— 之前 update_mouse 完全不 mark_dirty,
 * 按需合成下"移动指针"不会触发任何重绘, 悬停状态永远刷不出来。 */
static int hs_hover_id(int x, int y)
{
    if (!hs_panel_is_enabled("sidebar")) return -1;
    int sx = hs_sx(g_shell.ui.sidebar_x), sy = hs_sy(g_shell.ui.sidebar_y);
    int sw = hs_sx(g_shell.ui.sidebar_width), sh = hs_sy(g_shell.ui.sidebar_height);
    if (x < sx || x > sx + sw || y < sy || y > sy + sh) return -1;

    int tab_y = sy + hs_sy(12), tab_h = hs_sy(28), tab_w = (sw - hs_sx(24)) / 2;
    if (y >= tab_y && y <= tab_y + tab_h) {
        for (int i = 0; i < 2; i++) {
            int tx = sx + hs_sx(12) + i * tab_w;
            if (x >= tx && x <= tx + tab_w - hs_sx(4)) return i;
        }
        return -1;
    }
    if (g_sidebar_tab == 0) {
        for (int i = 0; i < g_shell.app_count; i++) {
            int ax = 0, ay = 0;
            if (!hs_apps_cell_pos(i, &ax, &ay)) continue;
            if (x >= ax && x < ax + hs_s(48) && y >= ay && y < ay + hs_sy(70)) return 100 + i;
        }
    }
    return -1;
}

void hpdesk_update_mouse(int x, int y)
{
    g_shell.mouse_x = x;
    g_shell.mouse_y = y;
    /* OBS-02: 边缘缩放优先于移动拖拽 */
    hs_window_resize_move(x, y);
    /* 窗口拖拽移动 */
    hs_window_drag_move(x, y);
    /* Files 列表项拖拽(越过阈值才真正进入拖拽态) */
    {
        extern void hs_files_drag_move(int x, int y);
        hs_files_drag_move(x, y);
    }

    /* V0.57.0: 悬停目标变化 → 触发一次重绘 */
    static int last_hover = -2;
    int now_hover = hs_hover_id(x, y);
    /* 指针处于侧栏内时也持续重绘: 光线/时钟之外的"指针在面板上"这一状态本身就是脏的 */
    int in_sidebar = (now_hover != -1);
    if (now_hover != last_hover || in_sidebar) {
        last_hover = now_hover;
        hpdesk_mark_dirty();
    }
}


#ifndef __x86_64__
/* 32 位 Settings 最小点击路由。
 *
 * 32 位没有 hsinput.c / desktop64.c 的事件泵，hpdesk_handle_click 从未被
 * 调用（Settings 能画出来但点不动）。这里只接管 Settings 的导航、语言行
 * 和 Input 三行，不碰窗口拖拽/文件管理器等其他 64 位路径；命中前先用
 * hs_window_at 确认 Settings 是顶层窗口，避免穿透到下面的终端。
 * 返回 1 = 本次点击已被 Settings 消费。 */
int hpdesk32_settings_click(int x, int y)
{
    hs_window_t *w = g_nav_win;
    extern void serial_puts(uint16_t, const char *);
    if (!w || !w->visible || w->render != hs_settings_window_render) return 0;
    if (hs_window_at(x, y) != w) return 0;
    if (x < w->x || x > w->x + w->width || y < w->y || y > w->y + w->height) return 0;

    hs_settings_geom_t sgeom;
    hs_settings_geom(w, &sgeom);
    if (hs_settings_compact_nav_click(w, x, y)) return 1;

    /* System 页语言行：与 M4 64 位命中公式一致，统一走 geom。 */
    if (g_settings_page == 2) {
        int lang_y = sgeom.ry + hs_set_k(w, 30) +
                     6 * hs_set_k(w, 24) + hs_set_k(w, 10) + hs_set_k(w, 8);
        int content_x = sgeom.rx;
        if (x >= content_x && y >= lang_y && y <= lang_y + hs_set_k(w, 24)) {
            int nl = l10n64_get_lang() ? 0 : 1;
            l10n64_set_lang(nl);
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] language toggled\n");
            { extern void serial_puts(uint16_t, const char *);
              serial_puts(0x3F8, "[SETTINGS32] language toggled\n"); }
            return 1;
        }
    }

    /* Appearance 页色板：32 位与 64 位共用同一棵 hs_ui 色板树。 */
    if (g_settings_page == 0) {
        int preset = hs_settings_swatch_hit_at(w, x, y);
        if (preset >= 0) {
            hpdesk_set_theme(g_shell.theme);
            hs_theme_apply_source_color(g_theme_presets[preset]);
            g_shell.theme_source = g_theme_presets[preset];
            g_accent_manual = 1;
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] theme source color applied\n");
            { extern void serial_puts(uint16_t, const char *);
              serial_puts(0x3F8, "[SETTINGS32] theme source color applied\n"); }
            return 1;
        }
    }

    /* 左侧 8 项导航：命中与绘制共用 hs_ui 树；COMPACT 已走抽屉。 */
    if (!sgeom.compact && g_nav_root) {
        hs_settings_nav_layout(w->x + hs_set_k(w, 16), w->y + hs_set_k(w, 36),
                               hs_set_k(w, 120), hs_set_k(w, 28), hs_set_k(w, 4));
        hs_ui_box_t *hit = hs_ui_hit(g_nav_root, x, y);
        int item = (hit && hit != g_nav_root) ? hit->tag : -1;
        if (item >= 0 && item < g_nav_count) {
            g_settings_page = item;
            g_disp_scroll = 0;
            g_disp_scale_open = 0;
            g_disp_adv_open = 0;
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] nav page=");
            { extern void vga_put_hex(uint64_t); vga_put_hex((uint64_t)item); }
            vga_puts("\n");
            { extern void serial_puts(uint16_t, const char *);
              extern void vga_put_hex(uint64_t);
              serial_puts(0x3F8, "[SETTINGS32] nav page=");
              vga_put_hex((uint64_t)item); serial_puts(0x3F8, "\n"); }
            return 1;
        }
    }

    /* Input 页三行：与 64 位同样读写 hs_ime 的真实状态。 */
    if (g_settings_page == HS_SETTINGS_PAGE_INPUT) {
        if (y >= g_settings_ime_mode_ry && y <= g_settings_ime_mode_ry + hs_set_k(w, 20)) {
            hs_ime_set_mode(hs_ime_mode() == HS_IME_MODE_ZH ? HS_IME_MODE_EN : HS_IME_MODE_ZH);
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] ime mode toggled\n");
            return 1;
        }
        if (y >= g_settings_ime_cand_ry && y <= g_settings_ime_cand_ry + hs_set_k(w, 20)) {
            int n = hs_ime_page_size();
            n = (n == 9) ? 7 : ((n == 7) ? 5 : 9);
            hs_ime_set_page_size(n);
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] ime candidates changed\n");
            return 1;
        }
        if (y >= g_settings_ime_freq_ry && y <= g_settings_ime_freq_ry + hs_set_k(w, 20)) {
            hs_ime_set_freq_enabled(!hs_ime_freq_enabled());
            g_content_dirty = 1;
            hpdesk_mark_dirty();
            vga_puts("[SETTINGS32] ime frequency toggled\n");
            return 1;
        }
    }

    /* Accounts 页改密码入口：与 64 位同一套 g_acct_pw_* 状态，按键由
     * hpdesk32_account_key 消费。 */
    if (g_settings_page == 5 && g_acct_pw_btn_x > 0 &&
        x >= g_acct_pw_btn_x && x <= g_acct_pw_btn_x + hs_set_k(w, 150) &&
        y >= g_acct_pw_btn_y && y <= g_acct_pw_btn_y + hs_set_k(w, 28)) {
        g_acct_pw_mode = 1;
        g_acct_pw_len = 0;
        g_acct_pw_buf[0] = 0;
        g_acct_pw_msg[0] = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        vga_puts("[ACCT32] password input mode on\n");
        serial_puts(0x3F8, "[ACCT32] password input mode on\n");
        return 1;
    }
    return 0;
}

/* 32 位锁屏/登录态查询 + 最小按键状态机。
 *
 * 不能直接调 hpdesk_handle_key：桌面分支会拉进 hs_systools/hs_apps/
 * hs_oobe/hs_files 等 64 位专属符号，32 位链接必断。这里只复刻锁屏
 * 需要的 1→2 揭示、2→3 解锁、Esc 回锁屏、退格与可打印字符，解锁后
 * 由终端自己接管键盘。 */
int hpdesk32_is_locked(void) { return g_locked; }

int hpdesk32_lock_key(int key)
{
    if (g_locked == 0) return 0;
    if (g_locked == 3) {
        /* 解锁淡出依赖每帧 hs_lock_tick，但 hpdesk 的按需渲染在无脏区时
         * 会跳过整帧，g_locked 可能永远停在 3，后续 F12/IME 全被吞。
         * 32 位没有 64 位主循环的 animating 判定，这里直接收尾。 */
        g_locked = 0;
        g_lock_reveal_t = 0;
        g_lock_reveal_target = 0;
        g_lock_anim_t0 = 0;
        g_lock_anim_from = 0;
        hs_lock_snapshot_free();
        g_content_dirty = 1;
        vga_puts("[LOCK32] fade forced done\n");
        return 0;   /* 本键继续交给桌面（例如 F12） */
    }
    if (g_locked == 1) {
        hs_lock_begin_login("key");
        return 1;
    }
    /* g_locked == 2: 登录页 */
    if (key == 27) {
        g_locked = 1;
        hs_lock_anim_begin(g_lock_reveal_t, 0);
        g_content_dirty = 1;
        vga_puts("[LOCK32] state: login -> lock (ESC)\n");
        return 1;
    }
    if (key == '\n' || key == '\r' || key == 0x1C) {
        if (hs_login_submit()) hs_login_unlock();
        else hs_login_reject();
        g_content_dirty = 1;
        return 1;
    }
    if (key == '\b' || key == 0x0E) {
        if (g_password_len > 0) g_password[--g_password_len] = 0;
        g_content_dirty = 1;
        return 1;
    }
    if (g_password_len < 31 && key >= 32 && key < 127) {
        g_login_err = 0;
        g_password[g_password_len++] = (char)key;
        g_password[g_password_len] = 0;
        g_content_dirty = 1;
        return 1;
    }
    return 1;
}

/* 32 位 Accounts 改密码键盘态：在终端消费前拦截，避免密码字符落进
 * 终端输入行。返回 1 = 本次按键已由账户页消费。 */
int hpdesk32_account_key(int key)
{
    extern int auth64_create_account(const char *, const char *, int, const char *);
    extern int auth64_current_role(void);
    extern const char *auth64_user_name(void);
    extern void serial_puts(uint16_t port, const char *s);

    if (!g_acct_pw_mode) return 0;
    if (key == '\n' || key == '\r' || key == 0x1C) {
        if (g_acct_pw_len >= 6) {
            int rc = auth64_create_account(auth64_user_name(), g_acct_pw_buf,
                                           auth64_current_role(), 0);
            if (rc == 0) {
                const char *ok = "Password updated.";
                int i = 0;
                while (ok[i] && i < 63) { g_acct_pw_msg[i] = ok[i]; i++; }
                g_acct_pw_msg[i] = 0;
                serial_puts(0x3F8, "[ACCT32] password updated\n");
            } else {
                const char *bad = "Update failed (check account state).";
                int i = 0;
                while (bad[i] && i < 63) { g_acct_pw_msg[i] = bad[i]; i++; }
                g_acct_pw_msg[i] = 0;
                serial_puts(0x3F8, "[ACCT32] password update FAILED\n");
            }
        } else {
            const char *shortp = "Too short (>= 6 chars).";
            int i = 0;
            while (shortp[i] && i < 63) { g_acct_pw_msg[i] = shortp[i]; i++; }
            g_acct_pw_msg[i] = 0;
        }
        g_acct_pw_mode = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    if (key == '\b' || key == 0x0E) {
        if (g_acct_pw_len > 0) g_acct_pw_buf[--g_acct_pw_len] = 0;
        g_content_dirty = 1;
        return 1;
    }
    if (g_acct_pw_len < 55 && key >= 32 && key < 127) {
        g_acct_pw_buf[g_acct_pw_len++] = (char)key;
        g_acct_pw_buf[g_acct_pw_len] = 0;
        g_content_dirty = 1;
    }
    return 1;
}

/* 32 位 PS/2 鼠标泵。QEMU/真机只更新 mouse.c 的坐标，hpdesk 的
 * g_shell.mouse_x/y 从来没人同步，所以光标永远在 (0,0)、点击也无人接。
 * 这里把坐标同步进桌面，并在左键按下时交给 IME 候选条 / Settings。 */
void hpdesk32_poll_input(void)
{
    extern int mouse_get_x(void);
    extern int mouse_get_y(void);
    extern uint8_t mouse_get_buttons(void);
    extern void mouse_poll_aux(void);
    mouse_poll_aux();
    int x = mouse_get_x();
    int y = mouse_get_y();
    uint8_t b = mouse_get_buttons();
    static uint8_t last_b;
    int moved = (x != g_shell.mouse_x || y != g_shell.mouse_y);
    if (moved) {
        g_shell.mouse_x = x;
        g_shell.mouse_y = y;
        hpdesk_mark_dirty();
    }
    if ((b & 1) && !(last_b & 1)) {
        (void)hs_ime_mouse_release();   /* 清上一轮被候选条吞掉的抬起态 */
        if (!hs_ime_click(x, y)) {
            (void)hpdesk32_settings_click(x, y);
        }
    }
    last_b = b;
}
#endif

/* 鼠标按下：检测窗口标题栏启动拖拽 */
void hpdesk_mouse_down(int x, int y)
{
    /* V0.55 P3-GUI: 首启向导期间禁止拖拽桌面窗口(仅桌面态; 锁屏/登录不拦截) */
    {
        extern int hs_oobe_active(void);
        if (g_locked == 0 && hs_oobe_active()) return;
    }
    /* 候选浮层浮在窗口之上，必须先于顶栏/窗口命中消费，否则会穿透。 */
    if (hs_ime_click(x, y)) return;
    /* L6: 全屏时系统栏与标题栏均隐藏；按下只作为窗口内容层点击，
     * 顶栏齿轮/电池、Dock、侧栏和窗口拖拽都不参与命中。 */
    if (hs_window_fullscreen_active()) return;
    /* 顶栏右上角齿轮 = 控制中心开关。齿轮是从右数第二个图标(power 最右)。
     * 命中区必须跟 hs_top_bar_render 里同一套几何算, 否则缩放后点不中。 */
    {
        int margin = hs_sx(10);
        int icon_size = hs_s(24);
        int power_x = hs_bar_icon_x(0);
        int gear_x = hs_bar_icon_x(1);
        int bar_top = hs_sy(8);
        int bar_h = hs_sy(g_shell.ui.bar_height);
        int gear_y = hs_bar_icon_y();
        /* V0.62: power 图标（最右）→ 弹出注销/重启/关机菜单 */
        if (x >= power_x && x <= power_x + icon_size &&
            y >= gear_y && y <= gear_y + icon_size) {
            g_power_menu_open = !g_power_menu_open;
            g_battery_panel_open = 0;
            g_content_dirty = 1;
            return;
        }
        /* V0.62: 菜单项命中（优先于其他点击） */
        if (g_power_menu_open) {
            int mw = hs_sx(150), mh = hs_sy(34);
            int mx = g_shell.screen_width - margin - hs_sx(14) - mw;
            int my = bar_top + bar_h + hs_sy(4);
            if (x >= mx && x <= mx + mw && y >= my && y <= my + mh * 3) {
                int idx = (y - my) / mh;
                if (idx == 0) {         /* 注销：冻结桌面并回锁屏 */
                    g_power_menu_open = 0;
                    hs_lock_enter();
                } else if (idx == 1) {  /* 重启 */
                    arch_reboot();
                } else {                /* 关机 */
                    hs_poweroff_begin();
                }
                return;
            }
        }
        if (x >= gear_x && x <= gear_x + icon_size &&
            y >= gear_y && y <= gear_y + icon_size) {
            g_cc_open = !g_cc_open;
            g_battery_panel_open = 0;
            g_content_dirty = 1;
            return;
        }
        /* 电池图标 → 展开/收起电量面板。判定用 hs_battery_icon_rect(),
         * 与绘制同一个槽位; ACPI 没探到电池时它返回 0, 这里整段不生效。 */
        {
            int bx, by, bs;
            if (hs_battery_icon_rect(&bx, &by, &bs) &&
                x >= bx && x <= bx + bs && y >= by && y <= by + bs) {
                g_battery_panel_open = !g_battery_panel_open;
                g_power_menu_open = 0;
                g_cc_open = 0;
                g_content_dirty = 1;
                vga_puts(g_battery_panel_open ? "[DESK] battery panel open\n"
                                              : "[DESK] battery panel close\n");
                return;
            }
        }
        /* 电池面板内部: 右下角入口进 Settings 电池页, 其余位置吞掉点击 */
        if (g_battery_panel_open) {
            hs_bat_panel_t pg;
            hs_battery_panel_geom(&pg);
            if (pg.w > 0 &&
                x >= pg.link_x && x <= pg.link_x + pg.link_w &&
                y >= pg.link_y && y <= pg.link_y + pg.link_h) {
                g_battery_panel_open = 0;
                g_content_dirty = 1;
                vga_puts("[DESK] battery panel -> settings page=battery\n");
                hs_settings_show_page(HS_SETTINGS_PAGE_BATTERY);
                return;
            }
            if (pg.w > 0 && x >= pg.x && x <= pg.x + pg.w &&
                y >= pg.y && y <= pg.y + pg.h) {
                return;
            }
            /* 点面板外: 收起, 但这次点击继续按普通点击处理 */
            g_battery_panel_open = 0;
            g_content_dirty = 1;
        }
        /* 点到菜单外：收起 */
        if (g_power_menu_open) {
            g_power_menu_open = 0;
            g_content_dirty = 1;
        }
    }
    /* Files 列表项拖拽: 必须命中最顶层窗口是 Files, 否则被压住的窗口会"隔空"接管 */
    {
        extern hs_window_t *hs_window_at(int x, int y);
        extern int hs_files_drag_begin(int x, int y);
        hs_window_t *tw = hs_window_at(x, y);
        if (tw && tw->title[0] == 'F' && strcmp(tw->title, "Files") == 0) {
            g_files_drag_consumed = 0;
            if (hs_files_drag_begin(x, y)) return;
        }
    }
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        /* OBS-02: 边缘/四角先于标题栏拖拽，8px 抓取带内启动缩放。 */
        int ef = hs_window_edge_flags(w, x, y);
        if (ef) {
            hs_window_resize_begin_at(w, x, y, ef);
            return;
        }
        /* 命中区必须与绘制用同一套缩放, 否则放大后按钮画得大、点得小 */
        if (x >= w->x && x <= w->x + w->width &&
            y >= w->y && y <= w->y + hs_sy(24)) {
            /* Files 多标签: 标签就画在标题栏里, 命中优先于"拖窗口/双击最大化" */
            if (strcmp(w->title, "Files") == 0) {
                extern int hs_files_tab_click(int x, int y);
                if (hs_files_tab_click(x, y)) return;
            }
            /* V0.13.16: 标题栏按钮: 全屏/最小化/最大化/关闭 (无背景) */
            int bw24 = hs_sx(24);
            int fs_x = w->x + w->width - hs_sx(92);
            int min_x = w->x + w->width - hs_sx(68);
            int max_x = w->x + w->width - hs_sx(44);
            int close_x = w->x + w->width - hs_sx(20);
            if (w->layout_spec && w->layout_spec->fullscreen_modes != 0 &&
                x >= fs_x && x <= fs_x + bw24) {
                int r = hs_window_toggle_fullscreen(w);
                if (r < 0)
                    hs_notification_send("Fullscreen", "This app has no fullscreen mode", 1, 3000);
                return;
            }
            if (x >= min_x && x <= min_x + bw24) {
                hs_window_minimize(w);
                return;
            }
            if (x >= max_x && x <= max_x + bw24) {
                hs_window_toggle_maximize(w);
                return;
            }
            if (x >= close_x && x <= close_x + bw24) {
                hs_window_recycle(w->id);
                return;
            }
            /* V0.13.16: 双击标题栏(非按钮区) → 最大化/还原 */
            extern uint64_t pit64_get_ms(void);
            static hs_window_t *dbl_win = 0;
            static uint64_t dbl_ms = 0;
            uint64_t now = pit64_get_ms();
            if (dbl_win == w && now - dbl_ms < 400) {
                hs_window_toggle_maximize(w);
                dbl_win = 0;
                return;
            }
            dbl_win = w;
            dbl_ms = now;
            g_drag_window = w;
            g_drag_offset_x = x - w->x;
            g_drag_offset_y = y - w->y;
            g_dragging = 1;
            return;
        }
    }
}

/* 鼠标释放：结束拖拽 */
void hpdesk_mouse_up(int x, int y)
{
    hpdesk_mark_dirty();   /* P0: 交互发生, 内容需重绘 */
    {
        extern int hs_files_drag_end(int x, int y);
        if (hs_files_drag_end(x, y)) g_files_drag_consumed = 1;
    }
    hs_window_resize_end();
    hs_window_drag_end();
}

/* ============================================================================
 * 主渲染
 * ========================================================================== */

extern void gfx64_set_target_back(void);
extern void gfx64_present(void);
extern void cursor64_draw(int x, int y);
extern int cursor64_load_file(const char *path, int want);
extern int cursor64_ready(void);
extern int cursor64_nominal(void);
extern int cursor64_hotspot_x(void);
extern int cursor64_hotspot_y(void);
extern int cursor64_pick_size(int w, int h);

/* ============================================================================
 * V0.55.0 P0: 按需合成（离屏缓冲按需提交 + 光标独立层）
 *
 * 旧行为: 每帧无条件把壁纸/面板/窗口/文字全量重画到后台缓冲再 present,
 *         60fps 下即使画面完全静止也在满负荷跑软件光栅。
 * 新行为:
 *   1) 内容只在 dirty(交互/动画/兜底节流) 时重绘到后台缓冲;
 *   2) 提交(present) 每帧把后台内容整块拷到前台, 顺带覆盖上一帧光标残影;
 *   3) 光标只画在前台, 不进入后台缓冲 —— 鼠标移动不再触发内容重绘;
 *   4) 内容不动且鼠标不动时直接 return, 本轮零绘制。
 * ========================================================================== */
static int g_content_dirty = 1;
static int g_last_mx = -1, g_last_my = -1;
/* P0 观测: 重绘/跳过帧计数, 用于证明按需合成生效 */
static uint32_t g_redraw_frames = 0, g_skip_frames = 0;
static uint32_t g_cursor_frames = 0;   /* P0: 只刷光标的帧数(未整帧重绘) */
/* P0 演示: 启动时灵动岛展开->收回一次, 展示缓动 */
static int g_welcome_frame = -1;

/* 供 hpdesk_mark_dirty 遍历窗口用 */
hs_window_t *hs_wm_windows(int *count)
{
    if (count) *count = g_wm.window_count;
    return g_wm.windows;
}

/* ===== §5-2 桌面状态收 owner =====
 * 脏矩形与窗口 content_dirty 只有桌面主循环这一个写者。
 * 跨核线程(AP 上跑的 khouse 等)想标脏时不能直接改这些状态 —— 脏矩形是
 * 4 个 int 的并集运算, 两个核同时改会算出"只有半个矩形"的脏区;
 * 窗口的 content_dirty 同理。所以非 owner 只置一个请求位, owner 每帧取走执行。
 * 判据: 串口能看到 deferred 请求被 owner 消费的次数。 */
extern void vga_put_hex(uint64_t v);
static volatile uint32_t g_desk_req_dirty = 0;
static volatile uint32_t g_desk_ext_requests = 0;

/* 真正改桌面状态的那一步, 只允许 owner 上下文执行 */
static void desk_apply_dirty(void)
{
    g_content_dirty = 1;
    /* 全局"有东西变了"无法定位到具体窗口, 保守起见把所有窗口标脏。 */
    extern hs_window_t *hs_wm_windows(int *count);
    int n = 0;
    hs_window_t *ws = hs_wm_windows(&n);
    for (int i = 0; i < n; i++) ws[i].content_dirty = 1;
}

/* owner 每帧调用: 把跨核请求转成真实状态变更 */
void hpdesk_deskstate_drain(void)
{
    if (!__atomic_load_n(&g_desk_req_dirty, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&g_desk_req_dirty, 0, __ATOMIC_RELEASE);
    desk_apply_dirty();
    static int logged = 0;
    if (!logged) {
        logged = 1;
        vga_puts("[DESKOWN] deferred handled, ext_requests=");
        vga_put_hex((uint64_t)__atomic_load_n(&g_desk_ext_requests, __ATOMIC_RELAXED));
        vga_puts("\n");
    }
}

/* M2-09: 周期性状态刷新的门控 —— 只有真的在显示动态 CPU/MEM 数值的
 * UI（展开的灵动岛、可见的任务管理器）才需要低频标脏。之前 desktop64
 * 无条件 0.5s 标一次，锁屏/静态桌面也被拖进全屏重绘。 */
int hpdesk_periodic_refresh_needed(void)
{
    if (g_locked != 0) return 0;
    if (g_island_expanded || g_island_t > 0) return 1;
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->visible && w->workspace == g_shell.current_workspace &&
            w->app_id == HS_APP_TASK)
            return 1;
    }
    return 0;
}

void hpdesk_mark_dirty(void)
{
    if (!hpdesk_is_owner()) {
        __atomic_store_n(&g_desk_req_dirty, 1, __ATOMIC_RELEASE);
        __atomic_add_fetch(&g_desk_ext_requests, 1, __ATOMIC_RELAXED);
        static int logged = 0;
        if (!logged) {
            logged = 1;
            extern int process64_current_index(void);
            vga_puts("[DESKOWN] defer from slot=");
            vga_put_hex((uint64_t)(uint32_t)process64_current_index());
            vga_puts("\n");
        }
        return;
    }
    desk_apply_dirty();
}

/* V0.55.0 P0: PNG 解码链路自检 (ext2 读取 -> pmm 分配 -> inflate -> 反滤波)
 * 首次渲染时跑一次, 串口打印尺寸与首像素, 供无人值守验证使用 */
static void hs_png_selfcheck(void)
{
    static int done = 0;
    if (done) return;
    done = 1;
    extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
    static uint8_t raw[131072];
    int n = ext2_64_read_file("/usr/share/samples/sample.png", raw, sizeof(raw));
    if (n <= 0) {
        vga_puts("[PNG64] no sample image\n");
        return;
    }
    vga_printf("[PNG64] read n=%d sig=%d,%d,%d,%d\n",
               n, raw[0], raw[1], raw[2], raw[3]);
    png64_image_t img;
    img.width = img.height = 0;
    img.rgba = 0;
    int rc = png64_decode(raw, n, &img);
    if (rc != 0 || !img.rgba || img.width == 0) {
        vga_printf("[PNG64] decode FAILED rc=%d\n", rc);
        return;
    }
    vga_printf("[PNG64] decoded %dx%d px0=%d,%d,%d,%d\n",
               (int)img.width, (int)img.height,
               img.rgba[0], img.rgba[1], img.rgba[2], img.rgba[3]);
}

/* ============================================================================
 * 右键上下文菜单(V0.57.1)
 *
 * 此前 right 位从 usb/xhci/ps2 三路都读出来了, 但没有任何消费者 —— 全系统零右键。
 * 这里落一个通用小浮层: 调用方给标签与 id, 菜单负责定位(贴边翻转)、渲染、
 * 命中与关闭, 点击派发回各自的 owner。
 * ========================================================================== */
static int hs_ctx_item_h(void) { return hs_sy(24); }

void hs_ctx_close(void)
{
    if (!g_ctx.open) return;
    g_ctx.open = 0;
    g_content_dirty = 1;
}

void hs_ctx_open(int x, int y, const char *const *labels, const int *ids, int n, int owner)
{
    if (n <= 0) return;
    if (n > HS_CTX_MAX) n = HS_CTX_MAX;
    int maxlen = 0;
    for (int i = 0; i < n; i++) {
        /* hpdesk.c 里没有 hs_strcpyn(它是 hs_apps.c 的 static), 就地按长度拷贝 */
        int k = 0;
        while (labels[i][k] && k < 27) { g_ctx.label[i][k] = labels[i][k]; k++; }
        g_ctx.label[i][k] = 0;
        g_ctx.id[i] = ids[i];
        int l = (int)strlen(labels[i]);
        if (l > maxlen) maxlen = l;
    }
    g_ctx.count = n;
    g_ctx.owner = owner;
    g_ctx.w = maxlen * hs_s(7) + hs_s(26);
    g_ctx.h = n * hs_ctx_item_h() + hs_sy(8);
    /* 贴边翻转: 右/下空间不足时向左/向上展开, 保证整块菜单在屏内 */
    int sw = g_shell.screen_width, shh = g_shell.screen_height;
    g_ctx.x = x;
    g_ctx.y = y;
    if (g_ctx.x + g_ctx.w > sw - hs_s(4)) g_ctx.x = x - g_ctx.w;
    if (g_ctx.y + g_ctx.h > shh - hs_s(4)) g_ctx.y = y - g_ctx.h;
    if (g_ctx.x < hs_s(4)) g_ctx.x = hs_s(4);
    if (g_ctx.y < hs_s(4)) g_ctx.y = hs_s(4);
    g_ctx.open = 1;
    g_content_dirty = 1;
    vga_printf("[CTX] open n=%d at %d,%d w=%d h=%d owner=%d\n", n, g_ctx.x, g_ctx.y, g_ctx.w, g_ctx.h, owner);
}

int hs_ctx_is_open(void) { return g_ctx.open; }

/* 返回菜单项下标, -1 = 没点在菜单上 */
static int hs_ctx_hit_item(int x, int y)
{
    if (!g_ctx.open) return -1;
    if (x < g_ctx.x || x > g_ctx.x + g_ctx.w) return -1;
    if (y < g_ctx.y || y > g_ctx.y + g_ctx.h) return -1;
    int rel = y - g_ctx.y - hs_sy(4);
    if (rel < 0) return -1;
    int idx = rel / hs_ctx_item_h();
    if (idx < 0 || idx >= g_ctx.count) return -1;
    return idx;
}

static void hs_ctx_menu_render(void)
{
    if (!g_ctx.open) return;
    void *fb = hs_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    int ih = hs_ctx_item_h();
    int mx = g_shell.mouse_x, my = g_shell.mouse_y;
    /* 两层暗边做投影(自研管线无模糊, 用叠加半透明矩形近似) */
    hs_fill_rounded_rect(g_ctx.x + hs_s(4), g_ctx.y + hs_sy(6), g_ctx.w, g_ctx.h, hs_s(8), 0x40000000);
    hs_fill_rounded_rect(g_ctx.x, g_ctx.y, g_ctx.w, g_ctx.h, hs_s(8), g_shell.colors.panel_bg);
    hs_draw_rounded_rect(g_ctx.x, g_ctx.y, g_ctx.w, g_ctx.h, hs_s(8), 0x44FFFFFF);
    for (int i = 0; i < g_ctx.count; i++) {
        int iy = g_ctx.y + hs_sy(4) + i * ih;
        int hov = (mx > g_ctx.x && mx < g_ctx.x + g_ctx.w && my >= iy && my < iy + ih);
        if (hov)
            hs_fill_rounded_rect(g_ctx.x + hs_s(4), iy, g_ctx.w - hs_s(8), ih, hs_s(4),
                                    g_shell.colors.accent);
        font64_draw_string(fb, W, H, g_ctx.x + hs_s(12), iy + hs_sy(5), g_ctx.label[i],
                           hov ? 0xFFFFFF : g_shell.colors.window_fg, hs_s(12));
    }
}

void hpdesk_right_click(int x, int y)
{
    vga_printf("[RCLICK] %d,%d open=%d\n", x, y, g_ctx.open);
    g_content_dirty = 1;
    if (g_ctx.open) { hs_ctx_close(); return; }

    /* Files 窗口: 文件操作菜单(内容随选中/剪贴板状态变化, 由 Files 自己构建) */
    {
        extern int hs_files_hit(int x, int y);
        extern int hs_files_open_ctx(int x, int y);
        if (hs_files_hit(x, y) && hs_files_open_ctx(x, y)) return;
    }
    /* 其它窗口标题栏: 给一个最小窗口菜单(关闭) */
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        if (x < w->x || x > w->x + w->width || y < w->y || y > w->y + w->height) continue;
        const char *labs[2] = {l10n64_ui(L10N_UI_CTX_CLOSE), l10n64_ui(L10N_UI_CTX_CANCEL)};
        static const int ids[2] = {0, 1};
        hs_ctx_open(x, y, labs, ids, 2, 2);   /* owner 2 = 通用窗口 */
        return;
    }
    /* 桌面 */
    {
        const char *labs[4] = {l10n64_ui(L10N_UI_CTX_REFRESH), l10n64_ui(L10N_UI_CTX_OPEN_FILES),
                               l10n64_ui(L10N_UI_CTX_DISPLAY), l10n64_ui(L10N_UI_CTX_TASK)};
        static const int ids[4] = {HS_CTX_D_REFRESH, HS_CTX_D_FILES,
                                   HS_CTX_D_SETTING, HS_CTX_D_TASK};
        hs_ctx_open(x, y, labs, ids, 4, 0);
    }
}

/* 指针是否落在浮动窗口边缘（含窗口外 4px 的可抓取带）。
 * 右上角三个窗口按钮占位不与顶边缩放竞争；最大化窗口不参与。 */
static int hs_window_edge_flags(const hs_window_t *w, int x, int y)
{
    if (!w || !w->visible || w->type != HS_WINDOW_FLOATING) return 0;
    if (w->state == HS_WINDOW_STATE_MAXIMIZED ||
        w->state == HS_WINDOW_STATE_FULLSCREEN) return 0;
    int edge = hs_s(4);
    if (edge < 3) edge = 3;
    if (x < w->x - edge || x > w->x + w->width + edge) return 0;
    if (y < w->y - edge || y > w->y + w->height + edge) return 0;

    int f = 0;
    if (x <= w->x + edge) f |= 1;                          /* 左 */
    if (x >= w->x + w->width - edge) f |= 2;               /* 右 */
    if (y <= w->y + hs_sy(3)) {                            /* 上 */
        /* 右上角最小化/最大化/关闭按钮区交给按钮，不做顶边缩放 */
        if (x < w->x + w->width - hs_sx(76)) f |= 4;
    }
    if (y >= w->y + w->height - edge) f |= 8;              /* 下 */
    return f;
}

static int hs_cursor_kind_at(int x, int y)
{
    if (g_resizing) {
        if ((g_resize_edges & 3) && (g_resize_edges & 12)) return CUR_SIZE_D;
        if (g_resize_edges & 3) return CUR_SIZE_H;
        return CUR_SIZE_V;
    }
    if (g_dragging) return CUR_MOVE;
    if (g_ctx.open && hs_ctx_hit_item(x, y) >= 0) return CUR_LINK;
    {
        extern int hs_oobe_active(void);
        if (g_locked == 0 && hs_oobe_active()) return CUR_LINK;
    }
    {
        extern int hs_files_cursor_kind(int x, int y);
        int k = hs_files_cursor_kind(x, y);
        if (k >= 0) return k;
    }
    /* 其余窗口: 标题栏箭头, 窗口内容手型 —— 内容区里基本都是可点控件 */
    for (int zi = g_wm.z_count - 1; zi >= 0; zi--) {
        int id = g_wm.z_order[zi];
        if (id < 0 || id >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[id];
        if (!w->visible || w->type != HS_WINDOW_FLOATING) continue;
        int ef = hs_window_edge_flags(w, x, y);
        if (ef) {
            if ((ef & 3) && (ef & 12)) return CUR_SIZE_D;
            if (ef & 3) return CUR_SIZE_H;
            return CUR_SIZE_V;
        }
        if (x < w->x || x > w->x + w->width || y < w->y || y > w->y + w->height) continue;
        if (y <= w->y + hs_sy(26)) return CUR_ARROW;
        return CUR_LINK;
    }
    return CUR_ARROW;
}

static void hs_cursor_init_once(void)
{
    static int inited = 0;
    if (inited) return;
    inited = 1;
    /* 指针尺寸跟随 UI 缩放(Windows 语义: 指针是 DIP 尺寸, 高 DPI 下应同步变大)。
     * 加载失败必须留痕 —— 旧实现静默回退内置位图, 看起来就像"光标包没生效"。 */
    int want = cursor64_pick_size(g_shell.screen_width, g_shell.screen_height);
    want = want * (g_ui_scale_pct > 0 ? g_ui_scale_pct : 100) / 100;
    extern int cursor64_load_kind(int kind, const char *path, int want);
    int rc  = cursor64_load_kind(CUR_ARROW, "/usr/share/cursors/default.xcur", want);
    /* 悬停形态沿用素材包自带的 link(一支竖直箭头) —— 自备的 hand.xcur 试过,
     * 按用户意见回退, 保持与其余 17 个素材同一套视觉 */
    int rc1 = cursor64_load_kind(CUR_LINK,  "/usr/share/cursors/link.xcur",    want);
    int rc2 = cursor64_load_kind(CUR_TEXT,  "/usr/share/cursors/text.xcur",    want);
    int rc3 = cursor64_load_kind(CUR_MOVE,  "/usr/share/cursors/move.xcur",    want);
    int rc4 = cursor64_load_kind(CUR_SIZE_H, "/usr/share/cursors/size-hor.xcur", want);
    int rc5 = cursor64_load_kind(CUR_SIZE_V, "/usr/share/cursors/size-ver.xcur", want);
    int rc6 = cursor64_load_kind(CUR_SIZE_D, "/usr/share/cursors/size-diag.xcur", want);
    int rc7 = cursor64_load_kind(CUR_WAIT,   "/usr/share/cursors/wait.xcur",     want);
    int rc8 = cursor64_load_kind(CUR_NO,     "/usr/share/cursors/not-allowed.xcur", want);

    vga_printf("[CURSOR] load arrow=%d link=%d text=%d move=%d resize=%d/%d/%d wait=%d no=%d want=%d ready=%d nominal=%d hot=(%d,%d)\n",
               rc, rc1, rc2, rc3, rc4, rc5, rc6, rc7, rc8, want,
               cursor64_ready(), cursor64_nominal(),
               cursor64_hotspot_x(), cursor64_hotspot_y());
}

/* 是否有进行中的动画(有则必须持续重绘) */
static int hs_anim_active(void)
{
    if (hs_wp_fade_active()) return 1;
    if (g_island_t != g_island_target) return 1;
    if (g_menu_t != g_menu_target) return 1;
    if (g_color_t != g_color_target) return 1;
    if (g_lock_reveal_t != g_lock_reveal_target) return 1;
    if (g_shell.workspaces[g_shell.current_workspace].layout == HS_LAYOUT_COLUMNS &&
        g_col_scroll[g_shell.current_workspace] != g_col_scroll_target[g_shell.current_workspace])
        return 1;
    /* M2-09: 只统计"这一帧真的会画出来"的窗口动画。
     * 旧实现不看锁屏态/工作区/窗口类型也不看 elapsed，锁屏期间设置窗口的
     * anim_dur 永远没机会被 hs_window_render_all 清零 → 每帧都判 animating，
     * 静态桌面/锁屏 ratio 恒为 97%。 */
    if (g_locked != 1 && g_locked != 2) {
        for (int i = 0; i < g_wm.window_count; i++) {
            hs_window_t *w = &g_wm.windows[i];
            if (!w->visible || !w->anim_dur) continue;
            if (w->type == HS_WINDOW_PANEL) continue;
            if (w->workspace != g_shell.current_workspace) continue;
            if ((uint32_t)(g_frame_no - (uint32_t)w->anim_start) >= w->anim_dur) {
                w->anim_dur = 0;
                continue;
            }
            return 1;
        }
    }
    return 0;
}

/* OBS-02: 形态切换点集中在这里，串口只记录变化，不逐帧刷屏。 */
static void hs_cursor_apply_kind(int mx, int my)
{
    int kind = hs_cursor_kind_at(mx, my);
    static int last_kind = -1;
    if (kind != last_kind) {
        last_kind = kind;
        vga_printf("[CURSOR] kind=%d at %d,%d\n", kind, mx, my);
    }
    extern void cursor64_set_kind(int kind);
    cursor64_set_kind(kind);
}

/* 提交一帧: 后台内容→前台, 再在前台叠加光标 */
/* 整帧提交 + 光标。核心是"提交时绕开光标所在的方块":
 *   - 直接把光标烘进后台再整帧提交, 下一帧后台没重画到的地方就会留下旧光标(残影);
 *   - 先整帧提交再画光标, 提交那几十毫秒里前台上没有光标(闪烁)。
 * 所以: 先把光标方块从后台刷一次(顺便擦掉上一位置的旧光标), 再把光标画到前台,
 * 最后把整帧按"上/下/左/右"四条带提交, 中间那块不动 —— 光标整帧都在, 也不留残影。 */
#define HSCUR_BOX 128
static void hs_present_with_cursor(int mx, int my)
{
    hs_cursor_init_once();
    {
        extern void cursor64_set_kind(int kind);
        extern void cursor64_set_theme(int t);
        extern void cursor64_set_scale(int pct);
        cursor64_set_theme(g_shell.ui.cursor_theme);
        cursor64_set_scale(g_ui_scale_pct);
        hs_cursor_apply_kind(mx, my);
    }

    int bx = mx - 16, by = my - 16;
    /* 1) 光标方块用后台(不含光标)刷一次: 旧位置残留被清掉, 新位置底下也是最干净的一帧 */
    hs_present_region(bx, by, HSCUR_BOX, HSCUR_BOX);

    /* 2) 光标画到前台 */
    hs_set_target_front();
    cursor64_draw(mx, my);

    /* 3) 其余区域按四条带提交, 跳过光标方块 */
    int sw = g_shell.screen_width, sh = g_shell.screen_height;
    int ry0 = by < 0 ? 0 : by;
    int ry1 = by + HSCUR_BOX > sh ? sh : by + HSCUR_BOX;
    int rx0 = bx < 0 ? 0 : bx;
    int rx1 = bx + HSCUR_BOX > sw ? sw : bx + HSCUR_BOX;
    hs_present_region(0, 0, sw, ry0);                 /* 上 */
    hs_present_region(0, ry1, sw, sh - ry1);          /* 下 */
    hs_present_region(0, ry0, rx0, ry1 - ry0);        /* 左 */
    hs_present_region(rx1, ry0, sw - rx1, ry1 - ry0); /* 右 */

    { uint64_t k0 = hs_rdtsc();
      hs_ctx_menu_render();     /* 菜单与光标同为前台叠加层 */
      g_cyc_ctxmenu += hs_rdtsc() - k0; }
}

/* ---------- 关机流程 ----------
 * 之前直接 arch_poweroff(): QEMU 只认 0x604(Q35), 在 i440fx/Limbo 上写不进去,
 * 于是 hlt 死循环 —— 屏幕停在原地, 看起来就是"关机卡住", 也没有任何过渡。
 * 现在分三段: 黑屏过渡 + 进度条(约 1.2s) -> 试多个 ACPI 端口 -> 若仍未断电,
 * 画"可以安全断电"的停机屏, 不再假装还在关机。 */
static int g_poweroff_stage;        /* 0=正常 1=关机动画 2=停机屏(可断电) */
static int g_poweroff_last_pct = -1;

extern uint64_t pit64_get_ms(void);   /* 32/64 位都提供 */
extern int arch_poweroff_try(void);
extern void serial_puts(uint16_t, const char*);

static void hs_poweroff_begin(void)
{
    g_poweroff_stage = 1;
    g_poweroff_last_pct = -1;
    g_power_menu_open = 0;
    g_cc_open = 0;
    g_battery_panel_open = 0;
    g_content_dirty = 1;
    serial_puts(0x3F8, "[POWEROFF] stage1: animation\n");
}

/* 进度条区域(屏幕坐标): 只重画这一小块, 避免每帧整屏 fill */
static void hs_poweroff_bar_geom(int *x, int *y, int *w, int *h)
{
    int bw = hs_sx(360), bh = hs_sy(6);
    *x = (g_shell.screen_width - bw) / 2;
    *y = g_shell.screen_height / 2 + hs_sy(40);
    *w = bw; *h = bh;
}

static void hs_poweroff_bar_paint(int pct)
{
    int x, y, w, h;
    hs_poweroff_bar_geom(&x, &y, &w, &h);
    hs_fill_rect(x, y, w, h, 0x2A2A2A);
    int fill = w * pct / 100;
    if (fill > 0) hs_fill_rect(x, y, fill, h, 0xE8C47A);
}

static void hs_poweroff_frame(void)
{
    if (g_poweroff_stage == 2) return;      /* 停机屏已画好, 不再刷新 */

    hs_set_target_back();
    void *fb = hs_get_framebuffer();

    switch (g_poweroff_last_pct) {
    case -1:
        /* 第一帧: 整屏黑 + 静态文字, 全屏提交一次 */
        hs_fill_rect(0, 0, g_shell.screen_width, g_shell.screen_height, 0x0B0B0B);
        {
            int size = hs_s(20);
            const char *t = "Shutting down";
            int tw = hs_text_width(t, size);
            hs_lock_text_alpha(fb, (g_shell.screen_width - tw) / 2,
                               g_shell.screen_height / 2 - hs_sy(30),
                               t, 0xEDE6D6, size, 255);
            int ms = hs_s(12);
            const char *m = "HEPU OS";
            int mw = hs_text_width(m, ms);
            hs_lock_text_alpha(fb, (g_shell.screen_width - mw) / 2,
                               g_shell.screen_height / 2 + hs_sy(16),
                               m, 0x8A8578, ms, 255);
        }
        hs_poweroff_bar_paint(0);
        hs_present();
        g_poweroff_last_pct = 0;
        return;

    case 0:
        /* 进度条走一档, 让用户看到"在做事"而不是一张静止黑屏 */
        hs_poweroff_bar_paint(45);
        {
            int x, y, w, h;
            hs_poweroff_bar_geom(&x, &y, &w, &h);
            hs_present_region(x - 2, y - 2, w + 4, h + 4);
        }
        g_poweroff_last_pct = 1;
        return;

    case 1:
        /* 用 RTC 秒做"至少停顿": 这里 spin 直到秒数变化或 TSC 走满 ~1.2e9。
         * 之前按帧数推进, 后续帧只重画一条进度条, 1ms 一帧, 动画在 20ms 内
         * 就跑完了 —— 等于没有动画。时间是关机体验的关键, 必须真的停一下。 */
        /* 第二帧起只推进进度条, 一直走到 100%。整条动画按"帧"推进:
         * TCG 手机上一帧几十~一百多毫秒, 12 帧约 1~2 秒, 刚好是能看清的长度;
         * 桌面帧由 tick 驱动, 不依赖鼠标移动, 所以不需要在 IRQ 里死等 ——
         * 之前用自旋/时钟做过停顿, 直接把中断关死了(还会触发看门狗复位)。 */
        {
            int pct2 = g_poweroff_last_pct * 9;
            if (pct2 > 100) pct2 = 100;
            hs_poweroff_bar_paint(pct2);
            int x, y, w, h;
            hs_poweroff_bar_geom(&x, &y, &w, &h);
            hs_present_region(x - 2, y - 2, w + 4, h + 4);
            if (pct2 >= 100) { g_poweroff_last_pct = 2; return; }
            g_poweroff_last_pct++;
            return;
        }

    default:
        break;
    }

    serial_puts(0x3F8, "[POWEROFF] stage1 done, trying ACPI ports\n");
    arch_poweroff_try();                 /* 正常路径: 这里就断电, 不返回 */
    /* 没断成: 画停机屏, 明确告诉用户现在可以手动断电 */
    serial_puts(0x3F8, "[POWEROFF] ACPI ineffective, show safe screen\n");
    g_poweroff_stage = 2;
    hs_fill_rect(0, 0, g_shell.screen_width, g_shell.screen_height, 0x0B0B0B);
    {
        int size = hs_s(18);
        const char *t = "It is now safe to power off";
        int tw = hs_text_width(t, size);
        hs_lock_text_alpha(fb, (g_shell.screen_width - tw) / 2,
                           g_shell.screen_height / 2 - hs_sy(12),
                           t, 0xEDE6D6, size, 255);
    }
    hs_present();
}

/* 拖动自测(V0.59.5 验证脏区局部路径用)。默认关闭; 需要复验时把 0 改成 1:
 * 启动第45帧自动拖第一个浮动窗口 28 帧, 串口打印 dirty_region_frames。 */
#if 0
extern void hs_window_drag_start(int x, int y);
extern void hs_window_drag_move(int x, int y);
extern void hs_window_drag_end(void);
static int g_st_on = 0, g_st_step = 0, g_st_sx = 0, g_st_sy = 0;
void hs_drag_selftest(void)
{
    if (g_frame_no < 45) return;
    if (g_st_step >= 90) return;
    if (!g_st_on) {
        vga_printf("[ST] fno=%d wc=%d zc=%d\n", (int)g_frame_no, g_wm.window_count, g_wm.z_count);
        for (int i = 0; i < g_wm.window_count && i < 8; i++)
            vga_printf("[ST]  w%d type=%d vis=%d st=%d at %d,%d %dx%d\n", i,
                       (int)g_wm.windows[i].type, g_wm.windows[i].visible,
                       (int)g_wm.windows[i].state, g_wm.windows[i].x, g_wm.windows[i].y,
                       g_wm.windows[i].width, g_wm.windows[i].height);
        for (int i = 0; i < g_wm.window_count; i++) {
            hs_window_t *w = &g_wm.windows[i];
            if (w->visible && w->type == HS_WINDOW_FLOATING &&
                w->state != HS_WINDOW_STATE_MAXIMIZED) {
                g_st_on = 1;
                g_st_sx = w->x + 60;
                g_st_sy = w->y + 16;
                hs_window_drag_start(g_st_sx, g_st_sy);
                g_cyc_render_all = g_cyc_blend = g_cyc_wall = g_cyc_panels = g_cyc_cc = 0;
        g_cyc_notify = g_cyc_cursor = g_cyc_shadow = g_cyc_shadow_build = g_cyc_shadow_blit = g_cyc_memset = g_cyc_content = 0;
        g_cyc_bgfill = g_cyc_surfens = g_cyc_title = g_cyc_border = g_cyc_cursordraw = g_cyc_ctxmenu = g_cyc_loophdr = 0;
        gfx64_prof_present = 0;
        g_seg_lp = g_seg_pre; g_seg_lm = g_seg_mid; g_seg_lq = g_seg_post;
        g_t_drag_start = hs_rdtsc();
        g_partial_frames = 0; g_full_frames = 0; g_panel_skips = 0;
        {
            extern uint64_t g_cyc_net, g_cyc_dhcp, g_cyc_input;
            extern uint64_t g_cyc_render_call, g_cyc_loop, g_loop_iters;
            g_cyc_net = g_cyc_dhcp = g_cyc_input = 0;
            g_cyc_render_call = g_cyc_loop = g_loop_iters = 0;
        }
        vga_printf("[SELFTEST] drag begin win=%d from %d,%d\n", w->id, w->x, w->y);
                break;
            }
        }
        return;
    }
    g_st_step++;
    if (g_st_step <= 28) {
        g_st_sx += 10;
        hs_window_drag_move(g_st_sx, g_st_sy);
    } else if (g_st_step == 29) {
        hs_window_drag_end();
        {
        uint64_t span = hs_rdtsc() - g_t_drag_start;
        int nf = 28;
        uint32_t frameK  = (uint32_t)((span / nf) / 1000);
        uint32_t rendK   = (uint32_t)((g_cyc_render_all / nf) / 1000);
        uint32_t blendK  = (uint32_t)((g_cyc_blend / nf) / 1000);
        uint32_t presK   = (uint32_t)((gfx64_prof_present / nf) / 1000);
        /* V0.59.22: 旧式 otherK = frameK - rendK - presK 是错的 —— 它把壁纸/面板/
         * 控制中心/通知这些「不在 renderAll 区间内」的段全算进了"其它", 于是
         * 102K 的 otherK 里约 71% 其实是面板与壁纸绘制, 看起来像不明开销。
         * 也不能用 PROF2 的累加器(g_cyc_wall 等)去扣: 那是"blit 阶段"口径,
         * 与 PROF5 的 ts 时间段口径差一个量级(g_cyc_wall 1811 vs PROF5 wallK 19073)。
         * 正确做法: 用 PROF5 时间戳链的总和 g_ts6 作为"已测部分",
         * otherK 才是真正没被任何段覆盖的残差(循环轮询/调度/时间戳间隙)。 */
        uint32_t segK    = (uint32_t)(g_ts6 / 1000);
        uint32_t otherK  = (frameK > segK) ? (frameK - segK) : 0;
        vga_printf("[PROF] drag %d frames: frameK=%d renderAllK=%d blendK=%d presentK=%d segK=%d otherK=%d\n",
                   nf, frameK, rendK, blendK, presK, segK, otherK);
        vga_printf("[PROF0] partial_frames=%d full_frames=%d panel_skips=%d (per partial frame skips=%d)\n",
                   g_partial_frames, g_full_frames, g_panel_skips,
                   g_partial_frames ? g_panel_skips / g_partial_frames : 0);
        vga_printf("[PROF0] last_dirty x=%d y=%d w=%d h=%d band_blits=%d band_reason=%d\n",
                   g_last_dirty[0], g_last_dirty[1], g_last_dirty[2], g_last_dirty[3],
                   g_band_blits, g_band_reason);
        {
            extern void cc_geometry(int *cx, int *cy, int *cw, int *ch);
            int cx = 0, cy = 0, cw = 0, ch = 0;
            cc_geometry(&cx, &cy, &cw, &ch);
            int nwd = hs_sx(460), nhd = hs_sy(300);
            vga_printf("[PROF0] cc x=%d y=%d w=%d h=%d | notify x=%d y=%d %dx%d\n",
                       cx, cy, cw, ch, g_shell.screen_width - nwd, 0, nwd, nhd);
        }
        {
            /* V0.59.25: 把"真残差"按主循环分段拆开。这些计数从拖动开始清零,
             * 覆盖 28 帧拖动期间的全部循环轮次。 */
            extern uint64_t g_cyc_net, g_cyc_dhcp, g_cyc_input;
            extern uint64_t g_cyc_render_call, g_cyc_loop, g_loop_iters;
            if (g_loop_iters) {
                uint64_t n = g_loop_iters;
                vga_printf("[PROF7] loop_iters=%d loopK=%d netK=%d dhcpK=%d inK=%d renderK=%d\n",
                           (int)n,
                           (uint32_t)((g_cyc_loop / n) / 1000),
                           (uint32_t)((g_cyc_net / n) / 1000),
                           (uint32_t)((g_cyc_dhcp / n) / 1000),
                           (uint32_t)((g_cyc_input / n) / 1000),
                           (uint32_t)((g_cyc_render_call / n) / 1000));
            }
        }
        {
            uint32_t a1 = (uint32_t)((g_ts1) / 1000), a2 = (uint32_t)((g_ts2) / 1000);
            uint32_t a3 = (uint32_t)((g_ts3) / 1000), a4 = (uint32_t)((g_ts4) / 1000);
            uint32_t a5 = (uint32_t)((g_ts5) / 1000), a6 = (uint32_t)((g_ts6) / 1000);
            vga_printf("[PROF5] hdrK=%d wallK=%d panelK=%d winK=%d ccNotifyK=%d presentK=%d\n",
                       a1, a2 - a1, a3 - a2, a4 - a3, a5 - a4, a6 - a5);
        }
        vga_printf("[PROF4] preK=%d midK=%d postK=%d\n",
                   (uint32_t)(((g_seg_pre - g_seg_lp) / nf) / 1000),
                   (uint32_t)(((g_seg_mid - g_seg_lm) / nf) / 1000),
                   (uint32_t)(((g_seg_post - g_seg_lq) / nf) / 1000));
        vga_printf("[PROF3] bgfillK=%d surfensK=%d cursorK=%d ctxmenuK=%d\n",
                   (uint32_t)((g_cyc_bgfill / nf) / 1000), (uint32_t)((g_cyc_surfens / nf) / 1000),
                   (uint32_t)((g_cyc_cursordraw / nf) / 1000), (uint32_t)((g_cyc_ctxmenu / nf) / 1000));
        vga_printf("[PROF2] wallK=%d panelsK=%d shadowK=%d memsetK=%d contentK=%d ccK=%d notifyK=%d\n",
                   (uint32_t)((g_cyc_wall / nf) / 1000), (uint32_t)((g_cyc_panels / nf) / 1000),
                   (uint32_t)((g_cyc_shadow / nf) / 1000), (uint32_t)((g_cyc_memset / nf) / 1000),
                   (uint32_t)((g_cyc_content / nf) / 1000), (uint32_t)((g_cyc_cc / nf) / 1000),
                   (uint32_t)((g_cyc_notify / nf) / 1000));
        vga_printf("[PROF6] shadowBuildK=%d shadowBlitK=%d titleK=%d borderK=%d\n",
                   (uint32_t)((g_cyc_shadow_build / nf) / 1000),
                   (uint32_t)((g_cyc_shadow_blit / nf) / 1000),
                   (uint32_t)((g_cyc_title / nf) / 1000),
                   (uint32_t)((g_cyc_border / nf) / 1000));
        g_cyc_render_all = g_cyc_blend = 0; gfx64_prof_present = 0;
    }
    vga_printf("[SELFTEST] drag end, dirty_region_frames=%d surface_reuse=%d surface_repaint=%d\n",
                   (int)g_dirty_frames, g_surf_reuse, g_surf_repaint);
    }
}
#endif

static void hpdesk_render_inner(void)
{
#if defined(__i386__)
    /* P1-4: dispi 切到 1920x1080 后, LFB 最上面几行还留着上一次 VGA 文本模式的
     * 显存内容(y=1 那一行是 16 色调色板的随机彩色)。壁纸 fill 理论上覆盖全屏,
     * 但实测盖不住最顶 6 行, 这里显式清一次底, 保证从 0 行开始就是桌面。
     *
     * 只做一次。原来这段没有开关, 每帧都全屏填 1920x1080 = 8.3MB 内存写入 ——
     * 32 位是软件填充, 实测一帧 ~170M cycles(按 2GHz 约 85ms), 桌面只有 12fps,
     * 而且把 CPU 吃满, 连 32 位冒烟里的自检电池都被挤掉 29 行输出。
     * 顶 6 行的残留只在第一次进桌面时存在, 之后的帧本来就被壁纸盖住了。 */
    {
        static int hs_bg_cleared = 0;
        if (!hs_bg_cleared) {
            hs_bg_cleared = 1;
            hs_fill_rect(0, 0, g_shell.screen_width, g_shell.screen_height,
                            g_shell.colors.bg);
        }
    }
#endif

    uint64_t __rs0 = hs_rdtsc();
    {
    }
    /* V0.13.11: 双缓冲原子帧 — 全部绘制到后台缓冲, 帧末一次性提交(消除撕裂/半帧) */
    g_frame_no++;

    /* 关机动效: 接管整帧, 不再走桌面渲染 */
    if (g_poweroff_stage) { hs_poweroff_frame(); return; }

    /* 几何探针: 只打印第一帧。布局问题一直靠看截图估算, 而截图与配置值经常对不上,
     * 这里把每个面板的真实几何 + 当前缩放吐到串口, 后续改造全部以这些数字为准。 */
    if (g_frame_no == 1) {
        /* A-1 启动基准: 桌面第一帧到达标记（时间基准 t0 在内核入口
         * kernel_main_64.c 的 g_boot_tsc0，两者间隔即"内核入口→桌面可绘制"） */
        { extern void serial_puts(uint16_t, const char*);
          serial_puts(0x3F8, "[BOOT] desktop_frame1\n"); }
        /* 真实逻辑画布 = 物理尺寸 ÷ 缩放因子(Windows DIP 语义)。
         * 旧实现按 "1024*100/pct" 算, 把 1024 基准当成物理宽, 打印出来是 819x614,
         * 而 1920x1080@125% 的实际逻辑画布是 1536x864 —— 这个误导曾导致
         * "逻辑宽装不下双栏"的错误结论(见 §1.51)。 */
        int lw = g_shell.screen_width * 100 / (g_ui_scale_pct > 0 ? g_ui_scale_pct : 100);
        int lh = g_shell.screen_height * 100 / (g_ui_scale_pct > 0 ? g_ui_scale_pct : 100);
        int sxs = hs_sx(g_shell.ui.sidebar_x), sys_ = hs_sy(g_shell.ui.sidebar_y);
        int sws = hs_sx(g_shell.ui.sidebar_width), shs = hs_sy(g_shell.ui.sidebar_height);
        int ccx = 0, ccy = 0, ccw = 0, cch = 0;
        cc_geometry(&ccx, &ccy, &ccw, &cch);
        vga_printf("[GEOM] pct=%d screen=%dx%d logical=%dx%d | sidebar x=%d y=%d w=%d h=%d | "
                   "cc x=%d y=%d w=%d h=%d | gap_x=%d\n",
                   g_ui_scale_pct, g_shell.screen_width, g_shell.screen_height, lw, lh,
                   sxs, sys_, sws, shs, ccx, ccy, ccw, cch, ccx - (sxs + sws));
        {
            int cap_w = g_shell.screen_width * 2 / 5;
            int cap_h = g_shell.screen_height - sys_ - hs_sy(16);
            vga_printf("[GEOM] theme accent=0x%x panel_bg=0x%x panel_fg=0x%x tab=%d\n",
                       g_shell.colors.accent, g_shell.colors.panel_bg,
                       g_shell.colors.panel_fg, g_sidebar_tab);
            vga_printf("[GEOM] sidebar clamped: w=%d h=%d right=%d bottom=%d (caps %d/%d)\n",
                       sws > cap_w ? cap_w : sws, shs > cap_h ? cap_h : shs,
                       sxs + (sws > cap_w ? cap_w : sws), sys_ + (shs > cap_h ? cap_h : shs),
                       cap_w, cap_h);
        }
    }
    /* P0 演示: 启动第 30 帧起展开灵动岛, 第 120 帧收回 (展示 ease-out 缓动) */
    if (g_welcome_frame >= 0) {
        g_welcome_frame++;
        if (g_welcome_frame == 30) { g_island_expanded = 1; g_island_target = 100; }
        if (g_welcome_frame == 120) { g_island_expanded = 0; g_island_target = 0; }
        if (g_welcome_frame == 150) { g_welcome_frame = -1; }
    } else if (g_frame_no == 1) {
        g_welcome_frame = 0;
    }
    hs_island_tick();
    hs_pop_tick(&g_menu_t, &g_menu_target);
    hs_pop_tick(&g_color_t, &g_color_target);
    hs_lock_tick();
    if (g_shell.workspaces[g_shell.current_workspace].layout == HS_LAYOUT_COLUMNS &&
        hs_columns_tick()) {
        hs_layout_columns();
    }

    int mx = g_shell.mouse_x, my = g_shell.mouse_y;
    int mouse_moved = (mx != g_last_mx || my != g_last_my);
    /* M2-09: 锁屏/登录时钟只显示到分钟，空闲 hlt 后不再每帧重绘；
     * 分钟变化时标一次脏，保留时钟/日期刷新。 */
    if (g_locked == 1 || g_locked == 2) {
        extern uint64_t rtc64_get_timestamp(void);
        static uint64_t lock_last_min = (uint64_t)-1;
        uint64_t m = rtc64_get_timestamp() / 60;
        if (lock_last_min != (uint64_t)-1 && m != lock_last_min)
            g_content_dirty = 1;
        lock_last_min = m;
    }
    int animating = hs_anim_active();
    /* L6: 内容全屏的 OVERLAY 由应用层按时间判定，但光标快速路径会绕过
     * 应用重绘。鼠标在上缘/OVERLAY 计时内强制标记脏，才能显示并在 3 秒后隐藏。 */
    {
        static int fs_overlay_was_active;
        hs_window_t *fs_win = hs_window_get_fullscreen();
        int fs_overlay_now = 0;
        if (fs_win && fs_win->fullscreen_mode == HS_FS_CONTENT) {
            fs_overlay_now = hs_viewer_overlay_active();
            if (fs_overlay_now || fs_overlay_was_active ||
                (mouse_moved && my < hs_sy(60)))
                g_content_dirty = 1;
        }
        fs_overlay_was_active = fs_overlay_now;
    }
    /* 兜底: 强制全量一次, 防止漏标 dirty 造成画面停更。
     * V0.62.x: 从 30 帧放宽到 300 帧 —— 原来的 30 帧让 g_content_dirty 每半秒
     * 就被置 1, 光标脏区快速路径(要求 !g_content_dirty)几乎永远进不去,
     * 实测 [P0] cursor-only frames 恒为 0。300 帧(约 5s@60fps)既保留兜底作用,
     * 又给局部刷新留出足够窗口。 */
    if ((g_frame_no % 300) == 0) g_content_dirty = 1;

    /* 完全静止: 不重绘、不提交、不画光标 */
#if 0   /* 必须在跳帧判断之前 —— 静止桌面每帧 return, 放后面则永远轮不到它产生第一个脏区 */
    {
        extern void hs_drag_selftest(void);
        hs_drag_selftest();
    }
#endif

    /* 有脏矩形时不能跳帧(否则局部路径永远轮不到) */
    if (!g_content_dirty && !animating && !mouse_moved && g_dirty_x1 < 0) {
        g_pd_skip++;
        g_skip_frames++;
        if (g_redraw_frames + g_skip_frames >= 1800) {
            vga_printf("[P0] frames: redraw=%d skip=%d skip_pct=%d\n",
                       (int)g_redraw_frames, (int)g_skip_frames,
                       (int)(g_skip_frames * 100 / (g_redraw_frames + g_skip_frames + 1)));
            vga_printf("[P0] cursor-only frames=%d\n", (int)g_cursor_frames);
            vga_printf("[P0] dirty-region frames=%d\n", (int)g_dirty_frames);
            g_dirty_frames = 0;

            g_cursor_frames = 0;
            g_redraw_frames = g_skip_frames = 0;
        }
        return;
    }
    /* P0 脏区: 光标局部刷新快速路径。
     * 鼠标每移动一次都会进重绘, 原实现要重画壁纸+全部窗口+面板, 再整帧拷 8MB(1920x1080x4),
     * 目的只是把一个 64x64 的光标挪个位置。这里只做三件事:
     *   1) 用后台缓冲(干净桌面, 不含光标/菜单)盖掉旧光标矩形
     *   2) 同理铺一下新位置
     *   3) 只在前台画光标
     * 前提: 无内容变化、无动画、右键菜单未展开(g_ctx.open 时菜单在 as 前台叠加层, 不能只刷光标)。
     * 光标最大 64x64(CUR_MAX_DIM), 150% 缩放约 96, 取 128 留余量。 */
    if (!g_content_dirty && !animating && mouse_moved && !g_ctx.open) {
        g_pd_cursor++;
        const int curb = 128, cboff = 16;
        int ox = g_last_mx - cboff, oy = g_last_my - cboff;
        int nx = mx - cboff, ny = my - cboff;
        if (g_last_mx >= 0)
            hs_present_region(ox, oy, curb, curb);   /* 擦旧光标 */
        hs_present_region(nx, ny, curb, curb);       /* 铺新背景 */
        hs_set_target_front();
        hs_cursor_init_once();
        {
            extern void cursor64_set_kind(int kind);
            extern void cursor64_set_theme(int t);
            extern void cursor64_set_scale(int pct);
            cursor64_set_theme(g_shell.ui.cursor_theme);
            cursor64_set_scale(g_ui_scale_pct);
            hs_cursor_apply_kind(mx, my);
        }
        cursor64_draw(mx, my);
        g_last_mx = mx; g_last_my = my;
        g_cursor_frames++;
        if (g_cursor_frames == 1)
            vga_printf("[P0] cursor-only fast path active (x=%d y=%d)\n", mx, my);
        return;
    }
    g_redraw_frames++;

    /* P0 脏区局部路径: 无内容变化、无动画, 但有脏矩形(典型=拖动窗口) ——
     * 只重铺脏区壁纸 + 重画面板/窗口(与脏区不相交的窗口内部会跳过), present 只提脏区。
     * 前提是脏区外的后台缓冲与前台一致(上一次提交是全量或同样只提脏区, 保持成立)。 */
    {
        int dx_ = 0, dy_ = 0, dw_ = 0, dh_ = 0;
        if (!g_content_dirty && !animating && hs_dirty_rect(&dx_, &dy_, &dw_, &dh_)) {
            g_pd_dirty++;
            hs_set_target_back();
            g_in_partial_frame = 1; g_partial_frames++;
            g_last_dirty[0] = dx_; g_last_dirty[1] = dy_; g_last_dirty[2] = dw_; g_last_dirty[3] = dh_;
            g_ts1 = hs_rdtsc() - __rs0;
            hs_wallpaper_render_rect(dx_, dy_, dw_, dh_);
            g_ts2 = hs_rdtsc() - __rs0;
            hs_panel_render_all();
            g_ts3 = hs_rdtsc() - __rs0;
            hs_window_render_all();
            g_ts4 = hs_rdtsc() - __rs0;
            if (g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].enabled && g_cc_open) {
                int ccx = 0, ccy = 0, ccw = 0, cch = 0;
                cc_geometry(&ccx, &ccy, &ccw, &cch);
                hs_cc_shadow_paint();   /* 阴影先落到主 fb, 随后这层把它盖住中间 */
                hs_layer_draw(&g_ly_cc, ccx, ccy, ccw, cch, hs_control_center_render,
                              !(g_in_partial_frame && g_ly_cc.valid));
            }
            {
                int nw = hs_sx(460), nh = hs_sy(300);
                hs_layer_draw(&g_ly_notify, g_shell.screen_width - nw, 0, nw, nh,
                              hs_notification_render, !(g_in_partial_frame && g_ly_notify.valid));
            }
            if (g_battery_panel_open) hs_battery_panel_render();
            g_ts5 = hs_rdtsc() - __rs0;
            hs_present_region(dx_, dy_, dw_, dh_);
            g_ts6 = hs_rdtsc() - __rs0;
            hs_set_target_front();
            hs_cursor_init_once();
            {
                extern void cursor64_set_kind(int kind);
                extern void cursor64_set_theme(int t);
                extern void cursor64_set_scale(int pct);
                cursor64_set_theme(g_shell.ui.cursor_theme);
                cursor64_set_scale(g_ui_scale_pct);
                hs_cursor_apply_kind(mx, my);
            }
            cursor64_draw(mx, my);
            g_last_mx = mx; g_last_my = my;
            hs_dirty_reset();
            g_in_partial_frame = 0;
            g_dirty_frames++;
            return;
        }
    }
    hs_dirty_reset();   /* 走全量路径时脏区已被整屏覆盖, 清掉避免累积 */

    if (g_content_dirty || animating) {
    g_pd_full++;
    if (g_content_dirty) g_pd_full_dirty++;
    if (animating) g_pd_full_anim++;
    g_full_frames++;
    hs_png_selfcheck();
    hs_set_target_back();

    /* 检测g_shell是否被野指针写入破坏 */
    if (g_shell.canary_start != 0xDEADBEEF || g_shell.canary_end != 0xCAFEBABE) {
        extern void vga_puts(const char *s);
        vga_puts("[HPDESK] g_shell corruption detected! reinit\n");
        hpdesk_init(g_shell.screen_width, g_shell.screen_height);
    }

    /* 每帧重新初始化面板注册表，防止野指针破坏render函数指针 */
    hs_panel_registry_init();

    /* 锁屏/登录界面优先 */
    if (g_locked == 1) {
        hs_lock_screen_render();
        hs_present_with_cursor(mx, my);
        g_content_dirty = 0; g_last_mx = mx; g_last_my = my;
        return;
    }
    if (g_locked == 2) {
        hs_login_screen_render();
        hs_present_with_cursor(mx, my);
        g_content_dirty = 0; g_last_mx = mx; g_last_my = my;
        return;
    }

    g_seg_pre += hs_rdtsc() - __rs0;
    { uint64_t w0 = hs_rdtsc();
      hs_wallpaper_render();
      g_cyc_wall += hs_rdtsc() - w0; }
    HPD_TRACE("[HPD] wallpaper done\n");
    /* V0.56: 切壁纸后首帧 — 壁纸绘制完成即采样提取源色 (窗口/面板尚未绘制) */
    if (g_wallpaper_dirty) {
        g_wallpaper_dirty = 0;
        hs_wallpaper_sample_theme();
    }
    hs_panel_glass_invalidate();   /* 背景换了, 毛玻璃底板作废 */

    /* 通过面板注册表渲染所有启用的面板 */
    { uint64_t p0 = hs_rdtsc();
      hs_panel_render_all();
      g_cyc_panels += hs_rdtsc() - p0; }
    HPD_TRACE("[HPD] panels done\n");

    hs_window_render_all();
    HPD_TRACE("[HPD] windows done\n");
    /* 控制中心绘制在窗口之上，避免被最大化窗口遮挡 */
    if (g_shell.panel_registry[HS_PANEL_CONTROL_CENTER].enabled && g_cc_open) {
        uint64_t cc0 = hs_rdtsc();
        hs_cc_shadow_paint();       /* 全量帧直绘: 阴影先贴, 面板本体随后盖上 */
        hs_control_center_render();
        g_cyc_cc += hs_rdtsc() - cc0;
    }
    /* V0.13.40: USB存储自动挂载(启动检测 + 热插拔事件) */
    {
        extern int usb64_hotplug_pending(void);
        extern int usb64_storage_present(void);
        extern int usb64_mount_usb(void);
        extern int usb64_umount_usb(void);
        static int auto_done = 0;
        if (!auto_done && usb64_storage_present()) {
            auto_done = 1;
            if (usb64_mount_usb() == 0)
                hs_notification_send("USB Storage", "USB auto-mounted", 0, 5000);
        }
        if (usb64_hotplug_pending()) {
            if (usb64_storage_present())
                hs_notification_send("USB", "USB connected (use usb mount)", 0, 4000);
            else
                hs_notification_send("USB", "USB removed", 0, 4000);
        }
    }
    {
        /* P0: CPU/内存/USB 等状态数值 0.5s 采样一次。
         * OBS-09: 旧实现每次采样都无条件置 g_content_dirty=1，等于每 30 帧
         * 强制一次全屏重绘，光标脏区快速路径和拖动脏矩形路径都会被反复打断。
         * 状态栏真正可见的只有网络图标；仅在连通状态变化时标顶栏矩形，
         * CPU/内存数值供控制中心按需读取，不参与每帧合成。 */
        static uint32_t last_status_frame = 0;
        if (g_frame_no - last_status_frame >= 30) {
            last_status_frame = g_frame_no;
            int old_net = g_shell.status.network_connected;
            hs_status_update();
            if (old_net != g_shell.status.network_connected) {
                int bar_h = hs_sy(g_shell.ui.bar_height) + hs_sy(16);
                hs_dirty_add(0, 0, g_shell.screen_width, bar_h);
            }
        }
    }
    hs_notification_render();
    /* V0.13.39: 网络就绪后自动检查驱动仓库(系统更新通知) */
    {
        extern int dhcp64_is_bound(void);
        static int up_checked = 0;
        /* V0.59.15: 这里在渲染路径里做同步网络 I/O —— 启动期一旦网络就绪, 这一帧
         * 就被卡住(原 15 秒)。两处改动: 挪到启动 30 秒之后(错开桌面首屏), 超时降 3 秒
         * (见 drv_mgr_update)。彻底异步需要把 HTTP 拆成状态机, 留到后面做。 */
        if (!up_checked && dhcp64_is_bound() && g_frame_no > 1800) {
            up_checked = 1;
            extern int drv_mgr_update(void);
            int dn = drv_mgr_update();
            if (dn > 0) {
                char nb[64];
                strcpy(nb, "Found ");
                hs_itoa(dn, nb + strlen(nb));
                strcpy(nb + strlen(nb), " driver updates");
                hs_notification_send("System Update", nb, 1, 7000);
            } else {
                hs_notification_send("System Update", "Driver store unreachable (network required)", 0, 5000);
            }
        }
    }    hs_launcher_render();

    /* V0.55.0: 桌面配色面板 */
    hs_color_panel_render();

    /* V0.13.10: 窗口切换器（最顶层浮层） */
    if (g_sw_active) {
        hs_switcher_render();
    }

    /* V0.55 P3-GUI: 首启图形向导覆盖在桌面之上 (模态, 独占输入)。
     * 优先级规则: 只在桌面态(g_locked==0)渲染。锁屏/登录帧在上面的分支已提前
     * return, 走不到这里; 向导与桌面内容同画在后台缓冲, 帧末 present 整屏提交。 */
    {
        extern int hs_oobe_active(void);
        extern void hs_oobe_render(void *fb, int w, int h);
        if (g_locked == 0 && hs_oobe_active()) {
            hs_oobe_render(hs_get_framebuffer(),
                           g_shell.screen_width, g_shell.screen_height);
        }
    }

    /* 电池面板: 顶栏弹出的浮层, 画在窗口/控制中心/通知之后 —— 菜单必须压在最上面,
     * 否则启动后那张 "System Update" 通知卡会盖住面板标题和入口按钮。 */
    if (g_battery_panel_open) hs_battery_panel_render();

    /* 解锁淡出: 桌面已经完整画在下面, 最后把登录层按 alpha 盖上去。
     * 覆盖所有桌面浮层, 避免通知/电池面板从登录层下面漏出来。 */
    if (g_locked == 3) hs_unlock_overlay_render();

    } /* end of: 内容层重绘 (dirty/动画时) */

    /* 提交: 后台内容→前台, 光标单独叠加在前台, 不污染后台缓冲 */
    g_seg_mid += hs_rdtsc() - __rs0;
    hs_ime_render();
    if (g_trace_this_frame) { vga_puts("[GAME] before present fbowner="); vga_put_hex((uint64_t)(int64_t)desk_fb_owner_pid()); vga_puts("\n"); }
    hs_present_with_cursor(mx, my);
    if (g_trace_this_frame) vga_puts("[GAME] after present\n");
    g_content_dirty = 0;
    g_last_mx = mx;
    g_last_my = my;
    g_seg_post += hs_rdtsc() - __rs0;
}

/* V0.59.13 分段计时包装: 整帧 / render_all / blend / present 各自 cycles。
 * 每 60 帧打印一次(单位: 千周期), 用于定位到底哪一段在吃时间。 */
void hpdesk_render(void)
{
#ifndef __x86_64__
    /* 32 位曾出现 gfx_width/height/bpp 还停在 320x200@8bpp, 而桌面实际
     * 是 1920x1080@32bpp 的情况。gfx64_compat 的 fill/pixel 都按这组旧
     * 全局做边界检查, 结果窗口内容(尤其图形终端的整块背景)全被裁掉,
     * 屏幕只剩启动首帧。每帧把绘制全局校准到桌面真实尺寸。 */
    { extern int gfx_width, gfx_height, gfx_bpp, gfx_pitch;
      if (gfx_width != g_shell.screen_width || gfx_height != g_shell.screen_height) {
          gfx_width = g_shell.screen_width;
          gfx_height = g_shell.screen_height;
          gfx_bpp = 32;
          gfx_pitch = gfx_width * 4;
      } }
    /* 32 位 hpdesk 没有 hsinput 统一输入层，键盘由 legacy IRQ1 环形缓冲提供。
     * 每帧取一次，F12 开终端、普通字符进终端输入行。 */
    { extern void s1_terminal_poll(void); s1_terminal_poll(); }
    /* 32 位没有 desktop64 主循环替我们消费跨线程标脏请求: shell 里建窗/输入
     * 调 hpdesk_mark_dirty() 只会置 g_desk_req_dirty(request), 不落到
     * g_content_dirty; 不在这里 drain, 新窗口要等 300 帧兜底才可能上屏。 */
    hpdesk_deskstate_drain();
#endif
    /* V0.62: 屏保 —— 空闲超过设定分钟数则整屏黑, 任意输入唤醒 */
    if (g_screensaver_min > 0) {
        extern uint64_t rtc64_get_timestamp(void);
        uint64_t now = rtc64_get_timestamp();
        if (g_last_activity_ts == 0) g_last_activity_ts = now;
        if (!g_screensaver_active &&
            now - g_last_activity_ts >= (uint64_t)(g_screensaver_min * 60)) {
            g_screensaver_active = 1;
            vga_puts("[SCREENSAVER] entered\n");
        }
        if (g_screensaver_active) {
            void *fb = hs_get_framebuffer();
            int fw = g_shell.screen_width, fh = g_shell.screen_height;
            if (fb) hs_fill_rect(0, 0, fw, fh, 0x00000000);
            return;
        }
    }
    /* 常驻性能探针: 每 300 帧往串口打一行。
     *
     * 三个数各自口径不同, 不能混着看:
     *   intervalK — 相邻两帧**开始**的间隔, 含主循环等待, 反映实际刷新节奏;
     *   renderK   — 单帧纯渲染耗时(hpdesk_render_inner 全程);
     *   presentK  — 其中提交(拷 framebuffer)占的部分。
     * 只有 renderK 逼近 intervalK 时, 才说明"渲染本身拖累了刷新率";
     * 否则瓶颈在主循环的节流上, 那是刻意留出的让出时间。
     * 单位: 千个 TSC 周期。TSC 频率不在这里换算 —— QEMU 的 TSC 不代表真机,
     * 拿它算绝对 fps 会得出误导性结论(之前就吃过一次亏)。 */
    static uint64_t pf_t_first;
    static uint64_t pf_render_sum, pf_pres_sum;
    static uint32_t pf_n;
    extern uint64_t gfx64_prof_present;

    /* A-2 帧率基准: 记录相邻两帧的 TSC 间隔, 供 P99 卡顿统计。
     * 只看平均 fps 会把"偶发掉帧"抹平, 而用户感知到的恰恰是那几帧。 */
    static uint32_t a2_dt[256];
    static uint32_t a2_dt_n;
    static uint32_t a2_dt_wi;
    {
        static uint64_t a2_last_ts;
        uint64_t now_ts = hs_rdtsc();
        if (a2_last_ts) {
            a2_dt[a2_dt_wi] = (uint32_t)(now_ts - a2_last_ts);
            a2_dt_wi = (a2_dt_wi + 1u) & 255u;
            if (a2_dt_n < 256u) a2_dt_n++;
        }
        a2_last_ts = now_ts;
    }

    uint64_t t0 = hs_rdtsc();
    uint64_t p0 = gfx64_prof_present;
    int __tr = 0;
    if (g_hpdesk_trace_frames > 0) {
        __tr = g_hpdesk_trace_frames--;
        g_trace_this_frame = 1;
        vga_puts("[GAME] render enter dirty="); vga_put_hex((uint64_t)g_content_dirty);
        vga_puts(" frame="); vga_put_hex((uint64_t)g_frame_no);
        vga_puts(" fbowner="); vga_put_hex((uint64_t)(int64_t)desk_fb_owner_pid());
        vga_puts("\n");
    }
    hpdesk_render_inner();
    if (__tr) {
        g_trace_this_frame = 0;
        vga_puts("[GAME] render done dirty="); vga_put_hex((uint64_t)g_content_dirty);
        vga_puts("\n");
    }

    uint64_t t1 = hs_rdtsc();
    uint64_t p1 = gfx64_prof_present;
    g_cyc_panel += t1 - t0;
    g_prof_frames++;

    if (!pf_t_first) pf_t_first = t0;
    pf_render_sum += (t1 - t0);
    pf_pres_sum   += (p1 - p0);
    pf_n++;

    /* 32 位桌面挂在 keyboard_getchar 的空等循环里, 大部分时间被自检/命令行占着,
     * 采样窗口要短一些才抓得到; 64 位每 16ms 一帧, 300 帧约 5 秒一行不至于刷屏。 */
#if defined(__i386__)
    /* 32 位去掉 hlt 之后帧率不再是 60fps 量级(主循环一转就能画一帧),
     * 原来 60 帧一行会把串口刷成两万多行的洪水, 反过来拖慢系统。
     * 改成 2000 帧一行 + 总共最多 20 行: 够看清稳态, 又不会淹没日志。 */
    static uint32_t pf_lines32;
    if (pf_n >= 2000 && pf_lines32 < 20) { pf_lines32++;
#else
    if (pf_n >= 300) {
#endif
        uint64_t span = t0 - pf_t_first;
        uint32_t intervalK = (uint32_t)(span / pf_n / 1000);
        uint32_t renderK   = (uint32_t)(pf_render_sum / pf_n / 1000);
        uint32_t presentK  = (uint32_t)(pf_pres_sum / pf_n / 1000);
        extern void serial_puts(uint16_t, const char*);
        extern void serial_puthex(uint16_t, uint32_t);

        serial_puts(0x3F8, "[PERF] intervalK="); serial_puthex(0x3F8, intervalK);
        serial_puts(0x3F8, " renderK=");         serial_puthex(0x3F8, renderK);
        serial_puts(0x3F8, " presentK=");        serial_puthex(0x3F8, presentK);
        serial_puts(0x3F8, " ratio=");           serial_puthex(0x3F8, intervalK ? (renderK * 100 / intervalK) : 0);


        /* A-2: P99 帧间隔。样本环做一次插入排序(256 项, 每 300 帧才排一次,
         * 开销可忽略), 取 99% 分位, 用来抓"偶发卡顿"而不是平均值。 */
        {
            uint32_t srt[256];
            uint32_t n = a2_dt_n;
            for (uint32_t i = 0; i < n; i++) srt[i] = a2_dt[i];
            for (uint32_t i = 1; i < n; i++) {
                uint32_t v = srt[i], j = i;
                while (j > 0 && srt[j - 1] > v) { srt[j] = srt[j - 1]; j--; }
                srt[j] = v;
            }
            uint32_t p99 = n ? srt[(n * 99u) / 100u >= n ? n - 1 : (n * 99u) / 100u] : 0u;
            serial_puts(0x3F8, " p99K="); serial_puthex(0x3F8, (uint32_t)(p99 / 1000u));
            serial_puts(0x3F8, " maxK="); serial_puthex(0x3F8, (uint32_t)(n ? srt[n - 1] / 1000u : 0u));
        }
        serial_puts(0x3F8, "\n");
        {
            static uint32_t lf, lfd, lfa, ld, lc, ls;
            vga_printf("[PERF2] full=%d fd=%d fa=%d dirty=%d cursor=%d skip=%d\n",
                       (int)(g_pd_full - lf), (int)(g_pd_full_dirty - lfd),
                       (int)(g_pd_full_anim - lfa), (int)(g_pd_dirty - ld),
                       (int)(g_pd_cursor - lc), (int)(g_pd_skip - ls));
            lf = g_pd_full; lfd = g_pd_full_dirty; lfa = g_pd_full_anim;
            ld = g_pd_dirty; lc = g_pd_cursor; ls = g_pd_skip;
        }

        pf_t_first = t0;
        pf_n = 0; pf_render_sum = 0; pf_pres_sum = 0;
    }
}


/* ============================================================================
 * 键盘处理
 * ========================================================================== */

void hpdesk_handle_key(int key)
{
    /* V0.62: 改密码输入模式 —— 接收密码字符, Enter 提交 */
    if (g_acct_pw_mode) {
        if (key == 13 /* Enter */) {
            extern int auth64_create_account(const char *, const char *, int, const char *);
            extern int auth64_current_role(void);
            extern const char *auth64_user_name(void);
            extern void serial_puts(uint16_t port, const char *s);
            if (g_acct_pw_len >= 6) {
                int rc = auth64_create_account(auth64_user_name(), g_acct_pw_buf, auth64_current_role(), 0);
                if (rc == 0) {
                    const char *ok = "Password updated.";
                    int i = 0; while (ok[i] && i < 63) { g_acct_pw_msg[i] = ok[i]; i++; } g_acct_pw_msg[i] = 0;
                    serial_puts(0x3F8, "[ACCT] password updated\n");
                } else {
                    const char *bad = "Update failed (check account state).";
                    int i = 0; while (bad[i] && i < 63) { g_acct_pw_msg[i] = bad[i]; i++; } g_acct_pw_msg[i] = 0;
                    serial_puts(0x3F8, "[ACCT] password update FAILED\n");
                }
            } else {
                const char *shortp = "Too short (>= 6 chars).";
                int i = 0; while (shortp[i] && i < 63) { g_acct_pw_msg[i] = shortp[i]; i++; } g_acct_pw_msg[i] = 0;
            }
            g_acct_pw_mode = 0;
            g_content_dirty = 1;
            return;
        }
        if (g_acct_pw_len < 55 && key >= 32 && key < 127) {
            g_acct_pw_buf[g_acct_pw_len++] = (char)key;
            g_acct_pw_buf[g_acct_pw_len] = 0;
        }
        g_content_dirty = 1;
        return;
    }

    if (g_screensaver_active) {
        extern uint64_t rtc64_get_timestamp(void);
        g_screensaver_active = 0;
        g_last_activity_ts = rtc64_get_timestamp();
        hpdesk_mark_dirty();
        return;
    }
    g_last_activity_ts = 0;  /* 有输入即刷新活动时间 */
    hpdesk_mark_dirty();   /* P0: 交互发生, 内容需重绘 */

    /* 解锁淡出期间吞掉键盘, 避免输入落到已露出的桌面。 */
    if (g_locked == 3) return;

    /* 锁屏状态：任意键进入登录界面。
     * 优先级: 锁屏/登录态优先于 OOBE —— 向导在这两层不抢按键, 否则解锁键被
     * 向导吞掉, 锁屏进不去登录页, 向导自己也画不出来, 两层互相抵消。 */
    if (g_locked == 1) {
        hs_lock_begin_login("key");
        return;
    }

    /* 登录界面：输入密码 */
    if (g_locked == 2) {
        if (key == '\t' || key == 0x0F) {   /* Tab 切换登录账户 */
            int n = hs_login_account_count();
            if (n > 1) {
                g_login_acct_idx = (g_login_acct_idx + 1) % n;
                g_password_len = 0;
                g_password[0] = 0;
                g_login_err = 0;
                g_content_dirty = 1;
                vga_printf("[LOCK] login account -> %s\n", hs_login_account_name(g_login_acct_idx));
            }
            return;
        }
        if (key == 27) {  /* ESC返回锁屏 */
            g_locked = 1;
            hs_lock_anim_begin(g_lock_reveal_t, 0);
            g_content_dirty = 1;
            vga_puts("[LOCK] state: login -> lock (ESC)\n");
            return;
        }
        if (key == '\n' || key == '\r' || key == 0x1C) {  /* 回车登录 */
            if (hs_login_submit()) {
                hs_login_unlock();
            } else {
                hs_login_reject();
            }
            return;
        }
        if (key == '\b' || key == 0x0E) {  /* 退格 */
            if (g_password_len > 0) {
                g_password_len--;
                g_password[g_password_len] = 0;
            }
            return;
        }
        if (g_password_len < 31 && key >= 32 && key < 127) {
            g_login_err = 0;
            g_password[g_password_len++] = (char)key;
            g_password[g_password_len] = 0;
        }
        return;
    }

    /* 桌面态: 未完成的首启向导模态独占键盘(登录页已在上面放行/拦截完毕) */
    if (g_locked == 0) {
        extern int hs_oobe_active(void);
        extern int hs_oobe_handle_key(int key);
        if (hs_oobe_active()) { hs_oobe_handle_key(key); return; }
    }

    if (g_shell.launcher_visible) {
        hs_launcher_handle_key(key);
        return;
    }

    /* L6: 全屏优先消费 Esc；F8 切换焦点窗口全屏（不复用 F11）。 */
    {
        hs_window_t *fsw = hs_window_get_fullscreen();
        if (fsw && (key == 27 || key == 0x01)) {
            hs_window_exit_fullscreen(fsw);
            return;
        }
    }
    if (key == 0x42) {  /* F8 */
        hs_window_t *foc = hs_window_get_focused();
        if (!foc) {
            hs_notification_send("Fullscreen", "No focused window", 1, 2500);
            return;
        }
        int r = hs_window_toggle_fullscreen(foc);
        if (r < 0)
            hs_notification_send("Fullscreen", "This app has no fullscreen mode", 1, 3000);
        return;
    }

    /* F9/F11/F12 是桌面级窗口快捷键, 必须在应用按键之前消费。
     * 之前放在应用后面, 终端/设置窗口会先吃掉 F9, 导致横向列切不过去。
     * M68 P2-4: Files 的 F9 是 Paste，焦点在 Files 时必须让给文件管理器，
     * 否则粘贴永远被桌面平铺快捷键吞掉。 */
    if (key == 0x43) {
        extern hs_window_t *hs_window_get_focused(void);
        hs_window_t *f9foc = hs_window_get_focused();
        if (!(f9foc && strcmp(f9foc->title, "Files") == 0)) {
            hs_layout_mode_t cur = hs_layout_get();
            hs_layout_mode_t next = (cur == HS_LAYOUT_COLUMNS) ? HS_LAYOUT_TILE : HS_LAYOUT_COLUMNS;
            hs_layout_set(next);
            if (next == HS_LAYOUT_COLUMNS)
                hs_notification_send("Window Layout", "Columns: wheel on Top Bar to scroll", 0, 4000);
            else
                hs_notification_send("Window Layout", "Tiled", 0, 3000);
            vga_printf("[WM] layout=%s\n", next == HS_LAYOUT_COLUMNS ? "Columns" : "Tiled");
            return;
        }
    }
    if (key == 0x44) { /* F10: 列布局内下一列 */
        hs_columns_cycle_focus(1);
        return;
    }
    if (key == 0x57) {
        extern hs_window_t *hs_files_create(void);
        hs_files_create();
        return;
    }
    if (key == 0x94 || key == 0x58) {
        hs_terminal_create();
        return;
    }

    /* Settings Display 下拉打开时先接管键盘，避免被应用/终端吃掉 */
    if (hpdesk_settings_display_key(key)) return;

    /* 系统工具窗口 (设备/磁盘/日志) 优先消费按键 */
    if (hs_systools_handle_key(key)) return;

    /* 聚焦的应用窗口优先消费按键(终端/文件管理器等) */
    if (hs_apps_handle_key(key)) return;

    /* L键锁屏(先冻结桌面快照) */
    if (key == 'l' || key == 'L') {
        hs_lock_enter();
        return;
    }

    /* T键切换主题（浅色/深色） */
    if (key == 't' || key == 'T') {
        if (g_shell.theme == HS_THEME_LIGHT) {
            g_shell.theme = HS_THEME_DARK;
        } else {
            g_shell.theme = HS_THEME_LIGHT;
        }
        hs_theme_init(&g_shell.colors, g_shell.theme);
        g_shell.theme_source = 0xD0BCFF;  /* 重置源色 */
        return;
    }

    /* C键循环切换取色器预设源色（对齐 quickshell matugen seed） */
    if (key == 'c' || key == 'C') {
        static int preset_idx = 0;
        hpdesk_set_theme(g_shell.theme);  /* 重置为当前主题默认色板 */
        preset_idx = (preset_idx + 1) % HS_THEME_PRESET_COUNT;
        hs_theme_apply_source_color(g_theme_presets[preset_idx]);
        g_shell.theme_source = g_theme_presets[preset_idx];
        vga_printf("[THEME] source color preset %d applied\n", preset_idx);
        return;
    }

    /* W键循环切换程序化壁纸 (Dusk/Ocean 触发壁纸取色, Classic 恢复默认) */
    if (key == 'w' || key == 'W') {
        hs_wallpaper_cycle();
        return;
    }

    /* Tab键切换侧边栏标签 */
    if (key == 0x0F || key == '\t') {
        g_sidebar_tab = (g_sidebar_tab + 1) % 2;
        g_sidebar_scroll = 0;   /* V0.55: 切页重置滚动 */
        return;
    }

    /* 工作区切换 Alt+1..9 简化为数字键 */
    if (key >= '1' && key <= '9') {
        hpdesk_switch_workspace(key - '1');
        return;
    }

    /* Super/Win 键切换启动器（简化为空格） */
    if (key == ' ') {
        hpdesk_toggle_launcher();
        return;
    }

    /* F2-F8 切换面板显示/隐藏 */
    if (key >= 0x3C && key <= 0x42) {
        const char *panel_names[] = {
            "top_bar", "dynamic_island", "dock",
            "desktop_clock", "weather", "sidebar", "control_center"
        };
        int idx = key - 0x3C;
        if (idx < 7) {
            int enabled = hs_panel_is_enabled(panel_names[idx]);
            hs_panel_set_enabled(panel_names[idx], !enabled);
        }
        return;
    }

}

/* 运行时加载完整 OpenMono Nerd（/fonts/OpenMonoNerd-Regular.ttf）。
 * 字体不链进内核，避免把 64 位内核推过 stage2 的 1.25MB 上限；
 * 文件缺失、读取失败或兼容性不足时卸载 terminal face，终端回退 UI 字体。 */
#ifdef __x86_64__
static void hs_term_font_load_disk(void)
{
    static int done = 0;
    static uint8_t *font_buf = 0;
    if (done) return;
    done = 1;

    extern void *kmalloc(unsigned long size);
    extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max);
    extern int ttf64_init_term(const uint8_t *data, uint32_t size);
    extern int ttf64_term_selftest(void);
    extern void ttf64_term_unload(void);
    extern void vga_put_hex(uint64_t v);

    font_buf = (uint8_t *)kmalloc(4 * 1024 * 1024);
    if (!font_buf) {
        vga_puts("[FONT64] full OpenMono Nerd skipped: no 4MB heap\n");
        return;
    }
    int n = ext2_64_read_file("/fonts/OpenMonoNerd-Regular.ttf", font_buf, 4 * 1024 * 1024);
    if (n <= 0) {
        kfree(font_buf);
        font_buf = 0;
        vga_puts("[FONT64] /fonts/OpenMonoNerd-Regular.ttf not found, terminal falls back to UI font\n");
        return;
    }
    if (ttf64_init_term(font_buf, (uint32_t)n) == 0 && ttf64_term_selftest() == 0) {
        vga_puts("[FONT64] full OpenMono Nerd loaded from /fonts (");
        vga_put_hex((uint64_t)n);
        vga_puts(" bytes)\n");
        return;
    }

    /* 完整字体损坏/兼容性不足：卸载 terminal face，终端自动回退 UI 字体。 */
    ttf64_term_unload();
    kfree(font_buf);
    font_buf = 0;
    vga_puts("[FONT64] OpenMono Nerd rejected, terminal falls back to UI font\n");
}
#endif

/* ============================================================================
 * 初始化
 * ========================================================================== */

int hpdesk_init(int width, int height)
{
    g_wp_sel = hs_wp_read_cfg();
    g_wp_layout = hs_wp_layout_read_cfg();
    vga_printf("[WALLPAPER] layout loaded=%s\n", g_wp_layout_names[g_wp_layout]);
    spinlock_init(&g_wm_lock);
    g_shell.canary_start = 0xDEADBEEF;
    g_shell.canary_end = 0xCAFEBABE;
    g_shell.initialized = 0;
    g_shell.screen_width = width;
    g_shell.screen_height = height;
#ifndef __x86_64__
    /* 32 位此前从未调用 l10n64_init：g_lang 恒为 EN，registry 也没有
     * 真实 sys.lang。这里在桌面首帧前加载语言与 IME 状态，32/64 同源。 */
    {
        extern int l10n64_init(void);
        extern void hs_ime_init(void);
        extern void mouse_init(void);
        /* 32 位启动序列此前只调 drivers/ps2mouse.c 的 ps2mouse_init，
         * 不建 arch/x86/mouse.c 的 mouse_state。这里在桌面首帧前补一次，
         * 保证光标从 (160,100) 起步、IRQ12 底半部有状态可更新。 */
        mouse_init();
        /* 桌面初始化早于首次 VFS/ext2 访问时，l10n64_init/hs_ime_init 会
         * 读不到 /ime.conf 而回落到英文；先显式挂根分区再读设置。 */
        { extern int ide_ext2_mount(void); (void)ide_ext2_mount(); }
        l10n64_init();
        hs_ime_init();
    }
#endif
    hs_tz_init();
    /* 自适应缩放因子（横向基准 1024 / 纵向预算 720，与 hs_display_auto_scale 同源） */
    g_shell.scale_x = (float)width / 1024.0f;
    g_shell.scale_y = (float)height / 768.0f;
    g_shell.scale = (g_shell.scale_x < g_shell.scale_y) ? g_shell.scale_x : g_shell.scale_y;
    hs_disp_refresh_modes();
    g_shell.current_workspace = 0;
    g_shell.launcher_visible = 0;
    g_shell.launcher_cursor = 0;
    g_shell.selected_app = 0;
    g_shell.app_count = 0;
    g_shell.mouse_x = 0;
    g_shell.mouse_y = 0;

    /* 初始化控制中心状态: 只有真有后端的项才是 On。
     * WiFi/BT/Air/Loc/Torch 当前没有对应驱动，先按 Off/N/A 起步，不再
     * 用“默认打开”伪装能力。 */
    g_shell.cc.toggles[0] = 0;  /* WiFi: no adapter */
    g_shell.cc.toggles[1] = 0;  /* BT: no adapter */
    g_shell.cc.toggles[2] = 0;  /* Air: no radio backend */
    g_shell.cc.toggles[3] = 1;  /* DND: notification service, real */
    g_shell.cc.toggles[4] = 0;  /* Loc: no location provider */
    g_shell.cc.toggles[5] = 0;  /* Torch: no device */
    g_shell.cc.volume = 70;
    g_shell.cc.brightness = 85;

    /* 初始化面板注册表 */
    hs_panel_registry_init();

    /* 初始化主题（对齐 quickshell/Clavis: M3 tonal-spot dark） */
    hpdesk_set_theme(HS_THEME_DARK);
    g_shell.theme_source = 0xD0BCFF;  /* 默认取色器源色 = Lavender */

    /* 设置UI配置默认值（配置加载会覆盖） */
    g_shell.ui.clock_x = 380;
    g_shell.ui.clock_y = 200;
    g_shell.ui.clock_font_size = 40;  /* 40px测试大字号稳定性 */
    g_shell.ui.date_font_size = 20;
    g_shell.ui.weather_margin_right = 140;
    g_shell.ui.weather_margin_bottom = 160;
    g_shell.ui.weather_width = 120;
    g_shell.ui.weather_height = 120;
    g_shell.ui.weather_temp_font = 24;  /* 从36降到24，测试大字号稳定性 */
    g_shell.ui.weather_desc_font = 16;
    g_shell.ui.sidebar_x = 12;
    g_shell.ui.sidebar_y = 50;
    g_shell.ui.sidebar_width = 280;
    g_shell.ui.sidebar_height = 500;
    g_shell.ui.cc_margin_right = 384;
    g_shell.ui.cc_y = 108;
    g_shell.ui.cc_width = 280;
    g_shell.ui.cc_height = 440;
    /* bar_height 的唯一真源是 HS_BAR_HEIGHT_DEFAULT：内置配置串、配置解析
     * 兜底和初始化默认值都从这里取。旧代码三处分别写 32/36/40，配置缺键时
     * 顶栏高度取决于哪条路径先跑，D-4 审计已把它列为视觉漂移根因之一。 */
    g_shell.ui.bar_height = HS_BAR_HEIGHT_DEFAULT;
    g_shell.ui.island_width = 120;
    g_shell.ui.island_height = 28;
    g_shell.ui.island_font_size = 20;
    g_shell.ui.dock_width = 400;
    g_shell.ui.dock_height = 64;
    g_shell.ui.dock_margin_bottom = 12;
    g_shell.ui.dock_icon_size = 44;
    g_shell.ui.corner_radius = 12;
    g_shell.ui.window_shadow = 1;
    g_shell.ui.cursor_theme = 0;
    g_shell.ui.font_small = 12;
    g_shell.ui.font_normal = 14;
    g_shell.ui.font_large = 18;

    /* 初始化面板（配置加载会覆盖） */
    hs_panel_init(&g_shell.top_panel, HS_PANEL_TOP, HS_PANEL_HEIGHT);
    hs_panel_init(&g_shell.bottom_panel, HS_PANEL_BOTTOM, HS_PANEL_HEIGHT);

    /* 从配置加载主题和面板 */
    hpdesk_load_config(NULL);

    /* 初始化工作区 */
    for (int i = 0; i < HS_MAX_WORKSPACES; i++) {
        g_shell.workspaces[i].id = i;
        g_shell.workspaces[i].name[0] = '1' + i;
        g_shell.workspaces[i].name[1] = 0;
        g_shell.workspaces[i].window_count = 0;
        g_shell.workspaces[i].layout = HS_LAYOUT_TILE;
    }

    /* 初始化窗口管理 */
    hs_window_manager_init();

    /* 初始化窗口规则 */
    hs_window_rule_init();

    /* 初始化系统托盘和通知中心 */
    hs_tray_init();
    hs_notification_init();
    {
        extern int reg64_get_int(const char *key, int def);
        g_notif_pos = reg64_get_int("sys.notif.pos", 2) & 3;
    }

    /* 初始化媒体和系统状态 */
    hs_media_init();
    hs_status_init();

    /* 注册默认应用 */
    hpdesk_add_app("Terminal", "terminal", "[>]");
    hpdesk_add_app("Files", "files", "[/]");
    hpdesk_add_app("Browser", "browser", "[@]");
    hpdesk_add_app("Settings", "settings", "[*]");
    hpdesk_add_app("Editor", "editor", "[~]");
    hpdesk_add_app("Calculator", "calc", "[=]");
    hpdesk_add_app("Notes", "notes", "[#]");
    hpdesk_add_app("Task Manager", "taskmgr", "[!]");
    hpdesk_add_app("App Store", "store", "[$]");
    hpdesk_add_app("About", "about", "[?]");
    /* V0.55: 系统工具 */
    hpdesk_add_app("Device Manager", "devmgr", "[D]");
    hpdesk_add_app("Disk Manager", "diskmgr", "[S]");
    hpdesk_add_app("Log Viewer", "logview", "[L]");

    /* I2: 固定内置应用数, 随后从 /data/apps/registry.tsv 追加已安装外部应用 */
    g_builtin_app_count = g_shell.app_count;
    g_registry_ready = 1;
    hpdesk_registry_reload();

    g_shell.initialized = 1;

#ifdef __x86_64__
    hs_term_font_load_disk();
#else
    {
        extern int f32_term_load_from_disk(void);
        (void)f32_term_load_from_disk();
    }
#endif

    /* V0.59.3: 启动即执行 /etc/hepushell/autostart.cmd（自动化取证通道） */
    {
        extern int ext2_64_read_file(const char *path, uint8_t *out, uint32_t max);
        static char abuf[256];
        int an = ext2_64_read_file("/etc/hepushell/autostart.cmd", (uint8_t *)abuf, 255);
        if (an > 0) {
            /* 支持多行: 一行一条命令, 方便一次取证多条 */
            abuf[an] = 0;
            for (int i = 0; i < an; i++) if (abuf[i] == '\r') abuf[i] = '\n';
            int pos = 0;
            while (pos < an) {
                int q = pos;
                while (q < an && abuf[q] != '\n') q++;
                if (q < an) abuf[q] = 0;
                if (abuf[pos]) {
                    extern int desk_user_desktop_attempted(void);
                    if (desk_user_desktop_attempted()) {
                        /* 用户态桌面已经尝试过并回退到这里，不能再执行
                         * 测试镜像里可能残留的 `run /bin/udesk*.elf`。 */
                        vga_puts("[Autostart] skipped after user desktop fallback\n");
                    } else {
                        vga_puts("[Autostart] "); vga_puts(abuf + pos); vga_puts("\n");
                        hs_terminal_run_line(abuf + pos);
                    }
                }
                pos = q + 1;
            }
        }
    }

    /* M68: 桌面应用取证入口。文件内容是一个 HS_APP_* 数字，启动时直接打开
     * 对应应用；只在测试镜像里放置，普通镜像没有这个文件。与 autostart.cmd
     * 分开，避免为了截一张任务管理器图去改命令解析器。 */
    {
        extern int ext2_64_read_file(const char *path, uint8_t *out, uint32_t max);
        static char appbuf[16];
        int an = ext2_64_read_file("/etc/hepushell/autostart.app", (uint8_t *)appbuf, 15);
        if (an > 0) {
            int v = 0, got = 0;
            appbuf[an] = 0;
            for (int i = 0; i < an; i++) {
                if (appbuf[i] >= '0' && appbuf[i] <= '9') {
                    v = v * 10 + (appbuf[i] - '0'); got = 1;
                } else break;
            }
            if (got && v > 0 && v <= HS_APP_VIEWER) {
                vga_puts("[Autostart] app=");
                char ab[8]; int k = 0, t = v;
                if (t == 0) ab[k++] = '0';
                while (t > 0 && k < 7) { ab[k++] = (char)('0' + t % 10); t /= 10; }
                for (int i = 0; i < k / 2; i++) { char c = ab[i]; ab[i] = ab[k-1-i]; ab[k-1-i] = c; }
                ab[k] = 0;
                vga_puts(ab);
                vga_puts("\n");
                /* 只登记，不在这里直接建窗口：hpdesk_init 还没走完，
                 * 主循环第一次 tick 再经 hpdesk_handle_pending_app 启动。 */
                g_pending_app = v;
            }
        }
    }

    /* 开机停在锁屏。链路是 引导菜单 -> 加载屏 -> 锁屏 -> 桌面。
     * 关闭开关: cmdline hepu.lock=0 或 /system.conf lock=0 任一为真则直进桌面;
     * 默认开机锁屏。OOBE 没走完时不另在此处强制锁, 首设向导自己接管画面。
     * 顺带把"桌面壁纸还没铺满"那段黑底盖掉 —— 锁屏第一帧就是整屏填 bg。 */
    if (lock_cfg_disabled()) {
        g_locked = 0;
    } else {
        g_locked = 1;
        vga_puts("[Hepu Desktop] booting to lock screen\n");
    }

    vga_puts("[Hepu Desktop] Initialized (");
    char buf[8];
    itoa_hs(width, buf);
    vga_puts(buf);
    vga_puts("x");
    itoa_hs(height, buf);
    vga_puts(buf);
    vga_puts(")\n");

#ifndef __x86_64__
    { extern void kheap_audit(const char *); kheap_audit("after-hpdesk-init"); }
#endif
    return 0;
}

/* P2: 真实分辨率切换后同步桌面逻辑屏幕。窗口不做“按比例重排”，
 * 只把超出新屏幕的部分缩到屏幕内并夹紧位置；窗口字号/内容布局仍由
 * UI Scale 决定。这样 1280x720 下 Settings 仍是 600x560(100%)，而不是
 * 把整窗等比缩成 400x373。 */
void hpdesk_apply_screen_size(int width, int height)
{
    if (width < 320 || height < 240) return;
    g_shell.screen_width = width;
    g_shell.screen_height = height;
    g_shell.scale_x = (float)width / 1024.0f;
    g_shell.scale_y = (float)height / 768.0f;
    g_shell.scale = (g_shell.scale_x < g_shell.scale_y) ? g_shell.scale_x : g_shell.scale_y;
    g_disp_scale_open = 0;

    int margin = 8;
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (!w->visible) continue;
        int max_w = width - margin;
        int max_h = height - margin;
        if (max_w < 80) max_w = 80;
        if (max_h < 60) max_h = 60;

        if (w->state == HS_WINDOW_STATE_MAXIMIZED ||
            w->state == HS_WINDOW_STATE_FULLSCREEN) {
            w->x = 0; w->y = 0;
            int save_mw = w->min_width, save_mh = w->min_height;
            w->min_width = 0; w->min_height = 0;
            hs_window_resize(w, width, height);
            w->min_width = save_mw; w->min_height = save_mh;
            continue;
        }
        if (w->width > max_w || w->height > max_h) {
            int save_mw = w->min_width, save_mh = w->min_height;
            w->min_width = 0; w->min_height = 0;
            hs_window_resize(w, w->width > max_w ? max_w : w->width,
                                w->height > max_h ? max_h : w->height);
            w->min_width = save_mw; w->min_height = save_mh;
        }
        if (w->x + w->width > width - margin) w->x = width - margin - w->width;
        if (w->y + w->height > height - margin) w->y = height - margin - w->height;
        if (w->x < 0) w->x = 0;
        if (w->y < 0) w->y = 0;
    }
    g_content_dirty = 1;
    hpdesk_mark_dirty();
    vga_printf("[DISPLAY] desktop screen -> %dx%d\n", width, height);
}

static int g_frame_tick = 0;   /* V0.13.39: 帧计数(双击检测) */

int hpdesk_get_tick(void) { return g_frame_tick; }

void hpdesk_run(void)
{
    if (!g_shell.initialized) return;

    /* 主循环由外部调用渲染和键盘处理 */
    g_frame_tick++;
    hpdesk_render();
}

/* 重新加载配置 */
int hpdesk_reload(void)
{
    if (!g_shell.initialized) return -1;

    vga_puts("[Hepu Desktop] Reloading configuration...\n");

    /* 重置面板 */
    hs_panel_init(&g_shell.top_panel, HS_PANEL_TOP, HS_PANEL_HEIGHT);
    hs_panel_init(&g_shell.bottom_panel, HS_PANEL_BOTTOM, HS_PANEL_HEIGHT);

    /* 重新加载配置 */
    int result = hpdesk_load_config(NULL);

    if (result == 0) {
        vga_puts("[Hepu Desktop] Configuration reloaded successfully\n");
    } else {
        vga_puts("[Hepu Desktop] Configuration reload failed, using defaults\n");
        /* 回退到默认小部件 */
        hpdesk_add_widget(HS_PANEL_TOP, HS_WIDGET_WORKSPACES);
        hpdesk_add_widget(HS_PANEL_TOP, HS_WIDGET_CPU);
        hpdesk_add_widget(HS_PANEL_TOP, HS_WIDGET_MEMORY);
        hpdesk_add_widget(HS_PANEL_BOTTOM, HS_WIDGET_CLOCK);
    }

    /* 重新平铺窗口 */
    hs_window_tile();

    return result;
}

/* ============================================================================
 * 系统托盘
 * ========================================================================== */

void hs_tray_init(void)
{
    g_shell.tray_count = 0;
    for (int i = 0; i < HS_MAX_TRAY_ICONS; i++) {
        g_shell.tray_icons[i].visible = 0;
    }

    /* 应用托盘注册表当前没有上屏消费方；不再塞 [N]/[A]/[B] 文字占位。
     * 顶栏右上角可见的是 hs_top_bar_render() 的系统状态图标, 与本表无关。 */

    /* 欢迎通知 */
    hs_notification_send("Welcome to Hepu OS", "Hepu Desktop loaded", 0, 5000);
    /* SB-22 实证：启动期累计的跨核 TLB shootdown 次数 */
    {
        extern uint64_t vmm64_tlb_shootdown_count(void);
        extern void vga_puts(const char *);
        extern void vga_put_hex(uint64_t);
        vga_puts("[SB22] tlb shootdowns=");
        vga_put_hex(vmm64_tlb_shootdown_count());
        vga_puts("\n");
    }

    /* 创建设置浮动窗口 */
    hs_window_manager_init();
    hs_window_t *settings_win = hs_window_create_app(HS_APP_SETTINGS, "Settings");
    if (settings_win) {
        settings_win->render = hs_settings_window_render;
    }

}

int hs_tray_add_icon(const char *name, const char *icon)
{
    if (g_shell.tray_count >= HS_MAX_TRAY_ICONS) return -1;

    hs_tray_icon_t *ti = &g_shell.tray_icons[g_shell.tray_count];
    int i = 0;
    while (name && name[i] && i < 31) { ti->name[i] = name[i]; i++; }
    ti->name[i] = 0;
    i = 0;
    while (icon && icon[i] && i < 7) { ti->icon[i] = icon[i]; i++; }
    ti->icon[i] = 0;
    ti->visible = 1;
    ti->active = 0;
    ti->on_click = NULL;

    return g_shell.tray_count++;
}

void hs_tray_remove_icon(const char *name)
{
    for (int i = 0; i < g_shell.tray_count; i++) {
        if (str_cmp(g_shell.tray_icons[i].name, name) == 0) {
            g_shell.tray_icons[i].visible = 0;
            return;
        }
    }
}

/* 预留的应用托盘绘制入口: 当前顶栏/底栏均未调用。
 * 真正的右上角状态区在 hs_top_bar_render() 里, 不经过这里。 */
void hs_tray_render(int x, int y, int max_width)
{
    void *fb = hs_get_framebuffer();
    int cur_x = x;
    int icon_width = 24;

    for (int i = 0; i < g_shell.tray_count; i++) {
        hs_tray_icon_t *ti = &g_shell.tray_icons[i];
        if (!ti->visible) continue;
        if (cur_x + icon_width > x + max_width) break;

        /* 图标背景 */
        uint32_t bg = ti->active ? g_shell.colors.accent : g_shell.colors.panel_bg;
        hs_fill_rect(cur_x, y + 2, icon_width - 2, HS_PANEL_HEIGHT - 4, bg);

        /* 图标文字 */
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           cur_x + 4, y + 6, ti->icon,
                           g_shell.colors.panel_fg, 10);

        cur_x += icon_width;
    }
}

void hs_tray_handle_click(int x, int y)
{
    (void)y;
    int icon_width = 24;
    int start_x = g_shell.screen_width - (g_shell.tray_count * icon_width) - 8;

    for (int i = 0; i < g_shell.tray_count; i++) {
        hs_tray_icon_t *ti = &g_shell.tray_icons[i];
        if (!ti->visible) continue;

        int ix = start_x + i * icon_width;
        if (x >= ix && x < ix + icon_width) {
            ti->active = !ti->active;
            if (ti->on_click) ti->on_click();
            return;
        }
    }
}

/* ============================================================================
 * 通知中心
 * ========================================================================== */

void hs_notification_set_pos(int pos)
{
    g_notif_pos = pos & 3;
    extern int reg64_set(const char *k, const char *v);
    extern int reg64_save(void);
    const char *ps = (g_notif_pos == 0) ? "tr" :
                     (g_notif_pos == 1) ? "tl" :
                     (g_notif_pos == 2) ? "br" : "bl";
    reg64_set("sys.notif.pos", ps);
    reg64_save();
}

int hs_notification_get_pos(void) { return g_notif_pos; }

void hs_notification_init(void)
{
    g_shell.notifications.count = 0;
    g_shell.notifications.visible = 0;
    g_shell.notifications.next_id = 1;
    for (int i = 0; i < HS_MAX_NOTIFICATIONS; i++) {
        g_shell.notifications.notifications[i].visible = 0;
    }
}

int hs_notification_send(const char *title, const char *body, int urgency, int timeout)
{
    /* 停留时长统一 6 秒(用户让定)。原来各处传 4000/5000/7000 混着用,
     * 同一条系统提示在不同来源下停留时间不一样。 */
    timeout = 6000;
    if (g_shell.notifications.count >= HS_MAX_NOTIFICATIONS) {
        /* 移除最旧的通知 */
        g_shell.notifications.notifications[0].visible = 0;
        for (int i = 1; i < HS_MAX_NOTIFICATIONS; i++) {
            g_shell.notifications.notifications[i - 1] =
                g_shell.notifications.notifications[i];
        }
        g_shell.notifications.count--;
    }

    hs_notification_t *n = &g_shell.notifications.notifications[g_shell.notifications.count];
    n->id = g_shell.notifications.next_id++;
    n->urgency = urgency;
    n->timeout = timeout;
    n->visible = 1;
    n->timestamp = 0;  /* TODO: 使用RTC */
    n->born_frame = g_frame_no;

    int i = 0;
    while (title && title[i] && i < 63) { n->title[i] = title[i]; i++; }
    n->title[i] = 0;
    i = 0;
    while (body && body[i] && i < 127) { n->body[i] = body[i]; i++; }
    n->body[i] = 0;

    g_shell.notifications.count++;

    vga_puts("[NOTIFY] ");
    vga_puts(title);
    vga_puts(": ");
    vga_puts(body);
    vga_puts("\n");

    return n->id;
}

void hs_notification_render(void)
{
    void *fb = hs_get_framebuffer();

    /* V0.55: Clavis 风格通知卡片栈 (Keystone NotificationContent):
       圆角卡片 + 应用图标圆 + 到期进度条 + 滑入动效, 位置可配置 */
    int w = hs_sx(288);
    int h = hs_sy(64);
    int gap = hs_sy(10);

    int popup_count = 0;

    /* DND 打开时只抑制弹窗，不丢弃历史；通知中心仍能看到。
     * 这里先单独跑一遍超时清理，否则跳过弹窗循环后通知永远不会过期。 */
    if (g_shell.cc.toggles[3]) {
        for (int i = 0; i < g_shell.notifications.count; i++) {
            hs_notification_t *n = &g_shell.notifications.notifications[i];
            if (!n->visible) continue;
            uint32_t age = g_frame_no - n->born_frame;
            uint32_t life = (uint32_t)n->timeout * 60 / 1000;
            if (n->timeout > 0 && age > life) n->visible = 0;
        }
    }

    for (int i = g_shell.notifications.count - 1;
         i >= 0 && !g_shell.cc.toggles[3] && popup_count < 3; i--) {
        hs_notification_t *n = &g_shell.notifications.notifications[i];
        if (!n->visible) continue;

        /* 到期隐藏 (timeout 毫秒, 桌面循环约 60fps) */
        uint32_t age = g_frame_no - n->born_frame;
        uint32_t life = (uint32_t)n->timeout * 60 / 1000;
        if (n->timeout > 0 && age > life) { n->visible = 0; continue; }

        int x, y;
        /* 顶部锚点必须用"顶栏实际高度"(bar_height 经 hs_sy 缩放), 而不是常量
         * HS_PANEL_HEIGHT=40。200% 下顶栏实际 160px, 通知卡却从 y=48 起,
         * 正好盖在右上角 wifi/电池/音量图标上。 */
        int top_bottom = hs_sy(g_shell.ui.bar_height) + hs_sy(8);
        int right_side = (g_notif_pos == 0 || g_notif_pos == 2);
        if (g_notif_pos == 0) {      /* 右上: 向下堆叠 */
            /* 与顶栏/QC 同一 margin, 否则卡身冲出屏幕右缘(150% 下 06:2x 被裁) */
            x = g_shell.screen_width - w - hs_sx(10);
            y = top_bottom + popup_count * (h + gap);
        } else if (g_notif_pos == 1) { /* 左上 */
            x = 8;
            y = top_bottom + popup_count * (h + gap);
        } else if (g_notif_pos == 2) { /* 右下: 向上堆叠 */
            /* 与顶栏/QC 同一 margin, 否则卡身冲出屏幕右缘(150% 下 06:2x 被裁) */
            x = g_shell.screen_width - w - hs_sx(10);
            /* 控制中心也停左下角附近这一片: 100% 下通知卡(64px)正好压进
             * 控制中心黄块的中间, 两层糊在一起。改为锚在控制中心上沿。 */
            {
                int ccx = 0, ccy = 0, ccw = 0, cch = 0;
                cc_geometry(&ccx, &ccy, &ccw, &cch);
                int anchor = (cch > 0) ? ccy : (g_shell.screen_height - hs_sx(10));
                y = anchor - (popup_count + 1) * (h + gap);
                if (y < hs_sy(8)) y = hs_sy(8);
            }
        } else {                       /* 左下 */
            x = 8;
            y = g_shell.screen_height - 40 - (popup_count + 1) * (h + gap);
        }

        /* 滑入动效: 前 10 帧从锚定边缘滑入 (二次缓出) */
        if (age < 10) {
            int t = 10 - (int)age;
            int slide = t * t * (w + 16) / 100;
            x += right_side ? slide : -slide;
        }

        /* 动画期间必须夹在屏内: 旧实现从右侧滑入时 x 会临时越出右边界,
         * 卡片右边框被裁掉、贴死在屏幕边缘(截图里右上角卡片右边看不到描边)。 */
        int n_margin = hs_sx(10);   /* 与顶栏胶囊同一 margin, 右端才对得齐 */
        if (x + w > g_shell.screen_width - n_margin) x = g_shell.screen_width - n_margin - w;
        if (x < n_margin) x = n_margin;
        if (y + h > g_shell.screen_height) y = g_shell.screen_height - h;

        /* 卡片底: surfaceContainerHigh + 细描边, 圆角 10 */
        hs_fill_rounded_rect(x, y, w, h, HS_RD_WIN, g_shell.colors.titlebar_bg);
        hs_draw_rounded_rect(x, y, w, h, HS_RD_WIN, g_shell.colors.border);

        /* 图标: 普通=accent 圆形, 紧急=红色圆角方块, 内绘标题首字母 */
        uint32_t icon_bg = (n->urgency == 2) ? 0xE5484D : g_shell.colors.accent;
        uint32_t icon_fg = (n->urgency == 2) ? 0xFFFFFF : hs_on_accent();
        int icx = x + hs_sx(28), icy = y + hs_sy(30), ir = hs_s(15);
        if (n->urgency == 2)
            hs_fill_rounded_rect(icx - ir, icy - ir, ir * 2, ir * 2, hs_s(8), icon_bg);
        else
            hs_fill_circle(icx, icy, ir, icon_bg);
        if (n->title[0]) {
            char ch[2] = { n->title[0], 0 };
            if (ch[0] >= 'a' && ch[0] <= 'z') ch[0] -= 32;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               icx - hs_s(4), icy - hs_s(7), ch, icon_fg, hs_s(14));
        }

        /* 标题 (12px) 与正文 (10px), 按宽度截断 */
        int tx = x + hs_sx(52);
        int max_chars = (w - hs_sx(52) - hs_sx(12)) / hs_s(7);
        char tb[64];
        int ti = 0;
        while (n->title[ti] && ti < max_chars && ti < 62) { tb[ti] = n->title[ti]; ti++; }
        tb[ti] = 0;
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           tx, y + hs_sy(10), tb, g_shell.colors.window_fg, hs_s(12));
        max_chars = (w - hs_sx(52) - hs_sx(12)) / hs_s(6);
        ti = 0;
        while (n->body[ti] && ti < max_chars && ti < 62) { tb[ti] = n->body[ti]; ti++; }
        tb[ti] = 0;
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           tx, y + hs_sy(30), tb, g_shell.colors.panel_fg, hs_s(10));

        /* 时间戳 (本地 RTC 时间), 卡片右上角 */
        {
            rtc64_local_time_t lt;
            rtc64_local_get_time(&lt);
            uint8_t th = lt.hour;
            uint8_t tm = lt.minute;
            char ts[8];
            ts[0] = '0' + th / 10; ts[1] = '0' + th % 10; ts[2] = ':';
            ts[3] = '0' + tm / 10; ts[4] = '0' + tm % 10; ts[5] = 0;
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               x + w - hs_sx(40), y + hs_sy(8), ts,
                               g_shell.colors.panel_fg, hs_s(9));
        }

        /* 到期进度条: 底部 2px, accent 剩余比例 (对齐 Clavis progressTrack) */
        if (n->timeout > 0 && life > 0) {
            int track_w = w - hs_sx(16);
            int remain = (int)((life - age) * track_w / life);
            hs_fill_rounded_rect(x + hs_sx(8), y + h - hs_sy(5), track_w,
                                    hs_sy(2), hs_s(1), g_shell.colors.border);
            if (remain > hs_sx(2))
                hs_fill_rounded_rect(x + hs_sx(8), y + h - hs_sy(5), remain,
                                        hs_sy(2), hs_s(1), g_shell.colors.accent);
        }

        popup_count++;
    }

    /* 渲染通知中心（如果可见） */
    if (g_shell.notifications.visible) {
        int cw = 320;
        int ch = 400;
        int cx = g_shell.screen_width - cw - 8;
        int cy = HS_PANEL_HEIGHT + 8;

        hs_fill_rect(cx, cy, cw, ch, g_shell.colors.window_bg);
        hs_draw_rect(cx, cy, cw, ch, g_shell.colors.border);

        /* 标题栏 */
        hs_fill_rect(cx, cy, cw, 28, g_shell.colors.titlebar_bg);
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           cx + 8, cy + 6, "Notifications",
                           g_shell.colors.window_fg, 12);

        /* 通知列表 */
        int ny = cy + 36;
        for (int i = g_shell.notifications.count - 1; i >= 0; i--) {
            hs_notification_t *n = &g_shell.notifications.notifications[i];
            if (!n->visible) continue;
            if (ny + 50 > cy + ch) break;

            hs_fill_rect(cx + 4, ny, cw - 8, 46, g_shell.colors.panel_bg);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               cx + 10, ny + 4, n->title,
                               g_shell.colors.window_fg, 11);
            font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                               cx + 10, ny + 20, n->body,
                               g_shell.colors.panel_fg, 9);
            ny += 50;
        }
    }
}

void hs_notification_toggle_center(void)
{
    g_shell.notifications.visible = !g_shell.notifications.visible;
}

void hs_notification_dismiss(int id)
{
    for (int i = 0; i < g_shell.notifications.count; i++) {
        if (g_shell.notifications.notifications[i].id == id) {
            g_shell.notifications.notifications[i].visible = 0;
            return;
        }
    }
}

void hs_notification_clear_all(void)
{
    for (int i = 0; i < HS_MAX_NOTIFICATIONS; i++) {
        g_shell.notifications.notifications[i].visible = 0;
    }
    g_shell.notifications.count = 0;
}

/* ============================================================================
 * 媒体控制
 * ========================================================================== */

void hs_media_init(void)
{
    g_shell.media.playing = 0;
    g_shell.media.volume = 75;
    g_shell.media.position = 0;
    g_shell.media.duration = 0;
    g_shell.media.title[0] = 0;
    g_shell.media.artist[0] = 0;
}

void hs_media_render(int x, int y)
{
    void *fb = hs_get_framebuffer();
    int btn_w = 20;
    int cur_x = x;

    /* 上一首 */
    hs_fill_rect(cur_x, y + 4, btn_w, HS_PANEL_HEIGHT - 8, g_shell.colors.panel_bg);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       cur_x + 4, y + 6, "|<", g_shell.colors.panel_fg, 10);
    cur_x += btn_w + 2;

    /* 播放/暂停 */
    hs_fill_rect(cur_x, y + 4, btn_w, HS_PANEL_HEIGHT - 8,
                    g_shell.media.playing ? g_shell.colors.accent : g_shell.colors.panel_bg);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       cur_x + 4, y + 6,
                       g_shell.media.playing ? "||" : ">",
                       g_shell.colors.panel_fg, 10);
    cur_x += btn_w + 2;

    /* 下一首 */
    hs_fill_rect(cur_x, y + 4, btn_w, HS_PANEL_HEIGHT - 8, g_shell.colors.panel_bg);
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       cur_x + 4, y + 6, ">|", g_shell.colors.panel_fg, 10);
}

void hs_media_play_pause(void)
{
    g_shell.media.playing = !g_shell.media.playing;
}

void hs_media_next(void)
{
    g_shell.media.position = 0;
}

void hs_media_prev(void)
{
    g_shell.media.position = 0;
}

void hs_media_set_volume(int vol)
{
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    g_shell.media.volume = vol;
    g_shell.status.volume = vol;
}

/* ============================================================================
 * 系统状态小部件
 * ========================================================================== */

#ifdef __x86_64__
/* 把固件声明 + M2 读数映射进 UI 状态。
 * 顺序：ACPI 拿不到 -> UNKNOWN；没有 PNP0C0A -> ABSENT；
 *       _STA 明确 present=0 -> ABSENT；有设备但读数不可信 -> DECLARED；
 *       只有通过可信门槛才进 VALID（百分比/充电态才允许上屏）。 */
static void hs_battery_apply_firmware(void)
{
    const fi_info_t *fi;
    acpi_batt_sample_t sample;
    int old_state = g_shell.status.battery_state;
    int old_pct = g_shell.status.battery_percent;
    int old_chg = g_shell.status.battery_charging;
    int old_ac = g_shell.status.ac_present * 4 + g_shell.status.ac_known * 2 + g_shell.status.ac_online;
    int old_health = g_shell.status.battery_health;
    int old_min = g_shell.status.battery_minutes;
    int old_min_full = g_shell.status.battery_minutes_full;
    int rc;

    memset(&sample, 0, sizeof(sample));
    fi_init();
    fi = fi_get();

    if (fi->battery == FI_BAT_UNKNOWN) {
        g_shell.status.battery_state = HS_BATTERY_UNKNOWN;
        g_shell.status.battery_percent = 0;
        g_shell.status.battery_charging = 0;
        g_shell.status.battery_health = -1;
        g_shell.status.battery_minutes = -1;
        g_shell.status.battery_minutes_full = -1;
        g_shell.status.ac_present = 0;
        g_shell.status.ac_known = 0;
        g_shell.status.ac_online = 0;
    } else if (fi->battery == FI_BAT_ABSENT) {
        g_shell.status.battery_state = HS_BATTERY_ABSENT;
        g_shell.status.battery_percent = 0;
        g_shell.status.battery_charging = 0;
        g_shell.status.battery_health = -1;
        g_shell.status.battery_minutes = -1;
        g_shell.status.battery_minutes_full = -1;
        g_shell.status.ac_present = 0;
        g_shell.status.ac_known = 0;
        g_shell.status.ac_online = 0;
    } else {
        rc = acpi_battery_poll(&sample);
        g_shell.status.ac_present = sample.ac_present;
        g_shell.status.ac_known = sample.ac_known;
        g_shell.status.ac_online = sample.ac_online;
        if (rc == 0 && sample.present) {
            g_shell.status.battery_state = HS_BATTERY_VALID;
            g_shell.status.battery_percent = sample.percent;
            g_shell.status.battery_charging = sample.charging ? 1 : 0;
            g_shell.status.battery_health = sample.health;
            g_shell.status.battery_minutes = sample.minutes;
            g_shell.status.battery_minutes_full = sample.minutes_full;
        } else if (rc == 1) {
            g_shell.status.battery_state = HS_BATTERY_ABSENT;
            g_shell.status.battery_percent = 0;
            g_shell.status.battery_charging = 0;
            g_shell.status.battery_health = -1;
            g_shell.status.battery_minutes = -1;
            g_shell.status.battery_minutes_full = -1;
        } else {
            g_shell.status.battery_state = HS_BATTERY_DECLARED;
            g_shell.status.battery_percent = 0;
            g_shell.status.battery_charging = 0;
            g_shell.status.battery_health = -1;
            g_shell.status.battery_minutes = -1;
            g_shell.status.battery_minutes_full = -1;
        }
    }

    if (old_state != g_shell.status.battery_state ||
        old_pct != g_shell.status.battery_percent ||
        old_chg != g_shell.status.battery_charging ||
        old_health != g_shell.status.battery_health ||
        old_min != g_shell.status.battery_minutes ||
        old_min_full != g_shell.status.battery_minutes_full ||
        old_ac != g_shell.status.ac_present * 4 + g_shell.status.ac_known * 2 + g_shell.status.ac_online) {
        /* 顶栏填充与电池面板都靠整屏重绘收敛；变化频率约 2s，可接受。 */
        g_content_dirty = 1;
    }
}
#endif

void hs_status_init(void)
{
    g_shell.status.volume = 75;
    g_shell.status.brightness = 80;
    g_shell.status.battery_state = HS_BATTERY_ABSENT;
    g_shell.status.battery_percent = 0;
    g_shell.status.battery_charging = 0;
    g_shell.status.battery_health = -1;
    g_shell.status.battery_minutes = -1;
    g_shell.status.battery_minutes_full = -1;
    g_shell.status.ac_present = 0;
    g_shell.status.ac_known = 0;
    g_shell.status.ac_online = 0;
    g_shell.status.network_connected = 1;
    str_cpy(g_shell.status.network_type, "ethernet");
    g_shell.status.cpu_usage = 0;
    g_shell.status.mem_usage = 0;

    /* 固件层只回答“有没有电池设备声明”，M2 才尝试读 _STA/_BST/_BIF。
     * 任何一步读不到都停在 DECLARED，不伪造电量；QEMU 默认应是 ABSENT。 */
#ifdef __x86_64__
    fi_init();              /* 先让 firmware_info 收齐 DSDT/SSDT 指针 */
    acpi_battery_init();    /* 再建 AML 命名空间 */
    hs_battery_apply_firmware();
#else
    /* 32 位暂无 ACPI 电池声明探测；保持 ABSENT，不再写死“台式机无电池”以外的假数值。 */
    g_shell.status.battery_state = HS_BATTERY_ABSENT;
#endif
}

void hs_status_update(void)
{
    /* V0.13.39: 从实际系统获取状态 (CPU调度统计 + 物理内存统计) */
    extern int process64_cpu_usage(void);
    extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
    uint64_t tp = 0, up = 0, fp = 0;
    pmm64_get_stats(&tp, &up, &fp);
    if (tp > 0) g_shell.status.mem_usage = (int)(up * 100 / tp);
    else g_shell.status.mem_usage = 0;
    g_shell.status.cpu_usage = process64_cpu_usage();
    /* 固件声明探测是启动期一次性的；后续 M2 才接 _BIX/_BST 动态刷新。 */
#ifdef __x86_64__
    /* M2: 每 4 次状态采样（约 2s）读一次 ACPI 电池；只有真读到才进 VALID。 */
    {
        static int batt_tick = 0;
        if ((batt_tick++ & 3) == 0) hs_battery_apply_firmware();
    }
#else
    g_shell.status.battery_state = HS_BATTERY_ABSENT;
#endif
    if (g_shell.status.battery_state != HS_BATTERY_VALID) {
        g_shell.status.battery_percent = 0;
        g_shell.status.battery_charging = 0;
        g_shell.status.battery_health = -1;
        g_shell.status.battery_minutes = -1;
        g_shell.status.battery_minutes_full = -1;
    }
    /* 每次状态采样后自洽: 电池没了就把展开面板收掉(否则会留一张指向
     * 不存在电池的浮层)。面板只挂在电池图标上, ABSENT 时图标本来就不画。 */
    if (g_shell.status.battery_state == HS_BATTERY_ABSENT && g_battery_panel_open) {
        g_battery_panel_open = 0;
        g_content_dirty = 1;
    }
    /* V0.13.39: 托盘网络图标真实链路状态 (e1000 STATUS bit1) */
    extern int e1000_link_status(void);
    extern int dhcp64_is_bound(void);
    int link = e1000_link_status();
    int bound = dhcp64_is_bound();
    g_shell.status.network_connected = (link && bound) ? 1 : 0;
}

void hs_volume_render(int x, int y, int width)
{
    void *fb = hs_get_framebuffer();

    /* 音量图标 */
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y + 6, "V:", g_shell.colors.panel_fg, 10);

    /* 音量条 */
    int bar_x = x + 16;
    int bar_w = width - 20;
    int bar_h = 6;
    int bar_y = y + (HS_PANEL_HEIGHT - bar_h) / 2;

    hs_fill_rect(bar_x, bar_y, bar_w, bar_h, g_shell.colors.border);
    int fill_w = (bar_w * g_shell.status.volume) / 100;
    hs_fill_rect(bar_x, bar_y, fill_w, bar_h, g_shell.colors.accent);
}

void hs_brightness_render(int x, int y, int width)
{
    void *fb = hs_get_framebuffer();

    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x, y + 6, "B:", g_shell.colors.panel_fg, 10);

    int bar_x = x + 16;
    int bar_w = width - 20;
    int bar_h = 6;
    int bar_y = y + (HS_PANEL_HEIGHT - bar_h) / 2;

    hs_fill_rect(bar_x, bar_y, bar_w, bar_h, g_shell.colors.border);
    int fill_w = (bar_w * g_shell.status.brightness) / 100;
    hs_fill_rect(bar_x, bar_y, fill_w, bar_h, 0xFFCC00);
}

void hs_battery_render(int x, int y)
{
    if (g_shell.status.battery_state == HS_BATTERY_ABSENT) return;

    void *fb = hs_get_framebuffer();
    char buf[16];

    /* 电池图标 */
    int bat_w = 24;
    int bat_h = 12;
    int bat_y = y + (HS_PANEL_HEIGHT - bat_h) / 2;

    hs_draw_rect(x, bat_y, bat_w, bat_h, g_shell.colors.panel_fg);
    hs_fill_rect(x + bat_w, bat_y + 3, 2, 6, g_shell.colors.panel_fg);

    if (g_shell.status.battery_state != HS_BATTERY_VALID) {
        /* 有声明但还没读到可信电量：只显示轮廓 + "--"，绝不回退 100%。 */
        buf[0] = '-'; buf[1] = '-'; buf[2] = 0;
    } else {
        /* 电量填充 */
        int fill_w = ((bat_w - 2) * g_shell.status.battery_percent) / 100;
        uint32_t color = g_shell.status.battery_percent > 20 ?
                         0x4CAF50 : 0xF44336;
        hs_fill_rect(x + 1, bat_y + 1, fill_w, bat_h - 2, color);

        /* 百分比文字 */
        int n = g_shell.status.battery_percent, i = 0;
        if (n == 0) buf[i++] = '0';
        while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
        buf[i++] = '%';
        buf[i] = 0;
        int len = i;
        for (int j = 0; j < len / 2; j++) {
            char t = buf[j]; buf[j] = buf[len-1-j]; buf[len-1-j] = t;
        }
    }
    font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                       x + bat_w + 4, y + 6, buf, g_shell.colors.panel_fg, 10);
}

void hs_network_render(int x, int y)
{
    void *fb = hs_get_framebuffer();

    if (g_shell.status.network_connected) {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           x, y + 6, "[NET]", g_shell.colors.accent, 10);
    } else {
        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           x, y + 6, "[---]", 0xF44336, 10);
    }
}

void hs_tasklist_render(int x, int y, int width)
{
    void *fb = hs_get_framebuffer();
    int cur_x = x;
    int btn_h = HS_PANEL_HEIGHT - 4;

    /* 显示当前工作区的窗口 */
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (!w->visible || w->workspace != g_shell.current_workspace) continue;
        if (w->type != HS_WINDOW_FLOATING) continue;

        int btn_w = 100;
        if (cur_x + btn_w > x + width) break;

        uint32_t bg = w->focus ? g_shell.colors.accent : g_shell.colors.panel_bg;
        hs_fill_rect(cur_x, y + 2, btn_w, btn_h, bg);

        font64_draw_string(fb, g_shell.screen_width, g_shell.screen_height,
                           cur_x + 4, y + 6, hs_app_display_name(w->title),
                           g_shell.colors.panel_fg, 10);

        cur_x += btn_w + 2;
    }
}

void hs_status_render_all(int panel_y)
{
    int right_x = g_shell.screen_width - 8;

    /* 从右到左渲染 */
    hs_network_render(right_x - 50, panel_y);
    right_x -= 56;

    if (g_shell.status.battery_state != HS_BATTERY_ABSENT) {
        hs_battery_render(right_x - 60, panel_y);
        right_x -= 66;
    }

    hs_volume_render(right_x - 80, panel_y, 70);
    right_x -= 86;

    hs_media_render(right_x - 70, panel_y);
}

/* ============================================================================
 * P2: 布局管理
 * ========================================================================== */

void hs_layout_set(hs_layout_mode_t mode)
{
    g_shell.workspaces[g_shell.current_workspace].layout = mode;
    hs_layout_apply();
    if (mode == HS_LAYOUT_COLUMNS)
        hs_columns_ensure_visible(hs_window_get_focused());
}

hs_layout_mode_t hs_layout_get(void)
{
    return g_shell.workspaces[g_shell.current_workspace].layout;
}

void hs_layout_cycle(void)
{
    hs_layout_mode_t current = hs_layout_get();
    hs_layout_mode_t next = (current + 1) % (HS_LAYOUT_COLUMNS + 1);
    hs_layout_set(next);
}

void hs_layout_apply(void)
{
    hs_layout_mode_t mode = hs_layout_get();

    switch (mode) {
        case HS_LAYOUT_COLUMNS:
            hs_layout_columns();
            break;
        case HS_LAYOUT_TILE:
            hs_layout_tile();
            break;
        case HS_LAYOUT_BSP:
            hs_layout_bsp();
            break;
        case HS_LAYOUT_SINGLE:
            hs_layout_single();
            break;
        case HS_LAYOUT_FLOATING:
        case HS_LAYOUT_TAB:
        default:
            /* 浮动和标签布局不自动排列 */
            break;
    }
}

/* 工作区可用区: 顶栏实际底边 + 8px 间隙, 底部为 Dock 留白。
 * 旧代码用固定 HS_PANEL_HEIGHT=28, 150% 下窗口会压住顶栏。 */
static int hs_work_top(void)
{
    return hs_sy(8) + hs_sy(g_shell.ui.bar_height) + hs_sy(8);
}
static int hs_work_bottom(void)
{
    return hs_sy(88);
}

void hs_layout_tile(void)
{
    int visible = 0;
    int indices[HS_MAX_WINDOWS];

    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type == HS_WINDOW_FLOATING &&
            w->workspace == g_shell.current_workspace &&
            w->visible && w->state != HS_WINDOW_STATE_MAXIMIZED) {
            indices[visible++] = i;
        }
    }

    int top = hs_work_top();
    int bottom = hs_work_bottom();
    int avail_h = g_shell.screen_height - top - bottom;
    int avail_y = top;

    if (visible == 0) return;

    if (visible == 1) {
        hs_window_t *w = &g_wm.windows[indices[0]];
        w->x = 0; w->y = avail_y;
        w->width = g_shell.screen_width;
        w->height = avail_h;
    } else {
        /* 主窗口 + 堆叠窗口 */
        int main_w = g_shell.screen_width * 2 / 3;
        int stack_w = g_shell.screen_width - main_w;
        int stack_h = avail_h / (visible - 1);

        /* 主窗口 */
        hs_window_t *w = &g_wm.windows[indices[0]];
        w->x = 0; w->y = avail_y;
        w->width = main_w; w->height = avail_h;

        /* 堆叠窗口 */
        for (int i = 1; i < visible; i++) {
            w = &g_wm.windows[indices[i]];
            w->x = main_w;
            w->y = avail_y + (i - 1) * stack_h;
            w->width = stack_w;
            w->height = stack_h;
        }
    }
}

void hs_layout_bsp(void)
{
    /* BSP二分布局 */
    int visible = 0;
    int indices[HS_MAX_WINDOWS];

    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type == HS_WINDOW_FLOATING &&
            w->workspace == g_shell.current_workspace &&
            w->visible) {
            indices[visible++] = i;
        }
    }

    if (visible == 0) return;

    int x = 0, y = hs_work_top();
    int w = g_shell.screen_width;
    int h = g_shell.screen_height - hs_work_top() - hs_work_bottom();

    /* 简单二分：偶数水平分，奇数垂直分 */
    for (int i = 0; i < visible; i++) {
        hs_window_t *win = &g_wm.windows[indices[i]];
        if (i == visible - 1) {
            win->x = x; win->y = y;
            win->width = w; win->height = h;
        } else {
            if (i % 2 == 0) {
                /* 水平分 */
                win->x = x; win->y = y;
                win->width = w / 2; win->height = h;
                x += w / 2; w = w - w / 2;
            } else {
                /* 垂直分 */
                win->x = x; win->y = y;
                win->width = w; win->height = h / 2;
                y += h / 2; h = h - h / 2;
            }
        }
    }
}

void hs_layout_single(void)
{
    /* 单窗布局：只显示聚焦窗口 */
    hs_window_t *focused = hs_window_get_focused();

    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type != HS_WINDOW_FLOATING) continue;
        if (w->workspace != g_shell.current_workspace) continue;

        if (w == focused || !focused) {
            w->x = 0;
            w->y = hs_work_top();
            w->width = g_shell.screen_width;
            w->height = g_shell.screen_height - hs_work_top() - hs_work_bottom();
            w->visible = 1;
        } else {
            w->visible = 0;
        }
    }
}

/* ============================================================================
 * niri 式横向滚动列 (HS_LAYOUT_COLUMNS)
 *
 * 每个可见浮动窗口一列, 列宽 3/5 屏、列间距 8、列顺序按窗口 id(创建顺序)。
 * 所有列排成一条长条, 通过每工作区独立的 scroll 偏移横向移动; 焦点窗口
 * 自动滚进视口。滚轮在顶栏/桌面空白处横向滚, F9 切回平铺。
 * 这不是"把窗口缩小排一排"的假布局: 列可以滚出屏幕, 焦点会让列吸附回视口。
 * ========================================================================== */
static int hs_columns_collect(int *indices)
{
    int n = 0;
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type != HS_WINDOW_FLOATING) continue;
        if (!w->visible || w->workspace != g_shell.current_workspace) continue;
        if (w->state == HS_WINDOW_STATE_MAXIMIZED) continue;
        indices[n++] = i;
    }
    return n;
}

static void hs_columns_metrics(int n, int *col_w, int *gap, int *margin,
                               int *top, int *height)
{
    *col_w = g_shell.screen_width * 3 / 5;
    if (*col_w < hs_sx(320)) *col_w = hs_sx(320);
    *gap = hs_s(8);
    *margin = hs_s(8);
    *top = hs_sy(52);
    *height = g_shell.screen_height - *top - hs_sy(88);
    if (*height < hs_sy(240)) *height = hs_sy(240);
    (void)n;
}

static int hs_columns_max_scroll(void)
{
    int n = hs_columns_collect((int[HS_MAX_WINDOWS]){0});
    if (n <= 0) return 0;
    int col_w, gap, margin, top, height;
    hs_columns_metrics(n, &col_w, &gap, &margin, &top, &height);
    int total = margin * 2 + n * col_w + (n - 1) * gap;
    int max = total - g_shell.screen_width;
    return max > 0 ? max : 0;
}

/* 焦点窗口所在的列必须完整可见; 必要时只改目标, 由 tick 平滑滚动。 */
static void hs_columns_ensure_visible(hs_window_t *w)
{
    if (!w) return;
    if (g_shell.workspaces[g_shell.current_workspace].layout != HS_LAYOUT_COLUMNS) return;
    int indices[HS_MAX_WINDOWS];
    int n = hs_columns_collect(indices);
    int idx = -1;
    for (int i = 0; i < n; i++) {
        if (&g_wm.windows[indices[i]] == w) { idx = i; break; }
    }
    if (idx < 0) return;
    int col_w, gap, margin, top, height;
    hs_columns_metrics(n, &col_w, &gap, &margin, &top, &height);
    int ws = g_shell.current_workspace;
    int left = margin + idx * (col_w + gap);
    int right = left + col_w;
    int maxs = hs_columns_max_scroll();
    int target = g_col_scroll_target[ws];
    if (left < target) target = left;
    if (right > target + g_shell.screen_width) target = right - g_shell.screen_width;
    if (target < 0) target = 0;
    if (target > maxs) target = maxs;
    g_col_scroll_target[ws] = target;
}

/* 手动横滚后把键盘焦点交给当前视口中心那一列, 避免焦点留在屏幕外。 */
static void hs_columns_focus_center(void)
{
    int indices[HS_MAX_WINDOWS];
    int n = hs_columns_collect(indices);
    if (n <= 0) return;
    int ws = g_shell.current_workspace;
    int col_w, gap, margin, top, height;
    hs_columns_metrics(n, &col_w, &gap, &margin, &top, &height);
    int center = g_col_scroll_target[ws] + g_shell.screen_width / 2;
    int best = 0, best_d = 0x7fffffff;
    for (int i = 0; i < n; i++) {
        int mid = margin + i * (col_w + gap) + col_w / 2;
        int d = mid > center ? mid - center : center - mid;
        if (d < best_d) { best_d = d; best = i; }
    }
    hs_window_t *w = &g_wm.windows[indices[best]];
    if (!w->focus) hs_window_focus(w);
}

/* 列布局内循环焦点: F10 顺序切到下一列, 并让目标列滚动进视口。 */
static void hs_columns_cycle_focus(int dir)
{
    if (g_shell.workspaces[g_shell.current_workspace].layout != HS_LAYOUT_COLUMNS) return;
    int indices[HS_MAX_WINDOWS];
    int n = hs_columns_collect(indices);
    if (n <= 0) return;
    hs_window_t *focused = hs_window_get_focused();
    int cur = 0;
    for (int i = 0; i < n; i++)
        if (&g_wm.windows[indices[i]] == focused) { cur = i; break; }
    int next = (cur + (dir > 0 ? 1 : n - 1)) % n;
    hs_window_focus(&g_wm.windows[indices[next]]);
    g_content_dirty = 1;
    vga_printf("[WM] columns focus %d/%d\n", next + 1, n);
}

void hs_columns_scroll(int dir)
{
    int ws = g_shell.current_workspace;
    int maxs = hs_columns_max_scroll();
    if (maxs <= 0) return;
    int step = g_shell.screen_width / 5;
    int target = g_col_scroll_target[ws] + (dir > 0 ? step : -step);
    if (target < 0) target = 0;
    if (target > maxs) target = maxs;
    g_col_scroll_target[ws] = target;
    hs_columns_focus_center();
    g_content_dirty = 1;
    vga_printf("[WM] columns scroll target=%d/%d\n", target, maxs);
}

/* 返回 1 表示这一帧还在滚, 调用方需重排并重绘。 */
static int hs_columns_tick(void)
{
    int ws = g_shell.current_workspace;
    int maxs = hs_columns_max_scroll();
    if (g_col_scroll_target[ws] > maxs) g_col_scroll_target[ws] = maxs;
    if (g_col_scroll_target[ws] < 0) g_col_scroll_target[ws] = 0;
    if (g_col_scroll[ws] == g_col_scroll_target[ws]) return 0;
    int step = g_shell.screen_width / 20;
    if (step < 8) step = 8;
    if (g_col_scroll[ws] < g_col_scroll_target[ws]) {
        g_col_scroll[ws] += step;
        if (g_col_scroll[ws] > g_col_scroll_target[ws]) g_col_scroll[ws] = g_col_scroll_target[ws];
    } else {
        g_col_scroll[ws] -= step;
        if (g_col_scroll[ws] < g_col_scroll_target[ws]) g_col_scroll[ws] = g_col_scroll_target[ws];
    }
    g_content_dirty = 1;
    return 1;
}

void hs_layout_columns(void)
{
    int indices[HS_MAX_WINDOWS];
    int n = hs_columns_collect(indices);
    if (n <= 0) return;

    int ws = g_shell.current_workspace;
    int col_w, gap, margin, top, height;
    hs_columns_metrics(n, &col_w, &gap, &margin, &top, &height);

    int maxs = hs_columns_max_scroll();
    if (g_col_scroll[ws] > maxs) g_col_scroll[ws] = maxs;
    if (g_col_scroll[ws] < 0) g_col_scroll[ws] = 0;

    for (int i = 0; i < n; i++) {
        hs_window_t *w = &g_wm.windows[indices[i]];
        w->x = margin + i * (col_w + gap) - g_col_scroll[ws];
        w->y = top;
        w->width = col_w;
        w->height = height;
        w->state = HS_WINDOW_STATE_NORMAL;
        w->content_dirty = 1;
    }

}

/* ============================================================================
 * P2: 窗口拖动
 * ========================================================================== */

void hs_window_drag_start(int x, int y)
{
    hs_window_t *win = hs_window_at(x, y);
    if (!win || win->type != HS_WINDOW_FLOATING) return;
    if (win->state == HS_WINDOW_STATE_MAXIMIZED) return;

    g_drag_window = win;
    g_drag_offset_x = x - win->x;
    g_drag_offset_y = y - win->y;
    g_dragging = 1;
    hs_window_focus(win);

    /* 拖动期间不再画投影，但开始拖动这一帧必须把原来已经画在屏幕上的
     * 投影擦掉，否则会留一圈旧阴影。这里按旧的 96px 投影范围补一次大脏区；
     * 后续移动只补窗口本体附近的窄边，避免每帧都重铺一大圈壁纸。 */
    int spad = hs_s(96);
    hs_dirty_add(win->x - spad, win->y - spad,
                 win->width + spad * 2, win->height + spad * 2);
}

void hs_window_drag_move(int x, int y)
{
    if (!g_dragging || !g_drag_window) return;

    int new_x = x - g_drag_offset_x;
    int new_y = y - g_drag_offset_y;

    /* 边界限制 */
    if (new_x < 0) new_x = 0;
    if (new_y < HS_PANEL_HEIGHT) new_y = HS_PANEL_HEIGHT;
    if (new_x + g_drag_window->width > g_shell.screen_width)
        new_x = g_shell.screen_width - g_drag_window->width;
    if (new_y + g_drag_window->height > g_shell.screen_height - HS_PANEL_HEIGHT)
        new_y = g_shell.screen_height - HS_PANEL_HEIGHT - g_drag_window->height;

    if (new_x != g_drag_window->x || new_y != g_drag_window->y) {
        /* P0 脏区: 旧位置 ∪ 新位置, 两处都要重铺(旧处恢复壁纸, 新处画窗口)。
         * 拖动中不画投影/高光，8px 足够盖住圆角与边框；旧的 96px 会让
         * 单矩形并集扩到窗口四周近 200px，单核 TCG 下每帧多铺一大圈壁纸。 */
        int pad = hs_s(8);
        hs_dirty_add(g_drag_window->x - pad, g_drag_window->y - pad,
                     g_drag_window->width + pad * 2, g_drag_window->height + pad * 2);
        hs_dirty_add(new_x - pad, new_y - pad,
                     g_drag_window->width + pad * 2, g_drag_window->height + pad * 2);
    }
    g_drag_window->x = new_x;
    g_drag_window->y = new_y;
}

void hs_window_drag_end(void)
{
    /* 松手后投影要回来：按最终位置补一次大脏区，重新走带投影的渲染。 */
    if (g_drag_window) {
        int pad = hs_s(96);
        hs_dirty_add(g_drag_window->x - pad, g_drag_window->y - pad,
                     g_drag_window->width + pad * 2, g_drag_window->height + pad * 2);
    }
    g_dragging = 0;
    g_drag_window = NULL;
}

int hs_window_is_dragging(void)
{
    return g_dragging;
}

/* ============================================================================
 * OBS-02: 窗口边缘缩放
 *
 * 以前 only drag: 浮动窗口类型注释写着"可拖动/缩放", 但没有任何 resize 入口,
 * 边缘也不显示 resize 光标。这里补最小闭环: 左/右/上/下四边 + 四角,
 * 拖拽时只改窗口几何, 内容 surface 按新尺寸重建。
 * ========================================================================== */
static void hs_window_resize_begin_at(hs_window_t *w, int x, int y, int edges)
{
    if (!w || !edges) return;
    hs_window_focus(w);
    g_resize_window = w;
    g_resize_edges = edges;
    g_resizing = 1;
    g_resize_start_x = x;
    g_resize_start_y = y;
    g_resize_start_wx = w->x;
    g_resize_start_wy = w->y;
    g_resize_start_w = w->width;
    g_resize_start_h = w->height;
    vga_printf("[RESIZE] begin win=%d edges=%d at %d,%d size=%dx%d\n",
               w->id, edges, x, y, w->width, w->height);
}

static void hs_window_resize_move(int x, int y)
{
    if (!g_resizing || !g_resize_window) return;
    hs_window_t *w = g_resize_window;
    int minw = (w->min_width > 0) ? w->min_width : hs_sx(320);
    int minh = (w->min_height > 0) ? w->min_height : hs_sy(200);
    if (minw < 120) minw = 120;
    if (minh < 90) minh = 90;

    int nx = g_resize_start_wx, ny = g_resize_start_wy;
    int nw = g_resize_start_w, nh = g_resize_start_h;
    if (g_resize_edges & 1) {          /* 左 */
        nx = g_resize_start_wx + (x - g_resize_start_x);
        nw = g_resize_start_w - (x - g_resize_start_x);
        if (nw < minw) { nx = g_resize_start_wx + g_resize_start_w - minw; nw = minw; }
    } else if (g_resize_edges & 2) {   /* 右 */
        nw = g_resize_start_w + (x - g_resize_start_x);
        if (nw < minw) nw = minw;
    }
    if (g_resize_edges & 4) {          /* 上 */
        ny = g_resize_start_wy + (y - g_resize_start_y);
        nh = g_resize_start_h - (y - g_resize_start_y);
        if (nh < minh) { ny = g_resize_start_wy + g_resize_start_h - minh; nh = minh; }
    } else if (g_resize_edges & 8) {   /* 下 */
        nh = g_resize_start_h + (y - g_resize_start_y);
        if (nh < minh) nh = minh;
    }

    /* 屏幕边界: 先夹窗口原点, 再夹尺寸。 */
    if (nx < 0) { nw += nx; nx = 0; }
    if (ny < HS_PANEL_HEIGHT) { nh += ny - HS_PANEL_HEIGHT; ny = HS_PANEL_HEIGHT; }
    if (nx + nw > g_shell.screen_width) nw = g_shell.screen_width - nx;
    if (ny + nh > g_shell.screen_height - HS_PANEL_HEIGHT)
        nh = g_shell.screen_height - HS_PANEL_HEIGHT - ny;
    if (nw < minw) nw = minw;
    if (nh < minh) nh = minh;

    if (nx == w->x && ny == w->y && nw == w->width && nh == w->height) return;

    int pad = hs_s(96);
    hs_dirty_add(w->x - pad, w->y - pad, w->width + pad * 2, w->height + pad * 2);
    hs_dirty_add(nx - pad, ny - pad, nw + pad * 2, nh + pad * 2);
    w->x = nx; w->y = ny;
    hs_window_resize(w, nw, nh);
}

static void hs_window_resize_end(void)
{
    if (g_resizing)
        vga_printf("[RESIZE] end win=%d size=%dx%d\n",
                   g_resize_window ? g_resize_window->id : -1,
                   g_resize_window ? g_resize_window->width : 0,
                   g_resize_window ? g_resize_window->height : 0);
    g_resizing = 0;
    g_resize_window = NULL;
    g_resize_edges = 0;
}

/* ============================================================================
 * P2: 窗口规则
 * ========================================================================== */

#define HS_MAX_RULES 16
static hs_window_rule_t g_rules[HS_MAX_RULES];
static int g_rule_count = 0;

void hs_window_rule_init(void)
{
    g_rule_count = 0;
    /* 默认规则 */
    hs_window_rule_add("Terminal", HS_LAYOUT_TILE, -1, 0);
    hs_window_rule_add("Browser", HS_LAYOUT_TILE, -1, 0);
    hs_window_rule_add("Settings", HS_LAYOUT_FLOATING, -1, 1);
}

int hs_window_rule_add(const char *app, hs_layout_mode_t layout,
                       int workspace, int floating)
{
    if (g_rule_count >= HS_MAX_RULES) return -1;

    hs_window_rule_t *rule = &g_rules[g_rule_count];
    int i = 0;
    while (app && app[i] && i < 31) { rule->app_name[i] = app[i]; i++; }
    rule->app_name[i] = 0;
    rule->layout = layout;
    rule->workspace = workspace;
    rule->floating = floating;

    return g_rule_count++;
}

void hs_window_rule_apply(hs_window_t *win)
{
    if (!win) return;

    for (int i = 0; i < g_rule_count; i++) {
        if (str_cmp(g_rules[i].app_name, win->title) == 0) {
            if (g_rules[i].workspace >= 0) {
                win->workspace = g_rules[i].workspace;
            }
            if (g_rules[i].floating) {
                /* 浮动窗口不参与平铺 */
            }
            return;
        }
    }
}

/* ============================================================================
 * P2: 工作区完善
 * ========================================================================== */

void hs_workspace_set_name(int ws, const char *name)
{
    if (ws < 0 || ws >= HS_MAX_WORKSPACES) return;
    int i = 0;
    while (name && name[i] && i < 15) {
        g_shell.workspaces[ws].name[i] = name[i];
        i++;
    }
    g_shell.workspaces[ws].name[i] = 0;
}

void hs_workspace_move_window(hs_window_t *win, int ws)
{
    if (!win || ws < 0 || ws >= HS_MAX_WORKSPACES) return;
    win->workspace = ws;
    hs_layout_apply();
}

void hs_workspace_send_to_next(void)
{
    hs_window_t *focused = hs_window_get_focused();
    if (!focused) return;
    int next = (g_shell.current_workspace + 1) % HS_MAX_WORKSPACES;
    hs_workspace_move_window(focused, next);
}

void hs_workspace_send_to_prev(void)
{
    hs_window_t *focused = hs_window_get_focused();
    if (!focused) return;
    int prev = (g_shell.current_workspace - 1 + HS_MAX_WORKSPACES) % HS_MAX_WORKSPACES;
    hs_workspace_move_window(focused, prev);
}

/* ============================================================================
 * V0.13.10: 缺失接口恢复 — 会话源码损坏后重建
 * 覆盖: 天气拉取/窗口切换器/焦点循环/锁屏/主题/工作区/显示桌面/滚轮/应用启动
 * ========================================================================== */

/* ---- 天气: 键查找与整数解析 (无 libc, 手写) ---- */
static int hs_find_key_from(const uint8_t *b, int len, const char *key, int start)
{
    int klen = 0;
    while (key[klen]) klen++;
    if (start < 0) start = 0;
    for (int i = start; i + klen < len; i++) {
        int ok = 1;
        for (int k = 0; k < klen; k++) {
            if (b[i + k] != (uint8_t)key[k]) { ok = 0; break; }
        }
        if (ok) return i + klen;
    }
    return -1;
}

static int hs_parse_int_at(const uint8_t *b, int pos, int len, int *out)
{
    while (pos < len && (b[pos] == ' ' || b[pos] == ':' || b[pos] == '"')) pos++;
    int v = 0, neg = 0, started = 0;
    if (pos < len && b[pos] == '-') { neg = 1; pos++; }
    while (pos < len && b[pos] >= '0' && b[pos] <= '9') {
        v = v * 10 + (b[pos] - '0');
        started = 1; pos++;
    }
    if (!started) return -1;
    *out = neg ? -v : v;
    return 0;
}

/* 整数转字符串 (无 sprintf) */
static void hs_itoa(int v, char *buf)
{
    int a = v < 0 ? -v : v;
    char tmp[12];
    int n = 0;
    do { tmp[n++] = '0' + (a % 10); a /= 10; } while (a);
    if (v < 0) tmp[n++] = '-';
    int s = 0, e = n - 1;
    while (s < e) { char c = tmp[s]; tmp[s] = tmp[e]; tmp[e] = c; s++; e--; }
    tmp[n] = 0;
    strcpy(buf, tmp);
}

/* 天气拉取: open-meteo 常德 (29.03N/111.69E) */
int hpdesk_fetch_weather(void)
{
    extern int http64_get(const char *url, uint8_t *response, int max_response);
    extern int http64_get_status(const uint8_t *response);
    extern int http64_get_body(const uint8_t *response, int response_len,
                               uint8_t *body, int max_body);
    static const char *url =
        "http://t.weather.itboy.net/api/weather/city/101250601";
    static uint8_t resp[8192];
    static uint8_t body[8192];
    /* V0.56.1: 失败要能让调用方知道(此前失败静默 return, 桌面只在第 60 帧试一次,
     * 网络没就绪就永久没有天气) */
    /* 天气是"拿不到就拉倒"的请求: 3 秒拿不到就放弃, 别把桌面主循环堵住 */
    extern int http64_get_timeout(const char *url, uint8_t *response, int max_response, int timeout_s);
    int rlen = http64_get_timeout(url, resp, sizeof(resp), 3);
    if (rlen < 0) return 0;
    int st = http64_get_status(resp);
    if (st < 200 || st >= 300) return 0;
    /* V0.57.0: 这里必须传"真实响应长度" rlen, 而不是缓冲区大小 sizeof(resp)。
     * 旧实现传 2048, 而实际响应只有 ~730 字节, get_body 于是算出
     * body_len = 2048 - body_start ≈ 1900, 再被 max_body 截到 1024 ——
     * 拷进 body 的后半截全是缓冲区里的旧垃圾, 返回长度也虚高,
     * 后续按长度扫描 JSON 自然解析不出 temperature/weathercode。 */
    int blen = http64_get_body(resp, rlen, body, sizeof(body));
    if (blen <= 0) return 0;

    /* 国内源 t.weather.itboy.net（又拍云 CDN，非 Cloudflare）：
     * 温度在 data.wendu（字符串 "9.3"），天气在 data.forecast[0].type（中文 "多云"）。
     * open-meteo 那套 temperature/weathercode 在本机链路上拿不到响应（见 BUG-59：
     * 服务器 ACK 了请求却不发数据），故换源并一并换掉解析口径。 */
    int t = -999;
    int tp = hs_find_key_from(body, blen, "\"wendu\":", 0);
    if (tp >= 0 && hs_parse_int_at(body, tp, blen, &t) == 0) hs_itoa(t, g_weather_temp);

    int wsp = hs_find_key_from(body, blen, "\"type\":", 0);
    if (wsp >= 0) {
        while (wsp < blen && (body[wsp] == ' ' || body[wsp] == ':' || body[wsp] == '"')) wsp++;
        int n = 0;
        while (wsp < blen && body[wsp] != '"' && n < 23) g_weather_desc[n++] = (char)body[wsp++];
        g_weather_desc[n] = 0;
    }
    g_weather_ok = 1;
    /* V0.57.0: 数据到手必须请重绘 —— 按需合成下不标脏, 桌面右下角组件会一直
     * 停在抓取前的 "-- / N/A" 占位(而 Weather 页因切页重绘能显示, 两处观感不一致)。 */
    hpdesk_mark_dirty();
    vga_puts("[WX] weather fetched temp="); vga_puts(g_weather_temp);
    vga_puts(" desc="); vga_puts(g_weather_desc); vga_puts("\n");
    return 1;
}

/* ---- 窗口切换器 (Alt+Tab, LRU 卡片) ---- */
static void hs_switcher_build(void)
{
    g_sw_count = 0;
    /* V0.13.16: 收集可见+最小化窗口(最小化也可恢复), 焦点窗口最前 */
    for (int i = 0; i < g_wm.window_count && g_sw_count < HS_MAX_WINDOWS; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type == HS_WINDOW_PANEL) continue;
        if (w->workspace != g_shell.current_workspace) continue;
        if (!w->visible && w->state != HS_WINDOW_STATE_MINIMIZED) continue;
        if (w->focus) g_sw_order[g_sw_count++] = i;
    }
    for (int i = 0; i < g_wm.window_count && g_sw_count < HS_MAX_WINDOWS; i++) {
        hs_window_t *w = &g_wm.windows[i];
        if (w->type == HS_WINDOW_PANEL) continue;
        if (w->workspace != g_shell.current_workspace) continue;
        if (!w->visible && w->state != HS_WINDOW_STATE_MINIMIZED) continue;
        if (!w->focus) g_sw_order[g_sw_count++] = i;
    }
    if (g_sw_count > 12) g_sw_count = 12;
}

int hpdesk_switcher_active(void) { return g_sw_active; }

void hpdesk_switcher_next(void)
{
    if (!g_sw_active) {
        hs_switcher_build();
        if (g_sw_count <= 0) return;
        g_sw_active = 1;
        g_sw_sel = 0;
    } else {
        if (g_sw_count <= 0) return;
        g_sw_sel = (g_sw_sel + 1) % g_sw_count;
    }
    int idx = g_sw_order[g_sw_sel];
    if (idx >= 0 && idx < g_wm.window_count) {
        /* V0.13.16: 切换器选中最小化窗口时恢复可见 */
        if (g_wm.windows[idx].state == HS_WINDOW_STATE_MINIMIZED) {
            g_wm.windows[idx].state = HS_WINDOW_STATE_NORMAL;
            g_wm.windows[idx].visible = 1;
        }
        for (int i = 0; i < g_wm.window_count; i++) g_wm.windows[i].focus = 0;
        g_wm.windows[idx].focus = 1;
        g_wm.focus_window = idx;
    }
}

void hpdesk_switcher_close(void)
{
    if (!g_sw_active) return;
    /* 关闭选中窗口 (× 语义) */
    if (g_sw_count > 0 && g_sw_sel >= 0 && g_sw_sel < g_sw_count) {
        int idx = g_sw_order[g_sw_sel];
        if (idx >= 0 && idx < g_wm.window_count) {
            hs_window_recycle(idx);
        }
    }
    g_sw_active = 0;
}

static void hs_switcher_render(void)
{
    if (g_sw_count <= 0) return;
    void *fb = hs_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    int card_w = 160, card_h = 56, gap = 12;
    int total = g_sw_count * (card_w + gap) - gap;
    int x0 = (W - total) / 2;
    int y0 = H / 2 - card_h / 2 - 20;
    /* 半透明遮罩 */
    hs_fill_rect(0, 0, W, H, 0x88000000);
    for (int i = 0; i < g_sw_count; i++) {
        int idx = g_sw_order[i];
        if (idx < 0 || idx >= g_wm.window_count) continue;
        hs_window_t *w = &g_wm.windows[idx];
        int cx = x0 + i * (card_w + gap);
        uint32_t bg = (i == g_sw_sel) ? g_shell.colors.accent : g_shell.colors.panel_bg;
        uint32_t fg = (i == g_sw_sel) ? 0xFFFFFF : g_shell.colors.panel_fg;
        hs_fill_rounded_rect(cx, y0, card_w, card_h, HS_RD_INPUT, bg);
        hs_draw_rounded_rect(cx, y0, card_w, card_h, HS_RD_INPUT, g_shell.colors.border_strong);
        font64_draw_string(fb, W, H, cx + 12, y0 + 18, hs_app_display_name(w->title), fg, 12);
    }
    font64_draw_string(fb, W, H, W / 2 - 90, y0 + card_h + 14,
                       "Alt+Tab: next   Esc: close window", 0xCCCCCC, 10);
}

/* ---- 窗口焦点循环 (Alt+Tab 未激活时) ---- */
void hpdesk_cycle_window_focus(void)
{
    if (g_wm.window_count <= 0) return;
    int start = g_wm.focus_window;
    for (int step = 1; step <= g_wm.window_count; step++) {
        int idx = (start + step) % g_wm.window_count;
        hs_window_t *w = &g_wm.windows[idx];
        if (!w->visible || w->workspace != g_shell.current_workspace) continue;
        for (int i = 0; i < g_wm.window_count; i++) g_wm.windows[i].focus = 0;
        w->focus = 1;
        g_wm.focus_window = idx;
        return;
    }
}

/* ---- 关闭聚焦窗口 ---- */
void hpdesk_close_focused_window(void)
{
    if (g_wm.focus_window < 0) return;
    hs_window_recycle(g_wm.focus_window);
}

/* ---- 主题切换 (Light → Dark → Mono 循环) ---- */
void hpdesk_toggle_theme(void)
{
    g_shell.theme = (hs_theme_t)(((int)g_shell.theme + 1) % 3);
    hs_theme_init(&g_shell.colors, g_shell.theme);
    vga_puts("[Theme] toggled\n");
}

/* ---- 锁屏 ---- */
void hpdesk_lock(void)
{
    hs_lock_enter();
}

/* ---- 工作区相对切换 ---- */
void hpdesk_switch_workspace_delta(int delta)
{
    int ws = g_shell.current_workspace + delta;
    if (ws < 0) ws = 0;
    if (ws >= HS_MAX_WORKSPACES) ws = HS_MAX_WORKSPACES - 1;
    if (ws != g_shell.current_workspace) hpdesk_switch_workspace(ws);
}

/* ---- 显示桌面 (最小化全部窗口) ---- */
void hpdesk_show_desktop(void)
{
    for (int i = 0; i < g_wm.window_count; i++) {
        if (g_wm.windows[i].visible) g_wm.windows[i].visible = 0;
    }
    g_wm.focus_window = -1;
}

/* ---- 滚轮 (桌面缩放占位: 无终端滚动目标时调节 UI 缩放) ---- */
static int g_ui_scale_v = 100;
/* Settings 屏幕页的纵向滚动。必须在应用滚轮前消费，否则终端等应用会
 * 先吃掉滚轮；指针只在内容视口内才接管，左栏/标题区不抢滚。 */
static int hs_settings_display_handle_wheel(int wheel)
{
    if (g_settings_page != 4) return 0;
    hs_window_t *w = hs_window_get_focused();
    if (!w || !w->visible || w->render != hs_settings_window_render) return 0;
    if (g_disp_scale_open) {   /* 下拉是模态：滚轮先收起，避免浮层错位 */
        g_disp_scale_open = 0;
        g_content_dirty = 1;
        hpdesk_mark_dirty();
        return 1;
    }
    hs_settings_geom_t geom;
    hs_settings_geom(w, &geom);
    int top = w->y + hs_set_k(w, 36);
    int bottom = w->y + w->height - hs_set_k(w, 16);
    if (g_shell.mouse_x < geom.rx ||
        g_shell.mouse_x > w->x + w->width - hs_set_k(w, 8) ||
        g_shell.mouse_y < top || g_shell.mouse_y > bottom) return 0;
    int maxs = g_disp_content_h - (bottom - top);
    if (maxs <= 0) return 1;   /* 内容不溢出也消费，避免误触全局 UI 缩放 */
    int step = hs_set_k(w, 28);
    if (wheel > 0) g_disp_scroll -= step;
    else if (wheel < 0) g_disp_scroll += step;
    if (g_disp_scroll < 0) g_disp_scroll = 0;
    if (g_disp_scroll > maxs) g_disp_scroll = maxs;
    g_content_dirty = 1;
    hpdesk_mark_dirty();
    return 1;
}

void hpdesk_update_wheel(int wheel)
{
    if (hs_settings_display_handle_wheel(wheel)) return;
    /* 应用窗口滚动优先(系统工具/终端等), 否则保留 UI 缩放 */
    if (!hs_systools_handle_wheel(wheel)) hs_apps_handle_wheel(wheel);
    /* L6: 全屏下隐藏侧栏，滚轮不进入侧栏/桌面缩放。 */
    if (hs_window_fullscreen_active()) return;
    /* V0.55: 侧栏滚动 (指针在侧栏内且内容溢出时消费) */
    if (hs_sidebar_handle_wheel(wheel)) return;
    /* 列布局: 指针在顶栏/桌面空白处时, 滚轮横滚列; 指针压在窗口上仍交给应用。 */
    if (hs_layout_get() == HS_LAYOUT_COLUMNS &&
        !hs_window_at(g_shell.mouse_x, g_shell.mouse_y)) {
        hs_columns_scroll(wheel < 0 ? 1 : -1);
        return;
    }
    if (wheel > 0 && g_ui_scale_v < 150) g_ui_scale_v += 5;
    else if (wheel < 0 && g_ui_scale_v > 50) g_ui_scale_v -= 5;
}

/* ---- 待启动应用处理 (desktop64 主循环调用) ---- */
static void hs_app_placeholder_render(hs_window_t *w)
{
    if (!w) return;
    void *fb = hs_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    font64_draw_string(fb, W, H, w->x + 24, w->y + 40, hs_app_display_name(w->title),
                       g_shell.colors.window_fg, 16);
    font64_draw_string(fb, W, H, w->x + 24, w->y + 70,
                       "App content rebuilding (V0.55.0)", g_shell.colors.text_secondary, 12);
}

void hpdesk_handle_pending_app(int app)
{
    if (app == HS_APP_NONE) return;

    /* I2: 外部应用/游戏不建 hpdesk 窗口; 登记一次性会话启动请求,
     * 由 desktop64 主循环在挂起桌面渲染后 hepu_exec 同步运行并等待返回. */
    if (app == HS_APP_GAME) {
        int found = -1;
        for (int e = 0; e < g_ext_app_count; e++) {
            if (strcmp(g_ext_apps[e].app_id, g_pending_ext_id) == 0) { found = e; break; }
        }
        if (found < 0) {
            vga_puts("[DESKTOP] external launch: app not found id=");
            vga_puts(g_pending_ext_id);
            vga_puts("\n");
            return;
        }
        hs_ext_app_t *ex = &g_ext_apps[found];
        hs_copy_trunc(g_launch_req_id, sizeof(g_launch_req_id), ex->app_id);
        hs_copy_trunc(g_launch_req_entry, sizeof(g_launch_req_entry), ex->entry);
        hs_copy_trunc(g_launch_req_runtime, sizeof(g_launch_req_runtime), ex->runtime);
        g_launch_req_pending = 1;
        vga_puts("[DESKTOP] external launch queued id=");
        vga_puts(ex->app_id);
        vga_puts(" entry=");
        vga_puts(ex->entry);
        vga_puts(" runtime=");
        vga_puts(ex->runtime);
        vga_puts("\n");
        return;
    }

    const char *title = "App";
    switch (app) {
        case HS_APP_TERMINAL: title = "Terminal"; break;
        case HS_APP_FILES: title = "Files"; break;
        case HS_APP_BROWSER: title = "Browser"; break;
        case HS_APP_SETTINGS: title = "Settings"; break;
        case HS_APP_EDITOR: title = "Editor"; break;
        case HS_APP_CALCULATOR: title = "Calculator"; break;
        case HS_APP_NOTES: title = "Notes"; break;
        case HS_APP_ABOUT: title = "About"; break;
        case HS_APP_TASK: title = "Task Manager"; break;
        case HS_APP_DEVMGR: title = "Device Manager"; break;
        case HS_APP_DISKMGR: title = "Disk Manager"; break;
        case HS_APP_LOGVIEW: title = "Log Viewer"; break;
        default: return;
    }
    /* V0.13.16: Dock/启动器点击 → 若该应用已有最小化/隐藏窗口则恢复, 否则新建 */
    for (int i = 0; i < g_wm.window_count; i++) {
        hs_window_t *e = &g_wm.windows[i];
        if (e->type != HS_WINDOW_FLOATING) continue;
        if (strcmp(e->title, title) != 0) continue;
        if (!e->visible || e->state == HS_WINDOW_STATE_MINIMIZED) {
            e->state = HS_WINDOW_STATE_NORMAL;
            e->visible = 1;
        }
        /* 已可见的同名窗口也必须前置；旧实现只在最小化/隐藏时恢复，
         * 已可见时落出循环再新建一个，Dock 每点一次 Settings 就多一个窗口。 */
        hs_window_focus(e);
        return;
    }
    if (app == HS_APP_SETTINGS) {
        hs_window_t *w = hs_window_create_app(HS_APP_SETTINGS, title);
        if (w) {
            w->render = hs_settings_window_render;
            hs_window_focus(w);
        }
        return;
    }
    /* M68 P2-7: Calculator / Notes / About are real windows now. */
    if (hs_simple_apps_create(app)) return;
    /* 已实现的应用窗口 */
    if (app == HS_APP_TERMINAL) { hs_terminal_create(); return; }
    if (app == HS_APP_FILES) { hs_files_create(); return; }
    if (app == HS_APP_TASK) { hs_taskmgr_create(); return; }
    if (app == HS_APP_DEVMGR) { hs_devmgr_create(); return; }
    if (app == HS_APP_DISKMGR) { hs_diskmgr_create(); return; }
    if (app == HS_APP_LOGVIEW) { hs_logview_create(); return; }
    if (app == HS_APP_EDITOR) { hs_editor_create(); return; }
    hs_window_t *w = hs_window_create(HS_WINDOW_FLOATING, title,
                                      -1, -1, hs_sx(640), hs_sy(480));
    if (w) w->render = hs_app_placeholder_render;
}
