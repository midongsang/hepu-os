/* ============================================================================
 * 赫普OS 64位 - UDP（RFC 768）
 * 端口表、每槽 8 深度数据报队列、校验和验证、绑定地址过滤、
 * connect 对端过滤、广播/组播、ICMP 错误上送。
 * ========================================================================== */

#include <stdint.h>
#include "spinlock.h"
#include <stddef.h>

#define UDP_MAX_PORTS 128
#define UDP_DGRAMS 8
#define UDP_DGRAM_MAX 1500

typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length;
    uint16_t checksum;
} __attribute__((packed)) udp_header_t;

typedef struct {
    int used;
    int length;
    uint32_t src_ip;
    uint16_t src_port;
    uint32_t dst_ip;
    uint16_t dst_port;
    uint8_t data[UDP_DGRAM_MAX];
} udp_dgram_t;

typedef struct {
    int used;
    uint16_t port;
    uint32_t bound_ip;       /* 0 = INADDR_ANY */
    uint32_t peer_ip;        /* 0 = unconnected */
    uint16_t peer_port;
    int reuse;
    int error;               /* 待读取的异步错误（正 errno） */
    int head, tail, count;
    udp_dgram_t *q;          /* kmalloc(UDP_DGRAMS * sizeof) */
} udp_socket_t;

static udp_socket_t udp_sockets[UDP_MAX_PORTS];
static int udp_initialized = 0;
static spinlock_t g_udp_lock;
static uint16_t g_udp_ephemeral = 49152;

extern void vga_puts(const char *s);
extern int ip64_send_ex(uint32_t dst_ip, uint8_t protocol, const uint8_t *data,
                        int data_len, uint8_t ttl);
extern uint32_t eth64_get_ip(void);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);

static void udp_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

static uint16_t htons16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

static uint16_t udp_checksum_raw(uint32_t src_ip, uint32_t dst_ip,
                                 const uint8_t *udp_data, int udp_len)
{
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFF;
    sum += src_ip & 0xFFFF;
    sum += (dst_ip >> 16) & 0xFFFF;
    sum += dst_ip & 0xFFFF;
    sum += 17;
    sum += (uint32_t)udp_len;
    for (int i = 0; i < udp_len; i += 2) {
        uint16_t word = (uint16_t)udp_data[i] << 8;
        if (i + 1 < udp_len) word |= udp_data[i + 1];
        sum += word;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)sum;
}

static uint16_t udp_checksum(uint32_t src_ip, uint32_t dst_ip,
                              const uint8_t *udp_data, int udp_len)
{
    uint16_t s = (uint16_t)~udp_checksum_raw(src_ip, dst_ip, udp_data, udp_len);
    return s ? s : 0xFFFF;
}

static int udp_checksum_ok(uint32_t src_ip, uint32_t dst_ip,
                           const uint8_t *udp_data, int udp_len)
{
    return udp_checksum_raw(src_ip, dst_ip, udp_data, udp_len) == 0xFFFF;
}

void udp64_init(void)
{
    spinlock_init(&g_udp_lock);
    for (int i = 0; i < UDP_MAX_PORTS; i++) {
        udp_sockets[i].used = 0;
        udp_sockets[i].q = NULL;
    }
    udp_initialized = 1;
    vga_puts("[UDP64] UDP initialized (queues/checksum/filter)\n");
}

static int udp_port_in_use_locked(uint16_t port, uint32_t ip, int reuse)
{
    for (int i = 0; i < UDP_MAX_PORTS; i++) {
        if (!udp_sockets[i].used || udp_sockets[i].port != port) continue;
        if (reuse && udp_sockets[i].reuse) continue;
        if (ip != 0 && udp_sockets[i].bound_ip != 0 && udp_sockets[i].bound_ip != ip) continue;
        return 1;
    }
    return 0;
}

