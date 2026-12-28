/* ============================================================================
 * 赫普OS 64位 - 网络协议栈主入口
 * 负责数据包接收分发和协议栈初始化
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

/* 以太网类型 */
#define ETH_TYPE_IP   0x0800
#define ETH_TYPE_ARP  0x0806
#define ETH_TYPE_IPV6 0x86DD

/* 以太网头 */
typedef struct {
    uint8_t  dst_mac[6];
    uint8_t  src_mac[6];
    uint16_t type;
} __attribute__((packed)) eth_header_t;

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);
extern int eth64_recv(uint8_t *buffer, uint32_t max_length);
extern void arp64_handle(const uint8_t *packet, int length);
extern void ip64_handle(const uint8_t *frame, int length);
/* poll 在文件内先被连接流程调用、后定义, 前置原型消除隐式声明 */
extern void net64_poll(void);

/* 协议栈初始化 */
extern void eth64_init(void);
extern void arp64_init(void);
extern void ip64_init(void);
extern void icmp64_init(void);
extern void udp64_init(void);
extern void tcp64_init(void);
extern void udp6_init(void);
extern int ipv6_init(void);
extern void ipv6_handle(const uint8_t *frame, int length);

static uint16_t ntohs16(uint16_t v) { return (v >> 8) | (v << 8); }

static int net_initialized = 0;
static uint64_t net_rx_packets = 0;
static uint64_t net_tx_packets = 0;

/* 主机序 IP → "a.b.c.d" */
static void net_format_ip(uint32_t ip, char *out)
{
    uint32_t ip_net = ((ip & 0xFF) << 24) | ((ip & 0xFF00) << 8) |
                      ((ip & 0xFF0000) >> 8) | ((ip & 0xFF000000) >> 24);
    uint8_t *b = (uint8_t *)&ip_net;
    int pos = 0;
    for (int j = 0; j < 4; j++) {
        if (b[j] >= 100) out[pos++] = '0' + b[j] / 100;
        if (b[j] >= 10)  out[pos++] = '0' + (b[j] / 10) % 10;
        out[pos++] = '0' + b[j] % 10;
        if (j < 3) out[pos++] = '.';
    }
    out[pos] = 0;
}

/* 入网后一次性探测：默认只发送非阻塞 ICMP echo 网关（失败也不等待）。
 * OPEN-NET-PROBE-01：原先固定连 QEMU slirp 宿主 10.0.2.2:8081 并忙等最多 3 秒
 * 的 TCP 取证已移入显式开发编译开关 HEPU_NET_DEBUG_PROBE（默认未定义），
 * 不再阻塞 DHCP BOUND 后的首次轮询路径。 */
void net64_postup_probe(void)
{
    static int ran = 0;
    if (ran) return;

    extern int dhcp64_is_bound(void);
    if (!dhcp64_is_bound()) return;
    ran = 1;

    extern uint32_t eth64_get_gateway(void);
    extern int icmp64_ping(uint32_t dst_ip);

    char buf[16];
    uint32_t gw = eth64_get_gateway();
    if (gw != 0) {
        net_format_ip(gw, buf);
        vga_puts("[NET64] Probe: ICMP echo to gateway ");
        vga_puts(buf);
        vga_puts("\n");
        icmp64_ping(gw);
    }

#ifdef HEPU_NET_DEBUG_PROBE
    /* 仅开发取证构建：连 slirp 宿主 10.0.2.2:8081 并忙等最多 3 秒。 */
    {
        extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
        extern int tcp64_get_state(int sock);
        extern int tcp64_close(int sock);
        extern uint64_t rtc64_get_timestamp(void);
        vga_puts("[NET64] Probe: TCP connect to 10.0.2.2:8081\n");
        int sock = tcp64_connect(0x0A000202u, 8081, 20000);
        vga_puts("[NET64] Probe: TCP connect sock=");
        vga_put_hex((uint64_t)sock);
        vga_puts("\n");
        if (sock >= 0) {
            uint64_t t0 = rtc64_get_timestamp();
            while (rtc64_get_timestamp() - t0 < 3) {
                net64_poll();
                if (tcp64_get_state(sock) == 4 /* TCP_ESTABLISHED */) break;
                for (volatile int d = 0; d < 100000; d++);
            }
            int st = tcp64_get_state(sock);
            vga_puts("[NET64] Probe: TCP state=");
            vga_put_hex((uint64_t)st);
            vga_puts("\n");
            /* 取证结束即关闭，避免占用有限的 TCP 连接槽位 */
            tcp64_close(sock);
        }
    }
#endif
}

