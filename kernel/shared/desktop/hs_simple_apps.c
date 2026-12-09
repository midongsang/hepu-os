/* M68 P2-7: real implementations for the Dock placeholders.
 *
 * Browser is intentionally out of scope for P2-7 (it needs a rendering
 * surface); Calculator, Notes and About are self-contained and use the
 * existing window/text contracts instead of the old hs_app_placeholder_render.
 */
#include "hpdesk.h"
#include "hs_simple_apps.h"
#include "hsinput.h"
#include "version.h"
#include <stdint.h>

extern void gfx64_fill_rect(int x, int y, int w, int h, uint32_t color);
extern void gfx64_fill_rounded_rect(int x, int y, int w, int h, int radius, uint32_t color);
extern void font64_draw_string(void *fb, int fw, int fh, int x, int y,
                               const char *str, uint32_t color, uint16_t size);
extern int font64_get_string_width(const char *str, uint16_t size);
extern void *gfx64_get_framebuffer(void);
extern int hs_ui_sx(int v);
extern int hs_ui_sy(int v);
extern void hpdesk_mark_dirty(void);
extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
extern int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
extern int ext2_64_create_file(const char *path);

#define SAPP_BG       g_shell.colors.panel_bg
#define SAPP_FG       g_shell.colors.window_fg
#define SAPP_DIM      g_shell.colors.text_secondary
#define SAPP_ACCENT   g_shell.colors.accent
#define SAPP_BORDER   g_shell.colors.border

