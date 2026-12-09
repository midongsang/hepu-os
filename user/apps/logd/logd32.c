/* ============================================================================
 * Hepu OS - logd32（OPEN-05，32 位非驻留事件日志 worker）
 *
 * 32 位原生 ELF，入口放在 0x20000000（binfmt_elf 据此标记 compat_abi=0，
 * 不走 Linux 号表翻译和 /app /data 沙箱），直接调用 HEPU 号系统调用。
 *
 * 单次执行：读 .cursor -> SYS_EVENT_LOG_PULL 拉游标之后的条目
 * -> 按条目墙钟日期流式追加 /var/log/hepu/YYYYMMDD.log -> 每批游标落盘 -> exit(0)。
 * 不是常驻 daemon；由启动钩子、shell 命令或 32 位 6s 空闲节拍拉起。
 * 远程 syslog 读 /var/log/hepu/syslog.conf（`a.b.c.d port [tcp|udp]`），
 * UDP 走 240，TCP 走 241 发一帧 RFC6587 octet-counting，失败入持久队列。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT             5
#define SYS_OPEN             8
#define SYS_READ             9
#define SYS_WRITE            10
#define SYS_CLOSE            11
#define SYS_LSEEK            14
#define SYS_UNLINK           27
#define SYS_RENAME           28
#define SYS_MKDIR            29
#define SYS_EVENT_LOG_PULL   233
#define SYS_FSYNC            234
#define SYS_SYSLOG_SEND      240
#define SYS_SYSLOG_TCP_SEND  241

#define O_RDONLY 0x00
#define O_WRONLY 0x01
#define O_CREAT  0x40
#define O_APPEND 0x08

#define LOGD32_MAX_PULL 16
#define LOGD32_NEW_BUF  4096

/* 必须与 32 位内核 event_log_entry_t 同布局（i386：uint64_t 4 字节对齐）。
 * 64 位镜像是 200 字节，这里 192 字节；不能共用 64 位 ABI 结构。 */
typedef struct {
    uint32_t seq;
    uint64_t tick;
    uint8_t  level;
    uint8_t  source_len;
    uint16_t reserved;
    uint32_t pid;
    uint32_t code;
    char     source[16];
    char     msg[144];
    uint32_t wall_date;
    uint32_t wall_time;
} ev32_t;

typedef char ev32_size_check[(sizeof(ev32_t) == 192) ? 1 : -1];

static inline uint32_t sc1(uint32_t n, uint32_t a)
{
    uint32_t r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a) : "memory");
    return r;
}

static inline uint32_t sc2(uint32_t n, uint32_t a, uint32_t b)
{
    uint32_t r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b) : "memory");
    return r;
}

static inline uint32_t sc3(uint32_t n, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}

static inline uint32_t sc4(uint32_t n, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c), "S"(d) : "memory");
    return r;
}

static int l_open(const char *p, int flags)
{
    return (int)sc3(SYS_OPEN, (uint32_t)p, (uint32_t)flags, 0);
}
static int l_close(int fd) { return (int)sc1(SYS_CLOSE, (uint32_t)fd); }
static int l_read(int fd, void *b, int n) { return (int)sc3(SYS_READ, (uint32_t)fd, (uint32_t)b, (uint32_t)n); }
static int l_write(int fd, const void *b, int n) { return (int)sc3(SYS_WRITE, (uint32_t)fd, (uint32_t)b, (uint32_t)n); }
static int l_mkdir(const char *p) { return (int)sc2(SYS_MKDIR, (uint32_t)p, 0); }
static int l_unlink(const char *p) { return (int)sc1(SYS_UNLINK, (uint32_t)p); }
static int l_rename(const char *o, const char *n) { return (int)sc2(SYS_RENAME, (uint32_t)o, (uint32_t)n); }
static int l_seek(int fd, int off, int whence) { return (int)sc3(SYS_LSEEK, (uint32_t)fd, (uint32_t)off, (uint32_t)whence); }
static int l_fsync(int fd) { return (int)sc1(SYS_FSYNC, (uint32_t)fd); }

