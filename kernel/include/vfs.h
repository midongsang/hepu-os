#ifndef VFS_H
#define VFS_H

#include <stdint.h>
#include <stddef.h>

#define VFS_MAX_NAME 64
#define VFS_MAX_PATH 256
#define VFS_MAX_FILES 256   /* V6.77: 从128扩展到256 */
#define VFS_MAX_FDS 256     /* V6.77: 从128扩展到256, 与constants.h MAX_FDS对齐 */

/* P3: VFS 错误码按 POSIX/Linux 数值返回（负值），不再一律 -1。
 * P4: 数值来源移到 shared/fs/fs_errno.h，32/64 共用同一份契约；
 * 这里的 VFS_* 只是兼容旧调用点的别名。 */
#include "../shared/fs/fs_errno.h"
#define VFS_ENOENT     FS_ENOENT
#define VFS_EIO        FS_EIO
#define VFS_EBADF      FS_EBADF
#define VFS_ENOMEM     FS_ENOMEM
#define VFS_EBUSY      FS_EBUSY
#define VFS_EACCES     FS_EACCES
#define VFS_EEXIST     FS_EEXIST
#define VFS_ENOTDIR    FS_ENOTDIR
#define VFS_EISDIR     FS_EISDIR
#define VFS_EINVAL     FS_EINVAL
#define VFS_EMFILE     FS_EMFILE
#define VFS_ENOSPC     FS_ENOSPC
#define VFS_ENOTEMPTY  FS_ENOTEMPTY

/* 文件类型 */
typedef enum {
    VFS_REGULAR = 0,
    VFS_DIRECTORY,
    VFS_CHAR_DEVICE,
    VFS_BLOCK_DEVICE,
    VFS_FIFO,
    VFS_SYMLINK
} vfs_node_type_t;

/* 打开标志 */
#define VFS_O_RDONLY  0x00
#define VFS_O_WRONLY  0x01
#define VFS_O_RDWR    0x02
#define VFS_O_APPEND  0x08
#define VFS_O_CREAT   0x40
#define VFS_O_TRUNC   0x200

/* seek 起始位置 */
#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

/* 前向声明 */
struct vfs_node;
typedef struct vfs_node vfs_node_t;

/* 文件操作接口（v1 冻结契约, 见 docs/design/UNIX_LESSONS.md 第一节）
 *
 * 四条铁律:
 * 1. read/write 的 ubuf 永远是用户态指针: 注册到本表的 read/write 实现
 *    必须经由 copy_from_user/copy_to_user 与内核暂存缓冲搬运, 不得直接
 *    解引用 ubuf (不得出现 *(uint32_t*)ubuf / ubuf[i] / memcpy(...,ubuf,...))。
 * 2. 短读写通过返回值回报已搬运字节数 (>=0); 负值为错误码。v1 沿用 int
 *    字节数 ABI, *done 出参留待 v2 结构化。
 * 3. 字段只增不改: v1 之后新增能力走 ioctl, 或追加在结构体尾部。
 * 4. 本表为编译期常量 (const), 不允许运行时替换函数指针。
 *
 * 通道划分:
 *   - 用户通道: vfs_read/vfs_write (syscall 入口), ubuf 为用户指针;
 *   - 内核内部通道: vfs_read_kernel/vfs_write_kernel, kbuf 为内核缓冲,
 *     直调 read_core/write_core, 不做用户指针校验与拷贝。
 */
typedef struct vfs_file_ops {
    int (*open)(vfs_node_t *node, int flags);
    int (*close)(vfs_node_t *node);
    int (*read)(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size);
    int (*write)(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size);
    int (*ioctl)(vfs_node_t *node, uint32_t cmd, uint32_t arg);
    /* v1 尾部追加（铁律3: 只增不改）——内核内部通道核心实现。
     * kbuf 为内核缓冲, 由调用方保证安全; NULL 表示该设备未提供内部通道。 */
    int (*read_core)(vfs_node_t *node, uint32_t offset, void *kbuf, uint32_t size);
    int (*write_core)(vfs_node_t *node, uint32_t offset, const void *kbuf, uint32_t size);
} vfs_file_ops_t;

/* VFS 节点 (inode) */
struct vfs_node {
    /* OBS-08 结构自证: 每个 vnode 自带一个固定魔数, 被写坏时能立刻看出来。
     * 放在最前面是为了让"字段错位/整体覆盖"最容易命中它。 */
    uint32_t magic;
    char name[VFS_MAX_NAME];
    vfs_node_type_t type;
    uint32_t size;
    uint32_t inode_num;
    uint32_t permissions;
    uint32_t uid;
    uint32_t gid;
    uint32_t links;

