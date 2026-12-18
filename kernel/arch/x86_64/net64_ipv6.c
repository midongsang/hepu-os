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
#define ICMP6_MLD_QUERY 130
#define ICMP6_MLD_REPORT 131
#define ICMP6_MLD_DONE 132
#define ICMP6_RS 133
#define ICMP6_RA 134
#define ICMP6_NS 135
#define ICMP6_NA 136
#define ICMP6_REDIRECT 137
#define ICMP6_MLD_REPORT_V2 143

/* DAD/地址状态 */
#define IP6_ST_NONE       0
#define IP6_ST_TENTATIVE  1
#define IP6_ST_VALID      2
#define IP6_ST_DUPLICATE  3
#define IP6_ST_DEPRECATED 4
#define IP6_LIFE_INF      0xFFFFFFFFu
#define IP6_REASM_MAX     65535
#define IP6_REASM_BITMAP_BYTES ((IP6_REASM_MAX / 8) + 1)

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
    uint8_t *data;          /* 65536B 动态缓冲（64KB 重组） */
    uint8_t *bitmap;        /* 8192B，按 8 字节块标记 */
    uint64_t stamp;
} ip6_reasm_t;

typedef struct {
    int used;
    uint8_t dst[16];
    uint8_t target[16];
    uint64_t stamp;
} ip6_redirect_t;

static ndp_entry_t g_ndp[NDP_CACHE_SIZE];
static ip6_reasm_t g_reasm[4];
static uint8_t g_ll[16];
static uint8_t g_global[16];
static uint8_t g_iid[8];
static uint8_t g_prefix[16];
static uint8_t g_router[16];
static int g_has_global = 0;
static int g_has_router = 0;
static int g_ll_state = IP6_ST_NONE;
static int g_global_state = IP6_ST_NONE;
static uint64_t g_dad_ll_due = 0;
static uint64_t g_dad_global_due = 0;
static uint64_t g_global_valid_until = 0;
static uint64_t g_global_pref_until = 0;
static uint64_t g_router_until = 0;
static uint8_t g_rdnss[2][16];
static uint64_t g_rdnss_until[2];
static int g_rdnss_count = 0;
static ip6_redirect_t g_redirects[4];
static uint32_t g_reasm_ok = 0, g_reasm_fail = 0, g_reasm_last_len = 0;
static uint16_t g_reasm_last_next = 0;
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
extern int ipv6_send_ex(const uint8_t *src_override, const uint8_t *dst, uint8_t next_hdr,
                        const uint8_t *payload, int payload_len, uint8_t hop_limit);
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

void ipv6_get_linklocal(uint8_t out[16]) {
    if (!out) return;
    if (g_ll_state != IP6_ST_VALID) { ip6_memset(out, 0, 16); return; }
    ip6_memcpy(out, g_ll, 16);
}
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

static void ip6_puts_dec(uint32_t v) {
    char b[12]; int i = 0;
    if (!v) { vga_puts("0"); return; }
    while (v && i < 11) { b[i++] = (char)('0' + (v % 10)); v /= 10; }
    char out[12]; int j = 0;
    while (i > 0) out[j++] = b[--i];
    out[j] = 0; vga_puts(out);
}
static void ip6_log_addr(const char *tag, const uint8_t *addr, const char *suffix) {
    char b[48]; ip6_format(addr, b);
    vga_puts(tag); vga_puts(b);
    if (suffix) vga_puts(suffix);
    vga_puts("\n");
}

