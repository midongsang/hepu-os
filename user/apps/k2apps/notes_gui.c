/* ============================================================================
 * HepuOS P1-3 — notes_gui：ring3 便签（hpdesk Notes 能力对齐）
 * 4096 B UTF-8 缓冲；光标插入/删除、上下行/Home/End、按行滚动。
 * 保存位置沿用 ring3 /data/notes.txt；若它不存在则兼容读取旧 hpdesk /notes.txt。
 * Ctrl+S(宿主合成 F5)/SAVE 保存，CLEAR 按钮清空，ESC 保存并退出。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define INIT_W 720
#define INIT_H 460
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAX_TEXT 4096
#define LINE_H 18
#define O_WRONLY 1
#define O_CREAT  0x40
#define SAVE_W 86
#define BTN_H 26

static char g_text[MAX_TEXT + 1];
static int g_len;
static int g_cur;
static int g_scroll;
static int g_dirty;
static int g_legacy_source;
static char g_status[96];
static int g_need_draw;
static int g_ticks;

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

static void set_status(const char *s) { copy_str(g_status, sizeof(g_status), s); }

/* UTF-8 辅助：返回 pos 处一个字符的字节数（非法/截断按 1 字节处理）。 */
static int utf8_char_len_at(int pos)
{
    if (pos < 0 || pos >= g_len) return 0;
    unsigned char c = (unsigned char)g_text[pos];
    int step = 1;
    if ((c & 0xE0) == 0xC0) step = 2;
    else if ((c & 0xF0) == 0xE0) step = 3;
    else if ((c & 0xF8) == 0xF0) step = 4;
    for (int k = 1; k < step; k++) {
        if (pos + k >= g_len ||
            ((unsigned char)g_text[pos + k] & 0xC0) != 0x80) return k;
    }
    return step;
}

static int utf8_prev_pos(int pos)
{
    if (pos <= 0) return 0;
    pos--;
    while (pos > 0 && ((unsigned char)g_text[pos] & 0xC0) == 0x80) pos--;
    return pos;
}

static int utf8_next_pos(int pos)
{
    if (pos >= g_len) return g_len;
    return pos + utf8_char_len_at(pos);
}

static int notes_line_start(int pos)
{
    if (pos < 0) pos = 0;
    if (pos > g_len) pos = g_len;
    while (pos > 0 && g_text[pos - 1] != '\n') pos--;
    return pos;
}

static int notes_line_end(int start)
{
    int p = start;
    while (p < g_len && g_text[p] != '\n') p++;
    return p;
}

static int notes_line_of(int pos)
{
    int line = 0;
    for (int i = 0; i < pos && i < g_len; i++) if (g_text[i] == '\n') line++;
    return line;
}

static int notes_total_lines(void)
{
    int total = 1;
    for (int i = 0; i < g_len; i++) if (g_text[i] == '\n') total++;
    return total;
}

static int notes_visible(void)
{
    int top = 50;
    int bottom = g_win_h - 44;
    int vis = (bottom - top) / LINE_H;
    if (vis < 1) vis = 1;
    return vis;
}

static void notes_clamp_scroll(void)
{
    int visible = notes_visible();
    int total = notes_total_lines();
    int cur = notes_line_of(g_cur);
    if (cur < g_scroll) g_scroll = cur;
    if (cur >= g_scroll + visible) g_scroll = cur - visible + 1;
    int maxs = total - visible;
    if (maxs < 0) maxs = 0;
    if (g_scroll > maxs) g_scroll = maxs;
    if (g_scroll < 0) g_scroll = 0;
}

static void load_notes(void)
{
    g_len = 0;
    g_text[0] = 0;
    g_cur = 0;
    g_scroll = 0;
    g_dirty = 0;
    g_legacy_source = 0;
    int fd = open("/data/notes.txt", 0);
    const char *src = "/data/notes.txt";
    if (fd < 0) {
        fd = open("/notes.txt", 0);
        src = "/notes.txt";
        if (fd >= 0) g_legacy_source = 1;
    }
    if (fd >= 0) {
        int n = (int)read(fd, g_text, MAX_TEXT);
        close(fd);
        if (n > MAX_TEXT) n = MAX_TEXT;
        if (n > 0) {
            g_len = n;
            /* 若读入在 UTF-8 多字节中间截断，退回完整字符末尾。 */
            if (g_len == MAX_TEXT) {
                int back = g_len - 1, cont = 0;
                while (back >= 0 && cont < 3 &&
                       ((unsigned char)g_text[back] & 0xC0) == 0x80) { back--; cont++; }
                if (back >= 0) {
                    unsigned char c = (unsigned char)g_text[back];
                    int need = (c & 0xF8) == 0xF0 ? 4 : (c & 0xF0) == 0xE0 ? 3 :
                               (c & 0xE0) == 0xC0 ? 2 : 1;
                    if (cont + 1 < need) g_len = back;
                }
            }
        }
        g_text[g_len] = 0;
        set_status(g_legacy_source ? "Loaded legacy /notes.txt" : "Loaded /data/notes.txt");
        printf("[NOTES-GUI] load source=%s bytes=%d legacy=%d\n", src, g_len, g_legacy_source);
    } else {
        set_status("New buffer");
        printf("[NOTES-GUI] load source=none bytes=0\n");
    }
    g_cur = g_len;
}

