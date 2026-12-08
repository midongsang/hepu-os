#ifndef TLS12_CLIENT_H
#define TLS12_CLIENT_H

#include <stdint.h>

/* ============================================================================
 * 赫普OS 64 位 —— 真实 TLS 1.2 客户端握手
 *
 * 与旧 kernel/net/tls.c 里的"模拟握手"不同：本模块走真实 TCP 连接，
 * 逐阶段解析对端握手消息，证书/密钥交换/Finished/记录层全部真实校验；
 * 任一阶段失败都会把状态标记为失败并记录阶段与原因，不会置为"已加密"。
 *
 * 支持范围（本次交付）：
 *   - TLS 1.2，RSA 密钥交换套件 TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)
 *   - 证书链校验：签名验签 / 有效期 / SAN(优先)+CN(兜底) 主机名 / 信任锚
 *   - 真实 transcript 哈希，双向 Finished verify_data 比对
 * 未做：TLS 1.3、ECDHE-* / ECDSA 套件、ChaCha20、PSK、会话恢复、压缩、ALPN 协商。
 * ========================================================================== */

#define TLS12_OK            0
#define TLS12_FAIL         -1

#define TLS12_HOST_MAX      127
#define TLS12_FAIL_STAGE_MAX  63
#define TLS12_FAIL_REASON_MAX 127

typedef struct {
    int      complete;        /* 仅在服务端 Finished 验签通过后才为 1 */
    uint16_t cipher_suite;    /* 协商成功的密码套件 */
    int      cert_count;      /* 对端证书链条数（含叶子证书） */
    char     fail_stage[TLS12_FAIL_STAGE_MAX + 1];
    char     fail_reason[TLS12_FAIL_REASON_MAX + 1];
} tls12_result_t;

/* 不透明会话句柄。当前实现只有一个静态会话槽，open 成功后必须 close，
 * 不支持并发；后续 syslog 短连接也按“打开-写-读-关闭”串行使用。 */
typedef struct tls12_conn tls12_conn_t;

/* 建立 TCP + 完成 TLS1.2 握手。返回会话句柄，失败返回 NULL（细节写 result）。
 * 失败时内部已关闭 TCP，不会留下半开连接。 */
tls12_conn_t *tls12_client_open(const char *hostname, uint16_t port,
                                 tls12_result_t *result);

/* 发送一条应用数据记录。len 上限 1500（当前记录缓冲 1600）。
 * 成功返回 len，失败返回 -1。 */
int tls12_client_write(tls12_conn_t *conn, const uint8_t *data, uint32_t len);

/* 读一条应用数据记录并解密。返回 >0 字节数、0 对端 close_notify、-1 错误。
 * 握手内层记录会被跳过；out_len 可为 NULL。 */
int tls12_client_read(tls12_conn_t *conn, uint8_t *buf, uint32_t max,
                      uint32_t *out_len, uint32_t timeout_s);

/* 发送 close_notify（尽力而为）并关闭 TCP，释放会话槽。 */
void tls12_client_close(tls12_conn_t *conn);

/* 兼容旧 HTTP 路径：open 后发送加密 GET，读响应，再 close。
 * http_path 为空时只握手。返回 TLS12_OK / TLS12_FAIL。 */
int tls12_client_run(const char *hostname, uint16_t port,
                      const char *http_path,
                      uint8_t *resp, uint32_t resp_max, uint32_t *resp_len,
                      tls12_result_t *result);

/* 编译期门控开机自检（HEPU_TLS_E2E_SELFTEST）：DHCP 就绪后自动跑一次真实
 * 握手 + 加密 GET，结果与响应片段打串口。仅联调测试构建调用，默认构建不进。 */
void tls12_e2e_selftest(void);

#endif /* TLS12_CLIENT_H */
