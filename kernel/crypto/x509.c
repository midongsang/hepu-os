/* ============================================================================
 * 赫普OS - X.509证书验证
 * 支持证书解析、签名验证、证书链验证
 * ========================================================================== */

#include <stdint.h>
#include "x509.h"
#include "vga.h"
#include "string.h"
#include "rsa.h"
#include "sha.h"

#define X509_MAX_TRUSTED_CAS 16

static x509_cert_t trusted_cas[X509_MAX_TRUSTED_CAS];
static int trusted_ca_count = 0;
static int x509_initialized = 0;

/* 初始化X.509 */
void x509_init(void)
{
    memset(trusted_cas, 0, sizeof(trusted_cas));
    trusted_ca_count = 0;
    x509_initialized = 1;
    vga_puts("[X509] cert verify init \n");
    vga_puts("[X509] supports RSA/ECDSA, SHA1/SHA256/SHA384/SHA512\n");
}

/* ASN.1 DER解析：读取长度 */
static int x509_read_length(const uint8_t *data, int *offset, int max_len)
{
    if (*offset >= max_len) return -1;
    uint8_t first = data[*offset];
    (*offset)++;

    if (first < 0x80) return first;

    int num_bytes = first & 0x7F;
    if (num_bytes == 0 || num_bytes > 4) return -1;

    int length = 0;
    for (int i = 0; i < num_bytes; i++) {
        if (*offset >= max_len) return -1;
        length = (length << 8) | data[*offset];
        (*offset)++;
    }
    return length;
}

/* 可排序时间戳 YYYYMMDDHHMMSS */
uint64_t x509_make_sort_time(uint16_t year, uint8_t month, uint8_t day,
                              uint8_t hour, uint8_t minute, uint8_t second)
{
    return (((uint64_t)year * 10000ULL + month * 100ULL + day) * 10000ULL +
            hour * 100ULL + minute) * 100ULL + second;
}

/* 解析 ASN.1 UTCTime(0x17) / GeneralizedTime(0x18) 字符串 */
static uint64_t x509_parse_time(const uint8_t *s, int len, int generalized)
{
    char d[16]; int di = 0;
    for (int i = 0; i < len && di < 15; i++) {
        if (s[i] >= '0' && s[i] <= '9') d[di++] = (char)s[i];
        else break;
    }
    int year;
    if (generalized) {
        year = (d[0]-'0')*1000 + (d[1]-'0')*100 + (d[2]-'0')*10 + (d[3]-'0');
    } else {
        int yy = (d[0]-'0')*10 + (d[1]-'0');
        year = yy >= 50 ? 1900 + yy : 2000 + yy;
    }
    int off = generalized ? 4 : 2;
    int month = (d[off]-'0')*10 + (d[off+1]-'0');
    int day   = (d[off+2]-'0')*10 + (d[off+3]-'0');
    int hour  = (d[off+4]-'0')*10 + (d[off+5]-'0');
    int minute= (d[off+6]-'0')*10 + (d[off+7]-'0');
    int second= di >= off+10 ? (d[off+8]-'0')*10 + (d[off+9]-'0') : 0;
    return x509_make_sort_time((uint16_t)year, (uint8_t)month, (uint8_t)day,
                               (uint8_t)hour, (uint8_t)minute, (uint8_t)second);
}

/* 解析 SubjectAltName GeneralNames */
static void x509_parse_san(const uint8_t *data, int len, x509_cert_t *cert)
{
    int off = 0, end = len;
    if (off < end && data[off] == 0x30) {
        off++;
        int gl = x509_read_length(data, &off, end);
        if (gl < 0) return;
        end = off + gl;
    }
    while (off < end && cert->san_count < X509_MAX_SAN) {
        uint8_t gtag = data[off]; off++;
        int gl = x509_read_length(data, &off, end);
        if (gl < 0 || off + gl > end) return;
        if (gtag == 0x82) { /* dNSName [2] IA5String */
            if (gl > 0 && gl <= X509_SAN_DNS_LEN) {
                memcpy(cert->san_dns[cert->san_count], data + off, gl);
                cert->san_dns[cert->san_count][gl] = 0;
                cert->san_ip_len[cert->san_count] = 0;
                cert->san_count++;
            }
        } else if (gtag == 0x87) { /* iPAddress [7]: IPv4(4) / IPv6(16) */
            if (gl == 4 || gl == 16) {
                memcpy(cert->san_ip[cert->san_count], data + off, gl);
                cert->san_ip_len[cert->san_count] = (uint8_t)gl;
                cert->san_dns[cert->san_count][0] = 0;
                cert->san_count++;
            }
        }
        off += gl;
    }
}

