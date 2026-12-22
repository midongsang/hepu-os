/* ============================================================================
 * HepuOS 64 位 - 文件权限统一闸门（H1）
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "fs_perm64.h"
#include "vfs64.h"
#include "user_cred.h"
#include "fs_errno.h"

extern int ext2_64_stat_attrs(const char *path, uint32_t *size, uint8_t *isdir,
                              uint32_t *ino_out, uint32_t *mode,
                              uint32_t *uid, uint32_t *gid);

struct perm_attr {
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
};

static int perm_stat(const char *path, struct perm_attr *out)
{
    if (!path || !out) return -1;

    struct vfs_stat vs;
    if (vfs64_stat(path, &vs) == 0 && vs.mode != 0) {
        out->mode = vs.mode;
        out->uid = vs.uid;
        out->gid = vs.gid;
        return 0;
    }

    uint32_t sz = 0, ino = 0, mode = 0, uid = 0, gid = 0;
    uint8_t isdir = 0;
    if (ext2_64_stat_attrs(path, &sz, &isdir, &ino,
                           &mode, &uid, &gid) != 0)
        return -1;
    out->mode = mode;
    out->uid = uid;
    out->gid = gid;
    return 0;
}

/* 取当前进程对给定 inode 的 rwx 三位（八进制位：4=r 2=w 1=x）。 */
static int perm_bits(const struct perm_attr *a, int euid, int egid)
{
    if (euid == (int)a->uid) return (a->mode >> 6) & 7;
    if (egid == (int)a->gid) return (a->mode >> 3) & 7;
    return a->mode & 7;
}

/* 非 root 访问路径前，所有经过的目录都要有执行（search）权限。 */
static int perm_check_traverse(const char *path, int euid, int egid)
{
    if (!path || path[0] != '/') return FS_EACCES;
    if (euid == 0) return 0;

    struct perm_attr a;
    if (perm_stat("/", &a) == 0 && (a.mode & 0xF000) == 0x4000) {
        if ((perm_bits(&a, euid, egid) & FS_PERM_X) != FS_PERM_X)
            return FS_EACCES;
    }

    int len = (int)strlen(path);
    if (len > 255) len = 255;
    for (int i = 1; i < len; i++) {
        if (path[i] != '/') continue;
        char pref[256];
        int n = i;
        memcpy(pref, path, (size_t)n);
        pref[n] = 0;
        if (perm_stat(pref, &a) == 0) {
            if ((a.mode & 0xF000) == 0x4000 &&
                (perm_bits(&a, euid, egid) & FS_PERM_X) != FS_PERM_X)
                return FS_EACCES;
        }
    }
    return 0;
}

int fs_perm_check_path(const char *kpath, int want)
{
    if (!kpath || !kpath[0]) return FS_EACCES;
    int euid = user_process_cred_get_euid();
    int egid = user_process_cred_get_egid();

    int rc = perm_check_traverse(kpath, euid, egid);
    if (rc != 0) return rc;

    struct perm_attr a;
    if (perm_stat(kpath, &a) != 0) return FS_ENOENT;
    if (euid == 0) return 0;

    want &= FS_PERM_RWX;
    if ((perm_bits(&a, euid, egid) & want) != want)
        return FS_EACCES;
    return 0;
}

/* 取路径父目录；根目录没有父目录，返回 -1。 */
static int path_parent(const char *kpath, char *out, size_t outsz)
{
    if (!kpath || kpath[0] != '/' || !out || outsz < 2) return -1;
    int len = (int)strlen(kpath);
    while (len > 1 && kpath[len - 1] == '/') len--;
    if (len <= 1) return -1;
    int i = len - 1;
    while (i > 0 && kpath[i] != '/') i--;
    if (i == 0) {
        out[0] = '/';
        out[1] = 0;
    } else {
        if ((size_t)i >= outsz) return -1;
        memcpy(out, kpath, (size_t)i);
        out[i] = 0;
    }
    return 0;
}

