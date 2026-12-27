/* ============================================================================
 * HepuOS K2.2 / P1-2 — terminal_gui：ring3 桌面里的终端窗口
 * - fork /bin/shell.elf，通过两根 pipe 接 stdin/stdout；
 * - 首字节握手 0x1E 进入 UI 模式：提示符/行内光标编辑/历史/Tab 补全/
 *   PgUp-PgDn 400 行回滚都在窗口本地完成，Shell 只执行命令（无回显）；
 * - 串口/内核 shell 单独运行 /bin/shell.elf 时保持传统 ush$ 交互；
 * - ESC 不再退出终端；窗口关闭走桌面标题栏 X / Ctrl+W 的 HDESK_KEY_CLOSE；
 * - 字体读 /etc/terminal.conf font-family，仅 OpenMono* 用终端字体，否则回退
 *   UI 字体（等宽步进保持网格）。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 760
#define WIN_H 460
#define MAX_COLS 120
#define LINE_BYTES 240
#define MAX_LINES 400
#define MAX_INPUT 512
#define HIST_MAX 50
#define MAX_IN_ROWS 48
#define PROMPT_STR "ush$ "

#define TERM_UI_MAGIC 0x1E
#define TERM_UI_READY 0x1D
#ifndef HDESK_KEY_CLOSE
#define HDESK_KEY_CLOSE 0x9F
#endif

/* 终端专用配色（2026-12-28 用户指定）：纯黑底（由 desk_shell 以 alpha 合成
 * 成半透明黑）、绿色正文、暗绿细框。不随浅色/深色主题改为奶油底色。 */
#define TERM_BG_COLOR     0x00000000u
#define TERM_FG_COLOR     0x0047E27Au
#define TERM_MUTED_COLOR  0x005FC98Fu
#define TERM_FRAME_COLOR  0x00303030u
#define TERM_ERR_COLOR    0x00FF9070u

static char g_lines[MAX_LINES][LINE_BYTES];
static int g_row_cells[MAX_LINES];
static int g_nlines = 1;
static int g_rows = 14;
static int g_cols = 78;

static int g_in_fd = -1;
static int g_out_fd = -1;
static int g_child = -1;
static int g_shell_done;
static int g_bootstrapping = 1;
static int g_boot_ticks;
static char g_bootbuf[512];
static int g_bootlen;
static int g_waiting;
static int g_need_draw;
static int g_ticks;

static char g_input[MAX_INPUT];
static int g_inlen;
static int g_cursor;
static int g_scroll;

static char g_history[HIST_MAX][MAX_INPUT];
static int g_hist_count;
static int g_hist_idx;

static char g_in_rows[MAX_IN_ROWS][LINE_BYTES];
static int g_font_mono = 1;

static void show_banner(void);

/* ------------------------------- 基础工具 ------------------------------- */
static void scopy(char *dst, const char *src, int cap)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) {
        for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
    }
    dst[i] = 0;
}

static void sappend(char *dst, const char *src, int cap)
{
    int n = (int)strlen(dst);
    int i = 0;
    if (!dst || !src || n >= cap) return;
    for (; src[i] && n + i < cap - 1; i++) dst[n + i] = src[i];
    dst[n + i] = 0;
}

static int utf8_seq_len(const char *s, int i, int len)
{
    unsigned char c = (unsigned char)s[i];
    int n = 1;
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) n = 2;
    else if ((c & 0xF0) == 0xE0) n = 3;
    else if ((c & 0xF8) == 0xF0) n = 4;
    if (i + n > len) n = len - i;
    return n;
}

/* ------------------------------ 输出缓冲 ------------------------------- */
static void clear_output(void)
{
    memset(g_lines, 0, sizeof(g_lines));
    memset(g_row_cells, 0, sizeof(g_row_cells));
    g_nlines = 1;
    g_scroll = 0;
}

static void out_newline(void)
{
    if (g_nlines < MAX_LINES) {
        g_lines[g_nlines][0] = 0;
        g_row_cells[g_nlines] = 0;
        g_nlines++;
        return;
    }
    memmove(g_lines[0], g_lines[1], (size_t)(MAX_LINES - 1) * LINE_BYTES);
    memmove(&g_row_cells[0], &g_row_cells[1], (size_t)(MAX_LINES - 1) * sizeof(int));
    g_lines[MAX_LINES - 1][0] = 0;
    g_row_cells[MAX_LINES - 1] = 0;
}