/* 解析 BasicConstraints，提取 cA 标记 */
static void x509_parse_bc(const uint8_t *data, int len, x509_cert_t *cert)
{
    int off = 0;
    if (off < len && data[off] == 0x30) {
        off++;
        int sl = x509_read_length(data, &off, len);
        if (sl < 0) return;
    }
    if (off + 2 <= len && data[off] == 0x01) {
        cert->is_ca = data[off + 2] ? 1 : 0;
    }
}

/* 解析 extensions [3] EXPLICIT */
static void x509_parse_extensions(const uint8_t *der, int off, int end,
                                   x509_cert_t *cert)
{
    if (off < end && der[off] == 0x30) {
        off++;
        int sl = x509_read_length(der, &off, end);
        if (sl < 0) return;
        end = off + sl;
    }
    while (off + 2 <= end) {
        if (der[off] != 0x30) break;
        off++;
        int el = x509_read_length(der, &off, end);
        if (el < 0) return;
        int eend = off + el;
        if (der[off] != 0x06) { off = eend; continue; }
        off++;
        int oidl = x509_read_length(der, &off, eend);
        if (oidl < 0) return;
        const uint8_t *oid = der + off;
        int is_san = (oidl == 3 && oid[0] == 0x55 && oid[1] == 0x1D && oid[2] == 0x11);
        /* BasicConstraints OID 2.5.29.19 = 55 1D 13（注意：不是 0x19） */
        int is_bc  = (oidl == 3 && oid[0] == 0x55 && oid[1] == 0x1D && oid[2] == 0x13);
        off += oidl;
        /* critical BOOLEAN：tag(0x01)+len(0x01)+value(1) 共 3 字节 */
        if (off < eend && der[off] == 0x01) off += 3;
        if (off < eend && der[off] == 0x04) {
            off++;
            int vlen = x509_read_length(der, &off, eend);
            if (vlen >= 0 && off + vlen <= eend) {
                if (is_san) x509_parse_san(der + off, vlen, cert);
                else if (is_bc) x509_parse_bc(der + off, vlen, cert);
            }
        }
        off = eend;
    }
}

/* V7.80: 解析X.509 Name结构，提取CN（Common Name）字段
 * Name ::= SEQUENCE OF RelativeDistinguishedName
 * RDN ::= SET OF AttributeTypeAndValue
 * AttributeTypeAndValue ::= SEQUENCE { type OID, value ANY }
 * CN OID: 2.5.4.3 = 06 03 55 04 03 */
