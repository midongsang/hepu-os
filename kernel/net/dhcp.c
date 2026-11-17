/* ============================================================================
 * 赫普OS - DHCP客户端
 * 动态主机配置协议，自动获取IP地址
 * ========================================================================== */

#include <stdint.h>
#include "dhcp.h"
#include "eth.h"
#include "vga.h"
#include "string.h"
extern void serial_puts(uint16_t port, const char *s);

#define DHCP_MAX_INTERFACES 2

/* 请求重传: 最大次数 + 初始退避(退化 spin 口径, 与 dhcp_wait_expired 一致)。
 * 每次重传退避间隔翻倍, 封顶 DHCP_REQ_MAX_SPINS。 */
#define DHCP_REQ_MAX_RETRIES   3
#define DHCP_REQ_BASE_SPINS    200000
#define DHCP_REQ_MAX_SPINS     1600000

typedef struct {
    char interface[16];
    hepu_dhcp_state_t state;
    hepu_dhcp_config_t config;
    uint32_t xid;
    int enabled;
    uint32_t bound_tick;      /* 进入 BOUND 时的 tick */
    uint32_t t2_tick;         /* T2 REBINDING 触发点 (tick) */
    int      req_retries;     /* Discover/Request 已重传次数 */
} dhcp_interface_t;

static dhcp_interface_t dhcp_ifaces[DHCP_MAX_INTERFACES];
static int dhcp_initialized = 0;

/* 初始化DHCP */
void dhcp_init(void)
{
    memset(dhcp_ifaces, 0, sizeof(dhcp_ifaces));
    dhcp_initialized = 1;
    extern void serial_puts(uint16_t, const char *);
    serial_puts(0x3F8, "[DHCP] client init done\n");
}

/* 查找接口 */
static dhcp_interface_t *dhcp_find_iface(const char *interface)
{
    if (!interface) return NULL;
    for (int i = 0; i < DHCP_MAX_INTERFACES; i++) {
        if (dhcp_ifaces[i].enabled &&
            strcmp(dhcp_ifaces[i].interface, interface) == 0) {
            return &dhcp_ifaces[i];
        }
    }
    return NULL;
}

/* 生成事务ID */
static uint32_t dhcp_generate_xid(void)
{
    static uint32_t counter = 0x12345678;
    counter += 0x9E3779B9;
    return counter;
}

/* 构造DHCP发现包 */
static int dhcp_build_discover(hepu_dhcp_msg_t *msg, uint8_t *mac)
{
    memset(msg, 0, sizeof(hepu_dhcp_msg_t));
    msg->op = 1;  /* 请求 */
    msg->htype = 1;  /* 以太网 */
    msg->hlen = 6;
    msg->xid = dhcp_generate_xid();
    msg->flags = 0x8000;  /* 广播 */
    memcpy(msg->chaddr, mac, 6);
    msg->magic_cookie = DHCP_MAGIC_COOKIE;

    /* 选项：消息类型=Discover */
    int opt_idx = 0;
    msg->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    msg->options[opt_idx++] = 1;
    msg->options[opt_idx++] = DHCP_DISCOVER;

    /* 参数请求列表 */
    msg->options[opt_idx++] = DHCP_OPT_PARAM_REQUEST;
    msg->options[opt_idx++] = 4;
    msg->options[opt_idx++] = DHCP_OPT_SUBNET_MASK;
    msg->options[opt_idx++] = DHCP_OPT_ROUTER;
    msg->options[opt_idx++] = DHCP_OPT_DNS_SERVER;
    msg->options[opt_idx++] = DHCP_OPT_LEASE_TIME;

    msg->options[opt_idx++] = DHCP_OPT_END;
    return 0;
}

