/* ============================================================================
 * HepuOS S3d-1 — tasks_gui：ring3 任务管理器窗口
 * 通过 SYS_TASK_SNAPSHOT 读取 ring3 用户进程（最多 24 个，PID 升序）。
 * 行点击/UpDown 选择；END TASK 二次确认后由 SYS_TASK_KILL 受控结束；
 * 桌面/启动器（/bin/udesk64.elf）与自身由内核拒绝，UI 预先提示保护。
 * 1 秒自动刷新；R 手动刷新；Esc 取消确认/退出。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_task.h"

#define INIT_W 720
#define INIT_H 420
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define ROW_Y0 86
#define ROW_H 30
#define ROW_HDR 26

static hepu_task_info_t g_e[HEPU_TASK_MAX];
static int g_n;
static int g_rc;
static int g_ticks;
static int g_refresh_ticks;
static int g_need_draw;
static int g_sel = -1;          /* 选中行下标 */
static int g_sel_pid = 0;       /* 刷新后按 PID 保持选中 */
static int g_confirm;           /* 1=结束任务确认浮层 */
static int g_confirm_pid;
static char g_confirm_name[32];
static char g_status[96];
static int g_status_err;
static int g_status_ticks = -10000;

static void set_status(const char *s, int err)
{
    int i = 0;
    for (; s && s[i] && i < (int)sizeof(g_status) - 1; i++) g_status[i] = s[i];
    g_status[i] = 0;
    g_status_err = err;
    g_status_ticks = g_ticks;
    g_need_draw = 1;
}

static void copy_name(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static void refresh_tasks(void)
{
    hepu_task_info_t tmp[HEPU_TASK_MAX];
    memset(tmp, 0, sizeof(tmp));
    int n = (int)syscall2(SYS_TASK_SNAPSHOT, (uint64_t)(uintptr_t)tmp, HEPU_TASK_MAX);
    g_rc = n;
    g_n = 0;
    if (n > 0) {
        if (n > (int)HEPU_TASK_MAX) n = (int)HEPU_TASK_MAX;
        /* 按 PID 升序，防止进程槽复用导致行上下跳动。 */
        for (int i = 0; i < n; i++) {
            if (tmp[i].pid > 0) g_e[g_n++] = tmp[i];
        }
        for (int i = 1; i < g_n; i++) {
            hepu_task_info_t v = g_e[i];
            int j = i - 1;
            while (j >= 0 && g_e[j].pid > v.pid) { g_e[j + 1] = g_e[j]; j--; }
            g_e[j + 1] = v;
        }
    } else if (n < 0) {
        g_n = 0;
    }
    g_sel = -1;
    if (g_sel_pid > 0) {
        for (int i = 0; i < g_n; i++) {
            if (g_e[i].pid == g_sel_pid) { g_sel = i; break; }
        }
    }
    if (g_sel < 0) g_sel_pid = 0;
    g_refresh_ticks = g_ticks;
    g_need_draw = 1;
}

static const char *state_name(const hepu_task_info_t *t)
{
    if (t->flags & HEPU_TASK_FLAG_STOPPING) return "STOP";
    if (t->flags & HEPU_TASK_FLAG_RUNNING) return "RUN";
    return "READY";
}

static uint32_t state_color(const hepu_task_info_t *t)
{
    if (t->flags & HEPU_TASK_FLAG_STOPPING) return HUI_COLOR_ERR;
    if (t->flags & HEPU_TASK_FLAG_PROTECTED) return HUI_COLOR_ACCENT;
    return HUI_COLOR_TEXT;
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
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

/* S3b-4: 进程名来自用户程序，不作为界面文案翻译。 */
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

static int tasks_compact(void)
{
    return g_win_w < 560 || g_win_h < 300;
}

static int tasks_row_y0(void) { return tasks_compact() ? 28 : ROW_Y0; }
static int tasks_row_h(void)  { return tasks_compact() ? 18 : ROW_H; }

static void tasks_refresh_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_compact()) { *x = g_win_w - 80; *y = 4; *w = 74; *h = 22; }
    else { *x = g_win_w - 140; *y = 9; *w = 126; *h = 28; }
}