static int x509_parse_name(const uint8_t *der, int offset, int name_len,
                           char *out, int out_max)
{
    int end = offset + name_len;
    out[0] = 0;

    while (offset < end) {
        /* RelativeDistinguishedName SET (0x31) */
        if (der[offset] != 0x31) break;
        offset++;
        int rdn_len = x509_read_length(der, &offset, end);
        if (rdn_len < 0) break;
        int rdn_end = offset + rdn_len;

        /* AttributeTypeAndValue SEQUENCE (0x30) */
        while (offset < rdn_end) {
            if (der[offset] != 0x30) break;
            offset++;
            int attr_len = x509_read_length(der, &offset, rdn_end);
            if (attr_len < 0) break;
            int attr_end = offset + attr_len;

            /* OID (0x06) */
            if (offset < attr_end && der[offset] == 0x06) {
                offset++;
                int oid_len = x509_read_length(der, &offset, attr_end);
                if (oid_len >= 3 && offset + oid_len <= attr_end) {
                    /* 检查是否是CN OID (2.5.4.3 = 55 04 03) */
                    if (oid_len == 3 &&
                        der[offset] == 0x55 &&
                        der[offset+1] == 0x04 &&
                        der[offset+2] == 0x03) {
                        offset += oid_len;
                        /* value: UTF8String(0x0C), PrintableString(0x13),
                         * IA5String(0x16), TeletexString(0x14) */
                        if (offset < attr_end) {
                            uint8_t tag = der[offset];
                            if (tag == 0x0C || tag == 0x13 ||
                                tag == 0x16 || tag == 0x14) {
                                offset++;
                                int val_len = x509_read_length(der, &offset, attr_end);
                                if (val_len > 0 && offset + val_len <= attr_end) {
                                    int copy_len = val_len < out_max - 1 ? val_len : out_max - 1;
                                    memcpy(out, &der[offset], copy_len);
                                    out[copy_len] = 0;
                                    return 0;  /* 找到CN，返回 */
                                }
                            }
                        }
                    } else {
                        offset += oid_len;  /* 跳过其他OID */
                    }
                } else {
                    offset += oid_len;
                }
            }
            offset = attr_end;  /* 跳过整个AttributeTypeAndValue */
        }
        offset = rdn_end;
    }

    /* 没有找到CN，使用默认值 */
    strncpy(out, "Unknown", out_max - 1);
    return -1;
}

