/* ============================================================================
 * 赫普OS 64位 - IPv4 协议（RFC 791）
 * 覆盖：首部校验、选项跳过、分片发送/重组、广播/组播下一跳、
 *       ICMP 错误报文生成（目的不可达/协议不可达/端口不可达）。
 * ========================================================================== */

#include <stdint.h>
#include "atomic64.h"
#include "spinlock.h"
#include <stddef.h>

#define IP_PROTO_ICMP 1
#define IP_PROTO_TCP  6
#define IP_PROTO_UDP  17

#define IP_FLAG_MF 0x2000u
#define IP_OFF_MASK 0x1FFFu
#define IP_REASM_SLOTS 4
#define IP_REASM_TIMEOUT_MS 30000u
#define IP_MTU 1500
#define IP_MAX_PAYLOAD 65515

typedef struct {
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t total_len;
    uint16_t id;
    uint16_t flags_frag;
    uint8_t  ttl;
    uint8_t  protocol;
    uint16_t checksum;
    uint32_t src_ip;
    uint32_t dst_ip;
} __attribute__((packed)) ip_header_t;

extern void vga_puts(const char *s);
extern int eth64_send(const uint8_t *data, uint32_t length);
extern int eth64_get_mac(uint8_t *mac);
extern uint32_t eth64_get_ip(void);
extern uint32_t eth64_get_gateway(void);
extern uint32_t eth64_get_netmask(void);
extern int arp64_lookup(uint32_t ip, uint8_t *mac);
extern int arp64_request(uint32_t ip);
extern uint64_t pit64_get_ms(void);

extern void icmp64_handle(const uint8_t *packet, int length, uint32_t src_ip);
extern int udp64_handle(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip);
extern void tcp64_handle(const uint8_t *packet, int length, uint32_t src_ip, uint32_t dst_ip);
extern void udp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                             uint16_t local_port, uint16_t remote_port, uint8_t code);
extern void tcp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                             uint16_t local_port, uint16_t remote_port, uint8_t code);

static void ip_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

/* 反码和校验：返回 ~sum；把首部（含校验和字段）整体算一遍应得到 0。 */
uint16_t ip64_checksum(const uint8_t *data, int length)
{
    uint32_t sum = 0;
    for (int i = 0; i < length; i += 2) {
        uint16_t word = (uint16_t)data[i] << 8;
        if (i + 1 < length) word |= data[i + 1];
        sum += word;
    }
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum);
}

static uint16_t htons16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t htonl32(uint32_t v) {
    return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) |
           ((v & 0xFF0000) >> 8) | ((v & 0xFF000000) >> 24);
}

int ip64_send_ex(uint32_t dst_ip, uint8_t protocol, const uint8_t *data,
                 int data_len, uint8_t ttl);
int ip64_send_icmp_error(uint8_t type, uint8_t code,
                         const uint8_t *orig_ip_pkt, int orig_len);

static int ip_initialized = 0;
static volatile uint32_t ip_id_counter = 0;
static spinlock_t g_ip_lock;

typedef struct {
    int used;
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t id;
    uint8_t proto;
    uint8_t ttl;
    int total_len;      /* -1 表示尚未见到 MF=0 的末片 */
    uint8_t bitmap[192];/* 按 8 字节块记录已收到 */
    uint8_t data[IP_MTU];
    uint64_t stamp_ms;
} ip_reasm_t;

static ip_reasm_t ip_reasm[IP_REASM_SLOTS];

void ip64_init(void)
{
    atomic_store32(&ip_id_counter, 0);
    for (int i = 0; i < IP_REASM_SLOTS; i++) ip_reasm[i].used = 0;
    spinlock_init(&g_ip_lock);
    ip_initialized = 1;
    vga_puts("[IP64] IPv4 initialized (checksum/fragment/reassembly)\n");
}

static int ip_is_broadcast(uint32_t ip)
{
    if (ip == 0xFFFFFFFFu) return 1;
    uint32_t nm = eth64_get_netmask();
    uint32_t my = eth64_get_ip();
    if (nm != 0 && (ip == ((my & nm) | ~nm))) return 1;
    return 0;
}

static int ip_is_multicast(uint32_t ip) { return (ip >> 28) == 0xE; }