/* ---------------- MLDv2 (RFC 3810) ---------------- */
static int ip6_solicited_group(const uint8_t addr[16], uint8_t out[16]) {
    ip6_memset(out, 0, 16);
    out[0] = 0xFF; out[1] = 0x02;
    out[11] = 0x01; out[12] = 0xFF;
    out[13] = addr[13]; out[14] = addr[14]; out[15] = addr[15];
    return 0;
}
static int ip6_mld_collect_groups(uint8_t groups[4][16]) {
    int n = 0;
    ip6_memset(groups[0], 0, 16);
    groups[0][0] = 0xFF; groups[0][1] = 0x02; groups[0][15] = 0x01; /* ff02::1 */
    n = 1;
    if (g_ll_state != IP6_ST_NONE) {
        ip6_solicited_group(g_ll, groups[n++]);
    }
    if (g_global_state != IP6_ST_NONE) {
        uint8_t sg[16];
        ip6_solicited_group(g_global, sg);
        int dup = 0;
        for (int i = 0; i < n; i++) if (ip6_memcmp(groups[i], sg, 16) == 0) dup = 1;
        if (!dup && n < 4) ip6_memcpy(groups[n++], sg, 16);
    }
    return n;
}
static void ip6_mld_send_groups(uint8_t groups[4][16], int count) {
    if (g_ll_state != IP6_ST_VALID) return;
    if (count < 0) count = 0;
    if (count > 4) count = 4;
    uint8_t icmp[8 + 4 * 24];
    ip6_memset(icmp, 0, sizeof(icmp));
    icmp[0] = ICMP6_MLD_REPORT_V2;
    icmp[1] = 0;
    wr16(icmp + 6, (uint16_t)count);
    int off = 8;
    for (int i = 0; i < count; i++) {
        icmp[off] = 1; /* MODE_IS_EXCLUDE, 无源过滤 */
        icmp[off + 1] = 0;
        ip6_memcpy(icmp + off + 4, groups[i], 16);
        off += 24;
    }
    uint8_t dst[16];
    ip6_memset(dst, 0, 16);
    dst[0] = 0xFF; dst[1] = 0x02; dst[15] = 0x16; /* ff02::16 all MLDv2 routers */
    wr16(icmp + 2, ip6_upper_checksum(g_ll, dst, IP6_NEXTHDR_ICMP6, icmp, off));
    uint8_t buf[8 + sizeof(icmp)];
    ip6_memset(buf, 0, sizeof(buf));
    /* Hop-by-Hop: Router Alert (option type 5, len 2, value 0) + PadN */
    buf[0] = IP6_NEXTHDR_ICMP6; buf[1] = 0;
    buf[2] = 5; buf[3] = 2; buf[4] = 0; buf[5] = 0;
    buf[6] = 1; buf[7] = 0;
    ip6_memcpy(buf + 8, icmp, off);
    ipv6_send_ex(g_ll, dst, IP6_NEXTHDR_HBH, buf, 8 + off, 1);
    vga_puts("[IPV6] MLDv2 report groups=");
    ip6_puts_dec((uint32_t)count);
    vga_puts("\n");
}
static void ip6_mld_report_all(void) {
    uint8_t groups[4][16];
    int n = ip6_mld_collect_groups(groups);
    ip6_mld_send_groups(groups, n);
}
static void ip6_mld_report_group(const uint8_t group[16]) {
    uint8_t groups[4][16];
    ip6_memset(groups[0], 0, 16);
    ip6_memcpy(groups[0], group, 16);
    ip6_mld_send_groups(groups, 1);
}
static void ip6_mld_query_input(const uint8_t *pkt, int len) {
    if (len < 24 || pkt[0] != ICMP6_MLD_QUERY) return;
    if (g_ll_state != IP6_ST_VALID) return;
    const uint8_t *group = pkt + 8;
    if (ipv6_addr_is_any(group)) {
        ip6_mld_report_all();
        return;
    }
    uint8_t groups[4][16];
    int n = ip6_mld_collect_groups(groups);
    for (int i = 0; i < n; i++) {
        if (ip6_memcmp(groups[i], group, 16) == 0) {
            ip6_mld_report_group(group);
            return;
        }
    }
    /* 未加入的组不回应（RFC 3810 7.3.2） */
}

