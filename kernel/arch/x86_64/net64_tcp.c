/* ============================================================================
 * 赫普OS 64位 - TCP（RFC 793/1122/6298 核心子集）
 * 三次握手、真实监听/accept、发送缓冲+累计 ACK、单段/快速重传、
 * 乱序重组、窗口通告、半关闭、FIN 状态机、TIME_WAIT、ICMP 错误。
 * ========================================================================== */

#include <stdint.h>
#include "spinlock.h"
#include <stddef.h>

#define TCP_MAX_CONNECTIONS 64
#define TCP_RX_BUF_SIZE (256 * 1024)
#define TCP_TX_BUF_SIZE (32 * 1024)
#define TCP_OOO_SLOTS 4
#define TCP_MSS_DEFAULT 1460
#define TCP_MSS_MIN 536
#define TCP_RCV_WSCALE 2
#define TCP_RTO_INIT_MS 1000
#define TCP_RTO_MIN_MS 200
#define TCP_RTO_MAX_MS 30000
#define TCP_DELAYED_ACK_MS 40
#define TCP_TXQ_SLOTS 32
#define TCP_MAX_RETRIES 8
#define TCP_TIME_WAIT_MS 4000
#define TCP_CWND_INIT 10
#define TCP_SSTHRESH_INIT 65535

#define TCP_CLOSED      0
#define TCP_LISTEN      1
#define TCP_SYN_SENT    2
#define TCP_SYN_RCVD    3
#define TCP_ESTABLISHED 4
#define TCP_FIN_WAIT1   5
#define TCP_FIN_WAIT2   6
#define TCP_CLOSE_WAIT  7
#define TCP_LAST_ACK    8
#define TCP_TIME_WAIT   9
#define TCP_CLOSING     10

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10
#define TCP_URG 0x20

#define TCP_EAGAIN 11
#define TCP_ECONNRESET 104
#define TCP_ECONNREFUSED 111
#define TCP_ETIMEDOUT 110
#define TCP_ENETUNREACH 101
#define TCP_EHOSTUNREACH 113

#define MSG_PEEK 0x02
#define MSG_DONTWAIT 0x40
#define MSG_WAITALL 0x100

typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t  data_offset;
    uint8_t  flags;
    uint16_t window;
    uint16_t checksum;
    uint16_t urgent_ptr;
} __attribute__((packed)) tcp_header_t;

typedef struct {
    int used;
    uint32_t seq;
    int len;
    uint8_t data[TCP_MSS_DEFAULT];
} tcp_ooo_t;

typedef struct {
    uint8_t rx[TCP_RX_BUF_SIZE];
    uint8_t tx[TCP_TX_BUF_SIZE];
    tcp_ooo_t ooo[TCP_OOO_SLOTS];
} tcp_mem_t;

typedef struct {
    int used;
    int state;
    uint32_t remote_ip;
    int is_v6;
    uint8_t remote_ip6[16];
    uint8_t local_ip6[16];
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t isn;              /* 本端初始序列号（SYN 的 seq） */
    uint32_t snd_una;          /* 最早未确认字节序号 */
    uint32_t rcv_nxt;          /* 期望收到的下一字节序号 */
    int is_listener;
    int parent;                /* 子连接所属的监听槽 */
    int accept_pending;        /* 已完成握手，等待 accept */
    int app_closed;
    int rx_shutdown;
    int fin_pending;
    int fin_sent;
    int fin_acked;
    uint32_t fin_seq;
    uint64_t fin_sent_ms;
    int fin_retries;
    int rx_eof;
    int fin_seen;              /* 乱序 FIN：数据补齐后再消费 */
    uint32_t fin_recv_seq;
    tcp_mem_t *mem;
    int rx_len;
    int rx_read;
    uint8_t rcv_wscale;
    uint8_t peer_wscale;
    int peer_ws_ok;
    int peer_mss;
    int tx_len;                /* [snd_una, snd_una+tx_len) 在 tx 缓冲中 */
    int tx_sent;               /* 已发出但未确认的字节数（<=tx_len） */
    uint32_t snd_wnd;          /* 对端最近通告的接收窗口（字节） */
    int cwnd;                  /* 拥塞窗口（MSS 段数） */
    int ssthresh;
    int dup_acks;
    int rto_ms;
    int retries;
    int rtt_est;               /* SRTT (ms，RFC 6298) */
    int rttvar_ms;             /* RTTVAR (ms) */
    int rtt_active;            /* 有进行中的 RTT 采样 */
    uint32_t rtt_seq;          /* 采样段末尾序号 */
    uint64_t rtt_start_ms;
    int in_fast_recovery;
    uint32_t recover_seq;
    int cwnd_acc;
    uint32_t snd_wl1;          /* 最近更新发送窗口的段 seq/ack */
    uint32_t snd_wl2;
    int ack_pending;           /* 延迟 ACK 待发 */
    uint64_t ack_deadline_ms;
    int nodelay;               /* TCP_NODELAY */
    int syn_retransmitted;
    uint64_t unacked_since_ms;
    uint64_t syn_sent_ms;
    uint64_t last_send_ms;
    uint64_t time_wait_ms;
    int err;                   /* 正 errno，等待上层读取 */
    int ooo_count;
} tcp_connection_t;

static tcp_connection_t tcp_conns[TCP_MAX_CONNECTIONS];
static int tcp_initialized = 0;
static uint32_t tcp_isn = 0x12345678;
static spinlock_t g_tcp_lock;
static spinlock_t g_tcp_txq_lock;
static int g_tcp_txq_head, g_tcp_txq_tail, g_tcp_txq_count;
static volatile int g_tcp_txq_draining;

extern void vga_puts(const char *s);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);
extern int ip64_send(uint32_t dst_ip, uint8_t protocol, const uint8_t *data, int data_len);
extern uint32_t eth64_get_ip(void);
extern int ipv6_send_ex(const uint8_t *src, const uint8_t *dst, uint8_t next_hdr,
                        const uint8_t *payload, int payload_len, uint8_t hop_limit);
extern uint32_t ipv6_pseudo_sum(const uint8_t *src, const uint8_t *dst,
                                uint8_t proto, uint32_t len);
extern uint16_t ipv6_checksum_finish(uint32_t sum);
extern void ipv6_get_linklocal(uint8_t out[16]);
extern int ipv6_get_global(uint8_t out[16]);
extern int ipv6_addr_is_loopback(const uint8_t *a);
extern int ipv6_addr_is_multicast(const uint8_t *a);
extern int ipv6_addr_is_linklocal(const uint8_t *a);
extern void net64_tcp_timer(void);
extern uint64_t pit64_get_ms(void);
extern void net64_poll(void);

static void tcp_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}
static void tcp_memset(void *dst, uint8_t v, int n) {
    uint8_t *d = (uint8_t*)dst;
    for (int i = 0; i < n; i++) d[i] = v;
}

static uint16_t htons16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t htonl32(uint32_t v) {
    return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) |
           ((v & 0xFF0000) >> 8) | ((v & 0xFF000000) >> 24);
}
static uint32_t ntohl32(uint32_t v) { return htonl32(v); }

static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip,
                              const uint8_t *tcp_data, int tcp_len)
{
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFF;
    sum += src_ip & 0xFFFF;
    sum += (dst_ip >> 16) & 0xFFFF;
    sum += dst_ip & 0xFFFF;
    sum += 6;
    sum += (uint32_t)tcp_len;
    for (int i = 0; i < tcp_len; i += 2) {
        uint16_t word = (uint16_t)tcp_data[i] << 8;
        if (i + 1 < tcp_len) word |= tcp_data[i + 1];
        sum += word;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum);
}

static uint16_t tcp_checksum6(const uint8_t *src6, const uint8_t *dst6,
                               const uint8_t *tcp_data, int tcp_len)
{
    uint32_t sum = ipv6_pseudo_sum(src6, dst6, 6, (uint32_t)tcp_len);
    for (int i = 0; i < tcp_len; i += 2) {
        uint16_t word = (uint16_t)tcp_data[i] << 8;
        if (i + 1 < tcp_len) word |= tcp_data[i + 1];
        sum += word;
    }
    return ipv6_checksum_finish(sum);
}