static int sapp_strlen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static void sapp_strcpy(char *d, const char *s) { int i = 0; while (s && s[i]) { d[i] = s[i]; i++; } d[i] = 0; }
static void sapp_strcpyn(char *d, const char *s, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    while (s && s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static int sapp_prefix(const char *s, const char *p)
{
    while (*p) { if (*s != *p) return 0; s++; p++; }
    return 1;
}
static char *sapp_strstr(const char *s, const char *needle)
{
    if (!needle || !needle[0]) return (char *)s;
    while (*s) {
        const char *a = s, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return (char *)s;
        s++;
    }
    return 0;
}

/* ========================================================================== */
/* About                                                                      */
/* ========================================================================== */
static hs_window_t *about_win;

static void about_render(hs_window_t *w)
{
    if (!w) return;
    void *fb = gfx64_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    extern uint32_t smp_get_cpu_count(void);
    extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
    extern uint64_t pit64_get_ms(void);

    uint64_t total = 0, used = 0, free = 0;
    pmm64_get_stats(&total, &used, &free);
    uint32_t nc = smp_get_cpu_count();
    char line[160];

    int x = w->x + hs_ui_sx(28);
    int y = w->y + hs_ui_sx(36);

    font64_draw_string(fb, W, H, x, y, "Hepu OS", SAPP_FG, hs_ui_sx(26));
    y += hs_ui_sx(36);
    sapp_strcpy(line, "Version ");
    sapp_strcpyn(line + sapp_strlen(line), HEPU_OS_VERSION, 40);
    font64_draw_string(fb, W, H, x, y, line, SAPP_DIM, hs_ui_sx(13));
    y += hs_ui_sx(26);
    font64_draw_string(fb, W, H, x, y, "64-bit SMP kernel / HepuShell desktop", SAPP_DIM, hs_ui_sx(12));
    y += hs_ui_sx(28);

    gfx64_fill_rect(x, y, w->width - hs_ui_sx(56), 1, SAPP_BORDER);
    y += hs_ui_sx(16);

    char tmp[24];
    sapp_strcpy(line, "CPU cores: "); sapp_strcpyn(tmp, "", 2);
    {
        int n = (int)(nc ? nc : 1);
        char b[16]; int i = 0;
        if (n == 0) b[i++] = '0';
        while (n > 0) { b[i++] = (char)('0' + n % 10); n /= 10; }
        char r[16]; int j = 0; while (i > 0) r[j++] = b[--i]; r[j] = 0;
        sapp_strcpy(line + sapp_strlen(line), r);
    }
    font64_draw_string(fb, W, H, x, y, line, SAPP_FG, hs_ui_sx(13));
    y += hs_ui_sx(22);

    sapp_strcpy(line, "Memory: ");
    {
        uint64_t mb = total / 1024ULL / 1024ULL;
        char b[24]; int i = 0;
        if (mb == 0) b[i++] = '0';
        while (mb > 0) { b[i++] = (char)('0' + mb % 10); mb /= 10; }
        char r[24]; int j = 0; while (i > 0) r[j++] = b[--i]; r[j] = 0;
        sapp_strcpy(line + sapp_strlen(line), r);
        sapp_strcpy(line + sapp_strlen(line), " MB");
    }
    font64_draw_string(fb, W, H, x, y, line, SAPP_FG, hs_ui_sx(13));
    y += hs_ui_sx(22);

    sapp_strcpy(line, "Display: ");
    {
        int sw = g_shell.screen_width, sh = g_shell.screen_height;
        char b[24]; int i = 0;
        if (sw == 0) b[i++] = '0';
        while (sw > 0) { b[i++] = (char)('0' + sw % 10); sw /= 10; }
        char r[24]; int j = 0; while (i > 0) r[j++] = b[--i]; r[j] = 0;
        sapp_strcpy(line + sapp_strlen(line), r);
        sapp_strcpy(line + sapp_strlen(line), " x ");
        i = 0;
        if (sh == 0) b[i++] = '0';
        while (sh > 0) { b[i++] = (char)('0' + sh % 10); sh /= 10; }
        j = 0; while (i > 0) r[j++] = b[--i]; r[j] = 0;
        sapp_strcpy(line + sapp_strlen(line), r);
    }
    font64_draw_string(fb, W, H, x, y, line, SAPP_FG, hs_ui_sx(13));
    y += hs_ui_sx(22);

    sapp_strcpy(line, "Uptime: ");
    {
        uint64_t sec = pit64_get_ms() / 1000;
        char b[24]; int i = 0;
        if (sec == 0) b[i++] = '0';
        while (sec > 0) { b[i++] = (char)('0' + sec % 10); sec /= 10; }
        char r[24]; int j = 0; while (i > 0) r[j++] = b[--i]; r[j] = 0;
        sapp_strcpy(line + sapp_strlen(line), r);
        sapp_strcpy(line + sapp_strlen(line), " s");
    }
    font64_draw_string(fb, W, H, x, y, line, SAPP_FG, hs_ui_sx(13));
    y += hs_ui_sx(32);

    font64_draw_string(fb, W, H, x, y,
                       "HepuOS is an experimental self-hosted operating system.",
                       SAPP_DIM, hs_ui_sx(11));
    y += hs_ui_sx(18);
    font64_draw_string(fb, W, H, x, y,
                       "Built with its own kernel, desktop shell and toolchain.",
                       SAPP_DIM, hs_ui_sx(11));
}

/* ========================================================================== */
/* Calculator: fixed-point (2 decimal places) integer arithmetic.             */
/* ========================================================================== */
static hs_window_t *calc_win;
static char calc_entry[24] = "0";
static char calc_expr[64] = "";
static long long calc_acc;
static char calc_op;
static int calc_new_entry = 1;
static int calc_err;
static int calc_btn_n;
static int calc_btn_x[20], calc_btn_y[20], calc_btn_w[20], calc_btn_h[20];
static char calc_btn_label[20][4];

static void calc_reset(void)
{
    sapp_strcpy(calc_entry, "0");
    calc_expr[0] = 0;
    calc_acc = 0;
    calc_op = 0;
    calc_new_entry = 1;
    calc_err = 0;
}

static long long calc_parse_cents(const char *s)
{
    int neg = 0, seen_dot = 0, frac = 0;
    long long whole = 0, cents = 0;
    if (!s || !s[0]) return 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s) {
        if (*s == '.') { seen_dot = 1; s++; continue; }
        if (*s < '0' || *s > '9') { s++; continue; }
        if (!seen_dot) whole = whole * 10 + (*s - '0');
        else if (frac < 2) { cents = cents * 10 + (*s - '0'); frac++; }
        s++;
    }
    if (frac == 1) cents *= 10;
    long long v = whole * 100 + cents;
    return neg ? -v : v;
}

static void calc_format(long long v, char *out)
{
    char tmp[32];
    int i = 0, neg = 0;
    if (v < 0) { neg = 1; v = -v; }
    long long whole = v / 100, frac = v % 100;
    if (whole == 0) tmp[i++] = '0';
    while (whole > 0) { tmp[i++] = (char)('0' + whole % 10); whole /= 10; }
    int j = 0;
    if (neg) out[j++] = '-';
    while (i > 0) out[j++] = tmp[--i];
    if (frac) {
        out[j++] = '.';
        out[j++] = (char)('0' + (frac / 10) % 10);
        if (frac % 10) out[j++] = (char)('0' + frac % 10);
    }
    out[j] = 0;
}

static void calc_set_result(long long v)
{
    calc_format(v, calc_entry);
    calc_new_entry = 1;
}

static void calc_apply(void)
{
    long long b = calc_parse_cents(calc_entry);
    if (!calc_op) { calc_acc = b; return; }
    long long r = calc_acc;
    switch (calc_op) {
        case '+': r = calc_acc + b; break;
        case '-': r = calc_acc - b; break;
        case '*': r = (calc_acc * b) / 100; break;
        case '/':
            if (b == 0) { calc_err = 1; sapp_strcpy(calc_entry, "Error"); return; }
            r = (calc_acc * 100) / b; break;
        default: r = b; break;
    }
    calc_acc = r;
    calc_set_result(r);
}

static void calc_press(const char *label)
{
    if (!label || !label[0]) return;
    char c = label[0];
    if (label[1] == 0 && c >= '0' && c <= '9') {
        if (calc_err) calc_reset();
        if (calc_new_entry) { calc_entry[0] = c; calc_entry[1] = 0; calc_new_entry = 0; }
        else if (sapp_strlen(calc_entry) < 18) {
            int n = sapp_strlen(calc_entry);
            calc_entry[n] = c; calc_entry[n + 1] = 0;
        }
        return;
    }
    if (label[0] == '.' && label[1] == 0) {
        if (calc_new_entry || calc_err) { sapp_strcpy(calc_entry, "0."); calc_new_entry = 0; calc_err = 0; return; }
        if (!sapp_strstr(calc_entry, ".")) {
            int n = sapp_strlen(calc_entry);
            if (n < 18) { calc_entry[n] = '.'; calc_entry[n + 1] = 0; }
        }
        return;
    }
    if ((c == '+' || c == '-' || c == '*' || c == '/') && label[1] == 0) {
        if (calc_err) return;
        if (calc_op && !calc_new_entry) calc_apply();
        else calc_acc = calc_parse_cents(calc_entry);
        calc_op = c;
        sapp_strcpy(calc_expr, calc_entry);
        {
            int n = sapp_strlen(calc_expr);
            calc_expr[n] = c; calc_expr[n + 1] = 0;
        }
        calc_new_entry = 1;
        return;
    }
    if (c == '=' && label[1] == 0) {
        if (calc_err) return;
        calc_apply();
        calc_op = 0;
        calc_expr[0] = 0;
        return;
    }
    if (label[0] == 'C') { calc_reset(); return; }
    if (label[0] == '<') {   /* backspace */
        if (calc_new_entry || calc_err) { calc_reset(); return; }
        int n = sapp_strlen(calc_entry);
        if (n <= 1) sapp_strcpy(calc_entry, "0");
        else calc_entry[n - 1] = 0;
        return;
    }
    if (label[0] == '+' && label[1] == '-') {
        if (calc_err) return;
        if (calc_entry[0] == '-') {
            int n = sapp_strlen(calc_entry);
            for (int i = 0; i < n; i++) calc_entry[i] = calc_entry[i + 1];
        } else if (sapp_strlen(calc_entry) < 18) {
            int n = sapp_strlen(calc_entry);
            for (int i = n + 1; i > 0; i--) calc_entry[i] = calc_entry[i - 1];
            calc_entry[0] = '-';
        }
        return;
    }
}

static void calc_render(hs_window_t *w)
{
    if (!w) return;
    void *fb = gfx64_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    int x = w->x + hs_ui_sx(12), y = w->y + hs_ui_sx(30);
    int iw = w->width - hs_ui_sx(24), ih = w->height - hs_ui_sx(30) - hs_ui_sx(12);

    /* display */
    gfx64_fill_rounded_rect(x, y, iw, hs_ui_sx(86), hs_ui_sx(8), SAPP_BG);
    int tx = x + hs_ui_sx(12);
    font64_draw_string(fb, W, H, tx, y + hs_ui_sx(10),
                       calc_expr[0] ? calc_expr : " ", SAPP_DIM, hs_ui_sx(12));
    char shown[24];
    sapp_strcpyn(shown, calc_entry, sizeof(shown));
    int tw = font64_get_string_width(shown, hs_ui_sx(28));
    font64_draw_string(fb, W, H, x + iw - tw - hs_ui_sx(12),
                       y + hs_ui_sx(38), shown, calc_err ? 0xE05A4E : SAPP_FG, hs_ui_sx(28));

    /* buttons */
    static const char *labels[20] = {
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "0", ".", "=", "+",
        "C", "<", "+-", ""
    };
    int top = y + hs_ui_sx(98);
    int bh = hs_ui_sx(50), gap = hs_ui_sx(6);
    int cols = 4, rows = 5;
    int bw = (iw - gap * (cols - 1)) / cols;
    calc_btn_n = 0;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            const char *lab = labels[r * cols + c];
            if (!lab[0]) continue;
            int bx = x + c * (bw + gap);
            int by = top + r * (bh + gap);
            int idx = calc_btn_n++;
            calc_btn_x[idx] = bx; calc_btn_y[idx] = by;
            calc_btn_w[idx] = bw; calc_btn_h[idx] = bh;
            sapp_strcpyn(calc_btn_label[idx], lab, 4);
            uint32_t fill = SAPP_BG;
            uint32_t fg = SAPP_FG;
            if (lab[0] == '=' || lab[0] == '+' || lab[0] == '-' ||
                lab[0] == '*' || lab[0] == '/') { fill = SAPP_ACCENT; fg = 0xFFFFFF; }
            else if (lab[0] == 'C' || lab[0] == '<' || (lab[0] == '+' && lab[1] == '-')) {
                fill = SAPP_BORDER; fg = SAPP_FG;
            }
            gfx64_fill_rounded_rect(bx, by, bw, bh, hs_ui_sx(8), fill);
            int lw = font64_get_string_width(lab, hs_ui_sx(17));
            font64_draw_string(fb, W, H, bx + (bw - lw) / 2,
                               by + (bh - hs_ui_sx(17)) / 2, lab, fg, hs_ui_sx(17));
        }
    }
}

