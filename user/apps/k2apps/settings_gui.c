/* ============================================================================
 * HepuOS K2.2 / S2d — settings_gui：ring3 桌面设置中心
 * 8 页壳（Appearance/Panels/System/About/Display/Accounts/Battery/Input）；
 * Appearance 接真实后端（主题/壁纸/布局/顶栏，写 /data/k2_*，desk_shell 读盘重绘）；
 * S3b-3 Accounts 接真实后端（当前用户/角色/本地账户列表/改密）；\n * 其余无后端页仍禁用并标注 PENDING BACKEND；About 为真实只读信息。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_status.h"
#include "hepu/sysinfo.h"
#include "hepu_auth.h"
#include "hepu_display.h"
#include "hepu_systools.h"

#define INIT_W 800
#define INIT_H 540
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define NAV_X 10
#define NAV_W 148
#define NAV_TOP 66
#define NAV_H 36
#define NAV_STEP 44
static int g_cont_x = 184;
static int g_scroll_y;
#define CONT_X g_cont_x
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
    "SIDEBAR, WEATHER, WIDGETS, DOCK AND CLOCK",
    "LANGUAGE, DATE/TIME AND SERVICES",
    "READ-ONLY SYSTEM INFORMATION",
    "SCREEN INFO, SAVER, SHADOWS AND CURSOR",
    "LOCAL ACCOUNTS AND SIGN-IN",
    "BATTERY AND POWER MODES",
    "KEYBOARD, MOUSE AND INPUT METHODS"
};

/* S3c-2c: 高 UI 倍率/小分辨率时逻辑窗口变小，Settings 切紧凑模式。 */
static int settings_compact(void);

static int g_page = PG_APPEARANCE;
static int g_theme = 1;
static int g_wallpaper;
static int g_layout;
static int g_topbar;
static int g_need_draw;
/* S3c-2a: 高级配色（/data/k2_colors.conf：8 强调色 + AUTO + 主题默认，9 背景色板 + 主题默认）。 */
static hui_color_cfg_t g_color_cfg = { HUI_COLOR_ACCENT_THEME, HUI_COLOR_BG_THEME };
static hepu_system_status_t g_batt;
static int g_batt_ok;
static int g_notif_pos;
/* S3e-1 / P2-3: Panels 8 项真实开关（desk_shell 轮询 /data/k2_panel_*，0/1）。 */
#define PANEL_TOGGLE_COUNT 8
#define PANEL_ROW_COUNT 12
static int g_panel_on[PANEL_TOGGLE_COUNT];
static const char *const g_panel_paths[PANEL_TOGGLE_COUNT] = {
    "/data/k2_panel_sidebar", "/data/k2_panel_weather",
    "/data/k2_panel_clock", "/data/k2_panel_widgets",
    "/data/k2_panel_taskbar", "/data/k2_panel_wsdots",
    "/data/k2_panel_island", "/data/k2_panel_control_center"
};
/* S3e-3: Dock 宽/高/图标（单字节选项索引，写盘后 desk_shell 16 tick 热更新）。 */
static int g_dock_idx[3] = {2, 1, 2};
static const char *const g_dock_items[3] = {
    "DOCK WIDTH", "DOCK HEIGHT", "DOCK ICON SIZE"
};
static const char *const g_dock_paths[3] = {
    "/data/k2_dock_width", "/data/k2_dock_height", "/data/k2_dock_icon"
};
static const int g_dock_w_opts[5] = {320, 360, 400, 440, 480};
static const int g_dock_h_opts[4] = {56, 64, 72, 80};
static const int g_dock_i_opts[4] = {36, 40, 44, 48};
static int dock_opt_count(int i) { return i == 0 ? 5 : 4; }
static int dock_opt_val(int i, int idx)
{
    if (i == 0) return g_dock_w_opts[idx % 5];
    if (i == 1) return g_dock_h_opts[idx % 4];
    return g_dock_i_opts[idx % 4];
}
/* S3b-3: Accounts 真实后端（状态/本地账户列表/改密表单）。 */
static hepu_auth_status_t g_acct_st;
static hepu_auth_list_t g_acct_list;
static int g_acct_st_ok;
static int g_acct_list_ok;
static int g_acct_form;
static int g_acct_focus;
static char g_acct_pw[3][64];
static int g_acct_pw_len[3];
static char g_acct_msg[96];
static int g_acct_msg_ok;
/* S3b-5: Input 页 IME 配置（/data/ime.conf，与 desk_shell 共享） */
static int g_ime_mode = 0;
static int g_ime_cand = 9;
static int g_ime_freq = 1;
/* S3c-1: Display 页真实后端（/data/k2_display.conf + SYS_DISPLAY INFO） */
static hui_display_cfg_t g_disp_cfg = { 1, 0, 0 };
static hepu_display_info_t g_disp_info;
static int g_disp_info_ok;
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
static const char *const g_panel_items[PANEL_TOGGLE_COUNT] = {
    "APPS SIDEBAR", "WEATHER CARD", "DESKTOP CLOCK", "DESKTOP WIDGETS",
    "TASKBAR / DOCK", "WORKSPACE DOTS", "DYNAMIC ISLAND", "CONTROL CENTER"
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
static int read_panel_flag(int i)
{
    return read_digit_file(g_panel_paths[i], 0, 1, 1);
}
static void write_panel_flag(int i, int v)
{
    char b[2];
    b[0] = v ? '1' : '0'; b[1] = 0;
    int fd = open(g_panel_paths[i], O_WRONLY | O_CREAT);
    if (fd >= 0) { write(fd, b, 1); close(fd); }
}

static void dock_load_cfg(void)
{
    g_dock_idx[0] = read_digit_file(g_dock_paths[0], 0, 4, 2);
    g_dock_idx[1] = read_digit_file(g_dock_paths[1], 0, 3, 1);
    g_dock_idx[2] = read_digit_file(g_dock_paths[2], 0, 3, 2);
}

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
    int cw = g_win_w - CONT_X - (settings_compact() ? 14 : 16);
    if (cw < 120) cw = 120;
    return cw;
}

static int settings_compact(void)
{
    /* 800x600@100% 下窗口实际约 776x474：<480 即切紧凑+滚动，覆盖 OPEN-DESK-SMALLRES-01。 */
    return g_win_w < 640 || g_win_h < 480;
}

/* S2g/S3c-2a：Appearance 页随内容宽度原生重排（窄窗 3 列换行、强调色/背景色板自动换行，不缩放整张位图）。 */
typedef struct {
    int cw;
    int theme_y, theme_w, theme_gap;
    int wp_title_y, wp_y, wp_cols, wp_w, wp_gap, wp_rows;
    int lay_title_y, lay_btn_y, lay_cols, lay_w, lay_gap, lay_rows;
    int tb_title_y, tb_btn_y, tb_w, tb_gap;
    int ac_title_y, ac_y, ac_dot, ac_gap, ac_cols, ac_rows;
    int ac_auto_x, ac_auto_y, ac_auto_w;
    int ac_theme_x, ac_theme_y, ac_theme_w;
    int ac_pill_h, ac_end_y;
    int bg_title_y, bg_y, bg_sw, bg_gap, bg_cols, bg_rows;
    int bg_theme_x, bg_theme_y, bg_theme_w, bg_theme_h, bg_end_y;
    int desc_y;
} app_lay_t;

static void appearance_layout(app_lay_t *L)
{
    L->cw = content_w();
    L->theme_gap = 12;
    L->theme_w = (L->cw - 2 * L->theme_gap) / 3;
    if (L->theme_w > 180) L->theme_w = 180;
    L->theme_y = 84;

    int y = L->theme_y + 76 + 6;
    L->wp_title_y = y;
    L->wp_cols = L->cw >= 583 ? 6 : 3;
    L->wp_gap = L->wp_cols == 6 ? 11 : 10;
    L->wp_w = (L->cw - (L->wp_cols - 1) * L->wp_gap) / L->wp_cols;
    if (L->wp_w > 88) L->wp_w = 88;
    L->wp_y = y + 18;
    L->wp_rows = (6 + L->wp_cols - 1) / L->wp_cols;
    y = L->wp_y + (L->wp_rows - 1) * 34 + 28;

    L->lay_title_y = y + 6;
    L->lay_btn_y = L->lay_title_y + 18;
    L->lay_cols = L->cw >= 568 ? 5 : 3;
    L->lay_gap = 12;
    L->lay_w = (L->cw - (L->lay_cols - 1) * L->lay_gap) / L->lay_cols;
    if (L->lay_w > 104) L->lay_w = 104;
    L->lay_rows = (5 + L->lay_cols - 1) / L->lay_cols;
    y = L->lay_btn_y + (L->lay_rows - 1) * 34 + 26;

    L->tb_title_y = y + 6;
    L->tb_btn_y = L->tb_title_y + 18;
    L->tb_gap = 12;
    L->tb_w = (L->cw - 2 * L->tb_gap) / 3;
    if (L->tb_w > 124) L->tb_w = 124;
    y = L->tb_btn_y + 26;

    /* 强调色：8 个色块 + AUTO（壁纸取色）/ THEME（主题默认）。 */
    L->ac_title_y = y + 6;
    L->ac_y = L->ac_title_y + 18;
    L->ac_dot = 26;
    L->ac_gap = 10;
    L->ac_cols = L->cw >= 286 ? 8 : 4;
    L->ac_rows = (8 + L->ac_cols - 1) / L->ac_cols;
    L->ac_auto_w = 66;
    L->ac_theme_w = 76;
    L->ac_pill_h = 26;
    int dots_w = L->ac_cols * (L->ac_dot + L->ac_gap) - L->ac_gap;
    int pills_w = L->ac_auto_w + 8 + L->ac_theme_w;
    if (L->cw >= dots_w + 14 + pills_w) {
        L->ac_auto_x = CONT_X + dots_w + 14;
        L->ac_auto_y = L->ac_y;
        L->ac_theme_x = L->ac_auto_x + L->ac_auto_w + 8;
        L->ac_theme_y = L->ac_y;
        L->ac_end_y = L->ac_y + 26;
    } else {
        L->ac_auto_x = CONT_X;
        L->ac_auto_y = L->ac_y + L->ac_rows * 34;
        L->ac_theme_x = L->ac_auto_x + L->ac_auto_w + 8;
        L->ac_theme_y = L->ac_auto_y;
        L->ac_end_y = L->ac_auto_y + 26;
    }

    /* 背景色：9 个 hpdesk 色板 + THEME 复位；窄窗分两行。 */
    L->bg_title_y = L->ac_end_y + 6;
    L->bg_y = L->bg_title_y + 18;
    L->bg_sw = 26;
    L->bg_gap = 10;
    L->bg_cols = L->cw >= 410 ? 9 : (L->cw >= 190 ? 5 : 4);
    L->bg_rows = (9 + L->bg_cols - 1) / L->bg_cols;
    L->bg_theme_w = 76;
    L->bg_theme_h = 26;
    int bg_w = L->bg_cols * (L->bg_sw + L->bg_gap) - L->bg_gap;
    if (L->cw >= 410) {
        L->bg_theme_x = CONT_X + bg_w + 12;
        L->bg_theme_y = L->bg_y;
        L->bg_end_y = L->bg_y + 26;
    } else {
        L->bg_theme_x = CONT_X;
        L->bg_theme_y = L->bg_y + L->bg_rows * 34;
        L->bg_end_y = L->bg_theme_y + 26;
    }
    L->desc_y = L->bg_end_y + 12;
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
    const char *pre = hui_tr("THEME ");
    for (; *pre; pre++) tag[p++] = *pre;
    itoa(idx + 1, tag + p, 10); while (tag[p]) p++;
    if (g_theme == idx + 1 && bw >= 104) {
        const char *cur = hui_tr("  CURRENT");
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
    int fpx = 11;
    while (fpx > 7 && hui_text_width(label, fpx) > w - 6) fpx--;
    hui_draw_text_center_px(&d->surf, x, y + (h - fpx) / 2, w, label, fpx,
                            on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

static void swatch_button(hdesk_t *d, int x, int y, int sz, uint32_t color, int on)
{
    hdesk_fill_rect(d, x, y, sz, sz, color);
    hdesk_draw_frame(d, x, y, sz, sz, on ? 3 : 1,
                     on ? HUI_COLOR_TEXT : HUI_COLOR_BORDER);
}

static void wp_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->wp_cols, row = i / L->wp_cols;
    *x = CONT_X + col * (L->wp_w + L->wp_gap);
    *y = L->wp_y + row * 34;
    *w = L->wp_w; *h = 28;
}

static void layout_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->lay_cols, row = i / L->lay_cols;
    *x = CONT_X + col * (L->lay_w + L->lay_gap);
    *y = L->lay_btn_y + row * 34;
    *w = L->lay_w; *h = 26;
}

static void topbar_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    *x = CONT_X + i * (L->tb_w + L->tb_gap);
    *y = L->tb_btn_y; *w = L->tb_w; *h = 26;
}

