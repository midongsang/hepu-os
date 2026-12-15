/* M1-06: i386 int 0x80 的 C 侧分发。
 *
 * 只做「i386 Linux 号 → Hepu 原生号」的显式映射，然后复用统一的
 * syscall64_dispatch。这里不碰兼容层的 compat_gate：那条路径按
 * ENV_LINUX_COMPAT 翻译 x86_64 Linux 号，和 i386 号表不是一套。
 */
#include <stdint.h>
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
extern void vga_put_hex(uint64_t v);
extern int copy_user_path(char *dst, int cap, const char *user_path);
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
static int i386_nanosleep(uint32_t req, uint32_t rem)
{
    extern int64_t hepu_kernel_sleep_ms(uint64_t ms);
    (void)rem;
    if (req < 0x40000000u || req >= 0x80000000u) return -14; /* EFAULT */
    uint32_t ts[2];
    if (copy_from_user(ts, (const void *)(uintptr_t)req, sizeof(ts)) != 0) return -14;
    if (ts[1] >= 1000000000u) return -22;                    /* EINVAL */
    uint64_t ms = (uint64_t)ts[0] * 1000ULL + (ts[1] + 999999u) / 1000000u;
    return (int)hepu_kernel_sleep_ms(ms);
}

/* clock_nanosleep（i386 267）：glibc 2.17 之后 nanosleep() 直接用这个号，
 * 不再走 162。参数 (clockid, flags, req, rem)。这里只支持相对睡眠，
 * TIMER_ABSTIME(1) 时用当前时钟减去目标算出剩余。 */
static int i386_clock_nanosleep(uint32_t clk, uint32_t flags,
                                uint32_t req, uint32_t rem)
{
    (void)rem;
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
        if (sec < now_s) return 0;
        if (sec == now_s) {
            if (nsec <= now_ns) return 0;
            nsec -= now_ns; sec = 0;
        } else {
            sec -= now_s;
            if (nsec >= now_ns) nsec -= now_ns;
            else { sec -= 1; nsec = 1000000000ULL + nsec - now_ns; }
        }
    }
    uint64_t ms = sec * 1000ULL + (nsec + 999999u) / 1000000u;
    extern int64_t hepu_kernel_sleep_ms(uint64_t ms2);
    return (int)hepu_kernel_sleep_ms(ms);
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

