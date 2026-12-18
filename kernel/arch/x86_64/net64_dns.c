/* ============================================================================
 * 赫普OS 64位 - DNS 客户端（RFC 1035 + 抗投毒基线）
 * 记录类型：A / AAAA / CNAME / PTR / TXT / MX / NS / SRV
 * 能力：多服务器重试、CSPRNG 事务 ID/随机 UDP 源端口、严格问题区回显校验、
 *       答案 owner/CNAME 链归属校验、清洗后 TTL 缓存、TC 后 TCP 回退、
 *       CNAME 链跟随（A/AAAA）。仅使用 DHCP 租约下发的 DNS 服务器。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

#define DNS_SERVER_PORT 53
#define DNS_MAX_CACHE 16
#define DNS_CACHE_PKT 1024
#define DNS_MAX_PKT 2048
#define DNS_MAX_ANS 64
#define DNS_MAX_CHAIN 8
#define DNS_MAX_TTL 604800u
#define DNS_EPHEMERAL_LO 49152u
#define DNS_EPHEMERAL_SPAN 16384u
#define DNS_TYPE_A     1
#define DNS_TYPE_NS    2
#define DNS_TYPE_CNAME 5
#define DNS_TYPE_PTR   12
#define DNS_TYPE_MX    15
#define DNS_TYPE_TXT   16
#define DNS_TYPE_AAAA  28
#define DNS_TYPE_SRV   33
#define DNS_CLASS_IN   1

typedef struct {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} __attribute__((packed)) dns_header_t;

typedef struct {
    uint16_t type;
    uint16_t class;
    uint32_t ttl;
    uint16_t rdlength;
} __attribute__((packed)) dns_rr_t;

/* 缓存原始响应报文：按 (name,qtype) 命中后由对应解析器重新解析，
 * 这样 A/AAAA/CNAME 等记录都能共享同一套 TTL 缓存。 */
typedef struct {
    int valid;
    char name[64];
    uint16_t qtype;
    uint64_t expires_ms;
    uint16_t len;
    uint8_t packet[DNS_CACHE_PKT];
} dns_cache_t;

extern void vga_puts(const char *s);
extern int udp64_bind_ex(uint16_t port, uint32_t bound_ip, int reuse);
extern int udp64_set_peer(int sock, uint32_t peer_ip, uint16_t peer_port);
extern int udp64_send_ex(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                         const uint8_t *data, int data_len, uint8_t ttl);
extern int udp64_recv_ex(int sock, uint8_t *buffer, int max_len,
                         uint32_t *src_ip, uint16_t *src_port,
                         uint32_t *dst_ip, uint16_t *dst_port, int peek);
extern int udp64_take_error(int sock);
extern uint32_t dhcp64_get_dns(void);
extern uint64_t pit64_get_ms(void);
extern void net64_poll(void);
extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
extern int tcp64_get_state(int sock);
extern int tcp64_send(int sock, const uint8_t *data, int length);
extern int tcp64_recv(int sock, uint8_t *buffer, int max_len);
extern int tcp64_close(int sock);
extern int tcp64_release(int sock);
extern int tcp64_take_error(int sock);
extern int udp64_unbind(int sock);
extern int eth64_get_mac(uint8_t *mac);
extern uint32_t x86_64_cpu_features(void);
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);

#define DNS_CPUFEAT_RDRAND (1u << 2)

static void dns_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}
static int dns_strlen(const char *s) { int i = 0; while (s[i]) i++; return i; }
static char dns_tolower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}
static int dns_stricmp(const char *a, const char *b) {
    while (*a && *b) {
        char ca = dns_tolower(*a), cb = dns_tolower(*b);
        if (ca != cb) return (unsigned char)ca - (unsigned char)cb;
        a++; b++;
    }
    return (unsigned char)dns_tolower(*a) - (unsigned char)dns_tolower(*b);
}
static void dns_strncpy_lower(char *dst, const char *src, int max) {
    int i = 0;
    while (src[i] && i < max - 1) { dst[i] = dns_tolower(src[i]); i++; }
    dst[i] = 0;
}
static uint16_t htons16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static uint32_t htonl32(uint32_t v) {
    return ((v & 0xFF) << 24) | ((v & 0xFF00) << 8) |
           ((v & 0xFF0000) >> 8) | ((v & 0xFF000000) >> 24);
}
static uint16_t ntohs16(uint16_t v) { return htons16(v); }
static uint32_t ntohl32(uint32_t v) { return htonl32(v); }

/* ---------------- CSPRNG：RDRAND（若 CPU 支持）+ TSC + 毫秒时钟 + MAC ---------------- */
static uint64_t dns_rng_state = 0;
static uint64_t dns_rng_seed2 = 0;