/* V8.01: 解析DHCP选项 */
static void dhcp_parse_options(hepu_dhcp_msg_t *msg, hepu_dhcp_config_t *config,
                                uint8_t *msg_type, uint32_t *server_id)
{
    uint8_t *opts = msg->options;
    int idx = 0;

    while (idx < 312 && opts[idx] != DHCP_OPT_END) {
        uint8_t opt_type = opts[idx];
        if (opt_type == DHCP_OPT_PAD) {
            idx++;
            continue;
        }
        uint8_t opt_len = opts[idx + 1];
        uint8_t *opt_data = &opts[idx + 2];

        switch (opt_type) {
            case DHCP_OPT_MESSAGE_TYPE:
                if (opt_len >= 1) *msg_type = opt_data[0];
                break;
            case DHCP_OPT_SUBNET_MASK:
                if (opt_len >= 4) {
                    config->netmask = (opt_data[0] << 24) | (opt_data[1] << 16) |
                                      (opt_data[2] << 8) | opt_data[3];
                }
                break;
            case DHCP_OPT_ROUTER:
                if (opt_len >= 4) {
                    config->gateway = (opt_data[0] << 24) | (opt_data[1] << 16) |
                                      (opt_data[2] << 8) | opt_data[3];
                }
                break;
            case DHCP_OPT_DNS_SERVER:
                if (opt_len >= 4) {
                    config->dns1 = (opt_data[0] << 24) | (opt_data[1] << 16) |
                                   (opt_data[2] << 8) | opt_data[3];
                }
                if (opt_len >= 8) {
                    config->dns2 = (opt_data[4] << 24) | (opt_data[5] << 16) |
                                   (opt_data[6] << 8) | opt_data[7];
                }
                break;
            case DHCP_OPT_LEASE_TIME:
                if (opt_len >= 4) {
                    config->lease_time = (opt_data[0] << 24) | (opt_data[1] << 16) |
                                         (opt_data[2] << 8) | opt_data[3];
                }
                break;
            case DHCP_OPT_SERVER_ID:
                if (opt_len >= 4 && server_id) {
                    *server_id = (opt_data[0] << 24) | (opt_data[1] << 16) |
                                 (opt_data[2] << 8) | opt_data[3];
                }
                break;
        }
        idx += 2 + opt_len;
    }
}

/* 构造DHCP Request包 */
static int dhcp_build_request(hepu_dhcp_msg_t *msg, uint8_t *mac,
                               uint32_t requested_ip, uint32_t server_id,
                               uint32_t xid)
{
    memset(msg, 0, sizeof(hepu_dhcp_msg_t));
    msg->op = 1;
    msg->htype = 1;
    msg->hlen = 6;
    msg->xid = xid;
    msg->flags = 0x8000;
    memcpy(msg->chaddr, mac, 6);
    msg->magic_cookie = DHCP_MAGIC_COOKIE;

    int opt_idx = 0;
    /* 消息类型=Request */
    msg->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    msg->options[opt_idx++] = 1;
    msg->options[opt_idx++] = 3;  /* DHCP Request */

    /* 请求的IP地址 */
    msg->options[opt_idx++] = DHCP_OPT_REQUESTED_IP;
    msg->options[opt_idx++] = 4;
    msg->options[opt_idx++] = (requested_ip >> 24) & 0xFF;
    msg->options[opt_idx++] = (requested_ip >> 16) & 0xFF;
    msg->options[opt_idx++] = (requested_ip >> 8) & 0xFF;
    msg->options[opt_idx++] = requested_ip & 0xFF;

    /* DHCP服务器标识 */
    msg->options[opt_idx++] = DHCP_OPT_SERVER_ID;
    msg->options[opt_idx++] = 4;
    msg->options[opt_idx++] = (server_id >> 24) & 0xFF;
    msg->options[opt_idx++] = (server_id >> 16) & 0xFF;
    msg->options[opt_idx++] = (server_id >> 8) & 0xFF;
    msg->options[opt_idx++] = server_id & 0xFF;

    msg->options[opt_idx++] = DHCP_OPT_END;
    return 0;
}

/* 构造 T2 REBINDING Request: 广播, 填 ciaddr=当前已租 IP, 不带 Server-ID 选项
 * (REBINDING 阶段联系任意服务器, 不再限定 DHCP_SERVER_ID)。 */
