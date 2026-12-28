/* ============================================================================
 * HepuOS 64 位 - stat / fstat 业务实现
 *
 * 从 syscall64_full.c 切出的第二批（KERNEL_SCOPE §5-5 第 2 步）。
 *
 * 为什么这一簇比目录三件套难、但仍然现在切：
 *  - 它有**分支逻辑**（字段填充的偏移、错误码选择），文档明确要求"先补单测
 *    后切"。单测就是 user/apps/statprobe.c：它按字节偏移读原始缓冲，不看
 *    结构体定义 —— 因为结构体定义本身可能就是错的，用错的尺子量错的布。
 *    修布局前它报 4 个 FAIL，修完 9 项全绿，这条链就是这批的验收。
 *  - 它碰 fd 表。这里不直接摸表，只调 fs_fd_get_path（syscall 层实现的
 *    最小查询，锁在内部取）—— fd 表的"用哪张表/加什么锁/锁里怎么记账"
 *    留在 syscall 层，否则切出去的文件还得复制一份同样的认知。
 *
 * 关键约束（KERNEL_SCOPE 原话）：偏移错一位，ld.so 会拿错误的
 * (st_dev, st_ino) 去重、把 libc.so.6 认成主程序，而**标准回归照样全绿**
 * （原生 child 不用 glibc）。所以这批的正确性不能靠回归证明，只能靠探针。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "fs_sys.h"
#include "vfs64.h"

/* 与 syscall64_full.c 的错误码保持一致（同 #define，不是另一套） */
#define FS_EFAULT   (-14)
#define FS_ENOENT   (-2)

#define STAT_BYTES 144

extern int ext2_64_stat_attrs(const char *path, uint32_t *size, uint8_t *isdir,
                              uint32_t *ino, uint32_t *mode,
                              uint32_t *uid, uint32_t *gid);
extern int ext2_64_stat_attrs_time(const char *path, uint32_t *size,
                                   uint32_t *mode, uint32_t *uid,
                                   uint32_t *gid, uint32_t *ino_out,
                                   uint32_t *atime, uint32_t *ctime,
                                   uint32_t *mtime);

/* Linux x86_64 struct stat 布局（这份注释是**唯一**权威，stat 与 fstat 共用）:
 *   0 st_dev(8)      | 8 st_ino(8)    | 16 st_nlink(8)  | 24 st_mode(4)
 *   28 st_uid(4)     | 32 st_gid(4)   | 36 __pad0(4)    | 40 st_rdev(8)
 *   48 st_size(8)    | 56 st_blksize(8) | 64 st_blocks(8)
 *   72 st_atim(16)   | 88 st_mtim(16) | 104 st_ctim(16) | 120 __unused(24)
 *
 * 为什么按偏移填而不定义结构体：原来定义过 struct linux_stat，把
 * st_blksize / st_blocks 写成 int32_t，而这两个字段在 x86_64 上是 8 字节，
 * 于是从 offset 56 起后面整体前移 8 字节；sizeof 又只有 128，copy_to_user
 * 少拷 16 字节，用户态读 st_ctim 拿到的是未初始化内存。结构体一旦写错，
 * 编译器不会报错，只会让所有字段安静地错位 —— 按偏移填，偏移是显式的数字，
 * 一眼能核对。
 *
 * st_ino 必须是**真实** inode：ld.so 用 (st_dev, st_ino) 判断"两个路径是不是
 * 同一个已加载对象"。全 0 会让所有文件看起来是同一个。
 */
static void fill_stat(uint8_t *sb, uint32_t sz, uint32_t mode,
                      uint32_t uid, uint32_t gid, uint32_t ino,
                      uint32_t atime, uint32_t ctime, uint32_t mtime)
{
    for (int i = 0; i < STAT_BYTES; i++) sb[i] = 0;
    *(uint64_t *)(sb + 0)  = 1;                       /* st_dev */
    *(uint64_t *)(sb + 8)  = ino;                     /* st_ino (真实) */
    *(uint64_t *)(sb + 16) = 1;                       /* st_nlink */
    *(uint32_t *)(sb + 24) = mode;                    /* st_mode（真实 inode） */
    *(uint32_t *)(sb + 28) = uid;                     /* st_uid（真实 inode） */
    *(uint32_t *)(sb + 32) = gid;                     /* st_gid（真实 inode） */
    *(uint64_t *)(sb + 40) = 0;                       /* st_rdev */
    *(uint64_t *)(sb + 48) = sz;                      /* st_size */
    *(uint64_t *)(sb + 56) = 4096;                    /* st_blksize */
    *(uint64_t *)(sb + 64) = (sz + 511) / 512;        /* st_blocks */
    /* ext2 inode 时间戳：atime@72 / mtime@88 / ctime@104（各 16B，nsec=0）。
     * ext2 没有 btime；ctime 是 inode 变更时间，不能冒充创建时间。 */
    *(uint64_t *)(sb + 72)  = atime;
    *(uint64_t *)(sb + 88)  = mtime;
    *(uint64_t *)(sb + 104) = ctime;
}

