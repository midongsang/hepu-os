/* M1-06: i386 int 0x80 的 C 侧分发。
 *
 * 只做「i386 Linux 号 → Hepu 原生号」的显式映射，然后复用统一的
 * syscall64_dispatch。这里不碰兼容层的 compat_gate：那条路径按
 * ENV_LINUX_COMPAT 翻译 x86_64 Linux 号，和 i386 号表不是一套。
 */
#include <stdint.h>
#include <stddef.h>
#include "syscall.h"

/* 与 user_switch.S 的 int80_entry 栈布局严格对应：
 *   S+0 rbp, +8 rdi, +16 rsi, +24 rdx, +32 rcx, +40 rbx, +48 rax
 *   S+56 原始 compat 帧：eip, cs, eflags, esp, ss（各 4 字节） */
typedef struct {
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
    /* 长模式下 compat 中断帧仍是 5 个 8 字节槽，低 32 位有效 */
    uint64_t eip;
    uint64_t cs;
    uint64_t eflags;
    uint64_t esp;
    uint64_t ss;
} int80_frame_t;

extern int64_t syscall64_dispatch(int number, int64_t arg1, int64_t arg2,
                                  int64_t arg3, int64_t arg4, int64_t arg5,
                                  int64_t arg6);
extern void vga_puts(const char *s);
extern void vga_printf(const char *fmt, ...);
extern void vga_put_hex(uint64_t v);
extern int copy_user_path(char *dst, int cap, const char *user_path);
extern int copy_from_user(void *kernel_dst, const void *user_src, size_t size);
extern int fs_fd_get_path(int fd, char *out, size_t outsz);
extern int copy_to_user(void *user_dst, const void *src, unsigned long n);
extern int copy_str_from_user(char *dst, const char *src, unsigned long n);
extern int sys_fd_path_copy(int fd, char *out, int cap);
extern int64_t fs_do_open_kernel(const char *path, int flags, int mode);
extern int ext2_64_stat_ino(const char *path, uint32_t *size, uint8_t *isdir,
                            uint32_t *ino);

static int i386_build_at_path(char *out, int cap, int dirfd, uint64_t uptr)
{
    char rel[256];
    if (copy_str_from_user(rel, (const char *)(uintptr_t)uptr, sizeof(rel)) < 0)
        return -1;
    if (rel[0] == '/') {
        int i = 0; while (rel[i] && i < cap - 1) { out[i] = rel[i]; i++; }
        out[i] = 0; return 0;
    }
    char dir[256];
    if (sys_fd_path_copy(dirfd, dir, sizeof(dir)) < 0) return -1;
    int n = 0;
    while (dir[n] && n < cap - 1) { out[n] = dir[n]; n++; }
    if (n > 0 && out[n-1] != '/' && n < cap - 1) out[n++] = '/';
    int i = 0;
    while (rel[i] && n < cap - 1) { out[n++] = rel[i++]; }
    out[n] = 0;
    return 0;
}

/* i386 sendmsg/recvmsg：msghdr 28 字节、iovec 8 字节，与 x86_64 布局不同。 */
static int64_t i386_sendmsg(int fd, uint32_t msg, int flags)
{
    uint32_t h[7];
    if (!msg || copy_from_user(h, (const void *)(uintptr_t)msg, sizeof(h)) != 0)
        return -14;
    uint32_t iovp = h[2], iovn = h[3];
    if (iovn > 64) iovn = 64;
    int64_t total = 0;
    uint8_t kbuf[512];
    for (uint32_t i = 0; i < iovn; i++) {
        uint32_t iv[2];
        if (copy_from_user(iv, (const void *)(uintptr_t)(iovp + i * 8), sizeof(iv)) != 0)
            return -14;
        uint32_t base = iv[0], remain = iv[1];
        while (remain > 0) {
            uint32_t n = remain > sizeof(kbuf) ? sizeof(kbuf) : remain;
            if (copy_from_user(kbuf, (const void *)(uintptr_t)base, n) != 0) return -14;
            extern int socket64_send_kbuf_flags(int, const void *, int, int);
            int r = socket64_send_kbuf_flags(fd, kbuf, (int)n, flags);
            if (r < 0) return total > 0 ? total : r;
            total += r;
            if ((uint32_t)r < n) return total;
            base += (uint32_t)r; remain -= (uint32_t)r;
        }
    }
    return total;
}

static int64_t i386_recvmsg(int fd, uint32_t msg, int flags)
{
    uint32_t h[7];
    if (!msg || copy_from_user(h, (const void *)(uintptr_t)msg, sizeof(h)) != 0)
        return -14;
    uint32_t iovp = h[2], iovn = h[3];
    if (iovn > 64) iovn = 64;
    int64_t total = 0;
    for (uint32_t i = 0; i < iovn; i++) {
        uint32_t iv[2];
        if (copy_from_user(iv, (const void *)(uintptr_t)(iovp + i * 8), sizeof(iv)) != 0)
            return -14;
        uint32_t base = iv[0], remain = iv[1];
        int stop = 0;
        while (remain > 0) {
            int want = remain > 65536 ? 65536 : (int)remain;
            /* 第一次按调用方 flags 等待数据；已经拿到部分数据后，后续 iovec
             * 不能再次阻塞等待（recvmsg 应返回当前可用字节），用 MSG_DONTWAIT。 */
            int rflags = flags | (total > 0 ? 0x40 : 0);
            extern int socket64_recv(int, void *, int, int);
            int r = socket64_recv(fd, (void *)(uintptr_t)base, want, rflags);
            if (r < 0) { if (total == 0) total = r; stop = 1; break; }
            if (r == 0) { stop = 1; break; }
            total += r;
            base += (uint32_t)r; remain -= (uint32_t)r;
            if ((uint32_t)r < (uint32_t)want) { stop = 1; break; }
        }
        if (stop) break;
    }
    /* 输出字段必须写回：libxcb 的 _xcb_in_read() 传入非空 msg_control 并检查
     * msg_controllen / msg_flags；若不清零，它会按栈上残留的 msg_controllen
     * 遍历未初始化的 cmsgbuf，误判 SCM_RIGHTS 并破坏连接状态。 */
    if (total >= 0) {
        uint32_t z = 0;
        copy_to_user((void *)(uintptr_t)(msg + 4), &z, 4);   /* msg_namelen */
        copy_to_user((void *)(uintptr_t)(msg + 20), &z, 4);  /* msg_controllen */
        copy_to_user((void *)(uintptr_t)(msg + 24), &z, 4);  /* msg_flags */
    }
    return total;
}

extern uint64_t kernel_gdt64[];
static void i386_wrmsr(uint32_t msr, uint64_t v)
{
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static uint64_t i386_rdmsr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static void i386_set_tls_desc(int idx, uint32_t base, uint32_t limit,
                              uint32_t seg_32bit, uint32_t limit_pages)
{
    uint64_t d = 0;
    d |= (uint64_t)(limit & 0xFFFF);
    d |= (uint64_t)(base & 0xFFFF) << 16;
    d |= (uint64_t)((base >> 16) & 0xFF) << 32;
    d |= (uint64_t)((base >> 24) & 0xFF) << 56;
    d |= (uint64_t)0x2 << 40;          /* type = data, writable */
    d |= (uint64_t)1 << 44;            /* S=1 */
    d |= (uint64_t)3 << 45;            /* DPL=3 */
    d |= (uint64_t)1 << 47;            /* P=1 */
    d |= (uint64_t)((limit >> 16) & 0xF) << 48;
    if (seg_32bit) d |= (uint64_t)1 << 54;  /* D/B=1 */
    if (limit_pages) d |= (uint64_t)1 << 55; /* G=1 */
    kernel_gdt64[idx] = d;
}

extern int copy_to_user(void *dst, const void *src, unsigned long n);
extern uint64_t pit64_get_ticks(void);
extern uint64_t rtc64_get_timestamp(void);
extern int csprng_get_bytes(uint8_t *buffer, uint32_t n);

/* i386 的 timespec 是 32 位 sec/nsec；clock_gettime64(403) 用 64 位。 */

/* i386 的 struct timespec 是 4+4 字节；64 位的 sys_clock_nanosleep 按 16 字节
 * 读（两个 uint64），会把 nsec 拼进 sec、再从栈上读一个越界的"nsec"，
 * 结果恒返回 EINVAL(-22) —— 用户态所有 nanosleep/SDL_Delay 都变成忙等。
 * 这里自己读 8 字节、换算成毫秒，走内核的 sleep。 */
static int i386_timespec_ms(uint32_t req, uint64_t *ms_out)
{
    if (req < 0x40000000u || req >= 0x80000000u) return -14; /* EFAULT */
    uint32_t ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)req, sizeof(ts)) != 0) return -14;
    if (ts[1] >= 1000000000u) return -22;                    /* EINVAL */
    *ms_out = (uint64_t)ts[0] * 1000ULL + (ts[1] + 999999u) / 1000000u;
    return 0;
}

/* clock_nanosleep（i386 267）：参数 (clockid, flags, req, rem)。
 * TIMER_ABSTIME(1) 时用当前时钟减目标得到剩余毫秒。 */
static int i386_clock_nanosleep_ms(uint32_t clk, uint32_t flags,
                                   uint32_t req, uint64_t *ms_out)
{
    if (req < 0x40000000u || req >= 0x80000000u) return -14;
    uint32_t ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)req, sizeof(ts)) != 0) return -14;
    if (ts[1] >= 1000000000u) return -22;
    uint64_t sec = ts[0], nsec = ts[1];
    if (flags & 1) { /* TIMER_ABSTIME */
        uint64_t now_s, now_ns;
        extern uint64_t rtc64_get_timestamp(void);
        extern uint64_t pit64_get_ticks(void);
        if (clk == 0) { now_s = rtc64_get_timestamp(); now_ns = (pit64_get_ticks() % 1000) * 1000000ULL; }
        else { uint64_t t = pit64_get_ticks(); now_s = t / 1000; now_ns = (t % 1000) * 1000000ULL; }
        if (sec < now_s) { *ms_out = 0; return 0; }
        if (sec == now_s) {
            if (nsec <= now_ns) { *ms_out = 0; return 0; }
            nsec -= now_ns; sec = 0;
        } else {
            sec -= now_s;
            if (nsec >= now_ns) nsec -= now_ns;
            else { sec -= 1; nsec = 1000000000ULL + nsec - now_ns; }
        }
    }
    *ms_out = sec * 1000ULL + (nsec + 999999u) / 1000000u;
    return 0;
}

