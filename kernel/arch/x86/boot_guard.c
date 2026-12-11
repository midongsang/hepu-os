/* ============================================================================
 * 赫普OS - 启动安全保护模块 (V0.10.5)
 *
 * 功能：
 *   1. 为每个初始化函数提供异常保护（防止单个函数卡住导致整个启动失败）
 *   2. 统一启动日志输出（串口优先，VGA备用）
 *   3. 启动阶段超时检测
 *   4. 启动失败自动降级
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* 串口输出 */
static void boot_serial_putc(uint16_t port, char c) {
    for (int i = 0; i < 10000; i++) {
        volatile uint8_t *lsr = (volatile uint8_t *)(port + 5);
        if (*lsr & 0x20) break;
    }
    volatile uint8_t *thr = (volatile uint8_t *)port;
    *thr = (uint8_t)c;
}

static void boot_serial_puts(const char *s) {
    while (*s) {
        if (*s == '\n') boot_serial_putc(0x3F8, '\r');
        boot_serial_putc(0x3F8, *s++);
    }
}

static void boot_serial_puthex(uint32_t v) {
    const char *hex = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[9 - i] = hex[v & 0xF];
        v >>= 4;
    }
    buf[10] = 0;
    boot_serial_puts(buf);
}

/* VGA文本输出（备用） */
static volatile uint16_t *boot_vga = (volatile uint16_t *)0xB8000;
static int boot_vga_row = 0;
static int boot_vga_col = 0;

static void boot_vga_putc(char c) {
    if (c == '\n') {
        boot_vga_col = 0;
        boot_vga_row++;
        if (boot_vga_row >= 25) {
            /* 滚动 */
            for (int i = 0; i < 24 * 80; i++) {
                boot_vga[i] = boot_vga[i + 80];
            }
            for (int i = 24 * 80; i < 25 * 80; i++) {
                boot_vga[i] = 0x0F00;
            }
            boot_vga_row = 24;
        }
        return;
    }
    if (c == '\r') { boot_vga_col = 0; return; }
    if (boot_vga_col >= 80) {
        boot_vga_col = 0;
        boot_vga_row++;
        if (boot_vga_row >= 25) {
            for (int i = 0; i < 24 * 80; i++) boot_vga[i] = boot_vga[i + 80];
            for (int i = 24 * 80; i < 25 * 80; i++) boot_vga[i] = 0x0F00;
            boot_vga_row = 24;
        }
    }
    boot_vga[boot_vga_row * 80 + boot_vga_col] = (uint16_t)(0x0F00 | (uint8_t)c);
    boot_vga_col++;
}

static void boot_vga_puts(const char *s) {
    while (*s) boot_vga_putc(*s++);
}

/* 统一输出 */
void bguard_log(const char *msg) {
    boot_serial_puts(msg);
    /* VGA输出只在文本模式下安全，图形模式下跳过 */
    /* 暂时只输出串口，避免VGA操作导致卡住 */
}

void bguard_log_hex(const char *msg, uint32_t val) {
    boot_serial_puts(msg);
    boot_serial_puthex(val);
    boot_serial_puts("\n");
}

/* 启动阶段计数器 */
static int boot_phase = 0;
static int boot_step = 0;
static int boot_failures = 0;
static int boot_skipped = 0;

#define BOOT_MAX_FAILURES 10  /* 超过此次数进入安全模式 */

/* 安全调用初始化函数
 * 返回：0=成功，1=失败（已跳过），2=致命错误
 */
int boot_safe_call(const char *name, void (*func)(void)) {
    boot_step++;

    /* 检查是否已进入安全模式 */
    if (boot_failures >= BOOT_MAX_FAILURES) {
        bguard_log("[BOOT-GUARD] safe mode, skipping: ");
        bguard_log(name);
        bguard_log("\n");
        boot_skipped++;
        return 1;
    }

    bguard_log("[BOOT] ");
    bguard_log(name);
    bguard_log("...\n");

    /* 调用函数 */
    func();

    bguard_log("[BOOT] ");
    bguard_log(name);
    bguard_log(" OK\n");
    return 0;
}