static void put_char(char c)
{
    unsigned char uc = (unsigned char)c;
    if (c == '\r') return;
    if (c == '\n') { out_newline(); return; }
    if (c == '\b' || c == 0x7F) {
        int row = g_nlines - 1;
        int len = (int)strlen(g_lines[row]);
        if (len > 0) {
            int prev = len - 1;
            while (prev > 0 && ((unsigned char)g_lines[row][prev] & 0xC0) == 0x80) prev--;
            int w = (prev < len && (unsigned char)g_lines[row][prev] < 0x80) ? 1 : 2;
            g_lines[row][prev] = 0;
            g_row_cells[row] -= w;
            if (g_row_cells[row] < 0) g_row_cells[row] = 0;
        }
        return;
    }
    if (c == '\t') {
        for (int k = 0; k < 4; k++) put_char(' ');
        return;
    }
    if (uc < 32) return;
    int w = uc < 0x80 ? 1 : 2;
    if ((uc & 0xC0) == 0x80) w = 0;  /* UTF-8 续字节不重复计格 */
    int row = g_nlines - 1;
    if (w > 0 && g_row_cells[row] + w > g_cols && g_row_cells[row] > 0) {
        out_newline();
        row = g_nlines - 1;
    }
    int len = (int)strlen(g_lines[row]);
    if (len < LINE_BYTES - 1) {
        g_lines[row][len++] = c;
        g_lines[row][len] = 0;
        g_row_cells[row] += w;
    }
}

static void append_line(const char *s)
{
    if (s) {
        while (*s) put_char(*s++);
    }
    out_newline();
}

/* 输出末尾若为空行（刚以 \n 结束）则不计入可视行，避免与输入提示符间多一空行。 */
static int output_last_line(void)
{
    int n = g_nlines;
    if (n > 0 && g_lines[n - 1][0] == 0) n--;
    return n;
}

static void terminal_grid(hdesk_t *d)
{
    int cols = (d->surf.w - 32) / 9;
    if (cols < 20) cols = 20;
    if (cols > MAX_COLS) cols = MAX_COLS;
    int rows = (d->surf.h - 54) / 22;
    if (rows < 6) rows = 6;
    g_cols = cols;
    g_rows = rows;
}

/* ------------------------------ 输入行缓冲 ------------------------------ */
static void input_clear(void)
{
    g_inlen = 0;
    g_cursor = 0;
    g_input[0] = 0;
    g_hist_idx = g_hist_count;
}

static void input_replace(const char *s)
{
    scopy(g_input, s ? s : "", MAX_INPUT);
    g_inlen = (int)strlen(g_input);
    g_cursor = g_inlen;
}

static int utf8_prev_pos(int pos)
{
    if (pos <= 0) return 0;
    pos--;
    while (pos > 0 && ((unsigned char)g_input[pos] & 0xC0) == 0x80) pos--;
    return pos;
}

static int utf8_next_pos(int pos)
{
    if (pos >= g_inlen) return g_inlen;
    int n = utf8_seq_len(g_input, pos, g_inlen);
    pos += n;
    return pos > g_inlen ? g_inlen : pos;
}

static void input_insert(const char *s, int n)
{
    if (!s || n <= 0) return;
    if (g_inlen + n >= MAX_INPUT) return;
    memmove(g_input + g_cursor + n, g_input + g_cursor, (size_t)(g_inlen - g_cursor + 1));
    memcpy(g_input + g_cursor, s, (size_t)n);
    g_inlen += n;
    g_cursor += n;
    g_hist_idx = g_hist_count;
    g_need_draw = 1;
}

static void input_backspace(void)
{
    if (g_cursor <= 0) return;
    int prev = utf8_prev_pos(g_cursor);
    int n = g_cursor - prev;
    memmove(g_input + prev, g_input + g_cursor, (size_t)(g_inlen - g_cursor + 1));
    g_inlen -= n;
    g_cursor = prev;
    g_hist_idx = g_hist_count;
    g_need_draw = 1;
}

static void input_delete(void)
{
    if (g_cursor >= g_inlen) return;
    int next = utf8_next_pos(g_cursor);
    int n = next - g_cursor;
    memmove(g_input + g_cursor, g_input + next, (size_t)(g_inlen - next + 1));
    g_inlen -= n;
    g_hist_idx = g_hist_count;
    g_need_draw = 1;
}