static void accent_swatch_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->ac_cols, row = i / L->ac_cols;
    *x = CONT_X + col * (L->ac_dot + L->ac_gap);
    *y = L->ac_y + row * 34;
    *w = L->ac_dot; *h = L->ac_dot;
}

static void bg_swatch_rect(const app_lay_t *L, int i, int *x, int *y, int *w, int *h)
{
    int col = i % L->bg_cols, row = i / L->bg_cols;
    *x = CONT_X + col * (L->bg_sw + L->bg_gap);
    *y = L->bg_y + row * 34;
    *w = L->bg_sw; *h = L->bg_sw;
}

static void info_row(hdesk_t *d, int idx, const char *label, const char *value)
{
    int cmp = settings_compact();
    int y = cmp ? 70 + idx * 34 : 86 + idx * 48;
    int rh = cmp ? 28 : 40;
    int cw = content_w();
    hdesk_fill_rect(d, CONT_X, y, cw, rh, HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, rh, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, CONT_X + 12, y + (cmp ? 8 : 13), label,
                     cmp ? 10 : 11, HUI_COLOR_MUTED);
    text_right(&d->surf, CONT_X + cw - 10, y + (cmp ? 8 : 12), value,
               cmp ? 11 : 12, HUI_COLOR_TEXT);
}

static void draw_appearance(hdesk_t *d)
{
    app_lay_t L;
    appearance_layout(&L);
    int cw = L.cw;
    hui_draw_text_px(&d->surf, CONT_X, 70, "THEME", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < 3; i++) rect_button(d, &L, i, L.theme_y);

    hui_draw_text_px(&d->surf, CONT_X, L.wp_title_y, "WALLPAPER - CLICK A STYLE", 11, HUI_COLOR_MUTED);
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

    hui_draw_text_px(&d->surf, CONT_X, L.ac_title_y,
                     "ACCENT COLOR - CLICK A SWATCH, AUTO OR THEME", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < HUI_ACCENT_PRESET_COUNT; i++) {
        int bx, by, bw, bh;
        accent_swatch_rect(&L, i, &bx, &by, &bw, &bh);
        swatch_button(d, bx, by, bw, hui_accent_presets[i], g_color_cfg.accent == i);
    }
    pill_button(d, L.ac_auto_x, L.ac_auto_y, L.ac_auto_w, L.ac_pill_h,
                "AUTO", g_color_cfg.accent == HUI_COLOR_ACCENT_AUTO);
    pill_button(d, L.ac_theme_x, L.ac_theme_y, L.ac_theme_w, L.ac_pill_h,
                "THEME", g_color_cfg.accent == HUI_COLOR_ACCENT_THEME);

    hui_draw_text_px(&d->surf, CONT_X, L.bg_title_y,
                     "BACKGROUND COLOR - APPLIES TO SOLID WALLPAPER", 11, HUI_COLOR_MUTED);
    for (int i = 0; i < HUI_BG_PRESET_COUNT; i++) {
        int bx, by, bw, bh;
        bg_swatch_rect(&L, i, &bx, &by, &bw, &bh);
        swatch_button(d, bx, by, bw, hui_bg_presets[i], g_color_cfg.bg == i);
    }
    pill_button(d, L.bg_theme_x, L.bg_theme_y, L.bg_theme_w, L.bg_theme_h,
                "THEME", g_color_cfg.bg == HUI_COLOR_BG_THEME);

    int dy = L.desc_y;
    if (dy + 46 < g_win_h - 30) {
        if (cw >= 360) {
            hui_draw_text_px(&d->surf, CONT_X, dy,
                             "AUTO SAMPLES WALLPAPER HUE   THEME USES THE THEME ACCENT", 10,
                             HUI_COLOR_MUTED);
            hui_draw_text_px(&d->surf, CONT_X, dy + 18,
                             "BACKGROUND SWATCH ALSO SELECTS SOLID WALLPAPER", 10,
                             HUI_COLOR_TEXT);
        } else {
            hui_draw_text_px(&d->surf, CONT_X, dy,
                             "AUTO: WALLPAPER HUE   THEME: DEFAULT", 10, HUI_COLOR_MUTED);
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

/* P2-3: 12 行（8 开关 + NOTIFICATIONS + Dock WIDTH/HEIGHT/ICON）统一紧凑行高，
 * 100% 窗口可完整显示 12 行；200% 紧凑模式仍由 compact_scroll_max 滚动。 */
static void panel_row_geom(int i, int *x, int *y, int *w, int *h)
{
    *x = CONT_X;
    *y = 70 + i * 34;
    *w = content_w();
    *h = 30;
}

static void draw_panels_page(hdesk_t *d)
{
    int cmp = settings_compact();
    for (int i = 0; i < PANEL_ROW_COUNT; i++) {
        int x, y, w, h;
        panel_row_geom(i, &x, &y, &w, &h);
        hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_ROW);
        hdesk_draw_frame(d, x, y, w, h, 1, HUI_COLOR_BORDER);
        int lf = cmp ? 10 : 11;
        int lh = cmp ? 8 : 9;
        if (i < PANEL_TOGGLE_COUNT) {
            hui_draw_text_px(&d->surf, x + 12, y + 9, g_panel_items[i],
                             lf, HUI_COLOR_TEXT);
            int pw = 54, ph = 20;
            int px = x + w - 12 - pw, py = y + (h - ph) / 2;
            int on = g_panel_on[i];
            hdesk_fill_rect(d, px, py, pw, ph, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
            hdesk_draw_frame(d, px, py, pw, ph, 1, on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
            hui_draw_text_center_px(&d->surf, px, py + 5, pw, on ? "ON" : "OFF", 10,
                                    on ? hui_color_on_accent(HUI_COLOR_ACCENT)
                                       : HUI_COLOR_MUTED);
        } else if (i == PANEL_TOGGLE_COUNT) {
            hui_draw_text_px(&d->surf, x + 12, y + 2, "NOTIFICATIONS",
                             lf, HUI_COLOR_TEXT);
            hui_draw_text_px(&d->surf, x + 12, y + 15,
                             "TOAST CORNER - CLICK TO CYCLE", lh,
                             HUI_COLOR_ACCENT);
            text_right(&d->surf, x + w - 12, y + 9,
                       g_notif_pos_names[g_notif_pos % 4], lf, HUI_COLOR_TEXT);
        } else {
            int k = i - (PANEL_TOGGLE_COUNT + 1);
            hui_draw_text_px(&d->surf, x + 12, y + 2, g_dock_items[k],
                             lf, HUI_COLOR_TEXT);
            hui_draw_text_px(&d->surf, x + 12, y + 15,
                             "CLICK TO CYCLE - LIVE", lh, HUI_COLOR_ACCENT);
            char val[24];
            int p = 0;
            itoa(dock_opt_val(k, g_dock_idx[k]), val, 10);
            while (val[p]) p++;
            append_txt(val, &p, (int)sizeof(val), " PX");
            text_right(&d->surf, x + w - 12, y + 9, val, lf, HUI_COLOR_TEXT);
        }
    }
    int ny = 70 + PANEL_ROW_COUNT * 34 + 2;
    hui_draw_text_px(&d->surf, CONT_X, ny,
                     "PANEL SWITCHES ARE LIVE: /DATA/K2_PANEL_* (DESKTOP APPLIES WITHIN 1 S).",
                     cmp ? 8 : 9, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + (cmp ? 12 : 14),
                     "ISLAND = CLOCK ISLAND ONLY; CONTROL CENTER = GEAR BUTTON IN TOP BAR.",
                     cmp ? 8 : 9, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + (cmp ? 24 : 28),
                     "DOCK WIDTH / HEIGHT / ICON: CLICK ROW TO CYCLE - LIVE VIA /DATA/K2_DOCK_*.",
                     cmp ? 8 : 9, HUI_COLOR_MUTED);
}

/* ===================== S3b-4 / S3d-2: System 页真实后端 ===================== */
static int read_lang_is_zh(void) { return hui_lang_is_zh(); }

/* S3d-2：System 页只读/受控后端全部走 SYS_SYSTOOLS(267)，不造假设备/假更新。 */
#define SYS_ROW_Y0   86
#define SYS_ROW_STEP 50
#define SYS_ROW_H    42
static int g_ss_overlay;          /* 0=none 1=registry 2=associations */
static int g_ss_overlay_scroll;
static char g_ss_msg[160];
static int g_ss_msg_ok;
static int g_ss_dev_rc, g_ss_disk_rc, g_ss_reg_rc, g_ss_assoc_rc, g_ss_clock_rc;
static hepu_sys_devices_t  g_ss_dev;
static hepu_sys_disk_t     g_ss_disk;
static hepu_sys_registry_t g_ss_reg;
static hepu_sys_assoc_list_t g_ss_assoc;
static hepu_sys_clock_t    g_ss_clock;

static void sys_zero(void *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++) ((uint8_t *)p)[i] = 0;
}

static void sys_append(char *buf, int *p, const char *s)
{
    while (*s && *p < 158) buf[(*p)++] = *s++;
    buf[*p] = 0;
}

static void sys_append_int(char *buf, int *p, int v, int minw)
{
    char tmp[16];
    int n = 0, neg = 0;
    if (v < 0) { neg = 1; v = -v; }
    do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v > 0);
    if (neg) tmp[n++] = '-';
    while (n < minw) tmp[n++] = '0';
    while (n > 0 && *p < 158) buf[(*p)++] = tmp[--n];
    buf[*p] = 0;
}

static void sys_append_u64(char *buf, int *p, uint64_t v)
{
    char tmp[24];
    int n = 0;
    do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v > 0);
    while (n > 0 && *p < 158) buf[(*p)++] = tmp[--n];
    buf[*p] = 0;
}

static void sys_draw_raw_clip(hui_surf_t *s, int x, int y, const char *t, int px,
                              uint32_t col, int maxw)
{
    if (!t || maxw < 8) return;
    char b[160];
    int n = 0;
    while (t[n] && n < 159) {
        b[n] = t[n]; b[n + 1] = 0;
        if (hui_text_width_raw(b, px) > maxw) { b[n] = 0; break; }
        n++;
    }
    if (b[0]) hui_draw_text_px_raw(s, x, y, b, px, col);
}

static void sys_text_right_raw(hui_surf_t *s, int right_x, int y, const char *t,
                               int px, uint32_t col, int maxw)
{
    if (!t || !t[0]) return;
    int tw = hui_text_width_raw(t, px);
    if (tw <= maxw) hui_draw_text_px_raw(s, right_x - tw, y, t, px, col);
    else sys_draw_raw_clip(s, right_x - maxw, y, t, px, col, maxw);
}

static int sys_row_y(int idx) { return SYS_ROW_Y0 + idx * SYS_ROW_STEP; }

static void sys_row_rect(int idx, int *ry, int *rh)
{
    *ry = sys_row_y(idx);
    *rh = SYS_ROW_H;
}

static void sys_action_btn_rect(int row, int bw, int *bx, int *by, int *bw_o, int *bh)
{
    int cw = content_w();
    int bhv = 26;
    *bw_o = bw;
    *bh = bhv;
    *by = sys_row_y(row) + (SYS_ROW_H - bhv) / 2;
    *bx = CONT_X + cw - 12 - bw;
}

static void sys_lang_btn_rect(int i, int *bx, int *by, int *bw, int *bh)
{
    int cw = content_w();
    *bw = 112;
    *bh = 28;
    *by = sys_row_y(0) + (SYS_ROW_H - *bh) / 2;
    *bx = CONT_X + cw - 12 - (2 - i) * (*bw + 8);
}

static void set_system_language(int lang)
{
    hepu_auth_setlang_t req;
    sys_zero(&req, sizeof(req));
    req.abi = HEPU_AUTH_ABI;
    req.lang = (uint32_t)lang;
    int64_t rc = syscall2(SYS_AUTH, HEPU_AUTH_CMD_SET_LANG,
                          (uint64_t)(uintptr_t)&req);
    if (rc == 0) {
        hui_lang_reload();
        g_need_draw = 1;
        printf("[SETTINGS-GUI] language=%s\n", lang == HEPU_AUTH_LANG_ZH ? "zh" : "en");
    } else {
        printf("[SETTINGS-GUI] language change FAIL rc=%d\n", (int)rc);
    }
}

static void system_tools_refresh(int log_it)
{
    sys_zero(&g_ss_dev, sizeof(g_ss_dev));
    sys_zero(&g_ss_disk, sizeof(g_ss_disk));
    sys_zero(&g_ss_reg, sizeof(g_ss_reg));
    sys_zero(&g_ss_assoc, sizeof(g_ss_assoc));
    sys_zero(&g_ss_clock, sizeof(g_ss_clock));
    g_ss_dev_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DEV_SNAPSHOT,
                                (uint64_t)(uintptr_t)&g_ss_dev);
    g_ss_disk_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DISK_SNAPSHOT,
                                 (uint64_t)(uintptr_t)&g_ss_disk);
    g_ss_reg_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_REG_SNAPSHOT,
                                (uint64_t)(uintptr_t)&g_ss_reg);
    g_ss_assoc_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_ASSOC_SNAPSHOT,
                                  (uint64_t)(uintptr_t)&g_ss_assoc);
    g_ss_clock_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_CLOCK_SNAPSHOT,
                                  (uint64_t)(uintptr_t)&g_ss_clock);
    if (log_it) {
        printf("[SETTINGS-GUI] system tools rc dev=%d disk=%d reg=%d assoc=%d clock=%d backend=%d drivers=%d/%d reg_n=%d assoc_n=%d\n",
               g_ss_dev_rc, g_ss_disk_rc, g_ss_reg_rc, g_ss_assoc_rc, g_ss_clock_rc,
               g_ss_disk.storage_backend, (int)g_ss_dev.driver_active,
               (int)g_ss_dev.driver_count, (int)g_ss_reg.count, (int)g_ss_assoc.count);
    }
}

