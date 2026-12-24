/* ============================================================================
 * Hepu OS - open / close 业务实现
 *
 * 从 syscall64_full.c 切出的第三批（KERNEL_SCOPE §5-5 第 3 步）。
 *
 * 这一批和第 2 批（stat）不同: stat 只**读** fd 表, 这批**改**它。所以边界不是
 * "加一个查询函数"就够, 而要两个写操作:
 *   fs_fd_alloc()  —— 锁内找空槽 + 写路径/mode/offset, 返回号
 *   fs_fd_release()—— 锁内置 used=0
 * 两个都在 syscall 层实现(它们拥有表、锁, 以及 g_fd_lock_holder 那套锁内记账)。
 * 本文件只负责 open/close 的**语义**: 路径拷入、O_CREAT 要不要造文件、
 * 分配失败报什么、close 传非法号报什么。
 *
 * 命名: 这两个函数叫 fs_do_* 而不是 sys_* —— 内核里已经有一组 sys_open /
 * sys_close(user_lib.c 的**用户侧** wrapper, 把调用转成 syscall), 同名会在
 * 链接期撞车(multiple definition)。内置用户库是"内核里跑的用户代码", 它的
 * sys_* 是 syscall 的发起方, 而本文件是 syscall 的受理方, 是相反的两端 ——
 * 名字必须能区分, 否则下次看到 sys_open 根本不知道是发还是收。
 *
 * 验收是 user/apps/fdstress.c(先补测试后切): 两条 CLONE_VM 线程各 400 轮
 * open→close, 查 "号落在 [3,FD_MAX)"、"同 fd 不被两线程同时持有"、
 * "结束后全释放(再开一个必须拿到 3)"。跑出 open_fail=0 conflict=0
 * leak_probe_fd=3 之后才动这段代码。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "fs_sys.h"
#include "vfs64.h"
#include "proc64.h"
#include "sysfs64.h"
#include "fs_perm64.h"

/* 与 syscall64_full.c 同一定义（不另起一套）
 * M5-00: MAX_FILES 早已扩到 256（fd 表宽），这里仍停在 16，导致 close(fd>=16)
 * 被判越界返回 -1：Steam 校验/打开几十个文件后 fd 槽位全部泄漏，随后所有
 * open(O_CREAT) 失败，表现为 appcache 245 个 shard 全部写盘失败。 */
#define FS_MAX_FILES   256

/* O_CREAT: 老代码用的是 0x40 这个字面量，这里沿用同一个数值，不改语义。 */
#define FS_O_CREAT     0x40
#define FS_O_TRUNC     0x200

/* stdio 保留槽位: Linux 里 stdin/stdout/stderr 在进程启动时就已打开，
 * open() 永远不会分配到 0/1/2。旧实现从 0 开始找空槽，于是进程的第一次
 * open 就拿到 fd=0，而 sys_read 把 fd==0 一律当 stdin 处理（阻塞等键盘）——
 * 「打开一个文件再 read 它」会永久卡在 hlt。分配起点由 fs_fd_alloc 决定,
 * 这里只是把这条约定写下来, 免得下次有人"顺手改成从 0 开始"。 */
/* FS_FD_STDIO_RESERVED 已提到 fs_sys.h（pipe 也要用同一条约定）。 */

/* 内核内部已经持有绝对路径时走这个入口；fs_do_open 的 path 必须是用户指针。
 * （IA32 兼容层把 dirfd+相对名拼成内核缓冲后需要直接打开。） */
