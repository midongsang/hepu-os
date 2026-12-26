/* ============================================================================
 * HepuOS S3d-1 — editor_gui：ring3 独立文本编辑器（K2 GUI）
 * - 打开路径来源：/data/k2_editor_request（Files 交接，已有窗口热加载）或
 *   /proc/self/cmdline argv[1]；都没有则新建 /data/untitled.txt。
 * - ASCII 直接键入；方向键/Home/End/Delete 移动删除；F5 或 SAVE 保存；
 *   Esc 保存并关闭；RELOAD 丢弃修改重读磁盘。
 * - 最多 8192 字节；按真实像素宽度折行，光标行自动滚入视口。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define INIT_W 720
#define INIT_H 480
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_TEXT 8192
#define O_WRONLY 1
#define O_CREAT  0x40
#define REQ_PATH "/data/k2_editor_request"

static char g_text[MAX_TEXT + 2];
static int g_len;
static int g_cur;
static int g_dirty;
static char g_path[220];
static char g_msg[96];
static int g_msg_err;
static int g_msg_ticks = -10000;
static int g_ticks;
static int g_need_draw;
static int g_top_line;

#define MAX_DLINES 420
typedef struct { int start; int len; } dline_t;
static dline_t g_dl[MAX_DLINES];
static int g_ndl;

static void scopy(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static void set_msg(const char *s, int err)
{
    scopy(g_msg, sizeof(g_msg), s);
    g_msg_err = err;
    g_msg_ticks = g_ticks;
    g_need_draw = 1;
}

static int u8len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static void load_file(const char *path)
{
    scopy(g_path, sizeof(g_path), path && path[0] ? path : "/data/untitled.txt");
    g_len = 0; g_cur = 0; g_dirty = 0; g_top_line = 0;
    g_text[0] = 0;
    int fd = open(g_path, 0);
    if (fd >= 0) {
        int n = (int)read(fd, g_text, MAX_TEXT);
        close(fd);
        if (n > 0) { g_len = n; g_text[g_len] = 0; }
        printf("[EDITOR-GUI] load path=%s bytes=%d\n", g_path, g_len);
    } else {
        printf("[EDITOR-GUI] new path=%s\n", g_path);
    }
    g_cur = g_len;
    g_need_draw = 1;
}

static int save_file(void)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)g_path);
    int fd = open(g_path, O_WRONLY | O_CREAT);
    if (fd < 0) {
        printf("[EDITOR-GUI] save FAIL path=%s open rc=%d\n", g_path, fd);
        set_msg("SAVE FAILED: CANNOT OPEN FILE", 1);
        return -1;
    }
    int off = 0;
    while (off < g_len) {
        int w = (int)write(fd, g_text + off, (size_t)(g_len - off));
        if (w <= 0) break;
        off += w;
    }
    close(fd);
    if (off != g_len) {
        printf("[EDITOR-GUI] save FAIL path=%s wrote=%d/%d\n", g_path, off, g_len);
        set_msg("SAVE FAILED: SHORT WRITE", 1);
        return -1;
    }
    g_dirty = 0;
    printf("[EDITOR-GUI] saved path=%s bytes=%d\n", g_path, g_len);
    set_msg("SAVED", 0);
    return 0;
}

/* 读取并消费 Files 交接请求（普通文本路径，去掉尾部空白）。 */
static int take_request(char *out, int cap)
{
    int fd = open(REQ_PATH, 0);
    if (fd < 0) return 0;
    char buf[240];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)REQ_PATH);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
                     buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = 0;
    if (n <= 0) return 0;
    scopy(out, cap, buf);
    return 1;
}

static void cmdline_arg(char *out, int cap)
{
    out[0] = 0;
    int fd = open("/proc/self/cmdline", 0);
    if (fd < 0) return;
    char buf[512];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = 0;
    int i = 0;
    while (i < n && buf[i]) i++;
    i++;
    if (i < n && buf[i]) scopy(out, cap, buf + i);
}

