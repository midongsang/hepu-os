/* ============================================================================
 * 赫普OS 64位 - TCP协议（传输控制协议）
 * 简化版：支持三次握手、数据传输、四次挥手
 * ========================================================================== */

#include <stdint.h>
#include "spinlock.h"
#include <stddef.h>

#define TCP_MAX_CONNECTIONS 8
#define TCP_RX_BUF_SIZE (256 * 1024)
#define TCP_RCV_WSCALE 2
#define TCP_TX_BUF_SIZE 4096
#define TCP_WINDOW_SIZE 65535
#define TCP_RTO_MS 1000       /* 初始重传超时 1s */
#define TCP_MAX_RETRIES 12    /* 最大重传次数 */
#define TCP_CWND_INIT 1       /* 初始拥塞窗口 1 MSS */
#define TCP_SSTHRESH_INIT 65535  /* 初始慢启动阈值 */

/* TCP状态 */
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

/* TCP标志 */
#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10
#define TCP_URG 0x20

/* TCP头 */
typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t  data_offset;  /* 高4位=数据偏移, 低4位=保留 */
    uint8_t  flags;
    uint16_t window;
    uint16_t checksum;
    uint16_t urgent_ptr;
} __attribute__((packed)) tcp_header_t;

/* TCP连接 */
typedef struct {
    int used;
    int state;
    uint32_t remote_ip;
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t seq_num;
    uint32_t ack_num;
    uint8_t *rx_buf;           /* kmalloc(TCP_RX_BUF_SIZE)，避免撑爆静态 BSS/页表区 */
    int rx_len;
    int rx_read;
    uint8_t rcv_wscale;        /* 本端通告窗口的缩放因子（SYN 中协商） */
    /* 重传 & 拥塞控制 */
    uint32_t unacked_seq;      /* 未确认的最早序列号 */
    int retries;               /* 当前重传次数 */
    uint64_t last_send_ms;     /* 最后发送时间(ms) */
    int cwnd;                  /* 拥塞窗口(MSS数) */
    int ssthresh;              /* 慢启动阈值 */
    int rtt_est;               /* RTT估计(ms) */
    /* 最近一个未确认数据段的重传副本（简化版单段重传）。 */
    uint8_t tx_pend[1480];
    int tx_pend_len;
    uint8_t tx_pend_flags;
    uint32_t tx_pend_seq;
    int tx_pend_valid;
} tcp_connection_t;

static tcp_connection_t tcp_conns[TCP_MAX_CONNECTIONS];
static int tcp_initialized = 0;
static uint32_t tcp_isn = 0x12345678;  /* 初始序列号 */

/* SB-12: TCP 连接表锁（表级）。
 * 网卡收包走中断上下文 → 锁必须能在中断态获取；对外 API 用 irqsave
 * （普通上下文持锁时关中断，避免"拿着锁被本核收包中断再抢同一把锁"自死锁），
 * tcp64_handle 本身已在中断里，用 plain lock/unlock。
 * 锁粒度：先全表一把，后续可按连接细分。 */
static spinlock_t g_tcp_lock;
static volatile uint32_t g_tcp_lock_contend;   /* 诊断：等待次数 */

extern void vga_puts(const char *s);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);
extern int ip64_send(uint32_t dst_ip, uint8_t protocol, const uint8_t *data, int data_len);
extern uint32_t eth64_get_ip(void);

static void tcp_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

static uint16_t htons16(uint16_t v) { return (v >> 8) | (v << 8); }
static uint32_t htonl32(uint32_t v) {
    return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) |
           ((v & 0xFF0000) >> 8) | ((v & 0xFF000000) >> 24);
}
static uint32_t ntohl32(uint32_t v) { return htonl32(v); }

/* TCP校验和（含伪头部） */
static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip,
                              const uint8_t *tcp_data, int tcp_len)
{
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFF;
    sum += src_ip & 0xFFFF;
    sum += (dst_ip >> 16) & 0xFFFF;
    sum += dst_ip & 0xFFFF;
    sum += 6;  /* TCP协议号 */
    sum += tcp_len;
    for (int i = 0; i < tcp_len; i += 2) {
        uint16_t word = tcp_data[i] << 8;
        if (i + 1 < tcp_len) word |= tcp_data[i + 1];
        sum += word;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum);
}

