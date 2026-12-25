/* V0.57.4: 用户线程调度单元
 *
 * 背景（见 docs/status/FIXES_0_57_0.md §1.84、OPEN_BUGS SEC-20）：
 * 在此之前用户执行流不在任何调度表里，rip/rsp/rflags/GPR 没有保存槽位，
 * PIT 的 tick 只轮转 process64 的内核线程。本次把这个缺口补上：
 *
 *   1. 每条用户执行流对应一个 uthread_t，保存完整用户上下文；
 *   2. 用户态时钟中断（vector 0x40，帧里是原样的用户现场）直接读/写中断帧，
 *      完成"保存当前 → 选下一个 → 恢复"的轮转；
 *   3. 单线程进程永不被切换（只在同 owner 下 >=2 线程时轮转），
 *      所以现有用户的观感与行为不变。
 *
 * 上下文与中断帧一一对应。帧索引（entry_64.S IRQ_ENTRY 的 push 顺序）：
 *   0=r15 1=r14 2=r13 3=r12 4=r11 5=r10 6=r9 7=r8 8=rbp 9=rdi 10=rsi
 *   11=rdx 12=rcx 13=rbx 14=rax 15=ds 16=es 17=vector 18=error
 *   19=rip 20=cs 21=rflags 22=rsp 23=ss
 */
#include <stdint.h>
#include "smp.h"
#include "spinlock.h"
#include "hepu_smap.h"

#define MAX_UTHREADS 64
#define UT_FREE     0
#define UT_READY    1
#define UT_BLOCKED  2
#define UT_SLEEPING 3

typedef struct {
    int used;
    int owner;          /* 所属 user_process 槽位（共享页表的边界） */
    int tid;
    int state;
    uint64_t raw[15];   /* 帧 0..14：r15..rax，原样保存 */
    uint64_t rip, rflags, rsp, fsbase;
    uint64_t kstack_top;      /* 本线程的 syscall 内核栈顶（g_syscall_kstack_slot 是全局单值，
                                 父子共用同一个栈会互相踩，实测表现为随机 #PF） */
    /* V0.58.3: syscall 入口在 entry_64.S 里把 rcx/r11/用户栈写进三个全局
     * (g_syscall_ret_rip / g_syscall_ret_rflags / g_syscall_ustack_slot)。
     * 单核单线程时它们是"本条 syscall 的私有状态", 一旦这条 syscall 执行途中
     * 被时钟中断切走、另一条线程再进 syscall, 全局就被覆盖, 原线程 sysretq
     * 拿着别人的 RIP/RFLAGS/RSP 返回。随线程上下文一起记账即可消除共享。 */
    uint64_t sret_rip, sret_rflags, sustack;
    uint64_t clear_tid;   /* CLONE_CHILD_CLEARTID 的用户地址：退出时清零并唤醒 join */
    int is_main;          /* 1=owner 的主线程（bind_main），0=clone 出来的线程 */
    int home_cpu;         /* 线程所属进程主线程所在核（clone 时记录），远程只派往对侧核 */
    uint64_t cs, ss;      /* 32 位兼容线程必须恢复 compat 代码/栈段 */
    uint64_t gsbase;      /* i386 compat 的 TLS 基址（MSR_KERNEL_GS_BASE） */
    int compat32;
    uint64_t futex_addr; /* UT_BLOCKED: 等待的 futex 用户地址；0=非 futex */
    uint64_t futex_until; /* UT_BLOCKED: futex 绝对超时毫秒（0=无限） */
    uint32_t futex_bitset; /* UT_BLOCKED: futex 等待位掩码（WAIT_BITSET，默认全 1） */
    uint64_t sleep_until; /* UT_SLEEPING: 到期毫秒时间戳（pit64_get_ms 基准） */
    /* C2 spike：跨核执行记账。run_cpu=当前正在执行的核，-1=未在任何核上运行；
     * remote_cpu>=0=已交给该核的远程 uthread runner；remote_saved_rsp 是
     * runner 进入用户态前保存的内核栈恢复点（线程退出时切回 runner 循环）。 */
    int run_cpu;
    /* 该线程的私有内核栈当前是否仍被某核占用（含 futex hlt 等待、int80
     * 内核路径、远程执行）。只允许在真正切换离开其栈/释放槽位时清零；
     * offer/本地轮转候选选择必须检查它，防止同一 kstack 双跑覆盖帧。 */
    int stack_busy;
    int remote_cpu;
    uint64_t remote_saved_rsp;
    /* OPEN-C2-06 止血：调用过 epoll_wait 的线程固定本地轮转，不再 offer 到
     * AP 远程 runner（远程假唤醒/阻塞语义尚未实现，Xorg 输入线程在 AP 上
     * 收到假 -EINTR 会走进空指针异常分支）。 */
    int no_remote;
    /* SSE/FPU 现场：同进程线程在用户态 tick 直接切换，不经过进程切换的
     * context_switch_64；不按线程保存 xmm/ST 会让两条线程互相污染，
     * 表现为 steamcmd 偶发 manifest 校验失败等"偶发数字错误"。 */
    uint8_t fx_area[512] __attribute__((aligned(16)));
} uthread_t;

static uthread_t g_ut[MAX_UTHREADS];
/* C2 通用实现：g_ut[]、g_ut_cur[]、远程 offer/active 与 futex/exit 状态
 * 会被 BSP/AP 并发访问。按职责拆为两把短临界区锁（锁序固定
 * g_ut_lock -> g_remote_lock）：
 *   - g_ut_lock：线程槽表、当前线程索引、owner 时间片、futex/sleep 状态；
 *   - g_remote_lock：AP runner 状态机、offer/active/cancel/return_kind、
 *     远程计数与 runner 初始化标志（per-CPU runner 现场数组仅本核访问）。
 * 锁内不 hlt、不等待 IPI/shootdown、不做用户内存 copy；等待与上下文切换
 * 前后释放锁。内部 *_locked 函数要求调用方已持 g_ut_lock，不嵌套加锁。
 * 统计计数器使用原子读写，不占用调度锁。 */
static spinlock_t g_ut_lock;
static spinlock_t g_remote_lock;
static inline uint64_t ut_lock(void)
{
    return spinlock_lock_irqsave(&g_ut_lock);
}
static inline void ut_unlock(uint64_t flags)
{
    spinlock_unlock_irqrestore(&g_ut_lock, flags);
}
static inline uint64_t ut_remote_lock(void)
{
    return spinlock_lock_irqsave(&g_remote_lock);
}
static inline void ut_remote_unlock(uint64_t flags)
{
    spinlock_unlock_irqrestore(&g_remote_lock, flags);
}
static inline void ut_stat_inc(int *p)
{
    __atomic_add_fetch(p, 1, __ATOMIC_RELAXED);
}
static void ut_wake_expired_locked(void);
static int ut_futex_wake_bitset_locked(uint64_t uaddr, int n, uint32_t bitset);
/* SEC-02: 当前线程索引必须按核拆分。g_ut_cur 单值时，BSP 和 AP 的
 * 时钟 tick 会同时保存/恢复同一个索引，两个进程的 clone 线程互相
 * 覆盖上下文；实测子进程 6 条线程全部 created 后一条也不退出。 */
static int g_ut_cur[MAX_CPUS] = {-1,-1,-1,-1,-1,-1,-1,-1,
                                 -1,-1,-1,-1,-1,-1,-1,-1};
/* 本地轮转/阻塞切换时，旧线程的 stack_busy 不能在解锁前清零：解锁到
 * iretq 之间 CPU 仍在旧线程内核栈上取返回帧，BSP 若此刻把旧线程 offer
 * 到远程核，会直接踩坏这条正在被 iretq 读取的栈。把槽号挂到本核
 * pending，等下一次确实已运行在新栈上（timer tick 或再次切换）再清零。 */
static int g_ut_unbusy_pending[MAX_CPUS] = {-1,-1,-1,-1,-1,-1,-1,-1,
                                           -1,-1,-1,-1,-1,-1,-1,-1};
static int ut_cpu(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t c = smp_get_current_cpu();
    return c < MAX_CPUS ? (int)c : 0;
}

/* SMP2 下进程可能换核运行，g_ut_cur[c] 会保留上一颗核的线程索引。
 * owner 相同并不代表索引就是当前线程（同一进程有多条 clone 线程），
 * 直接把当前帧 ut_save() 进去会把别的线程的 RIP/RSP 写花。这里用
 * 用户 RSP 找最近的线程槽：clone 栈彼此分开，主线程栈也在独立区间，
 * 正常情况下误差远小于 64KB；找不到更近的就保留原索引，避免误切。 */
static uint64_t ut_rsp_dist(uint64_t a, uint64_t b)
{
    return (a > b) ? (a - b) : (b - a);
}

/* OPEN-M2-08-03：线程的保存 RIP 若已不在当前进程页表里（dlclose/munmap
 * 回收了库代码页，例如 llvmpipe worker 清理竞态），绝不能再把它恢复到
 * 用户态执行，否则下一次定时器 tick 就是用户态 #PF。这里在轮转前检查，
 * 已失效的线程槽直接摘掉（等价于内核终止该线程），让进程其余线程继续。 */
static int ut_rip_mapped(uint64_t rip)
{
    if (!rip) return 0;
    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_page_present(uint64_t pml4, uint64_t virt);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return 1;   /* 无隔离页表信息时不做判断，保持原行为 */
    return vmm64_page_present(pml4, rip & ~0xFFFULL);
}

/* 调用方须持 g_ut_lock。 */
/* 调用方持 g_ut_lock。CPU c 已经离开旧线程栈后，把它挂起的 busy 清零。 */
static void ut_flush_unbusy_locked(int c)
{
    if (c < 0 || c >= MAX_CPUS) return;
    int s = g_ut_unbusy_pending[c];
    g_ut_unbusy_pending[c] = -1;
    if (s >= 0 && s < MAX_UTHREADS && g_ut[s].used && g_ut_cur[c] != s)
        g_ut[s].stack_busy = 0;
}
/* 即将切离当前线程栈：先归还上一次挂起槽，再挂起当前槽。 */
static void ut_defer_unbusy_locked(int c, int slot)
{
    if (c < 0 || c >= MAX_CPUS) return;
    ut_flush_unbusy_locked(c);
    g_ut_unbusy_pending[c] = slot;
}

static int ut_sync_current(int c, int owner, uint64_t rsp)
{
    if (c < 0 || c >= MAX_CPUS) return -1;
    int cur = g_ut_cur[c];
    if (cur >= 0 && g_ut[cur].used && g_ut[cur].owner == owner &&
        g_ut[cur].rsp && rsp && ut_rsp_dist(g_ut[cur].rsp, rsp) <= 0x10000)
        return cur;

    int best = -1;
    uint64_t bestd = ~0ULL;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used || g_ut[i].owner != owner || !g_ut[i].rsp) continue;
        uint64_t d = ut_rsp_dist(g_ut[i].rsp, rsp);
        if (d < bestd) { bestd = d; best = i; }
    }
    if (best < 0) return -1;

    if (cur >= 0 && g_ut[cur].used && g_ut[cur].owner == owner && g_ut[cur].rsp) {
        uint64_t curd = ut_rsp_dist(g_ut[cur].rsp, rsp);
        if (curd <= bestd) return cur;
    }
    g_ut_cur[c] = best;
    return best;
}
void uthread_note_exit_redirect(int from_tid, int to_tid);
static int g_next_tid = 1000;

/* V0.58.2: 用户线程轮转时间片状态（按 owner 记账, 见 uthread_timer_tick） */
/* SEC-02: 时间片必须按 owner（用户进程槽）记账，不能按 CPU 记账。
 * 父进程阻塞 wait、子进程接管的这段时间里，调度器会在同一颗核上
 * 来回切 owner；按 CPU 记账时每次 owner 变化都把 slice 清零，子进程
 * 永远攒不满 10 个 tick，clone 线程就一条也轮不到。 */
#define MAX_UTHREAD_OWNERS 32
static int g_ut_owner_slice[MAX_UTHREAD_OWNERS];
/* owner 正在退出：禁止再把它的 READY 线程 offer 到 AP，否则 clear_owner
 * 等待取消期间 BSP tick 会反复重投该线程，活锁 3 秒后页表被提前释放。 */
static int g_ut_owner_exiting[MAX_UTHREAD_OWNERS];
static unsigned long g_ut_n2_ticks = 0;
static unsigned long g_ut_switches = 0;

/* C2 spike: 远程 uthread runner（仅 spike 探针 opt-in，避免影响其它门禁）。
 *
 * 设计边界：每颗 AP 至多一个 runner 内核线程；BSP 在时钟 tick 把同 owner 的
 * 一条 READY 线程 offer 给 runner（thread.remote_cpu=AP）；runner 切到该
 * owner 页表/FS/per-CPU syscall 栈后用 iretq 进入用户态，并在该线程运行的
 * 整个窗口内独占 AP（smp_timer_tick 跳过 process64_schedule）。线程在 AP
 * 退出时沿退出路径切回 runner 保存的内核栈，不返回原 syscall 路径。
 * 该机制只验证“同 PML4 两核真并行 + 退出闭环”，不是最终通用迁移实现。 */
static int g_remote_offer_ut[MAX_CPUS] = {-1,-1,-1,-1,-1,-1,-1,-1,
                                          -1,-1,-1,-1,-1,-1,-1,-1};
static int g_remote_offer_owner[MAX_CPUS];
static volatile int g_remote_active[MAX_CPUS];
static volatile int g_remote_owner[MAX_CPUS];
/* 非 0 表示该核上正在跑的远程线程属主已退出，等下一次用户态定时中断
 * 在 EOI 之后把它切回 runner（不能在 tick 中途跳走，否则 LAPIC 缺 EOI）。 */
static volatile int g_remote_cancel[MAX_CPUS];
static uint64_t g_remote_saved_cr3[MAX_CPUS];
static uint64_t g_remote_saved_pcpu[MAX_CPUS][5];
static uint64_t g_remote_saved_fs[MAX_CPUS];
static uint64_t g_remote_shared_pt[MAX_CPUS];
static uint8_t g_remote_runner_fx[16][512] __attribute__((aligned(16)));
static int g_remote_ready = 0;
static int g_remote_initing = 0;
static int g_remote_runner_cpu = -1;
static int g_remote_runner_idx[MAX_CPUS];
static unsigned char g_remote_wait_ticks[MAX_UTHREAD_OWNERS];
static int g_remote_dispatches = 0;
static int g_remote_exits = 0;
static int g_remote_yields = 0;
/* OPEN-C2-04：远程线程切回 runner 栈期间不能提前清 remote_cpu/run_cpu/
 * g_remote_active，否则 BSP 时钟 tick 会把刚让出的线程选到 BSP 本地运行，
 * 两核共用同一 uthread 内核栈造成栈损坏。这里记录本次返回的处理方式，
 * 等 uthread_remote_enter64 回到 runner 栈（IF=0）后再统一收尾。 */
enum {
    UT_RET_NONE = 0,
    UT_RET_YIELD = 1,   /* 线程仍存活（futex 阻塞等），仅释放远程占位 */
    UT_RET_CLEAR = 2,   /* 线程已退出或被取消，同时回收槽位 */
};
static volatile int g_remote_return_kind[MAX_CPUS];

/* V0.58.1: 给任务管理器看的线程统计（只读快照，不参与调度决策） */
static int g_ut_total_created = 0;   /* 累计 clone 出的线程数 */
static int g_ut_last_parent_tid = 0; /* 最近一次 clone 的创建者 tid */
static int g_ut_last_child_tid  = 0; /* 最近一次 clone 出的线程 tid */
static int g_ut_last_exit_from  = 0; /* 最近一次 thread_exit 退出的 tid */
static int g_ut_last_exit_to    = 0; /* 它把执行权交给了谁 */

extern void vga_puts_nolock(const char *s);
extern void vga_put_hex_nolock(uint64_t v);
extern uint64_t print_lock_acquire(void);
extern void print_lock_release(uint64_t);
extern uint32_t smp_get_cpu_count(void);

static void ut_dump_int(const char *label, int v)
{
    char buf[16];
    int n = 0, neg = 0;
    unsigned int u;
    vga_puts_nolock(label);
    if (v < 0) { neg = 1; u = (unsigned int)(-(long long)v); }
    else u = (unsigned int)v;
    if (u == 0) buf[n++] = '0';
    while (u && n < (int)sizeof(buf)) { buf[n++] = (char)('0' + (u % 10)); u /= 10; }
    if (neg) vga_puts_nolock("-");
    while (n > 0) { char c[2] = { buf[--n], 0 }; vga_puts_nolock(c); }
}

static const char *ut_state_name(int st)
{
    switch (st) {
        case UT_READY:   return "READY";
        case UT_BLOCKED: return "BLOCKED";
        case UT_SLEEPING:return "SLEEP";
        default:         return "FREE";
    }
}

/* 调试快照：Ctrl+Alt+D（门禁超时前自动发送）触发。
 * 只读 g_ut[]/远程状态机/调度计数，不改变任何调度状态；持锁顺序与
 * ut_try_offer_remote_locked 一致（g_ut_lock -> g_remote_lock）。 */
