/* ============================================================================
 * HepuOS S3d-1 — files_gui：ring3 文件管理器窗口（hpdesk 能力对齐）
 * 列表：类型/名称/修改日期/大小；左键目录进入、文本文件交 Editor、其它交只读查看器。
 * 右键行菜单：OPEN / VIEW / OPEN IN EDITOR / COPY / PASTE / RENAME / DELETE /
 *              PROPERTIES；空白菜单：NEW FILE / NEW FOLDER / PASTE / REFRESH。
 * 浮层：重命名/新建输入框、删除二次确认、属性（类型/时间/打开方式/权限位）、
 *       只读查看器（文本折行滚动 + PNG 缩放显示）。
 * 文件操作走内核真实 syscall：SYS_RENAME/SYS_UNLINK/SYS_MKDIR/SYS_RMDIR/
 * SYS_READDIR/SYS_CHMOD；目录复制/删除有深度与条目上限并如实报告失败。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "../desk_shell/wp_png.h"

#define INIT_W 720
#define INIT_H 460
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_ENT 14
#define ROW_Y0 96
#define ROW_H 23
#define O_WRONLY 1
#define O_CREAT  0x40
#define EDITOR_REQ "/data/k2_editor_request"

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

/* 右键菜单（动态项） */
enum {
    ACT_NONE = 0, ACT_OPEN, ACT_VIEW, ACT_EDITOR, ACT_COPY, ACT_PASTE,
    ACT_RENAME, ACT_DELETE, ACT_PROPS, ACT_NEWFILE, ACT_NEWFOLDER,
    ACT_REFRESH, ACT_CANCEL
};
static int g_ctx_open;
static int g_ctx_row;       /* -1=空白处 */
static int g_ctx_x, g_ctx_y;
static int g_ctx_n;
static int g_ctx_ids[10];
static char g_ctx_labels[10][24];
#define CTX_W 176
#define CTX_ITEM_H 26

/* 剪贴板（单文件/目录，复制非剪切） */
static int g_clip_valid;
static char g_clip_path[220];
static char g_clip_name[64];
static int g_clip_isdir;

/* 输入提示浮层 */
enum { PR_NONE = 0, PR_RENAME, PR_NEWFILE, PR_NEWFOLDER };
static int g_prompt_open;
static int g_prompt_kind;
static int g_prompt_row;
static char g_prompt_title[64];
static char g_prompt_buf[64];
static int g_prompt_len;

/* 删除确认浮层 */
static int g_confirm_del;
static int g_confirm_row;
static char g_confirm_name[64];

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
static int g_prop_perm;
static char g_msg[96];
static int g_msg_ticks = -10000;

/* 只读查看器浮层 */
static int g_view_open;
static char g_view_name[64];
static char g_view_buf[4097];
static int g_view_len;
static int g_view_trunc;
static int g_view_png;
static int g_view_scroll;
static wp_png_image_t g_view_img;
#define VIEW_LINES 200
#define VIEW_LINE_CH 96
static char g_vlines[VIEW_LINES][VIEW_LINE_CH];
static int g_vline_count;
#define VIEW_TEXT_MAX 4096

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

