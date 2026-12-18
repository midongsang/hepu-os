/* ============================================================================
 * 赫普OS 64位 - IPv6 / ICMPv6 / NDP / SLAAC
 * 覆盖：IPv6 首部与扩展头、分片重组、邻居发现(NS/NA/RS/RA)、
 *       无状态地址自动配置、ICMPv6 回显与差错、UDPv6/TCPv6 分发入口。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "spinlock.h"

#define ETH_TYPE_IPV6 0x86DD
#define IP6_HDR_LEN 40
#define IP6_MTU 1500
#define IP6_MAX_PAYLOAD 1460
#define IP6_NEXTHDR_HBH 0
#define IP6_NEXTHDR_TCP 6
#define IP6_NEXTHDR_UDP 17
#define IP6_NEXTHDR_ROUTING 43
#define IP6_NEXTHDR_FRAG 44
#define IP6_NEXTHDR_ESP 50
#define IP6_NEXTHDR_AH 51
#define IP6_NEXTHDR_ICMP6 58
#define IP6_NEXTHDR_NONE 59
#define IP6_NEXTHDR_DSTOPTS 60

#define ICMP6_DST_UNREACH 1
#define ICMP6_PACKET_TOO_BIG 2
#define ICMP6_TIME_EXCEEDED 3
#define ICMP6_PARAM_PROBLEM 4
#define ICMP6_ECHO_REQUEST 128
#define ICMP6_ECHO_REPLY 129
#define ICMP6_MLD_REPORT 131
#define ICMP6_MLD_DONE 132
#define ICMP6_RS 133
#define ICMP6_RA 134
#define ICMP6_NS 135
#define ICMP6_NA 136

#define NDP_CACHE_SIZE 16
#define NDP_REACHABLE_MS 60000
#define NDP_STALE_MS 120000

typedef struct {
    uint8_t  ver_tc_fl[4];
    uint16_t payload_len;
    uint8_t  next_hdr;
    uint8_t  hop_limit;
    uint8_t  src[16];
    uint8_t  dst[16];
} __attribute__((packed)) ip6_hdr_t;

typedef struct {
    uint8_t  type;
    uint8_t  code;
    uint16_t cksum;
    uint8_t  body[8];
} __attribute__((packed)) icmp6_hdr_t;

typedef struct {
    int used;
    uint8_t addr[16];
    uint8_t mac[6];
    int state;              /* 0=incomplete 1=reachable/stale */
    uint64_t updated_ms;
    uint64_t last_ns_ms;
} ndp_entry_t;

typedef struct {
    int used;
    uint8_t src[16], dst[16];
    uint8_t src_mac[6];
    uint32_t id;
    uint16_t total_len;
    uint16_t next_hdr;
    uint16_t have;
    uint16_t want;
    uint8_t data[1600];
    uint8_t bitmap[200];    /* 1600/8 块 */
    uint64_t stamp;
} ip6_reasm_t;

static ndp_entry_t g_ndp[NDP_CACHE_SIZE];
static ip6_reasm_t g_reasm[4];
static uint8_t g_ll[16];
static uint8_t g_global[16];
static uint8_t g_iid[8];
static uint8_t g_prefix[16];
static uint8_t g_router[16];
static int g_has_global = 0;
static int g_has_router = 0;
static uint64_t g_last_rs_ms = 0;
static int g_inited = 0;
static uint8_t g_mac[6];
static uint64_t g_ping_seen_ms = 0;
static uint16_t g_ping_id = 0, g_ping_seq = 0;
static int g_ping_got = 0;
static uint64_t g_tick_ms = 0;
spinlock_t g_ip6_lock;   /* 保留给上层统计/邻居缓存串行化 */

extern void vga_puts(const char *s);
extern int eth64_send(const uint8_t *data, uint32_t length);
extern int eth64_get_mac(uint8_t *mac);
extern uint64_t pit64_get_ms(void);
extern void net64_poll(void);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);
extern void udp6_handle(const uint8_t *src, const uint8_t *dst,
                        const uint8_t *payload, int len);
extern void udp6_icmp_error(const uint8_t *src, const uint8_t *dst,
                            const uint8_t *upper, int upper_len);
extern void tcp6_handle(const uint8_t *src, const uint8_t *dst,
                        const uint8_t *payload, int len);
extern void tcp6_icmp_error(const uint8_t *src, const uint8_t *dst,
                            const uint8_t *upper, int upper_len);
extern void tcp6_timer(void);

static void ip6_memcpy(void *d, const void *s, int n) {
    uint8_t *dd = (uint8_t *)d; const uint8_t *ss = (const uint8_t *)s;
    for (int i = 0; i < n; i++) dd[i] = ss[i];
}
static void ip6_memset(void *d, uint8_t v, int n) {
    uint8_t *dd = (uint8_t *)d; for (int i = 0; i < n; i++) dd[i] = v;
}
static int ip6_memcmp(const void *a, const void *b, int n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (int i = 0; i < n; i++) if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}
static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

