/* ============================================================================
 * S3b-2: ring3 首启向导（纸面风格，1024x768 基准、按屏幕等比缩放）
 * 4 步：语言 -> 时区 -> 账户类型 -> 创建账户 -> 欢迎
 * 完成时经 SYS_AUTH CREATE 由内核 auth64 写 /account.conf + /system.conf
 * + /lang.conf；本文件不直接读写账户文件、不保存明文口令。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_auth.h"
#include "oobe_ui.h"

#define OOBE_PAPER   0x00DADAD2u
#define OOBE_CARD    0x00F7F5F0u
#define OOBE_FIELD   0x00EFE7D8u
#define OOBE_LINE    0x00D8CDBBu
#define OOBE_FG      0x003D3226u
#define OOBE_MUTED   0x008A7A66u
#define OOBE_GOLD    0x00C9A96Eu
#define OOBE_ACCENT  0x0033524Eu
#define OOBE_ACCENT2 0x00446963u
#define OOBE_ERROR   0x00CC4444u
#define OOBE_WHITE   0x00F7F1E7u

#define OOBE_STEPS 4

static int g_active;
static int g_completed;
static int g_step;          /* 0 语言 / 1 时区 / 2 类型 / 3 账户 / 4 欢迎 */
static int g_lang;          /* HEPU_AUTH_LANG_ZH / EN */
static int g_tz;            /* 0..5 */
static int g_role;          /* HEPU_AUTH_ROLE_NORMAL / DEVELOPER */
static int g_focus;
static int g_fw, g_fh;
static int g_oscale = 100;  /* 当前表面 UI 缩放%，用于按物理屏高求字号 */
static int g_hover_x = -1, g_hover_y = -1;
static char g_user[32];
static char g_pass[64];
static char g_pass2[64];
static char g_admin[64];
static char g_error[128];

static const char *const TZ_CITY[6] = {
    "Beijing", "Tokyo", "Berlin", "London", "New York", "Los Angeles"
};
static const char *const TZ_OFF[6] = {
    "UTC+8", "UTC+9", "UTC+1", "UTC+0", "UTC-5", "UTC-7"
};
static const int TZ_MIN[6] = { 480, 540, 60, 0, -300, -420 };

static int oobe_sx(int v) { return (int)((int64_t)v * g_fw / 1024); }
static int oobe_sy(int v) { return (int)((int64_t)v * g_fh / 768); }
static int oobe_sf(int v)
{
    /* OOBE 卡片/坐标按物理分辨率等比铺开；字号按物理屏高换算再折回逻辑像素，
     * 保证 125/150/200% UI 缩放时物理字号与 100% 一致，不因逻辑屏变小
     * 被 10px 下限放大后撑出卡片（OPEN-DESK-OOBE-SCALE-01）。小物理屏
     * 仍保底 10px 可读。 */
    int sc = g_oscale > 0 ? g_oscale : 100;
    int phys_h = (int)((int64_t)g_fh * sc / 100);
    int r = (int)((int64_t)v * phys_h / 768);
    if (r < 10) r = 10;
    r = (r * 100 + sc / 2) / sc;
    return r < 1 ? 1 : r;
}

static int oobe_in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static int oobe_slen(const char *s)
{
    int n = 0;
    while (s && s[n]) n++;
    return n;
}

