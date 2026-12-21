/* ============================================================================
 * 赫普OS 64位 - ICMP（RFC 792）
 * Echo Request/Reply、目的不可达/超时报文上送 L4 错误、ping 往返测量。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

extern void vga_put_hex(uint64_t val);

#define ICMP_TYPE_ECHO_REPLY   0
#define ICMP_TYPE_DEST_UNREACH 3
#define ICMP_TYPE_ECHO_REQUEST 8
#define ICMP_TYPE_TIME_EXCEEDED 11
#define ICMP_TYPE_PARAM_PROBLEM 12

typedef struct {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t seq;
} __attribute__((packed)) icmp_header_t;

extern void vga_puts(const char *s);
extern int ip64_send(uint32_t dst_ip, uint8_t protocol, const uint8_t *data, int data_len);
extern void net64_poll(void);
extern uint64_t pit64_get_ms(void);
extern void udp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                             uint16_t local_port, uint16_t remote_port, uint8_t code);
extern void tcp64_icmp_error(uint32_t local_ip, uint32_t remote_ip,
                             uint16_t local_port, uint16_t remote_port, uint8_t code);

static void icmp_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

static uint16_t icmp_checksum(const uint8_t *data, int length)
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

static void icmp_format_ip(uint32_t ip, char *out)
{
    uint32_t ip_net = htonl32(ip);
    uint8_t *b = (uint8_t *)&ip_net;
    int pos = 0;
    for (int j = 0; j < 4; j++) {
        if (b[j] >= 100) out[pos++] = (char)('0' + b[j] / 100);
        if (b[j] >= 10)  out[pos++] = (char)('0' + (b[j] / 10) % 10);
        out[pos++] = (char)('0' + b[j] % 10);
        if (j < 3) out[pos++] = '.';
    }
    out[pos] = 0;
}

static int icmp_initialized = 0;
static uint16_t ping_id = 0x1234;
static uint16_t ping_seq = 0;

/* 等待中的 ping 探测状态（一次一个，够 shell/诊断用） */
static volatile int ping_waiting = 0;
static volatile int ping_replied = 0;
static volatile uint32_t ping_wait_src = 0;
static volatile uint16_t ping_wait_id = 0;
static volatile uint16_t ping_wait_seq = 0;
static volatile uint64_t ping_start_ms = 0;
static volatile uint32_t ping_rtt_ms = 0;

/* 最近一次收到的 ICMP 错误（供诊断/取证） */
static volatile int last_err_type = 0;
static volatile int last_err_code = 0;
static volatile uint32_t last_err_src = 0;

void icmp64_init(void)
{
    icmp_initialized = 1;
    ping_waiting = 0;
    last_err_type = 0;
    vga_puts("[ICMP64] ICMP initialized (echo/errors)\n");
}

static int icmp_send_echo(uint32_t dst_ip, uint16_t id, uint16_t seq, int payload_len)
{
    uint8_t packet[512];
    if (payload_len < 8) payload_len = 8;
    if (payload_len > (int)sizeof(packet)) payload_len = (int)sizeof(packet);
    icmp_header_t *icmp = (icmp_header_t *)packet;
    icmp->type = ICMP_TYPE_ECHO_REQUEST;
    icmp->code = 0;
    icmp->checksum = 0;
    icmp->id = htons16(id);
    icmp->seq = htons16(seq);
    for (int i = 8; i < payload_len; i++) packet[i] = (uint8_t)(i & 0xFF);
    icmp->checksum = htons16(icmp_checksum(packet, payload_len));
    return ip64_send(dst_ip, 1, packet, payload_len);
}

int icmp64_ping(uint32_t dst_ip)
{
    if (!icmp_initialized) return -1;
    return icmp_send_echo(dst_ip, ping_id, ping_seq++, 64);
}