/* 发送TCP包。seq/ack 取参数，成功后由调用方决定是否推进 seq_num。 */
static int tcp_send_seg(tcp_connection_t *conn, uint8_t flags,
                        uint32_t seq, uint32_t ack,
                        const uint8_t *data, int data_len)
{
    uint8_t packet[1500];
    tcp_header_t *tcp = (tcp_header_t *)packet;
    /* 主动 SYN 带 MSS + Window Scale 选项；其余报文仍在 20 字节基本头。 */
    int opt_len = ((flags & (TCP_SYN | TCP_ACK)) == TCP_SYN) ? 8 : 0;
    int tcp_len = 20 + opt_len + data_len;

    if (tcp_len > 1500) return -1;

    int used = conn->rx_len - conn->rx_read;
    int win = TCP_RX_BUF_SIZE - used;
    if (win < 0) win = 0;
    /* SYN 的窗口字段不缩放；后续段按协商的 rcv_wscale 右移通告。 */
    if (!(flags & TCP_SYN) && conn->rcv_wscale) win >>= conn->rcv_wscale;
    if (win > 65535) win = 65535;

    tcp->src_port = htons16(conn->local_port);
    tcp->dst_port = htons16(conn->remote_port);
    tcp->seq = htonl32(seq);
    tcp->ack = htonl32(ack);
    tcp->data_offset = (uint8_t)(((20 + opt_len) >> 2) << 4);
    tcp->flags = flags;
    tcp->window = htons16((uint16_t)win);
    tcp->checksum = 0;
    tcp->urgent_ptr = 0;
    if (opt_len == 8) {
        packet[20] = 2; packet[21] = 4; packet[22] = 0x05; packet[23] = 0xB4; /* MSS 1460 */
        packet[24] = 1; packet[25] = 3; packet[26] = 3; packet[27] = TCP_RCV_WSCALE; /* NOP+WS */
    }

    if (data && data_len > 0) tcp_memcpy(packet + 20 + opt_len, data, data_len);
    tcp->checksum = htons16(tcp_checksum(eth64_get_ip(), conn->remote_ip, packet, tcp_len));

    int sret = ip64_send(conn->remote_ip, 6, packet, tcp_len);

    /* SYN 被 ARP 未解析阻塞(-2)时, 泵网络收 ARP 应答后重发至多 40 次 */
    if (sret == -2 && (flags & TCP_SYN)) {
        extern void net64_poll(void);
        for (int r = 0; r < 40 && sret == -2; r++) {
            for (int pp = 0; pp < 50; pp++) net64_poll();
            sret = ip64_send(conn->remote_ip, 6, packet, tcp_len);
        }
    }
    return sret;
}

static int tcp_send_packet(tcp_connection_t *conn, uint8_t flags,
                           const uint8_t *data, int data_len)
{
    uint32_t seq0 = conn->seq_num;
    int sret = tcp_send_seg(conn, flags, seq0, conn->ack_num, data, data_len);
    if (sret > 0) {
        if (flags & (TCP_SYN | TCP_FIN)) conn->seq_num++;
        conn->seq_num += data_len;
        if (data_len > 0) {
            extern uint64_t pit64_get_ms(void);
            int copy = data_len;
            if (copy > (int)sizeof(conn->tx_pend)) copy = (int)sizeof(conn->tx_pend);
            if (copy > 0) tcp_memcpy(conn->tx_pend, data, copy);
            conn->tx_pend_len = copy;
            conn->tx_pend_flags = flags;
            conn->tx_pend_seq = seq0;
            conn->tx_pend_valid = (copy == data_len);
            conn->unacked_seq = seq0;
            conn->last_send_ms = pit64_get_ms();
            conn->retries = 0;
        }
    }
    return sret;
}

static void tcp_drop_slot(tcp_connection_t *c)
{
    if (c->rx_buf) {
        kfree(c->rx_buf);
        c->rx_buf = NULL;
    }
    c->used = 0;
    c->state = TCP_CLOSED;
    c->rx_len = 0;
    c->rx_read = 0;
}

