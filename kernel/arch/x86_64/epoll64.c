/* ============================================================================
 * HepuOS 64 位 —— epoll / eventfd2 / pselect6 最小实现（v1，仅 LT）
 * 头文件与限制说明见 epoll64.h。
 * ========================================================================== */
#include "epoll64.h"
#include "spinlock.h"
#include "fs_sys.h"

/* ---- 负 errno（与 syscall64_full.c 本地码表一致；本模块不另立一套） ---- */
#define HEPU_EPERM   (-1)
#define HEPU_EBADF   (-9)
#define HEPU_EAGAIN  (-11)
#define HEPU_ENOMEM  (-12)
#define HEPU_EFAULT  (-14)
#define HEPU_EEXIST  (-17)
#define HEPU_EINVAL  (-22)
#define HEPU_EMFILE  (-24)
#define HEPU_ENOSYS  (-38)

/* ---- 来自 syscall 层 / 其它子系统的外部接口 ---- */
extern int fs_fd_alloc(const char *kpath, int mode);
extern int fs_fd_release(int fd);
extern int fs_fd_snapshot(int fd, fs_fd_info_t *out);
extern int copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int keyboard64_haschar(void);
extern uint64_t pit64_get_ticks(void);
extern void process64_yield(void);
/* 管道当前可读字节数（syscall64_full.c 提供，锁内取 head/tail）。 */
extern int syscall_pipe_bytes(int pipe_buf);
extern void net64_poll(void);

/* 等待一拍：普通进程让出调度；若当前是 boot/idle 上下文（pid 0 不进 ready
 * 队列），调用 process64_yield 会一去不回，改为 sti;hlt;cli 等下一个 tick。 */
static void net_wait_sched(void)
{
    extern int process64_current_is_idle(void);
    extern int uthread_remote_active_self(void);
    /* AP 远程线程独占 runner（CR3 属于 owner），不能进程级 yield；
     * 等待循环顶部的取消安全点会在每次 tick 醒来后检查 owner 退出。 */
    if (process64_current_is_idle() || uthread_remote_active_self()) {
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    } else {
        __asm__ volatile("sti" ::: "memory");
        process64_yield();
    }
}

#define MAX_EPOLL_SETS    32
#define MAX_EVENTS_PER    128
#define MAX_EVENTFDS      32
#define EPOLL_WAIT_BATCH  32

typedef struct {
    int            used;
    int            pid;        /* 所属进程：fd 号只在进程内唯一，全局表必须带 pid */
    int            tgt_fd;
    uint32_t       events;
    int            armed;      /* EPOLLONESHOT：交付一次后置 0，EPOLL_CTL_MOD 重新 arm */
    uint64_t       data;
} epoll_entry_t;

typedef struct {
    int            used;
    int            pid;        /* 所属进程（见 epoll_entry_t.pid 说明） */
    int            epfd;
    epoll_entry_t  ent[MAX_EVENTS_PER];
} epoll_set_t;

typedef struct {
    int            used;
    int            pid;
    int            fd;
    int            semaphore;  /* EFD_SEMAPHORE：read 每次取 1 并递减 */
    uint64_t       count;
} eventfd_t;

static epoll_set_t g_epolls[MAX_EPOLL_SETS];
static eventfd_t   g_eventfds[MAX_EVENTFDS];
static spinlock_t  g_epoll_lock;

/* -------------------------------------------------------------------------- */
/* 内部查找                                                                     */
/* -------------------------------------------------------------------------- */

extern int user_process_get_current_pid(void);

/* 按 (pid, fd) 查找。fd 号是进程内编号：Xorg 曾占着 epoll fd=3，fork+exec 后
 * 子进程（dash）新开 libc.so.6 也拿到 fd=3，只按 fd 查会把普通文件误判成
 * epoll fd，read 直接返回 EINVAL。 */
static epoll_set_t *find_epoll(int epfd)
{
    int pid = user_process_get_current_pid();
    for (int i = 0; i < MAX_EPOLL_SETS; i++) {
        if (g_epolls[i].used && g_epolls[i].pid == pid && g_epolls[i].epfd == epfd)
            return &g_epolls[i];
    }
    return 0;
}

static eventfd_t *find_eventfd(int fd)
{
    int pid = user_process_get_current_pid();
    for (int i = 0; i < MAX_EVENTFDS; i++) {
        if (g_eventfds[i].used && g_eventfds[i].pid == pid && g_eventfds[i].fd == fd)
            return &g_eventfds[i];
    }
    return 0;
}

int epoll64_fd_kind(int fd)
{
    if (find_epoll(fd))   return EPOLL_FD_KIND_EPOLL;
    if (find_eventfd(fd)) return EPOLL_FD_KIND_EVENTFD;
    return EPOLL_FD_KIND_NORMAL;
}