static void system_storage_action(int mount)
{
    int64_t rc = syscall2(SYS_SYSTOOLS,
                          mount ? HEPU_SYS_CMD_USB_MOUNT : HEPU_SYS_CMD_USB_UMOUNT, 0);
    system_tools_refresh(0);
    int p = 0;
    g_ss_msg[0] = 0;
    if (rc == 0) {
        g_ss_msg_ok = 1;
        sys_append(g_ss_msg, &p, mount ? "USB STORAGE MOUNTED" : "USB STORAGE UNMOUNTED");
    } else {
        g_ss_msg_ok = 0;
        sys_append(g_ss_msg, &p, mount ? "MOUNT USB FAILED - NO USB STORAGE"
                                       : "UNMOUNT USB FAILED");
        sys_append(g_ss_msg, &p, " rc=");
        sys_append_int(g_ss_msg, &p, (int)rc, 1);
    }
    g_need_draw = 1;
    printf("[SETTINGS-GUI] systools usb %s rc=%d backend=%d init=%d\n",
           mount ? "mount" : "umount", (int)rc, g_ss_disk.storage_backend,
           g_ss_disk.storage_initialized);
}

static void system_overlay_open(int which)
{
    int rc;
    if (which == 1)
        rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_REG_SNAPSHOT,
                           (uint64_t)(uintptr_t)&g_ss_reg);
    else
        rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_ASSOC_SNAPSHOT,
                           (uint64_t)(uintptr_t)&g_ss_assoc);
    if (which == 1) g_ss_reg_rc = rc; else g_ss_assoc_rc = rc;
    if (rc != 0) {
        int p = 0;
        g_ss_msg_ok = 0; g_ss_msg[0] = 0;
        sys_append(g_ss_msg, &p, which == 1 ? "REGISTRY SNAPSHOT FAILED rc="
                                            : "ASSOC SNAPSHOT FAILED rc=");
        sys_append_int(g_ss_msg, &p, rc, 1);
        g_need_draw = 1;
        printf("[SETTINGS-GUI] systools overlay=%d rc=%d FAIL\n", which, rc);
        return;
    }
    g_ss_overlay = which;
    g_ss_overlay_scroll = 0;
    g_scroll_y = 0;
    g_need_draw = 1;
    printf("[SETTINGS-GUI] systools overlay=%d count=%d\n", which,
           which == 1 ? (int)g_ss_reg.count : (int)g_ss_assoc.count);
}

static void system_overlay_box(int *bx, int *by, int *bw, int *bh)
{
    int cw = content_w();
    *bx = CONT_X;
    *bw = cw;
    *by = 80;
    int bottom;
    if (settings_compact()) {
        int vy = 54, vh = g_win_h - 54 - 14;
        if (vh < 80) vh = 80;
        bottom = vy + vh - 6 + g_scroll_y;
    } else {
        bottom = g_win_h - 32;
        if (bottom > 500) bottom = 500;
    }
    int h = bottom - *by;
    if (h < 120) h = 120;
    *bh = h;
}

static void system_overlay_close_rect(int *cx, int *cy, int *cw, int *ch)
{
    int bx, by, bw, bh;
    system_overlay_box(&bx, &by, &bw, &bh);
    int compact = settings_compact();
    *cw = compact ? 76 : 88;
    *ch = compact ? 20 : 24;
    *cx = bx + bw - 12 - *cw;
    *cy = by + bh - 10 - *ch;
}

static int system_overlay_rows(void)
{
    int bx, by, bw, bh, cx, cy, cw, ch;
    system_overlay_box(&bx, &by, &bw, &bh);
    system_overlay_close_rect(&cx, &cy, &cw, &ch);
    int list_y0 = by + (settings_compact() ? 42 : 48);
    int list_bottom = cy - 8;
    int rh = settings_compact() ? 18 : 22;
    int rows = (list_bottom - list_y0) / rh;
    return rows > 0 ? rows : 1;
}

static void system_overlay_scroll_by(int d)
{
    int n = (g_ss_overlay == 1) ? (int)g_ss_reg.count : (int)g_ss_assoc.count;
    int rows = system_overlay_rows();
    int maxs = n - rows;
    if (maxs < 0) maxs = 0;
    g_ss_overlay_scroll += d;
    if (g_ss_overlay_scroll < 0) g_ss_overlay_scroll = 0;
    if (g_ss_overlay_scroll > maxs) g_ss_overlay_scroll = maxs;
    g_need_draw = 1;
}

static void system_overlay_click(int x, int y)
{
    if (settings_compact()) y += g_scroll_y;
    int cx, cy, cw, ch;
    system_overlay_close_rect(&cx, &cy, &cw, &ch);
    if (hdesk_hit(x, y, cx, cy, cw, ch)) {
        printf("[SETTINGS-GUI] systools overlay=%d closed\n", g_ss_overlay);
        g_ss_overlay = 0;
        g_need_draw = 1;
    }
}

static void system_format_storage(char *buf, int max)
{
    int p = 0; buf[0] = 0;
    if (g_ss_disk_rc != 0) { sys_append(buf, &p, "UNAVAILABLE"); return; }
    sys_append(buf, &p, g_ss_disk.storage_backend == 1 ? "USB" : "SYSTEM DISK");
    if (g_ss_disk.ext2_mounted) sys_append(buf, &p, " EXT2");
    else if (g_ss_disk.mbr_ok) sys_append(buf, &p, " MBR");
    if (g_ss_disk.fs_info_ok && g_ss_disk.block_size > 0) {
        uint64_t bytes = g_ss_disk.total_blocks * (uint64_t)g_ss_disk.block_size;
        uint64_t mb = bytes / (1024u * 1024u);
        if (mb >= 1024) {
            sys_append(buf, &p, " ");
            sys_append_u64(buf, &p, mb / 1024);
            sys_append(buf, &p, ".");
            uint64_t frac = ((mb % 1024) * 10) / 1024;
            sys_append_u64(buf, &p, frac);
            sys_append(buf, &p, " GB");
        } else {
            sys_append(buf, &p, " ");
            sys_append_u64(buf, &p, mb);
            sys_append(buf, &p, " MB");
        }
    } else if (g_ss_disk.total_sectors > 0) {
        uint64_t mb = ((uint64_t)g_ss_disk.total_sectors *
                       (uint64_t)(g_ss_disk.sector_size ? g_ss_disk.sector_size : 512)) /
                      (1024u * 1024u);
        sys_append(buf, &p, " ");
        sys_append_u64(buf, &p, mb);
        sys_append(buf, &p, " MB");
    }
    if (p >= max - 1) buf[max - 1] = 0;
}