static void append_int(char *d, int cap, int v)
{
    char nb[16];
    itoa(v, nb, 10);
    append_str(d, cap, nb);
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

static int path_exists(const char *p)
{
    uint32_t m = 0;
    return stat_raw(p, &m, 0, 0, 0, 0) == 0;
}

static void load_dir(const char *path)
{
    static char buf[4096];
    g_count = 0;
    g_status = 0;
    g_err[0] = 0;
    g_ctx_open = 0;
    g_props_open = 0;
    g_prompt_open = 0;
    g_confirm_del = 0;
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
        off += nl + 3;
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
        itoa((int)sz, out, 10);
        append_str(out, cap, " B");
    } else if (sz < 1024u * 1024u) {
        itoa((int)(sz / 1024u), out, 10);
        append_str(out, cap, " KB");
    } else {
        itoa((int)(sz / (1024u * 1024u)), out, 10);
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

static int is_text_name(const char *name)
{
    static const char *const exts[] = {
        "txt", "md", "log", "cfg", "conf", "ini", "lst", "hsqml", "json",
        "sh", "c", "h", "py", "js", "csv", "xml", "html", "yaml", "rs", "go", 0
    };
    const char *e = file_ext(name);
    for (int i = 0; exts[i]; i++) if (ext_is(e, exts[i])) return 1;
    return 0;
}

static const char *open_with_for(const char *name, char type)
{
    if (type == 'd') return "FILES (FOLDER)";
    if (is_text_name(name)) return "EDITOR";
    if (ext_is(file_ext(name), "hug")) return "HEPU-RUNAP";
    if (ext_is(file_ext(name), "elf") || ext_is(file_ext(name), "sh")) return "VIEWER / TERMINAL";
    return "VIEWER";
}

static void set_type_label(const char *name, char type, char *out, int cap)
{
    if (type == 'd') { copy_str(out, cap, hui_tr("FOLDER")); return; }
    const char *e = file_ext(name);
    if (!e[0]) { copy_str(out, cap, hui_tr("FILE (NO EXT)")); return; }
    char up[24];
    int i = 0;
    for (; e[i] && i < 20; i++) {
        char c = e[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        up[i] = c;
    }
    up[i] = 0;
    copy_str(out, cap, up);
    append_str(out, cap, hui_lang_is_zh() ? " 文件" : " FILE");
}

static void note_msg(const char *s)
{
    copy_str(g_msg, sizeof(g_msg), s);
    g_msg_ticks = g_ticks;
}

static void files_cols(int *date_x, int *size_x, int *show_date)
{
    *size_x = g_win_w - 78;
    /* S3c-2c：250% 下窗口约 385 逻辑宽，仍保留修改日期列（压缩列距而非丢弃）。 */
    if (g_win_w >= 330) {
        *date_x = *size_x - 150;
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

static void dialog_geom(int wantw, int wanth, int *dx, int *dy, int *dw, int *dh)
{
    int w = wantw, h = wanth;
    if (w > g_win_w - 12) w = g_win_w - 12;
    if (h > g_win_h - 12) h = g_win_h - 12;
    if (w < 160) w = 160;
    if (h < 100) h = 100;
    *dw = w; *dh = h;
    *dx = (g_win_w - w) / 2;
    *dy = (g_win_h - h) / 2;
    if (*dx < 0) *dx = 0;
    if (*dy < 0) *dy = 0;
}

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label,
                        int primary)
{
    hdesk_fill_rect(d, x, y, w, h, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 15) / 2, w, label, 13,
                            primary ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

static void draw_clipped(hdesk_t *d, int x, int y, const char *s, int maxw,
                         int px, uint32_t color)
{
    char tmp[128];
    int i = 0;
    for (; s && s[i] && i < 120; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width(tmp, px) > maxw) {
        tmp[--i] = 0;
        /* S3b-4: 不截断 UTF-8 多字节序列中间。 */
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

/* S3b-4: 文件名/路径/用户输入/文件内容是不翻译的数据，使用 raw 接口。 */
static void draw_clipped_raw(hdesk_t *d, int x, int y, const char *s, int maxw,
                             int px, uint32_t color)
{
    char tmp[128];
    int i = 0;
    for (; s && s[i] && i < 120; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width_raw(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px_raw(&d->surf, x, y, tmp, px, color);
}

/* ------------------------------ 文件动作 ------------------------------ */

static void open_in_editor(const char *full, const char *name)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)EDITOR_REQ);
    int fd = open(EDITOR_REQ, O_WRONLY | O_CREAT);
    if (fd >= 0) {
        int n = (int)strlen(full);
        write(fd, full, (size_t)n);
        write(fd, "\n", 1);
        close(fd);
    }
    int pid = fork();
    if (pid == 0) {
        char *argv[3];
        argv[0] = (char *)"/bin/editor_gui.elf";
        argv[1] = (char *)full;
        argv[2] = 0;
        char *envp[1];
        envp[0] = 0;
        execve(argv[0], argv, envp);
        exit(127);
    }
    printf("[FILES-GUI] open-editor path=%s fork=%d\n", full, pid);
    if (pid > 0) {
        char msg[96];
        copy_str(msg, sizeof(msg), hui_tr("OPENED IN EDITOR: "));
        append_str(msg, sizeof(msg), name);
        note_msg(msg);
    } else {
        note_msg("EDITOR FORK FAILED");
    }
}

static void build_vlines(int maxw)
{
    g_vline_count = 0;
    int i = 0;
    char tmp[VIEW_LINE_CH];
    while (i < g_view_len && g_vline_count < VIEW_LINES) {
        int len = 0;
        while (i < g_view_len && g_view_buf[i] != '\n') {
            unsigned char c = (unsigned char)g_view_buf[i];
            if (c == '\r' || c == '\t') c = ' ';
            int step = 1;
            if (c >= 0xC0) {
                if ((c & 0xE0) == 0xC0) step = 2;
                else if ((c & 0xF0) == 0xE0) step = 3;
                else if ((c & 0xF8) == 0xF0) step = 4;
                for (int k = 1; k < step; k++) {
                    if (i + k >= g_view_len ||
                        ((unsigned char)g_view_buf[i + k] & 0xC0) != 0x80) {
                        step = k;
                        break;
                    }
                }
            }
            if (len + step > VIEW_LINE_CH - 1) break;
            for (int k = 0; k < step; k++) {
                unsigned char ck = (unsigned char)g_view_buf[i + k];
                if (ck == '\r' || ck == '\t') ck = ' ';
                tmp[len++] = (char)ck;
            }
            tmp[len] = 0;
            if (len > step && hui_text_width_raw(tmp, 13) > maxw) {
                len -= step;
                tmp[len] = 0;
                break;
            }
            i += step;
        }
        tmp[len] = 0;
        copy_str(g_vlines[g_vline_count], VIEW_LINE_CH, tmp);
        g_vline_count++;
        if (i < g_view_len && g_view_buf[i] == '\n') i++;
        else if (len == 0) i++;
    }
    if (g_vline_count == 0) {
        copy_str(g_vlines[0], VIEW_LINE_CH, "(EMPTY FILE)");
        g_vline_count = 1;
    }
}

static void open_viewer(const char *full, const char *name, char type)
{
    uint32_t sz = 0, m = 0, mt = 0, ct = 0;
    stat_raw(full, &m, &sz, &mt, &ct, 0);
    copy_str(g_view_name, sizeof(g_view_name), name);
    g_view_open = 1;
    g_view_scroll = 0;
    g_view_png = 0;
    g_view_trunc = 0;
    g_view_len = 0;
    g_view_buf[0] = 0;
    if (type == 'd') {
        copy_str(g_view_buf, sizeof(g_view_buf), "(FOLDER - USE OPEN TO ENTER)");
        g_view_len = (int)strlen(g_view_buf);
        note_msg("FOLDER CANNOT BE VIEWED");
        return;
    }
    int fd = open(full, 0);
    if (fd < 0) {
        copy_str(g_view_buf, sizeof(g_view_buf), "READ FAILED");
        g_view_len = (int)strlen(g_view_buf);
        note_msg("VIEWER READ FAILED");
        return;
    }
    int n = (int)read(fd, g_view_buf, VIEW_TEXT_MAX);
    close(fd);
    if (n < 0) n = 0;
    g_view_buf[n] = 0;
    g_view_len = n;
    g_view_trunc = (sz > (uint32_t)n) ? 1 : 0;
    if (n >= 8 && (unsigned char)g_view_buf[0] == 0x89 &&
        g_view_buf[1] == 'P' && g_view_buf[2] == 'N' && g_view_buf[3] == 'G') {
        if (wp_png_decode_file(full, &g_view_img) == 0) {
            g_view_png = 1;
            printf("[FILES-GUI] viewer png name=%s size=%dx%d\n",
                   name, g_view_img.width, g_view_img.height);
        }
    }
    printf("[FILES-GUI] viewer open name=%s bytes=%d trunc=%d png=%d\n",
           name, g_view_len, g_view_trunc, g_view_png);
    note_msg("READ-ONLY VIEW");
}

static int open_default(int row)
{
    if (row < 0 || row >= g_count) return 0;
    char full[220];
    path_join(full, sizeof(full), g_path, g_names[row]);
    if (g_types[row] == 'd' || streq(g_names[row], "..")) {
        strcpy(g_path, full);
        printf("[FILES-GUI] cd %s\n", g_path);
        return 1;
    }
    if (is_text_name(g_names[row])) {
        open_in_editor(full, g_names[row]);
    } else {
        open_viewer(full, g_names[row], g_types[row]);
    }
    return 0;
}

static int write_all_file(const char *dest, const char *data, int len)
{
    int fd = open(dest, O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = (int)write(fd, data + off, (size_t)(len - off));
        if (w <= 0) break;
        off += w;
    }
    close(fd);
    return off == len ? 0 : -1;
}

static int copy_one_file(const char *src, const char *dst, uint32_t mode)
{
    static char buf[8192];
    uint32_t sz = 0;
    if (stat_raw(src, 0, &sz, 0, 0, 0) != 0) return -1;
    if (sz > 4u * 1024u * 1024u) return -2;
    int in = open(src, 0);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT);
    if (out < 0) { close(in); return -1; }
    int total = 0, bad = 0;
    for (;;) {
        int n = (int)read(in, buf, sizeof(buf));
        if (n < 0) { bad = 1; break; }
        if (n == 0) break;
        int off = 0;
        while (off < n) {
            int w = (int)write(out, buf + off, (size_t)(n - off));
            if (w <= 0) { bad = 1; break; }
            off += w;
        }
        if (bad) break;
        total += n;
    }
    close(in);
    close(out);
    if (bad || total != (int)sz) {
        syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)dst);
        return -1;
    }
    uint32_t m = mode & 0777u;
    if (m) syscall2(SYS_CHMOD, (uint64_t)(uintptr_t)dst, m);
    return 0;
}

static int tree_count;
static int copy_tree(const char *src, const char *dst, int depth)
{
    if (depth > 4) return -3;
    char buf[4096];   /* 每层递归独立缓冲，避免子目录覆盖父目录枚举结果 */
    if (syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)dst, 0755) != 0) return -1;
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)src,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) return -1;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (++tree_count > 128) return -4;
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char s2[220], d2[220];
        path_join(s2, sizeof(s2), src, nm);
        path_join(d2, sizeof(d2), dst, nm);
        if (t == 'd') {
            if (copy_tree(s2, d2, depth + 1) != 0) return -1;
        } else {
            uint32_t m = 0;
            stat_raw(s2, &m, 0, 0, 0, 0);
            if (copy_one_file(s2, d2, m) != 0) return -1;
        }
    }
    return 0;
}