/* ---------------- DAD 与地址状态 ---------------- */
static void ip6_send_dad_ns(const uint8_t target[16]) {
    uint8_t pkt[24];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_NS; pkt[1] = 0;
    ip6_memcpy(pkt + 8, target, 16);
    uint8_t dst[16], unspec[16];
    ip6_memset(dst, 0, 16);
    ip6_memset(unspec, 0, 16);
    dst[0] = 0xFF; dst[1] = 0x02;
    dst[11] = 0x01; dst[12] = 0xFF;
    dst[13] = target[13]; dst[14] = target[14]; dst[15] = target[15];
    wr16(pkt + 2, ip6_upper_checksum(unspec, dst, IP6_NEXTHDR_ICMP6, pkt, 24));
    uint8_t frame[14 + IP6_HDR_LEN + 24];
    int flen = ip6_build_frame(unspec, dst, IP6_NEXTHDR_ICMP6, pkt, 24, 255, frame);
    if (flen < 0) return;
    frame[0] = 0x33; frame[1] = 0x33;
    frame[2] = 0xFF; frame[3] = target[13]; frame[4] = target[14]; frame[5] = target[15];
    ip6_memcpy(frame + 6, g_mac, 6);
    eth64_send(frame, (uint32_t)flen);
}
static void ip6_dad_arm_ll(void) {
    g_ll_state = IP6_ST_TENTATIVE;
    g_dad_ll_due = pit64_get_ms() + 1000ULL;
    ip6_send_dad_ns(g_ll);
    ip6_log_addr("[IPV6] DAD probe ", g_ll, " (link-local)");
}
static void ip6_dad_arm_global(void) {
    g_global_state = IP6_ST_TENTATIVE;
    g_has_global = 0;
    g_dad_global_due = pit64_get_ms() + 1000ULL;
    ip6_send_dad_ns(g_global);
    ip6_log_addr("[IPV6] DAD probe ", g_global, " (global)");
}
static int ip6_dad_conflict(const uint8_t target[16]) {
    if (g_ll_state == IP6_ST_TENTATIVE && ip6_memcmp(target, g_ll, 16) == 0) {
        g_ll_state = IP6_ST_DUPLICATE;
        g_has_global = 0; g_global_state = IP6_ST_NONE;
        g_has_router = 0; g_router_until = 0;
        ip6_log_addr("[IPV6] DAD duplicate ", g_ll, " (link-local)");
        return 1;
    }
    if (g_global_state == IP6_ST_TENTATIVE && ip6_memcmp(target, g_global, 16) == 0) {
        g_global_state = IP6_ST_DUPLICATE;
        g_has_global = 0;
        ip6_log_addr("[IPV6] DAD duplicate ", g_global, " (global)");
        return 1;
    }
    return 0;
}
static int ip6_redirect_lookup(const uint8_t dst[16], uint8_t target_out[16]) {
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < 4; i++) {
        if (!g_redirects[i].used) continue;
        if (now - g_redirects[i].stamp > 600000ULL) { g_redirects[i].used = 0; continue; }
        if (ip6_memcmp(g_redirects[i].dst, dst, 16) == 0) {
            if (target_out) ip6_memcpy(target_out, g_redirects[i].target, 16);
            return 1;
        }
    }
    return 0;
}
static void ip6_redirect_store(const uint8_t dst[16], const uint8_t target[16]) {
    uint64_t now = pit64_get_ms();
    int slot = -1;
    for (int i = 0; i < 4; i++) {
        if (g_redirects[i].used && ip6_memcmp(g_redirects[i].dst, dst, 16) == 0) { slot = i; break; }
        if (!g_redirects[i].used && slot < 0) slot = i;
    }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < 4; i++)
            if (g_redirects[i].stamp < g_redirects[slot].stamp) slot = i;
    }
    g_redirects[slot].used = 1;
    ip6_memcpy(g_redirects[slot].dst, dst, 16);
    ip6_memcpy(g_redirects[slot].target, target, 16);
    g_redirects[slot].stamp = now;
}
static void ip6_redirect_clear_all(void) {
    for (int i = 0; i < 4; i++) g_redirects[i].used = 0;
}

static void ip6_rdnss_update(const uint8_t *addr, uint32_t life, uint64_t now) {
    int slot = -1;
    for (int i = 0; i < g_rdnss_count && i < 2; i++) {
        if (ip6_memcmp(g_rdnss[i], addr, 16) == 0) { slot = i; break; }
    }
    if (life == 0) {
        if (slot >= 0) {
            for (int i = slot; i < g_rdnss_count - 1; i++) {
                ip6_memcpy(g_rdnss[i], g_rdnss[i + 1], 16);
                g_rdnss_until[i] = g_rdnss_until[i + 1];
            }
            g_rdnss_count--;
            ip6_log_addr("[IPV6] RDNSS removed ", addr, "");
        }
        return;
    }
    if (slot < 0) {
        if (g_rdnss_count < 2) slot = g_rdnss_count++;
        else { slot = 0; }
    }
    ip6_memcpy(g_rdnss[slot], addr, 16);
    g_rdnss_until[slot] = (life == IP6_LIFE_INF) ? ~0ULL : now + (uint64_t)life * 1000ULL;
    char b[48]; ip6_format(addr, b);
    vga_puts("[IPV6] RDNSS "); vga_puts(b);
    vga_puts(" life="); ip6_puts_dec(life == IP6_LIFE_INF ? 0xFFFFFFFFu : life);
    vga_puts("\n");
}

static int icmp6_redirect_input(const uint8_t *src, const uint8_t *pkt, int len, uint8_t hop_limit) {
    if (hop_limit != 255 || len < 40 || pkt[1] != 0) return 0;
    if (!g_has_router || ip6_memcmp(src, g_router, 16) != 0) return 0;
    const uint8_t *target = pkt + 8;
    const uint8_t *dst = pkt + 24;
    if (ipv6_addr_is_any(target) || ipv6_addr_is_multicast(target)) return 0;
    if (ipv6_addr_is_any(dst) || ipv6_addr_is_multicast(dst)) return 0;
    if (ip6_memcmp(target, g_ll, 16) == 0) return 0;
    if (g_global_state != IP6_ST_NONE && ip6_memcmp(target, g_global, 16) == 0) return 0;
    if (!ipv6_addr_is_linklocal(target) && !ip6_on_link(target)) return 0;
    uint8_t mac[6]; int have_mac = 0;
    int off = 40;
    while (off + 2 <= len) {
        int olen = pkt[off + 1] * 8;
        if (olen == 0 || off + olen > len) break;
        if (pkt[off] == 2 && olen >= 8) { ip6_memcpy(mac, pkt + off + 2, 6); have_mac = 1; }
        off += olen;
    }
    if (have_mac) ndp_learn(target, mac);
    ip6_redirect_store(dst, target);
    char d[48], t[48];
    ip6_format(dst, d); ip6_format(target, t);
    vga_puts("[IPV6] redirect "); vga_puts(d); vga_puts(" via "); vga_puts(t); vga_puts("\n");
    return 1;
}