/* -------------------------------------------------------------------------- */
/* 就绪判定（LT）。返回就绪事件掩码；0 = 暂不可读。                              */
/* -------------------------------------------------------------------------- */
static uint32_t fd_readable_events(int tgt_fd)
{
    /* socket64: listen 有连接 / connected 有数据或挂断 */
    {
        extern int socket64_is_socket(int fd);
        extern int socket64_poll_events(int fd);
        if (socket64_is_socket(tgt_fd)) {
            int sev = socket64_poll_events(tgt_fd);
            uint32_t r = 0;
            if (sev & 1) r |= EPOLLIN;
            if (sev & 4) r |= EPOLLOUT;
            if (sev & 8) r |= 0x0008u;          /* POLLERR */
            if (sev & 16) { r |= EPOLLIN; r |= 0x0010u; }
            return r;
        }
    }

    /* eventfd：计数 > 0 即可读。 */
    eventfd_t *ev = find_eventfd(tgt_fd);
    if (ev) return ev->count > 0 ? EPOLLIN : 0;

    /* epoll fd 自身不参与就绪判定。 */
    if (find_epoll(tgt_fd)) return 0;

    /* stdin：键盘缓冲非空。 */
    if (tgt_fd == 0) return keyboard64_haschar() ? EPOLLIN : 0;

    fs_fd_info_t fi;
    if (fs_fd_snapshot(tgt_fd, &fi) != 0) return 0;

    if (fi.is_pipe) {
        return syscall_pipe_bytes(fi.pipe_buf) > 0 ? EPOLLIN : 0;
    }
    /* M2-04b: tty 原始扫描码（SDL fbcon 的键盘通道）。 */
    {
        const char *p = fi.path;
        int is_tty = (p[0]=='/' && p[1]=='d' && p[2]=='e' && p[3]=='v' && p[4]=='/' &&
                      p[5]=='t' && p[6]=='t' && p[7]=='y' &&
                      (p[8] == 0 || (p[8] == '0' && p[9] == 0)));
        if (is_tty) {
            extern int keyboard64_raw_pending(void);
            /* 不在这里碰硬件：select 可能被高频调用，而 8042 轮询要拿键盘锁，
             * 和中断/桌面主循环抢锁会把启动路径拖死（实测 shell 起不来）。
             * 硬件字节由 pit tick 的后台泵统一收进 raw 环。 */
            return keyboard64_raw_pending() > 0 ? EPOLLIN : 0;
        }
    }
    /* M2-04b: /dev/input/* —— 有完整事件/包才算可读，否则 select 永远就绪、
     * 程序会在空 read 上空转。 */
    {
        extern int inputdev64_open_id(const char *path);
        extern int inputdev64_is_mice(const char *path);
        extern int inputdev64_pending(int id, int mice);
        int iid = inputdev64_open_id(fi.path);
        if (iid >= 0)
            return inputdev64_pending(iid, inputdev64_is_mice(fi.path)) ? EPOLLIN : 0;
    }
    /* 普通文件：v1 恒视为可读（Linux 常规文件 read 不阻塞，EOF 仍返回 0）。 */
    return EPOLLIN;
}

/* -------------------------------------------------------------------------- */
/* epoll_create                                                                 */
/* -------------------------------------------------------------------------- */
int64_t epoll64_create(int flags)
{
    (void)flags;  /* EPOLL_CLOEXEC v1 不支持，忽略 */

    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
    epoll_set_t *set = 0;
    for (int i = 0; i < MAX_EPOLL_SETS; i++) {
        if (!g_epolls[i].used) { set = &g_epolls[i]; break; }
    }
    if (!set) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EMFILE; }

    int fd = fs_fd_alloc("/epoll/set", 2);
    if (fd < 0) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EMFILE; }

    set->used  = 1;
    set->pid   = user_process_get_current_pid();
    set->epfd  = fd;
    for (int i = 0; i < MAX_EVENTS_PER; i++) { set->ent[i].used = 0; set->ent[i].armed = 0; }
    spinlock_unlock_irqrestore(&g_epoll_lock, f);
    return fd;
}

/* -------------------------------------------------------------------------- */
/* epoll_ctl                                                                    */
/* -------------------------------------------------------------------------- */
/* i386 兼容：i386 的 struct epoll_event 是 12 字节（events u32 + data u64 紧排），
 * x86_64 是 16 字节（中间 4 字节填充）。wide=0 时按 12 字节读用户结构再展开。 */
static int epoll64_ctl_mode(int epfd, int op, int fd, uint64_t user_event, int wide);

int64_t epoll64_ctl32(int epfd, int op, int fd, uint64_t user_event)
{
    return epoll64_ctl_mode(epfd, op, fd, user_event, 0);
}