static hs_window_t *calc_create(void)
{
    if (calc_win && calc_win->visible) { hs_window_focus(calc_win); return calc_win; }
    if (!calc_win) {
        calc_win = hs_window_create(HS_WINDOW_FLOATING, "Calculator", -1, -1,
                                    hs_ui_sx(340), hs_ui_sy(440));
        if (calc_win) calc_win->render = calc_render;
    }
    if (calc_win) {
        calc_reset();
        hs_window_show(calc_win);
        hs_window_focus(calc_win);
    }
    return calc_win;
}

/* ========================================================================== */
/* Notes: small UTF-8 text buffer persisted to /notes.txt.                     */
/* ========================================================================== */
static hs_window_t *notes_win;
static char notes_buf[4096];
static int notes_len;
static int notes_cur;
static int notes_scroll;
static int notes_dirty;
static int notes_loaded;
static char notes_status[80];
static int notes_btn_save_x, notes_btn_save_y, notes_btn_clear_x;
static int notes_btn_w, notes_btn_h;

static void notes_load(void)
{
    int n = ext2_64_read_file("/notes.txt", (uint8_t *)notes_buf, sizeof(notes_buf) - 1);
    if (n > 0) {
        notes_len = n;
        notes_buf[n] = 0;
        notes_status[0] = 0;
    } else {
        const char *welcome =
            "HepuOS Notes\n\n"
            "Ctrl+S  Save to /notes.txt\n"
            "F2      Clear buffer\n"
            "Arrows  Move cursor\n\n"
            "This buffer survives reboot after Save.\n";
        sapp_strcpyn(notes_buf, welcome, sizeof(notes_buf));
        notes_len = sapp_strlen(notes_buf);
        sapp_strcpy(notes_status, "New buffer");
    }
    notes_cur = notes_len;
    notes_loaded = 1;
    notes_dirty = 0;
}

