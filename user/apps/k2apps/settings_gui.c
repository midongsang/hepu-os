/* ============================================================================
 * HepuOS K2.2 — settings_gui：ring3 桌面设置窗口
 * 提供三套桌面配色、六套壁纸与五种布局；写入 /data/k2_*，desk_shell 重绘时读取。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 620
#define WIN_H 590
#define THEME_Y 112
#define WP_Y 238
#define LAYOUT_Y 306
#define TOPBAR_Y 370
#define O_WRONLY 1
#define O_CREAT  0x40

static int g_theme = 1;
static int g_wallpaper;
static int g_layout;
static int g_topbar;
static int g_need_draw;
static const char *const g_names[3] = {"CREAM TEAL", "DEEP TEAL", "WARM AMBER"};
static const uint32_t g_swatch[3] = {0x0033565Eu, 0x001B3038u, 0x00B58C56u};
static const char *const g_wp_names[6] = {
    "DEFAULT", "DUSK", "OCEAN", "SUNRISE", "FOREST", "SOLID"
};
static const char *const g_wp_layout_names[5] = {
    "FILL", "FIT", "STRETCH", "TILE", "CENTER"
};
static const char *const g_topbar_names[3] = {"FULL", "COMPACT", "HIDDEN"};

static int read_digit_file(const char *path, int lo, int hi, int def)
{
    int fd = open(path, 0);
    if (fd < 0) return def;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '0' + lo && c <= '0' + hi) return c - '0';
    return def;
}

static void write_digit_file(const char *path, int v)
{
    char b[2];
    b[0] = (char)('0' + v);
    b[1] = 0;
    /* 不先 unlink：同名 1 字节覆盖写，避免合成器在删/建间隙读到缺省值。 */
    int fd = open(path, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        write(fd, b, 1);
        close(fd);
    }
}

static int read_theme(void) { return read_digit_file("/data/k2_theme", 1, 3, 1); }
static void write_theme(int t) { write_digit_file("/data/k2_theme", t); }
static int read_wallpaper(void) { return read_digit_file("/data/k2_wallpaper", 0, 5, 0); }
static void write_wallpaper(int w) { write_digit_file("/data/k2_wallpaper", w); }
static int read_layout(void) { return read_digit_file("/data/k2_wallpaper_layout", 0, 4, 0); }
static void write_layout(int l) { write_digit_file("/data/k2_wallpaper_layout", l); }
static int read_topbar(void) { return read_digit_file("/data/k2_topbar", 0, 2, 0); }
static void write_topbar(int m) { write_digit_file("/data/k2_topbar", m); }

static void rect_button(hdesk_t *d, int idx)
{
    int x = 24 + (idx % 3) * 190;
    int y = THEME_Y;
    hdesk_fill_rect(d, x, y, 172, 86, g_swatch[idx]);
    hdesk_draw_frame(d, x, y, 172, 86, g_theme == idx + 1 ? 4 : 2,
                     g_theme == idx + 1 ? HUI_COLOR_OK : HUI_COLOR_BORDER);
    hdesk_fill_rect(d, x + 4, y + 40, 164, 42, HUI_COLOR_WINDOW);
    hdesk_draw_text(d, x + 12, y + 48, g_names[idx], 2, HUI_COLOR_TEXT);
    char tag[24];
    int p = 0;
    const char *pre = "THEME ";
    for (; *pre; pre++) tag[p++] = *pre;
    itoa(idx + 1, tag + p, 10); while (tag[p]) p++;
    if (g_theme == idx + 1) {
        const char *cur = "  CURRENT";
        for (int k = 0; cur[k] && p < 22; k++) tag[p++] = cur[k];
    }
    tag[p] = 0;
    hdesk_draw_text(d, x + 12, y + 68, tag, 1, HUI_COLOR_TEXT);
}

static void pill_button(hdesk_t *d, int x, int y, int w, int h,
                        const char *label, int on)
{
    hdesk_fill_rect(d, x, y, w, h, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 12) / 2, w, label, 12,
                            on ? HUI_COLOR_WINDOW : HUI_COLOR_TEXT);
}

static void wp_rect(int i, int *x, int *y, int *w, int *h)
{
    *x = 24 + i * 92;
    *y = WP_Y;
    *w = 88;
    *h = 30;
}

static void layout_rect(int i, int *x, int *y, int *w, int *h)
{
    *x = 24 + i * 114;
    *y = LAYOUT_Y;
    *w = 106;
    *h = 28;
}

