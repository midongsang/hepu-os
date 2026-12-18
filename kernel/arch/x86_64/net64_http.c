/* ============================================================================
 * 赫普OS 64位 - HTTP/1.1 客户端
 * 覆盖：GET/POST/HEAD、Host 端口、Content-Length、chunked 解码、
 *       301/302/303/307/308 重定向、Content-Length 截断。
 * HTTPS 复用既有 TLS1.2 客户端（当前仅 GET 链路）。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "tls12_client.h"

#define HTTP_PORT 80
#define HTTP_HDR_MAX 1024
#define HTTP_URL_MAX 640
#define HTTP_REDIRECT_MAX 4
#define TCP_ESTABLISHED 4

extern void vga_puts(const char *s);
extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
extern int tcp64_send(int sock, const uint8_t *data, int length);
extern int tcp64_recv(int sock, uint8_t *buffer, int max_len);
extern int tcp64_recv_ex(int sock, uint8_t *buffer, int max_len, int flags);
extern int tcp64_close(int sock);
extern int tcp64_get_state(int sock);
extern int tcp64_pending(int sock);
extern int tcp64_take_error(int sock);
extern uint32_t dns64_resolve(const char *hostname);
extern uint64_t pit64_get_ms(void);
extern void net64_poll(void);
extern int copy_to_user(void *, const void *, unsigned long);

static void http_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}
static int http_strlen(const char *s) { int i = 0; while (s[i]) i++; return i; }
static char http_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int http_starts_ci(const char *s, const char *pfx) {
    while (*pfx) {
        if (http_lower(*s) != http_lower(*pfx)) return 0;
        s++; pfx++;
    }
    return 1;
}
static int http_strncmp_ci(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) {
        char ca = http_lower(a[i]), cb = http_lower(b[i]);
        if (ca != cb) return (unsigned char)ca - (unsigned char)cb;
    }
    return 0;
}

static uint16_t http_local_port = 20000;
static uint16_t http_next_port(void)
{
    uint16_t p = http_local_port++;
    if (http_local_port >= 39000) http_local_port = 20000;
    return p;
}

static void http_itoa(int n, char *s) {
    int i = 0, sign = n;
    char tmp[16];
    if (n < 0) n = -n;
    do { tmp[i++] = (char)('0' + n % 10); } while ((n /= 10) > 0);
    if (sign < 0) tmp[i++] = '-';
    int j = 0;
    while (i > 0) s[j++] = tmp[--i];
    s[j] = 0;
}

void http64_init(void)
{
    vga_puts("[HTTP64] HTTP/1.1 client initialized\n");
}

typedef struct {
    char     host[128];
    char     path[256];
    uint16_t port;
    int      https;
} http_url_t;

static int http_parse_url_ex(const char *url, http_url_t *u)
{
    if (!url || !u) return -1;
    u->host[0] = 0; u->path[0] = '/'; u->path[1] = 0;
    u->port = HTTP_PORT; u->https = 0;
    const char *p = url;
    int ulen = http_strlen(url);
    if (ulen >= 8 && http_starts_ci(p, "https://")) {
        u->https = 1; u->port = 443; p += 8;
    } else if (ulen >= 7 && http_starts_ci(p, "http://")) {
        p += 7;
    }

    const char *auth = p, *auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') auth_end++;
    const char *colon = 0;
    if (*auth == '[') return -1;   /* IPv6 字面量暂不支持 */
    for (const char *q = auth; q < auth_end; q++)
        if (*q == ':' && !colon) colon = q;
    const char *host_end = colon ? colon : auth_end;
    int hlen = (int)(host_end - auth);
    if (hlen <= 0 || hlen >= (int)sizeof(u->host)) return -1;
    for (int i = 0; i < hlen; i++) u->host[i] = auth[i];
    u->host[hlen] = 0;
    if (colon) {
        uint32_t port = 0;
        const char *q = colon + 1;
        if (q >= auth_end) return -1;
        while (q < auth_end) {
            if (*q < '0' || *q > '9') return -1;
            port = port * 10 + (uint32_t)(*q - '0');
            if (port == 0 || port > 65535) return -1;
            q++;
        }
        u->port = (uint16_t)port;
    }
    int pi = 0;
    if (*auth_end == '/') {
        while (*auth_end && *auth_end != '#' && pi < (int)sizeof(u->path) - 1)
            u->path[pi++] = *auth_end++;
    } else if (*auth_end == '?') {
        u->path[pi++] = '/';
        while (*auth_end && *auth_end != '#' && pi < (int)sizeof(u->path) - 1)
            u->path[pi++] = *auth_end++;
    }
    u->path[pi] = 0;
    if (pi == 0) { u->path[0] = '/'; u->path[1] = 0; }
    return 0;
}