static void out(const char *s)
{
    while (*s) l_write(1, s++, 1);
}

static void out_dec(uint32_t v)
{
    char b[12]; int i = 0;
    if (v == 0) { l_write(1, "0", 1); return; }
    while (v && i < 12) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) l_write(1, &b[--i], 1);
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

/* ---- 手工行拼接：不依赖 libc/变参 ---- */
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

static int read_whole(const char *path, unsigned char *buf, int cap)
{
    int fd = l_open(path, O_RDONLY);
    if (fd < 0) return 0;
    int total = 0;
    for (;;) {
        int r = l_read(fd, buf + total, cap - total);
        if (r <= 0) break;
        total += r;
        if (total >= cap) break;
    }
    l_close(fd);
    return total;
}

static int append_whole(const char *path, const unsigned char *buf, int len)
{
    int fd = l_open(path, O_WRONLY | O_APPEND | O_CREAT);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = l_write(fd, buf + off, len - off);
        if (w <= 0) { l_close(fd); return -1; }
        off += w;
    }
    /* 写后 fsync：保证本批日志真正落盘，调用方再推进 .cursor。 */
    if (l_fsync(fd) != 0) { l_close(fd); return -1; }
    l_close(fd);
    return len;
}

/* 小文件整写：先删旧项再创建，避免短内容留旧尾；用于重试队列临时文件。 */
static int write_whole(const char *path, const unsigned char *buf, int len)
{
    l_unlink(path);
    int fd = l_open(path, O_WRONLY | O_CREAT);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = l_write(fd, buf + off, len - off);
        if (w <= 0) { l_close(fd); return -1; }
        off += w;
    }
    if (l_fsync(fd) != 0) { l_close(fd); return -1; }
    l_close(fd);
    return len;
}

static int queue_exists(const char *path)
{
    int fd = l_open(path, O_RDONLY);
    if (fd < 0) return 0;
    l_close(fd);
    return 1;
}

static void make_sibling(const char *path, const char *suffix, char *out, int cap)
{
    int i = 0;
    while (path[i] && i + 1 < cap) { out[i] = path[i]; i++; }
    while (*suffix && i + 1 < cap) out[i++] = *suffix++;
    out[i] = 0;
}

/* 与 64 位队列相同的两阶段恢复：current 在则删临时文件；current 缺失
 * 时优先恢复 .old，其次恢复 .tmp。32 位 rename 不允许覆盖已存在目标，
 * 所以写路径先把 current 改成 .old，再把 tmp 改成 current。 */
static int queue_atomic_recover(const char *path)
{
    char tmp[64], old[64];
    make_sibling(path, ".tmp", tmp, sizeof(tmp));
    make_sibling(path, ".old", old, sizeof(old));
    if (queue_exists(path)) {
        if (queue_exists(tmp)) l_unlink(tmp);
        if (queue_exists(old)) l_unlink(old);
        return 0;
    }
    if (queue_exists(old)) {
        if (l_rename(old, path) != 0) return -1;
        if (queue_exists(tmp)) l_unlink(tmp);
        return 0;
    }
    if (queue_exists(tmp)) {
        if (l_rename(tmp, path) != 0) return -1;
    }
    return 0;
}

static int write_queue_atomic(const char *path, const unsigned char *buf, int len)
{
    char tmp[64], old[64];
    make_sibling(path, ".tmp", tmp, sizeof(tmp));
    make_sibling(path, ".old", old, sizeof(old));
    if (queue_exists(tmp)) l_unlink(tmp);
    if (write_whole(tmp, buf, len) < 0) {
        if (queue_exists(tmp)) l_unlink(tmp);
        return -1;
    }
    if (queue_exists(path)) {
        if (queue_exists(old)) l_unlink(old);
        if (l_rename(path, old) != 0) {
            if (queue_exists(tmp)) l_unlink(tmp);
            return -1;
        }
    }
    if (l_rename(tmp, path) != 0) {
        if (queue_exists(old)) l_rename(old, path);
        if (queue_exists(tmp)) l_unlink(tmp);
        return -1;
    }
    if (queue_exists(old)) l_unlink(old);
    return len;
}

