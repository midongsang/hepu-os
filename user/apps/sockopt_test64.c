/* P0-2 64 位 BSD socket API 补全验收探针（原生 syscall，无 libc）
 *
 * 覆盖：shutdown(SHUT_RD/WR/RDWR)、setsockopt/getsockopt（SO_REUSEADDR/
 * SO_KEEPALIVE/SO_BROADCAST/SNDBUF/RCVBUF/SO_LINGER/SO_RCVTIMEO/SO_SNDTIMEO/
 * SO_ERROR/TCP_NODELAY）、accept4 + SOCK_NONBLOCK/SOCK_CLOEXEC、
 * getsockname/getpeername（含监听态 ENOTCONN）。
 */
#include <stdint.h>

#define SYS_EXIT 5
#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_SOCKET 47
#define SYS_BIND 48
#define SYS_LISTEN 49
#define SYS_ACCEPT 50
#define SYS_CONNECT 51
#define SYS_FCNTL 58
#define SYS_SETSOCKOPT 133
#define SYS_GETSOCKOPT 134
#define SYS_SOCKETPAIR 135
#define SYS_GETSOCKNAME 140
#define SYS_GETPEERNAME 141
#define SYS_SENDTO 143
#define SYS_RECVFROM 144
#define SYS_SHUTDOWN 145
#define SYS_ACCEPT4 253

#define AF_INET 2
#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_NONBLOCK 0x800
#define SOCK_CLOEXEC 0x80000
#define SOL_SOCKET 1
#define IPPROTO_TCP 6
#define SO_REUSEADDR 2
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_KEEPALIVE 9
#define SO_LINGER 13
#define SO_REUSEPORT 15
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21
#define SO_ACCEPTCONN 30
#define TCP_NODELAY 1
#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define O_NONBLOCK 00004000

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
struct timeval64 { int64_t sec; int64_t usec; };
struct linger64 { int32_t onoff; int32_t linger; };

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
    puts("[SOCKOPT] ");
    puts(got == want ? "ok   " : "FAIL ");
    puts(name);
    puts(" = "); put_dec((int)got);
    puts(" (want "); put_dec((int)want); puts(")\n");
    if (got != want) fails++;
}

static void init_loop(struct sockaddr_in16 *a, uint16_t port)
{
    for (int i = 0; i < 8; i++) a->zero[i] = 0;
    a->family = AF_INET;
    a->port = htons16(port);
    a->addr = 0x0100007F;   /* 127.0.0.1 网络字节序 */
}

static int set_int(int fd, int level, int opt, int v)
{
    int x = v;
    return (int)sc6(SYS_SETSOCKOPT, fd, level, opt, (long)&x, 4, 0);
}
static long get_int(int fd, int level, int opt, int *out)
{
    int len = 4; *out = -1;
    long r = sc6(SYS_GETSOCKOPT, fd, level, opt, (long)out, (long)&len, 0);
    if (r == 0 && len != 4) return -9999;
    return r;
}

