/* ============================================================================
 * HepuOS P1-4 — tasks_gui：ring3 任务管理器窗口
 * 通过 SYS_TASK_SNAPSHOT (ABI 2) 读取 ring3 用户进程（最多 24 个）：
 * 每个进程带累计用户态 CPU tick（1ms/tick）、内存 KB、所在核；
 * 通过 SYS_TASK_SAMPLE 读取系统 busy tick / 物理内存 / 网卡累计字节，
 * 本窗口按两次采样的时间差计算 CPU%、MEM%、RX/TX 速率（不伪造）。
 * 进程表按当前 CPU% 降序（同值按 PID 升序），列显示 CPU/MEM。
 * 行点击/UpDown 选择；END TASK 二次确认后由 SYS_TASK_KILL 受控结束；
 * 桌面/启动器（/bin/udesk64.elf）与自身由内核拒绝，UI 预先提示保护。
 * 1 秒自动刷新；R 手动刷新；Esc 取消确认/退出。
 * 曲线、Devices 页、规格行与输入 PID 结束留在 P2。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_task.h"

#define INIT_W 720
#define INIT_H 420
static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
#define ROW_Y0 92
#define ROW_H 28
#define ROW_HDR 26

static hepu_task_info_t g_e[HEPU_TASK_MAX];
static int g_cpu_pct[HEPU_TASK_MAX];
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

/* 系统原始采样与上一次样本（只在 tasks_gui 内部计算差值）。 */
static hepu_task_sample_t g_sys_prev;
static hepu_task_sample_t g_sys_now;
static int g_sys_ok;
static int g_sys_have_prev;
static int g_sys_cpu_pct;
static int g_sys_mem_pct;
static int g_sys_rx_bps;
static int g_sys_tx_bps;
static int g_sample_no;

/* 每进程上一次累计 CPU tick，按 PID 匹配后计算区间占用。 */
static int g_prev_n;
static int g_prev_pid[HEPU_TASK_MAX];
static uint64_t g_prev_ticks[HEPU_TASK_MAX];

static void copy_name(char *d, int cap, const char *s)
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

static void append_rate(char *d, int cap, int bps)
{
    if (bps >= 1024) {
        int k = bps / 1024;
        if (k > 9999) k = 9999;
        append_int(d, cap, k);
        append_str(d, cap, "K/s");
    } else {
        if (bps < 0) bps = 0;
        append_int(d, cap, bps);
        append_str(d, cap, "B/s");
    }
}

static void set_status(const char *s, int err)
{
    copy_name(g_status, sizeof(g_status), s);
    g_status_err = err;
    g_status_ticks = g_ticks;
    g_need_draw = 1;
}

static int old_cpu_pct_for(int pid)
{
    for (int i = 0; i < g_n; i++) {
        if (g_e[i].pid == pid) return g_cpu_pct[i];
    }
    return 0;
}

static uint64_t old_ticks_for(int pid, int *found)
{
    *found = 0;
    for (int i = 0; i < g_prev_n; i++) {
        if (g_prev_pid[i] == pid) { *found = 1; return g_prev_ticks[i]; }
    }
    return 0;
}

static int rate_from_delta(uint64_t delta, uint64_t dt_ms)
{
    if (dt_ms == 0) return 0;
    uint64_t bps = (delta * 1000ULL) / dt_ms;
    if (bps > 999999999ULL) bps = 999999999ULL;
    return (int)bps;
}