/* 远程 syslog 配置：/var/log/hepu/syslog.conf，格式为 "a.b.c.d port"。
 * 配置文件不存在或格式不合法时保持关闭，不影响本地落盘。 */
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

static int load_syslog_conf(const char *path, uint32_t *ip, uint16_t *port, int *tcp)
{
    unsigned char b[64];
    *tcp = 0;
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

    /* 可选第三段：tcp / udp，缺省 udp。 */
    while (i < n && (b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n')) i++;
    if (i < n) {
        if (i + 3 <= n && b[i] == 't' && b[i + 1] == 'c' && b[i + 2] == 'p') {
            *tcp = 1; i += 3;
        } else if (i + 3 <= n && b[i] == 'u' && b[i + 1] == 'd' && b[i + 2] == 'p') {
            *tcp = 0; i += 3;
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
    static const uint8_t sev[] = { 7, 6, 4, 3, 2 };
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
    p = l_puts(msg, cap, p, "logd32");
    msg[p++] = ' ';
    msg[p++] = '-';
    msg[p++] = ' ';
    msg[p++] = '-';
    msg[p++] = ' ';
    msg[p++] = '-';
    msg[p++] = ' ';
    for (int i = 0; i < len && p < cap - 1; i++) msg[p++] = line[i];
    return p;
}

static int syslog_send_raw(const char *msg, int len, uint32_t ip, uint16_t port,
                           int tcp)
{
    return (int)sc4(tcp ? SYS_SYSLOG_TCP_SEND : SYS_SYSLOG_SEND,
                    (uint32_t)msg, (uint32_t)len,
                    ip, (uint32_t)port);
}

/* 远程失败队列：8 位十进制长度 + '\n' + 完整 RFC5424 报文；至少一次语义。 */
#define SYSLOG_QUEUE_PATH "/var/log/hepu/syslog.queue"
#define SYSLOG_QUEUE_MAX  8192
#define SYSLOG_REC_MAX    512
#define SYSLOG_QUEUE_BAD_PATH "/var/log/hepu/syslog.queue.bad"
#define SYSLOG_QUEUE_BAD_MAX  16384
#define SYSLOG_QUEUE_DROP_PATH "/var/log/hepu/syslog.queue.drop"
#define SYSLOG_QUEUE_DROP_MAX  16384
static unsigned char g_queue_buf[SYSLOG_QUEUE_MAX + SYSLOG_REC_MAX + 9];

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

static int syslog_queue_side_append(const char *path, int cap,
                                    const unsigned char *buf, int n)
{
    static unsigned char side[SYSLOG_QUEUE_DROP_MAX];
    if (n <= 0) return 0;
    if (queue_atomic_recover(path) != 0) return -1;
    if (cap > (int)sizeof(side)) cap = (int)sizeof(side);
    if (n > cap) n = cap;
    int old = read_whole(path, side, cap);
    if (old < 0) old = 0;
    if (old > cap - n) old = 0;
    for (int i = 0; i < n; i++) side[old + i] = buf[i];
    if (write_queue_atomic(path, side, old + n) < 0) return -1;
    return n;
}

static int syslog_queue_put(const char *msg, int len, int *evicted)
{
    if (!msg || len <= 0 || len > SYSLOG_REC_MAX) return -1;
    if (evicted) *evicted = 0;
    if (queue_atomic_recover(SYSLOG_QUEUE_PATH) != 0) return -1;
    int oldn = read_whole(SYSLOG_QUEUE_PATH, g_queue_buf, SYSLOG_QUEUE_MAX);
    if (oldn <= 0) oldn = 0;

    /* 队列满：淘汰最旧完整记录到 .drop；队首损坏时不淘汰。 */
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
        if (syslog_queue_side_append(SYSLOG_QUEUE_DROP_PATH, SYSLOG_QUEUE_DROP_MAX,
                                     g_queue_buf + oldn, total - oldn) < 0) return -1;
        if (dropped_len > 0) {
            if (oldn > 0) {
                if (write_queue_atomic(SYSLOG_QUEUE_PATH, g_queue_buf, oldn) < 0) return -1;
            } else {
                l_unlink(SYSLOG_QUEUE_PATH);
            }
        }
        return 2;
    }
    if (write_queue_atomic(SYSLOG_QUEUE_PATH, g_queue_buf, total) < 0) return -1;
    if (evicted) *evicted = evict_count;
    return evict_count > 0 ? 1 : 0;
}

/* 队列损坏隔离：长度头非法或尾部不足 9 字节时，剩余字节无法可靠分帧，
 * 追加到 syslog.queue.bad（上限 16 KB，超出则只保留本次），主队列继续
 * 处理已解析的完整记录。 */
static int syslog_queue_quarantine(const unsigned char *buf, int n)
{
    return syslog_queue_side_append(SYSLOG_QUEUE_BAD_PATH, SYSLOG_QUEUE_BAD_MAX,
                                    buf, n);
}

static int syslog_queue_drain(uint32_t ip, uint16_t port, int tcp,
                              int *sent, int *kept, int *bad_out)
{
    static unsigned char qin[SYSLOG_QUEUE_MAX];
    static unsigned char qout[SYSLOG_QUEUE_MAX];
    if (queue_atomic_recover(SYSLOG_QUEUE_PATH) != 0) return -1;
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
        if (!failed && syslog_send_raw((const char *)payload, (int)len, ip, port, tcp) == 0) {
            (*sent)++;
        } else {
            failed = 1;
            (*kept)++;
            for (int k = 0; k < 9 + (int)len; k++) qout[wp++] = qin[rp + k];
        }
        rp += 9 + (int)len;
    }
    if (bad == 0 && rp < n) {
        int rem = n - rp;
        if (syslog_queue_quarantine(qin + rp, rem) < 0) return -1;
        bad = rem;
    }
    if (wp > 0) write_queue_atomic(SYSLOG_QUEUE_PATH, qout, wp);
    else l_unlink(SYSLOG_QUEUE_PATH);
    *bad_out = bad;
    return 0;
}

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

/* 游标两阶段写：先落 .cursor.tmp 并 fsync，再删旧 .cursor、rename 到正式名。
 * 旧实现先 unlink(.cursor) 再 append_whole()，掉电落在两步之间会让游标
 * 彻底消失，下次启动 after=0、尾部恢复跳过，整段已落盘日志可能被重放。 */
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
    char rev[12]; int j = 0;
    while (i > 0) rev[j++] = b[--i];
    if (write_whole(tmp, (const unsigned char *)rev, j) <= 0) return -1;
    l_unlink(path);
    if (l_rename(tmp, path) != 0) return -1;
    return j;
}

/* 掉电/截断后的尾部修复：如果日志最后一个字节不是换行，下一批直接
 * 追加会把新条目粘在半行上。补一个换行即可保证后续行完整；游标仍是
 * at-least-once，同一批最多重放一次。 */
static int repair_tail(const char *path)
{
    int fd = l_open(path, O_RDONLY);
    if (fd < 0) return 0;
    int pos = l_seek(fd, -1, 2 /* SEEK_END */);
    if (pos < 0) { l_close(fd); return 0; }
    unsigned char c = 0;
    int n = l_read(fd, &c, 1);
    l_close(fd);
    if (n != 1 || c == '\n') return 0;
    return append_whole(path, (const unsigned char *)"\n", 1) == 1 ? 1 : -1;
}

/* 日期路径按条目自己的墙钟日期拼；0/异常回退 unknown.log。 */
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

/* 条目自带墙钟优先；缺失时用启动时读到的 tm 兜底，保证 RFC5424 头合法。 */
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
    int fd = l_open(path, O_RDONLY);
    if (fd < 0) return 0;
    char line[256];
    char chunk[256];
    int ll = 0;
    uint32_t max = 0;
    int r;
    while ((r = l_read(fd, chunk, sizeof(chunk))) > 0) {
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
    l_close(fd);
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

static ev32_t g_entries[LOGD32_MAX_PULL];
static unsigned char g_new[LOGD32_NEW_BUF];
static char g_line[220];

int main(void)
{
    uint32_t tm[6] = { 0, 0, 0, 0, 0, 0 };
    int date_rc = (int)sc2(SYS_EVENT_LOG_PULL, 1, (uint32_t)tm);

    l_mkdir("/var");
    l_mkdir("/var/log");
    l_mkdir("/var/log/hepu");

    char dated[40];
    uint32_t boot_date = (date_rc == 0 && tm[0] > 1970) ?
                         tm[0] * 10000u + tm[1] * 100u + tm[2] : 0;
    dated_path(dated, sizeof(dated), boot_date);

    /* 远端 syslog 可选：配置合法才开启；先重试持久队列，再处理新事件。 */
    uint32_t syslog_ip = 0;
    uint16_t syslog_port = 0;
    int syslog_tcp = 0;
    int remote_configured = load_syslog_conf("/var/log/hepu/syslog.conf",
                                             &syslog_ip, &syslog_port,
                                             &syslog_tcp);
    int remote_enabled = remote_configured;
    int remote_sent = 0, remote_fail = 0;
    int queue_sent = 0, queue_kept = 0, queue_added = 0, queue_drop = 0;
    int queue_bad = 0, queue_evict = 0;
    if (remote_configured) {
        syslog_queue_drain(syslog_ip, syslog_port, syslog_tcp,
                           &queue_sent, &queue_kept, &queue_bad);
        if (queue_kept > 0) remote_enabled = 0;
    }

    const char *cursor_path = "/var/log/hepu/.cursor";
#ifdef HEPU_LOGD32_PROBE
    /* 跨日验收夹具：探针只放标记，游标 800 由本进程用 VFS 写入，
     * 避免直接 ext2 写出的游标和 VFS inode 缓存不一致。 */
    unsigned char probe_mark[4];
    if (read_whole("/var/log/hepu/.cross_cursor", probe_mark, sizeof(probe_mark)) > 0) {
        if (write_cursor(cursor_path, 800) <= 0) return 1;
        l_unlink("/var/log/hepu/.cross_cursor");
    }
#endif
    uint32_t after = read_cursor(cursor_path);
    uint32_t cursor_before = after;
    uint32_t recovered = recover_cursor_from_log(dated, after);
    uint32_t prev_recovered = recover_cursor_from_prev(boot_date, after);
    if (prev_recovered > recovered) recovered = prev_recovered;
    if (recovered > after) after = recovered;

    /* 容量淘汰检测：环只有 256 条。若盘上游标落后到已覆盖区域，
     * SYS_EVENT_LOG_PULL 无法再给出 after+1..oldest-1 的历史；写一条
     * `# lost` 标记后从 oldest-1 继续，保证日志明确记录缺口而不是静默跳过。 */
    uint32_t stats[2] = { 0, 0 };
    int stats_rc = (int)sc2(SYS_EVENT_LOG_PULL, 2, (uint32_t)stats);
    uint32_t oldest = (stats_rc == 0) ? stats[0] : 0;
    uint32_t newest = (stats_rc == 0) ? stats[1] : 0;
    uint32_t lost = 0;
    (void)newest;

    /* 流式追加：每批最多 16 条，写成功后才推进游标；继续拉直到环里没有
     * 更新条目。这样单次启动可以把当前环全部落盘，不受 4KB 旧文件缓冲限制。
     * 游标按批推进，掉电最多重放最后一批（at-least-once）。 */
    int total_n = 0, total_bytes = 0, batches = 0, failed = 0;
    /* 恢复值来自已落盘日志；即使本轮没有新事件也要立刻落盘，避免跨午夜后
     * 每次 6s tick 都重复补扫，或在下一轮把已落盘事件重复追加。 */
    if (recovered > cursor_before) {
        if (write_cursor(cursor_path, recovered) <= 0) failed = 1;
    }
    uint32_t from = after;
    int repaired = repair_tail(dated);
    if (repaired < 0) failed = 1;

    if (after != 0 && oldest != 0 && after < oldest - 1u) {
        lost = oldest - after - 1u;
        char lostbuf[96];
        int lp = 0;
        lp = l_puts(lostbuf, sizeof(lostbuf), lp, "# lost ");
        lp = l_dec(lostbuf, sizeof(lostbuf), lp, lost, 0);
        lp = l_puts(lostbuf, sizeof(lostbuf), lp, " seq ");
        lp = l_dec(lostbuf, sizeof(lostbuf), lp, after + 1u, 0);
        lp = l_puts(lostbuf, sizeof(lostbuf), lp, "-");
        lp = l_dec(lostbuf, sizeof(lostbuf), lp, oldest - 1u, 0);
        lp = l_puts(lostbuf, sizeof(lostbuf), lp, " newest ");
        lp = l_dec(lostbuf, sizeof(lostbuf), lp, newest, 0);
        lostbuf[lp++] = '\n';
        int lw = append_whole(dated, (const unsigned char *)lostbuf, lp);
        if (lw <= 0) failed = 1;
        else total_bytes += lw;
        after = oldest - 1u;   /* 从仍可读的最旧条目继续，不静默跳历史 */
    }

    /* 序号每次启动从 1 重计，日志里会出现跨启动重复 seq；游标为 0 说明
     * 这是本次启动的首批消费，先写一行会话头把两次启动分开。 */
    if (after == 0) {
        char head[96];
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
        int hw = append_whole(dated, (const unsigned char *)head, hp);
        if (hw <= 0) failed = 1;
        else total_bytes += hw;
    }
    for (;;) {
        int n = (int)sc4(SYS_EVENT_LOG_PULL, 0, after, (uint32_t)g_entries, LOGD32_MAX_PULL);
        if (n <= 0) break;

#ifdef HEPU_LOGD32_PROBE
        /* 跨午夜验收夹具：盘上预置 .wall_probe 时，把前两条改成前一天/今天。 */
        char probe[8];
        if (n > 1 && read_whole("/var/log/hepu/.wall_probe", probe, sizeof(probe)) > 0) {
            g_entries[0].wall_date = 20261207u;
            g_entries[0].wall_time = 235959u;
            g_entries[1].wall_date = 20261208u;
            g_entries[1].wall_time = 1u;
            l_unlink("/var/log/hepu/.wall_probe");
        }
#endif

        int new_len = 0;
        int batch_failed = 0;
        uint32_t group_date = boot_date;
        char group_path[40];
        dated_path(group_path, sizeof(group_path), group_date);
        uint32_t last = after;
        for (int i = 0; i < n; i++) {
            last = g_entries[i].seq;
            uint32_t edate = g_entries[i].wall_date;
            if (edate / 10000u < 2000u || edate / 10000u > 2100u) edate = boot_date;

            /* 同一批里跨午夜时按条目日期换文件；先落旧组，再累计新组。 */
            if (new_len > 0 && edate != group_date) {
                int gw = append_whole(group_path, g_new, new_len);
                if (gw <= 0) { batch_failed = 1; break; }
                total_bytes += gw;
                new_len = 0;
            }
            if (new_len == 0) {
                group_date = edate;
                dated_path(group_path, sizeof(group_path), group_date);
                int rt = repair_tail(group_path);
                if (rt < 0) { batch_failed = 1; break; }
            }

            int q = 0;
            q = l_dec(g_line, sizeof(g_line), q, g_entries[i].seq, 8);
            g_line[q++] = ' ';
            q = l_hex(g_line, sizeof(g_line), q, (uint32_t)(g_entries[i].tick >> 32));
            q = l_hex(g_line, sizeof(g_line), q, (uint32_t)(g_entries[i].tick & 0xFFFFFFFFu));
            g_line[q++] = ' ';
            q = l_str_pad(g_line, sizeof(g_line), q, level_name(g_entries[i].level), 5);
            g_line[q++] = ' ';
            q = l_str_pad(g_line, sizeof(g_line), q, g_entries[i].source, 12);
            g_line[q++] = ' ';
            q = l_puts(g_line, sizeof(g_line), q, "pid=");
            q = l_dec(g_line, sizeof(g_line), q, g_entries[i].pid, 0);
            g_line[q++] = ' ';
            q = l_puts(g_line, sizeof(g_line), q, "code=");
            q = l_dec(g_line, sizeof(g_line), q, g_entries[i].code, 0);
            g_line[q++] = ' ';
            q = l_puts(g_line, sizeof(g_line), q, g_entries[i].msg);
            g_line[q++] = '\n';

            if (remote_configured) {
                uint32_t etm[6];
                char msg[512];
                entry_tm(g_entries[i].wall_date, g_entries[i].wall_time, tm, etm);
                int mp = syslog_build_event(msg, sizeof(msg), g_line, q,
                                            g_entries[i].level, etm);
                if (remote_enabled &&
                    syslog_send_raw(msg, mp, syslog_ip, syslog_port, syslog_tcp) == 0) {
                    remote_sent++;
                } else {
                    /* 首条失败后不再逐条等网络；后续事件直接入持久队列。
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

            if (new_len + q > LOGD32_NEW_BUF) { batch_failed = 1; break; }
            for (int k = 0; k < q; k++) g_new[new_len++] = (unsigned char)g_line[k];
        }

        if (!batch_failed && new_len > 0) {
            int gw = append_whole(group_path, g_new, new_len);
            if (gw <= 0) batch_failed = 1;
            else {
                total_bytes += gw;
                /* 串口只展示最后落盘的日期文件；跨日时两个文件都可从盘上核对。 */
                int q = 0;
                q = l_puts(dated, sizeof(dated), q, group_path);
                (void)q;
            }
        }
        if (batch_failed) { failed = 1; break; }
        total_n += n;
        batches++;
        after = last;
        if (write_cursor(cursor_path, after) <= 0) { failed = 1; break; }
        if (n < LOGD32_MAX_PULL) break;
    }

    /* 周期节拍每 6s 拉起一次；没有新事件时不刷屏，只有实际写入或失败才输出。 */
    if (total_n == 0 && total_bytes == 0 && !failed && repaired == 0 && recovered == 0 &&
        queue_sent == 0 && queue_kept == 0 && queue_added == 0 && queue_drop == 0 &&
        queue_bad == 0 && queue_evict == 0) return 0;

    out("[LOGD32] consumed=");
    out_dec((uint32_t)total_n);
    out(" batches=");
    out_dec((uint32_t)batches);
    out(" path=");
    out(dated);
    out(" bytes=");
    out_dec((uint32_t)total_bytes);
    out(" from=");
    out_dec(from);
    out(" after=");
    out_dec(after);
    out(" failed=");
    out_dec((uint32_t)failed);
    out(" date_rc=");
    out_dec((uint32_t)(date_rc == 0 ? 1 : 0));
    out(" repair=");
    out_dec((uint32_t)(repaired > 0 ? 1 : 0));
    out(" recover=");
    out_dec(recovered);
    out(" lost=");
    out_dec(lost);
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
    return 0;
}

void _start(void)
{
    sc1(SYS_EXIT, (uint32_t)main());
    for (;;) { }
}
