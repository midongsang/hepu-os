/* 64 位双机线路线路探针：以太网上 IPv6 link-local NDP + UDPv6 + TCPv6。
 * 配对运行：A(mac 52:54:00:aa:bb:01) 跑 client，B(mac 52:54:00:aa:bb:02) 跑 server，
 * 两个 QEMU 用 -netdev socket 直连二层。地址只服务于该回归拓扑。 */
#include <stdint.h>
#define SYS_WRITE 10
#define SYS_CLOSE 11
#define SYS_EXIT 5
#define SYS_SOCKET 47
#define SYS_BIND 48
#define SYS_LISTEN 49
#define SYS_ACCEPT 50
#define SYS_CONNECT 51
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
static void mk_any(struct sockaddr_in6 *a, uint16_t port) {
    uint8_t *p = (uint8_t *)a;
    for (int i = 0; i < (int)sizeof(*a); i++) p[i] = 0;
    a->family = 10;
    a->port = htons16(port);
}
__attribute__((unused)) static void mk_peer(struct sockaddr_in6 *a, uint16_t port, uint8_t last) {
    mk_any(a, port);
    /* fe80::5054:ff:feaa:bb02 / :01 */
    a->addr[0] = 0xfe; a->addr[1] = 0x80;
    a->addr[8] = 0x50; a->addr[9] = 0x54; a->addr[10] = 0x00; a->addr[11] = 0xff;
    a->addr[12] = 0xfe; a->addr[13] = 0xaa; a->addr[14] = 0xbb; a->addr[15] = last;
}
static int send_all(int s, const char *b, int n) { return (int)sc6(SYS_SENDTO, s, (long)b, n, 0, 0, 0); }
static int wait_n(int s, char *b, int cap) {
    uint8_t from[28]; int fl = (int)sizeof(from);
    for (int tries = 0; tries < 3; tries++) {
        int n = (int)sc6(SYS_RECVFROM, s, (long)b, cap, 0, (long)from, (long)&fl);
        if (n > 0) return n;
    }
    return -1;
}
int main(void) {
#ifdef ROLE_SERVER
    char buf[64];
    struct sockaddr_in6 a, from;
    int ulen = (int)sizeof(from);
    int u = (int)sc6(SYS_SOCKET, 10, 2, 0, 0, 0, 0);
    mk_any(&a, 19000);
    if (u < 0 || sc6(SYS_BIND, u, (long)&a, 28, 0, 0, 0) != 0) { puts("WIRE6_SRV: udp bind FAIL\n"); return 1; }
    puts("WIRE6_SRV: udp listening\n");
    int n = (int)sc6(SYS_RECVFROM, u, (long)buf, sizeof(buf), 0, (long)&from, (long)&ulen);
    if (n != 5 || buf[0] != 'H' || buf[4] != '6') { puts("WIRE6_SRV: udp recv FAIL\n"); return 1; }
    if (sc6(SYS_SENDTO, u, (long)"OKUDP", 5, 0, (long)&from, ulen) != 5) { puts("WIRE6_SRV: udp echo FAIL\n"); return 1; }
    sc6(SYS_CLOSE, u, 0, 0, 0, 0, 0);
    puts("WIRE6_SRV: UDPv6 wire PASS\n");

    int l = (int)sc6(SYS_SOCKET, 10, 1, 0, 0, 0, 0);
    mk_any(&a, 19001);
    if (l < 0 || sc6(SYS_BIND, l, (long)&a, 28, 0, 0, 0) != 0 ||
        sc6(SYS_LISTEN, l, 4, 0, 0, 0, 0) != 0) { puts("WIRE6_SRV: tcp listen FAIL\n"); return 1; }
    puts("WIRE6_SRV: tcp listening\n");
    ulen = 28;
    int c = (int)sc6(SYS_ACCEPT, l, (long)&from, (long)&ulen, 0, 0, 0);
    if (c < 0) { puts("WIRE6_SRV: tcp accept FAIL\n"); return 1; }
    n = wait_n(c, buf, sizeof(buf));
    if (n != 4 || buf[0] != 'H' || buf[1] != 'E' || buf[2] != 'P' || buf[3] != 'U') { puts("WIRE6_SRV: tcp recv FAIL\n"); return 1; }
    if (send_all(c, "OKTCP", 5) != 5) { puts("WIRE6_SRV: tcp echo FAIL\n"); return 1; }
    sc6(SYS_CLOSE, c, 0, 0, 0, 0, 0);
    sc6(SYS_CLOSE, l, 0, 0, 0, 0, 0);
    puts("WIRE6_SRV: TCPv6 wire PASS\n");
    puts("WIRE6_SRV: ALL PASS\n");
    return 0;
#else
    char buf[64];
    struct sockaddr_in6 any, peer, from;
    int fl = (int)sizeof(from);
    int u = (int)sc6(SYS_SOCKET, 10, 2, 0, 0, 0, 0);
    mk_any(&any, 19002);
    if (u < 0 || sc6(SYS_BIND, u, (long)&any, 28, 0, 0, 0) != 0) { puts("WIRE6_CLI: udp bind FAIL\n"); return 1; }
    mk_peer(&peer, 19000, 2);
    if (sc6(SYS_SENDTO, u, (long)"HEPU6", 5, 0, (long)&peer, 28) != 5) { puts("WIRE6_CLI: udp sendto FAIL\n"); return 1; }
    int n = (int)sc6(SYS_RECVFROM, u, (long)buf, sizeof(buf), 0, (long)&from, (long)&fl);
    if (n != 5 || buf[0] != 'O' || buf[4] != 'P') { puts("WIRE6_CLI: udp reply FAIL\n"); return 1; }
    if (from.family != 10 || from.port != htons16(19000)) { puts("WIRE6_CLI: udp src FAIL\n"); return 1; }
    sc6(SYS_CLOSE, u, 0, 0, 0, 0, 0);
    puts("WIRE6_CLI: UDPv6 wire PASS\n");

    int t = (int)sc6(SYS_SOCKET, 10, 1, 0, 0, 0, 0);
    mk_peer(&peer, 19001, 2);
    if (t < 0 || sc6(SYS_CONNECT, t, (long)&peer, 28, 0, 0, 0) != 0) { puts("WIRE6_CLI: tcp connect FAIL\n"); return 1; }
    if (send_all(t, "HEPU", 4) != 4) { puts("WIRE6_CLI: tcp send FAIL\n"); return 1; }
    n = wait_n(t, buf, sizeof(buf));
    if (n != 5 || buf[0] != 'O' || buf[4] != 'P') { puts("WIRE6_CLI: tcp reply FAIL\n"); return 1; }
    sc6(SYS_CLOSE, t, 0, 0, 0, 0, 0);
    puts("WIRE6_CLI: TCPv6 wire PASS\n");
    puts("WIRE6_CLI: ALL PASS\n");
    return 0;
#endif
}