/* 发一次 echo 并等待匹配的 echo reply；返回 0 成功（rtt_ms 可空），负数失败。 */
int icmp64_ping_wait(uint32_t dst_ip, int timeout_ms, uint32_t *rtt_ms)
{
    if (!icmp_initialized || dst_ip == 0 || timeout_ms <= 0) return -1;
    uint16_t id = (uint16_t)(ping_id + 0x100);
    uint16_t seq = ping_seq++;
    ping_wait_src = dst_ip;
    ping_wait_id = id;
    ping_wait_seq = seq;
    ping_rtt_ms = 0;
    ping_replied = 0;
    ping_start_ms = pit64_get_ms();
    ping_waiting = 1;
    if (icmp_send_echo(dst_ip, id, seq, 64) < 0) {
        ping_waiting = 0;
        return -2;
    }
    uint64_t start = pit64_get_ms();
    while (!ping_replied && (pit64_get_ms() - start) < (uint64_t)timeout_ms) {
        net64_poll();
        for (volatile int d = 0; d < 20000; d++);
    }
    ping_waiting = 0;
    if (!ping_replied) return -3;
    if (rtt_ms) *rtt_ms = ping_rtt_ms;
    return 0;
}

int icmp64_last_error(uint8_t *type, uint8_t *code, uint32_t *src_ip)
{
    if (!last_err_type) return 0;
    if (type) *type = (uint8_t)last_err_type;
    if (code) *code = (uint8_t)last_err_code;
    if (src_ip) *src_ip = last_err_src;
    return 1;
}

static void icmp64_handle_error(const uint8_t *packet, int length, uint32_t src_ip)
{
    if (length < 8 + 20) return;
    const uint8_t *inner = packet + 8;
    int inner_len = length - 8;
    if ((inner[0] >> 4) != 4) return;
    int ihl = (inner[0] & 0x0F) * 4;
    if (ihl < 20 || ihl + 4 > inner_len) return;
    uint8_t proto = inner[9];
    if (proto != 6 && proto != 17) return;
    uint32_t local_ip = ((uint32_t)inner[12] << 24) | ((uint32_t)inner[13] << 16) |
                        ((uint32_t)inner[14] << 8) | inner[15];
    uint32_t remote_ip = ((uint32_t)inner[16] << 24) | ((uint32_t)inner[17] << 16) |
                         ((uint32_t)inner[18] << 8) | inner[19];
    uint16_t local_port = (uint16_t)((inner[ihl] << 8) | inner[ihl + 1]);
    uint16_t remote_port = (uint16_t)((inner[ihl + 2] << 8) | inner[ihl + 3]);
    last_err_type = packet[0];
    last_err_code = packet[1];
    last_err_src = src_ip;
    if (proto == 17)
        udp64_icmp_error(local_ip, remote_ip, local_port, remote_port, packet[1]);
    else
        tcp64_icmp_error(local_ip, remote_ip, local_port, remote_port, packet[1]);
}

void icmp64_handle(const uint8_t *packet, int length, uint32_t src_ip)
{
    if (length < 8) return;
    if (icmp_checksum(packet, length) != 0) return;

    icmp_header_t *icmp = (icmp_header_t *)packet;
    char ipstr[16];

    if (icmp->type == ICMP_TYPE_ECHO_REQUEST) {
        uint8_t reply[1500];
        if (length > 1500) length = 1500;
        icmp_memcpy(reply, packet, length);
        icmp_header_t *r = (icmp_header_t *)reply;
        r->type = ICMP_TYPE_ECHO_REPLY;
        r->checksum = 0;
        r->checksum = htons16(icmp_checksum(reply, length));
        ip64_send(src_ip, 1, reply, length);
        icmp_format_ip(src_ip, ipstr);
        vga_puts("[ICMP64] Ping reply sent to "); vga_puts(ipstr); vga_puts("\n");
    } else if (icmp->type == ICMP_TYPE_ECHO_REPLY) {
        uint16_t id = htons16(icmp->id);
        uint16_t seq = htons16(icmp->seq);
        if (ping_waiting && src_ip == ping_wait_src &&
            id == ping_wait_id && seq == ping_wait_seq) {
            uint64_t now = pit64_get_ms();
            ping_rtt_ms = (uint32_t)(now - ping_start_ms);
            ping_replied = 1;
        }
        icmp_format_ip(src_ip, ipstr);
        vga_puts("[ICMP64] echo reply from "); vga_puts(ipstr);
        vga_puts(" id="); vga_put_hex(id);
        vga_puts(" seq="); vga_put_hex(seq);
        vga_puts("\n");
    } else if (icmp->type == ICMP_TYPE_DEST_UNREACH ||
               icmp->type == ICMP_TYPE_TIME_EXCEEDED ||
               icmp->type == ICMP_TYPE_PARAM_PROBLEM) {
        icmp64_handle_error(packet, length, src_ip);
    }
}
