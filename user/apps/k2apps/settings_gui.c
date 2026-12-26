/* ============================================================================
 * HepuOS K2.2 / S2d — settings_gui：ring3 桌面设置中心
 * 8 页壳（Appearance/Panels/System/About/Display/Accounts/Battery/Input）；
 * Appearance 接真实后端（主题/壁纸/布局/顶栏，写 /data/k2_*，desk_shell 读盘重绘）；
 * 其余页无后端项禁用并标注 PENDING BACKEND；About 为真实只读信息。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_status.h"
#include "hepu/sysinfo.h"

#define INIT_W 800
#define INIT_H 540
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define NAV_X 10
#define NAV_W 148
#define NAV_TOP 66
#define NAV_H 36
#define NAV_STEP 44
#define CONT_X 184
#define O_WRONLY 1
#define O_CREAT  0x40

enum {
    PG_APPEARANCE = 0, PG_PANELS, PG_SYSTEM, PG_ABOUT,
    PG_DISPLAY, PG_ACCOUNTS, PG_BATTERY, PG_INPUT, PG_COUNT
};
static const char *const g_page_names[PG_COUNT] = {
    "APPEARANCE", "PANELS", "SYSTEM", "ABOUT",
    "DISPLAY", "ACCOUNTS", "BATTERY", "INPUT"
};
static const char *const g_page_sub[PG_COUNT] = {
    "THEME, WALLPAPER, LAYOUT AND TOP BAR",
    "SIDEBAR, WEATHER CARD AND TASKBAR",
    "LANGUAGE, DATE/TIME AND SERVICES",
    "READ-ONLY SYSTEM INFORMATION",
    "SCREEN, SCALE AND POWER SAVING",
    "LOCAL ACCOUNTS AND SIGN-IN",
    "BATTERY AND POWER MODES",
    "KEYBOARD, MOUSE AND INPUT METHODS"
};

static int g_page = PG_APPEARANCE;
static int g_theme = 1;
static int g_wallpaper;
static int g_layout;
static int g_topbar;
static int g_need_draw;
static hepu_system_status_t g_batt;
static int g_batt_ok;
static int g_notif_pos;
static const char *const g_notif_pos_names[4] = {
    "TOP-RIGHT", "TOP-LEFT", "BOTTOM-RIGHT", "BOTTOM-LEFT"
};
static const char *const g_names[3] = {"CREAM TEAL", "DEEP TEAL", "WARM AMBER"};
static const uint32_t g_swatch[3] = {0x0033565Eu, 0x001B3038u, 0x00B58C56u};
static const char *const g_wp_names[6] = {
    "DEFAULT", "WARM", "SANTORINI", "DUSK", "OCEAN", "SOLID"
};
static const char *const g_wp_layout_names[5] = {
    "FILL", "FIT", "STRETCH", "TILE", "CENTER"
};
static const char *const g_topbar_names[3] = {"FULL", "COMPACT", "HIDDEN"};

/* 无后端项（禁用，点击仅打日志） */
#define MAX_PENDING 6
static const char *const g_panel_items[] = {
    "APPS SIDEBAR", "WEATHER CARD", "TASKBAR", "NOTIFICATIONS"
};
static const char *const g_system_items[] = {
    "LANGUAGE & REGION", "DATE & TIME", "SERVICES & STARTUP", "STORAGE & UPDATES"
};
static const char *const g_display_items[] = {
    "RESOLUTION", "UI SCALE", "REFRESH RATE", "NIGHT LIGHT"
};
static const char *const g_account_items[] = {
    "USER ACCOUNTS", "LOCK SCREEN", "SIGN-IN OPTIONS", "PASSWORD"
};
static const char *const g_battery_items[] = {
    "BATTERY STATUS", "POWER MODE", "CHARGE LIMIT", "POWER PROFILES"
};
static const char *const g_input_items[] = {
    "KEYBOARD LAYOUT", "MOUSE & TOUCHPAD", "INPUT METHODS / IME", "KEYBOARD SHORTCUTS"
};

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
static int read_notif_pos(void) { return read_digit_file("/data/k2_notif_pos", 0, 3, 0); }
static void write_notif_pos(int p) { write_digit_file("/data/k2_notif_pos", p); }