/* 把提示符 + 输入排成可视行（按 cell 宽度折行），并给出光标行列。 */
static void layout_input(int *nrows_out, int *caret_row, int *caret_col)
{
    int cur = 0, cells = 0, nrows = 1;
    g_in_rows[0][0] = 0;
    const char *p = PROMPT_STR;
    while (*p) {
        int w = 1;
        if (cells + w > g_cols && cells > 0) {
            if (cur + 1 < MAX_IN_ROWS) { cur++; nrows++; g_in_rows[cur][0] = 0; }
            cells = 0;
        }
        int len = (int)strlen(g_in_rows[cur]);
        if (len < LINE_BYTES - 1) g_in_rows[cur][len++] = *p;
        g_in_rows[cur][len] = 0;
        cells += w;
        if (cells >= g_cols) {
            if (cur + 1 < MAX_IN_ROWS) { cur++; nrows++; g_in_rows[cur][0] = 0; }
            cells = 0;
        }
        p++;
    }
    int caret_set = 0;
    int cr = cur, cc = cells;
    int i = 0;
    while (i <= g_inlen) {
        if (i == g_cursor) {
            cr = cur; cc = cells;
            caret_set = 1;
        }
        if (i >= g_inlen) break;
        int n = utf8_seq_len(g_input, i, g_inlen);
        int w = (unsigned char)g_input[i] < 0x80 ? 1 : 2;
        if (cells + w > g_cols && cells > 0) {
            if (cur + 1 < MAX_IN_ROWS) { cur++; nrows++; g_in_rows[cur][0] = 0; }
            cells = 0;
        }
        int len = (int)strlen(g_in_rows[cur]);
        for (int k = 0; k < n && len < LINE_BYTES - 1; k++) g_in_rows[cur][len++] = g_input[i + k];
        g_in_rows[cur][len] = 0;
        cells += w;
        i += n;
        if (cells >= g_cols) {
            if (cur + 1 < MAX_IN_ROWS) { cur++; nrows++; g_in_rows[cur][0] = 0; }
            cells = 0;
        }
    }
    if (!caret_set) { cr = cur; cc = cells; }
    if (cr >= nrows) cr = nrows - 1;
    if (cr < 0) cr = 0;
    if (cc < 0) cc = 0;
    if (cc >= g_cols) cc = g_cols - 1;
    *nrows_out = nrows;
    *caret_row = cr;
    *caret_col = cc;
}

/* ------------------------------ 历史/补全 ------------------------------- */
static void history_add(const char *s)
{
    if (!s || !s[0]) return;
    if (g_hist_count > 0 && strcmp(g_history[g_hist_count - 1], s) == 0) return;
    if (g_hist_count >= HIST_MAX) {
        memmove(g_history[0], g_history[1], (size_t)(HIST_MAX - 1) * MAX_INPUT);
        g_hist_count = HIST_MAX - 1;
    }
    scopy(g_history[g_hist_count], s, MAX_INPUT);
    g_hist_count++;
    g_hist_idx = g_hist_count;
}

static void history_prev(void)
{
    if (g_hist_count <= 0) return;
    if (g_hist_idx <= 0 || g_hist_idx > g_hist_count) g_hist_idx = g_hist_count;
    if (g_hist_idx > 0) g_hist_idx--;
    input_replace(g_history[g_hist_idx]);
    g_need_draw = 1;
}

static void history_next(void)
{
    if (g_hist_idx < 0 || g_hist_idx >= g_hist_count) return;
    g_hist_idx++;
    if (g_hist_idx >= g_hist_count) {
        g_hist_idx = g_hist_count;
        input_clear();
    } else {
        input_replace(g_history[g_hist_idx]);
    }
    g_need_draw = 1;
}

static const char *const g_cmds[] = {
    "cat", "cd", "clear", "cls", "cp", "date", "devmode", "disk", "drv",
    "echo", "edit", "exec", "exit", "fontdemo", "head", "help", "lang",
    "ls", "mem", "mkdir", "mv", "net", "pid", "ps", "pwd", "quit", "reg",
    "rename", "rm", "rmdir", "run", "sha256sum", "sleep", "touch", "uname",
    "usb", "ver", "version", "wc", "whoami"
};
#define CMD_COUNT ((int)(sizeof(g_cmds) / sizeof(g_cmds[0])))

static int common_prefix_len(const char *a, const char *b)
{
    int n = 0;
    while (a[n] && a[n] == b[n]) n++;
    return n;
}

static void tc_getcwd(char *out, int cap)
{
    out[0] = 0;
    if (cap <= 0) return;
    (void)syscall3(SYS_GETCWD, (uint64_t)out, (uint64_t)cap, 0);
    out[cap - 1] = 0;
}

static void complete_command(const char *prefix)
{
    int plen = (int)strlen(prefix);
    int count = 0;
    const char *first = 0;
    int lcp = -1;
    for (int i = 0; i < CMD_COUNT; i++) {
        if (strncmp(g_cmds[i], prefix, (size_t)plen) == 0) {
            if (!first) first = g_cmds[i];
            if (lcp < 0) lcp = (int)strlen(first);
            else {
                int c = common_prefix_len(first, g_cmds[i]);
                if (c < lcp) lcp = c;
            }
            count++;
        }
    }
    if (count == 0) return;
    if (count == 1) {
        const char *suf = first + plen;
        if (suf[0]) {
            input_insert(suf, (int)strlen(suf));
            input_insert(" ", 1);
        } else {
            input_insert(" ", 1);
        }
        return;
    }
    if (lcp > plen) {
        input_insert(first + plen, lcp - plen);
        return;
    }
    char line[MAX_INPUT];
    line[0] = 0;
    sappend(line, "TAB: ", MAX_INPUT);
    for (int i = 0; i < CMD_COUNT; i++) {
        if (strncmp(g_cmds[i], prefix, (size_t)plen) == 0) {
            if (strlen(line) + strlen(g_cmds[i]) + 3 >= MAX_INPUT) break;
            sappend(line, g_cmds[i], MAX_INPUT);
            sappend(line, "  ", MAX_INPUT);
        }
    }
    append_line(line);
    g_need_draw = 1;
}

