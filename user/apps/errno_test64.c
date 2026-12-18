/* P0-4 socket 错误码映射探针（原生 syscall，无 libc）
 *
 * 目标：socket 失败路径返回 Linux errno 语义，而不是内部 -1/EINVAL 混用。
 * 覆盖：EAFNOSUPPORT/EPROTONOSUPPORT/EFAULT/EOPNOTSUPP/ENOTCONN/EPIPE/
 * EADDRINUSE/EBADF/EINVAL 以及已连接 loopback 上的正常 shutdown。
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
#define SYS_GETSOCKNAME 140
#define SYS_GETPEERNAME 141
#define SYS_SENDTO 143
#define SYS_RECVFROM 144
#define SYS_SHUTDOWN 145

#define AF_INET 2
#define AF_INET6 10
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#define MSG_DONTWAIT 0x40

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
    puts("[ERRNO] ");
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

int main(void)
{
    struct sockaddr_in16 sa, sa6;
    char buf[4] = { 'x', 0, 0, 0 };

    /* socket 创建失败：family/protocol */
    check("socket(bad domain) -> EAFNOSUPPORT",
          sc6(SYS_SOCKET, 9999, SOCK_STREAM, 0, 0, 0, 0), -97);
    check("socket(bad protocol) -> EPROTONOSUPPORT",
          sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 999, 0, 0, 0), -93);
    check("socket(TCP type, UDP proto) -> EPROTONOSUPPORT",
          sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 17, 0, 0, 0), -93);
    check("socket(UDP type, TCP proto) -> EPROTONOSUPPORT",
          sc6(SYS_SOCKET, AF_INET, SOCK_DGRAM, 6, 0, 0, 0), -93);

    int s = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    check("socket(TCP)", s >= 256 ? 1 : s, 1);

    /* 无效用户指针 -> EFAULT */
    check("connect(NULL, 16) -> EFAULT",
          sc6(SYS_CONNECT, s, 0, 16, 0, 0, 0), -14);
    check("bind(NULL, 16) -> EFAULT",
          sc6(SYS_BIND, s, 0, 16, 0, 0, 0), -14);

    /* 地址家族不匹配 -> EAFNOSUPPORT */
    for (int i = 0; i < 8; i++) sa6.zero[i] = 0;
    sa6.family = AF_INET6; sa6.port = 0; sa6.addr = 0;
    check("connect(AF_INET6 addr on AF_INET) -> EAFNOSUPPORT",
          sc6(SYS_CONNECT, s, (long)&sa6, 16, 0, 0, 0), -97);
    check("bind(AF_INET6 addr on AF_INET) -> EAFNOSUPPORT",
          sc6(SYS_BIND, s, (long)&sa6, 16, 0, 0, 0), -97);

    /* 未连接 TCP socket 的诊断错误码 */
    int len = 16;
    check("getsockname(NULL addr) -> EFAULT",
          sc6(SYS_GETSOCKNAME, s, 0, (long)&len, 0, 0, 0), -14);
    check("getsockname(NULL addrlen) -> EFAULT",
          sc6(SYS_GETSOCKNAME, s, (long)&sa, 0, 0, 0, 0), -14);
    check("shutdown(unconnected TCP) -> ENOTCONN",
          sc6(SYS_SHUTDOWN, s, SHUT_RDWR, 0, 0, 0, 0), -107);
    check("recv(unconnected TCP) -> ENOTCONN",
          sc6(SYS_RECVFROM, s, (long)buf, 1, MSG_DONTWAIT, 0, 0), -107);
    check("send(unconnected TCP) -> ENOTCONN",
          sc6(SYS_SENDTO, s, (long)buf, 1, 0, 0, 0), -107);

    /* 对 UDP 调 listen -> EOPNOTSUPP */
    int udp = (int)sc6(SYS_SOCKET, AF_INET, SOCK_DGRAM, 0, 0, 0, 0);
    check("socket(UDP)", udp >= 256 ? 1 : udp, 1);
    check("listen(UDP) -> EOPNOTSUPP",
          sc6(SYS_LISTEN, udp, 1, 0, 0, 0, 0), -95);
    check("send(unconnected UDP) -> EDESTADDRREQ",
          sc6(SYS_SENDTO, udp, (long)buf, 1, 0, 0, 0), -89);

    /* 地址占用 -> EADDRINUSE */
    int s1 = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    int s2 = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    init_loop(&sa, 18084);
    check("bind first", sc6(SYS_BIND, s1, (long)&sa, 16, 0, 0, 0), 0);
    check("bind duplicate port -> EADDRINUSE",
          sc6(SYS_BIND, s2, (long)&sa, 16, 0, 0, 0), -98);

    /* 坏 fd -> EBADF */
    check("connect(-1) -> EBADF", sc6(SYS_CONNECT, -1, (long)&sa, 16, 0, 0, 0), -9);
    check("getsockname(-1) -> EBADF",
          sc6(SYS_GETSOCKNAME, -1, (long)&sa, (long)&len, 0, 0, 0), -9);
    check("listen(-1) -> EBADF", sc6(SYS_LISTEN, -1, 1, 0, 0, 0, 0), -9);
    check("shutdown(-1) -> EBADF",
          sc6(SYS_SHUTDOWN, -1, SHUT_WR, 0, 0, 0, 0), -9);

    /* 已连接 loopback socket：正常路径仍正确，坏指针/半关闭给 Linux errno */
    int lsfd = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    init_loop(&sa, 18085);
    check("bind loopback", sc6(SYS_BIND, lsfd, (long)&sa, 16, 0, 0, 0), 0);
    check("listen loopback", sc6(SYS_LISTEN, lsfd, 4, 0, 0, 0, 0), 0);
    int cli = (int)sc6(SYS_SOCKET, AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    check("connect loopback", sc6(SYS_CONNECT, cli, (long)&sa, 16, 0, 0, 0), 0);
    len = 16;
    int acc = (int)sc6(SYS_ACCEPT, lsfd, 0, 0, 0, 0, 0);
    check("accept loopback", acc >= 256 ? 1 : acc, 1);
    (void)len;
    len = 16;
    check("getpeername(NULL addr) -> EFAULT",
          sc6(SYS_GETPEERNAME, cli, 0, (long)&len, 0, 0, 0), -14);
    check("getpeername(NULL addrlen) -> EFAULT",
          sc6(SYS_GETPEERNAME, cli, (long)&sa, 0, 0, 0, 0), -14);
    check("shutdown(bad how) -> EINVAL",
          sc6(SYS_SHUTDOWN, cli, 9, 0, 0, 0, 0), -22);
    check("send(cli,'x')", sc6(SYS_SENDTO, cli, (long)buf, 1, 0, 0, 0), 1);
    check("recv(NULL buf) -> EFAULT",
          sc6(SYS_RECVFROM, acc, 0, 1, MSG_DONTWAIT, 0, 0), -14);
    check("shutdown(acc, SHUT_RD)", sc6(SYS_SHUTDOWN, acc, SHUT_RD, 0, 0, 0, 0), 0);
    check("send to SHUT_RD peer -> EPIPE",
          sc6(SYS_SENDTO, cli, (long)buf, 1, 0, 0, 0), -32);
    check("shutdown(cli, SHUT_WR)", sc6(SYS_SHUTDOWN, cli, SHUT_WR, 0, 0, 0, 0), 0);

    sc6(SYS_CLOSE, acc, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, cli, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, lsfd, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, s1, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, s2, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, udp, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, s, 0, 0, 0, 0, 0);

    if (fails == 0) puts("[ERRNO] RESULT: PASS\n");
    else { puts("[ERRNO] RESULT: FAIL fails="); put_dec(fails); puts("\n"); }
    return fails ? 1 : 0;
}