void uthread_debug_dump_all(const char *why)
{
    extern uint64_t pit64_get_ms(void);
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    uint64_t pf = print_lock_acquire();

    vga_puts_nolock("[UTDUMP] why=");
    vga_puts_nolock(why ? why : "?");
    vga_puts_nolock(" cpu=");
    vga_put_hex_nolock((uint64_t)ut_cpu());
    vga_puts_nolock(" ms=");
    vga_put_hex_nolock(pit64_get_ms());
    vga_puts_nolock("\n");

    { extern void uthread_dbg_dump_ring_nolock(void); uthread_dbg_dump_ring_nolock(); }
    vga_puts_nolock("[UTDUMP] remote runner_cpu=");
    ut_dump_int("", g_remote_runner_cpu);
    vga_puts_nolock(" runner_idx=");
    vga_put_hex_nolock((uint64_t)g_remote_runner_idx[0]);
    vga_puts_nolock(" ready=");
    ut_dump_int("", g_remote_ready);
    vga_puts_nolock(" initing=");
    ut_dump_int("", g_remote_initing);
    vga_puts_nolock("\n");

    for (int c = 0; c < MAX_CPUS && c < (int)smp_get_cpu_count(); c++) {
        if (g_remote_offer_ut[c] < 0 && !g_remote_active[c] &&
            g_remote_offer_owner[c] < 0 && !g_remote_cancel[c] &&
            g_remote_return_kind[c] == 0 && g_remote_owner[c] < 0)
            continue;
        vga_puts_nolock("[UTDUMP] cpu=");
        ut_dump_int("", c);
        vga_puts_nolock(" active=");
        ut_dump_int("", g_remote_active[c]);
        vga_puts_nolock(" offer_ut=");
        ut_dump_int("", g_remote_offer_ut[c]);
        vga_puts_nolock(" offer_owner=");
        ut_dump_int("", g_remote_offer_owner[c]);
        vga_puts_nolock(" owner=");
        ut_dump_int("", g_remote_owner[c]);
        vga_puts_nolock(" cancel=");
        ut_dump_int("", g_remote_cancel[c]);
        vga_puts_nolock(" ret=");
        ut_dump_int("", g_remote_return_kind[c]);
        vga_puts_nolock("\n");
    }

    vga_puts_nolock("[UTDUMP] counts switches=");
    vga_put_hex_nolock(__atomic_load_n(&g_ut_switches, __ATOMIC_RELAXED));
    vga_puts_nolock(" n2ticks=");
    vga_put_hex_nolock(__atomic_load_n(&g_ut_n2_ticks, __ATOMIC_RELAXED));
    vga_puts_nolock(" dispatches=");
    vga_put_hex_nolock((uint64_t)(unsigned)g_remote_dispatches);
    vga_puts_nolock(" exits=");
    vga_put_hex_nolock((uint64_t)(unsigned)g_remote_exits);
    vga_puts_nolock(" yields=");
    vga_put_hex_nolock((uint64_t)(unsigned)g_remote_yields);
    vga_puts_nolock(" created=");
    vga_put_hex_nolock((uint64_t)(unsigned)g_ut_total_created);
    vga_puts_nolock("\n");

    vga_puts_nolock("[UTDUMP] cur=");
    for (int c = 0; c < MAX_CPUS && c < (int)smp_get_cpu_count() && c < 4; c++) {
        vga_puts_nolock(c ? "," : "");
        ut_dump_int("", g_ut_cur[c]);
    }
    vga_puts_nolock(" owner_exiting=");
    {
        uint32_t mask = 0;
        for (int i = 0; i < MAX_UTHREAD_OWNERS; i++)
            if (g_ut_owner_exiting[i]) mask |= (1U << i);
        vga_put_hex_nolock(mask);
    }
    vga_puts_nolock("\n");

    {
        extern int process64_get_pid_on_cpu(int cpu);
        extern int process64_direct_wait_active(uint32_t cpu_id);
        uint32_t nc = smp_get_cpu_count();
        vga_puts_nolock("[UTDUMP] cpus");
        for (int c = 0; c < 4 && c < (int)nc; c++) {
            vga_puts_nolock(" c");
            ut_dump_int("", c);
            vga_puts_nolock("_pid=");
            ut_dump_int("", process64_get_pid_on_cpu(c));
            vga_puts_nolock("_dw=");
            ut_dump_int("", process64_direct_wait_active((uint32_t)c));
        }
        vga_puts_nolock("\n");
    }

    for (int i = 0; i < MAX_UTHREADS; i++) {
        uthread_t *t = &g_ut[i];
        if (!t->used) continue;
        vga_puts_nolock("[UTDUMP] ut slot=");
        ut_dump_int("", i);
        vga_puts_nolock(" tid=");
        vga_put_hex_nolock((uint64_t)t->tid);
        vga_puts_nolock(" owner=");
        vga_put_hex_nolock((uint64_t)t->owner);
        vga_puts_nolock(" st=");
        vga_puts_nolock(ut_state_name(t->state));
        vga_puts_nolock(" compat=");
        ut_dump_int("", t->compat32);
        vga_puts_nolock(" main=");
        ut_dump_int("", t->is_main);
        vga_puts_nolock(" run=");
        ut_dump_int("", t->run_cpu);
        vga_puts_nolock(" rem=");
        ut_dump_int("", t->remote_cpu);
        vga_puts_nolock(" sb=");
        ut_dump_int("", t->stack_busy);
        vga_puts_nolock("\n");
        vga_puts_nolock("         rip=");
        vga_put_hex_nolock(t->rip);
        vga_puts_nolock(" rsp=");
        vga_put_hex_nolock(t->rsp);
        vga_puts_nolock(" ksp=");
        vga_put_hex_nolock(t->kstack_top);
        vga_puts_nolock(" rspr=");
        vga_put_hex_nolock(t->remote_saved_rsp);
        vga_puts_nolock("\n");
        vga_puts_nolock("         futex=");
        vga_put_hex_nolock(t->futex_addr);
        vga_puts_nolock(" until=");
        vga_put_hex_nolock(t->futex_until);
        vga_puts_nolock(" bits=");
        vga_put_hex_nolock((uint64_t)t->futex_bitset);
        vga_puts_nolock(" sleep_until=");
        vga_put_hex_nolock(t->sleep_until);
        vga_puts_nolock("\n");
    }
    vga_puts_nolock("[UTDUMP] end\n");
    print_lock_release(pf);
    ut_remote_unlock(rl);
    ut_unlock(lk);
}

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);
extern uint64_t print_lock_acquire(void);
extern void print_lock_release(uint64_t);
extern void vga_puts_nolock(const char *s);
extern void vga_put_hex_nolock(uint64_t v);
extern int user_process_current_slot(void);
extern uint64_t pmm64_alloc_page(void);
extern uint64_t pmm64_alloc_pages(unsigned long count);
void uthread_wake_expired(void);

/* 帧布局（entry_64.S IRQ_ENTRY）：ds/es 是在 15 个 GPR 之后压的，
 * 所以它们在**最低地址**：
 *   f[0]=es f[1]=ds f[2]=r15 f[3]=r14 f[4]=r13 f[5]=r12 f[6]=r11
 *   f[7]=r10 f[8]=r9 f[9]=r8 f[10]=rbp f[11]=rdi f[12]=rsi f[13]=rdx
 *   f[14]=rcx f[15]=rbx f[16]=rax
 *   f[17]=vector f[18]=error f[19]=rip f[20]=cs f[21]=rflags f[22]=rsp f[23]=ss
 *
 * V0.57.5 修正：之前按"f[0]=r15"算，整体差了 2 个槽 —— 写 rax 其实写进了 rbx，
 * 于是子线程的 rax 一直是父线程的返回值，clone 直接走进父分支（实测 rip 落在
 * 0x400000bb 的 g_parent_count 循环里）。 */
#define UT_FRAME_GPR_BASE 2

/* C2 OPEN-C2-06 诊断：无打印开销的事件环。每次保存/恢复 0x3EA 的记录
 * 只写 BSS，异常路径再一次性倒出，避免串口打印本身改变时序（会打出
 * 定时器中断风暴，掩盖真实竞态）。布局：
 *   [0]kind 1=IRQtick 2=syscall 3=ut_restore 4=remote_dispatch
 *   [1]cpu [2]rip [3]r13 [4]r12 [5]rbx [6]rbp [7]rsp [8]rax [9]TSS.RSP0
 */
#define UT_DBG_RING 512
#define UT_DBG_W 16
uint64_t g_ut_dbg_ring[UT_DBG_RING][UT_DBG_W];
volatile unsigned g_ut_dbg_head;
volatile unsigned g_ut_dbg_anom;
static uint64_t ut_dbg_tss_rsp0(int cpu)
{
    extern uint8_t kernel_tss64[];
    if (cpu < 0 || cpu >= 16) return 0;
    return *(volatile uint64_t *)&kernel_tss64[cpu * 104 + 4];
}
static void ut_dbg_record(uint64_t kind, uthread_t *t, uint64_t *f)
{
    int c = ut_cpu();
    unsigned h = __atomic_fetch_add(&g_ut_dbg_head, 1, __ATOMIC_RELAXED);
    uint64_t *r = g_ut_dbg_ring[h & (UT_DBG_RING - 1)];
    uint64_t tss = ut_dbg_tss_rsp0(c);
    uint64_t fl = 0;
    if (t->kstack_top) {
        if (!t->is_main && tss != t->kstack_top) fl |= 1;
        if ((kind == 1 || kind == 2) && f &&
            ((uint64_t)(uintptr_t)f < t->kstack_top - 65536ULL ||
             (uint64_t)(uintptr_t)f > t->kstack_top))
            fl |= 2;
    }
    uint64_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    r[0] = kind; r[1] = (uint64_t)c;
    r[2] = t->rip; r[3] = t->raw[2]; r[4] = t->raw[3];
    r[5] = t->raw[13]; r[6] = t->raw[8]; r[7] = t->rsp;
    r[8] = t->raw[14]; r[9] = tss; r[10] = t->kstack_top;
    r[11] = (uint64_t)(uintptr_t)f; r[12] = fl; r[13] = cr3;
    r[14] = t->raw[12]; r[15] = t->raw[9];
    if (fl) __atomic_fetch_add(&g_ut_dbg_anom, 1, __ATOMIC_RELAXED);
}
static void ut_dbg_p(int nl, const char *x) { if (nl) vga_puts_nolock(x); else vga_puts(x); }
static void ut_dbg_h(int nl, uint64_t v) { if (nl) vga_put_hex_nolock(v); else vga_put_hex(v); }
static void ut_dbg_print_rec(int nl, unsigned idx, uint64_t *r)
{
    ut_dbg_p(nl, "  [UTRING] seq="); ut_dbg_h(nl, idx);
    ut_dbg_p(nl, " k="); ut_dbg_h(nl, r[0]);
    ut_dbg_p(nl, " c="); ut_dbg_h(nl, r[1]);
    ut_dbg_p(nl, " fl="); ut_dbg_h(nl, r[12]);
    ut_dbg_p(nl, " rip="); ut_dbg_h(nl, r[2]);
    ut_dbg_p(nl, " r13="); ut_dbg_h(nl, r[3]);
    ut_dbg_p(nl, " r12="); ut_dbg_h(nl, r[4]);
    ut_dbg_p(nl, " rbx="); ut_dbg_h(nl, r[5]);
    ut_dbg_p(nl, " rbp="); ut_dbg_h(nl, r[6]);
    ut_dbg_p(nl, " rsp="); ut_dbg_h(nl, r[7]);
    ut_dbg_p(nl, " rax="); ut_dbg_h(nl, r[8]);
    ut_dbg_p(nl, " tss="); ut_dbg_h(nl, r[9]);
    ut_dbg_p(nl, " kst="); ut_dbg_h(nl, r[10]);
    ut_dbg_p(nl, " f="); ut_dbg_h(nl, r[11]);
    ut_dbg_p(nl, " cr3="); ut_dbg_h(nl, r[13]);
    ut_dbg_p(nl, "\n");
}
static void ut_dbg_dump_core(int nl, unsigned tag)
{
    unsigned head = __atomic_load_n(&g_ut_dbg_head, __ATOMIC_RELAXED);
    unsigned anom = __atomic_load_n(&g_ut_dbg_anom, __ATOMIC_RELAXED);
    unsigned n = head < UT_DBG_RING ? head : UT_DBG_RING;
    ut_dbg_p(nl, "\n  [UTRING] head="); ut_dbg_h(nl, head);
    ut_dbg_p(nl, " shown="); ut_dbg_h(nl, n);
    ut_dbg_p(nl, " anom="); ut_dbg_h(nl, anom); ut_dbg_p(nl, "\n");
    {
        extern volatile uint64_t g_tss_dbg_tag[], g_tss_dbg_old[], g_tss_dbg_new[];
        for (int dc = 0; dc < 2; dc++) {
            ut_dbg_p(nl, "  [UTDBG] tss_last c="); ut_dbg_h(nl, (uint64_t)dc);
            ut_dbg_p(nl, " tag="); ut_dbg_h(nl, g_tss_dbg_tag[dc]);
            ut_dbg_p(nl, " old="); ut_dbg_h(nl, g_tss_dbg_old[dc]);
            ut_dbg_p(nl, " new="); ut_dbg_h(nl, g_tss_dbg_new[dc]);
            ut_dbg_p(nl, "\n");
        }
    }
    if (anom) {
        unsigned shown = 0;
        for (unsigned k = 0; k < n && shown < 80; k++) {
            unsigned idx = head - n + k;
            uint64_t *r = g_ut_dbg_ring[idx & (UT_DBG_RING - 1)];
            if (!(r[12] & 3)) continue;
            ut_dbg_print_rec(nl, idx, r);
            for (unsigned j = 1; j <= 2 && k + j < n; j++) {
                unsigned i2 = idx + j;
                uint64_t *r2 = g_ut_dbg_ring[i2 & (UT_DBG_RING - 1)];
                ut_dbg_p(nl, "    +"); ut_dbg_h(nl, j); ut_dbg_p(nl, ":");
                ut_dbg_print_rec(nl, i2, r2);
            }
            shown++;
        }
    }
    /* 最近 24 条时序尾部 */
    unsigned tail = n < 24 ? n : 24;
    for (unsigned k = n - tail; k < n; k++) {
        unsigned idx = head - n + k;
        uint64_t *r = g_ut_dbg_ring[idx & (UT_DBG_RING - 1)];
        ut_dbg_print_rec(nl, idx, r);
    }
}
void uthread_dbg_dump_ring(void) { ut_dbg_dump_core(0, 0); }
void uthread_dbg_dump_ring_nolock(void) { ut_dbg_dump_core(1, 0); }

static void ut_fx_init(uthread_t *t)
{
    uint8_t *fx = t->fx_area;
    for (int i = 0; i < 512; i++) fx[i] = 0;
    *(uint16_t *)(fx + 0)  = 0x037F;   /* FCW: 64 位精度, 异常屏蔽 */
    *(uint32_t *)(fx + 24) = 0x1F80;   /* MXCSR: 异常屏蔽 + round-to-nearest */
}

static void ut_fx_save(uthread_t *t)
{
    __asm__ volatile("fxsave (%0)" : : "r"(t->fx_area) : "memory");
}

static void ut_fx_restore(uthread_t *t)
{
    __asm__ volatile("fxrstor (%0)" : : "r"(t->fx_area) : "memory");
}

/* 主线程用进程 process64 内核栈，非主线程用各自独立 kstack。 */
static uint64_t ut_effective_kstack(const uthread_t *t)
{
    if (t->is_main) {
        extern uint64_t process64_stack_top_for_user_slot(int uslot);
        uint64_t ps = process64_stack_top_for_user_slot(t->owner);
        if (ps) return ps;
    }
    return t->kstack_top;
}

static void ut_save(uthread_t *t, uint64_t *f)
{
    ut_fx_save(t);
    for (int i = 0; i < 15; i++) t->raw[i] = f[UT_FRAME_GPR_BASE + i];
    t->rip = f[19];
    t->rflags = f[21];
    t->rsp = f[22];
    if (t->tid == 0x3EA) ut_dbg_record(1, t, f);
/* V0.58.3: 连带把这组 syscall 返回状态记进线程, 见结构体注释 */
    extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
    extern uint64_t *syscall64_ustack_slot_ptr(void);
    t->sret_rip = g_syscall_ret_rip;
    t->sret_rflags = g_syscall_ret_rflags;
    /* SB-17: 从本核的 per-CPU 槽取, 不再是全局单值 */
    t->sustack = *syscall64_ustack_slot_ptr();
    /* 现场抓 TLS 基址：64 位主线程的 TLS 是 arch_prctl 写 FS_BASE，
     * i386 compat 线程的 TLS 在 swapgs 语义下位于 MSR_KERNEL_GS_BASE。
     * 不记进 uthread 槽的话，切换回来 TLS 全丢。 */
    t->cs = f[20];
    t->ss = f[23];
    if ((f[20] & 0xFFFFULL) == 0x2BULL) {
        t->compat32 = 1;
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000102));
        t->gsbase = ((uint64_t)hi << 32) | lo;
    } else {
        t->compat32 = 0;
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100));
        uint64_t nf = ((uint64_t)hi << 32) | lo;
        if (t->tid == 0x3EA) {
            uint64_t q0 = 0;
            extern int copy_from_user(void *, const void *, unsigned long);
            if (nf >= 0x40000000ULL && nf < 0x80000000ULL)
                (void)copy_from_user(&q0, (const void *)(uintptr_t)nf, 8);
            if (nf != t->fsbase || q0 != nf) {
                uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[FSCHG] tick tid=3EA old="); vga_put_hex_nolock(t->fsbase);
                vga_puts_nolock(" new="); vga_put_hex_nolock(nf);
                vga_puts_nolock(" q0="); vga_put_hex_nolock(q0);
                vga_puts_nolock("\n"); print_lock_release(pf);
            }
        }
        t->fsbase = nf;
    }
}

static void ut_restore(uthread_t *t, uint64_t *f)
{
    if (t->tid == 0x3EA) ut_dbg_record(3, t, f);
    ut_fx_restore(t);
    for (int i = 0; i < 15; i++) f[UT_FRAME_GPR_BASE + i] = t->raw[i];
    extern uint64_t *syscall64_kstack_slot_ptr(void);
    extern uint64_t *syscall64_ustack_slot_ptr(void);
    {
        uint64_t kst = ut_effective_kstack(t);
        if (kst) {
            /* SB-17: 写本核的 per-CPU 槽 */
            *syscall64_kstack_slot_ptr() = kst;
            /* OPEN-C2-06: 本地 timer 轮转把 TSS.RSP0 指到目标线程内核栈；
             * 主线程用所属进程的 process64 栈，避免与进程调度 context 交错。 */
            extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
            gdt64_set_kernel_stack_tag(kst, 0x11);
        }
    }
    /* V0.58.3: 恢复该线程自己的 syscall 返回状态 */
    extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
    g_syscall_ret_rip = t->sret_rip;
    g_syscall_ret_rflags = t->sret_rflags;
    *syscall64_ustack_slot_ptr() = t->rsp;
    { extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
      syscall64_set_pcpu_user_ctx(t->rip, t->rsp, t->rflags); }
    f[19] = t->rip;
    if (t->cs) f[20] = t->cs;
    f[21] = t->rflags;
    f[22] = t->rsp;
    if (t->ss) f[23] = t->ss;
    /* TLS 基址不是 iret 恢复的寄存器，必须显式写对应 MSR。 */
    if (t->compat32) {
        __asm__ volatile("wrmsr" : :
                         "c"(0xC0000102),
                         "a"((uint32_t)(t->gsbase & 0xFFFFFFFFULL)),
                         "d"((uint32_t)(t->gsbase >> 32)));
    } else {
        __asm__ volatile("wrmsr" : :
                         "c"(0xC0000100),
                         "a"((uint32_t)(t->fsbase & 0xFFFFFFFFULL)),
                         "d"((uint32_t)(t->fsbase >> 32)));
    }
    t->stack_busy = 1;
}

/* 进程启动时登记主线程。上下文必须给有效值：SMP2 下子进程可能先被
 * 搬到另一颗核，第一次 tick 会在 owner 不匹配的分支里按用户 RSP 找回
 * 当前线程；若主线程 rsp=0，就会被误认成某条 clone 线程，把 clone 的
 * 返回帧写进主线程槽（实测 clone_stress 子进程 #PF rip=0x40000310）。 */