static void system_format_clock(char *buf, int max)
{
    static const char *const wd[8] = { "?", "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    int p = 0; buf[0] = 0;
    if (g_ss_clock_rc != 0) { sys_append(buf, &p, "UNAVAILABLE"); return; }
    sys_append_int(buf, &p, g_ss_clock.year, 4); sys_append(buf, &p, "-");
    sys_append_int(buf, &p, g_ss_clock.month, 2); sys_append(buf, &p, "-");
    sys_append_int(buf, &p, g_ss_clock.day, 2); sys_append(buf, &p, " ");
    int w = g_ss_clock.weekday;
    if (w < 1 || w > 7) w = 0;
    sys_append(buf, &p, wd[w]); sys_append(buf, &p, " ");
    sys_append_int(buf, &p, g_ss_clock.hour, 2); sys_append(buf, &p, ":");
    sys_append_int(buf, &p, g_ss_clock.minute, 2); sys_append(buf, &p, ":");
    sys_append_int(buf, &p, g_ss_clock.second, 2); sys_append(buf, &p, " UTC");
    int off = g_ss_clock.utc_offset_min;
    if (off < 0) { sys_append(buf, &p, "-"); off = -off; }
    else sys_append(buf, &p, "+");
    sys_append_int(buf, &p, off / 60, 1);
    if (off % 60) { sys_append(buf, &p, ":"); sys_append_int(buf, &p, off % 60, 2); }
    if (p >= max - 1) buf[max - 1] = 0;
}

static void system_draw_row_bg(hdesk_t *d, int row, int alt)
{
    int cw = content_w();
    int y, h;
    sys_row_rect(row, &y, &h);
    hdesk_fill_rect(d, CONT_X, y, cw, h, alt ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, h, 1, HUI_COLOR_BORDER);
}

static void system_draw_overlay(hdesk_t *d)
{
    if (!g_ss_overlay) return;
    int bx, by, bw, bh, cx, cy, cw, ch;
    system_overlay_box(&bx, &by, &bw, &bh);
    system_overlay_close_rect(&cx, &cy, &cw, &ch);
    int compact = settings_compact();
    hdesk_fill_rect(d, bx, by, bw, bh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, bx, by, bw, bh, 2, HUI_COLOR_ACCENT);
    int tpx = compact ? 11 : 12;
    if (g_ss_overlay == 1) {
        hui_draw_text_px(&d->surf, bx + 12, by + 9, "REGISTRY", tpx, HUI_COLOR_ACCENT);
        int tx = bx + 12 + hui_text_width("REGISTRY", tpx);
        char rest[160]; int p = 0;
        sys_append(rest, &p, "   ");
        sys_append_int(rest, &p, (int)g_ss_reg.total, 1);
        sys_append(rest, &p, " ENTRIES");
        sys_draw_raw_clip(&d->surf, tx, by + 9, rest, tpx, HUI_COLOR_ACCENT,
                          bw - (tx - bx) - 12);
    } else {
        hui_draw_text_px(&d->surf, bx + 12, by + 9, "FILE ASSOCIATIONS", tpx, HUI_COLOR_ACCENT);
        int tx = bx + 12 + hui_text_width("FILE ASSOCIATIONS", tpx);
        char rest[160]; int p = 0;
        sys_append(rest, &p, "   ");
        sys_append_int(rest, &p, (int)g_ss_assoc.count, 1);
        sys_append(rest, &p, " RULES");
        sys_draw_raw_clip(&d->surf, tx, by + 9, rest, tpx, HUI_COLOR_ACCENT,
                          bw - (tx - bx) - 12);
    }
    const char *sub = g_ss_overlay == 1
        ? "KEY = VALUE  READ-ONLY LIVE VIEW (SYS_SYSTOOLS 267)"
        : "EXT -> APP  READ-ONLY; * = REGISTRY OVERRIDE";
    hui_draw_text_px(&d->surf, bx + 12, by + (compact ? 25 : 28), sub,
                     compact ? 8 : 9, HUI_COLOR_MUTED);
    int list_y0 = by + (compact ? 42 : 48);
    int rh = compact ? 18 : 22;
    int rows = system_overlay_rows();
    int n = (g_ss_overlay == 1) ? (int)g_ss_reg.count : (int)g_ss_assoc.count;
    int start = g_ss_overlay_scroll;
    if (start < 0) start = 0;
    int maxs = n - rows; if (maxs < 0) maxs = 0;
    if (start > maxs) start = maxs;
    if (n == 0) {
        hui_draw_text_center_px(&d->surf, bx + 8, list_y0 + (compact ? 24 : 32), bw - 16,
                                g_ss_overlay == 1 ? "NO REGISTRY ENTRIES"
                                                  : "NO FILE ASSOCIATIONS",
                                compact ? 10 : 11, HUI_COLOR_MUTED);
    }
    for (int i = 0; i < rows; i++) {
        int idx = start + i;
        if (idx >= n) break;
        int ry = list_y0 + i * rh;
        hdesk_fill_rect(d, bx + 8, ry, bw - 16, rh - 2,
                        (i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
        if (g_ss_overlay == 1) {
            char line[176]; int lp = 0;
            sys_append(line, &lp, g_ss_reg.items[idx].key);
            sys_append(line, &lp, " = ");
            sys_append(line, &lp, g_ss_reg.items[idx].value[0] ? g_ss_reg.items[idx].value : "(empty)");
            sys_draw_raw_clip(&d->surf, bx + 14, ry + (rh - 2 - (compact ? 9 : 10)) / 2,
                              line, compact ? 9 : 10, HUI_COLOR_TEXT, bw - 28);
        } else {
            int ty = ry + (rh - 2 - (compact ? 9 : 10)) / 2;
            sys_draw_raw_clip(&d->surf, bx + 14, ty, g_ss_assoc.items[idx].ext,
                              compact ? 9 : 10, HUI_COLOR_ACCENT, 54);
            hui_draw_text_px_raw(&d->surf, bx + 72, ty, "->", compact ? 9 : 10,
                                 HUI_COLOR_MUTED);
            char right[160]; int rp = 0;
            sys_append(right, &rp, g_ss_assoc.items[idx].app);
            if (g_ss_assoc.items[idx].overridden) sys_append(right, &rp, "  * REGISTRY");
            sys_draw_raw_clip(&d->surf, bx + 96, ty, right, compact ? 9 : 10,
                              g_ss_assoc.items[idx].overridden ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT,
                              bw - 110);
        }
    }
    if (n > rows) {
        char range[160]; int rp = 0;
        int last = start + rows; if (last > n) last = n;
        sys_append_int(range, &rp, start + 1, 1);
        sys_append(range, &rp, "-");
        sys_append_int(range, &rp, last, 1);
        sys_append(range, &rp, " / ");
        sys_append_int(range, &rp, n, 1);
        sys_draw_raw_clip(&d->surf, bx + 12, cy + (ch - 10) / 2, range,
                          compact ? 9 : 10, HUI_COLOR_MUTED, bw - cw - 40);
    }
    hui_draw_text_px(&d->surf, bx + 12, cy + (ch - 10) / 2, "UP/DOWN SCROLL  ESC CLOSE",
                     compact ? 9 : 10, HUI_COLOR_MUTED);
    pill_button(d, cx, cy, cw, ch, "CLOSE", 1);
}

static void draw_system_page(hdesk_t *d)
{
    int cw = content_w();
    int compact = settings_compact();
    /* 0: LANGUAGE */
    system_draw_row_bg(d, 0, 0);
    int ry0 = sys_row_y(0);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry0 + (SYS_ROW_H - 12) / 2,
                     "LANGUAGE", 12, HUI_COLOR_TEXT);
    int cur_zh = read_lang_is_zh();
    static const char *const names[2] = { "English", "简体中文" };
    for (int i = 0; i < 2; i++) {
        int bx, by, bw, bh;
        sys_lang_btn_rect(i, &bx, &by, &bw, &bh);
        int on = (i == 1) ? cur_zh : !cur_zh;
        pill_button(d, bx, by, bw, bh, names[i], on);
    }

    /* 1: STORAGE + MOUNT/UNMOUNT USB */
    system_draw_row_bg(d, 1, 1);
    int ry = sys_row_y(1);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "STORAGE", 12, HUI_COLOR_TEXT);
    int sbx, sby, sbw, sbh;
    sys_action_btn_rect(1, 122, &sbx, &sby, &sbw, &sbh);
    int usb_on = (g_ss_disk_rc == 0 && g_ss_disk.storage_backend == 1);
    pill_button(d, sbx, sby, sbw, sbh, usb_on ? "UNMOUNT USB" : "MOUNT USB", usb_on);
    char val[160];
    system_format_storage(val, (int)sizeof(val));
    int vx_right = sbx - 10;
    int vmax = vx_right - (CONT_X + 150);
    if (vmax < 40) vmax = 40;
    sys_text_right_raw(&d->surf, vx_right, ry + (SYS_ROW_H - 10) / 2, val, 10,
                       g_ss_disk_rc == 0 ? HUI_COLOR_TEXT : HUI_COLOR_ERR, vmax);

    /* 2: REGISTRY + VIEW */
    system_draw_row_bg(d, 2, 0);
    ry = sys_row_y(2);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "REGISTRY", 12, HUI_COLOR_TEXT);
    int vbx, vby, vbw, vbh;
    sys_action_btn_rect(2, 74, &vbx, &vby, &vbw, &vbh);
    pill_button(d, vbx, vby, vbw, vbh, "VIEW", 0);
    char rv[160]; int rp = 0;
    if (g_ss_reg_rc == 0) {
        sys_append_int(rv, &rp, (int)g_ss_reg.total, 1);
        sys_append(rv, &rp, " ENTRIES");
    } else sys_append(rv, &rp, "UNAVAILABLE");
    sys_text_right_raw(&d->surf, vbx - 10, ry + (SYS_ROW_H - 10) / 2, rv, 10,
                       g_ss_reg_rc == 0 ? HUI_COLOR_TEXT : HUI_COLOR_ERR, vbx - 10 - (CONT_X + 150));

    /* 3: FILE ASSOCIATIONS + VIEW */
    system_draw_row_bg(d, 3, 1);
    ry = sys_row_y(3);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "FILE ASSOCIATIONS", 12, HUI_COLOR_TEXT);
    sys_action_btn_rect(3, 74, &vbx, &vby, &vbw, &vbh);
    pill_button(d, vbx, vby, vbw, vbh, "VIEW", 0);
    rp = 0; rv[0] = 0;
    if (g_ss_assoc_rc == 0) {
        int ov = 0;
        for (unsigned k = 0; k < g_ss_assoc.count && k < HEPU_SYS_ASSOC_MAX; k++)
            if (g_ss_assoc.items[k].overridden) ov++;
        sys_append_int(rv, &rp, (int)g_ss_assoc.count, 1);
        sys_append(rv, &rp, " RULES");
        if (ov) { sys_append(rv, &rp, " ("); sys_append_int(rv, &rp, ov, 1); sys_append(rv, &rp, " OVERRIDE)"); }
    } else sys_append(rv, &rp, "UNAVAILABLE");
    sys_text_right_raw(&d->surf, vbx - 10, ry + (SYS_ROW_H - 10) / 2, rv, 10,
                       g_ss_assoc_rc == 0 ? HUI_COLOR_TEXT : HUI_COLOR_ERR,
                       vbx - 10 - (CONT_X + 200));

    /* 4: DRIVERS (read-only) */
    system_draw_row_bg(d, 4, 0);
    ry = sys_row_y(4);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "DRIVERS", 12, HUI_COLOR_TEXT);
    rp = 0; rv[0] = 0;
    if (g_ss_dev_rc == 0) {
        sys_append_int(rv, &rp, (int)g_ss_dev.driver_active, 1);
        sys_append(rv, &rp, " ACTIVE / ");
        sys_append_int(rv, &rp, (int)g_ss_dev.driver_count, 1);
        sys_append(rv, &rp, " TOTAL");
    } else sys_append(rv, &rp, "UNAVAILABLE");
    sys_text_right_raw(&d->surf, CONT_X + cw - 14, ry + (SYS_ROW_H - 10) / 2, rv, 10,
                       g_ss_dev_rc == 0 ? HUI_COLOR_TEXT : HUI_COLOR_ERR, cw - 170);

    /* 5: DATE & TIME (read-only live clock) */
    system_draw_row_bg(d, 5, 1);
    ry = sys_row_y(5);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "DATE & TIME", 12, HUI_COLOR_TEXT);
    system_format_clock(val, (int)sizeof(val));
    sys_text_right_raw(&d->surf, CONT_X + cw - 14, ry + (SYS_ROW_H - 10) / 2, val, 10,
                       g_ss_clock_rc == 0 ? HUI_COLOR_TEXT : HUI_COLOR_ERR, cw - 180);

    /* 6: SYSTEM UPDATE — 诚实不可用：无在线更新源 */
    system_draw_row_bg(d, 6, 0);
    ry = sys_row_y(6);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "SYSTEM UPDATE", 12, HUI_COLOR_TEXT);
    text_right(&d->surf, CONT_X + cw - 14, ry + (SYS_ROW_H - 10) / 2,
               "NO ONLINE UPDATE SOURCE", 10, HUI_COLOR_MUTED);
    /* 7: SERVICES & STARTUP — 仍待后端 */
    system_draw_row_bg(d, 7, 1);
    ry = sys_row_y(7);
    hui_draw_text_px(&d->surf, CONT_X + 16, ry + (SYS_ROW_H - 12) / 2,
                     "SERVICES & STARTUP", 12, HUI_COLOR_TEXT);
    text_right(&d->surf, CONT_X + cw - 14, ry + (SYS_ROW_H - 10) / 2,
               "PENDING BACKEND", 10, HUI_COLOR_MUTED);

    /* 状态/说明行 */
    if (g_ss_msg[0]) {
        sys_draw_raw_clip(&d->surf, CONT_X + 2, 486, g_ss_msg, 10,
                          g_ss_msg_ok ? HUI_COLOR_OK : HUI_COLOR_ERR, cw - 4);
    } else {
        hui_draw_text_px(&d->surf, CONT_X + 2, 486,
                         "LIVE VIA SYS_SYSTOOLS 267: STORAGE / REGISTRY / ASSOCIATIONS / DRIVERS / CLOCK.",
                         compact ? 8 : 10, HUI_COLOR_MUTED);
    }
    if (g_ss_overlay) system_draw_overlay(d);
}

/* ===================== S3b-5: Input 页 IME 真实后端 ===================== */
static void ime_input_load(void)
{
    hui_ime_cfg_load(&g_ime_mode, &g_ime_cand, &g_ime_freq);
}

static void ime_input_save_log(const char *why)
{
    int rc = hui_ime_cfg_save(g_ime_mode, g_ime_cand, g_ime_freq);
    printf("[SETTINGS-GUI] ime %s mode=%s candidates=%d freq=%s save=%s\n",
           why, g_ime_mode ? "zh" : "en", g_ime_cand,
           g_ime_freq ? "on" : "off", rc == 0 ? "ok" : "FAIL");
    g_need_draw = 1;
}

static void input_btn_rect(int row, int i, int n, int bw, int *bx, int *by,
                           int *ow, int *oh)
{
    int cw = content_w();
    *ow = bw;
    *oh = 28;
    *by = 86 + row * 52 + (44 - *oh) / 2;
    *bx = CONT_X + cw - 12 - (n - i) * (bw + 8);
}

static void draw_input_row(hdesk_t *d, int row, const char *label)
{
    int cw = content_w();
    int y = 86 + row * 52;
    hdesk_fill_rect(d, CONT_X, y, cw, 44, HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, 44, 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, CONT_X + 16, y + 15, label, 12, HUI_COLOR_TEXT);
}

static void draw_input_page(hdesk_t *d)
{
    ime_input_load();
    int bx, by, bw, bh;
    /* 行 0：输入法模式 EN / ZH */
    draw_input_row(d, 0, "IME MODE");
    static const char *const mode_names[2] = { "English", "简体中文" };
    for (int i = 0; i < 2; i++) {
        input_btn_rect(0, i, 2, 96, &bx, &by, &bw, &bh);
        int on = (i == 1) ? (g_ime_mode == 1) : (g_ime_mode == 0);
        pill_button(d, bx, by, bw, bh, mode_names[i], on);
    }
    /* 行 1：每页候选数 5 / 7 / 9 */
    draw_input_row(d, 1, "CANDIDATES / PAGE");
    static const int cand_vals[3] = { 5, 7, 9 };
    static const char *const cand_names[3] = { "5", "7", "9" };
    for (int i = 0; i < 3; i++) {
        input_btn_rect(1, i, 3, 48, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, cand_names[i], g_ime_cand == cand_vals[i]);
    }
    /* 行 2：记住词频 OFF / ON */
    draw_input_row(d, 2, "REMEMBER FREQUENCY");
    static const char *const freq_names[2] = { "OFF", "ON" };
    for (int i = 0; i < 2; i++) {
        input_btn_rect(2, i, 2, 72, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, freq_names[i],
                    (i == 1) ? (g_ime_freq != 0) : (g_ime_freq == 0));
    }
    int ny = 86 + 3 * 52 + 12;
    hui_draw_text_px(&d->surf, CONT_X, ny, "SWITCH KEY: CTRL+SPACE", 10,
                     HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + 18,
                     "WORDS RANK BEFORE SINGLE CHARS.", 10, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + 44,
                     "IME SETTINGS ARE LIVE: /DATA/IME.CONF.", 10, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, CONT_X, ny + 62,
                     "OTHER INPUT ITEMS HAVE NO RING3 BACKEND YET.", 10, HUI_COLOR_MUTED);
}