static void refresh_tasks(void)
{
    hepu_task_info_t tmp[HEPU_TASK_MAX];
    int tmp_pct[HEPU_TASK_MAX];
    uint64_t now_ms = 0;
    int have_now = 0;
    int dt_ms_ok = 0;
    uint64_t dt_ms = 0;

    memset(tmp, 0, sizeof(tmp));
    for (int i = 0; i < (int)HEPU_TASK_MAX; i++) tmp_pct[i] = 0;

    /* 1) 系统采样：提供单调时钟、CPU busy、内存与网卡累计值。 */
    memset(&g_sys_now, 0, sizeof(g_sys_now));
    int sr = (int)syscall1(SYS_TASK_SAMPLE, (uint64_t)(uintptr_t)&g_sys_now);
    if (sr == 0 && g_sys_now.abi == HEPU_TASK_SAMPLE_ABI) {
        g_sys_ok = 1;
        now_ms = g_sys_now.uptime_ms;
        have_now = 1;
        if (g_sys_now.mem_total_bytes > 0) {
            uint64_t mp = (g_sys_now.mem_used_bytes * 100ULL) / g_sys_now.mem_total_bytes;
            if (mp > 100ULL) mp = 100ULL;
            g_sys_mem_pct = (int)mp;
        } else {
            g_sys_mem_pct = 0;
        }
        if (!g_sys_have_prev) {
            g_sys_prev = g_sys_now;
            g_sys_have_prev = 1;
            g_sys_cpu_pct = 0;
            g_sys_rx_bps = 0;
            g_sys_tx_bps = 0;
        } else if (now_ms > g_sys_prev.uptime_ms) {
            dt_ms = now_ms - g_sys_prev.uptime_ms;
            if (dt_ms >= 200ULL) {
                dt_ms_ok = 1;
                uint64_t dbusy = 0;
                if (g_sys_now.busy_ticks > g_sys_prev.busy_ticks)
                    dbusy = g_sys_now.busy_ticks - g_sys_prev.busy_ticks;
                uint32_t ncpu = g_sys_now.ncpu ? g_sys_now.ncpu : 1;
                uint64_t cap = dt_ms * (uint64_t)ncpu;
                uint64_t pct = cap ? (dbusy * 100ULL + cap / 2ULL) / cap : 0;
                if (pct > 100ULL) pct = 100ULL;
                g_sys_cpu_pct = (int)pct;
                uint64_t drx = 0, dtx = 0;
                if (g_sys_now.net_rx_bytes > g_sys_prev.net_rx_bytes)
                    drx = g_sys_now.net_rx_bytes - g_sys_prev.net_rx_bytes;
                if (g_sys_now.net_tx_bytes > g_sys_prev.net_tx_bytes)
                    dtx = g_sys_now.net_tx_bytes - g_sys_prev.net_tx_bytes;
                g_sys_rx_bps = rate_from_delta(drx, dt_ms);
                g_sys_tx_bps = rate_from_delta(dtx, dt_ms);
                g_sys_prev = g_sys_now;
            }
        }
    } else {
        g_sys_ok = 0;
        g_sys_have_prev = 0;
        g_sys_cpu_pct = 0;
        g_sys_mem_pct = 0;
        g_sys_rx_bps = 0;
        g_sys_tx_bps = 0;
    }

    /* 2) 进程快照。 */
    memset(tmp, 0, sizeof(tmp));
    int n = (int)syscall2(SYS_TASK_SNAPSHOT, (uint64_t)(uintptr_t)tmp, HEPU_TASK_MAX);
    g_rc = n;
    int nn = 0;
    if (n > 0) {
        if (n > (int)HEPU_TASK_MAX) n = (int)HEPU_TASK_MAX;
        for (int i = 0; i < n; i++) {
            if (tmp[i].pid > 0) tmp[nn++] = tmp[i];
        }
    }

    /* 3) 每进程 CPU%：两次采样的 CPU tick 差 / 墙钟差；1 核满载=100%。 */
    for (int i = 0; i < nn; i++) {
        int found = 0;
        uint64_t prev = old_ticks_for(tmp[i].pid, &found);
        int pct = 0;
        if (dt_ms_ok && found && tmp[i].cpu_ticks >= prev) {
            uint64_t d = tmp[i].cpu_ticks - prev;
            uint64_t p = (d * 100ULL + dt_ms / 2ULL) / dt_ms;
            if (p > 100ULL) p = 100ULL;   /* 单进程栏上限 100% */
            pct = (int)p;
        } else if (!dt_ms_ok) {
            pct = old_cpu_pct_for(tmp[i].pid);
        }
        tmp_pct[i] = pct;
    }

    /* 4) 用新快照替换列表；按 CPU% 降序，同值 PID 升序。 */
    g_n = nn;
    for (int i = 0; i < g_n; i++) {
        g_e[i] = tmp[i];
        g_cpu_pct[i] = tmp_pct[i];
    }
    for (int i = 1; i < g_n; i++) {
        hepu_task_info_t ve = g_e[i];
        int vp = g_cpu_pct[i];
        int j = i - 1;
        while (j >= 0 && (g_cpu_pct[j] < vp ||
                          (g_cpu_pct[j] == vp && g_e[j].pid > ve.pid))) {
            g_e[j + 1] = g_e[j];
            g_cpu_pct[j + 1] = g_cpu_pct[j];
            j--;
        }
        g_e[j + 1] = ve;
        g_cpu_pct[j + 1] = vp;
    }

    /* 5) 保存本次累计值，供下一次采样算差值；短间隔手动刷新不覆盖基线。 */
    if (dt_ms_ok || g_prev_n == 0) {
        if (nn > (int)HEPU_TASK_MAX) nn = (int)HEPU_TASK_MAX;
        g_prev_n = nn;
        for (int i = 0; i < g_prev_n; i++) {
            g_prev_pid[i] = g_e[i].pid;
            g_prev_ticks[i] = g_e[i].cpu_ticks;
        }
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

    if (have_now) {
        g_sample_no++;
        int top_pid = g_n > 0 ? g_e[0].pid : 0;
        int top_cpu = g_n > 0 ? g_cpu_pct[0] : 0;
        printf("[TASKS-GUI] sample #%d cpu=%d mem=%d rx=%d tx=%d procs=%d top_pid=%d top_cpu=%d\n",
               g_sample_no, g_sys_cpu_pct, g_sys_mem_pct, g_sys_rx_bps, g_sys_tx_bps,
               g_n, top_pid, top_cpu);
    } else {
        printf("[TASKS-GUI] sample FAILED rc=%d procs=%d\n", sr, g_n);
    }
}

static const char *state_name(const hepu_task_info_t *t, int cmp)
{
    if (t->flags & HEPU_TASK_FLAG_STOPPING) return "STOP";
    if (t->flags & HEPU_TASK_FLAG_PROTECTED) return cmp ? "SYS" : "SYSTEM";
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
    return g_win_w < 620 || g_win_h < 300;
}

static int tasks_row_y0(void) { return tasks_compact() ? 28 : ROW_Y0; }
static int tasks_row_h(void)  { return tasks_compact() ? 18 : ROW_H; }

static void tasks_refresh_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_compact()) {
        *x = g_win_w - 224; *y = g_win_h - 24; *w = 104; *h = 20;
    } else {
        *x = g_win_w - 280; *y = g_win_h - 40; *w = 126; *h = 30;
    }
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