int64_t epoll64_ctl(int epfd, int op, int fd, const void *user_event)
{
    return epoll64_ctl_mode(epfd, op, fd, (uint64_t)(uintptr_t)user_event, 1);
}

static int epoll64_ctl_mode(int epfd, int op, int fd, uint64_t user_event, int wide)
{
    epoll_set_t *set = find_epoll(epfd);
    if (!set) return HEPU_EBADF;

    /* 不允许把 epoll fd 自己注册进另一个 epoll（v1 不处理环）。 */
    if (find_epoll(fd)) return HEPU_EINVAL;

    /* 目标 fd 必须在当前 fd 表内存在；socket64 fd 走独立号段(256..1023)，
     * 不在 fs fd 表里，必须单独放行，否则 Xorg epoll_ctl(listen_fd) 得到
     * EBADF，监听 socket 永远注册不上、accept 永不触发。 */
    {
        extern int socket64_is_socket(int fd);
        if (!socket64_is_socket(fd)) {
            fs_fd_info_t fi;
            if (fs_fd_snapshot(fd, &fi) != 0) return HEPU_EBADF;
        }
    }

    if (op == EPOLL_CTL_DEL) {
        uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
        for (int i = 0; i < MAX_EVENTS_PER; i++) {
            if (set->ent[i].used && set->ent[i].tgt_fd == fd) {
                set->ent[i].used = 0;
                break;
            }
        }
        spinlock_unlock_irqrestore(&g_epoll_lock, f);
        return 0;
    }

    /* ADD / MOD 需要读用户态 epoll_event。 */
    hepu_epoll_event_t ev;
    if (!user_event) return HEPU_EFAULT;
    if (wide) {
        if (copy_from_user(&ev, (const void *)user_event, sizeof(ev)) != 0) return HEPU_EFAULT;
    } else {
        uint32_t raw[3];   /* events, data_lo, data_hi */
        if (copy_from_user(raw, (const void *)user_event, sizeof(raw)) != 0) return HEPU_EFAULT;
        ev.events = raw[0];
        ev.data = ((uint64_t)raw[2] << 32) | (uint64_t)raw[1];
    }

    /* EPOLLET：按 LT 语义放行（事件只会多醒不会漏醒），不拒绝 Xorg 客户端注册。 */

    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);

    int slot = -1;
    for (int i = 0; i < MAX_EVENTS_PER; i++) {
        if (set->ent[i].used && set->ent[i].tgt_fd == fd) { slot = i; break; }
    }

    if (op == EPOLL_CTL_ADD) {
        if (slot >= 0) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EEXIST; }
        for (int i = 0; i < MAX_EVENTS_PER; i++) {
            if (!set->ent[i].used) { slot = i; break; }
        }
        if (slot < 0) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_ENOMEM; }
    } else if (op == EPOLL_CTL_MOD) {
        if (slot < 0) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EBADF; }
    } else {
        spinlock_unlock_irqrestore(&g_epoll_lock, f);
        return HEPU_EINVAL;
    }

    set->ent[slot].used    = 1;
    set->ent[slot].tgt_fd  = fd;
    set->ent[slot].events  = ev.events;
    set->ent[slot].armed   = 1;
    set->ent[slot].data    = ev.data;
    spinlock_unlock_irqrestore(&g_epoll_lock, f);
    return 0;
}

/* -------------------------------------------------------------------------- */
/* epoll_wait                                                                   */
/* -------------------------------------------------------------------------- */
static int epoll64_wait_mode(int epfd, uint64_t user_events, int maxevents, int timeout_ms, int wide);

int64_t epoll64_wait32(int epfd, uint64_t user_events, int maxevents, int timeout_ms)
{
    return epoll64_wait_mode(epfd, user_events, maxevents, timeout_ms, 0);
}

int64_t epoll64_wait(int epfd, void *user_events, int maxevents, int timeout_ms)
{
    return epoll64_wait_mode(epfd, (uint64_t)(uintptr_t)user_events, maxevents, timeout_ms, 1);
}

