/* P0-3 64 位 TCP 健壮性验收探针（真实 e1000 + 宿主机可注入以太网模拟器）
 *
 * 对端地址 10.0.2.3，按端口分工：
 *   7001 丢包两次：RTO 超时重传 + 指数退避，最终收到 OK1
 *   7002 上传 8 段丢第 2 段：3 个重复 ACK 触发快速重传，收齐后回 OK2
 *   7003 服务端乱序发 1/3/4 + 坏校验和第 2 段 + 正确第 2 段：重组出 1600B
 *   7004 窗口内错序 RST：忽略并回 challenge ACK，连接继续可用
 *   7005 正确 seq 的 RST：read 返回 -ECONNRESET(104)
 *   7006 服务端 BYE+FIN 半关闭：读到 EOF，shutdown(SHUT_WR) 发 FIN
 *   7007 SYN 收到 ICMP port unreachable：connect 返回 -ECONNREFUSED(111)
 *   7008 Nagle：4B+4B，第二次写被推迟到对端 ACK 后
 *   7009 TCP_NODELAY：4B+4B 立即连续到达
 *   7010 延迟 ACK：单段数据到达后 ACK 推迟约 40ms 由定时器发出
 *   7011 UDP 报文收到 ICMP port unreachable：recvfrom 返回 -ECONNREFUSED(111)
 */
#include <stdint.h>

#define SYS_READ 9
#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_POLL 45
#define SYS_SOCKET 47
#define SYS_CONNECT 51
#define SYS_SENDTO 143
#define SYS_RECVFROM 144
#define SYS_SETSOCKOPT 133
#define SYS_SHUTDOWN 145

#define AF_INET 2
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOL_SOCKET 1
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#define IPPROTO_TCP 6
#define TCP_NODELAY 1
#define SHUT_WR 1
#define POLLIN 1

int main(void);
__attribute__((naked, used)) void _start(void)
{
    __asm__ volatile(
        "andq $-16, %rsp\n"
        "call main\n"
        "movl %eax, %edi\n"
        "movl $5, %eax\n"
        "syscall\n");
}

struct sockaddr_in16 { uint16_t family; uint16_t port; uint32_t addr; uint8_t zero[8]; };
struct hepu_pollfd { int32_t fd; int16_t events; int16_t revents; };

static long sc6(long nr, long a1, long a2, long a3, long a4, long a5, long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}

static void puts(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    sc6(SYS_WRITE, 1, (long)s, n, 0, 0, 0);
}
static void put_dec(int v)
{
    char b[16]; int i = 0;
    if (v < 0) { puts("-"); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) sc6(SYS_WRITE, 1, (long)&b[--i], 1, 0, 0, 0);
}
static uint16_t htons16(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }

static int fails = 0;
static void check(const char *name, long got, long want)
{
    puts("[TCPROBUST] ");
    puts(got == want ? "ok   " : "FAIL ");
    puts(name); puts(" = "); put_dec((int)got);
    puts(" (want "); put_dec((int)want); puts(")\n");
    if (got != want) fails++;
}
static void note(const char *s) { puts("[TCPROBUST] -- "); puts(s); puts("\n"); }

static int set_timeout(int fd, int opt, int ms)
{
    int64_t tv[2];
    tv[0] = ms / 1000;
    tv[1] = (ms % 1000) * 1000;
    return (int)sc6(SYS_SETSOCKOPT, fd, SOL_SOCKET, opt, (long)tv, 16, 0);
}
static int set_nodelay(int fd, int on)
{
    int v = on;
    return (int)sc6(SYS_SETSOCKOPT, fd, IPPROTO_TCP, TCP_NODELAY, (long)&v, 4, 0);
}

/* 目标 10.0.2.3（网络字节序 0A 00 02 03 → 小端 uint32 0x0302000A） */
static int connect_to(uint16_t port)
{
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET;
    sa.port = htons16(port);
    sa.addr = 0x0302000A;
    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0) return fd;
    long r = sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0);
    if (r < 0) { sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0); return (int)r; }
    return fd;
}

static int write_all(int fd, const uint8_t *buf, int len)
{
    int off = 0;
    while (off < len) {
        long r = sc6(SYS_WRITE, fd, (long)(buf + off), len - off, 0, 0, 0);
        if (r < 0) return (int)r;
        if (r == 0) return -1;
        off += (int)r;
    }
    return off;
}

