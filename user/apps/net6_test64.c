/* 64 位 AF_INET6 / IPv6 loopback 验收探针：UDPv6 与 TCPv6(::1 本地队列) */
#include <stdint.h>
#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_EXIT 5
#define SYS_SOCKET 47
#define SYS_BIND 48
#define SYS_LISTEN 49
#define SYS_ACCEPT 50
#define SYS_CONNECT 51
#define SYS_GETSOCKNAME 140
#define SYS_SENDTO 143
#define SYS_RECVFROM 144
int main(void);
__attribute__((naked, used)) void _start(void) {
    __asm__ volatile("andq $-16, %rsp\n call main\n movl %eax, %edi\n movl $5, %eax\n syscall\n");
}
struct sockaddr_in6 {
    uint16_t family;
    uint16_t port;
    uint32_t flowinfo;
    uint8_t addr[16];
    uint32_t scope;
};
static long sc6(long nr, long a1, long a2, long a3, long a4, long a5, long a6) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3),
                     "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return ret;
}
static void puts(const char *s) { int n = 0; while (s[n]) n++; sc6(SYS_WRITE, 1, (long)s, n, 0, 0, 0); }
static uint16_t htons16(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }
static void mk_loopback(struct sockaddr_in6 *a, uint16_t port) {
    uint8_t *p = (uint8_t *)a;
    for (int i = 0; i < (int)sizeof(*a); i++) p[i] = 0;
    a->family = 10;
    a->port = htons16(port);
    a->addr[15] = 1;
}
static int is_loopback(const uint8_t *a) {
    for (int i = 0; i < 15; i++) if (a[i]) return 0;
    return a[15] == 1;
}
int main(void) {
    char tx[8], rx[16];
    struct sockaddr_in6 a, b, got, from;
    int len;
    /* 1) UDPv6 ::1 收发自环 */
    int s1 = (int)sc6(SYS_SOCKET, 10, 2, 0, 0, 0, 0);
    int s2 = (int)sc6(SYS_SOCKET, 10, 2, 0, 0, 0, 0);
    if (s1 < 0 || s2 < 0) { puts("NET6: socket dgram FAIL\n"); return 1; }
    mk_loopback(&a, 18181); mk_loopback(&b, 18182);
    if (sc6(SYS_BIND, s1, (long)&a, 28, 0, 0, 0) != 0 ||
        sc6(SYS_BIND, s2, (long)&b, 28, 0, 0, 0) != 0) { puts("NET6: udp bind FAIL\n"); return 1; }
    tx[0]='h'; tx[1]='6'; tx[2]='!';
    if (sc6(SYS_SENDTO, s1, (long)tx, 3, 0, (long)&b, 28) != 3) { puts("NET6: udp sendto FAIL\n"); return 1; }
    len = 28;
    int n = (int)sc6(SYS_RECVFROM, s2, (long)rx, 16, 0, (long)&from, (long)&len);
    if (n != 3 || rx[0] != 'h' || rx[1] != '6' || rx[2] != '!' ||
        from.family != 10 || from.port != htons16(18181) || !is_loopback(from.addr)) {
        puts("NET6: udp recvfrom FAIL\n"); return 1;
    }
    puts("NET6: UDPv6 loopback PASS\n");
    sc6(SYS_CLOSE, s1, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, s2, 0, 0, 0, 0, 0);

    /* 2) TCPv6 ::1 listener/connect/accept/echo */
    int srv = (int)sc6(SYS_SOCKET, 10, 1, 0, 0, 0, 0);
    if (srv < 0) { puts("NET6: tcp socket FAIL\n"); return 1; }
    mk_loopback(&a, 18183);
    if (sc6(SYS_BIND, srv, (long)&a, 28, 0, 0, 0) != 0) { puts("NET6: tcp bind FAIL\n"); return 1; }
    if (sc6(SYS_LISTEN, srv, 4, 0, 0, 0, 0) != 0) { puts("NET6: tcp listen FAIL\n"); return 1; }
    len = 28;
    if (sc6(SYS_GETSOCKNAME, srv, (long)&got, (long)&len, 0, 0, 0) != 0 ||
        got.family != 10 || got.port != htons16(18183) || len != 28) {
        puts("NET6: getsockname FAIL\n"); return 1;
    }
    int cli = (int)sc6(SYS_SOCKET, 10, 1, 0, 0, 0, 0);
    if (cli < 0 || sc6(SYS_CONNECT, cli, (long)&a, 28, 0, 0, 0) != 0) {
        puts("NET6: tcp connect FAIL\n"); return 1;
    }
    len = 28;
    int acc = (int)sc6(SYS_ACCEPT, srv, (long)&from, (long)&len, 0, 0, 0);
    if (acc < 0 || len != 28 || from.family != 10) { puts("NET6: tcp accept FAIL\n"); return 1; }
    tx[0]='v'; tx[1]='6'; tx[2]='t'; tx[3]='c'; tx[4]='p';
    if (sc6(SYS_SENDTO, cli, (long)tx, 5, 0, 0, 0) != 5) { puts("NET6: cli send FAIL\n"); return 1; }
    n = (int)sc6(SYS_RECVFROM, acc, (long)rx, 16, 0, 0, 0);
    if (n != 5 || rx[0] != 'v' || rx[4] != 'p') { puts("NET6: srv recv FAIL\n"); return 1; }
    tx[0]='o'; tx[1]='k';
    if (sc6(SYS_SENDTO, acc, (long)tx, 2, 0, 0, 0) != 2) { puts("NET6: srv send FAIL\n"); return 1; }
    n = (int)sc6(SYS_RECVFROM, cli, (long)rx, 16, 0, 0, 0);
    if (n != 2 || rx[0] != 'o' || rx[1] != 'k') { puts("NET6: cli recv FAIL\n"); return 1; }
    puts("NET6: TCPv6 loopback PASS\n");
    sc6(SYS_CLOSE, acc, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, cli, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, srv, 0, 0, 0, 0, 0);
    puts("NET6: PASS\n");
    return 0;
}
