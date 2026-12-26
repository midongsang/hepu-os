/* ============================================================================
 * HepuOS 64-bit local account / group registry (OPEN-08)
 *
 * Persisted files:
 *   /users.conf   user=<name> uid=<n> gid=<n> role=<1|2> hash=<sha256hex>
 *   /groups.conf  group=<name> gid=<n>
 *
 * This is a real on-disk registry for additional local accounts and groups.
 * The boot/login owner still comes from /account.conf; this module does not
 * replace the OOBE session or claim a graphical login manager. Passwords are
 * SHA-256 hashes (same primitive as auth64), length <= 55 bytes.
 *
 * Boundary: writes rewrite the whole file through ext2; there is no rename
 * based atomic swap. A failed write is rolled back in memory by reloading.
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

extern void vga_puts(const char *str);
extern int  vga_printf(const char *fmt, ...);
extern int  ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);
extern int  ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size);
extern void auth64_sha256(const uint8_t *data, uint32_t len, uint8_t out[32]);

#define ACCT_MAX_USERS   8
#define ACCT_MAX_GROUPS  8
#define ACCT_NAME_MAX    32
#define ACCT_HASH_LEN    64
#define ACCT_FILE_MAX    2048

#define USERS_PATH       "/users.conf"
#define GROUPS_PATH      "/groups.conf"
#define DEFAULT_GROUP    "users"
#define DEFAULT_GID      1000

typedef struct {
    char     name[ACCT_NAME_MAX];
    uint32_t uid;
    uint32_t gid;
    int      role;
    char     hash[ACCT_HASH_LEN + 1];
    int      active;
} acct_user_t;

typedef struct {
    char     name[ACCT_NAME_MAX];
    uint32_t gid;
    int      active;
} acct_group_t;

static acct_user_t  g_users[ACCT_MAX_USERS];
static acct_group_t g_groups[ACCT_MAX_GROUPS];
static int g_users_n;
static int g_groups_n;
static int g_acct_inited;

static int a_strlen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static int a_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return (*a == *b);
}
static void a_copy(char *dst, const char *src, int max) {
    int i = 0;
    if (!dst || max <= 0) return;
    if (src) while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}
static int valid_name(const char *s)
{
    int n = a_strlen(s);
    if (n < 1 || n >= ACCT_NAME_MAX) return 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-')) return 0;
    }
    return 1;
}
static uint32_t parse_u32(const char *s)
{
    uint32_t v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') { v = v * 10u + (uint32_t)(*s - '0'); s++; }
    return v;
}

/* Find "key=value" token in a line; value ends at space/newline. */
static int token_get(const char *line, const char *key, char *out, int outmax)
{
    if (!line || !key || !out || outmax <= 0) return 0;
    out[0] = '\0';
    const char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n' || *p == '\r') break;
        const char *k = p;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' &&
               *p != '\n' && *p != '\r') p++;
        if (*p != '=') {
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
            continue;
        }
        int klen = (int)(p - k);
        int match = (a_strlen(key) == klen);
        if (match) {
            for (int i = 0; i < klen; i++)
                if (k[i] != key[i]) { match = 0; break; }
        }
        p++;   /* skip '=' */
        const char *v = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        if (match) {
            int vlen = (int)(p - v);
            if (vlen > outmax - 1) vlen = outmax - 1;
            for (int i = 0; i < vlen; i++) out[i] = v[i];
            out[vlen] = '\0';
            return 1;
        }
    }
    return 0;
}

static void hex_encode(const uint8_t *bin, int len, char *out)
{
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < len; i++) {
        out[i * 2]     = hexd[bin[i] >> 4];
        out[i * 2 + 1] = hexd[bin[i] & 0x0F];
    }
    out[len * 2] = '\0';
}
static int hash_password(const char *pass, char *out_hex)
{
    uint8_t digest[32];
    int n = a_strlen(pass);
    if (n < 1 || n > 55) return -1;
    auth64_sha256((const uint8_t *)pass, (uint32_t)n, digest);
    hex_encode(digest, 32, out_hex);
    return 0;
}

static int read_text(const char *path, char *buf, int max)
{
    int n = ext2_64_read_file(path, (uint8_t *)buf, (uint32_t)(max - 1));
    if (n <= 0) return -1;
    if (n >= max) n = max - 1;
    buf[n] = '\0';
    return n;
}

