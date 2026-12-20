/* ============================================================================
 * HepuOS 64 位 - VFS 抽象层实现（P3-6）
 *
 * 职责边界：
 *   - 挂载点表 + 最长前缀路径解析，集中在这一层；上层 syscall 不再各自拼路径。
 *   - 用户指针校验与拷贝（copy_from_user / copy_to_user）在 kernel-side 入口
 *     完成；后端 ops 拿到的是内核缓冲（见 vfs64.h 头注）。
 *   - 后端只注册 ops 表与 lookup，不允许自己注册 syscall（lessons 第一节落地
 *     步骤 4）。
 *
 * v1 已知边界（完整清单见 docs/design/VFS64.md）：
 *   - fd 表仍存路径字符串 + 偏移（fs_sys.h），VFS 句柄是每次 open 的临时快照；
 *   - 未挂载/未命中路径由 syscall 层回退 ext2 直调；
 *   - ioctl / mmap / 写回时序 / 并发锁粒度为 deferred 项。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "vfs64.h"
#include "spinlock.h"
#include "../../shared/fs/fs_path.h"

extern int  copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern int  copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern void *kmalloc(uint32_t size);
extern void  kfree(void *ptr);

#define VFS64_MAX_MOUNTS 8

static struct vfs_mount g_mounts[VFS64_MAX_MOUNTS];
static int  g_mount_count = 0;
static int  g_vfs64_ready  = 0;
static spinlock_t g_mount_lock;

/* 后端实现分别在 vfs64_ext2.c / vfs64_dev.c。 */
extern struct vfs_backend vfs64_be_ext2;
extern struct vfs_backend vfs64_be_dev;
extern int ext2_64_bind_mount(const char *prefix, int slot);
extern int ext2_64_unbind_mount(const char *prefix);

/* P4: 挂载点前缀边界规则与 32 位 VFS 共用 shared/fs/fs_path.c。 */
static int prefix_match(const char *prefix, const char *path)
{
    return fs_path_prefix_match(prefix, path);
}

/* 锁内找空槽并写入；0 成功，-1 表满/重复。 */
static int mount_add_locked(const char *prefix, struct vfs_backend *be,
                            int translate, int fixed)
{
    if (!prefix || !prefix[0] || !be) return -1;
    if (prefix[0] != '/') return -1;
    for (int i = 0; i < g_mount_count; i++) {
        if (strcmp(g_mounts[i].prefix, prefix) == 0) return -1;
    }
    if (g_mount_count >= VFS64_MAX_MOUNTS) return -1;

    struct vfs_mount *m = &g_mounts[g_mount_count];
    memset(m, 0, sizeof(*m));
    strncpy(m->prefix, prefix, sizeof(m->prefix) - 1);
    m->be        = be;
    m->translate = translate;
    m->fixed     = fixed;
    g_mount_count++;
    return 0;
}

int vfs64_mount(const char *prefix, struct vfs_backend *be)
{
    uint64_t f = spinlock_lock_irqsave(&g_mount_lock);
    int r = mount_add_locked(prefix, be, 0, 1);
    spinlock_unlock_irqrestore(&g_mount_lock, f);
    return r;
}

int vfs64_mount_alias(const char *prefix, struct vfs_backend *be)
{
    uint64_t f = spinlock_lock_irqsave(&g_mount_lock);
    int r = mount_add_locked(prefix, be, 1, 0);
    spinlock_unlock_irqrestore(&g_mount_lock, f);
    return r;
}

int vfs64_mount_ext2_slot(const char *prefix, int slot)
{
    if (slot < 0 || slot > 3) return -1;

    /* translate=0：把完整路径交给 ext2 后端，由 ext2_64_bind_mount 的前缀表
     * 切到目标槽位并剥掉前缀。这样一份 vfs64_be_ext2 可服务多个 ext2 实例。 */
    uint64_t f = spinlock_lock_irqsave(&g_mount_lock);
    int r = mount_add_locked(prefix, &vfs64_be_ext2, 0, 0);
    spinlock_unlock_irqrestore(&g_mount_lock, f);
    if (r != 0) return r;
    if (ext2_64_bind_mount(prefix, slot) != 0) {
        vfs64_umount(prefix);
        return -1;
    }
    return 0;
}

int vfs64_mount_ext2(const char *prefix)
{
    return vfs64_mount_ext2_slot(prefix, 0);
}