int udp64_bind_ex(uint16_t port, uint32_t bound_ip, int reuse)
{
    if (!udp_initialized) return -1;
    if (port == 0) {
        for (int k = 0; k < 16384; k++) {
            uint16_t cand = g_udp_ephemeral++;
            if (g_udp_ephemeral < 49152) g_udp_ephemeral = 49152;
            if (!udp_port_in_use_locked(cand, bound_ip, reuse)) { port = cand; break; }
        }
        if (port == 0) return -1;
    }
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    if (udp_port_in_use_locked(port, bound_ip, reuse)) {
        spinlock_unlock_irqrestore(&g_udp_lock, f);
        return -1;
    }
    int slot = -1;
    for (int i = 0; i < UDP_MAX_PORTS; i++) {
        if (!udp_sockets[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        spinlock_unlock_irqrestore(&g_udp_lock, f);
        return -1;
    }
    udp_dgram_t *q = (udp_dgram_t *)kmalloc((uint64_t)UDP_DGRAMS * sizeof(udp_dgram_t));
    if (!q) {
        spinlock_unlock_irqrestore(&g_udp_lock, f);
        return -1;
    }
    udp_sockets[slot].used = 1;
    udp_sockets[slot].port = port;
    udp_sockets[slot].bound_ip = bound_ip;
    udp_sockets[slot].peer_ip = 0;
    udp_sockets[slot].peer_port = 0;
    udp_sockets[slot].reuse = reuse ? 1 : 0;
    udp_sockets[slot].error = 0;
    udp_sockets[slot].head = udp_sockets[slot].tail = udp_sockets[slot].count = 0;
    udp_sockets[slot].q = q;
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return slot;
}

int udp64_bind(uint16_t port)
{
    return udp64_bind_ex(port, 0, 0);
}

int udp64_set_peer(int sock, uint32_t peer_ip, uint16_t peer_port)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    if (!udp_sockets[sock].used) {
        spinlock_unlock_irqrestore(&g_udp_lock, f);
        return -1;
    }
    udp_sockets[sock].peer_ip = peer_ip;
    udp_sockets[sock].peer_port = peer_port;
    udp_sockets[sock].error = 0;
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return 0;
}

int udp64_get_port(int sock)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return -1;
    return (int)udp_sockets[sock].port;
}

int udp64_send_ex(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                  const uint8_t *data, int data_len, uint8_t ttl)
{
    if (!udp_initialized || (!data && data_len > 0) || data_len < 0) return -1;

    uint16_t udp_len = (uint16_t)(8 + data_len);
    if (udp_len < 8 || data_len > 65507) return -1;
    int pkt_len = udp_len;

    /* 栈上最多 1600 字节；大报文走 kmalloc（发送端 socket 限制 <=1472） */
    uint8_t stack_pkt[1600];
    uint8_t *packet = stack_pkt;
    int allocated = 0;
    if (pkt_len > (int)sizeof(stack_pkt)) {
        packet = (uint8_t *)kmalloc((uint64_t)pkt_len);
        if (!packet) return -1;
        allocated = 1;
    }
    udp_header_t *udp = (udp_header_t *)packet;
    udp->src_port = htons16(src_port);
    udp->dst_port = htons16(dst_port);
    udp->length = htons16(udp_len);
    udp->checksum = 0;
    if (data_len > 0) udp_memcpy(packet + 8, data, data_len);

    uint32_t src_ip = eth64_get_ip();
    if (src_ip != 0) {
        udp->checksum = htons16(udp_checksum(src_ip, dst_ip, packet, pkt_len));
    }
    int r = ip64_send_ex(dst_ip, 17, packet, pkt_len, ttl ? ttl : 64);
    if (allocated) kfree(packet);
    return r;
}

int udp64_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
               const uint8_t *data, int data_len)
{
    return udp64_send_ex(dst_ip, src_port, dst_port, data, data_len, 64);
}

static int udp64_recv_inner(int sock, uint8_t *buffer, int max_len,
                            uint32_t *src_ip, uint16_t *src_port,
                            uint32_t *dst_ip, uint16_t *dst_port, int peek)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return -1;
    udp_socket_t *u = &udp_sockets[sock];
    if (!u->used || !u->q) return -1;
    if (u->count == 0) return 0;

    udp_dgram_t *d = &u->q[u->head];
    int len = d->length;
    if (len > max_len) len = max_len;
    if (buffer && len > 0) udp_memcpy(buffer, d->data, len);
    if (src_ip) *src_ip = d->src_ip;
    if (src_port) *src_port = d->src_port;
    if (dst_ip) *dst_ip = d->dst_ip;
    if (dst_port) *dst_port = d->dst_port;

    if (!peek) {
        u->head = (u->head + 1) % UDP_DGRAMS;
        u->count--;
    }
    return len;
}

int udp64_recv(int sock, uint8_t *buffer, int max_len,
               uint32_t *src_ip, uint16_t *src_port)
{
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    int r = udp64_recv_inner(sock, buffer, max_len, src_ip, src_port, 0, 0, 0);
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return r;
}