static void make_copy_name(const char *name, int isdir, char *out, int cap)
{
    if (isdir) {
        for (int n = 1; n < 100; n++) {
            copy_str(out, cap, name);
            append_str(out, cap, "_copy");
            if (n > 1) append_int(out, cap, n);
            char cand[220];
            path_join(cand, sizeof(cand), g_path, out);
            if (!path_exists(cand)) return;
        }
        return;
    }
    char base[64], ext[24];
    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    if (dot && dot != name) {
        int bl = (int)(dot - name);
        if (bl > 50) bl = 50;
        for (int i = 0; i < bl; i++) base[i] = name[i];
        base[bl] = 0;
        copy_str(ext, sizeof(ext), dot); /* includes leading '.' */
    } else {
        copy_str(base, sizeof(base), name);
        ext[0] = 0;
    }
    for (int n = 1; n < 100; n++) {
        copy_str(out, cap, base);
        append_str(out, cap, " (copy");
        if (n > 1) append_int(out, cap, n);
        append_str(out, cap, ")");
        append_str(out, cap, ext);
        char cand[220];
        path_join(cand, sizeof(cand), g_path, out);
        if (!path_exists(cand)) return;
    }
}

static void paste_clipboard(const char *destdir)
{
    if (!g_clip_valid) { note_msg("CLIPBOARD EMPTY"); return; }
    if (!path_exists(g_clip_path)) { g_clip_valid = 0; note_msg("CLIPBOARD SOURCE MISSING"); return; }
    char save_path[160];
    copy_str(save_path, sizeof(save_path), g_path);
    copy_str(g_path, sizeof(g_path), destdir);
    char newname[96];
    make_copy_name(g_clip_name, g_clip_isdir, newname, sizeof(newname));
    char dst[220];
    path_join(dst, sizeof(dst), destdir, newname);
    int rc;
    if (g_clip_isdir) {
        tree_count = 0;
        rc = copy_tree(g_clip_path, dst, 0);
    } else {
        uint32_t m = 0;
        stat_raw(g_clip_path, &m, 0, 0, 0, 0);
        rc = copy_one_file(g_clip_path, dst, m);
    }
    copy_str(g_path, sizeof(g_path), save_path);
    printf("[FILES-GUI] paste src=%s dst=%s rc=%d\n", g_clip_path, dst, rc);
    if (rc == 0) {
        char msg[96];
        copy_str(msg, sizeof(msg), hui_tr("PASTED AS "));
        int p = (int)strlen(msg);
        for (int i = 0; newname[i] && p < 90; i++) msg[p++] = newname[i];
        msg[p] = 0;
        note_msg(msg);
    } else if (rc == -2) {
        note_msg("COPY FAILED: FILE TOO LARGE (4 MB MAX)");
    } else if (rc == -3) {
        note_msg("COPY FAILED: FOLDER DEPTH > 4");
    } else if (rc == -4) {
        note_msg("COPY FAILED: MORE THAN 128 ENTRIES");
    } else {
        note_msg("COPY FAILED");
    }
    load_dir(g_path);
}