static void notes_save(void)
{
    extern int vga_printf(const char *fmt, ...);
    int crc = ext2_64_create_file("/notes.txt");
    int rc = ext2_64_write_file("/notes.txt", (const uint8_t *)notes_buf, (uint32_t)notes_len);
    if (rc == notes_len) {
        sapp_strcpy(notes_status, "Saved /notes.txt");
        notes_dirty = 0;
        vga_printf("[NOTES] saved /notes.txt len=%d create=%d\n", notes_len, crc);
    } else {
        sapp_strcpy(notes_status, "Save failed");
        vga_printf("[NOTES] save FAILED create=%d write=%d len=%d\n", crc, rc, notes_len);
    }
}

static int notes_line_start(int pos)
{
    if (pos < 0) pos = 0;
    if (pos > notes_len) pos = notes_len;
    while (pos > 0 && notes_buf[pos - 1] != '\n') pos--;
    return pos;
}

static int notes_line_end(int start)
{
    int p = start;
    while (p < notes_len && notes_buf[p] != '\n') p++;
    return p;
}

static int notes_line_of(int pos)
{
    int line = 0;
    for (int i = 0; i < pos && i < notes_len; i++) if (notes_buf[i] == '\n') line++;
    return line;
}

static void notes_clamp_scroll(int visible)
{
    int total = 1;
    for (int i = 0; i < notes_len; i++) if (notes_buf[i] == '\n') total++;
    int cur = notes_line_of(notes_cur);
    if (cur < notes_scroll) notes_scroll = cur;
    if (cur >= notes_scroll + visible) notes_scroll = cur - visible + 1;
    int maxs = total - visible;
    if (maxs < 0) maxs = 0;
    if (notes_scroll > maxs) notes_scroll = maxs;
    if (notes_scroll < 0) notes_scroll = 0;
}