static void complete_path(const char *prefix)
{
    static char dirbuf[4096];
    int plen = (int)strlen(prefix);
    int slash = -1;
    for (int i = plen - 1; i >= 0; i--) {
        if (prefix[i] == '/') { slash = i; break; }
    }
    char dirraw[256];
    const char *base;
    if (slash >= 0) {
        int dl = slash + 1;
        if (dl >= (int)sizeof(dirraw)) return;
        for (int i = 0; i < dl; i++) dirraw[i] = prefix[i];
        dirraw[dl] = 0;
        base = prefix + slash + 1;
    } else {
        dirraw[0] = 0;
        base = prefix;
    }
    int blen = (int)strlen(base);
    char dirpath[400];
    if (dirraw[0] == '/') {
        scopy(dirpath, dirraw, sizeof(dirpath));
    } else {
        char cwd[240];
        tc_getcwd(cwd, sizeof(cwd));
        scopy(dirpath, cwd, sizeof(dirpath));
        if (dirpath[0] != '/') scopy(dirpath, "/", sizeof(dirpath));
        if (dirraw[0]) {
            if (strlen(dirpath) + strlen(dirraw) + 2 >= sizeof(dirpath)) return;
            if (dirpath[0] && dirpath[strlen(dirpath) - 1] != '/') sappend(dirpath, "/", sizeof(dirpath));
            sappend(dirpath, dirraw, sizeof(dirpath));
        }
    }
    int dl = (int)strlen(dirpath);
    while (dl > 1 && dirpath[dl - 1] == '/') dirpath[--dl] = 0;
    long n = (long)syscall3(SYS_READDIR, (uint64_t)dirpath, (uint64_t)dirbuf, sizeof(dirbuf));
    if (n <= 0) return;
    int count = 0;
    char first[64];
    char first_type = 'f';
    int lcp = -1;
    int off = 0;
    while (off < (int)n) {
        const char *name = dirbuf + off;
        int len = 0;
        while (off + len < (int)n && name[len]) len++;
        if (off + len + 2 > (int)n) break;
        char type = name[len + 1];
        int advance = len + 3;
        if (len > 0 && name[0] != 0 && !(len == 1 && name[0] == '.') &&
            !(len == 2 && name[0] == '.' && name[1] == '.')) {
            if (strncmp(name, base, (size_t)blen) == 0) {
                if (count == 0) {
                    int cp = len < (int)sizeof(first) - 1 ? len : (int)sizeof(first) - 1;
                    for (int k = 0; k < cp; k++) first[k] = name[k];
                    first[cp] = 0;
                    first_type = type;
                    lcp = len;
                } else {
                    int c = 0;
                    while (c < lcp && first[c] && name[c] && first[c] == name[c] && c < len) c++;
                    lcp = c;
                }
                count++;
            }
        }
        off += advance;
    }
    if (count == 0) return;
    if (count == 1) {
        const char *suf = first + blen;
        if (suf[0]) input_insert(suf, (int)strlen(suf));
        if (first_type == 'd') input_insert("/", 1);
        else input_insert(" ", 1);
        return;
    }
    if (lcp > blen) {
        input_insert(first + blen, lcp - blen);
        return;
    }
    char line[MAX_INPUT];
    line[0] = 0;
    sappend(line, "TAB: ", MAX_INPUT);
    if (strlen(line) + strlen(dirraw) + 2 < MAX_INPUT) sappend(line, dirraw, MAX_INPUT);
    int off2 = 0, shown = 0;
    while (off2 < (int)n && shown < 12) {
        const char *name = dirbuf + off2;
        int len = 0;
        while (off2 + len < (int)n && name[len]) len++;
        if (off2 + len + 2 > (int)n) break;
        char type = name[len + 1];
        int advance = len + 3;
        if (len > 0 && !(len == 1 && name[0] == '.') &&
            !(len == 2 && name[0] == '.' && name[1] == '.')) {
            if (strncmp(name, base, (size_t)blen) == 0) {
                if (strlen(line) + len + 4 >= MAX_INPUT) break;
                for (int k = 0; k < len; k++) {
                    int ll = (int)strlen(line);
                    if (ll < MAX_INPUT - 2) { line[ll] = name[k]; line[ll + 1] = 0; }
                }
                if (type == 'd') sappend(line, "/", MAX_INPUT);
                sappend(line, "  ", MAX_INPUT);
                shown++;
            }
        }
        off2 += advance;
    }
    append_line(line);
    g_need_draw = 1;
}

static void tab_complete(void)
{
    if (g_cursor != g_inlen || g_inlen == 0) return;
    int start = g_cursor;
    while (start > 0 && g_input[start - 1] != ' ' && g_input[start - 1] != '\t') start--;
    int plen = g_cursor - start;
    if (plen <= 0) return;
    char prefix[MAX_INPUT];
    for (int i = 0; i < plen; i++) prefix[i] = g_input[start + i];
    prefix[plen] = 0;
    if (start == 0) complete_command(prefix);
    else complete_path(prefix);
}