static int dhcp_build_rebind(hepu_dhcp_msg_t *msg, uint8_t *mac,
                             uint32_t current_ip, uint32_t xid)
{
    memset(msg, 0, sizeof(hepu_dhcp_msg_t));
    msg->op = 1;
    msg->htype = 1;
    msg->hlen = 6;
    msg->xid = xid;
    msg->flags = 0x8000;
    msg->ciaddr = current_ip;
    memcpy(msg->chaddr, mac, 6);
    msg->magic_cookie = DHCP_MAGIC_COOKIE;

    int opt_idx = 0;
    msg->options[opt_idx++] = DHCP_OPT_MESSAGE_TYPE;
    msg->options[opt_idx++] = 1;
    msg->options[opt_idx++] = 3;  /* DHCP Request */
    msg->options[opt_idx++] = DHCP_OPT_REQUESTED_IP;
    msg->options[opt_idx++] = 4;
    msg->options[opt_idx++] = (current_ip >> 24) & 0xFF;
    msg->options[opt_idx++] = (current_ip >> 16) & 0xFF;
    msg->options[opt_idx++] = (current_ip >> 8) & 0xFF;
    msg->options[opt_idx++] = current_ip & 0xFF;
    msg->options[opt_idx++] = DHCP_OPT_END;
    return 0;
}

/* 启动DHCP */
/* ----------------------------------------------------------------------------
 * DHCP 等待判据（D-2 相关，但根因是中断状态）
 *
 * 原判据是 `pit_get_ticks() - start < 3000`，前提是 PIT 在走。
 * 实测 32 位启动阶段 **全程 IF=0（中断关闭）**，pit_get_ticks() 恒为 0，
 * 于是 `0 - 0 < 3000` 永远成立 —— 等待循环变成死循环，串口停在
 * "[NET-TEST] Starting DHCP..." 之后再也不动。
 *
 * 这里改成双判据：tick 一旦开始走就用真时间；tick 不走（中断关闭）就退化为
 * 轮询次数上限。不改变任何网络行为，只让"超时"这个条件在两种中断状态下都能成立。
 * -------------------------------------------------------------------------- */
#define DHCP_WAIT_TICKS 3000
#define DHCP_WAIT_SPINS 400000

/* 退避窗口可定制的等待判据 (超时重传用, spin 口径随退避翻倍) */
static int dhcp_wait_expired_limit(uint32_t start_tick, uint32_t spins,
                                   uint32_t spin_cap)
{
    extern uint32_t pit_get_ticks(void);
    uint32_t now = pit_get_ticks();
    if (now != start_tick)
        return (now - start_tick) >= DHCP_WAIT_TICKS;
    return spins >= spin_cap;
}

/* 指数退避: 初始 DHCP_REQ_BASE_SPINS, 每次翻倍, 封顶 DHCP_REQ_MAX_SPINS */
static uint32_t dhcp_backoff_spins(int retries)
{
    uint32_t s = DHCP_REQ_BASE_SPINS;
    for (int r = 0; r < retries; r++) {
        s *= 2;
        if (s >= DHCP_REQ_MAX_SPINS) { s = DHCP_REQ_MAX_SPINS; break; }
    }
    return s;
}