/* 初始化TCP */
void tcp64_init(void)
{
    spinlock_init(&g_tcp_lock);
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        tcp_conns[i].rx_buf = NULL;
        tcp_conns[i].used = 0;
        tcp_conns[i].state = TCP_CLOSED;
    }
    tcp_initialized = 1;
    vga_puts("[TCP64] TCP protocol initialized\n");
}

/* 主动连接 */
static int tcp64_connect_inner(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port)
{
    if (!tcp_initialized) return -1;

    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (!tcp_conns[i].used) {
            uint8_t *rxb = (uint8_t *)kmalloc(TCP_RX_BUF_SIZE);
            if (!rxb) return -1;
            tcp_conns[i].rx_buf = rxb;
            tcp_conns[i].used = 1;
            tcp_conns[i].state = TCP_SYN_SENT;
            tcp_conns[i].remote_ip = remote_ip;
            tcp_conns[i].remote_port = remote_port;
            tcp_conns[i].local_port = local_port;
            tcp_conns[i].seq_num = __sync_fetch_and_add(&tcp_isn, 1);
            tcp_conns[i].ack_num = 0;
            tcp_conns[i].rx_len = 0;
            tcp_conns[i].rx_read = 0;
            tcp_conns[i].rcv_wscale = TCP_RCV_WSCALE;
            tcp_conns[i].unacked_seq = 0;
            tcp_conns[i].retries = 0;
            tcp_conns[i].last_send_ms = 0;
            tcp_conns[i].cwnd = TCP_CWND_INIT;
            tcp_conns[i].ssthresh = TCP_SSTHRESH_INIT;
            tcp_conns[i].rtt_est = 0;
            tcp_conns[i].tx_pend_valid = 0;
            tcp_conns[i].tx_pend_len = 0;

            tcp_send_packet(&tcp_conns[i], TCP_SYN, NULL, 0);
            return i;
        }
    }
    return -1;
}

/* 监听端口 */
static int tcp64_listen_inner(uint16_t port)
{
    if (!tcp_initialized) return -1;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (!tcp_conns[i].used) {
            uint8_t *rxb = (uint8_t *)kmalloc(TCP_RX_BUF_SIZE);
            if (!rxb) return -1;
            tcp_conns[i].rx_buf = rxb;
            tcp_conns[i].used = 1;
            tcp_conns[i].state = TCP_LISTEN;
            tcp_conns[i].local_port = port;
            tcp_conns[i].remote_ip = 0;
            tcp_conns[i].remote_port = 0;
            tcp_conns[i].rcv_wscale = 0;
            return i;
        }
    }
    return -1;
}

/* 发送数据 */
static int tcp64_send_inner(int sock, const uint8_t *data, int length)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    if (!tcp_conns[sock].used || tcp_conns[sock].state != TCP_ESTABLISHED) return -1;

    return tcp_send_packet(&tcp_conns[sock], TCP_PSH | TCP_ACK, data, length);
}

/* 接收数据 */
static int tcp64_recv_inner(int sock, uint8_t *buffer, int max_len)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;

    tcp_connection_t *conn = &tcp_conns[sock];
    /* 对端 FIN 后连接可能已标记 closed，但接收缓冲里仍可能有未读正文；
       先交付缓冲数据，再报告连接已关闭。 */
    if (conn->rx_read >= conn->rx_len) {
        return conn->used ? 0 : -1;
    }

    int avail = conn->rx_len - conn->rx_read;
    if (avail > max_len) avail = max_len;
    tcp_memcpy(buffer, conn->rx_buf + conn->rx_read, avail);
    conn->rx_read += avail;
    /* V0.54.12(R4 NET-05): 旧实现只推进 rx_read，rx_len 永不回落，缓冲
       填满一次后新数据在接收分支静默丢弃。取尽则复位，部分取走则把剩余
       未读数据压缩到缓冲头部，腾出接收空间。 */
    if (conn->rx_read >= conn->rx_len) {
        conn->rx_len = 0;
        conn->rx_read = 0;
    }
    /* 注意：这里不再每次把剩余数据搬到缓冲头部。旧逻辑在 4KB 读+大缓冲
       下会对几乎满的接收缓冲反复 memmove（O(n^2)），实测把 40006 从
       380KB/s 拖到 100KB/s。改为移动 rx_read 指针，仅在尾部空间不够时
       在收包路径整理一次。 */
    /* 应用读走数据后立即通告新的接收窗口，否则对端在 64KB 打满后
       永远等不到窗口更新而停发（41MB 更新卡在 5KB 的直接原因）。 */
    if (conn->used && conn->state == TCP_ESTABLISHED)
        tcp_send_packet(conn, TCP_ACK, NULL, 0);
    return avail;
}