int ipv6_addr_is_any(const uint8_t *a) {
    for (int i = 0; i < 16; i++) if (a[i]) return 0;
    return 1;
}
int ipv6_addr_is_loopback(const uint8_t *a) {
    for (int i = 0; i < 15; i++) if (a[i]) return 0;
    return a[15] == 1;
}
int ipv6_addr_is_multicast(const uint8_t *a) { return a[0] == 0xFF; }
int ipv6_addr_is_linklocal(const uint8_t *a) {
    return a[0] == 0xFE && (a[1] & 0xC0) == 0x80;
}
int ipv6_addr_is_v4mapped(const uint8_t *a) {
    for (int i = 0; i < 10; i++) if (a[i]) return 0;
    return a[10] == 0xFF && a[11] == 0xFF;
}
void ipv6_addr_from_v4(uint8_t out[16], uint32_t v4_host) {
    ip6_memset(out, 0, 10); out[10] = 0xFF; out[11] = 0xFF;
    out[12] = (uint8_t)(v4_host >> 24); out[13] = (uint8_t)(v4_host >> 16);
    out[14] = (uint8_t)(v4_host >> 8); out[15] = (uint8_t)v4_host;
}
uint32_t ipv6_addr_to_v4(const uint8_t *a) {
    return ((uint32_t)a[12] << 24) | ((uint32_t)a[13] << 16) |
           ((uint32_t)a[14] << 8) | a[15];
}

/* IPv6 伪首部求和（UDP/TCP/ICMPv6 共用） */
uint32_t ipv6_pseudo_sum(const uint8_t *src, const uint8_t *dst, uint8_t proto, uint32_t len) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; i += 2) {
        sum += rd16(src + i);
        sum += rd16(dst + i);
    }
    sum += proto;
    sum += len;
    return sum;
}
uint16_t ipv6_checksum_finish(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}
static uint16_t ip6_upper_checksum(const uint8_t *src, const uint8_t *dst,
                                   uint8_t proto, const uint8_t *data, int len) {
    uint32_t sum = ipv6_pseudo_sum(src, dst, proto, (uint32_t)len);
    for (int i = 0; i < len; i += 2) {
        uint16_t w = (uint16_t)data[i] << 8;
        if (i + 1 < len) w |= data[i + 1];
        sum += w;
    }
    return ipv6_checksum_finish(sum);
}
static int ip6_upper_checksum_ok(const uint8_t *src, const uint8_t *dst,
                                 uint8_t proto, const uint8_t *data, int len) {
    if (len < 8) return 0;
    uint32_t sum = ipv6_pseudo_sum(src, dst, proto, (uint32_t)len);
    for (int i = 0; i < len; i += 2) {
        uint16_t w = (uint16_t)data[i] << 8;
        if (i + 1 < len) w |= data[i + 1];
        sum += w;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum == 0;
}

static void ip6_format(const uint8_t *a, char *out) {
    static const char *hex = "0123456789abcdef";
    int p = 0;
    for (int g = 0; g < 8; g++) {
        uint16_t v = rd16(a + g * 2);
        int started = 0;
        for (int shift = 12; shift >= 0; shift -= 4) {
            int d = (v >> shift) & 0xF;
            if (d || started || shift == 0) {
                out[p++] = hex[d]; started = 1;
            }
        }
        if (g < 7) out[p++] = ':';
    }
    out[p] = 0;
}

void ipv6_format_addr(const uint8_t *a, char *out) { ip6_format(a, out); }

/* 文本 IPv6 解析（支持 :: 压缩；不支持内嵌 IPv4）。 */
int ipv6_parse_addr(const char *str, uint8_t out[16]) {
    if (!str || !out) return -1;
    uint16_t groups[8]; int ng = 0;
    int dbl = -1;
    const char *p = str;
    if (p[0] == ':' && p[1] == ':') { dbl = 0; p += 2; if (!*p) { ip6_memset(out, 0, 16); return 0; } }
    else if (p[0] == ':') return -1;
    while (*p) {
        uint32_t v = 0; int digits = 0;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) {
            int d = (*p >= '0' && *p <= '9') ? *p - '0' :
                    (*p >= 'a' && *p <= 'f') ? *p - 'a' + 10 : *p - 'A' + 10;
            v = (v << 4) | (uint32_t)d; digits++;
            if (digits > 4) return -1;
            p++;
        }
        if (digits == 0 || ng >= 8) return -1;
        groups[ng++] = (uint16_t)v;
        if (!*p) break;
        if (*p != ':') return -1;
        p++;
        if (*p == ':') { if (dbl >= 0) return -1; dbl = ng; p++; if (!*p) break; }
        else if (!*p) return -1;
    }
    if (dbl < 0 && ng != 8) return -1;
    ip6_memset(out, 0, 16);
    int pos = 0;
    for (int i = 0; i < ng; i++) {
        if (dbl >= 0 && i == dbl) pos = 8 - (ng - i);
        wr16(out + pos * 2, groups[i]); pos++;
    }
    return 0;
}

void ipv6_get_linklocal(uint8_t out[16]) { if (out) ip6_memcpy(out, g_ll, 16); }
int ipv6_get_global(uint8_t out[16]) {
    if (!g_has_global) return -1;
    if (out) ip6_memcpy(out, g_global, 16);
    return 0;
}
int ipv6_has_router(void) { return g_has_router; }
uint64_t ipv6_get_tick_ms(void) { return pit64_get_ms(); }