/* ------------------------------ 命令提交 ------------------------------- */
static void send_input(const char *s, int n)
{
    if (g_in_fd < 0 || g_shell_done) return;
    if (n <= 0) return;
    write(g_in_fd, s, (size_t)n);
}

static void sync_local_cd(const char *line)
{
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (p[0] != 'c' || p[1] != 'd' || (p[2] != ' ' && p[2] != '\t' && p[2] != 0)) return;
    p += 2;
    while (*p == ' ' || *p == '\t') p++;
    char arg[240];
    int n = 0;
    while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof(arg) - 1) arg[n++] = *p++;
    arg[n] = 0;
    char path[400];
    if (n == 0) {
        scopy(path, "/", sizeof(path));
    } else if (arg[0] == '/') {
        scopy(path, arg, sizeof(path));
    } else {
        char cwd[240];
        tc_getcwd(cwd, sizeof(cwd));
        scopy(path, cwd, sizeof(path));
        if (path[0] != '/') scopy(path, "/", sizeof(path));
        if (strlen(path) + strlen(arg) + 2 < sizeof(path)) {
            if (path[strlen(path) - 1] != '/') sappend(path, "/", sizeof(path));
            sappend(path, arg, sizeof(path));
        }
    }
    (void)syscall2(SYS_CHDIR, (uint64_t)path, 0);
}

static int is_clear_command(const char *line)
{
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    int n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '\t') n++;
    if (n == 5) {
        char w[6];
        for (int i = 0; i < 5; i++) w[i] = p[i];
        w[5] = 0;
        if (strcmp(w, "clear") == 0) return 1;
    }
    if (n == 3) {
        char w[4];
        for (int i = 0; i < 3; i++) w[i] = p[i];
        w[3] = 0;
        if (strcmp(w, "cls") == 0) return 1;
    }
    return 0;
}

static void submit_line(void)
{
    if (g_waiting || g_shell_done || g_bootstrapping) return;
    if (g_inlen == 0) { g_need_draw = 1; return; }
    char cmd[MAX_INPUT];
    scopy(cmd, g_input, sizeof(cmd));
    history_add(cmd);
    g_scroll = 0;
    if (is_clear_command(cmd)) {
        clear_output();
        input_clear();
        g_need_draw = 1;
        return;
    }
    /* 回显提示符+命令行到输出历史 */
    const char *pp = PROMPT_STR;
    while (*pp) put_char(*pp++);
    for (int i = 0; i < g_inlen; i++) put_char(g_input[i]);
    put_char('\n');
    sync_local_cd(cmd);
    send_input(cmd, (int)strlen(cmd));
    send_input("\n", 1);
    g_waiting = 1;
    input_clear();
    g_need_draw = 1;
}

/* ------------------------------ 滚动/按键 ------------------------------- */
static void scroll_page(int dir)
{
    int visible = g_rows - 1;
    if (visible < 1) visible = 1;
    int last = output_last_line();
    int maxs = last > visible ? last - visible : 0;
    if (dir < 0) {
        g_scroll += visible;
        if (g_scroll > maxs) g_scroll = maxs;
    } else {
        g_scroll -= visible;
        if (g_scroll < 0) g_scroll = 0;
    }
    g_need_draw = 1;
}

/* P2-2: 滚轮滚动回滚缓冲（正=上滚，3 行/档）。 */
static void scroll_wheel(int wheel)
{
    int visible = g_rows - 1;
    if (visible < 1) visible = 1;
    int last = output_last_line();
    int maxs = last > visible ? last - visible : 0;
    g_scroll += wheel * 3;
    if (g_scroll > maxs) g_scroll = maxs;
    if (g_scroll < 0) g_scroll = 0;
    printf("[TERM-GUI] wheel delta=%d scroll=%d/%d\n", wheel, g_scroll, maxs);
    g_need_draw = 1;
}

static int handle_key(int code, int *quit)
{
    if (code == HDESK_KEY_CLOSE) { *quit = 1; return 1; }
    if (code == 27) {
        /* P1-2: ESC 不再退出终端（保留为普通按键，不关闭窗口）。 */
        return 0;
    }
    if (code == 0x94 || code == 0x99) { scroll_page(-1); return 1; }  /* PgUp */
    if (code == 0x95 || code == 0x9A) { scroll_page(1); return 1; }   /* PgDn */
    if (g_bootstrapping || g_shell_done) return 0;
    if (code == '\r' || code == '\n' || code == 0x1C) {
        if (!g_waiting) submit_line();
        return 1;
    }
    if (g_waiting) return 0;
    if (code == '\t' || code == 0x0F) {
        tab_complete();
        return 1;
    }
    if (code == 8 || code == 127) {          /* Backspace */
        input_backspace();
        return 1;
    }
    if (code == 0x98) {                     /* Delete */
        input_delete();
        return 1;
    }
    if (code == 0x92) {                     /* Left */
        g_cursor = utf8_prev_pos(g_cursor);
        g_need_draw = 1;
        return 1;
    }
    if (code == 0x93) {                     /* Right */
        g_cursor = utf8_next_pos(g_cursor);
        g_need_draw = 1;
        return 1;
    }
    if (code == 0x96) { g_cursor = 0; g_need_draw = 1; return 1; }       /* Home */
    if (code == 0x97) { g_cursor = g_inlen; g_need_draw = 1; return 1; } /* End */
    if (code == 0x90 || code == 0x48) { history_prev(); return 1; }      /* Up */
    if (code == 0x91 || code == 0x50) { history_next(); return 1; }      /* Down */
    if (code == 0x15) { input_clear(); g_need_draw = 1; return 1; }      /* Ctrl+U */
    if (code >= 32 && code <= 126) {
        char c = (char)code;
        input_insert(&c, 1);
        return 1;
    }
    return 0;
}

