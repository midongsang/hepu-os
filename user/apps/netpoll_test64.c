/* P0-1: 64 位 socket 可读写事件探针（select / poll）
 *
 * 背景：socket64 的 fd 落在 256..1023 高段，旧的 select/poll 只按
 * 低 64 位（或 8 字节）fd_set 判断，Dillo/FLTK 的事件循环看不到 socket
 * 就绪事件。本探针用 socketpair + TCP loopback 验证：
 *   1) socket fd 位于 256..1023；
 *   2) select 在 1024-bit fd_set 上正确报告可写（writefds）与不可读；
 *   3) select 在写入后报告可读（readfds）并读回数据；
 *   4) poll 报告 POLLOUT / POLLIN；
 *   5) select 对不可读 socket 做零超时返回 0（不误报）。
 * 只测 loopback，不依赖 e1000 或外部网络。
 */
#include <stdint.h>

#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_EXIT  5
#define SYS_POLL  45
#define SYS_SOCKET 47
#define SYS_BIND 48
#define SYS_LISTEN 49
#define SYS_ACCEPT 50
#define SYS_CONNECT 51
#define SYS_LNX64_SELECT 102
#define SYS_SOCKETPAIR 135
#define SYS_GETSOCKNAME 140
#define SYS_SENDTO 143
#define SYS_RECVFROM 144

int main(void);

/* 无 libc 的最小入口：内核 ELF 加载器直接跳到 ELF entry。 */
__attribute__((naked, used)) void _start(void)
{
    __asm__ volatile(
        "andq $-16, %rsp\n"
        "call main\n"
        "movl %eax, %edi\n"
        "movl $5, %eax\n"
        "syscall\n");
}

struct sockaddr_in16 {
    uint16_t family;
    uint16_t port;   /* 网络字节序 */
    uint32_t addr;   /* 网络字节序 */
    uint8_t zero[8];
};

struct fdset {
    uint64_t w[16];  /* 1024 bit */
};

struct hepu_pollfd {
    int32_t fd;
    int16_t events;
    int16_t revents;
};

#define POLLIN  0x001
#define POLLOUT 0x004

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
    char b[16];
    int i = 0;
    if (v < 0) { puts("-"); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) sc6(SYS_WRITE, 1, (long)&b[--i], 1, 0, 0, 0);
}

static void fs_zero(struct fdset *s)
{
    for (int i = 0; i < 16; i++) s->w[i] = 0;
}

static void fs_set(struct fdset *s, int fd)
{
    s->w[fd >> 6] |= (uint64_t)1 << (fd & 63);
}

static int fs_isset(const struct fdset *s, int fd)
{
    return (int)((s->w[fd >> 6] >> (fd & 63)) & 1);
}

static int fs_count(const struct fdset *s)
{
    int c = 0;
    for (int i = 0; i < 16; i++)
        for (int b = 0; b < 64; b++)
            c += (int)((s->w[i] >> b) & 1);
    return c;
}

static uint16_t htons16(uint16_t v)
{
    return (uint16_t)((v << 8) | (v >> 8));
}

static int fails = 0;

static void check(const char *name, int got, int want)
{
    puts("[NETPOLL] ");
    puts(got == want ? "ok   " : "FAIL ");
    puts(name);
    puts(" = ");
    put_dec(got);
    puts(" (want ");
    put_dec(want);
    puts(")\n");
    if (got != want) fails++;
}

static int do_select(int nfds, struct fdset *r, struct fdset *w, int timeout_us)
{
    long tv[2];
    tv[0] = 0;
    tv[1] = timeout_us;
    return (int)sc6(SYS_LNX64_SELECT, nfds, (long)r, (long)w, 0, (long)tv, 0);
}

static int do_poll(int fd, int events, int timeout_ms)
{
    struct hepu_pollfd p;
    p.fd = fd;
    p.events = (int16_t)events;
    p.revents = 0;
    int rc = (int)sc6(SYS_POLL, (long)&p, 1, timeout_ms, 0, 0, 0);
    if (rc == 1) return (int)p.revents;
    if (rc < 0) return -1;
    return 0;
}