/* rt_sigaction（i386 174）：只登记 handler/返回值，不做真实投递。
 * 图形程序基本只挂 SIGINT/SIGTERM/SIGPIPE 的清理钩子，返回成功即可让
 * glibc 初始化继续；把它记进表里，将来接信号时直接用。 */
#define HEPU_I386_NSIG 64
static uint32_t g_i386_sigaction_handler[HEPU_I386_NSIG];

static int i386_rt_sigaction(uint32_t sig, uint32_t act, uint32_t old)
{
    if (sig == 0 || sig >= HEPU_I386_NSIG) return -22;
    if (old) {
        uint32_t a[4] = { g_i386_sigaction_handler[sig], 0, 0, 0 };
        if (copy_to_user((void *)(uintptr_t)old, a, sizeof(a)) != 0) return -14;
    }
    if (act) {
        uint32_t a[4];
        if (copy_from_user(a, (const void *)(uintptr_t)act, sizeof(a)) != 0) return -14;
        g_i386_sigaction_handler[sig] = a[0];
    }
    return 0;
}

static int i386_clock_gettime(int clockid, uint64_t ts, int wide)
{
    uint64_t sec, nsec;
    /* CLOCK_REALTIME：秒来自 RTC，纳秒用 PIT/APIC 毫秒补齐。glibc 2.35 的
     * gettimeofday 实际是按 clock_gettime(CLOCK_REALTIME) 实现的（32 位
     * time_t 时代内核已不推荐 gettimeofday），所以这里不补 nsec 的话
     * 用户态 gettimeofday 的 usec 恒为 0，计时/帧率测量全失真。 */
    /* clockid：0=REALTIME 1=MONOTONIC 4=MONOTONIC_RAW 5=REALTIME_COARSE
     * 6=MONOTONIC_COARSE 7=BOOTTIME。glibc 的 time() 实际发的是
     * clock_gettime64(CLOCK_REALTIME_COARSE=5)，以前没接这个号所以 time()
     * 直接失败返回 -1 —— 用户态一整类"取当前时间"的代码都在踩这个坑。 */
    if (clockid == 0 || clockid == 5) { sec = rtc64_get_timestamp(); nsec = (pit64_get_ticks() % 1000) * 1000000ULL; }
    else if (clockid == 1 || clockid == 4 || clockid == 6 || clockid == 7) {
        uint64_t ticks = pit64_get_ticks();
        sec = ticks / 1000; nsec = (ticks % 1000) * 1000000;
    } else return -22;
    if (wide) {
        if (copy_to_user((void *)ts, &sec, 8) || copy_to_user((void *)(ts + 8), &nsec, 8))
            return -14;
    } else {
        uint32_t s32 = (uint32_t)sec, n32 = (uint32_t)nsec;
        if (copy_to_user((void *)ts, &s32, 4) || copy_to_user((void *)(ts + 4), &n32, 4))
            return -14;
    }
    return 0;
}

/* 32 位系统调用环形缓冲：进程崩掉时把最后 24 条调用打到串口，
 * 用来判断它死在"哪个 API 之后"。只记号与前两个参数，开销可忽略。 */
static struct { uint32_t nr, a1, a2; } g_i386_ring[24];
static uint32_t g_i386_ring_pos;
void int80_dump_ring(void)
{
    extern void vga_puts(const char*); extern void vga_put_hex(uint64_t);
    vga_puts("[I80RING] last syscalls (old->new):\n");
    for (int i = 0; i < 24; i++) {
        uint32_t k = (g_i386_ring_pos + i) % 24;
        if (!g_i386_ring[k].nr) continue;
        vga_puts("  nr="); vga_put_hex(g_i386_ring[k].nr);
        vga_puts(" a1=");  vga_put_hex(g_i386_ring[k].a1);
        vga_puts(" a2=");  vga_put_hex(g_i386_ring[k].a2);
        vga_puts("\n");
    }
}

/* sys_fork 需要父进程的完整 GPR 快照；int80_entry 压栈布局（rbp,rdi,rsi,
 * rdx,rcx,rbx,rax,...）与 64 位 syscall_entry 的 15 槽不同。这里在分发前
 * 捕获成统一布局：r15..r8 置 0，rbp/rdi/rsi/rdx/rcx/rbx/rax 取低 32 位。 */
static uint64_t g_int80_gprs[16][15];
static uint64_t g_int80_kstack[16];
static void int80_capture_gprs(const int80_frame_t *f)
{
    extern int smp_get_current_cpu(void);
    int cpu = smp_get_current_cpu();
    if (cpu < 0 || cpu >= 16) cpu = 0;
    uint64_t *g = g_int80_gprs[cpu];
    for (int i = 0; i < 15; i++) g[i] = 0;
    g[8]  = (uint32_t)f->rbp;
    g[9]  = (uint32_t)f->rdi;
    g[10] = (uint32_t)f->rsi;
    g[11] = (uint32_t)f->rdx;
    g[12] = (uint32_t)f->rcx;
    g[13] = (uint32_t)f->rbx;
    g[14] = (uint32_t)f->rax;
    g_int80_kstack[cpu] = (uint64_t)(uintptr_t)f;
}
int int80_get_fork_gprs(uint64_t *out)
{
    extern int smp_get_current_cpu(void);
    int cpu = smp_get_current_cpu();
    if (cpu < 0 || cpu >= 16) cpu = 0;
    if (!out) return 0;
    for (int i = 0; i < 15; i++) out[i] = g_int80_gprs[cpu][i];
    return 1;
}
uint64_t int80_get_kernel_rsp(void)
{
    extern int smp_get_current_cpu(void);
    int cpu = smp_get_current_cpu();
    if (cpu < 0 || cpu >= 16) cpu = 0;
    return g_int80_kstack[cpu];
}

static void i386_fill_stat64(uint8_t st[96], uint32_t sz, uint8_t isdir, uint32_t ino)
{
    for (int i = 0; i < 96; i++) st[i] = 0;
    *(uint64_t *)(st + 0)  = 1;                         /* st_dev */
    *(uint32_t *)(st + 12) = ino;                       /* __st_ino */
    *(uint32_t *)(st + 16) = isdir ? 0040755u : 0100644u; /* st_mode */
    *(uint32_t *)(st + 20) = isdir ? 2u : 1u;           /* st_nlink */
    *(uint32_t *)(st + 24) = 0;                         /* st_uid */
    *(uint32_t *)(st + 28) = 0;                         /* st_gid */
    *(uint64_t *)(st + 44) = sz;                        /* st_size */
    *(uint32_t *)(st + 52) = 4096;                      /* st_blksize */
    *(uint64_t *)(st + 56) = (sz + 511u) / 512u;        /* st_blocks */
    *(uint64_t *)(st + 88) = ino;                       /* st_ino */
}

static void i386_fill_virtual_dsp_stat64(uint8_t st[96])
{
    i386_fill_stat64(st, 0, 0, 0x4451u);
    *(uint32_t *)(st + 16) = 020666u;          /* S_IFCHR | 0666 */
    *(uint32_t *)(st + 20) = 1u;               /* st_nlink */
    *(uint64_t *)(st + 32) = (14u << 8) | 3u;  /* st_rdev = makedev(14,3) */
    *(uint32_t *)(st + 52) = 4096u;
    *(uint64_t *)(st + 56) = 0;
}

static int i386_stat64_path(int dirfd, uint64_t uptr, uint64_t ubuf)
{
    char kpath[256];
    if (i386_build_at_path(kpath, sizeof(kpath), dirfd, uptr) < 0)
        return -14;
    uint8_t st[96];
    {
        extern int dsp64_is_path(const char *path);
        if (dsp64_is_path(kpath)) {
            i386_fill_virtual_dsp_stat64(st);
            if (copy_to_user((void *)(uintptr_t)ubuf, st, sizeof(st)) != 0) return -14;
            return 0;
        }
    }
    uint32_t sz = 0, ino = 0; uint8_t isdir = 0;
    if (ext2_64_stat_ino(kpath, &sz, &isdir, &ino) != 0) return -2;
    i386_fill_stat64(st, sz, isdir, ino);
    if (copy_to_user((void *)(uintptr_t)ubuf, st, sizeof(st)) != 0) return -14;
    return 0;
}