/* ------------------------------ 串口/Shell ------------------------------ */
static void drain_output(void)
{
    if (g_out_fd < 0) return;
    char buf[256];
    for (int i = 0; i < 8; i++) {
        int n = read(g_out_fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (int k = 0; k < n; k++) {
            char c = buf[k];
            if (c == (char)TERM_UI_READY) {
                if (g_bootstrapping) {
                    g_bootstrapping = 0;
                    show_banner();
                    g_waiting = 0;
                } else {
                    g_waiting = 0;
                }
                g_need_draw = 1;
                continue;
            }
            if (g_bootstrapping) {
                if (g_bootlen < (int)sizeof(g_bootbuf) - 1) g_bootbuf[g_bootlen++] = c;
                continue;
            }
            put_char(c);
            g_need_draw = 1;
        }
    }
}

static void show_banner(void)
{
    clear_output();
    char pidline[64];
    pidline[0] = 0;
    sappend(pidline, "[shell pid ", sizeof(pidline));
    /* 简单十进制拼接 */
    char nb[16];
    itoa(g_child, nb, 10);
    sappend(pidline, nb, sizeof(pidline));
    sappend(pidline, "]", sizeof(pidline));
    append_line(pidline);
    append_line("");
    append_line("========================================");
    append_line("  HepuOS 64-bit User Shell (ush)");
    append_line("  Running in ring 3 (user mode)");
    append_line("========================================");
    append_line("Type 'help' for available commands.");
    append_line("");
    g_scroll = 0;
}

/* /etc/terminal.conf font-family：默认 OpenMono Nerd；非 OpenMono* 回退 UI 字体。 */
static void terminal_font_config(void)
{
    char fam[96];
    fam[0] = 0;
    int fd = open("/etc/terminal.conf", 0);
    if (fd >= 0) {
        char buf[512];
        int n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = 0;
            int i = 0;
            while (i < n) {
                int ls = i;
                while (i < n && buf[i] != '\n' && buf[i] != '\r') i++;
                int le = i;
                while (i < n && (buf[i] == '\n' || buf[i] == '\r')) i++;
                while (ls < le && (buf[ls] == ' ' || buf[ls] == '\t')) ls++;
                if (le - ls >= 11 && strncmp(buf + ls, "font-family", 11) == 0) {
                    int j = ls + 11;
                    while (j < le && (buf[j] == ' ' || buf[j] == '\t')) j++;
                    if (j < le && buf[j] == '=') {
                        j++;
                        while (j < le && (buf[j] == ' ' || buf[j] == '\t')) j++;
                        if (j < le && buf[j] == '"') j++;
                        int k = 0;
                        while (j < le && buf[j] != '"' && buf[j] != '#' && k < (int)sizeof(fam) - 1) {
                            fam[k++] = buf[j++];
                        }
                        while (k > 0 && (fam[k - 1] == ' ' || fam[k - 1] == '\t')) k--;
                        fam[k] = 0;
                        break;
                    }
                }
            }
        }
    }
    const char *name = fam[0] ? fam : "OpenMono Nerd";
    int enabled = (strcmp(name, "OpenMono Nerd") == 0 ||
                   strcmp(name, "OpenMonoNerd") == 0 ||
                   strcmp(name, "OpenMono") == 0);
    g_font_mono = 0;
    if (enabled) {
        if (hui_font_init_path("/fonts/OpenMonoNerd-ASCII.ttf") == 0) g_font_mono = 1;
        else printf("[TERM-GUI] font missing, fallback UI family=%s\n", name);
    }
    printf("[TERM-GUI] terminal.conf font-family=%s face=%s\n",
           name, g_font_mono ? "OpenMono" : "UI-fallback");
}