static void build_lines(void)
{
    g_ndl = 0;
    int maxw = g_win_w - 54;
    if (maxw < 80) maxw = 80;
    int i = 0;
    char tmp[160];
    while (g_ndl < MAX_DLINES) {
        int start = i, len = 0;
        while (i < g_len && g_text[i] != '\n' && len < 150) {
            unsigned char c = (unsigned char)g_text[i];
            int u = u8len(c);
            if (i + u > g_len) u = 1;
            if (len + u >= 150) break;
            for (int k = 0; k < u; k++) tmp[len + k] = g_text[i + k];
            tmp[len + u] = 0;
            if (len > 0 && hui_text_width_raw(tmp, 15) > maxw) break;
            len += u;
            i += u;
        }
        g_dl[g_ndl].start = start;
        g_dl[g_ndl].len = len;
        g_ndl++;
        if (i < g_len && g_text[i] == '\n') { i++; continue; }
        if (i >= g_len) break;
        /* 宽度折行：不消耗新行；若当前行 0 长度会死循环，强制前进一字符 */
        if (len == 0) i++;
    }
    if (g_ndl == 0 || (g_len > 0 && g_text[g_len - 1] == '\n')) {
        if (g_ndl < MAX_DLINES) {
            g_dl[g_ndl].start = g_len;
            g_dl[g_ndl].len = 0;
            g_ndl++;
        }
    }
}

static int caret_line(void)
{
    for (int i = 0; i < g_ndl; i++) {
        int s = g_dl[i].start, e = s + g_dl[i].len;
        if (g_cur >= s && g_cur <= e) return i;
    }
    return g_ndl > 0 ? g_ndl - 1 : 0;
}