static int tcp6_addr_is_zero(const uint8_t *a) {
    for (int i = 0; i < 16; i++) if (a[i]) return 0;
    return 1;
}
static int tcp6_addr_eq(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static void tcp6_copy_addr(uint8_t *d, const uint8_t *s) {
    for (int i = 0; i < 16; i++) d[i] = s[i];
}

static void tcp_free_mem(tcp_connection_t *c)
{
    if (c->mem) { kfree(c->mem); c->mem = NULL; }
    c->rx_len = c->rx_read = 0;
    c->tx_len = c->tx_sent = 0;
    c->ooo_count = 0;
}

/* 释放槽位（适合强制回收/监听槽）；TIME_WAIT 等正常关闭由定时器回收。 */
static void tcp_drop_slot(tcp_connection_t *c)
{
    tcp_free_mem(c);
    c->used = 0;
    c->state = TCP_CLOSED;
    c->is_listener = 0;
    c->parent = -1;
    c->accept_pending = 0;
    c->app_closed = 0;
    c->err = 0;
    c->fin_sent = c->fin_acked = c->fin_pending = 0;
    c->rx_eof = c->fin_seen = 0;
}

void tcp64_init(void)
{
    spinlock_init(&g_tcp_lock);
    spinlock_init(&g_tcp_txq_lock);
    g_tcp_txq_head = g_tcp_txq_tail = g_tcp_txq_count = 0;
    g_tcp_txq_draining = 0;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_conns[i].used = 0;
        tcp_conns[i].state = TCP_CLOSED;
        tcp_conns[i].mem = NULL;
        tcp_conns[i].is_listener = 0;
    }
    tcp_initialized = 1;
    vga_puts("[TCP64] TCP initialized (14 states/listen/retrans/ooo)\n");
}

/* 分配新连接槽。优先空槽；不够时回收 TIME_WAIT/已关闭无错误槽。 */
static int tcp_alloc_slot(void)
{
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++)
        if (!tcp_conns[i].used) return i;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (tcp_conns[i].used &&
            (tcp_conns[i].state == TCP_TIME_WAIT ||
             (tcp_conns[i].state == TCP_CLOSED && !tcp_conns[i].is_listener))) {
            tcp_drop_slot(&tcp_conns[i]);
            return i;
        }
    }
    return -1;
}

/* ============================================================================
 * P0-3：TCP 出站段延迟队列。
 *
 * 旧实现允许在持有 g_tcp_lock（甚至 PIT 中断定时器）时直接调用
 * ip64_send/ipv6_send_ex；ARP 未命中时 ip64_send 会进入 net64_poll() 轮询，
 * 收到 TCP 段后再次 tcp64_handle()->spinlock_lock(&g_tcp_lock) 递归进入同一
 * 临界区，状态机在迭代途中被重入、发送缓冲区被 ACK 移位，属于真实隐患。
 *
 * 现在所有 TCP 发段都只做“构包+算校验和+入队”，绝不调用网络栈；
 * 公共入口在释放 g_tcp_lock 之后、进程上下文里调用 tcp64_tx_drain() 真正
 * 发送（PIT 中断里只入队，不排空）。队列本身由独立自旋锁保护。
 * ========================================================================== */
typedef struct {
    uint8_t  is_v6;
    uint32_t remote_ip;        /* 主机序，仅 IPv4 使用 */
    uint8_t  dst6[16];
    uint8_t  src6[16];
    uint16_t len;
    uint8_t  seg[1500];
} tcp_txq_item_t;

static tcp_txq_item_t g_tcp_txq[TCP_TXQ_SLOTS];
static tcp_txq_item_t g_tcp_txq_drain_item;

static int tcp_txq_push(int is_v6, uint32_t remote_ip,
                        const uint8_t *src6, const uint8_t *dst6,
                        const uint8_t *seg, int len)
{
    if (len <= 0 || len > (int)sizeof(((tcp_txq_item_t *)0)->seg)) return -1;
    uint64_t fl = spinlock_lock_irqsave(&g_tcp_txq_lock);
    if (g_tcp_txq_count >= TCP_TXQ_SLOTS) {
        spinlock_unlock_irqrestore(&g_tcp_txq_lock, fl);
        return -1;
    }
    tcp_txq_item_t *it = &g_tcp_txq[g_tcp_txq_tail];
    it->is_v6 = (uint8_t)is_v6;
    it->remote_ip = remote_ip;
    it->len = (uint16_t)len;
    if (is_v6 && src6 && dst6) {
        for (int i = 0; i < 16; i++) { it->src6[i] = src6[i]; it->dst6[i] = dst6[i]; }
    }
    for (int i = 0; i < len; i++) it->seg[i] = seg[i];
    g_tcp_txq_tail = (g_tcp_txq_tail + 1) % TCP_TXQ_SLOTS;
    g_tcp_txq_count++;
    spinlock_unlock_irqrestore(&g_tcp_txq_lock, fl);
    return 0;
}

/* 在 g_tcp_lock 之外调用；可重入保护：若已在排空（例如 ip64_send 的 ARP
 * 等待里嵌套 net64_poll 又触发 tcp64_handle），内层直接返回，外层循环会
 * 继续把新入队的段发出去。 */
void tcp64_tx_drain(void)
{
    if (!tcp_initialized) return;
    if (__sync_lock_test_and_set(&g_tcp_txq_draining, 1)) return;
    for (;;) {
        uint64_t fl = spinlock_lock_irqsave(&g_tcp_txq_lock);
        if (g_tcp_txq_count == 0) {
            spinlock_unlock_irqrestore(&g_tcp_txq_lock, fl);
            break;
        }
        g_tcp_txq_drain_item = g_tcp_txq[g_tcp_txq_head];
        g_tcp_txq_head = (g_tcp_txq_head + 1) % TCP_TXQ_SLOTS;
        g_tcp_txq_count--;
        spinlock_unlock_irqrestore(&g_tcp_txq_lock, fl);
        tcp_txq_item_t *it = &g_tcp_txq_drain_item;
        if (it->is_v6)
            (void)ipv6_send_ex(it->src6, it->dst6, 6, it->seg, it->len, 64);
        else
            (void)ip64_send(it->remote_ip, 6, it->seg, it->len);
    }
    __sync_lock_release(&g_tcp_txq_draining);
}

/* RFC 6298 RTT/RTO 更新。sample 为毫秒。 */
static void tcp_rtt_update(tcp_connection_t *c, int sample)
{
    if (sample < 0) sample = 0;
    if (sample > 60000) sample = 60000;
    if (c->rtt_est == 0) {
        c->rtt_est = sample ? sample : 1;
        c->rttvar_ms = c->rtt_est / 2;
    } else {
        int diff = c->rtt_est - sample;
        if (diff < 0) diff = -diff;
        c->rttvar_ms = (3 * c->rttvar_ms + diff) / 4;
        c->rtt_est = (7 * c->rtt_est + sample) / 8;
    }
    int rto = c->rtt_est + 4 * c->rttvar_ms;
    if (rto < TCP_RTO_MIN_MS) rto = TCP_RTO_MIN_MS;
    if (rto > TCP_RTO_MAX_MS) rto = TCP_RTO_MAX_MS;
    c->rto_ms = rto;
}

/* 通用 TCP 段发送：IPv4 / IPv6 共用状态机与选项逻辑。 */
static int tcp_xmit(int is_v6, uint32_t remote_ip, const uint8_t *remote6,
                    const uint8_t *local6, uint16_t local_port, uint16_t remote_port,
                    uint8_t flags, uint32_t seq, uint32_t ack,
                    uint16_t window, const uint8_t *data, int data_len,
                    int opt_mss, int opt_ws)
{
    uint8_t packet[1500];
    tcp_header_t *tcp = (tcp_header_t *)packet;
    int opt_len = 0;
    if (opt_mss) opt_len += 4;
    if (opt_ws >= 0 && (flags & TCP_SYN)) opt_len += 4;
    int tcp_len = 20 + opt_len + data_len;
    if (data_len < 0 || tcp_len > 1500 || tcp_len > (int)sizeof(packet)) return -1;
    if (is_v6 && tcp_len > 1460) return -90;

    tcp->src_port = htons16(local_port);
    tcp->dst_port = htons16(remote_port);
    tcp->seq = htonl32(seq);
    tcp->ack = htonl32(ack);
    tcp->data_offset = (uint8_t)(((20 + opt_len) >> 2) << 4);
    tcp->flags = flags;
    tcp->window = htons16(window);
    tcp->checksum = 0;
    tcp->urgent_ptr = 0;

    int oi = 20;
    if (opt_mss) {
        int mss = is_v6 ? 1440 : TCP_MSS_DEFAULT;
        packet[oi++] = 2; packet[oi++] = 4;
        packet[oi++] = (uint8_t)(mss >> 8); packet[oi++] = (uint8_t)(mss & 0xFF);
    }
    if (opt_ws >= 0 && (flags & TCP_SYN)) {
        packet[oi++] = 3; packet[oi++] = 3; packet[oi++] = (uint8_t)opt_ws; packet[oi++] = 1;
    }
    if (data && data_len > 0) tcp_memcpy(packet + 20 + opt_len, data, data_len);
    if (is_v6) {
        tcp->checksum = htons16(tcp_checksum6(local6, remote6, packet, tcp_len));
        if (tcp_txq_push(1, 0, local6, remote6, packet, tcp_len) != 0) return -1;
        return 14 + 40 + tcp_len;
    }
    tcp->checksum = htons16(tcp_checksum(eth64_get_ip(), remote_ip, packet, tcp_len));
    if (tcp_txq_push(0, remote_ip, 0, 0, packet, tcp_len) != 0) return -1;
    return 14 + 20 + tcp_len;
}

