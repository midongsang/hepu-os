/* ============================================================================
 * 赫普OS 64 位 - 系统管理命令（第二阶段补齐，与 32 位 shell_cmd_admin.c 对齐）
 *
 * 覆盖命令:
 *   chmod <octal-mode> <path>     数字八进制权限位（不支持符号模式）
 *   chown <uid[:gid]> <path>      属主/属组（inode i_uid/i_gid 落盘）
 *   chgrp <gid> <path>            属组
 *   mount [dev mp] / umount <mp>  最小运行时挂载表（边界同 32 位）
 *   fsck [--check-only|--fix]     复用 ext2_fsck_run 一致性检查
 *   mkfs <dev>                    显式拒绝：内核内无格式化能力
 *   useradd / userdel             显式拒绝：单属主账号模型
 *
 * 64 位边界（如实标注）:
 *   - VFS 节点是 lookup 时的临时快照，属性以磁盘 inode 为准；chmod/chown
 *     直接改写 ext2 inode 并写回存储。
 *   - 64 位 shell 当前无角色/uid 门禁（与现有 fs 命令一致），未做 EACCES
 *     属主校验。
 *   - 忙碌判定（已打开 fd）本轮在 64 位未接 fs_sys fd 表，延期；非空目录
 *     判定经目录枚举完成。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "shell_admin.h"
#include "ext2.h"

/* ext2.h 会带入 32 位 VFS 的 struct vfs_file_ops/vfs_node，不能和 vfs64.h
 * 同时包含；这里只声明用到的两个 64 位 VFS 入口。 */
extern int vfs64_mount_ext2(const char *prefix);
extern int vfs64_mount_ext2_slot(const char *prefix, int slot);
extern int syscall64_fd_path_busy(const char *path);
extern int ext2_64_slot_valid(int slot);
extern int ext2_64_slot_alias_exists(int slot);
extern int ext2_64_mkfs(uint32_t part_lba, uint32_t part_sectors, const char *label);
extern int ext2_64_mount_slot(int slot, uint32_t part_offset);
extern int vfs64_umount(const char *prefix);

extern void vga_puts(const char *s);
extern void vga_printf(const char *fmt, ...);

extern int      ext2_64_is_mounted(void);
extern int      ext2_64_stat_ino(const char *path, uint32_t *size,
                                  uint8_t *isdir, uint32_t *ino);
extern int      ext2_64_list_dir_entries_ex(const char *path,
                                            char names[][256], uint8_t *types,
                                            uint32_t *sizes, int max_entries);
extern int      ext2_64_get_superblock(void **sb, void **gdt);
extern int      ext2_fsck_run(void *superblock_ptr, void *gdt_ptr);
extern int      ext2_64_recount_free(void);
extern int      ext2_64_repair_inode_dirs(void);
extern int      partition64_scan(void *parts);

/* ---------------------------------------------------------------------------
 * 小工具
 * ------------------------------------------------------------------------- */

static int admin_tok(char *args, const char *argv[], int max)
{
    int argc = 0;
    char *q = args ? args : (char *)"";
    while (*q && argc < max) {
        while (*q == ' ' || *q == '\t') q++;
        if (!*q) break;
        argv[argc++] = q;
        while (*q && *q != ' ' && *q != '\t') q++;
        if (*q) { *q = 0; q++; }
    }
    return argc;
}

static void admin_put_octal(uint32_t v)
{
    char buf[8];
    int n = 0;
    if (v == 0) { vga_puts("0"); return; }
    while (v && n < 7) { buf[n++] = (char)('0' + (v & 7)); v >>= 3; }
    while (n > 0) {
        char c[2] = { buf[--n], 0 };
        vga_puts(c);
    }
}

static int admin_dec(const char *s, uint32_t *out)
{
    if (!s || !*s) return -1;
    uint32_t v = 0;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; if (!*s) return -1; }
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (uint32_t)(*s - '0');
    }
    if (neg) { *out = (uint32_t)-1; return 0; }
    *out = v;
    return 0;
}

/* ---------------------------------------------------------------------------
 * 纯解析辅助（与 32 位同语义，KUnit 可分别覆盖）
 * ------------------------------------------------------------------------- */