int dhcp_start(const char *interface)
{
    if (!dhcp_initialized || !interface) return -1;

    /* 查找空闲接口槽 */
    dhcp_interface_t *iface = NULL;
    for (int i = 0; i < DHCP_MAX_INTERFACES; i++) {
        if (!dhcp_ifaces[i].enabled) {
            iface = &dhcp_ifaces[i];
            break;
        }
    }
    if (!iface) return -1;

    strncpy(iface->interface, interface, 15);
    iface->state = DHCP_STATE_INIT;
    iface->enabled = 1;
    iface->xid = dhcp_generate_xid();

    /* 获取MAC */
    uint8_t mac[6];
    eth_get_mac(interface, mac);

    /* V8.01: 完整DHCP状态机 */
    extern int udp_socket(uint16_t local_port);
    extern int udp_sendto(int sockfd, uint32_t dest_ip, uint16_t dest_port,
                          const uint8_t *data, uint32_t data_len);
    extern int udp_recvfrom(int sockfd, uint8_t *buf, uint32_t max_len,
                            uint32_t *src_ip, uint16_t *src_port);
    extern void udp_close(int sockfd);
    extern void net_poll(void);
    extern uint32_t pit_get_ticks(void);

    int sock = udp_socket(68);
    if (sock < 0) {
        vga_puts("[DHCP] UDP socket create failed\n");
        return -1;
    }

    uint8_t reply[512];
    uint32_t offered_ip = 0;
    uint32_t server_id = 0;
    int got_offer = 0;
    int got_ack = 0;
    int nak_restart = 0;

    /* 外层: 收到 NAK 回到 INIT 重新 Discover; 重传耗尽后走既有回退处理。 */
restart_discover:
    {
        /* === 阶段1: Discover, 超时按指数退避重传 === */
        iface->req_retries = 0;
        while (1) {
            hepu_dhcp_msg_t discover;
            dhcp_build_discover(&discover, mac);
            iface->state = DHCP_STATE_SELECTING;
            vga_printf("[DHCP] send Discover(xid=0x%x) retry=%d\n",
                       iface->xid, iface->req_retries);
            udp_sendto(sock, 0xFFFFFFFF, 67, (uint8_t *)&discover, sizeof(discover));

            uint32_t start_time = pit_get_ticks();
            uint32_t spins = 0;
            uint32_t spin_cap = dhcp_backoff_spins(iface->req_retries);
            while (!dhcp_wait_expired_limit(start_time, spins, spin_cap)) {
                spins++;
                net_poll();
                int len = udp_recvfrom(sock, reply, sizeof(reply), NULL, NULL);
                if (len > 0) {
                    hepu_dhcp_msg_t *offer = (hepu_dhcp_msg_t *)reply;
                    if (offer->xid == iface->xid && offer->op == 2) {
                        uint8_t msg_type = 0;
                        dhcp_parse_options(offer, &iface->config, &msg_type, &server_id);
                        if (msg_type == 2) {  /* DHCP Offer */
                            offered_ip = offer->yiaddr;
                            got_offer = 1;
                            vga_printf("[DHCP] got Offer: IP=%d.%d.%d.%d, server=%d.%d.%d.%d\n",
                                       (offered_ip >> 24) & 0xFF, (offered_ip >> 16) & 0xFF,
                                       (offered_ip >> 8) & 0xFF, offered_ip & 0xFF,
                                       (server_id >> 24) & 0xFF, (server_id >> 16) & 0xFF,
                                       (server_id >> 8) & 0xFF, server_id & 0xFF);
                            break;
                        } else if (msg_type == 6) {  /* DHCP NAK */
                            vga_puts("[DHCP] NAK in SELECTING, back to INIT\n");
                            nak_restart = 1;
                            break;
                        }
                    }
                }
            }
            if (got_offer || nak_restart) break;
            iface->req_retries++;
            vga_printf("[DHCP] Discover timeout, retry=%d backoff_spins=%u\n",
                       iface->req_retries, spin_cap);
            if (iface->req_retries >= DHCP_REQ_MAX_RETRIES) break;
        }
    }

    /* === 阶段2: Request, 超时指数退避重传; 收到 NAK 回 INIT 重新 Discover === */
    while (got_offer && !got_ack) {
        if (nak_restart) {
            nak_restart = 0;
            goto restart_discover;
        }

        hepu_dhcp_msg_t request;
        dhcp_build_request(&request, mac, offered_ip, server_id, iface->xid);
        iface->state = DHCP_STATE_REQUESTING;
        vga_printf("[DHCP] send Request retry=%d\n", iface->req_retries);
        udp_sendto(sock, 0xFFFFFFFF, 67, (uint8_t *)&request, sizeof(request));

        uint32_t start_time = pit_get_ticks();
        uint32_t spins = 0;
        uint32_t spin_cap = dhcp_backoff_spins(iface->req_retries);
        int nak = 0;
        while (!dhcp_wait_expired_limit(start_time, spins, spin_cap)) {
            spins++;
            net_poll();
            int len = udp_recvfrom(sock, reply, sizeof(reply), NULL, NULL);
            if (len > 0) {
                hepu_dhcp_msg_t *ack = (hepu_dhcp_msg_t *)reply;
                if (ack->xid == iface->xid && ack->op == 2) {
                    uint8_t msg_type = 0;
                    dhcp_parse_options(ack, &iface->config, &msg_type, NULL);
                    if (msg_type == 5) {  /* DHCP ACK */
                        iface->config.ip_addr = ack->yiaddr;
                        iface->config.acquired = 1;
                        iface->state = DHCP_STATE_BOUND;
                        got_ack = 1;
                        vga_printf("[DHCP] got ACK: IP=%d.%d.%d.%d\n",
                                   (ack->yiaddr >> 24) & 0xFF,
                                   (ack->yiaddr >> 16) & 0xFF,
                                   (ack->yiaddr >> 8) & 0xFF,
                                   ack->yiaddr & 0xFF);
                        /* 记录租约起点, 供 T2 REBINDING 判定。PIT 100Hz,
                         * T2 = 0.8 * lease(秒) 换算成 tick。 */
                        iface->bound_tick = pit_get_ticks();
                        if (iface->config.lease_time > 0) {
                            uint32_t t2_ticks = iface->config.lease_time * 100u * 8u / 10u;
                            iface->t2_tick = iface->bound_tick + t2_ticks;
                        } else {
                            iface->t2_tick = 0;
                        }
                        break;
                    } else if (msg_type == 6) {  /* DHCP NAK */
                        vga_puts("[DHCP] NAK received, back to INIT\n");
                        nak = 1;
                        break;
                    }
                }
            }
        }
        if (got_ack) break;
        if (nak) {
            nak_restart = 1;
            iface->req_retries = 0;
            goto restart_discover;
        }
        iface->req_retries++;
        vga_printf("[DHCP] Request timeout, retry=%d backoff_spins=%u\n",
                   iface->req_retries, spin_cap);
        if (iface->req_retries >= DHCP_REQ_MAX_RETRIES) break;
    }

    udp_close(sock);

    /* === 回退处理 === */
    if (!got_ack) {
        if (got_offer) {
            /* 收到Offer但没收到ACK，使用Offer中的配置 */
            iface->config.ip_addr = offered_ip;
            iface->config.acquired = 1;
            iface->state = DHCP_STATE_BOUND;
            vga_puts("[DHCP] no ACK, using Offer config\n");
        } else {
            vga_puts("[DHCP] timeout, using fallback IP\n");
            iface->config.ip_addr = (192 << 24) | (168 << 16) | (1 << 8) | 100;
            iface->config.netmask = 0xFFFFFF00;
            iface->config.gateway = (192 << 24) | (168 << 16) | (1 << 8) | 1;
            iface->config.dns1 = (8 << 24) | (8 << 16) | (8 << 8) | 8;
            iface->config.acquired = 1;
            iface->state = DHCP_STATE_BOUND;
        }
    }

    /* 设置到网络接口和IP层 */
    eth_set_ip(interface, iface->config.ip_addr,
               iface->config.netmask, iface->config.gateway);
    extern void ip_set_config(uint32_t ip, uint32_t mask, uint32_t gw);
    ip_set_config(iface->config.ip_addr, iface->config.netmask, iface->config.gateway);

    vga_printf("[DHCP] IP=%d.%d.%d.%d Mask=%d.%d.%d.%d GW=%d.%d.%d.%d\n",
               (iface->config.ip_addr >> 24) & 0xFF,
               (iface->config.ip_addr >> 16) & 0xFF,
               (iface->config.ip_addr >> 8) & 0xFF,
               iface->config.ip_addr & 0xFF,
               (iface->config.netmask >> 24) & 0xFF,
               (iface->config.netmask >> 16) & 0xFF,
               (iface->config.netmask >> 8) & 0xFF,
               iface->config.netmask & 0xFF,
               (iface->config.gateway >> 24) & 0xFF,
               (iface->config.gateway >> 16) & 0xFF,
               (iface->config.gateway >> 8) & 0xFF,
               iface->config.gateway & 0xFF);
    return 0;
}