int vfs64_umount(const char *prefix)
{
    if (!prefix || !prefix[0]) return -1;

    uint64_t f = spinlock_lock_irqsave(&g_mount_lock);
    int idx = -1;
    for (int i = 0; i < g_mount_count; i++) {
        if (strcmp(g_mounts[i].prefix, prefix) == 0) { idx = i; break; }
    }
    if (idx < 0) {
        spinlock_unlock_irqrestore(&g_mount_lock, f);
        return -1;
    }
    if (g_mounts[idx].fixed) {
        spinlock_unlock_irqrestore(&g_mount_lock, f);
        return -16;
    }
    /* 运行时 ext2 别名卸载时同步撤销路径前缀，避免卸载后旧路径仍命中旧槽。 */
    if (strcmp(prefix, "/") != 0) (void)ext2_64_unbind_mount(prefix);
    for (int i = idx; i + 1 < g_mount_count; i++)
        g_mounts[i] = g_mounts[i + 1];
    g_mount_count--;
    memset(&g_mounts[g_mount_count], 0, sizeof(g_mounts[g_mount_count]));
    spinlock_unlock_irqrestore(&g_mount_lock, f);
    return 0;
}

/* 最长前缀匹配挂载点；锁内拷出一份，避免 umount 与 lookup 并发时用到已移除项。
 * 1 = 命中，0 = 未挂载。 */
static int find_mount_copy(const char *kpath, struct vfs_mount *out)
{
    struct vfs_mount best;
    size_t best_len = 0;
    int found = 0;

    memset(&best, 0, sizeof(best));
    uint64_t f = spinlock_lock_irqsave(&g_mount_lock);
    for (int i = 0; i < g_mount_count; i++) {
        if (prefix_match(g_mounts[i].prefix, kpath)) {
            size_t pl = strlen(g_mounts[i].prefix);
            if (!found || pl > best_len) {
                best = g_mounts[i];
                best_len = pl;
                found = 1;
            }
        }
    }
    spinlock_unlock_irqrestore(&g_mount_lock, f);
    if (found && out) *out = best;
    return found;
}

/* 把全局路径翻译成后端本地路径：别名挂载剥掉 prefix，内置挂载保持原路径。
 * 0 成功，-1 参数/缓冲不足。 */
static int mount_local_path(const struct vfs_mount *m, const char *kpath,
                            char *out, size_t outsz)
{
    if (!m || !kpath || !out || outsz < 2) return -1;

    if (!m->translate) {
        if (strlen(kpath) >= outsz) return -1;
        strcpy(out, kpath);
        return 0;
    }

    size_t pl = strlen(m->prefix);
    if (strncmp(kpath, m->prefix, pl) != 0) return -1;
    const char *suffix = kpath + pl;
    if (!suffix[0]) suffix = "/";
    if (strlen(suffix) >= outsz) return -1;
    strcpy(out, suffix);
    return 0;
}

int vfs64_lookup(const char *kpath, struct vfs_node *node)
{
    if (!kpath || !node) return -1;

    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m)) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;

    memset(node, 0, sizeof(*node));
    return m.be->lookup(local, node);
}

int vfs64_create(const char *kpath, uint32_t flags)
{
    if (!kpath) return -1;
    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m) || !m.be->create) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    return m.be->create(local, flags);
}

int vfs64_iterate_from(const char *kpath, struct vfs_dirent *out, int max, int skip)
{
    if (!kpath || !out || max <= 0 || skip < 0) return -1;
    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m)) return -1;
    if (!m.be->iterate && !m.be->iterate_from) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    if (m.be->iterate_from) return m.be->iterate_from(local, out, max, skip);
    if (skip != 0) return -1;
    return m.be->iterate(local, out, max);
}

int vfs64_iterate(const char *kpath, struct vfs_dirent *out, int max)
{
    return vfs64_iterate_from(kpath, out, max, 0);
}

int vfs64_unlink(const char *kpath)
{
    if (!kpath) return -1;
    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m) || !m.be->unlink) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    return m.be->unlink(local);
}

int vfs64_mkdir(const char *kpath, int mode)
{
    if (!kpath) return -1;
    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m) || !m.be->mkdir) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    return m.be->mkdir(local, mode);
}

int vfs64_rmdir(const char *kpath)
{
    if (!kpath) return -1;
    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m) || !m.be->rmdir) return -1;

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    return m.be->rmdir(local);
}

/* SYS-04b: 硬链接。两路径必须落在同一挂载点，否则 Linux 语义是 EXDEV；
 * 后端返回 0/-2(ENOENT)/-17(EEXIST)/-1(EPERM 等)，syscall 层负责映射。 */