int admin_parse_mode(const char *s, uint32_t *out_mode)
{
    if (!s || !out_mode) return 0;
    if (s[0] == '0' && s[1] == '\0') { *out_mode = 0; return 1; }
    const char *p = s;
    if (*p == '0') p++;
    if (!*p) return 0;
    uint32_t v = 0;
    int digits = 0;
    while (*p) {
        if (*p < '0' || *p > '7') return 0;
        v = v * 8 + (uint32_t)(*p - '0');
        digits++;
        if (digits > 4 || v > 07777) return 0;
        p++;
    }
    *out_mode = v;
    return 1;
}

int admin_parse_owner(const char *spec,
                      uint32_t *uid, int *has_uid,
                      uint32_t *gid, int *has_gid)
{
    if (!spec || !*spec) return -1;
    const char *colon = strchr(spec, ':');
    char left[32], right[32];
    int ll = 0;

    if (!colon) {
        if (strlen(spec) >= sizeof(left)) return -1;
        strcpy(left, spec);
        right[0] = 0;
    } else {
        ll = (int)(colon - spec);
        if (ll >= (int)sizeof(left)) return -1;
        memcpy(left, spec, ll); left[ll] = 0;
        const char *r = colon + 1;
        if (strlen(r) >= sizeof(right)) return -1;
        strcpy(right, r);
    }

    *has_uid = 0; *has_gid = 0;
    *uid = 0; *gid = 0;
    if (left[0]) {
        if (admin_dec(left, uid) != 0) return -1;
        *has_uid = 1;
    }
    if (right[0]) {
        if (admin_dec(right, gid) != 0) return -1;
        *has_gid = 1;
    }
    return 0;
}

int admin_fsck_parse(const char *args, int *fix_mode)
{
    if (!fix_mode) return -1;
    *fix_mode = 0;
    if (!args || !*args) return 0;
    if (strcmp(args, "--fix") == 0 || strcmp(args, "-f") == 0) {
        *fix_mode = 1; return 0;
    }
    if (strcmp(args, "--check-only") == 0 || strcmp(args, "-c") == 0) {
        *fix_mode = 0; return 0;
    }
    return -1;
}

/* ---------------------------------------------------------------------------
 * 挂载表
 * ------------------------------------------------------------------------- */

#define ADMIN_MAX_MOUNTS 8

typedef struct {
    char dev[32];
    char mp[128];
    int  boot;
} admin_mount_t;

static admin_mount_t admin_mnts[ADMIN_MAX_MOUNTS];
static int admin_mnts_ready = 0;

static void admin_mounts_init(void)
{
    if (admin_mnts_ready) return;
    admin_mnts_ready = 1;
    strncpy(admin_mnts[0].dev, ext2_64_is_mounted() ? "hd0p1" : "none",
            sizeof(admin_mnts[0].dev) - 1);
    strncpy(admin_mnts[0].mp, "/", sizeof(admin_mnts[0].mp) - 1);
    admin_mnts[0].boot = 1;
}

typedef struct {
    int      present;
    uint8_t  type;
    uint32_t lba_start;
    uint32_t sectors;
    int      fs_ext2;
} admin_part_t;

static int admin_dev_slot(const char *dev, int *slot)
{
    if (!slot) return 0;
    *slot = 0;
    if (!dev || !*dev) return 0;

    if (strcmp(dev, "hd0") == 0 || strcmp(dev, "ide0") == 0 ||
        strcmp(dev, "root") == 0 || strcmp(dev, "data") == 0) {
        if (ext2_64_is_mounted()) { *slot = 0; return 1; }
        return 0;
    }

    const char *num = 0;
    if (strncmp(dev, "hd0p", 4) == 0) num = dev + 4;
    else if (strncmp(dev, "ide0p", 5) == 0) num = dev + 5;
    else if (strncmp(dev, "partition", 9) == 0) num = dev + 9;
    else if (dev[0] == 'p' && dev[1]) num = dev + 1;
    else if (dev[0] >= '0' && dev[0] <= '9') num = dev;

    int want = -1;
    if (num) {
        want = 0;
        for (const char *p = num; *p; p++) {
            if (*p < '0' || *p > '9') { want = -1; break; }
            want = want * 10 + (*p - '0');
        }
    }
    if (want <= 0) return 0;

    admin_part_t parts[4];
    for (int i = 0; i < 4; i++) { parts[i].present = 0; parts[i].fs_ext2 = 0; }
    if (partition64_scan(parts) == 0) {
        /* hd0pN 按“第 N 个数据分区”编号，跳过 UEFI 保护性 0xEE/ESP 0xEF，
         * 否则保护性 MBR 下 hd0p2 会落到根分区、hd0p3 落到 /cfg。 */
        int data_idx = 0;
        for (int i = 0; i < 4; i++) {
            if (!parts[i].present) continue;
            if (parts[i].type == 0xEE || parts[i].type == 0xEF ||
                parts[i].type == 0x00) continue;
            data_idx++;
            if (data_idx == want) {
                *slot = i;
                return 1;
            }
        }
    }
    if (ext2_64_is_mounted() && want == 1) { *slot = 0; return 1; }
    return 0;
}

