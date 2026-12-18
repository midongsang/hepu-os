/* ============================================================================
 * 赫普OS 64位 - UDPv6 (RFC 8200)
 * 32 槽、每槽 4 深度队列（惰性 kmalloc）、强制校验和、connect 对端过滤、
 * ICMPv6 差错上送、::1 本地回环短路。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "spinlock.h"

#define UDP6_MAX_PORTS 32
#define UDP6_DGRAMS 4
#define UDP6_DGRAM_MAX 1460
#define UDP6_PAYLOAD_MAX 1452

typedef struct {
    int used;
    int length;
    uint8_t src[16], dst[16];
    uint16_t src_port, dst_port;
    uint8_t data[UDP6_DGRAM_MAX];
} udp6_dgram_t;

typedef struct {
    int used;
    uint16_t port;
    uint8_t bound_ip[16];    /* all-zero = any */
    uint8_t peer_ip[16];
    uint16_t peer_port;
    int peer_set;
    int reuse;
    int error;
    int head, tail, count;
    udp6_dgram_t *q;
} udp6_socket_t;

static udp6_socket_t g_u6[UDP6_MAX_PORTS];
static int g_u6_inited = 0;
static spinlock_t g_u6_lock;
static uint16_t g_u6_ephemeral = 49152;

extern void vga_puts(const char *s);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);
extern uint32_t ipv6_pseudo_sum(const uint8_t *src, const uint8_t *dst,
                                uint8_t proto, uint32_t len);
extern uint16_t ipv6_checksum_finish(uint32_t sum);
extern int ipv6_send_ex(const uint8_t *src, const uint8_t *dst, uint8_t next_hdr,
                        const uint8_t *payload, int payload_len, uint8_t hop_limit);
extern int ipv6_send(const uint8_t *dst, uint8_t next_hdr, const uint8_t *payload,
                     int payload_len, uint8_t hop_limit);
extern void ipv6_get_linklocal(uint8_t out[16]);
extern int ipv6_get_global(uint8_t out[16]);
extern int ipv6_addr_is_any(const uint8_t *a);
extern int ipv6_addr_is_loopback(const uint8_t *a);
extern int ipv6_addr_is_multicast(const uint8_t *a);
extern int ipv6_addr_is_linklocal(const uint8_t *a);
extern void icmp6_send_port_unreachable(const uint8_t *from, const uint8_t *to,
                                        const uint8_t *orig_payload, int orig_len);

static void u6_memcpy(void *d, const void *s, int n) {
    uint8_t *dd = (uint8_t *)d; const uint8_t *ss = (const uint8_t *)s;
    for (int i = 0; i < n; i++) dd[i] = ss[i];
}
static void u6_memset(void *d, uint8_t v, int n) {
    uint8_t *dd = (uint8_t *)d; for (int i = 0; i < n; i++) dd[i] = v;
}
static int u6_eq(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static uint16_t u6_checksum(const uint8_t *src, const uint8_t *dst,
                            const uint8_t *data, int len) {
    uint32_t sum = ipv6_pseudo_sum(src, dst, 17, (uint32_t)len);
    for (int i = 0; i < len; i += 2) {
        uint16_t w = (uint16_t)data[i] << 8;
        if (i + 1 < len) w |= data[i + 1];
        sum += w;
    }
    uint16_t c = ipv6_checksum_finish(sum);
    return c ? c : 0xFFFF;
}
static int u6_checksum_ok(const uint8_t *src, const uint8_t *dst,
                          const uint8_t *data, int len) {
    uint32_t sum = ipv6_pseudo_sum(src, dst, 17, (uint32_t)len);
    for (int i = 0; i < len; i += 2) {
        uint16_t w = (uint16_t)data[i] << 8;
        if (i + 1 < len) w |= data[i + 1];
        sum += w;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum == 0;
}

void udp6_init(void) {
    spinlock_init(&g_u6_lock);
    for (int i = 0; i < UDP6_MAX_PORTS; i++) {
        g_u6[i].used = 0; g_u6[i].q = 0;
    }
    g_u6_inited = 1;
    vga_puts("[UDP6] UDPv6 initialized\n");
}

static int u6_alloc_slot(void) {
    for (int i = 0; i < UDP6_MAX_PORTS; i++) if (!g_u6[i].used) return i;
    return -1;
}

static int u6_port_used(uint16_t port, int reuse) {
    for (int i = 0; i < UDP6_MAX_PORTS; i++) {
        if (!g_u6[i].used || g_u6[i].port != port) continue;
        if (reuse && g_u6[i].reuse) continue;
        return 1;
    }
    return 0;
}

int udp6_bind(uint16_t port, int reuse) {
    if (!g_u6_inited) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_u6_lock);
    if (port == 0) {
        for (int t = 0; t < 1024; t++) {
            uint16_t cand = g_u6_ephemeral++;
            if (g_u6_ephemeral < 49152) g_u6_ephemeral = 49152;
            if (!u6_port_used(cand, 0)) { port = cand; break; }
        }
        if (port == 0) { spinlock_unlock_irqrestore(&g_u6_lock, f); return -1; }
    } else if (u6_port_used(port, reuse)) {
        spinlock_unlock_irqrestore(&g_u6_lock, f); return -1;
    }
    int s = u6_alloc_slot();
    if (s < 0) { spinlock_unlock_irqrestore(&g_u6_lock, f); return -1; }
    udp6_socket_t *u = &g_u6[s];
    u6_memset(u, 0, sizeof(*u));
    u->q = (udp6_dgram_t *)kmalloc(sizeof(udp6_dgram_t) * UDP6_DGRAMS);
    if (!u->q) { spinlock_unlock_irqrestore(&g_u6_lock, f); return -1; }
    u->used = 1;
    u->port = port;
    u->reuse = reuse ? 1 : 0;
    spinlock_unlock_irqrestore(&g_u6_lock, f);
    return s;
}

int udp6_unbind(int sock) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_u6_lock);
    udp6_socket_t *u = &g_u6[sock];
    if (!u->used) { spinlock_unlock_irqrestore(&g_u6_lock, f); return -1; }
    udp6_dgram_t *q = u->q;
    u->used = 0; u->q = 0; u->count = 0;
    spinlock_unlock_irqrestore(&g_u6_lock, f);
    if (q) kfree(q);
    return 0;
}