static int load_groups(void)
{
    char buf[ACCT_FILE_MAX];
    g_groups_n = 0;
    if (read_text(GROUPS_PATH, buf, sizeof(buf)) < 0) return 0;

    const char *p = buf;
    while (*p && g_groups_n < ACCT_MAX_GROUPS) {
        const char *end = p;
        while (*end && *end != '\n') end++;
        char line[256];
        int len = (int)(end - p);
        if (len > (int)sizeof(line) - 1) len = (int)sizeof(line) - 1;
        for (int i = 0; i < len; i++) line[i] = p[i];
        line[len] = '\0';

        char name[ACCT_NAME_MAX], gid[24];
        if (token_get(line, "group", name, sizeof(name)) &&
            token_get(line, "gid", gid, sizeof(gid)) &&
            valid_name(name)) {
            uint32_t g = parse_u32(gid);
            if (g == 0) g = DEFAULT_GID + (uint32_t)g_groups_n;
            int dup = 0;
            for (int i = 0; i < g_groups_n; i++)
                if (a_streq(g_groups[i].name, name)) dup = 1;
            if (!dup) {
                a_copy(g_groups[g_groups_n].name, name, ACCT_NAME_MAX);
                g_groups[g_groups_n].gid = g;
                g_groups[g_groups_n].active = 1;
                g_groups_n++;
            }
        }
        p = end;
        if (*p == '\n') p++;
    }
    return 0;
}

static int load_users(void)
{
    char buf[ACCT_FILE_MAX];
    g_users_n = 0;
    if (read_text(USERS_PATH, buf, sizeof(buf)) < 0) return 0;

    const char *p = buf;
    while (*p && g_users_n < ACCT_MAX_USERS) {
        const char *end = p;
        while (*end && *end != '\n') end++;
        char line[320];
        int len = (int)(end - p);
        if (len > (int)sizeof(line) - 1) len = (int)sizeof(line) - 1;
        for (int i = 0; i < len; i++) line[i] = p[i];
        line[len] = '\0';

        char name[ACCT_NAME_MAX], uid[24], gid[24], role[8], hash[ACCT_HASH_LEN + 1];
        if (token_get(line, "user", name, sizeof(name)) &&
            token_get(line, "uid", uid, sizeof(uid)) &&
            token_get(line, "gid", gid, sizeof(gid)) &&
            token_get(line, "role", role, sizeof(role)) &&
            token_get(line, "hash", hash, sizeof(hash)) &&
            valid_name(name) && a_strlen(hash) == ACCT_HASH_LEN) {
            uint32_t u = parse_u32(uid);
            uint32_t g = parse_u32(gid);
            int r = (int)parse_u32(role);
            if (u == 0) u = DEFAULT_GID + 1u + (uint32_t)g_users_n;
            if (g == 0) g = DEFAULT_GID;
            if (r != 1 && r != 2) r = 1;
            int dup = 0;
            for (int i = 0; i < g_users_n; i++)
                if (a_streq(g_users[i].name, name) || g_users[i].uid == u) dup = 1;
            if (!dup) {
                a_copy(g_users[g_users_n].name, name, ACCT_NAME_MAX);
                g_users[g_users_n].uid = u;
                g_users[g_users_n].gid = g;
                g_users[g_users_n].role = r;
                a_copy(g_users[g_users_n].hash, hash, ACCT_HASH_LEN + 1);
                g_users[g_users_n].active = 1;
                g_users_n++;
            }
        }
        p = end;
        if (*p == '\n') p++;
    }
    return 0;
}

static void app_str(char *buf, int *pos, const char *s)
{
    while (s && *s && *pos < ACCT_FILE_MAX - 1) buf[(*pos)++] = *s++;
}
static void app_u32(char *buf, int *pos, uint32_t v)
{
    char tmp[12]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < 11) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && *pos < ACCT_FILE_MAX - 1) buf[(*pos)++] = tmp[--n];
}
static int persist_users(void)
{
    char buf[ACCT_FILE_MAX];
    int p = 0;
    for (int i = 0; i < g_users_n; i++) {
        if (!g_users[i].active) continue;
        app_str(buf, &p, "user=");
        app_str(buf, &p, g_users[i].name);
        app_str(buf, &p, " uid=");
        app_u32(buf, &p, g_users[i].uid);
        app_str(buf, &p, " gid=");
        app_u32(buf, &p, g_users[i].gid);
        app_str(buf, &p, " role=");
        app_u32(buf, &p, (uint32_t)g_users[i].role);
        app_str(buf, &p, " hash=");
        app_str(buf, &p, g_users[i].hash);
        app_str(buf, &p, "\n");
    }
    buf[p] = '\0';
    int wr = ext2_64_write_file(USERS_PATH, (const uint8_t *)buf, (uint32_t)p);
    return (wr == p) ? 0 : -1;
}
static int persist_groups(void)
{
    char buf[ACCT_FILE_MAX];
    int p = 0;
    for (int i = 0; i < g_groups_n; i++) {
        if (!g_groups[i].active) continue;
        app_str(buf, &p, "group=");
        app_str(buf, &p, g_groups[i].name);
        app_str(buf, &p, " gid=");
        app_u32(buf, &p, g_groups[i].gid);
        app_str(buf, &p, "\n");
    }
    buf[p] = '\0';
    int wr = ext2_64_write_file(GROUPS_PATH, (const uint8_t *)buf, (uint32_t)p);
    return (wr == p) ? 0 : -1;
}