static int admin_mnt_find_dev(const char *dev)
{
    for (int i = 0; i < ADMIN_MAX_MOUNTS; i++) {
        if (admin_mnts[i].mp[0] && strcmp(admin_mnts[i].dev, dev) == 0) return i;
    }
    return -1;
}

static int admin_mnt_find_mp(const char *mp)
{
    for (int i = 0; i < ADMIN_MAX_MOUNTS; i++) {
        if (admin_mnts[i].mp[0] && strcmp(admin_mnts[i].mp, mp) == 0) return i;
    }
    return -1;
}

static int admin_dir_empty(const char *path)
{
    char names[2][256];
    uint8_t types[2];
    uint32_t sizes[2];
    int n = ext2_64_list_dir_entries_ex(path, names, types, sizes, 2);
    return n <= 0;
}

void admin_mount_list(void)
{
    admin_mounts_init();
    vga_puts(" DEVICE       MOUNTPOINT  SOURCE\n");
    for (int i = 0; i < ADMIN_MAX_MOUNTS; i++) {
        if (!admin_mnts[i].mp[0]) continue;
        vga_puts("  ");
        vga_puts(admin_mnts[i].dev);
        vga_puts("  ");
        vga_puts(admin_mnts[i].mp);
        vga_puts(admin_mnts[i].boot ? "  boot\n" : "  runtime\n");
    }
}

int admin_mount_add(const char *dev, const char *mp, int *rc)
{
    admin_mounts_init();
    if (rc) *rc = 0;
    if (!dev || !*dev || !mp || !*mp) { if (rc) *rc = -2; return -1; }

    int slot = 0;
    if (!admin_dev_slot(dev, &slot)) {
        if (rc) *rc = -2;
        vga_printf(" mount: unknown device '%s'\n", dev);
        return -1;
    }
    if (admin_mnt_find_dev(dev) >= 0) {
        if (rc) *rc = -17;
        vga_printf(" mount: device '%s' already mounted\n", dev);
        return -1;
    }
    if (admin_mnt_find_mp(mp) >= 0) {
        if (rc) *rc = -17;
        vga_printf(" mount: '%s' is already a mountpoint\n", mp);
        return -1;
    }

    uint32_t sz = 0; uint8_t isdir = 0; uint32_t ino = 0;
    if (ext2_64_stat_ino(mp, &sz, &isdir, &ino) != 0) {
        if (rc) *rc = -2;
        vga_printf(" mount: mount point '%s' does not exist\n", mp);
        return -1;
    }
    if (!isdir) {
        if (rc) *rc = -20;
        vga_printf(" mount: '%s' is not a directory\n", mp);
        return -1;
    }
    if (!admin_dir_empty(mp)) {
        if (rc) *rc = -39;
        vga_printf(" mount: '%s' is not empty\n", mp);
        return -1;
    }

    /* 槽位 0 是启动根 ext2；P2/P3/P4 分别用槽 1/2/3。
     * 路径前缀由 ext2_64_bind_mount 绑定，VFS 以完整路径交给 ext2 后端。 */
    int mr = (slot == 0) ? vfs64_mount_ext2(mp)
                         : vfs64_mount_ext2_slot(mp, slot);
    if (mr != 0) {
        if (rc) *rc = -16;
        vga_printf(" mount: VFS alias mount failed for '%s'\n", mp);
        return -1;
    }

    int mslot = -1;
    for (int i = 0; i < ADMIN_MAX_MOUNTS; i++) {
        if (!admin_mnts[i].mp[0]) { mslot = i; break; }
    }
    if (mslot < 0) {
        vfs64_umount(mp);
        if (rc) *rc = -12;
        return -1;
    }
    strncpy(admin_mnts[mslot].dev, dev, sizeof(admin_mnts[mslot].dev) - 1);
    strncpy(admin_mnts[mslot].mp, mp, sizeof(admin_mnts[mslot].mp) - 1);
    admin_mnts[mslot].boot = 0;
    return 0;
}

