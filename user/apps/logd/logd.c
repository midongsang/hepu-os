/* ============================================================================
 * Hepu OS - logd（OPEN-05，形态 B：非驻留用户态 worker）
 *
 * 定位：内核周期拉起的短命进程。单次执行链路：
 *   1. 读 RTC 日期，拼按日期命名的落盘文件 /var/log/hepu/YYYY-MM-DD.log；
 *   2. 读游标文件 .cursor 里上次消费到的序号；
 *   3. 经 SYS_EVENT_LOG_PULL 拉取游标之后的普通环条目；
 *   4. 追加写回当日文件（ext2 无原地追加原语：读旧文件 -> 内存拼接 -> 整文件写回）；
 *   5. 游标落盘后 exit(0)，把 CPU 交还内核主循环。
 *
 * 明确边界：
 *   - 本程序**不是常驻 daemon**：不做 while(1)，不忙等；内核调研已证明 BSP
 *     无可抢占用户调度，常驻会冻结桌面主循环。
 *   - 游标是普通环 256 条容量内的尽力增量消费；落后过环容量时旧记录已被覆盖，
 *     缺口由内核侧 oldest_seq 判定，本程序只按返回结果落盘，不承诺不丢历史。
 *   - 远程 syslog：32/64 位 logd 都读 /var/log/hepu/syslog.conf；64 位走
 *     SYS_SYSLOG_SEND(240) 经 udp64_send 发到真实网卡，失败只丢远端副本。
 * ========================================================================== */
#include "../../ulib.h"

/* O_CREAT 字面量，与内核 fs_open_sys.c FS_O_CREAT=0x40 对齐。 */
#define LOGD_O_CREAT 0x40
#define LOGD_O_WRONLY 1
#define LOGD_O_RDONLY 0
#define LOGD_O_TRUNC 0x200

#define LOGD_MAX_PULL   16
#define SYS_SYSLOG_SEND 240
#define SYS_FSYNC 234
#define LOGD_OLD_BUF    4096
#define LOGD_NEW_BUF    4096

static hepu_event_entry_t g_entries[LOGD_MAX_PULL];
static unsigned char g_old[LOGD_OLD_BUF];
static unsigned char g_new[LOGD_NEW_BUF];
static unsigned char g_mix[LOGD_OLD_BUF + LOGD_NEW_BUF];
static char g_line[220];

static void out(const char *s)
{
    while (*s) write(STDOUT_FILENO, s++, 1);
}

static void out_dec(uint32_t v)
{
    char b[12]; int i = 0;
    if (v == 0) { write(STDOUT_FILENO, "0", 1); return; }
    while (v && i < 12) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

static const char *level_name(uint8_t lv)
{
    switch (lv) {
        case 0: return "DEBUG";
        case 1: return "INFO";
        case 2: return "WARN";
        case 3: return "ERROR";
        case 4: return "FATAL";
        default: return "?";
    }
}

/* ---- 行拼接（手工，不走 printf：freestanding 下变参在本加载器会 #PF） ---- */
static int l_puts(char *d, int cap, int pos, const char *s)
{
    while (*s && pos + 1 < cap) d[pos++] = *s++;
    return pos;
}

static int l_dec(char *d, int cap, int pos, uint32_t v, int width)
{
    char b[12]; int i = 0;
    if (v == 0) b[i++] = '0';
    while (v && i < 12) { b[i++] = (char)('0' + v % 10); v /= 10; }
    int digits = i;
    /* 补零只写输出缓冲，绝不递增 b 的索引；反序阶段只写真实 digits。 */
    while (digits < width && pos + 1 < cap) { d[pos++] = '0'; digits++; }
    while (i > 0 && pos + 1 < cap) d[pos++] = b[--i];
    return pos;
}

static int l_hex(char *d, int cap, int pos, uint32_t v)
{
    static const char h[] = "0123456789abcdef";
    char b[8]; int i = 0;
    if (v == 0) b[i++] = '0';
    while (v && i < 8) { b[i++] = h[v & 0xF]; v >>= 4; }
    int digits = i;
    /* 定宽 8 位十六进制零填充：补零只写输出，反序只写真实 digits。 */
    while (digits < 8 && pos + 1 < cap) { d[pos++] = '0'; digits++; }
    while (i > 0 && pos + 1 < cap) d[pos++] = b[--i];
    return pos;
}

static int l_str_pad(char *d, int cap, int pos, const char *s, int w)
{
    int n = 0;
    while (s[n] && n < w) { if (pos + 1 < cap) d[pos++] = s[n]; n++; }
    while (n < w) { if (pos + 1 < cap) d[pos++] = ' '; n++; }
    return pos;
}

static int mkdir(const char *p)
{
    return (int)syscall2(SYS_MKDIR, (uint64_t)p, 0);
}

/* 整文件读入；返回读到的字节数（不存在/失败视为 0）。 */
static int read_whole(const char *path, unsigned char *buf, int cap)
{
    int fd = open(path, LOGD_O_RDONLY);
    if (fd < 0) return 0;
    int total = 0;
    for (;;) {
        int r = read(fd, buf + total, cap - total);
        if (r <= 0) break;
        total += r;
        if (total >= cap) break;
    }
    close(fd);
    return total;
}

/* 整文件写回（内核 write 按块读改写；这里一次性把 mix 全量写出）。 */
static int write_whole(const char *path, const unsigned char *buf, int len)
{
    /* 整文件重写：必须 O_TRUNC，否则新内容比旧文件短时会留下旧尾巴。 */
    int fd = open(path, LOGD_O_WRONLY | LOGD_O_CREAT | LOGD_O_TRUNC);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = write(fd, buf + off, len - off);
        if (w <= 0) { close(fd); return -1; }
        off += w;
    }
    /* 写后 fsync：保证本批日志真正落盘，调用方再推进 .cursor。 */
    if ((int)syscall1(SYS_FSYNC, (uint64_t)fd) != 0) { close(fd); return -1; }
    close(fd);
    return len;
}