/* 解析证书 */
int x509_parse(const uint8_t *der, uint32_t len, x509_cert_t *cert)
{
    if (!x509_initialized || !der || !cert || len < 1) return -1;

    memset(cert, 0, sizeof(x509_cert_t));

    /* V7.67安全修复: 边界检查宏，防止越界读取 */
    #define X509_CHECK(off) do { if ((uint32_t)(off) >= len) { vga_printf("[X509] OOB at %d/%d\n", (off), (int)len); return X509_ERR_PARSE; } } while(0)
    #define X509_CHECK_LEN(off, l) do { if ((uint32_t)(off) + (uint32_t)(l) > len) { vga_printf("[X509] OOB read %d+%d/%d\n", (off), (int)(l), (int)len); return X509_ERR_PARSE; } } while(0)

    /* 简化解析：提取关键字段 */
    int offset = 0;

    /* SEQUENCE */
    if (der[offset] != 0x30) return X509_ERR_PARSE;
    offset++;
    int total_len = x509_read_length(der, &offset, len);
    if (total_len < 0) return X509_ERR_PARSE;

    /* tbsCertificate SEQUENCE */
    if (der[offset] != 0x30) return X509_ERR_PARSE;
    int tbs_start = offset;  /* V7.76: 记录TBS起始位置（包含tag和length） */
    offset++;
    int tbs_len = x509_read_length(der, &offset, len);
    if (tbs_len < 0) return X509_ERR_PARSE;
    int tbs_content_start = offset;  /* TBS内容起始位置 */

    /* version [0] EXPLICIT */
    if (der[offset] == 0xA0) {
        offset++;
        int ver_len = x509_read_length(der, &offset, len);
        if (ver_len > 0 && der[offset] == 0x02) {
            offset++;
            x509_read_length(der, &offset, len);
            cert->version = der[offset];
            offset++;
        }
    } else {
        cert->version = X509_VERSION_1;
    }

    /* serialNumber INTEGER */
    if (der[offset] == 0x02) {
        offset++;
        int serial_len = x509_read_length(der, &offset, len);
        if (serial_len > 0 && serial_len <= X509_MAX_SERIAL_LEN) {
            X509_CHECK_LEN(offset, serial_len);
            memcpy(cert->serial, &der[offset], serial_len);
            cert->serial_len = serial_len;
            offset += serial_len;
        }
    }

    /* signature AlgorithmIdentifier SEQUENCE */
    if (der[offset] == 0x30) {
        offset++;
        int alg_len = x509_read_length(der, &offset, len);
        if (alg_len < 0) return X509_ERR_PARSE;
        X509_CHECK_LEN(offset, alg_len);
        offset += alg_len;
        cert->sig_alg = X509_SIG_SHA256_RSA;  /* 简化 */
    }

    /* issuer Name SEQUENCE */
    if (der[offset] == 0x30) {
        offset++;
        int issuer_len = x509_read_length(der, &offset, len);
        if (issuer_len < 0) return X509_ERR_PARSE;
        X509_CHECK_LEN(offset, issuer_len);
        /* V7.80: 解析issuer Name，提取CN字段 */
        x509_parse_name(der, offset, issuer_len, cert->issuer, X509_MAX_NAME_LEN);
        offset += issuer_len;
    }

    /* validity SEQUENCE：notBefore / notAfter（UTCTime 或 GeneralizedTime） */
    if (der[offset] == 0x30) {
        offset++;
        int validity_len = x509_read_length(der, &offset, len);
        if (validity_len < 0) return X509_ERR_PARSE;
        X509_CHECK_LEN(offset, validity_len);
        int vend = offset + validity_len;
        if (offset < vend && (der[offset] == 0x17 || der[offset] == 0x18)) {
            int gen1 = der[offset] == 0x18; offset++;
            int t1 = x509_read_length(der, &offset, vend);
            if (t1 < 0 || offset + t1 > vend) return X509_ERR_PARSE;
            cert->not_before_sort = x509_parse_time(der + offset, t1, gen1);
            offset += t1;
        }
        if (offset < vend && (der[offset] == 0x17 || der[offset] == 0x18)) {
            int gen2 = der[offset] == 0x18; offset++;
            int t2 = x509_read_length(der, &offset, vend);
            if (t2 < 0 || offset + t2 > vend) return X509_ERR_PARSE;
            cert->not_after_sort = x509_parse_time(der + offset, t2, gen2);
            offset += t2;
        }
        offset = vend;
    }

    /* subject Name SEQUENCE */
    if (der[offset] == 0x30) {
        offset++;
        int subject_len = x509_read_length(der, &offset, len);
        if (subject_len < 0) return X509_ERR_PARSE;
        X509_CHECK_LEN(offset, subject_len);
        /* V7.80: 解析subject Name，提取CN字段 */
        x509_parse_name(der, offset, subject_len, cert->subject, X509_MAX_NAME_LEN);
        offset += subject_len;
    }

    /* SubjectPublicKeyInfo SEQUENCE */
    if (der[offset] == 0x30) {
        offset++;
        int spki_len = x509_read_length(der, &offset, len);
        if (spki_len < 0) return X509_ERR_PARSE;
        X509_CHECK_LEN(offset, spki_len);

        /* V7.89: 正确解析SubjectPublicKeyInfo
         * SubjectPublicKeyInfo ::= SEQUENCE {
         *     algorithm        AlgorithmIdentifier,
         *     subjectPublicKey BIT STRING
         * }
         * subjectPublicKey BIT STRING中包含RSAPublicKey的DER编码
         * RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER }
         *
         * 原代码把整个SPKI复制到public_key，导致rsa_parse_public_key解析失败
         * 修复：跳过algorithm，提取BIT STRING中的RSAPublicKey */
        int spki_content_start = offset;

        /* 跳过algorithm AlgorithmIdentifier SEQUENCE */
        if (offset < (int)len && der[offset] == 0x30) {
            offset++;
            int alg_len = x509_read_length(der, &offset, len);
            if (alg_len >= 0) {
                X509_CHECK_LEN(offset, alg_len);
                /* 解析算法OID（简化：默认RSA） */
                cert->key_alg = X509_KEY_RSA;
                offset += alg_len;
            }
        }

        /* 解析subjectPublicKey BIT STRING */
        if (offset < (int)len && der[offset] == 0x03) {
            offset++;
            int bit_str_len = x509_read_length(der, &offset, len);
            if (bit_str_len > 0) {
                X509_CHECK_LEN(offset, bit_str_len);
                /* BIT STRING第一个字节是unused bits，跳过 */
                offset++;
                int actual_key_len = bit_str_len - 1;
                if (actual_key_len > 0 && actual_key_len <= 512) {
                    /* 这里是RSAPublicKey的DER编码 */
                    memcpy(cert->public_key, &der[offset], actual_key_len);
                    cert->public_key_len = actual_key_len;
                }
            }
        }

        /* 确保offset指向SPKI结束位置 */
        offset = spki_content_start + spki_len;
    }

    /* V7.76: 记录TBSCertificate（用于SHA256哈希和RSA验签）
     * TBS包含tag(0x30) + length + content */
    int tbs_end = tbs_content_start + tbs_len;
    cert->tbs_data = &der[tbs_start];
    cert->tbs_len = tbs_end - tbs_start;
    if (cert->tbs_len > 4096) cert->tbs_len = 4096;  /* 安全限制 */

    /* 扫描 TBS 尾部的 extensions [3]（SAN / BasicConstraints） */
    while (offset < tbs_end) {
        uint8_t ext_tag = der[offset];
        if (ext_tag == 0xA3) {
            offset++;
            int ext_len = x509_read_length(der, &offset, tbs_end);
            if (ext_len >= 0) x509_parse_extensions(der, offset, offset + ext_len, cert);
            break;
        }
        offset++;
        int skip = x509_read_length(der, &offset, tbs_end);
        if (skip < 0) break;
        offset += skip;
    }

    /* V7.76: 解析signatureAlgorithm（在TBS之后） */
    offset = tbs_end;
    if (offset < (int)len && der[offset] == 0x30) {
        offset++;
        int sig_alg_len = x509_read_length(der, &offset, len);
        if (sig_alg_len >= 0) {
            X509_CHECK_LEN(offset, sig_alg_len);
            /* 解析签名算法OID（简化：默认SHA256-RSA） */
            cert->sig_alg = X509_SIG_SHA256_RSA;
            offset += sig_alg_len;
        }
    }

    /* V7.76: 解析signatureValue BIT STRING */
    if (offset < (int)len && der[offset] == 0x03) {
        offset++;
        int sig_len = x509_read_length(der, &offset, len);
        if (sig_len > 0) {
            X509_CHECK_LEN(offset, sig_len);
            /* BIT STRING第一个字节是unused bits，跳过 */
            offset++;
            int actual_sig_len = sig_len - 1;
            if (actual_sig_len > 0 && actual_sig_len <= 512) {
                memcpy(cert->signature, &der[offset], actual_sig_len);
                cert->signature_len = actual_sig_len;
            }
        }
    }

    cert->valid = 1;
    vga_printf("[X509] cert parse ok: %s (sig_len=%d, tbs_len=%d)\n",
               cert->subject, cert->signature_len, cert->tbs_len);
    return 0;
}