int admin_mount_remove(const char *mp, int *rc)
{
    admin_mounts_init();
    if (rc) *rc = 0;
    if (!mp || !*mp) { if (rc) *rc = -22; return -1; }

    int i = admin_mnt_find_mp(mp);
    if (i < 0) {
        if (rc) *rc = -2;
        vga_printf(" umount: '%s' is not mounted\n", mp);
        return -1;
    }
    if (admin_mnts[i].boot) {
        if (rc) *rc = -16;
        vga_printf(" umount: '%s' is the boot root mount, busy\n", mp);
        return -1;
    }

    if (syscall64_fd_path_busy(mp)) {
        if (rc) *rc = -16;
        vga_printf(" umount: '%s' busy (open file under mountpoint)\n", mp);
        return -1;
    }

    int vr = vfs64_umount(mp);
    if (vr == -16) {
        if (rc) *rc = -16;
        vga_printf(" umount: '%s' is a built-in mount, busy\n", mp);
        return -1;
    }
    if (vr != 0 && vr != -1) {
        if (rc) *rc = -2;
        vga_printf(" umount: VFS alias '%s' failed\n", mp);
        return -1;
    }
    /* vr == -1：别名已被 syscall umount 摘掉，管理表仍留着；这里清掉，
     * 避免 shell `mount` 列表继续报告一个已不存在的挂载。 */

    admin_mnts[i].mp[0] = 0;
    admin_mnts[i].dev[0] = 0;
    admin_mnts[i].boot = 0;
    return 0;
}

/* ---------------------------------------------------------------------------
 * inode 属性落盘
 * ------------------------------------------------------------------------- */

static int admin_persist(uint32_t ino,
                         int set_mode, uint32_t mode,
                         int set_uid, uint32_t uid,
                         int set_gid, uint32_t gid)
{
    if (!ext2_64_is_mounted() || ino == 0) return -1;
    ext2_inode_t in;
    if (ext2_read_inode(ino, &in) != 0) {
        vga_puts(" warning: disk inode unavailable, change not persisted\n");
        return -1;
    }
    if (set_mode) in.i_mode = (uint16_t)((in.i_mode & 0xF000) | (mode & 07777));
    if (set_uid)  in.i_uid  = (uint16_t)uid;
    if (set_gid)  in.i_gid  = (uint16_t)gid;
    if (ext2_write_inode(ino, &in) != 0) {
        vga_puts(" warning: inode write-back failed\n");
        return -1;
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * 命令实现
 * ------------------------------------------------------------------------- */

static void cmd_admin_chmod(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc < 2) {
        vga_puts(" usage: chmod <octal-mode> <file>   (e.g. chmod 755 /a.txt)\n");
        return;
    }
    uint32_t mode;
    if (!admin_parse_mode(argv[0], &mode)) {
        vga_printf(" chmod: invalid mode '%s' (octal digits 0-7, max 07777)\n", argv[0]);
        return;
    }
    const char *path = argv[1];
    uint32_t sz = 0; uint8_t isdir = 0; uint32_t ino = 0;
    if (ext2_64_stat_ino(path, &sz, &isdir, &ino) != 0) {
        vga_printf(" chmod: cannot access '%s': No such file or directory\n", path);
        return;
    }
    if (admin_persist(ino, 1, mode, 0, 0, 0, 0) != 0) return;
    vga_puts(" chmod: '"); vga_puts(path); vga_puts("' mode ");
    admin_put_octal(mode); vga_puts("\n");
}

static void cmd_admin_chown(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc < 2) {
        vga_puts(" usage: chown <uid[:gid]> <file>\n");
        return;
    }
    uint32_t uid, gid; int has_uid, has_gid;
    if (admin_parse_owner(argv[0], &uid, &has_uid, &gid, &has_gid) != 0) {
        vga_printf(" chown: invalid owner spec '%s' (decimal uid[:gid])\n", argv[0]);
        return;
    }
    const char *path = argv[1];
    uint32_t sz = 0; uint8_t isdir = 0; uint32_t ino = 0;
    if (ext2_64_stat_ino(path, &sz, &isdir, &ino) != 0) {
        vga_printf(" chown: cannot access '%s': No such file or directory\n", path);
        return;
    }
    if (admin_persist(ino, 0, 0, has_uid, uid, has_gid, gid) != 0) return;
    vga_puts(" chown: '"); vga_puts(path); vga_puts("' updated\n");
}