static int epoll64_wait_mode(int epfd, uint64_t user_events, int maxevents, int timeout_ms, int wide)
{
    epoll_set_t *set = find_epoll(epfd);
    if (!set) return HEPU_EBADF;
    if (maxevents <= 0 || !user_events) return HEPU_EINVAL;

    int infinite = (timeout_ms < 0);
    uint64_t deadline = 0;
    if (!infinite) deadline = pit64_get_ticks() + (uint64_t)timeout_ms;
    /* OPEN-C2-06 止血：epoll_wait 调用方固定本地轮转，避免远程假唤醒
     * （假 -EINTR）把 Xorg 事件线程带进错误分支。 */
    { extern void uthread_mark_epoll_user(void); uthread_mark_epoll_user(); }

    /* syscall 入口经 FMASK 屏蔽了 IF（进入时 RFLAGS.IF=0），此时 APIC/PIT
     * 定时器中断送不进来，pit64_get_ticks() 冻结、超时永远到不了。本等待
     * 循环在锁外轮询 + 让出，重新开中断让 tick 推进；所有跨子系统取数都在
     * irqsave 锁内完成，锁释放后才允许中断抢占。返回用户态时 RFLAGS 由
     * syscall 返回帧恢复，无需在此 cli。 */
    __asm__ volatile("sti");

    /* 内核栈只有 8KiB：按 32 条一批扫描，避免按 MAX_EVENTS_PER 开栈上大数组。 */
    hepu_epoll_event_t local[EPOLL_WAIT_BATCH];
    int local_fd[EPOLL_WAIT_BATCH];
    int local_oneshot[EPOLL_WAIT_BATCH];
    uint32_t raw[EPOLL_WAIT_BATCH * 3];

    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        /* 网卡 RX 环由本内核主动泵 net64_poll() 进协议栈；Steam 等
         * 多线程程序走 epoll_wait 等网络数据时必须在这里收包。 */
        { extern void net64_poll(void); net64_poll(); }
        int cap = maxevents < EPOLL_WAIT_BATCH ? maxevents : EPOLL_WAIT_BATCH;
        int nready = 0;
        for (int base = 0; base < MAX_EVENTS_PER && nready < cap; base += EPOLL_WAIT_BATCH) {
            /* 锁内取一批条目快照，就绪判定在锁外做（避免跨子系统持锁）。 */
            epoll_entry_t snap[EPOLL_WAIT_BATCH];
            int nent = 0;
            uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
            for (int i = 0; i < EPOLL_WAIT_BATCH && base + i < MAX_EVENTS_PER; i++) {
                if (set->ent[base + i].used && set->ent[base + i].armed)
                    snap[nent++] = set->ent[base + i];
            }
            spinlock_unlock_irqrestore(&g_epoll_lock, f);
            for (int i = 0; i < nent && nready < cap; i++) {
                uint32_t rev = fd_readable_events(snap[i].tgt_fd);
                rev &= (uint32_t)snap[i].events | 0x0008u | 0x0010u;
                if (rev) {
                    local[nready].events = rev;
                    local[nready].data   = snap[i].data;
                    local_fd[nready] = snap[i].tgt_fd;
                    local_oneshot[nready] = (snap[i].events & 0x40000000u) != 0;
                    nready++;
                }
            }
        }
        if (nready > 0) {
            if (wide) {
                if (copy_to_user((void *)user_events, local,
                                 (size_t)nready * sizeof(hepu_epoll_event_t)) != 0)
                    return HEPU_EFAULT;
            } else {
                for (int i = 0; i < nready; i++) {
                    raw[i * 3 + 0] = local[i].events;
                    raw[i * 3 + 1] = (uint32_t)(local[i].data & 0xFFFFFFFFu);
                    raw[i * 3 + 2] = (uint32_t)(local[i].data >> 32);
                }
                if (copy_to_user((void *)user_events, raw,
                                 (size_t)nready * 12) != 0)
                    return HEPU_EFAULT;
            }
            for (int di = 0; di < nready; di++) if (local_oneshot[di]) {
                uint64_t lf = spinlock_lock_irqsave(&g_epoll_lock);
                for (int ei = 0; ei < MAX_EVENTS_PER; ei++)
                    if (set->ent[ei].used && set->ent[ei].tgt_fd == local_fd[di]) set->ent[ei].armed = 0;
                spinlock_unlock_irqrestore(&g_epoll_lock, lf);
            }
            return nready;
        }

        if (timeout_ms == 0) return 0;
        if (!infinite && pit64_get_ticks() >= deadline) return 0;

        /* 多线程进程：内核忙等时用户态 tick 进不来，兄弟线程会被饿死。
         * 直接返回用户态（0 事件 = 虚假唤醒），由 Xorg/steamcmd 等调用方重试。
         * 不能在这里调 process64_yield：BSP 上的用户进程（含 hepu_exec 的
         * 32 位程序）跑在 idle 上下文，idle 不在 ready queue，yield 后
         * CPU0 会被内核线程永久占走，再也回不到本 syscall。 */
        { extern int uthread_remote_active_self(void);
          if (uthread_remote_active_self()) {
              /* 远程 AP 线程不能原地 sti;hlt 独占 AP：同 owner 的主线程
               * 若在另一核等它让出，会把 Xorg 主事件循环饿死。这里保存
               * syscall 返回现场、以 0 事件的虚假唤醒让回 runner/AP。 */
              extern uint64_t syscall64_pcpu_kernel_rsp(void);
              extern int uthread_remote_yield_ready64(uint64_t *, uint64_t);
              uint64_t *frame = (uint64_t *)(uintptr_t)syscall64_pcpu_kernel_rsp();
              /* 远端线程首次进入 epoll_wait（尚未被 no_remote 拦下时）
               * 让出时返回 0 事件（超时语义），不能返回 -EINTR：Xorg
               * 输入线程在 -EINTR 分支会走到空指针（OPEN-C2-06 diag7
               * rip=0x64BF4D02 CR2=0x1A0）；下一次 offer 已因 no_remote
               * 被跳过，随后在本地轮转继续。 */
              if (uthread_remote_yield_ready64(frame, 0)) return 0;
              net_wait_sched(); continue;
          } }
        /* OPEN-C2-06: 本地轮转的非主 uthread 共享 owner 的 process64 栈，
         * 不能走 net_wait_sched -> process64_yield（会把 TSS.RSP0 改回
         * process64 栈并破坏进程调度上下文）。直接返回用户态虚假唤醒，
         * 交由用户态定时 tick 轮转到兄弟线程。 */
        { extern int uthread_local_current_nonmain(void);
          if (uthread_local_current_nonmain()) {
              extern uint64_t syscall64_pcpu_kernel_rsp(void);
              extern int uthread_pause_current64(uint64_t *f, uint64_t ms, uint64_t *out_rax);
              uint64_t *frame = (uint64_t *)(uintptr_t)syscall64_pcpu_kernel_rsp();
              uint64_t out_rax = 0;
              /* 睡 1ms 让出给同 owner 主线程；到期后返回 0 事件唤醒重试扫描。 */
              if (uthread_pause_current64(frame, 1, &out_rax)) return (int64_t)out_rax;
              __asm__ volatile("sti; hlt; cli" ::: "memory");
              continue;
          } }
        { extern int uthread_has_siblings(void);
          if (uthread_has_siblings()) { net_wait_sched(); return 0; } }
        /* 单线程等待：让出/等一拍；net_wait_sched 已区分 idle 上下文。 */
        net_wait_sched();
    }
}