static int tcp_send_seg_raw(uint32_t remote_ip, uint16_t local_port, uint16_t remote_port,
                            uint8_t flags, uint32_t seq, uint32_t ack,
                            uint16_t window, const uint8_t *data, int data_len,
                            int opt_mss, int opt_ws)
{
    return tcp_xmit(0, remote_ip, 0, 0, local_port, remote_port, flags, seq, ack,
                    window, data, data_len, opt_mss, opt_ws);
}

static int tcp_send_seg_conn(tcp_connection_t *c,
                             uint8_t flags, uint32_t seq, uint32_t ack,
                             uint16_t window, const uint8_t *data, int data_len,
                             int opt_mss, int opt_ws)
{
    if (c->is_v6)
        return tcp_xmit(1, 0, c->remote_ip6, c->local_ip6, c->local_port, c->remote_port,
                        flags, seq, ack, window, data, data_len, opt_mss, opt_ws);
    return tcp_xmit(0, c->remote_ip, 0, 0, c->local_port, c->remote_port,
                    flags, seq, ack, window, data, data_len, opt_mss, opt_ws);
}

static uint16_t tcp_advertised_window(tcp_connection_t *c, int is_syn)
{
    int used = c->rx_len - c->rx_read;
    int win = TCP_RX_BUF_SIZE - used;
    if (win < 0) win = 0;
    if (!is_syn) {
        if (c->rcv_wscale > 0) win >>= c->rcv_wscale;
        else if (win > 65535) win = 65535;
    }
    if (win > 65535) win = 65535;
    return (uint16_t)win;
}

static int tcp_send_ack(tcp_connection_t *c)
{
    c->ack_pending = 0;
    return tcp_send_seg_conn(c,
                            TCP_ACK, c->snd_una + c->tx_sent, c->rcv_nxt,
                            tcp_advertised_window(c, 0), NULL, 0, 0, -1);
}

static void tcp_shift_tx(tcp_connection_t *c, int n)
{
    if (n <= 0) return;
    if (n > c->tx_len) n = c->tx_len;
    int remain = c->tx_len - n;
    if (remain > 0) tcp_memcpy(c->mem->tx, c->mem->tx + n, remain);
    c->tx_len = remain;
    if (n > c->tx_sent) c->tx_sent = 0;
    else c->tx_sent -= n;
    c->snd_una += (uint32_t)n;
}

static void tcp_start_fin(tcp_connection_t *c, uint64_t now);

static void tcp_flush(tcp_connection_t *c, uint64_t now)
{
    if (!c->mem || (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)) return;
    int mss = c->peer_mss;
    if (mss < TCP_MSS_MIN) mss = TCP_MSS_MIN;
    if (mss > TCP_MSS_DEFAULT) mss = TCP_MSS_DEFAULT;
    uint32_t limit = c->snd_wnd;
    uint32_t cwnd_bytes = (uint32_t)c->cwnd * (uint32_t)mss;
    if (cwnd_bytes < limit) limit = cwnd_bytes;
    if (limit == 0) return;   /* 零窗口由定时器发 1 字节探针恢复 */

    int sent_loops = 0;
    while (c->tx_sent < c->tx_len && sent_loops < 16) {
        if ((uint32_t)c->tx_sent >= limit) break;
        int n = c->tx_len - c->tx_sent;
        if (n > mss) n = mss;
        if ((uint32_t)(c->tx_sent + n) > limit)
            n = (int)(limit - (uint32_t)c->tx_sent);
        if (n <= 0) break;
        /* Nagle：有未确认数据在途时，小于 MSS 的尾段先攒着，等 ACK 或攒满
         * 一个 MSS 再发；TCP_NODELAY 时绕过。 */
        if (!c->nodelay && c->tx_sent > 0 && (c->tx_len - c->tx_sent) < mss)
            break;
        uint8_t flags = TCP_PSH | TCP_ACK;
        int r = tcp_send_seg_conn(c,
                                 flags, c->snd_una + (uint32_t)c->tx_sent, c->rcv_nxt,
                                 tcp_advertised_window(c, 0),
                                 c->mem->tx + c->tx_sent, n, 0, -1);
        if (r <= 0) break;
        if (c->tx_sent == 0) {
            c->unacked_since_ms = now;
            c->last_send_ms = now;
        }
        if (!c->rtt_active) {
            c->rtt_active = 1;
            c->rtt_seq = c->snd_una + (uint32_t)(c->tx_sent + n);
            c->rtt_start_ms = now;
        }
        c->tx_sent += n;
        c->last_send_ms = now;
        sent_loops++;
    }
    if (sent_loops > 0) c->ack_pending = 0;   /* 数据段携带 ACK，捎带确认 */
    if (c->tx_sent > 0 && c->unacked_since_ms == 0) c->unacked_since_ms = now;

    if (c->fin_pending && c->tx_sent == c->tx_len &&
        (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT)) {
        tcp_start_fin(c, now);
    }
}

static void tcp_start_fin(tcp_connection_t *c, uint64_t now)
{
    if (!c->mem || c->fin_sent || c->state == TCP_TIME_WAIT || c->state == TCP_CLOSED)
        return;
    c->fin_pending = 0;
    c->ack_pending = 0;
    c->fin_seq = c->snd_una + (uint32_t)c->tx_len;
    c->fin_sent = 1;
    c->fin_acked = 0;
    c->fin_sent_ms = now;
    c->fin_retries = 0;
    if (c->state == TCP_ESTABLISHED) c->state = TCP_FIN_WAIT1;
    else if (c->state == TCP_CLOSE_WAIT) c->state = TCP_LAST_ACK;
    int r = tcp_send_seg_conn(c,
                             TCP_FIN | TCP_ACK, c->fin_seq, c->rcv_nxt,
                             tcp_advertised_window(c, 0), NULL, 0, 0, -1);
    (void)r;
    c->last_send_ms = now;
}

static int tcp_start_syn(int slot, uint64_t now)
{
    tcp_connection_t *c = &tcp_conns[slot];
    c->isn = __sync_fetch_and_add(&tcp_isn, 1);
    c->snd_una = c->isn;
    c->rcv_nxt = 0;
    c->state = TCP_SYN_SENT;
    c->syn_sent_ms = now;
    c->last_send_ms = now;
    c->retries = 0;
    c->rto_ms = TCP_RTO_INIT_MS;
    c->rtt_active = 0;
    c->syn_retransmitted = 0;
    return tcp_send_seg_conn(c,
                            TCP_SYN, c->isn, 0, tcp_advertised_window(c, 1), NULL, 0,
                            1, TCP_RCV_WSCALE);
}