static int ip_next_hop_mac(uint32_t dst_ip, uint8_t *dst_mac)
{
    uint32_t my_ip = eth64_get_ip();
    uint32_t netmask = eth64_get_netmask();
    uint32_t next_hop;

    if (ip_is_broadcast(dst_ip)) {
        for (int i = 0; i < 6; i++) dst_mac[i] = 0xFF;
        return 0;
    }
    if (ip_is_multicast(dst_ip)) {
        /* IPv4 组播映射到 01:00:5E + 低 23 位 */
        dst_mac[0] = 0x01; dst_mac[1] = 0x00; dst_mac[2] = 0x5E;
        dst_mac[3] = (uint8_t)((dst_ip >> 16) & 0x7F);
        dst_mac[4] = (uint8_t)((dst_ip >> 8) & 0xFF);
        dst_mac[5] = (uint8_t)(dst_ip & 0xFF);
        return 0;
    }
    if (my_ip == 0) return -1;
    if ((dst_ip & netmask) == (my_ip & netmask)) next_hop = dst_ip;
    else next_hop = eth64_get_gateway();
    if (next_hop == 0) return -1;

    if (arp64_lookup(next_hop, dst_mac) != 0) {
        arp64_request(next_hop);
        extern void net64_poll(void);
        for (int w = 0; w < 300; w++) {
            net64_poll();
            if (arp64_lookup(next_hop, dst_mac) == 0) return 0;
            for (volatile int d = 0; d < 400000; d++);
        }
        if (arp64_lookup(next_hop, dst_mac) != 0) return -2;
    }
    return 0;
}

/* 发送一个不分片的 IPv4 包（payload 长度 <= 1480）。 */
static int ip64_send_raw(uint32_t dst_ip, uint8_t protocol, uint8_t ttl,
                         uint16_t id, uint16_t flags_frag,
                         const uint8_t *data, int data_len)
{
    uint8_t packet[IP_MTU];
    ip_header_t *ip = (ip_header_t *)packet;
    int total_len = 20 + data_len;
    if (data_len < 0 || total_len > IP_MTU) return -1;

    ip->ver_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = htons16((uint16_t)total_len);
    ip->id = htons16(id);
    ip->flags_frag = htons16(flags_frag);
    ip->ttl = ttl ? ttl : 64;
    ip->protocol = protocol;
    ip->checksum = 0;
    ip->src_ip = htonl32(eth64_get_ip());
    ip->dst_ip = htonl32(dst_ip);
    ip->checksum = htons16(ip64_checksum(packet, 20));
    if (data_len > 0) ip_memcpy(packet + 20, data, data_len);

    uint8_t dst_mac[6];
    if (ip_next_hop_mac(dst_ip, dst_mac) != 0) return -2;

    uint8_t frame[1514];
    uint8_t my_mac[6];
    eth64_get_mac(my_mac);
    ip_memcpy(frame, dst_mac, 6);
    ip_memcpy(frame + 6, my_mac, 6);
    frame[12] = 0x08; frame[13] = 0x00;
    ip_memcpy(frame + 14, packet, total_len);
    return eth64_send(frame, (uint32_t)(14 + total_len));
}

int ip64_send(uint32_t dst_ip, uint8_t protocol, const uint8_t *data, int data_len)
{
    return ip64_send_ex(dst_ip, protocol, data, data_len, 64);
}

int ip64_send_ex(uint32_t dst_ip, uint8_t protocol, const uint8_t *data,
                 int data_len, uint8_t ttl)
{
    if (!ip_initialized || data_len < 0) return -1;
    if (data_len > IP_MAX_PAYLOAD) return -1;
    if (dst_ip == 0) return -1;

    uint16_t id = (uint16_t)atomic_xadd32(&ip_id_counter, 1);
    int mtu_payload = IP_MTU - 20;
    if (data_len <= mtu_payload)
        return ip64_send_raw(dst_ip, protocol, ttl, id, 0, data, data_len);

    /* 分片：除末片外每片负载必须是 8 字节倍数 */
    int off = 0;
    while (off < data_len) {
        int chunk = data_len - off;
        int last = (chunk <= mtu_payload);
        if (!last) chunk = mtu_payload;          /* 1480 可被 8 整除 */
        else chunk = chunk;                       /* 末片可任意长度 */
        uint16_t ff = (uint16_t)((off / 8) & IP_OFF_MASK);
        if (!last) ff |= IP_FLAG_MF;
        int r = ip64_send_raw(dst_ip, protocol, ttl, id, ff, data + off, chunk);
        if (r < 0) return r;
        off += chunk;
    }
    return (int)(14 + 20 + data_len);
}