static int fetch_system_status(hepu_system_status_t *out)
{
    hepu_system_status_t st;
    memset(&st, 0, sizeof(st));
    int64_t r = syscall2(SYS_SYSTEM_STATUS, HEPU_STATUS_CMD_GET,
                         (uint64_t)(uintptr_t)&st);
    if (r < 0 || st.abi != HEPU_SYSTEM_STATUS_ABI || st.size != sizeof(st)) return 0;
    *out = st;
    return 1;
}

static int batt_same(const hepu_system_status_t *a, const hepu_system_status_t *b)
{
    return a->battery_state == b->battery_state &&
           a->battery_percent == b->battery_percent &&
           a->battery_charging == b->battery_charging &&
           a->battery_health == b->battery_health &&
           a->battery_minutes == b->battery_minutes &&
           a->battery_minutes_full == b->battery_minutes_full &&
           a->ac_present == b->ac_present &&
           a->ac_known == b->ac_known &&
           a->ac_online == b->ac_online;
}

static void poll_battery_status(int log_change)
{
    hepu_system_status_t ns;
    if (!fetch_system_status(&ns)) {
        if (g_batt_ok) {
            g_batt_ok = 0;
            g_need_draw = 1;
            printf("[SETTINGS-GUI] battery status unavailable\n");
        }
        return;
    }
    int changed = !g_batt_ok || !batt_same(&g_batt, &ns);
    g_batt = ns;
    g_batt_ok = 1;
    if (changed) {
        g_need_draw = 1;
        if (log_change)
            printf("[SETTINGS-GUI] battery state=%d pct=%d chg=%d ac=%d\n",
                   ns.battery_state, ns.battery_percent,
                   ns.battery_charging, ns.ac_online);
    }
}

static void text_right(hui_surf_t *s, int right_x, int y, const char *t, int px, uint32_t c)
{
    hui_draw_text_px(s, right_x - hui_text_width(t, px), y, t, px, c);
}

static int content_w(void)
{
    int cw = g_win_w - CONT_X - 16;
    if (cw < 120) cw = 120;
    return cw;
}

/* S2g：Appearance 页随内容宽度原生重排（窄窗 3 列换行，不缩放整张位图）。 */
typedef struct {
    int cw;
    int theme_y, theme_w, theme_gap;
    int wp_y, wp_cols, wp_w, wp_gap, wp_rows;
    int lay_title_y, lay_btn_y, lay_cols, lay_w, lay_gap, lay_rows;
    int tb_title_y, tb_btn_y, tb_w, tb_gap;
    int desc_y;
} app_lay_t;

static void appearance_layout(app_lay_t *L)
{
    L->cw = content_w();
    L->theme_gap = 12;
    L->theme_w = (L->cw - 2 * L->theme_gap) / 3;
    if (L->theme_w > 180) L->theme_w = 180;
    L->theme_y = 92;

    L->wp_cols = L->cw >= 583 ? 6 : 3;
    L->wp_gap = L->wp_cols == 6 ? 11 : 10;
    L->wp_w = (L->cw - (L->wp_cols - 1) * L->wp_gap) / L->wp_cols;
    if (L->wp_w > 88) L->wp_w = 88;
    L->wp_y = 200;
    L->wp_rows = (6 + L->wp_cols - 1) / L->wp_cols;

    L->lay_title_y = L->wp_y + L->wp_rows * 38 + 8;
    L->lay_btn_y = L->lay_title_y + 20;
    L->lay_cols = L->cw >= 568 ? 5 : 3;
    L->lay_gap = 12;
    L->lay_w = (L->cw - (L->lay_cols - 1) * L->lay_gap) / L->lay_cols;
    if (L->lay_w > 104) L->lay_w = 104;
    L->lay_rows = (5 + L->lay_cols - 1) / L->lay_cols;

    L->tb_title_y = L->lay_btn_y + L->lay_rows * 36 + 8;
    L->tb_btn_y = L->tb_title_y + 20;
    L->tb_gap = 12;
    L->tb_w = (L->cw - 2 * L->tb_gap) / 3;
    if (L->tb_w > 124) L->tb_w = 124;
    L->desc_y = L->tb_btn_y + 28 + 14;
}

