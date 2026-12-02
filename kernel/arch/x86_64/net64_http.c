/* ============================================================================
 * 赫普OS 64位 - HTTP客户端
 * 支持GET/POST请求，简单响应解析
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "tls12_client.h"

#define HTTP_PORT 80
#define HTTP_BUF_SIZE 2048

extern void vga_puts(const char *s);
extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
extern int tcp64_send(int sock, const uint8_t *data, int length);
extern int tcp64_recv(int sock, uint8_t *buffer, int max_len);
extern int tcp64_close(int sock);
extern int tcp64_get_state(int sock);
extern uint32_t dns64_resolve(const char *hostname);

#define TCP_ESTABLISHED 4

static void http_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

static int http_strlen(const char *s) {
    int i = 0;
    while (s[i]) i++;
    return i;
}

/* 每个 HTTP 连接换本地端口，避免同一远程地址的旧四元组把新 SYN-ACK
 * 匹配到旧连接（64 位 TCP 表按 local_port+remote 元组查找）。 */
static uint16_t http_local_port = 20000;
static uint16_t http_next_port(void)
{
    uint16_t p = http_local_port++;
    if (http_local_port >= 40000) http_local_port = 20000;
    return p;
}

static void http_itoa(int n, char *s) {
    int i = 0, sign = n;
    char tmp[16];
    if (n < 0) n = -n;
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    if (sign < 0) tmp[i++] = '-';
    int j = 0;
    while (i > 0) s[j++] = tmp[--i];
    s[j] = 0;
}

/* 初始化HTTP客户端 */
void http64_init(void)
{
    vga_puts("[HTTP64] HTTP client initialized\n");
}

/* 解析 URL，提取 scheme/主机/端口/路径。支持：
 *   http://host/path     默认 80
 *   https://host/path    默认 443
 *   host:port/path       无 scheme 时按 http
 * 只支持 IPv4/域名，不支持 userinfo、IPv6 字面量、URL 片段。 */
typedef struct {
    char     host[128];
    char     path[256];
    uint16_t port;
    int      https;
} http_url_t;

static int http_parse_url_ex(const char *url, http_url_t *u)
{
    if (!url || !u) return -1;
    u->host[0] = 0;
    u->path[0] = '/';
    u->path[1] = 0;
    u->port = HTTP_PORT;
    u->https = 0;

    const char *p = url;
    int ulen = http_strlen(url);
    if (ulen >= 8 && p[0] == 'h' && p[1] == 't' && p[2] == 't' && p[3] == 'p' &&
        p[4] == 's' && p[5] == ':' && p[6] == '/' && p[7] == '/') {
        u->https = 1;
        u->port = 443;
        p += 8;
    } else if (ulen >= 7 && p[0] == 'h' && p[1] == 't' && p[2] == 't' && p[3] == 'p' &&
               p[4] == ':' && p[5] == '/' && p[6] == '/') {
        p += 7;
    }

    const char *auth = p;
    const char *auth_end = auth;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') auth_end++;

    const char *colon = 0;
    for (const char *q = auth; q < auth_end; q++) {
        if (*q == ':') { colon = q; break; }
    }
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
            if (port > 65535) return -1;
            q++;
        }
        if (port == 0) return -1;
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

/* HTTP GET请求 */
/* V0.59.14: GET 增加可指定等待时长。原实现固定 15s 上次包等待, 外网不可达时
 * 桌面主循环会被整整堵住 15 秒(启动期天气请求就踩这个)。天气这类"拿不到就拉倒"
 * 的请求传 3 秒即可, 驱动仓下载仍走默认 15 秒, 不会被截断。 */
