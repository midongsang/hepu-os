/* ============================================================================
 * HepuOS P1-3 — calculator_gui：hpdesk Calculator 对齐
 * 5×4 20 键（含 . < +-），内部以“分”为单位的定点整数运算（两位小数）。
 * 鼠标点击或键盘数字/运算符/./Enter/C/Backspace/N(正负号)/ESC 操作。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 340
#define WIN_H 440
#define PAD   12
#define GAP   8
#define FOOT_H 20
#define ENTRY_MAX 12
#define KEY_ROWS 5
#define KEY_COLS 4
#define KEY_N (KEY_ROWS * KEY_COLS)

static long long g_acc;
static char g_entry[24] = "0";
static char g_expr[64];
static char g_op;
static int g_new_entry = 1;
static int g_err; /* 0=none 1=divide by zero 2=overflow */
static int g_prev_buttons;

static const char *g_keys[KEY_N] = {
    "7", "8", "9", "/",
    "4", "5", "6", "*",
    "1", "2", "3", "-",
    "0", ".", "=", "+",
    "C", "<", "+-", ""
};

static void copy_str(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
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

static void fmt_cents(long long v, char *out)
{
    char tmp[32];
    int i = 0, j = 0, neg = 0;
    if (v < 0) { neg = 1; v = -v; }
    long long whole = v / 100, frac = v % 100;
    if (whole == 0) tmp[i++] = '0';
    while (whole > 0) { tmp[i++] = (char)('0' + whole % 10); whole /= 10; }
    if (neg) out[j++] = '-';
    while (i > 0) out[j++] = tmp[--i];
    if (frac) {
        out[j++] = '.';
        out[j++] = (char)('0' + (frac / 10) % 10);
        if (frac % 10) out[j++] = (char)('0' + frac % 10);
    }
    out[j] = 0;
}

static void reset_calc(void)
{
    g_acc = 0;
    copy_str(g_entry, sizeof(g_entry), "0");
    g_expr[0] = 0;
    g_op = 0;
    g_new_entry = 1;
    g_err = 0;
}

static void set_result(long long v)
{
    fmt_cents(v, g_entry);
    g_new_entry = 1;
}

static int apply_pending(void)
{
    long long b = calc_parse_cents(g_entry);
    if (!g_op) { g_acc = b; return 0; }
    long long r = g_acc;
    switch (g_op) {
    case '+':
        r = g_acc + b;
        if (r > 900000000000000000LL || r < -900000000000000000LL) {
            g_err = 2;
            copy_str(g_entry, sizeof(g_entry), "Error");
            printf("[CALC-GUI] ERROR overflow op=+ acc=%lld b=%lld\n", g_acc, b);
            return -1;
        }
        break;
    case '-':
        r = g_acc - b;
        if (r > 900000000000000000LL || r < -900000000000000000LL) {
            g_err = 2;
            copy_str(g_entry, sizeof(g_entry), "Error");
            printf("[CALC-GUI] ERROR overflow op=- acc=%lld b=%lld\n", g_acc, b);
            return -1;
        }
        break;
    case '*': {
        /* 分定点乘法：(acc*b)/100，拆成 q*b + (rem*b)/100 避免 64 位溢出。 */
        long long q = g_acc / 100, rem = g_acc % 100;
        long long lim = 4000000000000000000LL;
        unsigned long long aq = q < 0 ? (unsigned long long)(-q) : (unsigned long long)q;
        unsigned long long ab = b < 0 ? (unsigned long long)(-b) : (unsigned long long)b;
        int bad = 0;
        if (aq != 0 && ab != 0 && aq > (unsigned long long)lim / ab) bad = 1;
        if (bad) {
            g_err = 2;
            copy_str(g_entry, sizeof(g_entry), "Error");
            printf("[CALC-GUI] ERROR overflow op=* acc=%lld b=%lld\n", g_acc, b);
            return -1;
        }
        long long p = q * b + (rem * b) / 100;
        if (p > 900000000000000000LL || p < -900000000000000000LL) {
            g_err = 2;
            copy_str(g_entry, sizeof(g_entry), "Error");
            printf("[CALC-GUI] ERROR overflow op=* acc=%lld b=%lld\n", g_acc, b);
            return -1;
        }
        r = p;
        break;
    }
    case '/':
        if (b == 0) {
            g_err = 1;
            copy_str(g_entry, sizeof(g_entry), "Error");
            printf("[CALC-GUI] ERROR divide by zero\n");
            return -1;
        } else {
            /* (acc*100)/b = (acc/b)*100 + ((acc%b)*100)/b，避免 acc*100 溢出。 */
            long long q = g_acc / b, rem = g_acc % b;
            if (q > 9000000000000000LL || q < -9000000000000000LL) {
                g_err = 2;
                copy_str(g_entry, sizeof(g_entry), "Error");
                printf("[CALC-GUI] ERROR overflow op=/ acc=%lld b=%lld\n", g_acc, b);
                return -1;
            }
            long long p = q * 100 + (rem * 100) / b;
            if (p > 900000000000000000LL || p < -900000000000000000LL) {
                g_err = 2;
                copy_str(g_entry, sizeof(g_entry), "Error");
                printf("[CALC-GUI] ERROR overflow op=/ acc=%lld b=%lld\n", g_acc, b);
                return -1;
            }
            r = p;
        }
        break;
    default: r = b; break;
    }
    g_acc = r;
    set_result(r);
    return 0;
}

static void press_digit(int digit)
{
    if (g_err) reset_calc();
    if (g_new_entry) {
        g_entry[0] = (char)('0' + digit);
        g_entry[1] = 0;
        g_new_entry = 0;
    } else {
        int n = (int)strlen(g_entry);
        if (n < ENTRY_MAX) {
            g_entry[n] = (char)('0' + digit);
            g_entry[n + 1] = 0;
        }
    }
    printf("[CALC-GUI] INPUT digit=%d entry=%s\n", digit, g_entry);
}

static void press_dot(void)
{
    if (g_err) reset_calc();
    if (g_new_entry) {
        copy_str(g_entry, sizeof(g_entry), "0.");
        g_new_entry = 0;
        printf("[CALC-GUI] INPUT dot entry=%s\n", g_entry);
        return;
    }
    int has_dot = 0;
    for (int i = 0; g_entry[i]; i++) if (g_entry[i] == '.') has_dot = 1;
    int n = (int)strlen(g_entry);
    if (!has_dot && n < ENTRY_MAX) {
        g_entry[n] = '.';
        g_entry[n + 1] = 0;
    }
    printf("[CALC-GUI] INPUT dot entry=%s\n", g_entry);
}

static void press_op(char op)
{
    if (g_err) return;
    if (g_op && !g_new_entry) {
        if (apply_pending() != 0) return;
    } else if (!g_op) {
        g_acc = calc_parse_cents(g_entry);
    }
    g_op = op;
    copy_str(g_expr, sizeof(g_expr), g_entry);
    int n = (int)strlen(g_expr);
    if (n < (int)sizeof(g_expr) - 2) {
        g_expr[n] = op;
        g_expr[n + 1] = 0;
    }
    g_new_entry = 1;
    printf("[CALC-GUI] OP %c acc=%lld expr=%s\n", op, g_acc, g_expr);
}

static void press_equals(void)
{
    if (g_err) return;
    if (!g_op) {
        g_acc = calc_parse_cents(g_entry);
        fmt_cents(g_acc, g_entry);
        g_new_entry = 1;
        g_expr[0] = 0;
        printf("[CALC-GUI] RESULT %s\n", g_entry);
        g_acc = calc_parse_cents(g_entry);
        return;
    }
    long long left = g_acc;
    char op = g_op;
    long long b = calc_parse_cents(g_entry);
    if (apply_pending() != 0) {
        g_expr[0] = 0;
        g_op = 0;
        return;
    }
    char lb[32], bb[32], rb[32];
    fmt_cents(left, lb);
    fmt_cents(b, bb);
    fmt_cents(g_acc, rb);
    printf("[CALC-GUI] EXPR %s %c %s = %s\n", lb, op, bb, rb);
    g_op = 0;
    g_expr[0] = 0;
}

static void press_clear(void)
{
    reset_calc();
    printf("[CALC-GUI] CLEAR\n");
}

static void press_backspace(void)
{
    if (g_new_entry || g_err) {
        reset_calc();
        printf("[CALC-GUI] BACKSPACE reset entry=%s\n", g_entry);
        return;
    }
    int n = (int)strlen(g_entry);
    if (n <= 1) copy_str(g_entry, sizeof(g_entry), "0");
    else g_entry[n - 1] = 0;
    printf("[CALC-GUI] BACKSPACE entry=%s\n", g_entry);
}

static void press_sign(void)
{
    if (g_err) return;
    int n = (int)strlen(g_entry);
    if (n == 1 && g_entry[0] == '0') return;
    if (g_entry[0] == '-') {
        for (int i = 0; i < n; i++) g_entry[i] = g_entry[i + 1];
    } else if (n < ENTRY_MAX) {
        for (int i = n + 1; i > 0; i--) g_entry[i] = g_entry[i - 1];
        g_entry[0] = '-';
    }
    printf("[CALC-GUI] SIGN entry=%s\n", g_entry);
}

static void press_key_label(int idx)
{
    if (idx < 0 || idx >= KEY_N) return;
    const char *label = g_keys[idx];
    if (!label || !label[0]) return;
    if (label[0] >= '0' && label[0] <= '9' && label[1] == 0) {
        press_digit(label[0] - '0');
    } else if (label[0] == '.' && label[1] == 0) {
        press_dot();
    } else if (label[0] == 'C' && label[1] == 0) {
        press_clear();
    } else if (label[0] == '<' && label[1] == 0) {
        press_backspace();
    } else if (label[0] == '+' && label[1] == '-' && label[2] == 0) {
        press_sign();
    } else if (label[1] == 0 &&
               (label[0] == '+' || label[0] == '-' || label[0] == '*' || label[0] == '/')) {
        press_op(label[0]);
    } else if (label[0] == '=' && label[1] == 0) {
        press_equals();
    }
}

static int op_is_accent(const char *k)
{
    if (!k || !k[0]) return 0;
    if (k[1] == 0 && (k[0] == '=' || k[0] == '+' || k[0] == '-' || k[0] == '*' || k[0] == '/'))
        return 1;
    return 0;
}

static int op_is_soft(const char *k)
{
    if (!k || !k[0]) return 0;
    return k[0] == 'C' || k[0] == '<' || (k[0] == '+' && k[1] == '-' && k[2] == 0);
}

static void calc_layout(hdesk_t *d, int *disp_y, int *disp_h, int *grid_y, int *grid_h)
{
    int h = d->surf.h;
    int dy = 8;
    int dh = h < 340 ? 42 : 76;
    int gy = dy + dh + 8;
    int avail = h - gy - FOOT_H - 2;
    int minh = GAP * (KEY_ROWS - 1) + KEY_ROWS * 12;
    if (avail < minh) avail = minh;
    if (disp_y) *disp_y = dy;
    if (disp_h) *disp_h = dh;
    if (grid_y) *grid_y = gy;
    if (grid_h) *grid_h = avail;
}

static void rect_for_button(hdesk_t *d, int idx, int *rx, int *ry, int *rw, int *rh)
{
    int w = d->surf.w;
    int grid_y, grid_h;
    calc_layout(d, NULL, NULL, &grid_y, &grid_h);
    int bw = (w - PAD * 2 - GAP * (KEY_COLS - 1)) / KEY_COLS;
    if (bw < 20) bw = 20;
    int bh = (grid_h - GAP * (KEY_ROWS - 1)) / KEY_ROWS;
    if (bh < 12) bh = 12;
    int col = idx % KEY_COLS, row = idx / KEY_COLS;
    *rx = PAD + col * (bw + GAP);
    *ry = grid_y + row * (bh + GAP);
    *rw = bw;
    *rh = bh;
}

static void draw_ui(hdesk_t *d)
{
    int ww = d->surf.w, wh = d->surf.h;
    hdesk_fill_rect(d, 0, 0, ww, wh, HUI_COLOR_WINDOW);

    int disp_y, disp_h;
    calc_layout(d, &disp_y, &disp_h, NULL, NULL);
    int dx = PAD, dw = ww - PAD * 2;
    hdesk_fill_rect(d, dx, disp_y, dw, disp_h, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, dx, disp_y, dw, disp_h, 2, HUI_COLOR_BORDER);

    /* 顶部表达式行（hpdesk：小号 dim 文本）。 */
    const char *ex = g_expr[0] ? g_expr : " ";
    hdesk_draw_text(d, dx + 10, disp_y + (disp_h < 60 ? 4 : 8), ex, 1, HUI_COLOR_MUTED);

    /* 结果右对齐；Error 用错误色。 */
    char disp[24];
    if (g_err) copy_str(disp, sizeof(disp), "Error");
    else copy_str(disp, sizeof(disp), g_entry);
    int px = disp_h < 60 ? 18 : 26;
    int tw = hui_text_width(disp, px);
    if (tw > dw - 20) {
        px = 14;
        tw = hui_text_width(disp, px);
    }
    int tx = dx + dw - 12 - tw;
    if (tx < dx + 8) tx = dx + 8;
    int ty = disp_y + disp_h - px - (disp_h < 60 ? 3 : 10);
    if (ty < disp_y + (disp_h < 60 ? 12 : 24)) ty = disp_y + (disp_h < 60 ? 12 : 24);
    hui_draw_text_px(&d->surf, tx, ty, disp, px,
                     g_err ? HUI_COLOR_ERR : HUI_COLOR_TEXT);

    for (int i = 0; i < KEY_N; i++) {
        const char *k = g_keys[i];
        if (!k[0]) continue;
        int rx, ry, rw, rh;
        rect_for_button(d, i, &rx, &ry, &rw, &rh);
        uint32_t bg, fg;
        if (op_is_accent(k)) {
            bg = HUI_COLOR_ACCENT;
            fg = hui_color_on_accent(HUI_COLOR_ACCENT);
        } else if (op_is_soft(k)) {
            bg = HUI_COLOR_BORDER;
            fg = HUI_COLOR_TEXT;
        } else {
            bg = HUI_COLOR_BTN;
            fg = HUI_COLOR_TEXT;
        }
        hdesk_fill_rect(d, rx, ry, rw, rh, bg);
        hdesk_draw_frame(d, rx, ry, rw, rh, 2,
                         op_is_accent(k) ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        int fs = rh < 34 ? 2 : 3;
        int glyph_h = fs == 2 ? 14 : 21;
        int gy = ry + (rh - glyph_h) / 2;
        hui_draw_text_center(&d->surf, rx, gy, rw, k, fs, fg);
        /* +/- 符号在 3 倍字号下宽度足够；< 退格标签保持原样。 */
    }
    /* 300px 最小规格下长提示会裁掉右侧；340px 默认规格仍保留完整提示。 */
    const char *foot = ww < 320 ? "N +/-  ESC EXIT" : "MOUSE OR KEYBOARD   N +/-   ESC TO EXIT";
    hdesk_draw_text(d, PAD, wh - 14, foot, 1, HUI_COLOR_MUTED);
}

static int handle_key_code(int code, int *quit)
{
    if (code == 27 || code == 'q' || code == 'Q') { *quit = 1; return 1; }
    if (code >= '0' && code <= '9') { press_digit(code - '0'); return 1; }
    if (code == '.') { press_dot(); return 1; }
    if (code == '+' || code == '-' || code == '*' || code == '/') {
        press_op((char)code);
        return 1;
    }
    if (code == '=' || code == '\r' || code == '\n' || code == 0x1C) {
        press_equals(); return 1;
    }
    if (code == 'c' || code == 'C') { press_clear(); return 1; }
    if (code == 8 || code == 127 || code == 0x98) { press_backspace(); return 1; }
    if (code == 'n' || code == 'N') { press_sign(); return 1; }
    return 0;
}

int main(void)
{
    printf("[CALC-GUI] start pid=%d\n", getpid());
    reset_calc();
    hui_theme_load();
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "CALCULATOR") != 0) {
        printf("[CALC-GUI] FAIL connect\n");
        return 1;
    }
    hdesk_set_resizable(&d, 1);
    draw_ui(&d);
    if (hdesk_commit(&d) != 0) printf("[CALC-GUI] WARN commit failed\n");
    printf("[CALC-GUI] READY pid=%d win=%d shm=%d keys=%d cents=fixed2\n",
           getpid(), d.win_id, d.shm_id, KEY_N);

    int quit = 0;
    int ticks = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            int changed = 0;
            if (kind == HDESK_EV_KEY) {
                changed = handle_key_code(code, &quit);
            } else if (kind == HDESK_EV_RESIZE) {
                printf("[CALC-GUI] resize %dx%d reflow\n", d.surf.w, d.surf.h);
                changed = 1;
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(g_prev_buttons & 1);
                g_prev_buttons = buttons;
                if (pressed) {
                    for (int i = 0; i < KEY_N; i++) {
                        if (!g_keys[i][0]) continue;
                        int rx, ry, rw, rh;
                        rect_for_button(&d, i, &rx, &ry, &rw, &rh);
                        if (hdesk_hit(x, y, rx, ry, rw, rh)) {
                            press_key_label(i);
                            changed = 1;
                            break;
                        }
                    }
                }
            }
            if (quit) break;
            if (changed) {
                draw_ui(&d);
                hdesk_commit(&d);
            }
        }
        ticks++;
        if ((ticks % 32) == 0 && hui_theme_poll()) {
            draw_ui(&d);
            hdesk_commit(&d);
        }
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[CALC-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}
