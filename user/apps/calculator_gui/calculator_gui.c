/* ============================================================================
 * HepuOS K1 — calculator_gui：从内核 app 迁出的 64 位用户态计算器
 *
 * 独立 PID 进程，不调用 SYS_FB_xxx / SYS_INPUT_POLL；只依赖 libhepuui 的
 * 窗口协议。鼠标点击按钮、键盘数字/运算符/Enter/C/Backspace/ESC 均可操作。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 360
#define WIN_H 400
#define PAD   12
#define GAP   8
#define GRID_Y 78
#define FOOT_H 20

static int g_acc;
static int g_left;
static int g_cur;
static int g_entering;
static int g_has_op;
static char g_op;
static int g_err;
static int g_prev_buttons;
static char g_expr[80];

static const char *g_keys[16] = {
    "7", "8", "9", "/",
    "4", "5", "6", "*",
    "1", "2", "3", "-",
    "0", "C", "=", "+"
};

static void fmt_int(int v, char *out)
{
    char tmp[16];
    int n = 0;
    unsigned int u;
    if (v < 0) { *out++ = '-'; u = (unsigned int)(-(v + 1)) + 1u; }
    else u = (unsigned int)v;
    if (u == 0) tmp[n++] = '0';
    while (u > 0) { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0) *out++ = tmp[--n];
    *out = 0;
}

static int apply_op(int a, int b, char op, int *ok)
{
    *ok = 1;
    switch (op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/':
        if (b == 0) { *ok = 0; return 0; }
        return a / b;
    default: return b;
    }
}

static int current_value(void)
{
    return g_entering ? g_cur : g_acc;
}

static void reset_calc(void)
{
    g_acc = 0; g_left = 0; g_cur = 0;
    g_entering = 0; g_has_op = 0; g_op = 0; g_err = 0;
}

static void display_str(char *out)
{
    if (g_err) { strcpy(out, "ERROR"); return; }
    int v = g_entering ? g_cur : g_acc;
    fmt_int(v, out);
}

static void press_digit(int digit)
{
    if (g_err) reset_calc();
    if (!g_entering) { g_cur = digit; g_entering = 1; }
    else if (g_cur < 100000000 && g_cur > -100000000) {
        g_cur = g_cur * 10 + digit;
    }
    printf("[CALC-GUI] INPUT digit=%d value=%d\n", digit, g_cur);
}

static void press_op(char op)
{
    if (g_err) return;
    if (g_has_op && g_entering) {
        int ok = 0;
        int res = apply_op(g_left, g_cur, g_op, &ok);
        if (!ok) { g_err = 1; printf("[CALC-GUI] ERROR divide by zero\n"); return; }
        g_left = res;
        g_acc = res;
    } else if (!g_has_op) {
        g_left = current_value();
        g_acc = g_left;
    }
    g_op = op;
    g_has_op = 1;
    g_entering = 0;
    printf("[CALC-GUI] OP %c acc=%d\n", op, g_acc);
}

static void press_equals(void)
{
    if (g_err) return;
    if (!g_has_op) {
        g_acc = current_value();
        g_entering = 0;
        printf("[CALC-GUI] RESULT %d\n", g_acc);
        return;
    }
    int b = g_entering ? g_cur : g_left;
    int ok = 0;
    int res = apply_op(g_left, b, g_op, &ok);
    if (!ok) {
        g_err = 1;
        printf("[CALC-GUI] ERROR divide by zero\n");
        return;
    }
    /* 拼一行人可读的表达式日志 */
    char *p = g_expr;
    const char *pre = "[CALC-GUI] EXPR ";
    while (*pre) *p++ = *pre++;
    fmt_int(g_left, p); while (*p) p++;
    *p++ = ' '; *p++ = g_op; *p++ = ' ';
    fmt_int(b, p); while (*p) p++;
    *p++ = ' '; *p++ = '='; *p++ = ' ';
    fmt_int(res, p); while (*p) p++;
    *p = 0;
    printf("%s\n", g_expr);
    g_acc = res;
    g_left = res;
    g_has_op = 0;
    g_entering = 0;
}

static void press_clear(void)
{
    reset_calc();
    printf("[CALC-GUI] CLEAR\n");
}

static void press_backspace(void)
{
    if (g_err) { reset_calc(); return; }
    if (!g_entering) return;
    g_cur /= 10;
    if (g_cur == 0) { g_cur = 0; }
    printf("[CALC-GUI] BACKSPACE value=%d\n", g_cur);
}

static void press_key_label(int idx)
{
    if (idx < 0 || idx >= 16) return;
    const char *k = g_keys[idx];
    char c = k[0];
    if (c >= '0' && c <= '9') press_digit(c - '0');
    else if (c == '+' || c == '-' || c == '*' || c == '/') press_op(c);
    else if (c == '=') press_equals();
    else if (c == 'C') press_clear();
}