static void ip6_send_rs(void) {
    if (!g_inited || g_ll_state == IP6_ST_DUPLICATE) return;
    uint8_t src[16];
    if (g_ll_state == IP6_ST_VALID) ip6_memcpy(src, g_ll, 16);
    else ip6_memset(src, 0, 16);
    uint8_t pkt[16];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_RS; pkt[1] = 0;
    pkt[8] = 1; pkt[9] = 1; ip6_memcpy(pkt + 10, g_mac, 6);
    uint8_t dst[16];
    ip6_memset(dst, 0, 16);
    dst[0] = 0xFF; dst[1] = 0x02; dst[15] = 2;   /* ff02::2 all-routers */
    wr16(pkt + 2, ip6_upper_checksum(src, dst, IP6_NEXTHDR_ICMP6, pkt, 16));
    uint8_t frame[14 + IP6_HDR_LEN + 16];
    int flen = ip6_build_frame(src, dst, IP6_NEXTHDR_ICMP6, pkt, 16, 255, frame);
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
    else if (ipv6_addr_is_multicast(dst) || ipv6_addr_is_linklocal(dst)) {
        if (g_ll_state != IP6_ST_VALID) return -1;
        ip6_memcpy(src, g_ll, 16);
    } else if (g_has_global) ip6_memcpy(src, g_global, 16);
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
    else if (ipv6_addr_is_linklocal(dst)) {
        if (g_ll_state != IP6_ST_VALID) return -1;
        ip6_memcpy(src, g_ll, 16);
    } else if (g_has_global) ip6_memcpy(src, g_global, 16);
    else return -1;

    uint8_t next_hop[16];
    uint8_t rt[16];
    int onlink = ip6_on_link(dst);
    if (onlink || ipv6_addr_is_linklocal(dst)) {
        ip6_memcpy(next_hop, dst, 16);
    } else if (ip6_redirect_lookup(dst, rt) &&
               (ipv6_addr_is_linklocal(rt) || ip6_on_link(rt))) {
        ip6_memcpy(next_hop, rt, 16);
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
            const uint8_t *ns_src = src;
            if (ipv6_addr_is_linklocal(next_hop) && g_ll_state == IP6_ST_VALID) ns_src = g_ll;
            ip6_send_ns_raw(next_hop, ns_src, g_mac);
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
        int off = 24;
        while (off + 2 <= len) {
            int olen = pkt[off + 1] * 8;
            if (olen == 0 || off + olen > len) break;
            if (pkt[off] == 1 && olen >= 8) ndp_learn(src, pkt + off + 2);
            off += olen;
        }
        /* 仅对已通过 DAD 的地址应答 NA（tentative/duplicate 不应答） */
        int mine = (g_ll_state == IP6_ST_VALID && ip6_memcmp(target, g_ll, 16) == 0) ||
                   (g_has_global && ip6_memcmp(target, g_global, 16) == 0);
        if (!mine) return;
        uint8_t na[32];
        ip6_memset(na, 0, sizeof(na));
        na[0] = ICMP6_NA; na[1] = 0;
        wr32(na + 4, 0x60000000u);
        ip6_memcpy(na + 8, target, 16);
        na[24] = 2; na[25] = 1; ip6_memcpy(na + 26, g_mac, 6);
        uint8_t na_dst[16];
        int to_mcast = ipv6_addr_is_any(src);
        if (to_mcast) {
            ip6_memset(na_dst, 0, 16);
            na_dst[0] = 0xFF; na_dst[1] = 0x02; na_dst[15] = 1;
        } else ip6_memcpy(na_dst, src, 16);
        wr16(na + 2, ip6_upper_checksum(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32));
        int r = ipv6_send_ex(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32, 255);
        if (r < 0 && !to_mcast) {
            na_dst[0] = 0xFF; na_dst[1] = 0x02;
            ip6_memset(na_dst + 2, 0, 13); na_dst[15] = 1;
            wr16(na + 2, ip6_upper_checksum(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32));
            ipv6_send_ex(target, na_dst, IP6_NEXTHDR_ICMP6, na, 32, 255);
        }
        (void)src_mac; (void)hop_limit;
        return;
    }
    if (type == ICMP6_NA) {
        if (len < 24 || hop_limit != 255) return;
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
        /* DAD 冲突检测：对 tentative 地址的 NA 视为地址重复 */
        if (ip6_dad_conflict(target)) return;
        if (have_mac) ndp_learn(target, mac);
        else if (src_mac) ndp_learn(target, src_mac);
        return;
    }
    if (type == ICMP6_RA) {
        if (hop_limit != 255 || len < 16) return;
        uint64_t now = pit64_get_ms();
        uint32_t router_life = rd16(pkt + 6);
        int got_prefix = 0;
        uint8_t cand_prefix[16] = {0};
        uint32_t cand_valid = 0, cand_pref = 0;
        int off = 16;
        while (off + 2 <= len) {
            int olen = pkt[off + 1] * 8;
            if (olen == 0 || off + olen > len) break;
            uint8_t opt = pkt[off];
            if (opt == 1 && olen >= 8) {
                ndp_learn(src, pkt + off + 2);
            } else if (opt == 3 && olen >= 32) {
                int plen = pkt[off + 2];
                uint8_t flags = pkt[off + 3];
                uint32_t valid = rd32(pkt + off + 4);
                uint32_t pref = rd32(pkt + off + 8);
                if (plen == 64 && (flags & 0x40)) {
                    if (valid > 0 && !got_prefix) {
                        ip6_memcpy(cand_prefix, pkt + off + 16, 8);
                        ip6_memset(cand_prefix + 8, 0, 8);
                        if (pref > valid) pref = valid;
                        cand_valid = valid; cand_pref = pref;
                        got_prefix = 1;
                    } else if (valid == 0 && g_global_state != IP6_ST_NONE) {
                        uint8_t dead[16];
                        ip6_memcpy(dead, pkt + off + 16, 8);
                        ip6_memcpy(dead + 8, g_iid, 8);
                        if (ip6_memcmp(dead, g_global, 16) == 0) {
                            g_global_state = IP6_ST_NONE;
                            g_has_global = 0;
                            ip6_log_addr("[IPV6] SLAAC address expired ", g_global, "");
                        }
                    }
                }
            } else if (opt == 25 && olen >= 24) {
                uint32_t life = rd32(pkt + off + 4);
                int naddr = (olen - 8) / 16;
                for (int k = 0; k < naddr; k++)
                    ip6_rdnss_update(pkt + off + 8 + k * 16, life, now);
            }
            off += olen;
        }
        if (router_life > 0) {
            int is_new = (!g_has_router || ip6_memcmp(g_router, src, 16) != 0);
            ip6_memcpy(g_router, src, 16);
            g_has_router = 1;
            g_router_until = (router_life == 0xFFFF) ? ~0ULL : now + (uint64_t)router_life * 1000ULL;
            if (src_mac) ndp_learn(src, src_mac);
            if (is_new) ip6_log_addr("[IPV6] default router ", src, "");
        } else if (g_has_router && ip6_memcmp(src, g_router, 16) == 0) {
            g_has_router = 0;
            g_router_until = 0;
            ip6_redirect_clear_all();
            vga_puts("[IPV6] default router withdrawn\n");
        }
        if (got_prefix) {
            uint8_t cand[16];
            ip6_memcpy(cand, cand_prefix, 16);
            ip6_memcpy(cand + 8, g_iid, 8);
            uint64_t valid_until = (cand_valid == IP6_LIFE_INF) ? ~0ULL : now + (uint64_t)cand_valid * 1000ULL;
            uint64_t pref_until = (cand_pref == IP6_LIFE_INF) ? ~0ULL : now + (uint64_t)cand_pref * 1000ULL;
            if (pref_until > valid_until) pref_until = valid_until;
            if (g_global_state == IP6_ST_NONE || ip6_memcmp(cand, g_global, 16) != 0) {
                ip6_memcpy(g_prefix, cand_prefix, 16);
                ip6_memcpy(g_global, cand, 16);
                g_global_valid_until = valid_until;
                g_global_pref_until = pref_until;
                ip6_log_addr("[IPV6] SLAAC tentative ", g_global, "/64");
                ip6_dad_arm_global();
            } else {
                ip6_memcpy(g_prefix, cand_prefix, 16);
                g_global_valid_until = valid_until;
                g_global_pref_until = pref_until;
                if (g_global_state == IP6_ST_VALID && cand_pref == 0) {
                    g_global_state = IP6_ST_DEPRECATED;
                    ip6_log_addr("[IPV6] SLAAC address deprecated ", g_global, "");
                } else if (g_global_state == IP6_ST_DEPRECATED && cand_pref > 0) {
                    g_global_state = IP6_ST_VALID;
                    ip6_log_addr("[IPV6] SLAAC address preferred ", g_global, "");
                }
            }
        }
        return;
    }
    if (type == ICMP6_RS) {
        /* 主机角色无需响应 RS */
        return;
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
    if (type == ICMP6_MLD_QUERY) {
        ip6_mld_query_input(pkt, len);
        return;
    }
    if (type == ICMP6_REDIRECT) {
        icmp6_redirect_input(src, pkt, len, hop_limit);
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
    /* 其余 ICMPv6 管理报文静默忽略 */
}

/* ---------------- 分片重组 ---------------- */
static void ip6_reasm_free(ip6_reasm_t *r) {
    if (r->data) kfree(r->data);
    if (r->bitmap) kfree(r->bitmap);
    r->data = 0; r->bitmap = 0; r->used = 0;
}
static void ip6_reasm_gc(uint64_t now) {
    for (int i = 0; i < 4; i++) {
        if (g_reasm[i].used && now - g_reasm[i].stamp > 60000ULL) {
            ip6_reasm_free(&g_reasm[i]);
            g_reasm_fail++;
        }
    }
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
        ip6_deliver_upper(next_hdr, src, dst, data, dlen, 64, src_mac);
        return 1;
    }
    if (dlen <= 0 || (int)offset > IP6_REASM_MAX || dlen > IP6_REASM_MAX - (int)offset) {
        g_reasm_fail++;
        return 0;
    }
    if (more && (dlen & 7)) { g_reasm_fail++; return 0; }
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
        if (!r) { g_reasm_fail++; return 0; }
        ip6_memset(r, 0, sizeof(*r));
        r->data = (uint8_t *)kmalloc(IP6_REASM_MAX + 1);
        r->bitmap = (uint8_t *)kmalloc(IP6_REASM_BITMAP_BYTES);
        if (!r->data || !r->bitmap) {
            if (r->data) kfree(r->data);
            if (r->bitmap) kfree(r->bitmap);
            ip6_memset(r, 0, sizeof(*r));
            g_reasm_fail++;
            return 0;
        }
        ip6_memset(r->data, 0, IP6_REASM_MAX + 1);
        ip6_memset(r->bitmap, 0, IP6_REASM_BITMAP_BYTES);
        r->used = 1; r->id = id; r->next_hdr = next_hdr;
        ip6_memcpy(r->src, src, 16); ip6_memcpy(r->dst, dst, 16);
        if (src_mac) ip6_memcpy(r->src_mac, src_mac, 6);
        r->stamp = now;
    }
    int end = offset + dlen;
    int b0 = offset / 8, bn = (dlen + 7) / 8;
    if (b0 + bn > IP6_REASM_BITMAP_BYTES) { g_reasm_fail++; ip6_reasm_free(r); return 0; }
    for (int b = b0; b < b0 + bn; b++) {
        if (r->bitmap[b]) {
            /* 重叠分片：RFC 5722 丢弃整个数据报 */
            g_reasm_fail++;
            ip6_reasm_free(r);
            return 0;
        }
    }
    if (r->total_len && end > r->total_len) {
        g_reasm_fail++; ip6_reasm_free(r); return 0;
    }
    ip6_memcpy(r->data + offset, data, dlen);
    for (int b = b0; b < b0 + bn; b++) r->bitmap[b] = 1;
    if (end > r->have) r->have = (uint16_t)end;
    if (!more) {
        if (r->have > end) { g_reasm_fail++; ip6_reasm_free(r); return 0; }
        r->total_len = (uint16_t)end;
        r->want = (uint16_t)((end + 7) / 8);
    }
    if (r->total_len > 0) {
        int complete = 1;
        for (int b = 0; b < r->want; b++) if (!r->bitmap[b]) { complete = 0; break; }
        if (complete) {
            uint8_t next = (uint8_t)r->next_hdr;
            uint16_t total = r->total_len;
            uint8_t sm[6]; ip6_memcpy(sm, r->src_mac, 6);
            uint8_t *dptr = r->data;
            uint8_t *bptr = r->bitmap;
            r->used = 0; r->data = 0; r->bitmap = 0;
            g_reasm_ok++;
            g_reasm_last_len = total;
            g_reasm_last_next = next;
            vga_puts("[IPV6] reasm complete len=");
            ip6_puts_dec(total);
            vga_puts(" next=");
            ip6_puts_dec(next);
            vga_puts("\n");
            ip6_deliver_upper(next, src, dst, dptr, total, 64, sm);
            kfree(dptr);
            kfree(bptr);
            return 1;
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
    int for_us = (g_ll_state != IP6_ST_NONE && ip6_memcmp(dst, g_ll, 16) == 0) ||
                 (g_global_state != IP6_ST_NONE && ip6_memcmp(dst, g_global, 16) == 0);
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
    if (g_global_state != IP6_ST_NONE) {
        ip6_memcpy(g_global + 8, g_iid, 8);
        g_global_state = IP6_ST_NONE;
        g_has_global = 0;
        g_global_valid_until = 0;
        g_global_pref_until = 0;
    }
    if (g_inited) {
        char b[48]; ip6_format(g_ll, b);
        vga_puts("[IPV6] link-local updated "); vga_puts(b); vga_puts("/64\n");
        g_has_router = 0; g_router_until = 0;
        ip6_redirect_clear_all();
        g_last_rs_ms = 0;
        ip6_dad_arm_ll();
        ip6_send_rs();
    }
}

int ipv6_init(void) {
    spinlock_init(&g_ip6_lock);
    ip6_memset(g_ndp, 0, sizeof(g_ndp));
    ip6_memset(g_reasm, 0, sizeof(g_reasm));
    ip6_memset(g_redirects, 0, sizeof(g_redirects));
    ip6_memset(g_rdnss, 0, sizeof(g_rdnss));
    for (int i = 0; i < 2; i++) g_rdnss_until[i] = 0;
    g_rdnss_count = 0;
    ip6_memset(g_ll, 0, 16);
    g_ll[0] = 0xFE; g_ll[1] = 0x80;
    eth64_get_mac(g_mac);
    g_iid[0] = (uint8_t)(g_mac[0] ^ 0x02);
    g_iid[1] = g_mac[1]; g_iid[2] = g_mac[2];
    g_iid[3] = 0xFF; g_iid[4] = 0xFE;
    g_iid[5] = g_mac[3]; g_iid[6] = g_mac[4]; g_iid[7] = g_mac[5];
    ip6_memcpy(g_ll + 8, g_iid, 8);
    ip6_memset(g_global, 0, 16);
    ip6_memset(g_prefix, 0, 16);
    ip6_memset(g_router, 0, 16);
    g_has_global = 0;
    g_has_router = 0;
    g_ll_state = IP6_ST_NONE;
    g_global_state = IP6_ST_NONE;
    g_global_valid_until = 0;
    g_global_pref_until = 0;
    g_router_until = 0;
    g_reasm_ok = g_reasm_fail = g_reasm_last_len = 0;
    g_reasm_last_next = 0;
    g_inited = 1;
    char b[48]; ip6_format(g_ll, b);
    vga_puts("[IPV6] link-local "); vga_puts(b); vga_puts("/64 (tentative)\n");
    ip6_dad_arm_ll();
    ip6_send_rs();
    return 0;
}

void ipv6_timer(void) {
    if (!g_inited) return;
    static volatile int busy = 0;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    uint64_t now = pit64_get_ms();
    if (g_ll_state == IP6_ST_TENTATIVE && now >= g_dad_ll_due) {
        g_ll_state = IP6_ST_VALID;
        ip6_log_addr("[IPV6] DAD valid ", g_ll, " (link-local)");
        ip6_mld_report_all();
        if (!g_has_router) ip6_send_rs();
    }
    if (g_global_state == IP6_ST_TENTATIVE && now >= g_dad_global_due) {
        if (g_global_pref_until != ~0ULL && now >= g_global_pref_until)
            g_global_state = IP6_ST_DEPRECATED;
        else
            g_global_state = IP6_ST_VALID;
        g_has_global = 1;
        ip6_log_addr("[IPV6] DAD valid ", g_global, " (global)");
        ip6_log_addr("[IPV6] SLAAC address valid ", g_global, "/64");
        ip6_mld_report_all();
    }
    if (g_global_state == IP6_ST_VALID || g_global_state == IP6_ST_DEPRECATED) {
        if (g_global_valid_until != ~0ULL && now >= g_global_valid_until) {
            g_global_state = IP6_ST_NONE;
            g_has_global = 0;
            ip6_log_addr("[IPV6] SLAAC address expired ", g_global, "");
        } else if (g_global_state == IP6_ST_VALID &&
                   g_global_pref_until != ~0ULL && now >= g_global_pref_until) {
            g_global_state = IP6_ST_DEPRECATED;
            ip6_log_addr("[IPV6] SLAAC address deprecated ", g_global, "");
        }
    }
    if (g_has_router && g_router_until != ~0ULL && now >= g_router_until) {
        g_has_router = 0;
        g_router_until = 0;
        ip6_redirect_clear_all();
        vga_puts("[IPV6] default router expired\n");
    }
    for (int i = 0; i < g_rdnss_count; ) {
        if (g_rdnss_until[i] != ~0ULL && now >= g_rdnss_until[i]) {
            ip6_log_addr("[IPV6] RDNSS expired ", g_rdnss[i], "");
            for (int j = i; j < g_rdnss_count - 1; j++) {
                ip6_memcpy(g_rdnss[j], g_rdnss[j + 1], 16);
                g_rdnss_until[j] = g_rdnss_until[j + 1];
            }
            g_rdnss_count--;
        } else i++;
    }
    if (g_ll_state == IP6_ST_VALID) {
        for (int i = 0; i < NDP_CACHE_SIZE; i++) {
            if (g_ndp[i].used && g_ndp[i].state != 1 && now - g_ndp[i].last_ns_ms > 1000ULL) {
                ip6_send_ns_raw(g_ndp[i].addr, g_ll, g_mac);
                g_ndp[i].last_ns_ms = now;
            }
        }
    }
    ip6_reasm_gc(now);
    if (g_ll_state == IP6_ST_VALID && (!g_has_router || !g_has_global) &&
        now - g_last_rs_ms > 5000ULL) ip6_send_rs();
    g_tick_ms = now;
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

void ipv6_get_stats(uint8_t out_ll[16], uint8_t out_global[16], int *has_global,
                    uint8_t out_router[16], int *has_router) {
    if (out_ll) ip6_memcpy(out_ll, g_ll, 16);
    if (out_global) ip6_memcpy(out_global, g_global, 16);
    if (has_global) *has_global = g_has_global;
    if (out_router) ip6_memcpy(out_router, g_router, 16);
    if (has_router) *has_router = g_has_router;
}
int ipv6_get_addr_state(int which) {
    return which == 0 ? g_ll_state : g_global_state;
}
int ipv6_get_lifetimes(uint32_t *valid_left, uint32_t *pref_left) {
    if (g_global_state == IP6_ST_NONE || g_global_valid_until == 0) {
        if (valid_left) *valid_left = 0;
        if (pref_left) *pref_left = 0;
        return -1;
    }
    uint64_t now = pit64_get_ms();
    if (valid_left) {
        if (g_global_valid_until == ~0ULL) *valid_left = IP6_LIFE_INF;
        else *valid_left = (g_global_valid_until > now) ?
            (uint32_t)((g_global_valid_until - now + 999ULL) / 1000ULL) : 0;
    }
    if (pref_left) {
        if (g_global_pref_until == ~0ULL) *pref_left = IP6_LIFE_INF;
        else *pref_left = (g_global_pref_until > now) ?
            (uint32_t)((g_global_pref_until - now + 999ULL) / 1000ULL) : 0;
    }
    return 0;
}
int ipv6_get_rdnss(uint8_t out[16], uint32_t *life_left) {
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < g_rdnss_count; i++) {
        if (g_rdnss_until[i] != ~0ULL && now >= g_rdnss_until[i]) continue;
        if (out) ip6_memcpy(out, g_rdnss[i], 16);
        if (life_left) {
            if (g_rdnss_until[i] == ~0ULL) *life_left = IP6_LIFE_INF;
            else *life_left = (uint32_t)((g_rdnss_until[i] - now + 999ULL) / 1000ULL);
        }
        return 0;
    }
    return -1;
}
int ipv6_get_redirect(uint8_t dst_out[16], uint8_t target_out[16]) {
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < 4; i++) {
        if (!g_redirects[i].used) continue;
        if (now - g_redirects[i].stamp > 600000ULL) { g_redirects[i].used = 0; continue; }
        if (dst_out) ip6_memcpy(dst_out, g_redirects[i].dst, 16);
        if (target_out) ip6_memcpy(target_out, g_redirects[i].target, 16);
        return 0;
    }
    return -1;
}
void ipv6_get_reasm_stats(uint32_t *ok, uint32_t *fail, uint32_t *last_len) {
    if (ok) *ok = g_reasm_ok;
    if (fail) *fail = g_reasm_fail;
    if (last_len) *last_len = g_reasm_last_len;
}

int icmp6_ping_wait(const uint8_t *dst, uint16_t id, uint16_t seq, int timeout_ms) {
    uint8_t pkt[16];
    ip6_memset(pkt, 0, sizeof(pkt));
    pkt[0] = ICMP6_ECHO_REQUEST; pkt[1] = 0;
    wr16(pkt + 4, id); wr16(pkt + 6, seq);
    uint8_t src[16];
    if (ipv6_addr_is_linklocal(dst)) {
        if (g_ll_state != IP6_ST_VALID) return -1;
        ip6_memcpy(src, g_ll, 16);
    } else if (g_has_global) ip6_memcpy(src, g_global, 16);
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