static int caret_px_x(void)
{
    int cl = caret_line();
    int s = g_dl[cl].start, e = s + g_dl[cl].len;
    int end = g_cur < e ? g_cur : e;
    char tmp[160];
    int n = end - s;
    if (n < 0) n = 0;
    if (n > 150) n = 150;
    for (int i = 0; i < n; i++) tmp[i] = g_text[s + i];
    tmp[n] = 0;
    return hui_text_width_raw(tmp, 15);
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
    char tmp[160];
    int i = 0;
    for (; s && s[i] && i < 150; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

/* S3b-4: 编辑中的文件路径/正文是用户数据，不翻译。 */
static void draw_clipped_raw(hdesk_t *d, int x, int y, const char *s, int maxw,
                             int px, uint32_t color)
{
    char tmp[160];
    int i = 0;
    for (; s && s[i] && i < 150; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width_raw(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px_raw(&d->surf, x, y, tmp, px, color);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    build_lines();

    /* 顶部路径 + 按钮 */
    char ph[256];
    int p = 0;
    for (int i = 0; g_path[i] && p < 220; i++) ph[p++] = g_path[i];
    if (g_dirty && p < 220) { ph[p++] = ' '; ph[p++] = '*'; }
    ph[p] = 0;
    int path_max = g_win_w - 230;
    if (path_max < 60) path_max = 60;
    draw_clipped_raw(d, 14, 16, ph, path_max, 14, HUI_COLOR_ACCENT);
    draw_button(d, g_win_w - 208, 8, 94, 28, "RELOAD", 0);
    draw_button(d, g_win_w - 106, 8, 94, 28, "SAVE", 1);

    /* 编辑区 */
    int ex = 8, ey = 42, ew = g_win_w - 16, eh = g_win_h - 86;
    if (eh < 60) eh = 60;
    hdesk_fill_rect(d, ex, ey, ew, eh, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, ex, ey, ew, eh, 2, HUI_COLOR_BORDER);

    int row_h = 22;
    int vis = (eh - 16) / row_h;
    if (vis < 1) vis = 1;
    int cl = caret_line();
    if (cl < g_top_line) g_top_line = cl;
    if (cl >= g_top_line + vis) g_top_line = cl - vis + 1;
    if (g_top_line < 0) g_top_line = 0;
    if (g_top_line > g_ndl - vis) g_top_line = g_ndl - vis > 0 ? g_ndl - vis : 0;

    char line[176];
    int caret_lx = -1, caret_ly = 0;
    for (int r = 0; r < vis; r++) {
        int li = g_top_line + r;
        if (li >= g_ndl) break;
        int n = g_dl[li].len;
        if (n > 160) n = 160;
        for (int k = 0; k < n; k++) line[k] = g_text[g_dl[li].start + k];
        line[n] = 0;
        int y = ey + 9 + r * row_h;
        hui_draw_text_px_raw(&d->surf, ex + 10, y, line, 15, HUI_COLOR_TEXT);
        if (li == cl) {
            int cx = ex + 10 + caret_px_x();
            int cy = y - 1;
            if (cy + 18 > ey + eh - 2) cy = ey + eh - 20;
            hdesk_fill_rect(d, cx, cy, 2, 18, HUI_COLOR_ACCENT);
            caret_lx = cx; caret_ly = cy;
        }
    }
    /* S3b-5: 向合成器上报文本光标（候选条跟随）；窗口本地坐标。 */
    if (caret_lx >= 0) hdesk_set_text_caret(d, 1, caret_lx, caret_ly, 18);

    /* 底部状态 */
    char foot[160];
    p = 0;
    const char *a = hui_tr("LN ");
    for (int i = 0; a[i]; i++) foot[p++] = a[i];
    char nb[24];
    itoa(cl + 1, nb, 10);
    for (int i = 0; nb[i]; i++) foot[p++] = nb[i];
    const char *a2 = " / ";
    for (int i = 0; a2[i]; i++) foot[p++] = a2[i];
    itoa(g_ndl, nb, 10);
    for (int i = 0; nb[i]; i++) foot[p++] = nb[i];
    const char *a3 = hui_tr("   BYTES ");
    for (int i = 0; a3[i]; i++) foot[p++] = a3[i];
    itoa(g_len, nb, 10);
    for (int i = 0; nb[i]; i++) foot[p++] = nb[i];
    const char *a4 = g_dirty ? hui_tr("   MODIFIED") : hui_tr("   SAVED");
    for (int i = 0; a4[i]; i++) foot[p++] = a4[i];
    foot[p] = 0;
    draw_clipped_raw(d, 14, g_win_h - 32, foot, g_win_w - 24, 12,
                     g_dirty ? HUI_COLOR_ACCENT : HUI_COLOR_MUTED);
    if (g_msg[0] && g_ticks - g_msg_ticks < 240) {
        draw_clipped(d, 14, g_win_h - 17, g_msg, g_win_w - 24, 11,
                     g_msg_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    } else {
        const char *hint = g_win_w < 540
            ? hui_tr("F5 SAVE  ESC CLOSE  ARROWS  HOME/END  DEL")
            : hui_tr("F5 SAVE   ESC SAVE+CLOSE   ARROWS MOVE   HOME/END   DEL   F6 RELOAD");
        draw_clipped(d, 14, g_win_h - 17, hint, g_win_w - 24, 11, HUI_COLOR_MUTED);
    }
}

/* S3b-5: IME 提交的 UTF-8 文本整段插入（按字节在光标处搬移）。 */
static void insert_utf8(const char *text)
{
    if (!text || !text[0]) return;
    int n = 0;
    while (text[n]) n++;
    if (g_len + n > MAX_TEXT) {
        set_msg("BUFFER FULL (8192 BYTES)", 1);
        return;
    }
    for (int i = g_len; i > g_cur; i--) g_text[i + n - 1] = g_text[i - 1];
    for (int i = 0; i < n; i++) g_text[g_cur + i] = text[i];
    g_cur += n;
    g_len += n;
    g_text[g_len] = 0;
    g_dirty = 1;
    g_need_draw = 1;
}

static void insert_ch(char c)
{
    if (g_len >= MAX_TEXT) { set_msg("BUFFER FULL (8192 BYTES)", 1); return; }
    for (int i = g_len; i > g_cur; i--) g_text[i] = g_text[i - 1];
    g_text[g_cur++] = c;
    g_len++;
    g_text[g_len] = 0;
    g_dirty = 1;
    g_need_draw = 1;
}

static void delete_before(void)
{
    if (g_cur <= 0) return;
    int start = g_cur - 1;
    while (start > 0 && ((unsigned char)g_text[start] & 0xC0) == 0x80) start--;
    for (int i = start; i < g_len - (g_cur - start); i++) g_text[i] = g_text[i + (g_cur - start)];
    g_len -= (g_cur - start);
    g_cur = start;
    g_text[g_len] = 0;
    g_dirty = 1;
    g_need_draw = 1;
}

static void delete_at(void)
{
    if (g_cur >= g_len) return;
    unsigned char c = (unsigned char)g_text[g_cur];
    int n = u8len(c);
    if (g_cur + n > g_len) n = 1;
    for (int i = g_cur; i < g_len - n; i++) g_text[i] = g_text[i + n];
    g_len -= n;
    g_text[g_len] = 0;
    g_dirty = 1;
    g_need_draw = 1;
}

static void move_vert(int dir)
{
    build_lines();
    int cl = caret_line();
    int tl = cl + dir;
    if (tl < 0 || tl >= g_ndl) return;
    int wantx = caret_px_x();
    int s = g_dl[tl].start, len = g_dl[tl].len;
    char tmp[160];
    int k = 0;
    while (k < len && k < 150) {
        unsigned char c = (unsigned char)g_text[s + k];
        int u = u8len(c);
        if (k + u > len) u = 1;
        for (int j = 0; j < u; j++) tmp[k + j] = g_text[s + k + j];
        tmp[k + u] = 0;
        if (hui_text_width_raw(tmp, 15) > wantx) break;
        k += u;
    }
    g_cur = s + k;
    g_need_draw = 1;
}

static void handle_key(int code)
{
    if (code == 0xA4) { /* F5 保存 */
        save_file();
        return;
    }
    if (code == 0x90) { move_vert(-1); return; }
    if (code == 0x91) { move_vert(1); return; }
    if (code == 0x92) {
        if (g_cur > 0) {
            g_cur--;
            while (g_cur > 0 && ((unsigned char)g_text[g_cur] & 0xC0) == 0x80) g_cur--;
        }
        g_need_draw = 1;
        return;
    }
    if (code == 0x93) {
        if (g_cur < g_len) {
            int u = u8len((unsigned char)g_text[g_cur]);
            if (g_cur + u > g_len) u = 1;
            g_cur += u;
        }
        g_need_draw = 1;
        return;
    }
    if (code == 0x96) { build_lines(); g_cur = g_dl[caret_line()].start; g_need_draw = 1; return; }
    if (code == 0x97) { build_lines(); int c = caret_line(); g_cur = g_dl[c].start + g_dl[c].len; g_need_draw = 1; return; }
    if (code == 0x98) { delete_at(); return; }
    if (code == '\r' || code == '\n' || code == 0x1C) { insert_ch('\n'); return; }
    if (code == 8 || code == 127 || code == 0x0E) { delete_before(); return; }
    if (code >= 32 && code <= 126) { insert_ch((char)code); return; }
}

int main(void)
{
    printf("[EDITOR-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    /* 先 connect：已有 EDITOR 窗口时本次进程被拒绝并退出，Files 请求留给
     * 已有窗口轮询加载（避免新进程误消费请求后消失）。 */
    if (hdesk_connect(&d, g_win_w, g_win_h, "EDITOR") != 0) {
        printf("[EDITOR-GUI] duplicate instance rejected; request left for existing window\n");
        return 1;
    }
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();

    char req[220];
    if (take_request(req, sizeof(req))) {
        load_file(req);
    } else {
        char arg[220];
        cmdline_arg(arg, sizeof(arg));
        load_file(arg[0] ? arg : "/data/untitled.txt");
    }
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[EDITOR-GUI] READY pid=%d path=%s bytes=%d\n", getpid(), g_path, g_len);

    int quit = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        char text[48];
        while (hdesk_poll_event_ex(&d, &kind, &code, &x, &y, &buttons,
                                   text, (int)sizeof(text))) {
            if (kind == HDESK_EV_TEXT) {
                insert_utf8(text);
                printf("[EDITOR-GUI] ime text bytes=%d total=%d\n", (int)strlen(text), g_len);
            } else if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[EDITOR-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) {
                    if (save_file() == 0) quit = 1;
                } else if (code == 0xA5) { /* F6 丢弃修改并从磁盘重读 */
                    load_file(g_path);
                    set_msg("RELOADED FROM DISK", 0);
                } else {
                    handle_key(code);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int lp = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!lp) continue;
                if (hdesk_hit(x, y, g_win_w - 106, 8, 94, 28)) save_file();
                else if (hdesk_hit(x, y, g_win_w - 208, 8, 94, 28)) {
                    load_file(g_path);
                    set_msg("RELOADED FROM DISK", 0);
                }
            }
        }
        g_ticks++;
        if ((g_ticks % 8) == 0) {
            char req[220];
            if (take_request(req, sizeof(req))) {
                printf("[EDITOR-GUI] request open path=%s\n", req);
                if (g_dirty) save_file();
                load_file(req);
                set_msg("OPENED FILE", 0);
            }
        }
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[EDITOR-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