/* 停止DHCP */
int dhcp_stop(const char *interface)
{
    dhcp_interface_t *iface = dhcp_find_iface(interface);
    if (!iface) return -1;

    iface->enabled = 0;
    iface->state = DHCP_STATE_INIT;
    return 0;
}

/* 获取配置 */
int dhcp_get_config(const char *interface, hepu_dhcp_config_t *config)
{
    dhcp_interface_t *iface = dhcp_find_iface(interface);
    if (!iface || !config) return -1;
    *config = iface->config;
    return 0;
}

/* 续租 */
int dhcp_renew(const char *interface)
{
    dhcp_interface_t *iface = dhcp_find_iface(interface);
    if (!iface) return -1;

    iface->state = DHCP_STATE_RENEWING;
    vga_printf("[DHCP] renew lease %s\n", interface);
    iface->state = DHCP_STATE_BOUND;
    return 0;
}

/* 释放 */
int dhcp_release(const char *interface)
{
    dhcp_interface_t *iface = dhcp_find_iface(interface);
    if (!iface) return -1;

    iface->state = DHCP_STATE_INIT;
    iface->config.acquired = 0;
    vga_printf("[DHCP] release %s IP\n", interface);
    return 0;
}

/* 获取状态 */
int dhcp_get_state(const char *interface, hepu_dhcp_state_t *state)
{
    dhcp_interface_t *iface = dhcp_find_iface(interface);
    if (!iface || !state) return -1;
    *state = iface->state;
    return 0;
}