int main(void)
{
    struct fdset rf, wf;
    struct sockaddr_in16 addr;
    struct sockaddr_in16 peer;
    int fds[2] = { -1, -1 };
    int srv, cli, acc;
    int plen, n;

    /* 1) socketpair：确认 fd 在高段 */
    if (sc6(SYS_SOCKETPAIR, 1, 1, 0, (long)fds, 0, 0) != 0 ||
        fds[0] < 0 || fds[1] < 0) {
        puts("[NETPOLL] FAIL socketpair\n");
        return 1;
    }
    puts("[NETPOLL] socketpair fds=");
    put_dec(fds[0]); puts(","); put_dec(fds[1]); puts("\n");
    check("fd>=256", fds[0] >= 256 && fds[1] >= 256, 1);
    check("fd<1024", fds[0] < 1024 && fds[1] < 1024, 1);

    /* 2) select：空 socket 可写、不可读 */
    fs_zero(&rf); fs_zero(&wf);
    fs_set(&wf, fds[0]);
    n = do_select(fds[0] + 1, &rf, &wf, 0);
    check("select writable rc", n, 1);
    check("select writefds bit", fs_isset(&wf, fds[0]), 1);
    check("select readfds clear", fs_isset(&rf, fds[0]), 0);

    fs_zero(&rf); fs_zero(&wf);
    fs_set(&rf, fds[0]);
    n = do_select(fds[0] + 1, &rf, &wf, 0);
    check("select empty readable rc", n, 0);
    check("select empty rfds", fs_count(&rf), 0);

    /* 3) poll：POLLOUT 就绪、POLLIN 未就绪 */
    n = do_poll(fds[0], POLLIN | POLLOUT, 0);
    check("poll rc", n >= 0 ? 1 : -1, 1);
    check("poll revents", n, POLLOUT);

    /* 4) 写入后 select/poll 看到可读，并读回数据 */
    char tx = 'q', rx = 0;
    if (sc6(SYS_SENDTO, fds[1], (long)&tx, 1, 0, 0, 0) != 1) {
        puts("[NETPOLL] FAIL sendto\n");
        return 1;
    }
    fs_zero(&rf); fs_zero(&wf);
    fs_set(&rf, fds[0]);
    n = do_select(fds[0] + 1, &rf, &wf, 0);
    check("select readable rc", n, 1);
    check("select readfds bit", fs_isset(&rf, fds[0]), 1);
    check("select rbits count", fs_count(&rf), 1);

    n = do_poll(fds[0], POLLIN | POLLOUT, 0);
    check("poll readable revents", n, POLLIN | POLLOUT);

    n = (int)sc6(SYS_RECVFROM, fds[0], (long)&rx, 1, 0, 0, 0);
    check("recv rc", n, 1);
    check("recv byte", (int)(unsigned char)rx, 'q');

    /* 5) 读完后再 select：回到不可读 */
    fs_zero(&rf); fs_zero(&wf);
    fs_set(&rf, fds[0]);
    n = do_select(fds[0] + 1, &rf, &wf, 0);
    check("select drained rc", n, 0);

    sc6(SYS_CLOSE, fds[0], 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, fds[1], 0, 0, 0, 0, 0);

    /* 6) TCP loopback：Dillo 用的是 TCP socket，同样要能被 select/poll 看见 */
    srv = (int)sc6(SYS_SOCKET, 2, 1, 0, 0, 0, 0);
    if (srv < 0) {
        puts("[NETPOLL] FAIL tcp socket\n");
        return 1;
    }
    addr.family = 2;
    addr.port = htons16(18081);
    addr.addr = 0x0100007F;
    for (int i = 0; i < 8; i++) addr.zero[i] = 0;
    if (sc6(SYS_BIND, srv, (long)&addr, 16, 0, 0, 0) != 0 ||
        sc6(SYS_LISTEN, srv, 4, 0, 0, 0, 0) != 0) {
        puts("[NETPOLL] FAIL bind/listen\n");
        return 1;
    }
    cli = (int)sc6(SYS_SOCKET, 2, 1, 0, 0, 0, 0);
    if (cli < 0 || sc6(SYS_CONNECT, cli, (long)&addr, 16, 0, 0, 0) != 0) {
        puts("[NETPOLL] FAIL connect\n");
        return 1;
    }
    plen = 16;
    acc = (int)sc6(SYS_ACCEPT, srv, (long)&peer, (long)&plen, 0, 0, 0);
    if (acc < 0) {
        puts("[NETPOLL] FAIL accept\n");
        return 1;
    }
    puts("[NETPOLL] tcp fds=");
    put_dec(srv); puts(","); put_dec(cli); puts(","); put_dec(acc); puts("\n");
    check("tcp fd>=256", acc >= 256 && cli >= 256, 1);

    fs_zero(&rf); fs_zero(&wf);
    fs_set(&wf, acc);
    n = do_select(acc + 1, &rf, &wf, 0);
    check("tcp select writable rc", n, 1);
    check("tcp select writefds bit", fs_isset(&wf, acc), 1);

    n = do_poll(acc, POLLIN | POLLOUT, 0);
    check("tcp poll revents", n, POLLOUT);

    tx = 'T';
    if (sc6(SYS_SENDTO, cli, (long)&tx, 1, 0, 0, 0) != 1) {
        puts("[NETPOLL] FAIL tcp send\n");
        return 1;
    }
    fs_zero(&rf); fs_zero(&wf);
    fs_set(&rf, acc);
    n = do_select(acc + 1, &rf, &wf, 0);
    check("tcp select readable rc", n, 1);
    check("tcp select readfds bit", fs_isset(&rf, acc), 1);
    n = (int)sc6(SYS_RECVFROM, acc, (long)&rx, 1, 0, 0, 0);
    check("tcp recv rc", n, 1);
    check("tcp recv byte", (int)(unsigned char)rx, 'T');

    sc6(SYS_CLOSE, acc, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, cli, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, srv, 0, 0, 0, 0, 0);

    puts("[NETPOLL] RESULT: ");
    if (fails == 0) { puts("PASS\n"); return 0; }
    puts("FAIL\n");
    return 1;
}