/* 检查父目录存在、是目录、对调用者有 need 权限；同时检查通往它的目录。 */
static int perm_check_parent(const char *kpath, int need, int euid, int egid,
                             char *parent_out, size_t parent_sz)
{
    int rc = perm_check_traverse(kpath, euid, egid);
    if (rc != 0) return rc;

    char parent[256];
    if (path_parent(kpath, parent, sizeof(parent)) != 0) return FS_EACCES;
    if (parent_out && parent_sz > 0) {
        size_t i = 0;
        while (parent[i] && i + 1 < parent_sz) { parent_out[i] = parent[i]; i++; }
        parent_out[i] = 0;
    }

    struct perm_attr pa;
    if (perm_stat(parent, &pa) != 0) return FS_ENOENT;
    if ((pa.mode & 0xF000) != 0x4000) return FS_ENOTDIR;
    if (euid == 0) return 0;
    need &= FS_PERM_RWX;
    if ((perm_bits(&pa, euid, egid) & need) != need)
        return FS_EACCES;
    return 0;
}

int fs_perm_check_parent_write(const char *kpath)
{
    return perm_check_parent(kpath, FS_PERM_W | FS_PERM_X,
                             user_process_cred_get_euid(),
                             user_process_cred_get_egid(), 0, 0);
}

/* sticky 目录（01000）：非 root 只能删/改名自己拥有的项，
 * 或该目录本身的属主操作。 */
static int perm_sticky_denied(const char *parent, const char *target,
                              int euid, int egid)
{
    struct perm_attr pa;
    if (perm_stat(parent, &pa) != 0) return 0;
    if ((pa.mode & 01000) == 0) return 0;
    if (euid == 0 || (int)pa.uid == euid) return 0;

    struct perm_attr ta;
    if (perm_stat(target, &ta) != 0) return 0;   /* 目标不存在：交给下层报 ENOENT */
    if ((int)ta.uid == euid) return 0;
    /* 同一属组且目录允许组写时，传统 POSIX 仍只允许文件/目录属主；
     * 保持严格判断，不扩大非 root 删除权。 */
    (void)egid;
    return 1;
}

int fs_perm_check_delete(const char *kpath)
{
    int euid = user_process_cred_get_euid();
    int egid = user_process_cred_get_egid();
    if (euid == 0) return 0;

    char parent[256];
    int rc = perm_check_parent(kpath, FS_PERM_W | FS_PERM_X, euid, egid,
                               parent, sizeof(parent));
    if (rc != 0) return rc;
    if (perm_sticky_denied(parent, kpath, euid, egid)) return FS_EACCES;
    return 0;
}

int fs_perm_check_rename(const char *oldk, const char *newk)
{
    if (!oldk || !newk) return FS_EACCES;
    int euid = user_process_cred_get_euid();
    int egid = user_process_cred_get_egid();
    if (euid == 0) return 0;

    char old_parent[256], new_parent[256];
    int rc = perm_check_parent(oldk, FS_PERM_W | FS_PERM_X, euid, egid,
                               old_parent, sizeof(old_parent));
    if (rc != 0) return rc;
    rc = perm_check_parent(newk, FS_PERM_W | FS_PERM_X, euid, egid,
                           new_parent, sizeof(new_parent));
    if (rc != 0) return rc;

    if (perm_sticky_denied(old_parent, oldk, euid, egid)) return FS_EACCES;
    struct perm_attr da;
    if (perm_stat(newk, &da) == 0 &&
        perm_sticky_denied(new_parent, newk, euid, egid))
        return FS_EACCES;
    return 0;
}

int fs_perm_check_link(const char *oldk, const char *newk)
{
    if (!oldk || !newk) return FS_EACCES;
    int rc = fs_perm_check_path(oldk, 0);
    if (rc != 0) return rc;
    int euid = user_process_cred_get_euid();
    int egid = user_process_cred_get_egid();
    if (euid == 0) return 0;

    char parent[256];
    rc = perm_check_parent(newk, FS_PERM_W | FS_PERM_X, euid, egid,
                           parent, sizeof(parent));
    if (rc != 0) return rc;
    struct perm_attr da;
    if (perm_stat(newk, &da) == 0 &&
        perm_sticky_denied(parent, newk, euid, egid))
        return FS_EACCES;
    return 0;
}

static int perm_create_mode(int mode, int defmode)
{
    int m = mode & 0777;
    if (m == 0) m = defmode;
    return m & ~(user_process_cred_get_umask() & 0777);
}

int fs_perm_file_mode(int mode) { return perm_create_mode(mode, 0644); }
int fs_perm_dir_mode(int mode)  { return perm_create_mode(mode, 0755); }