/* ---------------- 响应辅助解析 ---------------- */
static int http_find_header_end(const uint8_t *resp, int len)
{
    for (int i = 0; i + 3 < len; i++) {
        if (resp[i] == '\r' && resp[i + 1] == '\n' &&
            resp[i + 2] == '\r' && resp[i + 3] == '\n')
            return i + 4;
    }
    return -1;
}

/* 在头部中查找某个头字段，返回值起点/长度（去掉冒号后的空格）。 */
static int http_find_header(const uint8_t *resp, int hdr_end, const char *name,
                            const char **val, int *vlen)
{
    int pos = 0;
    /* 跳过状态行 */
    while (pos < hdr_end && !(resp[pos] == '\r' && pos + 1 < hdr_end && resp[pos + 1] == '\n')) pos++;
    if (pos < hdr_end) pos += 2;
    int nlen = http_strlen(name);
    while (pos + nlen + 1 < hdr_end) {
        int line_end = pos;
        while (line_end + 1 < hdr_end && !(resp[line_end] == '\r' && resp[line_end + 1] == '\n'))
            line_end++;
        int llen = line_end - pos;
        if (llen > nlen && resp[pos + nlen] == ':' &&
            http_strncmp_ci((const char *)resp + pos, name, nlen) == 0) {
            int vp = pos + nlen + 1;
            while (vp < line_end && (resp[vp] == ' ' || resp[vp] == '\t')) vp++;
            if (val) *val = (const char *)(resp + vp);
            if (vlen) *vlen = line_end - vp;
            return 0;
        }
        pos = line_end + 2;
        if (pos >= hdr_end) break;
    }
    return -1;
}

static int http_parse_status(const uint8_t *response, int len)
{
    if (len < 12) return -1;
    if (!(response[0] == 'H' && response[1] == 'T' && response[2] == 'T' && response[3] == 'P'))
        return -1;
    int i = 4;
    while (i < len && response[i] != ' ') i++;
    i++;
    int status = 0, digits = 0;
    while (i < len && response[i] >= '0' && response[i] <= '9' && digits < 3) {
        status = status * 10 + (response[i] - '0'); i++; digits++;
    }
    return digits == 3 ? status : -1;
}

static int http_body_complete(const uint8_t *resp, int total)
{
    int hdr_end = http_find_header_end(resp, total);
    if (hdr_end < 0) return 0;
    int st = http_parse_status(resp, total);
    if (st == 204 || st == 304 || (st >= 100 && st < 200)) return 1;
    const char *v = 0; int vlen = 0;
    if (http_find_header(resp, hdr_end, "Transfer-Encoding", &v, &vlen) == 0) {
        if (vlen >= 7 && http_strncmp_ci(v, "chunked", 7) == 0) {
            /* 结尾块 0\r\n\r\n（允许 trailer 时保守等待 EOF/超时） */
            int body = hdr_end;
            if (total - body >= 5) {
                for (int i = body; i + 4 < total; i++) {
                    if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '0' &&
                        resp[i + 3] == '\r' && resp[i + 4] == '\n')
                        return 1;
                }
            }
            return 0;
        }
    }
    if (http_find_header(resp, hdr_end, "Content-Length", &v, &vlen) == 0) {
        int cl = 0;
        for (int i = 0; i < vlen && v[i] >= '0' && v[i] <= '9'; i++)
            cl = cl * 10 + (v[i] - '0');
        return total >= hdr_end + cl;
    }
    return 0;
}

