/* ============================================================================
 * HepuOS S3d-2 — systools_gui：ring3 系统工具窗口（System Tools）
 * 三页：DEVICES（PCI / USB / Drivers 三标签）、DISK（容量 / ext2 / MBR /
 * Mount USB / Unmount USB / Run fsck）、LOG（内核环形日志刷新 / 清空 / 滚动）。
 * 所有数据经 SYS_SYSTOOLS(267) 读真实内核后端；不做假设备/假磁盘/假日志。
 * 按键：1/2/3 切页，V 或 Tab 切页/子标签，R 刷新，Esc 退出；
 *       Up/Down/PgUp/PgDn/Home/End 滚动；DISK: M 挂载 U 卸载 F fsck；LOG: C 清空。
 * ========================================================================== */
#include "ulib.h"
#include "hepu/desk.h"
#include "hepu_systools.h"

#define INIT_W 760
#define INIT_H 500
#define LOG_MAX_LINES 256

static int g_win_w = INIT_W;
static int g_win_h = INIT_H;
static int g_tab;              /* 0=DEVICES 1=DISK 2=LOG */
static int g_sub;              /* DEVICES: 0=PCI 1=USB 2=Drivers */
static int g_dev_scroll[3];
static int g_log_scroll;       /* 向上滚动的行数，0=最新 */
static int g_ticks;
static int g_need_draw;
static char g_msg[112];
static int g_msg_err;
static int g_msg_ticks = -10000;

static hepu_sys_devices_t g_dev;
static int g_dev_rc = -1;
static hepu_sys_disk_t g_disk;
static int g_disk_rc = -1;
static hepu_sys_log_t g_log;
static int g_log_rc = -1;
static int g_log_lines;
static int g_log_off[LOG_MAX_LINES];
static int g_log_len[LOG_MAX_LINES];