    /* 子节点 (目录用) */
    vfs_node_t *children;
    vfs_node_t *next;       /* 同级链表 */
    vfs_node_t *parent;

    /* 文件操作（铁律4: ops 表编译期常量, vnode 只持有 const 指针） */
    const vfs_file_ops_t *ops;

    /* 私有数据 (文件系统特定) */
    void *private_data;
};

/* 打开的文件描述符 */
typedef struct {
    int used;
    vfs_node_t *node;
    int flags;
    uint32_t position;
    char path[VFS_MAX_PATH];  /* P3: fd→路径映射，权限复查与诊断用 */
} vfs_fd_t;

/* 初始化VFS */
void vfs_init(void);

/* 创建节点 */
vfs_node_t *vfs_create_node(const char *name, vfs_node_type_t type);

/* 添加子节点 */
void vfs_add_child(vfs_node_t *parent, vfs_node_t *child);

/* 查找节点 (按路径) */
vfs_node_t *vfs_find(const char *path);

/* 获取根节点 */
vfs_node_t *vfs_get_root(void);

/* 挂载文件系统到路径 */
int vfs_mount(const char *path, vfs_node_t *root);
/* 由 vnode parent 链重建绝对路径；MAC 等按完整路径匹配客体。 */
int vfs_node_path(vfs_node_t *node, char *out, int cap);

/* 文件操作 (通过文件描述符) */
int vfs_bind_stdio(vfs_node_t *node);
int vfs_open(const char *path, int flags);
int vfs_close(int fd);
int vfs_path_busy(const char *path);
int vfs_read(int fd, void *ubuf, uint32_t size);
int vfs_write(int fd, const void *ubuf, uint32_t size);
int vfs_sync(void);
int vfs_fsync(int fd);

/* 内核内部通道: 调用方传入内核缓冲, 直调 ops 的 *_core, 不做用户指针校验。
 * 仅供 ELF/initrd 加载、字体加载、安装器等内核内部访问使用; syscall 入口
 * 一律走 vfs_read/vfs_write 用户通道。 */
int vfs_read_kernel(int fd, void *kbuf, uint32_t size);
int vfs_write_kernel(int fd, const void *kbuf, uint32_t size);

/* ops 注册函数共用的用户通道包装: core 读/写入内核暂存缓冲后, 由包装
 * 经 copy_to_user/copy_from_user 与 ubuf 交换。仅供各 ops 表的 read/write
 * 包装函数调用, 不作为普通文件 API。 */
int vfs_op_read_user(vfs_node_t *node, uint32_t offset, void *ubuf, uint32_t size,
                     int (*core)(vfs_node_t *, uint32_t, void *, uint32_t));
int vfs_op_write_user(vfs_node_t *node, uint32_t offset, const void *ubuf, uint32_t size,
                      int (*core)(vfs_node_t *, uint32_t, const void *, uint32_t));
int vfs_lseek(int fd, int32_t offset, int whence);
int vfs_fsize(int fd);

/* 目录操作 */
typedef struct {
    char name[VFS_MAX_NAME];
    vfs_node_type_t type;
    uint32_t size;
} vfs_dirent_t;

int vfs_readdir(const char *path, vfs_dirent_t *buf, int max_entries);
int vfs_readdir_fd(int fd, vfs_dirent_t *buf, int max_entries);

/* === V0.40 新增：完整文件操作 === */

/* 文件状态结构 */
typedef struct {
    uint32_t inode;
    uint32_t type;
    uint32_t size;
    uint32_t permissions;
    uint32_t uid;
    uint32_t gid;
    uint32_t links;
} vfs_stat_t;

/* 目录/文件操作 */
int vfs_mkdir(const char *path);
int vfs_rmdir(const char *path);
int vfs_unlink(const char *path);
int vfs_rename(const char *old_path, const char *new_path);
int vfs_stat(const char *path, vfs_stat_t *buf);
int vfs_fstat(int fd, vfs_stat_t *buf);
int vfs_access(const char *path);
int vfs_fd_get_path(int fd, char *out, uint32_t outsz);