static void rect_button(hdesk_t *d, const app_lay_t *L, int idx, int y)
{
    int bw = L->theme_w;
    int x = CONT_X + idx * (bw + L->theme_gap);
    hdesk_fill_rect(d, x, y, bw, 76, g_swatch[idx]);
    hdesk_draw_frame(d, x, y, bw, 76, g_theme == idx + 1 ? 3 : 2,
                     g_theme == idx + 1 ? HUI_COLOR_OK : HUI_COLOR_BORDER);
    hdesk_fill_rect(d, x + 3, y + 32, bw - 6, 41, HUI_COLOR_WINDOW);
    hui_draw_text_px(&d->surf, x + 8, y + 38, g_names[idx], bw < 104 ? 10 : 11, HUI_COLOR_TEXT);
    char tag[24];
    int p = 0;
    const char *pre = "THEME ";
    for (; *pre; pre++) tag[p++] = *pre;
    itoa(idx + 1, tag + p, 10); while (tag[p]) p++;
    if (g_theme == idx + 1 && bw >= 104) {
        const char *cur = "  CURRENT";
        for (int k = 0; cur[k] && p < 22; k++) tag[p++] = cur[k];
    }
    tag[p] = 0;
    hui_draw_text_px(&d->surf, x + 8, y + 56, tag, 10, HUI_COLOR_MUTED);
}

static void pill_button(hdesk_t *d, int x, int y, int w, int h,
                        const char *label, int on)
{
    hdesk_fill_rect(d, x, y, w, h, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, on ? 2 : 1,
                     on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 11) / 2, w, label, 11,
                            on ? HUI_COLOR_WINDOW : HUI_COLOR_TEXT);
}

static void wp_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->wp_cols, row = i / L->wp_cols;
    *x = CONT_X + col * (L->wp_w + L->wp_gap);
    *y = L->wp_y + row * 38;
    *w = L->wp_w; *h = 30;
}

static void layout_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->lay_cols, row = i / L->lay_cols;
    *x = CONT_X + col * (L->lay_w + L->lay_gap);
    *y = L->lay_btn_y + row * 36;
    *w = L->lay_w; *h = 28;
}

static void topbar_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    *x = CONT_X + i * (L->tb_w + L->tb_gap);
    *y = L->tb_btn_y; *w = L->tb_w; *h = 28;
}

static void pending_row(hdesk_t *d, int idx, const char *label)
{
    int y = 86 + idx * 52;
    int cw = content_w();
    hdesk_fill_rect(d, CONT_X, y, cw, 44, HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, 44, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, CONT_X + 16, y + 15, label, 12, HUI_COLOR_TEXT);
    text_right(&d->surf, CONT_X + cw - 12, y + 15, "PENDING BACKEND", 10,
               HUI_COLOR_MUTED);
}

static void info_row(hdesk_t *d, int idx, const char *label, const char *value)
{
    int y = 86 + idx * 48;
    int cw = content_w();
    hdesk_fill_rect(d, CONT_X, y, cw, 40, HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, 40, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, CONT_X + 16, y + 13, label, 11, HUI_COLOR_MUTED);
    text_right(&d->surf, CONT_X + cw - 12, y + 12, value, 12, HUI_COLOR_TEXT);
}

