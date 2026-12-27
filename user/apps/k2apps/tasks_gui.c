/* ============================================================================
 * HepuOS P2-1a — tasks_gui：Hepu Desktop Tasks（ring3）
 * 两页：Processes / Devices。
 *  Processes：任务快照 ABI 2（每进程 cpu_ticks / RSS mem_kb / core）+
 *   SYS_TASK_SAMPLE ABI 2（系统 busy ticks / 物理内存 / 网卡累计 / 线程计数）；
 *   规格行（OS/Kernel/核数/总内存/磁盘/uptime/线程）+ CPU/MEM/RX/TX 四条
 *   面积曲线（M_HIST 288，1Hz 采样）+ 按 CPU 降序的进程表（宽窗 8 列，
 *   compact 5 列）。行选择 END TASK 二次确认；P / END PID 输入 PID 结束。
 *  Devices：SYS_SYSTOOLS(267) 只读 DEV_SNAPSHOT，显示驱动名/分类/状态、
 *   PCI/USB/存储摘要；Up/Down/PgUp/PgDn/Home/End 滚动。
 * 所有数值来自内核真实采样，不伪造；RX/TX 无网卡/无流量时如实为 0。
 * 按键：Left/Right 或 1/2 切页；Up/Down 选行(进程页)/滚动(设备页)；
 *       K 结束选中行，P 输入 PID 结束；R 刷新；Esc 取消/退出。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_task.h"
#include "hepu_systools.h"
#include "version.h"

#define INIT_W 720
#define INIT_H 540
#define M_HIST 288

static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
static int g_ticks;
static int g_refresh_ticks;
static int g_need_draw;
static int g_tab;               /* 0=Processes 1=Devices */

/* 进程快照与每进程 CPU% */
static hepu_task_info_t g_e[HEPU_TASK_MAX];
static hepu_task_info_t g_tmp[HEPU_TASK_MAX]; /* 大缓冲放静态区，避免用户栈溢出 */
static int g_tmp_pct[HEPU_TASK_MAX];
static int g_cpu_pct[HEPU_TASK_MAX];
static int g_n;
static int g_rc;
static int g_sel = -1;
static int g_sel_pid;
static int g_proc_scroll;

/* 结束确认 / 输入 PID */
static int g_confirm;
static int g_confirm_mode;      /* 0=选中行 1=输入 PID */
static int g_confirm_pid;
static char g_confirm_name[32];
static int g_pid_mode;
static char g_pid_buf[8];
static int g_pid_len;
static char g_status[96];
static int g_status_err;
static int g_status_ticks = -10000;

/* 系统采样与历史曲线 */
static hepu_task_sample_t g_sys_prev;
static hepu_task_sample_t g_sys_now;
static int g_sys_ok;
static int g_sys_have_prev;
static int g_sys_cpu_pct;
static int g_sys_mem_pct;
static int g_sys_rx_bps;
static int g_sys_tx_bps;
static int g_sample_no;
static int g_cpu_hist[M_HIST];
static int g_mem_hist[M_HIST];
static int g_rx_hist[M_HIST];
static int g_tx_hist[M_HIST];
static int g_hist_count;
static int g_hist_ready;

/* 每进程上次 tick 基线 */
static int g_prev_n;
static int g_prev_pid[HEPU_TASK_MAX];
static uint64_t g_prev_ticks[HEPU_TASK_MAX];

/* 磁盘与设备只读快照 */
static hepu_sys_disk_t g_disk;
static int g_disk_ok;
static int g_disk_logged;
static int g_disk_pct = -1;
static hepu_sys_devices_t g_dev;
static int g_dev_ok;
static int g_dev_logged;
static int g_dev_scroll;

/* ---------------------------------------------------------------- 小工具 */
static void copy_name(char *d, int cap, const char *s)
{
    int i = 0;
    if (cap <= 0) return;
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

static void append_u64(char *d, int cap, uint64_t v)
{
    char nb[24];
    int n = 0;
    if (v == 0) nb[n++] = '0';
    while (v > 0 && n < 23) {
        nb[n++] = (char)('0' + (int)(v % 10ULL));
        v /= 10ULL;
    }
    while (n > 0 && (int)strlen(d) < cap - 1) {
        int l = (int)strlen(d);
        d[l] = nb[--n];
        d[l + 1] = 0;
    }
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

static uint32_t mix_color(uint32_t a, uint32_t b, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    return (uint32_t)((((ar * (100 - pct) + br * pct) / 100) << 16) |
                      (((ag * (100 - pct) + bg * pct) / 100) << 8) |
                      ((ab * (100 - pct) + bb * pct) / 100));
}

static void set_status(const char *s, int err)
{
    copy_name(g_status, sizeof(g_status), s);
    g_status_err = err;
    g_status_ticks = g_ticks;
    g_need_draw = 1;
}

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* ---------------------------------------------------------------- 布局 */
static int tasks_compact(void)
{
    /* P2-1a：宽窗需要容纳规格行 + 四条曲线 + 至少 4 行进程表。 */
    return g_win_w < 620 || g_win_h < 380;
}

static int footer_y(void) { return g_win_h - (tasks_compact() ? 24 : 40); }

/* P3 OPEN-DESK-TASKS-TINY-01：200% 三窗 TILE 的右列仅 167 逻辑 px。
 * 宽度 <300 时进程表降级为 PID / NAME / STATE 三列（隐藏 CPU、MEM），
 * 避免固定五列坐标在窄窗内互相叠字；高度 <150 时再收紧表头/行高以显示 2 行。 */
static int tasks_tiny_cols(void)
{
    return tasks_compact() && g_win_w < 300;
}

static int tasks_short_tiny(void)
{
    return tasks_tiny_cols() && g_win_h < 150;
}

static void tabs_geom(int *x, int *y, int *totw, int *h, int *gap)
{
    if (tasks_compact()) {
        *x = 6; *y = 4; *totw = g_win_w - 12; *h = 20; *gap = 4;
    } else {
        *x = 12; *y = 8; *totw = g_win_w - 24; *h = 28; *gap = 6;
    }
}

static void tab_rect(int idx, int *x, int *y, int *w, int *h)
{
    int tx, ty, tw, th, gap;
    tabs_geom(&tx, &ty, &tw, &th, &gap);
    int tabw = (tw - gap) / 2;
    *x = tx + idx * (tabw + gap);
    *y = ty;
    *w = tabw;
    *h = th;
}

static void proc_geom(int *spec_y, int *curves_y, int *curve_h, int *curve_step,
                      int *threads_y, int *hdr_y, int *hdr_h,
                      int *rows_y, int *row_h)
{
    if (tasks_short_tiny()) {
        *spec_y = -1; *curves_y = -1; *curve_h = 0; *curve_step = 0; *threads_y = -1;
        *hdr_y = 26; *hdr_h = 18; *rows_y = 44; *row_h = 15;
    } else if (tasks_compact()) {
        *spec_y = -1; *curves_y = -1; *curve_h = 0; *curve_step = 0; *threads_y = -1;
        *hdr_y = 28; *hdr_h = 22; *rows_y = 50; *row_h = 18;
    } else {
        *spec_y = 44; *curves_y = 66; *curve_h = 22; *curve_step = 24; *threads_y = 166;
        *hdr_y = 186; *hdr_h = 22; *rows_y = 210; *row_h = 28;
    }
}

static void dev_geom(int *sum_y, int *hdr_y, int *rows_y, int *row_h)
{
    if (tasks_short_tiny()) {
        /* hdr 37..55 + rows 55..83 可完整显示 2 行驱动（row_h=14）。 */
        *sum_y = 26; *hdr_y = 37; *rows_y = 55; *row_h = 14;
    } else if (tasks_compact()) {
        *sum_y = 30; *hdr_y = 46; *rows_y = 64; *row_h = 18;
    } else {
        *sum_y = 46; *hdr_y = 68; *rows_y = 88; *row_h = 24;
    }
}

static int proc_visible_rows(void)
{
    int sy, cy, ch, cs, ty, hy, hh, ry, rh;
    proc_geom(&sy, &cy, &ch, &cs, &ty, &hy, &hh, &ry, &rh);
    int avail = footer_y() - 4 - ry;
    int n = avail / rh;
    return n < 1 ? 1 : n;
}

static int dev_visible_rows(void)
{
    int sy, hy, ry, rh;
    dev_geom(&sy, &hy, &ry, &rh);
    int avail = footer_y() - 4 - ry;
    int n = avail / rh;
    return n < 1 ? 1 : n;
}

/* P2-2 后续：TILE 右列 338px 时旧 compact 按钮占 306px，页脚只剩 18px
 * （被下限 40px 强行撑开后 `TASKS 7` 仍被截成 `TASK`）。窄宽下按按钮
 * 实际文字宽度收紧右对齐按钮并缩到 9px 字，给页脚留出约 130px。 */
static int tasks_narrow(void)
{
    return tasks_compact() && g_win_w < 420;
}

/* 200% 缩放下 512x384 TILE 三窗时右列仅 167 逻辑 px：再降一档到 7px 字/6px
 * 内边距，三按钮总计约 128px，避免 END PID 被挤出窗口左边界。 */
static int tasks_narrow_tiny(void)
{
    return tasks_narrow() && g_win_w < 200;
}

static int tasks_narrow_px(void)
{
    return tasks_narrow_tiny() ? 7 : 9;
}

static int tasks_narrow_btn_w(const char *label)
{
    int w = hui_text_width_raw(label, tasks_narrow_px()) +
            (tasks_narrow_tiny() ? 6 : 16);
    int minw = tasks_narrow_tiny() ? 30 : 44;
    if (w < minw) w = minw;
    return w;
}

static void tasks_narrow_geom(int *pid_x, int *pid_w,
                              int *ref_x, int *ref_w,
                              int *end_x, int *end_w)
{
    int pw = tasks_narrow_btn_w("END PID");
    int rw = tasks_narrow_btn_w("REFRESH");
    int ew = tasks_narrow_btn_w("END TASK");
    int gap = tasks_narrow_tiny() ? 2 : 4;
    int rm = tasks_narrow_tiny() ? 4 : 6;
    int ex = g_win_w - rm - ew;
    int rx = ex - gap - rw;
    int px = rx - gap - pw;
    if (pid_x) *pid_x = px;
    if (pid_w) *pid_w = pw;
    if (ref_x) *ref_x = rx;
    if (ref_w) *ref_w = rw;
    if (end_x) *end_x = ex;
    if (end_w) *end_w = ew;
}

static void tasks_refresh_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_narrow()) {
        int rx, rw;
        tasks_narrow_geom(0, 0, &rx, &rw, 0, 0);
        *x = rx; *y = g_win_h - 24; *w = rw; *h = 20;
    } else if (tasks_compact()) {
        *x = g_win_w - 224; *y = g_win_h - 24; *w = 104; *h = 20;
    } else {
        *x = g_win_w - 280; *y = g_win_h - 40; *w = 126; *h = 30;
    }
}