/* S2g：按键网格按当前表面尺寸原生重排（不再缩放整张位图）。
 * 矮窗口（如 6 窗平铺）同步压缩显示区高度，避免按键盖住底栏。 */
static void calc_layout(hdesk_t *d, int *disp_y, int *disp_h, int *grid_y, int *grid_h)
{
    int h = d->surf.h;
    int dy = 8;
    int dh = h < 320 ? 30 : 60;
    int gy = dy + dh + 8;
    int avail = h - gy - FOOT_H - 2;
    if (avail < 52) avail = 52;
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
    int bw = (w - PAD * 2 - GAP * 3) / 4;
    if (bw < 20) bw = 20;
    int bh = (grid_h - GAP * 3) / 4;
    if (bh < 12) bh = 12;
    int col = idx % 4, row = idx / 4;
    *rx = PAD + col * (bw + GAP);
    *ry = grid_y + row * (bh + GAP);
    *rw = bw;
    *rh = bh;
}

static void draw_ui(hdesk_t *d)
{
    int ww = d->surf.w, wh = d->surf.h;
    hdesk_fill_rect(d, 0, 0, ww, wh, HUI_COLOR_WINDOW);

    /* 显示区 */
    int disp_y, disp_h;
    calc_layout(d, &disp_y, &disp_h, NULL, NULL);
    hdesk_fill_rect(d, PAD, disp_y, ww - PAD * 2, disp_h, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, PAD, disp_y, ww - PAD * 2, disp_h, 2, HUI_COLOR_BORDER);
    char disp[24];
    display_str(disp);
    int px = 24;
    int tw = hui_text_width(disp, px);
    if (tw > ww - PAD * 2 - 24) {
        px = 16;
        tw = hui_text_width(disp, px);
    }
    int tx = ww - PAD - 12 - tw;
    if (tx < PAD + 8) tx = PAD + 8;
    hui_draw_text_px(&d->surf, tx, disp_y + (disp_h - px) / 2, disp, px,
                     g_err ? HUI_COLOR_ERR : HUI_COLOR_TEXT);

    /* 运算符提示 */
    if (g_has_op && !g_err) {
        char sym[4];
        sym[0] = g_op; sym[1] = 0;
        hdesk_draw_text(d, PAD + 6, disp_y + 6, sym, 1, HUI_COLOR_ACCENT);
    }

    for (int i = 0; i < 16; i++) {
        int rx, ry, rw, rh;
        rect_for_button(d, i, &rx, &ry, &rw, &rh);
        const char *k = g_keys[i];
        uint32_t bg = HUI_COLOR_BTN;
        if (k[0] == 'C') bg = HUI_COLOR_ERR;
        else if (k[0] == '=') bg = HUI_COLOR_OK;
        else if (k[0] == '+' || k[0] == '-' || k[0] == '*' || k[0] == '/')
            bg = HUI_COLOR_ACCENT;
        hdesk_fill_rect(d, rx, ry, rw, rh, bg);
        hdesk_draw_frame(d, rx, ry, rw, rh, 2, HUI_COLOR_BORDER);
        uint32_t fg = HUI_COLOR_TEXT;
        if (k[0] == '+' || k[0] == '-' || k[0] == '*' || k[0] == '/')
            fg = hui_color_on_accent(HUI_COLOR_ACCENT);
        else if (k[0] == 'C' || k[0] == '=') fg = HUI_COLOR_WINDOW;
        int ty = ry + (rh - 21) / 2;
        hui_draw_text_center(&d->surf, rx, ty, rw, k, 3, fg);
    }
    hdesk_draw_text(d, PAD, wh - 14, "MOUSE OR KEYBOARD    ESC TO EXIT", 1,
                    HUI_COLOR_MUTED);
}

static int handle_key_code(int code, int *quit)
{
    if (code == 27 || code == 'q' || code == 'Q') { *quit = 1; return 1; }
    if (code >= '0' && code <= '9') { press_digit(code - '0'); return 1; }
    if (code == '+' || code == '-' || code == '*' || code == '/') {
        press_op((char)code);
        return 1;
    }
    if (code == '=' || code == '\r' || code == '\n') { press_equals(); return 1; }
    if (code == 'c' || code == 'C') { press_clear(); return 1; }
    if (code == 8 || code == 127) { press_backspace(); return 1; }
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
    printf("[CALC-GUI] READY pid=%d win=%d shm=%d\n", getpid(), d.win_id, d.shm_id);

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
                    for (int i = 0; i < 16; i++) {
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