int64_t fs_do_open_kernel(const char *kpath, int flags, int mode)
{
    if (!kpath) return -1;

    /* M1-03: 最小 procfs。伪文件不落在 ext2 上，直接分配 fd，
     * 内容由 sys_read 里的 proc64_read 按 offset 生成。 */
    if (proc64_id(kpath) > 0) {
        int pfd = fs_fd_alloc(kpath, 0);
        return pfd < 0 ? -1 : pfd;
    }
    /* C6: 最小只读 sysfs 输入属性（event0/event1/mice 的 name/phys/dev/uevent）。 */
    if (sysfs64_id(kpath) > 0) {
        int sfd = fs_fd_alloc(kpath, 0);
        return sfd < 0 ? -1 : sfd;
    }

    /* M2-01/02: Linux 字符设备：/dev/fb0、/dev/tty0。不是 ext2 文件，
     * open 只分配 fd；显存映射在 sys_mmap 分流，tty ioctl 在 sys_ioctl。 */
    {
        const char *want = "/dev/tty0";
        int same = 1;
        for (int i = 0; want[i] || kpath[i]; i++)
            if (want[i] != kpath[i]) { same = 0; break; }
        if (!same) {
            want = "/dev/tty"; same = 1;
            for (int i = 0; want[i] || kpath[i]; i++)
                if (want[i] != kpath[i]) { same = 0; break; }
        }
        if (same) {
            int tfd = fs_fd_alloc(kpath, 0);
            /* 新读者只关心打开之后的按键：清掉开机残留的扫描码 */
            if (tfd >= 0) {
                extern void keyboard64_flush_raw(void);
                keyboard64_flush_raw();
            }
            return tfd < 0 ? -1 : tfd;
        }
    }
    /* M2-07 诊断：/dev/ttyS0 与 /dev/console 直连串口（写=串口输出，
     * 读=空）。Xorg 的 -logfile 需要一个可写的字符设备，ext2 上的文件
     * 我们的写入路径不落盘，拿不到日志，所以给它一条串口通道。 */
    {
        const char *want = "/dev/ttyS0";
        int same = 1;
        for (int i = 0; want[i] || kpath[i]; i++)
            if (want[i] != kpath[i]) { same = 0; break; }
        if (!same) {
            want = "/dev/console"; same = 1;
            for (int i = 0; want[i] || kpath[i]; i++)
                if (want[i] != kpath[i]) { same = 0; break; }
        }
        if (same) {
            int sfd = fs_fd_alloc(kpath, 1);
            return sfd < 0 ? -1 : sfd;
        }
    }

    /* M2-07: /dev/null（dash 给后台作业重定向 stdin 会打开它）。 */
    {
        const char *a = "/dev/null", *b = kpath; int same = 1;
        while (*a || *b) { if (*a != *b) { same = 0; break; } a++; b++; }
        if (same) {
            int nfd = fs_fd_alloc(kpath, 0);
            return nfd < 0 ? -1 : nfd;
        }
    }

    /* OpenSSL / glibc 取熵：/dev/urandom、/dev/random、/dev/srandom
     * 与 /dev/null 一样只分配 fd，读时在 sys_read 里用内核 CSPRNG 填充。 */
    {
        static const char *rngs[3] = { "/dev/urandom", "/dev/random", "/dev/srandom" };
        for (int ri = 0; ri < 3; ri++) {
            const char *w = rngs[ri], *b = kpath; int same = 1;
            while (*w || *b) { if (*w != *b) { same = 0; break; } w++; b++; }
            if (same) { int rfd = fs_fd_alloc(kpath, 0); return rfd < 0 ? -1 : rfd; }
        }
    }

    /* C3: OSS /dev/dsp。AC97 不存在时 open 直接 -ENODEV，不建假节点。 */
    {
        extern int dsp64_is_path(const char *path);
        extern int dsp64_open(const char *path);
        extern void dsp64_close(void);
        if (dsp64_is_path(kpath)) {
            int dr = dsp64_open(kpath);
            if (dr < 0) return dr;
            int dfd = fs_fd_alloc(kpath, 1);
            if (dfd < 0) { dsp64_close(); return -1; }
            return dfd;
        }
    }

    /* M2-04: Linux 输入设备节点。open 只分配 fd，事件在 sys_read 里取。 */
    {
        extern int inputdev64_open_id(const char *path);
        extern void inputdev64_flush_backlog(int id);
        int iid = inputdev64_open_id(kpath);
        if (iid >= 0) {
            extern int inputdev64_open_allowed(int id);
            if (!inputdev64_open_allowed(iid)) return -16;   /* EBUSY: 已被 EVIOCGRAB 独占 */
            int ifd = fs_fd_alloc(kpath, 0);
            /* 丢掉打开之前积压的事件，避免开机残键被当成真实输入 */
            if (ifd >= 0) inputdev64_flush_backlog(iid);
            return ifd < 0 ? -1 : ifd;
        }
    }
    {
        const char *want = "/dev/fb0";
        int same = 1;
        for (int i = 0; want[i] || kpath[i]; i++) {
            if (want[i] != kpath[i]) { same = 0; break; }
        }
        if (same) {
            int ffd = fs_fd_alloc(kpath, 0);
            return ffd < 0 ? -1 : ffd;
        }
    }

    /* P3-3: 先查存在性。未命中且无 O_CREAT 返回 -ENOENT(-2)，不再先分配
     * fd 再失败；O_CREAT 且文件已存在时视为成功打开已有文件，不把 create
     * 的 EEXIST 误报成 open 失败。 */
    struct vfs_node probe;
    int exists = (vfs64_lookup(kpath, &probe) == 0);
    if (!exists && !(flags & FS_O_CREAT)) return -2;

    /* H1: 统一权限闸门。已有文件按 open 访问模式检查 r/w；O_TRUNC 需要
     * 写权限且必须在截断前拒绝；新建文件检查父目录 W+X。 */
    int want = 0;
    int acc = flags & 3;
    if (acc == 0) want = FS_PERM_R;
    else if (acc == 1) want = FS_PERM_W;
    else if (acc == 2) want = FS_PERM_R | FS_PERM_W;
    if (flags & FS_O_TRUNC) want |= FS_PERM_W;
    if (exists) {
        int prc = fs_perm_check_path(kpath, want);
        if (prc != 0) return prc;
    } else if (flags & FS_O_CREAT) {
        int prc = fs_perm_check_parent_write(kpath);
        if (prc != 0) return prc;
    }

    /* O_TRUNC: 原地截断为空文件，保留 inode 属主/权限；旧实现先 delete
     * 再 create，既丢属主/权限，又在无 O_CREAT 时让路径消失。 */
    if (exists && (flags & FS_O_TRUNC)) {
        extern int ext2_64_truncate_file(const char *, uint64_t);
        if (ext2_64_truncate_file(kpath, 0) != 0) return -5;
    }

    int fd = fs_fd_alloc(kpath, flags & 3);
    if (fd < 0) {
        extern void vga_printf(const char *, ...);
        static int dbg; if (dbg++ < 16) vga_printf("[OPEN-FAIL] fd table full path=%s flags=%x\n", kpath, flags);
        return -1;
    }

    /* O_CREAT 的 ext2 调用放在锁外：create 先走 VFS 后端分派，未挂载/
     * 后端无 create 时回退 ext2 直调。 */
    if (!exists && (flags & FS_O_CREAT)) {
        if (vfs64_create(kpath, (uint32_t)flags) != 0) {
            extern int ext2_64_create_file(const char *path);
            if (ext2_64_create_file(kpath) != 0) {
                fs_fd_release(fd);
                return -5;  /* EIO */
            }
        }
        /* M5-00: open(O_CREAT, mode) 的 mode 不能忽略。创建时 ext2 已写入
         * 调用者 euid/egid；这里按调用者 umask 应用最终权限位（mode=0
         * 保留旧调用默认 0644）。 */
        int cm = fs_perm_file_mode(mode);
        if (cm) {
            extern int64_t syscall64_chmod_kpath(const char *, int);
            (void)syscall64_chmod_kpath(kpath, cm);
        }
    }
    return fd;
}

int64_t fs_do_open(const char *path, int flags, int mode)
{
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return -1;
    return fs_do_open_kernel(kpath, flags, mode);
}

int64_t fs_do_close(int fd)
{
    if (fd < 0 || fd >= FS_MAX_FILES) return -1;
    /* C6: 关闭输入设备 fd 时释放它持有的 EVIOCGRAB（若该 fd 是 grab owner）。 */
    {
        extern int user_process_get_current_slot(void);
        extern void inputdev64_release_owner(int owner);
        int oslot = user_process_get_current_slot();
        if (oslot < 0) oslot = 0;
        inputdev64_release_owner((oslot << 16) | (fd & 0xFFFF));
    }
    /* C3: /dev/dsp 关闭时排空并停止 AC97 总线主控。 */
    {
        char cp[64];
        extern int dsp64_is_path(const char *path);
        extern void dsp64_close(void);
        if (fs_fd_get_path(fd, cp, sizeof(cp)) == 0 && dsp64_is_path(cp))
            dsp64_close();
    }
    /* used=0 在锁内, 避免与并发 read/write 的快照撞车 */
    return fs_fd_release(fd);
}