int main(void)
{
    int fds[2];
    int a, b, x = 0, len;
    long r;

    /* 1) socketpair 基础 + SO_TYPE/SO_DOMAIN */
    if (sc6(SYS_SOCKETPAIR, AF_UNIX, SOCK_STREAM, 0, (long)fds, 0, 0) != 0) {
        puts("[SOCKOPT] FAIL socketpair\n"); return 1;
    }
    a = fds[0]; b = fds[1];
    check("SO_TYPE", get_int(a, SOL_SOCKET, SO_TYPE, &x) == 0 ? x : -1, SOCK_STREAM);
    check("SO_DOMAIN", get_int(a, SOL_SOCKET, 39, &x) == 0 ? x : -1, AF_UNIX);
    check("SO_ERROR healthy", get_int(a, SOL_SOCKET, SO_ERROR, &x) == 0 ? x : -1, 0);

    /* 2) setsockopt/getsockopt 常用选项回读 */
    check("set SO_REUSEADDR", set_int(a, SOL_SOCKET, SO_REUSEADDR, 1), 0);
    check("get SO_REUSEADDR", get_int(a, SOL_SOCKET, SO_REUSEADDR, &x) == 0 ? x : -1, 1);
    check("set SO_REUSEPORT", set_int(a, SOL_SOCKET, SO_REUSEPORT, 1), 0);
    check("get SO_REUSEPORT", get_int(a, SOL_SOCKET, SO_REUSEPORT, &x) == 0 ? x : -1, 1);
    check("set SO_KEEPALIVE", set_int(a, SOL_SOCKET, SO_KEEPALIVE, 1), 0);
    check("get SO_KEEPALIVE", get_int(a, SOL_SOCKET, SO_KEEPALIVE, &x) == 0 ? x : -1, 1);
    check("set SO_BROADCAST", set_int(a, SOL_SOCKET, SO_BROADCAST, 1), 0);
    check("get SO_BROADCAST", get_int(a, SOL_SOCKET, SO_BROADCAST, &x) == 0 ? x : -1, 1);
    check("set SO_SNDBUF", set_int(a, SOL_SOCKET, SO_SNDBUF, 65536), 0);
    check("get SO_SNDBUF", get_int(a, SOL_SOCKET, SO_SNDBUF, &x) == 0 ? x : -1, 65536);
    check("set SO_RCVBUF", set_int(a, SOL_SOCKET, SO_RCVBUF, 32768), 0);
    check("get SO_RCVBUF", get_int(a, SOL_SOCKET, SO_RCVBUF, &x) == 0 ? x : -1, 32768);
    check("set TCP_NODELAY", set_int(a, IPPROTO_TCP, TCP_NODELAY, 1), 0);
    check("get TCP_NODELAY", get_int(a, IPPROTO_TCP, TCP_NODELAY, &x) == 0 ? x : -1, 1);

    struct linger64 lin = { 1, 5 }, lout = { -1, -1 };
    len = 8;
    check("set SO_LINGER", sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_LINGER, (long)&lin, 8, 0), 0);
    check("get SO_LINGER", sc6(SYS_GETSOCKOPT, a, SOL_SOCKET, SO_LINGER, (long)&lout, (long)&len, 0), 0);
    check("SO_LINGER val", (len == 8 && lout.onoff == 1 && lout.linger == 5) ? 1 : 0, 1);

    struct timeval64 tv = { 0, 150000 }, to = { -1, -1 };
    len = 16;
    check("set SO_RCVTIMEO 150ms", sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, 16, 0), 0);
    check("get SO_RCVTIMEO", sc6(SYS_GETSOCKOPT, a, SOL_SOCKET, SO_RCVTIMEO, (long)&to, (long)&len, 0), 0);
    check("SO_RCVTIMEO val", (len == 16 && to.sec == 0 && to.usec == 150000) ? 1 : 0, 1);
    struct timeval64 stv = { 1, 250000 }, sto = { -1, -1 };
    len = 16;
    check("set SO_SNDTIMEO", sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_SNDTIMEO, (long)&stv, 16, 0), 0);
    check("get SO_SNDTIMEO", sc6(SYS_GETSOCKOPT, a, SOL_SOCKET, SO_SNDTIMEO, (long)&sto, (long)&len, 0), 0);
    check("SO_SNDTIMEO val", (len == 16 && sto.sec == 1 && sto.usec == 250000) ? 1 : 0, 1);

    /* 参数错误路径：短 optlen / SO_ERROR 只读 */
    {
        int v = 1;
        r = sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_REUSEADDR, (long)&v, 2, 0);
        check("setsockopt optlen=2 -> EINVAL", r, -22);
        r = sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, 8, 0);
        check("setsockopt timeval optlen=8 -> EINVAL", r, -22);
        r = sc6(SYS_SETSOCKOPT, a, SOL_SOCKET, SO_ERROR, (long)&v, 4, 0);
        check("setsockopt SO_ERROR -> ENOPROTOOPT", r, -92);
        /* getsockopt 按用户 *optlen 截断并写回真实长度 4 */
        int one = -1, l2 = 1;
        r = sc6(SYS_GETSOCKOPT, a, SOL_SOCKET, SO_REUSEADDR, (long)&one, (long)&l2, 0);
        check("getsockopt truncate rc", r, 0);
        check("getsockopt truncate len", l2, 4);
    }

    /* 3) SO_RCVTIMEO 对阻塞 loopback recv 生效：150ms 后返回 EAGAIN */
    {
        char buf[8];
        /* 给 b 也设 150ms 接收超时，再在无数据时阻塞 recv */
        check("set SO_RCVTIMEO on b",
              sc6(SYS_SETSOCKOPT, b, SOL_SOCKET, SO_RCVTIMEO, (long)&tv, 16, 0), 0);
        r = sc6(SYS_RECVFROM, b, (long)buf, 1, 0, 0, 0);
        check("SO_RCVTIMEO recv -> EAGAIN", r, -11);
    }
    /* b 的超时设为 0（阻塞）前清掉，避免影响后续；这里直接关闭重建 */
    sc6(SYS_CLOSE, a, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, b, 0, 0, 0, 0, 0);

    /* 4) shutdown 语义（新建一对，避免超时选项干扰） */
    sc6(SYS_SOCKETPAIR, AF_UNIX, SOCK_STREAM, 0, (long)fds, 0, 0);
    a = fds[0]; b = fds[1];
    {
        char buf[4] = { 'x', 'x', 'x', 'x' };
        r = sc6(SYS_SHUTDOWN, a, 3, 0, 0, 0, 0);
        check("shutdown how=3 -> EINVAL", r, -22);
        r = sc6(SYS_SHUTDOWN, a, SHUT_WR, 0, 0, 0, 0);
        check("shutdown(SHUT_WR)", r, 0);
        r = sc6(SYS_SENDTO, a, (long)buf, 1, 0, 0, 0);
        check("send after SHUT_WR -> EPIPE", r, -32);
        r = sc6(SYS_RECVFROM, b, (long)buf, 1, 0, 0, 0);
        check("peer recv after SHUT_WR -> 0 EOF", r, 0);
        r = sc6(SYS_SHUTDOWN, b, SHUT_RD, 0, 0, 0, 0);
        check("shutdown(SHUT_RD)", r, 0);
        r = sc6(SYS_RECVFROM, b, (long)buf, 1, 0, 0, 0);
        check("recv after SHUT_RD -> 0", r, 0);
    }
    sc6(SYS_CLOSE, a, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, b, 0, 0, 0, 0, 0);

    /* 5) socket(SOCK_NONBLOCK|SOCK_CLOEXEC) + accept4 + getsockname/getpeername */
    struct sockaddr_in16 sa, got, peer;
    init_loop(&sa, 18081);
    int lsfd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, 0, 0, 0);
    check("socket(type|NONBLOCK|CLOEXEC)", lsfd >= 256 ? 1 : lsfd, 1);
    check("fcntl F_GETFL has O_NONBLOCK",
          (int)(sc6(SYS_FCNTL, lsfd, F_GETFL, 0, 0, 0, 0) & O_NONBLOCK), O_NONBLOCK);
    check("fcntl F_GETFD has FD_CLOEXEC",
          (int)(sc6(SYS_FCNTL, lsfd, F_GETFD, 0, 0, 0, 0) & 1), 1);
    check("bind listener", sc6(SYS_BIND, lsfd, (long)&sa, 16, 0, 0, 0), 0);
    check("listen", sc6(SYS_LISTEN, lsfd, 4, 0, 0, 0, 0), 0);
    check("get SO_ACCEPTCONN", get_int(lsfd, SOL_SOCKET, SO_ACCEPTCONN, &x) == 0 ? x : -1, 1);

    len = 16;
    r = sc6(SYS_ACCEPT, lsfd, (long)&peer, (long)&len, 0, 0, 0);
    check("accept on nonblock empty -> EAGAIN", r, -11);
    len = 16;
    r = sc6(SYS_ACCEPT4, lsfd, (long)&peer, (long)&len, SOCK_NONBLOCK, 0, 0);
    check("accept4 on nonblock empty -> EAGAIN", r, -11);
    len = 16;
    r = sc6(SYS_ACCEPT4, lsfd, (long)&peer, (long)&len, 0x1234, 0, 0);
    check("accept4 bad flags -> EINVAL", r, -22);
    r = sc6(SYS_ACCEPT4, -1, 0, 0, 0, 0, 0);
    check("accept4 bad fd -> EBADF", r, -9);

    int cli = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    check("client socket", cli >= 256 ? 1 : cli, 1);
    check("client connect loopback", sc6(SYS_CONNECT, cli, (long)&sa, 16, 0, 0, 0), 0);

    len = 16;
    int acc = (int)sc6(SYS_ACCEPT4, lsfd, (long)&peer, (long)&len, SOCK_NONBLOCK | SOCK_CLOEXEC, 0, 0);
    check("accept4 -> fd", acc >= 256 ? 1 : acc, 1);
    check("accept4 peer addrlen", len, 16);
    check("accept4 peer family", peer.family, AF_INET);
    check("accepted F_GETFL has O_NONBLOCK",
          (int)(sc6(SYS_FCNTL, acc, F_GETFL, 0, 0, 0, 0) & O_NONBLOCK), O_NONBLOCK);
    check("accepted F_GETFD has FD_CLOEXEC",
          (int)(sc6(SYS_FCNTL, acc, F_GETFD, 0, 0, 0, 0) & 1), 1);
    {
        char buf[4];
        check("accepted nonblock recv -> EAGAIN", sc6(SYS_RECVFROM, acc, (long)buf, 1, 0, 0, 0), -11);
    }

    /* getsockname / getpeername 四元组 */
    int alen = 16; got.family = 0; got.port = 0; got.addr = 0;
    r = sc6(SYS_GETSOCKNAME, acc, (long)&got, (long)&alen, 0, 0, 0);
    check("getsockname(acc) rc", r, 0);
    check("getsockname(acc) family", got.family, AF_INET);
    check("getsockname(acc) port", (int)got.port, (int)htons16(18081));
    check("getsockname(acc) ip", (int)got.addr, 0x0100007F);

    alen = 16; struct sockaddr_in16 cname, cpeer;
    cname.family = 0; cname.port = 0; cname.addr = 0;
    r = sc6(SYS_GETSOCKNAME, cli, (long)&cname, (long)&alen, 0, 0, 0);
    check("getsockname(cli) rc", r, 0);
    check("getsockname(cli) family", cname.family, AF_INET);
    check("getsockname(cli) port!=0", cname.port != 0 ? 1 : 0, 1);
    check("getsockname(cli) ip", (int)cname.addr, 0x0100007F);

    alen = 16; cpeer.family = 0; cpeer.port = 0; cpeer.addr = 0;
    r = sc6(SYS_GETPEERNAME, cli, (long)&cpeer, (long)&alen, 0, 0, 0);
    check("getpeername(cli) rc", r, 0);
    check("getpeername(cli) port", (int)cpeer.port, (int)htons16(18081));
    check("getpeername(cli) ip", (int)cpeer.addr, 0x0100007F);

    alen = 16; struct sockaddr_in16 acc_peer;
    acc_peer.family = 0; acc_peer.port = 0; acc_peer.addr = 0;
    r = sc6(SYS_GETPEERNAME, acc, (long)&acc_peer, (long)&alen, 0, 0, 0);
    check("getpeername(acc) rc", r, 0);
    check("getpeername(acc) port == cli local port", (int)acc_peer.port, (int)cname.port);

    alen = 16; struct sockaddr_in16 lpeer;
    r = sc6(SYS_GETPEERNAME, lsfd, (long)&lpeer, (long)&alen, 0, 0, 0);
    check("getpeername(listening) -> ENOTCONN", r, -107);

    /* 用户缓冲区只有 4 字节：只拷 4 字节，addrlen 写回 16，不越界 */
    {
        uint32_t small = 0; uint32_t canary = 0xDEADBEEF; int sl = 4; (void)canary;
        r = sc6(SYS_GETSOCKNAME, cli, (long)&small, (long)&sl, 0, 0, 0);
        check("getsockname(short buf) rc", r, 0);
        check("getsockname(short buf) addrlen=16", sl, 16);
        check("getsockname(short buf) family copied", (int)(small & 0xFFFF), AF_INET);
    }

    /* 6) shutdown 在已连接 loopback TCP 上的半关闭 */
    {
        char buf[4] = { 'z', 0, 0, 0 };
        check("shutdown(cli, SHUT_WR)", sc6(SYS_SHUTDOWN, cli, SHUT_WR, 0, 0, 0, 0), 0);
        check("cli send after SHUT_WR -> EPIPE", sc6(SYS_SENDTO, cli, (long)buf, 1, 0, 0, 0), -32);
        check("acc recv after cli SHUT_WR -> EOF 0", sc6(SYS_RECVFROM, acc, (long)buf, 1, 0, 0, 0), 0);
    }

    /* 7) fcntl F_SETFD on socket */
    check("fcntl F_SETFD 0", sc6(SYS_FCNTL, acc, F_SETFD, 0, 0, 0, 0), 0);
    check("fcntl F_GETFD now 0", (int)(sc6(SYS_FCNTL, acc, F_GETFD, 0, 0, 0, 0) & 1), 0);
    check("fcntl F_SETFD bad bit -> EINVAL", sc6(SYS_FCNTL, acc, F_SETFD, 2, 0, 0, 0), -22);

    sc6(SYS_CLOSE, acc, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, cli, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, lsfd, 0, 0, 0, 0, 0);

    if (fails == 0) puts("[SOCKOPT] RESULT: PASS\n");
    else { puts("[SOCKOPT] RESULT: FAIL fails="); put_dec(fails); puts("\n"); }
    return fails ? 1 : 0;
}