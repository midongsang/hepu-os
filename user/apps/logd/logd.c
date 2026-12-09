/* ============================================================================
 * Hepu OS - logd（OPEN-05，形态 B：非驻留用户态 worker）
 *
 * 定位：内核周期拉起的短命进程。单次执行链路：
 *   1. 按条目墙钟日期，拼按日期命名的落盘文件 /var/log/hepu/YYYYMMDD.log；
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
 *   - 远程 syslog：32/64 位 logd 都读 /var/log/hepu/syslog.conf，格式
 *     `a.b.c.d port [tcp|udp|tls]`，缺省 udp；64 位 UDP 走 SYS_SYSLOG_SEND(240)
 *     经 udp64_send，TCP 走 SYS_SYSLOG_TCP_SEND(241) 一条短连接发一帧
 *     RFC6587 octet-counting；TLS 走 SYS_SYSLOG_TLS_SEND(242)，每条报文
 *     一条 TLS1.2 短会话（证书按目标 IP 校验，信任锚 /cfg/tls-ca.der）。
 *     失败进入 syslog.queue，本地落盘不受影响。
 * ========================================================================== */
#include "../../ulib.h"

/* O_CREAT 字面量，与内核 fs_open_sys.c FS_O_CREAT=0x40 对齐。 */
#define LOGD_O_CREAT 0x40
#define LOGD_O_WRONLY 1
#define LOGD_O_RDONLY 0
#define LOGD_O_TRUNC 0x200

#define LOGD_MAX_PULL   16
#define SYS_SYSLOG_SEND 240
#define SYS_SYSLOG_TCP_SEND 241
#define SYS_SYSLOG_TLS_SEND 242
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

/* 整文件写回（内核 write 按块读改写；这里一次性把 mix 全量写出）。
 * 仅用于游标这种“丢了可由日志尾部重建”的小文件；日志走下面的两阶段。 */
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

/* 在 path 后拼 .tmp/.old，缓冲区由调用方给。 */
static void make_sibling(const char *path, const char *suffix, char *out, int cap)
{
    int i = 0;
    while (path[i] && i + 1 < cap) { out[i] = path[i]; i++; }
    while (*suffix && i + 1 < cap) out[i++] = *suffix++;
    out[i] = 0;
}