static void draw_appearance(hdesk_t *d)
{
    app_lay_t L;
    appearance_layout(&L);
    int cw = L.cw;
    hui_draw_text_px(&d->surf, CONT_X, 74, "APPEARANCE - CLICK A THEME", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < 3; i++) rect_button(d, &L, i, L.theme_y);

    hui_draw_text_px(&d->surf, CONT_X, 180, "WALLPAPER - CLICK A STYLE", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < 6; i++) {
        int bx, by, bw, bh;
        wp_rect(&L, i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_wp_names[i], g_wallpaper == i);
    }

    hui_draw_text_px(&d->surf, CONT_X, L.lay_title_y, "WALLPAPER LAYOUT", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < 5; i++) {
        int bx, by, bw, bh;
        layout_rect(&L, i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_wp_layout_names[i], g_layout == i);
    }

    hui_draw_text_px(&d->surf, CONT_X, L.tb_title_y, "TOP BAR - CLICK A DISPLAY MODE", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < 3; i++) {
        int bx, by, bw, bh;
        topbar_rect(&L, i, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, g_topbar_names[i], g_topbar == i);
    }
    int dy = L.desc_y;
    if (dy + 82 < g_win_h - 28) {
        if (cw >= 360) {
            hui_draw_text_px(&d->surf, CONT_X, dy,
                             "FULL: WIDE BAR   COMPACT: THREE PILLS   HIDDEN: NO TOP BAR", 10,
                             HUI_COLOR_MUTED);
            hui_draw_text_px(&d->surf, CONT_X, dy + 34,
                             "STARTUP: IF THE FINAL DESKTOP FAILS TO START,", 10, HUI_COLOR_TEXT);
            hui_draw_text_px(&d->surf, CONT_X, dy + 52,
                             "THE KERNEL FALLS BACK TO AN 80X25 TEXT CONSOLE + SHELL.", 10,
                             HUI_COLOR_TEXT);
            hui_draw_text_px(&d->surf, CONT_X, dy + 78,
                             "THEME / WALLPAPER / LAYOUT / TOPBAR ARE STORED UNDER /DATA/K2_*", 10,
                             HUI_COLOR_MUTED);
        } else {
            hui_draw_text_px(&d->surf, CONT_X, dy,
                             "FULL: WIDE BAR  COMPACT: 3 PILLS  HIDDEN: NONE", 10,
                             HUI_COLOR_MUTED);
            hui_draw_text_px(&d->surf, CONT_X, dy + 26,
                             "FALLBACK: 80X25 TEXT CONSOLE + SHELL", 10, HUI_COLOR_TEXT);
            hui_draw_text_px(&d->surf, CONT_X, dy + 50,
                             "CONFIG STORED UNDER /DATA/K2_*", 10, HUI_COLOR_MUTED);
        }
    }
}

static void append_txt(char *dst, int *pos, int cap, const char *src)
{
    while (src && *src && *pos < cap - 1) dst[(*pos)++] = *src++;
    dst[*pos] = 0;
}

static void append_num(char *dst, int *pos, int cap, int v)
{
    char b[16];
    itoa(v, b, 10);
    append_txt(dst, pos, cap, b);
}

static void draw_battery_page(hdesk_t *d)
{
    char val[64];
    int p = 0;
    int narrow = content_w() < 430;
    const char *state = "ACPI NOT PROBED";
    if (!g_batt_ok) state = "STATUS UNAVAILABLE";
    else if (g_batt.battery_state == HEPU_BATTERY_VALID) state = narrow ? "VALID" : "VALID ACPI READING";
    else if (g_batt.battery_state == HEPU_BATTERY_ABSENT) state = narrow ? "ABSENT" : "NO BATTERY PRESENT";
    else if (g_batt.battery_state == HEPU_BATTERY_DECLARED) state = narrow ? "NO READING" : "DECLARED / NO READING";
    info_row(d, 0, "ACPI BATTERY", state);

    if (g_batt_ok && g_batt.battery_state == HEPU_BATTERY_VALID) {
        p = 0; append_num(val, &p, sizeof(val), g_batt.battery_percent);
        append_txt(val, &p, sizeof(val), "%");
        info_row(d, 1, "CHARGE LEVEL", val);
        info_row(d, 2, "POWER STATE", g_batt.battery_charging ? "CHARGING" : "DISCHARGING");
        if (g_batt.battery_health >= 0) {
            p = 0; append_num(val, &p, sizeof(val), g_batt.battery_health);
            append_txt(val, &p, sizeof(val), "%");
            info_row(d, 3, "BATTERY HEALTH", val);
        } else {
            info_row(d, 3, "BATTERY HEALTH", "--");
        }
        int mins = g_batt.battery_charging ? g_batt.battery_minutes_full
                                           : g_batt.battery_minutes;
        if (mins >= 0) {
            p = 0;
            if (mins >= 60) {
                append_num(val, &p, sizeof(val), mins / 60);
                append_txt(val, &p, sizeof(val), "H ");
            }
            append_num(val, &p, sizeof(val), mins % 60);
            append_txt(val, &p, sizeof(val), "M");
            info_row(d, 4, "TIME REMAINING", val);
        } else {
            info_row(d, 4, "TIME REMAINING", "--");
        }
    } else {
        info_row(d, 1, "CHARGE LEVEL", "--");
        info_row(d, 2, "POWER STATE", narrow ? "UNKNOWN" : "NO TRUSTED READING");
        info_row(d, 3, "BATTERY HEALTH", "--");
        info_row(d, 4, "TIME REMAINING", "--");
    }
    if (!g_batt_ok) info_row(d, 5, "AC ADAPTER", "UNAVAILABLE");
    else if (!g_batt.ac_present) info_row(d, 5, "AC ADAPTER", "NOT DECLARED");
    else if (!g_batt.ac_known) info_row(d, 5, "AC ADAPTER", "PRESENT, UNKNOWN");
    else info_row(d, 5, "AC ADAPTER", g_batt.ac_online ? "ONLINE" : "OFFLINE");

    int ny = 86 + 6 * 48 + 10;
    hui_draw_text_px(&d->surf, CONT_X, ny,
                     "LIVE READ-ONLY DATA FROM SYS_SYSTEM_STATUS + ACPI _BIF/_BST.", 10,
                     HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + 18,
                     "POWER MODES AND CHARGE LIMIT HAVE NO RING3 BACKEND YET.", 10,
                     HUI_COLOR_MUTED);
}

