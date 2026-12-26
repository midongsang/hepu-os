/* ============================================================================
 * HepuOS K2.2 / S2f — files_gui：ring3 文件管理器窗口
 * 通过 SYS_READDIR 枚举目录；每行显示类型、名称、修改日期、大小。
 * 左键目录进入；右键文件/目录弹出菜单 -> PROPERTIES 属性浮层：
 *   文件类型、大小、修改时间、inode 变更时间、创建时间说明、打开方式、
 *   OWNER/GROUP/OTHER 的 R/W/X 可点击权限位（APPLY 调 SYS_CHMOD 落盘）。
 * EXT2 不存 birth time：创建时间栏如实显示 N/A (EXT2)，不伪造。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define INIT_W 720
#define INIT_H 460
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_ENT 14
#define ROW_Y0 96
#define ROW_H 23
#define O_WRONLY 1
#define O_CREAT  0x40

typedef struct { const char *label; const char *path; } nav_t;
static const nav_t g_nav[3] = {
    {"ROOT", "/"}, {"DATA", "/data"}, {"BIN", "/bin"}
};

static char g_path[160] = "/";
static char g_names[MAX_ENT][64];
static char g_types[MAX_ENT];
static uint32_t g_sizes[MAX_ENT];
static uint32_t g_modes[MAX_ENT];
static uint32_t g_mtime[MAX_ENT];
static uint32_t g_ctime[MAX_ENT];
static int g_count;
static int g_status;
static int g_total;
static char g_err[80];
static int g_need_draw;
static int g_ticks;

/* 行右键菜单 */
static int g_ctx_open;
static int g_ctx_row;
static int g_ctx_x, g_ctx_y;
#define CTX_W 148
#define CTX_ITEM_H 26
#define CTX_H (CTX_ITEM_H * 2 + 8)

/* 属性浮层 */
static int g_props_open;
static int g_prop_row;
static char g_prop_name[64];
static char g_prop_path[200];
static uint32_t g_prop_mode;
static uint32_t g_prop_size;
static uint32_t g_prop_mtime, g_prop_ctime;
static int g_prop_isdir;
static char g_prop_type[48];
static const char *g_prop_openwith;
static int g_prop_perm;      /* 待应用的 0777 位 */
static char g_msg[80];
static int g_msg_ticks = -10000;

static int streq(const char *a, const char *b) { return strcmp(a, b) == 0; }