static inline uint64_t dns_rdtsc(void) {
    uint32_t lo = 0, hi = 0;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static int dns_rdrand64(uint64_t *out) {
    if (!(x86_64_cpu_features() & DNS_CPUFEAT_RDRAND)) return -1;
    uint64_t v = 0;
    unsigned char ok = 0;
    __asm__ volatile("rdrand %0; setc %1" : "=r"(v), "=qm"(ok) : : "cc");
    if (!ok) return -1;
    *out = v;
    return 0;
}

static uint64_t dns_splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static uint64_t dns_rand64(void) {
    uint64_t x = dns_rng_state;
    x ^= dns_rdtsc() + 0x9E3779B97F4A7C15ULL + (x << 6) + (x >> 2);
    x ^= (uint64_t)pit64_get_ms() * 0xBF58476D1CE4E5B9ULL;
    uint64_t hw = 0;
    if (dns_rdrand64(&hw) == 0) x ^= hw;
    x = dns_splitmix64(x ^ dns_rng_seed2);
    if (x == 0) x = 0xD1B54A32D192ED03ULL;
    dns_rng_state = x;
    return x;
}

static uint16_t dns_rand_u16(void) {
    uint16_t v = (uint16_t)(dns_rand64() & 0xFFFFu);
    return v ? v : 1;
}

static uint16_t dns_rand_port(void) {
    return (uint16_t)(DNS_EPHEMERAL_LO + (uint32_t)(dns_rand64() % DNS_EPHEMERAL_SPAN));
}

static dns_cache_t dns_cache[DNS_MAX_CACHE];
static int dns_initialized = 0;
static uint32_t dns_last_dhcp_server = 0;
static uint32_t dns_stat_queries = 0;
static uint32_t dns_stat_answers = 0;
static uint32_t dns_stat_rejected = 0;
static uint32_t dns_stat_cache_hits = 0;

void dns64_init(void)
{
    for (int i = 0; i < DNS_MAX_CACHE; i++) dns_cache[i].valid = 0;
    dns_last_dhcp_server = 0;
    dns_stat_queries = 0;
    dns_stat_answers = 0;
    dns_stat_rejected = 0;
    dns_stat_cache_hits = 0;
    uint8_t mac[6] = {0};
    (void)eth64_get_mac(mac);
    uint64_t seed = dns_rdtsc() ^ ((uint64_t)pit64_get_ms() << 17);
    for (int i = 0; i < 6; i++) seed = (seed << 8) ^ (uint64_t)mac[i] ^ (seed >> 7);
    uint64_t hw = 0;
    if (dns_rdrand64(&hw) == 0) seed ^= hw;
    dns_rng_seed2 = dns_splitmix64(seed ^ 0xA5A5F00DCAFEBABEULL);
    dns_rng_state = seed ? seed : 0x123456789ABCDEF1ULL;
    dns_initialized = 1;
    vga_puts("[DNS64] DNS resolver initialized (A/AAAA/CNAME/PTR/TXT/MX/NS/SRV, anti-poison)\n");
}

void dns64_flush_cache(void)
{
    for (int i = 0; i < DNS_MAX_CACHE; i++) dns_cache[i].valid = 0;
}

void dns64_get_stats(uint32_t *queries, uint32_t *answers, uint32_t *rejected,
                     uint32_t *cache_hits, int *cache_entries)
{
    if (queries) *queries = dns_stat_queries;
    if (answers) *answers = dns_stat_answers;
    if (rejected) *rejected = dns_stat_rejected;
    if (cache_hits) *cache_hits = dns_stat_cache_hits;
    if (cache_entries) {
        int n = 0;
        uint64_t now = pit64_get_ms();
        for (int i = 0; i < DNS_MAX_CACHE; i++) {
            if (dns_cache[i].valid && dns_cache[i].expires_ms > now) n++;
        }
        *cache_entries = n;
    }
}

static int dns_encode_name(const char *name, uint8_t *buf, int buf_max)
{
    int pos = 0, label_start = 0;
    int len = dns_strlen(name);
    if (len == 0 || len > 253) return -1;
    for (int i = 0; i <= len; i++) {
        if (name[i] == '.' || i == len) {
            int label_len = i - label_start;
            if (label_len == 0 && i == len) { label_start = i + 1; break; } /* 末尾点 */
            if (label_len <= 0 || label_len > 63) return -1;
            if (pos + 1 + label_len >= buf_max) return -1;
            buf[pos++] = (uint8_t)label_len;
            for (int j = 0; j < label_len; j++) buf[pos++] = (uint8_t)name[label_start + j];
            label_start = i + 1;
        }
    }
    if (pos + 1 > buf_max) return -1;
    buf[pos++] = 0;
    return pos;
}

static int dns_parse_name(const uint8_t *packet, int packet_len, int offset,
                           char *name, int name_max)
{
    if (!packet || !name || name_max < 2 || offset < 12 || offset >= packet_len)
        return -1;
    int pos = offset, name_pos = 0, jumped = 0, new_offset = offset, jumps = 0;
    int terminated = 0;
    while (pos < packet_len) {
        uint8_t len = packet[pos];
        if (len == 0) {
            pos++;
            if (!jumped) new_offset = pos;
            terminated = 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= packet_len) return -1;
            uint16_t ptr = (uint16_t)(((len & 0x3F) << 8) | packet[pos + 1]);
            if (ptr < 12 || ptr >= pos || ++jumps > 32) return -1;
            if (!jumped) new_offset = pos + 2;
            pos = ptr;
            jumped = 1;
            continue;
        }
        if (len & 0xC0) return -1;   /* 保留标签类型 */
        if (len > 63) return -1;
        pos++;
        if (pos + len > packet_len) return -1;
        if (name_pos > 0) {
            if (name_pos >= name_max - 1) return -1;
            name[name_pos++] = '.';
        }
        if (name_pos + (int)len >= name_max) return -1;
        for (int i = 0; i < len; i++) name[name_pos++] = (char)packet[pos + i];
        pos += len;
        if (name_pos > 253) return -1;
    }
    if (!terminated) return -1;
    name[name_pos] = 0;
    if (!jumped && new_offset <= offset) return -1;
    return jumped ? new_offset : pos;
}