static int read_exact(int fd, uint8_t *buf, int len)
{
    int off = 0;
    while (off < len) {
        long r = sc6(SYS_READ, fd, (long)(buf + off), len - off, 0, 0, 0);
        if (r < 0) return off > 0 ? off : (int)r;
        if (r == 0) break;
        off += (int)r;
    }
    return off;
}

static int bytes_eq(const uint8_t *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) if (a[i] != (uint8_t)b[i]) return 0;
    return 1;
}

static void test_7001_timeout(void)
{
    note("7001 timeout retransmit + backoff");
    int fd = connect_to(7001);
    if (fd < 0) { check("7001 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 6000);
    uint8_t tx[200];
    for (int i = 0; i < 200; i++) tx[i] = (uint8_t)(i * 7 + 3);
    check("7001 write 200", write_all(fd, tx, 200), 200);
    uint8_t rx[4];
    int n = read_exact(fd, rx, 4);
    check("7001 read OK1", n, 4);
    check("7001 payload OK1", bytes_eq(rx, "OK1", 3), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7002_fast_retx(void)
{
    note("7002 fast retransmit (3 dup ACKs)");
    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0) { check("7002 socket", fd, 256); return; }
    set_nodelay(fd, 1);
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET; sa.port = htons16(7002); sa.addr = 0x0302000A;
    long cr = sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0);
    if (cr < 0) { check("7002 connect", cr, 0); sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0); return; }
    set_timeout(fd, SO_RCVTIMEO, 8000);
    static uint8_t tx[8760];
    for (int i = 0; i < 8760; i++) tx[i] = (uint8_t)(i * 131 + 7);
    check("7002 write 8760", write_all(fd, tx, 8760), 8760);
    uint8_t rx[4];
    int n = read_exact(fd, rx, 4);
    check("7002 read OK2", n, 4);
    check("7002 payload OK2", bytes_eq(rx, "OK2", 3), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7003_ooo_csum(void)
{
    note("7003 out-of-order + bad checksum");
    int fd = connect_to(7003);
    if (fd < 0) { check("7003 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    static uint8_t rx[1600];
    int n = read_exact(fd, rx, 1600);
    check("7003 read 1600", n, 1600);
    int ok = 1;
    for (int i = 0; i < 1600; i++) {
        uint8_t want = (uint8_t)('A' + (i / 400));
        if (rx[i] != want) { ok = 0; break; }
    }
    check("7003 reassembled in order", ok, 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7004_wrong_rst(void)
{
    note("7004 wrong-seq RST ignored");
    int fd = connect_to(7004);
    if (fd < 0) { check("7004 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    check("7004 write ping", write_all(fd, (const uint8_t *)"ping", 4), 4);
    uint8_t rx[8];
    int n = read_exact(fd, rx, 4);
    check("7004 read PONG after wrong RST", n, 4);
    check("7004 PONG", bytes_eq(rx, "PONG", 4), 1);
    check("7004 write ping2", write_all(fd, (const uint8_t *)"ping2", 5), 5);
    n = read_exact(fd, rx, 5);
    check("7004 read PONG2", n, 5);
    check("7004 PONG2", bytes_eq(rx, "PONG2", 5), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7005_valid_rst(void)
{
    note("7005 valid RST -> ECONNRESET");
    int fd = connect_to(7005);
    if (fd < 0) { check("7005 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    check("7005 write boom", write_all(fd, (const uint8_t *)"boom", 4), 4);
    uint8_t b;
    long r = sc6(SYS_READ, fd, (long)&b, 1, 0, 0, 0);
    check("7005 read -> ECONNRESET(-104)", (int)r, -104);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7006_half_close(void)
{
    note("7006 half-close BYE+FIN");
    int fd = connect_to(7006);
    if (fd < 0) { check("7006 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    uint8_t rx[8];
    int n = read_exact(fd, rx, 3);
    check("7006 read BYE", n, 3);
    check("7006 BYE", bytes_eq(rx, "BYE", 3), 1);
    long r = sc6(SYS_READ, fd, (long)rx, 1, 0, 0, 0);
    check("7006 EOF after FIN", (int)r, 0);
    r = sc6(SYS_SHUTDOWN, fd, SHUT_WR, 0, 0, 0, 0);
    check("7006 shutdown WR", (int)r, 0);
    /* 给对端一点时间看 FIN 并回 ACK/完成 LAST_ACK */
    sc6(SYS_POLL, 0, 0, 80, 0, 0, 0);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7007_icmp(void)
{
    note("7007 ICMP port unreachable on SYN");
    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0) { check("7007 socket", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET; sa.port = htons16(7007); sa.addr = 0x0302000A;
    long r = sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0);
    check("7007 connect -> ECONNREFUSED(-111)", (int)r, -111);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7008_nagle(void)
{
    note("7008 Nagle hold second small write");
    int fd = connect_to(7008);
    if (fd < 0) { check("7008 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    check("7008 write AAAA", write_all(fd, (const uint8_t *)"AAAA", 4), 4);
    check("7008 write BBBB", write_all(fd, (const uint8_t *)"BBBB", 4), 4);
    uint8_t rx[8];
    int n = read_exact(fd, rx, 4);
    check("7008 read NAG1", n, 4);
    check("7008 NAG1", bytes_eq(rx, "NAG1", 4), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7009_nodelay(void)
{
    note("7009 TCP_NODELAY sends both small writes");
    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    if (fd < 0) { check("7009 socket", fd, 256); return; }
    check("7009 set TCP_NODELAY", set_nodelay(fd, 1), 0);
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET; sa.port = htons16(7009); sa.addr = 0x0302000A;
    long cr = sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0);
    if (cr < 0) { check("7009 connect", cr, 0); sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0); return; }
    set_timeout(fd, SO_RCVTIMEO, 5000);
    check("7009 write CCCC", write_all(fd, (const uint8_t *)"CCCC", 4), 4);
    check("7009 write DDDD", write_all(fd, (const uint8_t *)"DDDD", 4), 4);
    uint8_t rx[8];
    int n = read_exact(fd, rx, 4);
    check("7009 read NAG2", n, 4);
    check("7009 NAG2", bytes_eq(rx, "NAG2", 4), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

static void test_7010_delayed_ack(void)
{
    note("7010 delayed ACK on single segment");
    int fd = connect_to(7010);
    if (fd < 0) { check("7010 connect", fd, 256); return; }
    set_timeout(fd, SO_RCVTIMEO, 4000);
    struct hepu_pollfd p;
    p.fd = fd; p.events = POLLIN; p.revents = 0;
    int pr = 0;
    for (int i = 0; i < 20; i++) {
        p.revents = 0;
        pr = (int)sc6(SYS_POLL, (long)&p, 1, 100, 0, 0, 0);
        if (pr > 0) break;
    }
    check("7010 poll readable", pr > 0 ? 1 : 0, 1);
    /* 不调用任何会泵网络的 socket 操作，纯等待 70ms：让 40ms 延迟 ACK
     * 定时器在中断里入队；随后 read 内部首次 net64_poll 才真正把 ACK 发出。 */
    sc6(SYS_POLL, 0, 0, 70, 0, 0, 0);
    uint8_t rx[16];
    int n = read_exact(fd, rx, 16);
    check("7010 read 16", n, 16);
    check("7010 payload", bytes_eq(rx, "DELAYED_ACK_DATA", 16), 1);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

/* 7011: UDP connected socket 收到 ICMP port unreachable，下一次 recvfrom 返回
 * ECONNREFUSED；验证 ICMP 错误从 ICMP 层回传到 UDP socket 错误队列。 */
static void test_7011(void)
{
    note("7011 UDP ICMP port unreachable -> ECONNREFUSED");
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET;
    sa.port = htons16(7011);
    sa.addr = 0x0302000A;
    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_DGRAM, 0, 0, 0, 0);
    check("7011 socket dgram", fd >= 0 ? 0 : fd, 0);
    if (fd < 0) return;
    set_timeout(fd, SO_RCVTIMEO, 3000);
    check("7011 connect", sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0), 0);
    char x = 'x';
    check("7011 sendto 1", sc6(SYS_SENDTO, fd, (long)&x, 1, 0, 0, 0), 1);
    char b[8];
    long r = sc6(SYS_RECVFROM, fd, (long)b, 8, 0, 0, 0);
    check("7011 recv -> ECONNREFUSED(-111)", r, -111);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

int main(void)
{
    puts("[TCPROBUST] start (e1000 + injectable wire simulator)\n");
    test_7001_timeout();
    test_7002_fast_retx();
    test_7003_ooo_csum();
    test_7004_wrong_rst();
    test_7005_valid_rst();
    test_7006_half_close();
    test_7007_icmp();
    test_7008_nagle();
    test_7009_nodelay();
    test_7010_delayed_ack();
    test_7011();
    puts("[TCPROBUST] fails = "); put_dec(fails); puts("\n");
    puts(fails == 0 ? "[TCPROBUST] RESULT: PASS\n" : "[TCPROBUST] RESULT: FAIL\n");
    return fails == 0 ? 0 : 1;
}
