/* ============================================================================
 * HepuOS K1 — hello-gui：原生用户态 GUI 模板（不碰 framebuffer / 输入设备）
 *
 * 编译: 系统内 hbuild 或宿主 user/Makefile 均可，链接 libhepuui.a。
 * 运行: 由 desk_compositor 拉起（/desk_app 指向本程序）或共享桌面会话下启动。
 * 验收: 独立 PID 开窗、键鼠响应、ESC/Q/关闭按钮正常退出；串口打印 READY/CLICK/EXIT。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 420
#define WIN_H 280
#define BTN_X 120
#define BTN_Y 150
#define BTN_W 180
#define BTN_H 52

static int g_clicks;
static int g_last_key;
static int g_prev_buttons;

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, WIN_W, WIN_H, HUI_COLOR_WINDOW);
    hdesk_fill_rect(d, 0, 0, WIN_W, 54, HUI_COLOR_TOPBAR);
    hdesk_draw_text(d, 16, 16, "HELLO HEPU UI", 3, HUI_COLOR_TEXT);
    hdesk_draw_text(d, 16, 72, "USERSPACE GUI ON LIBHEPUUI", 2, HUI_COLOR_MUTED);
    hdesk_draw_text(d, 16, 98, "IPC WINDOW + SHARED SURFACE", 2, HUI_COLOR_MUTED);

    hdesk_fill_rect(d, BTN_X, BTN_Y, BTN_W, BTN_H, HUI_COLOR_BTN);
    hdesk_draw_frame(d, BTN_X, BTN_Y, BTN_W, BTN_H, 2, HUI_COLOR_BORDER);
    hui_draw_text_center(&d->surf, BTN_X, BTN_Y + 17, BTN_W, "CLICK ME", 2, HUI_COLOR_TEXT);

    char line[64];
    int pos = 0;
    const char *p = "CLICKS: ";
    while (*p) line[pos++] = *p++;
    char num[16];
    itoa(g_clicks, num, 10);
    for (int i = 0; num[i] && pos < (int)sizeof(line) - 1; i++) line[pos++] = num[i];
    line[pos] = 0;
    hdesk_draw_text(d, 16, 222, line, 2, HUI_COLOR_OK);

    int x = 280, y = 222;
    const char *k = "LAST KEY: ";
    hdesk_draw_text(d, x, y, k, 1, HUI_COLOR_MUTED);
    char kb[8];
    kb[0] = (char)(g_last_key >= 32 && g_last_key < 127 ? g_last_key : '-');
    kb[1] = 0;
    hdesk_draw_text(d, x + 72, y, kb, 2, HUI_COLOR_TEXT);

    hdesk_draw_text(d, 16, 254, "ESC / Q / TITLE X TO EXIT   PID ", 1, HUI_COLOR_MUTED);
    char pidbuf[16];
    itoa(getpid(), pidbuf, 10);
    hdesk_draw_text(d, 312, 252, pidbuf, 2, HUI_COLOR_TEXT);
}

int main(void)
{
    printf("[HELLO-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "HELLO-GUI") != 0) {
        printf("[HELLO-GUI] FAIL connect\n");
        return 1;
    }
    draw_ui(&d);
    if (hdesk_commit(&d) != 0) printf("[HELLO-GUI] WARN commit failed\n");
    printf("[HELLO-GUI] READY pid=%d win=%d shm=%d\n", getpid(), d.win_id, d.shm_id);

    int quit = 0;
    int ticks = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_KEY) {
                g_last_key = code;
                if (code == 27 || code == 'q' || code == 'Q') {
                    printf("[HELLO-GUI] exit key=%d\n", code);
                    quit = 1;
                    break;
                }
                draw_ui(&d);
                hdesk_commit(&d);
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(g_prev_buttons & 1);
                g_prev_buttons = buttons;
                if (pressed && hdesk_hit(x, y, BTN_X, BTN_Y, BTN_W, BTN_H)) {
                    g_clicks++;
                    printf("[HELLO-GUI] CLICK count=%d pid=%d\n", g_clicks, getpid());
                    draw_ui(&d);
                    hdesk_commit(&d);
                }
            }
        }
        ticks++;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[HELLO-GUI] EXIT clicks=%d ticks=%d\n", g_clicks, ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}