static int delete_tree(const char *path, char type, int depth)
{
    if (depth > 8) return -2;
    if (type != 'd') {
        int rc = (int)syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path);
        return rc == 0 ? 0 : -1;
    }
    char buf[4096];   /* 每层递归独立缓冲 */
    int n = (int)syscall3(SYS_READDIR, (uint64_t)(uintptr_t)path,
                          (uint64_t)(uintptr_t)buf, sizeof(buf));
    if (n < 0) return -1;
    int off = 0;
    while (off + 2 < n) {
        const char *name = buf + off;
        int nl = 0;
        while (off + nl < n && name[nl]) nl++;
        if (off + nl + 1 >= n) break;
        char t = buf[off + nl + 1];
        off += nl + 3;
        if (nl == 0 || streq(name, ".") || streq(name, "..")) continue;
        if (++tree_count > 256) return -3;
        char nm[64];
        int k = 0;
        for (; k < nl && k < 63; k++) nm[k] = name[k];
        nm[k] = 0;
        char full[220];
        path_join(full, sizeof(full), path, nm);
        if (delete_tree(full, t, depth + 1) != 0) return -1;
    }
    int rc = (int)syscall1(SYS_RMDIR, (uint64_t)(uintptr_t)path);
    return rc == 0 ? 0 : -1;
}

static void do_delete_row(int row)
{
    if (row < 0 || row >= g_count) return;
    char full[220];
    path_join(full, sizeof(full), g_path, g_names[row]);
    tree_count = 0;
    int rc = delete_tree(full, g_types[row], 0);
    printf("[FILES-GUI] delete path=%s type=%c rc=%d count=%d\n",
           full, g_types[row], rc, tree_count);
    if (rc == 0) note_msg("DELETED");
    else if (rc == -2) note_msg("DELETE FAILED: FOLDER TOO DEEP");
    else if (rc == -3) note_msg("DELETE FAILED: MORE THAN 256 ENTRIES");
    else note_msg("DELETE FAILED");
    load_dir(g_path);
}

static int name_valid(const char *s)
{
    if (!s || !s[0]) return 0;
    if (streq(s, ".") || streq(s, "..")) return 0;
    int n = 0;
    for (; s[n]; n++) {
        if (s[n] == '/' || (unsigned char)s[n] < 32) return 0;
        if (n >= 63) return 0;
    }
    return 1;
}