static void save_notes(void)
{
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)"/data/notes.txt");
    int fd = open("/data/notes.txt", O_WRONLY | O_CREAT);
    if (fd < 0) {
        set_status("Save failed: cannot create /data/notes.txt");
        printf("[NOTES-GUI] save FAILED open path=/data/notes.txt\n");
        return;
    }
    int off = 0;
    while (off < g_len) {
        int w = (int)write(fd, g_text + off, (size_t)(g_len - off));
        if (w <= 0) break;
        off += w;
    }
    close(fd);
    if (off == g_len) {
        g_dirty = 0;
        set_status("Saved /data/notes.txt");
        printf("[NOTES-GUI] saved path=/data/notes.txt bytes=%d legacy_read=%d\n",
               g_len, g_legacy_source);
    } else {
        set_status("Save failed: short write");
        printf("[NOTES-GUI] save FAILED write=%d want=%d\n", off, g_len);
    }
}

static void notes_insert_bytes(const char *s, int n)
{
    if (!s || n <= 0) return;
    int full = 0;
    if (g_len + n > MAX_TEXT) {
        full = 1;
        /* 按完整 UTF-8 字符尽量装到 4096 B 上限。 */
        int fit = MAX_TEXT - g_len;
        int k = 0;
        while (k < n && k < fit) {
            unsigned char c = (unsigned char)s[k];
            int step = 1;
            if ((c & 0xE0) == 0xC0) step = 2;
            else if ((c & 0xF0) == 0xE0) step = 3;
            else if ((c & 0xF8) == 0xF0) step = 4;
            if (k + step > fit || k + step > n) break;
            k += step;
        }
        if (k <= 0) {
            set_status("Buffer full (4096 B max)");
            printf("[NOTES-GUI] reject insert len=%d cur_len=%d\n", n, g_len);
            g_need_draw = 1; /* 拒绝插入也要重绘状态栏，否则不显示上限提示 */
            return;
        }
        n = k;
    }
    for (int i = g_len; i >= g_cur; i--) g_text[i + n] = g_text[i];
    for (int i = 0; i < n; i++) g_text[g_cur + i] = s[i];
    g_len += n;
    g_cur += n;
    g_dirty = 1;
    set_status(full ? "Buffer full (4096 B max)" : "");
    g_need_draw = 1;
}

static void notes_erase_range(int from, int to)
{
    if (from < 0) from = 0;
    if (to > g_len) to = g_len;
    if (to <= from) return;
    int n = to - from;
    for (int i = to; i <= g_len; i++) g_text[i - n] = g_text[i];
    g_len -= n;
    if (g_cur > to) g_cur -= n;
    else if (g_cur > from) g_cur = from;
    g_dirty = 1;
    set_status("");
    g_need_draw = 1;
}

static void notes_backspace(void)
{
    if (g_cur <= 0) return;
    int prev = utf8_prev_pos(g_cur);
    notes_erase_range(prev, g_cur);
}

static void notes_delete(void)
{
    if (g_cur >= g_len) return;
    int next = utf8_next_pos(g_cur);
    notes_erase_range(g_cur, next);
}

static void notes_move_vertical(int dir)
{
    int start = notes_line_start(g_cur);
    int col = g_cur - start;
    if (dir < 0) {
        if (start <= 0) { g_cur = 0; g_need_draw = 1; return; }
        int prev_start = notes_line_start(start - 1);
        int prev_end = notes_line_end(prev_start);
        g_cur = prev_start + (col < (prev_end - prev_start) ? col : (prev_end - prev_start));
    } else {
        int end = notes_line_end(start);
        if (end >= g_len) return;
        int next_start = end + 1;
        int next_end = notes_line_end(next_start);
        g_cur = next_start + (col < (next_end - next_start) ? col : (next_end - next_start));
    }
    /* 不落在 UTF-8 续字节上。 */
    if (g_cur < g_len && ((unsigned char)g_text[g_cur] & 0xC0) == 0x80) g_cur--;
    notes_clamp_scroll();
    g_need_draw = 1;
}

