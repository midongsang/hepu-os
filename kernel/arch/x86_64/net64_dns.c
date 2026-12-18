/* ============================================================================
 * 赫普OS 64位 - DNS 客户端（RFC 1035）
 * 记录类型：A / AAAA / CNAME / PTR / TXT / MX / NS / SRV
 * 能力：多服务器重试、事务 ID/源地址校验、TC 后 TCP 回退、TTL 缓存、
 *       CNAME 链跟随（A/AAAA）。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

#define DNS_SERVER_PORT 53
#define DNS_MAX_CACHE 16
#define DNS_CACHE_PKT 512
#define DNS_MAX_PKT 2048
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
extern void *kmalloc(uint64_t size);
extern void kfree(void *ptr);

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

static dns_cache_t dns_cache[DNS_MAX_CACHE];
static int dns_initialized = 0;
static uint16_t dns_id = 0x1234;
static int dns_udp_sock = -1;
static uint16_t dns_tcp_ephemeral = 41000;

void dns64_init(void)
{
    for (int i = 0; i < DNS_MAX_CACHE; i++) dns_cache[i].valid = 0;
    dns_udp_sock = -1;
    dns_initialized = 1;
    vga_puts("[DNS64] DNS resolver initialized (A/AAAA/CNAME/PTR/TXT/MX/NS/SRV)\n");
}

void dns64_flush_cache(void)
{
    for (int i = 0; i < DNS_MAX_CACHE; i++) dns_cache[i].valid = 0;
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
    int pos = offset, name_pos = 0, jumped = 0, new_offset = offset, jumps = 0;
    while (pos < packet_len) {
        uint8_t len = packet[pos];
        if (len == 0) {
            pos++;
            if (!jumped) new_offset = pos;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= packet_len) return -1;
            uint16_t ptr = (uint16_t)(((len & 0x3F) << 8) | packet[pos + 1]);
            if (ptr >= packet_len || ptr >= pos || ++jumps > 64) return -1;
            if (!jumped) new_offset = pos + 2;
            pos = ptr;
            jumped = 1;
            continue;
        }
        if (len & 0xC0) return -1;   /* 保留标签类型 */
        pos++;
        if (pos + len > packet_len) return -1;
        if (name_pos > 0 && name_pos < name_max - 1 && name) name[name_pos++] = '.';
        for (int i = 0; i < len && name_pos < name_max - 1; i++)
            if (name) name[name_pos++] = (char)packet[pos + i];
        pos += len;
    }
    if (name) name[name_pos] = 0;
    if (!jumped && pos <= offset) return -1;
    return jumped ? new_offset : pos;
}

/* 收集服务器候选（去重）：DHCP → QEMU slirp → 公共后备 */
static int dns_collect_servers(uint32_t *out, int max)
{
    static const uint32_t fallback[] = {0x0A000203u, 0x08080808u, 0x01010101u, 0x09090909u};
    int n = 0;
    uint32_t dhcp = dhcp64_get_dns();
    if (dhcp) out[n++] = dhcp;
    for (unsigned i = 0; i < sizeof(fallback) / sizeof(fallback[0]) && n < max; i++) {
        int dup = 0;
        for (int j = 0; j < n; j++) if (out[j] == fallback[i]) { dup = 1; break; }
        if (!dup) out[n++] = fallback[i];
    }
    return n;
}

static int dns_parse_min_ttl(const uint8_t *resp, int len, uint32_t *min_ttl)
{
    *min_ttl = 0;
    if (len < (int)sizeof(dns_header_t)) return -1;
    dns_header_t *h = (dns_header_t *)resp;
    int qd = ntohs16(h->qdcount), an = ntohs16(h->ancount);
    int off = sizeof(dns_header_t);
    char tmp[256];
    for (int i = 0; i < qd; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + 4 > len) return -1;
        off += 4;
    }
    uint32_t mn = 0xFFFFFFFFu;
    for (int i = 0; i < an; i++) {
        off = dns_parse_name(resp, len, off, tmp, sizeof(tmp));
        if (off < 0 || off + (int)sizeof(dns_rr_t) > len) break;
        dns_rr_t *rr = (dns_rr_t *)(resp + off);
        off += sizeof(dns_rr_t);
        uint16_t rdlen = ntohs16(rr->rdlength);
        if (off + rdlen > len) break;
        uint32_t ttl = ntohl32(rr->ttl);
        if (ttl < mn) mn = ttl;
        off += rdlen;
    }
    if (mn != 0xFFFFFFFFu) *min_ttl = mn;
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
    if (n > max) n = max;
    dns_memcpy(out, dns_cache[idx].packet, n);
    return n;
}