static void notes_insert(const char *s, int n)
{
    if (!s || n <= 0) return;
    if (notes_len + n >= (int)sizeof(notes_buf) - 1) return;
    for (int i = notes_len; i >= notes_cur; i--) notes_buf[i + n] = notes_buf[i];
    for (int i = 0; i < n; i++) notes_buf[notes_cur + i] = s[i];
    notes_len += n;
    notes_cur += n;
    notes_dirty = 1;
    notes_status[0] = 0;
}

static void notes_erase_before(int n)
{
    if (notes_cur <= 0 || n <= 0) return;
    if (n > notes_cur) n = notes_cur;
    for (int i = notes_cur; i <= notes_len; i++) notes_buf[i - n] = notes_buf[i];
    notes_len -= n;
    notes_cur -= n;
    if (notes_cur < 0) notes_cur = 0;
    notes_dirty = 1;
    notes_status[0] = 0;
}

static void notes_move_vertical(int dir, int visible)
{
    int start = notes_line_start(notes_cur);
    int col = notes_cur - start;
    if (dir < 0) {
        if (start <= 0) { notes_cur = 0; return; }
        int prev_start = notes_line_start(start - 1);
        int prev_end = notes_line_end(prev_start);
        notes_cur = prev_start + (col < (prev_end - prev_start) ? col : (prev_end - prev_start));
    } else {
        int end = notes_line_end(start);
        if (end >= notes_len) return;
        int next_start = end + 1;
        int next_end = notes_line_end(next_start);
        notes_cur = next_start + (col < (next_end - next_start) ? col : (next_end - next_start));
    }
    notes_clamp_scroll(visible);
}