/* ---------------- NDP 邻居缓存 ---------------- */
static ndp_entry_t *ndp_find(const uint8_t *addr) {
    for (int i = 0; i < NDP_CACHE_SIZE; i++)
        if (g_ndp[i].used && ip6_memcmp(g_ndp[i].addr, addr, 16) == 0) return &g_ndp[i];
    return 0;
}
static ndp_entry_t *ndp_alloc(const uint8_t *addr) {
    ndp_entry_t *e = ndp_find(addr);
    if (e) return e;
    for (int i = 0; i < NDP_CACHE_SIZE; i++)
        if (!g_ndp[i].used) { e = &g_ndp[i]; break; }
    if (!e) {
        e = &g_ndp[0];
        for (int i = 1; i < NDP_CACHE_SIZE; i++)
            if (g_ndp[i].updated_ms < e->updated_ms) e = &g_ndp[i];
    }
    ip6_memset(e, 0, sizeof(*e));
    e->used = 1;
    ip6_memcpy(e->addr, addr, 16);
    return e;
}
static void ndp_learn(const uint8_t *addr, const uint8_t *mac) {
    if (!addr || !mac || ipv6_addr_is_multicast(addr) || ipv6_addr_is_any(addr)) return;
    uint64_t now = pit64_get_ms();
    ndp_entry_t *e = ndp_alloc(addr);
    ip6_memcpy(e->mac, mac, 6);
    e->state = 1;
    e->updated_ms = now;
}

static void ip6_mcast_mac(const uint8_t *addr, uint8_t mac[6]) {
    /* Ethernet 组播映射：33:33 + 目标 IPv6 最后 32 位 */
    mac[0] = 0x33; mac[1] = 0x33;
    mac[2] = addr[12]; mac[3] = addr[13]; mac[4] = addr[14]; mac[5] = addr[15];
}
static int ip6_on_link(const uint8_t *dst) {
    if (ipv6_addr_is_linklocal(dst) || ipv6_addr_is_linklocal(g_ll)) {
        if (ipv6_addr_is_linklocal(dst)) return 1;
    }
    if (g_has_global) {
        int plen = 64;
        for (int i = 0; i < plen / 8; i++)
            if (g_global[i] != dst[i]) return 0;
        return 1;
    }
    return 0;
}

static int ip6_build_frame(const uint8_t *src, const uint8_t *dst,
                           uint8_t next_hdr, const uint8_t *payload, int payload_len,
                           uint8_t hop_limit, uint8_t *frame) {
    if (payload_len < 0 || payload_len > IP6_MAX_PAYLOAD) return -1;
    ip6_memcpy(frame, g_mac, 6);
    ip6_memcpy(frame + 6, g_mac, 6);
    if (ipv6_addr_is_multicast(dst)) {
        ip6_mcast_mac(dst, frame);
    } else {
        /* dst MAC 由调用方填入 frame[0..5] 占位；此处保持 */
    }
    frame[12] = (uint8_t)(ETH_TYPE_IPV6 >> 8);
    frame[13] = (uint8_t)(ETH_TYPE_IPV6 & 0xFF);
    ip6_hdr_t *h = (ip6_hdr_t *)(frame + 14);
    wr32(h->ver_tc_fl, 0x60000000u);
    wr16((uint8_t *)&h->payload_len, (uint16_t)payload_len);
    h->next_hdr = next_hdr;
    h->hop_limit = hop_limit ? hop_limit : 64;
    ip6_memcpy(h->src, src, 16);
    ip6_memcpy(h->dst, dst, 16);
    if (payload_len > 0) ip6_memcpy(frame + 14 + IP6_HDR_LEN, payload, payload_len);
    return 14 + IP6_HDR_LEN + payload_len;
}

/* 发送 NDP NS（直接组播到 solicited-node，无需先解析邻居） */
static int ip6_send_ns_raw(const uint8_t *target, const uint8_t *src_addr, const uint8_t *src_mac) {
    uint8_t pkt[32 + 8];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_NS; pkt[1] = 0;
    ip6_memcpy(pkt + 8, target, 16);
    pkt[24] = 1; pkt[25] = 1;   /* Source Link-Layer Address */
    ip6_memcpy(pkt + 26, src_mac, 6);
    uint8_t dst[16];
    ip6_memset(dst, 0, 16);
    dst[0] = 0xFF; dst[1] = 0x02;
    dst[11] = 0x01; dst[12] = 0xFF;
    dst[13] = target[13]; dst[14] = target[14]; dst[15] = target[15];
    wr16(pkt + 2, ip6_upper_checksum(src_addr, dst, IP6_NEXTHDR_ICMP6, pkt, 32));

    uint8_t frame[14 + IP6_HDR_LEN + 32];
    int flen = ip6_build_frame(src_addr, dst, IP6_NEXTHDR_ICMP6, pkt, 32, 255, frame);
    if (flen < 0) return -1;
    frame[0] = 0x33; frame[1] = 0x33;
    frame[2] = 0xFF; frame[3] = target[13]; frame[4] = target[14]; frame[5] = target[15];
    ip6_memcpy(frame + 6, src_mac, 6);
    return eth64_send(frame, (uint32_t)flen) < 0 ? -1 : 0;
}

static void ip6_send_rs(void) {
    if (!g_inited) return;
    uint8_t pkt[16];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_RS; pkt[1] = 0;
    pkt[8] = 1; pkt[9] = 1; ip6_memcpy(pkt + 10, g_mac, 6);
    uint8_t dst[16];
    ip6_memset(dst, 0, 16);
    dst[0] = 0xFF; dst[1] = 0x02; dst[15] = 2;   /* ff02::2 all-routers */
    wr16(pkt + 2, ip6_upper_checksum(g_ll, dst, IP6_NEXTHDR_ICMP6, pkt, 16));
    uint8_t frame[14 + IP6_HDR_LEN + 16];
    int flen = ip6_build_frame(g_ll, dst, IP6_NEXTHDR_ICMP6, pkt, 16, 255, frame);
    if (flen < 0) return;
    frame[0] = 0x33; frame[1] = 0x33; frame[2] = 0; frame[3] = 0; frame[4] = 0; frame[5] = 2;
    ip6_memcpy(frame + 6, g_mac, 6);
    eth64_send(frame, (uint32_t)flen);
    g_last_rs_ms = pit64_get_ms();
}