static void spawn_shell(void)
{
    int in[2], out[2];
    memset(in, 0, sizeof(in));
    memset(out, 0, sizeof(out));
    if ((int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)in) != 0 ||
        (int)syscall1(SYS_PIPE, (uint64_t)(uintptr_t)out) != 0) {
        append_line("[terminal] pipe() failed");
        g_bootstrapping = 0;
        return;
    }
    int pid = fork();
    if (pid < 0) {
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        append_line("[terminal] fork() failed");
        g_bootstrapping = 0;
        return;
    }
    if (pid == 0) {
        close(in[1]); close(out[0]);
        (void)syscall2(SYS_DUP2, (uint64_t)in[0], 0);
        (void)syscall2(SYS_DUP2, (uint64_t)out[1], 1);
        (void)syscall2(SYS_DUP2, (uint64_t)out[1], 2);
        if (in[0] > 2) close(in[0]);
        if (out[1] > 2) close(out[1]);
        char *argv[2];
        char *envp[1];
        argv[0] = (char *)"/bin/shell.elf";
        argv[1] = 0;
        envp[0] = 0;
        execve("/bin/shell.elf", argv, envp);
        exit(127);
    }
    close(in[0]);
    close(out[1]);
    g_in_fd = in[1];
    g_out_fd = out[0];
    g_child = pid;
    (void)syscall3(SYS_FCNTL, (uint64_t)g_out_fd, 4, 0x800);
    /* P1-2 握手：首字节 0x1E 通知 shell 进入无回显 UI 模式。 */
    char magic = (char)TERM_UI_MAGIC;
    write(g_in_fd, &magic, 1);
}

/* ------------------------------- 绘制 ---------------------------------- */
/* OPEN-DESK-TERM-COMPACT-01: 页脚按窗口可用宽度选最长可完整显示的提示，
 * 避免 TILE/高缩放窄终端把长提示裁到窗口外。 */
static void draw_term_footer(hdesk_t *d, const char *full, const char *short1,
                             const char *short2, const char *tiny, uint32_t color)
{
    int maxw = d->surf.w - 32;
    if (maxw < 1) maxw = 1;
    const char *cands[4] = { full, short1, short2, tiny };
    const char *pick = tiny;
    for (int i = 0; i < 4; i++) {
        if (cands[i] && hui_text_width_raw(hui_tr(cands[i]), 12) <= maxw) {
            pick = cands[i];
            break;
        }
    }
    hdesk_draw_text(d, 16, d->surf.h - 32, pick, 1, color);
}

static void draw_ui(hdesk_t *d)
{
    int w = d->surf.w, h = d->surf.h;
    terminal_grid(d);
    hdesk_fill_rect(d, 0, 0, w, h, TERM_BG_COLOR);
    hdesk_fill_rect(d, 8, 8, w - 16, h - 46, TERM_BG_COLOR);
    hdesk_draw_frame(d, 8, 8, w - 16, h - 46, 1, TERM_FRAME_COLOR);

    if (g_bootstrapping) {
        hui_draw_text_mono_px(&d->surf, 16, 20, "Starting shell...", 14, 9, TERM_MUTED_COLOR);
        hdesk_set_text_caret(d, 0, 16, 20, 16);
        draw_term_footer(d, "STARTING SHELL SESSION", "STARTING SESSION",
                         "STARTING SHELL", "STARTING", TERM_MUTED_COLOR);
        return;
    }

    int in_nrows = 1, caret_row = 0, caret_col = 0;
    layout_input(&in_nrows, &caret_row, &caret_col);
    int maxin = g_rows - 1;
    if (maxin < 1) maxin = 1;
    int hidden = 0;
    if (in_nrows > maxin) {
        hidden = in_nrows - maxin;
        in_nrows = maxin;
        caret_row -= hidden;
        if (caret_row < 0) caret_row = 0;
        if (caret_row >= in_nrows) caret_row = in_nrows - 1;
    }
    int outrows = g_rows - in_nrows;
    if (outrows < 1) outrows = 1;

    int last = output_last_line();
    int maxs = last > outrows ? last - outrows : 0;
    if (g_scroll > maxs) g_scroll = maxs;
    if (g_scroll < 0) g_scroll = 0;
    int end = last - g_scroll;
    if (end < 0) end = 0;
    int start = end - outrows;
    if (start < 0) start = 0;

    int row = 0;
    for (int i = start; i < end && row < outrows; i++, row++) {
        hui_draw_text_mono_px(&d->surf, 16, 16 + row * 22, g_lines[i],
                              14, 9, TERM_FG_COLOR);
    }
    int iy = 16 + outrows * 22;
    for (int i = 0; i < in_nrows; i++) {
        int src = hidden + i;
        hui_draw_text_mono_px(&d->surf, 16, iy + i * 22,
                              src < MAX_IN_ROWS ? g_in_rows[src] : "",
                              14, 9, TERM_FG_COLOR);
    }
    int caret_x = 16 + caret_col * 9;
    int caret_y = iy + caret_row * 22;
    int caret_on = !g_waiting && !g_shell_done;
    if (caret_on) hdesk_fill_rect(d, caret_x, caret_y + 1, 8, 15, TERM_FG_COLOR);
    hdesk_set_text_caret(d, caret_on ? 1 : 0, caret_x, caret_y, 16);

    if (g_shell_done) {
        draw_term_footer(d, "SHELL EXITED - CLOSE TITLE BAR TO LEAVE",
                         "SHELL EXITED - CLOSE WINDOW", "SHELL EXITED", "EXITED",
                         TERM_ERR_COLOR);
    } else if (g_scroll > 0) {
        draw_term_footer(d,
                         "SCROLLBACK ACTIVE - PGDN TO BOTTOM  TAB=COMPLETE  UP/DN=HISTORY",
                         "SCROLLBACK - PGDN TO BOTTOM  TAB=COMPL  UP/DN=HIST",
                         "SCROLLBACK - PGDN TO BOTTOM",
                         "SCROLLBACK  PGDN", TERM_MUTED_COLOR);
    } else if (g_waiting) {
        draw_term_footer(d,
                         "RUNNING - ESC DOES NOT EXIT  PGUP/PGDN=SCROLL",
                         "RUNNING - ESC NO EXIT  PGUP/PGDN",
                         "RUNNING - PGUP/PGDN SCROLL",
                         "RUNNING  PGUP/PGDN", TERM_MUTED_COLOR);
    } else {
        draw_term_footer(d,
                         "TAB=COMPLETE  UP/DN=HISTORY  PGUP/PGDN=SCROLL  ESC=NO EXIT",
                         "TAB COMPL  UP/DN HIST  PGUP/PGDN  ESC NO EXIT",
                         "TAB COMPL  PGUP/PGDN  ESC NO EXIT",
                         "TAB  PGUP/PGDN  ESC", TERM_MUTED_COLOR);
    }
}