static void cmd_admin_chgrp(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc < 2) {
        vga_puts(" usage: chgrp <gid> <file>\n");
        return;
    }
    uint32_t gid;
    if (admin_dec(argv[0], &gid) != 0) {
        vga_printf(" chgrp: invalid gid '%s' (decimal)\n", argv[0]);
        return;
    }
    const char *path = argv[1];
    uint32_t sz = 0; uint8_t isdir = 0; uint32_t ino = 0;
    if (ext2_64_stat_ino(path, &sz, &isdir, &ino) != 0) {
        vga_printf(" chgrp: cannot access '%s': No such file or directory\n", path);
        return;
    }
    if (admin_persist(ino, 0, 0, 0, 0, 1, gid) != 0) return;
    vga_puts(" chgrp: '"); vga_puts(path); vga_puts("' group updated\n");
}

static void cmd_admin_mount(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc == 0) { admin_mount_list(); return; }
    if (argc < 2) {
        vga_puts(" usage: mount | mount <device> <directory>\n");
        return;
    }
    int rc = 0;
    if (admin_mount_add(argv[0], argv[1], &rc) == 0) {
        vga_printf(" mount: '%s' -> '%s' OK\n", argv[0], argv[1]);
    }
}

static void cmd_admin_umount(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc < 1) {
        vga_puts(" usage: umount <directory>\n");
        return;
    }
    int rc = 0;
    if (admin_mount_remove(argv[0], &rc) == 0) {
        vga_printf(" umount: '%s' OK\n", argv[0]);
    }
}

static void cmd_admin_fsck(char *args)
{
    int fix = 0;
    if (admin_fsck_parse(args, &fix) != 0) {
        vga_puts(" usage: fsck [--check-only|-c] | [--fix|-f]\n");
        return;
    }
    if (!ext2_64_is_mounted()) {
        vga_puts(" fsck: no ext2 disk available (skipped)\n");
        return;
    }
    void *sb = 0, *gdt = 0;
    if (ext2_64_get_superblock(&sb, &gdt) != 0 || !sb) {
        vga_puts(" fsck: cannot access superblock\n");
        return;
    }
    int fix_rc = 0;
    if (fix) {
        /* 只做安全修复：按位图重算超级块 free 计数。inode/目录损坏
         * 不在自动修复范围，仍由下面的只读检查报 ISSUES。 */
        fix_rc = ext2_64_recount_free();
        if (fix_rc == 1) {
            vga_puts(" [FSCK-FIX] corrected superblock free counts (synced)\n");
        } else if (fix_rc == 0) {
            vga_puts(" [FSCK-FIX] free counts already consistent\n");
        } else {
            vga_puts(" [FSCK-FIX] skipped - free-count repair unsupported or I/O failed\n");
        }
        int repair_rc = ext2_64_repair_inode_dirs();
        if (repair_rc > 0) {
            vga_printf(" [FSCK-FIX] repaired directory/inode entries=%d\n", repair_rc);
        } else if (repair_rc == 0) {
            vga_puts(" [FSCK-FIX] directory/inode entries already consistent\n");
        } else {
            vga_puts(" [FSCK-FIX] skipped - directory/inode repair unsupported\n");
        }
    }
    int rc = ext2_fsck_run(sb, gdt);
    vga_puts(" [FSCK] RESULT: ");
    if (rc == 0)     vga_puts("CLEAN\n");
    else if (rc > 0) vga_puts("ISSUES\n");
    else             vga_puts("ERROR\n");
    if (fix && rc > 0)
        vga_puts(" [FSCK-FIX] remaining issues need manual repair (not auto-fixed)\n");
}