int uthread_bind_main_ctx(int owner, int tid, uint64_t rip, uint64_t rsp,
                          uint64_t rflags)
{
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used) {
            g_ut[i].used = 1;
            g_ut[i].owner = owner;
            g_ut[i].tid = tid;
            g_ut[i].state = UT_READY;
            g_ut[i].futex_addr = 0;
            g_ut[i].futex_bitset = 0xFFFFFFFFu;
            g_ut[i].is_main = 1;
            g_ut[i].home_cpu = -1;
            { int cc = ut_cpu();
              /* 跨核 fork 时子进程 owner 尚未在当前 CPU 运行：不能把子进程
               * 主线程槽绑成父进程所在 CPU，也不能覆盖本核 g_ut_cur（父进程
               * 还在跑）。留给子进程首次用户态 tick 按 owner+RSP 认领。 */
              if (user_process_current_slot() == owner) {
                  g_ut[i].run_cpu = cc;
                  g_ut_cur[cc] = i;
              } else {
                  g_ut[i].run_cpu = -1;
              } }
            g_ut[i].remote_cpu = -1;
            g_ut[i].remote_saved_rsp = 0;
            g_ut[i].no_remote = 0;
            g_ut[i].clear_tid = 0;
            g_ut[i].fsbase = 0;
            g_ut[i].gsbase = 0;
            g_ut[i].cs = 0;
            g_ut[i].ss = 0;
            g_ut[i].compat32 = 0;
            ut_fx_init(&g_ut[i]);
            if (!g_ut[i].kstack_top) {
                /* 64KB，与 process64 内核栈同级：Xorg 的 syscall 路径 + 定时器中断
                 * 帧在 4KB 单页栈上会溢出，canary 被踩后 RIP 变成 DEADBEEFCAFEBABE。 */
                uint64_t kp = pmm64_alloc_pages(16);
                g_ut[i].kstack_top = kp ? (kp + 65536) : 0;
            }
            for (int k = 0; k < 15; k++) g_ut[i].raw[k] = 0;
            g_ut[i].raw[14] = 0;       /* fork/clone 子进程返回 0 */
            g_ut[i].rip = rip;
            g_ut[i].rsp = rsp;
            g_ut[i].rflags = rflags;
            g_ut[i].sret_rip = rip;
            g_ut[i].sret_rflags = rflags;
            g_ut[i].sustack = rsp;
            ut_unlock(lk);
            return i;
        }
    }
    ut_unlock(lk);
    return -1;
}
int uthread_bind_main(int owner, int tid)
{
    return uthread_bind_main_ctx(owner, tid, 0, 0, 0);
}

/* clone：建一条新执行流，从 rip/rsp 开始，rax=0 */
int uthread_create(int owner, uint64_t rip, uint64_t rsp, uint64_t fsbase)
{
    uint64_t lk = ut_lock();
    int out_tid = -1;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used) {
            g_ut[i].used = 1;
            g_ut[i].owner = owner;
            g_ut[i].tid = g_next_tid++;
            g_ut[i].state = UT_READY;
            g_ut[i].futex_addr = 0;
            g_ut[i].futex_bitset = 0xFFFFFFFFu;
            g_ut[i].is_main = 0;
            {   /* 远程线程再 clone 时继承 owner 主线程所在核，而非当前执行核 */
                int hc = ut_cpu();
                int ci = g_ut_cur[hc];
                if (ci >= 0 && ci < MAX_UTHREADS && g_ut[ci].used &&
                    g_ut[ci].owner == owner && !g_ut[ci].is_main &&
                    g_ut[ci].home_cpu >= 0)
                    hc = g_ut[ci].home_cpu;
                g_ut[i].home_cpu = hc;
            }
            g_ut[i].run_cpu = -1;
            g_ut[i].stack_busy = 0;
            g_ut[i].remote_cpu = -1;
            g_ut[i].remote_saved_rsp = 0;
            g_ut[i].no_remote = 0;
            g_ut[i].clear_tid = 0;
            g_ut[i].fsbase = fsbase;
            g_ut[i].gsbase = 0;
            g_ut[i].cs = 0;
            g_ut[i].ss = 0;
            g_ut[i].compat32 = 0;
            ut_fx_init(&g_ut[i]);
            if (!g_ut[i].kstack_top) {
                /* 64KB，与 process64 内核栈同级：Xorg 的 syscall 路径 + 定时器中断
                 * 帧在 4KB 单页栈上会溢出，canary 被踩后 RIP 变成 DEADBEEFCAFEBABE。 */
                uint64_t kp = pmm64_alloc_pages(16);
                g_ut[i].kstack_top = kp ? (kp + 65536) : 0;
            }
            /* clone 的语义是子线程**继承父线程寄存器现场**，只有 rax=0、
             * rip/rsp 换掉。glibc 的 clone3 包装器把 fn/arg 放在 r12/r13
             * 这类 callee-saved 寄存器里跨 syscall 传递，全清零会让子线程
             * 直接 call 0（实测 #PF rip=0x0 rsp=stack_top-8）。 */
            {
                extern uint64_t syscall64_pcpu_kernel_rsp(void);
                uint64_t *f = (uint64_t *)syscall64_pcpu_kernel_rsp();
                /* syscall 帧没有压 ds/es（IRQ 帧才有 2 个槽的偏移），
                 * f[0] 就是 r15，f[14]=rax。 */
                for (int k = 0; k < 15; k++) g_ut[i].raw[k] = f[k];
            }
            g_ut[i].raw[14] = 0;                /* rax = 0：子线程 clone 返回 0 */
            g_ut[i].rip = rip;
            g_ut[i].rsp = rsp;
            g_ut[i].rflags = 0x202;             /* IF=1，否则收不到时钟 */
            /* V0.58.3: 子线程的 syscall 返回状态从 clone 的入口点起算 */
            g_ut[i].sret_rip = rip;
            g_ut[i].sret_rflags = 0x202;
            g_ut[i].sustack = rsp;
            ut_stat_inc(&g_ut_total_created);
            int cc = ut_cpu();
            int parent_tid = (g_ut_cur[cc] >= 0 && g_ut[g_ut_cur[cc]].used)
                           ? g_ut[g_ut_cur[cc]].tid : 0;
            __atomic_store_n(&g_ut_last_parent_tid, parent_tid, __ATOMIC_RELAXED);
            __atomic_store_n(&g_ut_last_child_tid, g_ut[i].tid, __ATOMIC_RELAXED);
            /* V0.58.2: 新线程创建后把时间片置为"到点", 下一次时钟 tick 必定
             * 切到它 —— 否则要等满 10 个 tick(10ms), 而父线程可能在这之前
             * 就跑完计数进入等待, 子线程整轮轮不到（即 child never ran）。 */
            /* 不在创建时强制切走：父线程还在 clone 返回路径上，
             * 立刻切到子线程会把父的 sysret 上下文挤掉（实测父线程
             * 永远回不到用户态）。交给正常 10ms 轮转。 */
            if (owner >= 0 && owner < MAX_UTHREAD_OWNERS)
                g_ut_owner_slice[owner] = 0;
            out_tid = (int)g_ut[i].tid;
            break;
        }
    }
    ut_unlock(lk);
    if (out_tid >= 0) {
        uint64_t pf = print_lock_acquire();
        vga_puts_nolock("[UTHREAD] created tid=");
        vga_put_hex_nolock((uint64_t)out_tid);
        vga_puts_nolock(" owner=");
        vga_put_hex_nolock((uint64_t)owner);
        vga_puts_nolock("\n");
        print_lock_release(pf);
        return out_tid;
    }
    return -1;
}
/* i386 compat 线程创建：从 int80 帧继承 GP 寄存器（raw 布局对应 IRQ_ENTRY），
 * eax=0 作为 clone 子线程返回值；TLS 基址走 MSR_KERNEL_GS_BASE。 */
int uthread_create32(int owner, uint64_t rip, uint64_t rsp, uint64_t gsbase,
                     uint64_t rbp, uint64_t rdi, uint64_t rsi, uint64_t rdx,
                     uint64_t rcx, uint64_t rbx, uint64_t cs, uint64_t ss)
{
    uint64_t lk = ut_lock();
    int out_tid = -1;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used) continue;
        g_ut[i].used = 1;
        g_ut[i].owner = owner;
        g_ut[i].tid = g_next_tid++;
        g_ut[i].state = UT_READY;
        g_ut[i].futex_addr = 0;
        g_ut[i].futex_bitset = 0xFFFFFFFFu;
        g_ut[i].is_main = 0;
        g_ut[i].run_cpu = -1;
        g_ut[i].stack_busy = 0;
        g_ut[i].remote_cpu = -1;
        g_ut[i].remote_saved_rsp = 0;
        g_ut[i].clear_tid = 0;
        g_ut[i].fsbase = 0;
        g_ut[i].gsbase = gsbase;
        g_ut[i].cs = cs;
        g_ut[i].ss = ss;
        g_ut[i].compat32 = 1;
        ut_fx_init(&g_ut[i]);
        if (!g_ut[i].kstack_top) {
            uint64_t kp = pmm64_alloc_pages(16);
            g_ut[i].kstack_top = kp ? (kp + 65536) : 0;
        }
        for (int k = 0; k < 15; k++) g_ut[i].raw[k] = 0;
        g_ut[i].raw[8]  = rbp & 0xFFFFFFFFULL;
        g_ut[i].raw[9]  = rdi & 0xFFFFFFFFULL;
        g_ut[i].raw[10] = rsi & 0xFFFFFFFFULL;
        g_ut[i].raw[11] = rdx & 0xFFFFFFFFULL;
        g_ut[i].raw[12] = rcx & 0xFFFFFFFFULL;
        g_ut[i].raw[13] = rbx & 0xFFFFFFFFULL;
        g_ut[i].raw[14] = 0;
        g_ut[i].rip = rip;
        g_ut[i].rsp = rsp;
        g_ut[i].rflags = 0x202;
        g_ut[i].sret_rip = rip;
        g_ut[i].sret_rflags = 0x202;
        g_ut[i].sustack = rsp;
        ut_stat_inc(&g_ut_total_created);
        int cc = ut_cpu();
        int parent_tid = (g_ut_cur[cc] >= 0 && g_ut[g_ut_cur[cc]].used)
                       ? g_ut[g_ut_cur[cc]].tid : 0;
        __atomic_store_n(&g_ut_last_parent_tid, parent_tid, __ATOMIC_RELAXED);
        __atomic_store_n(&g_ut_last_child_tid, g_ut[i].tid, __ATOMIC_RELAXED);
        if (owner >= 0 && owner < MAX_UTHREAD_OWNERS) g_ut_owner_slice[owner] = 0;
        out_tid = (int)g_ut[i].tid;
        break;
    }
    ut_unlock(lk);
    return out_tid;
}
int uthread_tid_exists_in_owner(int owner, int tid)
{
    if (owner < 0) return 0;
    uint64_t lk = ut_lock();
    int found = 0;
    for (int i = 0; i < MAX_UTHREADS; i++)
        if (g_ut[i].used && g_ut[i].owner == owner && g_ut[i].tid == tid) {
            found = 1;
            break;
        }
    ut_unlock(lk);
    return found;
}

int uthread_current_tid(void)
{
    int c = ut_cpu();
    uint64_t lk = ut_lock();
    int tid = -1;
    if (g_ut_cur[c] >= 0 && g_ut_cur[c] < MAX_UTHREADS && g_ut[g_ut_cur[c]].used)
        tid = g_ut[g_ut_cur[c]].tid;
    ut_unlock(lk);
    return tid;
}

/* 摘掉某个进程的全部用户线程。
 *
 * V0.57.6 修复：**不能在这里释放内核栈页**。
 * sys_exit 会先调本函数，而此刻 CPU 正踩在这条线程的内核栈上；
 * 把该页还给分配器后，后面的代码（含 syscall 返回路径）就写在已释放的页里，
 * 栈上的 rcx（sysretq 的 RIP）被踩成 0 —— 实测正是收尾阶段
 * `vector=0xE error=0x15 rip=0x0` 的来源。
 * 改为：只清 used、保留 kstack_top，下次 bind/create 复用同一块页。 */
int uthread_current_is_clone(void)
{
    int c = ut_cpu();
    uint64_t lk = ut_lock();
    int clone = 0;
    if (g_ut_cur[c] >= 0 && g_ut_cur[c] < MAX_UTHREADS && g_ut[g_ut_cur[c]].used)
        clone = !g_ut[g_ut_cur[c]].is_main;
    ut_unlock(lk);
    return clone;
}

void uthread_set_clear_tid(int tid, uint64_t addr)
{
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used && g_ut[i].tid == tid) {
            g_ut[i].clear_tid = addr;
            break;
        }
    }
    ut_unlock(lk);
}

int uthread_futex_wake(uint64_t uaddr, int n);
void uthread_clear_owner(int owner)
{
    extern uint64_t pit64_get_ms(void);
    int wait_remote = 0;
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    if (owner >= 0 && owner < MAX_UTHREAD_OWNERS)
        g_ut_owner_exiting[owner] = 1;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used || g_ut[i].owner != owner) continue;
        /* 先撤销所有尚未 claim 的 offer，避免 AP 在本进程退出过程中又接走
         * 一条线程；已 active 的 remote 槽先保留 used 供 AP 核取消路径收尾。 */
        for (int c = 0; c < MAX_CPUS; c++) {
            if (g_remote_offer_ut[c] == i) {
                g_remote_offer_ut[c] = -1;
                g_remote_offer_owner[c] = -1;
                g_ut[i].remote_cpu = -1;
            }
        }
        int active_c = -1;
        if (g_ut[i].remote_cpu >= 0 && g_ut[i].remote_cpu < MAX_CPUS) {
            int c = g_ut[i].remote_cpu;
            if (g_remote_active[c] && g_remote_owner[c] == owner) active_c = c;
        }
        if (active_c >= 0) {
            /* owner 退出不能立刻销毁页表：AP 上的远程线程仍在用该 CR3。
             * 标记取消，等 AP 下一次用户态定时中断（EOI 后）切回 runner。 */
            g_ut[i].state = UT_FREE;
            g_ut[i].run_cpu = -1;
            g_remote_cancel[active_c] = 1;
            __sync_synchronize();
            wait_remote = 1;
            continue;
        }
        g_ut[i].used = 0;      /* kstack_top 保留，槽位复用时重新初始化 */
        g_ut[i].state = UT_FREE;
        g_ut[i].run_cpu = -1;
        g_ut[i].stack_busy = 0;
        g_ut[i].remote_cpu = -1;
        g_ut[i].remote_saved_rsp = 0;
    }
    for (int c = 0; c < MAX_CPUS; c++) {
        if (g_ut_cur[c] >= 0 && g_ut_cur[c] < MAX_UTHREADS &&
            g_ut[g_ut_cur[c]].owner == owner && !g_ut[g_ut_cur[c]].used)
            g_ut_cur[c] = -1;
    }
    ut_remote_unlock(rl);
    ut_unlock(lk);

    if (wait_remote) {
        uint64_t t0 = pit64_get_ms();
        for (;;) {
            int still = 0;
            rl = ut_remote_lock();
            for (int c = 0; c < MAX_CPUS; c++) {
                if (g_remote_active[c] && g_remote_owner[c] == owner) { still = 1; break; }
            }
            ut_remote_unlock(rl);
            if (!still) break;
            if (pit64_get_ms() - t0 > 3000) {
                uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[UTREMOTE] cancel timeout owner=");
                vga_put_hex_nolock((uint64_t)owner);
                vga_puts_nolock("\n");
                print_lock_release(pf);
                break;
            }
            /* sys_exit 入口 IF=0：开窗口让 BSP 收 tick/保持可响应，等 AP 取消。 */
            __asm__ volatile("sti; hlt; cli" ::: "memory");
        }
    }

    /* 收尾：清掉该 owner 所有残留槽与取消标记；此时已无 active 远程线程。 */
    lk = ut_lock();
    rl = ut_remote_lock();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used && g_ut[i].owner == owner) {
            g_ut[i].used = 0;
            g_ut[i].state = UT_FREE;
            g_ut[i].run_cpu = -1;
            g_ut[i].stack_busy = 0;
            g_ut[i].remote_cpu = -1;
            g_ut[i].remote_saved_rsp = 0;
        }
    }
    for (int c = 0; c < MAX_CPUS; c++) {
        if (g_remote_owner[c] == owner && !g_remote_active[c]) g_remote_cancel[c] = 0;
        if (g_remote_offer_owner[c] == owner && g_remote_offer_ut[c] < 0) {
            g_remote_offer_owner[c] = -1;
        }
        if (g_ut_cur[c] >= 0 && g_ut_cur[c] < MAX_UTHREADS && !g_ut[g_ut_cur[c]].used)
            g_ut_cur[c] = -1;
    }
    if (owner >= 0 && owner < MAX_UTHREAD_OWNERS)
        g_ut_owner_exiting[owner] = 0;
    __sync_synchronize();
    ut_remote_unlock(rl);
    ut_unlock(lk);
}

/* ---- C2 spike：远程 uthread runner ------------------------------------ */
extern int process64_current_index(void);
extern int process64_ap_sched_ready(void);
extern int process64_create_suspended(const char *name, void (*entry)(void), int priority);
extern int process64_set_affinity(int pid, int cpu);
extern void process64_enqueue_pid(int pid);
extern void process64_set_parent_pid(int pid, int parent_pid);
extern uint64_t user_process_slot_page_table(int slot);
extern int user_process_set_proc64_slot(int pidx, int uslot);
extern uint32_t smp_get_cpu_count(void);
extern int smp_cpu_is_online(uint32_t cpu_id);
extern void syscall64_set_pcpu_user_ctx(uint64_t rip, uint64_t rsp, uint64_t rflags);
extern void uthread_remote_enter64(uint64_t *raw, uint64_t rip, uint64_t rsp,
                                   uint64_t rflags, uint64_t *saved_rsp);
extern void uthread_remote_enter32(uint64_t *raw, uint64_t rip, uint64_t rsp,
                                   uint64_t rflags, uint64_t *saved_rsp);
extern void uthread_remote_resume(uint64_t saved_rsp) __attribute__((noreturn));

int uthread_remote_active_cpu(int cpu)
{
    return (cpu >= 0 && cpu < MAX_CPUS) ? (g_remote_active[cpu] != 0) : 0;
}

/* OPEN-C2-06 止血：线程进入 epoll_wait 后不再交给 AP 远程 runner。
 * 可重入；槽位复用时由 bind/create 清零。 */
void uthread_mark_epoll_user(void)
{
    /* OPEN-C2-08: 旧版在首次 epoll_wait 给线程打 no_remote=1，导致 Xorg
     * 64 位事件线程在 SMP2 下只能等 AP 本地轮转；xash worker 占满本地时
     * 输入事件长期得不到派发（选队按键丢失）。C2-06 的 iret/sysret 上下文
     * 修复与 C2-09 的 kstack 调度窗口修复均已落地，这里不再禁止远程；
     * 保留函数入口便于后续观测。 */
    (void)0;
}

/* OPEN-C2-06: 本核当前正以本地轮转（ut_restore）执行一条非主 uthread。
 * 此时 CPU 的 TSS.RSP0/syscall 内核栈槽必须保持该线程的 kstack_top；
 * AP 的 smp_timer_tick 若紧接着跑 process64_schedule，会把两者改回
 * process64 进程栈（diag6 [UTRING] 实测本地轮转后 tss=0x430E000 而
 * kst=0xE342000），下一次用户 IRQ 又落到共享 stack。调度器此时跳过，
 * 等轮转回主线程（is_main）再恢复正常进程调度。 */
int uthread_local_worker_active(int cpu)
{
    if (cpu < 0 || cpu >= MAX_CPUS) return 0;
    if (g_remote_active[cpu]) return 0;
    int i = g_ut_cur[cpu];
    if (i >= 0 && i < MAX_UTHREADS && g_ut[i].used &&
        !g_ut[i].is_main && g_ut[i].run_cpu == cpu)
        return 1;
    /* OPEN-C2-09: timer tick 可能刚把当前核从非主 uthread 轮转回主线程
     * （ut_restore32_frame 改写返回帧），但 IRQ 分发尾部仍踩在旧线程的
     * kstack 上跑到 iretq 才离开。此时 g_ut_cur 已指向主线程，上面的
     * 判断会漏掉，process64_schedule 就会把进程上下文保存进这条 kstack，
     * 之后被复用/覆盖导致返回地址变成 processes[] 数据指针。按 RSP
     * 实际落在哪条非主 uthread 的 64KB kstack 内来判定。 */
    uint64_t rsp;
    __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
    for (int k = 0; k < MAX_UTHREADS; k++) {
        if (!g_ut[k].used || g_ut[k].is_main || !g_ut[k].kstack_top) continue;
        uint64_t top = g_ut[k].kstack_top;
        if (rsp > top - 65536ULL && rsp <= top) return 1;
    }
    return 0;
}
/* OPEN-C2-06: 当前核是否正在执行本地轮转的非主 uthread（不含 AP 远程线程）。
 * 这类线程共享 owner 的 process64 内核栈，长等待 syscall 不能调用
 * process64_schedule()/process64_yield()：那会把 TSS.RSP0 改回 process64
 * 栈（实测 0x430F000 != kst 0xE343000）并破坏进程上下文。调用方改为
 * 直接返回用户态虚假唤醒，让定时 tick 在用户态轮转到兄弟线程。 */