/* 原始 IPv6 发包：next_hop 已解析为 MAC。src_override 为空则自动选源。 */
static int ip6_send_resolved(const uint8_t *src_override, const uint8_t *dst,
                             const uint8_t *dst_mac, uint8_t next_hdr,
                             const uint8_t *payload, int payload_len, uint8_t hop_limit) {
    uint8_t src[16];
    if (src_override) ip6_memcpy(src, src_override, 16);
    else if (ipv6_addr_is_multicast(dst) || ipv6_addr_is_linklocal(dst)) ip6_memcpy(src, g_ll, 16);
    else if (g_has_global) ip6_memcpy(src, g_global, 16);
    else return -1;

    uint8_t frame[14 + IP6_HDR_LEN + IP6_MAX_PAYLOAD];
    if (payload_len > IP6_MAX_PAYLOAD) return -90;
    int flen = ip6_build_frame(src, dst, next_hdr, payload, payload_len, hop_limit, frame);
    if (flen < 0) return -1;
    if (ipv6_addr_is_multicast(dst)) ip6_mcast_mac(dst, frame);
    else ip6_memcpy(frame, dst_mac, 6);
    ip6_memcpy(frame + 6, g_mac, 6);
    int r = eth64_send(frame, (uint32_t)flen);
    return r < 0 ? -1 : 0;
}

static int ip6_send_via_ndp(const uint8_t *src_override, const uint8_t *dst,
                            uint8_t next_hdr, const uint8_t *payload, int payload_len,
                            uint8_t hop_limit) {
    if (payload_len < 0 || payload_len > IP6_MAX_PAYLOAD) return -90;
    if (ipv6_addr_is_multicast(dst)) return ip6_send_resolved(src_override, dst, 0, next_hdr, payload, payload_len, hop_limit);
    if (ipv6_addr_is_loopback(dst)) return -1;

    uint8_t src[16];
    if (src_override) ip6_memcpy(src, src_override, 16);
    else if (ipv6_addr_is_linklocal(dst)) ip6_memcpy(src, g_ll, 16);
    else if (g_has_global) ip6_memcpy(src, g_global, 16);
    else return -1;

    uint8_t next_hop[16];
    int onlink = ip6_on_link(dst);
    if (onlink || ipv6_addr_is_linklocal(dst)) {
        ip6_memcpy(next_hop, dst, 16);
    } else if (g_has_router) {
        ip6_memcpy(next_hop, g_router, 16);
    } else {
        /* 没有默认路由：尝试发 RS，再放弃 */
        ip6_send_rs();
        return -1;
    }

    ndp_entry_t *e = ndp_find(next_hop);
    uint64_t now = pit64_get_ms();
    if (!e || e->state != 1 || now - e->updated_ms > NDP_STALE_MS) {
        if (!e || now - e->last_ns_ms > 1000ULL) {
            ip6_send_ns_raw(next_hop, ip6_memcmp(next_hop, g_router, 16) == 0 && g_has_router ? g_ll : src, g_mac);
            e = ndp_find(next_hop);
            if (e) e->last_ns_ms = now;
        }
        /* 等待 NA（有限轮询，避免调用方永久阻塞） */
        for (int attempt = 0; attempt < 40; attempt++) {
            net64_poll();
            e = ndp_find(next_hop);
            if (e && e->state == 1) break;
            for (volatile int d = 0; d < 30000; d++);
        }
        if (!e || e->state != 1) return -2;
    }

    uint8_t src_mac[6];
    ip6_memcpy(src_mac, g_mac, 6);
    (void)src_mac;
    uint8_t frame_mac[6];
    ip6_memcpy(frame_mac, e->mac, 6);
    return ip6_send_resolved(src_override, dst, frame_mac, next_hdr, payload, payload_len, hop_limit);
}

int ipv6_send_ex(const uint8_t *src_override, const uint8_t *dst, uint8_t next_hdr,
                 const uint8_t *payload, int payload_len, uint8_t hop_limit) {
    return ip6_send_via_ndp(src_override, dst, next_hdr, payload, payload_len, hop_limit);
}
int ipv6_send(const uint8_t *dst, uint8_t next_hdr, const uint8_t *payload,
              int payload_len, uint8_t hop_limit) {
    return ipv6_send_ex(0, dst, next_hdr, payload, payload_len, hop_limit);
}

/* ---------------- ICMPv6 发送 ---------------- */
static void icmp6_echo_reply(const uint8_t *src, const uint8_t *dst, const uint8_t *req, int len) {
    if (len > IP6_MAX_PAYLOAD) len = IP6_MAX_PAYLOAD;
    uint8_t reply[IP6_MAX_PAYLOAD];
    ip6_memcpy(reply, req, len);
    reply[0] = ICMP6_ECHO_REPLY; reply[1] = 0; reply[2] = 0; reply[3] = 0;
    wr16(reply + 2, ip6_upper_checksum(dst, src, IP6_NEXTHDR_ICMP6, reply, len));
    /* 响应源地址 = 原请求目的地址（可能为全局/链路本地） */
    ipv6_send_ex(dst, src, IP6_NEXTHDR_ICMP6, reply, len, 64);
}