static void tasks_end_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_narrow()) {
        int ex, ew;
        tasks_narrow_geom(0, 0, 0, 0, &ex, &ew);
        *x = ex; *y = g_win_h - 24; *w = ew; *h = 20;
    } else if (tasks_compact()) {
        *x = g_win_w - 114; *y = g_win_h - 24; *w = 106; *h = 20;
    } else {
        *x = g_win_w - 144; *y = g_win_h - 40; *w = 130; *h = 30;
    }
}

static void tasks_pid_rect(int *x, int *y, int *w, int *h)
{
    if (tasks_narrow()) {
        int px, pw;
        tasks_narrow_geom(&px, &pw, 0, 0, 0, 0);
        *x = px; *y = g_win_h - 24; *w = pw; *h = 20;
    } else if (tasks_compact()) {
        *x = g_win_w - 306; *y = g_win_h - 24; *w = 76; *h = 20;
    } else {
        *x = g_win_w - 386; *y = g_win_h - 40; *w = 100; *h = 30;
    }
}

/* ---------------------------------------------------------------- 采样 */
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

static void hist_push_all(int cpu, int mem, int rx, int tx)
{
    if (!g_hist_ready) {
        for (int i = 0; i < M_HIST; i++) {
            g_cpu_hist[i] = cpu;
            g_mem_hist[i] = mem;
            g_rx_hist[i] = rx;
            g_tx_hist[i] = tx;
        }
        g_hist_count = M_HIST;
        g_hist_ready = 1;
        return;
    }
    for (int i = M_HIST - 1; i > 0; i--) {
        g_cpu_hist[i] = g_cpu_hist[i - 1];
        g_mem_hist[i] = g_mem_hist[i - 1];
        g_rx_hist[i] = g_rx_hist[i - 1];
        g_tx_hist[i] = g_tx_hist[i - 1];
    }
    g_cpu_hist[0] = cpu;
    g_mem_hist[0] = mem;
    g_rx_hist[0] = rx;
    g_tx_hist[0] = tx;
    if (g_hist_count < M_HIST) g_hist_count++;
}

static void refresh_disk(int verbose)
{
    memset(&g_disk, 0, sizeof(g_disk));
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DISK_SNAPSHOT,
                           (uint64_t)(uintptr_t)&g_disk);
    g_disk_ok = (rc == 0 && g_disk.abi == HEPU_SYSTOOLS_ABI &&
                 g_disk.size == (uint32_t)sizeof(g_disk) &&
                 g_disk.fs_info_ok && g_disk.total_blocks > 0);
    g_disk_pct = -1;
    if (g_disk_ok && g_disk.total_blocks >= g_disk.free_blocks) {
        uint64_t used = g_disk.total_blocks - g_disk.free_blocks;
        g_disk_pct = (int)((used * 100ULL + g_disk.total_blocks / 2ULL) /
                           g_disk.total_blocks);
    }
    if (verbose || !g_disk_logged) {
        printf("[TASKS-GUI] disk rc=%d ok=%d pct=%d total_blocks=%d block_size=%u\n",
               rc, g_disk_ok, g_disk_pct, (int)g_disk.total_blocks,
               (unsigned)g_disk.block_size);
        g_disk_logged = 1;
    }
    g_need_draw = 1;
}

static int refresh_devices(int verbose)
{
    memset(&g_dev, 0, sizeof(g_dev));
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DEV_SNAPSHOT,
                           (uint64_t)(uintptr_t)&g_dev);
    g_dev_ok = (rc == 0 && g_dev.abi == HEPU_SYSTOOLS_ABI &&
                g_dev.size == (uint32_t)sizeof(g_dev));
    int n = g_dev_ok ? (int)g_dev.drivers_returned : 0;
    int rows = dev_visible_rows();
    int max = n > rows ? n - rows : 0;
    g_dev_scroll = clamp_int(g_dev_scroll, 0, max);
    if (verbose || !g_dev_logged) {
        printf("[TASKS-GUI] devices rc=%d ok=%d pci=%u drv=%u/%u ret=%u usb=%d kbd=%d mouse=%d storage=%d init=%d\n",
               rc, g_dev_ok, (unsigned)g_dev.pci_count,
               (unsigned)g_dev.driver_active, (unsigned)g_dev.driver_count,
               (unsigned)g_dev.drivers_returned, g_dev.usb_devices,
               g_dev.usb_kbd, g_dev.usb_mouse, g_dev.storage_backend,
               g_dev.storage_initialized);
        g_dev_logged = 1;
    }
    g_need_draw = 1;
    return g_dev_ok;
}