/* ------------------------------- 主循环 -------------------------------- */
int main(void)
{
    printf("[TERM-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "TERMINAL") != 0) {
        printf("[TERM-GUI] FAIL connect\n");
        return 1;
    }
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    terminal_font_config();
    clear_output();
    input_clear();
    g_hist_count = 0;
    g_hist_idx = 0;
    g_scroll = 0;
    g_bootstrapping = 1;
    g_boot_ticks = 0;
    g_bootlen = 0;
    g_bootbuf[0] = 0;
    spawn_shell();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[TERM-GUI] READY pid=%d win=%d\n", getpid(), d.win_id);

    int quit = 0;
    int prev_buttons = 0;
    while (!quit) {
        drain_output();
        int kind, code, x, y, buttons;
        char text[48];
        while (hdesk_poll_event_ex(&d, &kind, &code, &x, &y, &buttons,
                                   text, (int)sizeof(text))) {
            if (kind == HDESK_EV_TEXT) {
                if (!g_bootstrapping && !g_waiting && !g_shell_done) {
                    input_insert(text, (int)strlen(text));
                }
                printf("[TERM-GUI] ime text bytes=%d\n", (int)strlen(text));
            } else if (kind == HDESK_EV_RESIZE) {
                printf("[TERM-GUI] resize %dx%d reflow\n", d.surf.w, d.surf.h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                handle_key(code, &quit);
            } else if (kind == HDESK_EV_MOUSE) {
                if (code != 0) scroll_wheel(code);
                prev_buttons = buttons;
                (void)prev_buttons;
            }
        }
        if (g_child > 0) {
            int st = 0;
            int wr = waitpid(g_child, &st, 1);
            if (wr == g_child) {
                int was_boot = g_bootstrapping;
                g_child = -1;
                g_shell_done = 1;
                g_waiting = 0;
                if (was_boot) {
                    g_bootstrapping = 0;
                    show_banner();
                    append_line("[terminal] shell exited before UI handshake");
                    g_bootlen = 0;
                    g_bootbuf[0] = 0;
                } else {
                    put_char('\n');
                    append_line("[shell process exited]");
                }
                g_need_draw = 1;
            }
        }
        if (g_bootstrapping && g_child > 0) {
            g_boot_ticks++;
            if (g_boot_ticks > 500) {
                g_bootstrapping = 0;
                g_shell_done = 1;
                show_banner();
                append_line("[terminal] shell UI handshake timed out");
                if (g_bootlen > 0) {
                    g_bootbuf[g_bootlen] = 0;
                    append_line(g_bootbuf);
                    g_bootlen = 0;
                    g_bootbuf[0] = 0;
                }
                g_need_draw = 1;
            }
        }
        if ((g_ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        g_ticks++;
        syscall1(SYS_SLEEP, 10);
    }
    if (g_child > 0) {
        /* 关闭窗口：干掉 shell 子进程，避免孤儿进程占任务槽。 */
        (void)syscall2(SYS_KILL, (uint64_t)g_child, 9);
        int st = 0;
        (void)waitpid(g_child, &st, 1);
    }
    if (g_in_fd >= 0) close(g_in_fd);
    if (g_out_fd >= 0) close(g_out_fd);
    hdesk_close(&d);
    printf("[TERM-GUI] EXIT ticks=%d\n", g_ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