static void draw_panels_page(hdesk_t *d)
{
    for (int i = 0; i < 3; i++) pending_row(d, i, g_panel_items[i]);
    int idx = 3, y = 86 + idx * 52, cw = content_w();
    hdesk_fill_rect(d, CONT_X, y, cw, 44, HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, 44, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, CONT_X + 16, y + 8, g_panel_items[3], 12, HUI_COLOR_TEXT);
    hui_draw_text_px(&d->surf, CONT_X + 16, y + 25, "TOAST CORNER - CLICK TO CYCLE", 9,
                     HUI_COLOR_ACCENT);
    text_right(&d->surf, CONT_X + cw - 12, y + 15,
               g_notif_pos_names[g_notif_pos % 4], 12, HUI_COLOR_TEXT);
    int ny = 86 + 4 * 52 + 12;
    hui_draw_text_px(&d->surf, CONT_X, ny,
                     "THE FIRST THREE ITEMS HAVE NO RING3 BACKEND YET.", 10,
                     HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + 18,
                     "NOTIFICATION POSITION IS LIVE: TOP-RIGHT / TOP-LEFT / BOTTOM-RIGHT / BOTTOM-LEFT.", 10,
                     HUI_COLOR_MUTED);
}

static void draw_pending_list(hdesk_t *d, const char *const *items, int n)
{
    for (int i = 0; i < n; i++) pending_row(d, i, items[i]);
    hui_draw_text_px(&d->surf, CONT_X, 86 + n * 52 + 12,
                     "NO RING3 BACKEND YET - ITEMS ARE DISABLED, NOT FAKE SWITCHES.", 10,
                     HUI_COLOR_MUTED);
}