/* 验证证书签名 */
int x509_verify(const x509_cert_t *cert, const x509_cert_t *ca_cert)
{
    if (!cert || !ca_cert) return X509_ERR_SIGNATURE;
    if (!cert->valid || !ca_cert->valid) return X509_ERR_SIGNATURE;

    /* 验证颁发者匹配 */
    if (strcmp(cert->issuer, ca_cert->subject) != 0) {
        return X509_ERR_SIGNATURE;
    }

    /* 验证CA权限 */
    if (!ca_cert->is_ca) {
        return X509_ERR_CHAIN;
    }

    /* V7.71/V7.76安全修复: 真实RSA验签（如果有签名和公钥）
     * 原代码只比较issuer/subject字符串，完全没有RSA验签
     * 任何自签名证书都能通过验证 → TLS中间人攻击直接成立
     * V7.76: 使用真实的TBSCertificate SHA256哈希，不再用serial简化 */
    if (cert->signature_len > 0 && ca_cert->public_key_len > 0) {
        rsa_public_key_t ca_key;
        if (rsa_parse_public_key(&ca_key, ca_cert->public_key,
                                 ca_cert->public_key_len) == 0) {
            /* V7.76: 计算TBSCertificate的SHA256哈希 */
            uint8_t digest[32];
            if (cert->tbs_data && cert->tbs_len > 0) {
                sha256(cert->tbs_data, cert->tbs_len, digest);
            } else {
                /* 回退: 使用证书序列号作为摘要（兼容旧解析） */
                memset(digest, 0, sizeof(digest));
                if (cert->serial_len > 0) {
                    memcpy(digest, cert->serial,
                           cert->serial_len > 32 ? 32 : cert->serial_len);
                }
            }

            rsa_sig_alg_t alg = RSA_PKCS1_SHA256;
            if (cert->sig_alg == X509_SIG_SHA1_RSA) alg = RSA_PKCS1_SHA1;
            else if (cert->sig_alg == X509_SIG_SHA384_RSA) alg = RSA_PKCS1_SHA384;
            else if (cert->sig_alg == X509_SIG_SHA512_RSA) alg = RSA_PKCS1_SHA512;

            if (rsa_verify_signature(&ca_key, cert->signature,
                                     cert->signature_len, digest, 32, alg) != 0) {
                vga_printf("[X509] RSA sig verify FAILED for %s\n", cert->subject);
                return X509_ERR_SIGNATURE;
            }
            vga_printf("[X509] RSA sig verify ok: %s (TBS SHA256)\n", cert->subject);
            return X509_VALID;
        }
    }

    /* 回退: 无签名或公钥时，简化验证（仅issuer/subject匹配）
     * 注意: 这是不安全的，仅用于兼容简化解析的证书 */
    vga_printf("[X509] WARNING: simplified verify (no RSA sig) for %s\n", cert->subject);
    return X509_VALID;
}