static void dns_cache_put(const char *host, uint16_t qtype, const uint8_t *resp, int len)
{
    if (len <= 0 || len > DNS_CACHE_PKT) return;
    uint32_t ttl = 0;
    if (dns_parse_min_ttl(resp, len, &ttl) != 0 || ttl == 0) return;
    if (ttl > 86400u * 7) ttl = 86400u * 7;
    int idx = -1, free_idx = -1;
    for (int i = 0; i < DNS_MAX_CACHE; i++) {
        if (!dns_cache[i].valid) { if (free_idx < 0) free_idx = i; continue; }
        if (dns_cache[i].qtype == qtype && dns_stricmp(dns_cache[i].name, host) == 0) {
            idx = i; break;
        }
    }
    if (idx < 0) idx = free_idx;
    if (idx < 0) {
        /* 淘汰最早过期 */
        idx = 0;
        for (int i = 1; i < DNS_MAX_CACHE; i++)
            if (dns_cache[i].expires_ms < dns_cache[idx].expires_ms) idx = i;
    }
    dns_cache[idx].valid = 1;
    dns_strncpy_lower(dns_cache[idx].name, host, sizeof(dns_cache[idx].name));
    dns_cache[idx].qtype = qtype;
    dns_cache[idx].len = (uint16_t)len;
    dns_cache[idx].expires_ms = pit64_get_ms() + (uint64_t)ttl * 1000ULL;
    dns_memcpy(dns_cache[idx].packet, resp, len);
}

/* TC=1 时走 TCP 53 取完整响应（RFC 1035 4.2.2）。 */
static int dns_tcp_exchange(uint32_t server, const uint8_t *query, int qlen,
                            uint8_t *resp, int rmax)
{
    uint16_t lport = dns_tcp_ephemeral++;
    if (dns_tcp_ephemeral < 41000 || dns_tcp_ephemeral > 65000) dns_tcp_ephemeral = 41000;
    int s = tcp64_connect(server, DNS_SERVER_PORT, lport);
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

/* 一次性完整查询：返回响应长度（>0）或 -1。resp 含 DNS 报文。 */
static int dns_exchange(const char *host, uint16_t qtype, uint8_t *resp, int rmax)
{
    if (!dns_initialized || !host || !resp || rmax < 64) return -1;
    int cached = dns_cache_get(host, qtype, resp, rmax);
    if (cached > 0) return cached;

    uint8_t query[512];
    if (dns_strlen(host) > 253) return -1;
    dns_header_t *qh = (dns_header_t *)query;
    int pos = sizeof(dns_header_t);
    int nlen = dns_encode_name(host, query + pos, (int)sizeof(query) - pos - 4);
    if (nlen <= 0) return -1;
    pos += nlen;
    uint16_t qid = ++dns_id;
    if (qid == 0) qid = ++dns_id;
    qh->id = htons16(qid);
    qh->flags = htons16(0x0100);   /* RD=1 */
    qh->qdcount = htons16(1);
    qh->ancount = 0; qh->nscount = 0; qh->arcount = 0;
    query[pos++] = (uint8_t)(qtype >> 8); query[pos++] = (uint8_t)qtype;
    query[pos++] = 0; query[pos++] = DNS_CLASS_IN;

    if (dns_udp_sock < 0) {
        dns_udp_sock = udp64_bind_ex(0, 0, 0);
        if (dns_udp_sock < 0) return -1;
    }
    uint16_t cli_port = 0;
    { extern int udp64_get_port(int); int p = udp64_get_port(dns_udp_sock); cli_port = p > 0 ? (uint16_t)p : 0; }

    uint32_t servers[6];
    int nsrv = dns_collect_servers(servers, 6);
    for (int si = 0; si < nsrv; si++) {
        uint32_t server = servers[si];
        (void)udp64_take_error(dns_udp_sock);
        int send_rc = -1;
        for (int k = 0; k < 12 && send_rc < 0; k++) {
            send_rc = udp64_send_ex(server, cli_port, DNS_SERVER_PORT, query, pos, 64);
            if (send_rc < 0) {
                net64_poll();
                for (volatile int d = 0; d < 200000; d++);
            }
        }
        if (send_rc < 0) continue;

        uint64_t start = pit64_get_ms();
        uint64_t last_tx = start;
        while (pit64_get_ms() - start < 2500ULL) {
            net64_poll();
            uint32_t sip = 0; uint16_t sport = 0;
            int len = udp64_recv_ex(dns_udp_sock, resp, rmax, &sip, &sport, 0, 0, 0);
            if (len > 0) {
                if (sport != DNS_SERVER_PORT || sip != server || len < (int)sizeof(dns_header_t))
                    continue;
                dns_header_t *rh = (dns_header_t *)resp;
                if (ntohs16(rh->id) != qid) continue;
                if ((ntohs16(rh->flags) & 0x8000) == 0) continue;   /* QR=0 */
                if ((ntohs16(rh->flags) & 0x000F) != 0) return -1;   /* NXDOMAIN/SERVFAIL */
                if (ntohs16(rh->flags) & 0x0200) {                   /* TC -> TCP */
                    int tlen = dns_tcp_exchange(server, query, pos, resp, rmax);
                    if (tlen <= 0) return -1;
                    dns_header_t *th = (dns_header_t *)resp;
                    if (ntohs16(th->id) != qid) return -1;
                    dns_cache_put(host, qtype, resp, tlen);
                    return tlen;
                }
                dns_cache_put(host, qtype, resp, len);
                return len;
            }
            if (pit64_get_ms() - last_tx >= 900ULL) {
                udp64_send_ex(server, cli_port, DNS_SERVER_PORT, query, pos, 64);
                last_tx = pit64_get_ms();
            }
            for (volatile int d = 0; d < 20000; d++);
        }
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