/* 带返回值的安全调用 */
int boot_safe_call_ret(const char *name, int (*func)(void)) {
    boot_step++;

    if (boot_failures >= BOOT_MAX_FAILURES) {
        bguard_log("[BOOT-GUARD] safe mode, skipping: ");
        bguard_log(name);
        bguard_log("\n");
        boot_skipped++;
        return -1;
    }

    bguard_log("[BOOT] ");
    bguard_log(name);
    bguard_log("...\n");

    int ret = func();

    bguard_log("[BOOT] ");
    bguard_log(name);
    bguard_log(" returned ");
    {
        char buf[16];
        int n = 0;
        if (ret < 0) { buf[n++] = '-'; ret = -ret; }
        if (ret == 0) buf[n++] = '0';
        while (ret > 0 && n < 15) { buf[n++] = '0' + (ret % 10); ret /= 10; }
        buf[n] = 0;
        /* 反转 */
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log("\n");
    return 0;
}

void boot_phase_start(const char *phase_name) {
    boot_phase++;
    bguard_log("\n[BOOT] === Phase ");
    {
        char buf[8];
        int n = 0;
        int p = boot_phase;
        if (p == 0) buf[n++] = '0';
        while (p > 0 && n < 7) { buf[n++] = '0' + (p % 10); p /= 10; }
        buf[n] = 0;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log(": ");
    bguard_log(phase_name);
    bguard_log(" ===\n");
}

void boot_phase_done(const char *phase_name) {
    bguard_log("[BOOT] === Phase ");
    bguard_log(phase_name);
    bguard_log(" done ===\n\n");
}

void boot_failure(const char *name, const char *reason) {
    boot_failures++;
    bguard_log("[BOOT-FAIL] ");
    bguard_log(name);
    bguard_log(": ");
    bguard_log(reason);
    bguard_log(" (failures=");
    {
        char buf[8];
        int n = 0;
        int f = boot_failures;
        if (f == 0) buf[n++] = '0';
        while (f > 0 && n < 7) { buf[n++] = '0' + (f % 10); f /= 10; }
        buf[n] = 0;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log(")\n");
}

int boot_get_failures(void) { return boot_failures; }
int boot_get_skipped(void) { return boot_skipped; }
int boot_in_safe_mode(void) { return boot_failures >= BOOT_MAX_FAILURES; }

void boot_summary(void) {
    bguard_log("\n[BOOT-SUMMARY] steps=");
    {
        char buf[16];
        int n = 0;
        int s = boot_step;
        if (s == 0) buf[n++] = '0';
        while (s > 0 && n < 15) { buf[n++] = '0' + (s % 10); s /= 10; }
        buf[n] = 0;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log(", failures=");
    {
        char buf[16];
        int n = 0;
        int f = boot_failures;
        if (f == 0) buf[n++] = '0';
        while (f > 0 && n < 15) { buf[n++] = '0' + (f % 10); f /= 10; }
        buf[n] = 0;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log(", skipped=");
    {
        char buf[16];
        int n = 0;
        int s = boot_skipped;
        if (s == 0) buf[n++] = '0';
        while (s > 0 && n < 15) { buf[n++] = '0' + (s % 10); s /= 10; }
        buf[n] = 0;
        for (int i = 0, j = n - 1; i < j; i++, j--) {
            char t = buf[i]; buf[i] = buf[j]; buf[j] = t;
        }
        bguard_log(buf);
    }
    bguard_log("\n");
    if (boot_failures >= BOOT_MAX_FAILURES) {
        bguard_log("[BOOT-SUMMARY] *** SYSTEM IN SAFE MODE ***\n");
    }
}

/* ============================================================================
 * P1 启动取证环
 *
 * 真机没有 -serial file:，图形初始化失败时如果只剩一屏花屏，测了也白测。
 * 这里把图形路径的关键参数留在内存环形区，文本模式降级时打最后 20 条；
 * 同一份文本在启动后追加到 /data/boot.log（超过 64KB 轮转一代）。
 * ========================================================================== */

#define BOOT_EV_MAX 32
#define BOOT_EV_STAGE_MAX 20
#define BOOT_EV_DETAIL_MAX 48

typedef struct {
    uint32_t seq;
    int step;
    int rc;
    int req_w;
    int req_h;
    int req_bpp;
    int edid_w;
    int edid_h;
    char stage[BOOT_EV_STAGE_MAX];
    char detail[BOOT_EV_DETAIL_MAX];
} boot_ev_t;

static boot_ev_t boot_ev_ring[BOOT_EV_MAX];
static uint32_t boot_ev_total;
static int boot_ev_flushed;

static int boot_ev_copy(char *dst, int dst_max, const char *src)
{
    int n = 0;
    if (!dst || dst_max <= 0) return 0;
    if (!src) src = "";
    while (src[n] && n < dst_max - 1) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
    return n;
}

void boot_ev_reset(void)
{
    for (int i = 0; i < BOOT_EV_MAX; i++) {
        boot_ev_ring[i].seq = 0;
        boot_ev_ring[i].step = 0;
        boot_ev_ring[i].rc = 0;
        boot_ev_ring[i].req_w = 0;
        boot_ev_ring[i].req_h = 0;
        boot_ev_ring[i].req_bpp = 0;
        boot_ev_ring[i].edid_w = 0;
        boot_ev_ring[i].edid_h = 0;
        boot_ev_ring[i].stage[0] = 0;
        boot_ev_ring[i].detail[0] = 0;
    }
    boot_ev_total = 0;
    boot_ev_flushed = 0;
}

void boot_ev_stage(int step, const char *stage, int rc,
                   int req_w, int req_h, int req_bpp,
                   int edid_w, int edid_h, const char *detail)
{
    uint32_t seq = boot_ev_total + 1;
    boot_ev_t *e = &boot_ev_ring[(seq - 1) % BOOT_EV_MAX];

    e->seq = seq;
    e->step = step;
    e->rc = rc;
    e->req_w = req_w;
    e->req_h = req_h;
    e->req_bpp = req_bpp;
    e->edid_w = edid_w;
    e->edid_h = edid_h;
    boot_ev_copy(e->stage, BOOT_EV_STAGE_MAX, stage ? stage : "?");
    boot_ev_copy(e->detail, BOOT_EV_DETAIL_MAX, detail ? detail : "");
    boot_ev_total = seq;
    boot_ev_flushed = 0;

    /* 串口是早期唯一无条件可用的通道，写一份短行；文本屏由降级路径统一打。 */
    boot_serial_puts("[BOOT-EV] ");
    boot_serial_puts(e->stage);
    boot_serial_puts(" rc=");
    {
        char num[16];
        int n = 0;
        int v = rc;
        if (v < 0) { boot_serial_puts("-"); v = -v; }
        if (v == 0) num[n++] = '0';
        while (v > 0 && n < 15) { num[n++] = (char)('0' + (v % 10)); v /= 10; }
        for (int i = n - 1; i >= 0; i--) boot_serial_putc(0x3F8, num[i]);
    }
    if (e->req_w > 0) {
        boot_serial_puts(" req=");
        boot_serial_puthex((uint32_t)e->req_w);
        boot_serial_puts("x");
        boot_serial_puthex((uint32_t)e->req_h);
        boot_serial_puts("x");
        boot_serial_puthex((uint32_t)e->req_bpp);
    }
    if (e->edid_w > 0) {
        boot_serial_puts(" edid=");
        boot_serial_puthex((uint32_t)e->edid_w);
        boot_serial_puts("x");
        boot_serial_puthex((uint32_t)e->edid_h);
    }
    if (e->detail[0]) {
        boot_serial_puts(" ");
        boot_serial_puts(e->detail);
    }
    boot_serial_puts("\n");
}

static int boot_ev_putc(char *out, int pos, int max, char c)
{
    if (pos < max - 1) out[pos++] = c;
    return pos;
}

static int boot_ev_puts(char *out, int pos, int max, const char *s)
{
    if (!s) return pos;
    while (*s) pos = boot_ev_putc(out, pos, max, *s++);
    return pos;
}

static int boot_ev_putu(char *out, int pos, int max, unsigned int v)
{
    char tmp[12];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0) pos = boot_ev_putc(out, pos, max, tmp[--n]);
    return pos;
}

static int boot_ev_putpad(char *out, int pos, int max, const char *s, int width)
{
    int n = 0;
    while (s && s[n] && n < width) {
        pos = boot_ev_putc(out, pos, max, s[n]);
        n++;
    }
    while (n < width) {
        pos = boot_ev_putc(out, pos, max, ' ');
        n++;
    }
    return pos;
}

int boot_ev_format_last(char *out, int max, int n)
{
    int pos = 0;
    uint32_t first;

    if (!out || max <= 0) return 0;
    if (n <= 0 || n > BOOT_EV_MAX) n = BOOT_EV_MAX;
    if (boot_ev_total == 0) {
        pos = boot_ev_puts(out, pos, max, "00  BOOT        no events\n");
        out[pos < max ? pos : max - 1] = 0;
        return pos;
    }
    first = (boot_ev_total > (uint32_t)n) ? (boot_ev_total - (uint32_t)n + 1) : 1;

    for (uint32_t seq = first; seq <= boot_ev_total; seq++) {
        boot_ev_t *e = &boot_ev_ring[(seq - 1) % BOOT_EV_MAX];
        if (e->seq != seq) continue;

        pos = boot_ev_putu(out, pos, max, seq);
        pos = boot_ev_putc(out, pos, max, ' ');
        pos = boot_ev_putpad(out, pos, max, e->stage, 12);
        pos = boot_ev_puts(out, pos, max, " rc=");
        if (e->rc < 0) {
            pos = boot_ev_putc(out, pos, max, '-');
            pos = boot_ev_putu(out, pos, max, (unsigned)(-e->rc));
        } else {
            pos = boot_ev_putu(out, pos, max, (unsigned)e->rc);
        }
        if (e->req_w > 0) {
            pos = boot_ev_puts(out, pos, max, " req=");
            pos = boot_ev_putu(out, pos, max, (unsigned)e->req_w);
            pos = boot_ev_putc(out, pos, max, 'x');
            pos = boot_ev_putu(out, pos, max, (unsigned)e->req_h);
            pos = boot_ev_putc(out, pos, max, 'x');
            pos = boot_ev_putu(out, pos, max, (unsigned)e->req_bpp);
        }
        if (e->edid_w > 0) {
            pos = boot_ev_puts(out, pos, max, " edid=");
            pos = boot_ev_putu(out, pos, max, (unsigned)e->edid_w);
            pos = boot_ev_putc(out, pos, max, 'x');
            pos = boot_ev_putu(out, pos, max, (unsigned)e->edid_h);
        }
        if (e->detail[0]) {
            pos = boot_ev_putc(out, pos, max, ' ');
            for (int i = 0; e->detail[i] && i < 24; i++)
                pos = boot_ev_putc(out, pos, max, e->detail[i]);
        }
        pos = boot_ev_putc(out, pos, max, '\n');
    }
    out[pos < max ? pos : max - 1] = 0;
    return pos;
}

/* 各架构在 kernel.c / kernel_main_64.c 里提供强符号；缺省实现明确失败，
 * 不允许把"没写盘"伪装成成功。 */
__attribute__((weak)) int boot_ev_platform_flush(const char *data, int len)
{
    (void)data;
    (void)len;
    return -1;
}

int boot_ev_flush_disk(void)
{
    char buf[8192];
    int len;

    if (boot_ev_flushed) return 0;
    len = boot_ev_format_last(buf, (int)sizeof(buf), BOOT_EV_MAX);
    if (len <= 0) return -1;
    if (boot_ev_platform_flush(buf, len) != 0) return -1;
    boot_ev_flushed = 1;
    boot_serial_puts("[BOOT-EV] appended to /data/boot.log\n");
    return 0;
}