static void input_page_click(int x, int y)
{
    ime_input_load();
    int bx, by, bw, bh;
    int changed = 0;
    for (int i = 0; i < 2; i++) {
        input_btn_rect(0, i, 2, 96, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_ime_mode != i) { g_ime_mode = i; changed = 1; }
            ime_input_save_log("set-mode");
            return;
        }
    }
    static const int cand_vals[3] = { 5, 7, 9 };
    for (int i = 0; i < 3; i++) {
        input_btn_rect(1, i, 3, 48, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_ime_cand != cand_vals[i]) { g_ime_cand = cand_vals[i]; changed = 1; }
            ime_input_save_log("set-candidates");
            return;
        }
    }
    for (int i = 0; i < 2; i++) {
        input_btn_rect(2, i, 2, 72, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_ime_freq != i) { g_ime_freq = i; changed = 1; }
            ime_input_save_log("set-freq");
            return;
        }
    }
    (void)changed;
}

static void ime_input_poll(void)
{
    int m = g_ime_mode, c = g_ime_cand, f = g_ime_freq;
    hui_ime_cfg_load(&m, &c, &f);
    if (m != g_ime_mode || c != g_ime_cand || f != g_ime_freq) {
        g_ime_mode = m; g_ime_cand = c; g_ime_freq = f;
        g_need_draw = 1;
        printf("[SETTINGS-GUI] ime reload mode=%s candidates=%d freq=%s\n",
               m ? "zh" : "en", c, f ? "on" : "off");
    }
}

/* ===================== S3c-1: Display 真实后端 ===================== */
static int fetch_display_info(hepu_display_info_t *out)
{
    hepu_display_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t r = syscall2(SYS_DISPLAY, HEPU_DISPLAY_CMD_INFO,
                         (uint64_t)(uintptr_t)&info);
    if (r < 0 || info.abi != HEPU_DISPLAY_ABI || info.size != sizeof(info))
        return 0;
    if (info.mode_count > HEPU_DISPLAY_MAX_MODES)
        info.mode_count = HEPU_DISPLAY_MAX_MODES;
    *out = info;
    return 1;
}

static int display_info_same(const hepu_display_info_t *a, const hepu_display_info_t *b)
{
    return a->width == b->width && a->height == b->height &&
           a->bpp == b->bpp && a->pitch == b->pitch &&
           a->switch_supported == b->switch_supported &&
           a->mode_count == b->mode_count &&
           a->edid_present == b->edid_present &&
           a->edid_wmm == b->edid_wmm && a->edid_hmm == b->edid_hmm &&
           a->dpi == b->dpi;
}

static void display_info_refresh(int log_change)
{
    hepu_display_info_t ni;
    int ok = fetch_display_info(&ni);
    int ch = (ok != g_disp_info_ok) ||
             (ok && !display_info_same(&ni, &g_disp_info));
    if (ok) g_disp_info = ni;
    g_disp_info_ok = ok;
    if (ch) {
        g_need_draw = 1;
        if (log_change) {
            if (ok)
                printf("[SETTINGS-GUI] display info %dx%d bpp=%d edid=%d dpi=%d switch=%d modes=%d\n",
                       (int)g_disp_info.width, (int)g_disp_info.height,
                       (int)g_disp_info.bpp, (int)g_disp_info.edid_present,
                       (int)g_disp_info.dpi, (int)g_disp_info.switch_supported,
                       (int)g_disp_info.mode_count);
            else
                printf("[SETTINGS-GUI] display info unavailable\n");
        }
    }
}

/* S3c-2c: Display 页容纳 5 个输入行（含 UI SCALE）；row 2..6 是输入行。
 * 紧凑模式进一步压缩行距/行高，超高部分由 Settings 滚动视口处理。 */
static int disp_row_y0(void) { return settings_compact() ? 138 : 178; }
static int disp_row_step(void) { return settings_compact() ? 30 : 44; }
static int disp_row_h(void) { return settings_compact() ? 24 : 36; }
static int disp_btn_h(void) { return settings_compact() ? 18 : 24; }

static void display_btn_rect(int row, int i, int n, int bw, int *bx, int *by,
                             int *ow, int *oh)
{
    int cw = content_w();
    int gap = settings_compact() ? 4 : 8;
    *ow = bw;
    *oh = disp_btn_h();
    *by = disp_row_y0() + (row - 2) * disp_row_step() +
          (disp_row_h() - *oh) / 2;
    *bx = CONT_X + cw - 8 - (n - i) * (bw + gap);
}

static void display_input_row(hdesk_t *d, int row, const char *label)
{
    int cw = content_w();
    int cmp = settings_compact();
    int y = disp_row_y0() + (row - 2) * disp_row_step();
    hdesk_fill_rect(d, CONT_X, y, cw, disp_row_h(), HUI_COLOR_ROW);
    hdesk_draw_frame(d, CONT_X, y, cw, disp_row_h(), 1, HUI_COLOR_BORDER);
    hui_draw_text_px(&d->surf, CONT_X + (cmp ? 8 : 16), y + (cmp ? 6 : 11),
                     label, cmp ? 10 : 12, HUI_COLOR_TEXT);
}

static const int g_uis_vals[4] = { 100, 125, 150, 200 };
static const char *const g_uis_names[4] = { "100%", "125%", "150%", "200%" };
#define UI_SCALE_AUTO_PATH "/data/k2_uiscale_auto"
static int display_ui_auto_get(void)
{
    int fd = open(UI_SCALE_AUTO_PATH, 0);
    if (fd >= 0) {
        char c = 0;
        int n = read(fd, &c, 1);
        close(fd);
        if (n == 1 && (c == '0' || c == '1')) return c == '1';
    }
    fd = open(HUI_UI_SCALE_PATH, 0);
    if (fd >= 0) { close(fd); return 0; }
    return 1;
}
static void display_ui_auto_set(int on)
{
    write_digit_file(UI_SCALE_AUTO_PATH, on ? 1 : 0);
}
/* P2-3: 对齐 hpdesk 的 EDID 自动缩放策略：仅 EDID 有物理尺寸且 DPI>200 时用 150%，
 * 其余情况 100%。用户手动点固定档位即退出 AUTO。 */
static int display_ui_scale_request(int pct);
static int display_auto_scale_pct(const hepu_display_info_t *di)
{
    if (di && di->edid_present && di->dpi > 200) return 150;
    return 100;
}
static int display_ui_scale_apply_auto(void)
{
    display_info_refresh(0);
    int target = display_auto_scale_pct(g_disp_info_ok ? &g_disp_info : NULL);
    int cur = hui_ui_scale_load();
    int rc = 0;
    if (cur != target) rc = display_ui_scale_request(target);
    printf("[SETTINGS-GUI] ui scale auto target=%d rc=%d edid_ok=%d edid=%d dpi=%d\n",
           target, rc, g_disp_info_ok, g_disp_info.edid_present,
           (int)g_disp_info.dpi);
    return rc;
}

static int display_ui_scale_request(int pct)
{
    char out[16];
    int p = 0;
    out[0] = 0;
    append_num(out, &p, (int)sizeof(out), pct);
    append_txt(out, &p, (int)sizeof(out), "\n");
    int fd = open(HUI_UI_SCALE_PATH, O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    int n = write(fd, out, (size_t)p);
    close(fd);
    return n == p ? 0 : -1;
}

static void display_save_log(const char *why)
{
    int rc = hui_display_cfg_save(&g_disp_cfg);
    printf("[SETTINGS-GUI] display %s shadow=%d cursor=%d screensaver=%d save=%s\n",
           why, g_disp_cfg.shadow, g_disp_cfg.cursor_theme,
           g_disp_cfg.screensaver_min, rc == 0 ? "ok" : "FAIL");
    g_need_draw = 1;
}

static void display_fmt_mode(char *v, int cap, const hepu_display_info_t *di)
{
    int p = 0;
    append_num(v, &p, cap, (int)di->width);
    append_txt(v, &p, cap, " X ");
    append_num(v, &p, cap, (int)di->height);
    append_txt(v, &p, cap, " - ");
    append_num(v, &p, cap, (int)di->bpp);
    append_txt(v, &p, cap, " BPP");
    if (di->edid_present && di->dpi > 0) {
        append_txt(v, &p, cap, " - ");
        append_num(v, &p, cap, (int)di->dpi);
        append_txt(v, &p, cap, " DPI");
    }
}

static void display_fmt_edid(char *v, int cap, const hepu_display_info_t *di)
{
    int p = 0;
    if (!di->edid_present) {
        append_txt(v, &p, cap, "NO EDID DATA");
        return;
    }
    append_num(v, &p, cap, (int)di->edid_wmm);
    append_txt(v, &p, cap, " X ");
    append_num(v, &p, cap, (int)di->edid_hmm);
    append_txt(v, &p, cap, " MM - PREF ");
    append_num(v, &p, cap, (int)di->edid_pref_w);
    append_txt(v, &p, cap, " X ");
    append_num(v, &p, cap, (int)di->edid_pref_h);
}

static int display_mode_visible_count(void)
{
    if (!g_disp_info_ok || !g_disp_info.switch_supported) return 0;
    int n = (int)g_disp_info.mode_count;
    if (n > HEPU_DISPLAY_MAX_MODES) n = HEPU_DISPLAY_MAX_MODES;
    return n;
}

static void display_mode_label(char *out, int cap, int i)
{
    int p = 0;
    out[0] = 0;
    append_num(out, &p, cap, (int)g_disp_info.mode_w[i]);
    append_txt(out, &p, cap, "X");
    append_num(out, &p, cap, (int)g_disp_info.mode_h[i]);
}

/* S3c-2b: 仅写请求文件，由 desk_shell（唯一 FB owner）调用 SYS_DISPLAY SET_MODE
 * 实际切换；成功后内核同时重映射桌面的后台缓冲。 */
static int display_resolution_request(int w, int h)
{
    char out[24];
    int p = 0;
    out[0] = 0;
    append_num(out, &p, (int)sizeof(out), w);
    append_txt(out, &p, (int)sizeof(out), "X");
    append_num(out, &p, (int)sizeof(out), h);
    append_txt(out, &p, (int)sizeof(out), "\n");
    int fd = open("/data/k2_resolution", O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    int n = write(fd, out, (size_t)p);
    close(fd);
    return n == p ? 0 : -1;
}

static void draw_display_page(hdesk_t *d)
{
    hui_display_cfg_load(&g_disp_cfg);
    char v[96];
    if (g_disp_info_ok) display_fmt_mode(v, sizeof(v), &g_disp_info);
    else {
        int p = 0;
        v[0] = 0;
        append_txt(v, &p, sizeof(v), "UNAVAILABLE");
    }
    info_row(d, 0, "CURRENT MODE", v);

    if (g_disp_info_ok) display_fmt_edid(v, sizeof(v), &g_disp_info);
    else {
        int p = 0;
        v[0] = 0;
        append_txt(v, &p, sizeof(v), "UNAVAILABLE");
    }
    info_row(d, 1, "EDID / DPI", v);

    int bx, by, bw, bh;
    static const int ss_vals[4] = { 0, 1, 5, 10 };
    static const char *const ss_names[4] = { "OFF", "1 MIN", "5 MIN", "10 MIN" };
    display_input_row(d, 2, "SCREEN SAVER");
    for (int i = 0; i < 4; i++) {
        display_btn_rect(2, i, 4, 70, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, ss_names[i],
                    g_disp_cfg.screensaver_min == ss_vals[i]);
    }

    static const char *const onoff[2] = { "OFF", "ON" };
    display_input_row(d, 3, "WINDOW SHADOWS");
    for (int i = 0; i < 2; i++) {
        display_btn_rect(3, i, 2, 72, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, onoff[i],
                    (i == 1) ? (g_disp_cfg.shadow != 0) : (g_disp_cfg.shadow == 0));
    }

    static const char *const cur_names[2] = { "CLASSIC", "MODERN" };
    display_input_row(d, 4, "CURSOR THEME");
    for (int i = 0; i < 2; i++) {
        display_btn_rect(4, i, 2, 86, &bx, &by, &bw, &bh);
        pill_button(d, bx, by, bw, bh, cur_names[i],
                    (i == 1) ? (g_disp_cfg.cursor_theme != 0)
                             : (g_disp_cfg.cursor_theme == 0));
    }

    int nmodes = display_mode_visible_count();
    if (nmodes > 0) {
        display_input_row(d, 5, "RESOLUTION");
        int avail = content_w() - 12 - (settings_compact() ? 66 : 120);
        int gap = settings_compact() ? 4 : 8;
        int mbw = (avail - (nmodes - 1) * gap) / nmodes;
        if (mbw < (settings_compact() ? 30 : 56)) mbw = settings_compact() ? 30 : 56;
        for (int i = 0; i < nmodes; i++) {
            display_btn_rect(5, i, nmodes, mbw, &bx, &by, &bw, &bh);
            char lab[20];
            display_mode_label(lab, (int)sizeof(lab), i);
            int cur = ((int)g_disp_info.mode_w[i] == (int)g_disp_info.width &&
                       (int)g_disp_info.mode_h[i] == (int)g_disp_info.height);
            pill_button(d, bx, by, bw, bh, lab, cur);
        }
    }

    /* P2-3: UI 缩放行（row 6，AUTO + 4 个固定档，最高 200%）。 */
    int cur_scale = hui_ui_scale_load();
    int cur_auto = display_ui_auto_get();
    display_input_row(d, 6, "UI SCALE");
    int ubw = settings_compact()
              ? (content_w() - 12 - 66 - 4 * 4) / 5 : 56;
    if (ubw < 28) ubw = 28;
    for (int i = 0; i < 5; i++) {
        display_btn_rect(6, i, 5, ubw, &bx, &by, &bw, &bh);
        int sel = (i == 0) ? (cur_auto != 0)
                           : (cur_auto == 0 && cur_scale == g_uis_vals[i - 1]);
        pill_button(d, bx, by, bw, bh, i == 0 ? "AUTO" : g_uis_names[i - 1], sel);
    }

    int ny = disp_row_y0() + 5 * disp_row_step() + 2;
    hui_draw_text_px(&d->surf, CONT_X, ny,
                     "SAVER / SHADOWS / CURSOR: LIVE VIA /DATA/K2_DISPLAY.CONF.",
                     10, HUI_COLOR_MUTED);
    if (!g_disp_info_ok)
        hui_draw_text_px(&d->surf, CONT_X, ny + 15,
                         "DISPLAY BACKEND: SYS_DISPLAY INFO UNAVAILABLE.",
                         10, HUI_COLOR_MUTED);
    else if (g_disp_info.switch_supported)
        hui_draw_text_px(&d->surf, CONT_X, ny + 15,
                         "RESOLUTION: LIVE VIA SYS_DISPLAY; UI SCALE AUTO = 150% ONLY IF EDID DPI > 200.",
                         10, HUI_COLOR_MUTED);
    else
        hui_draw_text_px(&d->surf, CONT_X, ny + 15,
                         "DISPLAY BACKEND: NO DISPI - MODE SWITCH UNAVAILABLE.",
                         10, HUI_COLOR_MUTED);
}

static void display_page_click(int x, int y)
{
    hui_display_cfg_load(&g_disp_cfg);
    int bx, by, bw, bh;
    static const int ss_vals[4] = { 0, 1, 5, 10 };
    for (int i = 0; i < 4; i++) {
        display_btn_rect(2, i, 4, 70, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_disp_cfg.screensaver_min != ss_vals[i]) {
                g_disp_cfg.screensaver_min = ss_vals[i];
                display_save_log("set-screensaver");
            }
            return;
        }
    }
    for (int i = 0; i < 2; i++) {
        display_btn_rect(3, i, 2, 72, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_disp_cfg.shadow != i) {
                g_disp_cfg.shadow = i;
                display_save_log("set-shadow");
            }
            return;
        }
    }
    for (int i = 0; i < 2; i++) {
        display_btn_rect(4, i, 2, 86, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (g_disp_cfg.cursor_theme != i) {
                g_disp_cfg.cursor_theme = i;
                display_save_log("set-cursor");
            }
            return;
        }
    }
    int cur_scale = hui_ui_scale_load();
    int ubw = settings_compact()
              ? (content_w() - 12 - 66 - 4 * 4) / 5 : 56;
    if (ubw < 28) ubw = 28;
    for (int i = 0; i < 5; i++) {
        display_btn_rect(6, i, 5, ubw, &bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            if (i == 0) {
                display_ui_auto_set(1);
                display_ui_scale_apply_auto();
            } else {
                display_ui_auto_set(0);
                if (cur_scale != g_uis_vals[i - 1]) {
                    int rc = display_ui_scale_request(g_uis_vals[i - 1]);
                    printf("[SETTINGS-GUI] ui scale request %d rc=%d auto=0\n",
                           g_uis_vals[i - 1], rc);
                }
            }
            g_need_draw = 1;
            return;
        }
    }
    int nmodes = display_mode_visible_count();
    if (nmodes > 0) {
        int avail = content_w() - 12 - (settings_compact() ? 66 : 120);
        int gap = settings_compact() ? 4 : 8;
        int mbw = (avail - (nmodes - 1) * gap) / nmodes;
        if (mbw < (settings_compact() ? 30 : 56)) mbw = settings_compact() ? 30 : 56;
        for (int i = 0; i < nmodes; i++) {
            display_btn_rect(5, i, nmodes, mbw, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                int mw = (int)g_disp_info.mode_w[i];
                int mh = (int)g_disp_info.mode_h[i];
                if (mw == (int)g_disp_info.width && mh == (int)g_disp_info.height) return;
                int rc = display_resolution_request(mw, mh);
                printf("[SETTINGS-GUI] resolution request %dx%d rc=%d\n",
                       mw, mh, rc);
                return;
            }
        }
    }
}