int udp64_recv_ex(int sock, uint8_t *buffer, int max_len,
                  uint32_t *src_ip, uint16_t *src_port,
                  uint32_t *dst_ip, uint16_t *dst_port, int peek)
{
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    int r = udp64_recv_inner(sock, buffer, max_len, src_ip, src_port,
                             dst_ip, dst_port, peek);
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return r;
}

int udp64_pending(int sock)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    int r = udp_sockets[sock].used && udp_sockets[sock].count > 0;
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return r;
}

int udp64_take_error(int sock)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    int e = 0;
    if (udp_sockets[sock].used) {
        e = udp_sockets[sock].error;
        udp_sockets[sock].error = 0;
    }
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    return e;
}

int udp64_unbind(int sock)
{
    if (!udp_initialized || sock < 0 || sock >= UDP_MAX_PORTS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    int ok = 0;
    udp_dgram_t *q = NULL;
    if (udp_sockets[sock].used) {
        q = udp_sockets[sock].q;
        udp_sockets[sock].q = NULL;
        udp_sockets[sock].used = 0;
        udp_sockets[sock].count = 0;
        ok = 1;
    }
    spinlock_unlock_irqrestore(&g_udp_lock, f);
    if (q) kfree(q);
    return ok ? 0 : -1;
}

static int udp64_handle_inner(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip)
{
    if (length < 8) return 0;
    udp_header_t *udp = (udp_header_t *)packet;
    uint16_t dst_port = htons16(udp->dst_port);
    uint16_t src_port = htons16(udp->src_port);
    int udp_len = htons16(udp->length);
    if (udp_len < 8 || udp_len > length) return 0;
    if (udp->checksum != 0 && !udp_checksum_ok(src_ip, dst_ip, packet, udp_len))
        return 0;
    int data_len = udp_len - 8;
    if (data_len > UDP_DGRAM_MAX) return 0;

    int chosen = -1;
    for (int i = 0; i < UDP_MAX_PORTS; i++) {
        udp_socket_t *u = &udp_sockets[i];
        if (!u->used || u->port != dst_port) continue;
        if (u->bound_ip != 0 && u->bound_ip != dst_ip) continue;
        if (u->peer_ip != 0 && (u->peer_ip != src_ip || u->peer_port != src_port)) continue;
        /* 优先选择已 connect 的精确匹配槽 */
        if (u->peer_ip != 0) { chosen = i; break; }
        if (chosen < 0) chosen = i;
    }
    if (chosen < 0) return 0;

    udp_socket_t *u = &udp_sockets[chosen];
    if (u->count >= UDP_DGRAMS) return 1;   /* 队列满丢弃新包，不覆盖旧数据 */
    udp_dgram_t *d = &u->q[u->tail];
    d->length = data_len;
    d->src_ip = src_ip;
    d->src_port = src_port;
    d->dst_ip = dst_ip;
    d->dst_port = dst_port;
    if (data_len > 0) udp_memcpy(d->data, packet + 8, data_len);
    u->tail = (u->tail + 1) % UDP_DGRAMS;
    u->count++;
    return 1;
}

/* 处理收到的 UDP 包；返回 1 表示已有匹配端口，0 表示可回 ICMP 端口不可达。 */
int udp64_handle(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip)
{
    spinlock_lock(&g_udp_lock);
    int r = udp64_handle_inner(packet, length, src_ip, dst_ip);
    spinlock_unlock(&g_udp_lock);
    return r;
}

void udp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                      uint16_t local_port, uint16_t remote_port, uint8_t code)
{
    if (!udp_initialized) return;
    int err = 111;   /* ECONNREFUSED */
    if (code == 0) err = 101;      /* ENETUNREACH */
    else if (code == 1) err = 113; /* EHOSTUNREACH */
    uint64_t f = spinlock_lock_irqsave(&g_udp_lock);
    for (int i = 0; i < UDP_MAX_PORTS; i++) {
        udp_socket_t *u = &udp_sockets[i];
        if (!u->used || u->port != local_port) continue;
        if (u->bound_ip != 0 && local_ip != 0 && u->bound_ip != local_ip) continue;
        if (u->peer_ip != 0 &&
            (u->peer_ip != remote_ip || u->peer_port != remote_port)) continue;
        u->error = err;
    }
    spinlock_unlock_irqrestore(&g_udp_lock, f);
}