int uthread_local_current_nonmain(void)
{
    int c = ut_cpu();
    if (c < 0 || c >= MAX_CPUS || g_remote_active[c]) return 0;
    int i = g_ut_cur[c];
    return i >= 0 && i < MAX_UTHREADS && g_ut[i].used &&
           !g_ut[i].is_main && g_ut[i].run_cpu == c;
}

/* 检查指定 owner 的 RIP 是否仍在它自己的页表里。跨 owner 扫描候选时
 * 不能用“当前进程”的页表判断，否则会把别的进程可运行线程误丢。 */
static int ut_rip_mapped_owner(int owner, uint64_t rip)
{
    if (!rip) return 0;
    uint64_t pml4 = user_process_slot_page_table(owner);
    if (!pml4) return 0;
    extern int vmm64_page_present(uint64_t pml4, uint64_t virt);
    return vmm64_page_present(pml4, rip & ~0xFFFULL);
}

/* BSP 时钟 tick 在持 g_ut_lock 时调用：给空闲 AP runner offer 一条 READY
 * 线程。C2 OPEN-C2-02：优先当前 owner，同时扫描所有拥有线程的进程，允许
 * 不同 owner 共享 runner；同一 owner 也不再用“一次只能一条远程线程”限制，
 * 由 READY/run_cpu/remote_cpu 状态防止重复 offer。远程 runner 在首次用户
 * 线程 clone 时按需初始化，不再依赖 exe 文件名 opt-in。 */
static void ut_try_offer_remote_locked(int c, int owner, int cur)
{
    uint64_t rl = ut_remote_lock();
    if (!g_remote_ready) { ut_remote_unlock(rl); return; }
    {
        extern int process64_get_pid_on_cpu(int cpu);
        extern uint32_t smp_get_cpu_count(void);
        uint32_t cnt = smp_get_cpu_count();
        uint32_t n = (cnt < 16) ? cnt : 16;
        /* 空闲 runner 核（PID==runner pid 且未 active）上，其它线程残留的
         * run_cpu 都是进程切换后的旧值，先清掉，避免候选被永久跳过。 */
        for (uint32_t cc = 0; cc < n; cc++) {
            if (g_remote_runner_idx[cc] > 0 && !g_remote_active[cc] &&
                process64_get_pid_on_cpu((int)cc) == g_remote_runner_idx[cc]) {
                for (int i = 0; i < MAX_UTHREADS; i++) {
                    if (g_ut[i].used && g_ut[i].run_cpu == (int)cc &&
                        g_ut[i].state == UT_READY && !g_ut[i].stack_busy)
                        g_ut[i].run_cpu = -1;
                }
                g_ut_cur[cc] = -1;
            }
        }
    }
    int cand = -1, cand_owner = -1, rcpu = -1;
    for (int pass = 0; pass < 2 && cand < 0; pass++) {
        int lo = (pass == 0) ? owner : 0;
        int hi = (pass == 0) ? owner + 1 : MAX_UTHREAD_OWNERS;
        if (lo < 0) lo = 0;
        if (hi > MAX_UTHREAD_OWNERS) hi = MAX_UTHREAD_OWNERS;
        for (int ow = lo; ow < hi && cand < 0; ow++) {
            if (g_ut_owner_exiting[ow]) continue;
            if (!user_process_slot_page_table(ow)) continue;
            for (int i = 0; i < MAX_UTHREADS; i++) {
                if (i == cur) continue;
                if (!g_ut[i].used || g_ut[i].owner != ow) continue;
                /* 主线程随进程上下文调度，不能 offer 到远程 runner（fork 子进程
                 * 主线程 run_cpu 初始为 -1 时曾被误 offer，造成同一执行流双跑）。 */
                if (g_ut[i].is_main) continue;
                if (g_ut[i].no_remote) continue;
                if (g_ut[i].state != UT_READY) continue;
                if (g_ut[i].run_cpu >= 0 || g_ut[i].remote_cpu >= 0) continue;
                if (g_ut[i].stack_busy) continue;
                if (!ut_rip_mapped_owner(ow, g_ut[i].rip)) continue;
                /* 只派到与 owner 主线程所在核对侧的空闲 runner：
                 * 同核派发会和主线程互相抢占/形成同核自旋死锁。 */
                int tcpu = (g_ut[i].home_cpu >= 0) ? g_ut[i].home_cpu : c;
                rcpu = -1;
                {
                    extern uint32_t smp_get_cpu_count(void);
                    extern int smp_cpu_is_online(uint32_t cpu_id);
                    uint32_t cnt = smp_get_cpu_count();
                    uint32_t n = (cnt < 16) ? cnt : 16;
                    for (uint32_t cc = 0; cc < n; cc++) {
                        if ((int)cc == c || (int)cc == tcpu) continue;
                        if (!smp_cpu_is_online(cc)) continue;
                        if (g_remote_runner_idx[cc] <= 0) continue;
                        if (g_remote_active[cc] || g_remote_offer_ut[cc] >= 0) continue;
                        rcpu = (int)cc;
                        break;
                    }
                }
                if (rcpu < 0) continue;
                cand = i; cand_owner = ow; break;
            }
        }
    }
    if (cand < 0 || rcpu < 0) { ut_remote_unlock(rl); return; }
    g_ut[cand].remote_cpu = rcpu;
    __sync_synchronize();
    g_remote_offer_owner[rcpu] = cand_owner;
    g_remote_offer_ut[rcpu] = cand;
    /* 释放 remote 锁后仍持 g_ut_lock，claim 必须等本核放表锁才能取走 offer；
     * 打印 offer 行不会与 runner 的 dispatch 行乱序。 */
    ut_remote_unlock(rl);
    static unsigned offer_log_n;
    if (offer_log_n < 64 || (offer_log_n % 1000U) == 0U) {
        uint64_t pf = print_lock_acquire();
        vga_puts_nolock("[UTREMOTE] offer tid=");
        vga_put_hex_nolock((uint64_t)g_ut[cand].tid);
        vga_puts_nolock(" owner=");
        vga_put_hex_nolock((uint64_t)cand_owner);
        vga_puts_nolock(" cpu=");
        vga_put_hex_nolock((uint64_t)rcpu);
        vga_puts_nolock("\n");
        print_lock_release(pf);
    }
    offer_log_n++;
}

/* BSP 定时器在 CPL0（内核/空闲等待）时不会走 uthread_timer_tick，但 AP
 * runner 仍可能空闲等 offer，而 owner 的 READY 线程（如 Xorg 事件线程）
 * 需要被派过去。这里允许 BSP 任意定时器上下文补一次 offer；持锁期间
 * 关本核中断，不会与自身 uthread_timer_tick 重入（OPEN-C2-07：LP2 在
 * c0_pid=0、c1_pid=8(runner)、slot6 READY/run=1 时 offer 停在 9 次）。 */
void uthread_offer_remote_tick(void)
{
    if (!g_remote_ready) return;
    extern uint32_t smp_get_current_cpu(void);
    uint32_t c = smp_get_current_cpu();
    if (c != 0U) return;
    static uint64_t last_offer_ms;
    extern uint64_t pit64_get_ms(void);
    uint64_t now_ms = pit64_get_ms();
    if (last_offer_ms && now_ms - last_offer_ms < 5) return;
    last_offer_ms = now_ms;
    int owner = user_process_current_slot();
    uint64_t lk = ut_lock();
    ut_try_offer_remote_locked((int)c, owner, -1);
    ut_unlock(lk);
}

static int ut_remote_claim(int c)
{
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    if (c < 0 || c >= MAX_CPUS) { ut_remote_unlock(rl); ut_unlock(lk); return -1; }
    if (g_remote_active[c]) { ut_remote_unlock(rl); ut_unlock(lk); return -1; }
    int slot = g_remote_offer_ut[c];
    if (slot < 0) { ut_remote_unlock(rl); ut_unlock(lk); return -1; }
    g_remote_offer_ut[c] = -1;
    int offer_owner = g_remote_offer_owner[c];
    g_remote_offer_owner[c] = -1;
    if (slot >= MAX_UTHREADS || !g_ut[slot].used ||
        g_ut[slot].owner != offer_owner || g_ut[slot].remote_cpu != c ||
        g_ut[slot].run_cpu >= 0 || g_ut[slot].state != UT_READY) {
        if (slot >= 0 && slot < MAX_UTHREADS && g_ut[slot].used &&
            g_ut[slot].remote_cpu == c) {
            g_ut[slot].remote_cpu = -1;
            g_ut[slot].run_cpu = -1;
            g_ut[slot].stack_busy = 0;
        }
        ut_remote_unlock(rl);
        ut_unlock(lk);
        return -1;
    }
    int owner = g_ut[slot].owner;
    if (!user_process_slot_page_table(owner)) {
        g_ut[slot].remote_cpu = -1;
        ut_remote_unlock(rl);
        ut_unlock(lk);
        return -1;
    }
    /* 在锁内把 AP 标成占用该 owner 的远程窗口，防止 claim 清掉 offer 后、
     * 真正进入用户态前 BSP 又向同一 AP offer 第二条线程。 */
    g_remote_owner[c] = owner;
    g_ut_cur[c] = slot;
    g_ut[slot].run_cpu = c;
    g_ut[slot].stack_busy = 1;
    g_ut[slot].remote_cpu = c;
    g_remote_return_kind[c] = UT_RET_NONE;
    g_remote_active[c] = 1;
    __sync_synchronize();
    ut_remote_unlock(rl);
    ut_unlock(lk);
    return slot;
}

/* 进入用户态前失败（页表消失/挂接进程失败）：释放远程占位并归还槽。 */
static void ut_remote_abort_slot(int c, int slot, int owner)
{
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    if (g_ut_cur[c] == slot) g_ut_cur[c] = -1;
    g_remote_active[c] = 0;
    g_remote_owner[c] = -1;
    __sync_synchronize();
    if (slot >= 0 && slot < MAX_UTHREADS && g_ut[slot].used &&
        g_ut[slot].owner == owner) {
        g_ut[slot].remote_cpu = -1;
        g_ut[slot].run_cpu = -1;
            g_ut[slot].stack_busy = 0;
        g_ut[slot].state = UT_READY;
    }
    ut_remote_unlock(rl);
    ut_unlock(lk);
}

/* 恢复 runner 内核态环境：CR3/FPU、per-CPU syscall 槽、TSS.RSP0、FS_BASE
 * 与 GS 基址。退出与阻塞让出共用同一恢复路径。 */
static void __attribute__((noreturn))
ut_remote_restore_runner_env(int c, uint64_t saved)
{
    extern void vmm64_shared_pml4_leave(uint64_t pml4_addr);
    if (g_remote_shared_pt[c]) {
        vmm64_shared_pml4_leave(g_remote_shared_pt[c]);
        g_remote_shared_pt[c] = 0;
    }
    __asm__ volatile("mov %0, %%cr3" : : "r"(g_remote_saved_cr3[c]) : "memory");
    __asm__ volatile("fxrstor (%0)" : : "r"(g_remote_runner_fx[c]) : "memory");
    /* 恢复进入远程线程前被抢占上下文（可能停在 syscall 中间）的 per-CPU
     * syscall 槽与 FS_BASE。远程线程自身 syscall 会覆盖这些槽；不恢复会让
     * 原进程用错返回 RIP/内核栈（实测 clone 出 rip=0 的线程）。 */
    { extern void syscall64_restore_pcpu_ctx(const uint64_t in[5]);
      syscall64_restore_pcpu_ctx(g_remote_saved_pcpu[c]); }
    { extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
      gdt64_set_kernel_stack_tag(g_remote_saved_pcpu[c][0], 0x12); }
    { uint64_t fb = g_remote_saved_fs[c];
      __asm__ volatile("wrmsr" : : "c"(0xC0000100),
                       "a"((uint32_t)(fb & 0xFFFFFFFFULL)),
                       "d"((uint32_t)(fb >> 32))); }
    /* 内核普通态 GS：GS_BASE=本核 percpu，KERNEL_GS_BASE=0。远程线程从
     * syscall 入口进来时已经是这个状态；旧代码在这里 swapgs 会把 runner
     * 切到用户 GS 语义，后续进程调度/系统调用返回会踩空。显式写幂等。 */
    { extern uint64_t syscall64_percpu_addr(int cpu);
      uint64_t pc = syscall64_percpu_addr(c);
      __asm__ volatile("wrmsr" : : "c"(0xC0000101),
                       "a"((uint32_t)(pc & 0xFFFFFFFFULL)),
                       "d"((uint32_t)(pc >> 32)));
      __asm__ volatile("wrmsr" : : "c"(0xC0000102),
                       "a"(0u), "d"(0u)); }
    uthread_remote_resume(saved);
}

/* C2 OPEN-C2-02: 远程线程自身当前是否占用本 AP；长内核 syscall 的等待
 * 循环据此跳过普通进程调度，改为在安全点检查取消。 */
int uthread_remote_active_self(void)
{
    int c = (int)ut_cpu();
    if (c < 0 || c >= MAX_CPUS) return 0;
    return g_remote_active[c] ? 1 : 0;
}

/* 当前 AP 上的远程线程是否有 owner 退出取消请求。 */
int uthread_remote_cancel_pending(void)
{
    int c = (int)ut_cpu();
    if (c < 0 || c >= MAX_CPUS) return 0;
    if (!g_remote_active[c] || !g_remote_cancel[c]) return 0;
    return 1;
}

/* 在长内核 syscall 的安全点（不持锁、不需要返回该 syscall）取消远程线程：
 * 丢弃其线程上下文并恢复 runner 保存栈。不同于用户态中断帧取消，调用方
 * 必须确保当前 syscall 路径没有持锁或不可回滚的资源副作用。 */
int uthread_remote_cancel_self(void)
{
    int c = (int)ut_cpu();
    if (c < 0 || c >= MAX_CPUS) return -1;
    int slot = -1, tid = 0, owner = -1;
    uint64_t saved = 0;
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    if (!g_remote_active[c] || !g_remote_cancel[c]) {
        ut_remote_unlock(rl); ut_unlock(lk); return -1;
    }
    owner = g_remote_owner[c];
    slot = g_ut_cur[c];
    if (slot < 0 || slot >= MAX_UTHREADS || !g_ut[slot].used) {
        ut_remote_unlock(rl); ut_unlock(lk); return -1;
    }
    tid = g_ut[slot].tid;
    saved = g_ut[slot].remote_saved_rsp;
    if (!saved) { ut_remote_unlock(rl); ut_unlock(lk); return -1; }
    /* 保留槽位 used/run_cpu/remote_cpu=c 与 g_remote_active 直到回到
     * runner 栈；由 ut_remote_finish_return() 回收，避免 BSP 复用同一
     * 内核栈与仍在切栈的 AP 双跑。 */
    g_ut[slot].state = UT_FREE;
    g_remote_cancel[c] = 0;
    g_remote_return_kind[c] = UT_RET_CLEAR;
    g_remote_exits++;
    __sync_synchronize();
    /* OPEN-C2-04: 成功路径保留两把锁的 IF=0 一直恢复 runner 栈。 */
    spinlock_unlock(&g_remote_lock);
    spinlock_unlock(&g_ut_lock);
    { int pidx = process64_current_index(); user_process_set_proc64_slot(pidx, -1); }
    uint64_t pf = print_lock_acquire();
    vga_puts_nolock("[UTREMOTE] cancel-kernel tid=");
    vga_put_hex_nolock((uint64_t)tid);
    vga_puts_nolock(" owner=");
    vga_put_hex_nolock((uint64_t)owner);
    vga_puts_nolock(" cpu=");
    vga_put_hex_nolock((uint64_t)c);
    vga_puts_nolock("\n");
    print_lock_release(pf);
    __asm__ volatile("cli" ::: "memory");
    ut_remote_restore_runner_env(c, saved);
    __builtin_unreachable();
}

/* 无锁等待循环安全点：owner 退出请求取消当前 AP 远程线程时，立即丢弃
 * 线程并恢复 runner。调用方必须保证此刻未持任何锁、无不可回滚的
 * 资源副作用（临时 kmalloc 由调用方先释放）。无取消请求时直接返回。 */
void uthread_remote_cancel_point(void)
{
    if (uthread_remote_cancel_pending())
        (void)uthread_remote_cancel_self();
}

/* 由定时中断分发器在发送 EOI 之后、smp_timer_tick 之前调用。
 * owner 退出时 g_remote_cancel[c]=1；若当前中断帧来自用户态，丢弃该远程
 * 线程并恢复到 runner 保存栈，让 owner 退出路径可以安全释放页表。
 * 内核态中断帧不在这里强行跳走，避免打断可能持锁的 syscall。 */
void uthread_remote_cancel_check(uint64_t *frame)
{
    __asm__ volatile("cli" ::: "memory");
    int c = (int)ut_cpu();
    if (c < 0 || c >= MAX_CPUS) return;
    if (!g_remote_active[c] || !g_remote_cancel[c]) return;
    if (!frame || (frame[20] & 3) != 3) return;
    int slot = -1, tid = 0, owner = -1;
    uint64_t saved = 0;
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    if (!g_remote_active[c] || !g_remote_cancel[c]) {
        ut_remote_unlock(rl); ut_unlock(lk); return;
    }
    owner = g_remote_owner[c];
    slot = g_ut_cur[c];
    if (slot >= 0 && slot < MAX_UTHREADS) {
        tid = g_ut[slot].tid;
        saved = g_ut[slot].remote_saved_rsp;
        if (saved) g_ut[slot].state = UT_FREE;
    }
    g_remote_cancel[c] = 0;
    if (!saved) {
        /* 没有 runner 恢复点：只能在当前中断栈上立即清理。 */
        if (slot >= 0 && slot < MAX_UTHREADS) {
            g_ut[slot].used = 0;
            g_ut[slot].state = UT_FREE;
            g_ut[slot].run_cpu = -1;
            g_ut[slot].stack_busy = 0;
            g_ut[slot].remote_cpu = -1;
            g_ut[slot].remote_saved_rsp = 0;
        }
        g_remote_active[c] = 0;
        g_remote_owner[c] = -1;
        g_ut_cur[c] = -1;
        g_remote_exits++;
        __sync_synchronize();
        spinlock_unlock(&g_remote_lock);
        spinlock_unlock(&g_ut_lock);
        return;
    }
    /* saved 非 0：保留槽位占用到 runner 栈再回收。 */
    g_remote_return_kind[c] = UT_RET_CLEAR;
    g_remote_exits++;
    __sync_synchronize();
    spinlock_unlock(&g_remote_lock);
    spinlock_unlock(&g_ut_lock);
    { int pidx = process64_current_index(); user_process_set_proc64_slot(pidx, -1); }
    uint64_t pf = print_lock_acquire();
    vga_puts_nolock("[UTREMOTE] cancel tid=");
    vga_put_hex_nolock((uint64_t)tid);
    vga_puts_nolock(" owner=");
    vga_put_hex_nolock((uint64_t)owner);
    vga_puts_nolock(" cpu=");
    vga_put_hex_nolock((uint64_t)c);
    vga_puts_nolock("\n");
    print_lock_release(pf);
    __asm__ volatile("cli" ::: "memory");
    ut_remote_restore_runner_env(c, saved);
}