/* 关闭连接 */
static int tcp64_close_inner(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    if (!tcp_conns[sock].used) return -1;

    tcp_connection_t *conn = &tcp_conns[sock];
    if (conn->state == TCP_ESTABLISHED) {
        conn->state = TCP_FIN_WAIT1;
        tcp_send_packet(conn, TCP_FIN | TCP_ACK, NULL, 0);
    } else {
        tcp_drop_slot(conn);
    }
    return 0;
}

/* V0.54.12(R4 NET-02): 处理对我方已发数据的确认（RTT/拥塞窗口/重传记账）。
 * 旧代码把这段逻辑嵌在 data_len>0 分支里，纯 ACK（无数据）在 ESTABLISHED
 * 下不匹配任何分支，导致 unacked_seq 不清除、RTT 不更新、拥塞窗口不增长。 */
static void tcp_process_ack(tcp_connection_t *conn, uint32_t ack)
{
    if (conn->unacked_seq && (int32_t)(ack - conn->unacked_seq) >= 0) {
        extern uint64_t pit64_get_ms(void);
        uint64_t now = pit64_get_ms();
        int rtt = (int)(now - conn->last_send_ms);
        if (rtt < 0) rtt = 0;
        if (conn->rtt_est == 0) conn->rtt_est = rtt;
        else conn->rtt_est = (conn->rtt_est * 7 + rtt) / 8;
        conn->unacked_seq = 0;
        conn->retries = 0;
        conn->tx_pend_valid = 0;
        if (conn->cwnd < conn->ssthresh) conn->cwnd++;
    }
}