static void notes_move_home(void)
{
    g_cur = notes_line_start(g_cur);
    g_need_draw = 1;
}

static void notes_move_end(void)
{
    g_cur = notes_line_end(notes_line_start(g_cur));
    g_need_draw = 1;
}

static void notes_clear(void)
{
    if (g_len == 0) {
        set_status("Already empty");
        g_need_draw = 1;
        return;
    }
    g_len = 0;
    g_text[0] = 0;
    g_cur = 0;
    g_scroll = 0;
    g_dirty = 1;
    set_status("Cleared - save to keep");
    printf("[NOTES-GUI] clear (buffer emptied, unsaved)\n");
    g_need_draw = 1;
}

static int line_draw_width_prefix(int start, int end, int maxw, char *out, int cap)
{
    int i = start;
    int outn = 0;
    while (i < end) {
        int step = utf8_char_len_at(i);
        if (step <= 0) break;
        if (step > cap - 1 - outn) break;
        for (int k = 0; k < step; k++) out[outn + k] = g_text[i + k];
        out[outn + step] = 0;
        if (outn > 0 && hui_text_width_raw(out, 14) > maxw) {
            out[outn] = 0;
            break;
        }
        outn += step;
        i += step;
    }
    if (outn == 0) out[0] = 0;
    return i;
}

static int prefix_width(int start, int end, int maxw)
{
    char tmp[MAX_TEXT + 1];
    int n = end - start;
    if (n > MAX_TEXT) n = MAX_TEXT;
    for (int i = 0; i < n; i++) tmp[i] = g_text[start + i];
    tmp[n] = 0;
    int w = hui_text_width_raw(tmp, 14);
    if (w > maxw) w = maxw;
    return w;
}

static void draw_button(hdesk_t *d, int x, int y, int w, int h, const char *label, int primary)
{
    hdesk_fill_rect(d, x, y, w, h, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - 14) / 2, w, label, 14,
                            primary ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

static void notes_btn_geom(int *save_x, int *clear_x)
{
    int margin = 10, gap = 8;
    *clear_x = g_win_w - margin - SAVE_W;
    *save_x = *clear_x - gap - SAVE_W;
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);

    int save_x, clear_x;
    notes_btn_geom(&save_x, &clear_x);
    draw_button(d, save_x, 8, SAVE_W, BTN_H, "SAVE", 1);
    draw_button(d, clear_x, 8, SAVE_W, BTN_H, "CLEAR", 0);
    /* 顶部提示可被窗口缩窄裁剪。 */
    const char *hint = g_legacy_source ? "NOTES  LEGACY /notes.txt -> /data/notes.txt"
                                       : "NOTES  /data/notes.txt";
    int hint_px = 13;
    int maxw = save_x - 18;
    char htmp[64];
    copy_str(htmp, sizeof(htmp), hint);
    hui_draw_text_px(&d->surf, 12, 15, htmp, hint_px, HUI_COLOR_ACCENT);
    (void)maxw;

    int bx = 8, by = 40, bw = g_win_w - 16, bh = g_win_h - 78;
    if (bh < 60) bh = 60;
    hdesk_fill_rect(d, bx, by, bw, bh, HUI_COLOR_INPUT);
    hdesk_draw_frame(d, bx, by, bw, bh, 2, HUI_COLOR_BORDER);

    int tx = 18, top = 50, max_text_w = g_win_w - 44;
    if (max_text_w < 40) max_text_w = 40;
    int visible = notes_visible();
    notes_clamp_scroll();

    int cur_line = notes_line_of(g_cur);
    int line = 0, start = 0;
    int caret_lx = tx, caret_ly = top;
    for (int i = 0; i <= g_len; i++) {
        if (i == g_len || g_text[i] == '\n') {
            if (line >= g_scroll && line < g_scroll + visible) {
                int row = line - g_scroll;
                int cy = top + row * LINE_H;
                char ltmp[MAX_TEXT + 1];
                line_draw_width_prefix(start, i, max_text_w, ltmp, sizeof(ltmp));
                hui_draw_text_px_raw(&d->surf, tx, cy, ltmp, 14, HUI_COLOR_TEXT);
                if (line == cur_line) {
                    int cwpx = prefix_width(start, g_cur, max_text_w);
                    int cx = tx + cwpx;
                    hdesk_fill_rect(d, cx, cy + 1, 2, 16, HUI_COLOR_ACCENT);
                    caret_lx = cx;
                    caret_ly = cy + 1;
                }
            }
            line++;
            start = i + 1;
        }
    }
    hdesk_set_text_caret(d, 1, caret_lx, caret_ly, 16);

    char foot[256];
    foot[0] = 0;
    append_str(foot, sizeof(foot), hui_tr("BYTES "));
    append_int(foot, sizeof(foot), g_len);
    append_str(foot, sizeof(foot), "/4096");
    if (g_status[0]) {
        append_str(foot, sizeof(foot), "  ");
        append_str(foot, sizeof(foot), g_status[0] == 'B' && g_status[1] == 'u' ? "BUFFER FULL" : hui_tr(g_status));
    }
    if (g_dirty) append_str(foot, sizeof(foot), "  [modified]");
    append_str(foot, sizeof(foot), hui_tr("  Ctrl+S Save  ESC Save+Exit"));
    char ftmp[256];
    copy_str(ftmp, sizeof(ftmp), foot);
    int fmaxw = g_win_w - 28;
    /* 简单按字符裁剪尾部，避免越过窗口。 */
    while ((int)strlen(ftmp) > 1 && hui_text_width_raw(ftmp, 11) > fmaxw) {
        int n = (int)strlen(ftmp);
        int j = n - 1;
        if (j > 0 && ((unsigned char)ftmp[j] & 0xC0) == 0x80) j--;
        ftmp[j] = 0;
    }
    hui_draw_text_px_raw(&d->surf, 14, g_win_h - 26, ftmp, 11, HUI_COLOR_MUTED);
}

