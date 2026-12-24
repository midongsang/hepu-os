/* ============================================================================
 * HepuOS 64 位 - 文件读写语义（从 syscall64_full.c 切出，§5-5 第 5 批）
 *
 * 边界判断（和前四批不一样，值得写下来）：
 *
 * 前三批切的是"分发"——拿 fd、查表、选错误码、调 ext2。这批的 read/write
 * 里混着三样东西，只有第 (3) 样属于文件系统：
 *
 *   (1) fd 0/1/2 的 stdio 特判 —— fd 0 从键盘读（阻塞 hlt 等中断），
 *       fd 1/2 逐字节镜像到串口。这是**终端**，不是文件。
 *   (2) 管道 —— is_pipe 分支里是 PIPE_BUF_SIZE 环形缓冲 + g_pipe_lock。
 *       这是 **IPC**，不是文件分发。
 *   (3) 真文件的读与写 + 读位置(offset)的维护 —— 这个才归 fs。
 *
 * 所以 (1)(2) 留在 syscall 层做分流，(3) 搬到这里。分流依据是调用方取好的
 * fs_fd_info_t：由 syscall 层取，是因为"是不是管道"这个判断和随后的语义调用
 * 必须用**同一份**快照，各取一次就会拼出缝合视图。
 *
 * offset 为什么不在锁里做完整流程:
 *   ext2 的 IO 和 copy_to_user 都不能在 g_fd_lock 内做（持锁做 IO 会把别的核的
 *   open/close 一起堵住，copy_to_user 缺页会把锁带进异常路径）。所以流程是
 *   "锁外读数据 -> 锁内把 offset 推到新值"。这里有个明确的取舍：两个并发 read
 *   同一个 fd 会各自从同一 offset 读到相同内容（与 Linux 语义一致，本就不保证
 *   并发 read 的原子性），但**不会**丢字节或互相覆盖 offset。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "fs_sys.h"
#include "vfs64.h"

/* ---- 内核侧依赖（与 syscall64_full.c 现有实现同一份，不另起一套） ---- */
extern int  copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int  copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern void *kmalloc(uint32_t size);
extern void kfree(void *ptr);

extern int  ext2_64_read_file_offset(const char *path, uint8_t *buf,
                                     uint32_t size, uint32_t offset);
extern int  ext2_64_write_file_offset(const char *path, const uint8_t *buf,
                                       uint32_t size, uint32_t offset);
extern void vga_printf(const char *fmt, ...);
extern void fs_mm_invalidate_prefetch(void);

/* M5-00: 单次最多搬 64KB（与套接字路径同量级）。ext2 写路径按块循环，
 * 块缓冲固定 4KB 不随此值变化；放大后只是减少路径查找/事务加锁次数。 */
#define FS_RW_MAX_XFER   65536

int64_t fs_do_write(int fd, const fs_fd_info_t *fi, const char *ubuf, int count)
{
    if (!fi || count <= 0) return 0;

    /* 只读打开的文件不能写。这条原来在 sys_write 里, 现在跟着语义一起搬。 */
    if (fi->mode == 0) return -1;

    /* 与 fs_do_read / fs_fd_set_offset 同一口径: 负 offset 或 >2G 一律拒绝。
       fd 表是共享状态, 别的路径写坏它时不该由这里来崩。 */
    if (fi->offset < 0 || fi->offset > 0x7FFFFFFF) return -1;

    /* M5 修复：Linux 的 write(2) 对普通文件应返回整个 count（除非出错/磁盘满）。
     * 原先单次截到 64KB 会让大块 write 变成短写；这里按 64KB 分块搬完。 */
    struct vfs_node vnode;
    int use_vfs = (vfs64_lookup(fi->path, &vnode) == 0);
    int64_t total = 0;
    while (total < count) {
        int n = count - (int)total;
        if (n > FS_RW_MAX_XFER) n = FS_RW_MAX_XFER;
        int64_t off = fi->offset + total;
        if (off < 0 || off > 0x7FFFFFFF) break;

        int64_t done = 0;
        if (use_vfs) {
            /* P3-6: 先走 VFS 抽象层（路径 -> lookup -> ops->write）。 */
            uint64_t d = 0;
            long vr = vfs64_write_path(fi->path, (uint64_t)off,
                                       ubuf + total, (uint64_t)n, &d);
            if (vr < 0) {
                { static int dbg; if (dbg++ < 32)
                    vga_printf("[FSW-FAIL] vfs path=%s off=%u n=%u\n", fi->path, (unsigned)off, (unsigned)n); }
                if (total > 0) break;
                return -1;
            }
            done = (int64_t)d;
        } else {
            uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)n);
            if (!kbuf) { if (total > 0) break; return -1; }
            if (copy_from_user(kbuf, ubuf + total, (size_t)n) != 0) {
                kfree(kbuf);
                if (total > 0) break;
                return -1;
            }
            /* P3-12: 按 fd 当前 offset 定位写，保留首/尾块已有内容。 */
            int wr = ext2_64_write_file_offset(fi->path, kbuf, (uint32_t)n,
                                                (uint32_t)off);
            kfree(kbuf);
            if (wr < 0) {
                { static int dbg2; if (dbg2++ < 32)
                    vga_printf("[FSW-FAIL] ext2 path=%s off=%u n=%u wr=%d\n", fi->path, (unsigned)off, (unsigned)n, wr); }
                if (total > 0) break;
                return -1;
            }
            done = wr;
        }
        if (done <= 0) break;
        total += done;
        if (done < n) break;
    }

    /* 读位置回写。写完之后 offset 前进实际写入字节数。 */
    if (total > 0) {
        fs_mm_invalidate_prefetch();
        (void)fs_fd_set_offset(fd, fi->offset + total);
    }
    return total;
}

