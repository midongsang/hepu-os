/* ============================================================================
 * hs_apps.c 编进 32 位时的平台适配层
 *
 * 这里不“造一套 64 位后端”：能用 32 位现有实现的，直接转调；没有的，
 * 返回明确的“不可用”，并只打一行串口说明。
 *
 * 文件系统统一走 32 位 VFS（vfs_open/vfs_readdir/vfs_mkdir/...），
 * 不再另开 ext2 旁路；VFS 的路径、目录、写回和 S1 终端/file 工具同源。
 * ========================================================================== */
#include <stdint.h>
#include "vfs.h"
#include "sha.h"
#include "rtc.h"

extern void vga_puts(const char *s);
extern void serial_puts(uint16_t port, const char *s);
extern int  ide_ext2_fsck(void);
extern int  ide_ext2_sync(void);
extern void e1000_get_stats(uint32_t *tx_pkts, uint32_t *rx_pkts,
                            uint32_t *tx_bytes, uint32_t *rx_bytes, int *link);
extern int  reg64_count(void);
extern const char *reg64_key_at(int i);
extern const char *reg64_value_at(int i);

static void note_once(const char *s)
{
    static int n;
    if (n++ == 0) {
        serial_puts(0x3F8, "[APP32] ");
        serial_puts(0x3F8, s);
        serial_puts(0x3F8, "\n");
    }
}

/* ---- ext2_64 接口 → 32 位 VFS ------------------------------------------- */

int ext2_64_read_file_offset(const char *path, uint8_t *buf, uint32_t max, uint32_t off)
{
    if (!path || !buf) return -1;
    int fd = vfs_open(path, VFS_O_RDONLY);
    if (fd < 0) return -1;
    if (vfs_lseek(fd, (int32_t)off, 0) < 0) {
        /* 某些后端不实现 lseek：退化为整文件读后再截取。 */
        uint32_t total = (uint32_t)vfs_fsize(fd);
        if (off >= total) { vfs_close(fd); return 0; }
        int n = vfs_read_kernel(fd, buf, max);
        vfs_close(fd);
        (void)n;
        return (int)(total - off);
    }
    int n = vfs_read_kernel(fd, buf, max);
    vfs_close(fd);
    return n;
}

int ext2_64_write_file(const char *path, const uint8_t *data, uint32_t size)
{
    if (!path || (!data && size)) return -1;
    int fd = vfs_open(path, VFS_O_WRONLY | VFS_O_CREAT | VFS_O_TRUNC);
    if (fd < 0) return -1;
    int n = size ? vfs_write_kernel(fd, data, size) : 0;
    vfs_close(fd);
    ide_ext2_sync();
    return (n == (int)size) ? 0 : -1;
}

int ext2_64_create_file(const char *path)
{
    int fd = vfs_open(path, VFS_O_WRONLY | VFS_O_CREAT);
    if (fd < 0) return -1;
    vfs_close(fd);
    ide_ext2_sync();
    return 0;
}

int ext2_64_stat(const char *path, uint32_t *size, uint8_t *isdir)
{
    vfs_stat_t st;
    if (!path || vfs_stat(path, &st) != 0) return -1;
    if (size) *size = st.size;
    if (isdir) *isdir = (st.type == VFS_DIRECTORY) ? 1 : 0;
    return 0;
}

int ext2_64_list_dir_entries_ex(const char *path, char names[][256], uint8_t *types,
                                uint32_t *sizes, int max_entries)
{
    if (!path || !names || !types || max_entries <= 0) return -1;

    /* VFS 目录项结构约 200B；固定 32 项，避免内核栈上再放大数组。 */
    static vfs_dirent_t ents[64];
    int max = max_entries < 64 ? max_entries : 64;
    int n = vfs_readdir(path, ents, max);
    if (n < 0) return -1;

    for (int i = 0; i < n; i++) {
        int j = 0;
        while (ents[i].name[j] && j < 255) { names[i][j] = ents[i].name[j]; j++; }
        names[i][j] = 0;
        types[i] = (ents[i].type == VFS_DIRECTORY) ? 1 : 0;
        if (sizes) sizes[i] = types[i] ? 0 : ents[i].size;
    }
    return n;
}

int ext2_64_list_dir_entries(const char *path, char names[][256], uint8_t *types,
                             int max_entries)
{
    return ext2_64_list_dir_entries_ex(path, names, types, 0, max_entries);
}

int ext2_64_delete_file(const char *path)
{
    int rc = vfs_unlink(path);
    if (rc == 0) ide_ext2_sync();
    return rc == 0 ? 0 : -1;
}

int ext2_64_delete_dir(const char *path)
{
    int rc = vfs_rmdir(path);
    if (rc == 0) ide_ext2_sync();
    return rc == 0 ? 0 : -1;
}

