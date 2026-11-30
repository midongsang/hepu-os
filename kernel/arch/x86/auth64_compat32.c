/* ============================================================================
 * 32 位账户适配层 —— auth64_* 接口
 *
 * 目标：把 32 位桌面锁屏/设置页接到真实的 /account.conf + SHA-256 校验，
 * 不再保留“32 位直接放行”的假实现。
 *
 * 口径：
 *   - account.conf 采用与 64 位相同的 key=value 文本：
 *       user=<name>
 *       role=1|2
 *       hash=<sha256 hex>
 *   - root/机主是 multi_user uid 0；32 位多用户/组模型仍属 OPEN-08 边界，
 *     本文件只负责当前 uid 的密码持久化与校验。
 *   - 没有 account.conf 时保持旧行为：无密码、锁屏关闭；一旦写入密码，
 *     下次启动锁屏并要求校验。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "multi_user.h"
#include "string.h"

#define ROLE_NONE      0
#define ROLE_NORMAL    1
#define ROLE_DEVELOPER 2
#define ACC_PATH       "/account.conf"
#define HASH_HEX_LEN   64

extern int hepu_current_uid(void);
extern void serial_puts(uint16_t port, const char *s);
extern int ide_ext2_mount(void);
extern int ide_ext2_read_file(const char *dir, const char *name, char *buf, int max);
extern int ide_ext2_writefile(const char *name, const char *data);
extern void sha256(const uint8_t *data, uint32_t len, uint8_t out[32]);
extern int auth32_set_password_for_uid(int uid, const char *password);
extern int auth32_set_password_hash_for_uid(int uid, const uint8_t hash[32]);

static char g_user[MU_NAME_LEN];
static char g_hash[HASH_HEX_LEN + 1];
static int  g_role = ROLE_NONE;
static int  g_inited = 0;

static int a_strlen(const char *s)
{
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static int a_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return (*a == *b);
}

static void a_copy(char *dst, const char *src, int cap)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void a_trim(char *s)
{
    int n, i = 0, j;
    if (!s) return;
    n = a_strlen(s);
    while (i < n && (s[i] == ' ' || s[i] == '\t')) i++;
    if (i) {
        for (j = 0; j <= n - i; j++) s[j] = s[i + j];
        n -= i;
    }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    s[n] = 0;
}

static int hex_encode(const uint8_t *bin, int len, char *out, int cap)
{
    static const char hexd[] = "0123456789abcdef";
    int i;
    if (!bin || !out || cap < len * 2 + 1) return -1;
    for (i = 0; i < len; i++) {
        out[i * 2]     = hexd[bin[i] >> 4];
        out[i * 2 + 1] = hexd[bin[i] & 0x0F];
    }
    out[len * 2] = 0;
    return 0;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_decode32(const char *hex, uint8_t out[32])
{
    int i;
    if (!hex || a_strlen(hex) != HASH_HEX_LEN) return -1;
    for (i = 0; i < 32; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* 与 64 位 auth64 的 SHA-256 口径一致；单缓冲实现限制 55 字节。 */
static int hash_password_hex(const char *pass, char out[HASH_HEX_LEN + 1])
{
    uint8_t bin[32];
    int n = a_strlen(pass);
    if (!pass || n <= 0 || n > 55) return -1;
    sha256((const uint8_t *)pass, (uint32_t)n, bin);
    return hex_encode(bin, 32, out, HASH_HEX_LEN + 1);
}

static int parse_line(const char *line, const char *key, char *val, int valmax)
{
    int klen = a_strlen(key);
    int i, j = 0;
    if (!line || !key || !val || valmax <= 0) return 0;
    for (i = 0; i < klen; i++) {
        if (line[i] != key[i]) return 0;
    }
    if (line[klen] != '=') return 0;
    i = klen + 1;
    while (line[i] == ' ' || line[i] == '\t') i++;
    while (line[i] && line[i] != '\n' && line[i] != '\r' && j < valmax - 1) {
        val[j++] = line[i++];
    }
    val[j] = 0;
    a_trim(val);
    return 1;
}

static void account_load(void)
{
    char buf[512];
    int n;
    char val[80];

    if (g_inited) return;
    g_inited = 1;
    g_user[0] = 0;
    g_hash[0] = 0;
    g_role = ROLE_NONE;

    if (ide_ext2_mount() != 0) {
        serial_puts(0x3F8, "[AUTH32] account.conf not read (fs not mounted)\n");
        return;
    }
    n = ide_ext2_read_file("/", "account.conf", buf, (int)sizeof(buf) - 1);
    if (n <= 0) {
        serial_puts(0x3F8, "[AUTH32] no account.conf (passwordless boot)\n");
        return;
    }
    buf[n] = 0;

    {
        const char *line = buf;
        while (*line) {
            if (parse_line(line, "user", val, sizeof(val))) a_copy(g_user, val, sizeof(g_user));
            if (parse_line(line, "role", val, sizeof(val))) g_role = val[0] - '0';
            if (parse_line(line, "hash", val, sizeof(val))) a_copy(g_hash, val, sizeof(g_hash));
            while (*line && *line != '\n') line++;
            if (*line) line++;
        }
    }

    a_trim(g_user);
    a_trim(g_hash);
    if (g_role < ROLE_NONE || g_role > ROLE_DEVELOPER) g_role = ROLE_NONE;

    if (g_hash[0]) {
        uint8_t bin[32];
        if (hex_decode32(g_hash, bin) == 0) {
            auth32_set_password_hash_for_uid(hepu_current_uid(), bin);
        } else {
            g_hash[0] = 0;
            serial_puts(0x3F8, "[AUTH32] account.conf hash invalid, disabled\n");
        }
    }
    if (g_hash[0]) {
        if (g_role == ROLE_NONE) g_role = ROLE_DEVELOPER;
        serial_puts(0x3F8, "[AUTH32] account loaded: ");
        serial_puts(0x3F8, g_user[0] ? g_user : "(unnamed)");
        serial_puts(0x3F8, "\n");
    }
}

