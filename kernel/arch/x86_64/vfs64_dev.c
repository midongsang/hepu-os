/* ============================================================================
 * HepuOS 64 位 - VFS 伪设备后端（P3-6 解耦验收点）
 *
 * 验收标准（UNIX_LESSONS.md 第一节）：新增一个只读设备，只实现 open/read/close
 * 三个函数，不改任何调用方（syscall）代码。本文件就是这个样例：
 *
 *   /dev/nullread  read 恒返回 EOF（*done = 0）
 *   /dev/vfsdemo   read 返回固定内容 "HEPU-VFS-DEMO\n"
 *
 * write / ioctl 置 NULL：v1 不提供，上层走 VFS 空指针保护。
 * stat 提供最小只读属性（S_IFCHR|0444, uid=0），供 H1 统一权限闸门
 * 判定这类不落在 ext2 上的 VFS 伪设备；不伪造 mtime。
 *
 * 注意：这是 vfs64 自己的伪设备层，与旧 devfs64.c（uint32 offset/void* buf
 * 的旧签名、未接进 open 路径）互不替代；旧 devfs64 的迁移是 deferred 项。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "vfs64.h"

#define DEV_NODE_NULL  0
#define DEV_NODE_DEMO  1

static const char DEMO_MSG[] = "HEPU-VFS-DEMO\n";

static int dev_open(struct vfs_node *v, struct vfs_file *f, uint32_t flags)
{
    (void)v; (void)f; (void)flags;
    return 0;
}

static int dev_close(struct vfs_file *f)
{
    (void)f;
    return 0;
}

/* ubuf 是 vfs64_read 入口拷好的内核缓冲；逐字节填，不做用户态解引用。 */
static long dev_read(struct vfs_file *f, void *ubuf, uint64_t len, uint64_t *done)
{
    *done = 0;
    int id = (int)(intptr_t)f->node.priv;

    if (id == DEV_NODE_NULL) return 0;   /* EOF：无数据可读 */

    uint64_t mlen = sizeof(DEMO_MSG) - 1;
    uint64_t n = len < mlen ? len : mlen;
    /* ubuf 是 vfs64_read 入口拷好的内核缓冲；经 memcpy 填充，源码内不做直接解引用。 */
    memcpy(ubuf, DEMO_MSG, (size_t)n);
    *done = n;
    return 0;
}

static int dev_stat(struct vfs_node *v, struct vfs_stat *out)
{
    if (!v || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->dev     = 1;
    out->ino     = (uint64_t)(intptr_t)v->priv + 1;
    out->nlink   = 1;
    out->mode    = 0020444;   /* S_IFCHR | r--r--r--：伪设备只读 */
    out->uid     = 0;
    out->gid     = 0;
    out->size    = v->size;
    out->blksize = 4096;
    out->blocks  = 0;
    out->mtime   = 0;
    return 0;
}

/* 编译期常量 ops 表（铁律 4）：只填只读设备所需 open/read/close/stat。 */
static const struct vfs_file_ops vfs64_dev_ops = {
    .open  = dev_open,
    .close = dev_close,
    .read  = dev_read,
    .write = 0,
    .ioctl = 0,
    .stat  = dev_stat,
};

static int dev_lookup(const char *path, struct vfs_node *out)
{
    int id;
    uint64_t size = 0;

    if (strcmp(path, "/dev/nullread") == 0) {
        id = DEV_NODE_NULL;
    } else if (strcmp(path, "/dev/vfsdemo") == 0) {
        id = DEV_NODE_DEMO;
        size = sizeof(DEMO_MSG) - 1;
    } else {
        return -1;
    }

    strncpy(out->path, path, sizeof(out->path) - 1);
    out->path[sizeof(out->path) - 1] = '\0';
    out->type = VFS_CHR;
    out->size = size;
    out->priv = (void *)(intptr_t)id;
    out->ops  = &vfs64_dev_ops;
    return 0;
}

struct vfs_backend vfs64_be_dev = {
    .name   = "dev",
    .lookup = dev_lookup,
};