static void draw_page(hdesk_t *d)
{
    int cw = content_w();
    int w = g_win_w, h = g_win_h;
    /* 极端小尺寸（6 窗以上平铺/边缘拖到很小）：与其画出重叠控件，不如明确提示调整窗口。
     * Appearance 页完整滚动见 OPEN-DESK-TINY-REFLOW-01。 */
    if (w < 420 || h < 340) {
        hdesk_fill_rect(d, 0, 0, w, h, HUI_COLOR_WINDOW);
        hdesk_draw_frame(d, 0, 0, w, h, 1, HUI_COLOR_BORDER);
        int ty = h / 2 - 24;
        if (ty < 12) ty = 12;
        hui_draw_text_center_px(&d->surf, 0, ty, w,
                                "SETTINGS WINDOW TOO SMALL", 13, HUI_COLOR_ACCENT);
        hui_draw_text_center_px(&d->surf, 0, ty + 24, w,
                                "RESIZE OR MAXIMIZE TO VIEW CONTROLS", 10,
                                HUI_COLOR_MUTED);
        return;
    }
    /* 左侧导航栏 */
    hdesk_fill_rect(d, 0, 0, 168, h, HUI_COLOR_ROW);
    hdesk_draw_frame(d, 0, 0, 168, h, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, 18, 18, "SETTINGS", 16, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, 18, 42, "HEPUOS 0.69.3 - RING3", 10, HUI_COLOR_MUTED);
    for (int i = 0; i < PG_COUNT; i++) {
        int y = NAV_TOP + i * NAV_STEP;
        int on = (g_page == i);
        if (on) {
            hdesk_fill_rect(d, NAV_X, y, NAV_W, NAV_H, HUI_COLOR_ACCENT);
        } else {
            hdesk_fill_rect(d, NAV_X, y, NAV_W, NAV_H, HUI_COLOR_ROW);
        }
        hui_draw_text_px(&d->surf, NAV_X + 12, y + 12, g_page_names[i], 11,
                         on ? HUI_COLOR_WINDOW : HUI_COLOR_TEXT);
    }
    hui_draw_text_px(&d->surf, 16, h - 26, "UP/DOWN PAGE   ESC EXIT", 10,
                     HUI_COLOR_MUTED);

    /* 右侧内容区 */
    hdesk_fill_rect(d, 168, 0, w - 168, h, HUI_COLOR_WINDOW);
    hui_draw_text_px(&d->surf, CONT_X, 18, g_page_names[g_page], 18, HUI_COLOR_TEXT);
    hui_draw_text_px(&d->surf, CONT_X, 44, g_page_sub[g_page], 10, HUI_COLOR_MUTED);
    hdesk_fill_rect(d, CONT_X, 63, cw, 1, HUI_COLOR_BORDER);

    if (g_page == PG_APPEARANCE) draw_appearance(d);
    else if (g_page == PG_PANELS) draw_panels_page(d);
    else if (g_page == PG_SYSTEM) draw_pending_list(d, g_system_items, 4);
    else if (g_page == PG_ABOUT) {
        hui_sysinfo_t si;
        hui_sysinfo_read(&si);
        char v[96], nb[24];
        int p = 0;
        /* CPU: 核心数 + 型号 */
        itoa(si.cpu_cores, nb, 10);
        for (int i = 0; nb[i]; i++) v[p++] = nb[i];
        const char *c1 = " CORES - ";
        for (int i = 0; c1[i]; i++) v[p++] = c1[i];
        for (int i = 0; si.cpu_model[i] && p < 90; i++) v[p++] = si.cpu_model[i];
        v[p] = 0;
        info_row(d, 0, "OS VERSION", "HEPUOS " HEPU_OS_VERSION);
        info_row(d, 1, "KERNEL", "64-BIT X86_64 SMP");
        info_row(d, 2, "DESKTOP", "/BIN/UDESK64.ELF (RING3)");
        info_row(d, 3, "CPU (LIVE)", v);
        char mt[24], ma[24];
        hui_si_fmt_mem(si.mem_total_kb, mt, sizeof(mt));
        hui_si_fmt_mem(si.mem_avail_kb, ma, sizeof(ma));
        p = 0;
        for (int i = 0; mt[i]; i++) v[p++] = mt[i];
        const char *m1 = " TOTAL - ";
        for (int i = 0; m1[i]; i++) v[p++] = m1[i];
        for (int i = 0; ma[i]; i++) v[p++] = ma[i];
        const char *m2 = " FREE";
        for (int i = 0; m2[i]; i++) v[p++] = m2[i];
        v[p] = 0;
        info_row(d, 4, "MEMORY (LIVE)", v);
        char disp[64];
        p = 0;
        if (si.fb_ok) {
            itoa((int)si.fb_w, nb, 10);
            for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
            disp[p++] = ' '; disp[p++] = 'X'; disp[p++] = ' ';
            itoa((int)si.fb_h, nb, 10);
            for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
            const char *d1 = " - ";
            for (int i = 0; d1[i]; i++) disp[p++] = d1[i];
            itoa((int)si.fb_bpp, nb, 10);
            for (int i = 0; nb[i]; i++) disp[p++] = nb[i];
            const char *d2 = " BPP";
            for (int i = 0; d2[i]; i++) disp[p++] = d2[i];
            disp[p] = 0;
        } else {
            const char *u = "UNAVAILABLE";
            for (int i = 0; u[i]; i++) disp[p++] = u[i];
            disp[p] = 0;
        }
        info_row(d, 5, "DISPLAY (LIVE)", disp);
        uint64_t sec = si.uptime_sec;
        uint64_t hh = sec / 3600u, mm = (sec % 3600u) / 60u, ss = sec % 60u;
        p = 0;
        itoa((int)hh, nb, 10);
        for (int i = 0; nb[i]; i++) v[p++] = nb[i];
        v[p++] = 'H'; v[p++] = ' ';
        if (mm < 10) v[p++] = '0';
        itoa((int)mm, nb, 10);
        for (int i = 0; nb[i]; i++) v[p++] = nb[i];
        v[p++] = 'M'; v[p++] = ' ';
        if (ss < 10) v[p++] = '0';
        itoa((int)ss, nb, 10);
        for (int i = 0; nb[i]; i++) v[p++] = nb[i];
        v[p++] = 'S'; v[p] = 0;
        info_row(d, 6, "UPTIME (LIVE)", v);
        hui_draw_text_px(&d->surf, CONT_X, 86 + 7 * 48 + 8,
                         "LIVE READ-ONLY INFO: /PROC/CPUINFO, /PROC/MEMINFO, /PROC/UPTIME, SYS_FB_DESC.",
                         10, HUI_COLOR_MUTED);
    }
    else if (g_page == PG_DISPLAY) draw_pending_list(d, g_display_items, 4);
    else if (g_page == PG_ACCOUNTS) draw_pending_list(d, g_account_items, 4);
    else if (g_page == PG_BATTERY) draw_battery_page(d);
    else if (g_page == PG_INPUT) draw_pending_list(d, g_input_items, 4);

    /* 底部状态栏：只显示真实生效的设置值 */
    char foot[160];
    int p = 0;
    const char *a = "THEME "; for (; *a; a++) foot[p++] = *a;
    itoa(g_theme, foot + p, 10); while (foot[p]) p++;
    const char *b = "  WALLPAPER "; for (; *b; b++) foot[p++] = *b;
    itoa(g_wallpaper, foot + p, 10); while (foot[p]) p++;
    const char *c = "  LAYOUT "; for (; *c; c++) foot[p++] = *c;
    itoa(g_layout, foot + p, 10); while (foot[p]) p++;
    const char *tb = "  TOPBAR "; for (; *tb; tb++) foot[p++] = *tb;
    itoa(g_topbar, foot + p, 10); while (foot[p]) p++;
    foot[p] = 0;
    hui_draw_text_px(&d->surf, CONT_X, h - 26, foot, 10, HUI_COLOR_MUTED);
}