/* ------------------------------------------------------------------ 基础工具 */
static void st_copy(char *d, int cap, const char *s)
{
    int i = 0;
    if (cap <= 0) return;
    if (!s) { d[0] = 0; return; }
    while (s[i] && i < cap - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void st_app(char *d, int cap, const char *s)
{
    int n = (int)strlen(d);
    int i = 0;
    if (!s) return;
    while (s[i] && n < cap - 1) d[n++] = s[i++];
    d[n] = 0;
}

static void st_uint(uint64_t v, char *d, int cap)
{
    char tmp[24];
    int n = 0, p = 0;
    if (v == 0) { tmp[n++] = '0'; }
    while (v > 0 && n < 23) { tmp[n++] = (char)('0' + (int)(v % 10u)); v /= 10u; }
    while (n > 0 && p < cap - 1) d[p++] = tmp[--n];
    d[p] = 0;
}

static void st_app_u(char *d, int cap, uint64_t v)
{
    char nb[24];
    st_uint(v, nb, (int)sizeof(nb));
    st_app(d, cap, nb);
}

static void st_hex(char *d, int cap, uint32_t v, int digits)
{
    int p = 0;
    for (int i = digits - 1; i >= 0 && p < cap - 1; i--) {
        int x = (int)((v >> (i * 4)) & 0xFu);
        d[p++] = (char)(x < 10 ? '0' + x : 'a' + x - 10);
    }
    d[p] = 0;
}

static void st_app_hex(char *d, int cap, uint32_t v, int digits)
{
    char hb[16];
    st_hex(hb, (int)sizeof(hb), v, digits);
    st_app(d, cap, hb);
}

static void st_pad(char *d, int cap, int col)
{
    int n = (int)strlen(d);
    while (n < col && n < cap - 1) d[n++] = ' ';
    d[n] = 0;
}

static void st_set_msg(const char *s, int err)
{
    st_copy(g_msg, (int)sizeof(g_msg), s);
    g_msg_err = err;
    g_msg_ticks = g_ticks;
    g_need_draw = 1;
}

static int st_clamp(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int st_compact(void)
{
    return g_win_w < 560 || g_win_h < 340;
}

static void st_draw_raw_clip(hdesk_t *d, int x, int y, const char *s, int maxw,
                             int px, uint32_t color)
{
    char tmp[192];
    int i = 0;
    if (!s) return;
    for (; s[i] && i < 188; i++) tmp[i] = s[i];
    tmp[i] = 0;
    while (i > 1 && hui_text_width_raw(tmp, px) > maxw) {
        tmp[--i] = 0;
        while (i > 0 && ((unsigned char)tmp[i - 1] & 0xC0) == 0x80) tmp[--i] = 0;
    }
    if (maxw > 0) hui_draw_text_px_raw(&d->surf, x, y, tmp, px, color);
}

static void st_button(hdesk_t *d, int x, int y, int w, int h, const char *label, int primary)
{
    int cmp = st_compact();
    int fp = cmp ? 9 : 11;
    hdesk_fill_rect(d, x, y, w, h, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
    hdesk_draw_frame(d, x, y, w, h, 2, primary ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
    hui_draw_text_center_px(&d->surf, x, y + (h - fp) / 2, w, label, fp,
                            primary ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
}

/* ------------------------------------------------------------------ 几何 */
static void st_tab_rect(int i, int *x, int *y, int *w, int *h)
{
    if (st_compact()) {
        *w = 66; *h = 20;
        *x = 6 + i * (*w + 4);
        *y = 4;
    } else {
        *w = 108; *h = 26;
        *x = 14 + i * (*w + 6);
        *y = 10;
    }
}

static void st_refresh_rect(int *x, int *y, int *w, int *h)
{
    if (st_compact()) {
        *w = 58; *h = 20; *x = g_win_w - 6 - *w; *y = 4;
    } else {
        *w = 88; *h = 26; *x = g_win_w - 14 - *w; *y = 10;
    }
}

static void st_subtab_rect(int i, int *x, int *y, int *w, int *h)
{
    if (st_compact()) {
        *w = 58; *h = 17;
        *x = 6 + i * (*w + 4);
        *y = 27;
    } else {
        *w = 98; *h = 24;
        *x = 14 + i * (*w + 6);
        *y = 44;
    }
}

static int st_content_top(void)
{
    if (g_tab == 0) return st_compact() ? 47 : 76;
    return st_compact() ? 28 : 46;
}

static int st_action_y(void)
{
    return st_compact() ? g_win_h - 32 : g_win_h - 50;
}

static int st_action_h(void)
{
    return st_compact() ? 18 : 26;
}

static int st_footer_y(void)
{
    return st_compact() ? g_win_h - 12 : g_win_h - 18;
}

static int st_list_bottom(void)
{
    if (g_tab == 0) return st_footer_y() - 2;
    return st_action_y() - 4;
}

static void st_clear_log_rect(int *x, int *y, int *w, int *h)
{
    if (st_compact()) {
        *w = 80; *h = 18; *x = g_win_w - 6 - *w; *y = st_action_y();
    } else {
        *w = 116; *h = 26; *x = g_win_w - 14 - *w; *y = st_action_y();
    }
}

static void st_disk_btn_rect(int i, int *x, int *y, int *w, int *h)
{
    int cmp = st_compact();
    static const int bw_n[3] = { 124, 138, 108 };
    static const int bw_c[3] = { 96, 106, 82 };
    int x0 = cmp ? 6 : 14;
    int gap = cmp ? 6 : 8;
    *h = st_action_h();
    *y = st_action_y();
    if (i == 0) *x = x0;
    else if (i == 1) *x = x0 + (cmp ? bw_c[0] : bw_n[0]) + gap;
    else *x = x0 + (cmp ? bw_c[0] + bw_c[1] : bw_n[0] + bw_n[1]) + 2 * gap;
    *w = cmp ? bw_c[i] : bw_n[i];
}

/* ------------------------------------------------------------------ 刷新 */
static const char *st_pci_class(uint8_t c)
{
    switch (c) {
        case 0x00: return "legacy";
        case 0x01: return "storage";
        case 0x02: return "network";
        case 0x03: return "display";
        case 0x04: return "multimedia";
        case 0x05: return "memory";
        case 0x06: return "bridge";
        case 0x07: return "comm";
        case 0x08: return "system";
        case 0x09: return "serial";
        case 0x0A: return "wireless";
        case 0x0C: return "bridge";
        case 0x0D: return "sensor";
        default:   return "other";
    }
}

static void refresh_devices(int verbose)
{
    memset(&g_dev, 0, sizeof(g_dev));
    g_dev_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DEV_SNAPSHOT,
                             (uint64_t)(uintptr_t)&g_dev);
    g_need_draw = 1;
    if (verbose) {
        printf("[SYSTOOLS-GUI] dev rc=%d pci=%u drv=%u/%u ret=%u usb=%d storage=%d kbd=%d mouse=%d backend=%d init=%d\n",
               g_dev_rc, (unsigned)g_dev.pci_count, (unsigned)g_dev.driver_active,
               (unsigned)g_dev.driver_count, (unsigned)g_dev.drivers_returned,
               g_dev.usb_devices, g_dev.usb_storage, g_dev.usb_kbd, g_dev.usb_mouse,
               g_dev.storage_backend, g_dev.storage_initialized);
    }
}

static void refresh_disk(int verbose)
{
    memset(&g_disk, 0, sizeof(g_disk));
    g_disk_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DISK_SNAPSHOT,
                              (uint64_t)(uintptr_t)&g_disk);
    g_need_draw = 1;
    if (verbose) {
        int parts = 0;
        for (unsigned i = 0; i < HEPU_SYS_PART_MAX; i++) if (g_disk.parts[i].present) parts++;
        printf("[SYSTOOLS-GUI] disk rc=%d init=%d backend=%d sectors=%u ssize=%u mbr=%d parts=%d ext2=%d fs_ok=%d blocks=%u/%u inodes=%u/%u vol=%s\n",
               g_disk_rc, g_disk.storage_initialized, g_disk.storage_backend,
               (unsigned)g_disk.total_sectors, (unsigned)g_disk.sector_size,
               g_disk.mbr_ok, parts, g_disk.ext2_mounted, g_disk.fs_info_ok,
               (unsigned)g_disk.free_blocks, (unsigned)g_disk.total_blocks,
               (unsigned)g_disk.free_inodes, (unsigned)g_disk.total_inodes,
               g_disk.volume);
    }
}

static void log_rebuild_lines(void)
{
    g_log_lines = 0;
    int i = 0;
    int n = (int)g_log.length;
    if (n > (int)HEPU_SYS_LOG_MAX - 1) n = (int)HEPU_SYS_LOG_MAX - 1;
    while (i < n && g_log_lines < LOG_MAX_LINES) {
        int start = i;
        while (i < n && g_log.text[i] != '\n') i++;
        int l = i - start;
        if (l > 0 && g_log.text[start + l - 1] == '\r') l--;
        g_log_off[g_log_lines] = start;
        g_log_len[g_log_lines] = l;
        g_log_lines++;
        if (i < n && g_log.text[i] == '\n') i++;
    }
}

static void refresh_log(int verbose)
{
    memset(&g_log, 0, sizeof(g_log));
    g_log_rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_LOG_SNAPSHOT,
                             (uint64_t)(uintptr_t)&g_log);
    if (g_log_rc == 0) log_rebuild_lines();
    else g_log_lines = 0;
    g_need_draw = 1;
    if (verbose) {
        printf("[SYSTOOLS-GUI] log rc=%d lines=%d length=%u used=%u\n",
               g_log_rc, g_log_lines, (unsigned)g_log.length, (unsigned)g_log.used);
    }
}

static void refresh_current(int verbose)
{
    if (g_tab == 0) refresh_devices(verbose);
    else if (g_tab == 1) refresh_disk(verbose);
    else refresh_log(verbose);
}

/* ------------------------------------------------------------------ 可见行数 */
static int st_list_rows(int header_h, int row_h)
{
    int top = st_content_top() + header_h;
    int avail = st_list_bottom() - top;
    int rows = avail / (row_h > 0 ? row_h : 1);
    return rows > 0 ? rows : 1;
}

static int st_pci_rows(void)
{
    int cmp = st_compact();
    return st_list_rows(cmp ? 14 : 18, cmp ? 13 : 17);
}

static int st_drv_rows(void)
{
    int cmp = st_compact();
    return st_list_rows(cmp ? 14 : 18, cmp ? 13 : 17);
}

static int st_log_rows(void)
{
    int cmp = st_compact();
    return st_list_rows(cmp ? 15 : 22, cmp ? 12 : 16);
}

static void st_clamp_scrolls(void)
{
    int max;
    max = (int)g_dev.pci_count - st_pci_rows();
    g_dev_scroll[0] = st_clamp(g_dev_scroll[0], 0, max > 0 ? max : 0);
    max = (int)g_dev.drivers_returned - st_drv_rows();
    g_dev_scroll[2] = st_clamp(g_dev_scroll[2], 0, max > 0 ? max : 0);
    g_dev_scroll[1] = 0;
    max = g_log_lines - st_log_rows();
    g_log_scroll = st_clamp(g_log_scroll, 0, max > 0 ? max : 0);
}

/* ------------------------------------------------------------------ 页面绘制 */
static void draw_devices_page(hdesk_t *d)
{
    int cmp = st_compact();
    int x0 = cmp ? 6 : 14;
    int top = st_content_top();
    int bot = st_list_bottom();
    int fp = cmp ? 9 : 12;
    int hp = cmp ? 9 : 11;
    uint32_t tc = HUI_COLOR_TEXT;
    uint32_t mc = HUI_COLOR_MUTED;

    if (g_dev_rc < 0) {
        hui_draw_text_px(&d->surf, x0, top + 4, "DEVICE SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
        return;
    }

    if (g_sub == 0) {
        int n = (int)g_dev.pci_count;
        int rows = st_pci_rows();
        int rh = cmp ? 13 : 17;
        int ly = top + (cmp ? 14 : 18);
        hui_draw_text_px(&d->surf, x0, top, "BUS:DEV.FN  VENDOR:DEVICE  CLASS", hp, mc);
        char cnt[48];
        st_copy(cnt, sizeof(cnt), "PCI ");
        st_app_u(cnt, sizeof(cnt), (unsigned)n);
        hui_draw_text_px_raw(&d->surf, g_win_w - x0 - hui_text_width_raw(cnt, hp), top,
                             cnt, hp, mc);
        if (n == 0) {
            hui_draw_text_px(&d->surf, x0, ly + 4, "NO PCI DEVICES", fp, mc);
            return;
        }
        g_dev_scroll[0] = st_clamp(g_dev_scroll[0], 0, n > rows ? n - rows : 0);
        for (int i = 0; i < rows; i++) {
            int idx = g_dev_scroll[0] + i;
            if (idx >= n) break;
            hepu_sys_pci_t *p = &g_dev.pci[idx];
            char line[128];
            line[0] = 0;
            st_app_hex(line, sizeof(line), p->bus, 2);
            st_app(line, sizeof(line), ":");
            st_app_hex(line, sizeof(line), p->dev, 2);
            st_app(line, sizeof(line), ".");
            st_app_hex(line, sizeof(line), p->func, 1);
            st_pad(line, sizeof(line), 12);
            st_app_hex(line, sizeof(line), p->vendor, 4);
            st_app(line, sizeof(line), ":");
            st_app_hex(line, sizeof(line), p->device, 4);
            st_pad(line, sizeof(line), 26);
            st_app(line, sizeof(line), st_pci_class(p->cls));
            int y = ly + i * rh;
            if (y + rh - 2 > bot) break;
            st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, fp,
                             (i & 1) ? tc : tc);
        }
    } else if (g_sub == 1) {
        int y = top + (cmp ? 4 : 8);
        int lh = cmp ? 15 : 24;
        char line[128];
        line[0] = 0;
        st_app(line, sizeof(line), "USB devices detected: ");
        st_app_u(line, sizeof(line), (uint64_t)(g_dev.usb_devices > 0 ? g_dev.usb_devices : 0));
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "Mass storage: ");
        st_app(line, sizeof(line), g_dev.usb_storage ? "present" : "not present");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "Storage backend: ");
        st_app(line, sizeof(line), g_dev.storage_backend == 1 ? "USB (mounted)" : "ATA/IDE");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "Storage HAL: ");
        st_app(line, sizeof(line), g_dev.storage_initialized ? "initialized" : "not initialized");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "USB keyboard: ");
        st_app(line, sizeof(line), g_dev.usb_kbd ? "available" : "not detected");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "USB mouse: ");
        st_app(line, sizeof(line), g_dev.usb_mouse ? "available" : "not detected");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        st_copy(line, sizeof(line), "Mount state: ");
        st_app(line, sizeof(line), g_dev.storage_backend == 1 ? "USB active" : "internal disk active");
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0, cmp ? 10 : 12, tc); y += lh;
        hui_draw_text_px(&d->surf, x0, y + (cmp ? 6 : 14),
                         "DISK VIEW: MOUNT / UNMOUNT USB STORAGE", hp, mc);
    } else {
        int n = (int)g_dev.drivers_returned;
        int rows = st_drv_rows();
        int rh = cmp ? 13 : 17;
        int ly = top + (cmp ? 14 : 18);
        char line[128];
        line[0] = 0;
        st_copy(line, sizeof(line), "DRIVERS: ");
        st_app_u(line, sizeof(line), (unsigned)g_dev.driver_count);
        st_app(line, sizeof(line), "  ACTIVE: ");
        st_app_u(line, sizeof(line), (unsigned)g_dev.driver_active);
        if ((unsigned)n < g_dev.driver_count) {
            st_app(line, sizeof(line), "  SHOWING ");
            st_app_u(line, sizeof(line), (unsigned)n);
        }
        hui_draw_text_px_raw(&d->surf, x0, top, line, hp, mc);
        if (n == 0) {
            hui_draw_text_px(&d->surf, x0, ly + 4, "NO DRIVERS REGISTERED", fp, mc);
            return;
        }
        g_dev_scroll[2] = st_clamp(g_dev_scroll[2], 0, n > rows ? n - rows : 0);
        int col_cat = x0 + (cmp ? 86 : 138);
        int col_state = x0 + (cmp ? 168 : 278);
        for (int i = 0; i < rows; i++) {
            int idx = g_dev_scroll[2] + i;
            if (idx >= n) break;
            hepu_sys_drv_t *dv = &g_dev.drivers[idx];
            int y = ly + i * rh;
            if (y + rh - 2 > bot) break;
            uint32_t sc = tc;
            if (strcmp(dv->state, "ACTIVE") == 0) sc = HUI_COLOR_OK;
            else if (strcmp(dv->state, "ERROR") == 0) sc = HUI_COLOR_ERR;
            st_draw_raw_clip(d, x0, y, dv->name, col_cat - x0 - 4, fp, sc);
            st_draw_raw_clip(d, col_cat, y, dv->category, col_state - col_cat - 4, fp, tc);
            st_draw_raw_clip(d, col_state, y, dv->state, g_win_w - col_state - x0, fp, sc);
        }
    }
}