int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port)
{
    if (!tcp_initialized || remote_ip == 0 || remote_port == 0) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int slot = tcp_alloc_slot();
    if (slot < 0) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    tcp_connection_t *c = &tcp_conns[slot];
    tcp_memset(c, 0, sizeof(*c));
    c->used = 1;
    c->mem = (tcp_mem_t *)kmalloc(sizeof(tcp_mem_t));
    if (!c->mem) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    c->local_port = local_port;
    c->is_v6 = 0;
    c->remote_ip = remote_ip;
    c->remote_port = remote_port;
    c->parent = -1;
    c->peer_mss = TCP_MSS_DEFAULT;
    c->peer_wscale = 0;
    c->rcv_wscale = TCP_RCV_WSCALE;
    c->snd_wnd = 65535;
    c->cwnd = TCP_CWND_INIT;
    c->ssthresh = TCP_SSTHRESH_INIT;
    c->rto_ms = TCP_RTO_INIT_MS;
    if (tcp_start_syn(slot, pit64_get_ms()) < 0) {
        tcp_drop_slot(c);
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
        return -1;
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return slot;
}

int tcp64_listen(uint16_t port)
{
    if (!tcp_initialized || port == 0) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (tcp_conns[i].used && tcp_conns[i].state == TCP_LISTEN &&
            !tcp_conns[i].is_v6 && tcp_conns[i].local_port == port) {
            spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
            return i;
        }
    }
    int slot = tcp_alloc_slot();
    if (slot < 0) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    tcp_connection_t *c = &tcp_conns[slot];
    tcp_memset(c, 0, sizeof(*c));
    c->used = 1;
    c->state = TCP_LISTEN;
    c->is_listener = 1;
    c->parent = -1;
    c->local_port = port;
    c->peer_mss = TCP_MSS_DEFAULT;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return slot;
}

/* 取出已完成握手的子连接；无连接返回 -TCP_EAGAIN。 */
int tcp64_accept(int listen_sock)
{
    if (!tcp_initialized || listen_sock < 0 || listen_sock >= TCP_MAX_CONNECTIONS)
        return -TCP_ECONNREFUSED;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *l = &tcp_conns[listen_sock];
    if (!l->used || l->state != TCP_LISTEN) {
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
        return -TCP_ECONNREFUSED;
    }
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_connection_t *c = &tcp_conns[i];
        if (c->used && c->parent == listen_sock && c->accept_pending &&
            c->state == TCP_ESTABLISHED) {
            c->accept_pending = 0;
            c->parent = -1;
            spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
            return i;
        }
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return -TCP_EAGAIN;
}

int tcp64_listener_pending(int listen_sock)
{
    if (!tcp_initialized || listen_sock < 0 || listen_sock >= TCP_MAX_CONNECTIONS)
        return 0;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int n = 0;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++)
        if (tcp_conns[i].used && tcp_conns[i].parent == listen_sock &&
            tcp_conns[i].accept_pending && tcp_conns[i].state == TCP_ESTABLISHED) n++;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return n;
}

static int tcp64_send_inner(int sock, const uint8_t *data, int length)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    tcp_connection_t *c = &tcp_conns[sock];
    if (!c->used || !c->mem ||
        (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT)) return -1;
    if (length <= 0) return 0;
    if (!data) return -1;
    if (c->err) return -c->err;
    int space = TCP_TX_BUF_SIZE - c->tx_len;
    if (space <= 0) return -TCP_EAGAIN;
    int n = length < space ? length : space;
    tcp_memcpy(c->mem->tx + c->tx_len, data, n);
    c->tx_len += n;
    tcp_flush(c, pit64_get_ms());
    return n;
}

static int tcp64_recv_inner(int sock, uint8_t *buffer, int max_len, int flags)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    tcp_connection_t *c = &tcp_conns[sock];
    if (!c->used) return -1;
    if (c->err) { int e = c->err; c->err = 0; return -e; }
    if (!c->mem) return 0;
    int avail = c->rx_len - c->rx_read;
    if (avail <= 0) return 0;
    int n = avail < max_len ? avail : max_len;
    if (buffer && n > 0) tcp_memcpy(buffer, c->mem->rx + c->rx_read, n);
    if (!(flags & MSG_PEEK)) {
        c->rx_read += n;
        if (c->rx_read >= c->rx_len) {
            c->rx_len = 0; c->rx_read = 0;
        }
        if (c->state == TCP_ESTABLISHED)
            tcp_send_ack(c);
    }
    return n;
}

int tcp64_send(int sock, const uint8_t *data, int length)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_send_inner(sock, data, length);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return r;
}

int tcp64_recv(int sock, uint8_t *buffer, int max_len)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_recv_inner(sock, buffer, max_len, 0);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    if (r < 0) return -1;
    return r;
}

int tcp64_recv_ex(int sock, uint8_t *buffer, int max_len, int flags)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_recv_inner(sock, buffer, max_len, flags);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return r;
}

static void tcp_init_child(tcp_connection_t *c, int listen_slot, tcp_connection_t *l,
                           uint32_t src_ip, const uint8_t *src6, const uint8_t *local6,
                           int is_v6, uint16_t src_port, uint32_t seq,
                           int opt_mss, int opt_ws)
{
    tcp_memset(c, 0, sizeof(*c));
    c->used = 1;
    c->mem = (tcp_mem_t *)kmalloc(sizeof(tcp_mem_t));
    c->local_port = l->local_port;
    c->is_v6 = is_v6;
    c->remote_ip = src_ip;
    if (is_v6 && src6) tcp6_copy_addr(c->remote_ip6, src6);
    if (is_v6 && local6) tcp6_copy_addr(c->local_ip6, local6);
    c->remote_port = src_port;
    c->parent = listen_slot;
    c->isn = __sync_fetch_and_add(&tcp_isn, 1);
    c->snd_una = c->isn;
    c->rcv_nxt = seq + 1;
    int mss_cap = is_v6 ? 1440 : TCP_MSS_DEFAULT;
    c->peer_mss = opt_mss > 0 ? opt_mss : (is_v6 ? 1220 : 536);
    if (c->peer_mss < TCP_MSS_MIN) c->peer_mss = TCP_MSS_MIN;
    if (c->peer_mss > mss_cap) c->peer_mss = mss_cap;
    c->peer_ws_ok = opt_ws >= 0;
    c->peer_wscale = (opt_ws >= 0) ? (uint8_t)opt_ws : 0;
    if (c->peer_wscale > 14) c->peer_wscale = 14;
    c->rcv_wscale = c->peer_ws_ok ? TCP_RCV_WSCALE : 0;
    c->snd_wnd = 65535;
    c->cwnd = TCP_CWND_INIT;
    c->ssthresh = TCP_SSTHRESH_INIT;
    c->rto_ms = TCP_RTO_INIT_MS;
    c->state = TCP_SYN_RCVD;
    c->last_send_ms = pit64_get_ms();
    c->syn_sent_ms = c->last_send_ms;
    tcp_send_seg_conn(c,
                     TCP_SYN | TCP_ACK, c->isn, c->rcv_nxt,
                     tcp_advertised_window(c, 1), NULL, 0,
                     1, c->peer_ws_ok ? TCP_RCV_WSCALE : -1);
}

static int tcp_parse_options(const uint8_t *packet, int data_offset, int *mss, int *ws)
{
    *mss = 0;
    *ws = -1;
    int i = 20;
    while (i < data_offset) {
        uint8_t kind = packet[i];
        if (kind == 0) break;
        if (kind == 1) { i++; continue; }
        if (i + 1 >= data_offset) break;
        int olen = packet[i + 1];
        if (olen < 2 || i + olen > data_offset) break;
        if (kind == 2 && olen == 4) {
            *mss = ((int)packet[i + 2] << 8) | packet[i + 3];
        } else if (kind == 3 && olen == 3) {
            int v = packet[i + 2];
            if (v <= 14) *ws = v;
        }
        i += olen;
    }
    return 0;
}

static void tcp_queue_data(tcp_connection_t *c, const uint8_t *data, int len)
{
    if (!c->mem || len <= 0) return;
    int used = c->rx_len - c->rx_read;
    int space = TCP_RX_BUF_SIZE - used;
    int take = len < space ? len : space;
    if (take <= 0) return;
    if (c->rx_len + take > TCP_RX_BUF_SIZE) {
        if (used > 0) tcp_memcpy(c->mem->rx, c->mem->rx + c->rx_read, used);
        c->rx_len = used;
        c->rx_read = 0;
    }
    tcp_memcpy(c->mem->rx + c->rx_len, data, take);
    c->rx_len += take;
}

static void tcp_ooo_insert(tcp_connection_t *c, uint32_t seq, const uint8_t *data, int len)
{
    if (!c->mem || len <= 0 || len > TCP_MSS_DEFAULT) return;
    if (c->ooo_count >= TCP_OOO_SLOTS) return;
    tcp_ooo_t *o = &c->mem->ooo[c->ooo_count++];
    o->used = 1;
    o->seq = seq;
    o->len = len;
    tcp_memcpy(o->data, data, len);
}