static void prompt_commit(void)
{
    char newname[64];
    copy_str(newname, sizeof(newname), g_prompt_buf);
    if (!name_valid(newname)) {
        note_msg("INVALID NAME");
        g_need_draw = 1;
        return;
    }
    char full[220], dst[220];
    if (g_prompt_kind == PR_RENAME) {
        if (g_prompt_row < 0 || g_prompt_row >= g_count) { g_prompt_open = 0; return; }
        path_join(full, sizeof(full), g_path, g_names[g_prompt_row]);
        path_join(dst, sizeof(dst), g_path, newname);
        if (streq(newname, g_names[g_prompt_row])) { g_prompt_open = 0; g_need_draw = 1; return; }
        if (path_exists(dst)) {
            printf("[FILES-GUI] rename FAIL exists dst=%s\n", dst);
            note_msg("RENAME FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = (int)syscall2(SYS_RENAME, (uint64_t)(uintptr_t)full,
                               (uint64_t)(uintptr_t)dst);
        printf("[FILES-GUI] rename src=%s dst=%s rc=%d\n", full, dst, rc);
        if (rc == 0) note_msg("RENAMED"); else note_msg("RENAME FAILED");
    } else if (g_prompt_kind == PR_NEWFILE) {
        path_join(dst, sizeof(dst), g_path, newname);
        if (path_exists(dst)) {
            printf("[FILES-GUI] new file FAIL exists dst=%s\n", dst);
            note_msg("NEW FILE FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = write_all_file(dst, "", 0);
        printf("[FILES-GUI] new file path=%s rc=%d\n", dst, rc);
        if (rc == 0) note_msg("FILE CREATED"); else note_msg("NEW FILE FAILED");
    } else if (g_prompt_kind == PR_NEWFOLDER) {
        path_join(dst, sizeof(dst), g_path, newname);
        if (path_exists(dst)) {
            printf("[FILES-GUI] new folder FAIL exists dst=%s\n", dst);
            note_msg("NEW FOLDER FAILED: NAME ALREADY EXISTS");
            g_need_draw = 1;
            return;
        }
        int rc = (int)syscall2(SYS_MKDIR, (uint64_t)(uintptr_t)dst, 0755);
        printf("[FILES-GUI] new folder path=%s rc=%d\n", dst, rc);
        if (rc == 0) note_msg("FOLDER CREATED"); else note_msg("NEW FOLDER FAILED");
    }
    g_prompt_open = 0;
    load_dir(g_path);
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
        note_msg("PERMISSIONS UPDATED");
        printf("[FILES-GUI] chmod ok mode=%03o\n", g_prop_perm);
    } else {
        note_msg("CHMOD FAILED");
    }
    g_need_draw = 1;
}

/* ------------------------------ 菜单 ------------------------------ */

static void ctx_add(int id, const char *label)
{
    if (g_ctx_n >= 10) return;
    g_ctx_ids[g_ctx_n] = id;
    copy_str(g_ctx_labels[g_ctx_n], 24, label);
    g_ctx_n++;
}

static void ctx_build(int row)
{
    g_ctx_n = 0;
    g_ctx_row = row;
    if (row >= 0 && row < g_count) {
        int isdir = (g_types[row] == 'd');
        ctx_add(ACT_OPEN, isdir ? "OPEN FOLDER" : "OPEN");
        if (!isdir) {
            ctx_add(ACT_VIEW, "VIEW (READ-ONLY)");
            ctx_add(ACT_EDITOR, "OPEN IN EDITOR");
        }
        ctx_add(ACT_COPY, "COPY");
        if (g_clip_valid && (isdir || streq(g_names[row], "..")))
            ctx_add(ACT_PASTE, "PASTE HERE");
        if (!streq(g_names[row], "..")) {
            ctx_add(ACT_RENAME, "RENAME");
            ctx_add(ACT_DELETE, "DELETE");
        }
        ctx_add(ACT_PROPS, "PROPERTIES");
        ctx_add(ACT_CANCEL, "CANCEL");
    } else {
        ctx_add(ACT_NEWFILE, "NEW FILE");
        ctx_add(ACT_NEWFOLDER, "NEW FOLDER");
        if (g_clip_valid) ctx_add(ACT_PASTE, "PASTE");
        ctx_add(ACT_REFRESH, "REFRESH");
        ctx_add(ACT_CANCEL, "CANCEL");
    }
}

static void ctx_action(int id)
{
    int row = g_ctx_row;
    g_ctx_open = 0;
    g_need_draw = 1;
    if (id == ACT_CANCEL || id == ACT_NONE) return;
    if (id == ACT_REFRESH) { load_dir(g_path); return; }
    if (id == ACT_NEWFILE || id == ACT_NEWFOLDER) {
        g_prompt_open = 1;
        g_prompt_kind = (id == ACT_NEWFILE) ? PR_NEWFILE : PR_NEWFOLDER;
        g_prompt_row = -1;
        copy_str(g_prompt_title, sizeof(g_prompt_title),
                 id == ACT_NEWFILE ? "NEW FILE NAME" : "NEW FOLDER NAME");
        g_prompt_buf[0] = 0; g_prompt_len = 0;
        printf("[FILES-GUI] prompt %s dir=%s\n", g_prompt_title, g_path);
        return;
    }
    if (id == ACT_PASTE) {
        char dest[200];
        if (row >= 0 && row < g_count && g_types[row] == 'd' && !streq(g_names[row], "..")) {
            path_join(dest, sizeof(dest), g_path, g_names[row]);
            paste_clipboard(dest);
        } else {
            paste_clipboard(g_path);
        }
        return;
    }
    if (row < 0 || row >= g_count) return;
    if (id == ACT_OPEN) {
        int cd = open_default(row);
        if (cd) load_dir(g_path);
        return;
    }
    if (id == ACT_VIEW) {
        char full[220];
        path_join(full, sizeof(full), g_path, g_names[row]);
        open_viewer(full, g_names[row], g_types[row]);
        return;
    }
    if (id == ACT_EDITOR) {
        if (g_types[row] == 'd') { note_msg("IS A FOLDER"); return; }
        char full[220];
        path_join(full, sizeof(full), g_path, g_names[row]);
        open_in_editor(full, g_names[row]);
        return;
    }
    if (id == ACT_COPY) {
        if (streq(g_names[row], "..")) { note_msg("CANNOT COPY .."); return; }
        path_join(g_clip_path, sizeof(g_clip_path), g_path, g_names[row]);
        copy_str(g_clip_name, sizeof(g_clip_name), g_names[row]);
        g_clip_isdir = (g_types[row] == 'd');
        g_clip_valid = 1;
        printf("[FILES-GUI] copy-to-clipboard path=%s dir=%d\n", g_clip_path, g_clip_isdir);
        note_msg("COPIED - USE PASTE IN A FOLDER");
        return;
    }
    if (id == ACT_RENAME) {
        if (streq(g_names[row], "..")) { note_msg("CANNOT RENAME .."); return; }
        g_prompt_open = 1;
        g_prompt_kind = PR_RENAME;
        g_prompt_row = row;
        copy_str(g_prompt_title, sizeof(g_prompt_title), "RENAME");
        copy_str(g_prompt_buf, sizeof(g_prompt_buf), g_names[row]);
        g_prompt_len = (int)strlen(g_prompt_buf);
        printf("[FILES-GUI] prompt rename row=%d name=%s\n", row, g_prompt_buf);
        return;
    }
    if (id == ACT_DELETE) {
        if (streq(g_names[row], "..")) { note_msg("CANNOT DELETE .."); return; }
        g_confirm_del = 1;
        g_confirm_row = row;
        copy_str(g_confirm_name, sizeof(g_confirm_name), g_names[row]);
        printf("[FILES-GUI] confirm delete row=%d name=%s\n", row, g_confirm_name);
        return;
    }
    if (id == ACT_PROPS) open_props(row);
}

/* ------------------------------ 绘制 ------------------------------ */

static void draw_ctx_menu(hdesk_t *d)
{
    if (!g_ctx_open) return;
    int w = CTX_W;
    if (w > g_win_w - 8) w = g_win_w - 8;
    int h = g_ctx_n * CTX_ITEM_H + 8;
    int x = g_ctx_x, y = g_ctx_y;
    if (x + w > g_win_w - 4) x = g_win_w - 4 - w;
    if (y + h > g_win_h - 4) y = g_win_h - 4 - h;
    if (x < 4) x = 4;
    if (y < 4) y = 4;
    g_ctx_x = x; g_ctx_y = y;
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_ACCENT);
    for (int i = 0; i < g_ctx_n; i++) {
        int iy = y + 4 + i * CTX_ITEM_H;
        if ((g_ctx_ids[i] == ACT_CANCEL || g_ctx_ids[i] == ACT_REFRESH) && i > 0)
            hdesk_fill_rect(d, x + 2, iy - 2, w - 4, 1, HUI_COLOR_BORDER);
        uint32_t col = (g_ctx_ids[i] == ACT_DELETE) ? HUI_COLOR_ERR : HUI_COLOR_TEXT;
        if (g_ctx_ids[i] == ACT_CANCEL) col = HUI_COLOR_MUTED;
        draw_clipped(d, x + 12, iy + 7, g_ctx_labels[i], w - 20, 13, col);
    }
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
    char tb[40];
    hui_draw_text_px(&d->surf, lx, ly, "NAME", 13, HUI_COLOR_MUTED);
    draw_clipped_raw(d, vx, ly, g_prop_name, dw - 136, 13, HUI_COLOR_TEXT); ly += 23;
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
    hui_draw_text_px(&d->surf, vx, ly, hui_tr(g_prop_openwith), 13, HUI_COLOR_TEXT); ly += 26;

    char perm[48];
    copy_str(perm, sizeof(perm), "PERMISSIONS  ");
    append_str(perm, sizeof(perm), (g_prop_mode & 0100000) ? "FILE " : "DIR  ");
    append_str(perm, sizeof(perm), "OCTAL ");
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
                hui_draw_text_px(&d->surf, bx + 4, ry + 1, "X", 13,
                                 hui_color_on_accent(HUI_COLOR_ACCENT));
            hui_draw_text_px(&d->surf, bx + 22, ry + 1,
                             c == 0 ? "R" : (c == 1 ? "W" : "X"), 13, HUI_COLOR_TEXT);
        }
    }
    draw_button(d, dx + dw - 240, dy + dh - 44, 100, 28, "APPLY", 1);
    draw_button(d, dx + dw - 124, dy + dh - 44, 100, 28, "CLOSE", 0);
}