static void cmd_admin_mkfs(char *args)
{
    const char *argv[3];
    int argc = admin_tok(args, argv, 3);
    if (argc == 0) {
        vga_puts(" usage: mkfs <device>   (P4/non-boot only; P2/P3 are system /cfg /data)\n");
        return;
    }
    if (argc != 1) {
        vga_puts(" mkfs: exactly one device argument required\n");
        return;
    }

    int slot = 0;
    if (!admin_dev_slot(argv[0], &slot)) {
        vga_printf(" mkfs: unknown device '%s'\n", argv[0]);
        return;
    }
    if (slot == 0) {
        vga_puts(" mkfs: refused - boot/system partition (P1) is always mounted\n");
        return;
    }
    if (slot == 1 || slot == 2) {
        vga_printf(" mkfs: refused - %s is the system %s partition\n",
                   argv[0], slot == 1 ? "/cfg" : "/data");
        return;
    }
    if (ext2_64_slot_alias_exists(slot)) {
        vga_printf(" mkfs: refused - '%s' is mounted\n", argv[0]);
        return;
    }

    admin_part_t parts[4];
    for (int i = 0; i < 4; i++) { parts[i].present = 0; parts[i].fs_ext2 = 0; }
    if (partition64_scan(parts) != 0 || !parts[slot].present ||
        parts[slot].type != 0x83 || parts[slot].sectors < 4096) {
        vga_printf(" mkfs: no usable ext2 partition at '%s'\n", argv[0]);
        return;
    }

    uint32_t lba = parts[slot].lba_start;
    uint32_t secs = parts[slot].sectors;
    const char *label = "HEPU_P4";
    if (ext2_64_mkfs(lba, secs, label) != 0) {
        vga_printf(" mkfs: format failed for '%s' (lba=%u secs=%u)\n",
                   argv[0], lba, secs);
        return;
    }
    if (ext2_64_mount_slot(slot, lba) != 0) {
        vga_printf(" mkfs: formatted but re-read failed for '%s'\n", argv[0]);
        return;
    }
    vga_printf(" mkfs: '%s' formatted ext2 %s (%u sectors, lba=%u)\n",
               argv[0], label, secs, lba);
}

extern int accounts64_init(void);
extern int accounts64_add_user(const char *name, const char *pass, const char *group);
extern int accounts64_del_user(const char *name);
extern int accounts64_add_group(const char *name);
extern int accounts64_del_group(const char *name);
extern int accounts64_authenticate(const char *name, const char *pass);
extern void accounts64_show_users(void);
extern void accounts64_show_groups(void);
extern const char *auth64_current_user(void);
extern int auth64_current_role(void);

/* shell 在 OOBE 前也作为管理终端（role=0）；普通用户会话禁止改账户库。 */
static int admin_account_can_write(void)
{
    int role = auth64_current_role();
    return role == 0 || role == 2;
}

static void cmd_admin_useradd(char *args)
{
    const char *argv[4];
    int argc = admin_tok(args, argv, 4);
    if (argc < 2) {
        vga_puts(" usage: useradd <name> <password> [group]   (group default: users)\n");
        return;
    }
    if (!admin_account_can_write()) {
        vga_puts(" useradd: permission denied (developer mode required)\n");
        return;
    }
    int rc = accounts64_add_user(argv[0], argv[1], argc >= 3 ? argv[2] : "users");
    if (rc == 0) {
        vga_printf(" useradd: '%s' added (group=%s)\n", argv[0],
                   argc >= 3 ? argv[2] : "users");
    } else if (rc == -2) {
        vga_printf(" useradd: '%s' already exists\n", argv[0]);
    } else if (rc == -4) {
        vga_printf(" useradd: group '%s' not found\n", argc >= 3 ? argv[2] : "users");
    } else if (rc == -5) {
        vga_puts(" useradd: user limit reached (max 8)\n");
    } else {
        vga_puts(" useradd: failed (invalid name/password or disk write error)\n");
    }
}

static void cmd_admin_userdel(char *args)
{
    const char *argv[2];
    int argc = admin_tok(args, argv, 2);
    if (argc != 1) {
        vga_puts(" usage: userdel <name>\n");
        return;
    }
    if (!admin_account_can_write()) {
        vga_puts(" userdel: permission denied (developer mode required)\n");
        return;
    }
    const char *owner = auth64_current_user();
    if (owner && owner[0] && strcmp(owner, argv[0]) == 0) {
        vga_puts(" userdel: refused - cannot delete the active session account\n");
        return;
    }
    int rc = accounts64_del_user(argv[0]);
    if (rc == 0) {
        vga_printf(" userdel: '%s' deleted\n", argv[0]);
    } else if (rc == -1) {
        vga_printf(" userdel: '%s' not found\n", argv[0]);
    } else {
        vga_puts(" userdel: failed (disk write error; registry reloaded)\n");
    }
}