static void tasks_end_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_compact()) { *x = g_win_w - 114; *y = g_win_h - 24; *w = 106; *h = 20; }
    else { *x = g_win_w - 144; *y = g_win_h - 40; *w = 130; *h = 30; }
}

static int tasks_list_bottom(void)
{
    int lim = tasks_row_y0() + g_n * tasks_row_h();
    int vis = g_win_h - (tasks_compact() ? 26 : 44);
    return lim < vis ? lim : vis;
}

static void draw_confirm(hdesk_t *d)
{
    if (!g_confirm) return;
    int w = 420, h = 176;
    if (w > g_win_w - 12) w = g_win_w - 12;
    if (h > g_win_h - 12) h = g_win_h - 12;
    if (w < 240) w = 240;
    if (h < 150) h = 150;
    int x = (g_win_w - w) / 2, y = (g_win_h - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_ERR);
    hui_draw_text_px(&d->surf, x + 20, y + 16, "END TASK?", 17, HUI_COLOR_ERR);
    char line[96];
    copy_name(line, sizeof(line), hui_tr("PID "));
    char nb[16];
    itoa(g_confirm_pid, nb, 10);
    int p = (int)strlen(line);
    for (int i = 0; nb[i] && p < 90; i++) line[p++] = nb[i];
    line[p] = 0;
    hui_draw_text_px(&d->surf, x + 20, y + 52, line, 14, HUI_COLOR_TEXT);
    draw_clipped_raw(d, x + 20, y + 76, g_confirm_name, w - 40, 15, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x + 20, y + 106,
                     "Forces the process to stop. Unsaved data may be lost.",
                     12, HUI_COLOR_MUTED);
    draw_button(d, x + w - 250, y + h - 48, 112, 30, "CANCEL", 0);
    draw_button(d, x + w - 126, y + h - 48, 112, 30, "END TASK", 1);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    int cmp = tasks_compact();
    int y0 = tasks_row_y0(), rh = tasks_row_h();
    int hdr = cmp ? 9 : 13;
    int row_px = cmp ? 9 : 13;
    int x_pid = cmp ? 10 : 22, x_ppid = cmp ? 46 : 92;
    int x_state = cmp ? 82 : 162, x_pages = cmp ? 138 : 244;
    int x_name = cmp ? 174 : 330;
    int hx = cmp ? 6 : 10, hy = cmp ? 4 : 8;
    int hw = g_win_w - 2 * hx, hh = cmp ? 22 : 30;
    hdesk_fill_rect(d, hx, hy, hw, hh, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, hx, hy, hw, hh, 2, HUI_COLOR_BORDER);
    int hty = cmp ? 10 : 15;
    hui_draw_text_px(&d->surf, x_pid, hty, "PID", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x_ppid, hty, "PPID", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x_state, hty, "STATE", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x_pages, hty, "PAGES", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, x_name, hty, "NAME", hdr, HUI_COLOR_ACCENT);
    int rbx, rby, rbw, rbh;
    tasks_refresh_rect(&rbx, &rby, &rbw, &rbh);
    draw_button(d, rbx, rby, rbw, rbh, "REFRESH", 0);

    if (g_rc < 0) {
        hui_draw_text_px(&d->surf, x_pid + 2, y0 + (cmp ? 4 : 14),
                         "TASK SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
    } else if (g_n == 0) {
        hui_draw_text_px(&d->surf, x_pid + 2, y0 + (cmp ? 4 : 14),
                         "NO USER PROCESS", cmp ? 10 : 14, HUI_COLOR_MUTED);
    }
    int list_bottom = tasks_list_bottom();
    for (int i = 0; i < g_n; i++) {
        int y = y0 + i * rh;
        if (y + rh - 2 > list_bottom) break;
        int sel = (i == g_sel);
        hdesk_fill_rect(d, hx, y, hw, rh - 2,
                        sel ? HUI_COLOR_BTN : ((i & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW));
        if (sel) hdesk_draw_frame(d, hx, y, hw, rh - 2, 2, HUI_COLOR_ACCENT);
        int ty = y + (cmp ? 2 : 6);
        char nb[24];
        itoa(g_e[i].pid, nb, 10);
        hui_draw_text_px(&d->surf, x_pid, ty, nb, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        itoa(g_e[i].ppid, nb, 10);
        hui_draw_text_px(&d->surf, x_ppid, ty, nb, row_px, HUI_COLOR_MUTED);
        const char *st = state_name(&g_e[i]);
        uint32_t stc = state_color(&g_e[i]);
        if (g_e[i].flags & HEPU_TASK_FLAG_PROTECTED) stc = HUI_COLOR_ACCENT;
        hui_draw_text_px(&d->surf, x_state, ty, st, row_px, stc);
        itoa(g_e[i].mem_pages, nb, 10);
        hui_draw_text_px(&d->surf, x_pages, ty, nb, row_px, HUI_COLOR_MUTED);
        int name_max = g_win_w - x_name - (cmp ? 10 : 18);
        if (name_max < 40) name_max = 40;
        draw_clipped_raw(d, x_name, ty, g_e[i].name, name_max, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        if (!cmp && (g_e[i].flags & HEPU_TASK_FLAG_PROTECTED)) {
            int sysx = g_win_w - 90;
            if (sysx > 430 && sysx < g_win_w - 30)
                hui_draw_text_px(&d->surf, sysx, ty, "SYSTEM", 12, HUI_COLOR_ACCENT);
        }
    }

    /* 底部状态 + END TASK 按钮 */
    int ebx, eby, ebw, ebh;
    tasks_end_rect(&ebx, &eby, &ebw, &ebh);
    int ft = cmp ? 9 : 12;
    int fty = eby + (cmp ? 5 : 7);
    int fw = ebx - (cmp ? 12 : 14) - 4;
    if (g_status[0] && g_ticks - g_status_ticks < 500) {
        draw_clipped(d, cmp ? 8 : 14, fty, g_status, fw, ft,
                     g_status_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    } else {
        char foot[96];
        copy_name(foot, sizeof(foot), hui_lang_is_zh() ? "任务 " : "TASKS ");
        int p = (int)strlen(foot);
        char nb[12];
        itoa(g_n, nb, 10);
        for (int i = 0; nb[i] && p < 90; i++) foot[p++] = nb[i];
        foot[p] = 0;
        draw_clipped_raw(d, cmp ? 8 : 14, fty, foot, fw, ft, HUI_COLOR_MUTED);
    }
    int can_end = (g_sel >= 0 && g_sel < g_n);
    draw_button(d, ebx, eby, ebw, ebh, "END TASK", can_end ? 1 : 0);

    draw_confirm(d);
}

static void select_row(int row)
{
    if (row < 0 || row >= g_n) return;
    g_sel = row;
    g_sel_pid = g_e[row].pid;
    g_need_draw = 1;
}

static void try_end_selected(void)
{
    if (g_sel < 0 || g_sel >= g_n) {
        set_status("SELECT A TASK ROW FIRST", 1);
        return;
    }
    hepu_task_info_t *t = &g_e[g_sel];
    if (t->flags & HEPU_TASK_FLAG_PROTECTED) {
        set_status("PROTECTED: DESKTOP / LAUNCHER CANNOT BE ENDED", 1);
        return;
    }
    if (t->pid == getpid()) {
        set_status("CANNOT END TASKS ITSELF", 1);
        return;
    }
    if (t->flags & HEPU_TASK_FLAG_STOPPING) {
        set_status("ALREADY STOPPING", 1);
        return;
    }
    g_confirm = 1;
    g_confirm_pid = t->pid;
    copy_name(g_confirm_name, sizeof(g_confirm_name), t->name);
    printf("[TASKS-GUI] confirm end pid=%d name=%s\n", g_confirm_pid, g_confirm_name);
    g_need_draw = 1;
}

static void do_end_confirmed(void)
{
    int pid = g_confirm_pid;
    g_confirm = 0;
    int rc = (int)syscall1(SYS_TASK_KILL, (uint64_t)pid);
    printf("[TASKS-GUI] kill pid=%d rc=%d\n", pid, rc);
    if (rc == 0) {
        char msg[80];
        copy_name(msg, sizeof(msg), hui_lang_is_zh() ? "已请求结束  进程 " : "END REQUESTED  PID ");
        char nb[16];
        itoa(pid, nb, 10);
        int p = (int)strlen(msg);
        for (int i = 0; nb[i] && p < 78; i++) msg[p++] = nb[i];
        msg[p] = 0;
        g_sel_pid = 0;
        g_sel = -1;
        set_status(msg, 0);
        refresh_tasks();
        g_need_draw = 1;
    } else {
        char msg[80];
        copy_name(msg, sizeof(msg), "END FAILED  RC=");
        char nb[16];
        itoa(rc, nb, 10);
        int p = (int)strlen(msg);
        for (int i = 0; nb[i] && p < 78; i++) msg[p++] = nb[i];
        msg[p] = 0;
        set_status(msg, 1);
    }
}

int main(void)
{
    printf("[TASKS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "TASKS") != 0) {
        printf("[TASKS-GUI] FAIL connect\n");
        return 1;
    }
    /* S3c-2c: 高倍率/小窗口下连接时桌面可能已钳制初始表面，先同步逻辑尺寸再首绘。 */
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    refresh_tasks();
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[TASKS-GUI] READY pid=%d procs=%d\n", getpid(), g_n);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[TASKS-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (g_confirm) {
                    if (code == 27) { g_confirm = 0; set_status("END CANCELLED", 0); }
                    else if (code == '\n' || code == '\r' || code == 0x1C) do_end_confirmed();
                    continue;
                }
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') refresh_tasks();
                else if (code == 'k' || code == 'K') try_end_selected();
                else if (code == 0x90 || code == 0x48 || code == 'w' || code == 'W') {
                    if (g_sel > 0) select_row(g_sel - 1);
                } else if (code == 0x91 || code == 0x50 || code == 's' || code == 'S') {
                    if (g_sel < 0 && g_n > 0) select_row(0);
                    else if (g_sel + 1 < g_n) select_row(g_sel + 1);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int lbtn = (buttons & 1) != 0;
                int lp = lbtn && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!lp) continue;
                if (g_confirm) {
                    int w = 420, h = 176;
                    if (w > g_win_w - 12) w = g_win_w - 12;
                    if (h > g_win_h - 12) h = g_win_h - 12;
                    if (w < 240) w = 240;
                    if (h < 150) h = 150;
                    int cx = (g_win_w - w) / 2, cy = (g_win_h - h) / 2;
                    if (cx < 0) cx = 0;
                    if (cy < 0) cy = 0;
                    if (hdesk_hit(x, y, cx + w - 126, cy + h - 48, 112, 30))
                        do_end_confirmed();
                    else if (hdesk_hit(x, y, cx + w - 250, cy + h - 48, 112, 30)) {
                        g_confirm = 0;
                        set_status("END CANCELLED", 0);
                    }
                    continue;
                }
                int bx, by, bw, bh;
                tasks_refresh_rect(&bx, &by, &bw, &bh);
                if (hdesk_hit(x, y, bx, by, bw, bh)) {
                    refresh_tasks();
                    set_status("REFRESHED", 0);
                    continue;
                }
                tasks_end_rect(&bx, &by, &bw, &bh);
                if (hdesk_hit(x, y, bx, by, bw, bh)) {
                    try_end_selected();
                    continue;
                }
                int ry0 = tasks_row_y0(), rh = tasks_row_h();
                if (x >= 6 && x < g_win_w - 6 && y >= ry0 &&
                    y < tasks_list_bottom()) {
                    select_row((y - ry0) / rh);
                }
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