static int ensure_default_group(void)
{
    for (int i = 0; i < g_groups_n; i++)
        if (a_streq(g_groups[i].name, DEFAULT_GROUP)) return i;
    if (g_groups_n >= ACCT_MAX_GROUPS) return -1;
    a_copy(g_groups[g_groups_n].name, DEFAULT_GROUP, ACCT_NAME_MAX);
    g_groups[g_groups_n].gid = DEFAULT_GID;
    g_groups[g_groups_n].active = 1;
    return g_groups_n++;
}
static int group_index(const char *name)
{
    for (int i = 0; i < g_groups_n; i++)
        if (g_groups[i].active && a_streq(g_groups[i].name, name)) return i;
    return -1;
}
static int user_index(const char *name)
{
    for (int i = 0; i < g_users_n; i++)
        if (g_users[i].active && a_streq(g_users[i].name, name)) return i;
    return -1;
}

int accounts64_init(void)
{
    if (g_acct_inited) return 0;
    g_acct_inited = 1;
    g_users_n = 0;
    g_groups_n = 0;
    load_groups();
    if (ensure_default_group() < 0) return -1;
    load_users();
    return 0;
}
int accounts64_user_count(void) { accounts64_init(); return g_users_n; }
/* M67 OPEN-08: 图形登录页只读枚举；越界或未激活返回 NULL。 */
const char *accounts64_name_at(int idx)
{
    accounts64_init();
    if (idx < 0 || idx >= g_users_n || !g_users[idx].active) return 0;
    return g_users[idx].name;
}
int accounts64_group_count(void) { accounts64_init(); return g_groups_n; }
/* 登录账户列表用：越界/未激活返回 -1。 */
int accounts64_role_at(int idx)
{
    accounts64_init();
    if (idx < 0 || idx >= g_users_n || !g_users[idx].active) return -1;
    return g_users[idx].role;
}

int accounts64_add_user(const char *name, const char *pass, const char *group)
{
    accounts64_init();
    if (!valid_name(name) || !pass || !pass[0] || a_strlen(pass) > 55) return -1;
    if (user_index(name) >= 0) return -2;
    if (g_users_n >= ACCT_MAX_USERS) return -5;
    int gi = group ? group_index(group) : group_index(DEFAULT_GROUP);
    if (gi < 0) return -4;

    char hash[ACCT_HASH_LEN + 1];
    if (hash_password(pass, hash) != 0) return -1;

    uint32_t uid = DEFAULT_GID + 1u;
    for (int i = 0; i < g_users_n; i++)
        if (g_users[i].uid >= uid) uid = g_users[i].uid + 1u;

    int slot = g_users_n;
    a_copy(g_users[slot].name, name, ACCT_NAME_MAX);
    g_users[slot].uid = uid;
    g_users[slot].gid = g_groups[gi].gid;
    g_users[slot].role = 1;
    a_copy(g_users[slot].hash, hash, ACCT_HASH_LEN + 1);
    g_users[slot].active = 1;
    g_users_n++;
    if (persist_users() != 0) {
        g_users_n--;
        g_users[slot].active = 0;
        return -3;
    }
    return 0;
}

int accounts64_del_user(const char *name)
{
    accounts64_init();
    int idx = user_index(name);
    if (idx < 0) return -1;
    acct_user_t save = g_users[idx];
    for (int i = idx; i + 1 < g_users_n; i++) g_users[i] = g_users[i + 1];
    g_users_n--;
    g_users[g_users_n].active = 0;
    if (persist_users() != 0) {
        for (int i = g_users_n; i > idx; i--) g_users[i] = g_users[i - 1];
        g_users[idx] = save;
        g_users_n++;
        return -2;
    }
    return 0;
}

int accounts64_add_group(const char *name)
{
    accounts64_init();
    if (!valid_name(name)) return -1;
    if (!a_streq(name, DEFAULT_GROUP) && group_index(name) >= 0) return -2;
    if (a_streq(name, DEFAULT_GROUP)) return 0;
    if (g_groups_n >= ACCT_MAX_GROUPS) return -5;
    uint32_t gid = DEFAULT_GID + 1u;
    for (int i = 0; i < g_groups_n; i++)
        if (g_groups[i].gid >= gid) gid = g_groups[i].gid + 1u;
    int slot = g_groups_n;
    a_copy(g_groups[slot].name, name, ACCT_NAME_MAX);
    g_groups[slot].gid = gid;
    g_groups[slot].active = 1;
    g_groups_n++;
    if (persist_groups() != 0) {
        g_groups_n--;
        g_groups[slot].active = 0;
        return -3;
    }
    return 0;
}