static int account_write(void)
{
    char buf[256];
    int n = 0;

#define APPEND_STR(s) do { const char *_p = (s); while (*_p && n < (int)sizeof(buf) - 1) buf[n++] = *_p++; } while (0)
#define APPEND_CH(c) do { if (n < (int)sizeof(buf) - 1) buf[n++] = (c); } while (0)
    APPEND_STR("user=");
    APPEND_STR(g_user);
    APPEND_CH('\n');
    APPEND_STR("role=");
    APPEND_CH((char)('0' + (g_role == ROLE_NONE ? ROLE_DEVELOPER : g_role)));
    APPEND_CH('\n');
    APPEND_STR("hash=");
    APPEND_STR(g_hash);
    APPEND_CH('\n');
#undef APPEND_STR
#undef APPEND_CH
    buf[n] = 0;

    if (ide_ext2_writefile("account.conf", buf) < 0) {
        serial_puts(0x3F8, "[AUTH32] save account.conf FAILED\n");
        return -1;
    }
    serial_puts(0x3F8, "[AUTH32] account.conf saved\n");
    return 0;
}

void auth64_init(void)
{
    account_load();
}

const char *auth64_user_name(void)
{
    static char name[MU_NAME_LEN];
    mu_user_t user;

    account_load();
    if (g_user[0]) return g_user;
    name[0] = '\0';
    if (mu_user_get_current(&user) == 0) {
        a_copy(name, user.name, MU_NAME_LEN);
        a_trim(name);
    }
    return name;
}

int auth64_current_role(void)
{
    mu_user_t user;
    account_load();
    /* 角色必须跟随当前用户：32 位多用户切换后，普通用户不能继续沿用
     * account.conf 里机主的 role=2。root/机主保留持久化角色，其它用户
     * 一律按 MU_USER_OWNER 判定为 developer，否则为 normal。 */
    if (mu_user_get_current(&user) != 0) return g_role;
    if (user.type != MU_USER_OWNER) return ROLE_NORMAL;
    if (g_role != ROLE_NONE) return g_role;
    return ROLE_DEVELOPER;
}

int auth64_is_configured(void)
{
    account_load();
    return g_hash[0] != 0;
}

int auth64_verify_password(const char *pass)
{
    char hex[HASH_HEX_LEN + 1];
    account_load();
    if (!g_hash[0]) return 0;
    if (hash_password_hex(pass, hex) != 0) return 0;
    return a_streq(hex, g_hash);
}

int auth64_create_account(const char *name, const char *pass, int role,
                          const char *admin_pass)
{
    int uid = -1;
    char hex[HASH_HEX_LEN + 1];
    mu_user_t user;
    (void)admin_pass;

    account_load();
    if (!pass || !pass[0] || a_strlen(pass) > 55) return -1;
    if (hash_password_hex(pass, hex) != 0) return -1;

    /* 32 位没有 OOBE：设置页改密码时 name 就是当前机主；找到同名用户则
     * 更新它，找不到且是普通用户才创建。root/机主不通过此接口新建。 */
    if (name && name[0]) {
        for (int i = 0; i < MU_MAX_USERS; i++) {
            char uname[MU_NAME_LEN];
            if (mu_user_get(i, &user) != 0) continue;
            a_copy(uname, user.name, sizeof(uname));
            a_trim(uname);
            if (a_streq(uname, name) || a_streq(user.name, name)) {
                uid = user.id;
                break;
            }
        }
    }
    if (uid < 0 && hepu_current_uid() >= 0 && hepu_current_uid() < MU_MAX_USERS) {
        if (mu_user_get(hepu_current_uid(), &user) == 0) uid = hepu_current_uid();
    }
    if (uid < 0 && role == ROLE_NORMAL) uid = mu_user_create(name, MU_USER_SECONDARY);
    if (uid < 0) return -1;

    if (auth32_set_password_for_uid(uid, pass) != 0) return -1;
    a_copy(g_user, name && name[0] ? name : "owner", sizeof(g_user));
    a_trim(g_user);
    a_copy(g_hash, hex, sizeof(g_hash));
    g_role = (role == ROLE_NORMAL) ? ROLE_NORMAL : ROLE_DEVELOPER;
    if (account_write() != 0) return -1;
    return 0;
}

/* 32 位最小账户不提供开发者提权；保持与 64 位签名一致，明确拒绝。 */
int auth64_elevate(const char *pass) { (void)pass; return -1; }
int auth64_deelevate(void) { return -1; }