/* 远程 syslog 配置：/var/log/hepu/syslog.conf，格式 "a.b.c.d port"。
 * 与 32 位 logd32 同口径；文件不存在/格式不合法时远端保持关闭。 */
static int take_dec(const unsigned char *b, int n, int *pi, uint32_t *out)
{
    int i = *pi; uint32_t v = 0; int digits = 0;
    while (i < n && b[i] >= '0' && b[i] <= '9') {
        v = v * 10u + (uint32_t)(b[i] - '0');
        if (v > 65535u) v = 65535u;
        i++; digits++;
    }
    if (!digits) return -1;
    *pi = i; *out = v; return 0;
}

static int load_syslog_conf(const char *path, uint32_t *ip, uint16_t *port)
{
    unsigned char b[64];
    int n = read_whole(path, b, (int)sizeof(b) - 1);
    if (n <= 0) return 0;
    int i = 0; uint32_t o[4];
    for (int k = 0; k < 4; k++) {
        if (take_dec(b, n, &i, &o[k]) != 0 || o[k] > 255u) return 0;
        if (k < 3) {
            if (i >= n || b[i] != '.') return 0;
            i++;
        }
    }
    if (i >= n || (b[i] != ' ' && b[i] != '\t')) return 0;
    i++;
    uint32_t p = 0;
    if (take_dec(b, n, &i, &p) != 0 || p == 0 || p > 65535u) return 0;
    *ip = (o[0] << 24) | (o[1] << 16) | (o[2] << 8) | o[3];
    *port = (uint16_t)p;
    return 1;
}

/* 拼一条 syslog 报文：PRI 按日志级别映射，后接本地日志行。
 * 与 32 位一致，不写 RFC5424 头；单条 256 字节以内。 */
static int syslog_send_event(const char *line, int len, uint8_t level,
                             uint32_t ip, uint16_t port)
{
    static const uint8_t sev[] = { 7, 6, 4, 3, 2 }; /* DEBUG/INFO/WARN/ERROR/FATAL */
    uint32_t pri = 8u + (level < 5u ? sev[level] : 5u);
    char msg[256]; int p = 0;
    msg[p++] = '<';
    if (pri >= 100u) msg[p++] = (char)('0' + (pri / 100u) % 10u);
    if (pri >= 10u) msg[p++] = (char)('0' + (pri / 10u) % 10u);
    msg[p++] = (char)('0' + pri % 10u);
    msg[p++] = '>';
    for (int i = 0; i < len && p < (int)sizeof(msg) - 1; i++) msg[p++] = line[i];
    return (int)syscall4(SYS_SYSLOG_SEND, (uint64_t)msg, (uint64_t)p, ip, (uint64_t)port);
}

/* 掉电/截断后的尾部修复：整文件重写时若旧尾不是换行，新条目会粘在半行上。
 * 由调用方在拼接时补一个换行；返回值 1 表示补过。 */
static int tail_needs_newline(const unsigned char *buf, int len)
{
    return len > 0 && buf[len - 1] != '\n';
}

/* 日志尾部恢复：若 .cursor 落后于当日日志最后一条事件（掉电时游标文件
 * 先丢/晚写），以日志尾部 seq 为准，避免下次把整批重复进日志。只在
 * 当天日志里最后一个 # boot 之后找事件；无 # boot 的缺口日志从文件头
 * 开始找。日志行首是 8 位 seq，后接空格。 */