static void draw_disk_page(hdesk_t *d)
{
    int cmp = st_compact();
    int x0 = cmp ? 6 : 14;
    int top = st_content_top();
    int fp = cmp ? 9 : 12;
    int lh = cmp ? 14 : 19;
    int y = top + (cmp ? 2 : 4);
    uint32_t tc = HUI_COLOR_TEXT;
    uint32_t mc = HUI_COLOR_MUTED;
    int maxw = g_win_w - 2 * x0;

    if (g_disk_rc < 0) {
        hui_draw_text_px(&d->surf, x0, y, "DISK SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
        return;
    }

    char line[192];
    uint32_t ssize = g_disk.sector_size ? g_disk.sector_size : 512u;

    line[0] = 0;
    st_copy(line, sizeof(line), "Storage: ");
    st_app(line, sizeof(line), g_disk.storage_initialized ? "initialized" : "not initialized");
    st_app(line, sizeof(line), "  backend=");
    st_app(line, sizeof(line), g_disk.storage_backend == 1 ? "USB" : "ATA");
    st_draw_raw_clip(d, x0, y, line, maxw, fp, tc); y += lh;

    line[0] = 0;
    st_copy(line, sizeof(line), "Disk capacity: ");
    st_app_u(line, sizeof(line), (unsigned)g_disk.total_sectors);
    st_app(line, sizeof(line), " sectors x ");
    st_app_u(line, sizeof(line), (unsigned)ssize);
    st_app(line, sizeof(line), " bytes = ");
    st_app_u(line, sizeof(line), ((uint64_t)g_disk.total_sectors * ssize) >> 20);
    st_app(line, sizeof(line), " MB");
    st_draw_raw_clip(d, x0, y, line, maxw, fp, tc); y += lh;

    line[0] = 0;
    st_copy(line, sizeof(line), "Root volume: ");
    st_app(line, sizeof(line), g_disk.ext2_mounted ? "ext2 mounted" : "not mounted");
    if (g_disk.ext2_mounted && g_disk.volume[0]) {
        st_app(line, sizeof(line), "  name=\"");
        st_app(line, sizeof(line), g_disk.volume);
        st_app(line, sizeof(line), "\"");
    }
    st_draw_raw_clip(d, x0, y, line, maxw, fp, tc); y += lh;

    if (g_disk.ext2_mounted && g_disk.fs_info_ok && g_disk.block_size > 0) {
        uint64_t tot_mb = (g_disk.total_blocks * (uint64_t)g_disk.block_size) >> 20;
        uint64_t free_mb = (g_disk.free_blocks * (uint64_t)g_disk.block_size) >> 20;
        uint64_t used_mb = tot_mb >= free_mb ? tot_mb - free_mb : 0;
        int pct = tot_mb > 0 ? (int)((used_mb * 100u) / tot_mb) : 0;
        line[0] = 0;
        st_copy(line, sizeof(line), "FS: total ");
        st_app_u(line, sizeof(line), tot_mb);
        st_app(line, sizeof(line), " MB   free ");
        st_app_u(line, sizeof(line), free_mb);
        st_app(line, sizeof(line), " MB   used ");
        st_app_u(line, sizeof(line), used_mb);
        st_app(line, sizeof(line), " MB (");
        st_app_u(line, sizeof(line), (unsigned)(pct < 0 ? 0 : pct));
        st_app(line, sizeof(line), "%)");
        st_draw_raw_clip(d, x0, y, line, maxw, fp, tc); y += lh;

        line[0] = 0;
        st_copy(line, sizeof(line), "Inodes: total ");
        st_app_u(line, sizeof(line), g_disk.total_inodes);
        st_app(line, sizeof(line), "  free ");
        st_app_u(line, sizeof(line), g_disk.free_inodes);
        st_app(line, sizeof(line), "  groups ");
        st_app_u(line, sizeof(line), (unsigned)g_disk.groups);
        st_draw_raw_clip(d, x0, y, line, maxw, cmp ? 9 : 11, mc); y += lh;

        int barh = cmp ? 6 : 8;
        int barw = maxw;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        hdesk_fill_rect(d, x0, y, barw, barh, HUI_COLOR_FIELD);
        if (pct > 0) hdesk_fill_rect(d, x0, y, (barw * pct) / 100, barh, HUI_COLOR_ACCENT);
        hdesk_draw_frame(d, x0, y, barw, barh, 1, HUI_COLOR_BORDER);
        y += barh + (cmp ? 6 : 10);
    } else if (g_disk.ext2_mounted) {
        hui_draw_text_px(&d->surf, x0, y, "FS INFO UNAVAILABLE", cmp ? 9 : 11, mc);
        y += lh;
    } else {
        y += cmp ? 4 : 6;
    }

    hui_draw_text_px(&d->surf, x0, y, "MBR PARTITION TABLE:", cmp ? 9 : 11, mc);
    y += cmp ? 13 : 17;
    if (g_disk.mbr_ok) {
        int any = 0;
        for (unsigned i = 0; i < HEPU_SYS_PART_MAX; i++) {
            if (!g_disk.parts[i].present) continue;
            any = 1;
            line[0] = 0;
            st_copy(line, sizeof(line), "P");
            st_app_u(line, sizeof(line), (uint64_t)(i + 1));
            st_app(line, sizeof(line), "  type=0x");
            st_app_hex(line, sizeof(line), g_disk.parts[i].type, 2);
            st_app(line, sizeof(line), "  LBA=");
            st_app_u(line, sizeof(line), g_disk.parts[i].lba_start);
            st_app(line, sizeof(line), "  size=");
            st_app_u(line, sizeof(line), ((uint64_t)g_disk.parts[i].sectors * ssize) >> 20);
            st_app(line, sizeof(line), " MB  ext2=");
            st_app(line, sizeof(line), g_disk.parts[i].fs_ext2 ? "yes" : "no");
            if (y + (cmp ? 12 : 15) > st_list_bottom()) break;
            st_draw_raw_clip(d, x0, y, line, maxw, cmp ? 9 : 11, tc);
            y += cmp ? 13 : 16;
        }
        if (!any) {
            hui_draw_text_px(&d->surf, x0, y, "(NO PARTITIONS)", cmp ? 9 : 11, mc);
        }
    } else {
        line[0] = 0;
        st_copy(line, sizeof(line), "(MBR READ FAILED RC=");
        st_app_u(line, sizeof(line), g_disk.mbr_rc < 0 ? (uint64_t)(-g_disk.mbr_rc) : 0);
        st_app(line, sizeof(line), ")");
        hui_draw_text_px_raw(&d->surf, x0, y, line, cmp ? 9 : 11, mc);
    }
}

static void draw_log_page(hdesk_t *d)
{
    int cmp = st_compact();
    int x0 = cmp ? 6 : 14;
    int top = st_content_top();
    int fp = cmp ? 9 : 12;
    int hp = cmp ? 9 : 11;
    int rows = st_log_rows();
    int rh = cmp ? 12 : 16;
    int ly = top + (cmp ? 15 : 22);
    uint32_t tc = HUI_COLOR_TEXT;
    uint32_t mc = HUI_COLOR_MUTED;

    char head[128];
    head[0] = 0;
    st_copy(head, sizeof(head), "KERNEL LOG  ");
    st_app_u(head, sizeof(head), (unsigned)g_log_lines);
    st_app(head, sizeof(head), " LINES  ");
    st_app_u(head, sizeof(head), (unsigned)g_log.used);
    st_app(head, sizeof(head), " BYTES");
    hui_draw_text_px_raw(&d->surf, x0, top, head, hp, mc);

    if (g_log_rc < 0) {
        hui_draw_text_px(&d->surf, x0, ly + 4, "LOG SNAPSHOT FAILED", cmp ? 10 : 14, HUI_COLOR_ERR);
        return;
    }
    if (g_log_lines == 0) {
        hui_draw_text_px(&d->surf, x0, ly + 4, "(KERNEL LOG EMPTY)", fp, mc);
        return;
    }
    int maxs = g_log_lines > rows ? g_log_lines - rows : 0;
    g_log_scroll = st_clamp(g_log_scroll, 0, maxs);
    int start = g_log_lines - rows - g_log_scroll;
    if (start < 0) start = 0;
    for (int i = 0; i < rows; i++) {
        int idx = start + i;
        if (idx >= g_log_lines) break;
        int y = ly + i * rh;
        if (y + rh - 2 > st_list_bottom()) break;
        if (i & 1) hdesk_fill_rect(d, x0 - (cmp ? 2 : 4), y - 1,
                                   g_win_w - 2 * x0 + (cmp ? 4 : 8), rh - 1, HUI_COLOR_ROW_ALT);
        char line[192];
        int l = g_log_len[idx];
        if (l > 184) l = 184;
        if (l < 0) l = 0;
        for (int k = 0; k < l; k++) line[k] = g_log.text[g_log_off[idx] + k];
        line[l] = 0;
        st_draw_raw_clip(d, x0, y, line, g_win_w - 2 * x0 - (cmp ? 6 : 12), fp, tc);
    }
    if (maxs > 0) {
        int sx = g_win_w - (cmp ? 5 : 9);
        int sh = rows * rh - 4;
        if (sh < 10) sh = 10;
        hdesk_fill_rect(d, sx, ly, 3, sh, HUI_COLOR_BORDER);
        int th = sh * rows / g_log_lines;
        if (th < 12) th = 12;
        if (th > sh) th = sh;
        int pos = (maxs > 0) ? ((g_log_lines - rows - g_log_scroll) * (sh - th)) / maxs : 0;
        hdesk_fill_rect(d, sx, ly + pos, 3, th, HUI_COLOR_ACCENT);
    }
}

static void draw_ui(hdesk_t *d)
{
    int cmp = st_compact();
    hdesk_fill_rect(d, 0, 0, g_win_w, g_win_h, HUI_COLOR_WINDOW);
    st_clamp_scrolls();

    static const char *const tabs[3] = { "DEVICES", "DISK", "LOG" };
    for (int i = 0; i < 3; i++) {
        int tx, ty, tw, th;
        st_tab_rect(i, &tx, &ty, &tw, &th);
        int on = (g_tab == i);
        hdesk_fill_rect(d, tx, ty, tw, th, on ? HUI_COLOR_ACCENT : HUI_COLOR_BTN);
        hdesk_draw_frame(d, tx, ty, tw, th, on ? 2 : 1,
                         on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
        int fp = cmp ? 9 : 11;
        hui_draw_text_center_px(&d->surf, tx, ty + (th - fp) / 2, tw, tabs[i], fp,
                                on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
    }
    int rbx, rby, rbw, rbh;
    st_refresh_rect(&rbx, &rby, &rbw, &rbh);
    st_button(d, rbx, rby, rbw, rbh, "REFRESH", 0);

    if (g_tab == 0) {
        static const char *const subs[3] = { "PCI", "USB", "DRIVERS" };
        for (int i = 0; i < 3; i++) {
            int tx, ty, tw, th;
            st_subtab_rect(i, &tx, &ty, &tw, &th);
            int on = (g_sub == i);
            hdesk_fill_rect(d, tx, ty, tw, th, on ? HUI_COLOR_ACCENT : HUI_COLOR_ROW);
            hdesk_draw_frame(d, tx, ty, tw, th, on ? 2 : 1,
                             on ? HUI_COLOR_ACCENT : HUI_COLOR_BORDER);
            int fp = cmp ? 9 : 10;
            hui_draw_text_center_px(&d->surf, tx, ty + (th - fp) / 2, tw, subs[i], fp,
                                    on ? hui_color_on_accent(HUI_COLOR_ACCENT) : HUI_COLOR_TEXT);
        }
        draw_devices_page(d);
    } else if (g_tab == 1) {
        draw_disk_page(d);
        static const char *const btns[3] = { "MOUNT USB", "UNMOUNT USB", "RUN FSCK" };
        for (int i = 0; i < 3; i++) {
            int bx, by, bw, bh;
            st_disk_btn_rect(i, &bx, &by, &bw, &bh);
            st_button(d, bx, by, bw, bh, btns[i], 0);
        }
    } else {
        draw_log_page(d);
        int bx, by, bw, bh;
        st_clear_log_rect(&bx, &by, &bw, &bh);
        st_button(d, bx, by, bw, bh, cmp ? "CLEAR" : "CLEAR LOG", 0);
    }

    /* 底部状态/按键提示 */
    int fy = st_footer_y();
    int fp = cmp ? 8 : 10;
    int maxw = g_win_w - (cmp ? 12 : 28);
    if (g_msg[0] && g_ticks - g_msg_ticks < 600) {
        st_draw_raw_clip(d, cmp ? 6 : 14, fy, g_msg, maxw, fp,
                         g_msg_err ? HUI_COLOR_ERR : HUI_COLOR_ACCENT);
    } else {
        const char *hint;
        if (g_tab == 0) hint = cmp ? "R REFRESH  TAB SUBTAB  V VIEW  ESC EXIT"
                                   : "R=REFRESH  TAB=SUB-TAB  V=VIEW  UP/DOWN/PGUP/PGDN=SCROLL  ESC=EXIT";
        else if (g_tab == 1) hint = cmp ? "R REFRESH  M MOUNT  U UNMOUNT  F FSCK  ESC EXIT"
                                        : "R=REFRESH  M=MOUNT USB  U=UNMOUNT USB  F=RUN FSCK  ESC=EXIT";
        else hint = cmp ? "R REFRESH  C CLEAR  UP/DOWN SCROLL  ESC EXIT"
                        : "R=REFRESH  C=CLEAR  UP/DOWN/PGUP/PGDN=SCROLL  ESC=EXIT";
        hui_draw_text_px_raw(&d->surf, cmp ? 6 : 14, fy, hint, fp, HUI_COLOR_MUTED);
    }
}

/* ------------------------------------------------------------------ 动作 */
static void switch_tab(int t)
{
    if (t < 0 || t > 2) return;
    g_tab = t;
    refresh_current(1);
    printf("[SYSTOOLS-GUI] tab=%d\n", g_tab);
}

static void switch_sub(int s)
{
    if (s < 0 || s > 2) return;
    g_sub = s;
    refresh_devices(1);
    printf("[SYSTOOLS-GUI] subtab=%d\n", g_sub);
}

static void do_mount(void)
{
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_USB_MOUNT, 0);
    printf("[SYSTOOLS-GUI] usb mount rc=%d\n", rc);
    st_set_msg(rc == 0 ? "USB MOUNTED" : "MOUNT FAILED (NO USB STORAGE)", rc == 0 ? 0 : 1);
    refresh_disk(1);
}

static void do_umount(void)
{
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_USB_UMOUNT, 0);
    printf("[SYSTOOLS-GUI] usb umount rc=%d\n", rc);
    st_set_msg(rc == 0 ? "USB UNMOUNTED" : "UNMOUNT FAILED", rc == 0 ? 0 : 1);
    refresh_disk(1);
}

static void do_fsck(void)
{
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_FSCK, 0);
    printf("[SYSTOOLS-GUI] fsck rc=%d\n", rc);
    st_set_msg(rc == 0 ? "FSCK: PASS" : "FSCK: ISSUES/FAILED", rc == 0 ? 0 : 1);
    refresh_disk(1);
}