/* T2 REBINDING 轮询 (由 net_poll 周期调用; 不重做 T1)。
 * BOUND 且 T2 到点: 进入 REBINDING, 广播 Request 续租 (不带 Server-ID,
 * 联系任意 DHCP 服务器)。REBINDING 的 ACK/NAK 回包需要常驻 DHCP UDP 套接字
 * 才能在后台接收; 32 位当前 dhcp_start 返回后即关闭套接字, 该接收路径待补。 */
void dhcp_tick(void)
{
    if (!dhcp_initialized) return;

    extern uint32_t pit_get_ticks(void);
    extern int udp_socket(uint16_t local_port);
    extern int udp_sendto(int sockfd, uint32_t dest_ip, uint16_t dest_port,
                          const uint8_t *data, uint32_t data_len);
    extern void udp_close(int sockfd);

    for (int i = 0; i < DHCP_MAX_INTERFACES; i++) {
        dhcp_interface_t *iface = &dhcp_ifaces[i];
        if (!iface->enabled || !iface->config.acquired) continue;

        if (iface->state == DHCP_STATE_BOUND && iface->t2_tick != 0 &&
            pit_get_ticks() >= iface->t2_tick) {
            uint8_t mac[6];
            eth_get_mac(iface->interface, mac);

            hepu_dhcp_msg_t rebind;
            dhcp_build_rebind(&rebind, mac, iface->config.ip_addr, iface->xid);

            int s = udp_socket(68);
            if (s >= 0) {
                udp_sendto(s, 0xFFFFFFFF, 67, (uint8_t *)&rebind, sizeof(rebind));
                udp_close(s);
            }
            iface->state = DHCP_STATE_REBINDING;
            vga_printf("[DHCP] T2 reached, REBINDING broadcast ip=%d.%d.%d.%d\n",
                       (iface->config.ip_addr >> 24) & 0xFF,
                       (iface->config.ip_addr >> 16) & 0xFF,
                       (iface->config.ip_addr >> 8) & 0xFF,
                       iface->config.ip_addr & 0xFF);
        }
    }
}

/* 处理DHCP包 */
int dhcp_process_packet(const uint8_t *data, uint32_t length)
{
    if (!data || length < sizeof(hepu_dhcp_msg_t)) return -1;

    const hepu_dhcp_msg_t *msg = (const hepu_dhcp_msg_t *)data;
    if (msg->magic_cookie != DHCP_MAGIC_COOKIE) return -1;

    vga_printf("[DHCP] recv msg, op=%d, xid=0x%x\n", msg->op, msg->xid);
    return 0;
}