static int hexval(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 原地解 chunked：保留响应头，body 区替换为解码后的内容。 */
static int http_decode_chunked(uint8_t *resp, int total)
{
    int hdr_end = http_find_header_end(resp, total);
    if (hdr_end < 0) return total;
    int src = hdr_end, dst = hdr_end;
    while (src < total) {
        int size = 0, digits = 0;
        while (src < total && resp[src] != '\r') {
            int hv = hexval(resp[src]);
            if (hv < 0) { if (digits == 0) return total; break; }
            size = size * 16 + hv;
            if (size > (1 << 24)) return total;
            src++; digits++;
        }
        while (src + 1 < total && !(resp[src] == '\r' && resp[src + 1] == '\n')) src++;
        if (src + 1 >= total) break;
        src += 2;
        if (size == 0) break;
        int avail = total - src;
        if (size > avail) size = avail;
        for (int i = 0; i < size; i++) resp[dst++] = resp[src++];
        if (src + 1 < total && resp[src] == '\r' && resp[src + 1] == '\n') src += 2;
    }
    return dst;
}

static int http_normalize_response(uint8_t *resp, int total)
{
    if (total <= 0) return total;
    resp[total] = 0;
    int hdr_end = http_find_header_end(resp, total);
    if (hdr_end < 0) return total;
    const char *v = 0; int vlen = 0;
    if (http_find_header(resp, hdr_end, "Transfer-Encoding", &v, &vlen) == 0 &&
        vlen >= 7 && http_strncmp_ci(v, "chunked", 7) == 0) {
        total = http_decode_chunked(resp, total);
    } else if (http_find_header(resp, hdr_end, "Content-Length", &v, &vlen) == 0) {
        int cl = 0;
        for (int i = 0; i < vlen && v[i] >= '0' && v[i] <= '9'; i++)
            cl = cl * 10 + (v[i] - '0');
        if (hdr_end + cl < total) total = hdr_end + cl;
    }
    resp[total] = 0;
    return total;
}

/* 根据 Location 与当前 URL 构造下一跳完整 URL。 */
static int http_build_redirect(const http_url_t *cur, const char *loc, int loc_len,
                               char *out, int out_max)
{
    if (loc_len <= 0 || loc_len >= 300) return -1;
    if (loc_len >= 7 && http_strncmp_ci(loc, "http://", 7) == 0) {
        if (loc_len >= out_max) return -1;
        for (int i = 0; i < loc_len; i++) out[i] = loc[i];
        out[loc_len] = 0; return 0;
    }
    if (loc_len >= 8 && http_strncmp_ci(loc, "https://", 8) == 0) {
        if (loc_len >= out_max) return -1;
        for (int i = 0; i < loc_len; i++) out[i] = loc[i];
        out[loc_len] = 0; return 0;
    }
    if (loc_len >= 2 && loc[0] == '/' && loc[1] == '/') {
        int p = 0;
        const char *sch = cur->https ? "https:" : "http:";
        while (*sch && p < out_max - 1) out[p++] = *sch++;
        for (int i = 0; i < loc_len && p < out_max - 1; i++) out[p++] = loc[i];
        out[p] = 0; return p > 0 ? 0 : -1;
    }
    int p = 0;
    const char *sch = cur->https ? "https://" : "http://";
    while (*sch && p < out_max - 1) out[p++] = *sch++;
    int hl = http_strlen(cur->host);
    for (int i = 0; i < hl && p < out_max - 1; i++) out[p++] = cur->host[i];
    int defport = cur->https ? 443 : 80;
    if (cur->port != defport) {
        char pb[8]; http_itoa((int)cur->port, pb);
        if (p < out_max - 1) out[p++] = ':';
        for (int i = 0; pb[i] && p < out_max - 1; i++) out[p++] = pb[i];
    }
    if (loc[0] == '/') {
        for (int i = 0; i < loc_len && p < out_max - 1; i++) out[p++] = loc[i];
    } else {
        /* 相对路径：拼到当前目录 */
        int plen = http_strlen(cur->path);
        int slash = 0;
        for (int i = 0; i < plen; i++) if (cur->path[i] == '/') slash = i;
        for (int i = 0; i <= slash && p < out_max - 1; i++) out[p++] = cur->path[i];
        for (int i = 0; i < loc_len && p < out_max - 1; i++) out[p++] = loc[i];
    }
    out[p] = 0;
    return 0;
}

static int http_send_all(int sock, const uint8_t *data, int len, uint64_t deadline)
{
    int sent = 0;
    while (sent < len) {
        int r = tcp64_send(sock, data + sent, len - sent);
        if (r > 0) { sent += r; net64_poll(); continue; }
        if (r == -11) {
            if (pit64_get_ms() >= deadline) return -1;
            net64_poll();
            for (volatile int d = 0; d < 20000; d++);
            continue;
        }
        return -1;
    }
    return sent;
}

static int http_build_request(char *req, int rmax, const char *method, const http_url_t *u,
                              const char *content_type, int body_len, int include_body_len)
{
    int p = 0;
    int ml = http_strlen(method);
    if (p + ml + 1 + (int)http_strlen(u->path) + 16 >= rmax) return -1;
    http_memcpy(req + p, method, ml); p += ml; req[p++] = ' ';
    int pl = http_strlen(u->path);
    http_memcpy(req + p, u->path, pl); p += pl;
    http_memcpy(req + p, " HTTP/1.1\r\nHost: ", 17); p += 17;
    int hl = http_strlen(u->host);
    http_memcpy(req + p, u->host, hl); p += hl;
    int defport = u->https ? 443 : 80;
    if (u->port != defport) {
        char pb[8]; http_itoa((int)u->port, pb);
        req[p++] = ':';
        int bl = http_strlen(pb);
        http_memcpy(req + p, pb, bl); p += bl;
    }
    http_memcpy(req + p, "\r\nUser-Agent: HepuOS/1.0\r\nAccept: */*\r\nConnection: close\r\n", 58); p += 58;
    if (include_body_len) {
        http_memcpy(req + p, "Content-Length: ", 16); p += 16;
        char lb[16]; http_itoa(body_len, lb);
        int ll = http_strlen(lb);
        http_memcpy(req + p, lb, ll); p += ll;
        req[p++] = '\r'; req[p++] = '\n';
        if (content_type && content_type[0]) {
            http_memcpy(req + p, "Content-Type: ", 14); p += 14;
            int cl = http_strlen(content_type);
            if (p + cl + 4 >= rmax) return -1;
            http_memcpy(req + p, content_type, cl); p += cl;
            req[p++] = '\r'; req[p++] = '\n';
        }
    }
    req[p++] = '\r'; req[p++] = '\n';
    return p;
}

static int http_do_plain(const http_url_t *u, uint32_t ip, const char *method,
                         const char *content_type, const uint8_t *body, int body_len,
                         uint8_t *response, int max_response, int timeout_s)
{
    int sock = tcp64_connect(ip, u->port, http_next_port());
    if (sock < 0) return -1;
    uint64_t t0 = pit64_get_ms();
    while (tcp64_get_state(sock) == 2) {
        net64_poll();
        if (pit64_get_ms() - t0 > 5000ULL) break;
        for (volatile int d = 0; d < 10000; d++);
    }
    if (tcp64_get_state(sock) != TCP_ESTABLISHED) {
        int e = tcp64_take_error(sock);
        tcp64_close(sock);
        return e ? -e : -1;
    }

    char request[HTTP_HDR_MAX];
    int has_body = body != NULL || body_len > 0;
    int rlen = http_build_request(request, sizeof(request), method, u, content_type,
                                  body_len, has_body || method[0] == 'P');
    if (rlen < 0) { tcp64_close(sock); return -1; }
    uint64_t send_deadline = pit64_get_ms() + (uint64_t)(timeout_s > 0 ? timeout_s : 15) * 1000ULL;
    if (http_send_all(sock, (const uint8_t *)request, rlen, send_deadline) < 0) {
        tcp64_close(sock);
        return -1;
    }
    if (body && body_len > 0) {
        if (http_send_all(sock, body, body_len, send_deadline) < 0) {
            tcp64_close(sock);
            return -1;
        }
    }

    int total = 0;
    int cap = max_response - 1;
    if (cap < 0) cap = 0;
    t0 = pit64_get_ms();
    uint64_t timeout_ms = (uint64_t)(timeout_s > 0 ? timeout_s : 15) * 1000ULL;
    for (;;) {
        net64_poll();
        if (total < cap) {
            int n = tcp64_recv_ex(sock, response + total, cap - total, 0x40 /* MSG_DONTWAIT */);
            if (n > 0) { total += n; continue; }
            if (n < 0) { tcp64_close(sock); return n; }
        }
        if (http_body_complete(response, total)) break;
        int st = tcp64_get_state(sock);
        if (st != TCP_ESTABLISHED && st != 7) break;
        if (st == 7 && tcp64_pending(sock) <= 0) break;
        if (pit64_get_ms() - t0 >= timeout_ms) break;
        if (total >= cap) break;
        for (volatile int d = 0; d < 10000; d++);
    }
    tcp64_close(sock);
    if (total == 0) return -1;
    response[total] = 0;
    return total;
}

static int http_request_follow(int depth, const char *method, const char *url,
                               const char *content_type, const uint8_t *body, int body_len,
                               uint8_t *response, int max_response, int timeout_s)
{
    http_url_t u;
    if (http_parse_url_ex(url, &u) != 0) return -1;
    if (max_response <= 1) return -1;

    int total = 0;
    if (u.https) {
        if ((http_strncmp_ci(method, "GET", 3) != 0) || body_len > 0) {
            vga_puts("[HTTP64] https POST/HEAD 暂未支持\n");
            return -1;
        }
        tls12_result_t res;
        uint32_t rlen = 0;
        int rc = tls12_client_run(u.host, u.port, u.path,
                                  response, (uint32_t)(max_response - 1), &rlen, &res);
        if (rc != 0 || !res.complete) {
            vga_puts("[HTTP64] HTTPS GET failed\n");
            return -1;
        }
        total = (int)rlen;
        response[total] = 0;
    } else {
        uint32_t ip = dns64_resolve(u.host);
        if (ip == 0) return -1;
        total = http_do_plain(&u, ip, method, content_type, body, body_len,
                              response, max_response, timeout_s);
        if (total <= 0) return total;
    }

    int status = http_parse_status(response, total);
    if ((status == 301 || status == 302 || status == 303 ||
         status == 307 || status == 308) && depth < HTTP_REDIRECT_MAX) {
        int hdr_end = http_find_header_end(response, total);
        const char *loc = 0; int loc_len = 0;
        if (hdr_end > 0 &&
            http_find_header(response, hdr_end, "Location", &loc, &loc_len) == 0) {
            char nexturl[HTTP_URL_MAX];
            if (http_build_redirect(&u, loc, loc_len, nexturl, sizeof(nexturl)) == 0) {
                const char *nm = method;
                const uint8_t *nb = body;
                int nbl = body_len;
                if (status == 303 || ((status == 301 || status == 302) &&
                                      http_strncmp_ci(method, "POST", 4) == 0)) {
                    nm = "GET"; nb = NULL; nbl = 0;
                }
                return http_request_follow(depth + 1, nm, nexturl, content_type,
                                           nb, nbl, response, max_response, timeout_s);
            }
        }
    }
    return http_normalize_response(response, total);
}

int http64_get_timeout(const char *url, uint8_t *response, int max_response, int timeout_s)
{
    if (!url || !response || max_response <= 0) return -1;
    vga_puts("[HTTP64] GET "); vga_puts(url); vga_puts("\n");
    int total = http_request_follow(0, "GET", url, NULL, NULL, 0,
                                    response, max_response, timeout_s);
    if (total > 0) {
        vga_puts("[HTTP64] Received "); char lb[16]; http_itoa(total, lb);
        vga_puts(lb); vga_puts(" bytes\n");
    }
    return total;
}

int http64_get(const char *url, uint8_t *response, int max_response)
{
    return http64_get_timeout(url, response, max_response, 15);
}

int http64_head(const char *url, uint8_t *response, int max_response, int timeout_s)
{
    if (!url || !response || max_response <= 0) return -1;
    return http_request_follow(0, "HEAD", url, NULL, NULL, 0,
                               response, max_response, timeout_s);
}

int http64_post(const char *url, const char *content_type,
                const uint8_t *body, int body_len,
                uint8_t *response, int max_response)
{
    if (!url || !response || max_response <= 0 || body_len < 0) return -1;
    return http_request_follow(0, "POST", url, content_type ? content_type : "application/octet-stream",
                               body, body_len, response, max_response, 15);
}

int http64_get_status(const uint8_t *response)
{
    if (!response) return -1;
    return http_parse_status(response, 32);
}

int http64_get_body(const uint8_t *response, int response_len,
                     uint8_t *body, int max_body)
{
    if (!response || !body || response_len < 0) return 0;
    int hdr_end = http_find_header_end(response, response_len);
    if (hdr_end < 0) return 0;
    int body_len = response_len - hdr_end;
    if (body_len > max_body) body_len = max_body;
    if (body_len > 0) http_memcpy(body, response + hdr_end, body_len);
    return body_len;
}