/* -------------------------------------------------------------------------- */
/* eventfd2                                                                     */
/* -------------------------------------------------------------------------- */
int64_t eventfd64_create(int initval, int flags)
{
    int sem = (flags & EFD_SEMAPHORE) ? 1 : 0;

    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
    eventfd_t *ev = 0;
    for (int i = 0; i < MAX_EVENTFDS; i++) {
        if (!g_eventfds[i].used) { ev = &g_eventfds[i]; break; }
    }
    if (!ev) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EMFILE; }

    int fd = fs_fd_alloc("/eventfd", 2);
    if (fd < 0) { spinlock_unlock_irqrestore(&g_epoll_lock, f); return HEPU_EMFILE; }

    ev->used  = 1;
    ev->pid   = user_process_get_current_pid();
    ev->fd    = fd;
    ev->semaphore = sem;
    ev->count = (uint64_t)initval;
    spinlock_unlock_irqrestore(&g_epoll_lock, f);
    return fd;
}

int64_t eventfd64_read(int fd, char *ubuf, int count)
{
    eventfd_t *ev = find_eventfd(fd);
    if (!ev) return HEPU_EBADF;
    if (count < 8) return HEPU_EINVAL;

    uint64_t val;
    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
    if (ev->count == 0) {
        spinlock_unlock_irqrestore(&g_epoll_lock, f);
        return HEPU_EAGAIN;  /* v1 不阻塞读空 eventfd */
    }
    if (ev->semaphore) {
        val = 1;             /* EFD_SEMAPHORE：每次读返回 1 并递减计数 */
        ev->count -= 1;
    } else {
        val = ev->count;
        ev->count = 0;       /* Linux 非信号量语义：取走并清零 */
    }
    spinlock_unlock_irqrestore(&g_epoll_lock, f);

    if (copy_to_user(ubuf, &val, 8) != 0) return HEPU_EFAULT;
    return 8;
}

int64_t eventfd64_write(int fd, const char *ubuf, int count)
{
    eventfd_t *ev = find_eventfd(fd);
    if (!ev) return HEPU_EBADF;
    if (count < 8) return HEPU_EINVAL;

    uint64_t val;
    if (copy_from_user(&val, ubuf, 8) != 0) return HEPU_EFAULT;

    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);
    /* 饱和到 UINT64_MAX，避免回绕。 */
    if (ev->count > UINT64_MAX - val) ev->count = UINT64_MAX;
    else ev->count += val;
    spinlock_unlock_irqrestore(&g_epoll_lock, f);
    return 8;
}