static void display_poll(void)
{
    hui_display_cfg_t nc;
    hui_display_cfg_load(&nc);
    if (!hui_display_cfg_equal(&nc, &g_disp_cfg)) {
        g_disp_cfg = nc;
        g_need_draw = 1;
        printf("[SETTINGS-GUI] display reload shadow=%d cursor=%d screensaver=%d\n",
               g_disp_cfg.shadow, g_disp_cfg.cursor_theme,
               g_disp_cfg.screensaver_min);
    }
    display_info_refresh(1);
}

/* ===================== S3b-3: Accounts 真实后端 ===================== */
static void accounts_refresh(void)
{
    g_acct_st_ok = 0;
    for (unsigned i = 0; i < sizeof(g_acct_st); i++) ((uint8_t *)&g_acct_st)[i] = 0;
    int64_t r = syscall2(SYS_AUTH, HEPU_AUTH_CMD_STATUS,
                         (uint64_t)(uintptr_t)&g_acct_st);
    if (r == 0 && g_acct_st.abi == HEPU_AUTH_ABI) g_acct_st_ok = 1;
    g_acct_list_ok = 0;
    for (unsigned i = 0; i < sizeof(g_acct_list); i++) ((uint8_t *)&g_acct_list)[i] = 0;
    r = syscall2(SYS_AUTH, HEPU_AUTH_CMD_LIST,
                 (uint64_t)(uintptr_t)&g_acct_list);
    if (r == 0 && g_acct_list.abi == HEPU_AUTH_ABI) {
        if (g_acct_list.count > HEPU_AUTH_MAX_ACCOUNTS)
            g_acct_list.count = HEPU_AUTH_MAX_ACCOUNTS;
        g_acct_list_ok = 1;
    }
}

static void accounts_clear_form(void)
{
    for (int i = 0; i < 3; i++) {
        g_acct_pw_len[i] = 0;
        for (int j = 0; j < 64; j++) g_acct_pw[i][j] = 0;
    }
    g_acct_focus = 0;
}

static void accounts_field_rect(int i, int *x, int *y, int *w, int *h)
{
    *x = CONT_X + 16;
    *y = 278 + i * 46;
    *w = content_w() - 32;
    if (*w < 100) *w = 100;
    *h = 30;
}

static void accounts_submit_rect(int *x, int *y, int *w, int *h)
{
    *x = CONT_X + 16; *y = 414; *w = 130; *h = 32;
}

static void accounts_cancel_rect(int *x, int *y, int *w, int *h)
{
    *x = CONT_X + 158; *y = 414; *w = 100; *h = 32;
}

static void accounts_open_form(void)
{
    accounts_refresh();
    accounts_clear_form();
    g_acct_form = 1;
    g_acct_msg[0] = 0;
    g_acct_msg_ok = 0;
    printf("[SETTINGS-GUI] accounts form=open user=%s\n",
           g_acct_st_ok && g_acct_st.user[0] ? g_acct_st.user : "-");
}

static void accounts_set_msg(const char *s, int ok)
{
    int i = 0;
    while (s[i] && i < (int)sizeof(g_acct_msg) - 1) { g_acct_msg[i] = s[i]; i++; }
    g_acct_msg[i] = 0;
    g_acct_msg_ok = ok;
}

static void accounts_submit_form(void)
{
    if (g_acct_pw_len[0] == 0) {
        accounts_set_msg("ENTER CURRENT PASSWORD.", 0);
        g_acct_focus = 0;
        return;
    }
    if (g_acct_pw_len[1] < 6 || g_acct_pw_len[1] > 55) {
        accounts_set_msg("NEW PASSWORD MUST BE 6-55 CHARACTERS.", 0);
        g_acct_focus = 1;
        return;
    }
    if (strcmp(g_acct_pw[1], g_acct_pw[2]) != 0) {
        accounts_set_msg("NEW PASSWORDS DO NOT MATCH.", 0);
        g_acct_focus = 2;
        return;
    }
    hepu_auth_changepw_t req;
    for (unsigned i = 0; i < sizeof(req); i++) ((uint8_t *)&req)[i] = 0;
    req.abi = HEPU_AUTH_ABI;
    for (int i = 0; i < 55 && g_acct_pw[0][i]; i++) req.old_pass[i] = g_acct_pw[0][i];
    for (int i = 0; i < 55 && g_acct_pw[1][i]; i++) req.new_pass[i] = g_acct_pw[1][i];
    int64_t rc = syscall2(SYS_AUTH, HEPU_AUTH_CMD_CHANGE_PW,
                          (uint64_t)(uintptr_t)&req);
    accounts_clear_form();
    g_acct_form = 0;
    accounts_refresh();
    if (rc == 0) {
        accounts_set_msg("PASSWORD UPDATED.", 1);
        printf("[SETTINGS-GUI] accounts password updated user=%s\n",
               g_acct_st_ok && g_acct_st.user[0] ? g_acct_st.user : "-");
    } else if (rc == -2) {
        accounts_set_msg("CURRENT PASSWORD IS INCORRECT.", 0);
        printf("[SETTINGS-GUI] accounts password update FAIL reason=old-password\n");
    } else if (rc == -3) {
        accounts_set_msg("NEW PASSWORD MUST BE 6-55 CHARACTERS.", 0);
        printf("[SETTINGS-GUI] accounts password update FAIL reason=length\n");
    } else if (rc == -4) {
        accounts_set_msg("STORAGE ERROR - PASSWORD NOT CHANGED.", 0);
        printf("[SETTINGS-GUI] accounts password update FAIL reason=storage\n");
    } else {
        accounts_set_msg("UPDATE FAILED - ACCOUNT STATE.", 0);
        printf("[SETTINGS-GUI] accounts password update FAIL rc=%d\n", (int)rc);
    }
}

static void accounts_form_key(int code)
{
    if (code == 27) {
        accounts_clear_form();
        g_acct_form = 0;
        g_acct_msg[0] = 0;
        g_need_draw = 1;
        printf("[SETTINGS-GUI] accounts form=cancel\n");
        return;
    }
    if (code == 0x91 || code == 0x50 || code == '\t' || code == 0x0F) {
        g_acct_focus = (g_acct_focus + 1) % 3;
        g_need_draw = 1;
        return;
    }
    if (code == 0x90 || code == 0x48) {
        g_acct_focus = (g_acct_focus + 2) % 3;
        g_need_draw = 1;
        return;
    }
    if (code == '\n' || code == '\r') {
        if (g_acct_focus < 2) g_acct_focus++;
        else accounts_submit_form();
        g_need_draw = 1;
        return;
    }
    if (code == 8 || code == 127 || code == 0x0E) {
        int *len = &g_acct_pw_len[g_acct_focus];
        if (*len > 0) {
            g_acct_pw[g_acct_focus][--(*len)] = 0;
            g_acct_msg[0] = 0;
            g_need_draw = 1;
        }
        return;
    }
    if (code >= 32 && code < 127) {
        int *len = &g_acct_pw_len[g_acct_focus];
        if (*len < 55) {
            g_acct_pw[g_acct_focus][(*len)++] = (char)code;
            g_acct_pw[g_acct_focus][*len] = 0;
            g_acct_msg[0] = 0;
            g_need_draw = 1;
        }
    }
}