/* 把已到达的乱序段按序拼到接收缓冲。 */
static void tcp_ooo_drain(tcp_connection_t *c)
{
    if (!c->mem) return;
    int progress = 1;
    while (progress) {
        progress = 0;
        for (int i = 0; i < c->ooo_count; ) {
            tcp_ooo_t *o = &c->mem->ooo[i];
            int32_t diff = (int32_t)(c->rcv_nxt - o->seq);
            if (diff >= o->len) {
                /* 完全重复 */
                c->mem->ooo[i] = c->mem->ooo[c->ooo_count - 1];
                c->ooo_count--;
                continue;
            }
            if (diff >= 0) {
                int skip = (int)diff;
                int take = o->len - skip;
                int used = c->rx_len - c->rx_read;
                int space = TCP_RX_BUF_SIZE - used;
                if (space <= 0) return;   /* 窗口满，保留段等应用读走 */
                if (take > space) take = space;
                tcp_queue_data(c, o->data + skip, take);
                c->rcv_nxt += (uint32_t)take;
                if (take < o->len - skip) {
                    /* 未完全入队：推进该段起点 */
                    o->seq += (uint32_t)(skip + take);
                    o->len -= skip + take;
                    tcp_memcpy(o->data, o->data + skip + take, o->len);
                    return;
                }
                c->mem->ooo[i] = c->mem->ooo[c->ooo_count - 1];
                c->ooo_count--;
                progress = 1;
            } else {
                i++;
            }
        }
    }
}

static void tcp_handle_fin(tcp_connection_t *c)
{
    if (c->rx_eof) { tcp_send_ack(c); return; }
    c->rx_eof = 1;
    c->rcv_nxt++;
    switch (c->state) {
        case TCP_ESTABLISHED:
            c->state = TCP_CLOSE_WAIT;
            break;
        case TCP_FIN_WAIT1:
            c->state = (c->fin_acked) ? TCP_TIME_WAIT : TCP_CLOSING;
            if (c->state == TCP_TIME_WAIT) c->time_wait_ms = pit64_get_ms();
            break;
        case TCP_FIN_WAIT2:
            c->state = TCP_TIME_WAIT;
            c->time_wait_ms = pit64_get_ms();
            break;
        default:
            break;
    }
    tcp_send_ack(c);
}

static void tcp_process_ack(tcp_connection_t *c, uint32_t ack, int win_field,
                            int is_syn_seg, int data_len, uint32_t seg_seq)
{
    uint64_t now = pit64_get_ms();
    uint32_t new_wnd;
    if (is_syn_seg) new_wnd = (uint32_t)win_field;
    else {
        new_wnd = (uint32_t)win_field;
        if (c->peer_ws_ok) new_wnd <<= c->peer_wscale;
    }
    if (new_wnd > (1u << 20)) new_wnd = (1u << 20);
    /* 窗口更新只接受不旧于上次的段（RFC 793 snd.wl1/snd.wl2），避免乱序
     * 旧 ACK 把发送窗口缩回去。 */
    int update_wnd = 0;
    if (is_syn_seg || (c->snd_wl1 == 0 && c->snd_wl2 == 0)) update_wnd = 1;
    else if ((int32_t)(seg_seq - c->snd_wl1) > 0) update_wnd = 1;
    else if (seg_seq == c->snd_wl1 && (int32_t)(ack - c->snd_wl2) >= 0) update_wnd = 1;
    if (update_wnd) {
        c->snd_wnd = new_wnd;
        c->snd_wl1 = seg_seq;
        c->snd_wl2 = ack;
    }

    int mss = c->peer_mss;
    if (mss < TCP_MSS_MIN) mss = TCP_MSS_MIN;
    if (mss > TCP_MSS_DEFAULT) mss = TCP_MSS_DEFAULT;

    uint32_t max_ack = c->snd_una + (uint32_t)c->tx_sent;
    if (c->fin_sent && !c->fin_acked) max_ack = c->fin_seq + 1;
    if ((int32_t)(ack - c->snd_una) > 0 && (int32_t)(ack - max_ack) <= 0) {
        uint32_t acked_data = ack - c->snd_una;
        if (c->fin_sent && (int32_t)(ack - c->fin_seq) >= 1) {
            uint32_t data_ack_num = c->fin_seq - c->snd_una;
            if (acked_data > data_ack_num) acked_data = data_ack_num;
        }
        if (acked_data > (uint32_t)c->tx_sent) acked_data = (uint32_t)c->tx_sent;
        if (acked_data > 0) {
            /* RFC 6298/Karn：只对未重传过的采样段计时，收到覆盖它的 ACK 后更新 */
            if (c->rtt_active && (int32_t)(ack - c->rtt_seq) >= 0) {
                int sample = (int)(now - c->rtt_start_ms);
                c->rtt_active = 0;
                tcp_rtt_update(c, sample);
            }
            int was_recovery = c->in_fast_recovery;
            tcp_shift_tx(c, (int)acked_data);
            c->dup_acks = 0;
            c->retries = 0;
            /* 不再把 rto_ms 重置成 1000：RTO 由 RTT 估算/超时退避维护 */
            c->unacked_since_ms = c->tx_sent > 0 ? now : 0;
            if (was_recovery) {
                if ((int32_t)(ack - c->recover_seq) >= 0) {
                    /* 全部恢复：退出快速恢复，窗口回落到 ssthresh */
                    c->in_fast_recovery = 0;
                    c->cwnd = c->ssthresh > 0 ? c->ssthresh : 2;
                    c->cwnd_acc = 0;
                } else {
                    /* NewReno 部分 ACK：立刻重传新的队首未确认段，保持在恢复态 */
                    int n = c->tx_sent < mss ? c->tx_sent : mss;
                    if (n > 0 && c->mem) {
                        tcp_send_seg_conn(c,
                                         TCP_PSH | TCP_ACK, c->snd_una, c->rcv_nxt,
                                         tcp_advertised_window(c, 0),
                                         c->mem->tx, n, 0, -1);
                        c->rtt_active = 0;
                        c->cwnd = c->ssthresh + 3;
                        if (c->cwnd < 3) c->cwnd = 3;
                        c->unacked_since_ms = now;
                        c->last_send_ms = now;
                    }
                }
            } else if (c->cwnd < c->ssthresh) {
                int inc = (int)(acked_data / (uint32_t)mss);
                if (inc < 1) inc = 1;
                c->cwnd += inc;
                if (c->cwnd > 1024) c->cwnd = 1024;
            } else {
                c->cwnd_acc += (int)acked_data;
                int target = c->cwnd * mss;
                if (target < mss) target = mss;
                while (c->cwnd_acc >= target && c->cwnd < 1024) {
                    c->cwnd_acc -= target;
                    c->cwnd++;
                    target = c->cwnd * mss;
                }
            }
        }
        if (c->fin_sent && !c->fin_acked && ack == c->fin_seq + 1) {
            c->fin_acked = 1;
            c->in_fast_recovery = 0;
            if (c->state == TCP_FIN_WAIT1)
                c->state = c->rx_eof ? TCP_TIME_WAIT : TCP_FIN_WAIT2;
            else if (c->state == TCP_CLOSING)
                c->state = TCP_TIME_WAIT;
            else if (c->state == TCP_LAST_ACK) {
                tcp_drop_slot(c);
                return;
            }
            if (c->state == TCP_TIME_WAIT) c->time_wait_ms = now;
        }
    } else if (ack == c->snd_una && c->tx_sent > 0 && data_len == 0) {
        c->dup_acks++;
        if (c->dup_acks == 3 && !c->in_fast_recovery) {
            /* 快速重传：3 个重复 ACK，不等 RTO 立刻重发队首段 */
            int n = c->tx_sent < mss ? c->tx_sent : mss;
            if (n > 0 && c->mem) {
                (void)tcp_send_seg_conn(c,
                                 TCP_PSH | TCP_ACK, c->snd_una, c->rcv_nxt,
                                 tcp_advertised_window(c, 0),
                                 c->mem->tx, n, 0, -1);
                c->recover_seq = c->snd_una + (uint32_t)c->tx_len;
                c->ssthresh = c->cwnd / 2;
                if (c->ssthresh < 2) c->ssthresh = 2;
                c->cwnd = c->ssthresh + 3;
                c->in_fast_recovery = 1;
                c->rtt_active = 0;   /* Karn：重传后本次采样作废 */
                c->unacked_since_ms = now;
                c->last_send_ms = now;
            }
        } else if (c->dup_acks > 3 && c->in_fast_recovery) {
            if (c->cwnd < 1024) c->cwnd++;
        }
    }
    tcp_flush(c, now);
}

