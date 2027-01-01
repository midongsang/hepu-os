/* ============================================================================
 * 赫普OS 64位 - 完整系统调用实现
 * 支持：write, read, open, close, exit, fork, execve, getpid, brk
 * V0.10.17: 接入copy_from_user/copy_to_user，修复用户指针安全漏洞
 * V0.54.6: syscall 号统一（以 32 位 syscall.h 为唯一真源）
 * ========================================================================== */

#include <stdint.h>
#include "shared/capability/hepu_cap.h"
#include <stddef.h>
#include <string.h>
#include "hepu_smap.h"
#include "elf64.h"
#include "ext2_shared.h"
#include "seccomp64.h"
#include "syscall.h"   /* V0.54.6: 统一 syscall 号（唯一真源） */
#include "process64.h" /* P0-4b: hepu_sigframe64_t 与信号帧 ABI */
#include "spinlock.h"
#include "fs_sys.h"    /* §5-5 第 5 批: fs_fd_info_t 与 fs_do_read/fs_do_write */
#include "vfs64.h"     /* P3-6: VFS 抽象层分派（readdir 枚举走后端 ops） */

/* 目录枚举上限：readdir 打包 staging 与 getdents 共用。 */
#define READDIR_MAX_ENTRIES 64
#include "epoll64.h"   /* epoll/eventfd2/pselect6 v1 最小实现（仅 LT） */
#include "display_backend.h"  /* §5-4: fb_desc_t（前台所有权按真实 pitch 算映射长度） */
#include "event_log.h"        /* OPEN-05: 事件环用户态游标拉取接口 */
#include "tls12_client.h"     /* OPEN-05: 远程 syslog TLS1.2 短会话 */
#include "user_cred.h"
#include "fs_perm64.h"
#include "socket64.h"   /* SYS-01: socket 组接内核 loopback 实现 */
#include "ipc64.h"      /* M67: 64 位用户态邮箱队列 */
#include "shm64.h"      /* K0: 64 位共享内存段 */
#include "hepu_status.h" /* S3a: 64 位桌面状态与电源控制 ABI */
#include "hepu_task.h"   /* S3d-1: ring3 Tasks 快照/受控结束 ABI */
#include "hepu_auth.h"   /* S3b: ring3 锁屏/登录/首启账户 ABI */
#include "hepu_display.h" /* S3c: 64 位显示信息 ABI */
#include "hepu_systools.h" /* S3d-2: ring3 设备/磁盘/日志/注册表/时钟 ABI */
#include "hepu_weather.h"  /* S3e-2: ring3 受控联网天气拉取 ABI */
#include "hepu_drvupd.h"   /* P3: ring3 受控驱动仓库索引拉取 ABI */
#include "rtc64_api.h" /* S3d-2: 本地时间快照 */
#include "../../shared/drivers/driver_framework.h" /* S3d-2: 驱动列表只读快照 */
#include "acpi_battery.h" /* S3a: 电池/AC 真实读数 */

extern int vga_printf(const char *fmt, ...);
extern int user_process_current_slot(void);
extern int uproc_exec_log_quiet(void);
extern void syscall64_set_fork_snap(uint64_t addr);

int g_running_linux_elf = 0;  /* V0.20.70: 当前是否在运行Linux ABI ELF */

/* S3c-2b: SYS_FB_ACQUIRE 交给桌面的后台缓冲映射。
 * 一次性按运行时模式表里最大的模式预留 VA 容量，之后 SET_MODE 只在
 * 同一段 VA 上换 PTE（旧后台缓冲由 gfx64 退休表回收），不再推进 mmap
 * arena，来回切分辨率也不会泄漏 VA。 */
static uint64_t g_fb_user_va;
static uint64_t g_fb_user_bytes;
static uint64_t g_fb_user_pages;

static void fb_owner_mapping_reset(void)
{
    extern uint64_t user_process_current_pml4(void);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
    extern void mm64_free_user_va(uint64_t start, uint64_t end);
    uint64_t pml4 = user_process_current_pml4();
    if (g_fb_user_va && pml4) {
        for (uint64_t i = 0; i < g_fb_user_pages; i++)
            vmm64_unmap_page(pml4, g_fb_user_va + i * 4096ULL);
    }
    if (g_fb_user_va && g_fb_user_bytes)
        mm64_free_user_va(g_fb_user_va, g_fb_user_va + g_fb_user_bytes);
    g_fb_user_va = 0;
    g_fb_user_bytes = 0;
    g_fb_user_pages = 0;
}

/* 把 owner 的映射重新指向 gfx64 当前的后台缓冲（与当前宽高一致）。
 * 返回 0 成功；-1 表示容量不足或建 PTE 失败。 */
static int fb_owner_remap_current(void)
{
    extern uint64_t user_process_current_pml4(void);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
    extern int64_t mm64_map_phys_internal_at(uint64_t, uint64_t, uint64_t, int);
    extern void gfx64_get_info(int *width, int *height, int *bpp);
    extern uint8_t *gfx64_back_buffer(void);
    extern const fb_desc_t *gfx64_fb_desc(void);
    if (!g_fb_user_va) return -1;
    int w = 0, h = 0, bpp = 0;
    gfx64_get_info(&w, &h, &bpp);
    if (w <= 0 || h <= 0) return -1;
    const fb_desc_t *d = gfx64_fb_desc();
    if (!d) return -1;
    uint64_t src_phys, total;
    if (d->flags & FB_DESC_FLAG_DOUBLE_BUFFERED) {
        uint8_t *bb = gfx64_back_buffer();
        if (!bb) return -1;
        src_phys = (uint64_t)(uintptr_t)bb;
        total = (uint64_t)w * (uint64_t)h * 4ULL;
    } else {
        src_phys = d->phys;
        total = (uint64_t)d->pitch * (uint64_t)d->height;
        if (!total) total = (uint64_t)w * (uint64_t)h * (uint64_t)(d->bpp / 8);
    }
    if (!total) return -1;
    uint64_t pages = (total + 4095ULL) / 4096ULL;
    if (pages * 4096ULL > g_fb_user_bytes) return -1;
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    for (uint64_t i = 0; i < g_fb_user_pages; i++)
        vmm64_unmap_page(pml4, g_fb_user_va + i * 4096ULL);
    if (mm64_map_phys_internal_at(g_fb_user_va, src_phys, total, 3) <= 0) {
        g_fb_user_pages = 0;
        return -1;
    }
    g_fb_user_pages = pages;
    return 0;
}

/* 用户空间访问安全 */
extern int copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int copy_str_from_user(char *kernel_dst, const char *user_src, size_t max_size);
/* V0.54.12(R4): 用户地址窗口校验（含溢出检查），用于危险 syscall 入口 */
extern int hepu_is_user_address(uintptr_t addr, size_t size);

/* OPEN-04 / SEC-04: 高危操作（裸盘读写 / mkfs / reboot）闸口。
 * 原闸口只放行 PID==0（内核 idle 上下文）或安装器白名单。SEC-04 起增加
 * 进程级能力位：进程必须持有对应 cap（且 cap 绑定 uid 未失效）；安装器
 * 在 exec 白名单授予时同时拿到三项 cap，旧白名单保留作为兼容兜底。 */
static inline int syscall_priv_allowed(uint32_t cap)
{
    extern int user_process_get_current_pid(void);
    extern int user_process_is_installer(void);
    int p = user_process_get_current_pid();
    if (p == 0) return 1;
    /* SEC-04: 先走进程 capability 句柄（位图 + uid 绑定），
     * 安装器白名单只作为旧路径兼容兜底。 */
    if (user_process_cred_has_cap(cap)) return 1;
    if (user_process_is_installer()) return 1;
    return 0;
}

/* 安全修复：从用户空间复制路径字符串
 * 旧实现固定拷贝 255/256 字节且不保证 NUL 结尾（超长路径会让后续 strlen/strcpy
 * 越过栈缓冲区），并在字符串靠近映射页末尾时误报 EFAULT。
 * 这里按字符串长度复制、强制 NUL 结尾，超长路径直接拒绝（不静默截断）。 */
static void print_syscall_number(int64_t v);

/* SYS-04a: 相对路径在 syscall 边界统一解析成绝对路径。
 * copy_user_path 是所有 64 位路径类 syscall 的唯一入口，cwd 只在这里拼一次，
 * 后面的 open/stat/unlink/mkdir/exec 不需要各自再认一遍相对路径。 */
static int fs_resolve_user_path(char *dst, size_t dstsz, const char *src);

/* KERNEL_SCOPE §5-5 第 1 步: 去 static —— 搬出去的 fs 业务函数也要用同一份
 * "从用户态拷路径"实现。路径拷贝是 syscall 的边界动作, 归 syscall 层所有，
 * 但实现得跨文件可见。 */
int copy_user_path(char *dst, size_t dstsz, const char *user_path)
{
    if (!dst || dstsz < 2 || !user_path) return -1;
    int n = copy_str_from_user(dst, user_path, dstsz);
    if (n < 0 || (size_t)n >= dstsz - 1) {
        dst[0] = 0;
        return -1;
    }
    if (fs_resolve_user_path(dst, dstsz, dst) < 0) {
        dst[0] = 0;
        return -1;
    }
    return n;
}

/* ============================================================================
 * V0.54.6: SYSCALL_xxx → SYS_xxx 值映射
 * 保留 SYSCALL_xxx 名字（syscall_table 不动），但值改成 syscall.h 统一号。
 * Linux glibc 专用号用 SYS_LNX64_xxx 前缀。
 * ========================================================================== */
#define SYSCALL_MAX     SYS_MAX

/* ---- 赫普 OS 核心 syscall ---- */
#define SYSCALL_WRITE   SYS_WRITE
#define SYSCALL_READ    SYS_READ
#define SYSCALL_OPEN    SYS_OPEN
#define SYSCALL_CLOSE   SYS_CLOSE
#define SYSCALL_EXIT    SYS_EXIT
#define SYSCALL_FORK    SYS_FORK
#define SYSCALL_EXECVE  SYS_EXECVE
#define SYSCALL_GETPID  SYS_GETPID
#define SYSCALL_BRK     SYS_BRK
#define SYSCALL_TIME    SYS_TIME
#define SYSCALL_SLEEP   SYS_SLEEP
#define SYSCALL_IPC_SEND SYS_IPC_SEND
#define SYSCALL_IPC_RECV SYS_IPC_RECV
#define SYSCALL_IPC_QUEUE_CREATE SYS_IPC_QUEUE_CREATE
#define SYSCALL_SHM_CREATE SYS_SHM_CREATE
#define SYSCALL_SHM_ATTACH SYS_SHM_ATTACH
#define SYSCALL_SHM_RELEASE SYS_SHM_RELEASE
#define SYSCALL_LNX64_SHMGET SYS_LNX64_SHMGET
#define SYSCALL_LNX64_SHMAT  SYS_LNX64_SHMAT
#define SYSCALL_LNX64_SHMCTL SYS_LNX64_SHMCTL
#define SYSCALL_GETPPID SYS_GETPPID
#define SYSCALL_UNLINK  SYS_UNLINK
#define SYSCALL_MKDIR   SYS_MKDIR
#define SYSCALL_RMDIR   SYS_RMDIR
#define SYSCALL_LSEEK   SYS_LSEEK
#define SYSCALL_ACCESS  SYS_ACCESS
#define SYSCALL_RENAME  SYS_RENAME
#define SYSCALL_FSTAT   SYS_FSTAT
#define SYSCALL_GETCWD  SYS_GETCWD
#define SYSCALL_KILL    SYS_KILL
#define SYSCALL_READDIR SYS_READDIR
#define SYSCALL_STAT    SYS_STAT
#define SYSCALL_MMAP    SYS_MMAP
#define SYSCALL_MUNMAP  SYS_MUNMAP
#define SYSCALL_MPROTECT SYS_MPROTECT
#define SYSCALL_CHDIR   SYS_CHDIR
#define SYSCALL_MOUNT   SYS_MOUNT
#define SYSCALL_UMOUNT  SYS_UMOUNT
#define SYSCALL_DUP     SYS_DUP
#define SYSCALL_DUP2    SYS_DUP2
#define SYSCALL_GETTIMEOFDAY SYS_GETTIMEOFDAY
#define SYSCALL_WAITPID SYS_WAITPID
#define SYSCALL_PIPE    SYS_PIPE
#define SYSCALL_GETUID  SYS_GETUID
#define SYSCALL_GETGID  SYS_GETGID
#define SYSCALL_GETEUID SYS_GETEUID
#define SYSCALL_GETEGID SYS_GETEGID
#define SYSCALL_SOCKET  SYS_SOCKET
#define SYSCALL_CONNECT SYS_CONNECT
#define SYSCALL_ACCEPT  SYS_ACCEPT
#define SYSCALL_ACCEPT4 SYS_ACCEPT4
#define SYSCALL_BIND    SYS_BIND
#define SYSCALL_LISTEN  SYS_LISTEN
#define SYSCALL_IOCTL   SYS_IOCTL
#define SYSCALL_CHMOD   SYS_CHMOD
#define SYSCALL_CHOWN   SYS_CHOWN
#define SYSCALL_FCNTL   SYS_FCNTL
/* SYSCALL_SEND/SYSCALL_RECV: syscall.h 已有 SYS_SEND=52/SYS_RECV=53，直接用 */

/* ---- 赫普 OS 硬件层（两边共用） ---- */
#define SYSCALL_DISK_READ   SYS_DISK_READ
#define SYSCALL_DISK_WRITE  SYS_DISK_WRITE
#define SYSCALL_REBOOT      SYS_REBOOT
#define SYSCALL_NET_STATS   SYS_NET_STATS
#define SYSCALL_MKFS        SYS_MKFS
/* V0.55.1 修复: 原值 226 与 SYS_MKFS(kernel/include/syscall.h) 撞号,
 * 表内 [SYS_HEPU_PS] 之前的 [SYS_MKFS]=wrap_mkfs 被 [SYSCALL_UMASK]=wrap_umask
 * 静默覆盖 —— 即 mkfs 系统调用实际执行的是 umask。改到空闲号 209。 */
#define SYSCALL_UMASK       209
/* V0.57.8: 用户态线程退出。这里套一层 SYSCALL_ 别名，是为了让
 * tools/gen_syscall_doc.py 能把它解析进 docs/specs/SYSCALL_ABI.md
 * （生成器只认 SYSCALL_xxx 形式；直接写 [SYS_xxx]= 会静默漏登记）。 */
#define SYSCALL_HEPU_THREAD_EXIT   SYS_HEPU_THREAD_EXIT
#define SYSCALL_HEPU_PS            SYS_HEPU_PS
/* OPEN-05: 事件环游标拉取 + RTC 日子命令。套 SYSCALL_ 别名供 gen_syscall_doc.py 登记。 */
#define SYSCALL_EVENT_LOG_PULL     SYS_EVENT_LOG_PULL
/* OPEN-05: 64 位远程 syslog 单发原语。240 号避开本文件已占用的 209（umask）。 */
#define SYSCALL_SYSLOG_SEND        SYS_SYSLOG_SEND
#define SYSCALL_SYSLOG_TCP_SEND    SYS_SYSLOG_TCP_SEND
#define SYSCALL_SYSLOG_TLS_SEND    SYS_SYSLOG_TLS_SEND

/* ---- wait4/creations ---- */
#define SYSCALL_WAIT4       SYS_WAIT4
#define SYSCALL_FCHMOD      SYS_FCHMOD
#define SYSCALL_FCHOWN      SYS_FCHOWN
#define SYSCALL_LCHOWN      SYS_LCHOWN
#define SYSCALL_GETPGRP     SYS_GETPGRP
#define SYSCALL_VFORK       SYS_VFORK
#define SYSCALL_SETUID      SYS_SETUID
#define SYSCALL_SETGID      SYS_SETGID
#define SYSCALL_GETRUSAGE   SYS_GETRUSAGE
#define SYSCALL_RT_SIGRETURN SYS_RT_SIGRETURN
#define SYSCALL_CREAT       SYS_CREAT
#define SYSCALL_LINK        SYS_LINK

/* ---- Linux glibc 专用号（暂不统一，走翻译层） ---- */
#define SYSCALL_SCHED_YIELD   SYS_LNX64_SCHED_YIELD
#define SYSCALL_SETSOCKOPT    SYS_LNX64_SETSOCKOPT
#define SYSCALL_GETSOCKOPT    SYS_LNX64_GETSOCKOPT
#define SYSCALL_GETSOCKNAME   140  /* Linux x86_64 号 */
#define SYSCALL_GETPEERNAME   141
#define SYSCALL_SOCKETPAIR    SYS_LNX64_SOCKETPAIR
#define SYSCALL_CLONE         SYS_CLONE
#define SYSCALL_SENDTO        143
#define SYSCALL_RECVFROM      144
#define SYSCALL_SHUTDOWN      145
#define SYSCALL_SECCOMP       SYS_LNX64_SECCOMP
#define SYSCALL_DUP3          SYS_LNX64_DUP3
#define SYSCALL_SELECT        SYS_LNX64_SELECT
#define SYSCALL_MLOCK         SYS_LNX64_MLOCK
#define SYSCALL_MADVISE       SYS_LNX64_MADVISE
#define SYSCALL_SYSINFO       SYS_LNX64_SYSINFO
#define SYSCALL_ARCH_PRCTL    SYS_LNX64_ARCH_PRCTL
#define SYSCALL_GETDENTS      SYS_LNX64_GETDENTS
#define SYSCALL_SET_TID       SYS_LNX64_SET_TID
#define SYSCALL_SET_ROBUST    SYS_LNX64_SET_ROBUST
#define SYSCALL_RSEQ          SYS_LNX64_RSEQ
#define SYSCALL_READV         SYS_LNX64_READV
static int g_dbg_syscall_trace = 0;
static int g_dbg_syscall_budget = 0;
#define SYSCALL_WRITEV        SYS_LNX64_WRITEV
#define SYSCALL_PSELECT6      SYS_LNX64_PSELECT6
#define SYSCALL_EPOLL_CREATE  SYS_LNX64_EPOLL_CREATE
#define SYSCALL_EPOLL_CTL     SYS_LNX64_EPOLL_CTL
#define SYSCALL_EPOLL_WAIT    SYS_LNX64_EPOLL_WAIT
#define SYSCALL_EVENTFD2      SYS_LNX64_EVENTFD2
#define SYSCALL_CLOCK_GETTIME SYS_LNX64_CLOCK_GETTIME
#define SYSCALL_NEWUNAME      SYS_LNX64_NEWUNAME
#define SYSCALL_FUTEX         SYS_LNX64_FUTEX
#define SYSCALL_GETRANDOM     SYS_LNX64_GETRANDOM
#define SYSCALL_SIGACTION     SYS_LNX64_SIGACTION
#define SYSCALL_SIGPROCMASK   SYS_LNX64_SIGPROCMASK
#define SYSCALL_TGKILL        SYS_LNX64_TGKILL
#define SYSCALL_MREMAP        SYS_LNX64_MREMAP
#define SYSCALL_MSYNC         SYS_LNX64_MSYNC
#define SYSCALL_PRLIMIT       SYS_LNX64_PRLIMIT
#define SYSCALL_OPENAT        SYS_LNX64_OPENAT
#define SYSCALL_READLINK      SYS_LNX64_READLINK
#define SYSCALL_CLOCK_GETRES  SYS_LNX64_CLOCK_GETRES
#define SYSCALL_CLOCK_NANOSLEEP SYS_LNX64_CLOCK_NANOSLEEP
#define SYSCALL_NEWFSTATAT    SYS_LNX64_NEWFSTATAT
#define SYSCALL_PREAD         SYS_LNX64_PREAD
#define SYSCALL_CLONE3        SYS_LNX64_CLONE3
#define SYSCALL_PIPE2         159

/* P2-7: 撞号在编译期失败（见头文件；Makefile 开启 -Werror=override-init）。 */
#include "syscall_num_check.h"


/* V0.20.45: Linux 兼容 errno 常量 (集中定义, 不散落) */
#define HEPU_EPERM    (-1)
#define HEPU_ENOENT   (-2)
#define HEPU_ESRCH    (-3)
#define HEPU_EINTR    (-4)
#define HEPU_EIO      (-5)
#define HEPU_EBADF    (-9)
#define HEPU_ECHILD   (-10)
#define HEPU_EAGAIN   (-11)
#define HEPU_ENOMEM   (-12)
#define HEPU_EACCES   (-13)
#define HEPU_EFAULT   (-14)
#define HEPU_EBUSY    (-16)
#define HEPU_EEXIST   (-17)
#define HEPU_ENOTDIR  (-20)
#define HEPU_EISDIR   (-21)
#define HEPU_EINVAL   (-22)
#define HEPU_ENFILE   (-23)
#define HEPU_EMFILE   (-24)
#define HEPU_ENOSPC   (-28)
#define HEPU_EPIPE    (-32)
#define HEPU_ERANGE   (-34)
#define HEPU_ENOSYS   (-38)

#define MAX_FILES 256

extern void vga_puts(const char *s);
extern void vga_putchar(char c);
extern void vga_put_hex(uint64_t val);

/* 用户态 stdout/stderr 的串口镜像必须和内核 vga_puts 共用同一把打印锁，
 * 否则 SMP 下 residentd 的 tick 会逐字节插进 shell 提示符，形成
 * `hepu@os:[R~$ ESIDENT]`，让串口 harness 认不出提示符。按整块 write
 * 持有锁，避免只锁单个字符时仍然逐字符交错。 */
extern uint64_t print_lock_acquire(void);
extern void print_lock_release(uint64_t flags);
static void console_write_user_buf(const char *buf, uint32_t count)
{
    extern void syscall_serial_out(uint8_t c);
    /* 大块 write 不能整段关中断做 VGA 渲染；按 256B 分段，每段仍完整
     * 持有打印锁，足够保证跨核输出不会插进一段提示符/一行日志。 */
    const uint32_t chunk = 256;
    for (uint32_t off = 0; off < count; ) {
        uint32_t n = count - off;
        if (n > chunk) n = chunk;
        uint64_t flags = print_lock_acquire();
        for (uint32_t i = 0; i < n; i++) {
            uint8_t ch = (uint8_t)buf[off + i];
            vga_putchar((char)ch);
            if (ch == '\n') syscall_serial_out('\r');
            syscall_serial_out(ch);
        }
        print_lock_release(flags);
        off += n;
    }
}
extern int ext2_64_read_file(const char *path, uint8_t *buf, int max_size);
extern int ext2_64_write_file(const char *path, const uint8_t *data, int size);
extern int ext2_64_create_file(const char *path);
extern int ext2_64_stat(const char *path, uint32_t *size, uint8_t *isdir);
extern int ext2_64_rename(const char *oldpath, const char *newpath);

/* 文件描述符表 */
typedef struct {
    int used;
    char path[256];
    int offset;        /* 旧镜像字段，offset 真源在 open_desc_t，见 SYS-04a */
    int mode;  /* 0=read, 1=write, 2=read/write */
    int is_pipe;       /* V0.20.18: 是否管道 */
    int pipe_buf;      /* pipe buffer id */
    int desc;          /* SYS-04a: open file description 下标，-1=无 */
    int fd_flags;      /* SYS-04a: FD_CLOEXEC 等 fd 级标志 */
    int status_flags;  /* SYS-04a: O_NONBLOCK 等 status flag */
} sys_file_t;

/* SYS-04a: dup() 必须共享同一个 open file description 的 offset，而不是复制
 * 一份 offset。fd 表项只保存 desc 下标；desc 带引用计数，最后一个 close 释放。
 * 表大小与 fd 表总槽位一致，静态分配，避免 syscall 路径再引入分配失败分支。 */
typedef struct {
    int used;
    int refs;
    int offset;
} open_desc_t;

/* V0.20.18: 简单管道缓冲 */
#define MAX_PIPES 8
#define PIPE_BUF_SIZE 4096
typedef struct {
    int used;
    uint32_t gen;              /* 槽位每次分配递增，回滚时识别槽位是否被复用 */
    uint8_t data[PIPE_BUF_SIZE];
    int head, tail;
    int readers, writers;
} pipe_t;
static pipe_t g_pipes[MAX_PIPES];
static uint32_t g_pipe_gen;

/* 安全修复：文件描述符表按用户进程槽位隔离。
 * 旧实现是全局单表，任意进程可对其他进程打开的 fd 做 read/write/close/lseek。
 * 下标 = 当前用户进程槽位（user_process.c 的 MAX_USER_PROCS=44），最后一张表给
 * "无当前用户进程"（内核上下文）。fork 子线程共享父进程的槽位，行为与之前一致。 */
#define MAX_FD_TABLES 45 /* P2-2 S2e-2: 44 用户进程槽 + 1 个无槽回退表（与 MAX_USER_PROCS 对齐） */
#define MAX_OPEN_DESCS (MAX_FD_TABLES * MAX_FILES)
extern int user_process_get_current_slot(void);
static sys_file_t sys_files_tbl[MAX_FD_TABLES][MAX_FILES];
static open_desc_t g_open_descs[MAX_OPEN_DESCS];

/* SYS-04a: 每进程槽位一个 cwd。进程槽位释放时由 syscall_fd_table_reset
 * 一并复位，避免槽位复用把上一个进程的 cwd 带给下一个进程。 */
static char g_cwd[MAX_FD_TABLES][256];
static spinlock_t g_cwd_lock;

static inline int fd_table_index(void)
{
    int slot = user_process_get_current_slot();
    return (slot >= 0 && slot < MAX_FD_TABLES - 1) ? slot : MAX_FD_TABLES - 1;
}
#define sys_files (sys_files_tbl[fd_table_index()])


/* SB-11: fd 表锁（表级，irqsave）。
 * 旧行为：open 的「找空槽 + 写字段」没有互斥，两核同时 open 会拿到同一 fd，
 * 后写者覆盖前者的 path/mode/offset —— 表现为一个进程读到另一个进程的文件；
 * close 的 used=0 与并发 read/write 撞车会读到已被复用的槽。
 * 只锁表本身，ext2 IO 与 copy_to_user 一律在锁外做（持锁做 IO 会把别的核
 * 的 open/close 一起堵住，且 copy_to_user 缺页会带着锁进异常路径）。 */
static spinlock_t g_fd_lock;
static spinlock_t g_pipe_lock;
/* R3-7: 裸盘读写原来靠"syscall 不会重入"的单核假设，缓冲是文件级 static。
 * 多核下两个 CPU 同时进来会互相覆盖，直接串行化，代价可忽略。
 * readdir 的 static 表已撤，枚举缓冲改为调用期 kmalloc，不再需要全局锁。 */
static spinlock_t g_disk_lock;
static volatile int g_fd_lock_holder = -1;   /* 诊断：持锁时的 fd 表下标 */

/* P0-4: 管道 fd 引用计数。fd 表复制/dup 时加一，close/槽位 reset 时减一；
 * readers/writers 同时归零才回收管道槽。调用方不得持有 g_pipe_lock。 */
static void pipe_ref_locked(int pipe_buf, int mode, int delta)
{
    if (pipe_buf < 0 || pipe_buf >= MAX_PIPES) return;
    uint64_t pf = spinlock_lock_irqsave(&g_pipe_lock);
    pipe_t *p = &g_pipes[pipe_buf];
    if (p->used) {
        if (mode == 0) p->readers += delta;
        else p->writers += delta;
        if (p->readers < 0) p->readers = 0;
        if (p->writers < 0) p->writers = 0;
        if (p->readers <= 0 && p->writers <= 0) {
            p->used = 0;
            p->head = p->tail = 0;
        }
    }
    spinlock_unlock_irqrestore(&g_pipe_lock, pf);
}

/* SYS-04a: open file description 的分配 / 释放。调用方必须已持有 g_fd_lock。 */
static int open_desc_alloc_locked(void)
{
    for (int i = 0; i < MAX_OPEN_DESCS; i++) {
        if (!g_open_descs[i].used) {
            g_open_descs[i].used = 1;
            g_open_descs[i].refs = 1;
            g_open_descs[i].offset = 0;
            return i;
        }
    }
    return -1;
}

static void open_desc_get_locked(int desc)
{
    if (desc >= 0 && desc < MAX_OPEN_DESCS && g_open_descs[desc].used)
        g_open_descs[desc].refs++;
}

static void open_desc_put_locked(int desc)
{
    if (desc < 0 || desc >= MAX_OPEN_DESCS || !g_open_descs[desc].used) return;
    if (--g_open_descs[desc].refs <= 0) {
        g_open_descs[desc].used = 0;
        g_open_descs[desc].refs = 0;
        g_open_descs[desc].offset = 0;
    }
}

static int fd_offset_get_locked(int ti, int fd)
{
    if (fd < 0 || fd >= MAX_FILES) return 0;
    int desc = sys_files_tbl[ti][fd].desc;
    if (desc >= 0 && desc < MAX_OPEN_DESCS && g_open_descs[desc].used)
        return g_open_descs[desc].offset;
    return sys_files_tbl[ti][fd].offset;
}

static int fd_offset_set_locked(int ti, int fd, int off)
{
    if (fd < 0 || fd >= MAX_FILES) return -1;
    int desc = sys_files_tbl[ti][fd].desc;
    if (desc >= 0 && desc < MAX_OPEN_DESCS && g_open_descs[desc].used) {
        g_open_descs[desc].offset = off;
        return 0;
    }
    sys_files_tbl[ti][fd].offset = off;
    return 0;
}

static void fd_release_desc_locked(int ti, int fd)
{
    if (fd < 0 || fd >= MAX_FILES) return;
    if (sys_files_tbl[ti][fd].is_pipe) {
        pipe_ref_locked(sys_files_tbl[ti][fd].pipe_buf, sys_files_tbl[ti][fd].mode, -1);
        sys_files_tbl[ti][fd].is_pipe = 0;
        sys_files_tbl[ti][fd].pipe_buf = -1;
    }
    open_desc_put_locked(sys_files_tbl[ti][fd].desc);
    sys_files_tbl[ti][fd].desc = -1;
}

/* 64 位 busy 判定：路径相等或位于 path/ 前缀之下即视为被打开。
 * 只读扫描全部进程槽位的 fd 表，不改动状态；umount 前由 admin 调用。 */
int syscall64_fd_path_busy(const char *path)
{
    if (!path || !*path) return 0;
    size_t plen = strlen(path);
    int busy = 0;

    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    for (int ti = 0; ti < MAX_FD_TABLES && !busy; ti++) {
        for (int fd = 0; fd < MAX_FILES; fd++) {
            const char *p = sys_files_tbl[ti][fd].path;
            if (!sys_files_tbl[ti][fd].used || !p[0]) continue;
            if (strncmp(p, path, plen) == 0 &&
                (p[plen] == '\0' || p[plen] == '/')) {
                busy = 1;
                break;
            }
        }
    }
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return busy;
}

/* 进程退出/被终止时清空该槽位的 fd 表（由 user_process_release 调用） */
void syscall_fd_table_reset(int slot)
{
    if (slot < 0 || slot >= MAX_FD_TABLES - 1) return;
    /* C6: 进程退出/槽位复用前释放该槽持有的 EVIOCGRAB。 */
    { extern void inputdev64_release_slot(int slot); inputdev64_release_slot(slot); }
    /* SB-11: 复位与并发使用互斥（该槽已被判死，但另一核可能还在 close 路上） */
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    for (int i = 0; i < MAX_FILES; i++) {
        fd_release_desc_locked(slot, i);
        sys_files_tbl[slot][i].used = 0;
        sys_files_tbl[slot][i].is_pipe = 0;
        sys_files_tbl[slot][i].pipe_buf = -1;
        sys_files_tbl[slot][i].fd_flags = 0;
        sys_files_tbl[slot][i].status_flags = 0;
    }
    spinlock_unlock_irqrestore(&g_fd_lock, f);

    uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
    g_cwd[slot][0] = '/';
    g_cwd[slot][1] = 0;
    spinlock_unlock_irqrestore(&g_cwd_lock, cf);
}

/* M2-07: fork/exec 的 fd 继承。fd 表按用户槽位隔离后，子进程拿到的是一张空表，
 * popen 传给 dash 的管道 fd、dash 传给 xkbcomp 的 stdin/stdout 全部丢失。
 * 复制表项：非管道项对 open file description 加引用（共享 offset），管道项共享
 * pipe_buf（沿用同一环形缓冲）。 */
void syscall_fd_table_copy(int from_slot, int to_slot)
{
    if (from_slot < 0 || from_slot >= MAX_FD_TABLES - 1) return;
    if (to_slot < 0 || to_slot >= MAX_FD_TABLES - 1) return;
    if (from_slot == to_slot) return;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    for (int i = 0; i < MAX_FILES; i++) {
        if (sys_files_tbl[to_slot][i].used && sys_files_tbl[to_slot][i].is_pipe) {
            pipe_ref_locked(sys_files_tbl[to_slot][i].pipe_buf, sys_files_tbl[to_slot][i].mode, -1);
        }
        sys_files_tbl[to_slot][i] = sys_files_tbl[from_slot][i];
        if (sys_files_tbl[to_slot][i].used) {
            if (sys_files_tbl[to_slot][i].is_pipe)
                pipe_ref_locked(sys_files_tbl[to_slot][i].pipe_buf, sys_files_tbl[to_slot][i].mode, +1);
            else
                open_desc_get_locked(sys_files_tbl[to_slot][i].desc);
        }
    }
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
    for (int i = 0; i < 256; i++) g_cwd[to_slot][i] = g_cwd[from_slot][i];
    g_cwd[to_slot][255] = 0;
    spinlock_unlock_irqrestore(&g_cwd_lock, cf);
}

static int syscall_initialized = 0;

static void sys_memcpy(void *dst, const void *src, int n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    for (int i = 0; i < n; i++) d[i] = s[i];
}

/* SB-11: 在锁内取一份 fd 槽位快照，返回后调用方不再触碰表。
 * 0 = 槽位有效；-1 = fd 越界或未使用。 */
static int fd_snapshot(int fd, char *path, size_t pathsz, int *mode, int *is_pipe, int *pipe_buf)
{
    if (fd < 0 || fd >= MAX_FILES) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int ok = 0;
    if (sys_files_tbl[ti][fd].used) {
        ok = 1;
        if (path && pathsz > 0) { size_t pn = pathsz < 256 ? pathsz : 256; sys_memcpy(path, sys_files_tbl[ti][fd].path, (int)pn); path[pn - 1] = 0; }
        if (mode) *mode = sys_files_tbl[ti][fd].mode;
        if (is_pipe) *is_pipe = sys_files_tbl[ti][fd].is_pipe;
        if (pipe_buf) *pipe_buf = sys_files_tbl[ti][fd].pipe_buf;
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return ok ? 0 : -1;
}

/* §5-5 第 5 批: fd 快照与 offset 回写（read/write 切出去的边界）。
 *
 * 这两件事必须留在 syscall 层, 因为它们碰的是 static 的 sys_files_tbl
 * 和 g_fd_lock。切出去的文件只拿到一份结构体拷贝, 不拿到表。
 *
 * 为什么快照一次取全, 而不是开几个窄接口: 第 2/3/4 批各自只要一个字段,
 * 分着取没问题; read/write 要同时用 path/mode/is_pipe/pipe_buf/offset,
 * 分五次去取, 中间夹一个并发 close 就会拼出"路径来自 A、offset 来自 B"
 * 的缝合快照 —— 那种错误比越界更难查。 */
int fs_fd_snapshot(int fd, fs_fd_info_t *out)
{
    if (fd < 0 || fd >= MAX_FILES || !out) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int ok = 0;
    if (sys_files_tbl[ti][fd].used) {
        ok = 1;
        sys_memcpy(out->path, sys_files_tbl[ti][fd].path, 256);
        out->path[255] = 0;
        out->mode    = sys_files_tbl[ti][fd].mode;
        out->is_pipe = sys_files_tbl[ti][fd].is_pipe;
        out->pipe_buf = sys_files_tbl[ti][fd].pipe_buf;
        out->offset  = (int64_t)fd_offset_get_locked(ti, fd);
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return ok ? 0 : -1;
}

int fs_fd_set_offset(int fd, int64_t off)
{
    if (fd < 0 || fd >= MAX_FILES) return -1;
    /* 与 sys_lseek 同一口径: 负值与 >2G 一律拒绝。
     * sys_file_t.offset 是 int, 不校验就直接截断会得到负数, 下次 read
     * 会从 file_buf 之前的内核内存读出来拷给用户。 */
    if (off < 0 || off > 0x7FFFFFFF) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int ok = 0;
    if (sys_files_tbl[ti][fd].used && !sys_files_tbl[ti][fd].is_pipe) {
        fd_offset_set_locked(ti, fd, (int)off);
        ok = 1;
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return ok ? 0 : -1;
}

/* §5-5 第 2 批: 给 fs_stat_sys.c 的最小 fd → 路径查询。
 *
 * 只暴露"这条 fd 指向哪个路径"这一件事, 不暴露表本身。理由见 fs_sys.h:
 * 表下标依赖当前用户进程槽位、访问要过 g_fd_lock、锁内还要维护
 * g_fd_lock_holder 诊断变量 —— 把表 extern 出去等于让每个切出去的文件
 * 都复制一遍这套认知。锁在这里取, 返回后调用方拿到的是一份路径拷贝。 */
int fs_fd_get_path(int fd, char *out, size_t outsz)
{
    if (!out || outsz == 0) return -1;
    return fd_snapshot(fd, out, outsz, 0, 0, 0);
}

static int sys_strlen(const char *s) {
    int i = 0;
    while (s[i]) i++;
    return i;
}

/* SYS-04a: 把 cwd + 用户路径拼成绝对路径，并消掉 "." / ".." / 重复斜杠。
 * 入口路径已经在 copy_user_path 里按 256 字节上限校验，这里 full 用 512
 * 足够容纳 cwd(255) + 相对路径(255) + 分隔符。返回 -1 表示路径为空或结果
 * 超过目标缓冲；调用方统一映射为 EFAULT/ENOENT。 */
static int fs_resolve_user_path(char *dst, size_t dstsz, const char *src)
{
    char full[512];
    size_t fi = 0;
    char cwd[256];
    int ti;
    int have_cwd = 0;

    if (!dst || dstsz < 2 || !src || !src[0]) return -1;

    /* 先拷贝 cwd，再释放锁；后续归一化不持锁，避免路径解析拖住 chdir。 */
    if (syscall_initialized) {
        ti = fd_table_index();
        uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
        int n = 0;
        while (g_cwd[ti][n] && n < 255) { cwd[n] = g_cwd[ti][n]; n++; }
        cwd[n] = 0;
        have_cwd = 1;
        spinlock_unlock_irqrestore(&g_cwd_lock, cf);
    }
    if (!have_cwd || cwd[0] != '/') {
        cwd[0] = '/';
        cwd[1] = 0;
    }

    if (src[0] == '/') {
        while (src[fi] && fi + 1 < sizeof(full)) { full[fi] = src[fi]; fi++; }
    } else {
        size_t ci = 0;
        while (cwd[ci] && fi + 1 < sizeof(full)) { full[fi++] = cwd[ci++]; }
        if (fi + 1 < sizeof(full)) full[fi++] = '/';
        size_t si = 0;
        while (src[si] && fi + 1 < sizeof(full)) { full[fi++] = src[si++]; }
        if (src[si]) return -1;
    }
    if (fi + 1 >= sizeof(full)) return -1;
    full[fi] = 0;

    /* 归一化：输出永远以 '/' 开头；".." 回退到上一级，根目录的 ".." 保持根。 */
    size_t o = 0;
    if (dstsz < 2) return -1;
    dst[o++] = '/';
    const char *p = full;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t n = (size_t)(p - start);
        if (n == 1 && start[0] == '.') continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            while (o > 1 && dst[o - 1] != '/') o--;
            if (o > 1) o--;
            continue;
        }
        if (o > 1) {
            if (o + 1 >= dstsz) return -1;
            dst[o++] = '/';
        }
        if (o + n >= dstsz) return -1;
        for (size_t i = 0; i < n; i++) dst[o++] = start[i];
    }
    dst[o] = 0;
    return 0;
}

/* 初始化系统调用 */
void syscall64_full_init(void)
{
    spinlock_init(&g_fd_lock);
    spinlock_init(&g_pipe_lock);
    spinlock_init(&g_cwd_lock);
    for (int t = 0; t < MAX_FD_TABLES; t++) {
        for (int i = 0; i < MAX_FILES; i++) {
            sys_files_tbl[t][i].used = 0;
            sys_files_tbl[t][i].desc = -1;
            sys_files_tbl[t][i].fd_flags = 0;
            sys_files_tbl[t][i].status_flags = 0;
        }
        g_cwd[t][0] = '/';
        g_cwd[t][1] = 0;
    }
    for (int i = 0; i < MAX_OPEN_DESCS; i++) {
        g_open_descs[i].used = 0;
        g_open_descs[i].refs = 0;
        g_open_descs[i].offset = 0;
    }
    /* P3-6: VFS 抽象层挂载表初始化（后端 lookup 在调用时才检查 ext2 是否挂载，
     * 顺序不依赖此处先于 ext2 mount）。 */
    { vfs64_init(); }

    syscall_initialized = 1;
    vga_puts("[SYSCALL64] Full syscall interface initialized\n");
}

/* sys_write
 *
 * §5-5 第 5 批: 这里只剩分流。真文件的写语义在 fs_rw_sys.c 的 fs_do_write。
 * 留下的两个分支都不属于文件系统: fd 1/2 是终端(串口镜像), 管道是 IPC。
 */
static int64_t sys_write(int fd, const char *buf, int count)
{
    if (count <= 0) return 0;
    /* 不在入口截断 count：普通文件的 write 语义由 fs_do_write 分块写满；
     * 终端/管道等字符路径各自在分支内限制单次搬运缓冲。 */

    /* epoll/eventfd 分流：epfd 不允许 write（误用返回 EINVAL）；eventfd 走计数器。 */
    int kind = epoll64_fd_kind(fd);
    if (kind == EPOLL_FD_KIND_EPOLL) return HEPU_EINVAL;
    if (kind == EPOLL_FD_KIND_EVENTFD) return eventfd64_write(fd, buf, count);

    /* stdout/stderr: 仅在 fd 表里没有重定向时逐字节镜像到 VGA 与串口。
     * dup2 把 popen 管道接到 1/2 上以后必须走下面的管道分支。 */
    if ((fd == 1 || fd == 2) && !sys_files_tbl[fd_table_index()][fd].used) {
        extern void *kmalloc(uint32_t size);
        extern void kfree(void *ptr);
        int off = 0;
        while (off < count) {
            int n = count - off;
            if (n > 4096) n = 4096;
            uint8_t *kernel_buf = (uint8_t *)kmalloc((uint32_t)n);
            if (!kernel_buf) return off > 0 ? off : -1;
            if (copy_from_user(kernel_buf, buf + off, (size_t)n) != 0) {
                kfree(kernel_buf);
                return off > 0 ? off : -1;
            }
            console_write_user_buf((const char *)kernel_buf, (uint32_t)n);
            kfree(kernel_buf);
            off += n;
        }
        return count;
    }

    /* socket fd：Linux 的 write() 对 socket 也合法，走内核 loopback 队列。 */
    { extern int socket64_is_socket(int);
      extern int socket64_send(int, const void *, int, int);
      if (socket64_is_socket(fd)) return socket64_send(fd, buf, count, 0); }

    /* 一次快照: 分流判断(is_pipe)和随后的语义调用必须看同一份视图 */
    fs_fd_info_t fi;
    if (fs_fd_snapshot(fd, &fi) != 0) return -1;

    /* C6: sysfs 全部只读；写任何 /sys/ 路径返回 EROFS。 */
    {
        extern int sysfs64_is_sys_path(const char *path);
        if (sysfs64_is_sys_path(fi.path)) return -30;
    }

    /* M2-07: /dev/null 丢弃写 */
    if (fi.path[0]=='/' && fi.path[1]=='d' && fi.path[2]=='e' && fi.path[3]=='v' &&
        fi.path[4]=='/' && fi.path[5]=='n' && fi.path[6]=='u' && fi.path[7]=='l' &&
        fi.path[8]=='l' && fi.path[9]==0) return count;

    /* C3: OSS /dev/dsp 播放写入。 */
    {
        extern int dsp64_is_path(const char *path);
        extern int64_t dsp64_write(const void *ubuf, int64_t count);
        if (dsp64_is_path(fi.path)) return dsp64_write(buf, count);
    }

    /* 管道写（锁只保护 head/tail 与缓冲搬运） */
    if (fi.is_pipe) {
        if (fi.pipe_buf < 0 || fi.pipe_buf >= MAX_PIPES) return -1;
        extern void *kmalloc(uint32_t size);
        extern void kfree(void *ptr);
        int want = count > PIPE_BUF_SIZE ? PIPE_BUF_SIZE : count;
        uint8_t *kernel_buf = (uint8_t *)kmalloc((uint32_t)want);
        if (!kernel_buf) return -1;
        if (copy_from_user(kernel_buf, buf, (size_t)want) != 0) {
            kfree(kernel_buf);
            return -1;
        }
        pipe_t *p = &g_pipes[fi.pipe_buf];
        uint64_t pf = spinlock_lock_irqsave(&g_pipe_lock);
        int written = 0;
        for (int i = 0; i < want; i++) {
            int next = (p->tail + 1) % PIPE_BUF_SIZE;
            if (next == p->head) break;  /* 满 */
            p->data[p->tail] = kernel_buf[i];
            p->tail = next;
            written++;
        }
        spinlock_unlock_irqrestore(&g_pipe_lock, pf);
        kfree(kernel_buf);
        return written;
    }

    /* 真文件 —— 语义在 fs_rw_sys.c */
    return fs_do_write(fd, &fi, buf, count);
}

/* sys_read
 *
 * §5-5 第 5 批: 同样只剩分流。真文件的读语义在 fs_rw_sys.c 的 fs_do_read。
 * stdin(键盘)与管道(IPC)留在这一层。
 */
/* stdin 统一泵：SYS_READ(0) 阻塞期间桌面主循环不在跑，不能指望它替我们
 * 轮询输入设备。这里每次取字符前主动泵一次 8042 与 XHCI：
 *  - 8042：QEMU/部分固件下 IRQ1 在 ring3 不触发，键值只堆在输出缓冲；
 *  - XHCI：QEMU 默认 usb-kbd 的 HID 报告只在 xhci64_poll 里搬运。
 * 先取 USB 队列（usb-kbd 优先，与桌面 SYS_INPUT_POLL 口径一致），再回落 PS/2。
 * 只泵 XHCI 不调完整 usb64_poll：后者从 syscall 重入会卡 UHCI/EHCI 等传输事件。 */
static int stdin_poll_getchar(void)
{
    extern int keyboard64_haschar(void);
    extern int keyboard64_getchar(void);
    extern void keyboard64_poll(void);
    extern int usb64_kbd_haschar(void);
    extern int usb64_kbd_getchar(void);
    extern int xhci64_present(void);
    extern void xhci64_poll(void);
    extern void xhci64_kbd_flush(void);

    keyboard64_poll();
    if (xhci64_present()) {
        xhci64_poll();
        xhci64_kbd_flush();
    }
    if (usb64_kbd_haschar()) return usb64_kbd_getchar();
    if (keyboard64_haschar()) return keyboard64_getchar();
    return -1;
}

static int64_t sys_read(int fd, char *buf, int count)
{
    if (count <= 0) return 0;
    /* 不在入口截断 count：普通文件由 fs_do_read 分块读满；
     * 字符/管道/伪文件分支各自限制单次缓冲。 */

    /* epoll/eventfd 分流：epfd 不允许 read（误用返回 EINVAL）；eventfd 走计数器。 */
    int kind = epoll64_fd_kind(fd);
    if (kind == EPOLL_FD_KIND_EPOLL) return HEPU_EINVAL;
    if (kind == EPOLL_FD_KIND_EVENTFD) return eventfd64_read(fd, buf, count);

    /* fd 0 只有在当前槽位 fd 表里没有占用时才当作“控制台 stdin”。dup2 把
     * popen 管道接到 0 上以后，fd 0 是一个真实管道 fd，必须走表。 */
    if (fd == 0 && !sys_files_tbl[fd_table_index()][0].used) {  /* stdin - 从键盘缓冲区读取 */
        extern void user_process_stdin_wait_begin(void);
        extern void user_process_stdin_wait_end(void);
        int read_count = 0;
        /* 阻塞等待至少一个字符。
         * syscall 入口是 cli 状态，直接 hlt 会永久睡死（实测 RFL=0x86，IF=0）：
         * 键盘 IRQ 与定时器都进不来，缓冲区永远不会有新字符。
         * 只在 hlt 期间开中断，醒来立刻 cli 恢复 syscall 上下文，再轮询取键。
         * 等待期间给看门狗打 stdin_waiting 标记，交互空闲不能被当成死循环强杀。 */
        int c;
        user_process_stdin_wait_begin();
        while ((c = stdin_poll_getchar()) < 0) {
            /* C2 OPEN-C2-02: 远程 worker 停在阻塞 stdin 读时响应 owner 退出；
             * 必须先结束 stdin_waiting 标记再丢弃线程。 */
            {
                extern int uthread_remote_cancel_pending(void);
                extern int uthread_remote_cancel_self(void);
                if (uthread_remote_cancel_pending()) {
                    user_process_stdin_wait_end();
                    (void)uthread_remote_cancel_self();
                }
            }
            /* M5-00: 32 位多线程进程（Steam 控制台线程）无输入时若在 CPU0 上
             * sti;hlt 死等，会独占内核上下文饿死同进程所有 32 位线程。
             * 无交互终端时按 EOF 返回，让该控制台线程自行退出。 */
            extern int uthread_has_siblings(void);
            if (uthread_has_siblings()) {
                user_process_stdin_wait_end();
                return 0;
            }
            asm volatile("sti; hlt; cli" ::: "memory");
        }
        user_process_stdin_wait_end();
        /* 读取可用字符（最多count个） */
        while (read_count < count && c >= 0) {
            /* 安全：复制到用户空间 */
            if (copy_to_user(buf + read_count, &c, 1) != 0) {
                return -1;
            }
            read_count++;
            /* 遇到换行停止（行缓冲） */
            if (c == '\n') break;
            c = stdin_poll_getchar();
        }
        return read_count;
    }

    /* socket fd：read() 从收队列取数据。尊重 O_NONBLOCK：Dpip 等用户态
     * 协议栈会先设非阻塞做 drain，若这里强制阻塞会在读完一帧后卡死。 */
    { extern int socket64_is_socket(int);
      extern int socket64_recv(int, void *, int, int);
      if (socket64_is_socket(fd)) return socket64_recv(fd, buf, count, 0); }

    /* 一次快照：分流判断与语义调用看同一份视图 */
    fs_fd_info_t fi;
    if (fs_fd_snapshot(fd, &fi) != 0) return -1;

    /* M2-07: /dev/null 读永远 EOF */
    if (fi.path[0]=='/' && fi.path[1]=='d' && fi.path[2]=='e' && fi.path[3]=='v' &&
        fi.path[4]=='/' && fi.path[5]=='n' && fi.path[6]=='u' && fi.path[7]=='l' &&
        fi.path[8]=='l' && fi.path[9]==0) return 0;

    /* /dev/urandom、/dev/random、/dev/srandom：内核 CSPRNG 填充（OpenSSL 初始化用） */
    {
        static const char *rngs[3] = { "/dev/urandom", "/dev/random", "/dev/srandom" };
        int is_rng = 0;
        for (int ri = 0; ri < 3 && !is_rng; ri++) {
            const char *w = rngs[ri], *p2 = fi.path; int same = 1;
            while (*w || *p2) { if (*w != *p2) { same = 0; break; } w++; p2++; }
            if (same) is_rng = 1;
        }
        if (is_rng) {
            extern int csprng_get_bytes(uint8_t *buffer, uint32_t n);
            uint8_t kb[512];
            int want = count > (int)sizeof(kb) ? (int)sizeof(kb) : count;
            if (want <= 0) return 0;
            if (csprng_get_bytes(kb, (uint32_t)want) != 0) return -1;
            if (copy_to_user((void *)buf, kb, (size_t)want) != 0) return -1;
            return want;
        }
    }

    /* M2-07 诊断：/dev/ttyS0、/dev/console 的写入直送 VGA+串口镜像。
     * Xorg 的 -logfile 需要可写字符设备，ext2 文件写不落盘，拿不到日志。 */
    {
        const char *p = fi.path;
        int is_ser = 0;
        if (p[0]=='/'&&p[1]=='d'&&p[2]=='e'&&p[3]=='v'&&p[4]=='/') {
            if (p[5]=='t'&&p[6]=='t'&&p[7]=='y'&&p[8]=='S'&&p[9]=='0'&&p[10]==0) is_ser = 1;
            if (p[5]=='c'&&p[6]=='o'&&p[7]=='n'&&p[8]=='s'&&p[9]=='o'&&p[10]=='l'&&p[11]=='e'&&p[12]==0) is_ser = 1;
        }
        if (is_ser) {
            extern void *kmalloc(uint32_t size);
            extern void kfree(void *ptr);
            extern void console_write_user_buf(const char *s, uint32_t n);
            int off = 0;
            while (off < count) {
                int n = count - off;
                if (n > 4096) n = 4096;
                uint8_t *kb = (uint8_t *)kmalloc((uint32_t)n);
                if (!kb) return off > 0 ? off : -1;
                if (copy_from_user(kb, buf + off, (size_t)n) != 0) { kfree(kb); return off > 0 ? off : -1; }
                console_write_user_buf((const char *)kb, (uint32_t)n);
                kfree(kb);
                off += n;
            }
            return count;
        }
    }

    /* C6: 最小 sysfs 输入属性（只读，按 offset 现算）。 */
    {
        extern int sysfs64_id(const char *path);
        extern int sysfs64_read(const char *path, int offset, char *ubuf, int count);
        if (sysfs64_id(fi.path) > 0) {
            int soff = fi.offset < 0 ? 0 : (int)fi.offset;
            int sn = sysfs64_read(fi.path, soff, buf, count);
            if (sn > 0) fs_fd_set_offset(fd, soff + sn);
            return sn;
        }
    }

    /* M1-03: /proc 伪文件（cpuinfo/self/maps/self/stat/uptime）。
     * 内容按 offset 现算，读完推进 fd offset。 */
    if (fi.path[0] == '/' && fi.path[1] == 'p' && fi.path[2] == 'r' &&
        fi.path[3] == 'o' && fi.path[4] == 'c' && fi.path[5] == '/') {
        extern int proc64_id(const char *path);
        extern int proc64_read(const char *path, int offset, char *ubuf, int count);
        if (proc64_id(fi.path) > 0) {
            int poff = fi.offset < 0 ? 0 : (int)fi.offset;
            int pn = proc64_read(fi.path, poff, buf, count);
            if (pn > 0) fs_fd_set_offset(fd, poff + pn);
            return pn;
        }
    }

    /* M2-04b: /dev/tty0 / /dev/tty —— 原始扫描码流（K_MEDIUMRAW 语义）。
     * SDL 1.2 fbcon 不读 evdev，它把控制台设成 K_MEDIUMRAW 后直接 read(2)
     * set-1 扫描码（断码位 0x80、E0 前缀原样）。没有这条，SDL 的键盘永远空。 */
    {
        extern void keyboard64_poll(void);
        extern int keyboard64_raw_read(char *buf, int count);
        const char *p = fi.path;
        int is_tty = (p[0]=='/' && p[1]=='d' && p[2]=='e' && p[3]=='v' && p[4]=='/' &&
                      p[5]=='t' && p[6]=='t' && p[7]=='y' &&
                      (p[8] == 0 || (p[8] == '0' && p[9] == 0)));
        if (is_tty) {
            int nonblock = (sys_files_tbl[fd_table_index()][fd].status_flags & 0x800) ? 1 : 0;
            for (;;) {
                { extern void uthread_remote_cancel_point(void);
                  uthread_remote_cancel_point(); }
                keyboard64_poll();
                int n = keyboard64_raw_read(buf, count);
                if (n > 0) return n;
                if (nonblock) return 0;
                asm volatile("sti; hlt; cli" ::: "memory");
            }
        }
    }

    /* C3: OSS /dev/dsp 录制未实现，明确返回错误。 */
    {
        extern int dsp64_is_path(const char *path);
        extern int64_t dsp64_read(void *ubuf, int64_t count);
        if (dsp64_is_path(fi.path)) return dsp64_read(buf, count);
    }

    /* M2-04: /dev/input/* —— evdev 事件与 PS/2 mice 包。
     * 阻塞语义：没有数据时进 sti;hlt 等 IRQ（与 stdin 同一条路），
     * O_NONBLOCK 打开的直接返回 0，SDL 的事件泵靠这个不吃死主循环。 */
    {
        extern int inputdev64_open_id(const char *path);
        extern int inputdev64_is_mice(const char *path);
        extern int inputdev64_read(int id, int owner, char *ubuf, int count, int nonblock, int mice);
        int iid = inputdev64_open_id(fi.path);
        if (iid >= 0) {
            int nonblock = (sys_files_tbl[fd_table_index()][fd].status_flags & 0x800) ? 1 : 0;
            int iown = (fd_table_index() << 16) | (fd & 0xFFFF);
            return inputdev64_read(iid, iown, buf, count, nonblock, inputdev64_is_mice(fi.path));
        }
    }

    /* 管道读 —— 锁内搬到本地缓冲，copy_to_user 在锁外。
     * P0-4: Linux 语义：空管道有写端时阻塞等待（O_NONBLOCK 返回 0），
     * 写端全部关闭后返回 EOF 0。 */
    if (fi.is_pipe) {
        if (fi.pipe_buf < 0 || fi.pipe_buf >= MAX_PIPES) return -1;
        int nonblock = (sys_files_tbl[fd_table_index()][fd].status_flags & 0x800) ? 1 : 0;
        extern void *kmalloc(uint32_t size);
        extern void kfree(void *ptr);
        int want = count > PIPE_BUF_SIZE ? PIPE_BUF_SIZE : count;
        uint8_t *tmp = (uint8_t *)kmalloc((uint32_t)want);
        if (!tmp) return -1;
        pipe_t *p = &g_pipes[fi.pipe_buf];
        for (;;) {
            /* C2 OPEN-C2-02: 未持管道锁，临时缓冲可安全释放后响应取消。 */
            {
                extern int uthread_remote_cancel_pending(void);
                extern int uthread_remote_cancel_self(void);
                if (uthread_remote_cancel_pending()) {
                    kfree(tmp);
                    (void)uthread_remote_cancel_self();
                }
            }
            uint64_t pf = spinlock_lock_irqsave(&g_pipe_lock);
            if (!p->used) {
                spinlock_unlock_irqrestore(&g_pipe_lock, pf);
                kfree(tmp);
                return 0;
            }
            int n = 0;
            while (n < want && p->head != p->tail) {
                tmp[n++] = p->data[p->head];
                p->head = (p->head + 1) % PIPE_BUF_SIZE;
            }
            int writers = p->writers;
            spinlock_unlock_irqrestore(&g_pipe_lock, pf);
            if (n > 0) {
                int copied = (copy_to_user(buf, tmp, n) == 0) ? n : -1;
                kfree(tmp);
                return copied;
            }
            if (writers <= 0) { kfree(tmp); return 0; }
            if (nonblock) { kfree(tmp); return HEPU_EAGAIN; }
            /* 让同核上的 fork 写者有机会运行：fork 子进程有 process64 槽，
             * 可走普通调度保存/恢复本 syscall 上下文；顶层 idle 背书的进程
             * current_index==0，此时只 hlt 等中断，避免把 idle 上下文切丢。 */
            {
                extern int process64_current_index(void);
                extern int process64_schedule(void);
                extern int uthread_remote_active_self(void);
                if (uthread_remote_active_self()) {
                    /* 远程线程独占 AP runner：不能像本地线程那样切进程
                     * 调度上下文（CR3 属于 owner），只 hlt 等事件/取消。 */
                    __asm__ volatile("sti; hlt; cli" ::: "memory");
                } else if (process64_current_index() > 0) {
                    /* 调用调度器必须保持 IF=0：sched_lock_release 会恢复入口 IF，
                     * 若先 sti，释放锁到 context_switch 之间会被 AP 定时器嵌套调度，
                     * 两套调度帧踩同一内核栈。让出后由循环重新开中断/等事件。 */
                    process64_schedule();
                } else {
                    extern int process64_up_wait_switch_any_child(int);
                    extern int user_process_get_current_pid(void);
                    int ppid = user_process_get_current_pid();
                    if (process64_up_wait_switch_any_child(ppid) < 0) {
                        __asm__ volatile("sti; hlt; cli" ::: "memory");
                    } else {
                        __asm__ volatile("cli" ::: "memory");
                    }
                }
            }
        }
    }

    /* 真文件 —— 语义在 fs_rw_sys.c */
    return fs_do_read(fd, &fi, buf, count);
}

/* pread64(fd, buf, count, offset)：按偏移读且不改变 fd 的读指针。
 * 动态链接器（ld.so）用它在不 mmap 的情况下读 ELF 头和 PT_DYNAMIC。 */
/* sys_pread
 *
 * §5-5 "其余"：语义在 fs_rw_sys.c 的 fs_do_pread。这里只做快照 + 分流。
 * 和 sys_read 的区别只有一个 —— 传进来的 offset 是调用方指定的，读完不回写，
 * 所以 by-offset 的读不需要看 fd 的游标，也不更新它。
 */
static int64_t sys_pread(int fd, char *buf, int count, int64_t offset)
{
    if (count <= 0) return 0;
    /* 不在入口截断：pread 普通文件同样应读满 count（fs_do_pread 分块）。 */

    fs_fd_info_t fi;
    if (fs_fd_snapshot(fd, &fi) != 0) return -1;
    /* 管道没有"按偏移读"的含义（数据流没有游标）——按 Linux 语义拒绝 */
    if (fi.is_pipe) return -1;

    return fs_do_pread(fd, &fi, buf, count, offset);
}

/* sys_open / sys_close 已搬到 fs_open_sys.c（§5-5 第 3 批）。
 * 语义在那边, 这里只保留"怎么正确地用 fd 表"两个写操作。 */
extern int64_t fs_do_open(const char *path, int flags, int mode);
extern int64_t fs_do_open_kernel(const char *kpath, int flags, int mode);
extern int64_t fs_do_close(int fd);

/* fd 分配起点 = stdio 保留槽位。同一件事只留一个来源: fs_sys.h 的
 * FS_FD_STDIO_RESERVED。这里原来另起名 FS_FD_ALLOC_START, 就是"两处真相"
 * —— 与 sys_pipe 那次事故同一类(它也是没看见这条约定, 从 0 开始分配)。
 * 分配从 0 开始的话, 进程第一次 open 就拿到 fd 0, 而 read(0) 被当 stdin，
 * "打开文件再读它"会永久阻塞在 hlt。 */
#define FS_FD_ALLOC_START FS_FD_STDIO_RESERVED

/* OPEN-FS-NOFILE-01: 当前进程 RLIMIT_NOFILE 软限制，夹到 fd 表硬上限。
 * 所有文件/管道/dup 的 fd 分配与显式目标校验共用此上限。 */
static int fd_nofile_limit(void)
{
    extern uint64_t user_process_nofile_cur(void);
    uint64_t nl = user_process_nofile_cur();
    if (nl > (uint64_t)MAX_FILES) nl = (uint64_t)MAX_FILES;
    return (int)nl;
}

int fs_fd_alloc(const char *kpath, int mode)
{
    int fd_out = -1;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int max_i = fd_nofile_limit();
    for (int i = FS_FD_ALLOC_START; i < max_i; i++) {
        if (!sys_files_tbl[ti][i].used) {
            int desc = open_desc_alloc_locked();
            if (desc < 0) break;   /* desc 池满：明确失败，不伪造独立 offset */
            sys_files_tbl[ti][i].used = 1;
            int len = sys_strlen(kpath);
            if (len > 255) len = 255;
            sys_memcpy(sys_files_tbl[ti][i].path, kpath, len);
            sys_files_tbl[ti][i].path[len] = 0;
            sys_files_tbl[ti][i].offset = 0;
            sys_files_tbl[ti][i].mode = mode;
            sys_files_tbl[ti][i].desc = desc;
            sys_files_tbl[ti][i].fd_flags = 0;
            sys_files_tbl[ti][i].status_flags = 0;
            /* 复用槽位必须清掉上一位使用者的管道标记，否则 close 掉的
             * 管道 fd 会被下一次 open 当成管道读，普通文件读到空管道。 */
            sys_files_tbl[ti][i].is_pipe = 0;
            sys_files_tbl[ti][i].pipe_buf = -1;
            fd_out = i;
            break;
        }
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return fd_out;
}

int fs_fd_release(int fd)
{
    /* 表宽以本文件 MAX_FILES=256 为准；fs_open_sys.c 的 FS_MAX_FILES 已同步。 */
    if (fd < 0 || fd >= MAX_FILES) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int ok = 0;
    if (sys_files_tbl[ti][fd].used) {
        fd_release_desc_locked(ti, fd);
        sys_files_tbl[ti][fd].used = 0;
        sys_files_tbl[ti][fd].is_pipe = 0;
        sys_files_tbl[ti][fd].pipe_buf = -1;
        sys_files_tbl[ti][fd].fd_flags = 0;
        sys_files_tbl[ti][fd].status_flags = 0;
        ok = 1;
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return ok ? 0 : -1;
}

/* dup/dup2/dup3/fcntl(F_DUPFD) 共用：在锁内复制一条 fd 表项。
 * SYS-04a: 复制的是 fd 表项 + 对同一个 open file description 加引用；
 * offset 留在 desc 里，因此 dup 出来的两个 fd 共享读位置，close 一个不会
 * 把另一个的 offset 清零。newfd 指向被覆盖的槽位时先释放它原来的 desc。
 * OPEN-FS-NOFILE-01: 统一受当前进程 RLIMIT_NOFILE 软限制约束：
 *   FD_DUP_LOWEST: 从 arg/FS_FD_STDIO_RESERVED 起找最小空闲号，无空号 -> EMFILE；
 *   FD_DUP_FROM  : F_DUPFD，arg 为下限，arg<0 或 arg>=cur -> EINVAL，无空号 -> EMFILE；
 *   FD_DUP_EXACT : dup2/dup3，newfd>=cur 或越界 -> EBADF；oldfd==newfd 为 no-op。
 * 新 fd 清 FD_CLOEXEC（POSIX: dup 生成的新 fd 不带 close-on-exec）。 */
enum fd_dup_mode { FD_DUP_LOWEST, FD_DUP_FROM, FD_DUP_EXACT };

static int fd_dup_to(int oldfd, int64_t arg, int mode)
{
    if (oldfd < 0 || oldfd >= MAX_FILES) return HEPU_EBADF;

    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    int out = HEPU_EBADF;

    if (sys_files_tbl[ti][oldfd].used) {
        int limit = fd_nofile_limit();
        if (mode == FD_DUP_EXACT) {
            if (arg >= 0 && arg < MAX_FILES) {
                int newfd = (int)arg;
                if (newfd == oldfd) {
                    out = oldfd;   /* dup2(oldfd, oldfd): no-op */
                } else if (newfd < limit) {
                    fd_release_desc_locked(ti, newfd);
                    sys_files_tbl[ti][newfd] = sys_files_tbl[ti][oldfd];
                    sys_files_tbl[ti][newfd].used = 1;
                    if (sys_files_tbl[ti][newfd].is_pipe)
                        pipe_ref_locked(sys_files_tbl[ti][newfd].pipe_buf,
                                        sys_files_tbl[ti][newfd].mode, +1);
                    else
                        open_desc_get_locked(sys_files_tbl[ti][newfd].desc);
                    sys_files_tbl[ti][newfd].fd_flags = 0;
                    out = newfd;
                } else {
                    out = HEPU_EBADF;
                }
            }
        } else {
            if (mode == FD_DUP_FROM && (arg < 0 || arg >= (int64_t)limit)) {
                out = HEPU_EINVAL;
            } else {
                int start = (arg < (int64_t)FS_FD_STDIO_RESERVED)
                            ? FS_FD_STDIO_RESERVED : (int)arg;
                int newfd = -1;
                for (int i = start; i < limit; i++) {
                    if (!sys_files_tbl[ti][i].used) { newfd = i; break; }
                }
                if (newfd < 0) {
                    out = HEPU_EMFILE;
                } else {
                    sys_files_tbl[ti][newfd] = sys_files_tbl[ti][oldfd];
                    sys_files_tbl[ti][newfd].used = 1;
                    if (sys_files_tbl[ti][newfd].is_pipe)
                        pipe_ref_locked(sys_files_tbl[ti][newfd].pipe_buf,
                                        sys_files_tbl[ti][newfd].mode, +1);
                    else
                        open_desc_get_locked(sys_files_tbl[ti][newfd].desc);
                    sys_files_tbl[ti][newfd].fd_flags = 0;
                    out = newfd;
                }
            }
        }
    }

    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return out;
}

/* epoll64/pselect6 就绪判定用：管道缓冲当前可读字节数（锁内取 head/tail，
 * 不搬运数据、不改游标）。pipe_buf 越界返回 0。 */
int syscall_pipe_bytes(int pipe_buf)
{
    if (pipe_buf < 0 || pipe_buf >= MAX_PIPES) return 0;
    uint64_t f = spinlock_lock_irqsave(&g_pipe_lock);
    pipe_t *p = &g_pipes[pipe_buf];
    int n = 0;
    if (p->used) n = (p->tail - p->head + PIPE_BUF_SIZE) % PIPE_BUF_SIZE;
    spinlock_unlock_irqrestore(&g_pipe_lock, f);
    return n;
}

/* sys_mkfs: 安装器格式化分区为 ext2。a1=lba a2=sectors a3=label(ptr,可空)
 * a4=magic a5=drive(0=master 1=slave; 缺省 0, 不改变既有调用语义)。 */
extern int ext2_64_mkfs(uint32_t part_lba, uint32_t part_sectors, const char *label);
static int64_t sys_mkfs(uint32_t lba, uint32_t sectors, const char *label, uint32_t magic, int drive)
{
    /* 安全：mkfs 是高危操作。魔数是源码内可见常量，单独不足以鉴权；
       SEC-04 起要求 MKFS 能力位；OPEN-04 安装器白名单一并放行。 */
    if (!syscall_priv_allowed(HEPU_PROC_CAP_MKFS)) return -1;
    if (magic != 0x4D4B4653u) return -1;
    extern void ide64_set_drive(int drive);
    ide64_set_drive(drive ? 1 : 0);
    char klabel[16]; klabel[0] = 0;
    if (label) copy_str_from_user(klabel, label, sizeof(klabel));
    return ext2_64_mkfs(lba, sectors, klabel[0] ? klabel : "hps");
}

/* mmap / munmap / mprotect 与用户地址窗口常量已搬到 fs_mm_sys.c（§5-5 第 4 批）。
 * 窗口常量不是分发层的知识, 是用户地址空间的定义, 跟判断逻辑一起走。 */
extern int64_t sys_mmap(uint64_t addr, uint64_t length, int prot, int flags,
                        int fd, int64_t off);
extern int64_t sys_munmap(uint64_t addr, uint64_t length);
extern int64_t sys_mprotect(uint64_t addr, uint64_t len, int prot);

/* ============================================================================
 * P0-3: 权限模型（uid/gid/umask/chmod/chown）
 * 此前这些系统调用全是桩（恒返回 0）。这里给出最小可用实现：
 *   - 每进程凭据（ruid/euid/rgid/egid + umask），fork 子进程走快照继承；
 *   - chmod/chown 落到 ext2 inode 的 i_mode / i_uid / i_gid 并写回磁盘；
 *   - setuid/setgid 按 Linux 语义：仅 root 可切换到其他用户；
 *   - 权限检查：改 mode/owner 需 root 或文件属主，非 root 不能转让属主。
 * 说明：SEC-04 起凭据按进程/ fork 快照隔离；capability64 对象句柄尚未与本层统一。
 * ========================================================================== */
/* SEC-04: 凭据已搬入 user_process_t（每进程一份），这里不再保留全局静态量。
 * 所有读写统一走 user_cred.h 的访问器；fork 子进程走 fork 快照表。 */

extern uint32_t ext2_64_lookup(const char *path);
extern int ext2_read_inode(uint32_t ino, ext2_inode_t *inode);
extern int ext2_write_inode(uint32_t ino, const ext2_inode_t *inode);
extern int ext2_64_is_mounted(void);

/* 内核路径版 chmod（kpath 为内核字符串，非用户指针） */
static int64_t do_chmod_path(const char *kpath, int mode)
{
    if (!ext2_64_is_mounted()) return HEPU_EIO;
    uint32_t ino = ext2_64_lookup(kpath);
    if (ino == 0) return HEPU_ENOENT;

    ext2_inode_t inode;
    if (ext2_read_inode(ino, &inode) != 0) return HEPU_EIO;

    /* root 或属主可修改权限位 */
    int euid = user_process_cred_get_euid();
    if (euid != 0 && inode.i_uid != (uint16_t)euid) return HEPU_EPERM;

    /* 保留文件类型位，替换权限位（含 setuid/setgid/sticky） */
    inode.i_mode = (uint16_t)((inode.i_mode & EXT2_S_IFMT) | (mode & 07777));
    { extern uint64_t rtc64_get_utc_timestamp(void);
      inode.i_ctime = (uint32_t)rtc64_get_utc_timestamp(); }
    if (ext2_write_inode(ino, &inode) != 0) return HEPU_EIO;
    return 0;
}

/* 供 IA32 int80 层调用：kpath 为已按 cwd/dirfd 解析好的内核绝对路径 */
int64_t syscall64_chmod_kpath(const char *kpath, int mode)
{
    return do_chmod_path(kpath, mode);
}

/* 内核路径版 chown（owner/group 为 -1 表示不修改） */
static int64_t do_chown_path(const char *kpath, int owner, int group)
{
    if (!ext2_64_is_mounted()) return HEPU_EIO;
    uint32_t ino = ext2_64_lookup(kpath);
    if (ino == 0) return HEPU_ENOENT;

    ext2_inode_t inode;
    if (ext2_read_inode(ino, &inode) != 0) return HEPU_EIO;

    int euid = user_process_cred_get_euid();
    int gid = user_process_cred_get_gid();
    if (euid != 0) {
        /* 非 root：只能操作自己拥有的文件，不能转让属主，属组须为自己所属组 */
        if (inode.i_uid != (uint16_t)euid) return HEPU_EPERM;
        if (owner != -1 && (uint16_t)owner != inode.i_uid) return HEPU_EPERM;
        if (group != -1 && (uint16_t)group != (uint16_t)gid) return HEPU_EPERM;
    }

    if (owner != -1) inode.i_uid = (uint16_t)owner;
    if (group != -1) inode.i_gid = (uint16_t)group;
    if (ext2_write_inode(ino, &inode) != 0) return HEPU_EIO;
    return 0;
}

/* sys_chdir: SYS-04a 起有每进程槽位 cwd。路径先过 copy_user_path（相对路径
 * 会按旧 cwd 拼成绝对路径并归一化），再用 VFS/ext2 校验确实是目录。
 * 目录不存在回 ENOENT，存在但不是目录回 ENOTDIR；不把失败伪装成成功。 */
static int64_t sys_chdir(const char *path) {
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    if (!kpath[0]) return HEPU_ENOENT;

    struct vfs_node node;
    int is_dir = 0;
    if (vfs64_lookup(kpath, &node) == 0) {
        if (node.type != VFS_DIR) return HEPU_ENOTDIR;
        is_dir = 1;
    } else {
        uint32_t sz = 0;
        uint8_t e2isdir = 0;
        extern int ext2_64_stat(const char *path, uint32_t *size, uint8_t *isdir);
        if (ext2_64_stat(kpath, &sz, &e2isdir) == 0) {
            if (!e2isdir) return HEPU_ENOTDIR;
            is_dir = 1;
        }
    }
    if (!is_dir) return HEPU_ENOENT;
    int prc = fs_perm_check_path(kpath, FS_PERM_X);
    if (prc != 0) return prc;

    int ti = fd_table_index();
    uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
    int n = sys_strlen(kpath);
    if (n > 255) n = 255;
    sys_memcpy(g_cwd[ti], kpath, n);
    g_cwd[ti][n] = 0;
    spinlock_unlock_irqrestore(&g_cwd_lock, cf);
    return 0;
}

/* sys_mount / sys_umount：64 位 ext2 多实例挂载。
 * P1/root -> 槽 0，P2/P3/P4 -> 槽 1/2/3；VFS 以完整路径交给 ext2 后端，
 * ext2_64_bind_mount 负责切槽并剥前缀。
 *
 * 不支持：MS_RDONLY / MS_REMOUNT / 非 ext2 类型；这些返回明确错误。 */
#define HEPU_ENODEV   (-19)
#define HEPU_MS_MGC_VAL 0xC0ED0000u

static int mount_streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int mount_starts(const char *s, const char *prefix)
{
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++; prefix++;
    }
    return 1;
}

static int mount_dev_slot(const char *dev, int *slot)
{
    if (!dev || !*dev || !slot) return 0;
    const char *d = dev;
    if (mount_starts(d, "/dev/")) d += 5;

    if (mount_streq(d, "hd0") || mount_streq(d, "ide0") ||
        mount_streq(d, "root") || mount_streq(d, "data") ||
        mount_streq(d, "hd0p1") || mount_streq(d, "ide0p1") ||
        mount_streq(d, "p1") || mount_streq(d, "1")) {
        *slot = 0;
        return 1;
    }

    const char *num = 0;
    if (mount_starts(d, "hd0p")) num = d + 4;
    else if (mount_starts(d, "ide0p")) num = d + 5;
    else if (mount_starts(d, "partition")) num = d + 9;
    else if (d[0] == 'p' && d[1]) num = d + 1;
    else if (d[0] >= '1' && d[0] <= '9') num = d;
    if (!num || !*num) return 0;

    int n = 0;
    for (const char *p = num; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
        n = n * 10 + (*p - '0');
    }
    if (n < 2 || n > 4) return 0;
    *slot = n - 1;
    return 1;
}

static int64_t sys_mount(const char *dev, const char *dir, const char *type,
                         uint64_t flags, const void *data)
{
    char kdev[64];
    char ktype[32];
    char kdir[256];
    int n;

    (void)data;   /* ext2 v1 没有挂载选项 */
    if (!dev || !dir) return HEPU_EFAULT;

    n = copy_str_from_user(kdev, dev, sizeof(kdev));
    if (n < 0 || (size_t)n >= sizeof(kdev) - 1) return HEPU_EFAULT;
    if (copy_user_path(kdir, sizeof(kdir), dir) < 0) return HEPU_EFAULT;

    if (type) {
        n = copy_str_from_user(ktype, type, sizeof(ktype));
        if (n < 0 || (size_t)n >= sizeof(ktype) - 1) return HEPU_EFAULT;
        if (ktype[0] && !mount_streq(ktype, "ext2")) return HEPU_ENODEV;
    }

    /* MS_MGC_VAL 是旧 mount(2) 的兼容魔数；其余 flag 当前没有运行时语义。 */
    if (flags & ~(uint64_t)HEPU_MS_MGC_VAL) return HEPU_EINVAL;
    int slot = 0;
    if (!mount_dev_slot(kdev, &slot)) return HEPU_ENODEV;

    struct vfs_node node;
    if (vfs64_lookup(kdir, &node) != 0) return HEPU_ENOENT;
    if (node.type != VFS_DIR) return HEPU_ENOTDIR;

    if (vfs64_mount_ext2_slot(kdir, slot) != 0) return HEPU_EBUSY;
    return 0;
}

static int64_t sys_umount(const char *dir, int flags)
{
    char kdir[256];
    if (!dir) return HEPU_EFAULT;
    if (copy_user_path(kdir, sizeof(kdir), dir) < 0) return HEPU_EFAULT;
    if (flags != 0) return HEPU_EINVAL;   /* 不支持 MNT_DETACH / MNT_FORCE */
    if (syscall64_fd_path_busy(kdir)) return HEPU_EBUSY;

    int r = vfs64_umount(kdir);
    if (r == -16) return HEPU_EBUSY;
    if (r != 0) return HEPU_ENOENT;
    return 0;
}

/* sys_dup: 复制 fd 表项，返回最小空闲 fd（从 stdio 保留槽位 3 起）。 */
static int64_t sys_dup(int fd) { return fd_dup_to(fd, FS_FD_STDIO_RESERVED, FD_DUP_LOWEST); }

/* sys_umask: 保存并返回旧的 umask */
static int64_t sys_umask(int mask) {
    return user_process_cred_setumask(mask);
}

/* sys_gettimeofday: 墙钟来自 RTC（Unix epoch），微秒为 0（RTC 只有秒精度）。 */
static int64_t sys_gettimeofday(uint64_t tv) {
    extern uint64_t rtc64_get_timestamp(void);
    if (tv < 0x40000000ULL || tv >= 0x80000000ULL) return HEPU_EFAULT;
    uint64_t sec = rtc64_get_timestamp();
    uint64_t usec = 0;
    if (copy_to_user((void*)tv, &sec, 8) != 0) return HEPU_EFAULT;
    if (copy_to_user((void*)(tv + 8), &usec, 8) != 0) return HEPU_EFAULT;
    return 0;
}

/* sys_waitpid: 等子进程退出。
 * SEC-02: 默认（options 不含 WNOHANG）是**真正阻塞**：子进程还在跑时
 * 不能返回 EAGAIN。跨核路径下父进程留在 BSP 上轮询，AP 上的子进程
 * 独立推进；子进程进入 ZOMBIE 且 running_on=-1 后，父进程回收并返回。 */
#define HEPU_WNOHANG 1
static int64_t sys_waitpid(int pid, int *status, int options) {
    extern int process64_waitpid(int pid, int *status);
    extern int process64_waitpid_any(int parent_key, int *status, int *running_pid);
    extern int user_process_get_current_pid(void);
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    int kstatus = 0;
    int ret;
    int migrated = 0;
    int any = (pid <= 0);
    int self_key = any ? user_process_get_current_pid() : 0;
    int spin_child = -1;
    /* 只记录阻塞等待；WNOHANG 轮询是桌面/应用主循环的常态（每次 5-10ms），
     * 若逐次打印会占满串口，拖慢所有用户进程导致界面刷新明显延迟。 */
    if ((options & HEPU_WNOHANG) == 0) {
        vga_puts("[WAIT] pid="); print_syscall_number((int64_t)pid);
        vga_puts(" opt="); print_syscall_number((int64_t)options); vga_puts("\n");
    }
    if ((pid > 0 || any) && (options & HEPU_WNOHANG) == 0) {
        extern uint32_t smp_get_cpu_count(void);
        { extern void user_process_child_wait_begin(void); user_process_child_wait_begin(); }
        for (;;) {
            {
                extern int uthread_remote_cancel_pending(void);
                extern int uthread_remote_cancel_self(void);
                extern void user_process_child_wait_end(void);
                if (uthread_remote_cancel_pending()) {
                    user_process_child_wait_end();
                    (void)uthread_remote_cancel_self();
                }
            }
            ret = any ? process64_waitpid_any(self_key, &kstatus, &spin_child)
                      : process64_waitpid(pid, &kstatus);
            if (ret != -11) break;
            { extern void user_process_heartbeat(void); user_process_heartbeat(); }
            { extern int uthread_remote_active_self(void);
              if (uthread_remote_active_self()) {
                  /* 远程线程不能走进程调度/跨核迁移；子进程在 BSP 独立
                   * 推进，本 AP 只开中断轮询回收结果并响应取消。 */
                  __asm__ volatile("sti; hlt; cli" ::: "memory");
                  continue;
              } }
            int wpid = any ? spin_child : pid;
            if (wpid <= 0) {
                /* IF=0 进入 syscall：等待期间必须开中断窗口，否则本核无法回应
                 * AP 的 TLB shootdown IPI（smp_tlb_shootdown 等待 0x50 应答），
                 * 也无法让时钟调度其他 READY 子进程/线程。
                 * 必须用 hlt 而不是 pause：STI 后有 1 条指令的 interrupt shadow，
                 * `sti; pause; cli` 会在 pause 后、开中断前就执行 cli，实际窗口为 0。 */
                __asm__ volatile("sti; hlt; cli" ::: "memory");
                continue;
            }
            /* M2-07: waitpid(-1) 不能钉死在某一个仍在运行的子进程上
             * （dash 后台作业 Xorg + 前台 xtest64 两个子进程：旧逻辑直接
             * 切到先找到的 Xorg 等它退出，前台子进程永远得不到调度）。
             * 通用等待就让出调度器，由它轮转所有就绪子进程，直到任一
             * 子进程变僵尸被 process64_waitpid_any 回收。 */
            if (any) {
                /* waitpid(-1) / dash 串行命令：当前优先等待的 spin_child
                 * 仍是 RUNNING 时，必须走 up_wait_switch 保存父内核栈并切到
                 * 该子进程；直接 process64_schedule 会把没有 process64 槽的
                 * 顶层用户进程（/sdlinput_cmd 启动的 dash）丢掉，父进程永远
                 * 醒不来。子进程退出时由 fork_exit_to_scheduler 的 wait 槽
                 * 唤醒返回。 */
                extern int process64_up_wait_switch_any(int child_pid, int parent_key);
                if (wpid > 0) {
                    if (process64_up_wait_switch_any(wpid, self_key) == 0) continue;
                    if (smp_get_cpu_count() > 1 && !migrated) {
                        extern uint32_t smp_get_current_cpu(void);
                        extern int process64_migrate_same_core_child(int pid, uint32_t cur_cpu);
                        if (process64_migrate_same_core_child(wpid, smp_get_current_cpu()) == 0)
                            migrated = 1;
                    }
                }
                __asm__ volatile("sti; hlt; cli" ::: "memory");
                continue;
            }
            if (smp_get_cpu_count() <= 1) {
                extern int process64_up_wait_switch(int child_pid);
                if (process64_up_wait_switch(wpid) < 0) {
                    extern int process64_schedule(void);
                    /* IF=0 下让出，避免 AP 定时器在调度切换窗口嵌套重入。 */
                    process64_schedule();
                }
            } else {
                extern int process64_up_wait_switch(int child_pid);
                if (process64_up_wait_switch(wpid) == 0) continue;
                if (!migrated) {
                    extern uint32_t smp_get_current_cpu(void);
                    extern int process64_migrate_same_core_child(int pid, uint32_t cur_cpu);
                    if (process64_migrate_same_core_child(wpid, smp_get_current_cpu()) == 0)
                        migrated = 1;
                }
                {
                    extern uint32_t smp_get_current_cpu(void);
                    extern int process64_cpu_has_wait_ready(uint32_t cpu_id);
                    uint32_t __c = smp_get_current_cpu();
                    if (process64_cpu_has_wait_ready(__c)) {
                        extern int process64_schedule(void);
                        process64_schedule();
                        continue;
                    }
                }
                __asm__ volatile("sti; hlt; cli" ::: "memory");
            }
        }
        { extern void user_process_child_wait_end(void); user_process_child_wait_end(); }
        vga_puts("[WAIT] ret="); print_syscall_number((int64_t)ret); vga_puts("\n");
    } else if (any) {
        ret = process64_waitpid_any(self_key, &kstatus, &spin_child);
    } else {
        ret = process64_waitpid(pid, &kstatus);
    }
    if (ret > 0 && status) {
        int st = kstatus;
        if (st < 128) st = (st & 0xff) << 8;
        copy_to_user(status, &st, sizeof(int));
    }
    return ret;
}

/* V0.34.5: hep ps - 列出进程 */
struct hep_ps_entry {
    int pid;
    int ppid;
    int state;
    int priority;
    uint64_t mem_pages;
    char name[32];
};
static int64_t sys_ps(struct hep_ps_entry *entries, int max) {
    extern int copy_to_user(void *dst, const void *src, size_t size);
    if (!entries || max <= 0) return -1;
    /* V0.58.3: 不再本地 typedef process_t。
     * 旧代码照抄了一份结构，字段顺序与 process64_full.c 里的真实定义完全不同
     * （真实结构里 name[32] 排在 process_context_t / stack / page_table 之后，
     * 偏移远不止 24），于是 ps 读到的 NAME 是别的字段的字节、PAGES 永远是 0。
     * 改为调用内核提供的取值接口，调用方不再接触结构布局。 */
    extern int process64_get_ps_fields(int idx, int *pid, int *ppid, int *state,
                                       int *prio, uint64_t *mem_pages, char name[32]);
    struct hep_ps_entry buf[8];
    int n = 0;
    for (int i = 0; i < 64 && n < 8 && n < max; i++) {
        int pid_, ppid_, state_, prio_, k;
        uint64_t pages_;
        char nm[32];
        if (!process64_get_ps_fields(i, &pid_, &ppid_, &state_, &prio_, &pages_, nm)) continue;
        buf[n].pid = pid_;
        buf[n].ppid = ppid_;
        buf[n].state = state_;
        buf[n].priority = prio_;
        buf[n].mem_pages = pages_;
        for (k = 0; k < 32; k++) buf[n].name[k] = nm[k];
        n++;
    }
    copy_to_user(entries, buf, n * sizeof(struct hep_ps_entry));
    return n;
}

/* V0.20.23: 返回当前凭据 */
static int64_t sys_getuid(void) { return user_process_cred_get_uid(); }
static int64_t sys_getgid(void) { return user_process_cred_get_gid(); }
static int64_t sys_geteuid(void) { return user_process_cred_get_euid(); }
static int64_t sys_getegid(void) { return user_process_cred_get_egid(); }

/* V0.20.55: sched_yield */
static int64_t sys_sched_yield(void) {
    extern void process64_yield(void);
    extern void user_process_heartbeat(void);
    extern int uthread_remote_active_self(void);
    extern void uthread_remote_cancel_point(void);
    uthread_remote_cancel_point();
    if (uthread_remote_active_self()) {
        /* 远程线程跑在 owner 页表的 runner 栈上，不能调用进程级
         * process64_yield 切走 runner 上下文；等一个 tick 后返回用户态。 */
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    } else {
        process64_yield();
    }
    user_process_heartbeat();   /* OPEN-04: 协作式长任务刷新看门狗计时 */
    return 0;
}

/* SYS-01: socket 组已接 socket64.c 的内核 loopback 实现，不再返回 ENOSYS。
 * 这是本机 loopback（socketpair + 127.0.0.1 listener），不是网卡 TCP 栈；
 * 真实网卡收发仍由 e1000/TCP 路径承担，二者边界在 DOC-03 矩阵中分开记录。 */
static int64_t sys_socket(int domain, int type, int protocol) {
    return socket64_socket(domain, type, protocol);
}
static int64_t sys_connect(int fd, uint64_t addr, int addrlen) {
    return socket64_connect((int)fd, (const void *)(uintptr_t)addr, (int)addrlen);
}
static int64_t sys_sendto(int fd, uint64_t buf, int len, int flags, uint64_t dest, int destlen) {
    return socket64_sendto((int)fd, (const void *)(uintptr_t)buf, (int)len, (int)flags,
                           (const void *)(uintptr_t)dest, (int)destlen);
}
static int64_t sys_recvfrom(int fd, uint64_t buf, int len, int flags, uint64_t src, int *srclen) {
    return socket64_recvfrom((int)fd, (void *)(uintptr_t)buf, (int)len, (int)flags,
                             (void *)(uintptr_t)src, srclen);
}
static int64_t sys_shutdown(int fd, int how) { return socket64_shutdown((int)fd, (int)how); }
/* Linux x86_64 struct msghdr: name(8) namelen(4)+pad(4) iov(8) iovlen(8)
 * control(8) controllen(8) flags(4)+pad(4) = 56 bytes. iovec = {base,len}. */
static int64_t sys_sendmsg64(int fd, uint64_t msg, int flags) {
    (void)flags;
    uint64_t h[7];
    if (!msg || copy_from_user(h, (const void *)(uintptr_t)msg, 56) != 0) return HEPU_EFAULT;
    uint64_t iovp = h[2], iovn = h[3];
    if (iovn == 0) return 0;
    if (iovn > 64) iovn = 64;
    int total = 0;
    uint8_t kbuf[512];
    for (uint64_t i = 0; i < iovn; i++) {
        uint64_t iv[2];
        if (copy_from_user(iv, (const void *)(uintptr_t)(iovp + i*16), 16) != 0) return HEPU_EFAULT;
        uint64_t base = iv[0], remain = iv[1];
        while (remain > 0) {
            uint32_t n = remain > sizeof(kbuf) ? (uint32_t)sizeof(kbuf) : (uint32_t)remain;
            if (copy_from_user(kbuf, (const void *)(uintptr_t)base, n) != 0) return HEPU_EFAULT;
            int r = socket64_send_kbuf((int)fd, kbuf, (int)n);
            if (r < 0) return total > 0 ? total : r;
            if (r == 0) return total;
            total += r;
            if ((uint32_t)r < n) return total;
            base += (uint32_t)r; remain -= (uint32_t)r;
        }
    }
    return total;
}
static int64_t sys_recvmsg64(int fd, uint64_t msg, int flags) {
    uint64_t h[7];
    if (!msg || copy_from_user(h, (const void *)(uintptr_t)msg, 56) != 0) return HEPU_EFAULT;
    uint64_t iovp = h[2], iovn = h[3];
    if (iovn > 64) iovn = 64;
    int total = 0;
    for (uint64_t i = 0; i < iovn; i++) {
        uint64_t iv[2];
        if (copy_from_user(iv, (const void *)(uintptr_t)(iovp + i*16), 16) != 0) return HEPU_EFAULT;
        uint64_t base = iv[0], remain = iv[1];
        while (remain > 0) {
            int want = remain > 65536 ? 65536 : (int)remain;
            int r = socket64_recv((int)fd, (void *)(uintptr_t)base, want, flags);
            if (r < 0) { if (total > 0) break; total = r; break; }
            if (r == 0) break;
            total += r;
            base += (uint32_t)r; remain -= (uint32_t)r;
            if (r < want) break;
        }
        if (total < 0 || (iovn > 1 && total > 0)) break;
        if (total > 0) break; /* 一次只取当前可用的一段，与 recvfrom 一致 */
    }
    if (total >= 0) { int z = 0; copy_to_user((void *)(uintptr_t)(msg + 48), &z, 4); } /* msg_flags=0 */
    return total;
}
static int64_t sys_setsockopt(int fd, int level, int optname, uint64_t optval, int optlen) {
    return socket64_setsockopt((int)fd, (int)level, (int)optname,
                               (const void *)(uintptr_t)optval, (int)optlen);
}
static int64_t sys_getsockopt(int fd, int level, int optname, uint64_t optval, uint64_t optlen) {
    return socket64_getsockopt((int)fd, (int)level, (int)optname,
                               (void *)(uintptr_t)optval, (int *)(uintptr_t)optlen);
}

/* V0.20.61: getrusage / wait4 桩 */
static int64_t sys_getrusage(int who, uint64_t usage) {
    (void)who;
    if (usage < 0x40000000ULL || usage >= 0x80000000ULL) return HEPU_EFAULT;
    uint8_t buf[144];
    for (int i = 0; i < 144; i++) buf[i] = 0;
    for (int i = 0; i < 144; i++) copy_to_user((void*)(usage+i), &buf[i], 1);
    return 0;
}
/* M5-00: 32 位 waitid（Steam CheckForZombies 使用） */
int64_t sys_waitid32(int which, int id, uint64_t infop, int options)
{
    extern int process64_peek_child(int parent_key, int which, int id,
                                    int *pid_out, int *status_out, int *code_out);
    extern int process64_waitpid(int pid, int *status);
    extern int user_process_get_current_pid(void);
    int self = user_process_get_current_pid();
    int nohang = (options & 1) != 0;
    int nowait = (options & 0x01000000) != 0;
    int pid = 0, st = 0, code = 1;
    for (;;) {
        int r = process64_peek_child(self, which, id, &pid, &st, &code);
        if (r == 1) break;
        if (r < 0) return -10;
        if (nohang) {
            uint8_t z[128];
            for (int i = 0; i < 128; i++) z[i] = 0;
            if (infop) if (copy_to_user((void *)infop, z, 128) != 0) return HEPU_EFAULT;
            return 0;
        }
        int raw = 0;
        int64_t wr = sys_waitpid(which == 1 ? id : -1, &raw, 0);
        if (wr < 0) return wr;
        pid = (int)wr;
        st = (raw >> 8) & 0xff;
        code = 1;
        nowait = 0;
        break;
    }
    if (!nowait) { int raw2 = 0; (void)process64_waitpid(pid, &raw2); }
    if (infop) {
        uint8_t si[128];
        for (int i = 0; i < 128; i++) si[i] = 0;
        int signo = 17;
        int status = st & 0xff;
        for (int i = 0; i < 4; i++) {
            si[0+i] = (uint8_t)(signo >> (8*i));
            si[8+i] = (uint8_t)(code >> (8*i));
            si[12+i] = (uint8_t)(pid >> (8*i));
            si[20+i] = (uint8_t)(status >> (8*i));
        }
        if (copy_to_user((void *)infop, si, 128) != 0) return HEPU_EFAULT;
    }
    return 0;
}

static int64_t sys_wait4(int pid, uint64_t status, int options, uint64_t rusage) {
    int64_t ret = sys_waitpid(pid, (int*)status, options);
    if (ret > 0 && rusage) {
        /* wait4 的 rusage 是可选输出；当前只给零值，不伪造 CPU/缺页统计。 */
        if (sys_getrusage(0, rusage) != 0) return HEPU_EFAULT;
    }
    return ret;
}

/* V0.20.64: chmod/fchmod - 落到 ext2 inode 的 i_mode */
static int64_t sys_chmod(const char *path, int mode) {
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    return do_chmod_path(kpath, mode);
}
static int64_t sys_fchmod(int fd, int mode) {
    if (fd < 0 || fd >= MAX_FILES || !sys_files[fd].used || sys_files[fd].is_pipe)
        return HEPU_EBADF;
    return do_chmod_path(sys_files[fd].path, mode);
}

/* V0.20.72: 批量补充桩函数 */
static int64_t sys_rt_sigreturn(void) {
    /* P0-4b: handler 的 restorer 已发 rt_sigreturn。
     * handler 返回时 ret 已弹出 pretcode，用户 RSP 指向帧头之后 8 字节；
     * 帧本身从 user_rsp - 8 开始。读回完整现场后交给投递出口，
     * 由 process64_deliver_signals 在 sysret 前写回内核栈槽。 */
    extern uint64_t *syscall64_ustack_slot_ptr(void);
    extern int user_process_get_current_pid(void);
    extern int process64_schedule_sigreturn(int pid, const hepu_sigframe64_t *frame);

    uint64_t user_rsp = *syscall64_ustack_slot_ptr();
    if (user_rsp < 8) return HEPU_EFAULT;
    uint64_t frame_base = user_rsp - 8;

    hepu_sigframe64_t f;
    if (!hepu_is_user_address(frame_base, sizeof(f))) return HEPU_EFAULT;
    if (copy_from_user(&f, (const void *)(uintptr_t)frame_base, sizeof(f)) != 0)
        return HEPU_EFAULT;

    /* 恢复目标必须是用户地址；RFLAGS 的保留位 bit1 必须为 1。 */
    if (!hepu_is_user_address(f.rip, 1)) return HEPU_EFAULT;
    if (!hepu_is_user_address(f.rsp, 1)) return HEPU_EFAULT;
    if ((f.rflags & 0x2) == 0) return HEPU_EFAULT;

    int pid = user_process_get_current_pid();
    if (pid <= 0 || process64_schedule_sigreturn(pid, &f) != 0)
        return HEPU_EFAULT;

    return 0;
}
static int64_t sys_accept4(int s, uint64_t addr, uint64_t addrlen, int flags) {
    extern void process64_yield(void);
    extern int socket64_get_nonblock(int fd);
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        int64_t r = socket64_accept4((int)s, (void *)(uintptr_t)addr,
                                     (int *)(uintptr_t)addrlen, flags);
        if (r != -11 /* EAGAIN */) return r;
        /* 监听 fd 自身设为非阻塞时，accept/accept4 必须把 EAGAIN 返回用户，
         * 不能在这里协作式重试（否则 accept4(非阻塞监听) 永久卡死）。 */
        if (socket64_get_nonblock((int)s)) return r;
        { extern int uthread_remote_active_self(void);
          if (uthread_remote_active_self())
              __asm__ volatile("sti; hlt; cli" ::: "memory");
          else process64_yield(); }
    }
}
static int64_t sys_accept(int s, uint64_t addr, uint64_t addrlen) {
    /* M1-05：阻塞 accept。不能在内核态 sti;hlt——时钟 IRQ 会在 syscall 栈上
     * 存帧，多线程时 ut_sync_current 按内核 RSP 认错线程（M1-01 的问题）。
     * 这里改用协作式让出：没有待接受连接就把当前线程切走，等对端 connect
     * 或同进程其他线程跑起来后再重试。socket64 侧仍是单机 loopback 队列。 */
    extern void process64_yield(void);
    extern int socket64_get_nonblock(int fd);
    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        int64_t r = socket64_accept((int)s, (void *)(uintptr_t)addr,
                                    (int *)(uintptr_t)addrlen);
        if (r != -11 /* EAGAIN */) return r;
        if (socket64_get_nonblock((int)s)) return r;
        { extern int uthread_remote_active_self(void);
          if (uthread_remote_active_self())
              __asm__ volatile("sti; hlt; cli" ::: "memory");
          else process64_yield(); }
    }
}
static int64_t sys_bind(int s, uint64_t addr, int addrlen) {
    return socket64_bind((int)s, (const void *)(uintptr_t)addr, (int)addrlen);
}
static int64_t sys_listen(int s, int backlog) { return socket64_listen((int)s, (int)backlog); }
static int64_t sys_getsockname(int s, uint64_t addr, uint64_t addrlen) {
    return socket64_getsockname((int)s, (void *)(uintptr_t)addr, (int *)(uintptr_t)addrlen);
}
static int64_t sys_getpeername(int s, uint64_t addr, uint64_t addrlen) {
    return socket64_getpeername((int)s, (void *)(uintptr_t)addr, (int *)(uintptr_t)addrlen);
}
static int64_t sys_socketpair(int domain, int type, int proto, uint64_t fds) {
    return socket64_socketpair((int)domain, (int)type, (int)proto, (int *)(uintptr_t)fds);
}
/* V0.57.1: clone 诚实化（原实现从未生效，且偏移全错）
 *
 * 原实现用一组魔数偏移写 user_process_t：
 *   写 active(+8) / rflags(+24) / page_table(+24) / blocked(+88) / futex(+96)。
 * 但 user_process.c 中真实布局是：
 *   pid(0) active(4) rip(8) rsp(16) rflags(24) page_table(32) ...
 * 于是：active 被写到 rip 位（+8），真正的 active(+4) 永远是 0 →
 *   **那个槽位永远不会被调度**，clone 只是返回了一个 pid，等于空实现；
 * 同时 page_table 被写成 rflags（+24），真正的 page_table(+32) 从未赋值 →
 *   一旦有人改成"置 active=1"，子线程会带着脏页表跑，属更危险的坏状态。
 *
 * 真正的线程创建还需要：子线程入口 trampoline（Linux 语义是子方返回 0 并跳到
 * stack 上的 start_routine）、每线程独立内核栈、子 rax 清零、以及共享页表的
 * 引用计数。这些都没有实现，所以这里明确返回 ENOSYS(-38)，让调用方（glibc
 * pthread_create 等）立刻得到错误，而不是拿到一个永远不运行的假线程。
 *
 * 参考：fork 路径是完整可用的（sys_fork → uaspace_fork_copy，真 COW）。
 * 需要并发时请用 fork + 共享内存/管道，不要依赖 clone。
 */
/* clone(2) —— V0.57.3：真线程（共享地址空间）
 *
 * 与 fork 的根本区别：**不复制页表**。子线程和父线程是同一个地址空间里的
 * 两条执行流，子线程通过调用方传入的 stack 换栈，从 clone 的返回点继续跑，
 * 内核返回值 rax=0；父线程拿到子线程 pid。
 *
 * 四块此前缺失的东西，这里逐条补上：
 *   1) 子线程入口 trampoline —— entry_64.S 的 clone_trampoline_64，负责恢复
 *      GPR、装用户栈、写 FS_BASE、rax 清零，再 sysretq。
 *   2) 独立内核栈 —— 每次 clone 分配一页，trampoline 把它的栈顶装进
 *      g_syscall_kstack_slot，父子各用各的，不会把同一块内核栈写花。
 *   3) 子 rax 清零 —— 由 trampoline 的 `xorq %rax,%rax` 保证。
 *   4) 共享页表引用计数 —— user_process_clone_track()/untrack() 维护，
 *      父线程退出时若还有子线程活着，先撤销线程再释放页表（见 user_process.c）。
 *
 * 不支持的情形一律返回 ENOSYS，不做半吊子实现：
 *   - 没有 CLONE_VM（那应该用 fork 的复制语义）
 *   - 当前不是隔离地址空间的 ELF 进程（没有可共享的页表）
 */
/* 见 sys_clone 内的说明：用户线程还不是调度单元，默认关闭 */
static int g_clone_threads_enabled = 1;

#define CLONE_VM             0x00000100
#define CLONE_FS             0x00000200
#define CLONE_FILES          0x00000400
#define CLONE_SIGHAND        0x00000800
#define CLONE_THREAD         0x00010000
#define CLONE_SETTLS         0x00080000
#define CLONE_PARENT_SETTID  0x00100000
#define CLONE_CHILD_CLEARTID 0x00200000
#define CLONE_CHILD_SETTID   0x01000000

static int64_t sys_fork(void);

static int64_t sys_clone(int flags, uint64_t stack, uint64_t parent_tid,
                         uint64_t child_tid, uint64_t tls) {
    extern int copy_to_user(void *dst, const void *src, size_t size);
    extern uint64_t user_process_current_pml4(void);
    extern int user_process_clone_track(int thread_pid);
    extern int user_process_current_slot(void);
    extern uint64_t user_process_get_fsbase(void);
    extern int uthread_create(int owner, uint64_t rip, uint64_t rsp, uint64_t fsbase);
    extern uint64_t syscall64_pcpu_ret_rip(void);

    /* SEC-02: 返回 RIP 必须取本核 per-CPU 槽。全局 g_syscall_ret_rip
     * 会被另一核的系统调用覆盖，SMP2 下会让 clone 线程跳到别的进程的
     * 地址（实测 0x4000157A 不在本 ELF 的 4KB 代码段内，首次取指 #PF）。 */
    uint64_t ret_rip = syscall64_pcpu_ret_rip();

    /* V0.57.4: 真线程。
     *
     * V0.57.3 的失败教训（见 §1.84）：线程建得出来，但退出 syscall 后
     * 没有任何调度单元会去运行它，父线程被 context_switch 抽走还回不来。
     * V0.57.4 补上了用户线程调度单元（uthread64.c），所以这里不再创建
     * process64 内核线程，也不再靠 clone_trampoline 手工 sysret ——
     * 只要登记一条用户执行流，剩下的交给用户态时钟中断的轮转。
     */
    if (!g_clone_threads_enabled) return HEPU_ENOSYS;
    /* 不共享地址空间的 clone 就是 fork（glibc 的 fork() 走 clone(SIGCHLD)）。 */
    if (!(flags & CLONE_VM)) return sys_fork();
    /* glibc 的 vfork() 是 clone(CLONE_VM|CLONE_VFORK|SIGCHLD)：dash 起外部命令
     * 走 vfork，以前落到下面被当成线程创建因 stack=0 返回 EINVAL → "Cannot fork"。
     * HepuOS 的 fork 是 COW 私有副本，直接当 fork 用（语义上比 vfork 更保守，
     * 父子不共享内存，只是少了一次 vfork 的父阻塞优化）。 */
    if (flags & 0x00004000 /* CLONE_VFORK */) return sys_fork();
    if (!user_process_current_pml4()) return HEPU_ENOSYS;
    if (!stack || stack < 0x40000000ULL || stack >= 0x80000000ULL) return HEPU_EINVAL;

    int slot = user_process_current_slot();
    if (slot < 0) return HEPU_ENOSYS;

    /* 子线程从 clone 的返回点继续，rax=0 由 uthread_create 保证 */
    uint64_t tls_base = (flags & CLONE_SETTLS) ? tls : user_process_get_fsbase();
    int tid = uthread_create(slot, ret_rip, stack, tls_base);
    if (tid < 0) return HEPU_EAGAIN;
    /* C2 OPEN-C2-02: 远程 uthread runner 对任意用户程序按需初始化，
     * 不再用可执行文件名 opt-in；单核 init 返回 -3 不影响本地轮转。 */
    { extern int uthread_remote_init(void); (void)uthread_remote_init(); }
    if ((flags & CLONE_CHILD_CLEARTID) && child_tid) {
        extern void uthread_set_clear_tid(int tid, uint64_t addr);
        uthread_set_clear_tid(tid, child_tid);
    }

    user_process_clone_track(tid);   /* 共享页表记账 */

    if ((flags & CLONE_PARENT_SETTID) && parent_tid) {
        int v = tid;
        copy_to_user((void *)parent_tid, &v, sizeof(int));
    }
    if ((flags & CLONE_CHILD_SETTID) && child_tid) {
        int v = tid;
        copy_to_user((void *)child_tid, &v, sizeof(int));
    }
    /* 只有 CLONE_CHILD_CLEARTID 而未置 CLONE_CHILD_SETTID 时，Linux 不在
     * clone 时改写 child_tid，保留父线程刚通过 parent_tid/返回值写入的 TID；
     * 仅在线程退出时清零并 futex 唤醒（见 uthread_set_clear_tid）。
     * 旧实现这里额外写 0，而 glibc pthread_create 的 parent_tid 与 child_tid
     * 同指 pd->tid，会把刚写入的 TID 抹成 0，导致 pthread_join 直接返回、
     * 线程栈被提前缓存复用。 */

    vga_puts("[CLONE] thread tid=");
    vga_put_hex((uint64_t)tid);
    vga_puts(" (shared pml4, entry=0x");
    vga_put_hex(ret_rip);
    vga_puts(", stack=0x");
    vga_put_hex(stack);
    vga_puts(")\n");
    return tid;
}

/* clone3：glibc 2.34+ 的 pthread_create 首选 clone3；未实现时
 * 旧兼容层曾把未知号**当成成功返回 0**，
 * 于是 glibc 以为自己已经是子线程，在父线程栈上跑 start_thread，
 * 触发 allocatestack 的 assert。这里按 struct clone_args 解析后
 * 复用 clone 路径。 */
static int64_t sys_clone3(uint64_t uargs, uint64_t size) {
    extern int copy_from_user(void *kdst, const void *usrc, size_t n);
    if (!uargs || size < 64) return HEPU_EINVAL;
    uint64_t a[8];
    if (copy_from_user(a, (const void *)uargs, 64) != 0) return HEPU_EFAULT;
    uint64_t flags = a[0];
    uint64_t child_tid = a[2], parent_tid = a[3], exit_signal = a[4];
    uint64_t stack = a[5], stack_size = a[6], tls = a[7];
    if (stack && stack_size) stack += stack_size;
    flags |= (exit_signal & 0xFF);
    return sys_clone((int)flags, stack, parent_tid, child_tid, tls);
}
static int64_t sys_creat(const char *path, int mode) {
    /* creat(2) = open(path, O_CREAT|O_WRONLY|O_TRUNC, mode)。
     * H1 起 open 已能原地截断并做权限检查，这里按 POSIX 语义接入。 */
    return fs_do_open(path, 0x40 | 0x200 | 1, mode);
}
static int64_t sys_link(const char *oldp, const char *newp) {
    /* SYS-04b: ext2_64 已支持硬链接；这里只做用户路径拷贝、VFS 分派和
     * Linux errno 映射。后端返回 -2/-17/-18 等具体码，不再一律 EIO。 */
    char oldk[256], newk[256];
    if (copy_user_path(oldk, sizeof(oldk), oldp) < 0) return HEPU_EFAULT;
    if (copy_user_path(newk, sizeof(newk), newp) < 0) return HEPU_EFAULT;
    int prc = fs_perm_check_link(oldk, newk);
    if (prc != 0) return prc;

    int r = vfs64_link(oldk, newk);
    switch (r) {
    case 0:   return 0;
    case -2:  return HEPU_ENOENT;
    case -17: return HEPU_EEXIST;
    case -18: return -18;  /* EXDEV */
    case -38: return HEPU_ENOSYS;
    case -1:  return HEPU_EPERM;
    default:  return HEPU_EIO;
    }
}
static int64_t sys_chown(const char *path, int owner, int group) {
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    return do_chown_path(kpath, owner, group);
}
static int64_t sys_fchown(int fd, int owner, int group) {
    if (fd < 0 || fd >= MAX_FILES || !sys_files[fd].used || sys_files[fd].is_pipe)
        return HEPU_EBADF;
    return do_chown_path(sys_files[fd].path, owner, group);
}
static int64_t sys_lchown(const char *path, int owner, int group) {
    /* 简化文件系统不跟踪符号链接，与 chown 一致 */
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    return do_chown_path(kpath, owner, group);
}
static int64_t sys_getpgrp(void) {
    extern int user_process_get_current_pid(void);
    /* 当前没有进程组表；单进程自成一组，返回自身 pid 是唯一诚实的值。 */
    return user_process_get_current_pid();
}
static int64_t sys_vfork(void) {
    /* dash 的 vfork@GLIBC 可能直接落到 vfork 系统调用。HepuOS 的 fork 是
     * COW 私有副本，对 vfork 调用者同样安全（子进程拿到的就是独立地址空间，
     * 父进程不会被共享内存影响），直接复用 fork。 */
    extern int64_t sys_fork(void);
    return sys_fork();
}
/* setuid/setgid：root 可切换任意用户；非 root 只能切换到当前 uid/gid */
static int64_t sys_setuid(int uid) {
    return user_process_cred_setuid(uid);
}
static int64_t sys_setgid(int gid) {
    return user_process_cred_setgid(gid);
}

/* P0-4: seccomp(2) —— 仅实现 STRICT 模式与动作查询；BPF 过滤器暂不支持 */
static int64_t sys_seccomp(unsigned int op, unsigned int flags, uint64_t args)
{
    extern int user_process_get_current_slot(void);
    int slot = user_process_get_current_slot();

    if (flags != 0) return HEPU_EINVAL;

    switch (op) {
    case SECCOMP_SET_MODE_STRICT:
        /* 已启用后不可重复设置（Linux 亦如此） */
        if (seccomp64_get_mode(slot) != SECCOMP_MODE_DISABLED) return HEPU_EINVAL;
        /* 暂以 root 作为启用条件（尚无 no_new_privs 跟踪） */
        if (user_process_cred_get_euid() != 0) return HEPU_EPERM;
        seccomp64_enable_strict(slot);
        vga_puts("[SECCOMP] strict mode enabled for slot ");
        print_syscall_number(slot);
        vga_puts("\n");
        return 0;

    case SECCOMP_SET_MODE_FILTER: {
        /* P0-5: 安装 cBPF 过滤器。与 strict 一致，已启用后不可重复设置。 */
        if (seccomp64_get_mode(slot) != SECCOMP_MODE_DISABLED) return HEPU_EINVAL;
        if (user_process_cred_get_euid() != 0) return HEPU_EPERM;
        if (!args) return HEPU_EFAULT;

        seccomp_fprog_t prog;
        if (copy_from_user(&prog, (const void *)args, sizeof(prog)) != 0)
            return HEPU_EFAULT;
        if (prog.len == 0 || prog.len > SECCOMP_FILTER_MAX_INSNS || !prog.filter)
            return HEPU_EINVAL;

        /* 逐条拷贝到内核缓冲区后再校验，避免把用户指针留存到分发路径 */
        static seccomp_insn_t filter_tmp[SECCOMP_FILTER_MAX_INSNS];
        for (unsigned int i = 0; i < prog.len; i++) {
            uint64_t addr = prog.filter + (uint64_t)i * sizeof(seccomp_insn_t);
            if (copy_from_user(&filter_tmp[i], (const void *)addr,
                               sizeof(seccomp_insn_t)) != 0)
                return HEPU_EFAULT;
        }

        if (seccomp64_set_filter(slot, filter_tmp, prog.len) != 0) {
            vga_puts("[SECCOMP] invalid BPF filter rejected\n");
            return HEPU_EINVAL;
        }
        vga_puts("[SECCOMP] filter mode enabled for slot ");
        print_syscall_number(slot);
        vga_puts(" (");
        print_syscall_number((int64_t)prog.len);
        vga_puts(" insns)\n");
        return 0;
    }

    case SECCOMP_GET_ACTION_AVAIL: {
        if (!args) return HEPU_EFAULT;
        uint32_t action = 0;
        if (copy_from_user(&action, (const void *)args, 4) != 0) return HEPU_EFAULT;
        /* 已实现的动作：ALLOW / LOG（放行）、ERRNO、KILL_THREAD / KILL_PROCESS。
         * TRAP / TRACE / USER_NOTIF 未实现，明确报告不可用。 */
        if (action == SECCOMP_RET_ALLOW || action == SECCOMP_RET_LOG ||
            action == SECCOMP_RET_ERRNO || action == SECCOMP_RET_KILL_THREAD ||
            action == SECCOMP_RET_KILL_PROCESS)
            return 0;
        return HEPU_EINVAL;
    }

    default:
        return HEPU_EINVAL;
    }
}
static int64_t sys_dup3(int oldfd, int newfd, int flags) {
    /* SYS-04a: dup3 只允许 flags=0 或 O_CLOEXEC；O_CLOEXEC 会落到新 fd 的
     * fd_flags（dup 本身清位，所以复制后再显式置位）。 */
    if (flags != 0 && flags != 02000000) return HEPU_EINVAL;
    if (oldfd == newfd) return HEPU_EINVAL;
    int64_t rc = fd_dup_to(oldfd, newfd, FD_DUP_EXACT);
    if (rc >= 0 && flags == 02000000) {
        uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
        int ti = fd_table_index();
        if (sys_files_tbl[ti][(int)rc].used)
            sys_files_tbl[ti][(int)rc].fd_flags |= 1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
    }
    return rc;
}
static int64_t sys_select(int nfds, uint64_t readfds, uint64_t writefds, uint64_t exceptfds, uint64_t timeout) {
    return select64_impl(nfds, readfds, writefds, exceptfds, timeout);
}
static int64_t sys_poll64(uint64_t fds, int nfds, int timeout_ms) {
    return poll64_impl(fds, nfds, timeout_ms);
}
static int64_t sys_ppoll64(uint64_t fds, int nfds, uint64_t tsp, uint64_t sigmask, uint64_t sigsetsize) {
    (void)sigmask; (void)sigsetsize;
    int ms = -1;
    if (tsp) {
        int64_t sec = 0, nsec = 0;
        if (copy_from_user(&sec, (const void *)tsp, 8) != 0) return HEPU_EFAULT;
        if (copy_from_user(&nsec, (const void *)(tsp + 8), 8) != 0) return HEPU_EFAULT;
        if (sec < 0) sec = 0;
        if (nsec < 0) nsec = 0;
        int64_t v = sec * 1000 + (nsec + 999999) / 1000000;
        if (v > 0x7fffffff) v = 0x7fffffff;
        ms = (int)v;
    }
    return poll64_impl(fds, nfds, ms);
}

/* V0.20.73: ppoll 真实桩 — glibc 启动会调 */
/* V0.55.1: ppoll 实现已就绪但尚未挂入 syscall 表(预留) */
static __attribute__((unused)) int64_t sys_ppoll(uint64_t fds, int nfds, uint64_t timeout, uint64_t sigmask) {
    (void)fds;(void)nfds;(void)timeout;(void)sigmask; return 0;
}

/* SYS-04b: mlock/madvise 不再 ENOSYS。
 * P1-4 把 mlock 落成真正的软件锁定位：被锁的页进入 PAGE_LOCKED，
 * vmm64_swap_out 会跳过它。当前没有 munlock syscall，解锁语义只在
 * mm64_mlock_range(..., 0) 内部预留。 */
static int64_t sys_mlock(uint64_t addr, uint64_t len) {
    extern int mm64_mlock_range(uint64_t addr, uint64_t len, int locked);
    if (len == 0) return HEPU_EINVAL;   /* 保持 SYS-04b 既有探针语义 */
    int rc = mm64_mlock_range(addr, len, 1);
    if (rc == -22) return HEPU_EINVAL;
    if (rc == -12) return HEPU_ENOMEM;
    return 0;
}
static int64_t sys_madvise(uint64_t addr, uint64_t len, int advice) {
    extern int mm64_user_range_mapped(uint64_t addr, uint64_t len);
    extern int mm64_pageout_range(uint64_t addr, uint64_t len);
    if (len == 0) return HEPU_EINVAL;

    /* Linux 先校验 advice，再校验地址范围：未知 advice 即使地址未映射
     * 也必须 EINVAL，不能先落 ENOMEM 把调用方的参数错误掩盖成缺页。 */
#define HEPU_MADV_PAGEOUT 21
    if (advice < 0 || (advice > 3 && advice != HEPU_MADV_PAGEOUT))
        return HEPU_EINVAL;

    if (!mm64_user_range_mapped(addr, len)) return HEPU_ENOMEM;
    if (advice == HEPU_MADV_PAGEOUT) {
        int rc = mm64_pageout_range(addr, len);
        if (rc == -22) return HEPU_EINVAL;
        if (rc == -14) return HEPU_EFAULT;
    }
    return 0;
}

/* V0.20.25: sysinfo - 写内存信息到用户指针
 * 字段顺序沿用既有 ABI：0=totalram, 1=freeram（字节），6=totalswap,
 * 7=freeswap（字节）。2=换出失败计数，3=swap 槽满次数，4=跳过页计数，
 * 5=当前压力等级（0/1/2）。这些新增字段用于 P1-4 回归与压测取证。 */
static int64_t sys_sysinfo(uint64_t out) {
    if (out < 0x40000000ULL || out >= 0x80000000ULL) return -1;
    extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
    extern int swap64_get_stats(uint32_t *used, uint32_t *total);
    extern uint64_t mem_pressure_swapout_fail_count(void);
    extern uint64_t mem_pressure_slot_full_count(void);
    extern uint64_t mem_pressure_skipped_count(void);
    extern int mem_pressure_level(void);
    uint64_t total = 0, used = 0, freeb = 0;
    pmm64_get_stats(&total, &used, &freeb);
    uint32_t swap_used = 0, swap_total = 0;
    int have_swap = (swap64_get_stats(&swap_used, &swap_total) == 0);
    uint64_t buf[8] = {
        total, freeb,
        mem_pressure_swapout_fail_count(),
        mem_pressure_slot_full_count(),
        mem_pressure_skipped_count(),
        (uint64_t)mem_pressure_level(),
        have_swap ? (uint64_t)swap_total * 4096 : 0,
        have_swap ? (uint64_t)(swap_total - swap_used) * 4096 : 0
    };
    for (int i = 0; i < 8; i++) {
        if (copy_to_user((void*)(out + i*8), &buf[i], 8) != 0) return -1;
    }
    return 0;
}

/* V0.20.26: ioctl - 只实现有真实语义的两个请求，其余明确 ENOSYS。 */
#define HEPU_TIOCGWINSZ 0x5413
#define HEPU_FIONREAD   0x541B
#define HEPU_FIONBIO    0x5421
static int64_t sys_ioctl(int fd, uint64_t req, uint64_t arg) {
    /* C3: OSS /dev/dsp ioctl（SNDCTL_DSP_*）。 */
    {
        char dp[256];
        extern int dsp64_is_path(const char *path);
        extern int64_t dsp64_ioctl(uint64_t req, uint64_t arg);
        if (fs_fd_get_path(fd, dp, sizeof(dp)) == 0 && dsp64_is_path(dp))
            return dsp64_ioctl(req, arg);
    }
    /* M2-04: /dev/input/* 的 EVIOCG*。SDL 1.2 靠 EVIOCGBIT 判断哪个
     * eventN 是鼠标、哪个是键盘，所以这几个必须真答。 */
    {
        char ip[256];
        extern int inputdev64_open_id(const char *path);
        extern int inputdev64_ioctl(int id, int owner, unsigned long req, unsigned long arg);
        if (fs_fd_get_path(fd, ip, sizeof(ip)) == 0) {
            int iid = inputdev64_open_id(ip);
            if (iid >= 0) {
                int iown = (fd_table_index() << 16) | (fd & 0xFFFF);
                return inputdev64_ioctl(iid, iown, (unsigned long)req, (unsigned long)arg);
            }
        }
    }
    {
        char tp[256];
        if (fs_fd_get_path(fd, tp, sizeof(tp)) == 0 && tp[0]=='/' && tp[1]=='d' &&
            tp[2]=='e' && tp[3]=='v' && tp[4]=='/' && tp[5]=='t') {
            if (req == 0x4B44 /* KDGKBMODE */ || req == 0x4B62 /* KDGKBMETA */) {
                int v = (req == 0x4B44) ? 2 /* K_RAW */ : 0x40 /* K_KMETA */;
                if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return HEPU_EFAULT;
                return 0;
            }
            if (req == 0x4B46 /* KDGKBENT */ || req == 0x4B47 /* KDSKBENT */) {
                /* struct kbentry { u8 kb_table; u8 kb_index; u16 kb_value; } */
                uint8_t ent[4];
                extern int kbdmap64_get(int, int, uint16_t *);
                extern int kbdmap64_set(int, int, uint16_t);
                if (copy_from_user(ent, (const void *)arg, 4) != 0) return HEPU_EFAULT;
                int table = ent[0], index = ent[1];
                if (req == 0x4B46) {
                    uint16_t v = 0;
                    if (kbdmap64_get(table, index, &v) != 0) return HEPU_EINVAL;
                    ent[2] = (uint8_t)(v & 0xFF);
                    ent[3] = (uint8_t)(v >> 8);
                    if (copy_to_user((void *)arg, ent, 4) != 0) return HEPU_EFAULT;
                    return 0;
                }
                uint16_t nv = (uint16_t)(ent[2] | ((uint16_t)ent[3] << 8));
                return (kbdmap64_set(table, index, nv) == 0) ? 0 : HEPU_EINVAL;
            }
            if (req == 0x4B3B /* KDGETMODE */) {
                int v = 1;  /* KD_GRAPHICS */
                if (copy_to_user((void *)arg, &v, sizeof(v)) != 0) return HEPU_EFAULT;
                return 0;
            }
            if (req == 0x5603 /* VT_GETSTATE */) {
                uint8_t st[6] = {0,0,0,0,0,0};
                if (copy_to_user((void *)arg, st, sizeof(st)) != 0) return HEPU_EFAULT;
                return 0;
            }
            return 0;   /* KDSKBMODE/KDSETMODE/VT_ACTIVATE 等一律接受 */
        }
    }
    /* M2-01: Linux fbdev ioctl。i386 的结构是 32 位布局（unsigned long 4 字节），
     * 64 位 Linux 程序是 8 字节；按当前进程 env_type 分开填。 */
    /* fbdev 的其余写侧 ioctl：调色板/等待垂直同步。
     * FBIOPUT_VSCREENINFO 必须走下面的真切换分支，不能在这里提前 no-op
     * 返回 0 —— 否则 SDL 会以为 8bpp 模式切换成功，直接把 8bpp 影子面
     * 当 32bpp 帧缓冲写，画面变成近黑噪点（0..3 像素值）。 */
    if (req == 0x4605 /* FBIOPUTCMAP */ ||
        req == 0x460A /* FBIOBLANK */     || req == 0x4611 /* FBIO_WAITFORVSYNC */ ||
        req == 0x4606 /* FBIOPAN_DISPLAY */) {
        if (req == 0x460A) return HEPU_ENOSYS;   /* 保持"不支持屏幕空白"的语义 */
        return 0;
    }
    if (req == 0x4600 /* FBIOGET_VSCREENINFO */ || req == 0x4602 /* FBIOGET_FSCREENINFO */) {
        extern const fb_desc_t *gfx64_fb_desc(void);
        extern int user_process_current_env_type(void);
        const fb_desc_t *d = gfx64_fb_desc();
        if (!d) return HEPU_ENOSYS;
        uint8_t buf[160];
        for (unsigned i = 0; i < sizeof(buf); i++) buf[i] = 0;
        if (req == 0x4600) {
            /* fb_var_screeninfo 的字段顺序：xres,yres,xres_virtual,yres_virtual,
             * xoffset,yoffset,bits_per_pixel,grayscale, 然后 red/green/blue/transp
             * 各占 {offset,length,msb_right} 三个 u32。旧实现把 green/blue 的
             * length 写成了 0（偏移整体错位），驱动算颜色掩码会失败。 */
            uint32_t *v = (uint32_t *)buf;
            v[0] = d->width; v[1] = d->height; v[2] = d->width; v[3] = d->height;
            v[4] = 0; v[5] = 0; v[6] = d->bpp; v[7] = 0;   /* grayscale */
            if (d->format == 2 /* RGB565 */) {
                v[8]  = 11; v[9]  = 5; v[10] = 0;   /* red   */
                v[11] = 5;  v[12] = 6; v[13] = 0;   /* green */
                v[14] = 0;  v[15] = 5; v[16] = 0;   /* blue  */
            } else {
                v[8]  = 16; v[9]  = 8; v[10] = 0;
                v[11] = 8;  v[12] = 8; v[13] = 0;
                v[14] = 0;  v[15] = 8; v[16] = 0;
            }
            v[17] = 0; v[18] = 0; v[19] = 0;        /* transp */
            v[20] = 0;                              /* nonstd */
            v[21] = 0;                              /* activate */
            v[22] = d->height; v[23] = d->width;    /* 物理尺寸 mm（占位） */
            v[24] = 0;                              /* accel_flags */
            v[25] = 0;                              /* pixclock */
            if (copy_to_user((void *)arg, buf, sizeof(buf)) != 0) return HEPU_EFAULT;
            return 0;
        }
        /* fb_fix_screeninfo：i386 68 字节 / x86_64 80 字节 */
        const char *id = "hepu-fb0";
        for (int i = 0; id[i] && i < 16; i++) buf[i] = (uint8_t)id[i];
        int wide = (user_process_current_env_type() != 2 /* ENV_LINUX32 */);
        uint64_t smem = d->phys;
        uint32_t smem_len = d->pitch * d->height;
        /* 32/64 位布局的 line_length 分别在 44/48；两个都写，避免
         * env_type 判定偏差导致 SDL 这类按真实 Linux ABI 读的程序拿到 0。 */
        *(uint32_t *)(buf + 44) = d->pitch;
        *(uint32_t *)(buf + 48) = d->pitch;
        *(uint32_t *)(buf + 20) = smem_len;
        *(uint32_t *)(buf + 24) = smem_len;
        *(uint32_t *)(buf + 32) = 2;
        *(uint32_t *)(buf + 36) = 2;
        if (wide) {
            *(uint64_t *)(buf + 16) = smem;              /* smem_start */
            *(uint32_t *)(buf + 24) = smem_len;          /* smem_len */
            *(uint32_t *)(buf + 28) = 0;                 /* type */
            *(uint32_t *)(buf + 32) = 0;                 /* type_aux */
            *(uint32_t *)(buf + 36) = 2;                 /* visual TRUECOLOR */
            *(uint32_t *)(buf + 48) = d->pitch;          /* line_length */
            *(uint32_t *)(buf + 64) = 0;                 /* accel */
            if (copy_to_user((void *)arg, buf, 80) != 0) return HEPU_EFAULT;
        } else {
            *(uint32_t *)(buf + 16) = (uint32_t)smem;    /* smem_start */
            *(uint32_t *)(buf + 20) = smem_len;
            *(uint32_t *)(buf + 24) = 0;
            *(uint32_t *)(buf + 28) = 0;
            *(uint32_t *)(buf + 32) = 2;
            *(uint32_t *)(buf + 44) = d->pitch;          /* line_length */
            *(uint32_t *)(buf + 56) = 0;                 /* accel */
            if (copy_to_user((void *)arg, buf, 68) != 0) return HEPU_EFAULT;
        }
        return 0;
    }
    /* M2-03: fbdev 改模式。真正的切换走 bochs dispi（gfx64_fb_mode_set），
     * 切成功才返回 0；切不了（真机没有 dispi / 非 32bpp）返回 EINVAL，让 SDL
     * 老实退回 shadow surface，而不是以为切成功了却按新几何写旧屏。
     *
     * 抢前台放在切模式之前：合成器一旦按旧几何往新分辨率的屏上提交就会画花，
     * 而 SDL 的调用顺序是 PUT -> GET_FSCREENINFO -> mmap，中间没有同步点。 */
    if (req == 0x4601 /* FBIOPUT_VSCREENINFO */) {
        /* fb_var_screeninfo: xres@0 yres@4 xres_virtual@8 yres_virtual@12
         * xoffset@16 yoffset@20 bits_per_pixel@24 grayscale@28，
         * red/green/blue/transp 各 12 字节(32..79)，nonstd@80，activate@84。
         * bpp 是第 7 个 u32，别按前 3 个取（want[2] 是 xres_virtual）。 */
        uint32_t want[22] = {0};
        if (copy_from_user(want, (void *)arg, sizeof(want)) != 0) return HEPU_EFAULT;
        /* SDL 1.2 的 FB_CheckMode 用 FB_ACTIVATE_TEST(2) 探"这个模式行不行"，
         * 它会连续试 320x240…1600x1200 一串尺寸。以前这里无视 activate 真去切，
         * 最后停在 SDL 试的最后一个 1600x1200 上，越出 3MB LFB 映射直接 panic。 */
        if (want[21] == 2 /* FB_ACTIVATE_TEST */) {
            if (want[6] == 32 && want[0] >= 320 && want[0] <= 4096 &&
                want[1] >= 200 && want[1] <= 2304) return 0;
            return HEPU_EINVAL;
        }
        extern int gfx64_fb_mode_set(uint32_t w, uint32_t h, uint32_t bpp);
        extern int desk_fb_owner_pid(void);
        extern int desk_fb_owner_acquire(int);
        extern void desk_fb_owner_release(int);
        extern int user_process_get_current_pid(void);
        int pid = user_process_get_current_pid();
        if (pid <= 0) return HEPU_EPERM;
        int already = (desk_fb_owner_pid() == pid);
        if (!already && desk_fb_owner_acquire(pid) != 0) return HEPU_EBUSY;
        if (gfx64_fb_mode_set(want[0], want[1], want[6]) != 0) {
            /* 没切成就把刚抢到的前台还回去；否则屏幕会被一个从没画过一帧
             * 的进程永久占着。 */
            if (!already) desk_fb_owner_release(pid);
            return HEPU_EINVAL;
        }
        return 0;
    }
    if (req == 0x4606 /* FBIOPAN_DISPLAY */)
        return 0;
    if (req == HEPU_FIONBIO) {
        /* Steam 的 socket 包装层创建 fd 后立即 ioctl(fd, FIONBIO, &one)；
         * 以前返回 ENOSYS(38)，导致 CreateBoundSocket 直接放弃。 */
        int nb = 0;
        if (!arg || copy_from_user(&nb, (const void *)arg, sizeof(nb)) != 0)
            return HEPU_EFAULT;
        extern int socket64_is_socket(int fd);
        if (socket64_is_socket(fd)) {
            extern int socket64_set_nonblock(int fd, int nb);
            return socket64_set_nonblock(fd, nb ? 1 : 0);
        }
        return 0;
    }
    if (req == HEPU_TIOCGWINSZ) {
        /* 终端固定 80x24；像素宽高为 0（当前没有窗口系统反馈）。 */
        unsigned short ws[4] = { 24, 80, 0, 0 };
        if (copy_to_user((void*)arg, ws, sizeof(ws)) != 0) return HEPU_EFAULT;
        return 0;
    }
    if (req == HEPU_FIONREAD) {
        int n = 0;
        if (fd == 0) {
            extern int keyboard64_haschar(void);
            n = keyboard64_haschar() ? 1 : 0;
        } else {
            fs_fd_info_t fi;
            extern int socket64_is_socket(int fd);
            extern int socket64_poll_events(int fd);
            if (socket64_is_socket(fd)) {
                n = (socket64_poll_events(fd) & 1) ? 1 : 0;
            } else if (fs_fd_snapshot(fd, &fi) == 0 && fi.is_pipe) {
                n = syscall_pipe_bytes(fi.pipe_buf);
            } else {
                return HEPU_EINVAL;
            }
        }
        if (copy_to_user((void*)arg, &n, sizeof(n)) != 0) return HEPU_EFAULT;
        return 0;
    }
    return HEPU_ENOSYS;
}

/* V0.20.75: arch_prctl — 真实现 ARCH_SET_FS (TLS) */
static int64_t sys_arch_prctl(int code, uint64_t addr) {
    if (code == 0x7777) { g_dbg_syscall_trace = (int)addr; g_dbg_syscall_budget = 400; return 0; }
#ifdef HEPU_TRACE_LINUX_SYSCALL
    vga_puts("[PRCTL] code="); print_syscall_number(code);
    vga_puts(" addr="); vga_put_hex(addr);
    vga_puts("\n");
#endif
    if (code == 0x1002 /* ARCH_SET_FS */) {
        /* 写 FS_BASE MSR (0xC0000100) */
        uint32_t lo = (uint32_t)addr;
        uint32_t hi = (uint32_t)(addr >> 32);
        __asm__ volatile("wrmsr" : : "c"(0xC0000100), "a"(lo), "d"(hi));
#ifdef HEPU_TRACE_LINUX_SYSCALL
        {
            uint32_t rlo = 0, rhi = 0;
            __asm__ volatile("rdmsr" : "=a"(rlo), "=d"(rhi) : "c"(0xC0000100));
            vga_puts("[PRCTL] FS_BASE readback="); vga_put_hex(((uint64_t)rhi << 32) | rlo);
            vga_puts("\n");
        }
#endif
        /* V0.33: 同时记到进程上 —— 切回该进程时要能恢复 FS_BASE，
         * 否则线程指针在进程切换后就丢了（glibc 的 TLS 直接崩）。 */
        extern void user_process_set_fsbase(uint64_t base);
        user_process_set_fsbase(addr);
        return 0;
    }
    if (code == 0x1003 /* ARCH_GET_FS */) {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100));
        return (int64_t)((uint64_t)hi << 32 | lo);
    }
    /* V0.33: CPUID 相关（Linux arch_prctl 语义）
     *
     * 旧实现对 0x3001 返回 **-1**。在原始 syscall ABI 里 -1 表示
     * 「通用错误」，errno 要靠别的手段猜；而 Linux 的 arch_prctl 明确规定：
     *   - ARCH_SET_CPUID (0x3001)：硬件不支持 CPUID faulting ⇒ ENODEV (-19)
     *   - ARCH_GET_CPUID (0x3002)：返回 CPUID 是否可用（1 = 可用）
     *   - 其它 code                 ⇒ EINVAL (-22)
     * 见 man7 arch_prctl(2)。
     *
     * 为什么要改：glibc 启动时会调 arch_prctl(ARCH_SET_CPUID, 0)。
     * 旧实现返回 -1，配合「-1 = 未处理」的歧义，上层把这次正常调用
     * 误报成 "[SYSCALL] Unknown syscall: 9E"，日志凭空多一条假故障。
     * 现在返回符合 Linux 语义的 errno，语义确定、不冒充。 */
    if (code == 0x3001) return -19;   /* -ENODEV：本内核不实现 CPUID faulting */
    if (code == 0x3002) return 1;     /* ARCH_GET_CPUID：CPUID 可用 */
    /* 未知 code：Linux 规定 EINVAL */
    vga_puts("[ARCH_PRCTL unknown code=");
    print_syscall_number(code);
    vga_puts("]\n");
    return -22;  /* -EINVAL */
}

/* V0.20.84: getdents64 - P4: 按 fd 路径枚举任意目录
 *
 * 旧实现固定读根目录，且 fd 参数被丢弃。现在语义实现迁到 fs_dir_sys.c：
 * fd -> 路径快照 -> vfs64_iterate -> dirent64 打包。这里只保留 syscall
 * 层的用户指针窗口校验与错误码边界。 */
static int64_t sys_getdents(int fd, uint64_t dirp, int count) {
    if (!ext2_64_is_mounted()) return -9;  /* -EBADF */
    /* 用户窗口校验：旧实现直接解引用 dirp 写用户地址，SMAP 下会内核 #PF */
    if (dirp < 0x40000000ULL || dirp >= 0x80000000ULL) return -1;
    if (count < 19) return 0;
    return fs_do_getdents(fd, dirp, count);
}

/* V0.20.31: set_tid_address - glibc 启动桩 */
static int64_t sys_set_tid_address(uint64_t tidptr) {
    extern int user_process_get_current_pid(void);
    (void)tidptr;  /* clear_child_tid 尚未在退出路径实现 */
    return user_process_get_current_pid();
}
static int64_t sys_set_robust_list(void) {
    /* 退出路径没有清 robust futex；返回 0 会让 pthread 以为已登记。 */
    return HEPU_ENOSYS;
}
static int64_t sys_rseq(void) {
    /* 没有 restartable sequences 的 per-cpu 区；不能假装注册成功。 */
    return HEPU_ENOSYS;
}

/* V0.20.89: readv 与 writev 同构，所有用户 iovec/缓冲区走 copy_from_user/copy_to_user。 */
#define READV_MAX_IOV      1024
#define READV_MAX_TOTAL    (1024*1024)
#define READV_IOV_CHUNK    64
#define READV_BUF_CHUNK    512
static int64_t sys_readv(int fd, uint64_t iov, int iovcnt) {
    if (iovcnt <= 0 || iovcnt > READV_MAX_IOV) return HEPU_EINVAL;
    if (!hepu_is_user_address(iov, (size_t)iovcnt * 16)) return HEPU_EFAULT;

    uint64_t k_iov[READV_IOV_CHUNK * 2];
    int total = 0;

    for (int base_i = 0; base_i < iovcnt; base_i += READV_IOV_CHUNK) {
        int chunk = iovcnt - base_i;
        if (chunk > READV_IOV_CHUNK) chunk = READV_IOV_CHUNK;
        if (copy_from_user(k_iov, (const void *)(iov + (uint64_t)base_i*16),
                           (size_t)chunk*16) != 0) return HEPU_EFAULT;
        for (int i = 0; i < chunk; i++) {
            uint64_t ubase = k_iov[i*2];
            uint64_t ulen  = k_iov[i*2 + 1];
            if (ulen == 0) continue;
            if (total >= READV_MAX_TOTAL) return total;
            if (!hepu_is_user_address(ubase, 0)) return HEPU_EFAULT;
            uint64_t remain = ulen;
            while (remain > 0) {
                uint64_t n = remain > READV_BUF_CHUNK ? READV_BUF_CHUNK : remain;
                /* sys_read 的第二个参数是用户缓冲区；直接把本段 iovec 的
                 * 用户地址传进去，不能再拿内核 kbuf 中转（copy_to_user
                 * 会把内核指针判成非法用户地址，整次 readv 返回 -1）。 */
                int64_t got = sys_read(fd, (char *)ubase, (int)n);
                if (got < 0) return total > 0 ? total : got;
                if (got == 0) return total;
                ubase += (uint64_t)got;
                total += (int)got;
                if ((uint64_t)got < n) return total;
                remain -= (uint64_t)got;
            }
        }
    }
    return total;
}
/* V0.54.12(R4 SC-01): writev 安全加固。
 * 旧实现 ring0 直解用户 iov/iov_base（无 copy_from_user），iovcnt 无上限、
 * per-iov len 为无界 uint64，可触发内核死循环/ring0 缺页并把用户任意地址
 * 内容外发。现在：iovcnt 上限 1024、单次总字节封顶 1MB，所有用户内存走
 * copy_from_user（窗口+映射校验），分块处理避免大栈占用。 */
#define WRITEV_MAX_IOV      1024
#define WRITEV_MAX_TOTAL    (1024*1024)
#define WRITEV_IOV_CHUNK    64   /* 一次拷 64 个 iovec = 1KB 栈 */
#define WRITEV_BUF_CHUNK    512  /* 数据缓冲 512B */
static int64_t sys_writev(int fd, uint64_t iov, int iovcnt) {
    extern void syscall_serial_out(uint8_t c);
    if (iovcnt <= 0 || iovcnt > WRITEV_MAX_IOV) return -1;
    if (!hepu_is_user_address(iov, (size_t)iovcnt * 16)) return -1;

    uint64_t k_iov[WRITEV_IOV_CHUNK * 2];  /* 每项 base+len */
    uint8_t kbuf[WRITEV_BUF_CHUNK];
    int total = 0;

    for (int base_i = 0; base_i < iovcnt; base_i += WRITEV_IOV_CHUNK) {
        int chunk = iovcnt - base_i;
        if (chunk > WRITEV_IOV_CHUNK) chunk = WRITEV_IOV_CHUNK;
        /* 拷贝本批 iovec（copy_from_user 校验窗口与映射） */
        if (copy_from_user(k_iov, (const void *)(iov + (uint64_t)base_i*16),
                           (size_t)chunk*16) != 0) {
            return -1;
        }
        for (int i = 0; i < chunk; i++) {
            uint64_t ubase = k_iov[i*2];
            uint64_t ulen  = k_iov[i*2 + 1];
            /* 窗口外的 iov_base 跳过，保持原 continue 语义 */
            if (!hepu_is_user_address(ubase, 0)) continue;
            /* 累计总长度封顶 */
            uint64_t remain = ulen;
            if ((uint64_t)total + remain > WRITEV_MAX_TOTAL) {
                remain = WRITEV_MAX_TOTAL - (uint64_t)total;
            }
            /* socket 路径直接按 iovec 送入内核 ring：以前每 512B 调一次
             * copy_from_user+send_kbuf，XPutImage 每帧 3MB 要循环 6000+ 次，
             * 在 QEMU TCG 下 swap 光这一项就吃掉 ~150ms/帧。 */
            { extern int socket64_is_socket(int);
              extern int socket64_send(int, const void *, int, int);
              if (socket64_is_socket(fd)) {
                if (remain > (uint64_t)(WRITEV_MAX_TOTAL - total))
                    remain = (uint64_t)(WRITEV_MAX_TOTAL - total);
                if (remain == 0) return total;
                int src = socket64_send(fd, (const void *)(uintptr_t)ubase,
                                        (int)remain, 0);
                if (src < 0) return total > 0 ? total : src;
                total += src;
                if ((uint64_t)src < remain) return total;
                continue;
              }
            }
            /* 非 socket：不能只把字节计入 total 而不落盘。musl stdio 的
             * fclose 缓冲刷新会走 writev（TinyCC 输出 ELF 正踩在这里：
             * open 后 fwrite 缓冲、fclose writev 返回成功但 ext2 文件保持
             * 0 字节）。逐块委托 sys_write，让 fd 表/管道/ext2 统一处理。 */
            uint64_t off = 0;
            while (remain > 0) {
                uint64_t n = remain;
                if (n > WRITEV_BUF_CHUNK) n = WRITEV_BUF_CHUNK;
                int w = (int)sys_write(fd, (const char *)(uintptr_t)(ubase + off), (int)n);
                if (w < 0) return total > 0 ? total : w;
                if (w == 0) return total;
                off += (uint64_t)w;
                remain -= (uint64_t)w;
                total += w;
                if ((uint64_t)w < n) return total;
                if (total >= WRITEV_MAX_TOTAL) return total;
            }
        }
    }
    return total;
}
/* pselect6 / epoll / eventfd2：薄壳，实现见 epoll64.c（v1 仅 LT，限制见头文件）。 */
static int64_t sys_pselect6(int nfds, uint64_t readfds, uint64_t writefds,
                           uint64_t exceptfds, uint64_t timeout, uint64_t sigmask)
{
    return pselect64_impl(nfds, readfds, writefds, exceptfds, timeout, sigmask);
}
static int64_t sys_epoll_create(int flags) { return epoll64_create(flags); }
static int64_t sys_epoll_ctl(int epfd, int op, int fd, const void *event)
{
    return epoll64_ctl(epfd, op, fd, event);
}
static int64_t sys_epoll_wait(int epfd, uint64_t events, int maxevents, int timeout_ms)
{
    return epoll64_wait(epfd, (void *)events, maxevents, timeout_ms);
}

/* V0.20.38: eventfd/clock_gettime/uname 桩（eventfd2 已接入 epoll64.c） */
static int64_t sys_eventfd2(int initval, int flags) { return eventfd64_create(initval, flags); }
static int64_t sys_clock_gettime(int clockid, uint64_t ts) {
    extern uint64_t pit64_get_ticks(void);
    extern uint64_t rtc64_get_timestamp(void);
    if (ts < 0x40000000ULL || ts >= 0x80000000ULL) return HEPU_EFAULT;
    uint64_t sec, nsec;
    if (clockid == 0) {            /* CLOCK_REALTIME: RTC Unix epoch */
        sec = rtc64_get_timestamp();
        nsec = 0;
    } else if (clockid == 1) {     /* CLOCK_MONOTONIC: PIT uptime */
        uint64_t ticks = pit64_get_ticks();
        sec = ticks / 1000;
        nsec = (ticks % 1000) * 1000000;
    } else {
        return HEPU_EINVAL;
    }
    if (copy_to_user((void*)ts, &sec, 8) != 0) return HEPU_EFAULT;
    if (copy_to_user((void*)(ts + 8), &nsec, 8) != 0) return HEPU_EFAULT;
    return 0;
}
static int64_t sys_newuname(uint64_t buf) {
    /* OPEN-HYG-UNAME-01: 去掉每次调用的调试串口噪声，整块校验/复制 390 字节
     * utsname 并传播 EFAULT；不再忽略 copy_to_user 返回值。 */
    const char *names[6] = {"Linux", "localhost", "6.0.0", "1", "x86_64", "*"};
    char uts[6 * 65];
    if (!hepu_is_user_address((uintptr_t)buf, sizeof(uts))) return HEPU_EFAULT;
    memset(uts, 0, sizeof(uts));
    for (int i = 0; i < 6; i++) {
        int k = 0;
        while (names[i][k] && k < 64) {
            uts[i * 65 + k] = names[i][k];
            k++;
        }
    }
    if (copy_to_user((void *)(uintptr_t)buf, uts, sizeof(uts)) != 0)
        return HEPU_EFAULT;
    return 0;
}

/* V0.20.85: futex 真实实现
 * C1: 64 位按线程阻塞。waiter 在 uthread_t 里标 UT_BLOCKED 并真正让出，
 * 支持 FUTEX_WAIT（相对超时）、FUTEX_WAIT_BITSET（绝对超时，可带
 * FUTEX_CLOCK_REALTIME）、FUTEX_WAKE / WAKE_BITSET 与 clear_tid 唤醒。 */
#define FUTEX_OP_MASK           0x7f
#define FUTEX_PRIVATE_FLAG      128
#define FUTEX_CLOCK_REALTIME_F  256
#define FUTEX_TIMEOUT_FAR_MS    0x3FFFFFFFFFFFFFFFULL

static uint64_t futex_add_ms_sat(uint64_t a, uint64_t b)
{
    if (a > FUTEX_TIMEOUT_FAR_MS - b) return FUTEX_TIMEOUT_FAR_MS;
    return a + b;
}

static uint64_t futex_ts_to_ms(uint64_t sec, uint64_t nsec)
{
    uint64_t ns_ms = (nsec + 999999ULL) / 1000000ULL;
    if (sec > (FUTEX_TIMEOUT_FAR_MS - 1000ULL) / 1000ULL) return FUTEX_TIMEOUT_FAR_MS;
    uint64_t ms = sec * 1000ULL;
    if (ms > FUTEX_TIMEOUT_FAR_MS - ns_ms) return FUTEX_TIMEOUT_FAR_MS;
    return ms + ns_ms;
}

/* 返回 0 成功；-22(EINVAL) 参数非法；-14(EFAULT) 读超时结构失败。
 * absolute=1 时按 FUTEX_WAIT_BITSET 的绝对时间解释；realtime=1 用墙钟。
 * *expired=1 表示超时已经到期，调用方在确认 futex 值匹配后直接返回 -110。 */
static int futex_parse_timeout(uint64_t tptr, int absolute, int realtime,
                               uint64_t *out_deadline, int *out_expired)
{
    extern int copy_from_user(void *dst, const void *src, unsigned long size);
    extern uint64_t pit64_get_ms(void);
    extern uint64_t rtc64_get_timestamp(void);
    struct { int64_t tv_sec; int64_t tv_nsec; } ts;
    *out_deadline = 0;
    *out_expired = 0;
    if (!tptr) return 0;                 /* NULL = 无限等待 */
    if (copy_from_user(&ts, (const void *)(uintptr_t)tptr, sizeof(ts)) != 0) return -14;
    if (ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000LL) return -22;
    if (ts.tv_sec < 0) {
        /* 绝对时间戳在 1970 前无意义；相对负值也非法。 */
        return -22;
    }
    uint64_t now = pit64_get_ms();
    uint64_t target = futex_ts_to_ms((uint64_t)ts.tv_sec, (uint64_t)ts.tv_nsec);
    if (!absolute) {
        if (target == 0) { *out_expired = 1; return 0; }
        *out_deadline = futex_add_ms_sat(now, target);
        return 0;
    }
    if (!realtime) {
        if (target <= now) { *out_expired = 1; return 0; }
        *out_deadline = target;
        return 0;
    }
    {
        uint64_t now_real_ms = rtc64_get_timestamp() * 1000ULL;
        if (target <= now_real_ms) { *out_expired = 1; return 0; }
        *out_deadline = futex_add_ms_sat(now, target - now_real_ms);
    }
    return 0;
}

static int64_t sys_futex(uint64_t uaddr, int op, uint32_t val, uint64_t timeout,
                         uint64_t uaddr2, uint32_t val3) {
    (void)uaddr2;
    extern int uthread_futex_wait_current64(uint64_t *f, uint64_t uaddr,
                                            uint32_t expected,
                                            uint64_t deadline_ms, uint32_t bitset,
                                            uint64_t *out_rax);
    extern int uthread_futex_wake_bitset(uint64_t uaddr, int n, uint32_t bitset);
    extern int copy_from_user(void *dst, const void *src, unsigned long size);
    extern int verify_user_read(const void *addr, size_t len);
    extern uint64_t syscall64_pcpu_kernel_rsp(void);

    /* 未知高位标志返回 ENOSYS；基础命令只认 Linux futex 低 7 位。 */
    if (op & ~(FUTEX_OP_MASK | FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME_F)) return -38;
    int cmd = op & FUTEX_OP_MASK;
    int clock_rt = (op & FUTEX_CLOCK_REALTIME_F) != 0;

    if (uaddr & 3ULL) return -22;                 /* futex 字必须 4 字节对齐 */
    if (!verify_user_read((const void *)(uintptr_t)uaddr, sizeof(uint32_t))) return -14;

    if (cmd == 0 || cmd == 9) {                   /* WAIT / WAIT_BITSET */
        uint32_t cur = 0;
        if (copy_from_user(&cur, (const void *)(uintptr_t)uaddr, sizeof(cur)) != 0) return -14;
        if (cur != val) return -11;               /* EAGAIN：值已变，用户态重查 */
        uint32_t bitset = 0xFFFFFFFFu;
        if (cmd == 9) {
            if (val3 == 0) return -22;            /* WAIT_BITSET bitset=0 非法 */
            bitset = val3;
        }
        uint64_t deadline = 0;
        int expired = 0;
        int tr = futex_parse_timeout(timeout, cmd == 9, cmd == 9 && clock_rt,
                                     &deadline, &expired);
        if (tr < 0) return tr;
        if (expired) return -110;                 /* ETIMEDOUT */
        uint64_t *frame = (uint64_t *)(uintptr_t)syscall64_pcpu_kernel_rsp();
        uint64_t out_rax = 0;
        int r = uthread_futex_wait_current64(frame, uaddr, val, deadline, bitset, &out_rax);
        if (r == 1 || r == 2) return (int64_t)out_rax;
        if (r == 3) return -11;                   /* 锁内重查值已变：EAGAIN */
        if (r == -14) return -14;
        /* 无线程台账时不做进程级阻塞；返回 0 让用户态按伪唤醒重查。 */
        return 0;
    } else if (cmd == 1 || cmd == 10) {           /* WAKE / WAKE_BITSET */
        uint32_t bitset = 0xFFFFFFFFu;
        if (cmd == 10) {
            if (val3 == 0) return -22;
            bitset = val3;
        }
        return uthread_futex_wake_bitset(uaddr, (int)val, bitset);
    }
    return -38;                                    /* 其余命令：ENOSYS */
}
static int64_t sys_getrandom(uint64_t buf, int64_t len, uint64_t flags) {
    (void)flags;
    if (buf < 0x40000000ULL || buf >= 0x80000000ULL) return -1;
    if (len <= 0) return 0;
    if (len > 1024) len = 1024;

    /* 密码学安全随机数：使用内核 ChaCha20 CSPRNG。旧实现返回可预测的
     * 确定性序列 (b=i*17+3)，无法用于密钥/nonce/栈金丝雀等安全用途。 */
    extern int csprng_get_bytes(uint8_t *buffer, uint32_t n);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    uint8_t *kbuf = (uint8_t *)kmalloc((uint32_t)len);
    if (!kbuf) return -1;
    if (csprng_get_bytes(kbuf, (uint32_t)len) != 0) {
        kfree(kbuf);
        return -1;
    }
    if (copy_to_user((void *)buf, kbuf, (uint32_t)len) != 0) {
        kfree(kbuf);
        return -1;
    }
    kfree(kbuf);
    return len;
}

/* V0.20.41: dup2 —— 复制到指定 fd；newfd 已占用时覆盖。 */
static int64_t sys_dup2(int oldfd, int newfd) {
    if (oldfd < 0 || oldfd >= MAX_FILES || newfd < 0 || newfd >= MAX_FILES)
        return HEPU_EBADF;
    return fd_dup_to(oldfd, newfd, FD_DUP_EXACT);
}

/* V0.54.12(R4 SC-05)：x86_64 rt_sigaction 系统调用 ABI。
 * glibc 的 sigaction() 会先把用户态 struct sigaction 转成内核 ABI 再发
 * syscall 13：handler@0、flags@8、restorer@16、mask@24（sigset_t 8B，共 32B），
 * 第 4 个参数 sigsetsize=8。此前按 glibc 用户结构解析 152B，把未初始化的
 * sa_restorer 当成用户指针，或把 flags/restorer 混进 mask，导致 Xorg 的
 * sigaction 全部失败（errno 残留 EPERM）且信号语义错误。 */
#define KSA_SA_RESTORER HEPU_SA_RESTORER
struct k_sigaction {
    void (*sa_handler)(int);       /* 0 */
    uint64_t sa_flags;             /* 8 */
    void (*sa_restorer)(void);     /* 16 */
    uint64_t sa_mask;              /* 24, Linux sigset bit n = 信号 n+1 */
};
static int64_t sys_sigaction(int signum, const void *act, void *oldact) {
    extern int user_process_get_current_pid(void);
    extern void user_process_set_signal_handler(int pid, int signum, uint64_t handler);
    extern uint64_t user_process_get_signal_handler(int pid, int signum);
    extern void user_process_set_signal_restorer(int pid, int signum, uint64_t restorer);
    extern uint64_t user_process_get_signal_restorer(int pid, int signum);
    extern void user_process_set_signal_sa_mask(int pid, int signum, uint64_t mask);
    extern uint64_t user_process_get_signal_sa_mask(int pid, int signum);
    extern void user_process_set_signal_flags(int pid, int signum, uint64_t flags);
    extern uint64_t user_process_get_signal_flags(int pid, int signum);
    int pid = user_process_get_current_pid();
    if (signum < 1 || signum >= 32) return HEPU_EINVAL;

    if (act) {
        struct k_sigaction kact;
        if (copy_from_user(&kact, act, sizeof(kact)) != 0) return HEPU_EFAULT;
        /* OPEN-SIG-FLAGS-01: 只接受当前真正实现/保存的 flags；未知位以及
         * SA_SIGINFO/SA_ONSTACK/SA_RESETHAND 等未支持语义明确 EINVAL，
         * 不能静默忽略后让用户态以为处理器语义已经生效。 */
        if ((kact.sa_flags & ~HEPU_SA_SUPPORTED) != 0) return HEPU_EINVAL;
        uint64_t handler = (uint64_t)kact.sa_handler;
        /* 0=SIG_DFL、1=SIG_IGN 为合法特殊值；其余必须落在用户窗口 */
        if (handler > 1 && !hepu_is_user_address(handler, 1)) return HEPU_EFAULT;
        if (kact.sa_restorer && !hepu_is_user_address((uint64_t)kact.sa_restorer, 1))
            return HEPU_EFAULT;
        user_process_set_signal_handler(pid, signum, handler);
        user_process_set_signal_restorer(pid, signum, (uint64_t)kact.sa_restorer);
        user_process_set_signal_flags(pid, signum,
                                      kact.sa_flags & (HEPU_SA_RESTART | HEPU_SA_NODEFER));
        /* Linux sigset 位 n 对应信号 n+1；内核内部位图 bit n = 信号 n。 */
        user_process_set_signal_sa_mask(pid, signum,
                                        (kact.sa_mask << 1) & 0xFFFFFFFEULL);
    }
    if (oldact) {
        struct k_sigaction kold;
        kold.sa_handler = (void (*)(int))user_process_get_signal_handler(pid, signum);
        kold.sa_restorer = (void (*)(void))user_process_get_signal_restorer(pid, signum);
        kold.sa_flags = user_process_get_signal_flags(pid, signum);
        if (kold.sa_restorer) kold.sa_flags |= KSA_SA_RESTORER;
        kold.sa_mask = user_process_get_signal_sa_mask(pid, signum) >> 1;
        if (copy_to_user(oldact, &kold, sizeof(kold)) != 0) return HEPU_EFAULT;
    }
    return 0;
}
static int64_t sys_sigprocmask(int how, const void *setp, void *oldp) {
    /* SYS-04b: 进程级屏蔽字已落到 user_process_t。Linux 的 sigset 位 n
     * 对应信号 n+1，内核内部位图是 bit n = 信号 n，因此入口左移一位、
     * 出口右移一位；SIGKILL/SIGSTOP 由内核侧静默清掉。 */
    extern int user_process_sigprocmask_current(int how, uint64_t mask, uint64_t *old_out);
    extern int user_process_get_signal_mask_current(uint64_t *out);

    uint64_t uset = 0, old = 0;

    int r;
    if (!setp) {
        /* Linux: set==NULL 时 how 被忽略，屏蔽字保持原样，只回读 oldset。 */
        r = user_process_get_signal_mask_current(&old);
    } else {
        if (how < 0 || how > 2) return HEPU_EINVAL;
        if (copy_from_user(&uset, setp, sizeof(uset)) != 0) return HEPU_EFAULT;
        r = user_process_sigprocmask_current(how, uset << 1, &old);
    }
    if (r != 0) return HEPU_EINVAL;

    if (oldp) {
        uint64_t uold = old >> 1;
        if (copy_to_user(oldp, &uold, sizeof(uold)) != 0) return HEPU_EFAULT;
    }
    return 0;
}
static int64_t sys_tgkill(int tgid, int tid, int sig) {
    extern int user_process_kill(int pid);
    extern int user_process_get_current_pid(void);
    extern int process64_is_child(int pid, int parent);
    extern int user_process_current_slot(void);
    extern int uthread_tid_exists_in_owner(int owner, int tid);
    int self = user_process_get_current_pid();
    if (tgid <= 0 || tid <= 0 || sig < 0 || sig > 64) return -22; /* EINVAL */
    if (tgid == self) {
        int owner = user_process_current_slot();
        /* Linux: sig==0 仅做存在性检查，不能杀进程。glibc 的 pthread_kill
         * 和 Steam vprof 清理死线程都靠 tgkill(pid, tid, 0) 的返回值判断线程存活。 */
        int exists = (tid == self) || uthread_tid_exists_in_owner(owner, tid);
        if (!exists) return -3; /* ESRCH */
        if (sig == 0) return 0;
        /* 尚无逐线程信号投递：致命信号按进程终止，其余视为已接受。
         * S0-2: 漏掉 SIGABRT 会让 glibc abort() 的 raise() 返回 0，
         * abort 随后执行 hlt 指令触发 32 位 #GP 并把整机带进 PANIC-0D。 */
        if (sig == 6 || sig == 8 || sig == 9 || sig == 11 || sig == 15)
            return user_process_kill(tgid);
        return 0;
    }
    if (process64_is_child(tgid, self)) {
        if (sig == 0) return 0;
        return user_process_kill(tgid);
    }
    return -3; /* ESRCH */
}

/* kill(pid, sig) = tgkill(-1, pid, sig) */
static int64_t sys_kill(int pid, int sig) {
    extern int user_process_kill(int p);
    extern int user_process_get_current_pid(void);
    extern int process64_is_child(int p, int parent);
    extern void process64_send_signal(int pid, int signum);
    int self = user_process_get_current_pid();
    if (pid <= 0) return -1;
    /* 致命信号（ABRT/FPE/KILL/SEGV/TERM）→ 终止进程 */
    if (sig == 6 || sig == 8 || sig == 9 || sig == 11 || sig == 15) {
        if (pid == self) return user_process_kill(pid);
        if (process64_is_child(pid, self)) return user_process_kill(pid);
        return -1;
    }
    /* 其他信号 → 发pending bitmap，等返回用户态时投递 */
    if (pid == self || process64_is_child(pid, self)) {
        process64_send_signal(pid, sig);
        return 0;
    }
    return -1;  /* EPERM */
}

/* SYS-04b: mremap 接到 fs_mm_sys.c；地址/长度/flags 的完整校验在
 * mm64_mremap 里，和 mmap/munmap 共用同一套用户窗口契约。 */
static int64_t sys_mremap(uint64_t old_addr, uint64_t old_size,
                          uint64_t new_size, int flags, uint64_t new_addr) {
    extern int64_t mm64_mremap(uint64_t, uint64_t, uint64_t, int, uint64_t);
    return mm64_mremap(old_addr, old_size, new_size, flags, new_addr);
}

static int64_t sys_prlimit64(int pid, int resource, const void *newlim, void *oldlim) {
    /* SYS-04b: 只读资源查询。HepuOS 目前没有 fd/栈/内存的硬限制执行器，
     * 允许 new_limit 写回会制造“setrlimit 成功但限制不生效”的假成功；
     * 这里明确 EPERM，并把 old_limit 按真实内核容量填回。 */
    extern int user_process_get_rlimit_current(int resource, uint64_t *cur, uint64_t *max);
    extern int user_process_pid_exists(int pid);
    extern int user_process_get_current_pid(void);

    if (!oldlim && !newlim) return HEPU_EINVAL;
    if (resource < 0 || resource > 15) return HEPU_EINVAL;

    int self = user_process_get_current_pid();
    if (pid != 0 && pid != self) {
        if (!user_process_pid_exists(pid)) return HEPU_ESRCH;
        return HEPU_EPERM;  /* 没有跨进程改限的权限 */
    }

    uint64_t cur = 0, max = 0;
    if (user_process_get_rlimit_current(resource, &cur, &max) != 0)
        return HEPU_EINVAL;

    if (newlim) {
        uint64_t pair[2];
        if (copy_from_user(pair, newlim, sizeof(pair)) != 0) return HEPU_EFAULT;
        /* 目前只实现 RLIMIT_NOFILE 的可写语义：限制真实保存并在 fd 分配时
         * 校验；其余资源保持只读，避免 setrlimit 成功但限制不生效。 */
        if (resource != 7) return HEPU_EPERM;
        extern int user_process_set_nofile_limit(uint64_t, uint64_t);
        int sr = user_process_set_nofile_limit(pair[0], pair[1]);
        if (sr != 0) return sr;
    }

    if (oldlim) {
        uint64_t pair[2] = { cur, max };
        if (copy_to_user(oldlim, pair, sizeof(pair)) != 0) return HEPU_EFAULT;
    }
    return 0;
}

/* V0.20.44: openat/readlink
 * V0.54.6: openat 从「固定返回 fd 3」的桩改为真正打开。
 * glibc 的 ld.so 全部走 openat(AT_FDCWD, "/lib/.../libc.so.6", O_RDONLY)：
 * 旧桩只返回一个从未打开过的 fd，后续 fstat/pread/mmap 全部落空，
 * 动态链接在第一步就失败。 */
/* 供 IA32/int80 兼容层使用：取某个 fd 对应的绝对路径。
 * 32 位 glibc 的 fstatat64/openat 会用 dirfd + 相对文件名，本内核的
 * sys_openat 忽略 dirfd；兼容层必须自己把 dirfd 路径拼回去。 */
int sys_fd_path_copy(int fd, char *out, int cap) {
    /* AT_FDCWD(-100)：32 位程序用 fstatat/openat(AT_FDCWD, "相对名") 是常态
     * （glibc 的 fopen/stat 全走这条）。返回当前进程槽位的真实 cwd。 */
    if (fd == -100) {
        if (cap < 2) return -1;
        int ti = fd_table_index();
        uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
        int i = 0;
        while (g_cwd[ti][i] && i < cap - 1) { out[i] = g_cwd[ti][i]; i++; }
        g_cwd[ti][255] = 0;
        out[i] = 0;
        spinlock_unlock_irqrestore(&g_cwd_lock, cf);
        if (out[0] != '/') { out[0] = '/'; out[1] = 0; }
        return 0;
    }
    if (fd < 3 || fd >= MAX_FILES || !sys_files[fd].used || sys_files[fd].is_pipe)
        return -1;
    if (cap <= 0) return -1;
    int i = 0;
    while (sys_files[fd].path[i] && i < cap - 1) { out[i] = sys_files[fd].path[i]; i++; }
    out[i] = 0;
    return 0;
}

/* M2-07: open(O_NONBLOCK) 的 status flag 要落到 fd 表项上，否则 sys_read
 * 的 nonblock 判定永远为 0 —— Xorg evdev 用 O_RDWR|O_NONBLOCK 打开
 * /dev/input/event0，随后 read 会阻塞在 hlt 上把整个服务器挂死。 */
static int64_t sys_openat_finish(int64_t fd, int flags) {
    if (fd >= 0 && (flags & 0x800)) {
        uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
        int ti = fd_table_index();
        if (fd < MAX_FILES && sys_files_tbl[ti][fd].used)
            sys_files_tbl[ti][fd].status_flags |= 0x800;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
    }
    return fd;
}

static int64_t sys_openat(int dirfd, const char *path, int flags, int mode) {
#ifdef HEPU_TRACE_LINUX_SYSCALL
    { char tp[128]; if (path && copy_user_path(tp, sizeof(tp), path) >= 0)
          vga_printf("[OPENAT] %s fl=%x\n", tp, (unsigned)flags); }
#endif
    /* DYN-04 根因：这里曾调用 user_lib.c 的用户侧 sys_open()，
     * 它在 ring0 内执行 syscall 指令再次进入 syscall_entry_64，
     * swapgs 两次后 GS_BASE 变成 0，入口 push 到 BIOS IVT 的
     * 0xF000FF53... 上 => vector=0x8。内核受理端必须走 fs_do_open。 */
    /* D1 根因：相对路径曾被拼成 "/相对名" 后把内核缓冲传给 fs_do_open
     * （它按用户指针再拷一次 -> EFAULT，dash 显示 EPERM），导致
     * openat(AT_FDCWD, "foo") 读相对文件全部失败。AT_FDCWD 直接交给
     * fs_do_open，由 copy_user_path 统一按进程 cwd 解析并归一化；
     * 真实 dirfd 则把 fd 路径与相对名拼成绝对路径后走内核入口。 */
    if (!path) return HEPU_EFAULT;
    int64_t fd;
    if (dirfd == -100) {
        fd = fs_do_open(path, flags, mode);
    } else {
        char rel[256];
        int n = copy_str_from_user(rel, path, sizeof(rel));
        if (n < 0 || (size_t)n >= sizeof(rel) - 1) return HEPU_EFAULT;
        char kp[512];
        if (rel[0] == '/') {
            if (fs_resolve_user_path(kp, sizeof(kp), rel) < 0) return HEPU_EFAULT;
        } else {
            char base[256], joined[512];
            if (sys_fd_path_copy(dirfd, base, sizeof(base)) != 0) return HEPU_EBADF;
            if (base[0] != '/') return HEPU_EBADF;
            int oi = 0, bl = 0;
            while (base[bl] && bl < 250) bl++;
            for (int i = 0; i < bl; i++) joined[oi++] = base[i];
            if (oi == 0 || joined[oi - 1] != '/') joined[oi++] = '/';
            for (int i = 0; rel[i] && oi < 510; i++) joined[oi++] = rel[i];
            joined[oi] = 0;
            if (fs_resolve_user_path(kp, sizeof(kp), joined) < 0) return HEPU_EFAULT;
        }
        fd = fs_do_open_kernel(kp, flags, mode);
    }
    return sys_openat_finish(fd, flags);
}
static int64_t sys_readlink(const char *path, uint64_t buf, int64_t bufsiz) {
    /* SYS-04b: 读 ext2 快速符号链接。内核先拷到 256 字节栈缓冲，再按实际
     * 长度 copy_to_user；不把结尾 NUL 写进用户缓冲（Linux readlink 语义）。 */
    if (bufsiz <= 0) return HEPU_EINVAL;
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    /* 没有 sysfs，但 fbdev 驱动（fbdevhw）靠 readlink("/sys/class/graphics/fb0")
     * 取设备名；32 位 int80 路径早就做了这条特判，64 位这里一直漏着 →
     * amd64 Xorg 的 fbdev 探测拿不到名字，直接 "No devices detected."
     * （实测 open("/dev/fb0") 成功拿到 fd=6，紧接着 readlink 返回 -2 就放弃）。 */
    {
        static const char ksys[] = "/sys/class/graphics/fb0";
        static const char ktgt[] = "../../devices/platform/hepu-fb/graphics/fb0";
        int same = 1;
        for (int k = 0; ; k++) {
            if (ksys[k] != kpath[k]) { same = 0; break; }
            if (!ksys[k]) break;
        }
        if (same) {
            int n = (int)sizeof(ktgt) - 1;
            if (n > (int)bufsiz) n = (int)bufsiz;
            if (copy_to_user((void *)(uintptr_t)buf, ktgt, (unsigned long)n) != 0)
                return HEPU_EFAULT;
            return n;
        }
    }
    /* /proc/self/exe：steamcmd 的 Plat_GetExecutablePath 靠 readlink 取回
     * 自身绝对路径；没有它会在 main.cpp 断言退出。 */
    {
        static const char kexe[] = "/proc/self/exe";
        int same = 1;
        for (int k = 0; ; k++) {
            if (kexe[k] != kpath[k]) { same = 0; break; }
            if (!kexe[k]) break;
        }
        if (same) {
            extern int user_process_current_exe(char *out, int cap);
            char ep[160];
            int n = user_process_current_exe(ep, sizeof(ep));
            if (n <= 0) return HEPU_ENOENT;
            if (n > (int)bufsiz) n = (int)bufsiz;
            if (copy_to_user((void *)(uintptr_t)buf, ep, (unsigned long)n) != 0)
                return HEPU_EFAULT;
            return n;
        }
    }

    char kbuf[256];
    int want = (bufsiz > (int64_t)sizeof(kbuf)) ? (int)sizeof(kbuf) : (int)bufsiz;
    int r = vfs64_readlink(kpath, kbuf, want);
    if (r == -2)  return HEPU_ENOENT;
    if (r == -22) return HEPU_EINVAL;
    if (r == -38) return HEPU_ENOSYS;
    if (r < 0)    return HEPU_EIO;

    if (copy_to_user((void *)(uintptr_t)buf, kbuf, (size_t)r) != 0)
        return HEPU_EFAULT;
    return r;
}

/* V0.20.49 / P0-4: fcntl 只接真实支持的子集。
 * SYS-04a: F_GETFD/F_SETFD 现在保存 FD_CLOEXEC；F_GETFL/F_SETFL 保存
 * O_NONBLOCK。F_DUPFD 走 fd_dup_to，dup 出来的 fd 与源 fd 共享 open file
 * description 的 offset（见 open_desc_t）。
 * 记录锁、信号 owner、pipe size 等未实现的命令返回 EINVAL。
 * 边界：execve 当前是“创建新进程”的 spawn 语义，新进程不继承父 fd 表，
 * 因此 FD_CLOEXEC 的“执行时关闭”动作没有实际可关闭对象；这里只保证
 * set/get 语义和 dup 清位，不伪造 exec 关闭日志。 */
static int64_t sys_fcntl(int fd, int cmd, int64_t arg) {
    /* socket64 fd 号段在 256..1023，不在 sys_files_tbl 的 256 槽里；Xorg/libxcb
     * 连接后会 fcntl(F_GETFL/F_SETFL) 设置 O_NONBLOCK，若这里直接 EBADF，
     * 客户端会当场销毁刚建立好的 X11 连接。 */
    { extern int socket64_is_socket(int);
      extern int socket64_get_nonblock(int);
      extern int socket64_set_nonblock(int, int);
      if (socket64_is_socket(fd)) {
        if (cmd == 1) {                                  /* F_GETFD */
            extern int socket64_get_cloexec(int);
            return socket64_get_cloexec(fd) ? 1 : 0;
        }
        if (cmd == 2) {                                  /* F_SETFD */
            extern int socket64_set_cloexec(int, int);
            if (arg & ~1LL) return HEPU_EINVAL;
            return socket64_set_cloexec(fd, (arg & 1) ? 1 : 0);
        }
        if (cmd == 3) return 2 | (socket64_get_nonblock(fd) ? 00004000 : 0);
        if (cmd == 4) {                                  /* F_SETFL */
            /* Xorg 用 F_SETFL 清/设 O_NONBLOCK；libxcb 设 O_NONBLOCK。
             * Dpip 传的是 O_NONBLOCK | O_RDWR（old_flags 含访问模式位）。
             * 访问模式位在 F_SETFL 中按 Linux 语义忽略，只维护 nonblock。 */
            if (arg & ~(00004000LL | 3LL)) return HEPU_EINVAL;
            return socket64_set_nonblock(fd, (arg & 00004000) ? 1 : 0);
        }
        return HEPU_EINVAL;
      } }
    if (fd < 0 || fd >= MAX_FILES) return HEPU_EBADF;
    fs_fd_info_t fi;

    switch (cmd) {
    case 0: /* F_DUPFD: 从 arg 起找最小空闲号，不覆盖已有 fd */
        return fd_dup_to(fd, arg, FD_DUP_FROM);
    case 1: /* F_GETFD */
        {
            uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
            int ti = fd_table_index();
            int64_t out = HEPU_EBADF;
            if (sys_files_tbl[ti][fd].used)
                out = sys_files_tbl[ti][fd].fd_flags & 1; /* FD_CLOEXEC */
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return out;
        }
    case 2: /* F_SETFD */
        {
            if (arg & ~1LL) return HEPU_EINVAL;
            uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
            int ti = fd_table_index();
            int64_t out = HEPU_EBADF;
            if (sys_files_tbl[ti][fd].used) {
                if (arg & 1) sys_files_tbl[ti][fd].fd_flags |= 1;
                else sys_files_tbl[ti][fd].fd_flags &= ~1;
                out = 0;
            }
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return out;
        }
    case 3: /* F_GETFL */
        if (fs_fd_snapshot(fd, &fi) != 0) return HEPU_EBADF;
        {
            uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
            int ti = fd_table_index();
            int64_t out = HEPU_EBADF;
            if (sys_files_tbl[ti][fd].used)
                out = (int64_t)(sys_files_tbl[ti][fd].mode |
                                sys_files_tbl[ti][fd].status_flags);
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return out;
        }
    case 4: /* F_SETFL */
        {
            /* O_NONBLOCK 真实生效；O_ACCMODE(3) 按 Linux 语义忽略，
             * 允许调用方传 old_flags|O_NONBLOCK。其余未知位 EINVAL。 */
            if (arg & ~(00004000LL | 3LL)) return HEPU_EINVAL;
            uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
            int ti = fd_table_index();
            int64_t out = HEPU_EBADF;
            if (sys_files_tbl[ti][fd].used) {
                sys_files_tbl[ti][fd].status_flags =
                    (int)(arg & 00004000LL);
                out = 0;
            }
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return out;
        }
    default:
        return HEPU_EINVAL;
    }
}

static int64_t sys_sleep(uint64_t milliseconds);

/* V0.20.50: clock_getres / clock_nanosleep */
static int64_t sys_clock_getres(int clockid, uint64_t res) {
    (void)clockid;
    if (res < 0x40000000ULL || res >= 0x80000000ULL) return HEPU_EFAULT;
    uint64_t sec = 0, nsec = 1000000; /* 1ms */
    copy_to_user((void*)res, &sec, 8);
    copy_to_user((void*)(res + 8), &nsec, 8);
    return 0;
}
static int64_t sys_clock_nanosleep(int clockid, int flags, uint64_t rqtp, uint64_t rmtp) {
    (void)rmtp;
    /* Linux: clock_nanosleep(clockid, flags, request, remain)。
     * 相对睡眠按 duration；TIMER_ABSTIME 按对应时钟的当前值算差值。 */
    if (rqtp < 0x40000000ULL || rqtp >= 0x80000000ULL) return HEPU_EFAULT;
    if (clockid != 0 && clockid != 1) return HEPU_EINVAL;  /* REALTIME / MONOTONIC */
    uint64_t ts[2] = {0, 0};
    if (copy_from_user(ts, (const void*)rqtp, sizeof(ts)) != 0) return HEPU_EFAULT;
    if (ts[1] >= 1000000000ULL) return HEPU_EINVAL;

    uint64_t ms;
    if (flags & 1 /* TIMER_ABSTIME */) {
        extern uint64_t pit64_get_ticks(void);
        extern uint64_t rtc64_get_timestamp(void);
        uint64_t now_sec = (clockid == 0) ? rtc64_get_timestamp()
                                         : pit64_get_ticks() / 1000;
        if (ts[0] < now_sec) return 0;
        ms = (ts[0] - now_sec) * 1000ULL + (ts[1] + 999999ULL) / 1000000ULL;
    } else {
        ms = ts[0] * 1000ULL + (ts[1] + 999999ULL) / 1000000ULL;
    }
    return sys_sleep(ms);
}

/* V0.20.52: newfstatat - 返回 Linux 144 字节 stat
 *
 * V0.33 修复（真实内核缺陷，--cpu max 下表现为内核态 #PF → 整机挂死）：
 *   旧实现把**用户空间指针** path 直接交给 ext2_64_stat()。
 *   ext2_64_stat → ext2_64_resolve_path() 第一件事就是解引用 path[0]/path[1]，
 *   那是纯内核态的指针解引用，没有任何 copy_from_user。
 *   - SMAP 关闭时：ring0 本来就能访问用户页 ⇒ 侥幸不炸（但仍是无校验的
 *     用户指针解引用，属于契约漏洞）；
 *   - SMAP 开启时（--cpu max）：ring0 访问用户页必须先 STAC，否则 #PF ⇒
 *     内核态缺页 ⇒ 直接 hlt 停机。
 *   现象日志：[EXCEPTION] vector=0xE error=0x1 rip=0x10BE43
 *             CR2=0x400AF35D（用户地址）
 *   修复：和其它所有路径类 syscall 一样，先 copy_user_path 到内核缓冲再传。
 */
static int64_t sys_newfstatat(int dirfd, const char *path, uint64_t statbuf, int flags) {
    extern int64_t sys_stat(const char *path, void *statbuf);
    extern int64_t sys_fstat(int fd, void *statbuf);
    /* OPEN-FS-AT-01: 按 Linux fstatat(2) 处理 dirfd/flags：
     *   - 拒绝未识别 flags（只允许 SYMLINK_NOFOLLOW/NO_AUTOMOUNT/EMPTY_PATH）；
     *   - 空路径仅 AT_EMPTY_PATH 走 fstat(dirfd)，否则 ENOENT；
     *   - 非空相对路径以真实 dirfd 为基准拼绝对路径，再走内核路径 stat；
     *   - AT_FDCWD 或绝对路径沿用 sys_stat 的 cwd/绝对路径归一化。
     * 注意 copy_user_path 对空串返回失败，这里先 copy_str 再分流，避免
     * glibc 的 fstatat(fd, "", &st, AT_EMPTY_PATH) 被误报 EFAULT。 */
    if (statbuf < 0x40000000ULL || statbuf >= 0x80000000ULL) return HEPU_EFAULT;
    if (flags & ~(0x100 | 0x800 | 0x1000)) return HEPU_EINVAL;
    if (!path) return HEPU_EFAULT;
    char raw[256];
    int n = copy_str_from_user(raw, path, sizeof(raw));
    if (n < 0 || n >= (int)sizeof(raw) - 1) return HEPU_EFAULT;
    if (n == 0) {
        if (flags & 0x1000) return sys_fstat(dirfd, (void *)(uintptr_t)statbuf);
        return HEPU_ENOENT;
    }
    if (raw[0] == '/' || dirfd == -100)
        return sys_stat(path, (void *)(uintptr_t)statbuf);

    char base[256], joined[512], kp[256];
    if (sys_fd_path_copy(dirfd, base, sizeof(base)) != 0) return HEPU_EBADF;
    if (base[0] != '/') return HEPU_EBADF;
    int oi = 0, bl = 0;
    while (base[bl] && bl < 250) bl++;
    for (int i = 0; i < bl && oi < (int)sizeof(joined) - 2; i++) joined[oi++] = base[i];
    if (oi == 0 || joined[oi - 1] != '/') {
        if (oi >= (int)sizeof(joined) - 2) return HEPU_EFAULT;
        joined[oi++] = '/';
    }
    for (int i = 0; i < n && oi < (int)sizeof(joined) - 1; i++) joined[oi++] = raw[i];
    joined[oi] = 0;
    if (fs_resolve_user_path(kp, sizeof(kp), joined) < 0) return HEPU_EFAULT;
    return sys_stat_kernel_path(kp, (void *)(uintptr_t)statbuf);
}

/* OPEN-FS-PIPE-RACE-01：copy_to_user 失败后的回滚。
 * 只释放仍属于本管道（fd 表项匹配 pslot 且管道 generation 一致）的槽位；
 * 锁序与 close/dup/fork 一致（g_fd_lock -> g_pipe_lock，经 fd_release_desc_locked
 * 内部取管道锁），避免并发 close/槽位重置后误清已复用的新 fd/管道。 */
static void pipe_rollback_pair(int ti, int rfd, int wfd, int pslot, uint32_t gen)
{
    if (pslot < 0 || pslot >= MAX_PIPES) return;
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    g_fd_lock_holder = ti;
    if (g_pipes[pslot].used && g_pipes[pslot].gen == gen) {
        int fds[2] = { rfd, wfd };
        for (int k = 0; k < 2; k++) {
            int fd = fds[k];
            if (sys_files_tbl[ti][fd].used &&
                sys_files_tbl[ti][fd].is_pipe &&
                sys_files_tbl[ti][fd].pipe_buf == pslot) {
                fd_release_desc_locked(ti, fd);
                sys_files_tbl[ti][fd].used = 0;
                sys_files_tbl[ti][fd].is_pipe = 0;
                sys_files_tbl[ti][fd].pipe_buf = -1;
                sys_files_tbl[ti][fd].fd_flags = 0;
                sys_files_tbl[ti][fd].status_flags = 0;
            }
        }
    }
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
}

/* sys_pipe: 创建管道, fds[0]=读端 fds[1]=写端 */
static int64_t sys_pipe_ex(int *fds, int flags) {
    /* Linux pipe2(2) 的 O_NONBLOCK/O_CLOEXEC 必须落到 fd 状态：
     * Xorg 用 pipe2(O_NONBLOCK|O_CLOEXEC) 建信号自管道后立刻 read 排空；
     * 旧 wrapper 忽略 flags，空管道 read 阻塞在 hlt，Xorg 启动即卡死。 */
    if (flags & ~(00004000 | 02000000)) return HEPU_EINVAL;

    int ti = fd_table_index();
    int pslot = -1, rfd = -1, wfd = -1;
    uint32_t gen = 0;

    /* OPEN-FS-PIPE-RACE-01: 管道槽表与 fd 表必须在同一临界区分配/初始化，
     * 锁序 g_fd_lock -> g_pipe_lock（与 close/dup/fork 的 pipe_ref_locked 一致）。
     * copy_to_user 留在锁外，失败时由 pipe_rollback_pair 二次加锁安全回滚。 */
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    g_fd_lock_holder = ti;
    uint64_t pf = spinlock_lock_irqsave(&g_pipe_lock);

    for (int i = 0; i < MAX_PIPES; i++) {
        if (!g_pipes[i].used) { pslot = i; break; }
    }
    if (pslot >= 0) {
        /* 必须从 FS_FD_STDIO_RESERVED(3) 开始: 0/1/2 是 stdio 保留槽位。
         * 旧实现从 0 开始，管道读端拿到 fd 0 会被 sys_read 当 stdin 阻塞，
         * 写端拿到 fd 1 会把内容镜像到串口（rwprobe 暴露过 [0,1]）。
         * OPEN-FS-NOFILE-01: 扫描上限同样受当前进程 RLIMIT_NOFILE 软限制约束。 */
        int max_i = fd_nofile_limit();
        for (int i = FS_FD_STDIO_RESERVED; i < max_i; i++) {
            if (!sys_files_tbl[ti][i].used) {
                if (rfd < 0) rfd = i;
                else { wfd = i; break; }
            }
        }
    }
    if (pslot < 0 || rfd < 0 || wfd < 0) {
        spinlock_unlock_irqrestore(&g_pipe_lock, pf);
        g_fd_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
        return -1;
    }

    gen = ++g_pipe_gen;
    if (gen == 0) gen = ++g_pipe_gen;
    g_pipes[pslot].used = 1;
    g_pipes[pslot].gen = gen;
    g_pipes[pslot].head = g_pipes[pslot].tail = 0;
    g_pipes[pslot].readers = 1;
    g_pipes[pslot].writers = 1;

    sys_files_tbl[ti][rfd].used = 1;
    sys_files_tbl[ti][rfd].is_pipe = 1;
    sys_files_tbl[ti][rfd].pipe_buf = pslot;
    sys_files_tbl[ti][rfd].mode = 0;
    sys_files_tbl[ti][rfd].desc = -1;
    sys_files_tbl[ti][rfd].offset = 0;
    sys_files_tbl[ti][rfd].fd_flags = (flags & 02000000) ? 1 : 0;
    sys_files_tbl[ti][rfd].status_flags = (flags & 00004000) ? 00004000 : 0;
    /* 复用 fd 槽位必须清空旧 path：sys_read 在管道分支之前先按 path 分流
     * /proc、/dev/tty、/dev/input 等特殊文件。若该槽位此前 open 过
     * /proc/cpuinfo 等路径，残留 path 会把 pipe read 劫持到旧伪文件。 */
    sys_files_tbl[ti][rfd].path[0] = 0;
    sys_files_tbl[ti][wfd].used = 1;
    sys_files_tbl[ti][wfd].is_pipe = 1;
    sys_files_tbl[ti][wfd].pipe_buf = pslot;
    sys_files_tbl[ti][wfd].mode = 1;
    sys_files_tbl[ti][wfd].desc = -1;
    sys_files_tbl[ti][wfd].offset = 0;
    sys_files_tbl[ti][wfd].fd_flags = (flags & 02000000) ? 1 : 0;
    sys_files_tbl[ti][wfd].status_flags = (flags & 00004000) ? 00004000 : 0;
    sys_files_tbl[ti][wfd].path[0] = 0;

    spinlock_unlock_irqrestore(&g_pipe_lock, pf);
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);

    /* 写回用户空间；失败则回滚已分配的管道与 fd，避免泄漏 */
    if (copy_to_user(&fds[0], &rfd, sizeof(int)) != 0 ||
        copy_to_user(&fds[1], &wfd, sizeof(int)) != 0) {
        pipe_rollback_pair(ti, rfd, wfd, pslot, gen);
        return -1;
    }
    return 0;
}

static int64_t sys_pipe(int *fds) {
    return sys_pipe_ex(fds, 0);
}

/* sys_stat / sys_fstat 已搬到 fs_stat_sys.c（§5-5 第 2 批）。
 * 这里只留声明: syscall 层负责"号 → 函数"的映射, 语义实现归 fs。 */
extern int64_t sys_stat(const char *path, void *statbuf);
extern int64_t sys_fstat(int fd, void *statbuf);

/* sys_readdir: 列目录，写入用户缓冲 outbuf（每项 "name\0type\0"），返回字节数。
 *
 * SEC-05: 旧实现把 names[64][256] / types[64] 放在函数内 static（16 KB 常驻 BSS，
 * 靠全局锁串行防止多核互相覆盖），并在栈上开 2048 字节 staging 缓冲。现在：
 *  - names/types 与 VFS dirent 改为调用期 kmalloc，函数返回前 kfree；
 *  - 不再设 2048B 内部打包上限：先按真实长度确认装得下用户缓冲，再逐项
 *    copy_to_user；用户缓冲不足直接 -1，不静默截断；
 *  - 枚举的中间缓冲全部在调用方私有内存，不再需要全局锁；
 *  - 分配失败 / 路径非法 / 用户缓冲过小一律返回 -1，不写半截。 */
extern int ext2_64_list_dir_entries(const char *path, char names[][256], uint8_t *types, int max);
static int64_t sys_readdir(const char *path, char *outbuf, int outsz)
{
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);

    char kernel_path[256];
    if (copy_user_path(kernel_path, sizeof(kernel_path), path) < 0) return -1;
    if (outsz <= 2) return -1;

    /* S5: 先走 VFS 后端枚举（统一 vfs_dirent staging）；未挂载/后端不支持时
     * 落到下面的 ext2 直调旧路径，对外打包格式（name\0type\0）不变。 */
    struct vfs_dirent *de = (struct vfs_dirent *)kmalloc(
        READDIR_MAX_ENTRIES * sizeof(struct vfs_dirent));
    if (!de) return -1;

    int n = vfs64_iterate(kernel_path, de, READDIR_MAX_ENTRIES);

    if (n >= 0) {
        /* 先按真实长度估算总占用，装不下用户缓冲直接失败（与旧实现 R3-2 同口径）。 */
        int used = 0;
        for (int i = 0; i < n; i++) {
            int l = 0; while (de[i].d_name[l]) l++;
            int need = l + 3;
            used += need;
        }
        if (used > outsz) { kfree(de); return -1; }

        int off = 0;
        for (int i = 0; i < n; i++) {
            int l = 0; while (de[i].d_name[l]) l++;
            int need = l + 3;
            char t = de[i].d_type == VFS_DT_DIR ? 'd' : 'f';
            if (copy_to_user(outbuf + off, de[i].d_name, (size_t)l) != 0) goto vfs_fail;
            if (copy_to_user(outbuf + off + l, "", 1) != 0) goto vfs_fail;
            if (copy_to_user(outbuf + off + l + 1, &t, 1) != 0) goto vfs_fail;
            if (copy_to_user(outbuf + off + l + 2, "", 1) != 0) goto vfs_fail;
            off += need;
        }
        kfree(de);
        return off;
    }
    kfree(de);

    /* ---- 回退：ext2 直调（旧实现，行为不变） ---- */
    char (*names)[256] = (char (*)[256])kmalloc(READDIR_MAX_ENTRIES * 256);
    uint8_t *types = (uint8_t *)kmalloc(READDIR_MAX_ENTRIES);
    if (!names || !types) { kfree(names); kfree(types); return -1; }

    n = ext2_64_list_dir_entries(kernel_path, names, types, READDIR_MAX_ENTRIES);
    if (n < 0) { kfree(names); kfree(types); return -1; }
    int used = 0;
    for (int i = 0; i < n; i++) {
        int l = 0; while (names[i][l]) l++;
        used += l + 3;
    }
    if (used > outsz) { kfree(names); kfree(types); return -1; }

    int off = 0;
    for (int i = 0; i < n; i++) {
        int l = 0; while (names[i][l]) l++;
        int need = l + 3;
        char t = types[i] ? 'd' : 'f';
        if (copy_to_user(outbuf + off, names[i], (size_t)l) != 0) goto fail;
        if (copy_to_user(outbuf + off + l, "", 1) != 0) goto fail;
        if (copy_to_user(outbuf + off + l + 1, &t, 1) != 0) goto fail;
        if (copy_to_user(outbuf + off + l + 2, "", 1) != 0) goto fail;
        off += need;
    }
    kfree(names); kfree(types);
    return off;

vfs_fail:
    kfree(de);
    return -1;
fail:
    kfree(names); kfree(types);
    return -1;
}

/* R3-7: per-process fork 快照槽。
 *
 * 布局必须与 entry_64.S 的偏移严格一致（那份汇编按字面偏移取字段）:
 *   0x00 child_pml4   0x08 child_rip    0x10 child_rsp   0x18 child_rflags
 *   0x20 parent_cr3   0x28 parent_rip   0x30 parent_rflags  0x38 parent_ustack
 *   0x40 parent_retval  0x48 parent_kstack  0x50 parent_gprs[15]  0xc8 busy
 * 改这里必须同时改 entry_64.S 的偏移，_Static_assert 会拦住大小变化。
 */
typedef struct {
    uint64_t child_pml4;        /* 0x00 */
    uint64_t child_rip;         /* 0x08 */
    uint64_t child_rsp;         /* 0x10 */
    uint64_t child_rflags;      /* 0x18 */
    uint64_t parent_cr3;        /* 0x20 */
    uint64_t parent_rip;        /* 0x28 */
    uint64_t parent_rflags;     /* 0x30 */
    uint64_t parent_ustack;     /* 0x38 */
    uint64_t parent_retval;     /* 0x40 */
    uint64_t parent_kstack;     /* 0x48 */
    uint64_t parent_gprs[15];   /* 0x50 .. 0xc0 */
    uint64_t parent_detached;   /* 0xc8: 父进程已从 sys_fork 分离；保留字段，退出路径不再依赖 */
    uint64_t child_compat;      /* 0xd0: 1 = i386 兼容态子进程（iretq 返回，不用 sysretq） */
    uint64_t child_gsbase;      /* 0xd8: compat 子进程的 IA32_GS_BASE（user TLS） */
} fork_snap_t;
typedef char fork_snap_layout_check[(sizeof(fork_snap_t) == 224) ? 1 : -1];

/* P2-2: 必须覆盖 PROCESS64_MAX_SLOTS(64)，32 槽会在第 33 个用户进程 fork 时
 * 以 bad child slot 失败，导致 32 窗口上限永远无法达成。 */
#define FORK_SNAP_SLOTS 64
static fork_snap_t g_fork_snaps[FORK_SNAP_SLOTS];
/* M2-07: fork 子进程的 FS_BASE（glibc TLS）。fork_trampoline 直接 sysret 进用户态，
 * 不经过 user_process_switch 的 wrmsr 恢复，于是子进程带着 AP 上的残留 FS_BASE
 * 跑 Xorg 代码，回来第一个 free() 就 #PF。这里按快照槽记一份，进用户态前写入 MSR。 */
static uint64_t g_fork_snap_fsbase[FORK_SNAP_SLOTS];
uint64_t syscall64_fork_snap_fsbase(uint64_t snap)
{
    uint64_t base = (uint64_t)(uintptr_t)&g_fork_snaps[0];
    if (snap < base) return 0;
    uint64_t idx = (snap - base) / sizeof(fork_snap_t);
    if (idx >= FORK_SNAP_SLOTS) return 0;
    return g_fork_snap_fsbase[idx];
}
uint64_t syscall64_fork_snap_compat(uint64_t snap)
{
    uint64_t base = (uint64_t)(uintptr_t)&g_fork_snaps[0];
    if (snap < base) return 0;
    uint64_t idx = (snap - base) / sizeof(fork_snap_t);
    if (idx >= FORK_SNAP_SLOTS) return 0;
    return g_fork_snaps[idx].child_compat;
}
uint64_t syscall64_fork_snap_gsbase(uint64_t snap)
{
    uint64_t base = (uint64_t)(uintptr_t)&g_fork_snaps[0];
    if (snap < base) return 0;
    uint64_t idx = (snap - base) / sizeof(fork_snap_t);
    if (idx >= FORK_SNAP_SLOTS) return 0;
    return g_fork_snaps[idx].child_gsbase;
}

/* 进程槽复用/退出时清掉该槽的 fork 快照。否则槽被普通进程（如桌面每 6 秒
 * 拉起的 logd）再次使用时，sys_fork_child_exit_now() 会把残留的 child_pml4
 * 误认成本进程是 fork 子进程，把当前核切走并永久 hlt（G1 恢复桌面卡死根因）。 */
void syscall64_clear_fork_snap(int proc_idx)
{
    if (proc_idx < 0 || proc_idx >= FORK_SNAP_SLOTS) return;
    g_fork_snaps[proc_idx].child_pml4 = 0;
    g_fork_snaps[proc_idx].child_rip = 0;
    g_fork_snaps[proc_idx].child_rsp = 0;
    g_fork_snaps[proc_idx].child_rflags = 0;
    g_fork_snaps[proc_idx].parent_cr3 = 0;
    g_fork_snaps[proc_idx].parent_rip = 0;
    g_fork_snaps[proc_idx].parent_rflags = 0;
    g_fork_snaps[proc_idx].parent_kstack = 0;
    g_fork_snaps[proc_idx].parent_ustack = 0;
    g_fork_snaps[proc_idx].parent_retval = 0;
    g_fork_snaps[proc_idx].child_compat = 0;
    g_fork_snaps[proc_idx].child_gsbase = 0;
    g_fork_snap_fsbase[proc_idx] = 0;
}

/* 调度器切到某进程时调用：把该进程的快照槽挂到本核 per-CPU 的 %gs:0x10 */
void syscall64_bind_fork_snap(int proc_idx)
{
    /* SEC-04: 同步本 CPU 的 process64 槽，供凭据访问器选择 fork 子进程快照。 */
    user_process_cred_bind_proc64(proc_idx);
    {
        extern int process64_pid_at_index(int);
        extern void user_process_bind_proc64_pid(int, int);
        int bpid = process64_pid_at_index(proc_idx);
        if (bpid > 0) user_process_bind_proc64_pid(proc_idx, bpid);
    }
    if (proc_idx < 0 || proc_idx >= FORK_SNAP_SLOTS) proc_idx = 0;
    syscall64_set_fork_snap((uint64_t)&g_fork_snaps[proc_idx]);
}

/* V0.33.8: fork 父进程返回上下文 (子进程exit后直接回父进程) */
uint64_t g_fork_parent_rip = 0;
uint64_t g_fork_parent_rsp = 0;
uint64_t g_fork_parent_rflags = 0;
uint64_t g_fork_parent_cr3 = 0;
uint64_t g_fork_parent_kstack = 0;
uint64_t g_fork_parent_ustack = 0;
uint64_t g_fork_parent_retval = 0;
/* V0.33.10: 父进程GPR快照 (独立于内核栈, 被子进程syscall覆盖) */
uint64_t g_fork_parent_gprs[15];

/* 把当前执行流按 fork 子进程结束：置 ZOMBIE、销毁子地址空间并切回父进程
 * waitpid 的上下文。正常 fork 子进程 exit(2) 和 exec 目标异常终止后
 * sys_execve 的返回路径都走这里。返回 0 表示当前不是 fork 子进程。 */
static int sys_fork_child_exit_now(int code)
{
    extern int process64_current_index(void);
    extern int user_process_current_is_nested_exec(void);
    /* 嵌套同步 exec 目标（如 GUI 终端 shell 的 run hello）退出时必须返回
     * 调用者；外层 fork 快照只属于 shell 自己，不能被它误消费。 */
    if (user_process_current_is_nested_exec()) return 0;
    int _fci = process64_current_index();
    fork_snap_t *_fsn = (_fci >= 0 && _fci < FORK_SNAP_SLOTS)
                        ? &g_fork_snaps[_fci] : (fork_snap_t *)0;
    /* 只有真正的 fork 子进程才走这条路径：它占用一个 >0 的调度槽。
     * 用户 shell 等 owner 进程可能落在 idle 槽（idx=0），不能因为
     * g_fork_snaps[0] 有旧快照就被误判成 fork 子进程。 */
    if (!(_fci > 0 && _fsn && _fsn->child_pml4 && _fsn->parent_kstack))
        return 0;
    vga_puts("\n[SYSCALL64] fork-child exit pidx=");
    print_syscall_number((int64_t)_fci);
    vga_puts(" code=");
    print_syscall_number((int64_t)code);
    vga_puts(" curidx=");
    print_syscall_number((int64_t)process64_current_index());
    { extern uint64_t syscall64_pcpu_ret_rip(void);
      vga_puts(" retrip="); print_syscall_number((int64_t)syscall64_pcpu_ret_rip()); }
    vga_puts("\n");
    extern int process64_set_zombie_current(int code);
    extern void process64_fork_exit_to_scheduler(uint64_t child_pml4);
    /* SEC-02: process64_set_zombie_current() 会调用 syscall64_clear_fork_snap()
     * 清零本槽快照（含 child_pml4），因此必须在置 ZOMBIE 之前取出子进程页表；
     * 否则传给退出路径的是 0，子进程地址空间和 swap 槽永远不会被销毁。 */
    uint64_t child_pml4 = _fsn->child_pml4;
    _fsn->child_pml4 = 0;
    process64_set_zombie_current(code);
    user_process_cred_fork_leave(_fci);
    process64_fork_exit_to_scheduler(child_pml4);
    while (1) { __asm__ volatile("hlt"); }
    return 1;
}

/* sys_exit */
static void sys_exit(int code)
{
    /* SEC-02: fork 子进程没有自己的 user_process 槽（它借用父进程的槽运行），
     * 因此绝对不能走下面的 owner/uthread 清理或 user_exit_to_kernel：
     * 那会释放父进程的槽、把全局用户状态清掉。子进程只置 ZOMBIE、销毁
     * 自己的用户地址空间，然后让调度器把当前核切走。 */
    if (sys_fork_child_exit_now(code)) { while (1) { __asm__ volatile("hlt"); } }

    /* pthread 线程退出：Linux 里 clone 线程和主线程共用 exit(2)，
     * 但内核只结束这条执行流。识别出 clone 线程后切到同进程的兄弟线程，
     * 绝不把整个进程带走（否则 pthread_join 前进程就没了）。 */
    { extern int uthread_current_is_clone(void);
      extern int uthread_exit_current(void);
      if (uthread_current_is_clone()) {
          if (uthread_exit_current()) return;   /* sysret 重定向已在槽里设好 */
      } }

    /* §5-4 附 第 3 条: owner 退出必须自动回收, 不依赖用户态主动 release。
     * 桌面/合成进程崩了如果不回收, 前台永远被一个已死的 pid 占着, 屏幕永久
     * 冻结 —— 而这时候恰恰最需要看到错误信息。放在最前面: 后面任何事情失败
     * 都不能跳过这一步。非 owner 调用时 shared 侧自行忽略, 无副作用。 */
    { extern int desk_fb_owner_pid(void);
      extern void desk_fb_owner_release(int);
      extern int user_process_get_current_pid(void);
      int _p = user_process_get_current_pid();
      if (_p >= 0 && desk_fb_owner_pid() == _p) {
          fb_owner_mapping_reset();
          desk_fb_owner_release(_p);
          /* M2-03: 用户态改过分辨率就先切回桌面模式再放前台，否则桌面会按
           * 旧几何往新尺寸的屏上画。restore 内部自己判断有没有切过。 */
          extern int gfx64_fb_mode_restore(void);
          if (gfx64_fb_mode_restore() == 0) vga_puts("[FB] mode restored on exit\n");
          vga_puts("[FB] owner released on exit\n");
      } }

    /* V0.57.5: 退出前先摘掉本进程的用户线程。
     * 否则 exit 的处理过程里还会被 tick 切到同进程的其它线程，
     * 切回来时帧已经不是这条执行流的了 —— 实测表现为退出瞬间 rip=0 的 #PF。 */
    { extern int user_process_current_slot(void);
      extern void uthread_clear_owner(int);
      int sl = user_process_current_slot();
      if (sl >= 0) uthread_clear_owner(sl); }

    if (!uproc_exec_log_quiet() || (int64_t)code != 0) {
        vga_puts("\n[SYSCALL64] Process exited with code ");
        print_syscall_number((int64_t)code);
        vga_puts("\n");
    }

    /* 普通（非 fork）用户进程退出：回收自己的 user_process 槽并返回 Shell。 */
    extern void user_exit_to_kernel(void);
    user_exit_to_kernel();

    while (1) { asm volatile("hlt"); }
}

/* M67 OPEN-06: 用户态邮箱。发送端只做拷贝+入队；接收端非阻塞，
 * 让 daemon 能在自己的 tick 循环里轮询，不把整个用户调度器挂死。 */
static uint32_t ipc_user_pid(void)
{
    extern int user_process_current_pid(void);
    extern int process64_get_current_pid(void);
    int pid = user_process_current_pid();
    if (pid > 0) return (uint32_t)pid;
    return (uint32_t)process64_get_current_pid();
}

static int64_t sys_ipc_queue_create(void)
{
    int rc = ipc64_queue_create(ipc_user_pid());
    return rc >= 0 ? 0 : -1;
}

/* 256/268 字节不能放内核栈：64 位 syscall 栈只有几 KB，深调用链下
 * 会踩到 stack canary。按 CPU 用固定 scratch，互不覆盖。 */
static uint8_t g_ipc_tx_scratch[16][IPC64_DATA_MAX];
static ipc64_message_t g_ipc_rx_scratch[16];

static uint32_t ipc_scratch_cpu(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t cpu = smp_get_current_cpu();
    return cpu < 16 ? cpu : 0;
}

static int64_t sys_ipc_send(uint32_t target_pid, uint32_t type,
                            uint64_t data_ptr, uint32_t length)
{
    if (length > IPC64_DATA_MAX) return -1;
    uint8_t *buf = g_ipc_tx_scratch[ipc_scratch_cpu()];
    if (length > 0) {
        if (copy_from_user(buf, (const void *)(uintptr_t)data_ptr, length) != 0)
            return -1;
    }
    return ipc64_send(ipc_user_pid(), target_pid, type, buf, length) == 0 ? 0 : -1;
}

static int64_t sys_ipc_recv(uint64_t msg_ptr)
{
    if (msg_ptr == 0) return -1;
    uint32_t pid = ipc_user_pid();
    ipc64_message_t *msg = &g_ipc_rx_scratch[ipc_scratch_cpu()];
    if (ipc64_peek(pid, msg) != 1) return 0;
    if (copy_to_user((void *)(uintptr_t)msg_ptr, msg, sizeof(*msg)) != 0)
        return -1;       /* 不 drop：下次重试还能拿到同一条 */
    (void)ipc64_drop(pid);
    return 1;
}

static int64_t wrap_ipc_queue_create(int64_t a1, int64_t a2, int64_t a3,
                                      int64_t a4, int64_t a5, int64_t a6)
{
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_ipc_queue_create();
}

static int64_t wrap_ipc_send(int64_t a1, int64_t a2, int64_t a3,
                             int64_t a4, int64_t a5, int64_t a6)
{
    (void)a5; (void)a6;
    return sys_ipc_send((uint32_t)a1, (uint32_t)a2, (uint64_t)a3, (uint32_t)a4);
}

static int64_t wrap_ipc_recv(int64_t a1, int64_t a2, int64_t a3,
                             int64_t a4, int64_t a5, int64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_ipc_recv((uint64_t)a1);
}

/* K0: 64 位共享内存段 syscall。create 只分配物理页并返回段 id；
 * attach 把段映射到当前进程地址空间，返回用户 VA（失败 -1）。 */
static int64_t wrap_shm_create(int64_t a1, int64_t a2, int64_t a3,
                               int64_t a4, int64_t a5, int64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int user_process_get_current_pid(void);
    return (int64_t)shm64_create((uint64_t)a1, user_process_get_current_pid());
}

static int64_t wrap_shm_attach(int64_t a1, int64_t a2, int64_t a3,
                               int64_t a4, int64_t a5, int64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int user_process_get_current_pid(void);
    return shm64_attach((int)a1, user_process_get_current_pid());
}

static int64_t wrap_shm_release(int64_t a1, int64_t a2, int64_t a3,
                                int64_t a4, int64_t a5, int64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int user_process_get_current_pid(void);
    return (int64_t)shm64_detach((int)a1, user_process_get_current_pid());
}

/* sys_getpid */
static int64_t sys_getpid(void)
{
    /* 旧实现固定返回 1，shell `pid` 与任何依赖 PID 的用户程序都拿到假值。
     * 隔离用户进程优先取 UPROC 槽的真实 PID；内核/原生上下文再回落调度器。 */
    extern int user_process_current_pid(void);
    extern int process64_get_current_pid(void);
    int pid = user_process_current_pid();
    if (pid > 0) return pid;
    pid = process64_get_current_pid();
    return pid > 0 ? pid : 1;
}

/* sys_time */
static int64_t sys_time(void)
{
    extern uint64_t rtc64_get_timestamp(void);
    return (int64_t)rtc64_get_timestamp();  /* Unix epoch 秒 */
}

/* sys_brk：真正按需映射/释放堆页。增长时分配物理页映射到用户堆区（可写、用户、NX）；
 * 收缩时取消映射并归还物理页。堆不可执行（W^X：数据页 NX，代码页不可写）。 */
static int64_t sys_brk(uint64_t addr)
{
    /* V0.33: 堆区搬进用户窗口的私有分区。
     *
     * 缺陷（真实存在）：原来堆在 0x40100000-0x60000000 —— 那是用户窗口
     * 的**前 1GB**，在隔离模式下会落到**内核共享的 PDPT[0]** 里：
     *   - 用户堆的映射写进了内核的页表树；
     *   - brk 收缩时 vmm64_unmap_page 还会把内核低身份映射用的
     *     2MB 大页整段拆掉（见 vmm64.c 的 V0.33 修复）。
     * 结果是内核随后访问自己的物理内存会打到别的物理页上，
     * 表现为「写用户栈没写进去」「读回来是别的内容」。
     *
     * 现在按 docs 的用户窗口分区契约，堆独占 [0x68000000,0x70000000)：
     * 落在用户窗口的 PDPT[1] 私有区里，映射只影响本进程 ✓。
     * 同时 break 改为每进程独立（user_process_get_brk/set_brk）。
     */
    #define USER_BRK_BASE  0x68000000ULL  /* 堆区起点（用户窗口私有分区） */
    #define USER_BRK_LIMIT 0x6F000000ULL  /* 堆区上限（留 1MB 给栈区下方） */
    #define USER_BRK_INIT  0x68010000ULL  /* 初始 break（留一页余量） */
    /* V0.33: TLS 预留区
     *
     * glibc 的 static-PIE 在 __libc_setup_tls 里**自己**算 TLS 块的位置：
     * 它把 TLS 块放在「程序 break 往下一点点」的地方（实测约 brk 起点下方
     * 2.6MB），并直接把 TLS 初始化镜像 memcpy 进去。
     * Linux 上这段内存是内核通过 PT_TLS 预留好的；Hepu 没有这个机制，
     * 于是 glibc 往一块没人映射的地址写 → #PF（CR2 落在 brk 起点下方）。
     *
     * 处理办法（确定性优先于丰富性）：堆第一次使用时，把 break 下方
     * 这段地址一次性映射好（数据页、可写、用户、NX）。地址落在用户窗口
     * 的私有分区里，不会动内核的页表。
     */
    #define USER_TLS_RESERVE (8UL * 1024 * 1024)
    #define BRK_PAGE_SIZE  4096ULL
    #define BRK_PAGE_MASK  (~(BRK_PAGE_SIZE - 1))

    extern uint64_t user_process_get_brk(void);
    extern void user_process_set_brk(uint64_t brk);
    uint64_t program_break = user_process_get_brk();
    if (!program_break) program_break = USER_BRK_INIT;

    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
    extern uint64_t pmm64_alloc_page(void);
    extern void pmm64_free_page(uint64_t phys);
    /* 页标志（与 vmm64.c 一致） */
    #define BRK_P  0x001ULL
    #define BRK_W  0x002ULL
    #define BRK_U  0x004ULL
    #define BRK_NX (1ULL << 63)

    if (addr == 0) return program_break;
    if (addr < USER_BRK_BASE || addr > USER_BRK_LIMIT) return program_break;

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) { program_break = addr; user_process_set_brk(addr); return program_break; }

    if (addr > program_break) {
        /* S1 内存模型优化：brk 增长与 8MB TLS 预留不再预分配物理页/预扣配额，
         * 只登记匿名 RW/NX VMA；首次访问在 #PF 里清零分配，配额逐页 charge。 */
        extern int user_process_tls_reserve_done(void);
        extern void user_process_tls_reserve_mark(void);
        extern int mm64_vma_register_range(uint64_t start, uint64_t end, uint32_t prot);
        if (!user_process_tls_reserve_done()) {
            uint64_t tlo = (program_break > USER_TLS_RESERVE)
                               ? (program_break - USER_TLS_RESERVE) : USER_BRK_BASE;
            tlo &= BRK_PAGE_MASK;
            uint64_t thi = (program_break + BRK_PAGE_SIZE - 1) & BRK_PAGE_MASK;
            if (thi > tlo && mm64_vma_register_range(tlo, thi, 3) != 0)
                return program_break;
            user_process_tls_reserve_mark();
        }
        /* 向下取整到 break 所在页：断点所在页可能已有 TCB/堆数据，VMA 扩展只登记
         * 元数据、不动已 present 页，因此不会像旧实现那样覆盖重建丢内容。 */
        uint64_t reg_start = program_break & BRK_PAGE_MASK;
        uint64_t reg_end = (addr + BRK_PAGE_SIZE - 1) & BRK_PAGE_MASK;
        if (reg_end <= reg_start) reg_end = reg_start + BRK_PAGE_SIZE;
        if (mm64_vma_register_range(reg_start, reg_end, 3) != 0)
            return program_break;
#ifdef HEPU_TRACE_LINUX_SYSCALL
        vga_puts("[BRK] lazy grow ");
        print_syscall_number(program_break);
        vga_puts(" -> ");
        print_syscall_number(addr);
        vga_puts(" vma=");
        vga_put_hex(reg_start);
        vga_puts("-");
        vga_put_hex(reg_end);
        vga_puts("\n");
#endif
        program_break = addr;
        user_process_set_brk(addr);
    } else if (addr < program_break) {
        /* 收缩：释放 [addr 向上取整, program_break) 的页
         * （断点所在的那一页保留 —— 它仍属于堆的一部分） */
        uint64_t start = (addr + BRK_PAGE_SIZE - 1) & BRK_PAGE_MASK;
        uint64_t old_top = (program_break + BRK_PAGE_SIZE - 1) & BRK_PAGE_MASK;
        extern int mm64_vma_trim_range(uint64_t start, uint64_t end);
        if (old_top > start && mm64_vma_trim_range(start, old_top) != 0)
            return program_break;
        uint64_t freed = 0;
        extern void user_process_mem_uncharge(uint64_t pages);
        for (uint64_t v = start; v < program_break; v += BRK_PAGE_SIZE) {
            uint64_t phys = 0;
            extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
            phys = vmm64_virt_to_phys(pml4, v);
            vmm64_unmap_page(pml4, v);
            if (phys) { pmm64_free_page(phys); freed++; }
        }
        if (freed) user_process_mem_uncharge(freed);
        program_break = addr;
        user_process_set_brk(addr);
    }
    return program_break;
}

/* 外部函数 */
extern int process64_create(const char *name, void (*entry)(void), int priority);
extern int process64_get_current_pid(void);
extern void vga_put_hex(uint64_t val);

/* sys_fork - 创建子进程（简化版：创建新内核线程） */
int64_t sys_fork(void)
{
    /* 简化版：创建一个新的内核线程作为子进程
     * 完整实现需要：复制页表、复制文件描述符、设置返回值等
     * 当前版本：创建新进程，父进程返回子PID，子进程返回0
     */
#ifdef HEPU_DEBUG_FORK
    /* OPEN-HYG-DEBUG-01: 调试转储仅在显式 -DHEPU_DEBUG_FORK 构建时编入，
     * 默认关闭，避免每次 fork 泄漏用户栈/内核地址并拖慢 fork。 */
    vga_puts("[SYSCALL] fork() called\n");
    {
        extern uint64_t syscall64_pcpu_ret_rip(void);
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        extern uint32_t smp_get_current_cpu(void);
        uint64_t _rr = syscall64_pcpu_ret_rip();
        vga_puts("[FORKDBG] cpu="); vga_put_hex((uint64_t)smp_get_current_cpu());
        vga_puts(" pcpu="); { extern void *syscall64_pcpu(void); vga_put_hex((uint64_t)syscall64_pcpu()); }
        vga_puts(" retrip="); vga_put_hex(_rr);
        { uint64_t _ur = *syscall64_ustack_slot_ptr();
          vga_puts(" ursp="); vga_put_hex(_ur);
          for (int _i = 0; _i < 8; _i++) {
              uint64_t _w = 0;
              extern int copy_from_user(void*, const void*, unsigned long);
              if (copy_from_user(&_w, (const void*)(_ur + (uint64_t)_i*8), 8) == 0) {
                  vga_puts(" w"); vga_put_hex((uint64_t)_i); vga_puts("="); vga_put_hex(_w);
              }
          }
        }
        vga_puts("\n");
    }
#endif

    /* 若当前是隔离模式 ELF 进程，克隆其用户地址空间作为子进程页表 */
    extern uint64_t uaspace_fork_copy(uint64_t parent_pml4);
    extern uint64_t user_process_current_pml4(void);
    uint64_t child_pml4_v = 0;
    uint64_t cur_pml4 = user_process_current_pml4();
    { uint64_t cr3now; __asm__ volatile("mov %%cr3, %0" : "=r"(cr3now));
#ifdef HEPU_DEBUG_FORK
      vga_puts("[FORKDBG] proc_pml4="); vga_put_hex(cur_pml4);
      vga_puts(" cr3="); vga_put_hex(cr3now & 0xFFFFFFFFF000ULL);
      vga_puts("\n");
#endif
      /* 32 位 ELF 进程真正在用的 CR3 可能不是 proc->page_table（exec 建的
       * 模板），克隆必须按当前 CR3，否则子进程拿到一张没映射代码的页表。 */
      if ((cr3now & 0xFFFFFFFFF000ULL) &&
          (cr3now & 0xFFFFFFFFF000ULL) != (cur_pml4 & 0xFFFFFFFFF000ULL)) {
          cur_pml4 = cr3now & 0xFFFFFFFFF000ULL;
      }
    }
    if (cur_pml4) {
        uint64_t child_pml4 = uaspace_fork_copy(cur_pml4);
        if (child_pml4) {
            child_pml4_v = child_pml4;
#ifdef HEPU_DEBUG_FORK
            vga_puts("[SYSCALL] fork: cloned user address space\n");
#endif
        }
    }

    extern uint64_t g_syscall_ret_rip;
    extern uint64_t g_syscall_ret_rflags;
    /* SB-17: 从本核的 per-CPU 槽取用户栈, 不再是全局单值 */
    extern uint64_t *syscall64_ustack_slot_ptr(void);

    /* 创建子进程（使用fork_trampoline_64，子进程从syscall返回点继续执行） */
    extern void fork_trampoline_64(void);
    extern int process64_create_suspended(const char *name, void (*entry)(void), int priority);
    /* SEC-02/SB-25: 必须挂起创建。普通 create 会立刻入队并给 AP 发 IPI，
     * AP 可能在下面几行填 child_pml4/rip/rsp 之前就 sysretq，拿到全 0 快照。 */
    int child_pid = process64_create_suspended("fork_child", fork_trampoline_64, 2);

    if (child_pid < 0) {
        vga_puts("[SYSCALL] fork() failed: cannot create child\n");
        return -1;
    }

    /* V0.33.10 + R3-7: 把父进程完整上下文与子进程返回上下文写进 **子进程自己的槽**,
     * 子进程 exit 后只置 ZOMBIE，由父进程/调度器回收；不再恢复父上下文。
     * 两个不同父进程并发 fork 时互不干扰（同进程多线程并发 fork 仍受限，见文档 §7.2）。 */
    extern uint64_t g_syscall_kernel_rsp;
    extern int process64_index_of_pid(int);
    /* SEC-02: fork 快照必须取本核 syscall 入口保存的值。全局
     * g_syscall_ret_rip/g_syscall_ret_rflags/g_syscall_kernel_rsp 在 SMP 下
     * 会被另一核的系统调用覆盖，子进程会拿着别的进程的返回地址 sysret。 */
    extern uint64_t syscall64_pcpu_ret_rip(void);
    extern uint64_t syscall64_pcpu_ret_rflags(void);
    extern uint64_t syscall64_pcpu_kernel_rsp(void);
    uint64_t my_ret_rip = syscall64_pcpu_ret_rip();
    uint64_t my_ret_rflags = syscall64_pcpu_ret_rflags();
    uint64_t my_kernel_rsp = syscall64_pcpu_kernel_rsp();
    int cslot = process64_index_of_pid(child_pid);
    if (cslot < 0 || cslot >= FORK_SNAP_SLOTS) {
        vga_puts("[SYSCALL] fork() failed: bad child slot\n");
        return -1;
    }
    {
        extern void process64_set_parent_pid(int pid, int ppid);
        extern int user_process_get_current_pid(void);
        extern int user_process_current_slot(void);
        extern int user_process_fork_clone(int parent_slot, int child_pid, uint64_t child_pml4);
        process64_set_parent_pid(child_pid, user_process_get_current_pid());
        /* SYS-06: 给子进程独立用户槽，复制 handler/restorer/凭据。
         * 必须在 enqueue 之前完成，否则子进程可能先跑起来却找不到自己的槽。 */
        int parent_uslot = user_process_current_slot();
        int fork_child_uslot = user_process_fork_clone(parent_uslot, child_pid, child_pml4_v);
        if (fork_child_uslot < 0) {
            vga_puts("[SYSCALL] fork: child runs without independent user identity\n");
        } else {
            extern void syscall_fd_table_copy(int, int);
            syscall_fd_table_copy(parent_uslot, fork_child_uslot);
        }
    }
    fork_snap_t *sn = &g_fork_snaps[cslot];
    {
        extern uint64_t user_process_get_fsbase(void);
        g_fork_snap_fsbase[cslot] = user_process_get_fsbase();
    }
    /* SEC-04: 子进程继承父进程凭据副本；子进程 setuid 不会改到父进程。 */
    user_process_cred_fork_prepare(cslot);
    sn->child_pml4   = child_pml4_v;
    sn->child_rip    = my_ret_rip;
    sn->child_rsp    = *syscall64_ustack_slot_ptr();
    sn->child_rflags = my_ret_rflags;
    sn->parent_cr3    = cur_pml4;
    sn->parent_rip    = my_ret_rip;
    sn->parent_rflags = my_ret_rflags;
    sn->parent_kstack = my_kernel_rsp;
    sn->parent_ustack = *syscall64_ustack_slot_ptr();
    sn->parent_retval = (uint64_t)child_pid;
    /* 父进程 GPR 快照。i386 int80 的栈帧布局与 64 位 syscall 入口不同，
     * 不能直接按 my_kernel_rsp 下标读；由 int80_32.c 在分发前捕获成
     * 统一的 15 槽布局（r15..rax），这里只在 compat 路径取那份。 */
    {
        extern int user_process_current_env_type(void);
        extern int int80_get_fork_gprs(uint64_t *out);
        extern uint64_t int80_get_kernel_rsp(void);
        int is32 = (user_process_current_env_type() == 2 /* ENV_LINUX32 */);
        sn->child_compat = is32 ? 1 : 0;
        if (is32) {
            if (!int80_get_fork_gprs(sn->parent_gprs))
                for (int i = 0; i < 15; i++) sn->parent_gprs[i] = 0;
            if (!my_kernel_rsp) my_kernel_rsp = int80_get_kernel_rsp();
            sn->parent_kstack = my_kernel_rsp;
            /* int80_entry 已 swapgs：此时 GS_BASE=percpu，KERNEL_GS_BASE=用户 TLS */
            uint32_t lo, hi;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000102u));
            sn->child_gsbase = ((uint64_t)hi << 32) | lo;
        } else {
            for (int i = 0; i < 15; i++)
                sn->parent_gprs[i] = ((uint64_t *)my_kernel_rsp)[i];
            sn->child_gsbase = 0;
        }
    }
    /* SEC-02: 标记父进程已从 sys_fork 分离（保留字段，供后续审计/扩展）。
     * 子进程退出只置 ZOMBIE，不再把父上下文搬到子进程所在核恢复。 */
    sn->parent_detached = 1;

    /* SEC-02: 父/子各自记录用户 PML4；子进程 exit 后调度器切回父核时
     * context_switch 会按 context.cr3 恢复父进程地址空间。 */
    {
        extern int process64_get_current_pid(void);
        extern int process64_set_context_cr3(int pid, uint64_t cr3);
        extern int process64_set_page_table(int pid, uint64_t pml4);
        int parent_pid = process64_get_current_pid();
        process64_set_context_cr3(parent_pid, cur_pml4);
        process64_set_context_cr3(child_pid, child_pml4_v);
        process64_set_page_table(child_pid, child_pml4_v);
    }

#ifdef HEPU_DEBUG_FORK
    vga_puts("[SYSCALL] fork() created child pid: ");
    char buf[8];
    int n = child_pid, i = 0;
    char tmp[8];
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    int j = 0;
    while (i > 0) buf[j++] = tmp[--i];
    buf[j] = 0;
    vga_puts(buf);
    vga_puts("\n");
#endif

    /* 快照完整后，才允许子进程上目标核。 */
    {
        extern void process64_enqueue_pid(int pid);
        process64_enqueue_pid(child_pid);
    }

    /* SEC-02: 快照完整后父进程立即返回 child_pid，父子真正并发执行。
     * 阻塞等待由 waitpid 负责；子进程退出只置 ZOMBIE + 让出 CPU，
     * 不再把父上下文搬到子进程所在核恢复。 */
    return child_pid;
}

/* fork子进程入口 - 子进程从这里开始执行，模拟fork返回0 */
void fork_child_entry(void)
{
    vga_puts("[SYSCALL] fork child started (will return 0 to caller)\n");
    /* 子进程中fork返回0 - 通过系统调用返回机制
     * 当前架构下，子进程作为独立内核线程运行
     * 完整的fork（子进程从syscall返回点继续执行）需要在syscall入口复制用户态上下文
     * 暂用简化版：子进程执行完毕后退出
     */
    extern void process_exit_64(void);
    process_exit_64();
}

/* ELF64加载器外部声明 */
extern void elf64_init(void);
extern int elf64_verify(void *elf_data);
extern uint64_t elf64_get_entry(void *elf_data);
extern void *elf64_load(void *elf_data, uint64_t size);

/* sys_execve - 执行程序。
 *
 * 这里走的是已有的 hepu_exec 用户进程装载/切换能力，而不是旧桩里的
 * "读 ELF、验证、返回入口点"。旧桩既不切地址空间也不建用户栈，返回的
 * entry 被用户态当成 execve 成功，随后继续执行原进程的下一条指令。
 *
 * 语义边界：hepu_exec 会创建并切换到新用户进程，等它退出后返回。这里按
 * "同步执行外部命令"返回 0，调用方（用户 shell）继续接受下一条命令。
 * 这不是 POSIX 原地 exec（PID/fd 不保持），但足够让 shell 的外部命令真正
 * 跑起来；原地 exec 留给后续 ABI 收口。
 */
static char g_exec_path[256];
#define HEPU_EXEC_MAX_ARGC 16
#define HEPU_EXEC_MAX_ENVC 24
static char g_exec_argbuf[HEPU_EXEC_MAX_ARGC][256];
static const char *g_exec_argv[HEPU_EXEC_MAX_ARGC + 1];
static char g_exec_envbuf[HEPU_EXEC_MAX_ENVC][256];
static const char *g_exec_envp[HEPU_EXEC_MAX_ENVC + 1];
static int64_t sys_execve_common(const char *path, int is32, char *const argv[], char *const envp[])
{
    if (copy_user_path(g_exec_path, sizeof(g_exec_path), path) < 0) {
        vga_puts("[SYSCALL] execve() ERROR: invalid user path\n");
        return -1;
    }
    {
        int prc = fs_perm_check_path(g_exec_path, FS_PERM_X);
        if (prc != 0) {
            vga_puts("[SYSCALL] execve() ERROR: permission denied\n");
            return prc;
        }
    }
    {
        extern int process64_current_index(void);
        extern int process64_pid_at_index(int);
        extern int user_process_current_slot(void);
        vga_puts("[EXECVE] enter path="); vga_puts(g_exec_path);
        vga_puts(" pidx="); print_syscall_number((int64_t)process64_current_index());
        vga_puts(" ppid="); print_syscall_number((int64_t)process64_pid_at_index(process64_current_index()));
        vga_puts(" slot="); print_syscall_number((int64_t)user_process_current_slot());
        vga_puts("\n");
    }
    /* M2-07: argv 必须真正传下去。此前 execve 完全忽略 argv，只给 argc=1，
     * popen("/bin/sh -c ...") 里的 dash 看不到 -c 就转去读 stdin 永久阻塞。
     * 把用户 argv[] 逐项拷进内核静态槽（hepu_exec 内部还会再拷进用户栈）。 */
    int argc = 0;
    g_exec_argv[0] = g_exec_path;
    if (argv) {
        for (int i = 0; i < HEPU_EXEC_MAX_ARGC; i++) {
            uint64_t uptr = 0;
            if (is32) {
                uint32_t p32 = 0;
                if (copy_from_user(&p32, (const uint32_t *)argv + i, sizeof(p32)) != 0 || p32 == 0) break;
                uptr = p32;
            } else if (copy_from_user(&uptr, argv + i, sizeof(uptr)) != 0 || uptr == 0) {
                break;
            }
            /* 不能用 copy_user_path：它按路径语义改写字符串（加 '/'、去目录）。
             * argv 是普通字符串，逐字节从用户空间拷。 */
            {
                char *dst = g_exec_argbuf[argc];
                int n = 0;
                for (; n < 255; n++) {
                    char c;
                    if (copy_from_user(&c, (const char *)(uintptr_t)uptr + n, 1) != 0) break;
                    dst[n] = c;
                    if (!c) break;
                }
                dst[255] = 0;
            }
            g_exec_argv[argc] = g_exec_argbuf[argc];
            argc++;
        }
    }
    if (argc == 0) { g_exec_argv[0] = g_exec_path; argc = 1; }
    g_exec_argv[argc] = 0;
    /* P0-4: envp 与 argv 同样逐项拷进内核静态槽，供新进程初始栈使用。 */
    int envc = 0;
    if (envp) {
        for (int i = 0; i < HEPU_EXEC_MAX_ENVC; i++) {
            uint64_t uptr = 0;
            if (is32) {
                uint32_t p32 = 0;
                if (copy_from_user(&p32, (const uint32_t *)envp + i, sizeof(p32)) != 0 || p32 == 0) break;
                uptr = p32;
            } else if (copy_from_user(&uptr, envp + i, sizeof(uptr)) != 0 || uptr == 0) {
                break;
            }
            {
                char *dst = g_exec_envbuf[envc];
                int n = 0;
                for (; n < 255; n++) {
                    char c;
                    if (copy_from_user(&c, (const char *)(uintptr_t)uptr + n, 1) != 0) break;
                    dst[n] = c;
                    if (!c) break;
                }
                dst[255] = 0;
            }
            g_exec_envp[envc] = g_exec_envbuf[envc];
            envc++;
        }
    }
    g_exec_envp[envc] = 0;
    vga_puts("[SYSCALL] execve() -> hepu_exec: ");
    vga_puts(g_exec_path);
    vga_puts(" envc=");
    print_syscall_number((int64_t)envc);
    vga_puts("\n");
    extern int hepu_exec_env(const char *path, int argc, const char *const argv[],
                             int envc, const char *const envp[]);

    uint64_t shell_ustack;
    __asm__ volatile("movq %%gs:0x08, %0" : "=r"(shell_ustack));
    /* user_process_switch 的返回现场按 CPU 保存；嵌套 exec（shell 调 hello）
     * 会覆盖本核的返回现场，先保存 shell 的，hello 退出后再恢复。 */
    extern uint64_t user_process_current_saved_rsp(void);
    extern uint64_t user_process_current_saved_cr3(void);
    extern int user_process_in_user_mode(void);
    extern void user_process_restore_return_ctx(uint64_t rsp, uint64_t cr3, int mode);
    uint64_t saved_rsp = user_process_current_saved_rsp();
    uint64_t saved_cr3 = user_process_current_saved_cr3();
    int saved_mode = user_process_in_user_mode();
    /* 保存 exec 调用者的 FS_BASE（glibc TLS）与用户槽绑定：新进程会改掉
     * FS_BASE MSR 和 current slot，退出后必须换回，否则调用者（Xorg 的
     * fork 子进程）一回来就在 free() 里用错 TLS 基址缺页。 */
    int old_slot = user_process_current_slot();
    extern int process64_current_index(void);
    int old_pidx = process64_current_index();
    uint32_t fs_lo = 0, fs_hi = 0;
    __asm__ volatile("rdmsr" : "=a"(fs_lo), "=d"(fs_hi) : "c"(0xC0000100));
    uint64_t saved_fsbase = ((uint64_t)fs_hi << 32) | fs_lo;
    int rc = hepu_exec_env(g_exec_path, argc, g_exec_argv, envc, g_exec_envp);
    vga_puts("[EXECVE] hepu_exec rc="); print_syscall_number((int64_t)rc); vga_puts("\n");
    __asm__ volatile("wrmsr" : : "c"(0xC0000100),
        "a"((uint32_t)saved_fsbase), "d"((uint32_t)(saved_fsbase >> 32)));
    {
        extern int user_process_exec_slot_restore(int old_slot, int pidx);
        int restored = user_process_exec_slot_restore(old_slot, old_pidx);
        if (!restored) {
            /* fork 子进程 exec 的目标异常终止（如用户态 #DE）时，
             * user_return_cleanup 已释放目标槽，fork_child 身份槽也在
             * exec 切换时作废；此时不能回到 fork 子进程的 dash 错误路径
             * （当前槽无效 → Linux 兼容翻译丢失 → hlt #GP）。按 fork 子进程
             * 结束处理，让父 waitpid 拿到非零退出码并继续。 */
            vga_puts("[EXECVE] caller slot released (exec target aborted), finishing fork child\n");
            if (sys_fork_child_exit_now(136)) { while (1) { __asm__ volatile("hlt"); } }
        }
    }
    user_process_restore_return_ctx(saved_rsp, saved_cr3, saved_mode);
    /* 新用户进程的 syscall 会把本核的“用户栈”槽改写成它自己的栈；
     * 回到 shell 前必须换回 shell 的栈，否则 sysret 落在 hello 的栈上。 */
    __asm__ volatile("movq %0, %%gs:0x08" :: "r"(shell_ustack) : "memory");
    if (rc <= 0) {
        vga_puts("[SYSCALL] execve() ERROR: hepu_exec failed\n");
        return -1;
    }
    return 0;
}

static int64_t sys_execve(const char *path, char *const argv[], char *const envp[])
{
    return sys_execve_common(path, 0, argv, envp);
}

/* i386 int 0x80 execve：argv 是 32 位指针数组，与 64 位布局不同，必须单独读。 */
int64_t syscall64_execve_i386(uint64_t path, uint64_t argv, uint64_t envp)
{
    return sys_execve_common((const char *)(uintptr_t)path, 1,
                             (char *const *)(uintptr_t)argv,
                             (char *const *)(uintptr_t)envp);
}

/* sys_sleep - 可唤醒睡眠（PIT/APIC tick 到期返回） */
volatile uint32_t g_slp_cnt32 = 0;
static int64_t sys_sleep(uint64_t milliseconds)
{
    g_slp_cnt32++;
    extern uint64_t pit64_get_ms(void);
    extern void mem_pressure_tick(void);
    extern void user_process_heartbeat(void);
    extern int desk_udesk_exec_active(void);
    extern void desktop64_service_poll(void);
    static uint32_t sd_n;
    if ((++sd_n & 0x1FFFu) == 1) {
        extern int uthread_has_runnable_sibling(void);
        if (0) vga_printf("[SLPDBG] n=%u ms=%u runnable=%d\n", sd_n,
                   (unsigned)milliseconds, uthread_has_runnable_sibling());
    }
    if (!milliseconds) return 0;
    /* C2 OPEN-C2-02: AP 远程线程执行长睡眠时由 runner 独占本核，不能在
     * 这里走 process64_schedule 或按兄弟线程提前返回；等待循环只 hlt 等 tick，
     * 并在安全点响应 owner 退出的取消请求。 */
    { extern int uthread_remote_active_self(void);
      if (!uthread_remote_active_self()) {
          /* 同进程还有 clone 线程时不能在内核 hlt 里独占 CPU：时钟中断只会在
           * 用户态触发 uthread 轮转，睡在 syscall 里会把兄弟线程饿死。这里直接
           * 让出本次 sleep（用户态会重试），把时间片交回用户态轮转。 */
          extern int uthread_has_runnable_sibling(void);
          if (uthread_has_runnable_sibling()) return 0;
      } }
    uint64_t start = pit64_get_ms();
    uint64_t last_pressure = start;
    while ((pit64_get_ms() - start) < milliseconds) {
        { extern int uthread_remote_cancel_pending(void);
          extern int uthread_remote_cancel_self(void);
          if (uthread_remote_cancel_pending()) (void)uthread_remote_cancel_self(); }
        /* syscall 入口已 cli；这里显式开中断，先让调度器有机会切到其它
         * 就绪进程（M2-07：xtest64 在 usleep 期间若只 hlt 不让出，CPU0
         * 上后台 Xorg 永远得不到调度，connect 一直 ECONNREFUSED），再
         * hlt 等 tick，恢复关中断保持 syscall 上下文不变量。 */
        /* 内核启动早期/自检里的用户程序跑在 idle 上下文（pid 0）上。
         * 这时若调用 process64_schedule()，idle 不入就绪队列，切到 ksvc 后
         * 后者 yield 时只会在队列空时返回原上下文，idle 的睡眠上下文永远
         * 回不来（steamcmd 最后一段 clock_nanosleep 卡死即此）。idle 上下文
         * 直接 hlt 等 tick 即可，其他 CPU 上的调度器照常工作。 */
        { extern int process64_current_is_idle(void);
          extern int uthread_remote_active_self(void);
          if (process64_current_is_idle() || uthread_remote_active_self()) {
              asm volatile("sti; hlt; cli" ::: "memory");
          } else {
              /* IF=0 下让出；若切回本进程，后面的 sti;hlt 再等下一 tick，
               * 绝不能在释放调度锁前先 sti，否则 AP 定时器可在切栈窗口嵌套调度。 */
              { extern int process64_schedule(void); process64_schedule(); }
              asm volatile("sti; hlt; cli" ::: "memory");
          } }

        /* 跨核 stop 的 kill_requested 只在用户态 IRQ 截获点检查；
         * 常驻 daemon 的 sleep 是 syscall 内核态，用户态 IRQ 可能一直
         * 不出现。这里在每次 hlt 醒来后主动走用户退出路径，让
         * user_return_cleanup 释放槽位并返回 hepu_exec。 */
        {
            extern int user_process_kill_pending(void);
            extern void user_exit_to_kernel(void);
            extern int uthread_remote_active_self(void);
            if (!uthread_remote_active_self() &&
                user_process_kill_pending()) user_exit_to_kernel();
        }

        /* P1-4: 真实桌面/用户程序长期停在 sleep 的 hlt 循环里，内核主循环
         * 的 mem_pressure_tick 不可达。这里每约 1 秒补一次 tick，让自然
         * 内存压力等级能触发当前进程页换出。tick 内部只做 ext2 写和页表
         * 操作，不睡眠；保持 cli 以避免在 syscall 上下文被调度打断。 */
        uint64_t now = pit64_get_ms();
        /* K2.1: ring3 桌面在 hepu_exec 里同步运行，内核主循环不可达；
         * 桌面每帧 SYS_SLEEP 的 hlt 循环里替它泵网络/DHCP/服务监督与 gui 心跳。 */
        if (desk_udesk_exec_active()) desktop64_service_poll();
        if (now - last_pressure >= 1000) {
            last_pressure = now;
            user_process_heartbeat();
            mem_pressure_tick();
            user_process_heartbeat();   /* tick 可能换出几十页，耗时超过 watchdog 窗口 */
        }
    }
    if ((sd_n & 0x1FFFu) <= 32)
        if (0) vga_printf("[SLPDONE] n=%u elapsed=%u\n", sd_n, (unsigned)(pit64_get_ms() - start));
    return 0;
}

/* i386 nanosleep 需要 32 位 timespec，64 位的 sys_clock_nanosleep 按 16 字节
 * 读会把 sec/nsec 合并成垃圾（实测 ts[1] 越界 → EINVAL），所以给 32 位入口
 * 单独一个只吃"毫秒数"的导出包装。 */
int64_t hepu_kernel_sleep_ms(uint64_t ms) { return sys_sleep(ms); }

/* sys_getppid - 获取父进程ID */
static int64_t sys_getppid(void)
{
    extern int process64_get_current_pid(void);
    extern void *process64_get_current(void);
    /* 简化：返回0（root父进程） */
    return 0;
}

/* sys_unlink / sys_mkdir / sys_rmdir: 实现已搬到 fs_dir_sys.c,
 * 外部原型见 fs_sys.h（§5-5 第 1 批），本文件不再保留无定义的 static 声明。 */

/* sys_lseek - 移动文件指针
 *
 * SEEK_END 以前是 newpos=cur 的占位实现，实际不返回文件尾；residentd
 * 只能顺序读到 EOF 再 seek 绕行。这里改用 fd 路径查 ext2 inode 的 i_size。
 *
 * 查询和 offset 回写分两次持锁：ext2 IO 不能放在 g_fd_lock 内，否则会把
 * 别的核 open/close 一起堵住。回写前重新校验 fd 仍是同一描述符和路径，
 * 防止查询期间 close/reopen 把偏移写到新文件上。
 */
static int sys_streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static int64_t sys_lseek(int fd, int64_t offset, int whence)
{
    if (fd < 0 || fd >= MAX_FILES) return -1;

    if (whence == 2) { /* SEEK_END */
        char path[256];
        int desc, is_pipe;
        uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
        int ti = fd_table_index();
        g_fd_lock_holder = ti;
        if (!sys_files_tbl[ti][fd].used) {
            g_fd_lock_holder = -1;
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return -1;
        }
        sys_memcpy(path, sys_files_tbl[ti][fd].path, 256);
        path[255] = 0;
        desc = sys_files_tbl[ti][fd].desc;
        is_pipe = sys_files_tbl[ti][fd].is_pipe;
        g_fd_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);

        /* 管道没有文件尾；返回 -1，而不是把当前位置伪装成文件大小。 */
        if (is_pipe) return -1;

        uint32_t size = 0;
        uint8_t isdir = 0;
        if (ext2_64_stat(path, &size, &isdir) != 0) return -1;
        (void)isdir;

        int64_t newpos;
        if (__builtin_add_overflow((int64_t)size, offset, &newpos)) return -1;
        if (newpos < 0 || newpos > 0x7FFFFFFF) return -1;

        f = spinlock_lock_irqsave(&g_fd_lock);
        ti = fd_table_index();
        g_fd_lock_holder = ti;
        if (!sys_files_tbl[ti][fd].used ||
            sys_files_tbl[ti][fd].desc != desc ||
            !sys_streq(path, sys_files_tbl[ti][fd].path)) {
            g_fd_lock_holder = -1;
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return -1;
        }
        fd_offset_set_locked(ti, fd, (int)newpos);
        g_fd_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
        return newpos;
    }

    int64_t newpos;
    /* SB-11: 读当前偏移 + 校验 + 写回，三步同在锁内（否则两个 lseek 会互相吃掉） */
    uint64_t f = spinlock_lock_irqsave(&g_fd_lock);
    int ti = fd_table_index();
    g_fd_lock_holder = ti;
    if (!sys_files_tbl[ti][fd].used) {
        g_fd_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
        return -1;
    }
    int64_t cur = (int64_t)fd_offset_get_locked(ti, fd);
    switch (whence) {
        case 0: /* SEEK_SET */
            newpos = offset;
            break;
        case 1: /* SEEK_CUR */
            if (__builtin_add_overflow(cur, offset, &newpos)) {
                g_fd_lock_holder = -1;
                spinlock_unlock_irqrestore(&g_fd_lock, f);
                return -1;
            }
            break;
        default:
            g_fd_lock_holder = -1;
            spinlock_unlock_irqrestore(&g_fd_lock, f);
            return -1;
    }
    /* 安全修复：旧实现允许负偏移，sys_read 会据此读取 file_buf 之前的内核内存并拷给用户 */
    if (newpos < 0 || newpos > 0x7FFFFFFF) {
        g_fd_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_fd_lock, f);
        return -1;
    }
    fd_offset_set_locked(ti, fd, (int)newpos);
    g_fd_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_fd_lock, f);
    return newpos;
}

/* sys_access - 检查文件访问权限（H1：按 euid/egid + mode 位真实判断） */
static int64_t sys_access(const char *path, int mode)
{
    if (!path) return -1;
    if (mode & ~7) return HEPU_EINVAL;
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return -1;
    return fs_perm_check_path(kpath, mode);
}

/* sys_rename - 重命名文件
 *
 * 接 ext2_64_rename；相对路径先按当前进程 cwd 归一化。返回码按本文件
 * 既有文件 syscall 口径简化为 0/-1，不把 ext2 内部的 -2/-3/-4 泄漏给用户。
 */
static int64_t sys_rename(const char *oldpath, const char *newpath)
{
    char oldk[256], newk[256], olda[512], newa[512];
    if (!oldpath || !newpath) return -1;
    if (copy_user_path(oldk, sizeof(oldk), oldpath) < 0) return -1;
    if (copy_user_path(newk, sizeof(newk), newpath) < 0) return -1;
    if (fs_resolve_user_path(olda, sizeof(olda), oldk) < 0) return -1;
    if (fs_resolve_user_path(newa, sizeof(newa), newk) < 0) return -1;
    int prc = fs_perm_check_rename(olda, newa);
    if (prc != 0) return prc;
    return ext2_64_rename(olda, newa) == 0 ? 0 : -1;
}

/* sys_getcwd - 获取当前工作目录（SYS-04a：来自每进程槽位 cwd） */
static int64_t sys_getcwd(char *buf, size_t size)
{
    if (!buf || size == 0) return HEPU_EFAULT;
    char cwd[256];
    int ti = fd_table_index();
    uint64_t cf = spinlock_lock_irqsave(&g_cwd_lock);
    int n = 0;
    while (g_cwd[ti][n] && n < 255) { cwd[n] = g_cwd[ti][n]; n++; }
    cwd[n] = 0;
    spinlock_unlock_irqrestore(&g_cwd_lock, cf);
    if (cwd[0] != '/') {
        cwd[0] = '/';
        cwd[1] = 0;
        n = 1;
    }
    if (size < (size_t)n + 1) return HEPU_ERANGE;
    if (copy_to_user(buf, cwd, (size_t)n + 1) != 0) return HEPU_EFAULT;
    /* Linux getcwd(2) 返回写入的字节数（含结尾 NUL），不是 buf 指针。
     * 32 位 glibc 的 getcwd(NULL,0) 把返回值当路径长度，返回指针会导致
     * realloc((void*)buf 大小) → 巨量 realloc 失败并连带线程退出。 */
    return (int64_t)n + 1;
}

/* 系统调用函数指针类型（统一6参数） */
typedef int64_t (*syscall_fn_t)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);

/* 系统调用表最大编号：使用 L45 已定义的 SYSCALL_MAX = SYS_MAX（统一 syscall 号） */

/* 包装函数：将具体系统调用转换为统一6参数接口 */
static int64_t wrap_write(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_write((int)a1, (const char*)a2, (int)a3);
}
static int64_t wrap_read(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_read((int)a1, (char*)a2, (int)a3);
}
static int64_t wrap_pread(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5; (void)a6;
    return sys_pread((int)a1, (char*)a2, (int)a3, (int64_t)a4);
}
static int64_t wrap_open(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return fs_do_open((const char*)a1, (int)a2, (int)a3);
}
static int64_t wrap_close(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    epoll64_on_close((int)a1);   /* 回收 epoll/eventfd 注册表条目 */
    { extern int socket64_is_socket(int);
      extern int socket64_close(int);
      if (socket64_is_socket((int)a1)) return socket64_close((int)a1); }
    return fs_do_close((int)a1);
}
static int64_t wrap_exit(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    sys_exit((int)a1);
    return 0;
}
/* V0.20.88: exit_group = exit (glibc调用) */
static int64_t wrap_exit_group(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    sys_exit((int)a1);
    return 0;
}
/* V0.57.8: 用户线程退出。
 * 只是把"当前这条用户执行流"摘掉，然后让 syscall 直接返回到同进程的下一个线程；
 * 整进程的生命周期不受影响 —— 这正是 clone 子线程目前缺的那一环。 */
static int64_t wrap_thread_exit(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int uthread_exit_current(void);
    /* 有兄弟线程：已经改写了返回目标，这里的返回值不会被用上；
     * 没有兄弟：什么都不做，线程继续跑，绝不误杀整进程。 */
    (void)uthread_exit_current();
    return 0;
}
static int64_t wrap_getpid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_getpid();
}
static int64_t wrap_time(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_time();
}
static int64_t wrap_brk(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_brk((uint64_t)a1);
}
static int64_t wrap_fork(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_fork();
}
static int64_t wrap_execve(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_execve((const char*)a1, (char* const*)a2, (char* const*)a3);
}
static int64_t wrap_sleep(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_sleep((uint64_t)a1);
}
static int64_t wrap_getppid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_getppid();
}
static int64_t wrap_unlink(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_unlink((const char*)a1);
}
static int64_t wrap_mkdir(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_mkdir((const char*)a1, (int)a2);
}
static int64_t wrap_rmdir(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_rmdir((const char*)a1);
}
static int64_t wrap_readdir(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_readdir((const char*)a1, (char*)a2, (int)a3);
}
static int64_t wrap_mkfs(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6;
    return sys_mkfs((uint32_t)a1, (uint32_t)a2, (const char*)a3, (uint32_t)a4, (int)a5);
}
static int64_t wrap_stat(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_stat((const char*)a1, (void*)a2);
}
static int64_t wrap_mmap(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_mmap((uint64_t)a1, (uint64_t)a2, (int)a3, (int)a4, (int)a5, a6);
}
static int64_t wrap_munmap(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_munmap((uint64_t)a1, (uint64_t)a2);
}
static int64_t wrap_mprotect(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_mprotect((uint64_t)a1, (uint64_t)a2, (int)a3);
}
extern int64_t sys_msync(uint64_t addr, uint64_t length, int flags);
static int64_t wrap_msync(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_msync((uint64_t)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_chdir(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_chdir((const char*)a1);
}
static int64_t wrap_mount(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6;
    return sys_mount((const char*)a1, (const char*)a2, (const char*)a3,
                     (uint64_t)a4, (const void*)a5);
}
static int64_t wrap_umount(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_umount((const char*)a1, (int)a2);
}
static int64_t wrap_dup(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_dup((int)a1);
}
static int64_t sys_lnx64_fill_statfs(uint64_t ubuf) {
    if (!ubuf || ubuf < 0x40000000ULL || ubuf >= 0x80000000ULL) return HEPU_EFAULT;
    uint8_t sbuf[120];
    extern int ext2_64_get_fs_info_ex(uint64_t *, uint64_t *, uint32_t *,
                                      uint64_t *, uint64_t *, uint32_t *, char *);
    uint64_t tb = 0, fb = 0, ti = 0, fi = 0; uint32_t bs = 1024, ng = 0; char vn[16];
    if (ext2_64_get_fs_info_ex(&tb, &fb, &bs, &ti, &fi, &ng, vn) != 0) {
        tb = 1048576ULL; fb = 900000ULL; ti = 262144ULL; fi = 250000ULL; bs = 1024;
    }
    for (int i = 0; i < 120; i++) sbuf[i] = 0;
    *(uint64_t *)(sbuf + 0)  = 0xEF53ULL;   /* f_type = EXT2_SUPER_MAGIC */
    *(uint64_t *)(sbuf + 8)  = bs;          /* f_bsize */
    *(uint64_t *)(sbuf + 16) = tb;          /* f_blocks */
    *(uint64_t *)(sbuf + 24) = fb;          /* f_bfree */
    *(uint64_t *)(sbuf + 32) = fb;          /* f_bavail */
    *(uint64_t *)(sbuf + 40) = ti;          /* f_files */
    *(uint64_t *)(sbuf + 48) = fi;          /* f_ffree */
    *(uint64_t *)(sbuf + 56) = 0x01021994ULL; /* f_fsid */
    *(uint64_t *)(sbuf + 64) = 255ULL;      /* f_namelen */
    *(uint64_t *)(sbuf + 72) = bs;          /* f_frsize */
    *(uint64_t *)(sbuf + 80) = 0ULL;        /* f_flags */
    if (copy_to_user((void *)ubuf, sbuf, sizeof(sbuf)) != 0) return HEPU_EFAULT;
    return 0;
}
static int64_t sys_lnx64_statfs(const char *path, uint64_t buf) {
    char kpath[256];
    if (copy_user_path(kpath, sizeof(kpath), path) < 0) return HEPU_EFAULT;
    return sys_lnx64_fill_statfs(buf);
}
static int64_t sys_lnx64_fstatfs(int fd, uint64_t buf) {
    if (fd < 0) return HEPU_EBADF;
    return sys_lnx64_fill_statfs(buf);
}
static int64_t sys_lnx64_prctl(uint64_t option, uint64_t a2, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    switch ((int)option) {
    case 15: /* PR_SET_NAME */ return 0;
    case 16: { /* PR_GET_NAME */
        static const char nm[] = "xorg";
        if (!a2) return HEPU_EFAULT;
        if (copy_to_user((void *)a2, nm, sizeof(nm)) != 0) return HEPU_EFAULT;
        return 0;
    }
    case 23: /* PR_CAPBSET_READ */
        return (a2 <= 40) ? 1 : HEPU_EINVAL;
    case 1:  /* PR_SET_PDEATHSIG */ return 0;
    case 2:  /* PR_GET_PDEATHSIG */ if (a2) { int z = 0; copy_to_user((void *)a2, &z, 4); } return 0;
    case 3:  /* PR_GET_DUMPABLE */ return 1;
    case 4:  /* PR_SET_DUMPABLE */ return 0;
    case 21: /* PR_GET_SECCOMP */ return 0;
    default: return HEPU_ENOSYS;
    }
}
static int64_t wrap_lnx64_statfs(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_lnx64_statfs((const char*)a1, (uint64_t)a2);
}
static int64_t wrap_lnx64_fstatfs(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_lnx64_fstatfs((int)a1, (uint64_t)a2);
}
static int64_t wrap_lnx64_prctl(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_lnx64_prctl((uint64_t)a1, (uint64_t)a2, (uint64_t)a3, (uint64_t)a4, (uint64_t)a5, (uint64_t)a6);
}
static int64_t wrap_umask(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_umask((int)a1);
}
static int64_t wrap_gettimeofday(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_gettimeofday((uint64_t)a1);
}
static int64_t wrap_waitpid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_waitpid((int)a1, (int*)a2, (int)a3);
}
static int64_t wrap_ps(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_ps((void*)a1, (int)a2);
}
static int64_t wrap_pipe2(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    return sys_pipe_ex((int*)a1, (int)a2);
}
static int64_t wrap_pipe(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_pipe((int*)a1);
}
static int64_t wrap_getuid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_getuid();
}
static int64_t wrap_getgid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_getgid();
}
static int64_t wrap_geteuid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_geteuid();
}
static int64_t wrap_getegid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_getegid();
}
static int64_t wrap_sched_yield(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_sched_yield();
}
static int64_t wrap_socket(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_socket((int)a1,(int)a2,(int)a3);
}
static int64_t wrap_connect(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_connect((int)a1,(uint64_t)a2,(int)a3);
}
static int64_t wrap_sendto(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_sendto((int)a1,(uint64_t)a2,(int)a3,(int)a4,(uint64_t)a5,(int)a6);
}
static int64_t wrap_recvfrom(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_recvfrom((int)a1,(uint64_t)a2,(int)a3,(int)a4,(uint64_t)a5,(int*)a6);
}
static int64_t wrap_sendmsg(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_sendmsg64((int)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_recvmsg(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_recvmsg64((int)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_shutdown(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_shutdown((int)a1,(int)a2);
}
static int64_t wrap_setsockopt(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6;
    return sys_setsockopt((int)a1,(int)a2,(int)a3,(uint64_t)a4,(int)a5);
}
static int64_t wrap_getsockopt(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6;
    return sys_getsockopt((int)a1,(int)a2,(int)a3,(uint64_t)a4,(uint64_t)a5);
}
static int64_t wrap_getrusage(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_getrusage((int)a1,(uint64_t)a2);
}
static int64_t wrap_wait4(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_wait4((int)a1,(uint64_t)a2,(int)a3,(uint64_t)a4);
}
static int64_t wrap_chmod(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_chmod((const char*)a1,(int)a2);
}
static int64_t wrap_fchmod(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_fchmod((int)a1,(int)a2);
}
/* V0.20.72: 批量wrapper */
static int64_t wrap_rt_sigreturn(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_rt_sigreturn();
}
static int64_t wrap_accept(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_accept((int)a1,(uint64_t)a2,(uint64_t)a3);
}
static int64_t wrap_accept4(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_accept4((int)a1,(uint64_t)a2,(uint64_t)a3,(int)a4);
}
static int64_t wrap_bind(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_bind((int)a1,(uint64_t)a2,(int)a3);
}
static int64_t wrap_listen(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_listen((int)a1,(int)a2);
}
static int64_t wrap_getsockname(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_getsockname((int)a1,(uint64_t)a2,(uint64_t)a3);
}
static int64_t wrap_getpeername(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_getpeername((int)a1,(uint64_t)a2,(uint64_t)a3);
}
static int64_t wrap_socketpair(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_socketpair((int)a1,(int)a2,(int)a3,(uint64_t)a4);
}
static int64_t wrap_clone(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6; return sys_clone((int)a1,(uint64_t)a2,(uint64_t)a3,(uint64_t)a4,(uint64_t)a5);
}

static int64_t wrap_clone3(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_clone3((uint64_t)a1,(uint64_t)a2);
}
static int64_t wrap_creat(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_creat((const char*)a1,(int)a2);
}
static int64_t wrap_link(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_link((const char*)a1,(const char*)a2);
}
static int64_t wrap_chown(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_chown((const char*)a1,(int)a2,(int)a3);
}
static int64_t wrap_fchown(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_fchown((int)a1,(int)a2,(int)a3);
}
static int64_t wrap_lchown(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_lchown((const char*)a1,(int)a2,(int)a3);
}
static int64_t wrap_getpgrp(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_getpgrp();
}
static int64_t wrap_vfork(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_vfork();
}
static int64_t wrap_setuid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_setuid((int)a1);
}
static int64_t wrap_setgid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_setgid((int)a1);
}
static int64_t wrap_seccomp(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6;
    return sys_seccomp((unsigned int)a1, (unsigned int)a2, (uint64_t)a3);
}
static int64_t wrap_dup3(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_dup3((int)a1,(int)a2,(int)a3);
}
static int64_t wrap_select(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6; return sys_select((int)a1,(uint64_t)a2,(uint64_t)a3,(uint64_t)a4,(uint64_t)a5);
}
static int64_t wrap_poll64(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_poll64((uint64_t)a1,(int)a2,(int)a3);
}
static int64_t wrap_ppoll64(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_ppoll64((uint64_t)a1,(int)a2,(uint64_t)a3,(uint64_t)a4,(uint64_t)a5);
}
static int64_t wrap_shutdown64(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_shutdown((int)a1,(int)a2);
}
static int64_t wrap_mlock(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_mlock((uint64_t)a1,(uint64_t)a2);
}
static int64_t wrap_madvise(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_madvise((uint64_t)a1,(uint64_t)a2,(int)a3);
}
static int64_t wrap_sysinfo(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_sysinfo((uint64_t)a1);
}
static int64_t wrap_ioctl(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_ioctl((int)a1, (uint64_t)a2, (uint64_t)a3);
}
static int64_t wrap_arch_prctl(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_arch_prctl((int)a1, (uint64_t)a2);
}
static int64_t wrap_getdents(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_getdents((int)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_set_tid(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_set_tid_address((uint64_t)a1);
}
static int64_t wrap_set_robust(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_set_robust_list();
}
static int64_t wrap_rseq(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_rseq();
}
static int64_t wrap_readv(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_readv((int)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_writev(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_writev((int)a1, (uint64_t)a2, (int)a3);
}
static int64_t wrap_pselect6(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_pselect6((int)a1, (uint64_t)a2, (uint64_t)a3, (uint64_t)a4,
                        (uint64_t)a5, (uint64_t)a6);
}
static int64_t wrap_epoll_create(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_epoll_create((int)a1);
}
static int64_t wrap_epoll_ctl(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_epoll_ctl((int)a1, (int)a2, (int)a3, (const void *)a4);
}
static int64_t wrap_epoll_wait(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_epoll_wait((int)a1, (uint64_t)a2, (int)a3, (int)a4);
}
static int64_t wrap_eventfd2(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_eventfd2((int)a1, (int)a2);
}
static int64_t wrap_clock_gettime(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_clock_gettime((int)a1, (uint64_t)a2);
}
static int64_t wrap_newuname(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6; return sys_newuname((uint64_t)a1);
}
static int64_t wrap_futex(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    return sys_futex((uint64_t)a1, (int)a2, (uint32_t)a3, (uint64_t)a4, (uint64_t)a5, (uint32_t)a6);
}
/* KERNEL_SCOPE §5-4: framebuffer 契约查询。
 * 只交出"描述"（物理基址/尺寸/pitch/bpp/格式/有无后台缓冲），不含映射动作 ——
 * 用户态拿到这份描述之后才有资格谈"自己映射、自己合成"。 */
static int64_t wrap_fb_desc(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern const fb_desc_t *gfx64_fb_desc(void);
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    const void *d = (const void *)gfx64_fb_desc();
    if (!d || !a1) return -1;
    return copy_to_user((void*)a1, d, sizeof(uint64_t) + 6 * sizeof(uint32_t)) ? -1 : 0;
}
/* KERNEL_SCOPE §5-4 第 2 步: 前台所有权。
 *
 * §5-4 的完整语义是「用户态自己映射 LFB、自己合成、内核停止提交」。这里把
 * 前两件事一次性做完: MAP_PHYS 映射显存 + 把前台提交权交给调用进程; 内核
 * 侧的 hs_present 看到 owner 已存在就直接返回, 不再往屏幕上画。
 *
 * 冲突返回 -EBUSY(-16) 而**不排队** —— 前台只能有一个 owner, 排队等于让旧
 * owner 无限期占着屏幕。调用方拿到 -EBUSY 自己决定等还是放弃。
 *
 * 为什么必须映射和所有权一起给: 只给所有权不给映射, 调用者拿着「我拥有前台」
 * 的凭证却写不进任何像素 —— 那正是这个仓库反复出现过的假接口。
 *
 * 与 32 位 sys_fb_acquire 的三处对齐: ①内核上下文(pid 0)不参与, 返回 0;
 * ②已有 owner 返回 -16; ③映射失败则不授予所有权。 */
static int64_t wrap_fb_acquire(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    extern void gfx64_get_info(int *width, int *height, int *bpp);
    extern int gfx64_runtime_mode_count(void);
    extern int gfx64_runtime_mode_at(int idx, int *out_w, int *out_h);
    extern int64_t mm64_map_phys_internal_at(uint64_t, uint64_t, uint64_t, int);
    extern int64_t mm64_alloc_user_va(uint64_t length);
    extern void mm64_free_user_va(uint64_t start, uint64_t end);
    extern int desk_fb_owner_acquire(int);
    extern int desk_fb_owner_pid(void);
    extern int user_process_get_current_pid(void);

    int pid = user_process_get_current_pid();
    if (pid <= 0) return 0;                       /* 内核上下文不参与前台所有权 */
    if (desk_fb_owner_pid() >= 0) return -16;     /* -EBUSY, 不排队 */

    const fb_desc_t *dp = gfx64_fb_desc();
    if (!dp) return -1;
    const fb_desc_t *d = dp;
    if (!d->phys) return -1;                      /* 显存还没出现(boot 早期) */

    /* §5-4 附 第 4 条: 双缓冲与单缓冲的语义必须分开, 不能用同一句「给写权」糊过去。
     *   双缓冲: 交出去的是 **后台缓冲** 写权 —— 用户在 back 上画, 撕裂天然不存在,
     *           真正上屏要调 flip(把 back 拷进 LFB)。back 是 pmm64_alloc_pages 出来的
     *           物理页, 行宽是 width*4(紧密排列), 不是显存的 pitch。
     *   单缓冲: 直接给 LFB —— 用户直写显存, 安全性完全依赖「期间内核不 present」
     *           这一条(第 2 条已接线)。这时候没有 flip 可调, 调了也是空操作。 */
    uint64_t src_phys;
    uint64_t total;
    if (d->flags & FB_DESC_FLAG_DOUBLE_BUFFERED) {
        extern uint8_t *gfx64_back_buffer(void);
        uint8_t *bb = gfx64_back_buffer();
        if (!bb) return -1;                       /* 声明了双缓冲却没有 back, 拒绝而非降级 */
        src_phys = (uint64_t)(uintptr_t)bb;
        total = (uint64_t)d->width * (uint64_t)d->height * 4ULL;
    } else {
        src_phys = d->phys;
        total = (uint64_t)d->pitch * (uint64_t)d->height;
        if (total == 0) total = (uint64_t)d->width * d->height * (d->bpp / 8);
    }
    if (total == 0) return -1;
    if (a1 > 0 && (uint64_t)a1 < total) total = (uint64_t)a1;

    /* S3c-2b: 按运行时模式表里最大的模式一次性预留 VA 容量，后续 SET_MODE
     * 原地换 PTE；H2 语义保持：只映射内核确认过的后台缓冲/LFB。 */
    uint64_t cap = (total + 4095ULL) & ~4095ULL;
    int nm = gfx64_runtime_mode_count();
    for (int i = 0; i < nm; i++) {
        int mw = 0, mh = 0;
        if (gfx64_runtime_mode_at(i, &mw, &mh) == 0 && mw > 0 && mh > 0) {
            uint64_t b = (uint64_t)mw * (uint64_t)mh * 4ULL;
            if (b > cap) cap = b;
        }
    }
    int64_t va = mm64_alloc_user_va(cap);
    if (va <= 0) return -1;
    if (mm64_map_phys_internal_at((uint64_t)va, src_phys, total, 3) <= 0) {
        mm64_free_user_va((uint64_t)va, (uint64_t)va + cap);
        return -1;                                /* 映射失败就不给所有权 */
    }
    if (desk_fb_owner_acquire(pid) != 0) {
        extern uint64_t user_process_current_pml4(void);
        extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
        uint64_t pml4 = user_process_current_pml4();
        uint64_t pages = (total + 4095ULL) / 4096ULL;
        if (pml4) for (uint64_t i = 0; i < pages; i++)
            vmm64_unmap_page(pml4, (uint64_t)va + i * 4096ULL);
        mm64_free_user_va((uint64_t)va, (uint64_t)va + cap);
        return -16;
    }
    g_fb_user_va = (uint64_t)va;
    g_fb_user_bytes = cap;
    g_fb_user_pages = (total + 4095ULL) / 4096ULL;
    return va;
}

/* §5-4 附 第 4 条: 双缓冲下的提交动作。
 * 只有 owner 能 flip —— 非 owner 调它等于绕过所有权往屏幕上画, 必须拒绝。
 * 单缓冲模式下 back_buffer 为空, gfx64_present 自己 return, 这里返回 0 表示
 * 「已经就是前台, 无需提交」, 不当作错误。 */
static int64_t wrap_fb_flip(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    extern int desk_fb_owner_pid(void);
    extern int user_process_get_current_pid(void);
    extern void gfx64_present(void);
    int pid = user_process_get_current_pid();
    if (pid <= 0) return -1;
    if (desk_fb_owner_pid() != pid) return -1;    /* 非 owner 不许提交 */
    gfx64_present();
    return 0;
}

static int64_t wrap_fb_release(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1;(void)a2;(void)a3;(void)a4;(void)a5;(void)a6;
    extern void desk_fb_owner_release(int);
    extern int desk_fb_owner_pid(void);
    extern int user_process_get_current_pid(void);
    int pid = user_process_get_current_pid();
    if (pid <= 0) return 0;
    if (desk_fb_owner_pid() == pid) fb_owner_mapping_reset();
    desk_fb_owner_release(pid);                   /* 非 owner 调用时 shared 侧自行忽略 */
    return 0;
}

static int64_t wrap_getrandom(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_getrandom((uint64_t)a1, a2, (uint64_t)a3);
}
static int64_t wrap_dup2(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_dup2((int)a1, (int)a2);
}
static int64_t wrap_sigaction(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6;
    return sys_sigaction((int)a1, (const void*)a2, (void*)a3);
}
static int64_t wrap_sigprocmask(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6;
    return sys_sigprocmask((int)a1, (const void*)a2, (void*)a3);
}
static int64_t wrap_tgkill(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6;
    return sys_tgkill((int)a1, (int)a2, (int)a3);
}
static int64_t wrap_kill(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    return sys_kill((int)a1, (int)a2);
}
static int64_t wrap_mremap(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a6;
    return sys_mremap((uint64_t)a1, (uint64_t)a2, (uint64_t)a3, (int)a4, (uint64_t)a5);
}
static int64_t wrap_prlimit(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6;
    return sys_prlimit64((int)a1, (int)a2, (const void*)a3, (void*)a4);
}
static int64_t wrap_openat(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_openat((int)a1, (const char*)a2, (int)a3, (int)a4);
}
static int64_t wrap_readlink(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_readlink((const char*)a1, (uint64_t)a2, a3);
}
static int64_t wrap_fcntl(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4;(void)a5;(void)a6; return sys_fcntl((int)a1, (int)a2, (int64_t)a3);
}
static int64_t wrap_clock_getres(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_clock_getres((int)a1, (uint64_t)a2);
}
static int64_t wrap_clock_nanosleep(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_clock_nanosleep((int)a1, (int)a2, (uint64_t)a3, (uint64_t)a4);
}
static int64_t wrap_newfstatat(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5;(void)a6; return sys_newfstatat((int)a1, (const char*)a2, (uint64_t)a3, (int)a4);
}
static int64_t wrap_access(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6; return sys_access((const char*)a1, (int)a2);
}
static int64_t wrap_lseek(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    return sys_lseek((int)a1, a2, (int)a3);
}
static int64_t wrap_rename(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_rename((const char*)a1, (const char*)a2);
}
static int64_t wrap_fstat(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_fstat((int)a1, (void*)a2);
}
static int64_t wrap_getcwd(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_getcwd((char*)a1, (size_t)a2);
}

/* V0.13.46: 终止进程 syscall（PID -> 0成功/-1失败） */

/* V0.13.47: 磁盘扇区读写（MBR分区表工具/三区制地基）
 * sys_disk_read(lba, user_buf, count): 读 count 个512B扇区到用户缓冲
 * sys_disk_write(lba, user_buf, count): 从用户缓冲写 count 个扇区 */
static int64_t sys_disk_read(uint64_t lba, void *user_buf, uint64_t count, int drive)
{
    /* SEC-04: 裸盘读写需特权。OPEN-04: 安装器白名单进程一并放行。 */
    if (!syscall_priv_allowed(HEPU_PROC_CAP_RAW_DISK)) return -1;
    if (count < 1 || count > 64 || lba > 0xFFFFFFFFULL - count) return -1;  /* lba 会被截断为32位 */
    static uint8_t kb[64 * 512];   /* 最多64扇区=32KB */
    extern int ide64_read_sectors(uint32_t lba, uint8_t count, uint8_t *buffer);
    extern void ide64_set_drive(int drive);
    uint64_t dkf = spinlock_lock_irqsave(&g_disk_lock);
    ide64_set_drive(drive ? 1 : 0);
    if (ide64_read_sectors((uint32_t)lba, (uint8_t)count, kb) != 0) {
        spinlock_unlock_irqrestore(&g_disk_lock, dkf); return -1;
    }
    if (copy_to_user(user_buf, kb, (size_t)(count * 512)) != 0) {
        spinlock_unlock_irqrestore(&g_disk_lock, dkf); return -1;
    }
    spinlock_unlock_irqrestore(&g_disk_lock, dkf);
    return (int64_t)(count * 512);
}

static int64_t sys_disk_write(uint64_t lba, void *user_buf, uint64_t count, int drive)
{
    /* SEC-04: 裸盘写需特权。OPEN-04: 安装器白名单进程一并放行。 */
    if (!syscall_priv_allowed(HEPU_PROC_CAP_RAW_DISK)) return -1;
    if (count < 1 || count > 64 || lba > 0xFFFFFFFFULL - count) return -1;  /* lba 会被截断为32位 */
    static uint8_t kb[64 * 512];
    extern int ide64_write_sectors(uint32_t lba, uint8_t count, const uint8_t *buffer);
    extern void ide64_set_drive(int drive);
    uint64_t dkf = spinlock_lock_irqsave(&g_disk_lock);
    if (copy_from_user(kb, user_buf, (size_t)(count * 512)) != 0) {
        spinlock_unlock_irqrestore(&g_disk_lock, dkf); return -1;
    }
    ide64_set_drive(drive ? 1 : 0);
    if (ide64_write_sectors((uint32_t)lba, (uint8_t)count, kb) != 0) {
        spinlock_unlock_irqrestore(&g_disk_lock, dkf); return -1;
    }
    spinlock_unlock_irqrestore(&g_disk_lock, dkf);
    return (int64_t)(count * 512);
}

static int64_t wrap_disk_read(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5; (void)a6;
    return sys_disk_read((uint64_t)a1, (void*)a2, (uint64_t)a3, (int)a4);
}
static int64_t wrap_disk_write(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a5; (void)a6;
    return sys_disk_write((uint64_t)a1, (void*)a2, (uint64_t)a3, (int)a4);
}

/* V0.13.49: 重启系统（安装引导流: 安装完成后重启进入新系统） */
static int64_t sys_reboot(void)
{
    /* SEC-04: 重启要求 REBOOT 能力位；内核内安装/文本 shell 走直接调用，
       不经过本分发，不受影响。OPEN-04 安装器白名单一并放行。 */
    if (!syscall_priv_allowed(HEPU_PROC_CAP_REBOOT)) return -1;
    vga_puts("[SYSCALL] Rebooting system...\n");
    /* 重启前把 SATA/AHCI 写缓存落盘（FLUSH CACHE EXT，等 BSY/DRDY 干净），
     * 避免复位脉冲打断设备内部写缓存导致刚写的扇区丢失。 */
    {
        extern void ahci64_sync_flush(void);
        ahci64_sync_flush();
    }
    /* 8042 键盘控制器复位脉冲 */
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)0xFE), "Nd"((uint16_t)0x64));
    for (;;) { __asm__ volatile("hlt"); }
    return 0;
}

static int64_t wrap_reboot(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_reboot();
}

/* net_stats: 返回累计收发字节，供任务管理器/shell 算实时速率与诊断。
 * a1 = uint64_t* tx_bytes_out, a2 = uint64_t* rx_bytes_out（可空）。
 * 返回值保留旧 ABI：rax 带 tx 字节；源为 net64_get_bytes 真实协议栈统计。 */
static int64_t wrap_net_stats(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    extern void net64_get_bytes(uint64_t *rx, uint64_t *tx);
    uint64_t tx = 0, rx = 0;
    net64_get_bytes(&rx, &tx);
    /* 安全修复：a1/a2 是用户指针，旧实现仅查范围就内核态直写，
     * SMAP/未映射页 → 内核 #PF 停机。走 copy_to_user（失败忽略，仅丢统计）。 */
    if (a1) copy_to_user((void *)a1, &tx, 8);
    if (a2) copy_to_user((void *)a2, &rx, 8);
    return (int64_t)tx;   /* rax 同时带 tx，rx 通过指针 */
}

/* S3a: 64 位桌面实时状态与电源动作。
 * GET 对任意 ring3 只读开放；音量/静音写与关机/重启仅允许唯一桌面
 * /bin/udesk64.elf，避免普通应用劫持全局音频或直接关停机器。 */
static int s3a_current_is_desktop(void)
{
    extern int user_process_current_exe(char *out, int cap);
    char exe[160];
    if (user_process_current_exe(exe, sizeof(exe)) <= 0) return 0;
    return strcmp(exe, "/bin/udesk64.elf") == 0;
}

static int64_t sys_system_status(int64_t cmd, uint64_t arg)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern int hs_audio_is_ready(void);
    extern int hs_audio_get_volume(void);
    extern int hs_audio_is_muted(void);
    extern void hs_audio_set_volume(int vol);
    extern void hs_audio_mute(void);
    extern void hs_audio_unmute(void);
    extern int hs_audio_is_muted(void);
    extern int net_hal_get_device_count(void);
    extern int e1000_available(void);
    extern int e1000_link_status(void);
    extern int acpi_battery_poll(acpi_batt_sample_t *out);
    extern uint64_t pit64_get_ms(void);

    if (cmd == HEPU_STATUS_CMD_GET) {
        if (arg < 0x40000000ULL || arg >= 0x80000000ULL) return HEPU_EFAULT;
        hepu_system_status_t st;
        memset(&st, 0, sizeof(st));
        st.abi = HEPU_SYSTEM_STATUS_ABI;
        st.size = (uint32_t)sizeof(st);
        st.battery_state = HEPU_BATTERY_UNKNOWN;
        st.battery_percent = -1;
        st.battery_charging = 0;
        st.battery_health = -1;
        st.battery_minutes = -1;
        st.battery_minutes_full = -1;
        st.ac_online = -1;
        st.audio_volume = 0;
        st.audio_muted = 0;
        st.net_link = -1;
        st.brightness_supported = 0;
        st.brightness = -1;

        acpi_batt_sample_t sample;
        memset(&sample, 0, sizeof(sample));
        int rc = acpi_battery_poll(&sample);
        st.ac_present = sample.ac_present ? 1 : 0;
        st.ac_known = sample.ac_known ? 1 : 0;
        st.ac_online = sample.ac_known ? (sample.ac_online ? 1 : 0) : -1;
        if (rc == 0 && sample.present) {
            st.battery_state = HEPU_BATTERY_VALID;
            st.battery_percent = sample.percent;
            st.battery_charging = sample.charging ? 1 : 0;
            st.battery_health = sample.health;
            st.battery_minutes = sample.minutes;
            st.battery_minutes_full = sample.minutes_full;
        } else if (rc == 1) {
            st.battery_state = HEPU_BATTERY_ABSENT;
        } else if (rc == 2) {
            st.battery_state = HEPU_BATTERY_DECLARED;
        } else {
            st.battery_state = HEPU_BATTERY_UNKNOWN;
        }

        st.audio_ready = hs_audio_is_ready() ? 1 : 0;
        st.audio_volume = st.audio_ready ? hs_audio_get_volume() : 0;
        st.audio_muted = st.audio_ready ? (hs_audio_is_muted() ? 1 : 0) : 0;

        st.net_devices = net_hal_get_device_count();
        if (st.net_devices > 0) {
            /* 当前 HAL 只有 e1000 暴露真实 link 寄存器读数；其它网卡如实报 -1（未知），
             * 不把“驱动在位”冒充成“链路已连接”。 */
            st.net_link = e1000_available() ? (e1000_link_status() ? 1 : 0) : -1;
        }

        st.uptime_sec = (uint32_t)(pit64_get_ms() / 1000ULL);
        if (copy_to_user((void *)(uintptr_t)arg, &st, sizeof(st)) != 0) return HEPU_EFAULT;
        return 0;
    }

    if (!s3a_current_is_desktop()) return -1;
    if (cmd == HEPU_STATUS_CMD_SET_VOLUME) {
        if (!hs_audio_is_ready()) return -1;
        int v = (int)arg;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        hs_audio_set_volume(v);
        if (hs_audio_is_muted()) hs_audio_unmute();
        vga_printf("[SYSCALL] desktop volume=%d\n", v);
        return 0;
    }
    if (cmd == HEPU_STATUS_CMD_SET_MUTE) {
        if (!hs_audio_is_ready()) return -1;
        if (arg) hs_audio_mute(); else hs_audio_unmute();
        vga_printf("[SYSCALL] desktop muted=%d\n", arg ? 1 : 0);
        return 0;
    }
    return -1;
}

static int64_t wrap_system_status(int64_t a1, int64_t a2, int64_t a3,
                                  int64_t a4, int64_t a5, int64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_system_status(a1, (uint64_t)a2);
}

/* S3c: 64 位 ring3 显示信息（只读）。
 * 当前模式/色深来自 64 位 gfx64 真状态，EDID/DPI 来自引导器写入的 0x6200
 * 摘要，运行时模式表来自固件/兜底表 + dispi 能力。不返回任何伪造的刷新率
 * 或“可切换”标记：没有 dispi 时 switch_supported=0。 */
static int64_t wrap_display(int64_t a1, int64_t a2, int64_t a3,
                            int64_t a4, int64_t a5, int64_t a6)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void gfx64_get_info(int *width, int *height, int *bpp);
    extern const fb_desc_t *gfx64_fb_desc(void);
    extern int gfx64_runtime_mode_count(void);
    extern int gfx64_runtime_mode_at(int idx, int *out_w, int *out_h);
    extern int hs_edid_summary(int *wmm, int *hmm, int *pw, int *ph);
    extern int hs_edid_dpi(void);
    (void)a3; (void)a4; (void)a5; (void)a6;

    /* S3c-2b: 运行时切模式。只允许唯一桌面且在 FB owner 状态调用；成功后
     * 把桌面的后台缓冲映射原地重指向新 back buffer（VA 不变），并清屏。 */
    if (a1 == (int64_t)HEPU_DISPLAY_CMD_SET_MODE) {
        extern int user_process_get_current_pid(void);
        extern int desk_fb_owner_pid(void);
        extern int gfx64_switch_runtime_mode(int w, int h);
        extern void gfx64_clear_all(uint32_t color);
        uint32_t rw = (uint32_t)((uint64_t)a2 >> 32);
        uint32_t rh = (uint32_t)((uint64_t)a2 & 0xFFFFFFFFULL);
        if (rw == 0 || rh == 0 || rw > 4096 || rh > 4096)
            return HEPU_DISPLAY_ERR_MODE;
        int pid = user_process_get_current_pid();
        if (pid <= 0 || !s3a_current_is_desktop()) return HEPU_DISPLAY_ERR_PERM;
        if (desk_fb_owner_pid() != pid || !g_fb_user_va) return HEPU_DISPLAY_ERR_PERM;
        int n = gfx64_runtime_mode_count();
        int valid = 0;
        for (int i = 0; i < n; i++) {
            int mw = 0, mh = 0;
            if (gfx64_runtime_mode_at(i, &mw, &mh) == 0 &&
                mw == (int)rw && mh == (int)rh) { valid = 1; break; }
        }
        if (!valid) return HEPU_DISPLAY_ERR_MODE;
        int w = 0, h = 0, bpp = 0;
        gfx64_get_info(&w, &h, &bpp);
        if ((int)rw == w && (int)rh == h) return HEPU_DISPLAY_OK;
        int oldw = w, oldh = h;
        int rc = gfx64_switch_runtime_mode((int)rw, (int)rh);
        if (rc == 0) gfx64_clear_all(0);
        if (fb_owner_remap_current() != 0) {
            if (rc == 0) {
                gfx64_switch_runtime_mode(oldw, oldh);
                gfx64_clear_all(0);
                fb_owner_remap_current();
            }
            vga_printf("[SYSCALL] display set_mode %dx%d remap FAIL\n", (int)rw, (int)rh);
            return HEPU_DISPLAY_ERR_REMAP;
        }
        if (rc != 0) {
            vga_printf("[SYSCALL] display set_mode %dx%d switch fail rc=%d\n",
                       (int)rw, (int)rh, rc);
            return HEPU_DISPLAY_ERR_SWITCH;
        }
        vga_printf("[SYSCALL] display set_mode %dx%d ok\n", (int)rw, (int)rh);
        return HEPU_DISPLAY_OK;
    }

    if (a1 != (int64_t)HEPU_DISPLAY_CMD_INFO) return -1;
    if (a2 < 0x40000000LL || a2 >= 0x80000000LL) return HEPU_EFAULT;

    hepu_display_info_t st;
    memset(&st, 0, sizeof(st));
    st.abi = HEPU_DISPLAY_ABI;
    st.size = (uint32_t)sizeof(st);
    int w = 0, h = 0, bpp = 0;
    gfx64_get_info(&w, &h, &bpp);
    st.width = (uint32_t)(w > 0 ? w : 0);
    st.height = (uint32_t)(h > 0 ? h : 0);
    st.bpp = (uint32_t)(bpp > 0 ? bpp : 0);
    const fb_desc_t *d = gfx64_fb_desc();
    st.pitch = d ? d->pitch : st.width * (st.bpp / 8u);

    int n = gfx64_runtime_mode_count();
    st.switch_supported = (n > 0) ? 1u : 0u;
    if (n < 0) n = 0;
    if (n > HEPU_DISPLAY_MAX_MODES) n = HEPU_DISPLAY_MAX_MODES;
    st.mode_count = (uint32_t)n;
    for (int i = 0; i < n; i++) {
        int mw = 0, mh = 0;
        if (gfx64_runtime_mode_at(i, &mw, &mh) == 0) {
            st.mode_w[i] = (uint16_t)mw;
            st.mode_h[i] = (uint16_t)mh;
        }
    }

    int wmm = 0, hmm = 0, pw = 0, ph = 0;
    if (hs_edid_summary(&wmm, &hmm, &pw, &ph)) {
        st.edid_present = 1u;
        st.edid_wmm = (uint32_t)wmm;
        st.edid_hmm = (uint32_t)hmm;
        st.edid_pref_w = (uint32_t)pw;
        st.edid_pref_h = (uint32_t)ph;
        st.dpi = (uint32_t)hs_edid_dpi();
    }
    if (copy_to_user((void *)(uintptr_t)a2, &st, sizeof(st)) != 0)
        return HEPU_EFAULT;
    return 0;
}

static int64_t sys_power_action(int64_t action)
{
    extern void ahci64_sync_flush(void);
    extern int arch_poweroff_try(void);
    extern void arch_reboot(void) __attribute__((noreturn));
    if (!s3a_current_is_desktop()) return -1;
    if (action == HEPU_POWER_ACTION_SHUTDOWN) {
        vga_puts("[SYSCALL] Desktop requested poweroff\n");
        ahci64_sync_flush();
        if (arch_poweroff_try() == 0) {
            vga_puts("[SYSCALL] Poweroff not supported by firmware\n");
            return -1;
        }
        return 0;
    }
    if (action == HEPU_POWER_ACTION_REBOOT) {
        vga_puts("[SYSCALL] Desktop requested reboot\n");
        ahci64_sync_flush();
        arch_reboot();
    }
    return -1;
}

static int64_t wrap_power_action(int64_t a1, int64_t a2, int64_t a3,
                                 int64_t a4, int64_t a5, int64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sys_power_action(a1);
}

/* S3d-1: ring3 Tasks 任务快照与结束任务。
 * 快照对任意 ring3 只读；结束任务仅允许 /bin/tasks_gui.elf。 */
static int s3d1_current_is_tasks_gui(void)
{
    extern int user_process_current_exe(char *out, int cap);
    char exe[160];
    if (user_process_current_exe(exe, sizeof(exe)) <= 0) return 0;
    return strcmp(exe, "/bin/tasks_gui.elf") == 0;
}

static int64_t wrap_task_snapshot(int64_t a1, int64_t a2, int64_t a3,
                                  int64_t a4, int64_t a5, int64_t a6)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern int user_process_task_snapshot(hepu_task_info_t *out, int max);
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (a1 == 0 || a2 <= 0) return -1;
    int max = (int)a2;
    if (max > (int)HEPU_TASK_MAX) max = (int)HEPU_TASK_MAX;
    hepu_task_info_t tmp[HEPU_TASK_MAX];
    int n = user_process_task_snapshot(tmp, max);
    if (n < 0) return -1;
    size_t need = (size_t)n * sizeof(hepu_task_info_t);
    if (need > 0) {
        if (!hepu_is_user_address((uintptr_t)a1, need)) return -1;
        if (copy_to_user((void *)(uintptr_t)a1, tmp, need) != 0) return -1;
    }
    return (int64_t)n;
}

/* P1-4: Tasks 系统原始采样（CPU busy tick / 内存 / 网卡累计字节）。
 * 任意 ring3 只读；指针必须落在用户地址空间，经 copy_to_user 拷出。 */
static int64_t wrap_task_sample(int64_t a1, int64_t a2, int64_t a3,
                                int64_t a4, int64_t a5, int64_t a6)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern int user_process_task_sample(hepu_task_sample_t *out);
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (a1 == 0) return -1;
    hepu_task_sample_t tmp;
    if (user_process_task_sample(&tmp) != 0) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, sizeof(tmp))) return -1;
    if (copy_to_user((void *)(uintptr_t)a1, &tmp, sizeof(tmp)) != 0) return -1;
    return 0;
}

static int64_t wrap_task_kill(int64_t a1, int64_t a2, int64_t a3,
                              int64_t a4, int64_t a5, int64_t a6)
{
    extern int user_process_task_kill(int target_pid);
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!s3d1_current_is_tasks_gui()) return -1;
    int pid = (int)a1;
    int rc = user_process_task_kill(pid);
    vga_printf("[SYSCALL] task kill pid=%d rc=%d\n", pid, rc);
    return (int64_t)rc;
}


/* S3b: ring3 锁屏/登录/首启账户。状态/账户列表对任意 ring3 只读；
 * 登录/校验/创建仅允许唯一桌面 /bin/udesk64.elf，改密允许桌面与设置中心；
 * 密码仍由内核 auth64/accounts64 做 SHA-256，不新造明文存储。 */
static int s3b_current_is_exe(const char *want)
{
    extern int user_process_current_exe(char *out, int cap);
    char exe[160];
    if (user_process_current_exe(exe, sizeof(exe)) <= 0) return 0;
    return strcmp(exe, want) == 0;
}

static int s3b_current_is_desk_shell(void)
{
    return s3b_current_is_exe("/bin/udesk64.elf");
}

static int s3b_current_is_settings_gui(void)
{
    return s3b_current_is_exe("/bin/settings_gui.elf");
}

static void s3b_copy_cstr(char *dst, const char *src, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    while (src && src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int s3b_conf_puts(char *dst, int p, int cap, const char *src)
{
    while (src && *src && p < cap - 1) dst[p++] = *src++;
    return p;
}

static int s3b_conf_put_int(char *dst, int p, int cap, int v)
{
    char tmp[16];
    int n = 0;
    unsigned u;
    if (p >= cap - 1) return p;
    if (v < 0) {
        dst[p++] = '-';
        u = (unsigned)(-v);
    } else {
        u = (unsigned)v;
    }
    if (u == 0) tmp[n++] = '0';
    while (u && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (n > 0 && p < cap - 1) dst[p++] = tmp[--n];
    return p;
}

static int64_t wrap_auth(int64_t a1, int64_t a2, int64_t a3,
                         int64_t a4, int64_t a5, int64_t a6)
{
    extern int auth64_is_configured(void);
    extern const char *auth64_current_user(void);
    extern const char *auth64_user_name(void);
    extern int auth64_current_role(void);
    extern int auth64_owner_role(void);
    extern int auth64_verify_password(const char *pass);
    extern int auth64_create_account(const char *name, const char *pass, int role,
                                     const char *admin_pass);
    extern int auth64_change_password(const char *old_pass, const char *new_pass);
    extern void auth64_session_set(const char *name, int role);
    extern void auth64_session_clear(void);
    extern int auth64_write_config(const char *path, const char *text, int len);
    extern int auth64_read_config(const char *path, char *buf, int max);
    extern int accounts64_user_count(void);
    extern const char *accounts64_name_at(int idx);
    extern int accounts64_role_at(int idx);
    extern int accounts64_authenticate(const char *name, const char *pass);
    extern int accounts64_change_password(const char *name, const char *old_pass,
                                          const char *new_pass);
    extern void rtc64_set_utc_offset_min(int minutes);
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    (void)a3; (void)a4; (void)a5; (void)a6;
    int cmd = (int)a1;
    if (cmd == HEPU_AUTH_CMD_STATUS) {
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_status_t))) return -1;
        hepu_auth_status_t st;
        for (unsigned i = 0; i < sizeof(st); i++) ((uint8_t *)&st)[i] = 0;
        st.abi = HEPU_AUTH_ABI;
        st.configured = auth64_is_configured() ? 1u : 0u;
        st.role = (uint32_t)auth64_current_role();
        s3b_copy_cstr(st.user, auth64_current_user(), (int)sizeof(st.user));
        if (copy_to_user((void *)(uintptr_t)a2, &st, sizeof(st)) != 0) return -1;
        return 0;
    }
    if (cmd == HEPU_AUTH_CMD_LIST) {
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_list_t))) return -1;
        hepu_auth_list_t lst;
        for (unsigned i = 0; i < sizeof(lst); i++) ((uint8_t *)&lst)[i] = 0;
        lst.abi = HEPU_AUTH_ABI;
        const char *owner = auth64_user_name();
        if (auth64_is_configured() && owner && owner[0] && lst.count < HEPU_AUTH_MAX_ACCOUNTS) {
            hepu_auth_account_t *a = &lst.accounts[lst.count++];
            s3b_copy_cstr(a->name, owner, (int)sizeof(a->name));
            a->role = (uint32_t)auth64_owner_role();
            a->owner = 1u;
        }
        int extra = accounts64_user_count();
        if (extra < 0) extra = 0;
        for (int i = 0; i < extra && lst.count < HEPU_AUTH_MAX_ACCOUNTS; i++) {
            const char *nm = accounts64_name_at(i);
            int role = accounts64_role_at(i);
            if (!nm || !nm[0] || role < HEPU_AUTH_ROLE_NORMAL || role > HEPU_AUTH_ROLE_DEVELOPER) continue;
            if (auth64_is_configured() && owner && strcmp(nm, owner) == 0) continue;
            hepu_auth_account_t *a = &lst.accounts[lst.count++];
            s3b_copy_cstr(a->name, nm, (int)sizeof(a->name));
            a->role = (uint32_t)role;
            a->owner = 0u;
        }
        if (copy_to_user((void *)(uintptr_t)a2, &lst, sizeof(lst)) != 0) return -1;
        return 0;
    }
    if (cmd == HEPU_AUTH_CMD_VERIFY) {
        if (!s3b_current_is_desk_shell()) return -1;
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, 64)) return -1;
        char pass[64];
        if (copy_from_user(pass, (const void *)(uintptr_t)a2, 55) != 0) return -1;
        pass[55] = '\0';
        int ok = auth64_verify_password(pass) ? 1 : 0;
        vga_printf("[AUTH] desktop verify ok=%d\n", ok);
        return (int64_t)ok;
    }
    if (cmd == HEPU_AUTH_CMD_CREATE) {
        if (!s3b_current_is_desk_shell()) return -1;
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_create_t))) return -1;
        hepu_auth_create_t req;
        if (copy_from_user(&req, (const void *)(uintptr_t)a2, sizeof(req)) != 0) return -1;
        if (req.abi != HEPU_AUTH_ABI) return -1;
        req.name[sizeof(req.name) - 1] = '\0';
        req.pass[sizeof(req.pass) - 1] = '\0';
        req.admin_pass[sizeof(req.admin_pass) - 1] = '\0';
        if (req.role != HEPU_AUTH_ROLE_NORMAL && req.role != HEPU_AUTH_ROLE_DEVELOPER) return -1;
        if (req.lang != HEPU_AUTH_LANG_ZH && req.lang != HEPU_AUTH_LANG_EN) return -1;
        if (req.utc_offset_min < -720 || req.utc_offset_min > 840) return -1;
        int rc = auth64_create_account(req.name, req.pass, (int)req.role,
                                       req.role == HEPU_AUTH_ROLE_DEVELOPER ? req.admin_pass : "");
        vga_printf("[AUTH] desktop create user=%s role=%d lang=%s tz=%d rc=%d\n",
                   req.name, (int)req.role,
                   req.lang == HEPU_AUTH_LANG_ZH ? "zh" : "en",
                   (int)req.utc_offset_min, rc);
        if (rc != 0) return -1;
        const char *lang_s = (req.lang == HEPU_AUTH_LANG_ZH) ? "zh" : "en";
        char sysconf[128];
        int p = 0;
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "oobe_done=1\nlang=");
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), lang_s);
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "\nutc_offset_min=");
        p = s3b_conf_put_int(sysconf, p, (int)sizeof(sysconf), (int)req.utc_offset_min);
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "\n");
        auth64_write_config("/system.conf", sysconf, p);
        char langconf[4] = { lang_s[0], lang_s[1], '\n', '\0' };
        auth64_write_config("/lang.conf", langconf, 3);
        rtc64_set_utc_offset_min((int)req.utc_offset_min);
        return 0;
    }
    if (cmd == HEPU_AUTH_CMD_LOGIN) {
        if (!s3b_current_is_desk_shell()) return -1;
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_login_t))) return -1;
        hepu_auth_login_t req;
        if (copy_from_user(&req, (const void *)(uintptr_t)a2, sizeof(req)) != 0) return -1;
        if (req.abi != HEPU_AUTH_ABI) return -1;
        req.name[sizeof(req.name) - 1] = '\0';
        req.pass[sizeof(req.pass) - 1] = '\0';
        if (!req.name[0]) return -1;
        const char *owner = auth64_user_name();
        int ok = 0;
        int role = HEPU_AUTH_ROLE_NONE;
        if (auth64_is_configured() && owner && strcmp(req.name, owner) == 0) {
            if (auth64_verify_password(req.pass)) {
                auth64_session_clear();
                role = auth64_owner_role();
                ok = 1;
            }
        } else {
            int r = accounts64_authenticate(req.name, req.pass);
            if (r >= HEPU_AUTH_ROLE_NORMAL && r <= HEPU_AUTH_ROLE_DEVELOPER) {
                auth64_session_set(req.name, r);
                role = r;
                ok = 1;
            }
        }
        vga_printf("[AUTH] desktop login user=%s ok=%d role=%d\n", req.name, ok, role);
        return (int64_t)ok;
    }
    if (cmd == HEPU_AUTH_CMD_CHANGE_PW) {
        if (!s3b_current_is_desk_shell() && !s3b_current_is_settings_gui()) return -1;
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_changepw_t))) return -1;
        hepu_auth_changepw_t req;
        if (copy_from_user(&req, (const void *)(uintptr_t)a2, sizeof(req)) != 0) return -1;
        if (req.abi != HEPU_AUTH_ABI) return -1;
        req.old_pass[sizeof(req.old_pass) - 1] = '\0';
        req.new_pass[sizeof(req.new_pass) - 1] = '\0';
        const char *cur = auth64_current_user();
        const char *owner = auth64_user_name();
        int rc = -1;
        if (cur && cur[0]) {
            if (owner && strcmp(cur, owner) == 0)
                rc = auth64_change_password(req.old_pass, req.new_pass);
            else
                rc = accounts64_change_password(cur, req.old_pass, req.new_pass);
        }
        vga_printf("[AUTH] desktop chpw user=%s rc=%d\n", cur && cur[0] ? cur : "-", rc);
        return (int64_t)rc;
    }
    if (cmd == HEPU_AUTH_CMD_SET_LANG) {
        if (!s3b_current_is_desk_shell() && !s3b_current_is_settings_gui()) return -1;
        if (a2 == 0 || !hepu_is_user_address((uintptr_t)a2, sizeof(hepu_auth_setlang_t))) return -1;
        hepu_auth_setlang_t req;
        if (copy_from_user(&req, (const void *)(uintptr_t)a2, sizeof(req)) != 0) return -1;
        if (req.abi != HEPU_AUTH_ABI) return -1;
        if (req.lang != HEPU_AUTH_LANG_ZH && req.lang != HEPU_AUTH_LANG_EN) return -1;
        const char *lang_s = (req.lang == HEPU_AUTH_LANG_ZH) ? "zh" : "en";
        /* 保留 /system.conf 的 utc_offset_min；缺失或损坏时回退北京 UTC+8。 */
        char oldconf[128];
        int n = auth64_read_config("/system.conf", oldconf, (int)sizeof(oldconf) - 1);
        int tz = 480;
        if (n > 0) {
            oldconf[n] = '\0';
            for (int i = 0; i + 15 < n; i++) {
                if (oldconf[i]=='u' && oldconf[i+1]=='t' && oldconf[i+2]=='c' &&
                    oldconf[i+3]=='_' && oldconf[i+4]=='o' && oldconf[i+5]=='f' &&
                    oldconf[i+6]=='f' && oldconf[i+7]=='s' && oldconf[i+8]=='e' &&
                    oldconf[i+9]=='t' && oldconf[i+10]=='_' && oldconf[i+11]=='m' &&
                    oldconf[i+12]=='i' && oldconf[i+13]=='n' && oldconf[i+14]=='=') {
                    int j = i + 15, sign = 1, v = 0, seen = 0;
                    if (j < n && oldconf[j] == '-') { sign = -1; j++; }
                    while (j < n && oldconf[j] >= '0' && oldconf[j] <= '9') {
                        v = v * 10 + (oldconf[j] - '0'); j++; seen = 1;
                    }
                    if (seen && v >= 0 && v <= 840) tz = sign * v;
                    break;
                }
            }
        }
        char sysconf[128];
        int p = 0;
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "oobe_done=1\nlang=");
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), lang_s);
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "\nutc_offset_min=");
        p = s3b_conf_put_int(sysconf, p, (int)sizeof(sysconf), tz);
        p = s3b_conf_puts(sysconf, p, (int)sizeof(sysconf), "\n");
        int r1 = auth64_write_config("/system.conf", sysconf, p);
        char langconf[4] = { lang_s[0], lang_s[1], '\n', '\0' };
        int r2 = auth64_write_config("/lang.conf", langconf, 3);
        /* ext2_64_write_file 成功返回写入字节数，不是 0；短写才是失败。 */
        int rc = (r1 == p && r2 == 3) ? 0 : -2;
        vga_printf("[AUTH] desktop lang=%s tz=%d rc=%d\n", lang_s, tz, rc);
        return (int64_t)rc;
    }
    return -1;
}

/* 系统调用表（函数指针数组，参考32位实现） */
/* OPEN-05: 事件环用户态接口（SYS_EVENT_LOG_PULL）。
 * a1 = cmd: 0=按游标拉取普通环; 1=读 RTC 日期。
 * cmd 0: a2=after_seq(上次消费到的序号,0=从头), a3=buf(event_log_entry_t[]),
 *        a4=max(<=64), a5=out_last_seq(uint32_t*,回写本批最大序号,可空),
 *        a6=flags(bit0=快照时一并带上 emergency 环条目)。
 * cmd 1: a2=buf(uint32_t[6] [year,month,day,hour,minute,second])。
 * 64 位专用；32 位共用号表但分派表不登记，走未知号返回 -1（ENOSYS 口径）。 */
#define EVENT_LOG_PULL_MAX 64

static int64_t sys_event_log_pull(int64_t cmd, uint64_t after_seq,
                                  void *buf, uint64_t max,
                                  uint64_t out_last_seq, uint64_t flags)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern uint32_t event_log_pull_after(uint32_t, event_log_entry_t *, uint32_t,
                                         uint32_t *, uint32_t *);
    extern uint32_t event_log_emergency_snapshot(event_log_entry_t *, uint32_t);
    extern uint16_t rtc64_get_year(void);
    extern uint8_t  rtc64_get_month(void);
    extern uint8_t  rtc64_get_day(void);
    extern uint8_t  rtc64_get_hours(void);
    extern uint8_t  rtc64_get_minutes(void);
    extern uint8_t  rtc64_get_seconds(void);

    if (cmd == 1) {
        if (!buf) return -1;
        uint32_t tm[6];
        tm[0] = rtc64_get_year();
        tm[1] = rtc64_get_month();
        tm[2] = rtc64_get_day();
        tm[3] = rtc64_get_hours();
        tm[4] = rtc64_get_minutes();
        tm[5] = rtc64_get_seconds();
        if (copy_to_user(buf, tm, sizeof(tm)) != 0) return -1;
        return 0;
    }
    if (cmd != 0) return -1;
    if (!buf || max == 0 || max > EVENT_LOG_PULL_MAX) return -1;

    /* OPEN-HYG-STATIC-01: 调用期私有缓冲，避免 SMP2 并发共用 static recs
     * 导致快照在 copy_to_user 前被另一调用覆盖。64 条约 12KB，用 kmalloc
     * 不占用内核栈。 */
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    event_log_entry_t *recs = (event_log_entry_t *)kmalloc(
        (uint32_t)(EVENT_LOG_PULL_MAX * sizeof(event_log_entry_t)));
    if (!recs) return -1;
    uint32_t last = 0, oldest = 0;
    uint32_t n = event_log_pull_after((uint32_t)after_seq, recs, (uint32_t)max,
                                      &last, &oldest);
    uint32_t base = n;
    /* flags bit0: 一并快照 emergency 环，追加在普通环条目之后。 */
    if ((flags & 1u) != 0) {
        base += event_log_emergency_snapshot(recs + base,
                                             EVENT_LOG_PULL_MAX - base);
    }
    if (base > 0 &&
        copy_to_user(buf, recs, (size_t)base * sizeof(event_log_entry_t)) != 0) {
        kfree(recs);
        return -1;
    }
    if (out_last_seq) {
        uint32_t l = last;
        copy_to_user((void *)(uintptr_t)out_last_seq, &l, 4);
    }
    kfree(recs);
    return (int64_t)base;
}

static int64_t wrap_event_log(int64_t a1, int64_t a2, int64_t a3, int64_t a4,
                              int64_t a5, int64_t a6) {
    return sys_event_log_pull(a1, (uint64_t)a2, (void *)(uintptr_t)a3,
                              (uint64_t)a4, (uint64_t)a5, (uint64_t)a6);
}

/* OPEN-05: 64 位 logd 的远程 syslog 发送。
 * 参数与 32 位一致：a1=buf, a2=len, a3=dest_ip(host order), a4=dest_port。
 * 先把用户缓冲复制到内核栈，再交给 udp64_send；固定源端口 5514。
 * 不要求 DHCP 已绑定才允许调用，但没有源 IP 时直接失败，避免伪头校验和错误。 */
static int64_t wrap_syslog_send(int64_t a1, int64_t a2, int64_t a3, int64_t a4,
                                int64_t a5, int64_t a6)
{
    (void)a5; (void)a6;
    extern int udp64_send(uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                          const uint8_t *data, int data_len);
    extern uint32_t eth64_get_ip(void);
    uint8_t data[1024];
    if (a1 <= 0 || a2 <= 0 || a2 > 1024 || a3 <= 0 || a4 <= 0 || a4 > 65535) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, (size_t)a2)) return -1;
    if (copy_from_user(data, (const void *)(uintptr_t)a1, (size_t)a2) != 0) return -1;
    if (eth64_get_ip() == 0) return -1;
    int rc = udp64_send((uint32_t)a3, 5514, (uint16_t)a4, data, (int)a2);
    return rc > 0 ? 0 : -1;
}

/* OPEN-05: 64 位 logd 的 TCP syslog 发送。240 的 TCP 版，参数完全一致。
 * 线上 RFC6587 octet-counting：`<十进制长度> <RFC5424 报文>`。
 * 连接建立后只发一帧，随即 FIN 并释放 fd；不隐藏连接超时。 */
static int64_t wrap_syslog_tcp_send(int64_t a1, int64_t a2, int64_t a3, int64_t a4,
                                    int64_t a5, int64_t a6)
{
    (void)a5; (void)a6;
    extern int tcp64_connect(uint32_t remote_ip, uint16_t remote_port, uint16_t local_port);
    extern int tcp64_get_state(int sock);
    extern int tcp64_send(int sock, const uint8_t *data, int length);
    extern int tcp64_release(int sock);
    extern void net64_poll(void);
    extern uint64_t pit64_get_ms(void);
    uint8_t msg[1024];
    uint8_t frame[1030];
    if (a1 <= 0 || a2 <= 0 || a2 > 1024 || a3 <= 0 || a4 <= 0 || a4 > 65535) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, (size_t)a2)) return -1;
    if (copy_from_user(msg, (const void *)(uintptr_t)a1, (size_t)a2) != 0) return -1;

    /* 短连接立即释放 fd，同四元组的迟到 FIN-ACK 可能命中下一条；
     * 源端口在 5514..5545 轮转，避免尾包污染。 */
    static uint32_t src_seq = 0;
    /* OPEN-HYG-STATIC-01: 多核并发递增不能丢失/复用同一序号（CAS 原子加）。 */
    uint32_t seq = __sync_fetch_and_add(&src_seq, 1u);
    uint16_t src_port = (uint16_t)(5514u + (seq % 32u));
    int fd = tcp64_connect((uint32_t)a3, (uint16_t)a4, src_port);
    if (fd < 0) return -1;
    uint64_t start = pit64_get_ms();
    /* SYN-ACK 由网卡中断收包，用户态必须泵网络；最多等 1 秒。 */
    while ((uint64_t)(pit64_get_ms() - start) < 1000u) {
        net64_poll();
        if (tcp64_get_state(fd) == 4) break;   /* TCP_ESTABLISHED */
    }
    if (tcp64_get_state(fd) != 4) {
        tcp64_release(fd);
        return -1;
    }

    int p = 0;
    uint8_t digits[12];
    int dn = 0;
    uint32_t v = (uint32_t)a2;
    do {
        digits[dn++] = (uint8_t)('0' + (v % 10u));
        v /= 10u;
    } while (v && dn < (int)sizeof(digits));
    while (dn > 0) frame[p++] = digits[--dn];
    frame[p++] = ' ';
    for (int i = 0; i < (int)a2; i++) frame[p++] = msg[i];

    int sent = tcp64_send(fd, frame, p);
    tcp64_release(fd);
    return sent > 0 ? 0 : -1;
}

/* OPEN-05: 64 位 logd 的 TLS1.2 syslog 发送。240/241 的加密版，参数一致：
 * a1=buf, a2=len, a3=dest_ip(host order), a4=dest_port。
 * 每次调用建一条短 TLS 会话，只写一条应用数据记录，随后 close_notify + FIN。
 * 证书校验使用 tls12_client：主机名取 dest_ip 的点分十进制，因此服务端证书
 * 必须包含对应 IP SAN（或 CN）；信任锚走编译期锚，否则 /cfg/tls-ca.der。
 * TLS 失败一律返回 -1，由 logd 复用既有 syslog.queue 至少一次语义。 */
static int64_t wrap_syslog_tls_send(int64_t a1, int64_t a2, int64_t a3, int64_t a4,
                                    int64_t a5, int64_t a6)
{
    (void)a5; (void)a6;
    uint8_t msg[1024];
    char host[16];
    tls12_result_t result;
    if (a1 <= 0 || a2 <= 0 || a2 > 1024 || a3 <= 0 || a4 <= 0 || a4 > 65535) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, (size_t)a2)) return -1;
    if (copy_from_user(msg, (const void *)(uintptr_t)a1, (size_t)a2) != 0) return -1;

    uint32_t ip = (uint32_t)a3;
    int hp = 0;
    for (int shift = 24; shift >= 0; shift -= 8) {
        uint32_t octet = (ip >> shift) & 0xFFu;
        if (octet >= 100u) host[hp++] = (char)('0' + octet / 100u);
        if (octet >= 10u) host[hp++] = (char)('0' + (octet / 10u) % 10u);
        host[hp++] = (char)('0' + octet % 10u);
        if (shift > 0) host[hp++] = '.';
    }
    host[hp] = '\0';

    tls12_conn_t *conn = tls12_client_open(host, (uint16_t)a4, &result);
    if (!conn) {
        vga_printf("[SYSLOG-TLS] 握手失败 %s:%d stage=%s reason=%s\n",
                   host, (int)a4, result.fail_stage, result.fail_reason);
        return -1;
    }
    int wr = tls12_client_write(conn, msg, (uint32_t)a2);
    tls12_client_close(conn);
    if (wr != (int)a2) {
        vga_printf("[SYSLOG-TLS] 发送失败 %s:%d rc=%d\n", host, (int)a4, wr);
        return -1;
    }
    return 0;
}

/* fsync(fd)：64 位块层是写穿（blk_cache_write 直写 + ide64 每次写后 FLUSH
 * CACHE），因此这里只需校验 fd 并确认没有脏缓存；SYS_FSYNC=234 与 32 位同名同号。 */
static int64_t wrap_fsync(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    extern int ide_ext2_sync(void);
    fs_fd_info_t fi;
    if (a1 < 0 || fs_fd_snapshot((int)a1, &fi) != 0) return -1;
    return ide_ext2_sync();
}

/* SysV 共享内存 64 位 Linux ABI（Linux 29/30/31，经 compat_gate 翻译）。
 * 32 位 glibc 走 int80 ipc(117)，见 sysv_shm.c。 */
static int64_t wrap_sysv_shmget(int64_t a1, int64_t a2, int64_t a3,
                                int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    extern int64_t sysv_shmget64(int64_t key, int64_t size, int64_t shmflg);
    return sysv_shmget64(a1, a2, a3);
}

static int64_t wrap_sysv_shmat(int64_t a1, int64_t a2, int64_t a3,
                               int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    extern int64_t sysv_shmat64(int64_t shmid, int64_t shmaddr, int64_t shmflg);
    return sysv_shmat64(a1, a2, a3);
}

static int64_t wrap_sysv_shmctl(int64_t a1, int64_t a2, int64_t a3,
                                 int64_t a4, int64_t a5, int64_t a6) {
    (void)a4; (void)a5; (void)a6;
    extern int64_t sysv_shmctl64(int64_t shmid, int64_t cmd, int64_t buf);
    return sysv_shmctl64(a1, a2, a3);
}

/* 读取能力授权审计环（只返回拒绝记录）。a1=用户缓冲(cap_audit_rec_t[]) a2=最多条数 */
static int64_t wrap_cap_audit(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3;(void)a4;(void)a5;(void)a6;
    extern int      cap_audit_read(cap_audit_rec_t *out, int max);
    extern int      copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    if (a1 <= 0 || a2 <= 0 || a2 > 64) return -1;
    /* OPEN-HYG-STATIC-01: 每次调用私有缓冲，避免并发读取互相覆盖。 */
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    cap_audit_rec_t *recs = (cap_audit_rec_t *)kmalloc(
        (uint32_t)(64u * sizeof(cap_audit_rec_t)));
    if (!recs) return -1;
    int n = cap_audit_read(recs, (int)a2);
    if (n <= 0) { kfree(recs); return n; }
    if (copy_to_user((void *)(uintptr_t)a1, recs, (size_t)n * sizeof(cap_audit_rec_t)) != 0) {
        kfree(recs);
        return -1;
    }
    kfree(recs);
    return n;
}

static int64_t wrap_input_poll(int64_t a1, int64_t a2, int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
    (void)a3; (void)a4; (void)a5; (void)a6;
    extern int64_t sys_input64_poll(int64_t user_buf, int64_t force, int64_t unused2, int64_t unused3);
    return sys_input64_poll(a1, a2, 0, 0);
}


/* ============================================================================
 * S3d-2: 64 位 ring3 系统工具（Device Manager / Disk Manager / Log Viewer /
 * Settings System）。只读快照对任意 ring3 开放；挂载/卸载/fsck/清日志是
 * 受控动作，按当前进程 exe 路径校验，只允许系统工具或设置中心。
 * ========================================================================== */
static int s3d2_copy_str(char *dst, int cap, const char *src)
{
    int i = 0;
    if (cap <= 0) return 0;
    if (!src) { dst[0] = 0; return 0; }
    while (src[i] && i < cap - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
    return i;
}

static int s3d2_current_exe_is(const char *want)
{
    extern int user_process_current_exe(char *out, int cap);
    char exe[160];
    if (!want) return 0;
    if (user_process_current_exe(exe, sizeof(exe)) <= 0) return 0;
    return strcmp(exe, want) == 0;
}

static int s3d2_can_control_storage(void)
{
    return s3d2_current_exe_is("/bin/systools_gui.elf") ||
           s3d2_current_exe_is("/bin/settings_gui.elf");
}

static int64_t s3d2_dev_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    extern uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
    extern int usb64_dev_count(void);
    extern int usb64_storage_present(void);
    extern int usb64_kbd_available(void);
    extern int usb64_mouse_available(void);
    extern int storage_hal_get_device(void);
    extern int storage_hal_is_initialized(void);
    extern int drv_get_count(void);
    extern int drv_get_active_count(void);
    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_devices_t))) return -1;
    hepu_sys_devices_t *d = (hepu_sys_devices_t *)kmalloc(sizeof(*d));
    if (!d) return -1;
    memset(d, 0, sizeof(*d));
    d->abi = HEPU_SYSTOOLS_ABI;
    d->size = (uint32_t)sizeof(*d);

    /* PCI：与旧 hpdesk st_pci_scan 同样读配置空间，最多 40 项。 */
    for (int bus = 0; bus < 32 && d->pci_count < HEPU_SYS_PCI_MAX; bus++) {
        for (int dev = 0; dev < 32 && d->pci_count < HEPU_SYS_PCI_MAX; dev++) {
            uint32_t hdr;
            uint16_t vendor = (uint16_t)(pci_config_read32((uint8_t)bus, (uint8_t)dev, 0, 0) & 0xFFFFu);
            if (vendor == 0xFFFFu || vendor == 0) continue;
            hdr = pci_config_read32((uint8_t)bus, (uint8_t)dev, 0, 0x0C);
            int nfunc = (hdr & 0x00800000u) ? 8 : 1;
            for (int func = 0; func < nfunc && d->pci_count < HEPU_SYS_PCI_MAX; func++) {
                uint32_t vd = pci_config_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)func, 0);
                uint32_t cc = pci_config_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)func, 8);
                if ((vd & 0xFFFFu) == 0xFFFFu || (vd & 0xFFFFu) == 0) continue;
                hepu_sys_pci_t *e = &d->pci[d->pci_count++];
                e->bus = (uint8_t)bus;
                e->dev = (uint8_t)dev;
                e->func = (uint8_t)func;
                e->cls = (uint8_t)(cc >> 24);
                e->vendor = (uint16_t)(vd & 0xFFFFu);
                e->device = (uint16_t)(vd >> 16);
            }
        }
    }

    /* 驱动框架：只读 name/category/state，最多 HEPU_SYS_DRV_MAX 条。 */
    d->driver_count = (uint32_t)(drv_get_count() > 0 ? drv_get_count() : 0);
    d->driver_active = (uint32_t)(drv_get_active_count() > 0 ? drv_get_active_count() : 0);
    {
        drv_desc_t *descs[HEPU_SYS_DRV_MAX];
        memset(descs, 0, sizeof(descs));
        int n = drv_get_all(descs, (int)HEPU_SYS_DRV_MAX);
        if (n < 0) n = 0;
        if (n > (int)HEPU_SYS_DRV_MAX) n = (int)HEPU_SYS_DRV_MAX;
        d->drivers_returned = (uint32_t)n;
        static const char *const cats[] = {
            "storage", "network", "input", "display", "audio", "usb",
            "sensor", "camera", "timer", "rtc", "irq", "bus", "other"
        };
        static const char *const states[] = {
            "UNLOAD", "LOADED", "PROBED", "ACTIVE", "SUSP", "ERROR"
        };
        for (int i = 0; i < n; i++) {
            hepu_sys_drv_t *o = &d->drivers[i];
            drv_desc_t *desc = descs[i];
            s3d2_copy_str(o->name, HEPU_SYS_DRV_NAME, desc ? desc->name : "?");
            int cat = desc ? (int)desc->category : -1;
            int st = desc ? (int)desc->state : -1;
            if (cat >= 0 && cat < 13) s3d2_copy_str(o->category, HEPU_SYS_DRV_CAT, cats[cat]);
            else s3d2_copy_str(o->category, HEPU_SYS_DRV_CAT, "other");
            if (st >= 0 && st < 6) s3d2_copy_str(o->state, HEPU_SYS_DRV_STATE, states[st]);
            else s3d2_copy_str(o->state, HEPU_SYS_DRV_STATE, "?");
        }
    }

    d->usb_devices = usb64_dev_count();
    d->usb_storage = usb64_storage_present();
    d->usb_kbd = usb64_kbd_available();
    d->usb_mouse = usb64_mouse_available();
    d->storage_backend = storage_hal_get_device();
    d->storage_initialized = storage_hal_is_initialized();

    int rc = copy_to_user((void *)(uintptr_t)up, d, sizeof(*d));
    kfree(d);
    return rc == 0 ? 0 : -1;
}

static int64_t s3d2_disk_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    extern int storage_hal_get_info(uint32_t *total_sectors, uint32_t *sector_size);
    extern int storage_hal_is_initialized(void);
    extern int storage_hal_get_device(void);
    extern int ext2_64_is_mounted(void);
    extern int ext2_64_get_fs_info_ex(uint64_t *total_blocks, uint64_t *free_blocks,
                                      uint32_t *block_size, uint64_t *total_inodes,
                                      uint64_t *free_inodes, uint32_t *groups,
                                      char *volume_name);
    typedef struct {
        int      present;
        uint8_t  type;
        uint32_t lba_start;
        uint32_t sectors;
        int      fs_ext2;
    } k_partition64_info_t;
    extern int partition64_scan(k_partition64_info_t *parts);

    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_disk_t))) return -1;
    hepu_sys_disk_t *d = (hepu_sys_disk_t *)kmalloc(sizeof(*d));
    if (!d) return -1;
    memset(d, 0, sizeof(*d));
    d->abi = HEPU_SYSTOOLS_ABI;
    d->size = (uint32_t)sizeof(*d);
    d->storage_initialized = storage_hal_is_initialized();
    d->storage_backend = storage_hal_get_device();
    uint32_t sectors = 0, ssize = 0;
    storage_hal_get_info(&sectors, &ssize);
    if (ssize == 0) ssize = 512;     /* 扇区字节数，不是像素/扇区数 */
    d->sector_size = ssize;

    k_partition64_info_t parts[4];
    memset(parts, 0, sizeof(parts));
    int prc = partition64_scan(parts);
    d->mbr_rc = prc;
    d->mbr_ok = (prc == 0) ? 1 : 0;
    if (prc == 0) {
        for (int i = 0; i < 4; i++) {
            d->parts[i].present = parts[i].present ? 1u : 0u;
            d->parts[i].type = parts[i].type;
            d->parts[i].lba_start = parts[i].lba_start;
            d->parts[i].sectors = parts[i].sectors;
            d->parts[i].fs_ext2 = parts[i].fs_ext2 ? 1 : 0;
        }
        if (sectors == 0) {
            for (int i = 0; i < 4; i++) {
                if (!parts[i].present) continue;
                uint32_t end = parts[i].lba_start + parts[i].sectors;
                if (end > sectors) sectors = end;
            }
        }
    }
    d->total_sectors = sectors;

    d->ext2_mounted = ext2_64_is_mounted() ? 1 : 0;
    if (d->ext2_mounted) {
        uint64_t total_b = 0, free_b = 0, ti = 0, fi = 0;
        uint32_t bsize = 0, groups = 0;
        char vol[HEPU_SYS_VOLUME_MAX];
        memset(vol, 0, sizeof(vol));
        int rc = ext2_64_get_fs_info_ex(&total_b, &free_b, &bsize, &ti, &fi, &groups, vol);
        if (rc == 0) {
            d->fs_info_ok = 1;
            d->total_blocks = total_b;
            d->free_blocks = free_b;
            d->block_size = bsize;
            d->total_inodes = ti;
            d->free_inodes = fi;
            d->groups = groups;
            s3d2_copy_str(d->volume, HEPU_SYS_VOLUME_MAX, vol);
        }
    }

    int rc = copy_to_user((void *)(uintptr_t)up, d, sizeof(*d));
    kfree(d);
    return rc == 0 ? 0 : -1;
}

static int64_t s3d2_log_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    extern uint32_t klog64_used(void);
    extern uint32_t klog64_snapshot(char *out, uint32_t max);
    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_log_t))) return -1;
    hepu_sys_log_t *l = (hepu_sys_log_t *)kmalloc(sizeof(*l));
    if (!l) return -1;
    memset(l, 0, sizeof(*l));
    l->abi = HEPU_SYSTOOLS_ABI;
    l->size = (uint32_t)sizeof(*l);
    l->used = klog64_used();
    l->length = klog64_snapshot(l->text, HEPU_SYS_LOG_MAX);
    int rc = copy_to_user((void *)(uintptr_t)up, l, sizeof(*l));
    kfree(l);
    return rc == 0 ? 0 : -1;
}

static int64_t s3d2_reg_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    extern int reg64_count(void);
    extern const char *reg64_key_at(int i);
    extern const char *reg64_value_at(int i);
    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_registry_t))) return -1;
    hepu_sys_registry_t *r = (hepu_sys_registry_t *)kmalloc(sizeof(*r));
    if (!r) return -1;
    memset(r, 0, sizeof(*r));
    r->abi = HEPU_SYSTOOLS_ABI;
    r->size = (uint32_t)sizeof(*r);
    int n = reg64_count();
    if (n < 0) n = 0;
    r->total = (uint32_t)n;
    if (n > (int)HEPU_SYS_REG_MAX) n = (int)HEPU_SYS_REG_MAX;
    for (int i = 0; i < n; i++) {
        const char *k = reg64_key_at(i);
        const char *v = reg64_value_at(i);
        if (!k) continue;
        s3d2_copy_str(r->items[r->count].key, HEPU_SYS_REG_KEY, k);
        s3d2_copy_str(r->items[r->count].value, HEPU_SYS_REG_VAL, v ? v : "");
        r->count++;
    }
    int rc = copy_to_user((void *)(uintptr_t)up, r, sizeof(*r));
    kfree(r);
    return rc == 0 ? 0 : -1;
}

static int s3d2_ext_eq(const char *a, const char *b)
{
    int i = 0;
    for (; a[i] && b[i]; i++) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return a[i] == 0 && b[i] == 0;
}

static int64_t s3d2_assoc_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    extern int reg64_count(void);
    extern const char *reg64_key_at(int i);
    extern const char *reg64_value_at(int i);
    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_assoc_list_t))) return -1;
    hepu_sys_assoc_list_t *l = (hepu_sys_assoc_list_t *)kmalloc(sizeof(*l));
    if (!l) return -1;
    memset(l, 0, sizeof(*l));
    l->abi = HEPU_SYSTOOLS_ABI;
    l->size = (uint32_t)sizeof(*l);

    /* 与 file_assoc64.c 默认推断表一致；注册表 app.assoc.* 覆盖默认。 */
    static const char *const defs[][2] = {
        { "txt",  "notes" },
        { "md",   "notes" },
        { "log",  "notes" },
        { "c",    "editor" },
        { "h",    "editor" },
        { "sh",   "editor" },
        { "py",   "editor" },
        { "json", "editor" },
        { "bin",  "hexview" },
        { "png",  "imageviewer" },
        { "ico",  "imageviewer" },
    };
    for (unsigned i = 0; i < sizeof(defs) / sizeof(defs[0]) && l->count < HEPU_SYS_ASSOC_MAX; i++) {
        s3d2_copy_str(l->items[l->count].ext, 16, defs[i][0]);
        s3d2_copy_str(l->items[l->count].app, 32, defs[i][1]);
        l->items[l->count].overridden = 0;
        l->count++;
    }
    int n = reg64_count();
    for (int i = 0; i < n; i++) {
        const char *k = reg64_key_at(i);
        const char *v = reg64_value_at(i);
        if (!k || !v) continue;
        const char *pre = "app.assoc.";
        int is_assoc = 1;
        for (int j = 0; pre[j]; j++) if (k[j] != pre[j]) { is_assoc = 0; break; }
        if (!is_assoc) continue;
        const char *ext = k + 10;
        if (!ext[0]) continue;
        int found = -1;
        for (unsigned j = 0; j < l->count; j++) {
            if (s3d2_ext_eq(l->items[j].ext, ext)) { found = (int)j; break; }
        }
        if (found < 0) {
            if (l->count >= HEPU_SYS_ASSOC_MAX) continue;
            found = (int)l->count++;
            s3d2_copy_str(l->items[found].ext, 16, ext);
        }
        s3d2_copy_str(l->items[found].app, 32, v);
        l->items[found].overridden = 1;
    }
    int rc = copy_to_user((void *)(uintptr_t)up, l, sizeof(*l));
    kfree(l);
    return rc == 0 ? 0 : -1;
}

static int64_t s3d2_clock_snapshot(uint64_t up)
{
    extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
    if (!up) return -1;
    if (!hepu_is_user_address((uintptr_t)up, sizeof(hepu_sys_clock_t))) return -1;
    hepu_sys_clock_t c;
    memset(&c, 0, sizeof(c));
    rtc64_local_time_t t;
    memset(&t, 0, sizeof(t));
    rtc64_local_get_time(&t);
    c.abi = HEPU_SYSTOOLS_ABI;
    c.size = (uint32_t)sizeof(c);
    c.year = (int32_t)t.year;
    c.month = (int32_t)t.month;
    c.day = (int32_t)t.day;
    c.weekday = (int32_t)t.weekday;
    c.hour = (int32_t)t.hour;
    c.minute = (int32_t)t.minute;
    c.second = (int32_t)t.second;
    c.utc_offset_min = rtc64_get_utc_offset_min();
    if (copy_to_user((void *)(uintptr_t)up, &c, sizeof(c)) != 0) return -1;
    return 0;
}

static int64_t wrap_systools(int64_t a1, int64_t a2, int64_t a3,
                             int64_t a4, int64_t a5, int64_t a6)
{
    extern int usb64_mount_usb(void);
    extern int usb64_umount_usb(void);
    extern int disk64_fsck(void);
    extern void klog64_clear(void);
    extern void klog64_log(const char *s);
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (a2 < 0) return -1;
    switch ((uint32_t)a1) {
        case HEPU_SYS_CMD_DEV_SNAPSHOT:   return s3d2_dev_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_DISK_SNAPSHOT:  return s3d2_disk_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_LOG_SNAPSHOT:   return s3d2_log_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_REG_SNAPSHOT:   return s3d2_reg_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_ASSOC_SNAPSHOT: return s3d2_assoc_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_CLOCK_SNAPSHOT: return s3d2_clock_snapshot((uint64_t)a2);
        case HEPU_SYS_CMD_USB_MOUNT: {
            if (!s3d2_can_control_storage()) return -1;
            int rc = usb64_mount_usb();
            vga_printf("[SYSCALL] systools usb_mount rc=%d\n", rc);
            return (int64_t)rc;
        }
        case HEPU_SYS_CMD_USB_UMOUNT: {
            if (!s3d2_can_control_storage()) return -1;
            int rc = usb64_umount_usb();
            vga_printf("[SYSCALL] systools usb_umount rc=%d\n", rc);
            return (int64_t)rc;
        }
        case HEPU_SYS_CMD_FSCK: {
            if (!s3d2_can_control_storage()) return -1;
            int rc = disk64_fsck();
            vga_printf("[SYSCALL] systools fsck rc=%d\n", rc);
            return (int64_t)rc;
        }
        case HEPU_SYS_CMD_LOG_CLEAR: {
            if (!s3d2_current_exe_is("/bin/systools_gui.elf")) return -1;
            klog64_clear();
            klog64_log("[SYSTOOLS] Kernel log cleared by user");
            return 0;
        }
        default: return -1;
    }
}

/* S3e-2: 受控联网天气拉取。只有短命 worker /bin/weatherd.elf 可调用；
 * URL 在内核固定，用户只提供响应缓冲与超时，不能借此访问任意主机。
 * 成功返回 HTTP 正文长度（>0），无 IP/链路、HTTP 非 2xx 或超时返回负值。 */
static int64_t wrap_weather_fetch(int64_t a1, int64_t a2, int64_t a3,
                                  int64_t a4, int64_t a5, int64_t a6)
{
    extern int http64_get_timeout(const char *url, uint8_t *response, int max_response, int timeout_s);
    extern int http64_get_status(const uint8_t *response);
    extern int http64_get_body(const uint8_t *response, int response_len,
                               uint8_t *body, int max_body);
    extern uint32_t eth64_get_ip(void);
    (void)a4; (void)a5; (void)a6;
    if (!s3d2_current_exe_is("/bin/weatherd.elf")) return -1;
    if (a2 <= 0 || a2 > (int64_t)HEPU_WEATHER_BODY_MAX || !a1) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, (size_t)a2)) return -1;
    if (eth64_get_ip() == 0) {
        vga_puts("[WEATHER] fetch skipped: no IPv4 lease\n");
        return -2;
    }
    int timeout = (int)a3;
    if (timeout < 1) timeout = 1;
    if (timeout > 8) timeout = 8;
    /* OPEN-HYG-STATIC-01: HTTP 拉取跨阻塞等待，每次调用私有 kmalloc 缓冲，
     * 防止并发 weather 请求互相覆盖正文。 */
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    uint8_t *resp = (uint8_t *)kmalloc(HEPU_WEATHER_BODY_MAX + 1024u);
    uint8_t *body = (uint8_t *)kmalloc(HEPU_WEATHER_BODY_MAX);
    if (!resp || !body) {
        if (resp) kfree(resp);
        if (body) kfree(body);
        return -1;
    }
    int rlen = http64_get_timeout(HEPU_WEATHER_URL, resp,
                                  (int)(HEPU_WEATHER_BODY_MAX + 1024u), timeout);
    if (rlen < 0) {
        vga_puts("[WEATHER] fetch failed: http rc<0\n");
        kfree(body); kfree(resp);
        return -3;
    }
    int st = http64_get_status(resp);
    if (st < 200 || st >= 300) {
        vga_printf("[WEATHER] fetch failed: http status=%d\n", st);
        kfree(body); kfree(resp);
        return -4;
    }
    int blen = http64_get_body(resp, rlen, body, (int)HEPU_WEATHER_BODY_MAX);
    if (blen <= 0) {
        vga_puts("[WEATHER] fetch failed: empty body\n");
        kfree(body); kfree(resp);
        return -5;
    }
    if (blen > (int)a2) blen = (int)a2;
    if (copy_to_user((void *)(uintptr_t)a1, body, (size_t)blen) != 0) {
        kfree(body); kfree(resp);
        return -1;
    }
    vga_printf("[WEATHER] fetch ok: %d body bytes\n", blen);
    kfree(body); kfree(resp);
    return (int64_t)blen;
}

/* P3: 驱动仓库索引受控拉取。仅 /bin/drvupd.elf 放行；固定仓库 URL，
 * 无 IPv4 lease/-2、传输失败/-3、非 2xx/-4、空 body/-5，成功返回正文长度。 */
static int64_t wrap_driver_repo_fetch(int64_t a1, int64_t a2, int64_t a3,
                                      int64_t a4, int64_t a5, int64_t a6)
{
    extern int http64_get_timeout(const char *url, uint8_t *response, int max_response, int timeout_s);
    extern int http64_get_status(const uint8_t *response);
    extern int http64_get_body(const uint8_t *response, int response_len,
                               uint8_t *body, int max_body);
    extern uint32_t eth64_get_ip(void);
    (void)a4; (void)a5; (void)a6;
    if (!s3d2_current_exe_is("/bin/drvupd.elf")) return -1;
    if (a2 <= 0 || a2 > (int64_t)HEPU_DRVUPD_BODY_MAX || !a1) return -1;
    if (!hepu_is_user_address((uintptr_t)a1, (size_t)a2)) return -1;
    if (eth64_get_ip() == 0) {
        vga_puts("[DRVUPD] fetch skipped: no IPv4 lease\n");
        return -2;
    }
    int timeout = (int)a3;
    if (timeout < 1) timeout = 1;
    if (timeout > 8) timeout = 8;
    /* OPEN-HYG-STATIC-DRVUPD-01: HTTP 拉取跨阻塞等待，每次调用私有 kmalloc
     * 缓冲，防止并发驱动仓库请求互相覆盖正文（与 wrap_weather_fetch 同构）。 */
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    uint8_t *resp = (uint8_t *)kmalloc(HEPU_DRVUPD_BODY_MAX + 1024u);
    uint8_t *body = (uint8_t *)kmalloc(HEPU_DRVUPD_BODY_MAX);
    if (!resp || !body) {
        if (resp) kfree(resp);
        if (body) kfree(body);
        return -1;
    }
    int rlen = http64_get_timeout(HEPU_DRVUPD_URL, resp,
                                  (int)(HEPU_DRVUPD_BODY_MAX + 1024u), timeout);
    if (rlen < 0) {
        vga_puts("[DRVUPD] fetch failed: http rc<0\n");
        kfree(body); kfree(resp);
        return -3;
    }
    int st = http64_get_status(resp);
    if (st < 200 || st >= 300) {
        vga_printf("[DRVUPD] fetch failed: http status=%d\n", st);
        kfree(body); kfree(resp);
        return -4;
    }
    int blen = http64_get_body(resp, rlen, body, (int)HEPU_DRVUPD_BODY_MAX);
    if (blen <= 0) {
        vga_puts("[DRVUPD] fetch failed: empty body\n");
        kfree(body); kfree(resp);
        return -5;
    }
    if (blen > (int)a2) blen = (int)a2;
    if (copy_to_user((void *)(uintptr_t)a1, body, (size_t)blen) != 0) {
        kfree(body); kfree(resp);
        return -1;
    }
    vga_printf("[DRVUPD] fetch ok: %d body bytes\n", blen);
    kfree(body); kfree(resp);
    return (int64_t)blen;
}

static syscall_fn_t syscall_table[SYSCALL_MAX] = {
    [SYSCALL_WRITE]  = wrap_write,
    [SYSCALL_READ]   = wrap_read,
    [SYSCALL_PREAD]  = wrap_pread,
    [SYSCALL_OPEN]   = wrap_open,
    [SYSCALL_CLOSE]  = wrap_close,
    [SYSCALL_EXIT]   = wrap_exit,
    [SYSCALL_FORK]   = wrap_fork,
    [SYSCALL_EXECVE] = wrap_execve,
    [SYSCALL_BRK]    = wrap_brk,
    [SYSCALL_TIME]   = wrap_time,
    [SYSCALL_SLEEP]  = wrap_sleep,
    [SYS_INPUT_POLL] = wrap_input_poll,
    [SYSCALL_GETPID] = wrap_getpid,
    [SYSCALL_IPC_QUEUE_CREATE] = wrap_ipc_queue_create,
    [SYSCALL_IPC_SEND] = wrap_ipc_send,
    [SYSCALL_IPC_RECV] = wrap_ipc_recv,
    [SYSCALL_SHM_CREATE] = wrap_shm_create,
    [SYSCALL_SHM_ATTACH] = wrap_shm_attach,
    [SYSCALL_SHM_RELEASE] = wrap_shm_release,
    [SYSCALL_LNX64_SHMGET] = wrap_sysv_shmget,
    [SYSCALL_LNX64_SHMAT]  = wrap_sysv_shmat,
    [SYSCALL_LNX64_SHMCTL] = wrap_sysv_shmctl,
    /* 新增系统调用 */
    [SYSCALL_GETPPID] = wrap_getppid,
    [SYSCALL_UNLINK]  = wrap_unlink,
    [SYSCALL_MKDIR]   = wrap_mkdir,
    [SYSCALL_RMDIR]   = wrap_rmdir,
    [SYSCALL_LSEEK]   = wrap_lseek,
    [SYSCALL_ACCESS]  = wrap_access,
    [SYSCALL_RENAME]  = wrap_rename,
    [SYSCALL_FSTAT]   = wrap_fstat,
    [SYSCALL_GETCWD]  = wrap_getcwd,
    [SYSCALL_KILL]    = wrap_kill,
    [SYSCALL_DISK_READ]  = wrap_disk_read,
    [SYSCALL_DISK_WRITE] = wrap_disk_write,
    [SYSCALL_REBOOT]    = wrap_reboot,
    [SYSCALL_NET_STATS] = wrap_net_stats,
    [SYSCALL_READDIR]  = wrap_readdir,
    [SYSCALL_MKFS]     = wrap_mkfs,
    [SYSCALL_STAT]     = wrap_stat,
    [SYSCALL_MMAP]     = wrap_mmap,
    [SYSCALL_MUNMAP]   = wrap_munmap,
    [SYSCALL_MPROTECT] = wrap_mprotect,
    [SYSCALL_CHDIR]    = wrap_chdir,
    [SYSCALL_MOUNT]    = wrap_mount,
    [SYSCALL_UMOUNT]   = wrap_umount,
    [SYSCALL_DUP]      = wrap_dup,
    [SYSCALL_UMASK]    = wrap_umask,
    [SYS_LNX64_UMASK]  = wrap_umask,
    [SYS_LNX64_STATFS] = wrap_lnx64_statfs,
    [SYS_LNX64_FSTATFS]= wrap_lnx64_fstatfs,
    [SYS_LNX64_PRCTL]  = wrap_lnx64_prctl,
    [SYSCALL_GETTIMEOFDAY] = wrap_gettimeofday,
    [SYSCALL_WAITPID]  = wrap_waitpid,
    [SYSCALL_HEPU_PS] = wrap_ps,  /* V0.34.5 → V0.54.6: 统一 syscall 号 */
    [SYSCALL_HEPU_THREAD_EXIT] = wrap_thread_exit,  /* V0.57.8 */
    [SYSCALL_PIPE]     = wrap_pipe,
    [SYSCALL_PIPE2]    = wrap_pipe2,
    [SYSCALL_GETUID]   = wrap_getuid,
    [SYSCALL_GETGID]   = wrap_getgid,
    [SYSCALL_GETEUID]  = wrap_geteuid,
    [SYSCALL_GETEGID]  = wrap_getegid,
    [SYSCALL_SCHED_YIELD] = wrap_sched_yield,
    [SYSCALL_SOCKET]    = wrap_socket,
    [SYSCALL_CONNECT]   = wrap_connect,
    [SYSCALL_SENDTO]    = wrap_sendto,
    [SYSCALL_RECVFROM]  = wrap_recvfrom,
    [SYS_LNX64_SENDMSG] = wrap_sendmsg,
    [SYS_LNX64_RECVMSG] = wrap_recvmsg,
    [SYSCALL_SHUTDOWN]  = wrap_shutdown,
    [SYSCALL_SETSOCKOPT] = wrap_setsockopt,
    [SYSCALL_GETSOCKOPT] = wrap_getsockopt,
    [SYSCALL_GETRUSAGE]  = wrap_getrusage,
    [SYSCALL_WAIT4]      = wrap_wait4,
    [SYSCALL_CHMOD]      = wrap_chmod,
    [SYSCALL_FCHMOD]     = wrap_fchmod,
    [SYSCALL_RT_SIGRETURN] = wrap_rt_sigreturn,
    [SYSCALL_ACCEPT]     = wrap_accept,
    [SYSCALL_ACCEPT4]    = wrap_accept4,
    [SYSCALL_BIND]       = wrap_bind,
    [SYSCALL_LISTEN]     = wrap_listen,
    [SYSCALL_GETSOCKNAME] = wrap_getsockname,
    [SYSCALL_GETPEERNAME] = wrap_getpeername,
    [SYSCALL_SOCKETPAIR] = wrap_socketpair,
    [SYSCALL_CLONE]      = wrap_clone,
    [SYSCALL_CLONE3]    = wrap_clone3,
    [SYSCALL_CREAT]      = wrap_creat,
    [SYSCALL_LINK]       = wrap_link,
    [SYSCALL_CHOWN]      = wrap_chown,
    [SYSCALL_FCHOWN]     = wrap_fchown,
    [SYSCALL_LCHOWN]     = wrap_lchown,
    [SYSCALL_GETPGRP]    = wrap_getpgrp,
    [SYSCALL_VFORK]      = wrap_vfork,
    [SYSCALL_SETUID]     = wrap_setuid,
    [SYSCALL_SETGID]     = wrap_setgid,
    [SYSCALL_SECCOMP]    = wrap_seccomp,
    [SYSCALL_DUP3]       = wrap_dup3,
    [SYSCALL_SELECT]     = wrap_select,
    [SYS_POLL]           = wrap_poll64,
    [SYS_LNX64_PPOLL]    = wrap_ppoll64,
    [SYS_LNX64_SHUTDOWN] = wrap_shutdown64,
    [SYSCALL_MLOCK]      = wrap_mlock,
    [SYSCALL_MADVISE]    = wrap_madvise,
    [SYSCALL_SYSINFO]  = wrap_sysinfo,
    [SYSCALL_IOCTL]    = wrap_ioctl,
    [SYSCALL_ARCH_PRCTL] = wrap_arch_prctl,
    [SYS_EXIT_GROUP] = wrap_exit_group,  /* V0.20.88 → V0.54.6: 统一 syscall 号 */
    [SYSCALL_GETDENTS]  = wrap_getdents,
    [SYSCALL_SET_TID]   = wrap_set_tid,
    [SYSCALL_SET_ROBUST] = wrap_set_robust,
    [SYSCALL_RSEQ]      = wrap_rseq,
    [SYSCALL_READV]     = wrap_readv,
    [SYSCALL_WRITEV]    = wrap_writev,
    [SYSCALL_PSELECT6]  = wrap_pselect6,
    [SYSCALL_EPOLL_CREATE] = wrap_epoll_create,
    [SYSCALL_EPOLL_CTL] = wrap_epoll_ctl,
    [SYSCALL_EPOLL_WAIT] = wrap_epoll_wait,
    [SYSCALL_EVENTFD2]  = wrap_eventfd2,
    [SYSCALL_CLOCK_GETTIME] = wrap_clock_gettime,
    [SYSCALL_NEWUNAME]  = wrap_newuname,
    [SYSCALL_FUTEX]     = wrap_futex,
    [SYSCALL_GETRANDOM] = wrap_getrandom,
    [SYSCALL_DUP2]      = wrap_dup2,
    [SYSCALL_SIGACTION] = wrap_sigaction,
    [SYSCALL_SIGPROCMASK] = wrap_sigprocmask,
    [SYSCALL_TGKILL]    = wrap_tgkill,
    [SYSCALL_MREMAP]    = wrap_mremap,
    [SYSCALL_MSYNC]     = wrap_msync,
    [SYSCALL_PRLIMIT]   = wrap_prlimit,
    [SYSCALL_OPENAT]    = wrap_openat,
    [SYSCALL_READLINK]  = wrap_readlink,
    [SYSCALL_FCNTL]     = wrap_fcntl,
    [SYSCALL_CLOCK_GETRES] = wrap_clock_getres,
    [SYSCALL_CLOCK_NANOSLEEP] = wrap_clock_nanosleep,
    [SYSCALL_NEWFSTATAT] = wrap_newfstatat,
    [SYS_FB_DESC]       = wrap_fb_desc,
    [SYS_FB_ACQUIRE]    = wrap_fb_acquire,
    [SYS_FB_RELEASE]    = wrap_fb_release,
    [SYS_FB_FLIP]       = wrap_fb_flip,
    [SYS_CAP_AUDIT]     = wrap_cap_audit,
    [SYSCALL_EVENT_LOG_PULL] = wrap_event_log,
    [SYSCALL_SYSLOG_SEND] = wrap_syslog_send,
    [SYSCALL_SYSLOG_TCP_SEND] = wrap_syslog_tcp_send,
    [SYSCALL_SYSLOG_TLS_SEND] = wrap_syslog_tls_send,
    [SYS_FSYNC] = wrap_fsync,
    [SYS_SYSTEM_STATUS] = wrap_system_status,
    [SYS_POWER_ACTION] = wrap_power_action,
    [SYS_TASK_SNAPSHOT] = wrap_task_snapshot,
    [SYS_TASK_SAMPLE] = wrap_task_sample,
    [SYS_TASK_KILL] = wrap_task_kill,
    [SYS_AUTH] = wrap_auth,
    [SYS_DISPLAY] = wrap_display,
    [SYS_SYSTOOLS] = wrap_systools,
    [SYS_WEATHER_FETCH] = wrap_weather_fetch,
    [SYS_DRIVER_REPO_FETCH] = wrap_driver_repo_fetch,
};

/* 安全修复：旧实现用 char tmp[8]/buf[8] 打印调用号，用户传入 rax=2147483647
 * 之类的值即可写穿内核栈；这里改为足够大的缓冲区并正确处理负数 */
static void print_syscall_number(int64_t v)
{
    char tmp[24], buf[26];
    int i = 0, j = 0;
    int neg = (v < 0);
    uint64_t u = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    do { tmp[i++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) buf[j++] = '-';
    while (i > 0) buf[j++] = tmp[--i];
    buf[j] = 0;
    vga_puts(buf);
}

/* V0.33: 「本次调用是否已被分发处理」标志
 *
 * 旧实现用**返回值 -1** 同时表达两件完全不同的事：
 *   1. 「这个系统调用号没人处理」（未命中 syscall_table）；
 *   2. 「命中了，但处理结果就是一个 errno=-1」。
 * 上层 syscall_handler_64 只看返回值区分不了这两者，于是把一个**合法的
 * errno=-1** 误判成「未知系统调用」，打印 "[SYSCALL] Unknown syscall: XX"
 * 并把用户的正常调用报错掉。
 *
 * 真实症状：glibc 启动时调用 arch_prctl(ARCH_SET_CPUID=0x3001)，
 * sys_arch_prctl 对它返回 -1 ⇒ dispatch 返回 -1 ⇒ 上层误判未处理 ⇒
 * 日志里凭空多出 "[SYSCALL] Unknown syscall: 9E"（0x9E=158=arch_prctl）。
 *
 * 修法（契约拆分，符合 PHILOSOPHY「确定性优先」）：
 *   - 返回值**只**表达 errno / 调用结果；
 *   - 「是否处理过」由独立标志 g_syscall64_handled 表达。
 * 两个语义彻底分开，不再互相冒充。 */
/* SMP2 下「是否处理过」必须是每 CPU 标志。全局单值会让两个核并发
 * dispatch 时互相覆盖：A 核刚置 1，B 核置 0，A 返回上层读到 0，于是
 * 合法 syscall（实测 SYS_WRITE/SYS_IPC_RECV）被误判为 Unknown 并落到
 * simple fallback，表现为随机 -1、客户端随机超时。 */
static int g_syscall64_handled[16];

static uint32_t syscall_cpu_slot(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t c = smp_get_current_cpu();
    return c < 16 ? c : 0;
}

/* 查询本 CPU 上一次 dispatch 是否处理了该调用（供 syscall64_simple.c 使用） */
int syscall64_last_handled(void) { return g_syscall64_handled[syscall_cpu_slot()]; }

/* 系统调用主处理函数（查表调用） */
int64_t syscall64_dispatch(int number, int64_t arg1, int64_t arg2,
                            int64_t arg3, int64_t arg4, int64_t arg5,
                            int64_t arg6)
{
    /* 未初始化 = 内核自己还没准备好 = 这次调用没人处理 */
    g_syscall64_handled[syscall_cpu_slot()] = 0;
    if (!syscall_initialized) return -1;

    /* 看门狗按“连续多久没有系统调用/主动让出”判定未响应；每个 syscall
     * 都是一次明确的用户态进展，刷新心跳，避免长驻桌面被按总运行时长误杀。 */
    extern void user_process_heartbeat(void);
    user_process_heartbeat();

    /* seccomp 过滤器看到的是用户实际发出的系统调用号（翻译前），
     * 与 Linux seccomp_data.nr 语义一致；翻译只用于后续分发查表。 */
    int seccomp_nr = number;

    /* Linux x86_64 系统调用号翻译（兼容层）。
     * V0.54.6: 32/64 位 syscall 号统一之后，旧表仍指向统一前的 Hepu 号
     * （如 [1]=1 = FP_VERIFY），Linux 的 read/write/open 全部翻错，
     * 静态 glibc 与动态链接器都跑不起来。这里按 kernel/include/syscall.h
     * 的新编号重写。 */

    /* V0.33: Linux syscall 翻译 — **按进程**判定 ABI
     * 旧实现用的是全局开关 g_running_linux_elf（exec 时无条件置 1），
     * 于是连 Hepu 原生程序都被按 Linux 号表翻译：原生 read(2) 被当成
     * open(2)、原生 open(3) 被当成 close(4)……原生 ABI 被兼容层绑架。
     * 现在按当前进程的 env_type 判定 —— 原生进程走原生号表，
     * 只有 Linux 兼容进程才翻译（PHILOSOPHY.md 第四节：原生优先，兼容附加）。 */
    /* DESIGN.md 约束一第 1 步: 翻译表已收进 compat_gate, 内核不再直接碰它。
     * 目标形态是搬到用户态 compat 服务, 调用点保持不变。 */
    {
        extern int compat_gate_active(void);
        extern int compat_gate_translate_nr(int nr);
        if (compat_gate_active()) {
            int mapped = compat_gate_translate_nr(number);
            if (mapped) {
                number = mapped;
            } else {
                /* 关键：未映射的 Linux 号绝不能落到原生号表 —— 号空间不同，
                 * 例如 Linux statfs(137) 撞上原生 SYS_LNX64_CLONE3(137)，
                 * Xorg 的 statfs 被当成 clone3 调 fork 出一堆孤儿进程。
                 * 未支持就是 ENOSYS，这是兼容层唯一诚实的回答。 */
#ifdef HEPU_TRACE_LINUX_SYSCALL
                vga_puts("[UNMAPPED-LINUX-NR] ");
                print_syscall_number(number);
                vga_puts("\n");
#endif
                { static uint8_t unm_seen[512]; static int unm_n;
                  if (number >= 0 && number < 512 && !unm_seen[number] && unm_n < 40) {
                      unm_seen[number] = 1; unm_n++;
                      vga_puts("[UNMAPPED-LNX] "); print_syscall_number(number); vga_puts("\n");
                  } }
                g_syscall64_handled[syscall_cpu_slot()] = 1;
                return HEPU_ENOSYS;
            }
        }
    }

    /* V0.33: Linux syscall 跟踪（默认关）
     * 旧实现对每个 Linux 兼容进程的**每一次**系统调用都打一行，
     * 启动日志被冲得没法看。跟踪是调试手段，不是系统行为 —— 收进编译开关。
     * 打开：make HEPU_TRACE_LINUX_SYSCALL=1
     * V0.33：跟踪点挪到**翻译之后、所有提前返回之前** ——
     * 原来放在查表调用旁边，write/open/arch_prctl 这些走提前返回分支的
     * 系统调用一个都看不到，排查时「这个调用到底发生没有」根本查不出来。 */
#ifdef HEPU_TRACE_LINUX_SYSCALL
    {
        extern int compat_gate_active(void);
        if (compat_gate_active()) {
            vga_puts("[S");
            print_syscall_number(number);
            vga_puts(" a=");
            print_syscall_number(arg1);
            vga_puts(" b=");
            print_syscall_number(arg2);
            vga_puts("]\n");
        }
    }
#endif

    /* P0-4/P0-5: seccomp 强制点 —— strict 白名单或 cBPF 过滤器拒绝则直接返回。
     * 放在号段边界检查之前，保证过滤器对**用户实际发出的任何调用号**都可见；
     * 两种模式由 seccomp64_guard_current() 统一处理：
     *   ALLOW/LOG 放行；ERRNO 返回 -(data)；KILL_* 终止进程并返回 -EPERM。 */
    {
        uint64_t sargs[6] = {
            (uint64_t)arg1, (uint64_t)arg2, (uint64_t)arg3,
            (uint64_t)arg4, (uint64_t)arg5, (uint64_t)arg6
        };
        int64_t sret = 0;
        if (seccomp64_guard_current(seccomp_nr, 0, sargs, &sret)) {
            g_syscall64_handled[syscall_cpu_slot()] = 1;
            return sret;
        }
    }

    /* 边界检查 */
    if (number < 0 || number >= SYSCALL_MAX) {
        vga_puts("[SYSCALL64] Unknown syscall: ");
        print_syscall_number(number);
        vga_puts("\n");
        g_syscall64_handled[syscall_cpu_slot()] = 1;       /* 已判定为 ENOSYS —— 这是一次「处理过的调用」 */
        return -38;  /* -ENOSYS */
    }

    /* 检查函数指针是否存在 */
    if (!syscall_table[number]) {
        /* M1-04: 未知/未实现不能再假装成功。clone3 曾因 lenient 0 被 glibc
         * 当成“已建成线程”，在父线程栈上跑 start_thread 炸栈。现在统一
         * 返回 ENOSYS，让 glibc 走它自己的 fallback（老路径/探测降级）。
         * 只打一行去重日志，避免 glibc 启动期几十个探测把串口冲干净。 */
        static uint8_t seen[SYSCALL_MAX];
        if (number >= 0 && number < SYSCALL_MAX && !seen[number]) {
            seen[number] = 1;
            vga_puts("[SYSCALL64] ENOSYS: ");
            print_syscall_number(number);
            vga_puts("\n");
        }
        g_syscall64_handled[syscall_cpu_slot()] = 1;
        return -38;  /* -ENOSYS */
    }

    /* 查表调用 —— 这里命中表，返回值**就是** errno/结果，
     * 哪怕是 -1 也必须原样返回给用户态，不能被上层当成「未处理」。 */
    g_syscall64_handled[syscall_cpu_slot()] = 1;
    int dbg_on = (g_dbg_syscall_trace && g_dbg_syscall_budget > 0);
    if (dbg_on) {
        g_dbg_syscall_budget--;
        vga_puts("[TR] n="); print_syscall_number(number);
        vga_puts(" a="); print_syscall_number(arg1);
        vga_puts(" b="); print_syscall_number(arg2);
        vga_puts(" c="); print_syscall_number(arg3);
        vga_puts("\n");
    }
    int64_t ret = syscall_table[number](arg1, arg2, arg3, arg4, arg5, arg6);
    if (dbg_on) { vga_puts("[TR] ret="); print_syscall_number(ret); vga_puts("\n"); }
#ifdef HEPU_TRACE_LINUX_SYSCALL
    {
        extern int compat_gate_active(void);
        if (compat_gate_active()) {
            vga_puts(" ret=");
            print_syscall_number((uint64_t)ret);
            vga_puts("\n");
        }
    }
#endif
    return ret;
}