/* -------------------------------------------------------------------------- */
/* close 回收                                                                    */
/* -------------------------------------------------------------------------- */
void epoll64_on_close(int fd)
{
    uint64_t f = spinlock_lock_irqsave(&g_epoll_lock);

    eventfd_t *ev = find_eventfd(fd);
    if (ev) { ev->used = 0; ev->count = 0; }

    epoll_set_t *set = find_epoll(fd);
    if (set) {
        set->used = 0;
        for (int i = 0; i < MAX_EVENTS_PER; i++) { set->ent[i].used = 0; set->ent[i].armed = 0; }
    }

    /* 从其它 epoll 集合里摘掉对该 fd 的引用（只动当前进程自己的集合）。 */
    int cur_pid = user_process_get_current_pid();
    for (int i = 0; i < MAX_EPOLL_SETS; i++) {
        if (!g_epolls[i].used || g_epolls[i].pid != cur_pid) continue;
        for (int j = 0; j < MAX_EVENTS_PER; j++) {
            if (g_epolls[i].ent[j].used && g_epolls[i].ent[j].tgt_fd == fd)
                g_epolls[i].ent[j].used = 0;
        }
    }
    spinlock_unlock_irqrestore(&g_epoll_lock, f);
}


/* -------------------------------------------------------------------------- */
/* poll(2) 实现（Xorg WaitForSomething 使用 poll 统一等 socket/evdev/pipe）      */
/* -------------------------------------------------------------------------- */
typedef struct {
    int32_t fd;
    int16_t events;
    int16_t revents;
} hepu_pollfd_t;

int64_t poll64_impl(uint64_t fds_ptr, int nfds, int timeout_ms)
{
    extern void net64_poll(void);
    if (nfds < 0) return HEPU_EINVAL;
    if (nfds == 0) {
        if (timeout_ms == 0) return 0;
        __asm__ volatile("sti");
        uint64_t dl = pit64_get_ticks() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms);
        for (;;) {
            { extern void uthread_remote_cancel_point(void);
              uthread_remote_cancel_point(); }
            if (timeout_ms > 0 && pit64_get_ticks() >= dl) return 0;
            if (timeout_ms < 0) { /* infinite: 至少让一次 */ }
            net_wait_sched();
            if (timeout_ms < 0) return 0; /* nfds==0 无限等待无意义, 直接返回 */
        }
    }
    if (nfds > 64) return HEPU_EINVAL;   /* v1 上限，Xorg 典型 < 16 */

    hepu_pollfd_t local[64];
    if (copy_from_user(local, (const void *)fds_ptr,
                       (size_t)nfds * sizeof(hepu_pollfd_t)) != 0)
        return HEPU_EFAULT;

    int infinite = (timeout_ms < 0);
    uint64_t deadline = pit64_get_ticks();
    if (!infinite) deadline += (uint64_t)timeout_ms;

    __asm__ volatile("sti");

    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        /* 网卡收包在本内核里靠泵 net64_poll() 进协议栈（e1000/rtl8139 环），
         * poll 等 DNS/HTTP 响应时必须主动收包，否则永远看不到 POLLIN。 */
        for (int pi = 0; pi < 8; pi++) net64_poll();
        int nready = 0;
        for (int i = 0; i < nfds; i++) {
            int fd = local[i].fd;
            int16_t want = local[i].events;
            int16_t rev = 0;
            if (fd >= 0) {
                int sev = 0;
                extern int socket64_is_socket(int fd);
                extern int socket64_poll_events(int fd);
                if (socket64_is_socket(fd)) sev = socket64_poll_events(fd);
                if (sev) {
                    if ((sev & 1) && (want & 0x001)) rev |= 0x001;
                    if ((sev & 4) && (want & 0x004)) rev |= 0x004;
                    if (sev & 8) rev |= 0x008;
                    if (sev & 16) rev |= 0x010;
                } else {
                    uint32_t e = fd_readable_events(fd);
                    if ((e & EPOLLIN) && (want & 0x001)) rev |= 0x001;
                    if ((e & EPOLLIN) && (want & 0x004)) rev |= 0x004; /* 非 socket 写侧视为就绪 */
                    if (e & 0x10) rev |= 0x010;
                }
                if (rev & 0x001) rev |= 0x001;
            }
            local[i].revents = rev;
            if (rev) nready++;
        }
        if (nready > 0) {
            if (copy_to_user((void *)fds_ptr, local,
                             (size_t)nfds * sizeof(hepu_pollfd_t)) != 0)
                return HEPU_EFAULT;
            return nready;
        }
        if (timeout_ms == 0) return 0;
        if (!infinite && pit64_get_ticks() >= deadline) return 0;
        net_wait_sched();
    }
}