static void draw_prompt(hdesk_t *d)
{
    if (!g_prompt_open) return;
    int dx, dy, dw, dh;
    dialog_geom(430, 150, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 18, dy + 14, g_prompt_title, 15, HUI_COLOR_ACCENT);
    int fx = dx + 18, fy = dy + 46, fw = dw - 36;
    hdesk_fill_rect(d, fx, fy, fw, 30, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, fx, fy, fw, 30, 2, HUI_COLOR_ACCENT);
    draw_clipped_raw(d, fx + 8, fy + 7, g_prompt_buf, fw - 16, 14, HUI_COLOR_TEXT);
    int cx = fx + 8 + hui_text_width_raw(g_prompt_buf, 14);
    if (cx > fx + fw - 12) cx = fx + fw - 12;
    hdesk_fill_rect(d, cx, fy + 5, 2, 20, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 18, dy + 86,
                     "TYPE A NAME - NO '/' - ENTER CONFIRM - ESC CANCEL", 11, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 220, dy + dh - 42, 92, 28, "CANCEL", 0);
    draw_button(d, dx + dw - 116, dy + dh - 42, 98, 28, "OK", 1);
}

static void draw_confirm_del(hdesk_t *d)
{
    if (!g_confirm_del) return;
    int dx, dy, dw, dh;
    dialog_geom(430, 156, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ERR);
    hui_draw_text_px(&d->surf, dx + 18, dy + 14, "DELETE?", 16, HUI_COLOR_ERR);
    draw_clipped_raw(d, dx + 18, dy + 46, g_confirm_name, dw - 36, 15, HUI_COLOR_TEXT);
    int isdir = (g_confirm_row >= 0 && g_confirm_row < g_count &&
                 g_types[g_confirm_row] == 'd');
    hui_draw_text_px(&d->surf, dx + 18, dy + 74,
                     isdir ? "Folder and ALL contents will be deleted permanently."
                           : "File will be deleted permanently.",
                     12, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 228, dy + dh - 42, 100, 28, "CANCEL", 0);
    draw_button(d, dx + dw - 118, dy + dh - 42, 100, 28, "DELETE", 1);
}

