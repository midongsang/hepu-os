/* H0 安全基线探针：RSA 验签 PKCS#1 v1.5 严格性（主机侧，不改内核）。
 *
 * 直接链接 kernel/crypto/rsa.c，用固定 1024 位测试密钥验证：
 *   - 正常 SHA-256 签名必须通过（防止探针/实现本身坏掉）；
 *   - Digest 后多 1 字节尾随数据：当前实现错误地通过 => VULN；
 *   - 0xFF 填充仅 4 字节（少于 8）：当前实现错误地通过 => VULN；
 *   - H4 追加 RSA 加密填充检查：随机非零 PS、长度上限、CSPRNG 失败必须拒绝。
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "rsa.h"
#include "csprng.h"

void vga_puts(const char *s) { (void)s; }
void vga_printf(const char *fmt, ...) { (void)fmt; }

/* 主机探针用可切换的 CSPRNG 桩：PRNG 序列会输出少量 0 以覆盖拒绝采样，
 * g_csprng_fail=1 模拟熵源/初始化失败。 */
static int g_csprng_fail = 0;
static uint32_t g_csprng_state = 0x9E3779B9u;

int csprng_get_bytes(uint8_t *buffer, uint32_t len)
{
    if (g_csprng_fail || !buffer || len == 0) return -1;
    for (uint32_t i = 0; i < len; i++) {
        g_csprng_state ^= g_csprng_state << 13;
        g_csprng_state ^= g_csprng_state >> 17;
        g_csprng_state ^= g_csprng_state << 5;
        buffer[i] = (uint8_t)(g_csprng_state >> 24);
    }
    return 0;
}

static const char *HEX_N =
    "c65f1b329b619efa673e5d1e472a7b0ace5427f61e30da7fa9d665300bfdd1df"
    "078c4c9db24fc7cc66145646c46dd7713c53539af693ac2bea4875f58b18a898"
    "1eba856f0bb67582d2678c3e7fed9f5338310c20987b3eeaf55d480b8cec88bd"
    "6be363653b9f73817c0c2e6e9e6509bd34f699b2faa9266753190f0af22b28bb";
static const char *HEX_DIGEST =
    "5aeadfc1700cf32ced285ad695bbcffe96a0c1f0f9575ad4b8f3bc496f08cc9a";
static const char *HEX_SIG_VALID =
    "1171023ee0d3c2b7f4f0aed5844b037792aebc0da47bb5a633a9d9c5115c0feb"
    "39a257b8a35b7e26665b3eb7457ffbe471c4c25f157c1b13394466d1605cd7f9"
    "ef4f0292c8199eeae6d57d1d9a0b21894574f8e1b61eadc5e1a3cd500f6fc829"
    "562e8ee755563b56361745c57cd0c707dc07f6d7c9cc288083aea3bf73de732d";
static const char *HEX_SIG_TAIL =
    "822f3553f7bef893cffcf2e027c15e93b826f1b00ea432bd98ec0d1a603b75de"
    "85becbe07ac0585ad90ca44ccb5820fdb92ac23df20ce8e4e02a793ca7505a89"
    "aeabb5b75876bb9981cbd2a009e72e0381f117dc8302f191999688777ea72742"
    "a7aaab03a1d0b4ef2f5c90139871579c09f3a5fe74aa20d5841eebe199b6c6e9";