static volatile uint32_t g_dbg_polls = 0;
uint64_t int80_dispatch_c(int80_frame_t *f)
{
    /* 看门狗按「多久没刷新心跳」判死循环；64 位 syscall 入口会刷新，
     * 32 位 int80 原来没刷新，steamcmd 跑满 60 秒就被当成 hung 杀掉。 */
    { extern void user_process_heartbeat(void); user_process_heartbeat(); }
    { extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
      syscall64_set_pcpu_user_ctx(f->eip, f->esp, f->eflags); }
    int80_capture_gprs(f);
    { extern void uthread_wake_expired(void); uthread_wake_expired(); }
    int nr = (int)(f->rax & 0xFFFFFFFFu);
    int64_t a1 = (int64_t)(uint32_t)f->rbx;
    int64_t a2 = (int64_t)(uint32_t)f->rcx;
    int64_t a3 = (int64_t)(uint32_t)f->rdx;
    int64_t a4 = (int64_t)(uint32_t)f->rsi;
    int64_t a5 = (int64_t)(uint32_t)f->rdi;
    int64_t a6 = (int64_t)(uint32_t)f->rbp;

    g_i386_ring[g_i386_ring_pos].nr = (uint32_t)nr;
    g_i386_ring[g_i386_ring_pos].a1 = (uint32_t)a1;
    g_i386_ring[g_i386_ring_pos].a2 = (uint32_t)a2;
    g_i386_ring_pos = (g_i386_ring_pos + 1) % 24;


    switch (nr) {
    case 1:  /* exit */
        { extern int uthread_current_is_clone(void);
          if (!uthread_current_is_clone()) {
              extern void int80_dump_ring(void);
              vga_printf("[EXITDBG] main exit code=%d\n", (int)a1);
              int80_dump_ring();
          }
          extern int uthread_exit_current32(uint64_t *, uint64_t *);
          if (uthread_current_is_clone()) {
              uint64_t rr = 0;
              if (uthread_exit_current32((uint64_t *)f, &rr)) return rr;
          } }
        syscall64_dispatch(SYS_EXIT, a1, 0, 0, 0, 0, 0);
        return 0;                       /* 不会到达 */
    case 3:  /* read */
        return (uint64_t)syscall64_dispatch(SYS_READ, a1, a2, a3, 0, 0, 0);
    case 4: { /* write */
        int64_t wr = syscall64_dispatch(SYS_WRITE, a1, a2, a3, 0, 0, 0);
        if (wr == -11) {
            /* /dev/dsp 环满的可重入等待：回退到 int80 前并让出给兄弟线程。 */
            char wp[64];
            extern int dsp64_is_path(const char *path);
            extern int uthread_retry_current32(uint64_t *, uint64_t, uint64_t *);
            if (fs_fd_get_path((int)a1, wp, sizeof(wp)) == 0 &&
                dsp64_is_path(wp)) {
                uint64_t out_rax = 0;
                if (uthread_retry_current32((uint64_t *)f, 5, &out_rax))
                    return out_rax;
            }
        }
        return (uint64_t)wr;
    }
    case 5: { /* open */
        return (uint64_t)syscall64_dispatch(SYS_OPEN, a1, a2, a3, 0, 0, 0);
    }
    case 11: { /* execve：i386 argv 是 32 位指针数组，交给 compat 读取器 */
        extern int64_t syscall64_execve_i386(uint64_t path, uint64_t argv, uint64_t envp);
        return (uint64_t)syscall64_execve_i386((uint32_t)a1, (uint32_t)a2, (uint32_t)a3);
    }
        return (uint64_t)syscall64_dispatch(SYS_OPEN, a1, a2, a3, 0, 0, 0);
    case 33: /* access */
        return (uint64_t)syscall64_dispatch(SYS_ACCESS, a1, a2, 0, 0, 0, 0);
    case 91: /* munmap */
        return (uint64_t)syscall64_dispatch(SYS_MUNMAP, a1, a2, 0, 0, 0, 0);
    case 144: /* msync(addr, len, flags)：C4 共享文件映射写回 */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_MSYNC, a1, a2, a3, 0, 0, 0);
    case 125: /* mprotect */
        return (uint64_t)syscall64_dispatch(SYS_MPROTECT, a1, a2, a3, 0, 0, 0);
    case 192: /* mmap2：offset 以页为单位（pgoffset << 12） */
        return (uint64_t)syscall64_dispatch(SYS_MMAP, a1, a2, a3, a4, a5,
                                            (int64_t)((uint64_t)a6 << 12));
    case 79: {  /* getrlimit：glibc 的 sysconf(_SC_OPEN_MAX) 就靠它。
                 * 以前只接 191，glibc 2.35 走 79 拿到 ENOSYS → sysconf 返 -1，
                 * Xorg 的 SocketOpen 里「fd >= _SC_OPEN_MAX」直接判失败。 */
        uint32_t lim[2];
        uint32_t res = (a1 == 7 /*RLIMIT_NOFILE*/) ? 1024u : 0xFFFFFFFFu;
        lim[0] = res; lim[1] = res;
        if (!a2 || copy_to_user((void *)(uintptr_t)a2, lim, sizeof(lim)))
            return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 75:  /* setrlimit：不真限制，成功即可 */
        return 0;
    case 340: /* prlimit64：i386 glibc 2.35 的 setrlimit/getrlimit 走这里 */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_PRLIMIT, a1, a2, a3, a4, 0, 0);
    case 12: /* chdir：steamcmd 启动后要切到自身所在目录 */
        return (uint64_t)syscall64_dispatch(SYS_CHDIR, a1, 0, 0, 0, 0, 0);
    case 183: /* getcwd */
        return (uint64_t)syscall64_dispatch(SYS_GETCWD, a1, a2, 0, 0, 0, 0);
    case 38: { /* rename：steamcmd 更新安装 BCommitUpdatedFiles 把旧文件
                * 改名成 .old 再换入新文件；此前未接返回 -ENOSYS(38)，更新在
                * 第一个文件 rename 就失败回滚。 */
        int64_t rr = syscall64_dispatch(SYS_RENAME, a1, a2, 0, 0, 0, 0);
        return (uint64_t)(rr == 0 ? 0 : (int64_t)-1);
    }
    case 39: /* mkdir：steamcmd 创建 steamapps/logs 等目录 */
        return (uint64_t)syscall64_dispatch(SYS_MKDIR, a1, a2, 0, 0, 0, 0);
    case 15: { /* chmod：steamcmd 解包后把可执行文件设为 0755；
                * 旧实现是空操作，更新后的 steamcmd 全部停在 0644 导致无法重启。 */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), -100, (uint64_t)a1) < 0)
            return (uint64_t)(int64_t)-14;
        extern int64_t syscall64_chmod_kpath(const char *, int);
        int64_t cr = syscall64_chmod_kpath(kp, (int)a2);
        return (uint64_t)(cr < 0 ? (int64_t)-1 : 0);
    }
    case 306: { /* fchmodat(dirfd, path, mode, flags)：glibc 包装 chmod 的另一入口 */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, (uint64_t)a2) < 0)
            return (uint64_t)(int64_t)-14;
        extern int64_t syscall64_chmod_kpath(const char *, int);
        int64_t cr = syscall64_chmod_kpath(kp, (int)a3);
        return (uint64_t)(cr < 0 ? (int64_t)-1 : 0);
    }
    case 320: { /* utimensat(dirfd, path, times, flags)：steamcmd 更新文件时间戳 */
        char kp[256];
        if (!a2) return (uint64_t)(int64_t)-14;
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, (uint64_t)a2) < 0)
            return (uint64_t)(int64_t)-14;
        uint32_t sz = 0, ino = 0; uint8_t isdir = 0;
        if (ext2_64_stat_ino(kp, &sz, &isdir, &ino) != 0)
            return (uint64_t)(int64_t)-2;
        return 0;
    }
    case 219: /* madvise：接受并当作提示，无需实际操作 */
        return 0;
    case 250: /* fadvise64(fd, off_lo, off_hi, len, advice)：页缓存提示，空操作 */
    case 272: /* fadvise64_64(fd, off_lo, off_hi, len_lo, len_hi, advice) */
        return 0;
    case 242: { /* sched_getaffinity(pid, cpusetsize, mask)：报告 2 个可用 CPU */
        uint8_t m[16];
        uint32_t n = (a2 > 16) ? 16u : (uint32_t)a2;
        if (n == 0 || !a3) return (uint64_t)(int64_t)-14;
        for (uint32_t i = 0; i < 16; i++) m[i] = 0;
        m[0] = 0x3;
        if (copy_to_user((void *)(uintptr_t)a3, m, n) != 0)
            return (uint64_t)(int64_t)-14;
        return (int64_t)n;
    }
    case 270: { /* tgkill(tgid, tid, sig)：glibc pthread_kill / vprof 存活探测。
                   * S0-2: 致命信号（如 abort 的 SIGABRT）置 kill_requested 后
                   * 不能原路返回用户态——abort 下一条就是 hlt，会抢在定时器
                   * IRQ 截获之前触发 32 位 #GP。这里立即走受控退出路径。 */
        uint64_t rr270 = (uint64_t)syscall64_dispatch(SYS_LNX64_TGKILL, a1, a2, a3, 0, 0, 0);
        extern int user_process_kill_pending(void);
        extern void user_exit_to_kernel(void);
        if (user_process_kill_pending()) user_exit_to_kernel();
        return rr270;
    }
    case 158: /* sched_yield：只返回用户态让 PIT tick 轮转 uthread；
                 不能在内核里调用 process64_yield 切换整个进程（实测死锁）。 */
        return 0;
    case 224: { /* gettid */
        extern int uthread_current_tid(void);
        int tid = uthread_current_tid();
        if (tid > 0) return (uint64_t)(int64_t)tid;
        return (uint64_t)syscall64_dispatch(SYS_GETPID, 0, 0, 0, 0, 0, 0);
    }
    case 126: /* old sigprocmask：与 rt_sigprocmask 一样按成功处理 */
        return 0;
    case 208: /* setresuid32(-1,0,-1)：steamcmd 以 root 运行时是空操作 */
    case 210: /* setresgid32 */
    case 213: /* setuid32 */
    case 214: /* setgid32 */
        return 0;
    case 186: { /* sigaltstack：当前不投递需要 altstack 的信号；查询返回 SS_DISABLE */
        if (a2) {
            uint32_t ss[3] = {0, 2 /* SS_DISABLE */, 0};
            if (copy_to_user((void *)(uintptr_t)a2, ss, sizeof(ss)) != 0)
                return (uint64_t)(int64_t)-14;
        }
        return 0;
    }
    case 191: { /* ugetrlimit：i386 glibc 的 getrlimit 回退。
                 * glibc 的 sysconf(_SC_OPEN_MAX) 走这里，看到 RLIM_INFINITY
                 * 会直接返回 -1，于是 libXtrans 的「fd >= OPEN_MAX」把每个
                 * 新建 socket 都判成非法。NOFILE 必须给有限值。 */
        uint32_t v = (a1 == 7 /*RLIMIT_NOFILE*/) ? 1024u : 0xFFFFFFFFu;
        uint32_t inf[2] = {v, v};
        if (copy_to_user((void *)(uintptr_t)a2, inf, sizeof(inf))) return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 265: /* clock_gettime */
        return (uint64_t)(int64_t)i386_clock_gettime((int)a1, a2, 0);
    case 355: { /* getrandom */
        uint8_t tmp[256];
        uint32_t n = (uint32_t)a2;
        if ((int64_t)a2 < 0) return (uint64_t)(int64_t)-22;
        if (n > sizeof(tmp)) n = sizeof(tmp);
        if (!n) return 0;
        if (csprng_get_bytes(tmp, n) != 0) return (uint64_t)(int64_t)-5;
        if (copy_to_user((void *)(uintptr_t)a1, tmp, n)) return (uint64_t)(int64_t)-14;
        return n;
    }
    case 403: /* clock_gettime64 */
        return (uint64_t)(int64_t)i386_clock_gettime((int)a1, a2, 1);
    case 54: /* ioctl */
        return (uint64_t)syscall64_dispatch(SYS_IOCTL, a1, a2, a3, 0, 0, 0);
    case 311: /* set_robust_list：单线程 glibc 启动路径，记录即可 */
        return 0;
    case 308: { /* pselect6：i386 上就是 308（fchmodat=306/faccessat=307/ppoll=309）。
                 * glibc 2.35 的 select() 真实入口 —— a5 是 timespec32 指针。 */
        extern int64_t pselect6_32_impl(int nfds, uint64_t r, uint64_t w,
                                        uint64_t e, uint64_t ts);
        return (uint64_t)pselect6_32_impl((int)a1, (uint64_t)a2, (uint64_t)a3,
                                          (uint64_t)a4, (uint64_t)a5);
    }
    case 267: { /* clock_nanosleep：glibc 的 nanosleep 现在直接走这个号 */
        static uint32_t d267;
        uint64_t ms = 0;
        int e = i386_clock_nanosleep_ms((uint32_t)a1, (uint32_t)a2,
                                        (uint32_t)a3, &ms);
        uint32_t rawts[2] = {0,0};
        copy_from_user(rawts, (const void *)(uintptr_t)(uint32_t)a3, 8);
        if (e < 0) return (uint64_t)(int64_t)e;
        if (ms == 0) return 0;
        extern int uthread_sleep_current32(uint64_t *, uint64_t, uint64_t *);
        uint64_t out_rax = 0;
        int sw = uthread_sleep_current32((uint64_t *)f, ms, &out_rax);
        if (sw) return out_rax;
        extern int64_t hepu_kernel_sleep_ms(uint64_t);
        return (uint64_t)hepu_kernel_sleep_ms(ms);
    }
    case 174: { /* rt_sigaction：i386 的 struct sigaction 是
                 * {handler, flags, restorer, mask(8 字节)} 16 字节。
                 * 图形程序基本只为 SIGINT/SIGTERM 挂个退出钩子，这里
                 * 记录 handler 并返回成功；真投递由内核信号路径负责。 */
        return (uint64_t)i386_rt_sigaction((uint32_t)a1, (uint32_t)a2, (uint32_t)a3);
    }
    case 201: /* geteuid32 */
    case 199: /* getuid32 */
    case 200: /* getgid32 */
    case 202: /* getegid32 */
        return 0;
    case 386: /* rseq：未实现，让 glibc 走回退路径 */
        return (uint64_t)(int64_t)-38;
    case 243: { /* set_thread_area：把 user_desc 变成 GDT 里的 TLS 描述符 */
        uint32_t ud[4];
        if (copy_from_user(ud, (const void *)(uintptr_t)a1, sizeof(ud)) != 0)
            return (uint64_t)(int64_t)-14;
        vga_puts("[INT80] set_thread_area entry="); vga_put_hex(ud[0]);
        vga_puts(" base="); vga_put_hex(ud[1]); vga_puts(" limit="); vga_put_hex(ud[2]);
        vga_puts(" flags="); vga_put_hex(ud[3]);
        vga_puts(" gs_before="); vga_put_hex(i386_rdmsr(0xC0000101)); vga_puts("\n");
        uint32_t entry = ud[0];
        if (entry == 0xFFFFFFFFu) entry = 39;
        if (entry != 39 && entry != 40) return (uint64_t)(int64_t)-22;
        /* user_desc: base=ud[1], limit=ud[2], flags=ud[3] 低 16 位打包 */
        uint32_t flags = ud[3];
        i386_set_tls_desc((int)entry, ud[1], ud[2],
                          flags & 1, (flags >> 4) & 1);
        /* 长模式兼容态实测 GS 基址走 MSR_GS_BASE（描述符基址不生效），
         * 这里同步写 MSR；swapgs 返回用户态时才能拿到正确 TLS。 */
        /* int80_entry 已 swapgs：当前 MSR_GS_BASE 是内核 per-CPU，
         * 用户 TLS 必须写 MSR_KERNEL_GS_BASE（0xC0000102），
         * 退出 swapgs 时才会交换回用户 GS。 */
        i386_wrmsr(0xC0000102, (uint64_t)ud[1]);
        vga_puts("[INT80] set_thread_area done gs_after=");
        vga_put_hex(i386_rdmsr(0xC0000102)); vga_puts(" desc=");
        vga_put_hex(kernel_gdt64[entry]); vga_puts("\n");
        uint32_t out_entry = entry;
        if (copy_to_user((void *)(uintptr_t)a1, &out_entry, 4) != 0)
            return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 240: { /* futex：WAIT 走按 uthread 的真实阻塞，避免工作线程忙等拖垮主线程 */
        int cmd = (int)a2 & 0x7f;
        if (cmd == 0 || cmd == 9) {
            uint32_t uv = 0;
            if (!a1 || copy_from_user(&uv, (const void *)(uintptr_t)a1, sizeof(uv)) != 0)
                return (uint64_t)(int64_t)-14;
            if (uv != (uint32_t)a3) return (uint64_t)(int64_t)-11; /* EAGAIN */
            extern uint64_t pit64_get_ticks(void);
            uint64_t deadline = 0;
            if (a4) {
                /* i386 futex syscall ABI 的 timeout 是 classic 32 位 timespec：
                 * 8 字节 {int32 sec; int32 nsec}，即使调用方是时间64的 glibc
                 * 也会在 futex 边界转回 32 位布局。cmd==9 时是 CLOCK_MONOTONIC 绝对时间。 */
                uint32_t ts[2];
                if (copy_from_user(ts, (const void *)(uintptr_t)a4, sizeof(ts)) != 0)
                    return (uint64_t)(int64_t)-14;
                int64_t sec = (int32_t)ts[0];
                uint32_t nsec = ts[1];
                if (sec < 0) return (uint64_t)(int64_t)-22;
                if (nsec >= 1000000000U) return (uint64_t)(int64_t)-22;
                uint64_t rel = (uint64_t)sec * 1000ULL + ((uint64_t)nsec + 999999ULL) / 1000000ULL;
                if (cmd == 9) {
                    if (a2 & 0x100) {
                        /* FUTEX_CLOCK_REALTIME：绝对 timeout 是墙上时钟毫秒，
                         * 必须换算成 pit64 uptime 基准；直接当 uptime 存会让
                         * 到期检查永远不成立（实测 0x1A3A62EB1DD ≈ 57 年后）。 */
                        extern uint64_t rtc64_get_timestamp(void);
                        uint64_t now_ms = pit64_get_ticks();
                        uint64_t now_epoch = rtc64_get_timestamp() * 1000ULL + (now_ms % 1000ULL);
                        int64_t delta = (int64_t)rel - (int64_t)now_epoch;
                        if (delta <= 0) return (uint64_t)(int64_t)-110;
                        deadline = now_ms + (uint64_t)delta;
                    } else {
                        deadline = rel;
                    }
                } else {
                    deadline = pit64_get_ticks() + rel;
                }
            }
            if (deadline && (int64_t)(pit64_get_ticks() - deadline) >= 0)
                return (uint64_t)(int64_t)-110;
            extern int uthread_futex_wait_current32(uint64_t *, uint64_t, uint32_t,
                                                    uint64_t, uint64_t *);
            uint64_t out_rax = 0;
            int wr = uthread_futex_wait_current32((uint64_t *)f, (uint64_t)(uint32_t)a1,
                                                  (uint32_t)a3, deadline, &out_rax);
            if (wr == 1 || wr == 2) return out_rax;
            if (wr == 3) return (uint64_t)(int64_t)-11;
            if (wr == -14) return (uint64_t)(int64_t)-14;
            return 0;   /* 无可切换线程：退回用户重查条件 */
        }
        if (cmd == 1 || cmd == 10) {
            extern int uthread_futex_wake(uint64_t, int);
            int w = uthread_futex_wake((uint64_t)(uint32_t)a1, (int)a3);
            if (w > 0) return (uint64_t)w;
            return (uint64_t)syscall64_dispatch(SYS_LNX64_FUTEX, a1, a2, a3, a4, a5, 0);
        }
        return (uint64_t)syscall64_dispatch(SYS_LNX64_FUTEX, a1, a2, a3, a4, a5, 0);
    }
    case 258: /* set_tid_address */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_SET_TID, a1, 0, 0, 0, 0, 0);
    case 180: /* pread64：i386 的 offset 拆在 esi(pos_l)/edi(pos_h) */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_PREAD, a1, a2, a3,
                                            (int64_t)((uint64_t)a4 | ((uint64_t)a5 << 32)),
                                            0, 0);
    case 6:  /* close */
        return (uint64_t)syscall64_dispatch(SYS_CLOSE, a1, 0, 0, 0, 0, 0);
    case 162: { /* nanosleep：i386 是 8 字节 timespec，必须走 32 位转换 */
        uint64_t ms = 0;
        int e = i386_timespec_ms((uint32_t)a1, &ms);
        if (e < 0) return (uint64_t)(int64_t)e;
        if (ms == 0) return 0;
        { extern volatile uint32_t g_slp_cnt32; static uint32_t s162c=0; s162c++;
          if ((s162c & 0xFFu) == 1) vga_printf("[162DBG] n=%u slpcnt=%u ms=%u\n", (unsigned)s162c, (unsigned)g_slp_cnt32, (unsigned)ms);
        }
        extern int uthread_sleep_current32(uint64_t *, uint64_t, uint64_t *);
        uint64_t out_rax = 0;
        if (uthread_sleep_current32((uint64_t *)f, ms, &out_rax))
            return out_rax;
        extern int64_t hepu_kernel_sleep_ms(uint64_t);
        return (uint64_t)hepu_kernel_sleep_ms(ms);
    }
    case 78: { /* gettimeofday：i386 的 timeval 是 time_t(4) + suseconds_t(4)，
                 * 不能按 64 位 timeval 写（会踩到后面的 tz 指针）。 */
        extern uint64_t rtc64_get_timestamp(void);
        if (a1) {
            extern uint64_t pit64_get_ms(void);
            uint32_t tv32[2];
            tv32[0] = (uint32_t)rtc64_get_timestamp();
            tv32[1] = (uint32_t)((pit64_get_ms() % 1000ULL) * 1000ULL);
            if (copy_to_user((void *)(uintptr_t)a1, tv32, sizeof(tv32)) != 0)
                return (uint64_t)(int64_t)-14;
        }
        if (a2) {
            uint32_t tz32[2] = {0, 0};
            if (copy_to_user((void *)(uintptr_t)a2, tz32, sizeof(tz32)) != 0)
                return (uint64_t)(int64_t)-14;
        }
        return 0;
    }
    case 13: { /* time(tloc)：返回 Unix 秒 */
        extern uint64_t rtc64_get_timestamp(void);
        uint32_t now = (uint32_t)rtc64_get_timestamp();
        if (a1 && copy_to_user((void *)(uintptr_t)a1, &now, 4) != 0)
            return (uint64_t)(int64_t)-14;
        return (uint64_t)now;
    }
    case 82: { /* old_select：ebx 指向 {nfds, in, out, ex, timeval*} */
        uint32_t sel[5];
        if (copy_from_user(sel, (const void *)(uintptr_t)a1, sizeof(sel)) != 0)
            return (uint64_t)(int64_t)-14;
        extern int64_t select64_compat32(int nfds, uint32_t r, uint32_t w,
                                         uint32_t e, uint32_t tv);
        return (uint64_t)select64_compat32((int)sel[0], sel[1], sel[2], sel[3], sel[4]);
    }
    case 413: { /* pselect6_time64：glibc 2.35 i386 的 select() 走这条 */
        extern int64_t pselect64_time64_impl(int nfds, uint64_t r, uint64_t w,
                                             uint64_t e, uint64_t ts);
        return (uint64_t)pselect64_time64_impl((int)a1, (uint64_t)a2, (uint64_t)a3,
                                               (uint64_t)a4, (uint64_t)a5);
    }
    case 55: /* fcntl：SDL 用 F_SETFL 把输入 fd 设成 O_NONBLOCK */
        return (uint64_t)syscall64_dispatch(SYS_FCNTL, a1, a2, a3, 0, 0, 0);
    case 45: /* brk */
        return (uint64_t)syscall64_dispatch(SYS_BRK, a1, 0, 0, 0, 0, 0);
    case 122: /* uname */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_NEWUNAME, a1, 0, 0, 0, 0, 0);
    case 146: { /* writev：i386 iovec 8 字节，内核按 16 字节处理，必须逐项转写 */
        int fd = (int)a1, cnt = (int)a3;
        if (cnt < 0 || cnt > 1024) return (uint64_t)(int64_t)-22;
        int64_t total = 0;
        for (int i = 0; i < cnt; i++) {
            uint32_t ent[2];
            if (copy_from_user(ent, (const void *)(uintptr_t)(a2 + (uint64_t)i * 8), 8) != 0)
                return (uint64_t)(int64_t)-14;
            int64_t r = syscall64_dispatch(SYS_WRITE, (uint64_t)fd,
                                           (uint64_t)ent[0], (uint64_t)ent[1], 0, 0, 0);
            if (r < 0) { if (total == 0) return (uint64_t)r; break; }
            total += r;
        }
        return (uint64_t)total;
    }
    case 252: /* exit_group */
        { extern void int80_dump_ring(void);
          vga_printf("[EXITDBG] exit_group code=%d\n", (int)a1);
          int80_dump_ring(); }
        syscall64_dispatch(SYS_EXIT_GROUP, a1, 0, 0, 0, 0, 0);
        return 0;
    case 300: { /* fstatat64：使用 i386 struct stat64 真实布局 */
        int r = i386_stat64_path((int)a1, (uint64_t)a2, (uint64_t)a3);
        return (uint64_t)(int64_t)r;
    }
    case 195: /* stat64 */
    case 196: { /* lstat64 */
        int r = i386_stat64_path(-100, (uint64_t)a1, (uint64_t)a2);
        return (uint64_t)(int64_t)r;
    }
    case 168: { /* poll：OpenSSL RAND_poll() 对 /dev/urandom fd 做 poll(POLLIN) 检查；
                 * 之前未处理返回 -ENOSYS，导致熵源被弃用，爆 "not enough entropy"。
                 * i386 struct pollfd 与 64 位同为 {int32 fd; int16 events; int16 revents} (8B) */
        extern int64_t poll64_impl(uint64_t fds_ptr, int nfds, int timeout_ms);
        g_dbg_polls++;
        int64_t pr = poll64_impl(a1, (int)a2, (int)a3);
        return (uint64_t)pr;
    }
    case 197: { /* fstat64 */
        char kp[256];
        if (fs_fd_get_path((int)a1, kp, sizeof(kp)) != 0) return (uint64_t)(int64_t)-9;
        /* 设备节点没有 ext2 inode：给 S_IFCHR 的 stat64 结果。
         * OpenSSL RAND_poll() 会对 /dev/urandom 做 fstat 检查 S_ISCHR，
         * 之前这里走 ext2_64_stat_ino 返回 -ENOENT，导致它放弃读熵。 */
        {
            extern int dsp64_is_path(const char *path);
            if (dsp64_is_path(kp)) {
                uint8_t st[96];
                i386_fill_virtual_dsp_stat64(st);
                if (copy_to_user((void *)(uintptr_t)a2, st, sizeof(st)) != 0)
                    return (uint64_t)(int64_t)-14;
                return 0;
            }
        }
        {
            static const char *devs[3] = { "/dev/urandom", "/dev/random", "/dev/srandom" };
            for (int di = 0; di < 3; di++) {
                const char *w = devs[di], *b = kp; int same = 1;
                while (*w || *b) { if (*w != *b) { same = 0; break; } w++; b++; }
                if (same) {
                    uint8_t st[96];
                    i386_fill_stat64(st, 0, 0, 0x109u + (uint32_t)di);
                    *(uint32_t *)(st + 16) = 020666u;  /* S_IFCHR | 0666 */
                    *(uint32_t *)(st + 20) = 1u;
                    *(uint64_t *)(st + 32) = 0x109u + (uint64_t)di; /* st_rdev */
                    if (copy_to_user((void *)(uintptr_t)a2, st, sizeof(st)) != 0)
                        return (uint64_t)(int64_t)-14;
                    return 0;
                }
            }
        }
        uint32_t sz = 0, ino = 0; uint8_t isdir = 0;
        if (ext2_64_stat_ino(kp, &sz, &isdir, &ino) != 0) return (uint64_t)(int64_t)-2;
        uint8_t st[96];
        i386_fill_stat64(st, sz, isdir, ino);
        if (copy_to_user((void *)(uintptr_t)a2, st, sizeof(st)) != 0)
            return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 383: { /* statx：结构固定 256 字节（所有架构同一 ABI）。
                 * 目前只填 BASIC_STATS，时间戳留 0 —— 与 fstatat64 的口径一致。 */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, (uint64_t)a2) < 0)
            return (uint64_t)(int64_t)-14;
        int is_dsp = 0;
        { extern int dsp64_is_path(const char *path); is_dsp = dsp64_is_path(kp); }
        uint32_t sz = 0, ino = 0x4451u; uint8_t isdir = 0;
        if (!is_dsp && ext2_64_stat_ino(kp, &sz, &isdir, &ino) != 0)
            return (uint64_t)(int64_t)-2;
        uint8_t st[256];
        for (int i = 0; i < 256; i++) st[i] = 0;
        *(uint32_t *)(st + 0)   = 0x7ff;                      /* stx_mask */
        *(uint32_t *)(st + 4)   = 4096;                       /* stx_blksize */
        *(uint64_t *)(st + 8)   = 0;                          /* stx_attributes */
        *(uint32_t *)(st + 16)  = 1;                          /* stx_nlink */
        *(uint32_t *)(st + 20)  = 0;                          /* stx_uid */
        *(uint32_t *)(st + 24)  = 0;                          /* stx_gid */
        *(uint16_t *)(st + 28)  = (uint16_t)(is_dsp ? 020666 : (isdir ? 0040755 : 0100644));
        *(uint64_t *)(st + 32)  = ino;                        /* stx_ino */
        *(uint64_t *)(st + 40)  = sz;                         /* stx_size */
        *(uint64_t *)(st + 48)  = (sz + 511) / 512;           /* stx_blocks */
        *(uint64_t *)(st + 56)  = 0;                          /* attributes_mask */
        *(uint32_t *)(st + 136) = is_dsp ? 14 : 8;            /* stx_rdev_major (非 dsp 沿用旧值) */
        *(uint32_t *)(st + 140) = is_dsp ? 3 : 0;             /* stx_rdev_minor */
        if (copy_to_user((void *)(uintptr_t)a5, st, sizeof(st)) != 0)
            return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 295: { /* openat：dirfd + 相对名要自己拼绝对路径 */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, (uint64_t)a2) < 0)
            return (uint64_t)(int64_t)-14;
        return (uint64_t)fs_do_open_kernel(kp, (int)a3, (int)a4);
    }
    case 85: { /* readlink。
                 * fbdev 驱动（Xorg 的 fbdevhw）用 readlink("/sys/class/graphics/fb0")
                 * 解析设备名，我们没有 sysfs，之前直接 ENOENT 导致
                 * "No devices detected"。这里给这一条固定的 sysfs 链接即可。 */
        static const char ksys[] = "/sys/class/graphics/fb0";
        static const char ktgt[] = "../../devices/platform/hepu-fb/graphics/fb0";
        char kp[64];
        int i, same = 1;
        for (i = 0; i < 40; i++) {
            uint8_t c = 0;
            if (copy_from_user(&c, (const uint8_t *)(uintptr_t)(a1 + i), 1) != 0) { same = 0; break; }
            kp[i] = (char)c;
            if (!c) break;
        }
        if (same) { kp[i < 39 ? i : 39] = 0; }
        if (same) for (int k = 0; ; k++) {
            if (ksys[k] != kp[k]) { same = 0; break; }
            if (!ksys[k]) break;
        }
        if (same) {
            int n = (int)sizeof(ktgt) - 1;
            if (n > (int)a3) n = (int)a3;
            if (copy_to_user((void *)(uintptr_t)a2, ktgt, (unsigned long)n) != 0)
                return (uint64_t)(int64_t)-14;
            return (uint64_t)n;
        }
        return (uint64_t)syscall64_dispatch(SYS_LNX64_READLINK, a1, a2, a3, 0, 0, 0);
    }
    case 163: /* mremap：glibc 堆收缩/扩张用，Xorg 的 malloc 大树会碰 */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_MREMAP, a1, a2, a3, a4, a5, 0);
    case 7:   /* waitpid(pid, status, options) */
        return (uint64_t)syscall64_dispatch(SYS_WAIT4, a1, a2, a3, 0, 0, 0);
    case 114: /* wait4 */
        return (uint64_t)syscall64_dispatch(SYS_WAIT4, a1, a2, a3, a4, 0, 0);
    case 284: { /* waitid(which, id, infop, options) */
        extern int64_t sys_waitid32(int, int, uint64_t, int);
        return (uint64_t)sys_waitid32((int)a1, (int)a2, a3, (int)a4);
    }
    case 37:  /* kill(pid, sig) */
        return (uint64_t)syscall64_dispatch(SYS_KILL, a1, a2, 0, 0, 0, 0);
    case 120: { /* clone：CLONE_VM 才是 pthread 线程；否则是 fork 类子进程 */
        int cflags = (int)a1;
        /* 只有带 CLONE_THREAD 的 clone(CLONE_VM) 才是 pthread 线程。
         * glibc 2.35 的 posix_spawn/vfork 走 clone(CLONE_VM|CLONE_VFORK|SIGCHLD)
         * （flags=0x4111，不带 CLONE_THREAD）：子进程在新栈上跑 __spawni 后
         * execve，父进程会立刻 munmap 这段临时栈。把这种 clone 当 uthread
         * 会让子线程踩进已 unmap 的栈（实测 #PF CR2=栈顶）——按 fork 类
         * 子进程处理：复制地址空间，子进程在新栈上返回 0 继续执行 clone 包装器。 */
        if (a2 == 0 || !(cflags & 0x10000 /* CLONE_THREAD */)) {
            extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
            uint64_t old_esp = (uint64_t)(uint32_t)f->esp;
            uint64_t cstack = (uint64_t)(uint32_t)a2;
            if (cstack) syscall64_set_pcpu_user_ctx(f->eip, cstack, f->eflags);
            uint64_t cr = (uint64_t)syscall64_dispatch(SYS_FORK, 0, 0, 0, 0, 0, 0);
            if (cstack) syscall64_set_pcpu_user_ctx(f->eip, old_esp, f->eflags);
            return cr;
        }
        extern int uthread_create32(int, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
        extern int user_process_clone_track(int);
        extern int user_process_current_slot(void);
        extern void uthread_set_clear_tid(int, uint64_t);
        extern uint64_t syscall64_pcpu_ret_rip(void);
        extern int copy_to_user(void *, const void *, unsigned long);
        int flags = (int)a1;
        uint64_t stack = (uint64_t)(uint32_t)a2;
        uint64_t gsbase = 0;
        if (flags & 0x00080000 /* CLONE_SETTLS */) {
            uint32_t ud[4];
            if (a4 && copy_from_user(ud, (const void *)(uintptr_t)a4, sizeof(ud)) == 0)
                gsbase = ud[1];
        } else {
            uint32_t lo, hi;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000102));
            gsbase = ((uint64_t)hi << 32) | lo;
        }
        int slot = user_process_current_slot();
        { static int dbgc; if (dbgc++ < 40)
            vga_printf("[120DBG] flags=%x stack=%x a3=%x a4=%x a5=%x eip=%x\n",
                       (unsigned)flags, (unsigned)(uint32_t)a2, (unsigned)(uint32_t)a3,
                       (unsigned)(uint32_t)a4, (unsigned)(uint32_t)a5, (unsigned)(uint32_t)f->eip); }
        /* i386 clone 的返回点就是 int 0x80 的下一条指令（f->eip）；per-CPU
         * 的 syscall_ret_rip 只服务 64 位 syscall 入口，这里取到的是旧值。 */
        int tid = uthread_create32(slot, (uint64_t)(uint32_t)f->eip, stack, gsbase,
                                   f->rbp, f->rdi, f->rsi, f->rdx, f->rcx, f->rbx,
                                   f->cs, f->ss);
        if (tid < 0) {
            vga_printf("[120FAIL] uthread slots exhausted, slot=%d\n", slot);
            return (uint64_t)(int64_t)-11; /* EAGAIN */
        }
        { extern int copy_from_user(void *, const void *, unsigned long);
          uint32_t sw[4] = {0,0,0,0};
          copy_from_user(sw, (const void *)(uintptr_t)(uint32_t)stack, sizeof(sw));
          uint32_t pd = sw[3], sr = 0, sa = 0, t10 = 0, t14 = 0;
          copy_from_user(&sr, (const void *)(uintptr_t)(pd + 0x234), 4);
          copy_from_user(&sa, (const void *)(uintptr_t)(pd + 0x238), 4);
          copy_from_user(&t10, (const void *)(uintptr_t)(pd + 0x10), 4);
          copy_from_user(&t14, (const void *)(uintptr_t)(pd + 0x14), 4);
          vga_printf("[120CL] tid=%d rip=%x rsp=%x w=%x,%x,%x,%x pd234=%x pd238=%x t10=%x t14=%x\n", tid,
                     (unsigned)(uint32_t)f->eip, (unsigned)(uint32_t)stack,
                     sw[0], sw[1], sw[2], sw[3], sr, sa, t10, t14); }
        if ((flags & 0x00200000 /* CLONE_CHILD_CLEARTID */) && a5)
            uthread_set_clear_tid(tid, (uint64_t)(uint32_t)a5);
        user_process_clone_track(tid);
        if ((flags & 0x00100000 /* CLONE_PARENT_SETTID */) && a3) {
            int v = tid;
            copy_to_user((void *)(uintptr_t)(uint32_t)a3, &v, sizeof(int));
        }
        if ((flags & 0x01000000 /* CLONE_CHILD_SETTID */) && a5) {
            int v = tid;
            copy_to_user((void *)(uintptr_t)(uint32_t)a5, &v, sizeof(int));
        }
        return (uint64_t)(int64_t)tid;
    }
    case 2:   /* fork：Xorg 起 xkbcomp 就靠它（fork + exec + 管道） */
        return (uint64_t)syscall64_dispatch(SYS_FORK, 0, 0, 0, 0, 0, 0);
    case 190: /* vfork：glibc 的 posix_spawn 会试这个 */
        return (uint64_t)syscall64_dispatch(SYS_FORK, 0, 0, 0, 0, 0, 0);
    case 64:  /* getppid：我们没有父进程概念，回 1 让 glibc 拿到非零值 */
        return 1;
    case 140: { /* _llseek：i386 老式 64 位定位 (fd, hi, lo, *result, whence) */
        int64_t offv = ((int64_t)(int32_t)a2 << 32) | (uint64_t)(uint32_t)a3;
        int64_t r = syscall64_dispatch(SYS_LSEEK, a1, (uint64_t)offv, a5, 0, 0, 0);
        if (r >= 0 && a4) {
            uint32_t out[2] = { (uint32_t)((uint64_t)r & 0xFFFFFFFFu),
                                (uint32_t)((uint64_t)r >> 32) };
            if (copy_to_user((void *)(uintptr_t)a4, out, sizeof(out))) return (uint64_t)(int64_t)-14;
        }
        return (uint64_t)r;
    }
    case 209: /* getdents（老格式） */
    case 220: /* getdents64 */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_GETDENTS, a1, a2, a3, 0, 0, 0);
    case 221: /* fcntl64：glibc 的 fcntl 在 i386 上走这个号 */
        return (uint64_t)syscall64_dispatch(SYS_FCNTL, a1, a2, a3, 0, 0, 0);
    case 254: /* epoll_create（老号，size 被忽略） */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_EPOLL_CREATE, 0, 0, 0, 0, 0, 0);
    case 255: { /* epoll_ctl（老号） */
        extern int64_t epoll64_ctl32(int epfd, int op, int fd, uint64_t user_event);
        return (uint64_t)epoll64_ctl32((int)a1, (int)a2, (int)a3, (uint64_t)a4);
    }
    case 256: { /* epoll_wait（老号）：多线程时用 uthread 休眠让出 CPU。
                 * steamcmd 的 32 位事件线程会以 timeout=-1 调 epoll_wait，
                 * 若在内核里直接返回 0 会形成无事件忙等，且内核态 tick 不会
                 * 轮转 uthread，其它工作线程被饿死。这里非阻塞探测一次，
                 * 无事件就把当前 uthread 置 UT_SLEEPING 切到 READY 兄弟，
                 * 10ms 后再被 tick 轮转回来（返回 0 由调用方重试）。 */
        extern int64_t epoll64_wait32(int epfd, uint64_t user_events, int maxevents, int timeout_ms);
        extern uint64_t pit64_get_ms(void);
        extern int uthread_has_siblings(void);
        extern int uthread_sleep_current32(uint64_t *, uint64_t, uint64_t *);
        extern int64_t hepu_kernel_sleep_ms(uint64_t);
        int epfd = (int)a1, maxev = (int)a3, timeout = (int)a4;
        uint64_t ue = (uint64_t)a2;
        if (timeout == 0)
            return (uint64_t)epoll64_wait32(epfd, ue, maxev, 0);
        uint64_t start = pit64_get_ms();
        for (;;) {
            int64_t rc = epoll64_wait32(epfd, ue, maxev, 0);
            if (rc != 0) return (uint64_t)rc;
            uint64_t elapsed = pit64_get_ms() - start;
            if (timeout > 0 && elapsed >= (uint64_t)timeout) return 0;
            if (!uthread_has_siblings()) {
                if (timeout < 0)
                    return (uint64_t)epoll64_wait32(epfd, ue, maxev, -1);
                uint64_t rem = (uint64_t)timeout - elapsed;
                int r = rem > 0x7fffffffULL ? 0x7fffffff : (int)rem;
                return (uint64_t)epoll64_wait32(epfd, ue, maxev, r);
            }
            uint64_t slice = 10;
            if (timeout > 0) {
                uint64_t rem = (uint64_t)timeout - elapsed;
                if (rem < slice) slice = rem;
            }
            uint64_t out_rax = 0;
            if (uthread_sleep_current32((uint64_t *)f, slice, &out_rax)) return out_rax;
            hepu_kernel_sleep_ms(1);
        }
    }
    case 102: { /* socketcall：i386 把 socket/bind/listen/accept 全塞进这个号 */
        uint32_t call = (uint32_t)a1;
        uint32_t nw = 3;
        if (call == 4 || call == 13) nw = 2;
        else if (call == 9 || call == 10) nw = 4;
        else if (call == 11 || call == 12) nw = 6;
        else if (call == 14 || call == 15) nw = 5;
        uint32_t g[6] = {0, 0, 0, 0, 0, 0};
        if (a2 && copy_from_user(g, (const void *)(uintptr_t)a2, nw * 4) != 0)
            return (uint64_t)(int64_t)-14;
        int64_t rr = -38;
        switch (call) {
        case 1:  rr = syscall64_dispatch(SYS_SOCKET, g[0], g[1], g[2], 0, 0, 0); break;
        case 2:  rr = syscall64_dispatch(SYS_BIND, g[0], g[1], g[2], 0, 0, 0); break;
        case 3:  rr = syscall64_dispatch(SYS_CONNECT, g[0], g[1], g[2], 0, 0, 0); break;
        case 4:  rr = syscall64_dispatch(SYS_LISTEN, g[0], g[1], 0, 0, 0, 0); break;
        case 5:  rr = syscall64_dispatch(SYS_ACCEPT, g[0], g[1], g[2], 0, 0, 0); break;
        case 6:  rr = syscall64_dispatch(140, g[0], g[1], g[2], 0, 0, 0); break;
        case 7:  rr = syscall64_dispatch(141, g[0], g[1], g[2], 0, 0, 0); break;
        case 8:  rr = syscall64_dispatch(SYS_LNX64_SOCKETPAIR, g[0], g[1], g[2], g[3], 0, 0); break;
        case 9:  rr = syscall64_dispatch(143, g[0], g[1], g[2], g[3], 0, 0); break;
        case 10: rr = syscall64_dispatch(144, g[0], g[1], g[2], g[3], 0, 0); break;
        case 11: rr = syscall64_dispatch(143, g[0], g[1], g[2], g[3], g[4], g[5]); break;
        case 12: rr = syscall64_dispatch(144, g[0], g[1], g[2], g[3], g[4], g[5]); break;
        case 13: rr = syscall64_dispatch(145, g[0], g[1], 0, 0, 0, 0); break;
        case 14: rr = syscall64_dispatch(SYS_LNX64_SETSOCKOPT, g[0], g[1], g[2], g[3], g[4], 0); break;
        case 15: rr = syscall64_dispatch(SYS_LNX64_GETSOCKOPT, g[0], g[1], g[2], g[3], g[4], 0); break;
        case 16: rr = i386_sendmsg((int)g[0], (uint32_t)g[1], (int)g[2]); break;
        case 17: rr = i386_recvmsg((int)g[0], (uint32_t)g[1], (int)g[2]); break;
        default: return (uint64_t)(int64_t)-38;
        }
        return (uint64_t)rr;
    }
    case 266:  /* clock_getres */
    case 406:  /* clock_getres_time64 */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_CLOCK_GETRES, a1, a2, 0, 0, 0, 0);
    case 20:  /* getpid */
        return (uint64_t)syscall64_dispatch(SYS_GETPID, 0, 0, 0, 0, 0, 0);
    case 65:  /* getpgrp：我们没有进程组概念，回 pid 即可 */
        return (uint64_t)syscall64_dispatch(SYS_GETPID, 0, 0, 0, 0, 0, 0);
    case 9:   /* link：Xorg 用它在 /tmp 里原子放置 .X0-lock */
        return (uint64_t)syscall64_dispatch(SYS_LINK, a1, a2, 0, 0, 0, 0);
    case 175: /* rt_sigprocmask：图形程序普遍只用来屏蔽/恢复，v1 不投递信号 */
        return 0;
    case 60:  /* umask：不影响后续行为（我们建文件固定 0644/0755），回旧值 022 */
        return 022;
    case 94: { /* fchmod(fd, mode)：i386 号 94 不是 ftruncate64，而是 fchmod。
                * 以前误把它当 ftruncate64 且非 0 长度直接 -EINVAL，steamcmd
                * 给新解包文件 fchmod(0755) 静默失败，更新完的可执行文件全是 0644。 */
        extern int64_t syscall64_chmod_kpath(const char *, int);
        char path[256];
        if (fs_fd_get_path((int)a1, path, sizeof(path)) != 0)
            return (uint64_t)(int64_t)-9;
        int64_t cr = syscall64_chmod_kpath(path, (int)a2);
        return (uint64_t)(cr < 0 ? (int64_t)-1 : 0);
    }
    case 93: { /* ftruncate(fd, len)：现在支持增长/缩短；steamcmd 下载预分配会用到 */
        extern int64_t fs_do_ftruncate(int, uint64_t);
        return (uint64_t)fs_do_ftruncate((int)a1, (uint64_t)(uint32_t)a2);
    }
    case 194: { /* ftruncate64(fd, len_lo, len_hi) */
        extern int64_t fs_do_ftruncate(int, uint64_t);
        uint64_t len = ((uint64_t)(uint32_t)a3 << 32) | (uint32_t)a2;
        return (uint64_t)fs_do_ftruncate((int)a1, len);
    }
    case 10:  /* unlink：Xorg 启动时清 /tmp/.X0-lock 之类的陈旧文件 */
        return (uint64_t)syscall64_dispatch(SYS_UNLINK, a1, 0, 0, 0, 0, 0);
    case 268: { /* statfs64：i386 struct statfs64 是 84 字节：
                 * u32 f_type@0, u32 f_bsize@4, u64 f_blocks@8, u64 f_bfree@16,
                 * u64 f_bavail@24, u64 f_files@32, u64 f_ffree@40,
                 * fsid@48(u64), u32 f_namelen@56, u32 f_frsize@60,
                 * u32 f_flags@64, u32 f_spare[4]@68..84。
                 * 旧实现把 64 位字段按 32 位偏移写，f_blocks 变成 0xEA60_00010000
                 * 的垃圾，steamcmd 新版 statvfs 溢出并误判「剩余空间不足 250MB」。 */
        uint8_t tmp[84];
        extern int ext2_64_get_fs_info_ex(uint64_t *, uint64_t *, uint32_t *,
                                          uint64_t *, uint64_t *, uint32_t *, char *);
        uint64_t tb = 0, fb = 0, ti = 0, fi = 0; uint32_t bs = 4096, ng = 0; char vn[16];
        if (ext2_64_get_fs_info_ex(&tb, &fb, &bs, &ti, &fi, &ng, vn) != 0) {
            tb = 262144ULL; fb = 131072ULL; ti = 65536ULL; fi = 60000ULL; bs = 4096;
        }
        for (int i = 0; i < 84; i++) tmp[i] = 0;
        *(uint32_t *)(tmp + 0)  = 0xEF53u;          /* f_type */
        *(uint32_t *)(tmp + 4)  = bs;               /* f_bsize: 实际 ext2 块大小 */
        *(uint64_t *)(tmp + 8)  = tb;               /* f_blocks: 实际容量 */
        *(uint64_t *)(tmp + 16) = fb;               /* f_bfree: 实际剩余 */
        *(uint64_t *)(tmp + 24) = fb;               /* f_bavail */
        *(uint64_t *)(tmp + 32) = ti;               /* f_files */
        *(uint64_t *)(tmp + 40) = fi;               /* f_ffree */
        *(uint64_t *)(tmp + 48) = 0x01021994ULL;    /* f_fsid */
        *(uint32_t *)(tmp + 56) = 255u;             /* f_namelen */
        *(uint32_t *)(tmp + 60) = bs;               /* f_frsize */
        /* i386 statfs64(path, sz, buf)：输出缓冲在 a3，a2 是结构体大小。 */
        uint64_t n = ((uint64_t)a2 < 84 ? (uint64_t)a2 : 84);
        if (copy_to_user((void *)(uintptr_t)a3, tmp, n) != 0) return -14;
        return 0;
    }
    case 99: { /* statfs（旧 32 位布局，64 字节）：按 statfs64 的 32 位截断版填。
                 * 部分程序（statvfs32 回退路径）会走这里。 */
        uint8_t tmp[64];
        extern int ext2_64_get_fs_info(uint64_t *, uint64_t *, uint32_t *);
        uint64_t tb = 0, fb = 0; uint32_t bs = 4096;
        if (ext2_64_get_fs_info(&tb, &fb, &bs) != 0) { tb = 262144; fb = 131072; bs = 4096; }
        for (int i = 0; i < 64; i++) tmp[i] = 0;
        *(uint32_t *)(tmp + 0)  = 0xEF53u;
        *(uint32_t *)(tmp + 4)  = bs;
        *(uint32_t *)(tmp + 8)  = (uint32_t)tb;
        *(uint32_t *)(tmp + 12) = (uint32_t)fb;
        *(uint32_t *)(tmp + 16) = (uint32_t)fb;
        *(uint32_t *)(tmp + 20) = 65536u;
        *(uint32_t *)(tmp + 24) = 60000u;
        *(uint32_t *)(tmp + 28) = 0x01021994u;
        *(uint32_t *)(tmp + 36) = 255u;
        *(uint32_t *)(tmp + 40) = bs;
        if (copy_to_user((void *)(uintptr_t)a2, tmp, sizeof(tmp)) != 0) return -14;
        return 0;
    }
    case 269: { /* fstatfs64(fd, sz, buf)：与 statfs64 输出一致 */
        uint8_t tmp[84];
        extern int ext2_64_get_fs_info_ex(uint64_t *, uint64_t *, uint32_t *,
                                          uint64_t *, uint64_t *, uint32_t *, char *);
        uint64_t tb = 0, fb = 0, ti = 0, fi = 0; uint32_t bs = 4096, ng = 0; char vn[16];
        if (ext2_64_get_fs_info_ex(&tb, &fb, &bs, &ti, &fi, &ng, vn) != 0) {
            tb = 262144ULL; fb = 131072ULL; ti = 65536ULL; fi = 60000ULL; bs = 4096;
        }
        for (int i = 0; i < 84; i++) tmp[i] = 0;
        *(uint32_t *)(tmp + 0)  = 0xEF53u;
        *(uint32_t *)(tmp + 4)  = bs;
        *(uint64_t *)(tmp + 8)  = tb;
        *(uint64_t *)(tmp + 16) = fb;
        *(uint64_t *)(tmp + 24) = fb;
        *(uint64_t *)(tmp + 32) = ti;
        *(uint64_t *)(tmp + 40) = fi;
        *(uint64_t *)(tmp + 48) = 0x01021994ULL;
        *(uint32_t *)(tmp + 56) = 255u;
        *(uint32_t *)(tmp + 60) = bs;
        uint64_t n = ((uint64_t)a2 < 84 ? (uint64_t)a2 : 84);
        if (copy_to_user((void *)(uintptr_t)a3, tmp, n) != 0) return -14;
        return 0;
    }
    case 40:  /* rmdir：steamcmd 清理 /tmp/dumpsNN 旧崩溃目录 */
        return (uint64_t)syscall64_dispatch(SYS_RMDIR, a1, 0, 0, 0, 0, 0);
    case 63:  /* dup2：posix_spawn 子进程把 stdout/stderr 重定向到 /logs/stderr.txt */
        return (uint64_t)syscall64_dispatch(SYS_DUP2, a1, a2, 0, 0, 0, 0);
    case 41:  /* dup */
        return (uint64_t)syscall64_dispatch(SYS_DUP, a1, 0, 0, 0, 0, 0);
    case 143: /* flock：advisory 文件锁，单进程/弱并发下直接成功即可 */
        return 0;
    case 148: /* fdatasync：根文件系统无脏页缓存，等价成功 */
        return 0;
    case 116: { /* sysinfo：steamcmd 启动探测内存；填 32 位 sysinfo 结构 */
        uint32_t si[16]; int i; for (i=0;i<16;i++) si[i]=0;
        extern uint64_t pit64_get_ticks(void);
        si[0] = (uint32_t)(pit64_get_ticks()/100); /* uptime 秒 */
        si[2] = 1024u*1024u*1024u/4096u; si[3] = 768u*1024u*1024u/4096u; /* total/free in mem_unit */
        si[9] = 8; /* procs */
        si[11] = 1024u*1024u*1024u/4096u; si[12] = 768u*1024u*1024u/4096u;
        si[13] = 4096; /* mem_unit */
        if (copy_to_user((void*)(uintptr_t)a1, si, sizeof(si)) != 0) return (uint64_t)(int64_t)-14;
        return 0;
    }
    case 117: { /* ipc：i386 SysV 信号量，实现在 sysv_sem.c
                 * call=2 semget / 3 semctl / 4 semtimedop / 1 semop。
                 * 旧空桩让 semop 永远成功或 -ENOSYS，Steam 工作线程
                 * 在 std::function 赋值前就继续执行 -> bad_function_call。
                 * 阻塞 semop 会挂起当前 32 位线程并切到兄弟线程，唤醒后
                 * 从保存的 int80 帧重入重试。 */
        extern int64_t sysv_sem_ipc(uint32_t call, uint32_t first,
                                    uint32_t second, uint32_t third,
                                    uint64_t ptr, uint64_t fifth,
                                    uint64_t *frame, uint64_t *out_rax,
                                    int *switched);
        uint64_t out_rax = 0;
        int switched = 0;
        int64_t rv = sysv_sem_ipc((uint32_t)a1, (uint32_t)a2,
                                  (uint32_t)a3, (uint32_t)a4, a5, a6,
                                  (uint64_t *)f, &out_rax, &switched);
        if (switched) return out_rax;
        return (uint64_t)rv;
    }
    case 323: { /* eventfd(initval) */
        extern int64_t eventfd64_create(int initval, int flags);
        return (uint64_t)eventfd64_create((int)a1, 0);
    }
    case 328: { /* eventfd2(initval, flags)：Steam completionportmanager_posix
                 * 用 eventfd 作为异步 I/O 完成端口 m_nPostFd；缺它直接
                 * ENOSYS -> m_nPostFd=-1 -> HTTP 完成回调永远不派发，
                 * 表现为 TLS 握手完成却报 needs to be online。 */
        extern int64_t eventfd64_create(int initval, int flags);
        return (uint64_t)eventfd64_create((int)a1, (int)a2);
    }
    case 439: { /* faccessat2(dirfd, path, mode, flags)：glibc 2.35 的 access() */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, a2) < 0) return (uint64_t)(int64_t)-14;
        return (uint64_t)syscall64_dispatch(SYS_ACCESS, (uint64_t)(uintptr_t)kp, a3, 0, 0, 0, 0);
    }
    case 329: { /* epoll_create1 */
        extern int64_t epoll64_create(int flags);
        return (uint64_t)epoll64_create((int)a1);
    }
    case 330: { /* epoll_ctl：i386 epoll_event 12 字节 */
        extern int64_t epoll64_ctl32(int epfd, int op, int fd, uint64_t user_event);
        return (uint64_t)epoll64_ctl32((int)a1, (int)a2, (int)a3, (uint64_t)a4);
    }
    case 42:  /* pipe：旧式不带 flags 的管道 */
    case 331: /* pipe2：i386 号；之前误标成 epoll_wait，glibc 2.35 的 pipe() 走这里 */
        return (uint64_t)syscall64_dispatch(SYS_PIPE2, a1, a2, 0, 0, 0, 0);
    case 172: { /* prctl：Xorg/glibc 启动早期会调 PR_SET_NAME、PR_SET_DUMPABLE、
                 * PR_SET_PDEATHSIG 之类的自描述调用，语义上不影响功能。这里
                 * 只认「可以安全假装成功」的几个选项，未知选项返回 EINVAL，
                 * 避免把真正需要的语义（比如 PR_SET_SECCOMP）静默吃掉。 */
        uint32_t opt = (uint32_t)a1;
        if (opt == 15 /* PR_SET_NAME */ || opt == 16 /* PR_GET_NAME */ ||
            opt == 4 /* PR_SET_DUMPABLE */ || opt == 3 /* PR_GET_DUMPABLE */ ||
            opt == 1 /* PR_SET_PDEATHSIG */ || opt == 2 /* PR_GET_PDEATHSIG */ ||
            opt == 24 /* PR_SET_TIMERSLACK */ || opt == 25 /* PR_GET_TIMERSLACK */)
            return 0;
        return (uint64_t)(int64_t)-22;
    }
    case 384: /* arch_prctl（i386 上后加的号，glibc 用来设 CPUID/GS 相关状态） */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_ARCH_PRCTL, a1, a2, 0, 0, 0, 0);
    /* i386 自 Linux 4.3 起的直连网络 syscall（359..373），glibc 2.35 的
     * socket()/bind() 等可能绕过 socketcall(102) 直接走这些号。 */
    case 359: return (uint64_t)syscall64_dispatch(SYS_SOCKET, a1, a2, a3, 0, 0, 0);
    case 360: return (uint64_t)syscall64_dispatch(SYS_LNX64_SOCKETPAIR, a1, a2, a3, a4, 0, 0);
    case 361: return (uint64_t)syscall64_dispatch(SYS_BIND, a1, a2, a3, 0, 0, 0);
    case 362: return (uint64_t)syscall64_dispatch(SYS_CONNECT, a1, a2, a3, 0, 0, 0);
    case 363: return (uint64_t)syscall64_dispatch(SYS_LISTEN, a1, a2, 0, 0, 0, 0);
    case 364: return (uint64_t)syscall64_dispatch(SYS_ACCEPT, a1, a2, a3, 0, 0, 0);
    case 365: return (uint64_t)syscall64_dispatch(SYS_LNX64_GETSOCKOPT, a1, a2, a3, a4, a5, 0);
    case 366: return (uint64_t)syscall64_dispatch(SYS_LNX64_SETSOCKOPT, a1, a2, a3, a4, a5, 0);
    case 367: return (uint64_t)syscall64_dispatch(140, a1, a2, a3, 0, 0, 0);
    case 368: return (uint64_t)syscall64_dispatch(141, a1, a2, a3, 0, 0, 0);
    case 369: return (uint64_t)syscall64_dispatch(143, a1, a2, a3, a4, a5, a6);
    case 370: return (uint64_t)i386_sendmsg((int)a1, (uint32_t)a2, (int)a3);
    case 371: return (uint64_t)syscall64_dispatch(144, a1, a2, a3, a4, a5, a6);
    case 372: return (uint64_t)i386_recvmsg((int)a1, (uint32_t)a2, (int)a3);
    case 373: return (uint64_t)syscall64_dispatch(145, a1, a2, 0, 0, 0, 0);
    default:
        vga_puts("[INT80] unhandled i386 syscall ");
        vga_put_hex((uint64_t)nr);
        vga_puts(" eip=");
        vga_put_hex((uint64_t)f->eip);
        vga_puts("\n");
        return (uint64_t)(int64_t)-38;  /* -ENOSYS */
    }
}