static void select_page(int pg)
{
    if (pg < 0) pg = 0;
    if (pg >= PG_COUNT) pg = PG_COUNT - 1;
    if (pg == g_page) return;
    g_page = pg;
    g_need_draw = 1;
    if (g_page == PG_BATTERY) poll_battery_status(1);
    printf("[SETTINGS-GUI] page=%d name=%s\n", g_page, g_page_names[g_page]);
}

static void handle_click(int x, int y)
{
    if (g_win_w < 420 || g_win_h < 340) return;
    /* 左栏导航 */
    for (int i = 0; i < PG_COUNT; i++) {
        int ny = NAV_TOP + i * NAV_STEP;
        if (hdesk_hit(x, y, NAV_X, ny, NAV_W, NAV_H)) {
            select_page(i);
            return;
        }
    }
    if (g_page == PG_APPEARANCE) {
        app_lay_t L;
        appearance_layout(&L);
        for (int i = 0; i < 3; i++) {
            int bx = CONT_X + i * (L.theme_w + L.theme_gap);
            if (hdesk_hit(x, y, bx, L.theme_y, L.theme_w, 76)) {
                g_theme = i + 1;
                write_theme(g_theme);
                hui_theme_apply(g_theme);
                g_need_draw = 1;
                printf("[SETTINGS-GUI] theme=%d\n", g_theme);
                return;
            }
        }
        for (int i = 0; i < 6; i++) {
            int bx, by, bw, bh;
            wp_rect(&L, i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                g_wallpaper = i;
                write_wallpaper(i);
                g_need_draw = 1;
                printf("[SETTINGS-GUI] wallpaper=%d\n", i);
                return;
            }
        }
        for (int i = 0; i < 5; i++) {
            int bx, by, bw, bh;
            layout_rect(&L, i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                g_layout = i;
                write_layout(i);
                g_need_draw = 1;
                printf("[SETTINGS-GUI] layout=%d\n", i);
                return;
            }
        }
        for (int i = 0; i < 3; i++) {
            int bx, by, bw, bh;
            topbar_rect(&L, i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                g_topbar = i;
                write_topbar(i);
                g_need_draw = 1;
                printf("[SETTINGS-GUI] topbar=%d\n", i);
                return;
            }
        }
        return;
    }
    if (g_page == PG_PANELS) {
        for (int i = 0; i < 4; i++) {
            if (hdesk_hit(x, y, CONT_X, 86 + i * 52, content_w(), 44)) {
                if (i == 3) {
                    g_notif_pos = (g_notif_pos + 1) % 4;
                    write_notif_pos(g_notif_pos);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] notif_pos=%d name=%s\n",
                           g_notif_pos, g_notif_pos_names[g_notif_pos]);
                } else {
                    printf("[SETTINGS-GUI] disabled page=%d item=%d name=%s\n",
                           g_page, i, g_panel_items[i]);
                }
                return;
            }
        }
        return;
    }
    if (g_page == PG_BATTERY) {
        for (int i = 0; i < 6; i++) {
            if (hdesk_hit(x, y, CONT_X, 86 + i * 48, content_w(), 40)) {
                printf("[SETTINGS-GUI] readonly page=battery item=%d\n", i);
                return;
            }
        }
        return;
    }
    /* 非 Appearance：仅记录禁用的待后端项点击，不改任何状态 */
    const char *const *items = NULL;
    if (g_page == PG_PANELS) items = g_panel_items;
    else if (g_page == PG_SYSTEM) items = g_system_items;
    else if (g_page == PG_DISPLAY) items = g_display_items;
    else if (g_page == PG_ACCOUNTS) items = g_account_items;
    else if (g_page == PG_BATTERY) items = g_battery_items;
    else if (g_page == PG_INPUT) items = g_input_items;
    if (items) {
        for (int i = 0; i < 4; i++) {
            if (hdesk_hit(x, y, CONT_X, 86 + i * 52, content_w(), 44)) {
                printf("[SETTINGS-GUI] disabled page=%d item=%d name=%s\n",
                       g_page, i, items[i]);
                return;
            }
        }
    } else if (g_page == PG_ABOUT) {
        for (int i = 0; i < 6; i++) {
            if (hdesk_hit(x, y, CONT_X, 86 + i * 48, content_w(), 40)) {
                printf("[SETTINGS-GUI] readonly page=about item=%d\n", i);
                return;
            }
        }
    }
}