/* P3-6: 属性解析先走 VFS（后端 -> vfs_stat）；未命中挂载后端时回退
 * ext2_64_stat_ino 直调。已走/未走清单见 docs/design/VFS64.md。 */
static int resolve_stat(const char *kp, uint32_t *sz, uint32_t *mode,
                        uint32_t *uid, uint32_t *gid, uint32_t *ino,
                        uint32_t *atime, uint32_t *ctime, uint32_t *mtime)
{
    /* C6: procfs/sysfs 伪文件是只读普通文件（0444），供 stat/fstat 使用。 */
    {
        extern int proc64_id(const char *path);
        extern int sysfs64_id(const char *path);
        int vid = proc64_id(kp);
        if (!vid) { int s = sysfs64_id(kp); if (s > 0) vid = 100 + s; }
        if (vid > 0) {
            *sz = 0;
            *mode = 0100444u;   /* S_IFREG | 0444 */
            *uid = 0; *gid = 0;
            *ino = 0x50000u + (uint32_t)vid;
            *atime = *ctime = *mtime = 0;
            return 0;
        }
    }
    /* C3: /dev/dsp 是内核虚拟字符设备（无 ext2 节点）。SDL 的 dsp 后端在
     * 枚举设备时先 stat() 再要求 S_ISCHR，所以这里必须返回字符设备模式。 */
    {
        extern int dsp64_is_path(const char *path);
        if (dsp64_is_path(kp)) {
            *sz = 0;
            *mode = 0020666u;  /* S_IFCHR | 0666 */
            *uid = 0; *gid = 0;
            *ino = 0x4451u;
            *atime = *ctime = *mtime = 0;
            return 0;
        }
    }
    struct vfs_stat vs;
    if (vfs64_stat(kp, &vs) == 0) {
        *sz   = (uint32_t)vs.size;
        *mode = vs.mode;
        *uid  = vs.uid;
        *gid  = vs.gid;
        *ino  = (uint32_t)vs.ino;
        /* vfs_stat 的 ext2 后端刻意不读时间戳（避免在 ELF 装载调用链上加深
         * 栈帧；加一层 wrapper 会触发内核 stack canary）。这里在 sys_stat
         * 路径补读 times；非 ext2 后端失败时保持 0，如实不伪造。 */
        uint32_t t_sz = 0, t_mode = 0, t_uid = 0, t_gid = 0, t_ino = 0;
        if (ext2_64_stat_attrs_time(kp, &t_sz, &t_mode, &t_uid, &t_gid, &t_ino,
                                    atime, ctime, mtime) != 0)
            *atime = *ctime = *mtime = 0;
        return 0;
    }
    return ext2_64_stat_attrs_time(kp, sz, mode, uid, gid, ino,
                                   atime, ctime, mtime);
}

int64_t sys_stat_kernel_path(const char *kp, void *statbuf)
{
    if (!kp || !kp[0]) return -1;

    uint32_t sz = 0, mode = 0, uid = 0, gid = 0, ino = 0;
    uint32_t at = 0, ct = 0, mt = 0;
    if (resolve_stat(kp, &sz, &mode, &uid, &gid, &ino, &at, &ct, &mt) != 0) return -1;

    uint8_t sb[STAT_BYTES];
    fill_stat(sb, sz, mode, uid, gid, ino, at, ct, mt);
    if (statbuf && copy_to_user(statbuf, sb, STAT_BYTES) != 0) return FS_EFAULT;
    return 0;
}

int64_t sys_stat(const char *path, void *statbuf)
{
    if (!path) return -1;
    char kp[256];
    if (copy_user_path(kp, sizeof(kp), path) < 0) return -1;
    return sys_stat_kernel_path(kp, statbuf);
}

int64_t sys_fstat(int fd, void *statbuf)
{
    if (!statbuf) return FS_EFAULT;

    char kp[256];
    if (fs_fd_get_path(fd, kp, sizeof(kp)) != 0) return -1;

    uint32_t sz = 0, mode = 0, uid = 0, gid = 0, ino = 0;
    uint32_t at = 0, ct = 0, mt = 0;
    if (resolve_stat(kp, &sz, &mode, &uid, &gid, &ino, &at, &ct, &mt) != 0) return FS_ENOENT;

    uint8_t sb[STAT_BYTES];
    fill_stat(sb, sz, mode, uid, gid, ino, at, ct, mt);
    if (copy_to_user(statbuf, sb, STAT_BYTES) != 0) return FS_EFAULT;
    return 0;
}