/* 构造 ICMPv6 差错：嵌入原 IPv6 头 + 尽可能多上层数据 */
void icmp6_send_error(uint8_t type, uint8_t code, const uint8_t *from,
                      const uint8_t *to, uint8_t orig_next, const uint8_t *orig_payload,
                      int orig_len) {
    if (ipv6_addr_is_multicast(to) || ipv6_addr_is_any(to)) return;
    uint8_t pkt[8 + 40 + 1232];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = type; pkt[1] = code; pkt[2] = pkt[3] = 0;
    int off = 8;
    ip6_hdr_t *h = (ip6_hdr_t *)(pkt + off);
    wr32(h->ver_tc_fl, 0x60000000u);
    int emb_len = orig_len > 1232 ? 1232 : (orig_len < 0 ? 0 : orig_len);
    wr16((uint8_t *)&h->payload_len, (uint16_t)emb_len);
    h->next_hdr = orig_next;
    h->hop_limit = 64;
    ip6_memcpy(h->src, to, 16);
    ip6_memcpy(h->dst, from, 16);
    off += 40;
    if (emb_len > 0) ip6_memcpy(pkt + off, orig_payload, emb_len);
    off += emb_len;
    wr16(pkt + 2, ip6_upper_checksum(from, to, IP6_NEXTHDR_ICMP6, pkt, off));
    ipv6_send_ex(from, to, IP6_NEXTHDR_ICMP6, pkt, off, 64);
}

void icmp6_send_port_unreachable(const uint8_t *from, const uint8_t *to,
                                 const uint8_t *orig_payload, int orig_len) {
    icmp6_send_error(ICMP6_DST_UNREACH, 4 /* port unreachable */, from, to,
                     IP6_NEXTHDR_UDP, orig_payload, orig_len);
}

/* ---------------- ICMPv6 接收 ---------------- */
static void ndp_input(uint8_t type, uint8_t *pkt, int len, const uint8_t *src,
                      const uint8_t *dst, const uint8_t *src_mac, uint8_t hop_limit) {
    (void)dst;
    if (!ip6_upper_checksum_ok(src, dst, IP6_NEXTHDR_ICMP6, pkt, len)) return;

    if (type == ICMP6_NS) {
        if (len < 24) return;
        const uint8_t *target = pkt + 8;
        /* 学习源链路层地址选项 */
        int off = 24;
        while (off + 2 <= len) {
            int olen = pkt[off + 1] * 8;
            if (olen == 0 || off + olen > len) break;
            if (pkt[off] == 1 && olen >= 8) ndp_learn(src, pkt + off + 2);
            off += olen;
        }
        int mine = (ip6_memcmp(target, g_ll, 16) == 0) ||
                   (g_has_global && ip6_memcmp(target, g_global, 16) == 0);
        if (!mine) return;
        uint8_t na[32];
        ip6_memset(na, 0, sizeof(na));
        na[0] = ICMP6_NA; na[1] = 0;
        wr32(na + 4, 0x60000000u);  /* Solicited + Override */
        ip6_memcpy(na + 8, target, 16);
        na[24] = 2; na[25] = 1; ip6_memcpy(na + 26, g_mac, 6);
        uint8_t na_dst[16];
        int to_mcast = ipv6_addr_is_any(src);
        if (to_mcast) {
            ip6_memset(na_dst, 0, 16);
            na_dst[0] = 0xFF; na_dst[1] = 0x02; na_dst[15] = 1;
        } else ip6_memcpy(na_dst, src, 16);
        wr16(na + 2, ip6_upper_checksum(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32));
        /* 延迟极短直接发：如果邻居缓存尚缺则退化为组播 */
        int r = ipv6_send_ex(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32, 255);
        if (r < 0 && !to_mcast) {
            na_dst[0] = 0xFF; na_dst[1] = 0x02;
            ip6_memset(na_dst + 2, 0, 13); na_dst[15] = 1;
            wr16(na + 2, ip6_upper_checksum(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32));
            ipv6_send_ex(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32, 255);
        }
        (void)src_mac; (void)hop_limit;
    } else if (type == ICMP6_NA) {
        if (len < 24) return;
        const uint8_t *target = pkt + 8;
        uint8_t mac[6];
        int have_mac = 0;
        int off = 24;
        while (off + 2 <= len) {
            int olen = pkt[off + 1] * 8;
            if (olen == 0 || off + olen > len) break;
            if (pkt[off] == 2 && olen >= 8) { ip6_memcpy(mac, pkt + off + 2, 6); have_mac = 1; }
            off += olen;
        }
        if (have_mac) ndp_learn(target, mac);
        else if (src_mac) ndp_learn(target, src_mac);
    } else if (type == ICMP6_RA) {
        if (hop_limit != 255 || len < 16) return;
        int router_life = rd16(pkt + 6);
        /* 学习源链路层地址 */
        int off = 16;
        int got_prefix = 0;
        uint8_t new_prefix[16] = {0};
        while (off + 2 <= len) {
            int olen = pkt[off + 1] * 8;
            if (olen == 0 || off + olen > len) break;
            if (pkt[off] == 1 && olen >= 8) ndp_learn(src, pkt + off + 2);
            if (pkt[off] == 2 && olen >= 8) { /* Source LL cached already */ }
            if (pkt[off] == 3 && olen >= 32) {
                int plen = pkt[off + 2];
                uint8_t flags = pkt[off + 3];
                uint32_t valid = rd32(pkt + off + 4);
                if ((flags & 0x40) && valid > 0 && plen == 64) {
                    ip6_memcpy(new_prefix, pkt + off + 16, 16);
                    got_prefix = 1;
                }
            }
            off += olen;
        }
        if (router_life > 0) {
            if (!g_has_router || ip6_memcmp(g_router, src, 16) != 0) {
                ip6_memcpy(g_router, src, 16);
                if (src_mac) ndp_learn(src, src_mac);
                g_has_router = 1;
                char b[48]; ip6_format(src, b);
                vga_puts("[IPV6] default router "); vga_puts(b); vga_puts("\n");
            }
        }
        if (got_prefix) {
            uint8_t old[16]; int had = g_has_global; ip6_memcpy(old, g_global, 16);
            ip6_memcpy(g_prefix, new_prefix, 16);
            ip6_memcpy(g_global, new_prefix, 8);
            ip6_memcpy(g_global + 8, g_iid, 8);
            g_has_global = 1;
            if (!had || ip6_memcmp(old, g_global, 16) != 0) {
                char b[48]; ip6_format(g_global, b);
                vga_puts("[IPV6] SLAAC address "); vga_puts(b); vga_puts("/64\n");
            }
        }
    } else if (type == ICMP6_RS) {
        /* 主机角色无需响应 RS */
    }
}