static int notes_text_width(const char *s, int n, uint16_t size)
{
    char tmp[512];
    int cap = n < (int)sizeof(tmp) - 1 ? n : (int)sizeof(tmp) - 1;
    for (int i = 0; i < cap; i++) tmp[i] = s[i];
    tmp[cap] = 0;
    return font64_get_string_width(tmp, size);
}

static void notes_render(hs_window_t *w)
{
    if (!w) return;
    void *fb = gfx64_get_framebuffer();
    int W = g_shell.screen_width, H = g_shell.screen_height;
    int x = w->x + hs_ui_sx(14);
    int top = w->y + hs_ui_sx(34);
    int bottom = w->y + w->height - hs_ui_sx(30);
    int maxw = w->width - hs_ui_sx(28);
    uint16_t fs = (uint16_t)hs_ui_sx(13);
    int lh = hs_ui_sx(18);

    font64_draw_string(fb, W, H, x, w->y + hs_ui_sx(10),
                       "Notes  /notes.txt", SAPP_DIM, hs_ui_sx(12));

    int visible = (bottom - top) / lh;
    if (visible < 1) visible = 1;
    notes_clamp_scroll(visible);

    int line = 0, start = 0;
    int cy = top;
    int cur_line = notes_line_of(notes_cur);
    int cur_start = notes_line_start(notes_cur);
    for (int i = 0; i <= notes_len && cy < bottom; i++) {
        if (i == notes_len || notes_buf[i] == '\n') {
            if (line >= notes_scroll) {
                int n = i - start;
                int draw_n = n;
                while (draw_n > 0 && notes_text_width(notes_buf + start, draw_n, fs) > maxw) draw_n--;
                char tmp[512];
                int cap = draw_n < (int)sizeof(tmp) - 1 ? draw_n : (int)sizeof(tmp) - 1;
                for (int k = 0; k < cap; k++) tmp[k] = notes_buf[start + k];
                tmp[cap] = 0;
                font64_draw_string(fb, W, H, x, cy, tmp, SAPP_FG, fs);
                if (line == cur_line) {
                    int off = notes_cur - cur_start;
                    int cw = notes_text_width(notes_buf + cur_start, off, fs);
                    int cx = x + cw;
                    if (cx > x + maxw) cx = x + maxw;
                    gfx64_fill_rect(cx, cy, 1, lh - 2, SAPP_ACCENT);
                }
            }
            line++;
            start = i + 1;
            cy += lh;
        }
    }

    gfx64_fill_rect(x, bottom, w->width - hs_ui_sx(28), 1, SAPP_BORDER);
    char st[96];
    sapp_strcpy(st, notes_status[0] ? notes_status : "Ctrl+S Save   F2 Clear");
    if (notes_dirty) sapp_strcpy(st + sapp_strlen(st), "   [modified]");

    /* Bottom-bar buttons: mouse users shouldn't need to know Ctrl+S. */
    notes_btn_w = hs_ui_sx(58);
    notes_btn_h = hs_ui_sx(20);
    notes_btn_save_y = bottom + hs_ui_sx(4);
    notes_btn_clear_x = w->x + w->width - hs_ui_sx(14) - notes_btn_w;
    notes_btn_save_x = notes_btn_clear_x - hs_ui_sx(8) - notes_btn_w;
    gfx64_fill_rounded_rect(notes_btn_save_x, notes_btn_save_y, notes_btn_w, notes_btn_h,
                            hs_ui_sx(5), SAPP_ACCENT);
    gfx64_fill_rounded_rect(notes_btn_clear_x, notes_btn_save_y, notes_btn_w, notes_btn_h,
                            hs_ui_sx(5), SAPP_BORDER);
    int sw = font64_get_string_width("Save", hs_ui_sx(11));
    int cw2 = font64_get_string_width("Clear", hs_ui_sx(11));
    font64_draw_string(fb, W, H, notes_btn_save_x + (notes_btn_w - sw) / 2,
                       notes_btn_save_y + hs_ui_sx(4), "Save", 0xFFFFFF, hs_ui_sx(11));
    font64_draw_string(fb, W, H, notes_btn_clear_x + (notes_btn_w - cw2) / 2,
                       notes_btn_save_y + hs_ui_sx(4), "Clear", SAPP_FG, hs_ui_sx(11));
    font64_draw_string(fb, W, H, x, notes_btn_save_y + hs_ui_sx(4), st, SAPP_DIM, hs_ui_sx(11));
}