/* 收集服务器候选：仅使用 DHCP 租约下发的 DNS（严格模式，无写死公共后备）。 */
static int dns_collect_servers(uint32_t *out, int max)
{
    int n = 0;
    if (!out || max <= 0) return 0;
    uint32_t dhcp = dhcp64_get_dns();
    if (dhcp) out[n++] = dhcp;
    return n;
}

static int dns_name_matches_host_exact(const char *decoded, const char *host)
{
    int hl = dns_strlen(host);
    while (hl > 0 && host[hl - 1] == '.') hl--;
    if (hl <= 0) return 0;
    int i = 0;
    while (i < hl && decoded[i] && decoded[i] == host[i]) i++;
    return i == hl && decoded[i] == 0;
}

static void dns_name_canon_lower(char *dst, const char *src, int max)
{
    int i = 0;
    while (src[i] && i < max - 1) { dst[i] = dns_tolower(src[i]); i++; }
    while (i > 0 && dst[i - 1] == '.') i--;
    dst[i] = 0;
}

/* 验证 DNS 响应头部与问题区：QR/opcode/ID/qdcount=1，且 QNAME/QTYPE/QCLASS 回显原查询。 */
static int dns_validate_header_question(const char *host, uint16_t qtype,
                                        const uint8_t *resp, int len, uint16_t want_id,
                                        int *qend_out, uint16_t *flags_out)
{
    if (!resp || len < (int)sizeof(dns_header_t) || len > 65535) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    uint16_t flags = ntohs16(h->flags);
    if (ntohs16(h->id) != want_id) return -1;
    if ((flags & 0x8000) == 0) return -1;            /* QR 必须为响应 */
    if ((flags & 0x7800) != 0) return -1;            /* opcode 必须 QUERY */
    if (ntohs16(h->qdcount) != 1) return -1;
    int off = (int)sizeof(dns_header_t);
    char qname[256];
    off = dns_parse_name(resp, len, off, qname, sizeof(qname));
    if (off < 0 || off + 4 > len) return -1;
    if (!dns_name_matches_host_exact(qname, host)) return -1;
    uint16_t qt = (uint16_t)((resp[off] << 8) | resp[off + 1]);
    uint16_t qc = (uint16_t)((resp[off + 2] << 8) | resp[off + 3]);
    if (qt != qtype || qc != DNS_CLASS_IN) return -1;
    if (qend_out) *qend_out = off + 4;
    if (flags_out) *flags_out = flags;
    return 0;
}

static int dns_name_in_list(char list[][256], int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (dns_stricmp(list[i], name) == 0) return 1;
    return 0;
}

/* 校验 answer owner 必须属于 QNAME 或由其 CNAME 链可达；仅保留 CNAME 链与最终 qtype 的
 * IN 记录，重新编码成无压缩、无 authority/additional 的干净响应。 */