static void accounts_click(int x, int y)
{
    if (g_acct_form) {
        for (int i = 0; i < 3; i++) {
            int bx, by, bw, bh;
            accounts_field_rect(i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                g_acct_focus = i;
                g_need_draw = 1;
                return;
            }
        }
        int bx, by, bw, bh;
        accounts_submit_rect(&bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            accounts_submit_form();
            g_need_draw = 1;
            return;
        }
        accounts_cancel_rect(&bx, &by, &bw, &bh);
        if (hdesk_hit(x, y, bx, by, bw, bh)) {
            accounts_clear_form();
            g_acct_form = 0;
            g_acct_msg[0] = 0;
            g_need_draw = 1;
            printf("[SETTINGS-GUI] accounts form=cancel\n");
        }
        return;
    }
    if (hdesk_hit(x, y, CONT_X + 16, 248, 220, 36)) {
        accounts_open_form();
        g_need_draw = 1;
    }
}

static void draw_accounts_page(hdesk_t *d)
{
    const char *user = (g_acct_st_ok && g_acct_st.user[0]) ? g_acct_st.user : "(none)";
    const char *role = "NONE (UNCONFIGURED)";
    if (g_acct_st_ok && g_acct_st.role == HEPU_AUTH_ROLE_DEVELOPER) role = "DEVELOPER";
    else if (g_acct_st_ok && g_acct_st.role == HEPU_AUTH_ROLE_NORMAL) role = "NORMAL";
    info_row(d, 0, "CURRENT USER", user);
    info_row(d, 1, "ROLE", role);
    char count[32];
    int n = g_acct_list_ok ? (int)g_acct_list.count : 0;
    int p = 0;
    append_num(count, &p, (int)sizeof(count), n);
    append_txt(count, &p, (int)sizeof(count),
               hui_lang_is_zh() ? " 个本地账户"
                                : (n == 1 ? " LOCAL ACCOUNT" : " LOCAL ACCOUNTS"));
    info_row(d, 2, "SIGN-IN ACCOUNTS", count);

    int cw = content_w();
    if (!g_acct_form) {
        pill_button(d, CONT_X + 16, 248, 220, 36, "CHANGE PASSWORD", 1);
        hui_draw_text_px(&d->surf, CONT_X + 16, 298,
                         "CHANGE PASSWORD FOR THE CURRENT SIGNED-IN USER.", 10,
                         HUI_COLOR_MUTED);
        char names[110];
        p = 0;
        append_txt(names, &p, (int)sizeof(names), hui_tr("SIGN-IN: "));
        if (g_acct_list_ok) {
            for (unsigned i = 0; i < g_acct_list.count && p < 98; i++) {
                if (i) append_txt(names, &p, (int)sizeof(names), ", ");
                append_txt(names, &p, (int)sizeof(names), g_acct_list.accounts[i].name);
            }
        } else {
            append_txt(names, &p, (int)sizeof(names), user);
        }
        hui_draw_text_px(&d->surf, CONT_X + 16, 318, names, 10, HUI_COLOR_MUTED);
        if (g_acct_msg[0]) {
            hui_draw_text_px(&d->surf, CONT_X + 16, 348, g_acct_msg, 11,
                             g_acct_msg_ok ? HUI_COLOR_OK : HUI_COLOR_ERR);
        }
        hui_draw_text_px(&d->surf, CONT_X + 16, 474,
                         "ACCOUNT LIST = /ACCOUNT.CONF OWNER + /USERS.CONF LOCAL USERS.", 9,
                         HUI_COLOR_MUTED);
        return;
    }

    char title[96];
    p = 0;
    append_txt(title, &p, (int)sizeof(title), hui_tr("CHANGE PASSWORD - "));
    append_txt(title, &p, (int)sizeof(title), user);
    hui_draw_text_px(&d->surf, CONT_X + 16, 242, title, 12, HUI_COLOR_TEXT);
    static const char *const labels[3] = {
        "CURRENT PASSWORD", "NEW PASSWORD (6-55 CHARS)", "CONFIRM NEW PASSWORD"
    };
    static const char *const hints[3] = {
        "ENTER CURRENT PASSWORD", "ENTER NEW PASSWORD", "RE-ENTER NEW PASSWORD"
    };
    for (int i = 0; i < 3; i++) {
        hui_draw_text_px(&d->surf, CONT_X + 16, 262 + i * 46, labels[i], 10,
                         HUI_COLOR_MUTED);
        int bx, by, bw, bh;
        accounts_field_rect(i, &bx, &by, &bw, &bh);
        hdesk_fill_rect(d, bx, by, bw, bh, HUI_COLOR_FIELD);
        int focused = (g_acct_focus == i);
        hdesk_draw_frame(d, bx, by, bw, bh, focused ? 2 : 1,
                         focused ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        if (g_acct_pw_len[i] == 0) {
            hui_draw_text_px(&d->surf, bx + 10 + (focused ? 8 : 0), by + 10,
                             hints[i], 10, HUI_COLOR_MUTED);
        } else {
            int show = g_acct_pw_len[i];
            if (show > 30) show = 30;
            char dots[32];
            for (int k = 0; k < show; k++) dots[k] = '*';
            dots[show] = 0;
            hui_draw_text_px(&d->surf, bx + 10, by + 8, dots, 13, HUI_COLOR_TEXT);
        }
    }
    int bx, by, bw, bh;
    accounts_submit_rect(&bx, &by, &bw, &bh);
    pill_button(d, bx, by, bw, bh, "UPDATE", 1);
    accounts_cancel_rect(&bx, &by, &bw, &bh);
    pill_button(d, bx, by, bw, bh, "CANCEL", 0);
    hui_draw_text_px(&d->surf, CONT_X + 16, 458,
                     "TAB/UP/DOWN FIELD   ENTER NEXT/UPDATE   ESC CANCEL", 9,
                     HUI_COLOR_MUTED);
    if (g_acct_msg[0]) {
        hui_draw_text_px(&d->surf, CONT_X + 16, 478, g_acct_msg, 11,
                         g_acct_msg_ok ? HUI_COLOR_OK : HUI_COLOR_ERR);
    }
    (void)cw;
}

static void draw_page_content(hdesk_t *d)
{
    if (g_page == PG_APPEARANCE) draw_appearance(d);
    else if (g_page == PG_PANELS) draw_panels_page(d);
    else if (g_page == PG_SYSTEM) draw_system_page(d);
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
        info_row(d, 2, "DESKTOP", "HPDESK RING3 - /BIN/UDESK64.ELF");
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
    else if (g_page == PG_DISPLAY) draw_display_page(d);
    else if (g_page == PG_ACCOUNTS) draw_accounts_page(d);
    else if (g_page == PG_BATTERY) draw_battery_page(d);
    else if (g_page == PG_INPUT) draw_input_page(d);
}

static int settings_view_y(void) { return 54; }
static int settings_view_h(void) { return g_win_h - 54 - 14; }

static int settings_content_bottom(void)
{
    switch (g_page) {
    case PG_DISPLAY:
        return disp_row_y0() + 5 * disp_row_step() + disp_row_h() + 32;
    case PG_ABOUT:
        return settings_compact() ? 86 + 7 * 48 + 30 : 452;
    case PG_APPEARANCE:
        return 540;
    case PG_PANELS:
        return 70 + PANEL_ROW_COUNT * 34 + 44;
    default:
        return 500;
    }
}

static int compact_scroll_max(void)
{
    int m = settings_content_bottom() - (settings_view_y() + settings_view_h());
    return m > 0 ? m : 0;
}

static void compact_scroll_clamp(void)
{
    int m = compact_scroll_max();
    if (g_scroll_y > m) g_scroll_y = m;
    if (g_scroll_y < 0) g_scroll_y = 0;
}

static void compact_scroll_by(int dy)
{
    g_scroll_y += dy;
    compact_scroll_clamp();
    g_need_draw = 1;
}

static void compact_tab_rect(int i, int *x, int *y, int *w, int *h)
{
    int gap = 4;
    int tw = (g_win_w - 12 - 3 * gap) / 4;
    if (tw < 24) tw = 24;
    *w = tw; *h = 20;
    *x = 6 + (i % 4) * (tw + gap);
    *y = 6 + (i / 4) * 24;
}

static void draw_compact_page(hdesk_t *d)
{
    int w = g_win_w, h = g_win_h;
    hdesk_fill_rect(d, 0, 0, w, h, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, 0, 0, w, h, 1, HUI_COLOR_BORDER);
    for (int i = 0; i < PG_COUNT; i++) {
        int tx, ty, tw, th;
        compact_tab_rect(i, &tx, &ty, &tw, &th);
        int on = (g_page == i);
        hdesk_fill_rect(d, tx, ty, tw, th, on ? HUI_COLOR_ACCENT : HUI_COLOR_ROW);
        hdesk_draw_frame(d, tx, ty, tw, th, on ? 2 : 1,
                         on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        int fpx = 9;
        while (fpx > 6 && hui_text_width(g_page_names[i], fpx) > tw - 4) fpx--;
        hui_draw_text_center_px(&d->surf, tx, ty + (th - fpx) / 2, tw,
                                g_page_names[i], fpx,
                                on ? hui_color_on_accent(HUI_COLOR_ACCENT)
                                   : HUI_COLOR_TEXT);
    }
    int vy = settings_view_y();
    int vh = settings_view_h();
    if (vh < 12) vh = 12;
    g_scroll_y = g_scroll_y < 0 ? 0 : g_scroll_y;
    compact_scroll_clamp();
    d->surf.off_x = 0;
    d->surf.off_y = -g_scroll_y;
    hui_surf_set_clip(&d->surf, 0, vy, w, vh);
    draw_page_content(d);
    d->surf.off_x = 0;
    d->surf.off_y = 0;
    hui_surf_clear_clip(&d->surf);
    int maxs = compact_scroll_max();
    if (maxs > 0 && !(g_page == PG_SYSTEM && g_ss_overlay)) {
        int sx = w - 5;
        hdesk_fill_rect(d, sx, vy, 3, vh, HUI_COLOR_BORDER);
        int total = settings_content_bottom();
        int th = vh * vh / (total > 0 ? total : 1);
        if (th < 18) th = 18;
        if (th > vh) th = vh;
        int ty = vy + (vh - th) * g_scroll_y / maxs;
        hdesk_fill_rect(d, sx, ty, 3, th, HUI_COLOR_ACCENT);
    }
    hui_draw_text_px(&d->surf, 6, h - 12,
                     "UP/DOWN SCROLL  LEFT/RIGHT PAGE  ESC EXIT",
                     8, HUI_COLOR_MUTED);
}

static void draw_page(hdesk_t *d)
{
    int w = g_win_w, h = g_win_h;
    g_cont_x = settings_compact() ? 8 : 184;
    if (settings_compact()) {
        draw_compact_page(d);
        return;
    }
    int cw = content_w();
    /* 极端小尺寸（6 窗以上平铺/边缘拖到很小）：明确提示调整窗口。 */
    if (w < 320 || h < 200) {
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
                         on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
    }
    hui_draw_text_px(&d->surf, 16, h - 26, "UP/DOWN PAGE   ESC EXIT", 10,
                     HUI_COLOR_MUTED);

    /* 右侧内容区 */
    hdesk_fill_rect(d, 168, 0, w - 168, h, HUI_COLOR_WINDOW);
    hui_draw_text_px(&d->surf, CONT_X, 18, g_page_names[g_page], 18, HUI_COLOR_TEXT);
    hui_draw_text_px(&d->surf, CONT_X, 44, g_page_sub[g_page], 10, HUI_COLOR_MUTED);
    hdesk_fill_rect(d, CONT_X, 63, cw, 1, HUI_COLOR_BORDER);

    draw_page_content(d);

    /* 底部状态栏：只显示真实生效的设置值 */
    /* 底部状态栏：只显示真实生效的设置值 */
    char foot[160];
    int p = 0;
    const char *a = hui_tr("THEME "); for (; *a; a++) foot[p++] = *a;
    itoa(g_theme, foot + p, 10); while (foot[p]) p++;
    const char *b = hui_tr("  WALLPAPER "); for (; *b; b++) foot[p++] = *b;
    itoa(g_wallpaper, foot + p, 10); while (foot[p]) p++;
    const char *c = hui_tr("  LAYOUT "); for (; *c; c++) foot[p++] = *c;
    itoa(g_layout, foot + p, 10); while (foot[p]) p++;
    const char *tb = hui_tr("  TOPBAR "); for (; *tb; tb++) foot[p++] = *tb;
    itoa(g_topbar, foot + p, 10); while (foot[p]) p++;
    const char *ac = hui_tr("  ACCENT "); for (; *ac; ac++) foot[p++] = *ac;
    if (g_color_cfg.accent == HUI_COLOR_ACCENT_AUTO) {
        const char *auto_s = "AUTO"; for (int k = 0; auto_s[k]; k++) foot[p++] = auto_s[k];
    } else if (g_color_cfg.accent == HUI_COLOR_ACCENT_THEME) {
        const char *th_s = "THEME"; for (int k = 0; th_s[k]; k++) foot[p++] = th_s[k];
    } else {
        itoa(g_color_cfg.accent + 1, foot + p, 10); while (foot[p]) p++;
    }
    const char *bg_s = hui_tr("  BG "); for (; *bg_s; bg_s++) foot[p++] = *bg_s;
    if (g_color_cfg.bg == HUI_COLOR_BG_THEME) {
        const char *th_s = "THEME"; for (int k = 0; th_s[k]; k++) foot[p++] = th_s[k];
    } else {
        itoa(g_color_cfg.bg + 1, foot + p, 10); while (foot[p]) p++;
    }
    foot[p] = 0;
    hui_draw_text_px(&d->surf, CONT_X, h - 26, foot, 10, HUI_COLOR_MUTED);
}

static void select_page(int pg)
{
    if (pg < 0) pg = 0;
    if (pg >= PG_COUNT) pg = PG_COUNT - 1;
    if (pg == g_page) return;
    g_page = pg;
    g_scroll_y = 0;
    g_need_draw = 1;
    if (g_page == PG_SYSTEM) {
        g_ss_overlay = 0;
        g_ss_msg[0] = 0;
        g_ss_msg_ok = 0;
        system_tools_refresh(1);
    }
    if (g_page == PG_BATTERY) poll_battery_status(1);
    if (g_page == PG_DISPLAY) {
        hui_display_cfg_load(&g_disp_cfg);
        display_info_refresh(1);
    }
    if (g_page == PG_ACCOUNTS) {
        accounts_refresh();
        g_acct_form = 0;
        accounts_clear_form();
        g_acct_msg[0] = 0;
    }
    printf("[SETTINGS-GUI] page=%d name=%s\n", g_page, g_page_names[g_page]);
}

static void color_commit(const char *action)
{
    hui_color_cfg_save(&g_color_cfg);
    hui_theme_apply(g_theme);
    g_need_draw = 1;
    printf("[SETTINGS-GUI] colors accent=%d bg=%d action=%s\n",
           g_color_cfg.accent, g_color_cfg.bg, action);
}

static void handle_click(int x, int y)
{
    if (g_page == PG_SYSTEM && g_ss_overlay) {
        system_overlay_click(x, y);
        return;
    }
    if (settings_compact()) {
        g_cont_x = 8;
        for (int i = 0; i < PG_COUNT; i++) {
            int tx, ty, tw, th;
            compact_tab_rect(i, &tx, &ty, &tw, &th);
            if (hdesk_hit(x, y, tx, ty, tw, th)) {
                select_page(i);
                return;
            }
        }
        int vy = settings_view_y(), vh = settings_view_h();
        if (y < vy || y >= vy + vh) return;
        y += g_scroll_y;
    } else {
        g_cont_x = 184;
        if (g_win_w < 320 || g_win_h < 200) return;
        /* 左栏导航 */
        for (int i = 0; i < PG_COUNT; i++) {
            int ny = NAV_TOP + i * NAV_STEP;
            if (hdesk_hit(x, y, NAV_X, ny, NAV_W, NAV_H)) {
                select_page(i);
                return;
            }
        }
    }
    if (g_page == PG_ACCOUNTS) {
        accounts_click(x, y);
        return;
    }
    if (g_page == PG_INPUT) {
        input_page_click(x, y);
        return;
    }
    if (g_page == PG_DISPLAY) {
        display_page_click(x, y);
        return;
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
        for (int i = 0; i < HUI_ACCENT_PRESET_COUNT; i++) {
            int bx, by, bw, bh;
            accent_swatch_rect(&L, i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                g_color_cfg.accent = i;
                color_commit("accent-preset");
                return;
            }
        }
        if (hdesk_hit(x, y, L.ac_auto_x, L.ac_auto_y, L.ac_auto_w, L.ac_pill_h)) {
            g_color_cfg.accent = HUI_COLOR_ACCENT_AUTO;
            color_commit("accent-auto");
            return;
        }
        if (hdesk_hit(x, y, L.ac_theme_x, L.ac_theme_y, L.ac_theme_w, L.ac_pill_h)) {
            g_color_cfg.accent = HUI_COLOR_ACCENT_THEME;
            color_commit("accent-theme");
            return;
        }
        for (int i = 0; i < HUI_BG_PRESET_COUNT; i++) {
            int bx, by, bw, bh;
            bg_swatch_rect(&L, i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                /* 先落盘颜色配置再切 SOLID：desk_shell 单次重绘即可同时看到
                 * 新底色与 SOLID，不出现旧底色 SOLID 的一帧过渡。 */
                g_color_cfg.bg = i;
                hui_color_cfg_save(&g_color_cfg);
                hui_theme_apply(g_theme);
                g_need_draw = 1;
                /* 与 hpdesk 一致：点桌面背景色板即切到纯色壁纸显示该底色。 */
                g_wallpaper = 5;
                write_wallpaper(5);
                printf("[SETTINGS-GUI] wallpaper=5\n");
                printf("[SETTINGS-GUI] colors accent=%d bg=%d action=bg-preset\n",
                       g_color_cfg.accent, g_color_cfg.bg);
                return;
            }
        }
        if (hdesk_hit(x, y, L.bg_theme_x, L.bg_theme_y, L.bg_theme_w, L.bg_theme_h)) {
            g_color_cfg.bg = HUI_COLOR_BG_THEME;
            color_commit("bg-theme");
            return;
        }
        return;
    }
    if (g_page == PG_SYSTEM) {
        for (int i = 0; i < 2; i++) {
            int bx, by, bw, bh;
            sys_lang_btn_rect(i, &bx, &by, &bw, &bh);
            if (hdesk_hit(x, y, bx, by, bw, bh)) {
                int want = (i == 1) ? HEPU_AUTH_LANG_ZH : HEPU_AUTH_LANG_EN;
                set_system_language(want);
                return;
            }
        }
        int sbx, sby, sbw, sbh;
        sys_action_btn_rect(1, 122, &sbx, &sby, &sbw, &sbh);
        if (hdesk_hit(x, y, sbx, sby, sbw, sbh)) {
            int usb_on = (g_ss_disk_rc == 0 && g_ss_disk.storage_backend == 1);
            system_storage_action(usb_on ? 0 : 1);
            return;
        }
        int ry, rh;
        sys_row_rect(1, &ry, &rh);
        if (hdesk_hit(x, y, CONT_X, ry, content_w(), rh)) {
            printf("[SETTINGS-GUI] systools storage row backend=%d init=%d\n",
                   g_ss_disk.storage_backend, g_ss_disk.storage_initialized);
            return;
        }
        for (int row = 2; row <= 3; row++) {
            sys_row_rect(row, &ry, &rh);
            int vbx, vby, vbw, vbh;
            sys_action_btn_rect(row, 74, &vbx, &vby, &vbw, &vbh);
            if (hdesk_hit(x, y, vbx, vby, vbw, vbh) ||
                hdesk_hit(x, y, CONT_X, ry, content_w(), rh)) {
                system_overlay_open(row == 2 ? 1 : 2);
                return;
            }
        }
        for (int row = 4; row <= 7; row++) {
            sys_row_rect(row, &ry, &rh);
            if (hdesk_hit(x, y, CONT_X, ry, content_w(), rh)) {
                printf("[SETTINGS-GUI] system row=%d readonly/pending\n", row);
                return;
            }
        }
        return;
    }
    if (g_page == PG_PANELS) {
        for (int i = 0; i < PANEL_ROW_COUNT; i++) {
            int rx, ry, rw, rh;
            panel_row_geom(i, &rx, &ry, &rw, &rh);
            if (hdesk_hit(x, y, rx, ry, rw, rh)) {
                if (i < PANEL_TOGGLE_COUNT) {
                    g_panel_on[i] = g_panel_on[i] ? 0 : 1;
                    write_panel_flag(i, g_panel_on[i]);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] panel=%d name=%s value=%d path=%s\n",
                           i, g_panel_items[i], g_panel_on[i], g_panel_paths[i]);
                } else if (i == PANEL_TOGGLE_COUNT) {
                    g_notif_pos = (g_notif_pos + 1) % 4;
                    write_notif_pos(g_notif_pos);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] notif_pos=%d name=%s\n",
                           g_notif_pos, g_notif_pos_names[g_notif_pos]);
                } else {
                    int k = i - (PANEL_TOGGLE_COUNT + 1);
                    g_dock_idx[k] = (g_dock_idx[k] + 1) % dock_opt_count(k);
                    write_digit_file(g_dock_paths[k], g_dock_idx[k]);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] dock=%s idx=%d px=%d path=%s\n",
                           g_dock_items[k], g_dock_idx[k],
                           dock_opt_val(k, g_dock_idx[k]), g_dock_paths[k]);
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
    if (g_page == PG_BATTERY) items = g_battery_items;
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
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    g_theme = read_theme();
    hui_color_cfg_load(&g_color_cfg);
    g_wallpaper = read_wallpaper();
    g_layout = read_layout();
    g_topbar = read_topbar();
    g_notif_pos = read_notif_pos();
    for (int i = 0; i < PANEL_TOGGLE_COUNT; i++) g_panel_on[i] = read_panel_flag(i);
    dock_load_cfg();
    poll_battery_status(0);
    accounts_refresh();
    hui_display_cfg_load(&g_disp_cfg);
    hui_theme_apply(g_theme);
    draw_page(&d);
    hdesk_commit(&d);
    printf("[SETTINGS-GUI] READY pid=%d page=%d pages=%d theme=%d wallpaper=%d layout=%d topbar=%d panels=%d%d%d%d%d%d%d%d dock=%d%d%d\n",
           getpid(), g_page, PG_COUNT, g_theme, g_wallpaper, g_layout, g_topbar,
           g_panel_on[0], g_panel_on[1], g_panel_on[2], g_panel_on[3],
           g_panel_on[4], g_panel_on[5], g_panel_on[6], g_panel_on[7],
           g_dock_idx[0], g_dock_idx[1], g_dock_idx[2]);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                g_scroll_y = 0;
                printf("[SETTINGS-GUI] resize %dx%d reflow compact=%d\n",
                       g_win_w, g_win_h, settings_compact());
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (g_page == PG_SYSTEM && g_ss_overlay) {
                    if (code == 27) {
                        printf("[SETTINGS-GUI] systools overlay=%d closed esc\n", g_ss_overlay);
                        g_ss_overlay = 0;
                        g_need_draw = 1;
                    } else if (code == 0x90) system_overlay_scroll_by(-1);
                    else if (code == 0x91) system_overlay_scroll_by(1);
                    else if (code == 0x49) system_overlay_scroll_by(-system_overlay_rows());
                    else if (code == 0x51) system_overlay_scroll_by(system_overlay_rows());
                    else if (code == 0x47) system_overlay_scroll_by(-10000);
                    else if (code == 0x4F) system_overlay_scroll_by(10000);
                    else if (code == 'r' || code == 'R') {
                        system_tools_refresh(1);
                        g_need_draw = 1;
                    }
                }
                else if (g_page == PG_ACCOUNTS && g_acct_form) accounts_form_key(code);
                else if (code == 27) quit = 1;
                else if (settings_compact() && code == 0x4B)
                    select_page(g_page - 1);
                else if (settings_compact() && code == 0x4D)
                    select_page(g_page + 1);
                else if (settings_compact() && code == 0x90)
                    compact_scroll_by(-60);
                else if (settings_compact() && code == 0x91)
                    compact_scroll_by(60);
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
                /* P2-2: 滚轮滚动 compact 页面 / System 浮层（正=上滚）。 */
                if (code != 0) {
                    if (g_page == PG_SYSTEM && g_ss_overlay) {
                        system_overlay_scroll_by(-code);
                        printf("[SETTINGS-GUI] wheel overlay delta=%d scroll=%d\n",
                               code, g_ss_overlay_scroll);
                    } else if (settings_compact()) {
                        compact_scroll_by(-code * 36);
                        printf("[SETTINGS-GUI] wheel compact delta=%d scroll=%d/%d\n",
                               code, g_scroll_y, compact_scroll_max());
                    } else {
                        printf("[SETTINGS-GUI] wheel delta=%d ignored page=%d\n",
                               code, g_page);
                    }
                    continue;
                }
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
        if ((ticks % 100) == 0 && g_page == PG_SYSTEM) {
            system_tools_refresh(0);
            g_need_draw = 1;
        }
        if ((ticks % 100) == 0 && g_page == PG_ABOUT) g_need_draw = 1;
        if ((ticks % 100) == 0 && g_page == PG_DISPLAY) display_poll();
        if ((ticks % 32) == 0 && g_page == PG_INPUT) ime_input_poll();
        if ((ticks % 100) == 0 && g_page == PG_ACCOUNTS && !g_acct_form) {
            accounts_refresh();
            g_need_draw = 1;
        }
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