static void scan_log_line(const char *line, int len, uint32_t *max)
{
    if (len >= 7 && line[0] == '#' && line[1] == ' ' &&
        line[2] == 'b' && line[3] == 'o' && line[4] == 'o' &&
        line[5] == 't' && line[6] == ' ') {
        *max = 0;
        return;
    }
    if (len <= 0 || line[0] < '0' || line[0] > '9') return;
    uint32_t v = 0;
    int i = 0;
    while (i < len && line[i] >= '0' && line[i] <= '9') {
        v = v * 10u + (uint32_t)(line[i] - '0');
        i++;
    }
    if (i < len && line[i] == ' ' && v > *max) *max = v;
}

static uint32_t recover_cursor_from_log(const char *path, uint32_t after)
{
    if (after == 0) return 0;   /* 游标为 0：本次启动首批，日志可能是上一 boot */
    int fd = open(path, LOGD_O_RDONLY);
    if (fd < 0) return 0;
    char line[256];
    char chunk[256];
    int ll = 0;
    uint32_t max = 0;
    int r;
    while ((r = read(fd, chunk, sizeof(chunk))) > 0) {
        for (int k = 0; k < r; k++) {
            char c = chunk[k];
            if (c == '\n') {
                scan_log_line(line, ll, &max);
                ll = 0;
            } else if (ll < (int)sizeof(line) - 1) {
                line[ll++] = c;
            }
        }
    }
    scan_log_line(line, ll, &max);
    close(fd);
    if (max > after) return max;
    return 0;
}

/* 读游标文件（纯十进制序号文本）；不存在/损坏返回 0。 */
static uint32_t read_cursor(const char *path)
{
    unsigned char b[16];
    int n = read_whole(path, b, sizeof(b) - 1);
    if (n <= 0) return 0;
    b[n] = 0;
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        if (b[i] < '0' || b[i] > '9') break;
        v = v * 10u + (uint32_t)(b[i] - '0');
    }
    return v;
}

static int write_cursor(const char *path, uint32_t seq)
{
    char b[12]; int i = 0;
    if (seq == 0) b[i++] = '0';
    while (seq && i < 12) { b[i++] = (char)('0' + seq % 10); seq /= 10; }
    /* 反序写回 */
    char rev[12]; int j = 0;
    while (i > 0) rev[j++] = b[--i];
    return write_whole(path, (const unsigned char *)rev, j);
}