/* 发送 RST：收到发往无监听端口的段时回 RST，避免对端重试到超时。 */
static void tcp_send_rst_reply(int is_v6, uint32_t src_ip, const uint8_t *src6,
                               const uint8_t *dst6, uint16_t src_port, uint16_t dst_port,
                               uint32_t seq, uint32_t ack, int flags, int data_len)
{
    if (flags & TCP_ACK) {
        if (is_v6) tcp_xmit(1, 0, src6, dst6, dst_port, src_port, TCP_RST, ack, 0, 0, NULL, 0, 0, -1);
        else tcp_send_seg_raw(src_ip, dst_port, src_port, TCP_RST, ack, 0, 0, NULL, 0, 0, -1);
    } else {
        uint32_t rseq = seq + (uint32_t)data_len + ((flags & TCP_SYN) ? 1u : 0u) +
                        ((flags & TCP_FIN) ? 1u : 0u);
        if (is_v6) tcp_xmit(1, 0, src6, dst6, dst_port, src_port, TCP_RST | TCP_ACK, 0, rseq, 0, NULL, 0, 0, -1);
        else tcp_send_seg_raw(src_ip, dst_port, src_port, TCP_RST | TCP_ACK, 0, rseq, 0, NULL, 0, 0, -1);
    }
}

static void tcp64_handle_inner(const uint8_t *packet, int length,
                               uint32_t src_ip, uint32_t dst_ip,
                               int is_v6, const uint8_t *src6, const uint8_t *dst6)
{
    if (length < 20) return;
    tcp_header_t *tcp = (tcp_header_t *)packet;
    int data_offset = (tcp->data_offset >> 4) * 4;
    if (data_offset < 20 || data_offset > length) return;
    if (is_v6) {
        if (tcp_checksum6(src6, dst6, packet, length) != 0) return;
    } else {
        if (tcp_checksum(src_ip, dst_ip, packet, length) != 0) return;
    }

    uint16_t src_port = htons16(tcp->src_port);
    uint16_t dst_port = htons16(tcp->dst_port);
    uint32_t seq = ntohl32(tcp->seq);
    uint32_t ack = ntohl32(tcp->ack);
    int flags = tcp->flags;
    int window = htons16(tcp->window);
    int data_len = length - data_offset;
    const uint8_t *data = packet + data_offset;
    int opt_mss = 0, opt_ws = -1;
    tcp_parse_options(packet, data_offset, &opt_mss, &opt_ws);

    tcp_connection_t *c = NULL;
    tcp_connection_t *listener = NULL;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_connection_t *t = &tcp_conns[i];
        if (!t->used || t->state == TCP_LISTEN) continue;
        if (t->is_v6 != is_v6) continue;
        if (t->local_port != dst_port || t->remote_port != src_port) continue;
        if (is_v6) {
            if (tcp6_addr_eq(t->remote_ip6, src6)) { c = t; break; }
        } else if (t->remote_ip == src_ip) { c = t; break; }
    }
    if (!c) {
        for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
            tcp_connection_t *t = &tcp_conns[i];
            if (t->used && t->state == TCP_LISTEN && t->local_port == dst_port &&
                t->is_v6 == is_v6) {
                listener = t; break;
            }
        }
    }

    if (!c && !listener) {
        if (!(flags & TCP_RST))
            tcp_send_rst_reply(is_v6, src_ip, src6, dst6, src_port, dst_port, seq, ack, flags, data_len);
        return;
    }

    if (!c && listener) {
        if (flags & TCP_RST) return;
        if ((flags & TCP_SYN) && !(flags & TCP_ACK)) {
            int slot = tcp_alloc_slot();
            if (slot < 0) return;
            tcp_connection_t *ch = &tcp_conns[slot];
            tcp_init_child(ch, (int)(listener - tcp_conns), listener,
                           src_ip, src6, dst6, is_v6, src_port, seq, opt_mss, opt_ws);
            if (!ch->mem) tcp_drop_slot(ch);
            return;
        }
        tcp_send_rst_reply(is_v6, src_ip, src6, dst6, src_port, dst_port, seq, ack, flags, data_len);
        return;
    }

    uint32_t seg_end = seq + (uint32_t)data_len;

    switch (c->state) {
        case TCP_SYN_SENT:
            if (flags & TCP_RST) {
                c->err = (flags & TCP_ACK) ? TCP_ECONNREFUSED : TCP_ECONNRESET;
                c->state = TCP_CLOSED;
                tcp_free_mem(c);
                return;
            }
            if ((flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) &&
                ack == c->isn + 1) {
                if (opt_mss > 0) {
                    c->peer_mss = opt_mss;
                    if (c->peer_mss < TCP_MSS_MIN) c->peer_mss = TCP_MSS_MIN;
                    int cap = c->is_v6 ? 1440 : TCP_MSS_DEFAULT;
                    if (c->peer_mss > cap) c->peer_mss = cap;
                }
                c->peer_ws_ok = opt_ws >= 0;
                c->peer_wscale = opt_ws >= 0 ? (uint8_t)opt_ws : 0;
                if (c->peer_wscale > 14) c->peer_wscale = 14;
                c->rcv_wscale = c->peer_ws_ok ? TCP_RCV_WSCALE : 0;
                c->snd_una = c->isn + 1;
                c->rcv_nxt = seq + 1;
                c->snd_wnd = (uint32_t)window;
                c->snd_wl1 = seq;
                c->snd_wl2 = ack;
                c->state = TCP_ESTABLISHED;
                c->retries = 0;
                if (!c->syn_retransmitted && c->syn_sent_ms &&
                    pit64_get_ms() >= c->syn_sent_ms) {
                    int sample = (int)(pit64_get_ms() - c->syn_sent_ms);
                    if (sample >= 0 && sample < 60000) tcp_rtt_update(c, sample);
                } else {
                    c->rto_ms = TCP_RTO_INIT_MS;
                }
                c->unacked_since_ms = 0;
                c->rtt_active = 0;
                tcp_send_ack(c);
                vga_puts("[TCP64] Connection established\n");
            }
            return;

        case TCP_SYN_RCVD:
            if (flags & TCP_RST) { tcp_drop_slot(c); return; }
            if ((flags & TCP_SYN) && seq + 1 == c->rcv_nxt) {
                /* 对端重传 SYN：重发 SYN-ACK */
                tcp_send_seg_conn(c,
                                 TCP_SYN | TCP_ACK, c->isn, c->rcv_nxt,
                                 tcp_advertised_window(c, 1), NULL, 0,
                                 1, c->peer_ws_ok ? TCP_RCV_WSCALE : -1);
                return;
            }
            if ((flags & TCP_ACK) && ack == c->isn + 1) {
                c->snd_una = c->isn + 1;
                c->snd_wnd = (uint32_t)window;
                c->state = TCP_ESTABLISHED;
                c->accept_pending = 1;
                c->retries = 0;
                c->rto_ms = TCP_RTO_INIT_MS;
                c->unacked_since_ms = 0;
                vga_puts("[TCP64] Connection accepted\n");
                /* 不 return：同一段里可能带数据/FIN */
            } else {
                return;
            }
            break;

        case TCP_CLOSED:
            if (flags & TCP_RST) return;
            tcp_send_rst_reply(is_v6, src_ip, src6, dst6, src_port, dst_port, seq, ack, flags, data_len);
            return;

        default:
            break;
    }

    if (c->state == TCP_CLOSED) return;

    if (flags & TCP_RST) {
        /* RFC 5961：seq 恰好等于 rcv_nxt 才重置；落在接收窗口内的错序 RST
         * 视为攻击/乱序，回一个 challenge ACK 并忽略。 */
        if (seq == c->rcv_nxt) {
            c->err = TCP_ECONNRESET;
            c->state = TCP_CLOSED;
            c->rx_eof = 0;
            c->ack_pending = 0;
            tcp_free_mem(c);
        } else if ((int32_t)(seq - c->rcv_nxt) > 0 &&
                   (int32_t)(seq - c->rcv_nxt) < TCP_RX_BUF_SIZE) {
            tcp_send_ack(c);
        }
        return;
    }

    int is_syn = (flags & TCP_SYN) != 0;
    if (flags & TCP_ACK) {
        tcp_process_ack(c, ack, window, is_syn, data_len, seq);
        if (c->state == TCP_CLOSED) return;
    }

    /* 接收数据：ESTABLISHED/FIN_WAIT1/FIN_WAIT2 可以继续收；CLOSE_WAIT 也收重传 */
    if ((c->state == TCP_ESTABLISHED || c->state == TCP_FIN_WAIT1 ||
         c->state == TCP_FIN_WAIT2 || c->state == TCP_CLOSE_WAIT) &&
        data_len > 0 && !c->rx_shutdown && c->mem) {
        const uint8_t *d = data;
        int dlen = data_len;
        uint32_t dseq = seq;
        uint64_t now_ms = pit64_get_ms();
        int need_imm_ack = 0;
        int32_t off = (int32_t)(dseq - c->rcv_nxt);
        if (off <= 0) {
            int skip = -off;
            if (skip >= dlen) {
                /* 完全重复数据：立即 ACK（让对端停止重传） */
                need_imm_ack = 1;
            } else {
                d += skip; dlen -= skip; dseq += (uint32_t)skip;
                int used = c->rx_len - c->rx_read;
                int space = TCP_RX_BUF_SIZE - used;
                int take = dlen < space ? dlen : space;
                uint32_t nxt_before = c->rcv_nxt;
                if (take > 0) {
                    tcp_queue_data(c, d, take);
                    c->rcv_nxt += (uint32_t)take;
                }
                int ooo_before = c->ooo_count;
                tcp_ooo_drain(c);
                /* 刚补齐了乱序段：立即 ACK，帮助对端尽快推进窗口/退出恢复 */
                if ((int32_t)(c->rcv_nxt - (nxt_before + (uint32_t)take)) > 0 ||
                    (ooo_before > 0 && c->ooo_count < ooo_before))
                    need_imm_ack = 1;
            }
        } else {
            /* 乱序段：收到窗口内才缓存，并立即回重复 ACK */
            need_imm_ack = 1;
            if (off > 0 && off < TCP_RX_BUF_SIZE) {
                if (dlen > TCP_MSS_DEFAULT) dlen = TCP_MSS_DEFAULT;
                tcp_ooo_insert(c, dseq, d, dlen);
            }
        }
        /* 之前乱序缓存的 FIN 可能已补齐 */
        if (c->fin_seen && (int32_t)(c->rcv_nxt - c->fin_recv_seq) >= 0) {
            c->fin_seen = 0;
            tcp_handle_fin(c);
        } else if (need_imm_ack) {
            tcp_send_ack(c);
        } else if (c->ack_pending) {
            /* 每收到第二个数据段立即 ACK（RFC 1122 4.2.3.2） */
            tcp_send_ack(c);
        } else {
            c->ack_pending = 1;
            c->ack_deadline_ms = now_ms + TCP_DELAYED_ACK_MS;
        }
    }

    if ((flags & TCP_FIN) && c->state != TCP_TIME_WAIT) {
        if (seg_end == c->rcv_nxt) {
            tcp_handle_fin(c);
        } else if ((int32_t)(seg_end - c->rcv_nxt) > 0) {
            c->fin_seen = 1;
            c->fin_recv_seq = seg_end;
        } else {
            tcp_send_ack(c);
        }
    } else if (c->state == TCP_TIME_WAIT && (flags & TCP_FIN)) {
        tcp_send_ack(c);
    }
}