static void copy_str(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static void append_str(char *d, int cap, const char *s)
{
    int n = (int)strlen(d);
    for (int i = 0; s && s[i] && n < cap - 1; i++) d[n++] = s[i];
    d[n] = 0;
}

static void path_up(char *p)
{
    int n = (int)strlen(p);
    if (n <= 1) { strcpy(p, "/"); return; }
    while (n > 1 && p[n - 1] == '/') n--;
    while (n > 1 && p[n - 1] != '/') n--;
    if (n > 1) n--;
    p[n] = 0;
    if (p[0] == 0) strcpy(p, "/");
}

static void path_join(char *out, int cap, const char *base, const char *name)
{
    if (streq(name, "..")) {
        copy_str(out, cap, base);
        path_up(out);
        return;
    }
    int pos = 0;
    int bl = (int)strlen(base);
    for (int i = 0; i < bl && pos < cap - 1; i++) out[pos++] = base[i];
    if (pos == 0 || out[pos - 1] != '/') {
        if (pos < cap - 1) out[pos++] = '/';
    }
    for (int i = 0; name[i] && pos < cap - 1; i++) out[pos++] = name[i];
    out[pos] = 0;
}

/* 读取 Linux x86_64 struct stat 原始 144 字节中我们需要的字段。 */
static int stat_raw(const char *path, uint32_t *mode, uint32_t *size,
                    uint32_t *mtime, uint32_t *ctime, uint32_t *atime)
{
    uint64_t sb[18];
    for (int i = 0; i < 18; i++) sb[i] = 0;
    int rc = (int)syscall2(SYS_STAT, (uint64_t)(uintptr_t)path,
                           (uint64_t)(uintptr_t)sb);
    const unsigned char *b = (const unsigned char *)sb;
    if (rc != 0) return -1;
    uint32_t m = 0, sz = 0;
    uint64_t mt = 0, ct = 0, at = 0;
    for (int i = 0; i < 4; i++) {
        m  |= (uint32_t)b[24 + i] << (i * 8);
        sz |= (uint32_t)b[48 + i] << (i * 8);
    }
    for (int i = 0; i < 8; i++) {
        mt |= (uint64_t)b[88 + i] << (i * 8);
        ct |= (uint64_t)b[104 + i] << (i * 8);
        at |= (uint64_t)b[72 + i] << (i * 8);
    }
    if (mode) *mode = m;
    if (size) *size = sz;
    if (mtime) *mtime = (uint32_t)mt;
    if (ctime) *ctime = (uint32_t)ct;
    if (atime) *atime = (uint32_t)at;
    return 0;
}

static void load_dir(const char *path)
{
    static char buf[4096];
    g_count = 0;
    g_status = 0;
    g_err[0] = 0;
    g_ctx_open = 0;
    g_props_open = 0;
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) {
        strcpy(g_err, "READDIR FAILED");
        g_status = 1;
        return;
    }
    g_total = 0;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3; /* name\0 type\0 \0 */
        if (nl == 0 || streq(name, ".")) continue;
        g_total++;
        if (g_count < MAX_ENT) {
            int k = 0;
            for (; k < nl && k < 63; k++) g_names[g_count][k] = name[k];
            g_names[g_count][k] = 0;
            g_types[g_count] = t;
            g_sizes[g_count] = 0;
            g_modes[g_count] = 0;
            g_mtime[g_count] = 0;
            g_ctime[g_count] = 0;
            char full[220];
            path_join(full, sizeof(full), path, g_names[g_count]);
            (void)stat_raw(full, &g_modes[g_count], &g_sizes[g_count],
                           &g_mtime[g_count], &g_ctime[g_count], 0);
            g_count++;
        }
    }
}

/* Unix UTC 秒 -> 本地 "YYYY-MM-DD HH:MM"（默认 UTC+8，与顶栏本地时钟一致）。 */
static void fmt_time(uint32_t ts, char *out, int cap)
{
    if (ts == 0) { copy_str(out, cap, "----/--/-- --:--"); return; }
    ts += 8u * 3600u;
    uint32_t days = ts / 86400u;
    uint32_t rem = ts % 86400u;
    int hh = (int)(rem / 3600u);
    int mm = (int)((rem % 3600u) / 60u);
    int z = (int)days + 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    int m = (int)(mp + (mp < 10 ? 3 : -9));
    if (m <= 2) y++;
    char tmp[32];
    itoa(y, tmp, 10);
    copy_str(out, cap, tmp);
    append_str(out, cap, "-");
    if (m < 10) append_str(out, cap, "0");
    itoa(m, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, "-");
    if (d < 10) append_str(out, cap, "0");
    itoa(d, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, " ");
    if (hh < 10) append_str(out, cap, "0");
    itoa(hh, tmp, 10); append_str(out, cap, tmp);
    append_str(out, cap, ":");
    if (mm < 10) append_str(out, cap, "0");
    itoa(mm, tmp, 10); append_str(out, cap, tmp);
}

static void fmt_size(uint32_t sz, int isdir, char *out, int cap)
{
    if (isdir) { copy_str(out, cap, "<DIR>"); return; }
    if (sz < 1024u) {
        char tmp[16];
        itoa((int)sz, tmp, 10);
        copy_str(out, cap, tmp);
        append_str(out, cap, " B");
    } else if (sz < 1024u * 1024u) {
        char tmp[16];
        itoa((int)(sz / 1024u), tmp, 10);
        copy_str(out, cap, tmp);
        append_str(out, cap, " KB");
    } else {
        char tmp[16];
        itoa((int)(sz / (1024u * 1024u)), tmp, 10);
        copy_str(out, cap, tmp);
        append_str(out, cap, " MB");
    }
}