int main(void)
{
    printf("[SETTINGS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "SETTINGS") != 0) {
        printf("[SETTINGS-GUI] FAIL connect\n");
        return 1;
    }
    hdesk_set_resizable(&d, 1);
    g_theme = read_theme();
    g_wallpaper = read_wallpaper();
    g_layout = read_layout();
    g_topbar = read_topbar();
    g_notif_pos = read_notif_pos();
    poll_battery_status(0);
    hui_theme_apply(g_theme);
    draw_page(&d);
    hdesk_commit(&d);
    printf("[SETTINGS-GUI] READY pid=%d page=%d pages=%d theme=%d wallpaper=%d layout=%d topbar=%d\n",
           getpid(), g_page, PG_COUNT, g_theme, g_wallpaper, g_layout, g_topbar);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[SETTINGS-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == 0x90) select_page(g_page - 1);
                else if (code == 0x91) select_page(g_page + 1);
                else if (g_page == PG_APPEARANCE &&
                         (code == '1' || code == '2' || code == '3')) {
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
                handle_click(x, y);
            }
        }
        if (g_need_draw) {
            draw_page(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        if ((ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if ((ticks % 100) == 0 && g_page == PG_BATTERY) poll_battery_status(1);
        if ((ticks % 100) == 0 && g_page == PG_ABOUT) g_need_draw = 1;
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
