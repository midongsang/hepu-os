/* ============================================================================
 * HepuOS S3d-1 — about_gui：ring3 “About Hepu OS” 独立窗口
 * 事实数据全部实时读取：/proc/cpuinfo、/proc/meminfo、/proc/uptime、
 * SYS_FB_DESC（分辨率）。每秒刷新一次运行时间/可用内存；R 立即刷新；Esc 退出。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu/sysinfo.h"

#define INIT_W 660
#define INIT_H 452
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
static hui_sysinfo_t g_si;
static int g_need_draw;
static int g_ticks;
static int g_last_read = -10000;

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label)
{
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 15) / 2, w, label, 13, HUI_COLOR_TEXT);
}

static void fmt_uptime(uint64_t sec, char *out, int cap)
{
    uint64_t h = sec / 3600u, m = (sec % 3600u) / 60u, s = sec % 60u;
    char nb[24];
    int p = 0;
    itoa((int)h, nb, 10);
    for (int i = 0; nb[i] && p < cap - 1; i++) out[p++] = nb[i];
    if (p < cap - 1) out[p++] = 'H';
    if (p < cap - 1) out[p++] = ' ';
    if (m < 10 && p < cap - 1) out[p++] = '0';
    itoa((int)m, nb, 10);
    for (int i = 0; nb[i] && p < cap - 1; i++) out[p++] = nb[i];
    if (p < cap - 1) out[p++] = 'M';
    if (p < cap - 1) out[p++] = ' ';
    if (s < 10 && p < cap - 1) out[p++] = '0';
    itoa((int)s, nb, 10);
    for (int i = 0; nb[i] && p < cap - 1; i++) out[p++] = nb[i];
    if (p < cap - 1) out[p++] = 'S';
    out[p] = 0;
}

static int about_compact(void)
{
    return g_win_h < 380 || g_win_w < 520;
}

static void about_refresh_rect(int *x, int *y, int *w, int *h)
{
    if (about_compact()) {
        *x = g_win_w - 82; *y = 5; *w = 74; *h = 20;
    } else {
        *x = g_win_w - 104; *y = 16; *w = 88; *h = 28;
    }
}

static void row(hdesk_t *d, int idx, const char *label, const char *value)
{
    int cmp = about_compact();
    int y = cmp ? 34 + idx * 15 : 88 + idx * 31;
    int x = cmp ? 8 : 18, w = g_win_w - (cmp ? 16 : 36);
    int rh = cmp ? 13 : 27;
    int fp = cmp ? 9 : 12;
    hdesk_fill_rect(d, x, y, w, rh, (idx & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
    hdesk_draw_frame(d, x, y, w, rh, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, x + (cmp ? 5 : 10), y + (cmp ? 2 : 6), label, fp,
                     HUI_COLOR_MUTED);
    char val[96];
    int i = 0;
    for (; value && value[i] && i < 90; i++) val[i] = value[i];
    val[i] = 0;
    int maxv = w - (cmp ? 104 : 150);
    while (i > 1 && hui_text_width_raw(val, fp) > maxv) {
        val[--i] = 0;
        while (i > 0 && ((unsigned char)val[i - 1] & 0xC0) == 0x80) val[--i] = 0;
    }
    int vw = hui_text_width_raw(val, fp);
    hui_draw_text_px_raw(&d->surf, x + w - (cmp ? 5 : 10) - vw, y + (cmp ? 2 : 6),
                         val, fp, HUI_COLOR_TEXT);
}

static void draw_ui(hdesk_t *d)
{
    int cmp = about_compact();
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    hui_draw_text_px(&d->surf, cmp ? 8 : 20, cmp ? 4 : 14, "Hepu OS",
                     cmp ? 15 : 24, HUI_COLOR_ACCENT);
    char sub[96];
    int p = 0;
    const char *a = hui_lang_is_zh()
        ? "赫普 OS " HEPU_OS_VERSION "  -  X86_64  -  RING3 桌面"
        : "HEPUOS " HEPU_OS_VERSION "  -  X86_64  -  RING3 DESKTOP";
    for (; *a && p < 90; a++) sub[p++] = *a;
    sub[p] = 0;
    hui_draw_text_px(&d->surf, cmp ? 9 : 22, cmp ? 22 : 48, sub,
                     cmp ? 9 : 12, HUI_COLOR_MUTED);
    int rbx, rby, rbw, rbh;
    about_refresh_rect(&rbx, &rby, &rbw, &rbh);
    draw_button(d, rbx, rby, rbw, rbh, "REFRESH");

    char cpu[96], mem[96], disp[64], up[48], nb[24];
    /* CPU: "2 CORES · HepuOS Virtual CPU (GENUINEINTEL)" 放不下就分行 */
    itoa(g_si.cpu_cores, nb, 10);
    p = 0;
    for (int i = 0; nb[i]; i++) cpu[p++] = nb[i];
    const char *c1 = hui_tr(" CORES  ");
    for (int i = 0; c1[i]; i++) cpu[p++] = c1[i];
    for (int i = 0; g_si.cpu_model[i] && p < 90; i++) cpu[p++] = g_si.cpu_model[i];
    cpu[p] = 0;

    char mt[24], ma[24];
    hui_si_fmt_mem(g_si.mem_total_kb, mt, sizeof(mt));
    hui_si_fmt_mem(g_si.mem_avail_kb, ma, sizeof(ma));
    p = 0;
    for (int i = 0; mt[i]; i++) mem[p++] = mt[i];
    const char *m1 = hui_tr(" TOTAL  /  ");
    for (int i = 0; m1[i]; i++) mem[p++] = m1[i];
    for (int i = 0; ma[i]; i++) mem[p++] = ma[i];
    const char *m2 = hui_tr(" AVAILABLE");
    for (int i = 0; m2[i]; i++) mem[p++] = m2[i];
    mem[p] = 0;

    if (g_si.fb_ok) {
        p = 0;
        itoa((int)g_si.fb_w, nb, 10);
        for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
        disp[p++] = ' '; disp[p++] = 'X'; disp[p++] = ' ';
        itoa((int)g_si.fb_h, nb, 10);
        for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
        const char *d1 = "  ";
        for (int i = 0; d1[i]; i++) disp[p++] = d1[i];
        itoa((int)g_si.fb_bpp, nb, 10);
        for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
        const char *d2 = hui_tr(" BPP");
        for (int i = 0; d2[i]; i++) disp[p++] = d2[i];
        disp[p] = 0;
    } else {
        hui_si_copy(disp, sizeof(disp), "UNAVAILABLE");
    }
    fmt_uptime(g_si.uptime_sec, up, sizeof(up));

    char vendor[64];
    p = 0;
    for (int i = 0; g_si.cpu_vendor[i] && p < 60; i++) vendor[p++] = g_si.cpu_vendor[i];
    vendor[p] = 0;

    char osver[48];
    p = 0;
    const char *ov = hui_lang_is_zh() ? "赫普 OS " HEPU_OS_VERSION : "HEPUOS " HEPU_OS_VERSION;
    for (int i = 0; ov[i] && p < 40; i++) osver[p++] = ov[i];
    osver[p] = 0;
    row(d, 0, "OS VERSION", osver);
    row(d, 1, "KERNEL", hui_tr("64-BIT X86_64 SMP"));
    row(d, 2, "DESKTOP", "HPDESK RING3 - /BIN/UDESK64.ELF");
    row(d, 3, "CPU", cpu);
    row(d, 4, "CPU VENDOR", vendor);
    row(d, 5, "MEMORY", mem);
    row(d, 6, "DISPLAY", disp);
    row(d, 7, "UPTIME", up);
    row(d, 8, "FALLBACK", hui_tr("80x25 TEXT CONSOLE + SHELL"));

    if (!cmp) {
        const char *foot = "READ-ONLY LIVE INFO  -  R REFRESH  -  ESC EXIT";
        hui_draw_text_px(&d->surf, 20, g_win_h - 24, foot, 11, HUI_COLOR_MUTED);
    }
}

static void reload(void)
{
    hui_sysinfo_read(&g_si);
    g_last_read = g_ticks;
    g_need_draw = 1;
}

int main(void)
{
    printf("[ABOUT-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "ABOUT") != 0) {
        printf("[ABOUT-GUI] FAIL connect\n");
        return 1;
    }
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    reload();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[ABOUT-GUI] READY pid=%d cores=%d mem_kb=%u avail_kb=%u fb=%dx%d uptime=%u\n",
           getpid(), g_si.cpu_cores, (unsigned)g_si.mem_total_kb,
           (unsigned)g_si.mem_avail_kb, (int)g_si.fb_w, (int)g_si.fb_h,
           (unsigned)g_si.uptime_sec);

    int quit = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[ABOUT-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') reload();
            } else if (kind == HDESK_EV_MOUSE) {
                int lp = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                int rbx, rby, rbw, rbh;
                about_refresh_rect(&rbx, &rby, &rbw, &rbh);
                if (lp && hdesk_hit(x, y, rbx, rby, rbw, rbh)) reload();
            }
        }
        g_ticks++;
        if (g_ticks - g_last_read >= 100) reload();
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[ABOUT-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