static void cmd_admin_groupadd(char *args)
{
    const char *argv[2];
    int argc = admin_tok(args, argv, 2);
    if (argc != 1) { vga_puts(" usage: groupadd <name>\n"); return; }
    if (!admin_account_can_write()) {
        vga_puts(" groupadd: permission denied (developer mode required)\n");
        return;
    }
    int rc = accounts64_add_group(argv[0]);
    if (rc == 0) vga_printf(" groupadd: '%s' added\n", argv[0]);
    else if (rc == -2) vga_printf(" groupadd: '%s' already exists\n", argv[0]);
    else if (rc == -5) vga_puts(" groupadd: group limit reached (max 8)\n");
    else vga_puts(" groupadd: failed (invalid name or disk write error)\n");
}

static void cmd_admin_groupdel(char *args)
{
    const char *argv[2];
    int argc = admin_tok(args, argv, 2);
    if (argc != 1) { vga_puts(" usage: groupdel <name>\n"); return; }
    if (!admin_account_can_write()) {
        vga_puts(" groupdel: permission denied (developer mode required)\n");
        return;
    }
    int rc = accounts64_del_group(argv[0]);
    if (rc == 0) vga_printf(" groupdel: '%s' deleted\n", argv[0]);
    else if (rc == -1) vga_printf(" groupdel: '%s' not found\n", argv[0]);
    else if (rc == -2) vga_puts(" groupdel: refused - group still has members\n");
    else if (rc == -3) vga_puts(" groupdel: refused - default group 'users' is protected\n");
    else vga_puts(" groupdel: failed (disk write error)\n");
}

static void cmd_admin_users(char *args)
{
    (void)args;
    accounts64_show_users();
}

static void cmd_admin_groups(char *args)
{
    (void)args;
    accounts64_show_groups();
}

static void cmd_admin_usercheck(char *args)
{
    const char *argv[3];
    int argc = admin_tok(args, argv, 3);
    if (argc != 2) {
        vga_puts(" usage: usercheck <name> <password>\n");
        return;
    }
    int role = accounts64_authenticate(argv[0], argv[1]);
    if (role < 0) vga_printf(" usercheck: '%s' authentication FAILED\n", argv[0]);
    else vga_printf(" usercheck: '%s' OK role=%d\n", argv[0], role);
}

/* 64 位命令表注册入口（shell64.c 追加条目时调用）。 */
int shell_admin64_dispatch(const char *cmd, char *args)
{
    if (strcmp(cmd, "chmod") == 0)      { cmd_admin_chmod(args);   return 1; }
    if (strcmp(cmd, "chown") == 0)      { cmd_admin_chown(args);   return 1; }
    if (strcmp(cmd, "chgrp") == 0)      { cmd_admin_chgrp(args);   return 1; }
    if (strcmp(cmd, "mount") == 0)       { cmd_admin_mount(args);    return 1; }
    if (strcmp(cmd, "umount") == 0)     { cmd_admin_umount(args);   return 1; }
    if (strcmp(cmd, "fsck") == 0)       { cmd_admin_fsck(args);     return 1; }
    if (strcmp(cmd, "mkfs") == 0)       { cmd_admin_mkfs(args);     return 1; }
    if (strcmp(cmd, "useradd") == 0)    { cmd_admin_useradd(args);  return 1; }
    if (strcmp(cmd, "userdel") == 0)    { cmd_admin_userdel(args); return 1; }
    if (strcmp(cmd, "groupadd") == 0)   { cmd_admin_groupadd(args); return 1; }
    if (strcmp(cmd, "groupdel") == 0)   { cmd_admin_groupdel(args); return 1; }
    if (strcmp(cmd, "users") == 0)      { cmd_admin_users(args);    return 1; }
    if (strcmp(cmd, "groups") == 0)     { cmd_admin_groups(args);   return 1; }
    if (strcmp(cmd, "usercheck") == 0)  { cmd_admin_usercheck(args); return 1; }
    return 0;
}