/* 构造 ICMP 错误报文：正文 = 原 IP 首部 + 原载荷前 8 字节。 */
int ip64_send_icmp_error(uint8_t type, uint8_t code,
                         const uint8_t *orig_ip_pkt, int orig_len)
{
    if (!orig_ip_pkt || orig_len < 20) return -1;
    int orig_ihl = (orig_ip_pkt[0] & 0x0F) * 4;
    if (orig_ihl < 20 || orig_ihl > orig_len) return -1;
    int copy_len = orig_ihl + 8;
    if (copy_len > orig_len) copy_len = orig_len;
    if (copy_len > 548) copy_len = 548;

    uint8_t packet[8 + 548];
    packet[0] = type;
    packet[1] = code;
    packet[2] = 0; packet[3] = 0;
    packet[4] = 0; packet[5] = 0; packet[6] = 0; packet[7] = 0;
    ip_memcpy(packet + 8, orig_ip_pkt, copy_len);
    uint16_t csum = ip64_checksum(packet, 8 + copy_len);
    packet[2] = (uint8_t)(csum >> 8);
    packet[3] = (uint8_t)(csum & 0xFF);

    uint32_t dst_ip = ((uint32_t)orig_ip_pkt[12] << 24) | ((uint32_t)orig_ip_pkt[13] << 16) |
                      ((uint32_t)orig_ip_pkt[14] << 8) | orig_ip_pkt[15];
    return ip64_send(dst_ip, IP_PROTO_ICMP, packet, 8 + copy_len);
}

static void ip64_dispatch(const uint8_t *ip_pkt, int total_len)
{
    ip_header_t *ip = (ip_header_t *)ip_pkt;
    int ihl = (ip->ver_ihl & 0x0F) * 4;
    if (ihl < 20 || ihl > total_len) return;
    uint32_t src_ip = htonl32(ip->src_ip);
    uint32_t dst_ip = htonl32(ip->dst_ip);
    int data_len = total_len - ihl;
    const uint8_t *data = ip_pkt + ihl;
    if (data_len < 0) return;

    switch (ip->protocol) {
        case IP_PROTO_ICMP:
            icmp64_handle(data, data_len, src_ip);
            break;
        case IP_PROTO_UDP: {
            int handled = udp64_handle(data, data_len, src_ip, dst_ip);
            if (!handled && !ip_is_broadcast(dst_ip) && !ip_is_multicast(dst_ip)) {
                /* 端口不可达（3,3），避免对端一直等 */
                ip64_send_icmp_error(3, 3, ip_pkt, total_len);
            }
            break;
        }
        case IP_PROTO_TCP:
            tcp64_handle(data, data_len, src_ip, dst_ip);
            break;
        default:
            if (!ip_is_broadcast(dst_ip) && !ip_is_multicast(dst_ip))
                ip64_send_icmp_error(3, 2, ip_pkt, total_len);
            break;
    }
}