static void do_clear_log(void)
{
    int rc = (int)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_LOG_CLEAR, 0);
    printf("[SYSTOOLS-GUI] log clear rc=%d\n", rc);
    if (rc == 0) {
        g_log_scroll = 0;
        refresh_log(1);
        st_set_msg("KERNEL LOG CLEARED", 0);
    } else {
        st_set_msg("LOG CLEAR FAILED", 1);
    }
}

static void scroll_device_by(int dy)
{
    int rows = (g_sub == 0) ? st_pci_rows() : st_drv_rows();
    int n = (g_sub == 0) ? (int)g_dev.pci_count : (int)g_dev.drivers_returned;
    int maxs = n > rows ? n - rows : 0;
    if (g_sub == 1) return;
    int *sc = &g_dev_scroll[g_sub == 2 ? 2 : 0];
    if (dy == 0x7000) *sc = 0;             /* HOME */
    else if (dy == 0x7001) *sc = maxs;     /* END */
    else *sc = st_clamp(*sc + dy, 0, maxs);
    g_need_draw = 1;
}

static void scroll_log_by(int dy)
{
    int rows = st_log_rows();
    int maxs = g_log_lines > rows ? g_log_lines - rows : 0;
    if (dy == 0x7000) g_log_scroll = maxs; /* HOME -> oldest */
    else if (dy == 0x7001) g_log_scroll = 0; /* END -> newest */
    else g_log_scroll = st_clamp(g_log_scroll + dy, 0, maxs);
    g_need_draw = 1;
}