int ext2_64_delete_tree(const char *path)
{
    vfs_stat_t st;
    if (!path || vfs_stat(path, &st) != 0) return -1;
    if (st.type != VFS_DIRECTORY) return ext2_64_delete_file(path);

    static vfs_dirent_t ents[24];
    int n = vfs_readdir(path, ents, 24);
    if (n < 0) return -1;
    for (int i = 0; i < n; i++) {
        const char *nm = ents[i].name;
        if (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0))) continue;
        char child[256];
        int k = 0;
        while (path[k] && k < 240) { child[k] = path[k]; k++; }
        if (k > 0 && child[k - 1] != '/') child[k++] = '/';
        int q = 0;
        while (nm[q] && k < 255) child[k++] = nm[q++];
        child[k] = 0;
        if (ents[i].type == VFS_DIRECTORY) {
            if (ext2_64_delete_tree(child) != 0) return -1;
        } else {
            if (vfs_unlink(child) != 0) return -1;
        }
    }
    int rc = vfs_rmdir(path);
    if (rc == 0) ide_ext2_sync();
    return rc == 0 ? 0 : -1;
}

int ext2_64_mkdir(const char *path)
{
    int rc = vfs_mkdir(path);
    if (rc == 0) ide_ext2_sync();
    return rc == 0 ? 0 : -1;
}

int ext2_64_rename(const char *oldp, const char *newp)
{
    int rc = vfs_rename(oldp, newp);
    if (rc == 0) ide_ext2_sync();
    return rc == 0 ? 0 : -1;
}

/* ---- RTC / 网络 / 注册表 / 磁盘 ------------------------------------------ */

typedef struct {
    uint8_t second, minute, hour, day, month;
    uint16_t year;
    uint8_t weekday;
} hs_rtc_time32_t;

void rtc64_get_time(hs_rtc_time32_t *t)
{
    int h = 0, m = 0, s = 0, d = 0, mo = 0, y = 0;
    if (!t) return;
    rtc_get_time(&h, &m, &s, &d, &mo, &y);
    t->second = (uint8_t)s;
    t->minute = (uint8_t)m;
    t->hour   = (uint8_t)h;
    t->day    = (uint8_t)d;
    t->month  = (uint8_t)mo;
    t->year   = (uint16_t)y;
    t->weekday = 0;
}

void e1000_get_net_stats(uint64_t *tx, uint64_t *rx,
                         uint32_t *txr, uint32_t *rxr)
{
    uint32_t tpack = 0, rpack = 0, tbytes = 0, rbytes = 0;
    int link = 0;
    e1000_get_stats(&tpack, &rpack, &tbytes, &rbytes, &link);
    if (tx) *tx = tbytes;
    if (rx) *rx = rbytes;
    if (txr) *txr = 0;   /* 32 位 e1000 只给累计字节，速率由 UI 两次采样算 */
    if (rxr) *rxr = 0;
}

void reg64_list(void)
{
    int n = reg64_count();
    vga_puts("(registry 32-bit)\n");
    for (int i = 0; i < n; i++) {
        const char *k = reg64_key_at(i);
        const char *v = reg64_value_at(i);
        if (!k) continue;
        vga_puts("  ");
        vga_puts(k);
        vga_puts(" = ");
        vga_puts(v ? v : "");
        vga_puts("\n");
    }
}

int disk64_fsck(void)
{
    return ide_ext2_fsck();
}

int file_assoc_count(void)
{
    return 0;   /* 32 位没有 64 位的文件关联表，Settings 显示 0 项 */
}

int usb64_dev_info(int idx, uint8_t *port, uint16_t *vid, uint16_t *pid, char *kind)
{
    (void)idx; (void)port; (void)vid; (void)pid;
    if (kind) kind[0] = 0;
    return -1;  /* 32 位没有 USB 主机栈 */
}

/* ---- SHA-256：接内核共享 crypto/sha.c ----------------------------------- */

int auth64_sha256_ctx_size(void) { return (int)sizeof(sha256_ctx_t); }
void auth64_sha256_init(void *ctx) { sha256_init((sha256_ctx_t *)ctx); }
void auth64_sha256_update(void *ctx, const uint8_t *data, uint32_t len)
{
    sha256_update((sha256_ctx_t *)ctx, data, len);
}
void auth64_sha256_final(void *ctx, uint8_t out[32])
{
    sha256_final((sha256_ctx_t *)ctx, out);
}

/* ---- 串口 / shell 兼容 --------------------------------------------------- */

void serial_puts_raw(const char *s)
{
    if (s) serial_puts(0x3F8, s);
}

/* 32 位 shell 没有“命令表查询”接口；这里只做转发门禁：
 * 非空命令交给 shell_execute，未识别命令由 shell 自己打印 unknown。 */
int shell_has_command(const char *name)
{
    return (name && name[0]) ? 1 : 0;
}

/* 32 位 shell 的输出仍走 vga_puts；这里保存钩子但不改全局控制台。 */
static void (*g_shell_out32)(const char *);
void shell_set_output(void (*fn)(const char *))
{
    g_shell_out32 = fn;
    note_once("shell_set_output: 32-bit console hook recorded (not wired)");
}

int shell_get_command_names(char names[][16], int max)
{
    (void)names; (void)max;
    return 0;
}