static int dns_sanitize_response(const char *host, uint16_t qtype,
                                 const uint8_t *resp, int len, int qend,
                                 uint8_t *clean, int clean_max,
                                 int *clean_len, uint32_t *min_ttl, int *kept_out)
{
    if (!resp || !clean || len < (int)sizeof(dns_header_t) ||
        qend < (int)sizeof(dns_header_t) || qend > len || clean_max < qend)
        return -1;
    dns_header_t *h = (dns_header_t *)resp;
    int ancount = ntohs16(h->ancount);
    if (ancount < 0 || ancount > DNS_MAX_ANS) return -1;

    char allowed[DNS_MAX_CHAIN + 2][256];
    int allowed_n = 0;
    dns_name_canon_lower(allowed[allowed_n], host, (int)sizeof(allowed[0]));
    if (allowed[allowed_n][0] == 0) return -1;
    allowed_n++;

    /* 不动点展开 CNAME 链（与 answer 记录顺序无关），限制深度并拒绝环。
     * expanded 记录已展开过的 CNAME 记录下标，避免下一轮重扫同一记录时把
     * “target 已在 allowed”误判成环；真正成环（target 已可达且非自身）仍拒绝。 */
    uint64_t expanded = 0;
    for (int iter = 0; iter <= DNS_MAX_CHAIN + 1; iter++) {
        int changed = 0;
        int off = qend;
        for (int i = 0; i < ancount; i++) {
            char owner[256];
            off = dns_parse_name(resp, len, off, owner, sizeof(owner));
            if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
            dns_rr_t *rr = (dns_rr_t *)(resp + off);
            int rd_off = off + (int)sizeof(dns_rr_t);
            int rdlen = ntohs16(rr->rdlength);
            if (rd_off + rdlen > len) return -1;
            int rtype = ntohs16(rr->type);
            int rclass = ntohs16(rr->class);
            if (rclass == DNS_CLASS_IN && rtype == DNS_TYPE_CNAME &&
                dns_name_in_list(allowed, allowed_n, owner)) {
                if (i < 64 && !(expanded & (1ULL << i))) {
                    char target[256];
                    if (dns_parse_name(resp, len, rd_off, target, sizeof(target)) < 0)
                        return -1;
                    if (target[0] == 0 || dns_stricmp(target, owner) == 0) return -1;
                    if (dns_name_in_list(allowed, allowed_n, target)) {
                        /* 目标已可达：重复 CNAME 或 A->B->A 环，直接拒绝。 */
                        return -1;
                    }
                    if (allowed_n >= DNS_MAX_CHAIN + 2) return -1;
                    dns_strncpy_lower(allowed[allowed_n], target, (int)sizeof(allowed[0]));
                    allowed_n++;
                    if (i < 64) expanded |= (1ULL << i);
                    changed = 1;
                }
            }
            off = rd_off + rdlen;
        }
        if (!changed) break;
    }

    /* 输出干净报文：原头部 + 问题区 + 仅验证过的 answer 记录（名字解压、去除压缩指针）。 */
    dns_memcpy(clean, resp, (size_t)qend);
    int pos = qend;
    int kept = 0;
    uint32_t mn = 0xFFFFFFFFu;
    int off = qend;
    for (int i = 0; i < ancount; i++) {
        char owner[256];
        off = dns_parse_name(resp, len, off, owner, sizeof(owner));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        int rd_off = off + (int)sizeof(dns_rr_t);
        int rdlen = ntohs16(rr->rdlength);
        if (rd_off + rdlen > len) return -1;
        int rtype = ntohs16(rr->type);
        int rclass = ntohs16(rr->class);
        if (!dns_name_in_list(allowed, allowed_n, owner)) return -1;
        int keep = (rclass == DNS_CLASS_IN) &&
                   (rtype == DNS_TYPE_CNAME || rtype == (int)qtype);
        if (keep) {
            int n = dns_encode_name(owner, clean + pos, clean_max - pos);
            if (n <= 0) return -1;
            pos += n;
            if (pos + (int)sizeof(dns_rr_t) > clean_max) return -1;
            int rr_start = pos;
            dns_memcpy(clean + pos, rr, sizeof(dns_rr_t));
            pos += (int)sizeof(dns_rr_t);
            int out_start = pos;
            if (rtype == DNS_TYPE_CNAME || rtype == DNS_TYPE_NS || rtype == DNS_TYPE_PTR) {
                char target[256];
                if (dns_parse_name(resp, len, rd_off, target, sizeof(target)) < 0)
                    return -1;
                int tn = dns_encode_name(target, clean + pos, clean_max - pos);
                if (tn <= 0) return -1;
                pos += tn;
            } else if (rtype == DNS_TYPE_MX) {
                if (rdlen < 3) return -1;
                if (pos + 2 > clean_max) return -1;
                clean[pos++] = resp[rd_off];
                clean[pos++] = resp[rd_off + 1];
                char target[256];
                if (dns_parse_name(resp, len, rd_off + 2, target, sizeof(target)) < 0)
                    return -1;
                int tn = dns_encode_name(target, clean + pos, clean_max - pos);
                if (tn <= 0) return -1;
                pos += tn;
            } else if (rtype == DNS_TYPE_SRV) {
                if (rdlen < 7 || pos + 6 > clean_max) return -1;
                dns_memcpy(clean + pos, resp + rd_off, 6);
                pos += 6;
                char target[256];
                if (dns_parse_name(resp, len, rd_off + 6, target, sizeof(target)) < 0)
                    return -1;
                int tn = dns_encode_name(target, clean + pos, clean_max - pos);
                if (tn <= 0) return -1;
                pos += tn;
            } else if (rtype == DNS_TYPE_A) {
                if (rdlen != 4 || pos + 4 > clean_max) return -1;
                dns_memcpy(clean + pos, resp + rd_off, 4);
                pos += 4;
            } else if (rtype == DNS_TYPE_AAAA) {
                if (rdlen != 16 || pos + 16 > clean_max) return -1;
                dns_memcpy(clean + pos, resp + rd_off, 16);
                pos += 16;
            } else if (rtype == DNS_TYPE_TXT) {
                int p = 0;
                while (p < rdlen) {
                    int sl = resp[rd_off + p++];
                    if (p + sl > rdlen) return -1;
                    p += sl;
                }
                if (pos + rdlen > clean_max) return -1;
                dns_memcpy(clean + pos, resp + rd_off, rdlen);
                pos += rdlen;
            } else {
                if (pos + rdlen > clean_max) return -1;
                dns_memcpy(clean + pos, resp + rd_off, rdlen);
                pos += rdlen;
            }
            int out_rdlen = pos - out_start;
            if (out_rdlen > 65535) return -1;
            clean[rr_start + 8] = (uint8_t)(out_rdlen >> 8);
            clean[rr_start + 9] = (uint8_t)(out_rdlen & 0xFF);
            uint32_t ttl = ntohl32(rr->ttl);
            if (ttl < mn) mn = ttl;
            kept++;
        }
        off = rd_off + rdlen;
    }

    clean[4] = 0; clean[5] = 1;                       /* qdcount = 1 */
    clean[6] = (uint8_t)(kept >> 8); clean[7] = (uint8_t)(kept & 0xFF); /* ancount */
    clean[8] = 0; clean[9] = 0;                       /* nscount = 0 */
    clean[10] = 0; clean[11] = 0;                     /* arcount = 0 */
    if (clean_len) *clean_len = pos;
    if (min_ttl) *min_ttl = kept ? mn : 0;
    if (kept_out) *kept_out = kept;
    return 0;
}

static int dns_cache_get(const char *host, uint16_t qtype, uint8_t *out, int max)
{
    int idx = -1;
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < DNS_MAX_CACHE; i++) {
        if (!dns_cache[i].valid) continue;
        if (dns_cache[i].expires_ms <= now) { dns_cache[i].valid = 0; continue; }
        if (dns_cache[i].qtype == qtype && dns_stricmp(dns_cache[i].name, host) == 0) {
            idx = i; break;
        }
    }
    if (idx < 0) return -1;
    int n = dns_cache[idx].len;
    if (n > max) return -1;
    dns_memcpy(out, dns_cache[idx].packet, n);
    return n;
}