/* 从远程线程退出路径切回 runner 保存的内核栈；不返回。 */
static void __attribute__((noreturn))
ut_remote_resume_runner(int c, int slot, int exiting_tid, uint64_t saved)
{
    (void)slot;
    __asm__ volatile("cli" ::: "memory");
    int pidx = process64_current_index();
    user_process_set_proc64_slot(pidx, -1);
    {
        uint64_t rl = ut_remote_lock();
        g_remote_return_kind[c] = UT_RET_CLEAR;
        g_remote_exits++;
        __sync_synchronize();
        ut_remote_unlock(rl);
    }
    uint64_t pf = print_lock_acquire();
    vga_puts_nolock("[UTREMOTE] exit tid=");
    vga_put_hex_nolock((uint64_t)exiting_tid);
    vga_puts_nolock(" cpu=");
    vga_put_hex_nolock((uint64_t)c);
    vga_puts_nolock("\n");
    print_lock_release(pf);
    ut_remote_restore_runner_env(c, saved);
}

/* C2 OPEN-C2-02：远程线程进入 futex 阻塞时把 AP 让回 runner，而不是在
 * 线程内核栈上 sti;hlt 独占 AP。线程上下文已完整保存在 uthread_t（raw/
 * rip/rsp/rflags 与 futex 元数据），下次被唤醒后重新 offer/claim/iretq
 * 即可从 syscall 返回点继续；旧 syscall 内核栈不再需要返回。 */
static void __attribute__((noreturn))
ut_remote_yield_slot(int c, int slot, int tid, uint64_t saved, int quiet)
{
    (void)slot;
    /* OPEN-C2-04：进入时已由调用方保证 IF=0；这里再兜底 cli，使后续
     * print_lock 的 unlock_irqrestore 都按 flags=0 保持关中断，直到切回 runner 栈。 */
    __asm__ volatile("cli" ::: "memory");
    int pidx = process64_current_index();
    user_process_set_proc64_slot(pidx, -1);
    {
        spinlock_lock(&g_remote_lock);
        /* 保持 g_remote_active/owner/cur 与槽位 run_cpu=remote_cpu=c 不释放：
         * 此时 AP 仍在该线程的 uthread 内核栈上执行；若提前清掉，BSP 的
         * timer tick 会立刻把这条已 READY 的线程选到 BSP 本地，用同一
         * kstack_top 进入 syscall/中断，把 AP 正在用的栈写坏。等
         * ut_remote_finish_return() 在 runner 栈上再释放。 */
        g_remote_return_kind[c] = UT_RET_YIELD;
        g_remote_yields++;
        __sync_synchronize();
        spinlock_unlock(&g_remote_lock);   /* 保留 IF=0 直到切回 runner 栈 */
    }
    if (!quiet) {
        static int yield_log_n;
        if (yield_log_n < 64) {
            yield_log_n++;
            uint64_t pf = print_lock_acquire();
            vga_puts_nolock("[UTREMOTE] yield tid=");
            vga_put_hex_nolock((uint64_t)tid);
            vga_puts_nolock(" cpu=");
            vga_put_hex_nolock((uint64_t)c);
            vga_puts_nolock("\n");
            print_lock_release(pf);
        }
    }
    __asm__ volatile("cli" ::: "memory");
    ut_remote_restore_runner_env(c, saved);
}

static void ut_save_syscall64(uthread_t *t, uint64_t *f);
int uthread_remote_cancel_self(void);

/* 远程线程在阻塞型 syscall 里遇到“有兄弟线程需要跑”时，把当前 syscall
 * 返回现场（rax=retval，例如 epoll_wait 的虚假唤醒 0）保存进线程槽并
 * 让回 runner/AP 的进程调度器；不占着 AP 的 hlt 死等，否则同进程主线程
 * 在另一核被 Xorg 输入/事件 epoll 线程永久饿死（xash 连不上 X）。 */
int uthread_remote_yield_ready64(uint64_t *f, uint64_t retval)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (c < 0 || c >= MAX_CPUS || owner < 0 || !f) return 0;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) { ut_unlock(lk); return 0; }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS ||
        !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    int cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || g_ut[cur].compat32 ||
        g_ut[cur].remote_cpu != c) {
        ut_unlock(lk);
        return 0;
    }
    if ((owner < MAX_UTHREAD_OWNERS && g_ut_owner_exiting[owner]) ||
        g_remote_cancel[c]) {
        /* owner 已请求退出：不要改回 READY 被再次 offer，直接走取消收尾。 */
        spinlock_unlock(&g_ut_lock);
        uthread_remote_cancel_self();
        return 0;   /* cancel_self 成功不返回；失败时退回调用方 */
    }
    int cur_tid = g_ut[cur].tid;
    uint64_t remote_saved = g_ut[cur].remote_saved_rsp;
    g_ut[cur].run_cpu = c;
    ut_save_syscall64(&g_ut[cur], f);
    g_ut[cur].raw[14] = retval;
    g_ut[cur].state = UT_READY;
    /* ut_lock 关中断；这里保留 IF=0 直到切回 runner 栈。 */
    spinlock_unlock(&g_ut_lock);
    ut_remote_yield_slot(c, cur, cur_tid, remote_saved, 1);
}

/* 已切回 runner 内核栈（IF=0）：释放远程占位并回收/恢复槽位后，BSP 才能
 * 重新 offer 或本地调度该线程。调用方随后才 sti。 */
static void ut_remote_finish_return(int c, int slot)
{
    if (c < 0 || c >= MAX_CPUS) return;
    uint64_t lk = ut_lock();
    uint64_t rl = ut_remote_lock();
    int kind = g_remote_return_kind[c];
    g_remote_return_kind[c] = UT_RET_NONE;
    if (kind != UT_RET_NONE && g_remote_active[c] && g_ut_cur[c] == slot &&
        slot >= 0 && slot < MAX_UTHREADS && g_ut[slot].used &&
        g_ut[slot].remote_cpu == c) {
        if (kind == UT_RET_CLEAR) {
            g_ut[slot].used = 0;    /* kstack_top 保留，槽位复用 */
            g_ut[slot].state = UT_FREE;
        }
        g_ut[slot].run_cpu = -1;
            g_ut[slot].stack_busy = 0;
        g_ut[slot].remote_cpu = -1;
        g_ut[slot].remote_saved_rsp = 0;
        g_remote_active[c] = 0;
        g_remote_owner[c] = -1;
        g_ut_cur[c] = -1;
        __sync_synchronize();
    }
    ut_remote_unlock(rl);
    ut_unlock(lk);
}

static void ut_remote_run_slot(int c, int slot)
{
    uthread_t *t = &g_ut[slot];
    int owner = t->owner;
    uint64_t pt = user_process_slot_page_table(owner);
    if (!pt) {
        ut_remote_abort_slot(c, slot, owner);
        return;
    }
    int pidx = process64_current_index();
    { extern int process64_get_current_pid(void);
      g_remote_runner_idx[c] = process64_get_current_pid(); }
    if (!user_process_set_proc64_slot(pidx, owner)) {
        ut_remote_abort_slot(c, slot, owner);
        return;
    }
    /* 以下字段已由 ut_remote_claim() 在 g_ut_lock 内写好；本核是唯一
     * 能把这条线程投入运行的核，设置 CR3/FS/percpu 不需要再持 uthread 锁。 */
    /* 保存 runner 自己的 CR3/FPU，再切到 owner 页表和线程现场。 */
    __asm__ volatile("mov %%cr3, %0" : "=r"(g_remote_saved_cr3[c]));
    { extern void syscall64_save_pcpu_ctx(uint64_t out[5]);
      syscall64_save_pcpu_ctx(g_remote_saved_pcpu[c]); }
    { uint32_t lo, hi;
      __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100));
      g_remote_saved_fs[c] = ((uint64_t)hi << 32) | lo; }
    __asm__ volatile("fxsave (%0)" : : "r"(g_remote_runner_fx[c]) : "memory");
    { extern void vmm64_shared_pml4_enter(uint64_t pml4_addr);
      vmm64_shared_pml4_enter(pt); g_remote_shared_pt[c] = pt; }
    __asm__ volatile("mov %0, %%cr3" : : "r"(pt) : "memory");
    /* 恢复该线程的 FS_BASE 与 per-CPU syscall 槽。 */
    {
        uint32_t lo = (uint32_t)(t->fsbase & 0xFFFFFFFFULL);
        uint32_t hi = (uint32_t)(t->fsbase >> 32);
        __asm__ volatile("wrmsr" : : "c"(0xC0000100), "a"(lo), "d"(hi));
    }
    {
        extern uint64_t *syscall64_kstack_slot_ptr(void);
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        if (t->kstack_top) {
            *syscall64_kstack_slot_ptr() = t->kstack_top;
            /* C2 OPEN-C2-03: 远程线程从用户态收中断时硬件按 TSS.RSP0 切栈。
             * 必须指向该线程自己的内核栈，不能沿用 runner 进程栈（会覆盖
             * runner 保存的恢复点）或全核固定栈（与进程切换共享）。 */
            extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
            gdt64_set_kernel_stack_tag(t->kstack_top, 0x13);
        }
        *syscall64_ustack_slot_ptr() = t->rsp;
        syscall64_set_pcpu_user_ctx(t->rip, t->rsp, t->rflags);
    }
    /* 用户态 GS 约定：64 位用户 GS_BASE=0、KERNEL_GS_BASE=percpu（syscall
     * 入口 swapgs）；32 位 compat 用户 GS_BASE=线程 TLS 基址（set_thread_area），
     * KERNEL_GS_BASE=percpu（int80 入口 swapgs 后再换回来）。 */
    {
        uint64_t percpu = 0;
        extern uint64_t syscall64_percpu_addr(int cpu);
        percpu = syscall64_percpu_addr(c);
        uint64_t ugb = t->compat32 ? t->gsbase : 0;
        __asm__ volatile("wrmsr" : : "c"(0xC0000101),
                         "a"((uint32_t)(ugb & 0xFFFFFFFFULL)),
                         "d"((uint32_t)(ugb >> 32)));
        __asm__ volatile("wrmsr" : : "c"(0xC0000102),
                         "a"((uint32_t)(percpu & 0xFFFFFFFFULL)),
                         "d"((uint32_t)(percpu >> 32)));
    }
    ut_fx_restore(t);
    {
        uint64_t rl = ut_remote_lock();
        g_remote_dispatches++;
        ut_remote_unlock(rl);
    }
    static unsigned dispatch_log_n;
    if (t->tid == 0x3EA) ut_dbg_record(4, t, 0);
    if (dispatch_log_n < 64 || (dispatch_log_n % 1000U) == 0U) {
        uint64_t pf = print_lock_acquire();
        vga_puts_nolock("[UTREMOTE] dispatch tid=");
        vga_put_hex_nolock((uint64_t)t->tid);
        vga_puts_nolock(" owner=");
        vga_put_hex_nolock((uint64_t)owner);
        vga_puts_nolock(" cpu=");
        vga_put_hex_nolock((uint64_t)c);
        vga_puts_nolock(" rip=");
        vga_put_hex_nolock(t->rip);
        vga_puts_nolock(" fs=");
        vga_put_hex_nolock(t->fsbase);
        { uint32_t fl, fh; __asm__ volatile("rdmsr" : "=a"(fl), "=d"(fh) : "c"(0xC0000100));
          vga_puts_nolock(" msrfs="); vga_put_hex_nolock(((uint64_t)fh << 32) | fl); }
        vga_puts_nolock("\n");
        print_lock_release(pf);
    }
    if (t->tid == 0x3EA && (dispatch_log_n < 8 || (dispatch_log_n % 500U) == 0U)) {
        extern int copy_from_user(void *, const void *, unsigned long);
        uint64_t q0 = 0, q1 = 0;
        int cr0 = copy_from_user(&q0, (const void *)(uintptr_t)t->fsbase, 8);
        int cr1 = copy_from_user(&q1, (const void *)(uintptr_t)(t->fsbase + 8), 8);
        uint64_t pf = print_lock_acquire();
        vga_puts_nolock("[TCBDBG] fs=");
        vga_put_hex_nolock(t->fsbase);
        vga_puts_nolock(" cr0="); vga_put_hex_nolock((uint64_t)(int64_t)cr0);
        vga_puts_nolock(" q0="); vga_put_hex_nolock(q0);
        vga_puts_nolock(" cr1="); vga_put_hex_nolock((uint64_t)(int64_t)cr1);
        vga_puts_nolock(" q1="); vga_put_hex_nolock(q1);
        vga_puts_nolock("\n");
        print_lock_release(pf);
    }
    dispatch_log_n++;
    uint64_t rip = t->rip, rsp = t->rsp, rflags = t->rflags | 0x200ULL;
    if (t->compat32)
        uthread_remote_enter32(t->raw, rip & 0xFFFFFFFFULL, rsp & 0xFFFFFFFFULL,
                               rflags & 0xFFFFFFFFULL, &t->remote_saved_rsp);
    else
        uthread_remote_enter64(t->raw, rip, rsp, rflags, &t->remote_saved_rsp);
    /* yield/退出/取消切回 runner 内核栈后回到这里（IF=0）。先收尾释放远程
     * 占位，再开中断继续下一轮 claim。 */
    ut_remote_finish_return(c, slot);
    __asm__ volatile("sti" ::: "memory");
}

static void uthread_remote_runner_entry(void)
{
    int c = (int)ut_cpu();
    { uint64_t pf = print_lock_acquire();
      vga_puts_nolock("[UTREMOTE] runner online cpu=");
      vga_put_hex_nolock((uint64_t)c);
      vga_puts_nolock("\n");
      print_lock_release(pf); }
    for (;;) {
        /* claim + 切页表/装现场必须在关中断下完成：中途被本核时钟抢占会
         * 进入 process64_schedule，把 runner 当成普通内核上下文切走。 */
        __asm__ volatile("cli" ::: "memory");
        c = (int)ut_cpu();
        int slot = ut_remote_claim(c);
        if (slot >= 0) {
            ut_remote_run_slot(c, slot);
            __asm__ volatile("sti" ::: "memory");
            continue;
        }
        if (c == 0) {
            /* BSP 顶层桌面在 idle 上下文里：runner 空闲时主动让回 idle，
             * 不能像 AP 那样 sti;hlt 独占 cpu0。 */
            __asm__ volatile("sti" ::: "memory");
            { extern void process64_bsp_runner_yield(void);
              process64_bsp_runner_yield(); }
            continue;
        }
        __asm__ volatile("sti; hlt" ::: "memory");
    }
}

/* OPEN-C2-05: AP 调度器用这两个查询避免 uthread_runner 在每个 tick
 * 与本地用户进程来回抢占：只有当本核有 pending offer（或远程线程仍
 * active）时才把 runner 作为候选；否则让本地 RUNNING 用户进程持续跑，
 * 远程线程让出回到 runner hlt 后，下一 tick 再把 CPU 还给本地进程。 */
int uthread_is_remote_runner_pid(int pid)
{
    if (pid <= 0) return 0;
    for (int c = 0; c < MAX_CPUS; c++) {
        if (__atomic_load_n(&g_remote_runner_idx[c], __ATOMIC_ACQUIRE) == pid)
            return 1;
    }
    return 0;
}

int uthread_remote_runner_needed(int cpu)
{
    if (cpu < 0 || cpu >= MAX_CPUS) return 0;
    if (__atomic_load_n(&g_remote_active[cpu], __ATOMIC_ACQUIRE)) return 1;
    if (__atomic_load_n(&g_remote_offer_ut[cpu], __ATOMIC_ACQUIRE) >= 0) return 1;
    if (__atomic_load_n(&g_remote_cancel[cpu], __ATOMIC_ACQUIRE)) return 1;
    return 0;
}

/* 首次 clone 用户线程时按需调用（任意进程；不再依赖 exe 名 opt-in）。 */
int uthread_remote_init(void)
{
    uint64_t lk = ut_remote_lock();
    if (g_remote_ready) {
        int ok = g_remote_runner_idx[0] >= 0 ? 1 : 0;
        ut_remote_unlock(lk);
        return ok;
    }
    if (g_remote_initing) { ut_remote_unlock(lk); return 0; }
    g_remote_initing = 1;
    for (int i = 0; i < MAX_CPUS; i++) {
        g_remote_offer_ut[i] = -1;
        g_remote_offer_owner[i] = -1;
        g_remote_active[i] = 0;
        g_remote_owner[i] = -1;
        g_remote_cancel[i] = 0;
    }
    ut_remote_unlock(lk);

    if (!process64_ap_sched_ready()) { lk = ut_remote_lock(); g_remote_initing = 0; ut_remote_unlock(lk); return -2; }
    uint32_t cnt = smp_get_cpu_count();
    if (cnt < 2) { lk = ut_remote_lock(); g_remote_initing = 0; ut_remote_unlock(lk); return -3; }
    {
        extern int smp_cpu_is_online(uint32_t cpu_id);
        int made = 0, last_pid = -1;
        uint32_t n = (cnt < MAX_CPUS) ? cnt : MAX_CPUS;
        for (uint32_t cc = 0; cc < n; cc++) {
            if (!smp_cpu_is_online(cc)) continue;
            int pid = process64_create_suspended("uthread_runner",
                                                 uthread_remote_runner_entry, 4);
            if (pid <= 0) continue;
            process64_set_parent_pid(pid, 0);
            process64_set_affinity(pid, (int)cc);
            process64_enqueue_pid(pid);
            if (cc == 0) {
                extern void process64_set_bsp_runner_placement(int pid);
                process64_set_bsp_runner_placement(pid);
            }
            g_remote_runner_idx[cc] = pid;
            last_pid = pid;
            made++;
        }
        if (made == 0) { lk = ut_remote_lock(); g_remote_initing = 0; ut_remote_unlock(lk); return -4; }
        lk = ut_remote_lock();
        g_remote_runner_cpu = 0;
        g_remote_ready = 1;
        g_remote_initing = 0;
        __sync_synchronize();
        ut_remote_unlock(lk);
        uint64_t pf = print_lock_acquire();
        vga_puts_nolock("[UTREMOTE] init runners=");
        vga_put_hex_nolock((uint64_t)made);
        vga_puts_nolock(" pid0=");
        vga_put_hex_nolock((uint64_t)g_remote_runner_idx[0]);
        vga_puts_nolock(" pid1=");
        vga_put_hex_nolock((uint64_t)g_remote_runner_idx[1]);
        vga_puts_nolock("\n");
        print_lock_release(pf);
        return last_pid;
    }
}