uint64_t int80_dispatch_c(int80_frame_t *f)
{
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
        syscall64_dispatch(SYS_EXIT, a1, 0, 0, 0, 0, 0);
        return 0;                       /* 不会到达 */
    case 3:  /* read */
        return (uint64_t)syscall64_dispatch(SYS_READ, a1, a2, a3, 0, 0, 0);
    case 4:  /* write */
        return (uint64_t)syscall64_dispatch(SYS_WRITE, a1, a2, a3, 0, 0, 0);
    case 5: { /* open */
        return (uint64_t)syscall64_dispatch(SYS_OPEN, a1, a2, a3, 0, 0, 0);
    }
        return (uint64_t)syscall64_dispatch(SYS_OPEN, a1, a2, a3, 0, 0, 0);
    case 33: /* access */
        return (uint64_t)syscall64_dispatch(SYS_ACCESS, a1, a2, 0, 0, 0, 0);
    case 91: /* munmap */
        return (uint64_t)syscall64_dispatch(SYS_MUNMAP, a1, a2, 0, 0, 0, 0);
    case 125: /* mprotect */
        return (uint64_t)syscall64_dispatch(SYS_MPROTECT, a1, a2, a3, 0, 0, 0);
    case 192: { /* mmap2：offset 以页为单位（pgoffset << 12） */
        int64_t r = syscall64_dispatch(SYS_MMAP, a1, a2, a3, a4, a5,
                                       (int64_t)((uint64_t)a6 << 12));
        { static int dbg; extern void vga_puts(const char*); extern void vga_put_hex(uint64_t);
          if (dbg < 12) { dbg++;
            vga_puts("[MMAP2] addr="); vga_put_hex((uint64_t)a1);
            vga_puts(" len="); vga_put_hex((uint64_t)a2);
            vga_puts(" prot="); vga_put_hex((uint64_t)a3);
            vga_puts(" flags="); vga_put_hex((uint64_t)a4);
            vga_puts(" -> "); vga_put_hex((uint64_t)r); vga_puts("\n"); } }
        return (uint64_t)r;
    }
    case 191: { /* ugetrlimit：i386 glibc 的 getrlimit 回退 */
        uint32_t inf[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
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
        /* (clockid, flags, req_timespec32, rem_timespec32) */
        return (uint64_t)i386_clock_nanosleep((uint32_t)a1, (uint32_t)a2,
                                              (uint32_t)a3, (uint32_t)a4);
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
    case 240: /* futex */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_FUTEX, a1, a2, a3, a4, a5, 0);
    case 258: /* set_tid_address */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_SET_TID, a1, 0, 0, 0, 0, 0);
    case 180: /* pread64：i386 的 offset 拆在 esi(pos_l)/edi(pos_h) */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_PREAD, a1, a2, a3,
                                            (int64_t)((uint64_t)a4 | ((uint64_t)a5 << 32)),
                                            0, 0);
    case 6:  /* close */
        return (uint64_t)syscall64_dispatch(SYS_CLOSE, a1, 0, 0, 0, 0, 0);
    case 162: /* nanosleep：i386 是 8 字节 timespec，必须走 32 位转换 */
        return (uint64_t)(int64_t)i386_nanosleep((uint32_t)a1, (uint32_t)a2);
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
        syscall64_dispatch(SYS_EXIT_GROUP, a1, 0, 0, 0, 0, 0);
        return 0;
    case 300: { /* fstatat64：i386 struct stat64 与内核 64 位 struct stat 布局不同，
                   不能直接让 native 处理器写 144 字节（会越界且字段全错）。 */
        char kpath[256];
        if (i386_build_at_path(kpath, sizeof(kpath), (int)a1, (uint64_t)a2) < 0) {
            vga_puts("[INT80] fstatat EFAULT path ptr="); vga_put_hex((uint64_t)a2);
            vga_puts(" buf="); vga_put_hex((uint64_t)a3); vga_puts("\n");
            return (uint64_t)(int64_t)-14;
        }
        uint32_t sz = 0, ino = 0; uint8_t isdir = 0;
        if (ext2_64_stat_ino(kpath, &sz, &isdir, &ino) != 0) {
            vga_puts("[INT80] fstatat miss: "); vga_puts(kpath); vga_puts("\n");
            return (uint64_t)(int64_t)-2;
        }
        uint8_t st[96];
        for (int i = 0; i < 96; i++) st[i] = 0;
        *(uint32_t *)(st + 0)  = 1;                    /* st_dev */
        *(uint32_t *)(st + 8)  = ino;                  /* __st_ino */
        *(uint32_t *)(st + 12) = isdir ? 0040755 : 0100644; /* st_mode */
        *(uint32_t *)(st + 16) = 1;                    /* st_nlink */
        *(uint32_t *)(st + 20) = 0;                    /* st_uid */
        *(uint32_t *)(st + 24) = 0;                    /* st_gid */
        *(uint64_t *)(st + 36) = sz;                   /* st_size (off64) */
        *(uint32_t *)(st + 44) = 4096;                 /* st_blksize */
        *(uint64_t *)(st + 80) = ino;                  /* st_ino (64) */
        if (copy_to_user((void *)(uintptr_t)a3, st, sizeof(st)) != 0) {
            vga_puts("[INT80] fstatat EFAULT copyout buf="); vga_put_hex((uint64_t)a3); vga_puts("\n");
            return (uint64_t)(int64_t)-14;
        }
        return 0;
    }
    case 383: { /* statx：结构固定 256 字节（所有架构同一 ABI）。
                 * 目前只填 BASIC_STATS，时间戳留 0 —— 与 fstatat64 的口径一致。 */
        char kp[256];
        if (i386_build_at_path(kp, sizeof(kp), (int)a1, (uint64_t)a2) < 0)
            return (uint64_t)(int64_t)-14;
        uint32_t sz = 0, ino = 0; uint8_t isdir = 0;
        if (ext2_64_stat_ino(kp, &sz, &isdir, &ino) != 0)
            return (uint64_t)(int64_t)-2;
        uint8_t st[256];
        for (int i = 0; i < 256; i++) st[i] = 0;
        *(uint32_t *)(st + 0)   = 0x7ff;                      /* stx_mask */
        *(uint32_t *)(st + 4)   = 4096;                       /* stx_blksize */
        *(uint64_t *)(st + 8)   = 0;                          /* stx_attributes */
        *(uint32_t *)(st + 16)  = 1;                          /* stx_nlink */
        *(uint32_t *)(st + 20)  = 0;                          /* stx_uid */
        *(uint32_t *)(st + 24)  = 0;                          /* stx_gid */
        *(uint16_t *)(st + 28)  = (uint16_t)(isdir ? 0040755 : 0100644);
        *(uint64_t *)(st + 32)  = ino;                        /* stx_ino */
        *(uint64_t *)(st + 40)  = sz;                         /* stx_size */
        *(uint64_t *)(st + 48)  = (sz + 511) / 512;           /* stx_blocks */
        *(uint64_t *)(st + 56)  = 0;                          /* attributes_mask */
        *(uint32_t *)(st + 136) = 8;                          /* stx_dev_major */
        *(uint32_t *)(st + 140) = 0;                          /* stx_dev_minor */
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
    case 384: /* arch_prctl（i386 上后加的号，glibc 用来设 CPUID/GS 相关状态） */
        return (uint64_t)syscall64_dispatch(SYS_LNX64_ARCH_PRCTL, a1, a2, 0, 0, 0, 0);
    default:
        vga_puts("[INT80] unhandled i386 syscall ");
        vga_put_hex((uint64_t)nr);
        vga_puts(" eip=");
        vga_put_hex((uint64_t)f->eip);
        vga_puts("\n");
        return (uint64_t)(int64_t)-38;  /* -ENOSYS */
    }
}