int udp6_get_port(int sock) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return -1;
    return g_u6[sock].port;
}

int udp6_set_peer(int sock, const uint8_t peer[16], uint16_t port) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used || !peer) return -1;
    g_u6[sock].peer_set = (port != 0) ? 1 : 0;
    if (peer) u6_memcpy(g_u6[sock].peer_ip, peer, 16);
    g_u6[sock].peer_port = port;
    return 0;
}

int udp6_set_bound_ip(int sock, const uint8_t ip[16]) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return -1;
    if (ip) u6_memcpy(g_u6[sock].bound_ip, ip, 16);
    return 0;
}

static void u6_deliver_local(udp6_socket_t *dst, const uint8_t *src, uint16_t sport,
                             const uint8_t *dstaddr, uint16_t dport,
                             const uint8_t *data, int len) {
    if (!dst || !dst->q) return;
    if (dst->peer_set && (dst->peer_port != sport || !u6_eq(dst->peer_ip, src))) return;
    udp6_dgram_t *d = &dst->q[dst->tail];
    /* 当前 UDPv6 接收队列每槽固定 1460B：超长（如 64KB 分片重组后的 UDP）
     * 安全截断，避免越界；IPv6 层仍完整重组与校验。 */
    if (len > UDP6_DGRAM_MAX) len = UDP6_DGRAM_MAX;
    d->length = len;
    u6_memcpy(d->src, src, 16); u6_memcpy(d->dst, dstaddr, 16);
    d->src_port = sport; d->dst_port = dport;
    u6_memcpy(d->data, data, len);
    dst->tail = (dst->tail + 1) % UDP6_DGRAMS;
    if (dst->count == UDP6_DGRAMS) dst->head = (dst->head + 1) % UDP6_DGRAMS;
    else dst->count++;
}