static void dns_cache_put_clean(const char *host, uint16_t qtype,
                                const uint8_t *clean, int len, uint32_t ttl)
{
    if (len <= 0 || len > DNS_CACHE_PKT || ttl == 0) return;
    if (ttl > DNS_MAX_TTL) ttl = DNS_MAX_TTL;
    int idx = -1, free_idx = -1;
    for (int i = 0; i < DNS_MAX_CACHE; i++) {
        if (!dns_cache[i].valid) { if (free_idx < 0) free_idx = i; continue; }
        if (dns_cache[i].qtype == qtype && dns_stricmp(dns_cache[i].name, host) == 0) {
            idx = i; break;
        }
    }
    if (idx < 0) idx = free_idx;
    if (idx < 0) {
        idx = 0;
        for (int i = 1; i < DNS_MAX_CACHE; i++)
            if (dns_cache[i].expires_ms < dns_cache[idx].expires_ms) idx = i;
    }
    dns_cache[idx].valid = 1;
    dns_strncpy_lower(dns_cache[idx].name, host, sizeof(dns_cache[idx].name));
    dns_cache[idx].qtype = qtype;
    dns_cache[idx].len = (uint16_t)len;
    dns_cache[idx].expires_ms = pit64_get_ms() + (uint64_t)ttl * 1000ULL;
    dns_memcpy(dns_cache[idx].packet, clean, len);
}

/* TC=1 时走 TCP 53 取完整响应（RFC 1035 4.2.2）。 */
static int dns_tcp_exchange(uint32_t server, const uint8_t *query, int qlen,
                            uint8_t *resp, int rmax)
{
    int s = -1;
    for (int tries = 0; tries < 8 && s < 0; tries++) {
        uint16_t lport = dns_rand_port();
        if (lport == DNS_SERVER_PORT) continue;
        s = tcp64_connect(server, DNS_SERVER_PORT, lport);
    }
    if (s < 0) return -1;
    uint64_t t0 = pit64_get_ms();
    while (tcp64_get_state(s) == 2) {
        net64_poll();
        if (pit64_get_ms() - t0 > 5000) {
            tcp64_release(s);
            return -1;
        }
        for (volatile int d = 0; d < 20000; d++);
    }
    if (tcp64_get_state(s) != 4) { tcp64_release(s); return -1; }

    uint8_t msg[512 + 2];
    if (qlen + 2 > (int)sizeof(msg)) { tcp64_release(s); return -1; }
    msg[0] = (uint8_t)(qlen >> 8); msg[1] = (uint8_t)(qlen & 0xFF);
    dns_memcpy(msg + 2, query, qlen);
    int sent = 0;
    while (sent < qlen + 2) {
        int r = tcp64_send(s, msg + sent, qlen + 2 - sent);
        if (r > 0) sent += r;
        else if (r == -11) { net64_poll(); continue; }
        else { tcp64_release(s); return -1; }
    }
    uint8_t lenbuf[2];
    int got = 0, need = 2;
    t0 = pit64_get_ms();
    while (got < 2) {
        net64_poll();
        int r = tcp64_recv(s, lenbuf + got, 2 - got);
        if (r > 0) got += r;
        else if (tcp64_get_state(s) == 0 || pit64_get_ms() - t0 > 5000) {
            tcp64_release(s); return -1;
        }
    }
    int msglen = ((int)lenbuf[0] << 8) | lenbuf[1];
    if (msglen <= 0 || msglen > rmax) { tcp64_release(s); return -1; }
    got = 0;
    t0 = pit64_get_ms();
    while (got < msglen) {
        net64_poll();
        int r = tcp64_recv(s, resp + got, msglen - got);
        if (r > 0) got += r;
        else if (tcp64_get_state(s) == 0 || pit64_get_ms() - t0 > 5000) {
            tcp64_release(s); return -1;
        }
    }
    (void)need;
    tcp64_close(s);
    return msglen;
}