int accounts64_del_group(const char *name)
{
    accounts64_init();
    if (a_streq(name, DEFAULT_GROUP)) return -3;
    int idx = group_index(name);
    if (idx < 0) return -1;
    for (int i = 0; i < g_users_n; i++)
        if (g_users[i].active && g_users[i].gid == g_groups[idx].gid) return -2;

    acct_group_t save = g_groups[idx];
    for (int i = idx; i + 1 < g_groups_n; i++) g_groups[i] = g_groups[i + 1];
    g_groups_n--;
    g_groups[g_groups_n].active = 0;
    if (persist_groups() != 0) {
        for (int i = g_groups_n; i > idx; i--) g_groups[i] = g_groups[i - 1];
        g_groups[idx] = save;
        g_groups_n++;
        return -4;
    }
    return 0;
}

int accounts64_authenticate(const char *name, const char *pass)
{
    accounts64_init();
    int idx = user_index(name);
    if (idx < 0 || !pass || a_strlen(pass) > 55) return -1;
    char hash[ACCT_HASH_LEN + 1];
    if (hash_password(pass, hash) != 0) return -1;
    return a_streq(hash, g_users[idx].hash) ? g_users[idx].role : -1;
}
/* 修改本地附加账户密码：校验旧口令后替换 hash 并重写 /users.conf。
 * 返回 0 成功，-1 无此账户/参数非法，-2 旧口令错误，-3 新口令长度非法，-4 落盘失败。 */
int accounts64_change_password(const char *name, const char *old_pass,
                               const char *new_pass)
{
    accounts64_init();
    int idx = user_index(name);
    if (idx < 0 || !old_pass || !new_pass) return -1;
    if (accounts64_authenticate(name, old_pass) < 0) return -2;
    int nl = a_strlen(new_pass);
    if (nl < 6 || nl > 55) return -3;
    char nh[ACCT_HASH_LEN + 1];
    if (hash_password(new_pass, nh) != 0) return -3;
    char save[ACCT_HASH_LEN + 1];
    a_copy(save, g_users[idx].hash, sizeof(save));
    a_copy(g_users[idx].hash, nh, sizeof(g_users[idx].hash));
    if (persist_users() != 0) {
        a_copy(g_users[idx].hash, save, sizeof(g_users[idx].hash));
        return -4;
    }
    return 0;
}
int accounts64_uid_of(const char *name)
{
    accounts64_init();
    int idx = user_index(name);
    return idx >= 0 ? (int)g_users[idx].uid : -1;
}
int accounts64_gid_of(const char *name)
{
    accounts64_init();
    int idx = user_index(name);
    return idx >= 0 ? (int)g_users[idx].gid : -1;
}

static void acct_put_u32(uint32_t v)
{
    char buf[12]; int n = 0;
    if (v == 0) buf[n++] = '0';
    while (v && n < 11) { buf[n++] = (char)('0' + (v % 10)); v /= 10; }
    char out[12]; int o = 0;
    while (n > 0) out[o++] = buf[--n];
    out[o] = '\0';
    vga_puts(out);
}
static void acct_pad(const char *s, int width)
{
    int n = a_strlen(s);
    vga_puts(s);
    for (; n < width; n++) vga_puts(" ");
}

void accounts64_show_users(void)
{
    accounts64_init();
    vga_puts("USER            UID    GID    ROLE\n");
    for (int i = 0; i < g_users_n; i++) {
        if (!g_users[i].active) continue;
        acct_pad(g_users[i].name, 16);
        acct_put_u32(g_users[i].uid); vga_puts("      ");
        acct_put_u32(g_users[i].gid); vga_puts("      ");
        acct_put_u32((uint32_t)g_users[i].role); vga_puts("\n");
    }
}

void accounts64_show_groups(void)
{
    accounts64_init();
    vga_puts("GROUP           GID    MEMBERS\n");
    for (int i = 0; i < g_groups_n; i++) {
        if (!g_groups[i].active) continue;
        acct_pad(g_groups[i].name, 16);
        acct_put_u32(g_groups[i].gid); vga_puts("      ");
        int first = 1;
        for (int u = 0; u < g_users_n; u++) {
            if (!g_users[u].active || g_users[u].gid != g_groups[i].gid) continue;
            if (!first) vga_puts(",");
            vga_puts(g_users[u].name);
            first = 0;
        }
        vga_puts(first ? "(none)\n" : "\n");
    }
}