static void icmp6_handle(const uint8_t *src, const uint8_t *dst,
                         const uint8_t *pkt, int len, uint8_t hop_limit,
                         const uint8_t *src_mac) {
    if (len < 4) return;
    if (!ip6_upper_checksum_ok(src, dst, IP6_NEXTHDR_ICMP6, pkt, len)) return;
    uint8_t type = pkt[0], code = pkt[1];
    if (type == ICMP6_ECHO_REQUEST) {
        icmp6_echo_reply(src, dst, pkt, len);
        return;
    }
    if (type == ICMP6_ECHO_REPLY) {
        if (len >= 8) {
            g_ping_id = rd16(pkt + 4);
            g_ping_seq = rd16(pkt + 6);
            g_ping_got = 1;
            g_ping_seen_ms = pit64_get_ms();
        }
        return;
    }
    if (type == ICMP6_NS || type == ICMP6_NA || type == ICMP6_RA || type == ICMP6_RS) {
        ndp_input(type, (uint8_t *)pkt, len, src, dst, src_mac, hop_limit);
        return;
    }
    if (type == ICMP6_DST_UNREACH || type == ICMP6_PACKET_TOO_BIG ||
        type == ICMP6_TIME_EXCEEDED || type == ICMP6_PARAM_PROBLEM) {
        if (len < 8 + 40) return;
        const uint8_t *emb = pkt + 8;
        if ((emb[0] >> 4) != 6) return;
        uint8_t next = emb[6];
        const uint8_t *esrc = emb + 8, *edst = emb + 24;
        const uint8_t *upper = emb + 40;
        int upper_len = len - 8 - 40;
        if (next == IP6_NEXTHDR_UDP) udp6_icmp_error(esrc, edst, upper, upper_len);
        else if (next == IP6_NEXTHDR_TCP) tcp6_icmp_error(esrc, edst, upper, upper_len);
        (void)code;
        return;
    }
    /* MLD 等组播管理报文：主机静默忽略 */
}

/* ---------------- 分片重组 ---------------- */
static void ip6_reasm_gc(uint64_t now) {
    for (int i = 0; i < 4; i++)
        if (g_reasm[i].used && now - g_reasm[i].stamp > 60000ULL) g_reasm[i].used = 0;
}

static void ip6_deliver_upper(uint8_t next, const uint8_t *src, const uint8_t *dst,
                              const uint8_t *payload, int len, uint8_t hop_limit,
                              const uint8_t *src_mac) {
    if (next == IP6_NEXTHDR_ICMP6) icmp6_handle(src, dst, payload, len, hop_limit, src_mac);
    else if (next == IP6_NEXTHDR_UDP) udp6_handle(src, dst, payload, len);
    else if (next == IP6_NEXTHDR_TCP) tcp6_handle(src, dst, payload, len);
    else if (next == IP6_NEXTHDR_NONE) { /* no next header */ }
    else {
        /* 未知上层协议：回 ICMPv6 Parameter Problem */
        icmp6_send_error(ICMP6_PARAM_PROBLEM, 1, dst, src, next, payload, len);
    }
}

