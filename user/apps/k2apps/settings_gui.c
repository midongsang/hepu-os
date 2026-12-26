/* ============================================================================
 * HepuOS K2.2 — settings_gui：ring3 桌面设置窗口
 * 提供三套桌面配色；选择写入 /data/k2_theme，desk_shell 重绘时读取。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define WIN_W 620
#define WIN_H 420
#define THEME_Y 112
#define O_WRONLY 1
#define O_CREAT  0x40

static int g_theme = 1;
static int g_need_draw;
static const char *const g_names[3] = {"CREAM TEAL", "DEEP TEAL", "WARM AMBER"};
static const uint32_t g_swatch[3] = {0x0033565Eu, 0x001B3038u, 0x00B58C56u};

static int read_theme(void)
{
    int fd = open("/data/k2_theme", 0);
    if (fd < 0) return 1;
    char c = 0;
    int n = read(fd, &c, 1);
    close(fd);
    if (n == 1 && c >= '1' && c <= '3') return c - '0';
    return 1;
}

static void write_theme(int t)
{
    char b[2];
    b[0] = (char)('0' + t);
    b[1] = 0;
    syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)"/data/k2_theme");
    int fd = open("/data/k2_theme", O_WRONLY | O_CREAT);
    if (fd >= 0) {
        write(fd, b, 1);
        close(fd);
    }
}

static void rect_button(hdesk_t *d, int idx)
{
    int x = 24 + (idx % 3) * 190;
    int y = THEME_Y;
    hdesk_fill_rect(d, x, y, 172, 86, g_swatch[idx]);
    hdesk_draw_frame(d, x, y, 172, 86, g_theme == idx + 1 ? 4 : 2,
                     g_theme == idx + 1 ? HUI_COLOR_OK : HUI_COLOR_BORDER);
    hdesk_fill_rect(d, x + 4, y + 40, 164, 42, HUI_COLOR_WINDOW);
    hdesk_draw_text(d, x + 12, y + 48, g_names[idx], 2, HUI_COLOR_TEXT);
    char tag[24];
    int p = 0;
    const char *pre = "THEME ";
    for (; *pre; pre++) tag[p++] = *pre;
    itoa(idx + 1, tag + p, 10); while (tag[p]) p++;
    if (g_theme == idx + 1) {
        const char *cur = "  CURRENT";
        for (int k = 0; cur[k] && p < 22; k++) tag[p++] = cur[k];
    }
    tag[p] = 0;
    hdesk_draw_text(d, x + 12, y + 68, tag, 1, HUI_COLOR_TEXT);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, WIN_W, WIN_H, HUI_COLOR_WINDOW);

    hdesk_draw_text(d, 24, 16, "HEPUOS 0.69.3  -  HPDESK RING3 APPEARANCE", 2, HUI_COLOR_ACCENT);
    hdesk_draw_text(d, 24, 46,
                    "COMPOSITOR: /BIN/UDESK64.ELF (USERSPACE)", 1, HUI_COLOR_MUTED);
    hdesk_draw_text(d, 24, 64,
                    "WINDOWS: IPC CONTROL + SHM SURFACES, NO LFB ACCESS", 1, HUI_COLOR_MUTED);

    hdesk_draw_text(d, 24, 90, "APPEARANCE - CLICK A THEME", 1, HUI_COLOR_TEXT);
    for (int i = 0; i < 3; i++) rect_button(d, i);

    hdesk_draw_text(d, 24, 236,
                    "STARTUP: IF THE FINAL DESKTOP FAILS TO START,", 1, HUI_COLOR_TEXT);
    hdesk_draw_text(d, 24, 254,
                    "THE KERNEL FALLS BACK TO AN 80X25 TEXT CONSOLE + SHELL.", 1, HUI_COLOR_TEXT);
    hdesk_draw_text(d, 24, 290,
                    "SERVICES: NET / DHCP / SERVICE MONITOR PUMPED DURING SLEEP;", 1, HUI_COLOR_MUTED);
    hdesk_draw_text(d, 24, 308,
                    "LOGD WORKER LAUNCHED BY THE SHELL EVERY 6 SECONDS.", 1, HUI_COLOR_MUTED);

    char foot[96];
    int p = 0;
    const char *a = "ACTIVE THEME: ";
    for (; *a; a++) foot[p++] = *a;
    itoa(g_theme, foot + p, 10); while (foot[p]) p++;
    const char *b = "   ESC=EXIT";
    for (; *b; b++) foot[p++] = *b;
    foot[p] = 0;
    hdesk_draw_text(d, 24, WIN_H - 28, foot, 1, HUI_COLOR_MUTED);
}

int main(void)
{
    printf("[SETTINGS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, WIN_W, WIN_H, "SETTINGS") != 0) {
        printf("[SETTINGS-GUI] FAIL connect\n");
        return 1;
    }
    g_theme = read_theme();
    hui_theme_apply(g_theme);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[SETTINGS-GUI] READY pid=%d theme=%d\n", getpid(), g_theme);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == '1' || code == '2' || code == '3') {
                    g_theme = code - '0';
                    write_theme(g_theme);
                    hui_theme_apply(g_theme);
                    g_need_draw = 1;
                    printf("[SETTINGS-GUI] theme=%d\n", g_theme);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int pressed = (buttons & 1) && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!pressed) continue;
                for (int i = 0; i < 3; i++) {
                    int bx = 24 + i * 190, by = THEME_Y;
                    if (hdesk_hit(x, y, bx, by, 172, 86)) {
                        g_theme = i + 1;
                        write_theme(g_theme);
                        hui_theme_apply(g_theme);
                        g_need_draw = 1;
                        printf("[SETTINGS-GUI] theme=%d\n", g_theme);
                        break;
                    }
                }
            }
        }
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        if ((ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[SETTINGS-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}