static void draw_viewer(hdesk_t *d)
{
    if (!g_view_open) return;
    int dx, dy, dw, dh;
    dialog_geom(g_win_w - 20, g_win_h - 34, &dx, &dy, &dw, &dh);
    hdesk_fill_rect(d, dx, dy, dw, dh, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, dx, dy, dw, dh, 2, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, dx + 14, dy + 10, "VIEWER", 15, HUI_COLOR_ACCENT);
    char ttl[160];
    copy_str(ttl, sizeof(ttl), g_view_name);
    if (g_view_png) {
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "  （PNG " : "  (PNG ");
        append_int(ttl, sizeof(ttl), g_view_img.width);
        append_str(ttl, sizeof(ttl), "x");
        append_int(ttl, sizeof(ttl), g_view_img.height);
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "）" : ")");
    } else {
        append_str(ttl, sizeof(ttl), hui_lang_is_zh() ? "  （只读文本）" : "  (READ-ONLY TEXT)");
    }
    draw_clipped_raw(d, dx + 104, dy + 11, ttl, dw - 130, 13, HUI_COLOR_TEXT);
    hdesk_fill_rect(d, dx + 12, dy + 36, dw - 24, 1, HUI_COLOR_BORDER);

    int bx = dx + 12, by = dy + 44, bw = dw - 24, bh = dh - 92;
    if (bw < 40) bw = 40;
    if (bh < 30) bh = 30;
    hdesk_fill_rect(d, bx, by, bw, bh, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, bx, by, bw, bh, 2, HUI_COLOR_BORDER);

    if (g_view_png && g_view_img.pixels) {
        int iw = g_view_img.width, ih = g_view_img.height;
        if (iw > 0 && ih > 0) {
            int aw = bw - 8, ah = bh - 8;
            int sw = aw, sh = (int)((long)ih * aw / (long)iw);
            if (sh > ah) { sh = ah; sw = (int)((long)iw * ah / (long)ih); }
            if (sw < 1) sw = 1;
            if (sh < 1) sh = 1;
            int ox = bx + 4 + (aw - sw) / 2, oy = by + 4 + (ah - sh) / 2;
            /* S3c-2c: PNG 预览直接写像素，按界面倍率放大物理矩形并最近邻采样。 */
            int us = d->surf.ui_scale_pct > 0 ? d->surf.ui_scale_pct
                                              : hui_ui_scale_get();
            int px0 = (int)((long long)ox * us / 100);
            int py0 = (int)((long long)oy * us / 100);
            int px1 = (int)(((long long)(ox + sw) * us + 99) / 100);
            int py1 = (int)(((long long)(oy + sh) * us + 99) / 100);
            if (px1 <= px0) px1 = px0 + 1;
            if (py1 <= py0) py1 = py0 + 1;
            for (int yy = py0; yy < py1; yy++) {
                int sy = (int)((long)(yy - py0) * ih / (long)(py1 - py0));
                uint32_t *row = d->surf.px + yy * d->surf.stride;
                for (int xx = px0; xx < px1; xx++) {
                    int sx = (int)((long)(xx - px0) * iw / (long)(px1 - px0));
                    row[xx] = wp_png_rgb_at(&g_view_img, sx, sy);
                }
            }
        }
    } else {
        int maxw = bw - 20;
        build_vlines(maxw);
        int rows = (bh - 12) / 17;
        if (rows < 1) rows = 1;
        int maxs = g_vline_count - rows;
        if (maxs < 0) maxs = 0;
        if (g_view_scroll > maxs) g_view_scroll = maxs;
        if (g_view_scroll < 0) g_view_scroll = 0;
        for (int r = 0; r < rows; r++) {
            int li = g_view_scroll + r;
            if (li >= g_vline_count) break;
            hui_draw_text_px_raw(&d->surf, bx + 10, by + 7 + r * 17, g_vlines[li], 13,
                                 HUI_COLOR_TEXT);
        }
    }

    char st[160];
    if (g_view_png) {
        copy_str(st, sizeof(st), hui_tr("PNG IMAGE - ESC CLOSE"));
    } else {
        copy_str(st, sizeof(st), hui_lang_is_zh() ? "第 " : "LINE ");
        append_int(st, sizeof(st), g_view_scroll + 1);
        append_str(st, sizeof(st), " / ");
        append_int(st, sizeof(st), g_vline_count);
        append_str(st, sizeof(st), g_view_trunc
                   ? hui_tr("  -  TRUNCATED AT 4096 BYTES") : "");
    }
    draw_clipped_raw(d, dx + 16, dy + dh - 32, st, dw - 150, 11, HUI_COLOR_MUTED);
    draw_button(d, dx + dw - 112, dy + dh - 40, 96, 28, "CLOSE", 1);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);

    for (int i = 0; i < 3; i++) draw_button(d, 10 + i * 92, 8, 86, 28, g_nav[i].label, 0);
    draw_button(d, g_win_w - 104, 8, 94, 28, "REFRESH", 0);

    hdesk_fill_rect(d, 10, 42, g_win_w - 20, 26, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, 10, 42, g_win_w - 20, 26, 2, HUI_COLOR_BORDER);
    draw_clipped_raw(d, 18, 48, g_path, g_win_w - 36, 13, HUI_COLOR_ACCENT);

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
            if ((g_ctx_open && g_ctx_row == i) || (g_props_open && g_prop_row == i))
                hdesk_draw_frame(d, 12, y, g_win_w - 24, ROW_H - 2, 2, HUI_COLOR_ACCENT);
            hdesk_draw_text(d, 18, y + 4, isdir ? "[D]" : "[F]", 1,
                            isdir ? HUI_COLOR_ACCENT : HUI_COLOR_MUTED);
            draw_clipped_raw(d, 52, y + 4, g_names[i], name_max, 13, HUI_COLOR_TEXT);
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

    char info[220];
    copy_str(info, sizeof(info), hui_lang_is_zh() ? "共 " : "ENTRIES ");
    append_int(info, sizeof(info), g_total);
    if (hui_lang_is_zh()) append_str(info, sizeof(info), " 项");
    if (g_clip_valid) append_str(info, sizeof(info), hui_tr("  CLIP: COPIED"));
    if (g_win_w < 640)
        append_str(info, sizeof(info), hui_tr("  - LCLICK OPEN  RCLICK MENU"));
    else
        append_str(info, sizeof(info), hui_tr("  - CLICK OPEN  RIGHT-CLICK MENU  R REFRESH  ESC EXIT"));
    draw_clipped_raw(d, 14, g_win_h - 21, info, g_win_w - 28, 11, HUI_COLOR_MUTED);

    if (g_ticks - g_msg_ticks < 360 && g_msg[0]) {
        int mw = 240;
        if (mw > g_win_w - 20) mw = g_win_w - 20;
        int mx = g_win_w - 10 - mw;
        if (mx < 10) mx = 10;
        hdesk_fill_rect(d, mx, 42, mw, 26, HUI_COLOR_ROW);
        hdesk_draw_frame(d, mx, 42, mw, 26, 2, HUI_COLOR_ACCENT);
        draw_clipped(d, mx + 8, 48, g_msg, mw - 16, 12, HUI_COLOR_ACCENT);
    }

    draw_ctx_menu(d);
    draw_props(d);
    draw_prompt(d);
    draw_confirm_del(d);
    draw_viewer(d);
}

/* ------------------------------ 事件 ------------------------------ */