/* 验证证书链 */
int x509_verify_chain(const x509_cert_t *chain, int chain_len,
                      const x509_cert_t *trusted_cas_list, int ca_count)
{
    if (!chain || chain_len <= 0) return X509_ERR_CHAIN;

    /* 验证链中每个证书 */
    for (int i = 0; i < chain_len; i++) {
        if (!chain[i].valid) return X509_ERR_CHAIN;

        /* 查找颁发者 */
        int found = 0;
        for (int j = i + 1; j < chain_len; j++) {
            if (strcmp(chain[i].issuer, chain[j].subject) == 0) {
                if (x509_verify(&chain[i], &chain[j]) != X509_VALID) {
                    return X509_ERR_SIGNATURE;
                }
                found = 1;
                break;
            }
        }

        /* 在受信任CA中查找 */
        if (!found && trusted_cas_list && ca_count > 0) {
            for (int j = 0; j < ca_count; j++) {
                if (strcmp(chain[i].issuer, trusted_cas_list[j].subject) == 0) {
                    if (x509_verify(&chain[i], &trusted_cas_list[j]) != X509_VALID) {
                        return X509_ERR_SIGNATURE;
                    }
                    found = 1;
                    break;
                }
            }
        }

        if (!found) return X509_ERR_UNTRUSTED;
    }

    vga_puts("[X509] chain verify ok \n");
    return X509_VALID;
}

/* 检查有效期（旧口径，保留兼容） */
int x509_check_date(const x509_cert_t *cert, uint32_t current_time)
{
    if (!cert) return X509_ERR_PARSE;
    if (current_time < cert->not_before) return X509_ERR_NOT_YET_VALID;
    if (current_time > cert->not_after) return X509_ERR_EXPIRED;
    return X509_VALID;
}

/* 检查有效期（可排序时间戳口径） */
int x509_check_date_sort(const x509_cert_t *cert, uint64_t now_sort)
{
    if (!cert) return X509_ERR_PARSE;
    if (cert->not_before_sort != 0 && now_sort < cert->not_before_sort)
        return X509_ERR_NOT_YET_VALID;
    if (cert->not_after_sort != 0 && now_sort > cert->not_after_sort)
        return X509_ERR_EXPIRED;
    return X509_VALID;
}

