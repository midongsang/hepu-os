/* ============================================================================
 * 赫普OS 32 位最小注册表
 *
 * 64 位 registry64.c 的键值表 + /system.conf 持久化；32 位此前只有
 * reg64_get_int 退化桩，导致 l10n64、hs_ime 没有真实的 sys.lang / sys.ime_*
 * 读写。这里补一张小表，持久化到 ext2 根目录的 ime.conf。
 *
 * 只服务桌面/输入法需要的少数键，不做通用配置系统；写入失败不影响内存态，
 * 串口打一行说明，避免把"没写成"伪装成成功。
 * ========================================================================== */
#include <stdint.h>
#include <string.h>

#define REG32_MAX 24
#define REG32_KEY 32
#define REG32_VAL 48

typedef struct {
    char key[REG32_KEY];
    char val[REG32_VAL];
    int used;
} reg32_ent_t;

static reg32_ent_t g_reg[REG32_MAX];
static int g_reg_n;
static int g_reg_loaded;
static int g_reg_dirty;

extern void serial_puts(uint16_t port, const char *s);
extern int ide_ext2_read_file(const char *dir, const char *name, char *buf, int max);
extern int ide_ext2_writefile(const char *name, const char *data);

static void reg32_copy(char *dst, const char *src, int cap)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static int reg32_find(const char *key)
{
    if (!key) return -1;
    for (int i = 0; i < g_reg_n; i++) {
        if (g_reg[i].used && strcmp(g_reg[i].key, key) == 0) return i;
    }
    return -1;
}

/* 格式: 每行 key=value，空行/无 '=' 的行跳过。 */
static void reg32_load(void)
{
    char buf[768];
    extern int ide_ext2_mount(void);
    if (g_reg_loaded) return;
    /* 首启时 hpdesk_init 可能早于根分区挂载；此前先置 loaded=1 再读，
     * 读失败就永远不再重试，sys.lang/ime_mode 被当成不存在，第一次保存
     * 还会把旧键整表覆盖掉。先确保 ext2 已挂载，挂载失败不锁存。 */
    if (ide_ext2_mount() != 0) return;
    g_reg_loaded = 1;
    int n = ide_ext2_read_file("/", "ime.conf", buf, (int)sizeof(buf) - 1);
    if (n <= 0) return;
    buf[n] = 0;
    char *p = buf;
    while (*p && g_reg_n < REG32_MAX) {
        char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        char *end = p;
        while (*p == '\n' || *p == '\r') *p++ = 0;
        *end = 0;
        char *eq = line;
        while (*eq && *eq != '=') eq++;
        if (!*eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        while (*v == ' ' || *v == '\t') v++;
        if (!*k) continue;
        int i = reg32_find(k);
        if (i < 0) {
            i = g_reg_n++;
            g_reg[i].used = 1;
            reg32_copy(g_reg[i].key, k, REG32_KEY);
        }
        reg32_copy(g_reg[i].val, v, REG32_VAL);
    }
    serial_puts(0x3F8, "[REG32] loaded ime.conf n=");
    {
        char nb[12]; int v = g_reg_n, q = 0, t[12];
        if (!v) t[q++] = '0';
        while (v) { t[q++] = (char)('0' + v % 10); v /= 10; }
        int j = 0; while (q) nb[j++] = t[--q]; nb[j] = 0;
        serial_puts(0x3F8, nb);
        serial_puts(0x3F8, "\n");
    }
}

const char *reg64_get(const char *key, const char *def)
{
    reg32_load();
    int i = reg32_find(key);
    return (i >= 0) ? g_reg[i].val : def;
}

int reg64_get_int(const char *key, int def)
{
    const char *v = reg64_get(key, 0);
    if (!v || !*v) return def;
    int neg = 0, out = 0;
    if (*v == '-') { neg = 1; v++; }
    while (*v >= '0' && *v <= '9') out = out * 10 + (*v++ - '0');
    return neg ? -out : out;
}

int reg64_set(const char *key, const char *value)
{
    reg32_load();
    if (!key || !value) return -1;
    int i = reg32_find(key);
    if (i < 0) {
        if (g_reg_n >= REG32_MAX) return -1;
        i = g_reg_n++;
        g_reg[i].used = 1;
        reg32_copy(g_reg[i].key, key, REG32_KEY);
    }
    reg32_copy(g_reg[i].val, value, REG32_VAL);
    g_reg_dirty = 1;
    return 0;
}

int reg64_save(void)
{
    reg32_load();
    if (!g_reg_dirty) return 0;
    char buf[768];
    int n = 0;
    for (int i = 0; i < g_reg_n; i++) {
        if (!g_reg[i].used) continue;
        const char *k = g_reg[i].key, *v = g_reg[i].val;
        while (*k && n < (int)sizeof(buf) - 2) buf[n++] = *k++;
        if (n < (int)sizeof(buf) - 2) buf[n++] = '=';
        while (*v && n < (int)sizeof(buf) - 2) buf[n++] = *v++;
        if (n < (int)sizeof(buf) - 2) buf[n++] = '\n';
    }
    buf[n] = 0;
    int rc = ide_ext2_writefile("ime.conf", buf);
    if (rc < 0) serial_puts(0x3F8, "[REG32] save ime.conf FAILED\n");
    /* ide_ext2_writefile 成功时返回写入字节数，不是 0；此前按 0 判成功，
     * 导致每次 Settings 写入都报 FAILED，ime.conf 永远不更新。 */
    if (rc >= 0) g_reg_dirty = 0;
    return rc >= 0 ? 0 : -1;
}

int reg64_count(void)
{
    reg32_load();
    return g_reg_n;
}

const char *reg64_key_at(int i)
{
    reg32_load();
    return (i >= 0 && i < g_reg_n && g_reg[i].used) ? g_reg[i].key : 0;
}

const char *reg64_value_at(int i)
{
    reg32_load();
    return (i >= 0 && i < g_reg_n && g_reg[i].used) ? g_reg[i].val : 0;
}