static const char *HEX_SIG_SHORT =
    "147b492f4e8c8a235618e7f2c48a2b651220fd9a672aa3b79b82f5f859aa8093"
    "63114e6ee8a3e1096aefe3d06941a94e57feebda1d85ade0404323698d7c6dd0"
    "ee931ca3ae86eb092f3f4c499b49255f3b5ed82bb7b61797918ad96b81bb2bfe"
    "7c8fa93f38b7f519d183fa218de131839388efa13a9bd25f5e0001f337a60471";

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_decode(const char *hex, uint8_t *out, size_t out_len)
{
    size_t n = strlen(hex);
    if (n != out_len * 2) return -1;
    for (size_t i = 0; i < out_len; i++) {
        int hi = hexval(hex[i * 2]);
        int lo = hexval(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static void bytes_to_big(const uint8_t *bytes, uint32_t byte_len,
                         uint32_t *words, uint32_t *word_len)
{
    memset(words, 0, RSA_MAX_KEY_WORDS * sizeof(uint32_t));
    for (uint32_t i = 0; i < byte_len; i++) {
        uint32_t wi = (byte_len - 1 - i) / 4;
        uint32_t bi = (byte_len - 1 - i) % 4;
        words[wi] |= ((uint32_t)bytes[i]) << (bi * 8);
    }
    *word_len = (byte_len + 3) / 4;
}

static int g_vuln;

static void check(const char *name, int expect_pass, int rc)
{
    const char *verdict;
    if (expect_pass) {
        verdict = (rc == 0) ? "OK" : "VULN";
        if (rc != 0) g_vuln++;
    } else {
        verdict = (rc == 0) ? "VULN" : "SECURE";
        if (rc == 0) g_vuln++;
    }
    printf("[H0-RSA] probe=%s rc=%d verdict=%s\n", name, rc, verdict);
}

int main(void)
{
    uint8_t n_bytes[128], digest[32];
    uint8_t sig_valid[128], sig_tail[128], sig_short[128];

    rsa_init();
    if (hex_decode(HEX_N, n_bytes, sizeof(n_bytes)) != 0 ||
        hex_decode(HEX_DIGEST, digest, sizeof(digest)) != 0 ||
        hex_decode(HEX_SIG_VALID, sig_valid, sizeof(sig_valid)) != 0 ||
        hex_decode(HEX_SIG_TAIL, sig_tail, sizeof(sig_tail)) != 0 ||
        hex_decode(HEX_SIG_SHORT, sig_short, sizeof(sig_short)) != 0) {
        printf("[H0-RSA] RESULT: ERROR invalid vectors\n");
        return 2;
    }

    rsa_public_key_t key;
    memset(&key, 0, sizeof(key));
    bytes_to_big(n_bytes, sizeof(n_bytes), key.n, &key.n_len);
    key.e[0] = 65537;
    key.e_len = 1;
    key.bits = 1024;
    key.valid = 1;

    printf("[H0-RSA] begin key=1024 digest=sha256\n");
    check("rsa_verify_valid", 1,
          rsa_verify_signature(&key, sig_valid, sizeof(sig_valid),
                               digest, sizeof(digest), RSA_PKCS1_SHA256));
    check("rsa_verify_tail_bytes", 0,
          rsa_verify_signature(&key, sig_tail, sizeof(sig_tail),
                               digest, sizeof(digest), RSA_PKCS1_SHA256));
    check("rsa_verify_short_ff", 0,
          rsa_verify_signature(&key, sig_short, sizeof(sig_short),
                               digest, sizeof(digest), RSA_PKCS1_SHA256));

    /* H4：RSA 加密必须使用 CSPRNG 非零随机填充，且失败时不回退固定填充。 */
    uint8_t pms[48], ct1[128], ct2[128], too_long[128];
    uint32_t ct1_len = 0, ct2_len = 0;
    memset(pms, 0x5A, sizeof(pms));
    memset(ct1, 0, sizeof(ct1));
    memset(ct2, 0, sizeof(ct2));
    memset(too_long, 0x33, sizeof(too_long));

    int enc1 = rsa_encrypt(&key, pms, sizeof(pms), ct1, &ct1_len);
    check("rsa_encrypt_valid", 1,
          (enc1 == 0 && ct1_len == sizeof(ct1)) ? 0 : -1);

    int enc2 = rsa_encrypt(&key, pms, sizeof(pms), ct2, &ct2_len);
    check("rsa_encrypt_randomized", 1,
          (enc1 == 0 && enc2 == 0 && ct1_len == sizeof(ct1) &&
           ct2_len == sizeof(ct2) && memcmp(ct1, ct2, sizeof(ct1)) != 0) ? 0 : -1);

    int enc_long = rsa_encrypt(&key, too_long, sizeof(too_long), ct1, &ct1_len);
    check("rsa_encrypt_too_long", 0, enc_long);

    g_csprng_fail = 1;
    int enc_fail = rsa_encrypt(&key, pms, sizeof(pms), ct1, &ct1_len);
    g_csprng_fail = 0;
    check("rsa_encrypt_csprng_fail", 0, enc_fail);

    printf("[H0-RSA] RESULT: VULN count=%d\n", g_vuln);
    return g_vuln ? 1 : 0;
}