/* 一次性完整查询：返回清洗后的响应长度（>0）或 -1。resp 含 DNS 报文。 */
static int dns_exchange(const char *host, uint16_t qtype, uint8_t *resp, int rmax)
{
    if (!dns_initialized || !host || !resp || rmax < 64) return -1;

    /* DHCP DNS 配置变化时清空缓存，避免旧服务器/旧租约污染残留。 */
    uint32_t cur_dns = dhcp64_get_dns();
    if (cur_dns != dns_last_dhcp_server) {
        dns64_flush_cache();
        dns_last_dhcp_server = cur_dns;
    }

    int cached = dns_cache_get(host, qtype, resp, rmax);
    if (cached > 0) { dns_stat_cache_hits++; return cached; }

    uint8_t query[512];
    if (dns_strlen(host) <= 0 || dns_strlen(host) > 253) return -1;
    dns_header_t *qh = (dns_header_t *)query;
    int pos = sizeof(dns_header_t);
    int nlen = dns_encode_name(host, query + pos, (int)sizeof(query) - pos - 4);
    if (nlen <= 0) return -1;
    pos += nlen;
    uint16_t qid = dns_rand_u16();
    qh->id = htons16(qid);
    qh->flags = htons16(0x0100);   /* RD=1 */
    qh->qdcount = htons16(1);
    qh->ancount = 0; qh->nscount = 0; qh->arcount = 0;
    query[pos++] = (uint8_t)(qtype >> 8); query[pos++] = (uint8_t)qtype;
    query[pos++] = 0; query[pos++] = DNS_CLASS_IN;

    uint32_t servers[4];
    int nsrv = dns_collect_servers(servers, 4);
    if (nsrv <= 0) return -1;

    uint8_t clean[DNS_MAX_PKT];
    for (int si = 0; si < nsrv; si++) {
        uint32_t server = servers[si];

        /* 每个查询独立 UDP socket + CSPRNG 随机源端口（避免固定端口可预测）。 */
        int us = -1;
        uint16_t cli_port = 0;
        for (int a = 0; a < 32 && us < 0; a++) {
            uint16_t p = dns_rand_port();
            if (p == DNS_SERVER_PORT) continue;
            us = udp64_bind_ex(p, 0, 0);
            if (us >= 0) cli_port = p;
        }
        if (us < 0 || cli_port == 0) continue;

        (void)udp64_take_error(us);
        dns_stat_queries++;
        int send_rc = -1;
        for (int k = 0; k < 12 && send_rc < 0; k++) {
            send_rc = udp64_send_ex(server, cli_port, DNS_SERVER_PORT, query, pos, 64);
            if (send_rc < 0) {
                net64_poll();
                for (volatile int d = 0; d < 200000; d++);
            }
        }
        if (send_rc < 0) { udp64_unbind(us); continue; }

        int result_len = -1;
        int stop_all = 0;
        uint64_t start = pit64_get_ms();
        uint64_t last_tx = start;
        while (!stop_all && pit64_get_ms() - start < 2500ULL) {
            net64_poll();
            uint32_t sip = 0; uint16_t sport = 0;
            int len;
            while ((len = udp64_recv_ex(us, resp, rmax, &sip, &sport, 0, 0, 0)) > 0) {
                if (sport != DNS_SERVER_PORT || sip != server ||
                    len < (int)sizeof(dns_header_t)) {
                    dns_stat_rejected++;
                    continue;
                }
                int qend = 0;
                uint16_t rflags = 0;
                if (dns_validate_header_question(host, qtype, resp, len, qid,
                                                 &qend, &rflags) != 0) {
                    dns_stat_rejected++;
                    continue;
                }
                uint8_t rcode = (uint8_t)(rflags & 0x000F);
                if (rcode != 0) {
                    if (rcode == 3) { result_len = -1; stop_all = 1; }
                    break;   /* SERVFAIL/REFUSED 等换下一个服务器 */
                }
                const uint8_t *source_resp = resp;
                int source_len = len;
                int source_qend = qend;
                if (rflags & 0x0200) {   /* TC -> TCP，仍走同一严格校验 */
                    int tlen = dns_tcp_exchange(server, query, pos, resp, rmax);
                    if (tlen <= 0) { dns_stat_rejected++; continue; }
                    int tqend = 0; uint16_t tflags = 0;
                    if (dns_validate_header_question(host, qtype, resp, tlen, qid,
                                                     &tqend, &tflags) != 0 ||
                        (tflags & 0x000F) != 0) {
                        dns_stat_rejected++;
                        continue;
                    }
                    source_resp = resp;
                    source_len = tlen;
                    source_qend = tqend;
                }
                int clen = 0, kept = 0;
                uint32_t min_ttl = 0;
                if (dns_sanitize_response(host, qtype, source_resp, source_len,
                                          source_qend, clean, (int)sizeof(clean),
                                          &clen, &min_ttl, &kept) != 0 ||
                    clen <= 0 || kept <= 0 || clen > rmax) {
                    dns_stat_rejected++;
                    continue;
                }
                dns_stat_answers++;
                dns_memcpy(resp, clean, clen);
                if (clen <= DNS_CACHE_PKT && min_ttl > 0)
                    dns_cache_put_clean(host, qtype, clean, clen, min_ttl);
                result_len = clen;
                stop_all = 1;
                break;
            }
            if (stop_all) break;
            if (pit64_get_ms() - last_tx >= 900ULL) {
                udp64_send_ex(server, cli_port, DNS_SERVER_PORT, query, pos, 64);
                last_tx = pit64_get_ms();
            }
            for (volatile int d = 0; d < 20000; d++);
        }
        udp64_unbind(us);
        if (result_len > 0) return result_len;
        if (stop_all) return -1;   /* 匹配的 NXDOMAIN，不再尝试其他服务器 */
    }
    return -1;
}

/* 解析指定类型 RR；返回记录数量，或负数错误。 */
typedef struct {
    uint8_t type;
    uint32_t ttl;
    const uint8_t *rdata;
    int rdlen;
    int rdata_off;
} dns_answer_view_t;

static int dns_walk_answers(const uint8_t *resp, int len, uint16_t want_type,
                            char *cname_out, int cname_max,
                            int (*cb)(const uint8_t *, int, const dns_rr_t *, int, void *),
                            void *ctx)
{
    if (len < (int)sizeof(dns_header_t)) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    if ((ntohs16(h->flags) & 0x8000) == 0) return -1;
    if ((ntohs16(h->flags) & 0x000F) != 0) return -1;
    int qd = ntohs16(h->qdcount), an = ntohs16(h->ancount);
    int off = sizeof(dns_header_t);
    char tmp[256];
    for (int i = 0; i < qd; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + 4 > len) return -1;
        off += 4;
    }
    int count = 0;
    for (int i = 0; i < an; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        off += sizeof(dns_rr_t);
        int rdlen = ntohs16(rr->rdlength);
        if (off + rdlen > len) return -1;
        int rtype = ntohs16(rr->type);
        int rclass = ntohs16(rr->class);
        if (rclass == DNS_CLASS_IN && rtype == (int)want_type) {
            if (cb) {
                int rc = cb(resp, len, rr, off, ctx);
                if (rc < 0) return rc;
                if (rc > 0) count++;
            } else count++;
        } else if (rtype == DNS_TYPE_CNAME && cname_out) {
            int npos = dns_parse_name(resp, len, off, cname_out, cname_max);
            if (npos > 0) (void)npos;
        }
        off += rdlen;
    }
    return count;
}

