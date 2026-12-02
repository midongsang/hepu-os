/* SYS-01 64 位 socket loopback 验收探针
 *
 * 覆盖：socket/bind/listen/getsockname/connect/accept/sendto/recvfrom/
 *       socketpair/close。只测试本机 loopback，不依赖 e1000 或外部网络。
 */
#include <stdint.h>

#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_EXIT  5
#define SYS_SOCKET 47
#define SYS_BIND 48
#define SYS_LISTEN 49
#define SYS_ACCEPT 50
#define SYS_CONNECT 51
#define SYS_GETSOCKNAME 140
#define SYS_SOCKETPAIR 135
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

static uint16_t htons16(uint16_t v)
{
    return (uint16_t)((v << 8) | (v >> 8));
}

int main(void)
{
    struct sockaddr_in16 addr;
    struct sockaddr_in16 got;
    struct sockaddr_in16 peer;
    int alen;
    int plen;
    int srv, cli, acc;
    int fds[2];
    char tx[8];
    char rx[8];
    int n;

    /* 1) socketpair：双向 loopback */
    fds[0] = fds[1] = -1;
    if (sc6(SYS_SOCKETPAIR, 1, 1, 0, (long)fds, 0, 0) != 0 ||
        fds[0] < 0 || fds[1] < 0) {
        puts("SOCK64: socketpair FAIL\n");
        return 1;
    }
    tx[0] = 'a'; tx[1] = 'b'; tx[2] = 'c'; tx[3] = 0;
    if (sc6(SYS_SENDTO, fds[0], (long)tx, 3, 0, 0, 0) != 3) {
        puts("SOCK64: socketpair send FAIL\n");
        return 1;
    }
    n = (int)sc6(SYS_RECVFROM, fds[1], (long)rx, 3, 0, 0, 0);
    if (n != 3 || rx[0] != 'a' || rx[1] != 'b' || rx[2] != 'c') {
        puts("SOCK64: socketpair recv FAIL\n");
        return 1;
    }
    sc6(SYS_CLOSE, fds[0], 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, fds[1], 0, 0, 0, 0, 0);
    puts("SOCK64: socketpair PASS\n");

    /* 2) TCP listener：bind/listen/getsockname */
    srv = (int)sc6(SYS_SOCKET, 2, 1, 0, 0, 0, 0);
    if (srv < 0) {
        puts("SOCK64: socket FAIL\n");
        return 1;
    }
    addr.family = 2;
    addr.port = htons16(18080);
    addr.addr = 0x0100007F;  /* 127.0.0.1，网络字节序 */
    for (int i = 0; i < 8; i++) addr.zero[i] = 0;

    if (sc6(SYS_BIND, srv, (long)&addr, 16, 0, 0, 0) != 0) {
        puts("SOCK64: bind FAIL\n");
        return 1;
    }
    if (sc6(SYS_LISTEN, srv, 4, 0, 0, 0, 0) != 0) {
        puts("SOCK64: listen FAIL\n");
        return 1;
    }
    alen = 16;
    got.family = 0; got.port = 0; got.addr = 0;
    if (sc6(SYS_GETSOCKNAME, srv, (long)&got, (long)&alen, 0, 0, 0) != 0 ||
        got.family != 2 || got.port != htons16(18080) || alen != 16) {
        puts("SOCK64: getsockname FAIL\n");
        return 1;
    }
    puts("SOCK64: bind/listen/getsockname PASS\n");

    /* 3) connect/accept：本地监听队列 */
    cli = (int)sc6(SYS_SOCKET, 2, 1, 0, 0, 0, 0);
    if (cli < 0) {
        puts("SOCK64: client socket FAIL\n");
        return 1;
    }
    if (sc6(SYS_CONNECT, cli, (long)&addr, 16, 0, 0, 0) != 0) {
        puts("SOCK64: connect FAIL\n");
        return 1;
    }
    plen = 16;
    peer.family = 0; peer.port = 0; peer.addr = 0;
    acc = (int)sc6(SYS_ACCEPT, srv, (long)&peer, (long)&plen, 0, 0, 0);
    if (acc < 0 || plen != 16 || peer.family != 2) {
        puts("SOCK64: accept FAIL\n");
        return 1;
    }
    puts("SOCK64: connect/accept PASS\n");

    /* 4) 双向 TCP echo：client -> server -> client */
    tx[0] = 'p'; tx[1] = 'i'; tx[2] = 'n'; tx[3] = 'g';
    if (sc6(SYS_SENDTO, cli, (long)tx, 4, 0, 0, 0) != 4) {
        puts("SOCK64: client send FAIL\n");
        return 1;
    }
    n = (int)sc6(SYS_RECVFROM, acc, (long)rx, 4, 0, 0, 0);
    if (n != 4 || rx[0] != 'p' || rx[1] != 'i' || rx[2] != 'n' || rx[3] != 'g') {
        puts("SOCK64: server recv FAIL\n");
        return 1;
    }
    tx[0] = 'p'; tx[1] = 'o'; tx[2] = 'n'; tx[3] = 'g';
    if (sc6(SYS_SENDTO, acc, (long)tx, 4, 0, 0, 0) != 4) {
        puts("SOCK64: server send FAIL\n");
        return 1;
    }
    n = (int)sc6(SYS_RECVFROM, cli, (long)rx, 4, 0, 0, 0);
    if (n != 4 || rx[0] != 'p' || rx[1] != 'o' || rx[2] != 'n' || rx[3] != 'g') {
        puts("SOCK64: client recv FAIL\n");
        return 1;
    }
    puts("SOCK64: echo PASS\n");

    sc6(SYS_CLOSE, acc, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, cli, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, srv, 0, 0, 0, 0, 0);
    puts("SYS-01: PASS\n");
    return 0;
}