int main(void)
{
    printf("[NOTES-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "NOTES") != 0) {
        printf("[NOTES-GUI] FAIL connect\n");
        return 1;
    }
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    load_notes();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[NOTES-GUI] READY pid=%d bytes=%d max=%d cur=%d\n",
           getpid(), g_len, MAX_TEXT, g_cur);

    int quit = 0, prev_buttons = 0;
    while (!quit) {
        g_ticks++;
        int kind, code, x, y, buttons;
        char text[48];
        while (hdesk_poll_event_ex(&d, &kind, &code, &x, &y, &buttons,
                                   text, (int)sizeof(text))) {
            if (kind == HDESK_EV_TEXT) {
                int before = g_len;
                notes_insert_bytes(text, (int)strlen(text));
                printf("[NOTES-GUI] ime text bytes=%d before=%d after=%d cur=%d\n",
                       (int)strlen(text), before, g_len, g_cur);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                notes_clamp_scroll();
                printf("[NOTES-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) {
                    save_notes();
                    quit = 1;
                } else if (code == 0xA4 || code == 19) { /* Ctrl+S / F5：保存 */
                    save_notes();
                    printf("[NOTES-GUI] ctrl-s save bytes=%d dirty=%d\n", g_len, g_dirty);
                    g_need_draw = 1;
                } else if (code == 0xA1) { /* 若宿主把 F2 交给便签：清空 */
                    notes_clear();
                } else if (code == '\r' || code == '\n' || code == 0x1C) {
                    notes_insert_bytes("\n", 1);
                } else if (code == 8 || code == 127 || code == 0x0E) {
                    notes_backspace();
                } else if (code == 0x98) {
                    notes_delete();
                } else if (code == 0x92) {
                    g_cur = utf8_prev_pos(g_cur); g_need_draw = 1;
                } else if (code == 0x93) {
                    g_cur = utf8_next_pos(g_cur); g_need_draw = 1;
                } else if (code == 0x90 || code == 0x48) {
                    notes_move_vertical(-1);
                } else if (code == 0x91 || code == 0x50) {
                    notes_move_vertical(1);
                } else if (code == 0x96) {
                    notes_move_home();
                } else if (code == 0x97) {
                    notes_move_end();
                } else if (code == 0x94 || code == 0x99) {
                    for (int i = 0; i < notes_visible() - 1; i++) notes_move_vertical(-1);
                } else if (code == 0x95 || code == 0x9A) {
                    for (int i = 0; i < notes_visible() - 1; i++) notes_move_vertical(1);
                } else if (code >= 32 && code <= 126) {
                    char ch = (char)code;
                    notes_insert_bytes(&ch, 1);
                }
                notes_clamp_scroll();
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!pressed) continue;
                int save_x, clear_x;
                notes_btn_geom(&save_x, &clear_x);
                if (hdesk_hit(x, y, save_x, 8, SAVE_W, BTN_H)) {
                    save_notes();
                    g_need_draw = 1;
                } else if (hdesk_hit(x, y, clear_x, 8, SAVE_W, BTN_H)) {
                    notes_clear();
                }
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
    printf("[NOTES-GUI] EXIT ticks=%d bytes=%d dirty=%d\n", g_ticks, g_len, g_dirty);
    return 0;
}

void _start(void)
{
    exit(main());
}