int main(void)
{
    uint32_t tm[6] = { 0, 0, 0, 0, 0, 0 };
    int date_rc = event_log_date(tm);

    /* 目录逐级创建：ext2 建文件不会自动建父目录。存在与否的错误都忽略。 */
    mkdir("/var");
    mkdir("/var/log");
    mkdir("/var/log/hepu");

    char dir[32];
    const char *dirp = "/var/log/hepu/";
    int dp = 0;
    while (dirp[dp] && dp < (int)sizeof(dir) - 1) { dir[dp] = dirp[dp]; dp++; }
    dir[dp] = 0;

    char dated[40];
    dated[0] = 0;
    l_str_pad(dated, sizeof(dated), 0, dir, dp);
    if (date_rc == 0 && tm[0] > 1970) {
        int p = dp;
        p = l_dec(dated, sizeof(dated), p, tm[0], 4);
        dated[p++] = '-';
        p = l_dec(dated, sizeof(dated), p, tm[1], 2);
        dated[p++] = '-';
        p = l_dec(dated, sizeof(dated), p, tm[2], 2);
        dated[p++] = '.';
        dated[p++] = 'l'; dated[p++] = 'o'; dated[p++] = 'g'; dated[p] = 0;
    } else {
        l_puts(dated, sizeof(dated), dp, "unknown.log");
    }

    /* 远端 syslog 可选：只有配置合法才开启；首条失败停本轮远端发送。 */
    uint32_t syslog_ip = 0;
    uint16_t syslog_port = 0;
    int remote_enabled = load_syslog_conf("/var/log/hepu/syslog.conf",
                                          &syslog_ip, &syslog_port);
    int remote_sent = 0, remote_fail = 0;

    const char *cursor_path = "/var/log/hepu/.cursor";
    uint32_t after = read_cursor(cursor_path);
    uint32_t cursor_before = after;
    uint32_t recovered = recover_cursor_from_log(dated, after);
    if (recovered > after) after = recovered;

    uint32_t last = 0;
    int n = event_log_pull(after, g_entries, LOGD_MAX_PULL, &last, 0);

    int new_len = 0;
    /* 游标为 0：本次启动首批，先写会话头把两次启动分开。 */
    if (after == 0 && n > 0) {
        char head[64];
        int hp = 0;
        hp = l_puts(head, sizeof(head), hp, "# boot ");
        hp = l_dec(head, sizeof(head), hp, tm[0], 4);
        head[hp++] = '-';
        hp = l_dec(head, sizeof(head), hp, tm[1], 2);
        head[hp++] = '-';
        hp = l_dec(head, sizeof(head), hp, tm[2], 2);
        head[hp++] = ' ';
        hp = l_dec(head, sizeof(head), hp, tm[3], 2);
        head[hp++] = ':';
        hp = l_dec(head, sizeof(head), hp, tm[4], 2);
        head[hp++] = ':';
        hp = l_dec(head, sizeof(head), hp, tm[5], 2);
        head[hp++] = '\n';
        if (hp <= LOGD_NEW_BUF) {
            for (int k = 0; k < hp; k++) g_new[new_len++] = (unsigned char)head[k];
        }
    }
    for (int i = 0; i < n; i++) {
        int p = 0;
        p = l_dec(g_line, sizeof(g_line), p, g_entries[i].seq, 8);
        g_line[p++] = ' ';
        p = l_hex(g_line, sizeof(g_line), p,
                  (uint32_t)(g_entries[i].tick >> 32));
        p = l_hex(g_line, sizeof(g_line), p,
                  (uint32_t)(g_entries[i].tick & 0xFFFFFFFFu));
        g_line[p++] = ' ';
        p = l_str_pad(g_line, sizeof(g_line), p,
                      level_name(g_entries[i].level), 5);
        g_line[p++] = ' ';
        p = l_str_pad(g_line, sizeof(g_line), p, g_entries[i].source, 12);
        g_line[p++] = ' ';
        p = l_puts(g_line, sizeof(g_line), p, "pid=");
        p = l_dec(g_line, sizeof(g_line), p, g_entries[i].pid, 0);
        g_line[p++] = ' ';
        p = l_puts(g_line, sizeof(g_line), p, "code=");
        p = l_dec(g_line, sizeof(g_line), p, g_entries[i].code, 0);
        g_line[p++] = ' ';
        p = l_puts(g_line, sizeof(g_line), p, g_entries[i].msg);
        g_line[p++] = '\n';

        if (new_len + p > LOGD_NEW_BUF) break;
        for (int k = 0; k < p; k++) g_new[new_len++] = (unsigned char)g_line[k];

        if (remote_enabled) {
            if (syslog_send_event(g_line, p, g_entries[i].level,
                                  syslog_ip, syslog_port) == 0) {
                remote_sent++;
            } else {
                remote_fail++;
                remote_enabled = 0;
            }
        }
    }

    int old_len = read_whole(dated, g_old, LOGD_OLD_BUF);

    int wrote = 0;
    if (new_len > 0) {
        /* 旧内容让位：新条目整体优先进得去；旧文件超长部分截断（边界说明见头注释）。 */
        int old_keep = old_len;
        /* 先给换行留 1 字节，再按“实际保留到的旧尾”判断是否需要补：若截断
         * 正好切在半行，不能因为原文件尾是换行就跳过补行。 */
        if (old_keep + new_len + 1 > (int)sizeof(g_mix))
            old_keep = (int)sizeof(g_mix) - new_len - 1;
        if (old_keep < 0) old_keep = 0;
        int need_nl = tail_needs_newline(g_old, old_keep);
        for (int k = 0; k < old_keep; k++) g_mix[k] = g_old[k];
        int mix_len = old_keep;
        if (old_keep > 0 && g_mix[old_keep - 1] != '\n') g_mix[mix_len++] = '\n';
        for (int k = 0; k < new_len; k++) g_mix[mix_len + k] = g_new[k];
        mix_len += new_len;
        wrote = write_whole(dated, g_mix, mix_len);
        if (wrote > 0) write_cursor(cursor_path, last);
    }

    /* 串口取证行：consumed 条数 + 落盘路径 + 游标。vga/串口镜像由 stdout 承担。 */
    out("[LOGD] consumed=");
    out_dec((uint32_t)n);
    out(" wrote=");
    out(dated);
    out(" bytes=");
    out_dec((uint32_t)wrote);
    out(" last_seq=");
    out_dec(last);
    out(" read=");
    out_dec(cursor_before);
    out(" recover=");
    out_dec(recovered);
    out(" remote=");
    out_dec((uint32_t)remote_sent);
    out("/");
    out_dec((uint32_t)remote_fail);
    out("\n");

    return 0;
}

void _start(void) { exit(main()); }