/* 初始化整个网络协议栈 */
void net64_init(void)
{
    vga_puts("[NET64] Initializing network stack...\n");

    eth64_init();
    arp64_init();
    ip64_init();
    icmp64_init();
    udp64_init();
    tcp64_init();
    { extern void dns64_init(void); dns64_init(); }
    udp6_init();
    ipv6_init();

    net_initialized = 1;
    vga_puts("[OK] Network stack initialized (ETH/ARP/IP/IPv6/ICMP/ICMPv6/UDP/TCP)\n");
}

/* 网络轮询（处理接收数据包） */
void net64_poll(void)
{
    if (!net_initialized) return;
    {
        static uint64_t dbg_last_ms = 0; static uint32_t dbg_calls = 0;
        extern uint64_t pit64_get_ms(void); extern int vga_printf(const char *, ...);
        uint64_t dn = pit64_get_ms(); dbg_calls++;
        if (dn - dbg_last_ms >= 2000ULL) {
            dbg_last_ms = dn;
            if (0) vga_printf("[NETDBG] poll t=%u calls=%u rxpkts=%u\n", (unsigned)dn, (unsigned)dbg_calls, (unsigned)net_rx_packets);
        }
    }

    /* 进程上下文兜底驱动一次 TCP/IPv6 定时器（PIT/APIC 定时中断在 TCG
     * 或纯 APIC 模式下可能不投递，不能只靠中断推进 DAD/前缀寿命/RTO），
     * 再排空出站队列，再收一帧。 */
    { extern void net64_tcp_timer(void); net64_tcp_timer(); }
    {
        static uint64_t last_ipv6_ms = 0;
        extern uint64_t pit64_get_ms(void);
        uint64_t now = pit64_get_ms();
        if (last_ipv6_ms == 0 || now - last_ipv6_ms >= 50ULL) {
            last_ipv6_ms = now ? now : 1;
            extern void ipv6_timer(void);
            ipv6_timer();
        }
    }
    { extern void tcp64_tx_drain(void); tcp64_tx_drain(); }

    uint8_t buffer[1514];
    int len = eth64_recv(buffer, sizeof(buffer));

    if (len <= 0) return;

    net_rx_packets++;

    if (len < 14) return;

    eth_header_t *eth = (eth_header_t *)buffer;
    uint16_t type = ntohs16(eth->type);

    switch (type) {
        case ETH_TYPE_ARP:
            arp64_handle(buffer + 14, len - 14);
            break;
        case ETH_TYPE_IP:
            ip64_handle(buffer, len);
            break;
        case ETH_TYPE_IPV6:
            ipv6_handle(buffer, len);
            break;
    }
    /* P0-3：TCP 在锁内只入队，出站段统一在进程上下文由网络泵排空 */
    {
        extern void tcp64_tx_drain(void);
        tcp64_tx_drain();
    }
}

/* 获取网络字节统计 (供任务管理器网速显示) */
void net64_get_bytes(uint64_t *rx, uint64_t *tx)
{
    extern int eth64_get_bytes(uint64_t *r, uint64_t *t);
    if (eth64_get_bytes(rx, tx) != 0) {
        if (rx) *rx = 0;
        if (tx) *tx = 0;
    }
}

/* 获取网络统计 */
void net64_get_stats(uint64_t *rx, uint64_t *tx)
{
    if (rx) *rx = net_rx_packets;
    if (tx) *tx = net_tx_packets;
}