/* ---- V0.57.8：线程退出 ------------------------------------------------
 * 目标：一条用户线程结束自己时，不终止整进程，而是让 CPU 直接回到同进程的
 * 下一个就绪线程。
 *
 * 实现方式：syscall 返回走的是 sysretq，RIP/RFLAGS/RSP 分别来自
 * rcx / r11 / g_syscall_ustack_slot。所以只要能在这条 syscall 的内核栈上
 * 重建目标线程的整套返回帧，sysretq 就会"落到"目标线程且不回到当前线程。
 * 具体重建在 uthread_apply_redirect() 里做，由 entry_64.S 在 handler
 * 返回后调用。
 *
 * 找不到兄弟线程时返回 0 且不改变任何状态 —— 线程继续跑，
 * 绝不因为一次 thread_exit 把整个进程带走。 */
/* 重定向标志已改为 per-CPU（GS:0x30），见 syscall64_thread_redirect_slot_ptr()。
 * 旧的全局 g_thr_redirect_flag 已删除：SMP2 下会被另一颗核的 syscall 返回消费。 */

int uthread_exit_current(void)
{
    { uint64_t pf = print_lock_acquire();
      vga_puts_nolock("[UT] exit ticks2=");
      vga_put_hex_nolock(__atomic_load_n(&g_ut_n2_ticks, __ATOMIC_RELAXED));
      vga_puts_nolock(" switches=");
      vga_put_hex_nolock(__atomic_load_n(&g_ut_switches, __ATOMIC_RELAXED));
      vga_puts_nolock("\n"); print_lock_release(pf); }

    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0) return 0;

    int cur = -1, is_remote = 0, exiting_tid = 0;
    uint64_t remote_saved = 0, clear_tid = 0;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner) { ut_unlock(lk); return 0; }
    is_remote = (g_remote_active[c] && g_ut[cur].remote_cpu == c);
    exiting_tid = g_ut[cur].tid;
    remote_saved = g_ut[cur].remote_saved_rsp;
    clear_tid = g_ut[cur].clear_tid;
    g_ut[cur].clear_tid = 0;
    if (is_remote) {
        /* 远程线程仍在本线程内核栈上执行退出清理；槽位保持 used=1 且
         * run_cpu/remote_cpu=c 占位，切回 runner 栈后再由
         * ut_remote_finish_return() 回收，防止 BSP 复用同一内核栈。 */
        g_ut[cur].state = UT_FREE;
        { uint64_t rl = ut_remote_lock();
          g_remote_return_kind[c] = UT_RET_CLEAR;
          ut_remote_unlock(rl); }
    } else {
        g_ut[cur].used = 0;    /* kstack_top 保留，槽位复用 */
        g_ut[cur].state = UT_FREE;
        g_ut[cur].run_cpu = -1;
    g_ut[cur].stack_busy = 0;
        g_ut[cur].remote_cpu = -1;
        g_ut[cur].remote_saved_rsp = 0;
        g_ut_cur[c] = -1;
    }
    ut_unlock(lk);

    /* Linux 线程退出语义：CLONE_CHILD_CLEARTID 的地址清零，
     * 并唤醒在它上面 FUTEX_WAIT 的 pthread_join。copy_to_user/wake 不在
     * uthread 锁内执行，避免和进程/futex 锁形成反向加锁。 */
    if (clear_tid) {
        extern int copy_to_user(void *dst, const void *src, unsigned long size);
        extern int hepu_futex_wake(uint64_t uaddr, int n);
        int zero = 0;
        copy_to_user((void *)clear_tid, &zero, sizeof(int));
        hepu_futex_wake(clear_tid, 1);
        uthread_futex_wake(clear_tid, 1);
    }

    {
        extern int user_process_clone_untrack(int owner, int thread_pid);
        user_process_clone_untrack(owner, exiting_tid);
    }
    if (is_remote) {
        /* C2：AP 上的远程线程不能走 sys_exit 返回用户路径，也不能重定向到
         * 正在另一核运行的兄弟线程；切回 runner 内核栈后由其循环继续调度。 */
        ut_remote_resume_runner(c, cur, exiting_tid, remote_saved);
    }

    /* 找同 owner 下一个 READY 线程；兄弟可能正在 UT_SLEEPING/UT_BLOCKED，
     * 直接返回 0 会被 sys_exit 当作"整进程退出"把主线程一起带走。 */
    int next = -1, next_tid = 0;
    for (;;) {
        int others = 0;
        lk = ut_lock();
        ut_wake_expired_locked();
        for (int i = 0; i < MAX_UTHREADS; i++) {
            if (g_ut[i].used && g_ut[i].owner == owner &&
                g_ut[i].state == UT_READY &&
                g_ut[i].run_cpu < 0 && g_ut[i].remote_cpu < 0) { next = i; break; }
        }
        if (next >= 0) {
            g_ut_cur[c] = next;
            g_ut[next].run_cpu = c;
            next_tid = g_ut[next].tid;
            ut_unlock(lk);
            break;
        }
        for (int i = 0; i < MAX_UTHREADS; i++)
            if (g_ut[i].used && g_ut[i].owner == owner) others++;
        ut_unlock(lk);
        if (!others) return 0;   /* 真是最后一条线程：交给 sys_exit 结束进程 */
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    }
    {
        extern uint64_t *syscall64_thread_redirect_slot_ptr(void);
        *syscall64_thread_redirect_slot_ptr() = 1;
    }
    uthread_note_exit_redirect(exiting_tid, next_tid);

    { uint64_t pf = print_lock_acquire();
      vga_puts_nolock("[UTHREAD] thread exit tid=");
      vga_put_hex_nolock((uint64_t)exiting_tid);
      vga_puts_nolock(" -> switch to tid=");
      vga_put_hex_nolock((uint64_t)next_tid);
      vga_puts_nolock("\n"); print_lock_release(pf); }
    return 1;
}

/* 32 位 int80 帧：0=rbp 1=rdi 2=rsi 3=rdx 4=rcx 5=rbx 6=rax 7=eip 8=cs 9=eflags 10=esp 11=ss。
 * 保存当前线程并切换到同 owner 的下一条 READY 线程；用于 futex 等待时真正让出 CPU
 * （旧实现把整个进程标 blocked 却没人消费该标志，等待线程只能反复忙等）。 */
static void ut_save32_frame(uthread_t *t, uint64_t *f)
{
    ut_fx_save(t);
    t->raw[8]  = f[0];  t->raw[9]  = f[1];  t->raw[10] = f[2];
    t->raw[11] = f[3];  t->raw[12] = f[4];  t->raw[13] = f[5];
    t->raw[14] = 0;     /* futex 返回值为 0；原 rax=240 不能带回用户态 */
    t->rip = f[7];
    t->cs = f[8];
    t->rflags = f[9];
    t->rsp = f[10];
    t->ss = f[11];
    t->sret_rip = t->rip;
    t->sret_rflags = t->rflags;
    t->sustack = t->rsp;
    t->compat32 = 1;
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000102));
    t->gsbase = ((uint64_t)hi << 32) | lo;
}

static void ut_restore32_frame(uthread_t *t, uint64_t *f, uint64_t *out_rax)
{
    f[0] = t->raw[8];  f[1] = t->raw[9];  f[2] = t->raw[10];
    f[3] = t->raw[11]; f[4] = t->raw[12]; f[5] = t->raw[13];
    f[6] = t->raw[14];
    f[7] = t->rip;
    f[8] = t->cs ? t->cs : 0x2B;
    f[9] = t->rflags;
    f[10] = t->rsp;
    f[11] = t->ss ? t->ss : 0x33;
    __asm__ volatile("wrmsr" : :
                     "c"(0xC0000102),
                     "a"((uint32_t)(t->gsbase & 0xFFFFFFFFULL)),
                     "d"((uint32_t)(t->gsbase >> 32)));
    /* OPEN-C2-06: 32 位 compat 线程从 CPL3 走 int 0x80 时，CPU 先按
     * TSS.RSP0 压 5 槽硬件帧再由入口搬到 %gs:0x00；切线程不切 TSS 会让
     * 硬件帧短暂落在别的线程/进程栈顶（双核并发时直接互踩）。 */
    {
        uint64_t kst = ut_effective_kstack(t);
        if (kst) {
            extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
            gdt64_set_kernel_stack_tag(kst, 0x14);
        }
    }
    ut_fx_restore(t);
    t->stack_busy = 1;
    if (out_rax) *out_rax = t->raw[14];
}

/* 调用方须持 g_ut_lock。 */
static int ut_find_ready32(int owner, int cur)
{
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (i != cur && g_ut[i].used && g_ut[i].owner == owner &&
            g_ut[i].compat32 && g_ut[i].state == UT_READY &&
            g_ut[i].run_cpu < 0 && g_ut[i].remote_cpu < 0 && !g_ut[i].stack_busy &&
            ut_rip_mapped(g_ut[i].rip))
            return i;
    }
    return -1;
}

/* 调用方须持 g_ut_lock。 */
static int ut_find_ready64(int owner, int cur)
{
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (i != cur && g_ut[i].used && g_ut[i].owner == owner &&
            !g_ut[i].compat32 && g_ut[i].state == UT_READY &&
            g_ut[i].run_cpu < 0 && g_ut[i].remote_cpu < 0 && !g_ut[i].stack_busy &&
            ut_rip_mapped(g_ut[i].rip))
            return i;
    }
    return -1;
}

/* 64 位 syscall 帧 f 指向 r15 槽（15 个 GPR，无 ds/es）：
 *   f[0]=r15 ... f[4]=r11 f[9]=rdi f[10]=rsi f[11]=rdx f[12]=rcx f[13]=rbx f[14]=rax
 * 在 sys_futex 里保存当前线程时，rcx/r11 已经是 syscall 指令留下的返回 RIP/RFLAGS。 */
static void ut_save_syscall64(uthread_t *t, uint64_t *f)
{
    ut_fx_save(t);
    for (int i = 0; i < 15; i++) t->raw[i] = f[i];
    t->rip = f[12];
    t->rflags = f[4] | 0x202ULL;
    {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        t->rsp = *syscall64_ustack_slot_ptr();
    }
    t->sret_rip = t->rip;
    t->sret_rflags = t->rflags;
    t->sustack = t->rsp;
    t->cs = 0x23;
    t->ss = 0x1B;
    t->compat32 = 0;
    if (t->tid == 0x3EA) ut_dbg_record(2, t, f);
    {
        uint32_t lo, hi;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100));
        uint64_t nf = ((uint64_t)hi << 32) | lo;
        if (t->tid == 0x3EA) {
            uint64_t q0 = 0;
            extern int copy_from_user(void *, const void *, unsigned long);
            if (nf >= 0x10000ULL) (void)copy_from_user(&q0, (const void *)(uintptr_t)nf, 8);
            if (nf != t->fsbase || q0 != nf) {
                uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[FSCHG] sys tid=3EA old="); vga_put_hex_nolock(t->fsbase);
                vga_puts_nolock(" new="); vga_put_hex_nolock(nf);
                vga_puts_nolock(" q0="); vga_put_hex_nolock(q0);
                vga_puts_nolock("\n"); print_lock_release(pf);
            }
        }
        t->fsbase = nf;
    }
}

/* 把目标线程的 64 位上下文写回当前 syscall 返回帧，并更新 per-CPU 槽 / TLS / FX。
 * out_rax 为目标线程恢复后的 rax；调用方（sys_futex）把它作为系统调用返回值，
 * entry_64.S 会把它写进帧里的 rax 槽后再 sysretq。 */
static void ut_restore_syscall64(uthread_t *t, uint64_t *f, uint64_t *out_rax)
{
    if (t->tid == 0x3EA) ut_dbg_record(5, t, f);
    for (int i = 0; i < 15; i++) f[i] = t->raw[i];
    f[12] = t->rip;             /* rcx = 返回 RIP */
    f[4]  = t->rflags | 0x200ULL; /* r11 = RFLAGS（IF=1） */
    {
        extern uint64_t *syscall64_kstack_slot_ptr(void);
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
        {
            uint64_t kst = ut_effective_kstack(t);
            if (kst) {
                *syscall64_kstack_slot_ptr() = kst;
                /* OPEN-C2-06: 让出后 sysretq 直接回用户态，下一次 IRQ 的栈
                 * 由 TSS.RSP0 决定；主线程回 process64 栈。 */
                extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
                gdt64_set_kernel_stack_tag(kst, 0x15);
            }
        }
        *syscall64_ustack_slot_ptr() = t->rsp;
        syscall64_set_pcpu_user_ctx(t->rip, t->rsp, t->rflags);
        extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
        g_syscall_ret_rip = t->sret_rip;
        g_syscall_ret_rflags = t->sret_rflags;
    }
    {
        uint32_t lo = (uint32_t)(t->fsbase & 0xFFFFFFFFULL);
        uint32_t hi = (uint32_t)(t->fsbase >> 32);
        __asm__ volatile("wrmsr" : : "c"(0xC0000100), "a"(lo), "d"(hi));
    }
    ut_fx_restore(t);
    t->stack_busy = 1;
    if (out_rax) *out_rax = t->raw[14];
}

/* 调用方须持 g_ut_lock（当前 CR3 为 owner 页表，地址已由 sys_futex 预检）。
 * 在锁内用无缺页的 present 检查+直接读重查 futex 字，不调用会打印/睡眠的
 * copy_from_user。返回 0=成功读到，-1=地址不再可读。 */
static int ut_futex_read_u32_locked(uint64_t uaddr, uint32_t *out)
{
    extern int verify_user_read(const void *user_ptr, unsigned long size);
    if (!out || !verify_user_read((const void *)(uintptr_t)uaddr, sizeof(uint32_t)))
        return -1;
    int ac = hepu_user_access_enter();
    *out = *(volatile uint32_t *)(uintptr_t)uaddr;
    hepu_user_access_exit(ac);
    return 0;
}

/* 以 iretq 完整恢复一条用户线程的 GPR 并进入 CPL3（不返回）。
 * 不能走 ut_restore_syscall64/sysretq：sysret 用 RCX/R11 装 RIP/RFLAGS，
 * 会毁掉被时钟中断保存的主线程现场（实测 Xorg 主线程随后 0x99DC8C48
 * 野指针 #PF）。*/
static void __attribute__((noreturn)) ut_enter_slot_user_iret(uthread_t *t)
{
    extern void uthread_enter_user_iret(uint64_t *raw, uint64_t rip,
                                        uint64_t rsp, uint64_t rflags,
                                        uint64_t cs, uint64_t ss);
    extern uint64_t *syscall64_kstack_slot_ptr(void);
    extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
    ut_fx_restore(t);
    {
        uint32_t lo = (uint32_t)(t->fsbase & 0xFFFFFFFFULL);
        uint32_t hi = (uint32_t)(t->fsbase >> 32);
        __asm__ volatile("wrmsr" : : "c"(0xC0000100), "a"(lo), "d"(hi));
    }
    {
        uint64_t kst = ut_effective_kstack(t);
        if (kst) {
            *syscall64_kstack_slot_ptr() = kst;
            extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
            gdt64_set_kernel_stack_tag(kst, 0x17);
        }
    }
    syscall64_set_pcpu_user_ctx(t->rip, t->rsp, t->rflags);
    uthread_enter_user_iret(t->raw, t->rip, t->rsp, t->rflags | 0x200ULL,
                            t->cs ? t->cs : 0x23ULL, t->ss ? t->ss : 0x1BULL);
    __builtin_unreachable();
}

/* OPEN-C2-06: 本地轮转的 64 位非主 uthread 在长等待 syscall（如 epoll_wait）
 * 里主动睡眠 ms 毫秒并切到同 owner 的 READY 兄弟线程，避免：
 *   1) 调 process64_schedule 把 TSS.RSP0/进程上下文改回 process64 栈；
 *   2) 直接返回 0 让线程在用户/内核间空转，导致用户态 tick 太少、主线程饿死。
 * 到期由 ut_wake_expired_locked() 置回 READY，timer tick 轮转回来时从保存的
 * syscall 返回帧继续（rax=0，即一次 0 事件唤醒，调用方重试扫描）。
 * 返回 1=已切到兄弟线程（f/out_rax 已换成目标现场），0=无 READY 兄弟线程。 */
int uthread_pause_current64(uint64_t *f, uint64_t ms, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (!f || owner < 0 || ms == 0) return 0;
    uint64_t lk = ut_lock();
    if (g_remote_active[c]) { ut_unlock(lk); return 0; }
    {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    int cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || g_ut[cur].compat32 || g_ut[cur].is_main) {
        ut_unlock(lk);
        return 0;
    }
    ut_flush_unbusy_locked(c);
    int next = ut_find_ready64(owner, cur);
    if (next < 0) { ut_unlock(lk); return 0; }
    extern uint64_t pit64_get_ms(void);
    ut_save_syscall64(&g_ut[cur], f);
    g_ut[cur].raw[14] = 0;
    g_ut[cur].state = UT_SLEEPING;
    g_ut[cur].futex_addr = 0;
    g_ut[cur].futex_bitset = 0xFFFFFFFFu;
    g_ut[cur].sleep_until = pit64_get_ms() + ms;
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut_cur[c] = next;
    g_ut[next].run_cpu = c;
    (void)f;
    (void)out_rax;
    /* 不恢复当前 syscall 帧、不 sysret：用 iretq 完整恢复 target 线程现场。
     * 保持 IF=0 直到 iretq（目标 RFLAGS 自带 IF=1）。 */
    spinlock_unlock(&g_ut_lock);
    ut_enter_slot_user_iret(&g_ut[next]);
}

/* 64 位 futex 按线程阻塞：返回 0=未跟踪当前线程（调用方按伪唤醒退回用户重查），
 * 1=已切到同 owner 的 READY 兄弟线程（f/out_rax 已换成目标现场），
 * 2=原地等待后醒来（out_rax 为 0 或 -ETIMEDOUT），
 * 3=锁内重查发现值已变（调用方返回 -EAGAIN），-14=地址失效。
 * deadline_ms=0 表示无限等待。 */