int http64_get_timeout(const char *url, uint8_t *response, int max_response, int timeout_s)
{
    http_url_t u;
    if (http_parse_url_ex(url, &u) != 0) return -1;
    if (max_response <= 0) return -1;

    vga_puts("[HTTP64] Resolving ");
    vga_puts(u.host);
    vga_puts("...\n");

    uint32_t ip = dns64_resolve(u.host);
    if (ip == 0) {
        vga_puts("[HTTP64] DNS resolution failed\n");
        return -1;
    }

    vga_puts("[HTTP64] Connecting to ");
    char ipstr[16];
    uint32_t ip_net = ((ip & 0xFF) << 24) | ((ip & 0xFF00) << 8) | ((ip & 0xFF0000) >> 8) | ((ip & 0xFF000000) >> 24);
    uint8_t *ipb = (uint8_t*)&ip_net;
    int pos = 0;
    for (int j = 0; j < 4; j++) {
        if (ipb[j] >= 100) ipstr[pos++] = '0' + ipb[j]/100;
        if (ipb[j] >= 10) ipstr[pos++] = '0' + (ipb[j]/10)%10;
        ipstr[pos++] = '0' + ipb[j]%10;
        if (j < 3) ipstr[pos++] = '.';
    }
    ipstr[pos] = 0;
    vga_puts(ipstr);
    vga_puts(":");
    char portstr[8];
    http_itoa((int)u.port, portstr);
    vga_puts(portstr);
    vga_puts("...\n");

    if (u.https) {
        vga_puts("[HTTP64] HTTPS: 走 TLS1.2 加密通道\n");
        tls12_result_t res;
        uint32_t rlen = 0;
        int rc = tls12_client_run(u.host, u.port, u.path,
                                  response, (uint32_t)(max_response - 1),
                                  &rlen, &res);
        if (rc != 0 || !res.complete) {
            vga_puts("[HTTP64] HTTPS GET failed");
            if (res.fail_stage[0]) {
                vga_puts(" stage="); vga_puts(res.fail_stage);
                vga_puts(" reason="); vga_puts(res.fail_reason);
            }
            vga_puts("\n");
            return -1;
        }
        response[rlen] = 0;
        vga_puts("[HTTP64] HTTPS GET received ");
        char lenstr2[16];
        http_itoa((int)rlen, lenstr2);
        vga_puts(lenstr2);
        vga_puts(" bytes\n");
        return (int)rlen;
    }

    int sock = tcp64_connect(ip, u.port, http_next_port());
    if (sock < 0) {
        vga_puts("[HTTP64] Connection failed\n");
        return -1;
    }

    /* 等待连接建立 */
    extern void net64_poll(void);  /* V0.13.9: 收包泵 (原缺失导致连接永不建立) */
    /* V0.58.3: 旧实现是 5000 轮 × 100 万次空转。在 QEMU 的软件 CPU 上单轮就要
     * 几十毫秒, 外网不可达时会跑满 5000 轮 —— 实测桌面主循环长时间停在
     * http64_get+421 不前, 时钟与 Uptime 一起冻住(见 §1.93)。改为 RTC 秒级
     * 3 秒墙钟上限 + 短空转: 连不上最多损失 3 秒, 不会堵死桌面。 */
    extern uint64_t rtc64_get_timestamp(void);
    uint64_t ct0 = rtc64_get_timestamp();
    while (rtc64_get_timestamp() - ct0 < 3) {
        net64_poll();
        if (tcp64_get_state(sock) == TCP_ESTABLISHED) break;
        for (volatile int dw = 0; dw < 10000; dw++);
    }
    if (tcp64_get_state(sock) != TCP_ESTABLISHED) {
        vga_puts("[HTTP64] Connection timeout\n");
        tcp64_close(sock);
        return -1;
    }

    /* 构建HTTP请求 */
    char request[512];
    int req_len = 0;
    http_memcpy(request + req_len, "GET ", 4); req_len += 4;
    http_memcpy(request + req_len, u.path, http_strlen(u.path)); req_len += http_strlen(u.path);
    http_memcpy(request + req_len, " HTTP/1.0\r\nHost: ", 17); req_len += 17;
    http_memcpy(request + req_len, u.host, http_strlen(u.host)); req_len += http_strlen(u.host);
    if (u.port != HTTP_PORT) {
        char portbuf[8];
        http_itoa((int)u.port, portbuf);
        http_memcpy(request + req_len, ":", 1); req_len += 1;
        http_memcpy(request + req_len, portbuf, http_strlen(portbuf)); req_len += http_strlen(portbuf);
    }
    http_memcpy(request + req_len, "\r\nUser-Agent: HepuOS/1.0\r\nConnection: close\r\n\r\n", 47); req_len += 47;

    vga_puts("[HTTP64] Sending request...\n");
    tcp64_send(sock, (uint8_t*)request, req_len);

    /* 接收响应: RTC 真实时间 15s 上限 (V0.13.9: 忙等不可靠, 改用时钟) */
    extern uint64_t rtc64_get_timestamp(void);
    uint64_t t0 = rtc64_get_timestamp();
    int total = 0;
    while (rtc64_get_timestamp() - t0 < (uint64_t)timeout_s) {
        net64_poll();
        int len = tcp64_recv(sock, response + total, max_response - total);
        if (len > 0) {
            total += len;
            if (total >= max_response - 1) break;
            if (tcp64_get_state(sock) != TCP_ESTABLISHED) break;
        }
        if (total > 0 && len <= 0) break;   /* 收到过数据且本轮回空 */
    }

    response[total] = 0;
    tcp64_close(sock);

    vga_puts("[HTTP64] Received ");
    char lenstr[16];
    http_itoa(total, lenstr);
    vga_puts(lenstr);
    vga_puts(" bytes\n");

    return total;
}