static hs_window_t *notes_create(void)
{
    if (notes_win && notes_win->visible) { hs_window_focus(notes_win); return notes_win; }
    if (!notes_win) {
        notes_win = hs_window_create(HS_WINDOW_FLOATING, "Notes", -1, -1,
                                     hs_ui_sx(560), hs_ui_sy(460));
        if (notes_win) notes_win->render = notes_render;
    }
    if (notes_win) {
        if (!notes_loaded) notes_load();
        hs_window_show(notes_win);
        hs_window_focus(notes_win);
    }
    return notes_win;
}

/* ========================================================================== */
/* Public dispatch                                                             */
/* ========================================================================== */
int hs_simple_apps_create(int app)
{
    if (app == HS_APP_CALCULATOR) { calc_create(); return 1; }
    if (app == HS_APP_NOTES) { notes_create(); return 1; }
    if (app == HS_APP_ABOUT) {
        if (about_win && about_win->visible) { hs_window_focus(about_win); return 1; }
        if (!about_win) {
            about_win = hs_window_create(HS_WINDOW_FLOATING, "About", -1, -1,
                                         hs_ui_sx(620), hs_ui_sy(440));
            if (about_win) about_win->render = about_render;
        }
        if (about_win) { hs_window_show(about_win); hs_window_focus(about_win); }
        return 1;
    }
    return 0;
}

int hs_simple_apps_click(int x, int y)
{
    if (notes_win && notes_win->visible && hs_window_get_focused() == notes_win) {
        if (y >= notes_btn_save_y && y <= notes_btn_save_y + notes_btn_h) {
            if (x >= notes_btn_save_x && x <= notes_btn_save_x + notes_btn_w) {
                notes_save();
                hpdesk_mark_dirty();
                return 1;
            }
            if (x >= notes_btn_clear_x && x <= notes_btn_clear_x + notes_btn_w) {
                notes_len = 0;
                notes_buf[0] = 0;
                notes_cur = 0;
                notes_dirty = 1;
                sapp_strcpy(notes_status, "Cleared");
                hpdesk_mark_dirty();
                return 1;
            }
        }
    }
    if (!calc_win || !calc_win->visible || hs_window_get_focused() != calc_win) return 0;
    for (int i = 0; i < calc_btn_n; i++) {
        if (x >= calc_btn_x[i] && x <= calc_btn_x[i] + calc_btn_w[i] &&
            y >= calc_btn_y[i] && y <= calc_btn_y[i] + calc_btn_h[i]) {
            calc_press(calc_btn_label[i]);
            hpdesk_mark_dirty();
            return 1;
        }
    }
    return 0;
}