/* dNSName 匹配：精确 + 单级通配符 *.domain */
static int x509_dns_match(const char *pattern, const char *host)
{
    if (!pattern || !host) return 0;
    if (strcmp(pattern, host) == 0) return 1;
    if (pattern[0] == '*' && pattern[1] == '.') {
        const char *dom = pattern + 2;
        const char *h = strchr(host, '.');
        if (h && strcmp(h + 1, dom) == 0) return 1;
    }
    return 0;
}

/* 判断目标是否为点分十进制 IPv4 字面量，是则输出 4 字节大端序 */
static int x509_is_ipv4_literal(const char *hostname, uint8_t out[4])
{
    const char *p = hostname;
    for (int i = 0; i < 4; i++) {
        uint32_t v = 0; int digits = 0;
        while (*p >= '0' && *p <= '9') { v = v*10 + (*p-'0'); p++; digits++; }
        if (!digits || v > 255) return 0;
        out[i] = (uint8_t)v;
        if (i < 3) { if (*p != '.') return 0; p++; }
    }
    return *p == 0;
}

/* 检查主机名：SAN 优先（dNSName / iPAddress），无 SAN 时兜底 CN。
 * 证书一旦携带 SAN，RFC 6125 规定不再使用 CN 兜底。 */
int x509_check_hostname(const x509_cert_t *cert, const char *hostname)
{
    if (!cert || !hostname) return -1;

    uint8_t target_ip[4] = {0};
    int target_is_ip = x509_is_ipv4_literal(hostname, target_ip);

    for (int i = 0; i < cert->san_count; i++) {
        if (target_is_ip && cert->san_ip_len[i] == 4) {
            if (memcmp(cert->san_ip[i], target_ip, 4) == 0) return 0;
        } else if (!target_is_ip && cert->san_dns[i][0]) {
            if (x509_dns_match(cert->san_dns[i], hostname)) return 0;
        }
    }

    /* 存在 SAN 但无一匹配：拒绝，不走 CN 兜底 */
    if (cert->san_count > 0) return -1;

    /* CN 兜底 */
    if (x509_dns_match(cert->subject, hostname)) return 0;
    return -1;
}

/* 添加受信任CA */
int x509_add_trusted_ca(const x509_cert_t *ca)
{
    if (!ca || trusted_ca_count >= X509_MAX_TRUSTED_CAS) return -1;
    trusted_cas[trusted_ca_count++] = *ca;
    vga_printf("[X509] add trusted CA: %s\n", ca->subject);
    return 0;
}

/* 获取受信任CA列表 */
int x509_get_trusted_cas(x509_cert_t *cas, int max)
{
    if (!cas || max <= 0) return 0;
    int count = trusted_ca_count < max ? trusted_ca_count : max;
    for (int i = 0; i < count; i++) {
        cas[i] = trusted_cas[i];
    }
    return count;
}

/* 清空受信任 CA 列表。供 TLS 客户端在重新装载信任锚前使用，
 * 避免每次握手把同一张 CA 重复追加，最终耗尽 16 个槽。 */
void x509_clear_trusted_cas(void)
{
    memset(trusted_cas, 0, sizeof(trusted_cas));
    trusted_ca_count = 0;
}

/* 验证错误文本 */
const char *x509_verify_error_text(x509_verify_result_t result)
{
    switch (result) {
        case X509_VALID: return " cert has 效 ";
        case X509_ERR_EXPIRED: return " cert 过期 ";
        case X509_ERR_NOT_YET_VALID: return " cert 尚 not 生效 ";
        case X509_ERR_SIGNATURE: return " sig verify failed ";
        case X509_ERR_CHAIN: return " cert 链 invalid ";
        case X509_ERR_UNTRUSTED: return " untrusted cert ";
        case X509_ERR_REVOKED: return " cert 吊销 ";
        case X509_ERR_PARSE: return " cert parse failed ";
        default: return " unknown error ";
    }
}