static void refresh_tasks(void)
{
    hepu_task_info_t *tmp = g_tmp;
    int *tmp_pct = g_tmp_pct;
    uint64_t now_ms = 0;
    int have_now = 0;
    int dt_ms_ok = 0;
    uint64_t dt_ms = 0;

    memset(tmp, 0, sizeof(tmp));
    for (int i = 0; i < (int)HEPU_TASK_MAX; i++) tmp_pct[i] = 0;

    /* 1) 系统原始采样：uptime / busy ticks / 物理内存 / 网卡 / 线程。 */
    memset(&g_sys_now, 0, sizeof(g_sys_now));
    int sr = (int)syscall1(SYS_TASK_SAMPLE, (uint64_t)(uintptr_t)&g_sys_now);
    if (sr == 0 && g_sys_now.abi == HEPU_TASK_SAMPLE_ABI &&
        g_sys_now.size == (uint32_t)sizeof(g_sys_now)) {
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
        int first_hist = 0;
        if (!g_sys_have_prev) {
            g_sys_prev = g_sys_now;
            g_sys_have_prev = 1;
            g_sys_cpu_pct = 0;
            g_sys_rx_bps = 0;
            g_sys_tx_bps = 0;
            first_hist = 1;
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
        if (first_hist) {
            hist_push_all(g_sys_cpu_pct, g_sys_mem_pct,
                          g_sys_rx_bps, g_sys_tx_bps);
        } else if (dt_ms_ok) {
            hist_push_all(g_sys_cpu_pct, g_sys_mem_pct,
                          g_sys_rx_bps, g_sys_tx_bps);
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

    /* 3) 每进程 CPU%：两次采样的 tick 差 / 墙钟差，单进程上限 100%。 */
    for (int i = 0; i < nn; i++) {
        int found = 0;
        uint64_t prev = old_ticks_for(tmp[i].pid, &found);
        int pct = 0;
        if (dt_ms_ok && found && tmp[i].cpu_ticks >= prev) {
            uint64_t d = tmp[i].cpu_ticks - prev;
            uint64_t p = (d * 100ULL + dt_ms / 2ULL) / dt_ms;
            if (p > 100ULL) p = 100ULL;
            pct = (int)p;
        } else if (!dt_ms_ok) {
            pct = old_cpu_pct_for(tmp[i].pid);
        }
        tmp_pct[i] = pct;
    }

    /* 4) 按 CPU% 降序（同值 PID 升序）。 */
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
    int rows = proc_visible_rows();
    int maxs = g_n > rows ? g_n - rows : 0;
    g_proc_scroll = clamp_int(g_proc_scroll, 0, maxs);
    if (g_sel >= 0) {
        if (g_sel < g_proc_scroll) g_proc_scroll = g_sel;
        else if (g_sel >= g_proc_scroll + rows) g_proc_scroll = g_sel - rows + 1;
        g_proc_scroll = clamp_int(g_proc_scroll, 0, maxs);
    }

    refresh_disk(0);

    g_refresh_ticks = g_ticks;
    g_need_draw = 1;

    if (have_now) {
        g_sample_no++;
        int top_pid = g_n > 0 ? g_e[0].pid : 0;
        int top_cpu = g_n > 0 ? g_cpu_pct[0] : 0;
        printf("[TASKS-GUI] sample #%d cpu=%d mem=%d rx=%d tx=%d procs=%d top_pid=%d top_cpu=%d threads=%d/%d\n",
               g_sample_no, g_sys_cpu_pct, g_sys_mem_pct, g_sys_rx_bps, g_sys_tx_bps,
               g_n, top_pid, top_cpu, (int)g_sys_now.threads_total,
               (int)g_sys_now.threads_active);
    } else {
        printf("[TASKS-GUI] sample FAILED rc=%d procs=%d\n", sr, g_n);
    }
}

/* ---------------------------------------------------------------- 绘制基础 */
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

static void draw_button_px(hdesk_t *d, int x, int y, int w, int h, const char *label,
                           int primary, int px)
{
    hdesk_fill_rect(d, x, y, w, h, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - px + 1) / 2, w, label, px,
                            primary ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

static void draw_clipped(hdesk_t *d, int x, int y, const char *s, int maxw,
                         int px, uint32_t color)
{
    char tmp[160];
    int i = 0;
    for (; s && s[i] && i < 150; i++) tmp[i] = s[i];
    tmp[i] = 0;
    if (maxw < 12) maxw = 12;
    while (i > 1 && hui_text_width(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px(&d->surf, x, y, tmp, px, color);
}

static void draw_clipped_raw(hdesk_t *d, int x, int y, const char *s, int maxw,
                             int px, uint32_t color)
{
    char tmp[128];
    int i = 0;
    for (; s && s[i] && i < 120; i++) tmp[i] = s[i];
    tmp[i] = 0;
    if (maxw < 12) maxw = 12;
    while (i > 1 && hui_text_width_raw(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    hui_draw_text_px_raw(&d->surf, x, y, tmp, px, color);
}

static const char *tab_label(int i)
{
    if (hui_lang_is_zh()) return i ? "设备" : "进程";
    return i ? "Devices" : "Processes";
}

static void draw_tabs(hdesk_t *d)
{
    int cmp = tasks_compact();
    int fs = cmp ? 10 : 13;
    for (int i = 0; i < 2; i++) {
        int x, y, w, h;
        tab_rect(i, &x, &y, &w, &h);
        int on = (g_tab == i);
        hdesk_fill_rect(d, x, y, w, h, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
        hdesk_draw_frame(d, x, y, w, h, 2, on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        hui_draw_text_center_px(&d->surf, x, y + (h - fs) / 2 + 1, w, tab_label(i), fs,
                                on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
    }
}

static void draw_curve(hdesk_t *d, int x, int y, int w, int h,
                       const int *hist, int maxv, uint32_t color)
{
    if (maxv <= 0) maxv = 1;
    uint32_t bg = HUI_COLOR_FIELD;
    hdesk_fill_rect(d, x, y, w, h, bg);
    hdesk_draw_frame(d, x, y, w, h, 1, HUI_COLOR_BORDER);
    for (int q = 1; q <= 3; q++) {
        int gy = y + h - 2 - (h - 4) * q / 4;
        hdesk_fill_rect(d, x + 2, gy, w - 4, 1, mix_color(bg, HUI_COLOR_BORDER, 55));
    }
    int cols = (w - 6) / 2;
    int n = g_hist_count;
    if (n > cols) n = cols;
    for (int i = 0; i < n; i++) {
        int v = hist[i];
        if (v > maxv) v = maxv;
        if (v < 0) v = 0;
        int bh = (v * (h - 4)) / maxv;
        if (bh < 2) bh = 2;
        int px = x + w - 3 - i * 2;
        if (px < x + 2) break;
        uint32_t fill = (v > 0) ? mix_color(bg, color, 45) : mix_color(bg, color, 22);
        uint32_t top = (v > 0) ? color : mix_color(bg, color, 45);
        hdesk_fill_rect(d, px, y + h - 2 - bh, 2, bh, fill);
        hdesk_fill_rect(d, px, y + h - 2 - bh, 2, 1, top);
    }
}

static void draw_specs_and_curves(hdesk_t *d)
{
    int spec_y, curves_y, ch, cs, threads_y, hy, hh, ry, rh;
    proc_geom(&spec_y, &curves_y, &ch, &cs, &threads_y, &hy, &hh, &ry, &rh);
    int x0 = 16, x1 = g_win_w - 16;
    int cw = x1 - x0;
    char l1[160];
    uint32_t mc = HUI_COLOR_MUTED;

    /* 规格行：OS / Kernel / cores / 总内存 / 磁盘 + 右对齐 uptime。 */
    l1[0] = 0;
    if (!g_sys_ok) {
        copy_name(l1, sizeof(l1), "SYSTEM SAMPLE N/A");
    } else {
        append_str(l1, sizeof(l1), "Hepu OS v" HEPU_OS_VERSION "  |  Kernel 64-bit SMP  |  ");
        append_int(l1, sizeof(l1), (int)(g_sys_now.ncpu ? g_sys_now.ncpu : 1));
        append_str(l1, sizeof(l1), (g_sys_now.ncpu == 1) ? " core  |  " : " cores  |  ");
        append_u64(l1, sizeof(l1), g_sys_now.mem_total_bytes / 1048576ULL);
        append_str(l1, sizeof(l1), " MB  |  DSK ");
        if (g_disk_pct >= 0) {
            append_int(l1, sizeof(l1), g_disk_pct);
            append_str(l1, sizeof(l1), "%");
        } else {
            append_str(l1, sizeof(l1), "--");
        }
    }
    char up[24];
    up[0] = 0;
    append_str(up, sizeof(up), "UP ");
    append_u64(up, sizeof(up), (g_sys_now.uptime_ms / 1000ULL));
    append_str(up, sizeof(up), "s");
    int upw = hui_text_width(up, 11);
    draw_clipped(d, x0, spec_y, l1, cw - upw - 12, 11, mc);
    hui_draw_text_px(&d->surf, x1 - upw, spec_y, up, 11, mc);

    /* 四条曲线：同一标签列 + 当前值 + 24px 高面积图。 */
    int gx = x0 + 112;
    int gw = cw - 112;
    if (gw < 80) gw = 80;
    char v[24];
    int y = curves_y;
    v[0] = 0; append_int(v, sizeof(v), g_sys_cpu_pct); append_str(v, sizeof(v), "%");
    hui_draw_text_px(&d->surf, x0, y + 5, "CPU", 11, mc);
    hui_draw_text_px(&d->surf, x0 + 40, y + 5, v, 11, 0x52C41A);
    draw_curve(d, gx, y, gw, ch, g_cpu_hist, 100, 0x52C41A);
    y += cs;

    v[0] = 0; append_int(v, sizeof(v), g_sys_mem_pct); append_str(v, sizeof(v), "%");
    hui_draw_text_px(&d->surf, x0, y + 5, "MEM", 11, mc);
    hui_draw_text_px(&d->surf, x0 + 40, y + 5, v, 11, 0x9C6ADE);
    draw_curve(d, gx, y, gw, ch, g_mem_hist, 100, 0x9C6ADE);
    y += cs;

    v[0] = 0; append_rate(v, sizeof(v), g_sys_rx_bps);
    hui_draw_text_px(&d->surf, x0, y + 5, "RX", 11, mc);
    hui_draw_text_px(&d->surf, x0 + 40, y + 5, v, 11, 0x4A9EEC);
    draw_curve(d, gx, y, gw, ch, g_rx_hist, 65536, 0x4A9EEC);
    y += cs;

    v[0] = 0; append_rate(v, sizeof(v), g_sys_tx_bps);
    hui_draw_text_px(&d->surf, x0, y + 5, "TX", 11, mc);
    hui_draw_text_px(&d->surf, x0 + 40, y + 5, v, 11, 0xE0A44E);
    draw_curve(d, gx, y, gw, ch, g_tx_hist, 65536, 0xE0A44E);

    /* 线程/进程规格行。 */
    char tbuf[96];
    tbuf[0] = 0;
    append_str(tbuf, sizeof(tbuf), "THREADS ");
    append_int(tbuf, sizeof(tbuf), g_sys_ok ? (int)g_sys_now.threads_total : 0);
    append_str(tbuf, sizeof(tbuf), "  ACTIVE ");
    append_int(tbuf, sizeof(tbuf), g_sys_ok ? (int)g_sys_now.threads_active : 0);
    append_str(tbuf, sizeof(tbuf), "  PROCS ");
    append_int(tbuf, sizeof(tbuf), g_sys_ok ? (int)g_sys_now.proc_count : g_n);
    draw_clipped(d, x0, threads_y, tbuf, cw, 11, mc);
}

/* 列几何：compact 保留 PID/NAME/CPU/MEM/STATE；宽窗追加 PPID/PAGES/CORE。 */
typedef struct {
    int x_pid, x_ppid, x_name, x_name_end, x_cpu, x_mem, x_pages, x_core, x_state;
} tasks_cols_t;

static void tasks_cols(tasks_cols_t *c, int cmp)
{
    if (tasks_tiny_cols()) {
        /* 三列降级：PID / NAME / STATE；CPU、MEM 让位给进程名与状态。 */
        c->x_pid = 8;
        c->x_name = 30;
        c->x_state = g_win_w - 36;
        c->x_name_end = c->x_state - 6;
        c->x_cpu = -1;
        c->x_mem = -1;
        c->x_ppid = 0;
        c->x_pages = 0;
        c->x_core = 0;
    } else if (cmp) {
        c->x_pid = 8;
        c->x_name = 38;
        c->x_state = g_win_w - 78;
        c->x_mem = c->x_state - 66;
        c->x_cpu = c->x_mem - 56;
        c->x_name_end = c->x_cpu - 6;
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
        c->x_name_end = c->x_cpu - 10;
    }
}

static int tasks_row_y0(void)
{
    int sy, cy, ch, cs, ty, hy, hh, ry, rh;
    proc_geom(&sy, &cy, &ch, &cs, &ty, &hy, &hh, &ry, &rh);
    return ry;
}

static int tasks_row_h_cur(void)
{
    int sy, cy, ch, cs, ty, hy, hh, ry, rh;
    proc_geom(&sy, &cy, &ch, &cs, &ty, &hy, &hh, &ry, &rh);
    return rh;
}

static int tasks_list_bottom(void)
{
    int lim = tasks_row_y0() + proc_visible_rows() * tasks_row_h_cur();
    int vis = footer_y() - 4;
    return lim < vis ? lim : vis;
}

static void draw_process_page(hdesk_t *d)
{
    int cmp = tasks_compact();
    int x0 = cmp ? 8 : 16;
    int x1 = g_win_w - x0;
    int hx = cmp ? 6 : 10;
    int hw = g_win_w - 2 * hx;
    int sy, cy, ch, cs, ty, hy, hh, ry, rh;
    proc_geom(&sy, &cy, &ch, &cs, &ty, &hy, &hh, &ry, &rh);
    int tiny_cols = tasks_tiny_cols();
    int hdr = tiny_cols ? 8 : (cmp ? 9 : 11);
    int row_px = tiny_cols ? 8 : (cmp ? 9 : 13);
    uint32_t hc = HUI_COLOR_ACCENT;
    tasks_cols_t c;
    tasks_cols(&c, cmp);

    if (!cmp) draw_specs_and_curves(d);

    /* 表头 */
    hdesk_fill_rect(d, hx, hy, hw, hh, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, hx, hy, hw, hh, 2, HUI_COLOR_BORDER);
    int hty = hy + (hh - hdr) / 2;
    hui_draw_text_px(&d->surf, c.x_pid, hty, "PID", hdr, hc);
    if (!cmp) hui_draw_text_px(&d->surf, c.x_ppid, hty, "PPID", hdr, hc);
    hui_draw_text_px(&d->surf, c.x_name, hty, "NAME", hdr, hc);
    if (!tiny_cols) {
        hui_draw_text_px(&d->surf, c.x_cpu, hty, "CPU", hdr, hc);
        hui_draw_text_px(&d->surf, c.x_mem, hty, "MEM", hdr, hc);
    }
    if (!cmp) {
        hui_draw_text_px(&d->surf, c.x_pages, hty, "PAGES", hdr, hc);
        hui_draw_text_px(&d->surf, c.x_core, hty, "CORE", hdr, hc);
    }
    hui_draw_text_px(&d->surf, c.x_state, hty, "STATE", hdr, hc);

    if (g_rc < 0) {
        hui_draw_text_px(&d->surf, c.x_pid + 2, ry + (cmp ? 4 : 12),
                         "TASK SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
    } else if (g_n == 0) {
        hui_draw_text_px(&d->surf, c.x_pid + 2, ry + (cmp ? 4 : 12),
                         "NO USER PROCESS", cmp ? 10 : 14, HUI_COLOR_MUTED);
    }

    int rows = proc_visible_rows();
    for (int v = 0; v < rows; v++) {
        int i = g_proc_scroll + v;
        if (i >= g_n) break;
        int y = ry + v * rh;
        if (y + rh - 2 > footer_y() - 4) break;
        int sel = (i == g_sel);
        hdesk_fill_rect(d, hx, y, hw, rh - 2,
                        sel ? HUI_COLOR_BTN : ((v & 1) ? HUI_COLOR_ROW_ALT : HUI_COLOR_ROW));
        if (sel) hdesk_draw_frame(d, hx, y, hw, rh - 2, 2, HUI_COLOR_ACCENT);
        int ty2 = y + (rh - 2 - row_px) / 2 + 1;
        char nb[24];
        itoa(g_e[i].pid, nb, 10);
        hui_draw_text_px(&d->surf, c.x_pid, ty2, nb, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        if (!cmp) {
            itoa(g_e[i].ppid, nb, 10);
            hui_draw_text_px(&d->surf, c.x_ppid, ty2, nb, row_px, HUI_COLOR_MUTED);
        }
        int name_max = c.x_name_end - c.x_name;
        if (name_max < 12) name_max = 12;
        draw_clipped_raw(d, c.x_name, ty2, g_e[i].name, name_max, row_px,
                         sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
        if (!tiny_cols) {
            itoa(g_cpu_pct[i], nb, 10);
            int np = (int)strlen(nb);
            nb[np++] = '%'; nb[np] = 0;
            hui_draw_text_px(&d->surf, c.x_cpu, ty2, nb, row_px,
                             sel ? HUI_COLOR_ACCENT : HUI_COLOR_TEXT);
            unsigned int mk = g_e[i].mem_kb;
            if (mk > 999999u) mk = 999999u;
            itoa((int)mk, nb, 10);
            np = (int)strlen(nb);
            nb[np++] = 'K'; nb[np] = 0;
            hui_draw_text_px(&d->surf, c.x_mem, ty2, nb, row_px, HUI_COLOR_MUTED);
        }
        if (!cmp) {
            itoa(g_e[i].mem_pages, nb, 10);
            hui_draw_text_px(&d->surf, c.x_pages, ty2, nb, row_px, HUI_COLOR_MUTED);
            if (g_e[i].core >= 0) itoa(g_e[i].core, nb, 10);
            else { nb[0] = '-'; nb[1] = 0; }
            hui_draw_text_px(&d->surf, c.x_core, ty2, nb, row_px, HUI_COLOR_MUTED);
        }
        const char *st = state_name(&g_e[i], cmp);
        uint32_t stc = state_color(&g_e[i]);
        if (sel && !(g_e[i].flags & (HEPU_TASK_FLAG_PROTECTED | HEPU_TASK_FLAG_STOPPING)))
            stc = HUI_COLOR_ACCENT;
        draw_clipped(d, c.x_state, ty2, st, g_win_w - c.x_state - (cmp ? 8 : 14),
                     row_px, stc);
    }

    if (g_n > rows) {
        int maxs = g_n - rows;
        int tx = g_win_w - (cmp ? 4 : 7);
        int ty0 = ry, ty1 = footer_y() - 6;
        int th = ty1 - ty0;
        if (th > 8) {
            hdesk_fill_rect(d, tx, ty0, 2, th, mix_color(HUI_COLOR_WINDOW, HUI_COLOR_BORDER, 40));
            int bh = th * rows / g_n;
            if (bh < 8) bh = 8;
            int by = ty0 + (th - bh) * g_proc_scroll / (maxs ? maxs : 1);
            hdesk_fill_rect(d, tx, by, 2, bh, HUI_COLOR_ACCENT);
        }
    }
    (void)x0; (void)x1;
}

static void draw_devices_page(hdesk_t *d)
{
    int cmp = tasks_compact();
    int x0 = cmp ? 8 : 16;
    int x1 = g_win_w - x0;
    int cw = x1 - x0;
    int tiny_cols = tasks_tiny_cols();
    int sum_y, hy, ry, rh;
    dev_geom(&sum_y, &hy, &ry, &rh);
    int hdr = tiny_cols ? 7 : (cmp ? 9 : 11);
    int row_px = tiny_cols ? 7 : (cmp ? 9 : 13);
    int sfnt = tiny_cols ? 8 : (cmp ? 10 : 11);
    uint32_t mc = HUI_COLOR_MUTED;

    if (!g_dev_ok) {
        draw_clipped(d, x0, sum_y + 4, "DEVICE SNAPSHOT FAILED", cw, cmp ? 10 : 14,
                     HUI_COLOR_ERR);
        return;
    }
    char s[160];
    s[0] = 0;
    if (tiny_cols) {
        /* 167px 窄窗：保留最关键的驱动/总线计数，PROC 仅在放得下时追加。 */
        append_str(s, sizeof(s), "DRV ");
        append_int(s, sizeof(s), (int)g_dev.driver_active);
        append_str(s, sizeof(s), "/");
        append_int(s, sizeof(s), (int)g_dev.driver_count);
        append_str(s, sizeof(s), "  PCI ");
        append_int(s, sizeof(s), (int)g_dev.pci_count);
        append_str(s, sizeof(s), "  USB ");
        append_int(s, sizeof(s), (int)g_dev.usb_devices);
        int base_len = (int)strlen(s);
        append_str(s, sizeof(s), "  PROC ");
        append_int(s, sizeof(s), g_n);
        if (hui_text_width_raw(s, sfnt) > cw) s[base_len] = 0;
    } else {
        append_str(s, sizeof(s), "DRIVERS ");
        append_int(s, sizeof(s), (int)g_dev.driver_count);
        append_str(s, sizeof(s), "  ACTIVE ");
        append_int(s, sizeof(s), (int)g_dev.driver_active);
        append_str(s, sizeof(s), "  PCI ");
        append_int(s, sizeof(s), (int)g_dev.pci_count);
        append_str(s, sizeof(s), "  USB ");
        append_int(s, sizeof(s), (int)g_dev.usb_devices);
        append_str(s, sizeof(s), "  STORAGE ");
        append_str(s, sizeof(s), g_dev.storage_backend == 1 ? "USB" :
                     (g_dev.storage_initialized ? "ATA/IDE" : "N/A"));
        append_str(s, sizeof(s), "  PROC ");
        append_int(s, sizeof(s), g_n);
    }
    draw_clipped(d, x0, sum_y, s, cw, sfnt, mc);

    /* 表头：compact 按可用宽度分配列，tiny 三列均落在窗内。 */
    int cat_x, state_x;
    if (tiny_cols) {
        /* 167px 下 7px 字、2px 列距：DRIVER 66 + CATEGORY 49 + STATE 32
         * （其余宽度 DRIVER 列自适应吃余量），PS/2 Keyboard/Mouse、
         * CATEGORY、ACTIVE 均可完整显示。 */
        state_x = g_win_w - 40;
        cat_x = state_x - 49 - 2;
    } else if (cmp) {
        state_x = g_win_w - 47;
        cat_x = state_x - 154;
    } else {
        cat_x = 220;
        state_x = 420;
    }
    hdesk_fill_rect(d, cmp ? 6 : 10, hy, g_win_w - (cmp ? 12 : 20),
                    cmp ? 18 : 20, HUI_COLOR_FIELD);
    hdesk_draw_frame(d, cmp ? 6 : 10, hy, g_win_w - (cmp ? 12 : 20),
                     cmp ? 18 : 20, 2, HUI_COLOR_BORDER);
    int hty = hy + ((cmp ? 18 : 20) - hdr) / 2;
    int colgap = tiny_cols ? 2 : 6;
    hui_draw_text_px(&d->surf, x0, hty, "DRIVER", hdr, HUI_COLOR_ACCENT);
    draw_clipped(d, cat_x, hty, "CATEGORY", state_x - cat_x - colgap, hdr, HUI_COLOR_ACCENT);
    draw_clipped(d, state_x, hty, "STATE", cw - (state_x - x0), hdr, HUI_COLOR_ACCENT);

    int n = (int)g_dev.drivers_returned;
    if (n > (int)HEPU_SYS_DRV_MAX) n = (int)HEPU_SYS_DRV_MAX;
    int rows = dev_visible_rows();
    int maxs = n > rows ? n - rows : 0;
    g_dev_scroll = clamp_int(g_dev_scroll, 0, maxs);
    if (n == 0) {
        draw_clipped(d, x0, ry + 4, "NO DRIVERS REGISTERED", cw, cmp ? 10 : 14, mc);
    }
    for (int v = 0; v < rows; v++) {
        int i = g_dev_scroll + v;
        if (i >= n) break;
        int y = ry + v * rh;
        if (y + rh - 2 > footer_y() - 4) break;
        hepu_sys_drv_t *dv = &g_dev.drivers[i];
        uint32_t sc = HUI_COLOR_TEXT;
        if (strcmp(dv->state, "ACTIVE") == 0) sc = HUI_COLOR_OK;
        else if (strcmp(dv->state, "ERROR") == 0) sc = HUI_COLOR_ERR;
        int ty = y + (rh - 2 - row_px) / 2 + 1;
        draw_clipped_raw(d, x0, ty, dv->name, cat_x - x0 - colgap, row_px, sc);
        draw_clipped_raw(d, cat_x, ty, dv->category, state_x - cat_x - colgap, row_px, HUI_COLOR_TEXT);
        draw_clipped_raw(d, state_x, ty, dv->state, x1 - state_x, row_px, sc);
    }
    if (n > rows) {
        int tx = g_win_w - (cmp ? 4 : 7);
        int ty0 = ry, ty1 = footer_y() - 6;
        int th = ty1 - ty0;
        if (th > 8) {
            hdesk_fill_rect(d, tx, ty0, 2, th, mix_color(HUI_COLOR_WINDOW, HUI_COLOR_BORDER, 40));
            int bh = th * rows / n;
            if (bh < 8) bh = 8;
            int by = ty0 + (th - bh) * g_dev_scroll / (maxs ? maxs : 1);
            hdesk_fill_rect(d, tx, by, 2, bh, HUI_COLOR_ACCENT);
        }
    }
}

/* P3 OPEN-DESK-TASKS-TINY-01：167x111 等微小窗下确认框不再强制 240x150
 * 撑出窗口，改为贴窗内边距的紧凑版；绘制与命中共用同一套几何。 */
static int confirm_tiny(void)
{
    return g_win_w < 240 || g_win_h < 150;
}

static void confirm_geom(int *x, int *y, int *w, int *h)
{
    if (confirm_tiny()) {
        int ww = g_win_w - 8;
        int hh = g_win_h - 8;
        if (ww < 40) ww = 40;
        if (hh < 48) hh = 48;
        *x = (g_win_w - ww) / 2;
        *y = (g_win_h - hh) / 2;
        if (*x < 0) *x = 0;
        if (*y < 0) *y = 0;
        *w = ww;
        *h = hh;
        return;
    }
    int ww = 420, hh = 176;
    if (ww > g_win_w - 12) ww = g_win_w - 12;
    if (hh > g_win_h - 12) hh = g_win_h - 12;
    if (ww < 240) ww = 240;
    if (hh < 150) hh = 150;
    *x = (g_win_w - ww) / 2;
    *y = (g_win_h - hh) / 2;
    if (*x < 0) *x = 0;
    if (*y < 0) *y = 0;
    *w = ww;
    *h = hh;
}

static void confirm_btn_geom(int x, int y, int w, int h,
                             int *cxx, int *cyy, int *cww, int *chh,
                             int *exx, int *eyy, int *eww, int *ehh)
{
    if (confirm_tiny()) {
        int bw = (w - 20) / 2;
        if (bw < 24) bw = 24;
        int by = y + h - 24;
        *cxx = x + 8; *cyy = by; *cww = bw; *chh = 20;
        *exx = x + w - 8 - bw; *eyy = by; *eww = bw; *ehh = 20;
    } else {
        *cxx = x + w - 250; *cyy = y + h - 48; *cww = 112; *chh = 30;
        *exx = x + w - 126; *eyy = y + h - 48; *eww = 112; *ehh = 30;
    }
}

static void draw_confirm(hdesk_t *d)
{
    if (!g_confirm) return;
    int x, y, w, h;
    confirm_geom(&x, &y, &w, &h);
    int cxx, cyy, cww, chh, exx, eyy, eww, ehh;
    confirm_btn_geom(x, y, w, h, &cxx, &cyy, &cww, &chh, &exx, &eyy, &eww, &ehh);
    hdesk_fill_rect(d, x, y, w, h, HUI_COLOR_WINDOW);
    hdesk_draw_frame(d, x, y, w, h, 2, HUI_COLOR_ERR);
    const char *title = g_confirm_mode ? "END PID?" : "END TASK?";
    char line[96];
    copy_name(line, sizeof(line), hui_tr("PID "));
    char nb[16];
    itoa(g_confirm_pid, nb, 10);
    int p = (int)strlen(line);
    for (int i = 0; nb[i] && p < 90; i++) line[p++] = nb[i];
    line[p] = 0;
    if (confirm_tiny()) {
        int px = 8;
        hui_draw_text_px(&d->surf, x + 8, y + 6, title, 11, HUI_COLOR_ERR);
        hui_draw_text_px(&d->surf, x + 8, y + 22, line, px, HUI_COLOR_TEXT);
        draw_clipped_raw(d, x + 8, y + 32, g_confirm_name, w - 16, 9, HUI_COLOR_ACCENT);
        draw_clipped(d, x + 8, y + 45, "UNSAVED DATA MAY BE LOST",
                     w - 16, 7, HUI_COLOR_MUTED);
        draw_button_px(d, cxx, cyy, cww, chh, "CANCEL", 0, px);
        draw_button_px(d, exx, eyy, eww, ehh, "END TASK", 1, px);
        return;
    }
    hui_draw_text_px(&d->surf, x + 20, y + 16, title, 17, HUI_COLOR_ERR);
    hui_draw_text_px(&d->surf, x + 20, y + 52, line, 14, HUI_COLOR_TEXT);
    draw_clipped_raw(d, x + 20, y + 76, g_confirm_name, w - 40, 15, HUI_COLOR_ACCENT);
    const char *warn = "Forces the process to stop. Unsaved data may be lost.";
    if (hui_text_width_raw(warn, 12) > w - 40)
        warn = "Process stops. Unsaved data may be lost.";
    draw_clipped(d, x + 20, y + 106, warn, w - 40, 12, HUI_COLOR_MUTED);
    draw_button_px(d, cxx, cyy, cww, chh, "CANCEL", 0, 13);
    draw_button_px(d, exx, eyy, eww, ehh, "END TASK", 1, 13);
}

static void draw_footer(hdesk_t *d)
{
    int cmp = tasks_compact();
    int rbx, rby, rbw, rbh;
    tasks_refresh_rect(&rbx, &rby, &rbw, &rbh);
    int ebx = 0, eby = 0, ebw = 0, ebh = 0, pbx = 0, pby = 0, pbw = 0, pbh = 0;
    if (g_tab == 0) {
        tasks_end_rect(&ebx, &eby, &ebw, &ebh);
        tasks_pid_rect(&pbx, &pby, &pbw, &pbh);
    }
    int tiny = tasks_narrow_tiny();
    int x0 = tiny ? 4 : (cmp ? 8 : 14);
    int ft = cmp ? 9 : 12;
    int bpx = tasks_narrow() ? tasks_narrow_px() : (cmp ? 10 : 13);
    int fy = footer_y() + (cmp ? 5 : 7);
    int right = (g_tab == 0 ? pbx : rbx) - (tiny ? 2 : 6);
    int fw = right - x0;
    if (fw < 0) fw = 0;
    int text_ok = fw >= 28;

    if (tiny && g_pid_mode) {
        /* 167px 窗页脚左侧只剩约 27px，PID 输入态改为整行提示并暂代按钮行，
         * 否则输入数字完全不可见（盲输）。 */
        char pb[48];
        pb[0] = 0;
        append_str(pb, sizeof(pb), "PID ");
        append_str(pb, sizeof(pb), g_pid_buf);
        append_str(pb, sizeof(pb), "_");
        int px = 8;
        int fullw = g_win_w - 2 * x0;
        const char *tail = "  ENTER=END  ESC";
        if (hui_text_width_raw(pb, px) + hui_text_width_raw(tail, px) <= fullw)
            append_str(pb, sizeof(pb), tail);
        else if (hui_text_width_raw(pb, px) + hui_text_width_raw("  ESC", px) <= fullw)
            append_str(pb, sizeof(pb), "  ESC");
        draw_clipped(d, x0, fy, pb, fullw, px, HUI_COLOR_ACCENT);
        return;
    }
    /* tiny 窗状态提示改画到表格与按钮之间的空带，整行可读，不再被按钮挤成
     * 半截（如 END CANCELLED 截成 END CANCEL）。 */
    if (tiny && g_status[0] && g_ticks - g_status_ticks < 500) {
        int sy = footer_y() - 15;
        hdesk_fill_rect(d, 4, sy, g_win_w - 8, 14, HUI_COLOR_FIELD);
        draw_clipped(d, 8, sy + 3, g_status, g_win_w - 16, 8,
                     g_status_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    }
    if (g_pid_mode) {
        char pb[48];
        pb[0] = 0;
        if (cmp) {
            append_str(pb, sizeof(pb), "PID ");
            append_str(pb, sizeof(pb), g_pid_buf);
            char tail[32];
            tail[0] = 0;
            append_str(tail, sizeof(tail), "_  ENTER=END  ESC");
            if (hui_text_width_raw(pb, ft) + hui_text_width_raw(tail, ft) <= fw)
                append_str(pb, sizeof(pb), tail);
            else
                append_str(pb, sizeof(pb), "_");
        } else {
            append_str(pb, sizeof(pb), "END PID: ");
            append_str(pb, sizeof(pb), g_pid_buf);
            append_str(pb, sizeof(pb), "_  ENTER=END ESC=CANCEL");
        }
        if (text_ok) draw_clipped(d, x0, fy, pb, fw, ft, HUI_COLOR_ACCENT);
    } else if (!tiny && g_status[0] && g_ticks - g_status_ticks < 500) {
        if (text_ok) draw_clipped(d, x0, fy, g_status, fw, ft,
                                  g_status_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    } else if (g_tab == 0) {
        char foot[96];
        foot[0] = 0;
        append_str(foot, sizeof(foot), hui_lang_is_zh() ? "任务 " : "TASKS ");
        append_int(foot, sizeof(foot), g_n);
        if (!cmp && hui_text_width_raw(foot, ft) +
                         hui_text_width_raw("   CPU DESC   P=END PID", ft) <= fw)
            append_str(foot, sizeof(foot), "   CPU DESC   P=END PID");
        if (text_ok && hui_text_width_raw(foot, ft) <= fw)
            draw_clipped_raw(d, x0, fy, foot, fw, ft, HUI_COLOR_MUTED);
    } else {
        char foot[96];
        foot[0] = 0;
        append_str(foot, sizeof(foot), "DRIVERS ");
        append_int(foot, sizeof(foot), g_dev_ok ? (int)g_dev.drivers_returned : 0);
        int basew = hui_text_width_raw(foot, ft);
        if (basew + hui_text_width_raw("   UP/DOWN SCROLL", ft) <= fw)
            append_str(foot, sizeof(foot), "   UP/DOWN SCROLL");
        else if (basew + hui_text_width_raw("  UP/DOWN", ft) <= fw)
            append_str(foot, sizeof(foot), "  UP/DOWN");
        if (text_ok && hui_text_width_raw(foot, ft) <= fw)
            draw_clipped_raw(d, x0, fy, foot, fw, ft, HUI_COLOR_MUTED);
    }

    draw_button_px(d, rbx, rby, rbw, rbh, "REFRESH", 0, bpx);
    if (g_tab == 0) {
        int can_end = (g_sel >= 0 && g_sel < g_n);
        draw_button_px(d, ebx, eby, ebw, ebh, "END TASK", can_end ? 1 : 0, bpx);
        draw_button_px(d, pbx, pby, pbw, pbh, "END PID", g_pid_mode ? 1 : 0, bpx);
    }
}

static void draw_ui(hdesk_t *d)
{
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    draw_tabs(d);
    if (g_tab == 0) draw_process_page(d);
    else draw_devices_page(d);
    draw_footer(d);
    draw_confirm(d);
}

/* ---------------------------------------------------------------- 动作 */
static void clamp_proc_scroll(void)
{
    int rows = proc_visible_rows();
    int maxs = g_n > rows ? g_n - rows : 0;
    g_proc_scroll = clamp_int(g_proc_scroll, 0, maxs);
}

static void ensure_proc_visible(void)
{
    if (g_sel < 0 || g_sel >= g_n) return;
    int rows = proc_visible_rows();
    if (g_sel < g_proc_scroll) g_proc_scroll = g_sel;
    else if (g_sel >= g_proc_scroll + rows) g_proc_scroll = g_sel - rows + 1;
    clamp_proc_scroll();
}

static void select_row(int row)
{
    if (row < 0 || row >= g_n) return;
    g_sel = row;
    g_sel_pid = g_e[row].pid;
    g_pid_mode = 0;
    ensure_proc_visible();
    g_need_draw = 1;
}

static void switch_tab(int t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    if (t == g_tab) return;
    g_tab = t;
    g_confirm = 0;
    g_pid_mode = 0;
    g_pid_len = 0;
    g_pid_buf[0] = 0;
    if (t == 1) {
        g_dev_scroll = 0;
        refresh_devices(1);
    } else {
        clamp_proc_scroll();
    }
    printf("[TASKS-GUI] tab=%s\n", t ? "devices" : "processes");
    g_need_draw = 1;
}

static int find_pid_idx(int pid)
{
    for (int i = 0; i < g_n; i++) {
        if (g_e[i].pid == pid) return i;
    }
    return -1;
}

static void status_no_pid(int pid)
{
    char msg[72];
    msg[0] = 0;
    append_str(msg, sizeof(msg), tasks_compact() ? "NO SUCH PID " : "NO SUCH USER PROCESS: PID ");
    append_int(msg, sizeof(msg), pid);
    printf("[TASKS-GUI] reject no-pid pid=%d\n", pid);
    set_status(msg, 1);
}

static int begin_end_target(int pid, int mode, const char *name)
{
    int idx = find_pid_idx(pid);
    if (idx < 0) {
        status_no_pid(pid);
        return 0;
    }
    hepu_task_info_t *t = &g_e[idx];
    if (t->flags & HEPU_TASK_FLAG_PROTECTED) {
        printf("[TASKS-GUI] reject protected pid=%d name=%s\n", t->pid, t->name);
        set_status(tasks_compact() ? "PROTECTED TASK" :
                   "PROTECTED TASK (DESKTOP/LAUNCHER)", 1);
        return 0;
    }
    if (t->pid == getpid()) {
        printf("[TASKS-GUI] reject self pid=%d\n", t->pid);
        set_status("CANNOT END TASKS ITSELF", 1);
        return 0;
    }
    if (t->flags & HEPU_TASK_FLAG_STOPPING) {
        printf("[TASKS-GUI] reject stopping pid=%d\n", t->pid);
        set_status("ALREADY STOPPING", 1);
        return 0;
    }
    g_confirm = 1;
    g_confirm_mode = mode;
    g_confirm_pid = t->pid;
    copy_name(g_confirm_name, sizeof(g_confirm_name), name && name[0] ? name : t->name);
    printf("[TASKS-GUI] confirm end pid=%d name=%s mode=%s\n",
           g_confirm_pid, g_confirm_name, mode ? "pid" : "row");
    g_need_draw = 1;
    return 1;
}

static void try_end_selected(void)
{
    if (g_sel < 0 || g_sel >= g_n) {
        set_status("SELECT A TASK ROW FIRST", 1);
        return;
    }
    begin_end_target(g_e[g_sel].pid, 0, g_e[g_sel].name);
}

static void begin_pid_input(void)
{
    if (g_tab != 0) return;
    g_confirm = 0;
    g_pid_mode = 1;
    g_pid_len = 0;
    g_pid_buf[0] = 0;
    printf("[TASKS-GUI] pid-input start\n");
    g_need_draw = 1;
}

static void pid_input_commit(void)
{
    int pid = 0;
    for (int i = 0; i < g_pid_len; i++)
        pid = pid * 10 + (g_pid_buf[i] - '0');
    g_pid_mode = 0;
    printf("[TASKS-GUI] pid-input pid=%d\n", pid);
    if (pid <= 0) {
        set_status("ENTER A PID", 1);
        return;
    }
    int idx = find_pid_idx(pid);
    printf("[TASKS-GUI] pid-input found pid=%d idx=%d\n", pid, idx);
    if (idx < 0) {
        status_no_pid(pid);
        return;
    }
    g_sel = idx;
    g_sel_pid = pid;
    ensure_proc_visible();
    begin_end_target(pid, 1, g_e[idx].name);
}

static void do_end_confirmed(void)
{
    int pid = g_confirm_pid;
    g_confirm = 0;
    g_confirm_mode = 0;
    g_pid_mode = 0;
    int rc = (int)syscall1(SYS_TASK_KILL, (uint64_t)pid);
    printf("[TASKS-GUI] kill pid=%d rc=%d\n", pid, rc);
    if (rc == 0) {
        char msg[80];
        copy_name(msg, sizeof(msg), hui_lang_is_zh() ? "已请求结束  进程 " : "END REQUESTED  PID ");
        append_int(msg, sizeof(msg), pid);
        g_sel_pid = 0;
        g_sel = -1;
        set_status(msg, 0);
        g_prev_n = 0;
        refresh_tasks();
        g_need_draw = 1;
    } else {
        char msg[80];
        copy_name(msg, sizeof(msg), "END FAILED  RC=");
        append_int(msg, sizeof(msg), rc);
        set_status(msg, 1);
    }
}

static void move_selection(int delta)
{
    if (g_n <= 0) return;
    int row = g_sel;
    if (row < 0) row = (delta >= 0) ? 0 : g_n - 1;
    else row += delta;
    row = clamp_int(row, 0, g_n - 1);
    select_row(row);
}

static void scroll_devices(int delta)
{
    int n = g_dev_ok ? (int)g_dev.drivers_returned : 0;
    int rows = dev_visible_rows();
    int maxs = n > rows ? n - rows : 0;
    g_dev_scroll = clamp_int(g_dev_scroll + delta, 0, maxs);
    g_need_draw = 1;
}

static void scroll_devices_abs(int v)
{
    int n = g_dev_ok ? (int)g_dev.drivers_returned : 0;
    int rows = dev_visible_rows();
    int maxs = n > rows ? n - rows : 0;
    g_dev_scroll = clamp_int(v, 0, maxs);
    g_need_draw = 1;
}

/* ---------------------------------------------------------------- 入口 */
int main(void)
{
    printf("[TASKS-GUI] start pid=%d abi=%u\n", getpid(), (unsigned)HEPU_TASK_ABI);
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "TASKS") != 0) {
        printf("[TASKS-GUI] FAIL connect\n");
        return 1;
    }
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    refresh_tasks();
    if (g_tab == 1) refresh_devices(1);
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
                clamp_proc_scroll();
                int rows = dev_visible_rows();
                int dn = g_dev_ok ? (int)g_dev.drivers_returned : 0;
                g_dev_scroll = clamp_int(g_dev_scroll, 0, dn > rows ? dn - rows : 0);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (g_confirm) {
                    if (code == 27) { g_confirm = 0; g_confirm_mode = 0; set_status("END CANCELLED", 0); }
                    else if (code == '\n' || code == '\r' || code == 0x1C) do_end_confirmed();
                    continue;
                }
                if (g_pid_mode) {
                    if (code >= '0' && code <= '9') {
                        if (g_pid_len < 5) {
                            g_pid_buf[g_pid_len++] = (char)code;
                            g_pid_buf[g_pid_len] = 0;
                            g_need_draw = 1;
                        }
                    } else if (code == 8 || code == 127 || code == 0x0E) {
                        if (g_pid_len > 0) g_pid_buf[--g_pid_len] = 0;
                        g_need_draw = 1;
                    } else if (code == '\n' || code == '\r' || code == 0x1C) {
                        pid_input_commit();
                    } else if (code == 27) {
                        g_pid_mode = 0;
                        g_pid_len = 0;
                        g_pid_buf[0] = 0;
                        set_status("END CANCELLED", 0);
                    }
                    continue;
                }
                if (code == 27) quit = 1;
                else if (code == 'r' || code == 'R') {
                    refresh_tasks();
                    if (g_tab == 1) refresh_devices(1);
                } else if (code == 0x92 || code == '1') switch_tab(0);
                else if (code == 0x93 || code == '2') switch_tab(1);
                else if (g_tab == 0) {
                    if (code == 'k' || code == 'K') try_end_selected();
                    else if (code == 'p' || code == 'P') begin_pid_input();
                    else if (code == 0x90 || code == 0x48 || code == 'w' || code == 'W') move_selection(-1);
                    else if (code == 0x91 || code == 0x50 || code == 's' || code == 'S') move_selection(1);
                    else if (code == 0x94) move_selection(-proc_visible_rows());
                    else if (code == 0x95) move_selection(proc_visible_rows());
                    else if (code == 0x96) select_row(0);
                    else if (code == 0x97) select_row(g_n - 1);
                } else {
                    if (code == 0x90 || code == 0x48 || code == 'w' || code == 'W') scroll_devices(-1);
                    else if (code == 0x91 || code == 0x50 || code == 's' || code == 'S') scroll_devices(1);
                    else if (code == 0x94) scroll_devices(-dev_visible_rows());
                    else if (code == 0x95) scroll_devices(dev_visible_rows());
                    else if (code == 0x96) scroll_devices_abs(0);
                    else if (code == 0x97) scroll_devices_abs(1 << 20);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                if (code != 0) {
                    if (g_confirm || g_pid_mode) continue;
                    if (g_tab == 0) {
                        int old = g_proc_scroll;
                        g_proc_scroll = clamp_int(g_proc_scroll - code, 0, 1 << 20);
                        clamp_proc_scroll();
                        printf("[TASKS-GUI] wheel tab=processes delta=%d scroll=%d\n",
                               code, g_proc_scroll);
                        if (old != g_proc_scroll) g_need_draw = 1;
                    } else {
                        scroll_devices(-code);
                        printf("[TASKS-GUI] wheel tab=devices delta=%d scroll=%d\n",
                               code, g_dev_scroll);
                    }
                    continue;
                }
                int lbtn = (buttons & 1) != 0;
                int lp = lbtn && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!lp) continue;
                if (g_confirm) {
                    int w, h, cx, cy;
                    confirm_geom(&cx, &cy, &w, &h);
                    int cxx, cyy, cww, chh, exx, eyy, eww, ehh;
                    confirm_btn_geom(cx, cy, w, h,
                                     &cxx, &cyy, &cww, &chh,
                                     &exx, &eyy, &eww, &ehh);
                    if (hdesk_hit(x, y, exx, eyy, eww, ehh))
                        do_end_confirmed();
                    else if (hdesk_hit(x, y, cxx, cyy, cww, chh)) {
                        g_confirm = 0;
                        g_confirm_mode = 0;
                        set_status("END CANCELLED", 0);
                    }
                    continue;
                }
                for (int t = 0; t < 2; t++) {
                    int tx, ty, tw, th;
                    tab_rect(t, &tx, &ty, &tw, &th);
                    if (hdesk_hit(x, y, tx, ty, tw, th)) {
                        switch_tab(t);
                        goto mouse_done;
                    }
                }
                /* tiny 窗 PID 输入态整行接管页脚，三按钮未绘制：忽略其旧命中区，
                 * 仅允许键盘 ENTER/ESC 提交或取消（Tab 切换仍在上方生效）。 */
                if (g_pid_mode && tasks_narrow_tiny()) continue;
                if (g_tab == 0) {
                    int bx, by, bw, bh;
                    tasks_refresh_rect(&bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) { refresh_tasks(); goto mouse_done; }
                    tasks_end_rect(&bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) { try_end_selected(); goto mouse_done; }
                    tasks_pid_rect(&bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) { begin_pid_input(); goto mouse_done; }
                    int ry = tasks_row_y0(), rh = tasks_row_h_cur();
                    if (x >= 6 && x < g_win_w - 6 && y >= ry && y < tasks_list_bottom()) {
                        int idx = g_proc_scroll + (y - ry) / rh;
                        if (idx >= 0 && idx < g_n) select_row(idx);
                    }
                } else {
                    int bx, by, bw, bh;
                    tasks_refresh_rect(&bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) {
                        refresh_tasks();
                        refresh_devices(1);
                    }
                }
            mouse_done: ;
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