int uthread_futex_wait_current64(uint64_t *f, uint64_t uaddr, uint32_t expected,
                                 uint64_t deadline_ms, uint32_t bitset,
                                 uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0) return 0;

    int cur = -1;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || g_ut[cur].compat32) { ut_unlock(lk); return 0; }
    /* OPEN-C2-10: 已经不在上一线程的栈上，先归还 deferred stack_busy。
     * 旧等待只靠 timer tick 的 ut_flush_unbusy_locked，但阻塞在 futex
     * 的内核等待循环里时 tick 不再回调用户轮转，兄弟线程永远带
     * stack_busy=1 被 ut_find_ready64 跳过，导致整核卡死。 */
    ut_flush_unbusy_locked(c);
    /* OPEN-C2-04：futex unlock/wake 也需要 g_ut_lock。sys_futex 在取锁前
     * 的 copy_from_user 值和这里入队之间若有 unlock+wake，唤醒会落在尚未
     * BLOCKED 的线程上而丢失。持锁后重查用户值：值已变直接 EAGAIN；
     * 值未变则在同一把锁内标 BLOCKED 并登记 futex_addr，wake 必然能看到。 */
    {
        uint32_t curval = 0;
        if (ut_futex_read_u32_locked(uaddr, &curval) != 0) {
            ut_unlock(lk);
            return -14;
        }
        if (curval != expected) {
            ut_unlock(lk);
            return 3;
        }
    }
    int is_remote = (g_remote_active[c] && g_ut[cur].remote_cpu == c);
    int cur_tid = g_ut[cur].tid;
    uint64_t remote_saved = g_ut[cur].remote_saved_rsp;

    g_ut[cur].run_cpu = c;
    ut_save_syscall64(&g_ut[cur], f);
    g_ut[cur].raw[14] = 0;          /* 被唤醒时 futex 返回 0；超时会被改写成 -110 */
    g_ut[cur].state = UT_BLOCKED;
    g_ut[cur].futex_addr = uaddr;
    g_ut[cur].futex_until = deadline_ms;
    g_ut[cur].futex_bitset = bitset ? bitset : 0xFFFFFFFFu;

    if (is_remote) {
        /* OPEN-C2-04：ut_lock() 已经关中断；这里直接 spinlock_unlock 保留 IF=0，
         * 不能走 ut_unlock（会按调用前 IF=1 执行 sti）。在 sti 到下一指令的
         * 窗口里挂起定时器会进入 smp_timer_tick->process64_schedule，把 runner
         * 上下文保存到当前 uhtread 内核栈上；恢复时 %r15 等寄存器/栈帧被
         * 后续线程复用覆盖，yield 拿着损坏的 saved 值 resume，RIP 变成
         * __stack_chk_guard（PANIC-0D）。 */
        spinlock_unlock(&g_ut_lock);
        ut_remote_yield_slot(c, cur, cur_tid, remote_saved, 0);
    }

    ut_flush_unbusy_locked(c);
    int next = ut_find_ready64(owner, cur);
    if (next < 0) {
        ut_unlock(lk);
        for (;;) {
            lk = ut_lock();
            ut_flush_unbusy_locked(c);
            ut_wake_expired_locked();
            if (!g_ut[cur].used) { ut_unlock(lk); return 0; }
            if (g_ut[cur].state == UT_READY) {
                uint64_t rv = g_ut[cur].raw[14];
                g_ut[cur].futex_addr = 0;
                g_ut[cur].futex_until = 0;
                g_ut[cur].futex_bitset = 0xFFFFFFFFu;
                g_ut_cur[c] = cur;
                g_ut[cur].run_cpu = c;
                ut_unlock(lk);
                if (out_rax) *out_rax = rv;
                return 2;
            }
            next = ut_find_ready64(owner, cur);
            if (next >= 0) {
                g_ut[cur].run_cpu = -1;
                ut_defer_unbusy_locked(c, cur);
                g_ut_cur[c] = next;
                g_ut[next].run_cpu = c;
                ut_restore_syscall64(&g_ut[next], f, out_rax);
                ut_unlock(lk);
                return 1;
            }
            ut_unlock(lk);
            __asm__ volatile("sti; hlt; cli" ::: "memory");
        }
    }
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut_cur[c] = next;
    g_ut[next].run_cpu = c;
    ut_restore_syscall64(&g_ut[next], f, out_rax);
    ut_unlock(lk);
    return 1;
}

/* 返回 0=未阻塞（退回用户重试），1=已切到兄弟线程，2=原地等待后醒来（out_rax 为返回值），
 * 3=锁内重查值已变（调用方返回 -EAGAIN），-14=地址失效。
 * deadline_ms 是 pit64_get_ms() 基准的绝对毫秒（0=无限等）。 */
int uthread_futex_wait_current32(uint64_t *f, uint64_t uaddr, uint32_t expected,
                                 uint64_t deadline_ms, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0) return 0;
    int cur = -1;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || !g_ut[cur].compat32) { ut_unlock(lk); return 0; }
    ut_flush_unbusy_locked(c);
    {
        uint32_t curval = 0;
        if (ut_futex_read_u32_locked(uaddr, &curval) != 0) {
            ut_unlock(lk);
            return -14;
        }
        if (curval != expected) {
            ut_unlock(lk);
            return 3;
        }
    }
    int is_remote = (g_remote_active[c] && g_ut[cur].remote_cpu == c);
    int cur_tid = g_ut[cur].tid;
    uint64_t remote_saved = g_ut[cur].remote_saved_rsp;
    g_ut[cur].run_cpu = c;
    ut_save32_frame(&g_ut[cur], f);
    g_ut[cur].raw[14] = 0;
    g_ut[cur].state = UT_BLOCKED;
    g_ut[cur].futex_addr = uaddr;
    g_ut[cur].futex_until = deadline_ms;
    g_ut[cur].futex_bitset = 0xFFFFFFFFu;
    if (is_remote) {
        spinlock_unlock(&g_ut_lock);   /* 保持 IF=0 直到切回 runner */
        ut_remote_yield_slot(c, cur, cur_tid, remote_saved, 0);
    }
    ut_flush_unbusy_locked(c);
    int next = ut_find_ready32(owner, cur);
    if (next < 0) {
        ut_unlock(lk);
        for (;;) {
            lk = ut_lock();
            ut_flush_unbusy_locked(c);
            ut_wake_expired_locked();
            if (!g_ut[cur].used) { ut_unlock(lk); return 0; }
            if (g_ut[cur].state == UT_READY) {
                uint64_t rv = g_ut[cur].raw[14];
                g_ut[cur].futex_addr = 0;
                g_ut[cur].futex_until = 0;
                g_ut_cur[c] = cur;
                g_ut[cur].run_cpu = c;
                ut_unlock(lk);
                if (out_rax) *out_rax = rv;
                return 2;
            }
            next = ut_find_ready32(owner, cur);
            if (next >= 0) {
                g_ut[cur].run_cpu = -1;
                ut_defer_unbusy_locked(c, cur);
                g_ut_cur[c] = next;
                g_ut[next].run_cpu = c;
                uthread_t *t = &g_ut[next];
                { extern uint64_t *syscall64_kstack_slot_ptr(void);
                  extern uint64_t *syscall64_ustack_slot_ptr(void);
                  if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
                  *syscall64_ustack_slot_ptr() = t->sustack;
                  extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
                  g_syscall_ret_rip = t->sret_rip;
                  g_syscall_ret_rflags = t->sret_rflags; }
                ut_restore32_frame(t, f, out_rax);
                ut_unlock(lk);
                return 1;
            }
            int others = 0;
            for (int i = 0; i < MAX_UTHREADS; i++)
                if (g_ut[i].used && g_ut[i].owner == owner) others++;
            if (!others) {
                g_ut[cur].state = UT_READY;
                g_ut[cur].futex_addr = 0;
                g_ut[cur].futex_until = 0;
                g_ut_cur[c] = cur;
                g_ut[cur].run_cpu = c;
                ut_unlock(lk);
                return 0;
            }
            ut_unlock(lk);
            __asm__ volatile("sti; hlt; cli" ::: "memory");
        }
    }
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut_cur[c] = next;
    g_ut[next].run_cpu = c;
    uthread_t *t = &g_ut[next];
    { extern uint64_t *syscall64_kstack_slot_ptr(void);
      extern uint64_t *syscall64_ustack_slot_ptr(void);
      if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
      *syscall64_ustack_slot_ptr() = t->sustack;
      extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
      g_syscall_ret_rip = t->sret_rip;
      g_syscall_ret_rflags = t->sret_rflags; }
    ut_restore32_frame(t, f, out_rax);
    ut_unlock(lk);
    return 1;
}

/* 唤醒到期的 UT_SLEEPING 线程。timer tick（CPL3）和 syscall 入口都会调用。 */
/* 调用方须持 g_ut_lock。 */
static void ut_wake_expired_locked(void)
{
    extern uint64_t pit64_get_ms(void);
    uint64_t now = pit64_get_ms();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used && g_ut[i].state == UT_SLEEPING &&
            g_ut[i].sleep_until && (int64_t)(now - g_ut[i].sleep_until) >= 0) {
            g_ut[i].state = UT_READY;
            g_ut[i].sleep_until = 0;
        }
        if (g_ut[i].used && g_ut[i].state == UT_BLOCKED &&
            g_ut[i].futex_addr && g_ut[i].futex_until &&
            (int64_t)(now - g_ut[i].futex_until) >= 0) {
            g_ut[i].state = UT_READY;
            g_ut[i].futex_addr = 0;
            g_ut[i].futex_until = 0;
            g_ut[i].futex_bitset = 0xFFFFFFFFu;
            g_ut[i].raw[14] = (uint64_t)(int64_t)-110; /* 32/64 位统一 ETIMEDOUT */
        }
    }
}

void uthread_wake_expired(void)
{
    uint64_t lk = ut_lock();
    ut_wake_expired_locked();
    ut_unlock(lk);
}

/* 32 位 compat 线程的 sleep：把当前线程标成 UT_SLEEPING 并切到同 owner 的
 * READY 兄弟线程，而不是在内核里返回 0 让用户态空转。被切走的线程到期后
 * 由 uthread_wake_expired() 置回 READY，tick 轮转回来时从原帧继续（nanosleep
 * 返回 0）。返回 1 表示已切换（out_rax 为新线程 eax）；0 表示没有可切换
 * 的兄弟线程，调用方应走普通阻塞睡眠。 */
int uthread_sleep_current32(uint64_t *f, uint64_t ms, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0 || ms == 0) return 0;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    int cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || !g_ut[cur].compat32) { ut_unlock(lk); return 0; }
    ut_flush_unbusy_locked(c);
    extern uint64_t pit64_get_ms(void);
    int is_remote = (g_remote_active[c] && g_ut[cur].remote_cpu == c);
    if (is_remote) {
        int cur_tid = g_ut[cur].tid;
        uint64_t remote_saved = g_ut[cur].remote_saved_rsp;
        ut_save32_frame(&g_ut[cur], f);
        g_ut[cur].raw[14] = 0;
        g_ut[cur].state = UT_SLEEPING;
        g_ut[cur].futex_addr = 0;
        g_ut[cur].sleep_until = pit64_get_ms() + ms;
        g_ut[cur].run_cpu = c;
        spinlock_unlock(&g_ut_lock);   /* 保持 IF=0 直到切回 runner */
        ut_remote_yield_slot(c, cur, cur_tid, remote_saved, 0);
    }
    int next = ut_find_ready32(owner, cur);
    if (next < 0) { ut_unlock(lk); return 0; }
    ut_save32_frame(&g_ut[cur], f);
    g_ut[cur].raw[14] = 0;          /* 被唤醒后 nanosleep 返回 0 */
    g_ut[cur].state = UT_SLEEPING;
    g_ut[cur].futex_addr = 0;
    g_ut[cur].sleep_until = pit64_get_ms() + ms;
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut_cur[c] = next;
    g_ut[next].run_cpu = c;
    uthread_t *t = &g_ut[next];
    { extern uint64_t *syscall64_kstack_slot_ptr(void);
      extern uint64_t *syscall64_ustack_slot_ptr(void);
      if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
      *syscall64_ustack_slot_ptr() = t->sustack;
      extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
      g_syscall_ret_rip = t->sret_rip;
      g_syscall_ret_rflags = t->sret_rflags; }
    ut_restore32_frame(t, f, out_rax);
    ut_unlock(lk);
    return 1;
}

/* 32 位 compat 线程的「可重入阻塞」：把当前 syscall 的返回地址回退到
 * int $0x80 指令处并保存现场，然后切到同 owner 的 READY 兄弟线程。
 * 被唤醒后用户态会以原 syscall 号/参数重新执行 int80（用于 /dev/dsp
 * 环满等待：内核态 sti;hlt 不会让 tick 轮转到兄弟线程，必须退出到用户态）。
 * 返回 1 表示已切换（out_rax 为新线程 eax）；0 表示无法切换/无兄弟，
 * 调用方应按原返回值返回。 */
int uthread_retry_current32(uint64_t *f, uint64_t ms, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0 || ms == 0) return 0;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    int cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || !g_ut[cur].compat32) { ut_unlock(lk); return 0; }
    ut_flush_unbusy_locked(c);
    uint64_t retip = f[7];
    if (retip < 2) { ut_unlock(lk); return 0; }
    uint8_t op[2];
    {
        extern int copy_from_user(void *, const void *, unsigned long);
        if (copy_from_user(op, (const void *)(uintptr_t)(retip - 2), 2) != 0 ||
            op[0] != 0xcd || op[1] != 0x80) {
            ut_unlock(lk);
            return 0;
        }
    }
    int next = ut_find_ready32(owner, cur);
    if (next < 0) { ut_unlock(lk); return 0; }
    ut_save32_frame(&g_ut[cur], f);
    /* ut_save32_frame 把 raw[14] 固定清零；重入 int80 需要恢复原 syscall 号。
     * f[6] 是 int80 入口保存的原始 rax（syscall nr）。 */
    g_ut[cur].raw[14] = f[6];
    g_ut[cur].rip = retip - 2;
    g_ut[cur].sret_rip = g_ut[cur].rip;
    g_ut[cur].state = UT_SLEEPING;
    g_ut[cur].futex_addr = 0;
    extern uint64_t pit64_get_ms(void);
    g_ut[cur].sleep_until = pit64_get_ms() + ms;
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut_cur[c] = next;
    g_ut[next].run_cpu = c;
    uthread_t *t = &g_ut[next];
    { extern uint64_t *syscall64_kstack_slot_ptr(void);
      extern uint64_t *syscall64_ustack_slot_ptr(void);
      if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
      *syscall64_ustack_slot_ptr() = t->sustack;
      extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
      g_syscall_ret_rip = t->sret_rip;
      g_syscall_ret_rflags = t->sret_rflags; }
    ut_restore32_frame(t, f, out_rax);
    ut_unlock(lk);
    return 1;
}

/* SysV 信号量阻塞（i386 int80）：调用者持有 sem_lock 时把当前线程登记为
 * UT_BLOCKED，并把保存的返回地址回退到 int $0x80 指令、eax=117。解锁后
 * 用 uthread_sem_switch_blocked32 切走/等待；被 semop(+1) 唤醒并再次被
 * 调度时，会从 int $0x80 重入内核重试同一组 sembuf（相当于自动重启）。 */
int uthread_sem_prepare_block32(uint64_t *f, uint64_t token)
{
    extern int copy_from_user(void *dst, const void *src, unsigned long size);
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0) return -1;
    uint64_t lk = ut_lock();
    {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return -1; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return -1;
    }
    int cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || !g_ut[cur].compat32) { ut_unlock(lk); return -1; }
    uint64_t retip = f[7];
    if (retip < 2) { ut_unlock(lk); return -1; }
    uint8_t op[2];
    if (copy_from_user(op, (const void *)(uintptr_t)(retip - 2), 2) != 0 ||
        op[0] != 0xcd || op[1] != 0x80) {
        ut_unlock(lk);
        return -1;  /* 不是 int80 返回点，不能安全重入 */
    }
    ut_save32_frame(&g_ut[cur], f);
    g_ut[cur].rip = retip - 2;
    g_ut[cur].sret_rip = g_ut[cur].rip;
    g_ut[cur].raw[14] = 117;   /* 重入 int80 时 eax=__NR_ipc */
    g_ut[cur].state = UT_BLOCKED;
    g_ut[cur].futex_addr = token;
    g_ut[cur].futex_until = 0;
    g_ut[cur].futex_bitset = 0xFFFFFFFFu;
    ut_unlock(lk);
    return cur;
}

/* 返回 1=已切到兄弟线程（f/out_rax 已换成新线程现场），2=原地醒来可重试，
 * 0=无其它线程可切换（已恢复 READY，调用方按 EAGAIN 退回）。 */
int uthread_sem_switch_blocked32(uint64_t *f, int cur, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = -1;
    int next = -1;
    for (;;) {
        uint64_t lk = ut_lock();
        ut_flush_unbusy_locked(c);
        ut_wake_expired_locked();
        if (cur < 0 || cur >= MAX_UTHREADS || !g_ut[cur].used) {
            ut_unlock(lk);
            return 0;
        }
        if (g_ut[cur].state == UT_READY) {
            g_ut[cur].futex_addr = 0; g_ut[cur].futex_until = 0;
            g_ut[cur].rip = f[7]; g_ut[cur].sret_rip = f[7]; g_ut[cur].raw[14] = 0;
            g_ut_cur[c] = cur;
            g_ut[cur].run_cpu = c;
            ut_unlock(lk);
            return 2;
        }
        owner = g_ut[cur].owner;
        next = ut_find_ready32(owner, cur);
        if (next >= 0) {
            g_ut[cur].run_cpu = -1;
            ut_defer_unbusy_locked(c, cur);
            g_ut_cur[c] = next;
            g_ut[next].run_cpu = c;
            uthread_t *t = &g_ut[next];
            { extern uint64_t *syscall64_kstack_slot_ptr(void);
              extern uint64_t *syscall64_ustack_slot_ptr(void);
              if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
              *syscall64_ustack_slot_ptr() = t->sustack;
              extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
              g_syscall_ret_rip = t->sret_rip;
              g_syscall_ret_rflags = t->sret_rflags; }
            ut_restore32_frame(t, f, out_rax);
            ut_unlock(lk);
            return 1;
        }
        int others = 0;
        for (int i = 0; i < MAX_UTHREADS; i++)
            if (i != cur && g_ut[i].used && g_ut[i].owner == owner) others++;
        if (!others) {
            g_ut[cur].state = UT_READY;
            g_ut[cur].futex_addr = 0; g_ut[cur].futex_until = 0;
            g_ut[cur].rip = f[7]; g_ut[cur].sret_rip = f[7]; g_ut[cur].raw[14] = 0;
            g_ut_cur[c] = cur;
            g_ut[cur].run_cpu = c;
            ut_unlock(lk);
            return 0;
        }
        ut_unlock(lk);
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    }
}

void uthread_sem_wake_waiters(uint64_t token)
{
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used && g_ut[i].state == UT_BLOCKED &&
            g_ut[i].futex_addr == token) {
            g_ut[i].state = UT_READY;
            g_ut[i].futex_addr = 0;
            g_ut[i].futex_until = 0;
            g_ut[i].futex_bitset = 0xFFFFFFFFu;
        }
    }
    ut_unlock(lk);
}

/* 调用方须持 g_ut_lock。 */
static int ut_futex_wake_bitset_locked(uint64_t uaddr, int n, uint32_t bitset)
{
    int owner = user_process_current_slot();
    int woke = 0;
    if (n <= 0) n = 1;
    if (bitset == 0) return 0;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (g_ut[i].used && g_ut[i].owner == owner &&
            g_ut[i].state == UT_BLOCKED && g_ut[i].futex_addr == uaddr &&
            (g_ut[i].futex_bitset & bitset) != 0) {
            g_ut[i].state = UT_READY;
            g_ut[i].futex_addr = 0;
            g_ut[i].futex_until = 0;
            g_ut[i].futex_bitset = 0xFFFFFFFFu;
            g_ut[i].raw[14] = 0;   /* 32/64 位统一正常唤醒返回 0 */
            if (++woke >= n) break;
        }
    }
    return woke;
}

int uthread_futex_wake_bitset(uint64_t uaddr, int n, uint32_t bitset)
{
    uint64_t lk = ut_lock();
    int woke = ut_futex_wake_bitset_locked(uaddr, n, bitset);
    ut_unlock(lk);
    { static int fww=0; if (fww < 40) { fww++; extern int vga_printf(const char*,...);
        if (0) vga_printf("[FUTEX] wake addr=%x n=%d woke=%d tid=%d\n", (unsigned)uaddr, n, woke, uthread_current_tid()); } }
    return woke;
}

int uthread_futex_wake(uint64_t uaddr, int n)
{
    return uthread_futex_wake_bitset(uaddr, n, 0xFFFFFFFFu);
}