/* -------------------------------------------------------------------------- */
/* pselect6 最小实现                                                            */
/* -------------------------------------------------------------------------- */
/* glibc 的 fd_set 是 1024 位 / 128 字节。旧实现只拷 8 字节并截到 16 个 fd，
 * dpid 的 socket fd 在 256..1023 段时 select 永远看不到；且旧实现丢弃 writefds，
 * FLTK 的 IOWrite watch（Dillo 的 dpi 请求发送）永远不会触发。 */
#define PSELECT_MAX_FDS 1024
#define PSELECT_FDSET_BYTES (PSELECT_MAX_FDS / 8)
#define PSELECT_FDSET_WORDS (PSELECT_FDSET_BYTES / 8)
static int64_t pselect_loop(int nfds, uint64_t readfds, uint64_t writefds,
                            uint64_t exceptfds, int has_timeout, int64_t ms)
{
    if (nfds < 0) return HEPU_EINVAL;
    if (nfds > PSELECT_MAX_FDS) nfds = PSELECT_MAX_FDS;
    if (!readfds && !writefds && !exceptfds) return HEPU_EINVAL;

    uint64_t in_r[PSELECT_FDSET_WORDS], in_w[PSELECT_FDSET_WORDS];
    for (int i = 0; i < PSELECT_FDSET_WORDS; i++) { in_r[i] = 0; in_w[i] = 0; }
    if (readfds && copy_from_user(in_r, (const void *)readfds, PSELECT_FDSET_BYTES) != 0)
        return HEPU_EFAULT;
    if (writefds && copy_from_user(in_w, (const void *)writefds, PSELECT_FDSET_BYTES) != 0)
        return HEPU_EFAULT;

    uint64_t deadline = pit64_get_ticks();
    if (has_timeout) {
        if (ms < 0) ms = 0;
        deadline += (uint64_t)ms;
    }

    /* syscall 入口 IF=0，定时等待前重新开中断让 tick 推进。 */
    __asm__ volatile("sti");

    for (;;) {
        { extern void uthread_remote_cancel_point(void);
          uthread_remote_cancel_point(); }
        for (int pi = 0; pi < 8; pi++) net64_poll();
        uint64_t out_r[PSELECT_FDSET_WORDS], out_w[PSELECT_FDSET_WORDS];
        for (int i = 0; i < PSELECT_FDSET_WORDS; i++) { out_r[i] = 0; out_w[i] = 0; }
        int nready = 0;
        for (int fd = 0; fd < nfds; fd++) {
            int wi = fd >> 6, wb = fd & 63;
            int want_r = readfds && ((in_r[wi] >> wb) & 1ULL);
            int want_w = writefds && ((in_w[wi] >> wb) & 1ULL);
            if (!want_r && !want_w) continue;
            int rdy = 0;
            int sev = 0;
            extern int socket64_is_socket(int);
            extern int socket64_poll_events(int);
            if (socket64_is_socket(fd)) sev = socket64_poll_events(fd);
            if (want_r) {
                if (sev ? (sev & (1 | 8 | 16)) != 0 : (fd_readable_events(fd) != 0))
                    { out_r[wi] |= (1ULL << wb); rdy = 1; }
            }
            if (want_w) {
                int wok;
                if (sev || socket64_is_socket(fd)) wok = (sev & (4 | 8)) != 0;
                else {
                    fs_fd_info_t fi;
                    wok = (fs_fd_snapshot(fd, &fi) == 0);
                }
                if (wok) { out_w[wi] |= (1ULL << wb); rdy = 1; }
            }
            if (rdy) nready++;
        }

        if (nready > 0) {
            if (readfds && copy_to_user((void *)readfds, out_r, PSELECT_FDSET_BYTES) != 0)
                return HEPU_EFAULT;
            if (writefds && copy_to_user((void *)writefds, out_w, PSELECT_FDSET_BYTES) != 0)
                return HEPU_EFAULT;
            if (exceptfds) {
                uint64_t z[PSELECT_FDSET_WORDS];
                for (int i = 0; i < PSELECT_FDSET_WORDS; i++) z[i] = 0;
                copy_to_user((void *)exceptfds, z, PSELECT_FDSET_BYTES);
            }
            return nready;
        }

        if (has_timeout && pit64_get_ticks() >= deadline) {
            if (readfds) copy_to_user((void *)readfds, out_r, PSELECT_FDSET_BYTES);
            if (writefds) copy_to_user((void *)writefds, out_w, PSELECT_FDSET_BYTES);
            if (exceptfds) {
                uint64_t z[PSELECT_FDSET_WORDS];
                for (int i = 0; i < PSELECT_FDSET_WORDS; i++) z[i] = 0;
                copy_to_user((void *)exceptfds, z, PSELECT_FDSET_BYTES);
            }
            return 0;
        }
        net_wait_sched();
    }
}
static int64_t pselect_core(int nfds, uint64_t readfds, uint64_t writefds,
                            uint64_t exceptfds, uint64_t timeout, uint64_t sigmask,
                            int timeval_mode, int tv32)
{
    (void)sigmask;  /* v1 忽略 */

    int has_timeout = 0;
    int64_t ms = 0;
    if (timeout) {
        int64_t tv_sec = 0;
        int64_t tv_sub = 0;
        has_timeout = 1;
        if (tv32) {
            /* i386 select 的 timeval 是 4+4 字节，不能按 8+8 读。 */
            uint32_t t32[2] = {0, 0};
            if (copy_from_user(t32, (const void *)timeout, 8) != 0) return HEPU_EFAULT;
            tv_sec = (int32_t)t32[0];
            tv_sub = (int32_t)t32[1];
        } else {
            if (copy_from_user(&tv_sec, (const void *)timeout, 8) != 0) return HEPU_EFAULT;
            if (copy_from_user(&tv_sub, (const void *)((const char *)timeout + 8), 8) != 0)
                return HEPU_EFAULT;
        }
        /* 饱和到 ~24 天：FLTK 用 1e20 秒表示无限等待，直接乘 1000 会
         * 溢出成负数，随后被 pselect_loop 当作“立即超时”，导致忙等。 */
        if (tv_sec < 0) tv_sec = 0;
        if (tv_sub < 0) tv_sub = 0;
        if (tv_sec > 2147483) {
            ms = 0x7fffffffLL;
        } else if (timeval_mode) {
            ms = tv_sec * 1000 + tv_sub / 1000;
        } else {
            ms = tv_sec * 1000 + tv_sub / 1000000;
        }
        if (ms > 0x7fffffffLL) ms = 0x7fffffffLL;
    }
    return pselect_loop(nfds, readfds, writefds, exceptfds, has_timeout, ms);
}