static void topbar_rect(int i, int *x, int *y, int *w, int *h)
{
    *x = 24 + i * 114;
    *y = TOPBAR_Y;
    *w = 106;
    *h = 28;
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, WIN_W, WIN_H, HUI_COLOR_WINDOW);

    hdesk_draw_text(d, 24, 16, "HEPUOS 0.69.3  -  HPDESK RING3 APPEARANCE", 2, HUI_COLOR_ACCENT);
    hdesk_draw_text(d, 24, 46,
                    "COMPOSITOR: /BIN/UDESK64.ELF (USERSPACE)", 1, HUI_COLOR_MUTED);
    hdesk_draw_text(d, 24, 64,
                    "WINDOWS: IPC CONTROL + SHM SURFACES, NO LFB ACCESS", 1, HUI_COLOR_MUTED);

    hdesk_draw_text(d, 24, 90, "APPEARANCE - CLICK A THEME", 1, HUI_COLOR_TEXT);
    for (int i = 0; i < 3; i++) rect_button(d, i);

    hdesk_draw_text(d, 24, 220, "WALLPAPER - CLICK A STYLE", 1, HUI_COLOR_TEXT);
    for (int i = 0; i < 6; i++) {
        int bx, by, bw, bh;
        wp_rect(i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_wp_names[i], g_wallpaper == i);
    }

    hdesk_draw_text(d, 24, 288, "WALLPAPER LAYOUT", 1, HUI_COLOR_TEXT);
    for (int i = 0; i < 5; i++) {
        int bx, by, bw, bh;
        layout_rect(i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_wp_layout_names[i], g_layout == i);
    }

    hdesk_draw_text(d, 24, 352, "TOP BAR - CLICK A DISPLAY MODE", 1, HUI_COLOR_TEXT);
    for (int i = 0; i < 3; i++) {
        int bx, by, bw, bh;
        topbar_rect(i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_topbar_names[i], g_topbar == i);
    }

    hdesk_draw_text(d, 24, 420,
                    "STARTUP: IF THE FINAL DESKTOP FAILS TO START,", 1, HUI_COLOR_TEXT);
    hdesk_draw_text(d, 24, 438,
                    "THE KERNEL FALLS BACK TO AN 80X25 TEXT CONSOLE + SHELL.", 1, HUI_COLOR_TEXT);
    hdesk_draw_text(d, 24, 468,
                    "SERVICES: NET / DHCP / SERVICE MONITOR PUMPED DURING SLEEP;", 1, HUI_COLOR_MUTED);
    hdesk_draw_text(d, 24, 486,
                    "LOGD WORKER LAUNCHED BY THE SHELL EVERY 6 SECONDS.", 1, HUI_COLOR_MUTED);

    char foot[160];
    int p = 0;
    const char *a = "THEME ";
    for (; *a; a++) foot[p++] = *a;
    itoa(g_theme, foot + p, 10); while (foot[p]) p++;
    const char *b = "  WALLPAPER ";
    for (; *b; b++) foot[p++] = *b;
    itoa(g_wallpaper, foot + p, 10); while (foot[p]) p++;
    const char *c = "  LAYOUT ";
    for (; *c; c++) foot[p++] = *c;
    itoa(g_layout, foot + p, 10); while (foot[p]) p++;
    const char *tb = "  TOPBAR ";
    for (; *tb; tb++) foot[p++] = *tb;
    itoa(g_topbar, foot + p, 10); while (foot[p]) p++;
    const char *e = "  ESC=EXIT";
    for (; *e && p < 158; e++) foot[p++] = *e;
    foot[p] = 0;
    hdesk_draw_text(d, 24, WIN_H - 28, foot, 1, HUI_COLOR_MUTED);
}

int main(void)
{
    printf("[SETTINGS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "SETTINGS") != 0) {
        printf("[SETTINGS-GUI] FAIL connect\n");
        return 1;
    }
    g_theme = read_theme();
    g_wallpaper = read_wallpaper();
    g_layout = read_layout();
    g_topbar = read_topbar();
    hui_theme_apply(g_theme);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[SETTINGS-GUI] READY pid=%d theme=%d wallpaper=%d layout=%d topbar=%d\n",
           getpid(), g_theme, g_wallpaper, g_layout, g_topbar);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == '1' || code == '2' || code == '3') {
                    g_theme = code - '0';
                    write_theme(g_theme);
                    hui_theme_apply(g_theme);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] theme=%d\n", g_theme);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!pressed) continue;
                for (int i = 0; i < 3; i++) {
                    int bx = 24 + i * 190, by = THEME_Y;
                    if (hdesk_hit(x, y, bx, by, 172, 86)) {
                        g_theme = i + 1;
                        write_theme(g_theme);
                        hui_theme_apply(g_theme);
                        g_need_draw = 1;
                        printf("[SETTINGS-GUI] theme=%d\n", g_theme);
                        break;
                    }
                }
                for (int i = 0; i < 6; i++) {
                    int bx, by, bw, bh;
                    wp_rect(i, &bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) {
                        g_wallpaper = i;
                        write_wallpaper(i);
                        g_need_draw = 1;
                        printf("[SETTINGS-GUI] wallpaper=%d\n", i);
                        break;
                    }
                }
                for (int i = 0; i < 5; i++) {
                    int bx, by, bw, bh;
                    layout_rect(i, &bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) {
                        g_layout = i;
                        write_layout(i);
                        g_need_draw = 1;
                        printf("[SETTINGS-GUI] layout=%d\n", i);
                        break;
                    }
                }
                for (int i = 0; i < 3; i++) {
                    int bx, by, bw, bh;
                    topbar_rect(i, &bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) {
                        g_topbar = i;
                        write_topbar(i);
                        g_need_draw = 1;
                        printf("[SETTINGS-GUI] topbar=%d\n", i);
                        break;
                    }
                }
            }
        }
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        if ((ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[SETTINGS-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
