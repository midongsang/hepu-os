/* P0-2 64 位非阻塞 connect 验收探针（真实 e1000 + QEMU slirp 路径）
 *
 * 需在已获取 DHCP 地址、且 10.0.2.2:18082 有宿主机 TCP 服务时运行：
 *   - connect(AF_INET, SOCK_STREAM|SOCK_NONBLOCK) 立即返回 -EINPROGRESS；
 *   - poll(POLLOUT) 等到握手完成，SO_ERROR=0，getsockname/getpeername 正确；
 *   - 连接关闭端口时 poll 报 POLLERR，SO_ERROR=ECONNREFUSED(111)。
 * 本机无 IP 时 direct connect 返回 -ENETUNREACH(101)，探针打印 SKIP。
 */
#include <stdint.h>

#define SYS_EXIT 5
#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_POLL 45
#define SYS_SOCKET 47
#define SYS_CONNECT 51
#define SYS_GETSOCKOPT 134
#define SYS_GETSOCKNAME 140
#define SYS_GETPEERNAME 141

#define AF_INET 2
#define SOCK_STREAM 1
#define SOCK_NONBLOCK 0x800
#define SOL_SOCKET 1
#define SO_ERROR 4
#define POLLOUT 0x004
#define POLLERR 0x008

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
    puts("[NBCONN] ");
    puts(got == want ? "ok   " : "FAIL ");
    puts(name); puts(" = "); put_dec((int)got);
    puts(" (want "); put_dec((int)want); puts(")\n");
    if (got != want) fails++;
}

/* 返回：1=完成 0=SKIP -1=失败 */
static int try_connect(uint16_t port, int expect_ok)
{
    struct sockaddr_in16 sa;
    for (int i = 0; i < 8; i++) sa.zero[i] = 0;
    sa.family = AF_INET;
    sa.port = htons16(port);
    sa.addr = 0x0202000A;   /* 10.0.2.2 网络字节序（QEMU slirp 网关=宿主机回环） */

    int fd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0, 0, 0, 0);
    if (fd < 256) { check("socket", fd, 256); return -1; }
    long r = sc6(SYS_CONNECT, fd, (long)&sa, 16, 0, 0, 0);
    if (r == -101) {
        puts("[NBCONN] SKIP no ip (connect -> ENETUNREACH)\n");
        sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
        return 0;
    }
    check("connect nb -> EINPROGRESS (-115)", r, -115);

    struct hepu_pollfd p;
    p.fd = fd; p.events = POLLOUT; p.revents = 0;
    int pr = 0;
    for (int i = 0; i < 60; i++) {
        p.revents = 0;
        pr = (int)sc6(SYS_POLL, (long)&p, 1, 100, 0, 0, 0);
        if (pr > 0) break;
    }
    check("poll(POLLOUT) ready", pr > 0 ? 1 : 0, 1);
    if (expect_ok) {
        check("revents has POLLOUT", (p.revents & POLLOUT) ? 1 : 0, 1);
    } else {
        check("failed connect revents has POLLOUT|POLLERR",
              ((p.revents & POLLOUT) && (p.revents & POLLERR)) ? 1 : 0, 1);
    }

    int err = -1, elen = 4;
    r = sc6(SYS_GETSOCKOPT, fd, SOL_SOCKET, SO_ERROR, (long)&err, (long)&elen, 0);
    check("getsockopt SO_ERROR rc", r, 0);
    if (expect_ok) {
        check("SO_ERROR == 0", err, 0);
        struct sockaddr_in16 sn, pn; int sl = 16, pl = 16;
        sn.family = 0; sn.port = 0; sn.addr = 0; pn.family = 0; pn.port = 0; pn.addr = 0;
        r = sc6(SYS_GETSOCKNAME, fd, (long)&sn, (long)&sl, 0, 0, 0);
        check("getsockname rc", r, 0);
        check("getsockname family", sn.family, AF_INET);
        check("getsockname has local port", sn.port != 0 ? 1 : 0, 1);
        r = sc6(SYS_GETPEERNAME, fd, (long)&pn, (long)&pl, 0, 0, 0);
        check("getpeername rc", r, 0);
        check("getpeername family", pn.family, AF_INET);
        check("getpeername port", (int)pn.port, (int)htons16(port));
        check("getpeername ip", (int)pn.addr, 0x0202000A);
    } else {
        check("SO_ERROR == ECONNREFUSED(111)", err, 111);
    }
    /* SO_ERROR 读取后清零 */
    err = -1; elen = 4;
    sc6(SYS_GETSOCKOPT, fd, SOL_SOCKET, SO_ERROR, (long)&err, (long)&elen, 0);
    check("SO_ERROR cleared after read", err, 0);

    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    return expect_ok ? (fails ? -1 : 1) : (fails ? -1 : 1);
}

int main(void)
{
    puts("[NBCONN] nonblocking connect probe\n");
    int a = try_connect(18082, 1);
    if (a == 0) { puts("[NBCONN] RESULT: SKIP\n"); return 0; }
    int b = try_connect(1, 0);
    if (fails == 0 && a == 1 && b == 1) puts("[NBCONN] RESULT: PASS\n");
    else { puts("[NBCONN] RESULT: FAIL fails="); put_dec(fails); puts("\n"); }
    return fails ? 1 : 0;
}