static int path_exists(const char *path)
{
    int fd = open(path, LOGD_O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

/* 两阶段提交后的启动恢复：
 * - 当前文件在：删除 .tmp/.old 残留；
 * - 当前文件缺失、.old 在：中断发生在 current→old 之后，恢复 .old；
 * - 当前文件缺失、只有 .tmp：中断发生在 tmp 写完但改名之前，tmp 已是完整副本。
 * 返回 0 表示可继续，-1 表示恢复动作失败，调用方应放弃本轮而不是覆盖现场。 */
static int atomic_log_recover(const char *path)
{
    char tmp[64], old[64];
    make_sibling(path, ".tmp", tmp, sizeof(tmp));
    make_sibling(path, ".old", old, sizeof(old));

    if (path_exists(path)) {
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
        return 0;
    }
    if (path_exists(old)) {
        if ((int)syscall2(SYS_RENAME, (uint64_t)old, (uint64_t)path) != 0) return -1;
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        return 0;
    }
    if (path_exists(tmp)) {
        if ((int)syscall2(SYS_RENAME, (uint64_t)tmp, (uint64_t)path) != 0) return -1;
    }
    return 0;
}

/* 日志文件两阶段写：tmp 写完 fsync -> current 改名为 .old -> tmp 改名为 current
 * -> 删 .old。任何一步失败都保留 .old 或 .tmp 供下一次启动恢复，不再用
 * O_TRUNC delete+create 直接把旧日志清掉。 */
static int write_log_atomic(const char *path, const unsigned char *buf, int len)
{
    char tmp[64], old[64];
    make_sibling(path, ".tmp", tmp, sizeof(tmp));
    make_sibling(path, ".old", old, sizeof(old));

    if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
    if (write_whole(tmp, buf, len) < 0) {
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(path)) {
        if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
        if ((int)syscall2(SYS_RENAME, (uint64_t)path, (uint64_t)old) != 0) {
            if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
            return -1;
        }
    }
    if ((int)syscall2(SYS_RENAME, (uint64_t)tmp, (uint64_t)path) != 0) {
        if (path_exists(old))
            syscall2(SYS_RENAME, (uint64_t)old, (uint64_t)path);
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
    return len;
}

/* 按日期拼 /var/log/hepu/YYYYMMDD.log；0/异常回退 unknown.log。 */
static void dated_path(char *out, int cap, uint32_t date)
{
    int p = 0;
    p = l_puts(out, cap, p, "/var/log/hepu/");
    uint32_t y = date / 10000u;
    if (y >= 2000u && y <= 2100u) {
        p = l_dec(out, cap, p, date, 8);
        out[p++] = '.';
        out[p++] = 'l'; out[p++] = 'o'; out[p++] = 'g'; out[p] = 0;
    } else {
        l_puts(out, cap, p, "unknown.log");
    }
}

/* 条目自带墙钟优先；缺失时用启动 tm 兜底。 */
static void entry_tm(uint32_t date, uint32_t time, const uint32_t *fallback,
                     uint32_t *out)
{
    uint32_t y = date / 10000u;
    uint32_t md = date % 10000u;
    uint32_t hh = time / 10000u;
    uint32_t mm = (time / 100u) % 100u;
    uint32_t ss = time % 100u;
    if (y >= 2000u && y <= 2100u && md >= 101u && md <= 1231u &&
        hh < 24u && mm < 60u && ss < 60u) {
        out[0] = y; out[1] = md / 100u; out[2] = md % 100u;
        out[3] = hh; out[4] = mm; out[5] = ss;
        return;
    }
    for (int i = 0; i < 6; i++) out[i] = fallback[i];
}

/* 单日期原子提交：恢复现场、读旧内容、把新条目接在末尾后整文件替换。 */
static int flush_log_group(const char *path, const unsigned char *newbuf, int new_len)
{
    if (atomic_log_recover(path) != 0) return -1;
    int old_len = read_whole(path, g_old, LOGD_OLD_BUF);
    int old_keep = old_len;
    if (old_keep + new_len + 1 > (int)sizeof(g_mix))
        old_keep = (int)sizeof(g_mix) - new_len - 1;
    if (old_keep < 0) old_keep = 0;
    for (int k = 0; k < old_keep; k++) g_mix[k] = g_old[k];
    int mix_len = old_keep;
    if (old_keep > 0 && g_mix[old_keep - 1] != '\n') g_mix[mix_len++] = '\n';
    for (int k = 0; k < new_len; k++) g_mix[mix_len + k] = newbuf[k];
    mix_len += new_len;
    return write_log_atomic(path, g_mix, mix_len);
}

/* 远程 syslog 配置：/var/log/hepu/syslog.conf。
 * 格式 "a.b.c.d port [tcp|udp|tls]"；第三段可选，缺省 udp；非法配置整体关闭。
 * 64 位 logd 支持 tls；32 位没有 TLS1.2 客户端，仍只认 tcp/udp。
 * 文件不存在/格式不合法时远端保持关闭。 */
#define SYSLOG_TRANSPORT_UDP 0
#define SYSLOG_TRANSPORT_TCP 1
#define SYSLOG_TRANSPORT_TLS 2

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

static int load_syslog_conf(const char *path, uint32_t *ip, uint16_t *port, int *transport)
{
    unsigned char b[64];
    *transport = SYSLOG_TRANSPORT_UDP;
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

    /* 可选第三段：tcp / udp / tls，缺省 udp。 */
    while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n')) i++;
    if (i < n) {
        if (i + 3 <= n && b[i] == 't' && b[i + 1] == 'c' && b[i + 2] == 'p') {
            *transport = SYSLOG_TRANSPORT_TCP; i += 3;
        } else if (i + 3 <= n && b[i] == 'u' && b[i + 1] == 'd' && b[i + 2] == 'p') {
            *transport = SYSLOG_TRANSPORT_UDP; i += 3;
        } else if (i + 3 <= n && b[i] == 't' && b[i + 1] == 'l' && b[i + 2] == 's') {
            *transport = SYSLOG_TRANSPORT_TLS; i += 3;
        } else {
            return 0;
        }
        while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n')) i++;
        if (i < n) return 0;
    }
    *ip = (o[0] << 24) | (o[1] << 16) | (o[2] << 8) | o[3];
    *port = (uint16_t)p;
    return 1;
}

/* 拼一条 RFC5424 报文：
 *   <PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID STRUCTURED-DATA MSG
 * RTC 当前返回本地时间（目标时区 +08:00）；时间不可用时 TIMESTAMP 写 NILVALUE。 */
static int syslog_build_event(char *msg, int cap, const char *line, int len,
                              uint8_t level, const uint32_t *tm)
{
    static const uint8_t sev[] = { 7, 6, 4, 3, 2 }; /* DEBUG/INFO/WARN/ERROR/FATAL */
    uint32_t pri = 8u + (level < 5u ? sev[level] : 5u);
    int p = 0;
    msg[p++] = '<';
    p = l_dec(msg, cap, p, pri, 0);
    msg[p++] = '>';
    msg[p++] = '1';
    msg[p++] = ' ';
    if (tm && tm[0] > 1970) {
        p = l_dec(msg, cap, p, tm[0], 4);
        msg[p++] = '-';
        p = l_dec(msg, cap, p, tm[1], 2);
        msg[p++] = '-';
        p = l_dec(msg, cap, p, tm[2], 2);
        msg[p++] = 'T';
        p = l_dec(msg, cap, p, tm[3], 2);
        msg[p++] = ':';
        p = l_dec(msg, cap, p, tm[4], 2);
        msg[p++] = ':';
        p = l_dec(msg, cap, p, tm[5], 2);
        msg[p++] = '+'; msg[p++] = '0'; msg[p++] = '8';
        msg[p++] = ':'; msg[p++] = '0'; msg[p++] = '0';
    } else {
        msg[p++] = '-';
    }
    msg[p++] = ' ';
    p = l_puts(msg, cap, p, "hepu-os");
    msg[p++] = ' ';
    p = l_puts(msg, cap, p, "logd");
    msg[p++] = ' ';
    msg[p++] = '-';                  /* PROCID */
    msg[p++] = ' ';
    msg[p++] = '-';                  /* MSGID */
    msg[p++] = ' ';
    msg[p++] = '-';                  /* STRUCTURED-DATA */
    msg[p++] = ' ';
    for (int i = 0; i < len && p < cap - 1; i++) msg[p++] = line[i];
    return p;
}

static int syslog_send_raw(const char *msg, int len, uint32_t ip, uint16_t port,
                           int transport)
{
    uint32_t nr = SYS_SYSLOG_SEND;
    if (transport == SYSLOG_TRANSPORT_TCP) nr = SYS_SYSLOG_TCP_SEND;
    else if (transport == SYSLOG_TRANSPORT_TLS) nr = SYS_SYSLOG_TLS_SEND;
    return (int)syscall4(nr, (uint64_t)msg, (uint64_t)len,
                         ip, (uint64_t)port);
}

/* 远程失败队列：保存完整 RFC5424 报文，格式为 8 位十进制长度 + '\n' + 报文。
 * 下次 logd 启动先重试；成功才移除，失败保留，语义为至少一次（可能重复）。 */
#define SYSLOG_QUEUE_PATH "/var/log/hepu/syslog.queue"
#define SYSLOG_QUEUE_MAX  8192
#define SYSLOG_REC_MAX    512
#define SYSLOG_QUEUE_BAD_PATH "/var/log/hepu/syslog.queue.bad"
#define SYSLOG_QUEUE_BAD_MAX  16384
#define SYSLOG_QUEUE_DROP_PATH "/var/log/hepu/syslog.queue.drop"
#define SYSLOG_QUEUE_DROP_MAX  16384
static unsigned char g_queue_buf[SYSLOG_QUEUE_MAX + SYSLOG_REC_MAX + 9];

/* 取队首一条完整记录的字节数；长度头非法或越界返回 0。
 * 只用于队列满时淘汰最旧记录，不做坏帧后的重新同步。 */
static int queue_first_record_len(const unsigned char *buf, int n)
{
    if (n < 9) return 0;
    uint32_t len = 0;
    for (int k = 0; k < 8; k++) {
        if (buf[k] < '0' || buf[k] > '9') return 0;
        len = len * 10u + (uint32_t)(buf[k] - '0');
    }
    if (len == 0 || len > SYSLOG_REC_MAX || 9 + (int)len > n) return 0;
    return 9 + (int)len;
}

/* 队列满时的旁路文件：被淘汰的最旧记录或无法入队的新记录写这里，
 * 上限 16 KB，超出只保留本次；不参与重放，只用于事后取证。 */
static int syslog_queue_side_append(const char *path, int cap,
                                    const unsigned char *buf, int n)
{
    static unsigned char side[SYSLOG_QUEUE_DROP_MAX];
    if (n <= 0) return 0;
    if (atomic_log_recover(path) != 0) return -1;
    if (cap > (int)sizeof(side)) cap = (int)sizeof(side);
    if (n > cap) n = cap;
    int old = read_whole(path, side, cap);
    if (old < 0) old = 0;
    if (old > cap - n) old = 0;
    for (int i = 0; i < n; i++) side[old + i] = buf[i];
    if (write_log_atomic(path, side, old + n) < 0) return -1;
    return n;
}

static int syslog_queue_put(const char *msg, int len, int *evicted)
{
    if (!msg || len <= 0 || len > SYSLOG_REC_MAX) return -1;
    if (evicted) *evicted = 0;
    /* 队列和日志共用两阶段提交：current 缺失时先从 .old/.tmp 恢复，
     * 新队列写 tmp 后改名，避免 O_TRUNC 在掉电窗口清空旧队列。 */
    if (atomic_log_recover(SYSLOG_QUEUE_PATH) != 0) return -1;
    int oldn = read_whole(SYSLOG_QUEUE_PATH, g_queue_buf, SYSLOG_QUEUE_MAX);
    if (oldn <= 0) oldn = 0;

    /* 队列满：淘汰最旧的完整记录，把淘汰字节写 .drop，给最新事件让位。
     * 队首损坏时不做淘汰，避免把无法分帧的字节静默丢掉。 */
    static unsigned char dropped[SYSLOG_QUEUE_MAX];
    int dropped_len = 0, evict_count = 0;
    while (oldn + 9 + len > SYSLOG_QUEUE_MAX) {
        int rec = queue_first_record_len(g_queue_buf, oldn);
        if (rec <= 0) break;
        if (dropped_len + rec > (int)sizeof(dropped)) break;
        for (int i = 0; i < rec; i++) dropped[dropped_len + i] = g_queue_buf[i];
        dropped_len += rec;
        evict_count++;
        oldn -= rec;
        for (int i = 0; i < oldn; i++) g_queue_buf[i] = g_queue_buf[rec + i];
    }
    if (dropped_len > 0) {
        if (syslog_queue_side_append(SYSLOG_QUEUE_DROP_PATH,
                                     SYSLOG_QUEUE_DROP_MAX,
                                     dropped, dropped_len) < 0) return -1;
    }

    char hdr[10];
    int hp = l_dec(hdr, sizeof(hdr), 0, (uint32_t)len, 8);
    hdr[hp++] = '\n';
    int total = oldn;
    for (int i = 0; i < hp; i++) g_queue_buf[total++] = (unsigned char)hdr[i];
    for (int i = 0; i < len; i++) g_queue_buf[total++] = (unsigned char)msg[i];
    if (total > SYSLOG_QUEUE_MAX) {
        /* 空队列也放不下：新报文写 .drop，不静默丢。 */
        if (syslog_queue_side_append(SYSLOG_QUEUE_DROP_PATH, SYSLOG_QUEUE_DROP_MAX,
                                     g_queue_buf + oldn, total - oldn) < 0) return -1;
        if (dropped_len > 0) {
            if (oldn > 0) {
                if (write_log_atomic(SYSLOG_QUEUE_PATH, g_queue_buf, oldn) < 0) return -1;
            } else {
                syscall1(SYS_UNLINK, (uint64_t)SYSLOG_QUEUE_PATH);
            }
        }
        return 2;
    }
    if (write_log_atomic(SYSLOG_QUEUE_PATH, g_queue_buf, total) < 0) return -1;
    if (evicted) *evicted = evict_count;
    return evict_count > 0 ? 1 : 0;
}

/* 队列损坏隔离：长度头非法或尾部不足 9 字节时，无法再可靠分帧。
 * 把剩余原始字节追加到 syslog.queue.bad（上限 16 KB，超出则只保留本次），
 * 主队列继续按已解析的完整记录发送/保留，不再无声丢弃残余。 */
static int syslog_queue_quarantine(const unsigned char *buf, int n)
{
    return syslog_queue_side_append(SYSLOG_QUEUE_BAD_PATH, SYSLOG_QUEUE_BAD_MAX,
                                    buf, n);
}

static int syslog_queue_drain(uint32_t ip, uint16_t port, int transport,
                              int *sent, int *kept, int *bad_out)
{
    static unsigned char qin[SYSLOG_QUEUE_MAX];
    static unsigned char qout[SYSLOG_QUEUE_MAX];
    if (atomic_log_recover(SYSLOG_QUEUE_PATH) != 0) return -1;
    int n = read_whole(SYSLOG_QUEUE_PATH, qin, sizeof(qin));
    if (n <= 0) return 0;
    int rp = 0, wp = 0, failed = 0, bad = 0;
    while (rp + 9 <= n) {
        uint32_t len = 0; int ok = 1;
        for (int k = 0; k < 8; k++) {
            if (qin[rp + k] < '0' || qin[rp + k] > '9') { ok = 0; break; }
            len = len * 10u + (uint32_t)(qin[rp + k] - '0');
        }
        if (!ok || len == 0 || len > SYSLOG_REC_MAX || rp + 9 + (int)len > n) {
            int rem = n - rp;
            if (syslog_queue_quarantine(qin + rp, rem) < 0) return -1;
            bad = rem;
            break;
        }
        const unsigned char *payload = qin + rp + 9;
        if (!failed && syslog_send_raw((const char *)payload, (int)len, ip, port, transport) == 0) {
            (*sent)++;
        } else {
            failed = 1;
            (*kept)++;
            for (int k = 0; k < 9 + (int)len; k++) qout[wp++] = qin[rp + k];
        }
        rp += 9 + (int)len;
    }
    /* 循环正常退出但 rp<n：尾部不足 9 字节，同样隔离。 */
    if (bad == 0 && rp < n) {
        int rem = n - rp;
        if (syslog_queue_quarantine(qin + rp, rem) < 0) return -1;
        bad = rem;
    }
    if (wp > 0) write_log_atomic(SYSLOG_QUEUE_PATH, qout, wp);
    else syscall1(SYS_UNLINK, (uint64_t)SYSLOG_QUEUE_PATH);
    *bad_out = bad;
    return 0;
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
    /* 只统计以 '\n' 结尾的完整记录。文件尾的半行即使已经写出
     * "seq " 也不能推进游标，否则该条会被 repair_tail 补成半截记录后
     * 永远不再重放，造成静默缺条。 */
    close(fd);
    if (max > after) return max;
    return 0;
}

static uint32_t days_in_month(uint32_t y, uint32_t m)
{
    if (m == 1 || m == 3 || m == 5 || m == 7 || m == 8 || m == 10 || m == 12)
        return 31;
    if (m == 4 || m == 6 || m == 9 || m == 11) return 30;
    if (m == 2)
        return ((y % 4u == 0 && y % 100u != 0) || y % 400u == 0) ? 29 : 28;
    return 0;
}

/* 前一天的 YYYYMMDD；非法日期返回 0。用于跨午夜时补扫前一天日志。 */
static uint32_t prev_date(uint32_t date)
{
    uint32_t y = date / 10000u, m = (date / 100u) % 100u, d = date % 100u;
    if (y < 2000u || y > 2100u || m < 1u || m > 12u || d < 1u) return 0;
    if (d > days_in_month(y, m)) return 0;
    d--;
    if (d == 0) {
        if (m == 1) { m = 12; y--; }
        else m--;
        d = days_in_month(y, m);
        if (y < 2000u) return 0;
    }
    return y * 10000u + m * 100u + d;
}

static uint32_t recover_cursor_from_prev(uint32_t boot_date, uint32_t after)
{
    uint32_t pd = prev_date(boot_date);
    if (pd == 0 || pd == boot_date) return 0;
    char path[40];
    dated_path(path, sizeof(path), pd);
    return recover_cursor_from_log(path, after);
}

/* 读游标文件（纯十进制序号文本）；不存在/损坏返回 0。 */
static uint32_t read_cursor_one(const char *path)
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

/* 游标两阶段写：tmp 落盘并 fsync 后才删旧正式名、rename。
 * 旧实现 write_whole() 内部先 unlink 再 create，掉电落在两步之间会让
 * 游标消失，下次启动 after=0、尾部恢复跳过，整段已落盘日志可能被重放。 */
static uint32_t read_cursor(const char *path)
{
    uint32_t a = read_cursor_one(path);
    uint32_t b = read_cursor_one("/var/log/hepu/.cursor.tmp");
    return a > b ? a : b;
}

static int write_cursor(const char *path, uint32_t seq)
{
    const char *tmp = "/var/log/hepu/.cursor.tmp";
    char b[12]; int i = 0;
    if (seq == 0) b[i++] = '0';
    while (seq && i < 12) { b[i++] = (char)('0' + seq % 10); seq /= 10; }
    /* 反序写回 */
    char rev[12]; int j = 0;
    while (i > 0) rev[j++] = b[--i];
    if (write_whole(tmp, (const unsigned char *)rev, j) <= 0) return -1;
    syscall1(SYS_UNLINK, (uint64_t)path);
    if ((int)syscall2(SYS_RENAME, (uint64_t)tmp, (uint64_t)path) != 0) return -1;
    return j;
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
    uint32_t boot_date = (date_rc == 0 && tm[0] > 1970) ?
                         tm[0] * 10000u + tm[1] * 100u + tm[2] : 0;
    dated_path(dated, sizeof(dated), boot_date);

    /* 两阶段提交的现场恢复必须早于读旧日志：若上次在 current→.old 后掉电，
     * 当前路径可能不存在，先把 .old 恢复回来，避免本轮把旧内容当成空文件。 */
    if (atomic_log_recover(dated) != 0) {
        out("[LOGD] atomic recover failed\n");
        return 1;
    }

    /* 远端 syslog 可选：配置合法才开启；先重试持久队列，再处理新事件。 */
    uint32_t syslog_ip = 0;
    uint16_t syslog_port = 0;
    int syslog_transport = SYSLOG_TRANSPORT_UDP;
    int remote_configured = load_syslog_conf("/var/log/hepu/syslog.conf",
                                             &syslog_ip, &syslog_port,
                                             &syslog_transport);
    int remote_enabled = remote_configured;
    int remote_sent = 0, remote_fail = 0;
    int queue_sent = 0, queue_kept = 0, queue_added = 0, queue_drop = 0;
    int queue_bad = 0, queue_evict = 0;
    if (remote_configured) {
        syslog_queue_drain(syslog_ip, syslog_port, syslog_transport,
                           &queue_sent, &queue_kept, &queue_bad);
        if (queue_kept > 0) remote_enabled = 0;
    }

    const char *cursor_path = "/var/log/hepu/.cursor";
#ifdef HEPU_LOGD64_PROBE
    /* 跨日验收夹具：探针只放标记，游标 800 由本进程用 VFS 写入。 */
    unsigned char cross_mark[4];
    if (read_whole("/var/log/hepu/.cross_cursor", cross_mark, sizeof(cross_mark)) > 0) {
        if (write_cursor(cursor_path, 800) <= 0) return 1;
        syscall1(SYS_UNLINK, (uint64_t)"/var/log/hepu/.cross_cursor");
    }
#endif
    uint32_t after = read_cursor(cursor_path);
    uint32_t cursor_before = after;
    uint32_t recovered = recover_cursor_from_log(dated, after);
    uint32_t prev_recovered = recover_cursor_from_prev(boot_date, after);
    if (prev_recovered > recovered) recovered = prev_recovered;
    if (recovered > after) after = recovered;

    uint32_t last = 0;
    int n = event_log_pull(after, g_entries, LOGD_MAX_PULL, &last, 0);

#ifdef HEPU_LOGD64_PROBE
    /* 跨午夜验收夹具：.wall_probe 存在时把前两条事件的墙钟改成前一天/后一天。
     * 只用于探针构建；正式构建不编入。 */
    if (n > 0 && path_exists("/var/log/hepu/.wall_probe")) {
        g_entries[0].wall_date = 20261207u;
        g_entries[0].wall_time = 235959u;
        if (n > 1) {
            g_entries[1].wall_date = 20261208u;
            g_entries[1].wall_time = 1u;
        }
        syscall1(SYS_UNLINK, (uint64_t)"/var/log/hepu/.wall_probe");
    }
#endif

    int new_len = 0;
    int wrote = 0;
    int failed = 0;
    /* 恢复值来自已落盘日志，和本批是否拉到新事件无关；立即持久化，
     * 避免跨午夜后每次 tick 都重复补扫、或下轮把已落盘事件再追加一遍。 */
    if (recovered > cursor_before) {
        if (write_cursor(cursor_path, recovered) <= 0) failed = 1;
    }
    int batch_failed = 0;
    uint32_t group_date = boot_date;
    char group_path[40];
    dated_path(group_path, sizeof(group_path), group_date);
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
        uint32_t edate = g_entries[i].wall_date;
        if (edate / 10000u < 2000u || edate / 10000u > 2100u) edate = boot_date;

        /* 同一批里跨午夜时按条目日期换文件；先落旧组，再累计新组。 */
        if (new_len > 0 && edate != group_date) {
            int w = flush_log_group(group_path, g_new, new_len);
            if (w <= 0) { batch_failed = 1; break; }
            wrote += w;
            new_len = 0;
        }
        if (new_len == 0) {
            group_date = edate;
            dated_path(group_path, sizeof(group_path), group_date);
        }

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

        if (new_len + p > LOGD_NEW_BUF) { batch_failed = 1; break; }
        for (int k = 0; k < p; k++) g_new[new_len++] = (unsigned char)g_line[k];

        if (remote_configured) {
            uint32_t etm[6];
            char msg[512];
            entry_tm(g_entries[i].wall_date, g_entries[i].wall_time, tm, etm);
            int mp = syslog_build_event(msg, sizeof(msg), g_line, p,
                                        g_entries[i].level, etm);
            if (remote_enabled &&
                syslog_send_raw(msg, mp, syslog_ip, syslog_port, syslog_transport) == 0) {
                remote_sent++;
            } else {
                /* 首条失败后本轮不再逐条等网络；后续事件直接入持久队列。
                 * 队列满时淘汰最旧记录进 .drop，新记录仍入队；
                 * 空队列也放不下的极端情况把新记录写 .drop。 */
                remote_fail++;
                remote_enabled = 0;
                int ev = 0;
                int qr = syslog_queue_put(msg, mp, &ev);
                if (qr == 0 || qr == 1) {
                    queue_added++;
                    queue_evict += ev;
                } else {
                    queue_drop++;
                }
            }
        }
    }

    if (!batch_failed && new_len > 0) {
        int w = flush_log_group(group_path, g_new, new_len);
        if (w <= 0) batch_failed = 1;
        else wrote += w;
    }
    if (batch_failed) failed = 1;
    if (wrote > 0) {
        if (write_cursor(cursor_path, last) <= 0) failed = 1;
    } else if (n > 0 && !failed) {
        failed = 1;
    }
    /* 串口只展示最后落盘的日期文件；跨日时两个文件都可从盘上核对。 */
    if (wrote > 0) {
        int q = 0;
        q = l_puts(dated, sizeof(dated), q, group_path);
        (void)q;
    }

    /* 无新事件且无恢复时保持静默，避免桌面每 6s 空转刷串口；失败/恢复仍打印。 */
    if (n > 0 || wrote < 0 || recovered > cursor_before ||
        remote_fail > 0 || queue_sent > 0 || queue_kept > 0 || queue_added > 0 ||
        queue_drop > 0 || queue_bad > 0 || queue_evict > 0 || failed) {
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
        if (remote_configured) {
            out(" queue=");
            out_dec((uint32_t)queue_sent);
            out("/");
            out_dec((uint32_t)queue_kept);
            out("/");
            out_dec((uint32_t)queue_added);
            out("/");
            out_dec((uint32_t)queue_drop);
            if (queue_evict > 0) {
                out(" evict=");
                out_dec((uint32_t)queue_evict);
            }
            if (queue_bad > 0) {
                out(" bad=");
                out_dec((uint32_t)queue_bad);
            }
        }
        out("\n");
    }

    return failed ? 1 : 0;
}

void _start(void) { exit(main()); }