/* 处理收到的TCP包 */
static void tcp64_handle_inner(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip)
{
    (void)dst_ip;
    if (length < 20) return;

    tcp_header_t *tcp = (tcp_header_t *)packet;
    uint16_t src_port = htons16(tcp->src_port);
    uint16_t dst_port = htons16(tcp->dst_port);
    uint32_t seq = ntohl32(tcp->seq);
    uint32_t ack = ntohl32(tcp->ack);
    int data_offset = (tcp->data_offset >> 4) * 4;
    /* 安全：数据偏移必须是合法 TCP 头长度（最小 20，最大 60）且不超过
     * 报文长度。旧实现不校验，畸形包会得到负 data_len 或把头部当数据，
     * 并据此错误确认序列号。非法报文直接丢弃。 */
    if (data_offset < 20 || data_offset > length) return;
    int data_len = length - data_offset;
    const uint8_t *data = packet + data_offset;

    /* 查找匹配的连接 */
    tcp_connection_t *conn = NULL;
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (tcp_conns[i].used &&
            tcp_conns[i].local_port == dst_port &&
            (tcp_conns[i].state == TCP_LISTEN ||
             (tcp_conns[i].remote_ip == src_ip &&
              tcp_conns[i].remote_port == src_port))) {
            conn = &tcp_conns[i];
            break;
        }
    }

    if (!conn) return;

    switch (conn->state) {
        case TCP_LISTEN:
            if (tcp->flags & TCP_SYN) {
                /* 收到SYN，发送SYN+ACK */
                conn->state = TCP_SYN_RCVD;
                conn->remote_ip = src_ip;
                conn->remote_port = src_port;
                conn->seq_num = __sync_fetch_and_add(&tcp_isn, 1);
                conn->ack_num = seq + 1;
                tcp_send_packet(conn, TCP_SYN | TCP_ACK, NULL, 0);
            }
            break;

        case TCP_SYN_SENT:
            if ((tcp->flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK)) {
                /* 只有对端 SYN-ACK 也带 WS 选项时才启用窗口缩放；QEMU slirp 等
                 * 中间栈不应答 WS，此时必须按未缩放窗口通告。 */
                int peer_ws = 0;
                int oi = 20;
                while (oi + 1 < data_offset) {
                    uint8_t kind = packet[oi];
                    if (kind == 0) break;
                    if (kind == 1) { oi++; continue; }
                    uint8_t olen = packet[oi + 1];
                    if (olen < 2 || oi + olen > data_offset) break;
                    if (kind == 3 && olen == 3) { peer_ws = 1; break; }
                    oi += olen;
                }
                if (!peer_ws) conn->rcv_wscale = 0;
                /* 收到SYN+ACK，发送ACK */
                conn->state = TCP_ESTABLISHED;
                conn->ack_num = seq + 1;
                conn->seq_num = ack;
                tcp_send_packet(conn, TCP_ACK, NULL, 0);
                vga_puts("[TCP64] Connection established\n");
            }
            break;

        case TCP_SYN_RCVD:
            if (tcp->flags & TCP_ACK) {
                conn->state = TCP_ESTABLISHED;
                vga_puts("[TCP64] Connection accepted\n");
            }
            break;

        case TCP_ESTABLISHED: {
            if (tcp->flags & TCP_RST) {
                tcp_drop_slot(conn);
                break;
            }
            if (data_len > 0) {
                int32_t off = (int32_t)(seq - conn->ack_num);
                if (off > 0) {
                    /* 乱序/缺口段：丢弃并立即回重复 ACK，触发对端快速重传。 */
                    tcp_send_packet(conn, TCP_ACK, NULL, 0);
                } else {
                    int skip = -off;
                    if (skip >= data_len) {
                        /* 完整重复段：只回 ACK，不重复入队、不倒退 ack_num。 */
                        tcp_send_packet(conn, TCP_ACK, NULL, 0);
                    } else {
                        data += skip;
                        data_len -= skip;
                        seq += (uint32_t)skip;
                        int used = conn->rx_len - conn->rx_read;
                        int space = TCP_RX_BUF_SIZE - used;
                        int take = data_len < space ? data_len : space;
                        if (take > 0) {
                            /* 尾部放不下时把 [rx_read,rx_len) 压到头部，只整理一次。 */
                            if (conn->rx_len + take > TCP_RX_BUF_SIZE) {
                                if (used > 0)
                                    tcp_memcpy(conn->rx_buf, conn->rx_buf + conn->rx_read, used);
                                conn->rx_len = used;
                                conn->rx_read = 0;
                            }
                            tcp_memcpy(conn->rx_buf + conn->rx_len, data, take);
                            conn->rx_len += take;
                            conn->ack_num += (uint32_t)take;
                        }
                        tcp_send_packet(conn, TCP_ACK, NULL, 0);
                    }
                }
            }
            if (tcp->flags & TCP_FIN) {
                uint32_t fin_seq = seq + (uint32_t)data_len;
                if (fin_seq == conn->ack_num) {
                    conn->ack_num++;
                    conn->state = TCP_CLOSE_WAIT;
                    tcp_send_packet(conn, TCP_ACK, NULL, 0);
                    conn->state = TCP_LAST_ACK;
                    tcp_send_packet(conn, TCP_FIN | TCP_ACK, NULL, 0);
                }
                /* 乱序 FIN 等缺口补齐后由对端重传再处理 */
            }
            if (tcp->flags & TCP_ACK) tcp_process_ack(conn, ack);
            break;
        }

        case TCP_FIN_WAIT1:
            if (tcp->flags & TCP_ACK) {
                conn->state = TCP_FIN_WAIT2;
            }
            break;

        case TCP_FIN_WAIT2:
            if (tcp->flags & TCP_FIN) {
                conn->state = TCP_TIME_WAIT;
                conn->ack_num = seq + 1;
                tcp_send_packet(conn, TCP_ACK, NULL, 0);
                tcp_drop_slot(conn);
            }
            break;

        case TCP_LAST_ACK:
            if (tcp->flags & TCP_ACK) {
                tcp_drop_slot(conn);
            }
            break;
    }
}