/* 列几何：compact 保留 PID/NAME/CPU/MEM/STATE；宽窗追加 PPID/PAGES/CORE。
 * 所有列从右往左算，窗口缩窄到 620 之前 NAME 自动吃掉剩余宽度。 */
typedef struct {
    int x_pid, x_ppid, x_name, x_cpu, x_mem, x_pages, x_core, x_state;
} tasks_cols_t;

static void tasks_cols(tasks_cols_t *c, int cmp)
{
    if (cmp) {
        c->x_pid = 8;
        c->x_name = 38;
        c->x_state = g_win_w - 132;
        c->x_mem = c->x_state - 68;
        c->x_cpu = c->x_mem - 58;
        c->x_ppid = 0;
        c->x_pages = 0;
        c->x_core = 0;
    } else {
        c->x_pid = 20;
        c->x_ppid = 64;
        c->x_name = 112;
        c->x_state = g_win_w - 106;
        c->x_core = c->x_state - 56;
        c->x_pages = c->x_core - 58;
        c->x_mem = c->x_pages - 62;
        c->x_cpu = c->x_mem - 58;
    }
}

static void draw_summary(hdesk_t *d, int cmp)
{
    if (cmp) return;
    char line[128];
    line[0] = 0;
    if (!g_sys_ok) {
        copy_name(line, sizeof(line), "SYSTEM SAMPLE N/A");
    } else {
        append_str(line, sizeof(line), "CPU ");
        append_int(line, sizeof(line), g_sys_cpu_pct);
        append_str(line, sizeof(line), "%   MEM ");
        append_int(line, sizeof(line), g_sys_mem_pct);
        append_str(line, sizeof(line), "%   RX ");
        append_rate(line, sizeof(line), g_sys_rx_bps);
        append_str(line, sizeof(line), "   TX ");
        append_rate(line, sizeof(line), g_sys_tx_bps);
    }
    draw_clipped(d, 22, 46, line, g_win_w - 44, 11, HUI_COLOR_MUTED);
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    int cmp = tasks_compact();
    int y0 = tasks_row_y0(), rh = tasks_row_h();
    int hdr = cmp ? 9 : 11;
    int row_px = cmp ? 9 : 13;
    tasks_cols_t c;
    tasks_cols(&c, cmp);
    int hx = cmp ? 6 : 10, hy = cmp ? 4 : 8;
    int hw = g_win_w - 2 * hx, hh = cmp ? 22 : 30;
    hdesk_fill_rect(d, hx, hy, hw, hh, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, hx, hy, hw, hh, 2, HUI_COLOR_BORDER);
    int hty = cmp ? 10 : 15;
    hui_draw_text_px(&d->surf, c.x_pid, hty, "PID", hdr, HUI_COLOR_ACCENT);
    if (!cmp) hui_draw_text_px(&d->surf, c.x_ppid, hty, "PPID", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, c.x_name, hty, "NAME", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, c.x_cpu, hty, "CPU", hdr, HUI_COLOR_ACCENT);
    hui_draw_text_px(&d->surf, c.x_mem, hty, "MEM", hdr, HUI_COLOR_ACCENT);
    if (!cmp) {
        hui_draw_text_px(&d->surf, c.x_pages, hty, "PAGES", hdr, HUI_COLOR_ACCENT);
        hui_draw_text_px(&d->surf, c.x_core, hty, "CORE", hdr, HUI_COLOR_ACCENT);
    }
    hui_draw_text_px(&d->surf, c.x_state, hty, "STATE", hdr, HUI_COLOR_ACCENT);

    draw_summary(d, cmp);

    if (g_rc < 0) {
        hui_draw_text_px(&d->surf, c.x_pid + 2, y0 + (cmp ? 4 : 12),
                         "TASK SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
    } else if (g_n == 0) {
        hui_draw_text_px(&d->surf, c.x_pid + 2, y0 + (cmp ? 4 : 12),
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
        int ty = y + (cmp ? 2 : 5);
        char nb[24];
        itoa(g_e[i].pid, nb, 10);
        hui_draw_text_px(&d->surf, c.x_pid, ty, nb, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        if (!cmp) {
            itoa(g_e[i].ppid, nb, 10);
            hui_draw_text_px(&d->surf, c.x_ppid, ty, nb, row_px, HUI_COLOR_MUTED);
        }
        int name_max = c.x_cpu - c.x_name - (cmp ? 6 : 10);
        if (name_max < 36) name_max = 36;
        draw_clipped_raw(d, c.x_name, ty, g_e[i].name, name_max, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        itoa(g_cpu_pct[i], nb, 10);
        int np = (int)strlen(nb);
        nb[np++] = '%'; nb[np] = 0;
        hui_draw_text_px(&d->surf, c.x_cpu, ty, nb, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        unsigned int mk = g_e[i].mem_kb;
        if (mk > 999999u) mk = 999999u;
        itoa((int)mk, nb, 10);
        np = (int)strlen(nb);
        nb[np++] = 'K'; nb[np] = 0;
        hui_draw_text_px(&d->surf, c.x_mem, ty, nb, row_px, HUI_COLOR_MUTED);
        if (!cmp) {
            itoa(g_e[i].mem_pages, nb, 10);
            hui_draw_text_px(&d->surf, c.x_pages, ty, nb, row_px, HUI_COLOR_MUTED);
            if (g_e[i].core >= 0) itoa(g_e[i].core, nb, 10);
            else { nb[0] = '-'; nb[1] = 0; }
            hui_draw_text_px(&d->surf, c.x_core, ty, nb, row_px, HUI_COLOR_MUTED);
        }
        const char *st = state_name(&g_e[i], cmp);
        uint32_t stc = state_color(&g_e[i]);
        if (sel && !(g_e[i].flags & (HEPU_TASK_FLAG_PROTECTED | HEPU_TASK_FLAG_STOPPING)))
            stc = HUI_COLOR_ACCENT;
        draw_clipped(d, c.x_state, ty, st, g_win_w - c.x_state - (cmp ? 8 : 14),
                     row_px, stc);
    }

    /* 底部状态 + REFRESH/END TASK 按钮 */
    int ebx, eby, ebw, ebh;
    tasks_end_rect(&ebx, &eby, &ebw, &ebh);
    int rbx, rby, rbw, rbh;
    tasks_refresh_rect(&rbx, &rby, &rbw, &rbh);
    int ft = cmp ? 9 : 12;
    int fty = eby + (cmp ? 5 : 7);
    int fw = rbx - (cmp ? 12 : 14) - 4;
    if (g_status[0] && g_ticks - g_status_ticks < 500) {
        draw_clipped(d, cmp ? 8 : 14, fty, g_status, fw, ft,
                     g_status_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    } else {
        char foot[96];
        copy_name(foot, sizeof(foot), hui_lang_is_zh() ? "任务 " : "TASKS ");
        append_int(foot, sizeof(foot), g_n);
        if (!cmp) append_str(foot, sizeof(foot), "   CPU DESC");
        draw_clipped_raw(d, cmp ? 8 : 14, fty, foot, fw, ft, HUI_COLOR_MUTED);
    }
    draw_button(d, rbx, rby, rbw, rbh, "REFRESH", 0);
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
        append_int(msg, sizeof(msg), pid);
        g_sel_pid = 0;
        g_sel = -1;
        set_status(msg, 0);
        g_prev_n = 0;   /* 结束进程后不复用旧 tick 基线 */
        refresh_tasks();
        g_need_draw = 1;
    } else {
        char msg[80];
        copy_name(msg, sizeof(msg), "END FAILED  RC=");
        append_int(msg, sizeof(msg), rc);
        set_status(msg, 1);
    }
}

int main(void)
{
    printf("[TASKS-GUI] start pid=%d abi=%u\n", getpid(), (unsigned)HEPU_TASK_ABI);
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
    printf("[TASKS-GUI] READY pid=%d procs=%d sys_ok=%d ncpu=%d\n",
           getpid(), g_n, g_sys_ok, g_sys_ok ? (int)g_sys_now.ncpu : 0);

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