int64_t fs_do_ftruncate(int fd, uint64_t len)
{
    fs_fd_info_t fi;
    if (fs_fd_snapshot(fd, &fi) != 0) return -9;   /* EBADF */
    if (fi.is_pipe) return -22;                    /* EINVAL */
    if (fi.mode == 0) return -9;                   /* 只读 fd 不可截断 */
    extern int ext2_64_truncate_file(const char *path, uint64_t new_size);
    if (ext2_64_truncate_file(fi.path, len) != 0) {
        { static int dbg; if (dbg++ < 32)
            vga_printf("[FST-FAIL] path=%s len=%u\n", fi.path, (unsigned)len); }
        return -5; /* EIO */
    }
    fs_mm_invalidate_prefetch();
    return 0;
}

int64_t fs_do_pread(int fd, const fs_fd_info_t *fi, char *ubuf, int count,
                    int64_t offset)
{
    (void)fd;   /* pread 不回写 offset, 用不到 fd */
    if (!fi || count <= 0) return 0;
    if (fi->mode == 1) return -1;        /* 只写打开的文件不能读 */
    if (offset < 0) return -1;
    if (offset > 0x7FFFFFFF) return -1;

    /* M5 修复：按 Linux 语义读满 count（直到 EOF）。分块 64KB 控制 kmalloc。 */
    struct vfs_node vnode;
    int use_vfs = (vfs64_lookup(fi->path, &vnode) == 0);
    int64_t total = 0;
    while (total < count) {
        int n = count - (int)total;
        if (n > FS_RW_MAX_XFER) n = FS_RW_MAX_XFER;
        int64_t off = offset + total;
        if (off < 0 || off > 0x7FFFFFFF) break;

        int64_t got = 0;
        if (use_vfs) {
            uint64_t d = 0;
            long vr = vfs64_read_path(fi->path, (uint64_t)off,
                                       ubuf + total, (uint64_t)n, &d);
            if (vr < 0) { if (total > 0) break; return 0; }
            got = (int64_t)d;
        } else {
            uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)n);
            if (!kbuf) { if (total > 0) break; return -1; }
            int len = ext2_64_read_file_offset(fi->path, kbuf, (uint32_t)n,
                                               (uint32_t)off);
            if (len <= 0) { kfree(kbuf); break; }
            if (copy_to_user(ubuf + total, kbuf, (size_t)len) != 0) {
                kfree(kbuf);
                if (total > 0) break;
                return -1;
            }
            kfree(kbuf);
            got = len;
        }
        if (got <= 0) break;
        total += got;
        if (got < n) break;   /* 到 EOF */
    }
    return total;   /* 关键差别: 这里**没有** fs_fd_set_offset */
}

int64_t fs_do_read(int fd, const fs_fd_info_t *fi, char *ubuf, int count)
{
    if (!fi || count <= 0) return 0;

    /* 只写打开的文件不能读。 */
    if (fi->mode == 1) return -1;

    /* 负 offset 会让 ext2 侧算出越界块号。防御性检查: 这个值按理进不来
     * (fs_fd_set_offset 和 sys_lseek 都拦了), 但 fd 表是共享状态, 别的路径
     * 写坏它时不该由这里来崩。 */
    if (fi->offset < 0 || fi->offset > 0x7FFFFFFF) return -1;

    /* M5 修复：Linux 的 read(2) 对普通文件会一直读到 count 或 EOF；xash 的
     * FS_LoadZIPFile 等调用正是按这个语义单次 read 整个资源。旧实现一次只回
     * 最多 64KB（syscall 入口还先截成 4KB），导致 ZIP/WAD/字体全部短读报
     * "size doesn't match"。这里分块搬完，单块仍不超过 64KB 以控 kmalloc。 */
    struct vfs_node vnode;
    int use_vfs = (vfs64_lookup(fi->path, &vnode) == 0);
    int64_t total = 0;
    while (total < count) {
        int n = count - (int)total;
        if (n > FS_RW_MAX_XFER) n = FS_RW_MAX_XFER;
        int64_t off = fi->offset + total;
        if (off < 0 || off > 0x7FFFFFFF) break;

        int64_t got = 0;
        if (use_vfs) {
            uint64_t d = 0;
            long vr = vfs64_read_path(fi->path, (uint64_t)off,
                                       ubuf + total, (uint64_t)n, &d);
            if (vr < 0) { if (total > 0) break; return 0; }
            got = (int64_t)d;
        } else {
            uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)n);
            if (!kbuf) { if (total > 0) break; return -1; }
            /* 按文件内偏移读 —— 旧实现只读前 4KB, 导致大文件后半段读不到。 */
            int len = ext2_64_read_file_offset(fi->path, kbuf, (uint32_t)n,
                                               (uint32_t)off);
            if (len <= 0) { kfree(kbuf); break; }
            if (copy_to_user(ubuf + total, kbuf, (size_t)len) != 0) {
                kfree(kbuf);
                if (total > 0) break;
                return -1;
            }
            kfree(kbuf);
            got = len;
        }
        if (got <= 0) break;
        total += got;
        if (got < n) break;   /* 到 EOF */
    }

    if (total > 0) (void)fs_fd_set_offset(fd, fi->offset + total);
    return total;
}