struct a_ctx { uint32_t *out; int max; int n; };
static int dns_cb_a(const uint8_t *resp, int len, const dns_rr_t *rr, int off, void *vctx)
{
    (void)resp; (void)rr;
    struct a_ctx *c = (struct a_ctx *)vctx;
    if (off + 4 > len || c->n >= c->max) return 0;
    c->out[c->n++] = ((uint32_t)resp[off] << 24) | ((uint32_t)resp[off + 1] << 16) |
                     ((uint32_t)resp[off + 2] << 8) | resp[off + 3];
    return 1;
}
struct aaaa_ctx { uint8_t *out; int max; int n; };
static int dns_cb_aaaa(const uint8_t *resp, int len, const dns_rr_t *rr, int off, void *vctx)
{
    (void)rr;
    struct aaaa_ctx *c = (struct aaaa_ctx *)vctx;
    if (off + 16 > len || c->n >= c->max) return 0;
    dns_memcpy(c->out + c->n * 16, resp + off, 16);
    c->n++;
    return 1;
}
struct name_ctx { const uint8_t *resp; int len; char *out; int max; int found; };
static int dns_cb_name(const uint8_t *resp, int len, const dns_rr_t *rr, int off, void *vctx)
{
    (void)rr;
    struct name_ctx *c = (struct name_ctx *)vctx;
    if (c->found) return 0;
    int np = dns_parse_name(resp, len, off, c->out, c->max);
    if (np < 0) return -1;
    c->found = 1;
    return 1;
}

int dns64_resolve_a(const char *host, uint32_t *out, int max)
{
    if (!host || !out || max <= 0) return -1;
    char target[256];
    int tlen = dns_strlen(host);
    if (tlen <= 0 || tlen > 253) return -1;
    for (int i = 0; i <= tlen && i < (int)sizeof(target); i++) target[i] = host[i];
    if (tlen > 64) { /* 缓存键限制 63，但查询仍可用原串；缩短链目标由响应给出 */ }

    for (int depth = 0; depth < 4; depth++) {
        uint8_t resp[DNS_MAX_PKT];
        int len = dns_exchange(target, DNS_TYPE_A, resp, sizeof(resp));
        if (len <= 0) return -1;
        struct a_ctx c = { out, max, 0 };
        char cname[256]; cname[0] = 0;
        int n = dns_walk_answers(resp, len, DNS_TYPE_A, depth < 3 ? cname : NULL,
                                 sizeof(cname), dns_cb_a, &c);
        if (n > 0) return c.n;
        if (depth == 3 || cname[0] == 0) return -1;
        if (dns_stricmp(cname, target) == 0) return -1;
        int nlen = dns_strlen(cname);
        if (nlen <= 0 || nlen > 253) return -1;
        for (int i = 0; i <= nlen; i++) target[i] = cname[i];
    }
    return -1;
}

uint32_t dns64_resolve(const char *hostname)
{
    if (!dns_initialized || !hostname) return 0;
    /* 点分 IP 字面量直接返回 */
    {
        const char *p = hostname;
        uint32_t parts[4] = {0};
        int idx = 0, ok = 1;
        if (*p == 0) ok = 0;
        while (*p && idx < 4) {
            uint32_t v = 0; int digits = 0;
            while (*p >= '0' && *p <= '9') {
                v = v * 10 + (uint32_t)(*p - '0');
                if (v > 255) { ok = 0; break; }
                p++; digits++;
            }
            if (!digits) { ok = 0; break; }
            parts[idx++] = v;
            if (*p == '.') { p++; if (idx == 4) ok = 0; }
            else if (*p != 0) ok = 0;
        }
        if (ok && idx == 4 && *p == 0)
            return (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    }
    if (dns_stricmp(hostname, "localhost") == 0) return 0x7F000001u;
    uint32_t ip = 0;
    if (dns64_resolve_a(hostname, &ip, 1) > 0) return ip;
    return 0;
}

int dns64_resolve_aaaa(const char *host, uint8_t *out, int max)
{
    if (!host || !out || max <= 0) return -1;
    char target[256];
    int tlen = dns_strlen(host);
    if (tlen <= 0 || tlen > 253) return -1;
    for (int i = 0; i <= tlen; i++) target[i] = host[i];
    for (int depth = 0; depth < 4; depth++) {
        uint8_t resp[DNS_MAX_PKT];
        int len = dns_exchange(target, DNS_TYPE_AAAA, resp, sizeof(resp));
        if (len <= 0) return -1;
        struct aaaa_ctx c = { out, max, 0 };
        char cname[256]; cname[0] = 0;
        int n = dns_walk_answers(resp, len, DNS_TYPE_AAAA, depth < 3 ? cname : NULL,
                                 sizeof(cname), dns_cb_aaaa, &c);
        if (n > 0) return c.n;
        if (depth == 3 || cname[0] == 0 || dns_stricmp(cname, target) == 0) return -1;
        int nlen = dns_strlen(cname);
        if (nlen <= 0 || nlen > 253) return -1;
        for (int i = 0; i <= nlen; i++) target[i] = cname[i];
    }
    return -1;
}

int dns64_resolve_cname(const char *host, char *cname, int max)
{
    if (!host || !cname || max <= 0) return -1;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(host, DNS_TYPE_CNAME, resp, sizeof(resp));
    if (len <= 0) return -1;
    struct name_ctx c = { resp, len, cname, max, 0 };
    dns_walk_answers(resp, len, DNS_TYPE_CNAME, 0, 0, dns_cb_name, &c);
    return c.found ? 0 : -1;
}

int dns64_resolve_ns(const char *host, char *ns, int max)
{
    if (!host || !ns || max <= 0) return -1;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(host, DNS_TYPE_NS, resp, sizeof(resp));
    if (len <= 0) return -1;
    struct name_ctx c = { resp, len, ns, max, 0 };
    dns_walk_answers(resp, len, DNS_TYPE_NS, 0, 0, dns_cb_name, &c);
    return c.found ? 0 : -1;
}

int dns64_resolve_ptr(uint32_t ip, char *name, int max)
{
    if (!name || max <= 0) return -1;
    char rev[64];
    int p = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t b = (ip >> (i * 8)) & 0xFF;
        char tmp[4]; int t = 0;
        if (b >= 100) tmp[t++] = (char)('0' + b / 100);
        if (b >= 10) tmp[t++] = (char)('0' + (b / 10) % 10);
        tmp[t++] = (char)('0' + b % 10);
        for (int j = 0; j < t; j++) rev[p++] = tmp[j];
        rev[p++] = '.';
    }
    const char *suffix = "in-addr.arpa";
    for (int i = 0; suffix[i]; i++) rev[p++] = suffix[i];
    rev[p] = 0;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(rev, DNS_TYPE_PTR, resp, sizeof(resp));
    if (len <= 0) return -1;
    struct name_ctx c = { resp, len, name, max, 0 };
    dns_walk_answers(resp, len, DNS_TYPE_PTR, 0, 0, dns_cb_name, &c);
    return c.found ? 0 : -1;
}