static int oobe_streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static void oobe_copy(char *dst, const char *src, int cap)
{
    int i = 0;
    while (src && src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void oobe_set_error(const char *msg, int focus)
{
    oobe_copy(g_error, msg, (int)sizeof(g_error));
    if (focus >= 0) g_focus = focus;
}

/* 圆角填充（不依赖浮点/库，整数步进；半径 16 以内足够纸面卡片） */
static void oobe_fill_round(hui_surf_t *s, int x, int y, int w, int h,
                            int r, uint32_t color)
{
    if (!s || w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    for (int row = 0; row < h; row++) {
        int inset = 0;
        if (row < r) {
            int dy = r - row;
            int dx = 0;
            while (dx < r && (dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
            inset = r - dx;
        } else if (row >= h - r) {
            int dy = row - (h - r - 1);
            int dx = 0;
            while (dx < r && (dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
            inset = r - dx;
        }
        hui_fill_rect(s, x + inset, y + row, w - inset * 2, 1, color);
    }
}

static void oobe_card(hui_surf_t *s, int x, int y, int w, int h, int r,
                      uint32_t fill, uint32_t border, int thickness)
{
    oobe_fill_round(s, x, y, w, h, r, border);
    if (thickness < 1) thickness = 1;
    if (w > thickness * 2 && h > thickness * 2)
        oobe_fill_round(s, x + thickness, y + thickness,
                        w - thickness * 2, h - thickness * 2,
                        r - thickness > 0 ? r - thickness : 0, fill);
}

static void oobe_text_center(hui_surf_t *s, int x, int y, int w,
                             const char *txt, int px, uint32_t color)
{
    hui_draw_text_center_px(s, x, y, w, txt, px, color);
}

static void oobe_card_rect(int *x, int *y, int *w, int *h)
{
    *x = oobe_sx(152);
    *y = oobe_sy(92);
    *w = oobe_sx(720);
    *h = oobe_sy(584);
}

static void oobe_back_rect(int *x, int *y, int *w, int *h)
{
    *x = oobe_sx(192);
    *y = oobe_sy(612);
    *w = oobe_sx(112);
    *h = oobe_sy(42);
}

static void oobe_primary_rect(int *x, int *y, int *w, int *h)
{
    if (g_step == 4) {
        *w = oobe_sx(240);
        *x = (g_fw - *w) / 2;
        *y = oobe_sy(566);
        *h = oobe_sy(44);
        return;
    }
    *w = (g_step == 3) ? oobe_sx(188) : oobe_sx(144);
    *x = oobe_sx(192) + oobe_sx(640) - *w;
    *y = oobe_sy(612);
    *h = oobe_sy(42);
}

static void oobe_draw_button(hui_surf_t *s, int x, int y, int w, int h,
                             const char *label, int primary)
{
    int hov = oobe_in_rect(g_hover_x, g_hover_y, x, y, w, h);
    int r = oobe_sf(10);
    uint32_t fill = primary ? (hov ? OOBE_ACCENT2 : OOBE_ACCENT)
                            : (hov ? 0x00E8DFD0u : OOBE_FIELD);
    uint32_t bd = primary ? OOBE_ACCENT : OOBE_GOLD;
    uint32_t fg = primary ? OOBE_WHITE : OOBE_FG;
    oobe_card(s, x, y, w, h, r, fill, bd, 1);
    int px = oobe_sf(15);
    oobe_text_center(s, x, y + (h - px) / 2 - 1, w, label, px, fg);
}

static void oobe_draw_opt_card(hui_surf_t *s, int x, int y, int w, int h,
                               int selected, int hovered,
                               const char *tag, const char *title,
                               const char *sub1, const char *sub2,
                               const char *key_hint)
{
    uint32_t fill = selected ? 0x00FBF8F1u : (hovered ? 0x00F3EDE1u : OOBE_CARD);
    uint32_t bd = selected ? OOBE_ACCENT : (hovered ? OOBE_GOLD : OOBE_LINE);
    oobe_card(s, x, y, w, h, oobe_sf(12), fill, bd, selected ? 2 : 1);
    if (tag) {
        hui_draw_text_px(s, x + oobe_sx(20), y + oobe_sy(14), tag,
                         oobe_sf(10), selected ? OOBE_ACCENT : OOBE_GOLD);
    }
    if (selected) {
        /* 选中圆点 + 实心内点 */
        int cx = x + w - oobe_sx(24), cy = y + oobe_sy(24);
        oobe_fill_round(s, cx - 7, cy - 7, 14, 14, 7, OOBE_ACCENT);
        oobe_fill_round(s, cx - 3, cy - 3, 6, 6, 3, OOBE_WHITE);
    }
    int ty = y + (tag ? oobe_sy(42) : oobe_sy(42));
    hui_draw_text_px(s, x + oobe_sx(20), ty, title, oobe_sf(22), OOBE_FG);
    if (sub1) hui_draw_text_px(s, x + oobe_sx(20), ty + oobe_sy(36), sub1,
                               oobe_sf(13), OOBE_MUTED);
    if (sub2) hui_draw_text_px(s, x + oobe_sx(20), ty + oobe_sy(56), sub2,
                               oobe_sf(13), OOBE_MUTED);
    if (key_hint) hui_draw_text_px(s, x + oobe_sx(20), y + h - oobe_sy(24),
                                   key_hint, oobe_sf(10), OOBE_MUTED);
}

/* ---- 步骤 0 语言选项：左中文 1 / 右 English 2（键盘 1/2 对齐 hpdesk） ---- */
static int oobe_lang_index_from_card(int i)
{
    return (i == 0) ? HEPU_AUTH_LANG_ZH : HEPU_AUTH_LANG_EN;
}

static void oobe_lang_rect(int i, int *x, int *y, int *w, int *h)
{
    int gap = oobe_sx(24);
    int cw = (oobe_sx(640) - gap) / 2;
    *x = oobe_sx(192) + i * (cw + gap);
    *y = oobe_sy(280);
    *w = cw;
    *h = oobe_sy(154);
}

/* ---- 步骤 1 时区 ---- */
static void oobe_tz_rect(int i, int *x, int *y, int *w, int *h)
{
    int gap = oobe_sx(16);
    int cw = (oobe_sx(640) - gap * 2) / 3;
    int ch = oobe_sy(94);
    int col = i % 3, row = i / 3;
    *x = oobe_sx(192) + col * (cw + gap);
    *y = oobe_sy(274) + row * (ch + oobe_sy(16));
    *w = cw;
    *h = ch;
}

/* ---- 步骤 2 账户类型：左普通 1 / 右开发者 2 ---- */
static void oobe_type_rect(int i, int *x, int *y, int *w, int *h)
{
    int gap = oobe_sx(24);
    int cw = (oobe_sx(640) - gap) / 2;
    *x = oobe_sx(192) + i * (cw + gap);
    *y = oobe_sy(282);
    *w = cw;
    *h = oobe_sy(196);
}

/* ---- 步骤 3 账户字段 ---- */
static int oobe_field_count(void)
{
    return (g_role == HEPU_AUTH_ROLE_DEVELOPER) ? 4 : 3;
}

static char *oobe_field_buf(int i)
{
    int dev = (g_role == HEPU_AUTH_ROLE_DEVELOPER);
    if (dev) {
        if (i == 0) return g_admin;
        if (i == 1) return g_user;
        if (i == 2) return g_pass;
        return g_pass2;
    }
    if (i == 0) return g_user;
    if (i == 1) return g_pass;
    return g_pass2;
}

static int oobe_field_max(int i)
{
    int dev = (g_role == HEPU_AUTH_ROLE_DEVELOPER);
    int user_i = dev ? 1 : 0;
    return (i == user_i) ? 31 : 55;
}

static const char *oobe_field_label(int i)
{
    int dev = (g_role == HEPU_AUTH_ROLE_DEVELOPER);
    if (dev) {
        if (i == 0) return "ADMIN PASSWORD";
        if (i == 1) return "USERNAME";
        if (i == 2) return "PASSWORD (MIN 4)";
        return "CONFIRM PASSWORD";
    }
    if (i == 0) return "USERNAME";
    if (i == 1) return "PASSWORD (MIN 4)";
    return "CONFIRM PASSWORD";
}

static const char *oobe_field_hint(int i)
{
    int dev = (g_role == HEPU_AUTH_ROLE_DEVELOPER);
    if (dev) {
        if (i == 0) return "Admin password for developer privileges";
        if (i == 1) return "Enter username";
        if (i == 2) return "At least 4 characters";
        return "Re-enter password";
    }
    if (i == 0) return "Enter username";
    if (i == 1) return "At least 4 characters";
    return "Re-enter password";
}

static int oobe_field_is_user(int i)
{
    return i == ((g_role == HEPU_AUTH_ROLE_DEVELOPER) ? 1 : 0);
}

static void oobe_field_rect(int i, int *x, int *y, int *w, int *h)
{
    int n = oobe_field_count();
    int y0 = (n == 4) ? oobe_sy(272) : oobe_sy(296);
    int gap = (n == 4) ? oobe_sy(64) : oobe_sy(70);
    *x = oobe_sx(192);
    *y = y0 + i * gap;
    *w = oobe_sx(640);
    *h = oobe_sy(38);
}

/* ===== 状态迁移 ===== */
static void oobe_preview_lang(void)
{
    hui_lang_preview(g_lang == HEPU_AUTH_LANG_ZH ? 1 : 0);
}

static void oobe_advance_from(int step)
{
    if (step == 0) {
        oobe_preview_lang();
        printf("[OOBE] language=%s\n",
               g_lang == HEPU_AUTH_LANG_ZH ? "zh" : "en");
        g_step = 1;
    } else if (step == 1) {
        printf("[OOBE] timezone=%d\n", TZ_MIN[g_tz]);
        g_step = 2;
    } else if (step == 2) {
        printf("[OOBE] role=%d\n", g_role);
        g_focus = 0;
        g_step = 3;
    }
    g_error[0] = '\0';
}

static void oobe_go_back(void)
{
    if (g_step <= 0) return;
    g_step--;
    if (g_step == 3) {
        if (g_focus >= oobe_field_count()) g_focus = oobe_field_count() - 1;
    }
    g_error[0] = '\0';
}

static void oobe_submit(void)
{
    int n = oobe_field_count();
    int ui = oobe_field_is_user(0) ? 0 : 1;
    int pi = ui + 1;
    int p2i = pi + 1;
    (void)n;

    if (!g_user[0]) {
        oobe_set_error("Username cannot be empty", ui);
        printf("[OOBE] validation: empty username\n");
        return;
    }
    if (oobe_slen(g_pass) < 4) {
        oobe_set_error("Password needs at least 4 characters", pi);
        printf("[OOBE] validation: password too short\n");
        return;
    }
    if (oobe_slen(g_pass) > 55) {
        oobe_set_error("Password is too long (max 55)", pi);
        return;
    }
    if (!oobe_streq(g_pass, g_pass2)) {
        oobe_set_error("Passwords do not match", p2i);
        printf("[OOBE] validation: password mismatch\n");
        return;
    }
    if (g_role == HEPU_AUTH_ROLE_DEVELOPER) {
        if (!g_admin[0]) {
            oobe_set_error("Admin password is required", 0);
            printf("[OOBE] validation: empty admin password\n");
            return;
        }
        if (oobe_slen(g_admin) > 55) {
            oobe_set_error("Admin password is too long (max 55)", 0);
            return;
        }
    }

    hepu_auth_create_t req;
    for (unsigned i = 0; i < sizeof(req); i++) ((uint8_t *)&req)[i] = 0;
    req.abi = HEPU_AUTH_ABI;
    req.role = (uint32_t)g_role;
    oobe_copy(req.name, g_user, (int)sizeof(req.name));
    oobe_copy(req.pass, g_pass, (int)sizeof(req.pass));
    if (g_role == HEPU_AUTH_ROLE_DEVELOPER)
        oobe_copy(req.admin_pass, g_admin, (int)sizeof(req.admin_pass));
    req.lang = (uint32_t)g_lang;
    req.utc_offset_min = (int32_t)TZ_MIN[g_tz];

    printf("[OOBE] create user=%s role=%d lang=%s tz=%d\n",
           req.name, (int)req.role,
           req.lang == HEPU_AUTH_LANG_ZH ? "zh" : "en",
           (int)req.utc_offset_min);
    int64_t rc = syscall2(SYS_AUTH, HEPU_AUTH_CMD_CREATE,
                          (uint64_t)(uintptr_t)&req);
    if (rc != 0) {
        oobe_set_error("Failed to create account (disk error)", -1);
        printf("[OOBE] create failed rc=%d\n", (int)rc);
        return;
    }
    g_error[0] = '\0';
    g_step = 4;
    hui_lang_preview(-1);
    hui_lang_reload();
    printf("[OOBE] account created user=%s role=%d\n", g_user, g_role);
}

static void oobe_finish(void)
{
    if (!g_active) return;
    g_active = 0;
    g_completed = 1;
    g_error[0] = '\0';
    hui_lang_preview(-1);
    hui_lang_reload();
    printf("[OOBE] setup finished, entering desktop\n");
}

/* ===== 对外状态 ===== */
void oobe_ui_start(int fw, int fh)
{
    g_active = 1;
    g_completed = 0;
    g_step = 0;
    g_lang = HEPU_AUTH_LANG_EN;
    g_tz = 0;
    g_role = HEPU_AUTH_ROLE_NORMAL;
    g_focus = 0;
    g_fw = fw > 0 ? fw : 1024;
    g_fh = fh > 0 ? fh : 768;
    g_hover_x = -1;
    g_hover_y = -1;
    g_user[0] = g_pass[0] = g_pass2[0] = g_admin[0] = g_error[0] = '\0';
    hui_lang_preview(0);
    printf("[OOBE] start: first boot wizard\n");
}

int oobe_ui_active(void) { return g_active; }

int oobe_ui_take_completed(void)
{
    int r = g_completed;
    g_completed = 0;
    return r;
}

/* ===== 绘制 ===== */
static void oobe_draw_header(hui_surf_t *s, int cx, int cy, int cw,
                             const char *title, const char *subtitle)
{
    (void)cx; (void)cy; (void)cw;
    int bx = oobe_sx(192), bw = oobe_sx(640);
    hui_draw_text_px(s, bx, oobe_sy(122), "HEPU", oobe_sf(13), OOBE_MUTED);
    char step_txt[24];
    int shown = (g_step >= OOBE_STEPS) ? OOBE_STEPS : g_step + 1;
    int p = 0;
    const char *pfx = hui_tr("STEP ");
    for (int i = 0; pfx[i]; i++) step_txt[p++] = pfx[i];
    step_txt[p++] = (char)('0' + shown);
    step_txt[p++] = ' ';
    step_txt[p++] = '/';
    step_txt[p++] = ' ';
    step_txt[p++] = '4';
    step_txt[p] = '\0';
    int sw = hui_text_width(step_txt, oobe_sf(11));
    hui_draw_text_px(s, bx + bw - sw, oobe_sy(124), step_txt, oobe_sf(11),
                     OOBE_MUTED);
    hui_draw_text_px(s, bx, oobe_sy(150), title, oobe_sf(29), OOBE_FG);
    hui_draw_text_px(s, bx, oobe_sy(190), subtitle, oobe_sf(14), OOBE_MUTED);

    /* 4 段进度条 */
    int gap = oobe_sx(8);
    int seg = (bw - gap * 3) / 4;
    int py = oobe_sy(222);
    for (int i = 0; i < 4; i++) {
        uint32_t c = (i < shown) ? OOBE_ACCENT : OOBE_LINE;
        oobe_fill_round(s, bx + i * (seg + gap), py, seg, oobe_sf(4), 2, c);
    }
}

static void oobe_draw_step0(hui_surf_t *s)
{
    static const char *titles[2] = { "Chinese (Simplified)", "English (US)" };
    static const char *subs[2] = { "Simplified Chinese - zh-CN", "English - en-US" };
    static const char *hints[2] = { "Press 1 or click", "Press 2 or click" };
    for (int i = 0; i < 2; i++) {
        int x, y, w, h;
        oobe_lang_rect(i, &x, &y, &w, &h);
        int sel = oobe_lang_index_from_card(i) == g_lang;
        int hov = oobe_in_rect(g_hover_x, g_hover_y, x, y, w, h);
        oobe_draw_opt_card(s, x, y, w, h, sel, hov, "LANGUAGE", titles[i],
                           subs[i], NULL, hints[i]);
    }
    oobe_text_center(s, oobe_sx(192), oobe_sy(470), oobe_sx(640),
                     "Choose the language for your system.",
                     oobe_sf(13), OOBE_MUTED);
}

static void oobe_draw_step1(hui_surf_t *s)
{
    for (int i = 0; i < 6; i++) {
        int x, y, w, h;
        oobe_tz_rect(i, &x, &y, &w, &h);
        int sel = (g_tz == i);
        int hov = oobe_in_rect(g_hover_x, g_hover_y, x, y, w, h);
        uint32_t fill = sel ? 0x00FBF8F1u : (hov ? 0x00F3EDE1u : OOBE_CARD);
        uint32_t bd = sel ? OOBE_ACCENT : (hov ? OOBE_GOLD : OOBE_LINE);
        oobe_card(s, x, y, w, h, oobe_sf(12), fill, bd, sel ? 2 : 1);
        hui_draw_text_px(s, x + oobe_sx(18), y + oobe_sy(20), TZ_CITY[i],
                         oobe_sf(18), OOBE_FG);
        hui_draw_text_px(s, x + oobe_sx(18), y + oobe_sy(52), TZ_OFF[i],
                         oobe_sf(13), sel ? OOBE_ACCENT : OOBE_MUTED);
        if (sel) {
            int cx = x + w - oobe_sx(22), cy = y + oobe_sy(22);
            oobe_fill_round(s, cx - 5, cy - 5, 10, 10, 5, OOBE_ACCENT);
            oobe_fill_round(s, cx - 2, cy - 2, 4, 4, 2, OOBE_WHITE);
        }
    }
    oobe_text_center(s, oobe_sx(192), oobe_sy(486), oobe_sx(640),
                     "Click a time zone to continue.", oobe_sf(13), OOBE_MUTED);
}

static void oobe_draw_step2(hui_surf_t *s)
{
    static const char *tags[2] = { "STANDARD", "DEVELOPER" };
    static const char *titles[2] = { "Normal user", "Developer" };
    static const char *d1[2] = { "Everyday use.", "Full privileges." };
    static const char *d2[2] = { "No admin password required.", "Requires an admin password." };
    static const char *hints[2] = { "Press 1 or click", "Press 2 or click" };
    for (int i = 0; i < 2; i++) {
        int x, y, w, h;
        oobe_type_rect(i, &x, &y, &w, &h);
        int sel = (g_role == (i == 0 ? HEPU_AUTH_ROLE_NORMAL : HEPU_AUTH_ROLE_DEVELOPER));
        int hov = oobe_in_rect(g_hover_x, g_hover_y, x, y, w, h);
        oobe_draw_opt_card(s, x, y, w, h, sel, hov, tags[i], titles[i],
                           d1[i], d2[i], hints[i]);
    }
    oobe_text_center(s, oobe_sx(192), oobe_sy(500), oobe_sx(640),
                     "Choose how you will use HepuOS.", oobe_sf(13), OOBE_MUTED);
}

static void oobe_draw_step3(hui_surf_t *s)
{
    int n = oobe_field_count();
    for (int i = 0; i < n; i++) {
        int x, y, w, h;
        oobe_field_rect(i, &x, &y, &w, &h);
        int focus = (i == g_focus);
        hui_draw_text_px(s, x, y - oobe_sy(18), oobe_field_label(i),
                         oobe_sf(11), focus ? OOBE_ACCENT : OOBE_MUTED);
        oobe_card(s, x, y, w, h, oobe_sf(8), OOBE_FIELD,
                  focus ? OOBE_ACCENT : OOBE_LINE, focus ? 2 : 1);
        const char *buf = oobe_field_buf(i);
        int len = oobe_slen(buf);
        char shown[64];
        if (len == 0) {
            hui_draw_text_px(s, x + oobe_sx(12) + (focus ? oobe_sx(8) : 0),
                             y + oobe_sy(10), oobe_field_hint(i),
                             oobe_sf(13), OOBE_MUTED);
        } else if (oobe_field_is_user(i)) {
            hui_draw_text_px(s, x + oobe_sx(12), y + oobe_sy(9), buf,
                             oobe_sf(15), OOBE_FG);
        } else {
            int k = 0;
            for (; k < len && k < 54; k++) shown[k] = '*';
            shown[k] = '\0';
            hui_draw_text_px(s, x + oobe_sx(12), y + oobe_sy(9), shown,
                             oobe_sf(15), OOBE_FG);
        }
        if (focus) {
            int tw = 0;
            if (len > 0) {
                if (oobe_field_is_user(i)) {
                    tw = hui_text_width(buf, oobe_sf(15));
                } else {
                    int k = 0;
                    for (; k < len && k < 54; k++) shown[k] = '*';
                    shown[k] = '\0';
                    tw = hui_text_width(shown, oobe_sf(15));
                }
            }
            int caret_x = x + oobe_sx(12) + tw + 1;
            int caret_x2 = x + w - oobe_sx(12);
            if (caret_x < caret_x2)
                hui_fill_rect(s, caret_x, y + oobe_sy(9), 2, oobe_sf(18),
                              OOBE_ACCENT);
        }
    }
    int hint_y = (n == 4) ? oobe_sy(534) : oobe_sy(530);
    oobe_text_center(s, oobe_sx(192), hint_y, oobe_sx(640),
                     "TAB / UP / DOWN switches fields - ENTER continues",
                     oobe_sf(12), OOBE_MUTED);
    if (g_error[0]) {
        oobe_text_center(s, oobe_sx(192), hint_y + oobe_sy(24), oobe_sx(640),
                         g_error, oobe_sf(13), OOBE_ERROR);
    }
}

static void oobe_draw_step4(hui_surf_t *s)
{
    int cx = g_fw / 2;
    int cy = oobe_sy(320);
    int d = oobe_sf(76);
    oobe_fill_round(s, cx - d / 2, cy - d / 2, d, d, d / 2, OOBE_ACCENT);
    char init[2] = { 'H', 0 };
    if (g_user[0]) {
        init[0] = g_user[0];
        if (init[0] >= 'a' && init[0] <= 'z') init[0] = (char)(init[0] - 32);
    }
    int iw = hui_text_width(init, oobe_sf(34));
    hui_draw_text_px(s, cx - iw / 2, cy - oobe_sf(17), init, oobe_sf(34),
                     OOBE_WHITE);
    char welcome[64];
    const char *w1 = hui_lang_is_zh() ? "欢迎，" : "Welcome, ";
    int p = 0;
    while (w1[p]) { welcome[p] = w1[p]; p++; }
    for (int i = 0; g_user[i] && p < 60; i++) welcome[p++] = g_user[i];
    welcome[p] = '\0';
    oobe_text_center(s, oobe_sx(192), oobe_sy(374), oobe_sx(640),
                     welcome, oobe_sf(24), OOBE_FG);

    int bx = oobe_sx(292), by = oobe_sy(416), bw = oobe_sx(440), bh = oobe_sy(124);
    oobe_card(s, bx, by, bw, bh, oobe_sf(12), OOBE_FIELD, OOBE_LINE, 1);
    const char *labels[3] = { "Account", "Language", "Timezone" };
    char acc[64];
    int q = 0;
    for (int i = 0; g_user[i] && q < 40; i++) acc[q++] = g_user[i];
    const char *role_s = hui_tr((g_role == HEPU_AUTH_ROLE_DEVELOPER) ? "Developer" : "Normal user");
    const char *rs = hui_lang_is_zh() ? "（" : " (";
    const char *rp = hui_lang_is_zh() ? "）" : ")";
    for (int i = 0; rs[i] && q < 60; i++) acc[q++] = rs[i];
    for (int i = 0; role_s[i] && q < 58; i++) acc[q++] = role_s[i];
    for (int i = 0; rp[i] && q < 60; i++) acc[q++] = rp[i];
    acc[q] = '\0';
    const char *vals[3] = {
        acc,
        (g_lang == HEPU_AUTH_LANG_ZH) ? "Chinese (Simplified)" : "English (US)",
        TZ_CITY[g_tz]
    };
    for (int i = 0; i < 3; i++) {
        int ly = by + oobe_sy(18) + i * oobe_sy(32);
        hui_draw_text_px(s, bx + oobe_sx(20), ly, labels[i], oobe_sf(12), OOBE_MUTED);
        hui_draw_text_px(s, bx + oobe_sx(136), ly, vals[i], oobe_sf(13), OOBE_FG);
    }
    int hw = hui_text_width("Enter desktop", oobe_sf(16));
    (void)hw;
    oobe_text_center(s, oobe_sx(192), oobe_sy(628), oobe_sx(640),
                     "Press ENTER or click the button", oobe_sf(12), OOBE_MUTED);
}

void oobe_ui_render(hui_surf_t *s, int fw, int fh)
{
    if (!g_active || !s) return;
    if (fw > 0) g_fw = fw;
    if (fh > 0) g_fh = fh;
    g_oscale = s->ui_scale_pct > 0 ? s->ui_scale_pct : hui_ui_scale_get();

    /* 纸面全屏，与锁屏/登录同一视觉体系；不使用桌面快照。 */
    hui_fill_rect(s, 0, 0, g_fw, g_fh, OOBE_PAPER);

    int cx, cy, cw, ch;
    oobe_card_rect(&cx, &cy, &cw, &ch);
    oobe_fill_round(s, cx + oobe_sx(2), cy + oobe_sy(4), cw, ch,
                    oobe_sf(16), 0x00CEC6B8u);
    oobe_card(s, cx, cy, cw, ch, oobe_sf(16), OOBE_CARD, OOBE_GOLD, 1);

    static const char *titles[5] = {
        "Welcome to HepuOS",
        "Timezone",
        "Account type",
        "Create your account",
        "Setup complete"
    };
    static const char *subs[5] = {
        "First-time setup - choose your language.",
        "Choose your local time zone.",
        "Choose how you will use HepuOS.",
        "Set a username and password for your account.",
        "Your account is ready. Welcome to HepuOS."
    };
    int title_idx = (g_step > OOBE_STEPS) ? OOBE_STEPS : g_step;
    oobe_draw_header(s, cx, cy, cw, titles[title_idx], subs[title_idx]);

    if (g_step == 0) oobe_draw_step0(s);
    else if (g_step == 1) oobe_draw_step1(s);
    else if (g_step == 2) oobe_draw_step2(s);
    else if (g_step == 3) oobe_draw_step3(s);
    else oobe_draw_step4(s);

    if (g_step < 4) {
        if (g_step > 0) {
            int bx, by, bw, bh;
            oobe_back_rect(&bx, &by, &bw, &bh);
            oobe_draw_button(s, bx, by, bw, bh, "Back", 0);
        }
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        oobe_draw_button(s, px, py, pw, ph,
                         g_step == 3 ? "Create account" : "Next", 1);
    } else {
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        oobe_draw_button(s, px, py, pw, ph, "Enter desktop", 1);
    }
    hui_draw_text_px(s, oobe_sx(40), g_fh - oobe_sy(40), "HEPU OS 0.69.3",
                     oobe_sf(11), OOBE_MUTED);
}

/* ===== 输入 ===== */
static void oobe_click(int x, int y)
{
    if (g_step == 0) {
        for (int i = 0; i < 2; i++) {
            int rx, ry, rw, rh;
            oobe_lang_rect(i, &rx, &ry, &rw, &rh);
            if (oobe_in_rect(x, y, rx, ry, rw, rh)) {
                g_lang = oobe_lang_index_from_card(i);
                oobe_advance_from(0);
                return;
            }
        }
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        if (oobe_in_rect(x, y, px, py, pw, ph)) oobe_advance_from(0);
    } else if (g_step == 1) {
        for (int i = 0; i < 6; i++) {
            int rx, ry, rw, rh;
            oobe_tz_rect(i, &rx, &ry, &rw, &rh);
            if (oobe_in_rect(x, y, rx, ry, rw, rh)) {
                g_tz = i;
                oobe_advance_from(1);
                return;
            }
        }
        int bx, by, bw, bh;
        oobe_back_rect(&bx, &by, &bw, &bh);
        if (oobe_in_rect(x, y, bx, by, bw, bh)) { oobe_go_back(); return; }
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        if (oobe_in_rect(x, y, px, py, pw, ph)) oobe_advance_from(1);
    } else if (g_step == 2) {
        for (int i = 0; i < 2; i++) {
            int rx, ry, rw, rh;
            oobe_type_rect(i, &rx, &ry, &rw, &rh);
            if (oobe_in_rect(x, y, rx, ry, rw, rh)) {
                g_role = (i == 0) ? HEPU_AUTH_ROLE_NORMAL : HEPU_AUTH_ROLE_DEVELOPER;
                oobe_advance_from(2);
                return;
            }
        }
        int bx, by, bw, bh;
        oobe_back_rect(&bx, &by, &bw, &bh);
        if (oobe_in_rect(x, y, bx, by, bw, bh)) { oobe_go_back(); return; }
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        if (oobe_in_rect(x, y, px, py, pw, ph)) oobe_advance_from(2);
    } else if (g_step == 3) {
        int n = oobe_field_count();
        for (int i = 0; i < n; i++) {
            int rx, ry, rw, rh;
            oobe_field_rect(i, &rx, &ry, &rw, &rh);
            if (oobe_in_rect(x, y, rx, ry, rw, rh)) {
                g_focus = i;
                g_error[0] = '\0';
                return;
            }
        }
        int bx, by, bw, bh;
        oobe_back_rect(&bx, &by, &bw, &bh);
        if (oobe_in_rect(x, y, bx, by, bw, bh)) { oobe_go_back(); return; }
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        if (oobe_in_rect(x, y, px, py, pw, ph)) oobe_submit();
    } else {
        int px, py, pw, ph;
        oobe_primary_rect(&px, &py, &pw, &ph);
        if (oobe_in_rect(x, y, px, py, pw, ph)) oobe_finish();
    }
}

int oobe_ui_handle_mouse(int x, int y, int down, int up)
{
    (void)up;
    if (!g_active) return 0;
    g_hover_x = x;
    g_hover_y = y;
    if (down) oobe_click(x, y);
    return 1;
}

static void oobe_cycle_select(int dir)
{
    if (g_step == 0) {
        g_lang = (g_lang == HEPU_AUTH_LANG_ZH) ? HEPU_AUTH_LANG_EN : HEPU_AUTH_LANG_ZH;
        oobe_preview_lang();
    } else if (g_step == 1) {
        g_tz = (g_tz + dir + 6) % 6;
    } else if (g_step == 2) {
        g_role = (g_role == HEPU_AUTH_ROLE_NORMAL) ?
                 HEPU_AUTH_ROLE_DEVELOPER : HEPU_AUTH_ROLE_NORMAL;
    }
    g_error[0] = '\0';
}

int oobe_ui_handle_key(int code)
{
    if (!g_active) return 0;

    if (g_step == 0) {
        if (code == '1') { g_lang = HEPU_AUTH_LANG_ZH; oobe_preview_lang(); oobe_advance_from(0); }
        else if (code == '2') { g_lang = HEPU_AUTH_LANG_EN; oobe_preview_lang(); oobe_advance_from(0); }
        else if (code == 0x92 || code == 0x93) oobe_cycle_select(code == 0x92 ? -1 : 1);
        else if (code == '\n' || code == '\r' || code == 32) oobe_advance_from(0);
        return 1;
    }
    if (g_step == 1) {
        if (code >= '1' && code <= '6') {
            g_tz = (int)code - '1';
            oobe_advance_from(1);
        } else if (code == 0x90 || code == 0x92) { g_tz = (g_tz + 5) % 6; g_error[0] = 0; }
        else if (code == 0x91 || code == 0x93) { g_tz = (g_tz + 1) % 6; g_error[0] = 0; }
        else if (code == '\n' || code == '\r' || code == 32) oobe_advance_from(1);
        else if (code == 27 || code == 8 || code == 127 || code == 0x0E) oobe_go_back();
        return 1;
    }
    if (g_step == 2) {
        if (code == '1') { g_role = HEPU_AUTH_ROLE_NORMAL; oobe_advance_from(2); }
        else if (code == '2') { g_role = HEPU_AUTH_ROLE_DEVELOPER; oobe_advance_from(2); }
        else if (code == 0x92 || code == 0x93) oobe_cycle_select(code == 0x92 ? -1 : 1);
        else if (code == '\n' || code == '\r' || code == 32) oobe_advance_from(2);
        else if (code == 27 || code == 8 || code == 127 || code == 0x0E) oobe_go_back();
        return 1;
    }
    if (g_step == 3) {
        int n = oobe_field_count();
        if (g_focus < 0) g_focus = 0;
        if (g_focus >= n) g_focus = n - 1;
        if (code == 0x90 || code == 0x48) {
            g_focus = (g_focus + n - 1) % n;
            g_error[0] = '\0';
            return 1;
        }
        if (code == 0x91 || code == 0x50 || code == '\t' || code == 0x0F) {
            g_focus = (g_focus + 1) % n;
            g_error[0] = '\0';
            return 1;
        }
        if (code == '\n' || code == '\r') {
            if (g_focus < n - 1) { g_focus++; g_error[0] = '\0'; }
            else oobe_submit();
            return 1;
        }
        if (code == 27) { oobe_go_back(); return 1; }
        if (code == 8 || code == 127 || code == 0x0E) {
            char *b = oobe_field_buf(g_focus);
            int len = oobe_slen(b);
            if (len > 0) b[len - 1] = '\0';
            g_error[0] = '\0';
            return 1;
        }
        if (code >= 32 && code < 127) {
            if (oobe_field_is_user(g_focus) && code == 32) return 1;
            char *b = oobe_field_buf(g_focus);
            int len = oobe_slen(b);
            if (len < oobe_field_max(g_focus)) {
                b[len] = (char)code;
                b[len + 1] = '\0';
                g_error[0] = '\0';
            }
            return 1;
        }
        return 1;
    }
    /* step 4 */
    if (code == '\n' || code == '\r' || code == 32 || code == 27) oobe_finish();
    return 1;
}
