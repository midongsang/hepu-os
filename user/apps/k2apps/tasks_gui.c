/* ============================================================================
 * HepuOS K2.2 — tasks_gui：ring3 任务管理器窗口
 * 周期调用 SYS_HEPU_PS 显示用户进程快照（PID/PPID/状态/页数/名称）。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"

#define INIT_W 720
#define INIT_H 420
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define MAXPROC 8

struct hep_ps_entry {
    int pid;
    int ppid;
    int state;
    int priority;
    uint64_t mem_pages;
    char name[32];
};

static struct hep_ps_entry g_e[MAXPROC];
static int g_n;
static int g_rc;
static int g_ticks;
static int g_refresh_ticks;
static int g_need_draw;

static const char *state_name(int s)
{
    if (s == 1) return "READY";
    if (s == 2) return "RUN";
    if (s == 4) return "ZOMB";
    return "?";
}

static void refresh_tasks(void)
{
    memset(g_e, 0, sizeof(g_e));
    g_n = (int)syscall2(SYS_HEPU_PS, (uint64_t)(uintptr_t)g_e, MAXPROC);
    g_rc = g_n;
    if (g_n < 0) g_n = 0;
    g_refresh_ticks = g_ticks;
    g_need_draw = 1;
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);

    hdesk_fill_rect(d, 10, 8, g_win_w - 20, 26, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, 10, 8, g_win_w - 20, 26, 2, HUI_COLOR_BORDER);
    hdesk_draw_text(d, 18, 15, "PID   PPID  STATE   PAGES   NAME", 2, HUI_COLOR_ACCENT);

    if (g_rc < 0) {
        hdesk_draw_text(d, 24, 56, "SYS_HEPU_PS FAILED", 2, HUI_COLOR_ERR);
    } else if (g_n == 0) {
        hdesk_draw_text(d, 24, 56, "NO USER PROCESS", 2, HUI_COLOR_MUTED);
    }
    for (int i = 0; i < g_n && i < MAXPROC; i++) {
        int y = 44 + i * 34;
        if (y + 30 > g_win_h - 30) break;
        hdesk_fill_rect(d, 12, y - 2, g_win_w - 24, 30,
                        (i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW);
        char row[96];
        int p = 0;
        itoa(g_e[i].pid, row + p, 10); while (row[p]) p++;
        while (p < 6) row[p++] = ' ';
        itoa(g_e[i].ppid, row + p, 10); while (row[p]) p++;
        while (p < 13) row[p++] = ' ';
        const char *st = state_name(g_e[i].state);
        for (int k = 0; st[k] && p < 28; k++) row[p++] = st[k];
        while (p < 21) row[p++] = ' ';
        itoa((int)g_e[i].mem_pages, row + p, 10); while (row[p]) p++;
        while (p < 29) row[p++] = ' ';
        for (int k = 0; g_e[i].name[k] && k < 31 && p < 90; k++)
            row[p++] = g_e[i].name[k];
        row[p] = 0;
        hdesk_draw_text(d, 20, y + 3, row, 2, HUI_COLOR_TEXT);
    }

    char foot[128];
    int p = 0;
    const char *a = "SNAPSHOT ";
    for (; *a && p < 120; a++) foot[p++] = *a;
    itoa(g_n, foot + p, 10); while (foot[p]) p++;
    const char *b = " / 8 MAX   AUTO REFRESH 1S   R=REFRESH   ESC=EXIT";
    for (; *b && p < 126; b++) foot[p++] = *b;
    foot[p] = 0;
    hdesk_draw_text(d, 14, g_win_h - 26, foot, 1, HUI_COLOR_MUTED);
}

int main(void)
{
    printf("[TASKS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "TASKS") != 0) {
        printf("[TASKS-GUI] FAIL connect\n");
        return 1;
    }
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    refresh_tasks();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[TASKS-GUI] READY pid=%d procs=%d\n", getpid(), g_n);

    int quit = 0, ticks = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            (void)x; (void)y; (void)buttons;
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[TASKS-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') refresh_tasks();
            }
        }
        g_ticks = ticks;
        if ((ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (ticks - g_refresh_ticks >= 100) refresh_tasks();
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[TASKS-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}