int vfs64_link(const char *old_kpath, const char *new_kpath)
{
    if (!old_kpath || !new_kpath) return -1;

    struct vfs_mount mo, mn;
    if (!find_mount_copy(old_kpath, &mo)) return -2;
    if (!find_mount_copy(new_kpath, &mn)) return -2;
    if (mo.be != mn.be || strcmp(mo.prefix, mn.prefix) != 0) return -18;  /* EXDEV */
    if (!mo.be->link) return -38;  /* ENOSYS: 后端未提供 */

    char old_local[256], new_local[256];
    if (mount_local_path(&mo, old_kpath, old_local, sizeof(old_local)) < 0) return -1;
    if (mount_local_path(&mn, new_kpath, new_local, sizeof(new_local)) < 0) return -1;
    return mo.be->link(old_local, new_local);
}

int vfs64_readlink(const char *kpath, char *buf, int bufsize)
{
    if (!kpath || !buf || bufsize <= 0) return -22;  /* EINVAL */

    struct vfs_mount m;
    if (!find_mount_copy(kpath, &m)) return -2;      /* ENOENT */
    if (!m.be->readlink) return -38;                 /* ENOSYS */

    char local[256];
    if (mount_local_path(&m, kpath, local, sizeof(local)) < 0) return -1;
    return m.be->readlink(local, buf, bufsize);
}

int vfs64_open(const char *kpath, uint32_t flags, struct vfs_file *f)
{
    if (!kpath || !f) return -1;
    memset(f, 0, sizeof(*f));

    if (vfs64_lookup(kpath, &f->node) != 0) return -1;
    f->flags = flags;

    if (f->node.ops && f->node.ops->open) {
        if (f->node.ops->open(&f->node, f, flags) != 0) return -1;
    }
    return 0;
}

long vfs64_read(struct vfs_file *f, void *ubuf, uint64_t len, uint64_t *done)
{
    uint64_t d = 0;
    if (done) *done = 0;
    if (!f || !f->node.ops || !f->node.ops->read || len == 0) return -1;

    uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)len);
    if (!kbuf) return -1;

    /* ops 收到内核缓冲 kbuf；用户态回写在本入口完成（铁律 1/2）。 */
    long r = f->node.ops->read(f, kbuf, len, &d);
    if (r == 0 && d > 0) {
        if (copy_to_user(ubuf, kbuf, (size_t)d) != 0) {
            kfree(kbuf);
            return -1;
        }
    }
    kfree(kbuf);

    if (done) *done = d;
    return r;
}

long vfs64_write(struct vfs_file *f, const void *ubuf, uint64_t len, uint64_t *done)
{
    uint64_t d = 0;
    if (done) *done = 0;
    if (!f || !f->node.ops || !f->node.ops->write || len == 0) return -1;

    uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)len);
    if (!kbuf) return -1;

    if (copy_from_user(kbuf, ubuf, (size_t)len) != 0) {
        kfree(kbuf);
        return -1;
    }

    long r = f->node.ops->write(f, kbuf, len, &d);
    kfree(kbuf);

    if (done) *done = d;
    return r;
}

int vfs64_close(struct vfs_file *f)
{
    if (!f) return -1;
    if (f->node.ops && f->node.ops->close) f->node.ops->close(f);
    return 0;
}

int vfs64_stat(const char *kpath, struct vfs_stat *out)
{
    if (!kpath || !out) return -1;

    struct vfs_node node;
    if (vfs64_lookup(kpath, &node) != 0) return -1;
    if (!node.ops || !node.ops->stat) return -1;

    memset(out, 0, sizeof(*out));
    return node.ops->stat(&node, out);
}
long vfs64_read_path(const char *kpath, uint64_t offset,
                     void *ubuf, uint64_t len, uint64_t *done)
{
    struct vfs_file f;
    if (vfs64_open(kpath, 0, &f) != 0) return -1;
    f.offset = offset;

    uint64_t d = 0;
    long r = vfs64_read(&f, ubuf, len, &d);
    vfs64_close(&f);

    if (done) *done = d;
    return r == 0 ? (long)d : r;
}

long vfs64_write_path(const char *kpath, uint64_t offset,
                      const void *ubuf, uint64_t len, uint64_t *done)
{
    struct vfs_file f;
    if (vfs64_open(kpath, 0, &f) != 0) return -1;
    f.offset = offset;

    uint64_t d = 0;
    long r = vfs64_write(&f, ubuf, len, &d);
    vfs64_close(&f);

    if (done) *done = d;
    return r == 0 ? (long)d : r;
}

int vfs64_init(void)
{
    if (g_vfs64_ready) return 0;

    spinlock_init(&g_mount_lock);

    /* 根挂载：ext2 是 v1 唯一的块文件系统后端。 */
    if (vfs64_mount("/", &vfs64_be_ext2) != 0) return -1;

    /* 伪设备后端：/dev 前缀。只实现 open/read/close，作为抽象层解耦验收点。 */
    if (vfs64_mount("/dev", &vfs64_be_dev) != 0) return -1;

    g_vfs64_ready = 1;
    return 0;
}