/* i386 308 pselect6：32 位 timespec（4+4 字节）。glibc 2.35 的 select() 走这条。 */
int64_t pselect6_32_impl(int nfds, uint64_t readfds, uint64_t writefds,
                         uint64_t exceptfds, uint64_t ts)
{
    int has_timeout = 0;
    int64_t ms = 0;
    if (ts) {
        uint32_t t32[2] = {0, 0};
        if (copy_from_user(t32, (const void *)ts, 8) != 0) return HEPU_EFAULT;
        int64_t s = (int32_t)t32[0];
        int64_t n = (int32_t)t32[1];
        if (n < 0) n = 0;
        ms = s * 1000 + n / 1000000;
        has_timeout = 1;
    }
    return pselect_loop(nfds, readfds, writefds, exceptfds, has_timeout, ms);
}

/* i386 413 pselect6_time64：glibc 2.35 的 select() 实际走这条（32 位 time64
 * ABI，timespec 是 64+64 位）。SDL 1.2 fbcon 的事件泵就是这里返回 0 的。 */
int64_t pselect64_time64_impl(int nfds, uint64_t readfds, uint64_t writefds,
                              uint64_t exceptfds, uint64_t ts)
{
    int has_timeout = 0;
    int64_t ms = 0;
    if (ts) {
        int64_t s = 0, n = 0;
        if (copy_from_user(&s, (const void *)ts, 8) != 0) return HEPU_EFAULT;
        if (copy_from_user(&n, (const void *)((const char *)ts + 8), 8) != 0)
            return HEPU_EFAULT;
        if (n < 0) n = 0;
        ms = s * 1000 + n / 1000000;
        has_timeout = 1;
    }
    return pselect_loop(nfds, readfds, writefds, exceptfds, has_timeout, ms);
}

int64_t pselect64_impl(int nfds, uint64_t readfds, uint64_t writefds,
                       uint64_t exceptfds, uint64_t timeout, uint64_t sigmask)
{
    return pselect_core(nfds, readfds, writefds, exceptfds, timeout, sigmask, 0, 0);
}

/* i386 old_select(82)：nfds/fdset 指针/timeval 都在一个 32 位结构里，
 * timeval 也是 32 位。SDL 1.2 fbcon 的整个事件泵靠这条。 */
int64_t select64_compat32(int nfds, uint32_t readfds, uint32_t writefds,
                          uint32_t exceptfds, uint32_t timeout)
{
    return pselect_core(nfds, readfds, writefds, exceptfds, timeout, 0, 1, 1);
}

/* select(2)：timeout 是 timeval，不是 pselect 的 timespec。 */
int64_t select64_impl(int nfds, uint64_t readfds, uint64_t writefds,
                      uint64_t exceptfds, uint64_t timeout)
{
    return pselect_core(nfds, readfds, writefds, exceptfds, timeout, 0, 1, 0);
}