/* BSD socket 桥接：查询接收缓冲里是否有未读字节（不消费）。 */
int tcp64_pending(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = 0;
    if (tcp_conns[sock].used && tcp_conns[sock].rx_len > tcp_conns[sock].rx_read)
        r = tcp_conns[sock].rx_len - tcp_conns[sock].rx_read;
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

/* 获取连接状态 */
int tcp64_get_state(int sock)
{
    if (!tcp_initialized || sock < 0 || sock >= TCP_MAX_CONNECTIONS) return -1;
    if (!tcp_conns[sock].used) return TCP_CLOSED;
    return tcp_conns[sock].state;
}

/* TCP定时器：每ms调用一次，检查重传 */
void net64_tcp_timer(void) {
    if (!tcp_initialized) return;
    extern uint64_t pit64_get_ms(void);
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < TCP_MAX_CONNECTIONS; i++) {
        if (!tcp_conns[i].used) continue;
        if (tcp_conns[i].state != TCP_ESTABLISHED) continue;
        if (tcp_conns[i].tx_pend_valid && (now - tcp_conns[i].last_send_ms) > TCP_RTO_MS) {
            tcp_conns[i].retries++;
            if (tcp_conns[i].retries > TCP_MAX_RETRIES) {
                tcp_drop_slot(&tcp_conns[i]);
                continue;
            }
            /* 真实重传最近未确认段（旧实现只调计数不重发）。 */
            tcp_send_seg(&tcp_conns[i], tcp_conns[i].tx_pend_flags,
                         tcp_conns[i].tx_pend_seq, tcp_conns[i].ack_num,
                         tcp_conns[i].tx_pend, tcp_conns[i].tx_pend_len);
            tcp_conns[i].last_send_ms = now;
            tcp_conns[i].ssthresh = tcp_conns[i].cwnd / 2;
            if (tcp_conns[i].ssthresh < 2) tcp_conns[i].ssthresh = 2;
            tcp_conns[i].cwnd = 1;
        }
    }
}

/* SB-12: 对外入口统一持表锁。
 * 收包路径（tcp64_handle）在中断上下文调用，此处用 plain lock ——
 * 中断门已关中断，普通上下文一侧的 irqsave 保证它不会打断持锁代码。 */
int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_connect_inner(remote_ip, remote_port, local_port);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

int tcp64_listen(uint16_t port)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_listen_inner(port);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

int tcp64_send(int sock, const uint8_t *data, int length)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_send_inner(sock, data, length);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

int tcp64_recv(int sock, uint8_t *buffer, int max_len)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_recv_inner(sock, buffer, max_len);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

int tcp64_close(int sock)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    int r = tcp64_close_inner(sock);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return r;
}

/* 一次性短连接释放：已建立时先发 FIN，再立即回收连接槽。
 * 不保留 TIME_WAIT；logd 每条事件一个短连接，不能占满 8 个槽。 */
int tcp64_release(int sock)
{
    uint64_t f = spinlock_lock_irqsave(&g_tcp_lock);
    if (sock < 0 || sock >= TCP_MAX_CONNECTIONS || !tcp_conns[sock].used) {
        spinlock_unlock_irqrestore(&g_tcp_lock, f);
        return -1;
    }
    if (tcp_conns[sock].state == TCP_ESTABLISHED) {
        tcp_send_packet(&tcp_conns[sock], TCP_FIN | TCP_ACK, NULL, 0);
    }
    tcp_drop_slot(&tcp_conns[sock]);
    spinlock_unlock_irqrestore(&g_tcp_lock, f);
    return 0;
}

void tcp64_handle(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip)
{
    spinlock_lock(&g_tcp_lock);       /* 中断上下文：中断已关，plain lock */
    tcp64_handle_inner(packet, length, src_ip, dst_ip);
    spinlock_unlock(&g_tcp_lock);
}