static int ip6_reasm_input(const uint8_t *src, const uint8_t *dst,
                           const uint8_t *frag, int len, uint8_t next_hdr,
                           const uint8_t *src_mac) {
    if (len < 8) return 0;
    uint16_t off_flags = rd16(frag + 2);
    uint16_t offset = (uint16_t)((off_flags & 0xFFF8) >> 3) * 8;
    int more = (off_flags & 1) != 0;
    uint32_t id = rd32(frag + 4);
    const uint8_t *data = frag + 8;
    int dlen = len - 8;
    if (offset == 0 && !more) {
        /* 原子分片 */
        ip6_deliver_upper(next_hdr, src, dst, data, dlen, 64, src_mac);
        return 1;
    }
    if (offset + dlen > 1600 || dlen <= 0) return 0;
    uint64_t now = pit64_get_ms();
    ip6_reasm_gc(now);
    ip6_reasm_t *r = 0;
    for (int i = 0; i < 4; i++) {
        if (g_reasm[i].used && g_reasm[i].id == id &&
            ip6_memcmp(g_reasm[i].src, src, 16) == 0 &&
            ip6_memcmp(g_reasm[i].dst, dst, 16) == 0) { r = &g_reasm[i]; break; }
    }
    if (!r) {
        for (int i = 0; i < 4; i++) if (!g_reasm[i].used) { r = &g_reasm[i]; break; }
        if (!r) return 0;
        ip6_memset(r, 0, sizeof(*r));
        r->used = 1; r->id = id; r->next_hdr = next_hdr;
        ip6_memcpy(r->src, src, 16); ip6_memcpy(r->dst, dst, 16);
        if (src_mac) ip6_memcpy(r->src_mac, src_mac, 6);
        r->stamp = now;
    }
    int b0 = offset / 8, bn = (dlen + 7) / 8;
    for (int b = b0; b < b0 + bn && b < 200; b++) {
        if (r->bitmap[b] & 0x80) return 0;  /* 重叠分片拒绝 */
    }
    ip6_memcpy(r->data + offset, data, dlen);
    for (int b = b0; b < b0 + bn && b < 200; b++) r->bitmap[b] = 0x80;
    int end = offset + dlen;
    if (end > r->have) r->have = (uint16_t)end;
    if (!more) { r->total_len = (uint16_t)end; r->want = (uint16_t)((end + 7) / 8); }
    if (r->total_len > 0) {
        int complete = 1;
        for (int b = 0; b < r->want; b++) if (!(r->bitmap[b] & 0x80)) { complete = 0; break; }
        if (complete) {
            uint8_t next = (uint8_t)r->next_hdr;
            uint8_t sm[6]; ip6_memcpy(sm, r->src_mac, 6);
            r->used = 0;
            ip6_deliver_upper(next, src, dst, r->data, r->total_len, 64, sm);
        }
    }
    return 1;
}

void ipv6_handle(const uint8_t *frame, int len) {
    if (len < 14 + IP6_HDR_LEN) return;
    const uint8_t *src_mac = frame + 6;
    const ip6_hdr_t *h = (const ip6_hdr_t *)(frame + 14);
    int version = h->ver_tc_fl[0] >> 4;
    if (version != 6) return;
    int plen = rd16((const uint8_t *)&h->payload_len);
    if (14 + IP6_HDR_LEN + plen > len) return;
    if (h->hop_limit == 0) return;

    const uint8_t *src = h->src, *dst = h->dst;
    /* 目标地址过滤 */
    int for_us = (ip6_memcmp(dst, g_ll, 16) == 0) ||
                 (g_has_global && ip6_memcmp(dst, g_global, 16) == 0);
    if (ipv6_addr_is_multicast(dst)) {
        if (dst[0] == 0xFF && dst[1] == 0x02) {
            int zero2_10 = 1;
            for (int i = 2; i < 11; i++) if (dst[i]) { zero2_10 = 0; break; }
            if (zero2_10 && dst[11] == 0 && dst[12] == 0 && dst[13] == 0 &&
                dst[14] == 0 && dst[15] == 1) {
                for_us = 1;   /* ff02::1 all-nodes */
            } else if (zero2_10 && dst[11] == 1 && dst[12] == 0xFF) {
                /* ff02::1:ffXX:XXXX solicited-node: 检查 IID 低 24 位 */
                if (dst[13] == g_iid[5] && dst[14] == g_iid[6] && dst[15] == g_iid[7])
                    for_us = 1;
            } else if (zero2_10 && dst[11] == 0 && dst[12] == 0 && dst[13] == 0 &&
                       dst[14] == 0 && dst[15] == 2) {
                for_us = 1;   /* all-routers */
            }
        }
    }
    if (!for_us) return;

    const uint8_t *payload = frame + 14 + IP6_HDR_LEN;
    int rem = plen;
    uint8_t next = h->next_hdr;
    int hops = 0;
    while (hops++ < 8) {
        if (next == IP6_NEXTHDR_HBH || next == IP6_NEXTHDR_ROUTING || next == IP6_NEXTHDR_DSTOPTS) {
            if (rem < 8) return;
            int hlen = (payload[1] + 1) * 8;
            if (hlen <= 0 || hlen > rem) return;
            next = payload[0];
            payload += hlen; rem -= hlen;
            continue;
        }
        if (next == IP6_NEXTHDR_FRAG) {
            if (rem < 8) return;
            uint8_t frag_next = payload[0];
            uint16_t off_flags = rd16(payload + 2);
            if ((off_flags & 0xFFF8) == 0 && (off_flags & 1) == 0) {
                /* 原子分片，继续处理 */
                next = frag_next;
                payload += 8; rem -= 8;
                continue;
            }
            ip6_reasm_input(src, dst, payload, rem, frag_next, src_mac);
            return;
        }
        if (next == IP6_NEXTHDR_AH) {
            if (rem < 8) return;
            int ahlen = (payload[1] + 2) * 4;
            if (ahlen <= 0 || ahlen > rem) return;
            next = payload[0];
            payload += ahlen; rem -= ahlen;
            continue;
        }
        if (next == IP6_NEXTHDR_ESP) return;  /* 不解析 IPsec 密文 */
        break;
    }
    if (rem <= 0) return;
    ip6_deliver_upper(next, src, dst, payload, rem, h->hop_limit, src_mac);
}