/* P3 测试用：仅在 HEPU_BOOT_DEBUG 下可强制下一次 mkdir 返回 ENOSPC */
void vfs_test_inject_enospc(int on);

/* 软链接操作（V8.21新增） */
int vfs_symlink(const char *target, const char *linkpath);
int vfs_readlink(const char *path, char *buf, uint32_t bufsiz);
int vfs_lstat(const char *path, vfs_stat_t *buf);

/* 硬链接操作（V8.21新增） */
int vfs_link(const char *oldpath, const char *newpath);

/* 文件权限操作（V8.21新增） */
int vfs_chmod(const char *path, uint32_t mode);
int vfs_fchmod(int fd, uint32_t mode);
int vfs_chown(const char *path, uint32_t uid, uint32_t gid);
int vfs_fchown(int fd, uint32_t uid, uint32_t gid);

/* 文件描述符操作 */
int vfs_dup(int oldfd);
int vfs_dup2(int oldfd, int newfd);

/* ============================================================================
 * V0.54.6: hepu_fs_* 统一接口 → vfs_* 私有 API 映射
 * 新代码 include "fs/hepu_fs.h" 后直接用 hepu_fs_* 即可跨架构
 * ========================================================================== */
#include "fs/hepu_fs.h"

static inline void hepu_fs_init(void)                     { vfs_init(); }
static inline int  hepu_fs_open(const char *path, int f)  { return vfs_open(path, f); }
static inline int  hepu_fs_close(int fd)                  { return vfs_close(fd); }
static inline int  hepu_fs_read(int fd, void *b, uint32_t s) { return vfs_read(fd, b, s); }
static inline int  hepu_fs_write(int fd, const void *b, uint32_t s) { return vfs_write(fd, b, s); }
static inline int64_t hepu_fs_lseek(int fd, int64_t o, int w) { return (int64_t)vfs_lseek(fd, (int32_t)o, w); }
static inline int64_t hepu_fs_fsize(int fd)               { return (int64_t)vfs_fsize(fd); }
static inline int  hepu_fs_stat(const char *p, hepu_fs_stat_t *buf) {
    if (!buf) return -1;
    vfs_stat_t vs;
    if (vfs_stat(p, &vs) != 0) return -1;
    buf->inode = vs.inode; buf->type = vs.type; buf->size = vs.size;
    buf->permissions = vs.permissions; buf->uid = vs.uid; buf->gid = vs.gid;
    buf->links = vs.links;
    return 0;
}
static inline int  hepu_fs_fstat(int fd, hepu_fs_stat_t *buf) {
    if (!buf) return -1;
    vfs_stat_t vs;
    if (vfs_fstat(fd, &vs) != 0) return -1;
    buf->inode = vs.inode; buf->type = vs.type; buf->size = vs.size;
    buf->permissions = vs.permissions; buf->uid = vs.uid; buf->gid = vs.gid;
    buf->links = vs.links;
    return 0;
}
static inline int  hepu_fs_access(const char *p)          { return vfs_access(p); }
static inline int  hepu_fs_mkdir(const char *p)           { return vfs_mkdir(p); }
static inline int  hepu_fs_rmdir(const char *p)           { return vfs_rmdir(p); }
static inline int  hepu_fs_unlink(const char *p)          { return vfs_unlink(p); }
static inline int  hepu_fs_rename(const char *o, const char *n) { return vfs_rename(o, n); }
static inline int  hepu_fs_readdir(const char *p, hepu_fs_dirent_t *buf, int max) {
    /* 需要转换 vfs_dirent_t → hepu_fs_dirent_t */
    static vfs_dirent_t tmp[16];
    int n = vfs_readdir(p, tmp, max);
    for (int i = 0; i < n && buf; i++) {
        buf[i].type = tmp[i].type; buf[i].size = tmp[i].size;
        for (int j = 0; j < 64 && tmp[i].name[j]; j++) buf[i].name[j] = tmp[i].name[j];
        buf[i].name[63] = 0;
    }
    return n;
}
/* ext2 辅助：32 位 stub，不走 inode 直接路径解析 */
static inline uint32_t hepu_fs_path_to_inode(const char *p) { (void)p; return 0; }
static inline int hepu_fs_read_inode(uint32_t i, void *b, uint32_t s) { (void)i; (void)b; (void)s; return -1; }
static inline int hepu_fs_write_inode(uint32_t i, const void *b, uint32_t s) { (void)i; (void)b; (void)s; return -1; }

#endif /* VFS_H */