int tcp6_connect(const uint8_t remote[16], uint16_t remote_port, uint16_t local_port)
{
    if (!tcp_initialized || !remote || remote_port == 0) return -1;
    if (tcp6_addr_is_zero(remote) || ipv6_addr_is_loopback(remote) ||
        ipv6_addr_is_multicast(remote)) return -1;
    uint8_t local6[16];
    if (ipv6_addr_is_linklocal(remote)) {
        ipv6_get_linklocal(local6);
    } else if (ipv6_get_global(local6) != 0) {
        return -101;
    }
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int slot = tcp_alloc_slot();
    if (slot < 0) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    tcp_connection_t *c = &tcp_conns[slot];
    tcp_memset(c, 0, sizeof(*c));
    c->used = 1;
    c->is_v6 = 1;
    tcp6_copy_addr(c->remote_ip6, remote);
    tcp6_copy_addr(c->local_ip6, local6);
    c->mem = (tcp_mem_t *)kmalloc(sizeof(tcp_mem_t));
    if (!c->mem) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    c->local_port = local_port;
    c->remote_port = remote_port;
    c->parent = -1;
    c->peer_mss = 1440;
    c->peer_wscale = 0;
    c->rcv_wscale = TCP_RCV_WSCALE;
    c->snd_wnd = 65535;
    c->cwnd = TCP_CWND_INIT;
    c->ssthresh = TCP_SSTHRESH_INIT;
    c->rto_ms = TCP_RTO_INIT_MS;
    if (tcp_start_syn(slot, pit64_get_ms()) < 0) {
        tcp_drop_slot(c);
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
        return -1;
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return slot;
}

int tcp6_listen(uint16_t port)
{
    if (!tcp_initialized || port == 0) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (tcp_conns[i].used && tcp_conns[i].state == TCP_LISTEN &&
            tcp_conns[i].is_v6 && tcp_conns[i].local_port == port) {
            spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
            return i;
        }
    }
    int slot = tcp_alloc_slot();
    if (slot < 0) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    tcp_connection_t *c = &tcp_conns[slot];
    tcp_memset(c, 0, sizeof(*c));
    c->used = 1;
    c->state = TCP_LISTEN;
    c->is_listener = 1;
    c->is_v6 = 1;
    c->parent = -1;
    c->local_port = port;
    c->peer_mss = 1440;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return slot;
}

int tcp6_get_peer(int sock, uint8_t ip[16], uint16_t *port, uint16_t *lport)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    int ok = c->used && !c->is_listener && c->is_v6;
    if (ok) {
        if (ip) tcp6_copy_addr(ip, c->remote_ip6);
        if (port) *port = c->remote_port;
        if (lport) *lport = c->local_port;
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return ok ? 0 : -1;
}

int tcp6_get_local(int sock, uint8_t ip[16], uint16_t *lport)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    int ok = c->used && c->is_v6;
    if (ok) {
        if (ip) tcp6_copy_addr(ip, c->local_ip6);
        if (lport) *lport = c->local_port;
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return ok ? 0 : -1;
}

void tcp6_icmp_error(const uint8_t *src, const uint8_t *dst,
                     const uint8_t *upper, int upper_len)
{
    if (!tcp_initialized || upper_len < 4) return;
    uint16_t lport = (uint16_t)((upper[0] << 8) | upper[1]);
    uint16_t rport = (uint16_t)((upper[2] << 8) | upper[3]);
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_connection_t *c = &tcp_conns[i];
        if (!c->used || c->is_listener || !c->is_v6) continue;
        if (c->local_port != lport || c->remote_port != rport) continue;
        if (!tcp6_addr_eq(c->remote_ip6, dst)) continue;
        c->err = TCP_ENETUNREACH;
        if (c->state == TCP_SYN_SENT) { c->state = TCP_CLOSED; tcp_free_mem(c); }
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    (void)src;
}

void tcp6_timer(void) { net64_tcp_timer(); }

int tcp64_get_state(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    if (!tcp_conns[sock].used) return 0;
    return tcp_conns[sock].state;
}

int tcp64_can_send(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    int ok = c->used && c->mem &&
             (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) &&
             c->tx_len < TCP_TX_BUF_SIZE;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return ok;
}

int tcp64_pending(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = 0;
    tcp_connection_t *c = &tcp_conns[sock];
    if (c->used && c->mem && c->rx_len > c->rx_read)
        r = c->rx_len - c->rx_read;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return r;
}

int tcp64_take_error(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int e = tcp_conns[sock].used ? tcp_conns[sock].err : 0;
    if (e) tcp_conns[sock].err = 0;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return e;
}

void tcp64_set_nodelay(int sock, int on)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    if (tcp_conns[sock].used) tcp_conns[sock].nodelay = on ? 1 : 0;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
}

int tcp64_get_peer(int sock, uint32_t *ip, uint16_t *port, uint16_t *lport)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    int ok = c->used && !c->is_listener;
    if (ok) {
        if (ip) *ip = c->remote_ip;
        if (port) *port = c->remote_port;
        if (lport) *lport = c->local_port;
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return ok ? 0 : -1;
}