int hs_simple_apps_handle_key(int key)
{
    hs_window_t *foc = hs_window_get_focused();
    if (!foc || !foc->visible) return 0;

    if (foc == calc_win) {
        if (key >= '0' && key <= '9') { char b[2] = {(char)key, 0}; calc_press(b); }
        else if (key == '.' || key == '+' || key == '-' || key == '*' || key == '/') {
            char b[2] = {(char)key, 0}; calc_press(b);
        }
        else if (key == 13 || key == 10 || key == '=') calc_press("=");
        else if (key == 27 || key == 'c' || key == 'C') calc_press("C");
        else if (key == 0x0E || key == '\b') calc_press("<");
        else return 1;
        hpdesk_mark_dirty();
        return 1;
    }

    if (foc == notes_win) {
        if (key == 0x13) { notes_save(); hpdesk_mark_dirty(); return 1; }
        if (key == 0x3C) { notes_len = 0; notes_buf[0] = 0; notes_cur = 0; notes_dirty = 1; sapp_strcpy(notes_status, "Cleared"); hpdesk_mark_dirty(); return 1; }
        if (key == 13 || key == 10) { notes_insert("\n", 1); hpdesk_mark_dirty(); return 1; }
        if (key == 0x0E || key == 8) { notes_erase_before(1); hpdesk_mark_dirty(); return 1; }
        if (key == KEY_EXT_LEFT) { if (notes_cur > 0) notes_cur--; hpdesk_mark_dirty(); return 1; }
        if (key == KEY_EXT_RIGHT) { if (notes_cur < notes_len) notes_cur++; hpdesk_mark_dirty(); return 1; }
        if (key == KEY_EXT_UP) { notes_move_vertical(-1, 20); hpdesk_mark_dirty(); return 1; }
        if (key == KEY_EXT_DOWN) { notes_move_vertical(1, 20); hpdesk_mark_dirty(); return 1; }
        if (key >= 32 && key < 127) {
            char b[2] = {(char)key, 0};
            notes_insert(b, 1);
            hpdesk_mark_dirty();
            return 1;
        }
        return 1;
    }
    return 0;
}

int hs_simple_apps_text_focus(void)
{
    return notes_win && notes_win->visible && hs_window_get_focused() == notes_win;
}

int hs_simple_apps_text_insert_utf8(const char *s)
{
    if (!hs_simple_apps_text_focus() || !s) return 0;
    notes_insert(s, sapp_strlen(s));
    hpdesk_mark_dirty();
    return 1;
}

int hs_simple_apps_text_backspace_utf8(void)
{
    if (!hs_simple_apps_text_focus()) return 0;
    int n = 1;
    if (notes_cur > 0) {
        int p = notes_cur - 1;
        while (p > 0 && ((unsigned char)notes_buf[p] & 0xC0) == 0x80) p--;
        n = notes_cur - p;
    }
    notes_erase_before(n);
    hpdesk_mark_dirty();
    return 1;
}

int hs_simple_apps_text_caret(int *x, int *y, int *h)
{
    if (!hs_simple_apps_text_focus()) return 0;
    uint16_t fs = (uint16_t)hs_ui_sx(13);
    int lh = hs_ui_sx(18);
    int start = notes_line_start(notes_cur);
    int line = notes_line_of(notes_cur);
    int off = notes_cur - start;
    int cw = notes_text_width(notes_buf + start, off, fs);
    if (x) *x = notes_win->x + hs_ui_sx(14) + cw;
    if (y) *y = notes_win->y + hs_ui_sx(34) + (line - notes_scroll) * lh;
    if (h) *h = lh;
    return 1;
}