static void prompt_key(int code)
{
    if (code == 27) { g_prompt_open = 0; g_need_draw = 1; return; }
    if (code == '\n' || code == '\r' || code == 0x1C) { prompt_commit(); return; }
    if (code == 8 || code == 127 || code == 0x0E) {
        if (g_prompt_len > 0) g_prompt_buf[--g_prompt_len] = 0;
        g_need_draw = 1;
        return;
    }
    if (code >= 32 && code <= 126 && g_prompt_len < 62) {
        g_prompt_buf[g_prompt_len++] = (char)code;
        g_prompt_buf[g_prompt_len] = 0;
        g_need_draw = 1;
    }
}

static void viewer_scroll(int d)
{
    g_view_scroll += d;
    if (g_view_scroll < 0) g_view_scroll = 0;
    g_need_draw = 1;
}

int main(void)
{
    printf("[FILES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "FILES") != 0) {
        printf("[FILES-GUI] FAIL connect\n");
        return 1;
    }
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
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
                if (g_prompt_open) {
                    prompt_key(code);
                    continue;
                }
                if (g_confirm_del) {
                    if (code == 27) {
                        g_confirm_del = 0; note_msg("DELETE CANCELLED"); g_need_draw = 1;
                    } else if (code == '\n' || code == '\r' || code == 0x1C) {
                        int row = g_confirm_row;
                        g_confirm_del = 0;
                        do_delete_row(row);
                    }
                    continue;
                }
                if (g_view_open) {
                    if (code == 27) { g_view_open = 0; g_need_draw = 1; }
                    else if (code == 0x90 || code == 0x48) viewer_scroll(-1);
                    else if (code == 0x91 || code == 0x50) viewer_scroll(1);
                    else if (code == 0x94) viewer_scroll(-8);
                    else if (code == 0x95) viewer_scroll(8);
                    else if (code == 0x96) { g_view_scroll = 0; g_need_draw = 1; }
                    else if (code == 0x97) { g_view_scroll = 9999; g_need_draw = 1; }
                    continue;
                }
                if (g_props_open) {
                    if (code == 27) { g_props_open = 0; g_need_draw = 1; }
                    else if (code == '\n' || code == '\r' || code == 0x1C) prop_apply();
                    continue;
                }
                if (g_ctx_open) {
                    if (code == 27) { g_ctx_open = 0; g_need_draw = 1; }
                    continue;
                }
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') {
                    load_dir(g_path);
                    g_need_draw = 1;
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int lbtn = (buttons & 1) != 0;
                int rbtn = (buttons & 2) != 0;
                int lp = lbtn && !(prev_buttons & 1);
                int rp = rbtn && !(prev_buttons & 2);
                prev_buttons = buttons;
                if (!lp && !rp) continue;

                if (g_prompt_open) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(430, 150, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 116, dy + dh - 42, 98, 28)) prompt_commit();
                    else if (hdesk_hit(x, y, dx + dw - 220, dy + dh - 42, 92, 28)) {
                        g_prompt_open = 0; g_need_draw = 1;
                    }
                    continue;
                }
                if (g_confirm_del) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(430, 156, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 118, dy + dh - 42, 100, 28)) {
                        int row = g_confirm_row;
                        g_confirm_del = 0;
                        do_delete_row(row);
                    } else if (hdesk_hit(x, y, dx + dw - 228, dy + dh - 42, 100, 28)) {
                        g_confirm_del = 0; note_msg("DELETE CANCELLED"); g_need_draw = 1;
                    }
                    continue;
                }
                if (g_view_open) {
                    if (!lp) continue;
                    int dx, dy, dw, dh;
                    dialog_geom(g_win_w - 20, g_win_h - 34, &dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 112, dy + dh - 40, 96, 28)) {
                        g_view_open = 0; g_need_draw = 1;
                    }
                    continue;
                }
                if (g_props_open) {
                    if (!lp) continue;
                    int dw, dh, dx, dy;
                    props_geom(&dx, &dy, &dw, &dh);
                    if (hdesk_hit(x, y, dx + dw - 240, dy + dh - 44, 100, 28)) {
                        prop_apply();
                    } else if (hdesk_hit(x, y, dx + dw - 124, dy + dh - 44, 100, 28)) {
                        g_props_open = 0; g_need_draw = 1;
                    } else {
                        int ly = dy + 44 + 6 * 23 + 26 + 22;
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
                    int mw = CTX_W;
                    if (mw > g_win_w - 8) mw = g_win_w - 8;
                    int mh = g_ctx_n * CTX_ITEM_H + 8;
                    if (lp && x >= mx && x < mx + mw && y >= my && y < my + mh) {
                        int item = (y - my - 4) / CTX_ITEM_H;
                        printf("[FILES-GUI] ctx click x=%d y=%d my=%d item=%d id=%d\n",
                               x, y, my, item, (item >= 0 && item < g_ctx_n) ? g_ctx_ids[item] : -1);
                        if (item >= 0 && item < g_ctx_n) ctx_action(g_ctx_ids[item]);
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
                        int row = (y - ROW_Y0) / ROW_H;
                        if (row >= 0 && row < g_count) {
                            ctx_build(row);
                            g_ctx_x = x; g_ctx_y = y;
                            g_ctx_open = 1;
                            printf("[FILES-GUI] ctx open row=%d name=%s items=%d at=%d,%d\n",
                                   row, g_names[row], g_ctx_n, x, y);
                            g_need_draw = 1;
                        }
                    } else if (x >= 12 && x < g_win_w - 12 && y > 70 &&
                               y < g_win_h - 24) {
                        ctx_build(-1);
                        g_ctx_x = x; g_ctx_y = y;
                        g_ctx_open = 1;
                        printf("[FILES-GUI] ctx open blank items=%d at=%d,%d\n",
                               g_ctx_n, x, y);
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
                        changed = open_default(row);
                        if (changed) load_dir(g_path);
                    }
                }
                if (changed || g_need_draw) g_need_draw = 1;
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