int tcp64_shutdown(int sock, int how)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    if (!c->used || c->is_listener) {
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
        return -1;
    }
    if (how == 0 || how == 2) {
        c->rx_shutdown = 1;
        c->rx_len = c->rx_read = 0;
    }
    if (how == 1 || how == 2) {
        if ((c->state == TCP_ESTABLISHED) &&
            c->tx_sent == c->tx_len) {
            tcp_start_fin(c, pit64_get_ms());
        } else if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
            c->fin_pending = 1;
            if (c->tx_sent == c->tx_len) tcp_start_fin(c, pit64_get_ms());
            else tcp_flush(c, pit64_get_ms());
        }
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return 0;
}

int tcp64_close(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    tcp_connection_t *c = &tcp_conns[sock];
    if (!c->used) { spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return -1; }
    if (c->is_listener) { tcp_drop_slot(c); spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain(); return 0; }
    c->app_closed = 1;
    uint64_t now = pit64_get_ms();
    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        if (c->tx_sent == c->tx_len) tcp_start_fin(c, now);
        else { c->fin_pending = 1; tcp_flush(c, now); }
    } else if (c->state == TCP_SYN_SENT || c->state == TCP_SYN_RCVD ||
               c->state == TCP_CLOSED) {
        tcp_drop_slot(c);
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return 0;
}

int tcp64_release(int sock)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    if (sock < 0 || sock >= TCP_MAX_CONNECTIONS || !tcp_conns[sock].used) {
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
        return -1;
    }
    tcp_connection_t *c = &tcp_conns[sock];
    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        uint32_t fseq = c->snd_una + (uint32_t)c->tx_len;
        tcp_send_seg_conn(c,
                         TCP_FIN | TCP_ACK, fseq, c->rcv_nxt,
                         tcp_advertised_window(c, 0), NULL, 0, 0, -1);
    }
    tcp_drop_slot(c);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
    return 0;
}

/* 连接级重传/状态定时器（PIT IRQ 内调用）。 */
void net64_tcp_timer(void)
{
    if (!tcp_initialized) return;
    uint64_t now = pit64_get_ms();
    uint64_t tf = spinlock_lock_irqsave(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_connection_t *c = &tcp_conns[i];
        if (!c->used) continue;
        if (c->state == TCP_LISTEN) continue;
        if (c->state == TCP_TIME_WAIT) {
            if (now - c->time_wait_ms >= TCP_TIME_WAIT_MS)
                tcp_drop_slot(c);
            continue;
        }
        if (c->state == TCP_SYN_SENT) {
            if (now - c->syn_sent_ms >= (uint64_t)c->rto_ms) {
                c->retries++;
                if (c->retries > TCP_MAX_RETRIES) {
                    c->err = TCP_ETIMEDOUT;
                    c->state = TCP_CLOSED;
                    tcp_free_mem(c);
                    continue;
                }
                c->syn_retransmitted = 1;
                c->rtt_active = 0;
                tcp_send_seg_conn(c,
                                 TCP_SYN, c->isn, 0, tcp_advertised_window(c, 1), NULL, 0,
                                 1, TCP_RCV_WSCALE);
                c->syn_sent_ms = now;
                c->rto_ms *= 2;
                if (c->rto_ms > TCP_RTO_MAX_MS) c->rto_ms = TCP_RTO_MAX_MS;
            }
            continue;
        }
        if (c->state == TCP_SYN_RCVD) {
            if (now - c->syn_sent_ms >= (uint64_t)c->rto_ms) {
                c->retries++;
                if (c->retries > TCP_MAX_RETRIES) { tcp_drop_slot(c); continue; }
                c->syn_retransmitted = 1;
                tcp_send_seg_conn(c,
                                 TCP_SYN | TCP_ACK, c->isn, c->rcv_nxt,
                                 tcp_advertised_window(c, 1), NULL, 0,
                                 1, c->peer_ws_ok ? TCP_RCV_WSCALE : -1);
                c->syn_sent_ms = now;
                c->rto_ms *= 2;
                if (c->rto_ms > TCP_RTO_MAX_MS) c->rto_ms = TCP_RTO_MAX_MS;
            }
            continue;
        }
        if (c->state == TCP_CLOSED) continue;
        if (c->state == TCP_FIN_WAIT2 && c->app_closed) {
            /* 对端长时间不发 FIN：按最大重试时间回收，防止槽泄漏 */
            if (now - c->fin_sent_ms > 60000ULL)
                tcp_drop_slot(c);
            continue;
        }
        if (c->ack_pending && now >= c->ack_deadline_ms) {
            tcp_send_ack(c);
        }
        if (c->tx_sent > 0 && c->unacked_since_ms &&
            now - c->unacked_since_ms >= (uint64_t)c->rto_ms) {
            c->retries++;
            if (c->retries > TCP_MAX_RETRIES) {
                c->err = TCP_ETIMEDOUT;
                c->state = TCP_CLOSED;
                c->ack_pending = 0;
                tcp_free_mem(c);
                continue;
            }
            int mss = c->peer_mss;
            if (mss < TCP_MSS_MIN) mss = TCP_MSS_MIN;
            int n = c->tx_sent < mss ? c->tx_sent : mss;
            if (c->mem && n > 0)
                tcp_send_seg_conn(c,
                                 TCP_PSH | TCP_ACK, c->snd_una, c->rcv_nxt,
                                 tcp_advertised_window(c, 0),
                                 c->mem->tx, n, 0, -1);
            c->ssthresh = c->cwnd / 2;
            if (c->ssthresh < 2) c->ssthresh = 2;
            c->cwnd = 1;
            c->cwnd_acc = 0;
            c->dup_acks = 0;
            c->in_fast_recovery = 0;
            c->rtt_active = 0;      /* Karn：重传段不计 RTT */
            c->rto_ms *= 2;         /* 指数退避 */
            if (c->rto_ms > TCP_RTO_MAX_MS) c->rto_ms = TCP_RTO_MAX_MS;
            c->unacked_since_ms = now;
            c->last_send_ms = now;
        } else if (c->fin_sent && !c->fin_acked &&
                   now - c->fin_sent_ms >= (uint64_t)c->rto_ms) {
            c->fin_retries++;
            if (c->fin_retries > TCP_MAX_RETRIES) {
                if (c->state == TCP_LAST_ACK) tcp_drop_slot(c);
                else { c->err = TCP_ETIMEDOUT; c->state = TCP_CLOSED; tcp_free_mem(c); }
                continue;
            }
            tcp_send_seg_conn(c,
                             TCP_FIN | TCP_ACK, c->fin_seq, c->rcv_nxt,
                             tcp_advertised_window(c, 0), NULL, 0, 0, -1);
            c->fin_sent_ms = now;
        } else if (c->tx_len > 0 && c->tx_sent == 0 && c->snd_wnd == 0 &&
                   now - c->last_send_ms >= (uint64_t)c->rto_ms) {
            /* 零窗口探测：发 1 字节，对端会回带新窗口的 ACK */
            if (c->mem)
                tcp_send_seg_conn(c,
                                 TCP_ACK, c->snd_una - 1, c->rcv_nxt,
                                 tcp_advertised_window(c, 0),
                                 c->mem->tx, 1, 0, -1);
            c->last_send_ms = now;
        }
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, tf);
}

void tcp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                      uint16_t local_port, uint16_t remote_port, uint8_t code)
{
    if (!tcp_initialized) return;
    int err = TCP_EHOSTUNREACH;
    if (code == 0) err = TCP_ENETUNREACH;
    else if (code == 3) err = TCP_ECONNREFUSED;
    else if (code == 1 || code == 2) err = TCP_EHOSTUNREACH;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_connection_t *c = &tcp_conns[i];
        if (!c->used || c->is_listener) continue;
        if (c->local_port != local_port || c->remote_port != remote_port ||
            c->remote_ip != remote_ip) continue;
        (void)local_ip;
        c->err = err;
        if (c->state == TCP_SYN_SENT) {
            c->state = TCP_CLOSED;
            tcp_free_mem(c);
        }
    }
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    tcp64_tx_drain();
}

void tcp64_handle(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip)
{
    spinlock_lock(&g_tcp_lock);
    tcp64_handle_inner(packet, length, src_ip, dst_ip, 0, 0, 0);
    spinlock_unlock(&g_tcp_lock);
}

void tcp6_handle(const uint8_t *src, const uint8_t *dst,
                 const uint8_t *payload, int len)
{
    spinlock_lock(&g_tcp_lock);
    tcp64_handle_inner(payload, len, 0, 0, 1, src, dst);
    spinlock_unlock(&g_tcp_lock);
}