static const char *file_ext(const char *name)
{
    const char *dot = 0;
    for (int i = 0; name[i]; i++) {
        if (name[i] == '/') return "";
        if (name[i] == '.') dot = name + i + 1;
    }
    return dot ? dot : "";
}

static int ext_is(const char *ext, const char *a)
{
    int i = 0;
    for (; ext[i] && a[i]; i++) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != a[i]) return 0;
    }
    return ext[i] == 0 && a[i] == 0;
}

static const char *open_with_for(const char *name, char type)
{
    if (type == 'd') return "FILES (FOLDER)";
    const char *e = file_ext(name);
    if (ext_is(e, "txt") || ext_is(e, "md") || ext_is(e, "log") ||
        ext_is(e, "cfg") || ext_is(e, "conf") || ext_is(e, "ini") ||
        ext_is(e, "lst"))
        return "NOTES";
    if (ext_is(e, "hug")) return "HEPU-RUNAP";
    if (ext_is(e, "elf") || ext_is(e, "sh")) return "TERMINAL";
    return "UNASSIGNED";
}

static void set_type_label(const char *name, char type, char *out, int cap)
{
    if (type == 'd') { copy_str(out, cap, "FOLDER"); return; }
    const char *e = file_ext(name);
    if (!e[0]) { copy_str(out, cap, "FILE (NO EXT)"); return; }
    char up[24];
    int i = 0;
    for (; e[i] && i < 20; i++) {
        char c = e[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        up[i] = c;
    }
    up[i] = 0;
    copy_str(out, cap, up);
    append_str(out, cap, " FILE");
}

/* S2g：按当前表面尺寸重排列（不再缩放整张位图）。宽 <430 时隐藏 MODIFIED 列。 */
static void files_cols(int *date_x, int *size_x, int *show_date)
{
    *size_x = g_win_w - 78;
    if (g_win_w >= 430) {
        *date_x = *size_x - 172;
        *show_date = 1;
    } else {
        *date_x = 0;
        *show_date = 0;
    }
}

static int files_list_bottom(void)
{
    int lim = ROW_Y0 + g_count * ROW_H;
    int vis = g_win_h - 26;
    return lim < vis ? lim : vis;
}

static void props_geom(int *dx, int *dy, int *dw, int *dh)
{
    int w = g_win_w - 24, h = g_win_h - 24;
    if (w > 540) w = 540;
    if (h > 340) h = 340;
    if (w < 200) w = 200;
    if (h < 200) h = 200;
    if (w > g_win_w - 4) w = g_win_w - 4;
    if (h > g_win_h - 4) h = g_win_h - 4;
    *dw = w; *dh = h;
    *dx = (g_win_w - w) / 2;
    *dy = (g_win_h - h) / 2;
    if (*dx < 0) *dx = 0;
    if (*dy < 0) *dy = 0;
}

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label)
{
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 15) / 2, w, label, 13, HUI_COLOR_TEXT);
}