/* ---------------- 初始化与定时器 ---------------- */
/* 网卡驱动晚于 net64_init 完成初始化；真实 MAC 回写后同步 IPv6 的
 * EUI-64 链路本地地址与源 MAC，避免用硬编码默认 MAC 生成 IID 和组帧。 */
void ipv6_update_mac(const uint8_t *mac) {
    if (!mac) return;
    if (ip6_memcmp(g_mac, mac, 6) == 0) return;
    ip6_memcpy(g_mac, mac, 6);
    g_iid[0] = (uint8_t)(g_mac[0] ^ 0x02);
    g_iid[1] = g_mac[1]; g_iid[2] = g_mac[2];
    g_iid[3] = 0xFF; g_iid[4] = 0xFE;
    g_iid[5] = g_mac[3]; g_iid[6] = g_mac[4]; g_iid[7] = g_mac[5];
    ip6_memcpy(g_ll + 8, g_iid, 8);
    if (g_has_global) ip6_memcpy(g_global + 8, g_iid, 8);
    if (g_inited) {
        char b[48]; ip6_format(g_ll, b);
        vga_puts("[IPV6] link-local updated "); vga_puts(b); vga_puts("/64\n");
        g_last_rs_ms = 0;   /* 允许立即重发 RS（带新源地址） */
    }
}

int ipv6_init(void) {
    spinlock_init(&g_ip6_lock);
    ip6_memset(g_ndp, 0, sizeof(g_ndp));
    ip6_memset(g_reasm, 0, sizeof(g_reasm));
    ip6_memset(g_ll, 0, 16);
    g_ll[0] = 0xFE; g_ll[1] = 0x80;
    eth64_get_mac(g_mac);
    g_iid[0] = (uint8_t)(g_mac[0] ^ 0x02);
    g_iid[1] = g_mac[1]; g_iid[2] = g_mac[2];
    g_iid[3] = 0xFF; g_iid[4] = 0xFE;
    g_iid[5] = g_mac[3]; g_iid[6] = g_mac[4]; g_iid[7] = g_mac[5];
    ip6_memcpy(g_ll + 8, g_iid, 8);
    g_has_global = 0;
    g_has_router = 0;
    g_inited = 1;
    char b[48]; ip6_format(g_ll, b);
    vga_puts("[IPV6] link-local "); vga_puts(b); vga_puts("/64\n");
    ip6_send_rs();
    return 0;
}

void ipv6_timer(void) {
    if (!g_inited) return;
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < NDP_CACHE_SIZE; i++) {
        if (g_ndp[i].used && g_ndp[i].state != 1 && now - g_ndp[i].last_ns_ms > 1000ULL) {
            ip6_send_ns_raw(g_ndp[i].addr, g_ll, g_mac);
            g_ndp[i].last_ns_ms = now;
        }
    }
    ip6_reasm_gc(now);
    if ((!g_has_router || !g_has_global) && now - g_last_rs_ms > 5000ULL) ip6_send_rs();
    /* TCP 状态机由 PIT 每 tick 的 net64_tcp_timer 统一驱动（v4/v6 共用表），此处不再重复调用。 */
    g_tick_ms = now;
}

void ipv6_get_stats(uint8_t out_ll[16], uint8_t out_global[16], int *has_global,
                    uint8_t out_router[16], int *has_router) {
    if (out_ll) ip6_memcpy(out_ll, g_ll, 16);
    if (out_global) ip6_memcpy(out_global, g_global, 16);
    if (has_global) *has_global = g_has_global;
    if (out_router) ip6_memcpy(out_router, g_router, 16);
    if (has_router) *has_router = g_has_router;
}

int icmp6_ping_wait(const uint8_t *dst, uint16_t id, uint16_t seq, int timeout_ms) {
    uint8_t pkt[16];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_ECHO_REQUEST; pkt[1] = 0;
    wr16(pkt + 4, id); wr16(pkt + 6, seq);
    uint8_t src[16];
    if (ipv6_addr_is_linklocal(dst)) ip6_memcpy(src, g_ll, 16);
    else if (g_has_global) ip6_memcpy(src, g_global, 16);
    else if (ipv6_addr_is_loopback(dst)) ip6_memcpy(src, (const uint8_t[]){0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}, 16);
    else return -1;
    if (ipv6_addr_is_loopback(dst)) {
        /* ::1 本地直接构造回显应答结果 */
        g_ping_id = id; g_ping_seq = seq; g_ping_got = 1; g_ping_seen_ms = pit64_get_ms();
        return 0;
    }
    wr16(pkt + 2, ip6_upper_checksum(src, dst, IP6_NEXTHDR_ICMP6, pkt, 16));
    g_ping_got = 0;
    if (ipv6_send_ex(src, dst, IP6_NEXTHDR_ICMP6, pkt, 16, 64) < 0) return -1;
    uint64_t t0 = pit64_get_ms();
    while (pit64_get_ms() - t0 < (uint64_t)timeout_ms) {
        net64_poll();
        if (g_ping_got && g_ping_id == id && g_ping_seq == seq) return 0;
        for (volatile int d = 0; d < 20000; d++);
    }
    return -2;
}