/* i386 compat 线程 exit(1)：int80 返回路径没有 64 位 sysret 的重定向逻辑，
 * 必须在 int80_frame_t 上直接重建兄弟线程的 iret 现场，并返回它的 eax。
 * f 槽位：0=rbp 1=rdi 2=rsi 3=rdx 4=rcx 5=rbx 6=rax 7=eip 8=cs 9=eflags 10=esp 11=ss */
int uthread_exit_current32(uint64_t *f, uint64_t *out_rax)
{
    int c = ut_cpu();
    int owner = user_process_current_slot();
    if (owner < 0) return 0;
    int cur = -1, exiting_tid = 0, is_remote = 0;
    uint64_t clear_tid = 0, remote_saved = 0;
    uint64_t lk = ut_lock();
    if (!g_remote_active[c]) {
        extern uint64_t *syscall64_ustack_slot_ptr(void);
        int synced = ut_sync_current(c, owner, *syscall64_ustack_slot_ptr());
        if (synced < 0) { ut_unlock(lk); return 0; }
    }
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    cur = g_ut_cur[c];
    if (g_ut[cur].owner != owner || !g_ut[cur].compat32) { ut_unlock(lk); return 0; }
    clear_tid = g_ut[cur].clear_tid;
    exiting_tid = g_ut[cur].tid;
    is_remote = (g_remote_active[c] && g_ut[cur].remote_cpu == c);
    remote_saved = g_ut[cur].remote_saved_rsp;
    g_ut[cur].clear_tid = 0;
    if (is_remote) {
        g_ut[cur].state = UT_FREE;
        { uint64_t rl = ut_remote_lock();
          g_remote_return_kind[c] = UT_RET_CLEAR;
          ut_remote_unlock(rl); }
    } else {
        g_ut[cur].used = 0;
        g_ut[cur].state = UT_FREE;
        g_ut[cur].run_cpu = -1;
    g_ut[cur].stack_busy = 0;
        g_ut[cur].remote_cpu = -1;
        g_ut_cur[c] = -1;
    }
    ut_unlock(lk);

    if (clear_tid) {
        extern int copy_to_user(void *dst, const void *src, unsigned long size);
        extern int hepu_futex_wake(uint64_t uaddr, int n);
        int zero = 0;
        copy_to_user((void *)clear_tid, &zero, sizeof(int));
        hepu_futex_wake(clear_tid, 1);
        uthread_futex_wake(clear_tid, 1);
    }
    { extern int user_process_clone_untrack(int owner, int thread_pid);
      user_process_clone_untrack(owner, exiting_tid); }
    if (is_remote) {
        ut_remote_resume_runner(c, cur, exiting_tid, remote_saved);
    }

    /* 同 uthread_exit_current：等一个 READY 兄弟（主线程可能正睡在
     * UT_SLEEPING 里），绝不能无兄弟时回落成整进程退出。 */
    int next = -1;
    for (;;) {
        int others = 0;
        lk = ut_lock();
        ut_wake_expired_locked();
        for (int i = 0; i < MAX_UTHREADS; i++) {
            if (g_ut[i].used && g_ut[i].owner == owner &&
                g_ut[i].compat32 && g_ut[i].state == UT_READY &&
                g_ut[i].run_cpu < 0 && g_ut[i].remote_cpu < 0 &&
                ut_rip_mapped(g_ut[i].rip)) { next = i; break; }
        }
        if (next >= 0) {
            g_ut_cur[c] = next;
            g_ut[next].run_cpu = c;
            uthread_t *t = &g_ut[next];
            { extern uint64_t *syscall64_kstack_slot_ptr(void);
              extern uint64_t *syscall64_ustack_slot_ptr(void);
              if (t->kstack_top) *syscall64_kstack_slot_ptr() = t->kstack_top;
              *syscall64_ustack_slot_ptr() = t->sustack;
              extern uint64_t g_syscall_ret_rip, g_syscall_ret_rflags;
              g_syscall_ret_rip = t->sret_rip;
              g_syscall_ret_rflags = t->sret_rflags; }
            ut_restore32_frame(t, f, out_rax);
            ut_unlock(lk);
            return 1;
        }
        for (int i = 0; i < MAX_UTHREADS; i++)
            if (g_ut[i].used && g_ut[i].owner == owner) others++;
        ut_unlock(lk);
        if (!others) return 0;
        __asm__ volatile("sti; hlt; cli" ::: "memory");
    }
}

/* 在 syscall 返回帧上重建目标线程上下文。
 * f 指向 syscall 帧的 r15 槽（与 IRQ 帧不同：syscall 帧没有 ds/es 那两个槽）：
 *   f[0]=r15 f[1]=r14 f[2]=r13 f[3]=r12 f[4]=r11 f[5]=r10 f[6]=r9 f[7]=r8
 *   f[8]=rbp f[9]=rdi f[10]=rsi f[11]=rdx f[12]=rcx f[13]=rbx f[14]=rax
 * 注意：rcx/r11 在 sysretq 语义下分别是 RIP/RFLAGS，必须用 t->rip/t->rflags
 * 覆盖，不能直接搬 raw[12]/raw[4]（那两个是普通寄存器快照）。 */
uint64_t uthread_apply_redirect(uint64_t *f)
{
    int c = ut_cpu();
    uint64_t lk = ut_lock();
    if (g_ut_cur[c] < 0 || g_ut_cur[c] >= MAX_UTHREADS || !g_ut[g_ut_cur[c]].used) {
        ut_unlock(lk);
        return 0;
    }
    /* OPEN-M2-08-03：目标线程 RIP 所在页已被 unmap 时不要恢复它，
     * 摘掉后从同 owner 的 READY 线程里另选一个。 */
    int guard = 0;
    while (guard++ < MAX_UTHREADS) {
        int ti = g_ut_cur[c];
        if (ti < 0 || ti >= MAX_UTHREADS || !g_ut[ti].used) { ut_unlock(lk); return 0; }
        if (ut_rip_mapped(g_ut[ti].rip)) break;
        { static int skip_log_n;
          if (skip_log_n < 4) {
              skip_log_n++;
              { uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[UTHREAD] drop unmapped tid=");
                vga_put_hex_nolock((uint64_t)g_ut[ti].tid);
                vga_puts_nolock(" rip=");
                vga_put_hex_nolock(g_ut[ti].rip);
                vga_puts_nolock("\n"); print_lock_release(pf); }
          } }
        { int owner = g_ut[ti].owner, next = -1;
          g_ut[ti].used = 0;
          g_ut[ti].state = UT_FREE;
          g_ut[ti].run_cpu = -1;
          g_ut[ti].remote_cpu = -1;
          for (int i = 0; i < MAX_UTHREADS; i++) {
              if (g_ut[i].used && g_ut[i].owner == owner &&
                  g_ut[i].state == UT_READY && g_ut[i].run_cpu < 0 &&
                  g_ut[i].remote_cpu < 0 && ut_rip_mapped(g_ut[i].rip)) {
                  next = i; break;
              }
          }
          if (next < 0) { g_ut_cur[c] = -1; ut_unlock(lk); return 0; }
          g_ut_cur[c] = next;
          g_ut[next].run_cpu = c; }
    }
    uthread_t *t = &g_ut[g_ut_cur[c]];

    for (int i = 0; i < 15; i++) f[i] = t->raw[i];
    f[12] = t->rip;             /* rcx = 目标 RIP */
    f[4]  = t->rflags;          /* r11 = 目标 RFLAGS */

    extern uint64_t *syscall64_ustack_slot_ptr(void), *syscall64_kstack_slot_ptr(void);
    /* SB-17: 只写本核的 per-CPU 槽; t->sustack 与 t->rsp 的统一见 OPEN_BUGS */
    *syscall64_ustack_slot_ptr() = t->rsp;
    if (t->kstack_top) {
        *syscall64_kstack_slot_ptr() = t->kstack_top;
        extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
        gdt64_set_kernel_stack_tag(t->kstack_top, 0x16);
    }
    { extern void syscall64_set_pcpu_user_ctx(uint64_t, uint64_t, uint64_t);
      syscall64_set_pcpu_user_ctx(t->rip, t->rsp, t->rflags); }
    /* 线程退出后切到兄弟线程，FS_BASE 也必须跟着换，否则主线程会
     * 读到刚退出线程的 TLS（实测 main __thread 变量被写成最后一个线程的 id）。 */
    { uint32_t lo = (uint32_t)(t->fsbase & 0xFFFFFFFFULL);
      uint32_t hi = (uint32_t)(t->fsbase >> 32);
      __asm__ volatile("wrmsr" : : "c"(0xC0000100), "a"(lo), "d"(hi)); }

    ut_fx_restore(t);
    uint64_t rv = t->raw[14];
    ut_unlock(lk);
    return rv;          /* 作为返回值写进 rax 槽 */
}

/* 用户态时钟中断：保存当前线程，轮转同 owner 的下一个 */
void uthread_timer_tick(uint64_t *f)
{
    { extern int keyboard64_ut_dump_triggered(void);
      if (keyboard64_ut_dump_triggered())
          uthread_debug_dump_all("hotkey"); }
    uthread_wake_expired();
    int owner = user_process_current_slot();
    if (owner < 0) return;

    /* M1-01：IRQ 来自内核态（cs 的 CPL=0，即卡在 syscall/hlt 等待里）时，
     * 这条帧的 RIP/RSP 全是内核地址。如果照常 ut_save 进线程槽，
     * 下次 ut_restore 会用 sysretq 跳进内核地址；而且拿内核栈 RSP 去和
     * 用户栈做"最近距离"匹配必然认错线程（实测 socket 服务线程 recv 后
     * 再也走不到 echo write）。这里直接返回：中断原路回到被中断的
     * 内核代码，线程上下文一个字节都不动。 */
    if ((f[20] & 3) == 0) return;

    int c = ut_cpu();
    uint64_t lk = ut_lock();
    ut_flush_unbusy_locked(c);
    /* C2：AP 上的远程线程独占该核；只保存现场，不在本核轮转到其它线程。 */
    if (g_remote_active[c]) {
        int rc = g_ut_cur[c];
        if (rc < 0 || rc >= MAX_UTHREADS || !g_ut[rc].used) { ut_unlock(lk); return; }
        if (g_ut[rc].owner != owner) { ut_unlock(lk); return; }
        g_ut[rc].run_cpu = c;
        ut_save(&g_ut[rc], f);
        ut_unlock(lk);
        return;
    }
    /* 当前线程索引必须和实际在跑的线程对上：进程换核/同 owner 多线程时，
     * g_ut_cur[c] 可能还是上一颗核或上一条线程的槽，不能直接 ut_save。 */
    if (ut_sync_current(c, owner, f[22]) < 0) { ut_unlock(lk); return; }

    int cur = g_ut_cur[c];
    g_ut[cur].run_cpu = c;
    ut_save(&g_ut[cur], f);
    /* 进程级切换不会通知 uthread：同一 CPU 上旧 owner 的线程可能残留
     * run_cpu=c。当前帧已证明 CPU c 正在执行 owner 的 cur，其余任何
     * run_cpu==c 都是陈旧占用；不清理会让 offer 永久跳过该 READY 线程
     * （OPEN-C2-07：Xorg 0x3EA run_cpu=1 残留后不再被远程调度）。 */
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (i == cur) continue;
        if (g_ut[i].used && g_ut[i].state == UT_READY &&
            !g_ut[i].stack_busy && g_ut[i].run_cpu == c)
            g_ut[i].run_cpu = -1;
    }
    ut_try_offer_remote_locked(c, owner, cur);

    /* 远程 runner 正忙/已有 offer 时，同 owner 的 READY 非主线程先最多让出
     * 30 个 tick 的本地轮转机会，等 runner 空出来走远程 dispatch；超时或
     * runner 空闲则照常本地调度，避免远程线程长自旋时饿死同进程兄弟线程。 */
    if (g_remote_ready && owner >= 0 && owner < MAX_UTHREAD_OWNERS) {
        int busy = 0;
        for (int cc = 0; cc < MAX_CPUS; cc++) {
            if (cc == c || g_remote_runner_idx[cc] <= 0) continue;
            if (g_remote_active[cc] || g_remote_offer_ut[cc] >= 0) { busy = 1; break; }
        }
        int eligible = 0;
        if (busy) {
            for (int i = 0; i < MAX_UTHREADS; i++) {
                if (i == cur || !g_ut[i].used || g_ut[i].owner != owner) continue;
                if (g_ut[i].is_main || g_ut[i].no_remote || g_ut[i].state != UT_READY) continue;
                if (g_ut[i].run_cpu >= 0 || g_ut[i].remote_cpu >= 0 || g_ut[i].stack_busy) continue;
                if (!ut_rip_mapped(g_ut[i].rip)) continue;
                eligible = 1; break;
            }
        }
        if (busy && eligible && g_remote_wait_ticks[owner] < 30) {
            g_remote_wait_ticks[owner]++;
            ut_unlock(lk);
            return;
        }
        g_remote_wait_ticks[owner] = 0;
    }

    /* 同 owner 的线程清单：只包含本核可轮转的线程；已交给远程 runner 或
     * 正在别的核运行的线程不能进入本地轮转。 */
    int idx[MAX_UTHREADS], n = 0, pos = -1;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used || g_ut[i].owner != owner) continue;
        if (g_ut[i].state != UT_READY) continue;
        if (i != cur && (g_ut[i].remote_cpu >= 0 || g_ut[i].run_cpu >= 0 || g_ut[i].stack_busy)) continue;
        if (i != cur && !ut_rip_mapped(g_ut[i].rip)) {
            static int skip_log_n;
            if (skip_log_n < 4) {
                skip_log_n++;
              { uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[UTHREAD] drop unmapped tid=");
                vga_put_hex_nolock((uint64_t)g_ut[i].tid);
                vga_puts_nolock(" rip=");
                vga_put_hex_nolock(g_ut[i].rip);
                vga_puts_nolock("\n"); print_lock_release(pf); }
            }
            g_ut[i].used = 0;
            g_ut[i].state = UT_FREE;
            g_ut[i].run_cpu = -1;
            g_ut[i].remote_cpu = -1;
            continue;
        }
        if (i == cur) pos = n;
        idx[n++] = i;
    }

    if (n >= 2) __atomic_add_fetch(&g_ut_n2_ticks, 1, __ATOMIC_RELAXED);
    if (n < 2) { ut_unlock(lk); return; }  /* 单线程：行为完全不变 */

    /* 时间片：每 10 个本 owner 的 tick（约 10ms）才真正切一次。
     * PIT 是 1000Hz，若每个 tick 都切，线程只能前进几条指令。 */
    if (owner < 0 || owner >= MAX_UTHREAD_OWNERS) { ut_unlock(lk); return; }
    if (++g_ut_owner_slice[owner] < 10) { ut_unlock(lk); return; }
    g_ut_owner_slice[owner] = 0;

    int next_i = idx[(pos + 1) % n];
    g_ut[cur].run_cpu = -1;
    ut_defer_unbusy_locked(c, cur);
    g_ut[next_i].run_cpu = c;
    g_ut_cur[c] = next_i;
    __atomic_add_fetch(&g_ut_switches, 1, __ATOMIC_RELAXED);
    ut_restore(&g_ut[next_i], f);
    ut_unlock(lk);
    { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
}

/* 当前进程是否有多条用户线程。内核里长时间忙等的系统调用（如 epoll_wait）
 * 在缺页/阻塞期间收不到"用户态 tick"，无法轮转到兄弟线程；调用方据此
 * 缩短等待并返回用户态，让出时间片。 */
int uthread_has_siblings(void)
{
    int owner = user_process_current_slot();
    if (owner < 0) return 0;
    int n = 0;
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++)
        if (g_ut[i].used && g_ut[i].owner == owner) n++;
    ut_unlock(lk);
    return n > 1;
}

/* 是否存在「当前可运行」的兄弟线程（不包括自己）。
 * 阻塞在 futex 的兄弟不会被内核 hlt 睡眠饿死；若把 BLOCKED 也算进来，
 * sys_sleep 会永远返回 0，steamcmd 的帧循环就把 nanosleep 变成百万次/秒
 * 的 clock_gettime 忙等（M5-00 自更新收尾阶段实测）。 */
int uthread_has_runnable_sibling(void)
{
    int owner = user_process_current_slot();
    if (owner < 0) return 0;
    int c = ut_cpu();
    uint64_t lk = ut_lock();
    int cur_tid = -1;
    if (g_ut_cur[c] >= 0 && g_ut_cur[c] < MAX_UTHREADS && g_ut[g_ut_cur[c]].used)
        cur_tid = g_ut[g_ut_cur[c]].tid;
    int owned = 0, found = 0;
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used || g_ut[i].owner != owner) continue;
        owned++;
        if (g_ut[i].state != UT_READY) continue;
        if (g_ut[i].tid == cur_tid) continue;
        found = 1;
    }
    /* 单线程进程（只有自己的主线程槽）没有兄弟线程。用户态桌面经
     * user_process_switch 直接切入新槽时 g_ut_cur 仍指向父进程主线程，
     * 主线程会被误判成「可运行兄弟」，导致 SYS_SLEEP 立即返回变成忙等
     * （K2.0 实测 hello-gui 几秒内 ticks=79361）。 */
    if (owned <= 1) found = 0;
    ut_unlock(lk);
    return found;
}

/* ============================================================================
 * V0.58.1: 只读统计 —— 任务管理器 / 文档取证用
 * ----------------------------------------------------------------------------
 * 这里只读 g_ut[] 与计数器，不改任何调度状态，也不会引入新的全局单值槽。
 * ========================================================================== */
int uthread_get_stats(int *total, int *active, int *last_parent, int *last_child)
{
    int act = 0;
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++)
        if (g_ut[i].used) act++;
    ut_unlock(lk);
    if (total)       *total       = __atomic_load_n(&g_ut_total_created, __ATOMIC_RELAXED);
    if (active)      *active      = act;
    if (last_parent) *last_parent = __atomic_load_n(&g_ut_last_parent_tid, __ATOMIC_RELAXED);
    if (last_child)  *last_child  = __atomic_load_n(&g_ut_last_child_tid, __ATOMIC_RELAXED);
    return act;
}

/* 逐项快照：供界面列出活跃线程（slot, tid, owner, state, rip） */
int uthread_snapshot(int idx, int *tid, int *owner, int *state, uint64_t *rip)
{
    int seen = 0;
    int found = 0;
    uint64_t lk = ut_lock();
    for (int i = 0; i < MAX_UTHREADS; i++) {
        if (!g_ut[i].used) continue;
        if (seen == idx) {
            if (tid)   *tid   = g_ut[i].tid;
            if (owner) *owner = g_ut[i].owner;
            if (state) *state = g_ut[i].state;
            if (rip)   *rip   = g_ut[i].rip;
            found = 1;
            break;
        }
        seen++;
    }
    ut_unlock(lk);
    return found;
}

/* 记录授受关系（thread_exit 重定向成功后调用） */
void uthread_note_exit_redirect(int from_tid, int to_tid)
{
    __atomic_store_n(&g_ut_last_exit_from, from_tid, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ut_last_exit_to, to_tid, __ATOMIC_RELAXED);
}

/* 最近一次 thread_exit 的去向（0 表示还没发生过） */
void uthread_get_last_exit(int *from_tid, int *to_tid)
{
    int from = __atomic_load_n(&g_ut_last_exit_from, __ATOMIC_RELAXED);
    int to = __atomic_load_n(&g_ut_last_exit_to, __ATOMIC_RELAXED);
    if (from_tid) *from_tid = from;
    if (to_tid)   *to_tid   = to;
}