/* 分片重组。返回 1 表示已完整投递，0 表示已缓存/丢弃。 */
static int ip64_reasm_handle(const uint8_t *ip_pkt, int total_len, int ihl)
{
    ip_header_t *ip = (ip_header_t *)ip_pkt;
    uint32_t src_ip = htonl32(ip->src_ip);
    uint32_t dst_ip = htonl32(ip->dst_ip);
    uint16_t id = htons16(ip->id);
    uint16_t ff = htons16(ip->flags_frag);
    int offset = (ff & IP_OFF_MASK) * 8;
    int mf = (ff & IP_FLAG_MF) != 0;
    int payload_len = total_len - ihl;
    if (payload_len <= 0 || offset + payload_len > IP_MAX_PAYLOAD) return 0;

    uint64_t now = pit64_get_ms();
    uint64_t f = spinlock_lock_irqsave(&g_ip_lock);
    int slot = -1;
    for (int i = 0; i < IP_REASM_SLOTS; i++) {
        if (ip_reasm[i].used) {
            if (now - ip_reasm[i].stamp_ms > IP_REASM_TIMEOUT_MS) {
                ip_reasm[i].used = 0;
                continue;
            }
            if (ip_reasm[i].src_ip == src_ip && ip_reasm[i].dst_ip == dst_ip &&
                ip_reasm[i].id == id && ip_reasm[i].proto == ip->protocol) {
                slot = i; break;
            }
        }
    }
    if (slot < 0) {
        for (int i = 0; i < IP_REASM_SLOTS; i++) {
            if (!ip_reasm[i].used) { slot = i; break; }
        }
    }
    if (slot < 0) {
        /* 淘汰最旧槽 */
        slot = 0;
        for (int i = 1; i < IP_REASM_SLOTS; i++)
            if (ip_reasm[i].stamp_ms < ip_reasm[slot].stamp_ms) slot = i;
    }
    ip_reasm_t *r = &ip_reasm[slot];
    if (!r->used || r->src_ip != src_ip || r->dst_ip != dst_ip ||
        r->id != id || r->proto != ip->protocol) {
        for (int i = 0; i < (int)sizeof(r->bitmap); i++) r->bitmap[i] = 0;
        r->used = 1;
        r->src_ip = src_ip; r->dst_ip = dst_ip; r->id = id;
        r->proto = ip->protocol; r->ttl = ip->ttl;
        r->total_len = -1;
    }
    r->stamp_ms = now;
    if (offset + payload_len > IP_MTU) { spinlock_unlock_irqrestore(&g_ip_lock, f); return 0; }
    ip_memcpy(r->data + offset, ip_pkt + ihl, payload_len);
    int first_blk = offset / 8;
    int last_blk = (offset + payload_len + 7) / 8;
    for (int b = first_blk; b < last_blk && b < (int)sizeof(r->bitmap) * 8; b++)
        r->bitmap[b / 8] |= (uint8_t)(1u << (b % 8));
    if (!mf && r->total_len < 0) r->total_len = offset + payload_len;
    if (r->total_len > 0) {
        int need_blk = (r->total_len + 7) / 8;
        int complete = 1;
        for (int b = 0; b < need_blk; b++) {
            if (!(r->bitmap[b / 8] & (1u << (b % 8)))) { complete = 0; break; }
        }
        if (complete) {
            /* 在锁内复制成一份完整 IP 包，解锁后再分发，避免持锁回调重入 */
            uint8_t full[IP_MTU];
            ip_header_t *h = (ip_header_t *)full;
            h->ver_ihl = 0x45;
            h->tos = 0;
            h->total_len = htons16((uint16_t)(20 + r->total_len));
            h->id = htons16(r->id);
            h->flags_frag = 0;
            h->ttl = r->ttl;
            h->protocol = r->proto;
            h->checksum = 0;
            h->src_ip = htonl32(r->src_ip);
            h->dst_ip = htonl32(r->dst_ip);
            h->checksum = htons16(ip64_checksum(full, 20));
            ip_memcpy(full + 20, r->data, r->total_len);
            int full_len = 20 + r->total_len;
            r->used = 0;
            spinlock_unlock_irqrestore(&g_ip_lock, f);
            ip64_dispatch(full, full_len);
            return 1;
        }
    }
    spinlock_unlock_irqrestore(&g_ip_lock, f);
    return 0;
}

void ip64_handle(const uint8_t *frame, int length)
{
    if (length < 14 + 20) return;

    uint16_t eth_type = (uint16_t)((frame[12] << 8) | frame[13]);
    if (eth_type != 0x0800) return;

    const uint8_t *ip_pkt = frame + 14;
    int avail = length - 14;
    ip_header_t *ip = (ip_header_t *)(frame + 14);

    if ((ip->ver_ihl >> 4) != 4) return;
    int ihl = (ip->ver_ihl & 0x0F) * 4;
    int total_len = htons16(ip->total_len);
    if (ihl < 20 || ihl > avail || total_len < ihl || total_len > avail) return;
    if (ip64_checksum(ip_pkt, ihl) != 0) return;   /* 首部校验失败 */
    if (ip->ttl == 0) return;

    uint32_t dst_ip = htonl32(ip->dst_ip);
    uint32_t my_ip = eth64_get_ip();

    /* 目的过滤：自己的单播/广播/组播，或 DHCP 未配置地址阶段 */
    if (my_ip != 0 && dst_ip != my_ip && !ip_is_broadcast(dst_ip) &&
        !ip_is_multicast(dst_ip) && dst_ip != 0x7F000001u) return;
    if (my_ip == 0 && !ip_is_broadcast(dst_ip) && dst_ip != 0) return;

    uint16_t ff = htons16(ip->flags_frag);
    if ((ff & IP_FLAG_MF) || (ff & IP_OFF_MASK)) {
        ip64_reasm_handle(ip_pkt, total_len, ihl);
        return;
    }

    ip64_dispatch(ip_pkt, total_len);
}