int udp6_sendto_sock(int sock, const uint8_t dst[16], uint16_t dst_port,
                     const uint8_t *data, int len) {
    if (!g_u6_inited || sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return -1;
    if (!dst || dst_port == 0 || len < 0 || len > UDP6_PAYLOAD_MAX) return -90;
    udp6_socket_t *u = &g_u6[sock];
    uint8_t dst_addr[16];
    if (dst) u6_memcpy(dst_addr, dst, 16); else return -1;
    if (u->peer_set) {
        u6_memcpy(dst_addr, u->peer_ip, 16); dst_port = u->peer_port;
    }
    uint16_t sport = u->port;

    if (ipv6_addr_is_loopback(dst_addr)) {
        uint8_t lo[16] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
        /* 本地投递到同端口（非 reuse）或 reuse 槽 */
        for (int i = 0; i < UDP6_MAX_PORTS; i++) {
            if (!g_u6[i].used || g_u6[i].port != dst_port) continue;
            if (i == sock) continue;
            u6_deliver_local(&g_u6[i], lo, sport, lo, dst_port, data, len);
            return len;
        }
        return -111; /* ECONNREFUSED: 无本地监听 */
    }

    uint8_t src_addr[16];
    if (u->bound_ip[0] || !ipv6_addr_is_any(u->bound_ip)) {
        u6_memcpy(src_addr, u->bound_ip, 16);
    } else if (ipv6_addr_is_multicast(dst_addr) || ipv6_addr_is_linklocal(dst_addr)) {
        ipv6_get_linklocal(src_addr);
    } else if (ipv6_get_global(src_addr) != 0) {
        return -101; /* ENETUNREACH */
    }

    uint8_t pkt[8 + UDP6_PAYLOAD_MAX];
    wr16(pkt, sport); wr16(pkt + 2, dst_port);
    wr16(pkt + 4, (uint16_t)(8 + len)); wr16(pkt + 6, 0);
    u6_memcpy(pkt + 8, data, len);
    wr16(pkt + 6, u6_checksum(src_addr, dst_addr, pkt, 8 + len));
    int r = ipv6_send_ex(src_addr, dst_addr, 17, pkt, 8 + len, 64);
    if (r == 0) return len;
    if (r == -2) return -11; /* EAGAIN: 邻居解析中 */
    return r < 0 ? r : -1;
}

int udp6_sendto(int dst_port, const uint8_t dst[16], uint16_t port,
                const uint8_t *data, int len) {
    (void)dst_port;
    return udp6_sendto_sock(dst_port, dst, port, data, len);
}

int udp6_recvfrom(int sock, uint8_t *buf, int max_len, uint8_t src_out[16],
                  uint16_t *sport_out, uint8_t dst_out[16], uint16_t *dport_out,
                  int peek) {
    if (!g_u6_inited || sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_u6_lock);
    udp6_socket_t *u = &g_u6[sock];
    if (u->count <= 0) { spinlock_unlock_irqrestore(&g_u6_lock, f); return 0; }
    udp6_dgram_t *d = &u->q[u->head];
    int n = d->length;
    if (n > max_len) n = max_len;
    if (buf && n > 0) u6_memcpy(buf, d->data, n);
    if (src_out) u6_memcpy(src_out, d->src, 16);
    if (dst_out) u6_memcpy(dst_out, d->dst, 16);
    if (sport_out) *sport_out = d->src_port;
    if (dport_out) *dport_out = d->dst_port;
    if (!peek) {
        u->head = (u->head + 1) % UDP6_DGRAMS;
        u->count--;
    }
    spinlock_unlock_irqrestore(&g_u6_lock, f);
    return n;
}

int udp6_pending(int sock) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return 0;
    return g_u6[sock].count;
}

int udp6_take_error(int sock) {
    if (sock < 0 || sock >= UDP6_MAX_PORTS || !g_u6[sock].used) return 0;
    int e = g_u6[sock].error;
    g_u6[sock].error = 0;
    return e;
}

void udp6_handle(const uint8_t *src, const uint8_t *dst,
                 const uint8_t *payload, int len) {
    if (!g_u6_inited || len < 8) return;
    uint16_t sport = rd16(payload), dport = rd16(payload + 2);
    uint16_t ulen = rd16(payload + 4);
    uint16_t cksum = rd16(payload + 6);
    if (ulen < 8 || ulen > len) return;
    if (cksum == 0) return;  /* IPv6 校验和必填 */
    if (!u6_checksum_ok(src, dst, payload, ulen)) return;

    int found = 0;
    uint64_t f = spinlock_lock_irqsave(&g_u6_lock);
    for (int i = 0; i < UDP6_MAX_PORTS; i++) {
        udp6_socket_t *u = &g_u6[i];
        if (!u->used || u->port != dport) continue;
        if (!ipv6_addr_is_any(u->bound_ip) && !u6_eq(u->bound_ip, dst)) continue;
        if (u->peer_set && (u->peer_port != sport || !u6_eq(u->peer_ip, src))) continue;
        if (u->q) u6_deliver_local(u, src, sport, dst, dport, payload + 8, ulen - 8);
        found = 1;
    }
    spinlock_unlock_irqrestore(&g_u6_lock, f);
    if (!found && !ipv6_addr_is_multicast(dst)) {
        icmp6_send_port_unreachable(dst, src, payload, ulen);
    }
}

void udp6_icmp_error(const uint8_t *orig_src, const uint8_t *orig_dst,
                     const uint8_t *upper, int upper_len) {
    if (!g_u6_inited || upper_len < 8) return;
    uint16_t sport = rd16(upper);
    uint16_t dport = rd16(upper + 2);
    uint64_t f = spinlock_lock_irqsave(&g_u6_lock);
    for (int i = 0; i < UDP6_MAX_PORTS; i++) {
        udp6_socket_t *u = &g_u6[i];
        if (!u->used || u->port != sport) continue;
        if (u->peer_set && (u->peer_port != dport || !u6_eq(u->peer_ip, orig_dst))) continue;
        u->error = 101;  /* ENETUNREACH 类异步错误 */
    }
    spinlock_unlock_irqrestore(&g_u6_lock, f);
    (void)orig_src;
}