int http64_get(const char *url, uint8_t *response, int max_response)
{
    return http64_get_timeout(url, response, max_response, 15);
}

/* HTTP POST请求 */
int http64_post(const char *url, const char *content_type,
                const uint8_t *body, int body_len,
                uint8_t *response, int max_response)
{
    http_url_t u;
    if (http_parse_url_ex(url, &u) != 0) return -1;
    if (u.https) {
        vga_puts("[HTTP64] https POST 未支持\n");
        return -1;
    }

    uint32_t ip = dns64_resolve(u.host);
    if (ip == 0) return -1;

    int sock = tcp64_connect(ip, u.port, http_next_port());
    if (sock < 0) return -1;

    for (int i = 0; i < 100; i++) {
        if (tcp64_get_state(sock) == TCP_ESTABLISHED) break;
    }
    if (tcp64_get_state(sock) != TCP_ESTABLISHED) {
        tcp64_close(sock);
        return -1;
    }

    /* 构建请求头 */
    char header[512];
    int hdr_len = 0;
    http_memcpy(header + hdr_len, "POST ", 5); hdr_len += 5;
    http_memcpy(header + hdr_len, u.path, http_strlen(u.path)); hdr_len += http_strlen(u.path);
    http_memcpy(header + hdr_len, " HTTP/1.0\r\nHost: ", 17); hdr_len += 17;
    http_memcpy(header + hdr_len, u.host, http_strlen(u.host)); hdr_len += http_strlen(u.host);
    if (u.port != HTTP_PORT) {
        char portbuf[8];
        http_itoa((int)u.port, portbuf);
        http_memcpy(header + hdr_len, ":", 1); hdr_len += 1;
        http_memcpy(header + hdr_len, portbuf, http_strlen(portbuf)); hdr_len += http_strlen(portbuf);
    }
    http_memcpy(header + hdr_len, "\r\nContent-Type: ", 14); hdr_len += 14;
    http_memcpy(header + hdr_len, content_type, http_strlen(content_type)); hdr_len += http_strlen(content_type);
    http_memcpy(header + hdr_len, "\r\nContent-Length: ", 18); hdr_len += 18;
    char lenstr[16];
    http_itoa(body_len, lenstr);
    http_memcpy(header + hdr_len, lenstr, http_strlen(lenstr)); hdr_len += http_strlen(lenstr);
    http_memcpy(header + hdr_len, "\r\nConnection: close\r\n\r\n", 23); hdr_len += 23;

    tcp64_send(sock, (uint8_t*)header, hdr_len);
    if (body && body_len > 0) {
        tcp64_send(sock, body, body_len);
    }

    int total = 0;
    for (int retry = 0; retry < 50; retry++) {
        int len = tcp64_recv(sock, response + total, max_response - total);
        if (len > 0) total += len;
        if (total >= max_response - 1) break;
    }

    response[total] = 0;
    tcp64_close(sock);
    return total;
}

/* 从HTTP响应中提取状态码 */
int http64_get_status(const uint8_t *response)
{
    /* 响应格式: HTTP/1.x 200 OK\r\n */
    if (response[0] != 'H' || response[1] != 'T' || response[2] != 'T' || response[3] != 'P') {
        return -1;
    }
    /* 找到第一个空格 */
    int i = 4;
    while (response[i] && response[i] != ' ') i++;
    i++;
    /* 解析状态码 */
    int status = 0;
    while (response[i] >= '0' && response[i] <= '9') {
        status = status * 10 + (response[i] - '0');
        i++;
    }
    return status;
}

/* 从HTTP响应中提取body（跳过头部） */
int http64_get_body(const uint8_t *response, int response_len,
                     uint8_t *body, int max_body)
{
    /* 找到 \r\n\r\n */
    for (int i = 0; i < response_len - 3; i++) {
        if (response[i] == '\r' && response[i+1] == '\n' &&
            response[i+2] == '\r' && response[i+3] == '\n') {
            int body_start = i + 4;
            int body_len = response_len - body_start;
            if (body_len > max_body) body_len = max_body;
            http_memcpy(body, response + body_start, body_len);
            return body_len;
        }
    }
    return 0;
}