static void draw_clipped(hdesk_t *d, int x, int y, const char *s, int maxw,
                         int px, uint32_t color)
{
    char tmp[128];
    int i = 0;
    for (; s[i] && i < 120; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width(tmp, px) > maxw) tmp[--i] = 0;
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

/* 弹窗公开绘制顺序在列表之后（右上角小块，不遮住整窗）。 */
static void draw_ctx_menu(hdesk_t *d)
{
    if (!g_ctx_open) return;
    int x = g_ctx_x, y = g_ctx_y;
    if (x + CTX_W > g_win_w - 4) x = g_win_w - 4 - CTX_W;
    if (y + CTX_H > g_win_h - 4) y = g_win_h - 4 - CTX_H;
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    g_ctx_x = x; g_ctx_y = y;
    hdesk_fill_rect(d, x, y, CTX_W, CTX_H, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, x, y, CTX_W, CTX_H, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x + 12, y + 7, "PROPERTIES", 13, HUI_COLOR_TEXT);
    hui_draw_text_px(&d->surf, x + 12, y + 7 + CTX_ITEM_H, "CANCEL", 13,
                     HUI_COLOR_MUTED);
}

static void draw_props(hdesk_t *d)
{
    if (!g_props_open) return;
    int dw, dh, dx, dy;
    props_geom(&dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 20, dy + 14, "PROPERTIES", 15, HUI_COLOR_ACCENT);

    int ly = dy + 44;
    int lx = dx + 20, vx = dx + 116;
    char line[160], tb[40];
    copy_str(line, sizeof(line), "NAME");           hui_draw_text_px(&d->surf, lx, ly, line, 13, HUI_COLOR_MUTED);
    draw_clipped(d, vx, ly, g_prop_name, dw - 136, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "TYPE", 13, HUI_COLOR_MUTED);
    draw_clipped(d, vx, ly, g_prop_type, dw - 136, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "SIZE", 13, HUI_COLOR_MUTED);
    fmt_size(g_prop_size, g_prop_isdir, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "MODIFIED", 13, HUI_COLOR_MUTED);
    fmt_time(g_prop_mtime, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "CHANGED", 13, HUI_COLOR_MUTED);
    fmt_time(g_prop_ctime, tb, sizeof(tb));
    hui_draw_text_px(&d->surf, vx, ly, tb, 13, HUI_COLOR_TEXT); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "CREATED", 13, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, vx, ly, "N/A (EXT2 NO BIRTH TIME)", 13, HUI_COLOR_MUTED); ly += 23;
    hui_draw_text_px(&d->surf, lx, ly, "OPENS WITH", 13, HUI_COLOR_MUTED);
    hui_draw_text_px(&d->surf, vx, ly, g_prop_openwith, 13, HUI_COLOR_TEXT); ly += 26;

    char perm[48];
    copy_str(perm, sizeof(perm), "PERMISSIONS  ");
    append_str(perm, sizeof(perm), (g_prop_mode & 0100000) ? "FILE " : "DIR  ");
    append_str(perm, sizeof(perm), "OCTAL ");
    /* 手写三位八进制，避免 itoa 前导零问题 */
    char oct[4];
    oct[0] = (char)('0' + ((g_prop_perm >> 6) & 7));
    oct[1] = (char)('0' + ((g_prop_perm >> 3) & 7));
    oct[2] = (char)('0' + (g_prop_perm & 7));
    oct[3] = 0;
    append_str(perm, sizeof(perm), oct);
    hui_draw_text_px(&d->surf, lx, ly, perm, 13, HUI_COLOR_ACCENT); ly += 22;

    static const char *const who[3] = {"OWNER", "GROUP", "OTHER"};
    static const int bits[3][3] = {
        {0400, 0200, 0100}, {0040, 0020, 0010}, {0004, 0002, 0001}
    };
    for (int r = 0; r < 3; r++) {
        int ry = ly + r * 24;
        hui_draw_text_px(&d->surf, dx + 24, ry, who[r], 12, HUI_COLOR_MUTED);
        for (int c = 0; c < 3; c++) {
            int bx = dx + 118 + c * 54;
            int on = (g_prop_perm & bits[r][c]) != 0;
            hdesk_fill_rect(d, bx, ry, 17, 17, on ? HUI_COLOR_ACCENT : HUI_COLOR_INPUT);
            hdesk_draw_frame(d, bx, ry, 17, 17, 2, HUI_COLOR_BORDER);
            if (on)
                hui_draw_text_px(&d->surf, bx + 4, ry + 1, "X", 13, HUI_COLOR_WINDOW);
            hui_draw_text_px(&d->surf, bx + 22, ry + 1,
                             c == 0 ? "R" : (c == 1 ? "W" : "X"), 13, HUI_COLOR_TEXT);
        }
    }
    draw_button(d, dx + dw - 240, dy + dh - 44, 100, 28, "APPLY");
    draw_button(d, dx + dw - 124, dy + dh - 44, 100, 28, "CLOSE");
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);

    for (int i = 0; i < 3; i++) draw_button(d, 10 + i * 92, 8, 86, 28, g_nav[i].label);
    draw_button(d, g_win_w - 104, 8, 94, 28, "REFRESH");

    hdesk_fill_rect(d, 10, 42, g_win_w - 20, 26, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, 10, 42, g_win_w - 20, 26, 2, HUI_COLOR_BORDER);
    draw_clipped(d, 18, 48, g_path, g_win_w - 36, 13, HUI_COLOR_ACCENT);

    /* 列头（S2g 响应式列位置） */
    int date_x, size_x, show_date;
    files_cols(&date_x, &size_x, &show_date);
    int name_max = (show_date ? date_x : size_x) - 52 - 8;
    if (name_max < 24) name_max = 24;
    hui_draw_text_px(&d->surf, 52, 78, "NAME", 12, HUI_COLOR_ACCENT);
    if (show_date)
        hui_draw_text_px(&d->surf, date_x, 78, "MODIFIED", 12, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, size_x, 78, "SIZE", 12, HUI_COLOR_ACCENT);

    if (g_status) {
        hui_draw_text_px(&d->surf, 20, ROW_Y0 + 14, g_err, 13, HUI_COLOR_ERR);
    } else {
        for (int i = 0; i < g_count; i++) {
            int y = ROW_Y0 + i * ROW_H;
            if (y + ROW_H - 2 > g_win_h - 24) break;
            int isdir = (g_types[i] == 'd');
            hdesk_fill_rect(d, 12, y, g_win_w - 24, ROW_H - 2,
                            (i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
            if (g_ctx_open && g_ctx_row == i)
                hdesk_draw_frame(d, 12, y, g_win_w - 24, ROW_H - 2, 2, HUI_COLOR_ACCENT);
            hdesk_draw_text(d, 18, y + 4, isdir ? "[D]" : "[F]", 1,
                            isdir ? HUI_COLOR_ACCENT : HUI_COLOR_MUTED);
            draw_clipped(d, 52, y + 4, g_names[i], name_max, 13, HUI_COLOR_TEXT);
            char tb[32];
            if (show_date) {
                fmt_time(g_mtime[i], tb, sizeof(tb));
                hui_draw_text_px(&d->surf, date_x, y + 4, tb, 12, HUI_COLOR_MUTED);
            }
            fmt_size(g_sizes[i], isdir, tb, sizeof(tb));
            hui_draw_text_px(&d->surf, size_x, y + 4, tb, 12, HUI_COLOR_MUTED);
        }
        if (g_count == 0)
            hui_draw_text_px(&d->surf, 20, ROW_Y0 + 14, "(EMPTY DIRECTORY)", 13,
                             HUI_COLOR_MUTED);
    }

    char info[160];
    copy_str(info, sizeof(info), "ENTRIES ");
    char nb[16];
    itoa(g_total, nb, 10); append_str(info, sizeof(info), nb);
    if (g_win_w < 640)
        append_str(info, sizeof(info), "  - DIR=OPEN  RCLICK=PROPERTIES  ESC=EXIT");
    else
        append_str(info, sizeof(info), "  - CLICK DIR TO OPEN  RIGHT-CLICK PROPERTIES  ESC EXIT");
    draw_clipped(d, 14, g_win_h - 21, info, g_win_w - 28, 11, HUI_COLOR_MUTED);

    if (g_ticks - g_msg_ticks < 300 && g_msg[0]) {
        int mw = 180;
        if (mw > g_win_w - 20) mw = g_win_w - 20;
        int mx = g_win_w - 10 - mw;
        if (mx < 10) mx = 10;
        hdesk_fill_rect(d, mx, 42, mw, 26, HUI_COLOR_ROW);
        hdesk_draw_frame(d, mx, 42, mw, 26, 2, HUI_COLOR_ACCENT);
        draw_clipped(d, mx + 8, 48, g_msg, mw - 16, 12, HUI_COLOR_ERR);
    }

    draw_ctx_menu(d);
    draw_props(d);
}

static int handle_click(const char *name, char type)
{
    if (type != 'd' && !streq(name, "..")) return 0;
    char np[160];
    path_join(np, sizeof(np), g_path, name);
    strcpy(g_path, np);
    strcpy(g_err, "LOADING");
    g_status = 1;
    printf("[FILES-GUI] cd %s\n", g_path);
    return 1;
}

static void open_props(int row)
{
    if (row < 0 || row >= g_count) return;
    g_prop_row = row;
    g_ctx_open = 0;
    g_props_open = 1;
    copy_str(g_prop_name, sizeof(g_prop_name), g_names[row]);
    path_join(g_prop_path, sizeof(g_prop_path), g_path, g_names[row]);
    g_prop_mode = g_modes[row];
    g_prop_size = g_sizes[row];
    g_prop_mtime = g_mtime[row];
    g_prop_ctime = g_ctime[row];
    g_prop_perm = (int)(g_prop_mode & 0777u);
    g_prop_isdir = (g_types[row] == 'd');
    g_prop_type[0] = 0;
    set_type_label(g_names[row], g_types[row], g_prop_type, sizeof(g_prop_type));
    g_prop_openwith = open_with_for(g_names[row], g_types[row]);
    printf("[FILES-GUI] props open name=%s mode=%03o type=%s openwith=%s\n",
           g_prop_name, g_prop_perm, g_prop_type, g_prop_openwith);
    g_need_draw = 1;
}

static void prop_apply(void)
{
    uint32_t nm = (g_prop_mode & 07000u) | (uint32_t)(g_prop_perm & 0777);
    int rc = (int)syscall2(SYS_CHMOD, (uint64_t)(uintptr_t)g_prop_path, nm);
    printf("[FILES-GUI] chmod path=%s old=%03o new=%03o rc=%d\n",
           g_prop_path, g_prop_perm, (int)(nm & 0777u), rc);
    if (rc == 0) {
        uint32_t m = 0, sz = 0, mt = 0, ct = 0;
        if (stat_raw(g_prop_path, &m, &sz, &mt, &ct, 0) == 0) {
            g_prop_mode = m; g_prop_size = sz; g_prop_mtime = mt; g_prop_ctime = ct;
            g_modes[g_prop_row] = m; g_sizes[g_prop_row] = sz;
            g_mtime[g_prop_row] = mt; g_ctime[g_prop_row] = ct;
            g_prop_perm = (int)(m & 0777u);
        }
        copy_str(g_msg, sizeof(g_msg), "PERMISSIONS UPDATED");
        printf("[FILES-GUI] chmod ok mode=%03o\n", g_prop_perm);
    } else {
        copy_str(g_msg, sizeof(g_msg), "CHMOD FAILED");
    }
    g_msg_ticks = g_ticks;
}

int main(void)
{
    printf("[FILES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "FILES") != 0) {
        printf("[FILES-GUI] FAIL connect\n");
        return 1;
    }
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    load_dir(g_path);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[FILES-GUI] READY pid=%d count=%d\n", getpid(), g_count);

    int quit = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                g_ctx_open = 0;
                printf("[FILES-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) {
                    if (g_props_open) { g_props_open = 0; g_need_draw = 1; }
                    else if (g_ctx_open) { g_ctx_open = 0; g_need_draw = 1; }
                    else quit = 1;
                } else if (code == 'r' || code == 'R') {
                    load_dir(g_path);
                    g_need_draw = 1;
                } else if (g_props_open && (code == '\n' || code == '\r')) {
                    prop_apply();
                    g_need_draw = 1;
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int lbtn = (buttons & 1) != 0;
                int rbtn = (buttons & 2) != 0;
                int lp = lbtn && !(prev_buttons & 1);
                int rp = rbtn && !(prev_buttons & 2);
                prev_buttons = buttons;
                if (!lp && !rp) continue;

                if (g_props_open) {
                    if (!lp) continue;
                    int dw, dh, dx, dy;
                    props_geom(&dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 240, dy + dh - 44, 100, 28)) {
                        prop_apply();
                        g_need_draw = 1;
                    } else if (hdesk_hit(x, y, dx + dw - 124, dy + dh - 44, 100, 28)) {
                        g_props_open = 0;
                        g_need_draw = 1;
                    } else {
                        int ly = dy + 44 + 6 * 23 + 26 + 22; /* 权限网格起点 */
                        int gy = y - ly;
                        int gr = gy >= 0 ? gy / 24 : -1;
                        if (gr >= 0 && gr < 3 && gy % 24 < 21) {
                            int gx = x - (dx + 118);
                            int gc = gx >= 0 ? gx / 54 : -1;
                            int off = gx >= 0 ? gx % 54 : 99;
                            if (gc >= 0 && gc < 3 && off < 21) {
                                static const int bits[3][3] = {
                                    {0400, 0200, 0100}, {0040, 0020, 0010},
                                    {0004, 0002, 0001}
                                };
                                g_prop_perm ^= bits[gr][gc];
                                printf("[FILES-GUI] perm toggle %s %03o\n",
                                       g_prop_name, g_prop_perm);
                                g_need_draw = 1;
                            }
                        }
                    }
                    continue;
                }

                if (g_ctx_open) {
                    int mx = g_ctx_x, my = g_ctx_y;
                    if (lp && x >= mx && x < mx + CTX_W && y >= my && y < my + CTX_H) {
                        int item = (y - my) / CTX_ITEM_H;
                        if (item == 0) open_props(g_ctx_row);
                        else { g_ctx_open = 0; g_need_draw = 1; }
                        continue;
                    }
                    g_ctx_open = 0;
                    g_need_draw = 1;
                    if (!rp) continue;
                }

                if (rp) {
                    if (x >= 12 && x < g_win_w - 12 && y >= ROW_Y0 &&
                        y < files_list_bottom()) {
                        g_ctx_row = (y - ROW_Y0) / ROW_H;
                        g_ctx_x = x; g_ctx_y = y;
                        g_ctx_open = 1;
                        printf("[FILES-GUI] ctx open row=%d name=%s at=%d,%d\n",
                               g_ctx_row, g_names[g_ctx_row], x, y);
                        g_need_draw = 1;
                    }
                    continue;
                }

                int changed = 0;
                if (hdesk_hit(x, y, g_win_w - 104, 8, 94, 28)) {
                    load_dir(g_path);
                    changed = 1;
                } else {
                    for (int i = 0; i < 3; i++) {
                        if (hdesk_hit(x, y, 10 + i * 92, 8, 86, 28)) {
                            strcpy(g_path, g_nav[i].path);
                            load_dir(g_path);
                            changed = 1;
                            break;
                        }
                    }
                }
                if (!changed && x >= 12 && x < g_win_w - 12 && y >= ROW_Y0 &&
                    y < files_list_bottom()) {
                    int row = (y - ROW_Y0) / ROW_H;
                    if (row >= 0 && row < g_count) {
                        changed = handle_click(g_names[row], g_types[row]);
                        if (changed) load_dir(g_path);
                    }
                }
                if (changed) g_need_draw = 1;
            }
        }
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        g_ticks++;
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_ticks > 20 && g_status && g_err[0] && streq(g_err, "LOADING")) {
            load_dir(g_path);
            g_need_draw = 1;
            g_status = 0;
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[FILES-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