/* ------------------------------------------------------------------ 主入口 */
int main(void)
{
    printf("[SYSTOOLS-GUI] start pid=%d\n", getpid());
    hdesk_t d;
    if (hdesk_connect(&d, g_win_w, g_win_h, "SYSTEM TOOLS") != 0) {
        printf("[SYSTOOLS-GUI] FAIL connect\n");
        return 1;
    }
    g_win_w = d.surf.w;
    g_win_h = d.surf.h;
    hdesk_set_resizable(&d, 1);
    hui_theme_load();
    refresh_devices(1);
    refresh_disk(1);
    refresh_log(1);
    draw_ui(&d);
    hdesk_commit(&d);
    printf("[SYSTOOLS-GUI] READY pid=%d win=%dx%d pci=%u drv=%u/%u sectors=%u ext2=%d lines=%d\n",
           getpid(), g_win_w, g_win_h, (unsigned)g_dev.pci_count,
           (unsigned)g_dev.driver_active, (unsigned)g_dev.driver_count,
           (unsigned)g_disk.total_sectors, g_disk.ext2_mounted, g_log_lines);

    int quit = 0, ticks = 0, prev_buttons = 0;
    while (!quit) {
        int kind, code, x, y, buttons;
        while (hdesk_poll_event(&d, &kind, &code, &x, &y, &buttons)) {
            if (kind == HDESK_EV_RESIZE) {
                g_win_w = d.surf.w;
                g_win_h = d.surf.h;
                printf("[SYSTOOLS-GUI] resize %dx%d reflow\n", g_win_w, g_win_h);
                g_need_draw = 1;
            } else if (kind == HDESK_EV_KEY) {
                if (code == 27) { quit = 1; continue; }
                if (code == '1') { switch_tab(0); continue; }
                if (code == '2') { switch_tab(1); continue; }
                if (code == '3') { switch_tab(2); continue; }
                if (code == 'v' || code == 'V') { switch_tab((g_tab + 1) % 3); continue; }
                if (code == '\t' || code == 0x0F) {
                    if (g_tab == 0) switch_sub((g_sub + 1) % 3);
                    else switch_tab((g_tab + 1) % 3);
                    continue;
                }
                if (code == 'r' || code == 'R') {
                    refresh_current(1);
                    st_set_msg("REFRESHED", 0);
                    continue;
                }
                if (g_tab == 0) {
                    int drows = (g_sub == 2) ? st_drv_rows() : st_pci_rows();
                    if (code == 0x90 || code == 0x48) scroll_device_by(-1);
                    else if (code == 0x91 || code == 0x50) scroll_device_by(1);
                    else if (code == 0x94) scroll_device_by(-drows);
                    else if (code == 0x95) scroll_device_by(drows);
                    else if (code == 0x96) scroll_device_by(0x7000);
                    else if (code == 0x97) scroll_device_by(0x7001);
                } else if (g_tab == 1) {
                    if (code == 'm' || code == 'M') do_mount();
                    else if (code == 'u' || code == 'U') do_umount();
                    else if (code == 'f' || code == 'F') do_fsck();
                } else {
                    int rows = st_log_rows();
                    if (code == 'c' || code == 'C') do_clear_log();
                    else if (code == 0x90 || code == 0x48) scroll_log_by(1);
                    else if (code == 0x91 || code == 0x50) scroll_log_by(-1);
                    else if (code == 0x94) scroll_log_by(rows);
                    else if (code == 0x95) scroll_log_by(-rows);
                    else if (code == 0x96) scroll_log_by(0x7000);
                    else if (code == 0x97) scroll_log_by(0x7001);
                }
            } else if (kind == HDESK_EV_MOUSE) {
                int lbtn = (buttons & 1) != 0;
                int lp = lbtn && !(prev_buttons & 1);
                prev_buttons = buttons;
                if (!lp) continue;
                int hit = 0;
                for (int i = 0; i < 3 && !hit; i++) {
                    int tx, ty, tw, th;
                    st_tab_rect(i, &tx, &ty, &tw, &th);
                    if (hdesk_hit(x, y, tx, ty, tw, th)) { switch_tab(i); hit = 1; }
                }
                if (hit) continue;
                int rbx, rby, rbw, rbh;
                st_refresh_rect(&rbx, &rby, &rbw, &rbh);
                if (hdesk_hit(x, y, rbx, rby, rbw, rbh)) {
                    refresh_current(1);
                    st_set_msg("REFRESHED", 0);
                    continue;
                }
                if (g_tab == 0) {
                    for (int i = 0; i < 3; i++) {
                        int tx, ty, tw, th;
                        st_subtab_rect(i, &tx, &ty, &tw, &th);
                        if (hdesk_hit(x, y, tx, ty, tw, th)) { switch_sub(i); break; }
                    }
                } else if (g_tab == 1) {
                    for (int i = 0; i < 3; i++) {
                        int bx, by, bw, bh;
                        st_disk_btn_rect(i, &bx, &by, &bw, &bh);
                        if (hdesk_hit(x, y, bx, by, bw, bh)) {
                            if (i == 0) do_mount();
                            else if (i == 1) do_umount();
                            else do_fsck();
                            break;
                        }
                    }
                } else {
                    int bx, by, bw, bh;
                    st_clear_log_rect(&bx, &by, &bw, &bh);
                    if (hdesk_hit(x, y, bx, by, bw, bh)) do_clear_log();
                }
            }
        }
        g_ticks = ticks;
        if (ticks > 0 && (ticks % 32) == 0 && hui_theme_poll()) g_need_draw = 1;
        if (ticks > 0 && (ticks % 100) == 0) refresh_current(0);
        if (g_need_draw) {
            draw_ui(&d);
            hdesk_commit(&d);
            g_need_draw = 0;
        }
        ticks++;
        syscall1(SYS_SLEEP, 10);
    }
    hdesk_close(&d);
    printf("[SYSTOOLS-GUI] EXIT ticks=%d\n", ticks);
    return 0;
}

void _start(void)
{
    exit(main());
}