int dns64_resolve_txt(const char *host, char *txt, int max)
{
    if (!host || !txt || max <= 0) return -1;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(host, DNS_TYPE_TXT, resp, sizeof(resp));
    if (len <= 0) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    int qd = ntohs16(h->qdcount), an = ntohs16(h->ancount);
    int off = sizeof(dns_header_t); char tmp[256];
    for (int i = 0; i < qd; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + 4 > len) return -1;
        off += 4;
    }
    for (int i = 0; i < an; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        off += sizeof(dns_rr_t);
        int rdlen = ntohs16(rr->rdlength);
        if (off + rdlen > len) return -1;
        if (ntohs16(rr->type) == DNS_TYPE_TXT && ntohs16(rr->class) == DNS_CLASS_IN) {
            int outp = 0, p = off, end = off + rdlen;
            while (p < end) {
                int sl = resp[p++];
                if (p + sl > end) break;
                for (int j = 0; j < sl && outp < max - 1; j++) txt[outp++] = (char)resp[p + j];
                p += sl;
            }
            txt[outp] = 0;
            return outp;
        }
        off += rdlen;
    }
    return -1;
}

int dns64_resolve_mx(const char *host, uint16_t *pref, char *mx, int max)
{
    if (!host || !mx || max <= 0) return -1;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(host, DNS_TYPE_MX, resp, sizeof(resp));
    if (len <= 0) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    int qd = ntohs16(h->qdcount), an = ntohs16(h->ancount);
    int off = sizeof(dns_header_t); char tmp[256];
    for (int i = 0; i < qd; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + 4 > len) return -1;
        off += 4;
    }
    for (int i = 0; i < an; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        off += sizeof(dns_rr_t);
        int rdlen = ntohs16(rr->rdlength);
        if (off + rdlen > len) return -1;
        if (ntohs16(rr->type) == DNS_TYPE_MX && rdlen >= 3 &&
            ntohs16(rr->class) == DNS_CLASS_IN) {
            if (pref) *pref = ntohs16((uint16_t)((resp[off] << 8) | resp[off + 1]));
            if (dns_parse_name(resp, len, off + 2, mx, max) < 0) return -1;
            return 0;
        }
        off += rdlen;
    }
    return -1;
}

int dns64_resolve_srv(const char *host, uint16_t *port, char *target, int max)
{
    if (!host || !target || max <= 0) return -1;
    uint8_t resp[DNS_MAX_PKT];
    int len = dns_exchange(host, DNS_TYPE_SRV, resp, sizeof(resp));
    if (len <= 0) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    int qd = ntohs16(h->qdcount), an = ntohs16(h->ancount);
    int off = sizeof(dns_header_t); char tmp[256];
    for (int i = 0; i < qd; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + 4 > len) return -1;
        off += 4;
    }
    for (int i = 0; i < an; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) return -1;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        off += sizeof(dns_rr_t);
        int rdlen = ntohs16(rr->rdlength);
        if (off + rdlen > len) return -1;
        if (ntohs16(rr->type) == DNS_TYPE_SRV && rdlen >= 7 &&
            ntohs16(rr->class) == DNS_CLASS_IN) {
            if (port) *port = (uint16_t)((resp[off + 4] << 8) | resp[off + 5]);
            if (dns_parse_name(resp, len, off + 6, target, max) < 0) return -1;
            return 0;
        }
        off += rdlen;
    }
    return -1;
}
