/* ============================================================================
 * 赫普OS 64位 - 用户态进程管理（增强版）
 * V0.10.11: 优先级调度、时间片、进程统计、阻塞/唤醒
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "spinlock.h"
#include "process64.h"
#include "domain64.h"
#include "capability64.h"
#include "devfs64.h"
#include "security64.h"

int process64_get_count(void);
int process64_create_suspended(const char *name, void (*entry)(void), int priority);
int process64_set_affinity(int pid, int cpu);
int process64_ap_sched_ready(void);

#define MAX_PROCESSES PROCESS64_MAX_SLOTS
#define PROCESS_STACK_SIZE 8192
#define USER_CODE_BASE 0x400000
#define USER_STACK_BASE 0x700000

/* 优先级定义 */
#define PRIORITY_IDLE     0
#define PRIORITY_LOW      1
#define PRIORITY_NORMAL   2
#define PRIORITY_HIGH     3
#define PRIORITY_REALTIME 4
#define PRIORITY_COUNT    5

/* 默认时间片（毫秒） */
#define DEFAULT_TIME_SLICE 100

/* 进程状态 */
#define PROC_STATE_UNUSED  0
#define PROC_STATE_READY   1
#define PROC_STATE_RUNNING 2
#define PROC_STATE_BLOCKED 3
#define PROC_STATE_ZOMBIE  4

/* 寄存器上下文（x86_64） */
typedef struct {
    uint64_t rax, rbx, rcx, rdx;
    uint64_t rsi, rdi, rbp, rsp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rip, rflags;
    uint64_t cs, ss, ds, es, fs, gs;
    uint64_t cr3;
    /* V0.57.0: SSE/FPU 状态保存区。
     * 内核主体用 -mno-sse 编, 但 Lua(以及将来的 FreeType)是 -msse2 —— 一旦
     * 线程切换不保存 xmm, 两个线程的浮点状态会互相污染, 表现为"偶发数字错误"。
     * FXSAVE 要求 512 字节缓冲且 16 字节对齐: 结构整体 aligned(16), cr3 结束在
     * [200], 这里用 8 字节占位把 fx_area 推到 [208] (208 = 13*16)。 */
    uint64_t _fxpad;
    uint8_t fx_area[512];
    /* M2-07: FS_BASE (offset 720)。FS_BASE 不是 iret/sysret 自动恢复的寄存器，
     * 抢占切到另一个用户进程时若不在 context_switch 里换，回来的进程会带着
     * 别人的 TLS 跑（实测 Xorg main 在 free() 里用 dash 的 TLS 缺页）。 */
    uint64_t fsbase;
    /* M5-00: i386 compat 用户态 GS base（TLS）。
     * 32 位进程进入内核后 swapgs 把用户 TLS 放到 MSR_KERNEL_GS_BASE；进程被抢占
     * 切到 64 位进程时，64 位进程的 sysret 会把它改成 percpu，切回来时如果
     * 不恢复，steamcmd 的 %gs TLS 就变成 percpu，表现为偶发 manifest 验签失败。
     * 必须与 fsbase 一起在 context_switch_64 里保存/恢复。 */
    uint64_t kernel_gsbase;
    /* OPEN-C2-09: 进程在内核态时的 GS_BASE 也必须随上下文保存/恢复。
     * 同一进程可能被预抢占在 syscall 上下文(GS=percpu)或 idle/内核线程
     * 上下文(GS=0)；context_switch 只换 KERNEL_GS_BASE 会让新进程继承
     * 错误的一侧，返回用户态时 user_process_switch 的 gsb!=0 判断随即
     * 失效，首次 syscall 的 swapgs 落到 GS_BASE=0 的 BIOS IVT 上。 */
    uint64_t gsbase;
} __attribute__((packed, aligned(16))) process_context_t;

/* 汇编(entry_64.S 的 fxsave 208(%rdi) / fxrstor 208(%rsi))写死了 fx_area 的偏移,
 * 结构一改就会静默保存/恢复到错误位置 —— 用编译期断言把它钉住。 */
_Static_assert(__builtin_offsetof(process_context_t, fx_area) == 208,
               "fx_area 必须在 context 偏移 208, 与 entry_64.S 的 fxsave/fxrstor 一致");
_Static_assert((__builtin_offsetof(process_context_t, fx_area) % 16) == 0,
               "FXSAVE 缓冲必须 16 字节对齐");
_Static_assert(__builtin_offsetof(process_context_t, fsbase) == 720,
               "fsbase 必须在 context 偏移 720，与 entry_64.S 一致");
_Static_assert(__builtin_offsetof(process_context_t, kernel_gsbase) == 728,
               "kernel_gsbase 必须在 context 偏移 728，与 entry_64.S 一致");
_Static_assert(__builtin_offsetof(process_context_t, gsbase) == 736,
               "gsbase 必须在 context 偏移 736，与 entry_64.S 一致");

/* 进程控制块 */
typedef struct {
    int pid;
    int state;
    int priority;
    int cpu_id;           /* 分配的CPU ID */
    uint64_t time_slice;       /* 当前剩余时间片 */
    uint64_t default_slice;    /* 默认时间片 */
    uint64_t runtime;          /* 总运行时间（tick） */
    uint64_t context_switches; /* 上下文切换次数 */
    uint64_t create_time;      /* 创建时间 */
    process_context_t context;
    uint8_t *stack;
    uint64_t stack_size;
    uint8_t *page_table;  /* PML4 */
    char name[32];
    int exit_code;
    int parent_pid;
    int env_type;          /* V0.20.46: 0=native, 1=linux_compat, 2=win_compat(预留) */
    int domain_id;         /* V0.54: 所属隔离域 ID */
    uint64_t mem_pages;    /* 已映射物理页数（RSS） */
    uint64_t mem_limit;    /* 内存上限(页), 0=无限制 */
    uint32_t cap_mask;     /* 能力位图(域ACL) */
    uint64_t signal_handlers[32];  /* signal handler函数指针 */
    int pending_signals;       /* 待处理信号位图 */
    /* V0.58.4: 归属标记 —— 本进程当前正在哪个 CPU 上执行, -1 = 未运行。
       存在的意义: context_switch_64 是「保存 old、从 new 恢复」, 若两个核
       同时对同一进程做这件事, 栈指针会被两个核互相覆盖, 而且不报错、只是
       静默写坏内存。选进程时用这个标记把「已被别的核占着」的进程跳过。 */
    volatile int running_on;
    /* M2-07: syscall 退出时从 per-CPU %gs:0x08 取用户 RSP；进程切换必须
     * 保存/恢复该值，否则回到被切走的进程时会拿到别的进程的用户栈。 */
    uint64_t user_stack_slot;
    /* C2 OPEN-C2-02: 该 fork 子进程由 AP 上的父进程创建并被显式放到 BSP，
     * BSP 定时 tick 只有看到此标记才参与 process64 轮转，避免启动期/普通
     * 顶层上下文被通用调度提前切换。 */
    int bsp_fork_placed;
    int bsp_tick_placed;   /* BSP 定时 tick 可主动切入：子进程由其它核 fork 放置 */
} process_t;

_Static_assert((__builtin_offsetof(process_t, context) % 16) == 0,
               "process_context_t 在 PCB 里要 16 字节对齐, 否则 fx_area 失配");

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t val);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int hepu_is_user_address(uintptr_t addr, size_t size);
extern uint64_t *syscall64_ustack_slot_ptr(void);
extern uint64_t pmm64_alloc_page(void);
extern uint64_t pmm64_alloc_pages(size_t count);
extern void pmm64_free_page(uint64_t addr);

static process_t processes[MAX_PROCESSES];

/* V0.58.3: 供 sys_ps 用的取值接口。
 * syscall64_full.c 之前自己 typedef 了一份 process_t，字段顺序与这里的真实
 * 结构不一致（真实结构里 name[32] 排在 process_context_t/stack/page_table
 * 之后，偏移远大于调用方以为的 24），于是 ps 读到的 name 是别的字段的字节，
 * mem_pages 也永远是 0。把取值收进本文件，调用方不必也不该复制结构定义。
 * 返回 1 = 该槽有效，0 = 空槽跳过。 */
int process64_get_ps_fields(int idx, int *pid, int *ppid, int *state, int *prio,
                            uint64_t *mem_pages, char name[32])
{
    if (idx < 0 || idx >= MAX_PROCESSES) return 0;
    if (processes[idx].state == 0) return 0;
    if (pid) *pid = processes[idx].pid;
    if (ppid) *ppid = processes[idx].parent_pid;
    if (state) *state = processes[idx].state;
    if (prio) *prio = processes[idx].priority;
    if (mem_pages) *mem_pages = processes[idx].mem_pages;
    if (name) {
        int k = 0;
        for (; k < 31 && processes[idx].name[k]; k++) name[k] = processes[idx].name[k];
        for (; k < 32; k++) name[k] = 0;   /* 尾部补零, 不留上一条的残字 */
        name[31] = 0;
    }
    return 1;
}

/* V0.20.62: 公开访问器（hepu ps 用） */
process_t *process64_get_table(void) { return processes; }

/* 视图层唯一只读快照：不暴露 process_t 布局 */
int process64_snapshot(process64_stat_t *out, int max)
{
    int count = 0;

    if (!out || max <= 0) return 0;

    for (int i = 0; i < MAX_PROCESSES && count < max; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;

        out[count].pid = processes[i].pid;
        out[count].parent_pid = processes[i].parent_pid;
        out[count].state = processes[i].state;
        out[count].priority = processes[i].priority;
        out[count].cpu_id = processes[i].cpu_id;
        out[count].env_type = processes[i].env_type;
        out[count].domain_id = processes[i].domain_id;
        out[count].runtime = processes[i].runtime;
        out[count].mem_pages = processes[i].mem_pages;
        out[count].mem_limit = processes[i].mem_limit;

        int n = 0;
        while (n < 31 && processes[i].name[n]) {
            out[count].name[n] = processes[i].name[n];
            n++;
        }
        out[count].name[n] = 0;
        count++;
    }
    return count;
}
/* V0.58.4: current_pid 原来是全局单值。SMP 下两个核各跑各的进程，单值会被
   另一个核覆盖 —— process64_get_current() 的 PID 回退分支、
   process64_get_current_pid()、以及 process64_create 记录 parent_pid 都会拿到
   "另一个核的当前进程"。改为 per-CPU。单核行为完全不变。 */
static volatile int per_cpu_current_pid[16];  /* 16 = MAX_CPUS */

/* 取当前 CPU 的当前 PID（内部用，不加锁：调度路径本来就在锁内调用） */
/* helper 实现在 per_cpu_current_idx 之后 */
static int next_pid = 1;
static int process_initialized = 0;
/* V0.60.x: "本次 create 不要入就绪队列" 的一次性开关。
 *
 * create_suspended 原来是"先 create(已入队), 再摘队"。中间有一个 tick 窗口:
 * 新进程优先级若高于 idle(0), 那一刻 BSP 就会被切到它, 而它是不打算跑的常驻线程
 * (无限循环不 yield), 桌面主循环再也拿不回 CPU —— 表现为启动停在
 * "Created process: khouse" 之后。回归里 desk=0 的偶发就是它。
 * 改成从源头不入队, 窗口消失。 */
static uint64_t scheduler_ticks = 0;

/* Per-CPU当前进程索引（每个CPU独立运行） */
static volatile int per_cpu_current_idx[16];  /* 16 = MAX_CPUS */
/* C2 OPEN-C2-03: 切换后延迟清理旧进程 running_on。
 * context_switch_64 没有"旧栈上执行后续代码"的机会，必须由新上下文恢复后
 * 的第一段 C 代码把 running_on 清成 -1；否则 waitpid 会太早回收僵尸 PCB，
 * 父核复用槽位时 AP 还在 context_switch/退出路径上使用旧栈与 PCB。 */
static volatile int g_switch_old_idx[16];

/* SMP 完整化: 每核专属 idle 槽。
 *
 * 为什么必须有: per_cpu_current_idx[] 原来统一初始化为 0, 也就是各核都指向
 * BSP 的 processes[0]。AP 一旦参与调度, 会把这个"属于 BSP 的 idle"当成自己的
 * old —— 把 AP 的 rsp/rbp 写进它的 context, 等 BSP 回到 idle 时用的是 AP 的栈。
 * 所以每个参与调度的核必须有自己的一份 idle PCB。
 *
 * 约定: pid = PROC_CPU_IDLE_PID_BASE + cpu_id, 用 pid 判定而不加结构体字段,
 * 避免改动 process_t 布局(其 context 偏移被 _Static_assert 钉住)。
 * idle 永不进就绪队列, 只在"本核无活可干"时被切回。 */
#define PROC_CPU_IDLE_PID_BASE 900
static int g_cpu_idle_idx[16];
static int g_ap_sched_ready = 0;
static void proc_bind_cpu_idles(void);
static int proc_reap_orphans_locked(uint32_t cpu);
static int proc_is_cpu_idle(const process_t *p)
{
    /* pid=0 是 BSP 的 idle —— 它承载的正是桌面主循环, 同样不能入就绪队列:
     * 一旦入队, AP 会把它"窃取"走, 两个核同时执行桌面主循环。 */
    return p && (p->pid == 0 || p->pid >= PROC_CPU_IDLE_PID_BASE);
}

static int sched_cur_pid_internal(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t cur = smp_get_current_cpu();
    return (cur < 16) ? per_cpu_current_pid[cur] : 0;
}

/* 导出当前 CPU 的当前进程 PID。V0.58.4: 原实现缺失（syscall64_full.c 里只
   extern 声明过，从未定义），且语义是全局单值。现在按 CPU 取。 */
int process64_get_current_pid(void)
{
    return sched_cur_pid_internal();
}

/* 调试快照：读取指定 CPU 当前进程 PID（只读，不取调度锁）。 */
int process64_get_pid_on_cpu(int cpu)
{
    if (cpu < 0 || cpu >= 16) return 0;
    return per_cpu_current_pid[cpu];
}
/* C2 OPEN-C2-06: 读取指定 CPU 当前进程槽位，用于校验 uthread 槽位是否仍对应当前进程。 */
int process64_get_idx_on_cpu(int cpu)
{
    if (cpu < 0 || cpu >= 16) return -1;
    return per_cpu_current_idx[cpu];
}
/* C2 OPEN-C2-06: 主线程恢复时使用所属进程的 process64 内核栈（而非独立
 * uthread kstack），保证主线程仍可按普通进程被调度/中断；非主线程才用
 * 各自独立 kstack。找不到时返回 0，调用方回退 t->kstack_top。 */
uint64_t process64_stack_top_for_user_slot(int uslot)
{
    extern int user_process_proc64_slot(int uslot);
    int i = user_process_proc64_slot(uslot);
    if (i < 0 || i >= MAX_PROCESSES) return 0;
    if (!processes[i].stack || processes[i].stack_size == 0) return 0;
    return (uint64_t)processes[i].stack + processes[i].stack_size;
}
static int next_cpu_assign = 0;  /* 轮询分配CPU */

/* V0.58.4: 这里原本有个 scheduler_lock，只在 init 里 spinlock_init 过一次、
   从来没有被 lock/unlock —— 死变量。真正在保护调度路径的是 g_sched_lock
   （见 process64_schedule 上方），删掉这个误导性的旧锁。 */

/* 优先级队列（每个优先级一个链表头索引） */
static int ready_queue[PRIORITY_COUNT][MAX_PROCESSES];
static int ready_queue_count[PRIORITY_COUNT];
/* UP waitpid 的专用等待上下文：父进程在 sys_waitpid 里把 rsp/rbp/callee
 * 保存到这里，子进程退出时直接切回它，不经过 idle 就绪队列。 */
/* M2-07: wait 直接切换需要嵌套（Xorg 主进程等 fork 子进程，该子进程里的
 * dash 又等它的 vfork 子进程）。原来只有一套全局槽，嵌套时第二层把第一层
 * 的 ctx/栈副本覆盖，子进程退出后切不回真正的父进程。改为 LIFO 栈：
 * 每层一份 ctx、父栈快照、父 gs 槽与 64KB 栈副本。 */
#define UP_WAIT_MAX 4
static process_context_t g_up_wait_ctx[UP_WAIT_MAX];
static int g_up_wait_depth = 0;
static uint64_t g_up_wait_parent_kstack[UP_WAIT_MAX];
static uint64_t g_up_wait_parent_ursp[UP_WAIT_MAX];
static int g_up_wait_owner_cpu[UP_WAIT_MAX] = {-1,-1,-1,-1};
static int g_up_wait_child_pid[UP_WAIT_MAX] = {-1,-1,-1,-1};
static int g_up_wait_parent_idx[UP_WAIT_MAX];
static int g_up_wait_parent_pid[UP_WAIT_MAX];
/* waitpid(-1) 等待的是“任意一个孩子”：记录父进程的 user PID，
 * 任意 parent_pid 匹配的子进程退出都应切回父进程，而不是只等
 * 第一个被切进去的 spin_child。0 表示精确等待 child_pid。 */
static int g_up_wait_any_parent_key[UP_WAIT_MAX];
static uint8_t g_up_wait_stack[UP_WAIT_MAX][65536] __attribute__((aligned(16)));

static void proc_memset(void *dst, uint8_t val, int n) {
    uint8_t *d = (uint8_t*)dst;
    for (int i = 0; i < n; i++) d[i] = val;
}

/* 初始化进程管理 */

/* FXSAVE 区的默认值: 全 0 的 MXCSR 会屏蔽所有 SSE 异常, 全 0 的 FCW 会让 x87
 * 在有异常时行为怪异; 两者都用 Intel 复位后的标准值。 */
static void proc_init_fx(process_t *p)
{
    uint8_t *fx = p->context.fx_area;
    *(uint16_t *)(fx + 0)  = 0x037F;   /* FCW: 64 位精度, 所有异常屏蔽 */
    *(uint32_t *)(fx + 24) = 0x1F80;   /* MXCSR: 所有异常屏蔽 + round-to-nearest */
}

void process64_init(void)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        processes[i].state = PROC_STATE_UNUSED;
        processes[i].pid = -1;
    }
    for (int i = 0; i < PRIORITY_COUNT; i++) {
        ready_queue_count[i] = 0;
    }
    process_initialized = 1;
    scheduler_ticks = 0;

    /* 初始化per-CPU当前进程为idle（索引0） */
    for (int i = 0; i < 16; i++) {
        per_cpu_current_idx[i] = 0;
        g_switch_old_idx[i] = -1;
    }
    next_cpu_assign = 0;

    /* 初始化当前主线程为idle进程（PID=0） */
    processes[0].pid = 0;
    processes[0].state = PROC_STATE_RUNNING;
    processes[0].priority = PRIORITY_IDLE;
    processes[0].cpu_id = 0;  /* idle在BSP上 */
    processes[0].domain_id = DOMAIN_ID_KERNEL;  /* idle 属于内核域 */
    processes[0].default_slice = 10;
    processes[0].time_slice = 10;
    processes[0].context.rsp = 0;  /* 运行时由context_switch保存 */
    processes[0].context.rbp = 0;
    proc_init_fx(&processes[0]);
    proc_memset(processes[0].name, 0, 32);
    processes[0].name[0] = 'i'; processes[0].name[1] = 'd';
    processes[0].name[2] = 'l'; processes[0].name[3] = 'e';
    for (int _i = 0; _i < 16; _i++) { per_cpu_current_pid[_i] = 0; }
    {
        /* 用真实 APIC ID 而不是硬编码 0: QEMU 下 BSP=0, 但不能指望 */
        extern uint32_t smp_get_current_cpu(void);
        processes[0].running_on = (int)smp_get_current_cpu();
    }
    /* 其余槽位默认 0, 用 UNUSED 判定跳过, 这里统一置 -1 以明确语义 */
    for (int _i = 1; _i < MAX_PROCESSES; _i++) { processes[_i].running_on = -1; }

    /* 初始化隔离域表（创建 kernel/system/gui/linux-compat-0 预置域） */
    domain64_init();
    /* P2-3: 初始化域级 QoS */
    extern void qos_init(void);
    qos_init();
    /* P4: 初始化 hepua AI 助手 */
    extern void hepua_init(void);
    hepua_init();
    /* 初始化能力系统（mint/derive/revoke/check） */
    cap64_init();
    /* Dev-1: 初始化 dev capability（hepu_dev_mode → capability 化） */
    extern void hepu_dev_cap_init(void);
    hepu_dev_cap_init();
    /* 初始化 devfs（/dev/null, /dev/zero, /dev/console） */
    devfs64_init();
    /* 初始化安全裁决层（基于能力的域间访问控制） */
    sec64_init();

    /* SMP: 为每个在线 AP 绑一份自己的 idle, 并置 AP 调度就绪标志。
       必须在 process_initialized=1 之后(上面已置), 且 smp_init 已完成(online 表有效)。 */
    proc_bind_cpu_idles();

    vga_puts("[PROC64] Process manager initialized (32 procs, 5 priorities, idle=PID0)\n");
}

/* 获取进程数量 */
int process64_get_count(void)
{
    int count = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROC_STATE_UNUSED) count++;
    }
    return count;
}

/* 获取运行中进程数量 */
int process64_get_running_count(void)
{
    int count = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_READY ||
            processes[i].state == PROC_STATE_RUNNING) count++;
    }
    return count;
}

/* SB-23: 队列访问分「已持锁」与「自取锁」两套入口。
 * 调度器内部本来就在 sched_lock 里，直接调 _locked 版；create/唤醒这类
 * 无锁上下文调公开版。刻意不依赖 spinlock_lock 的同核递归 —— 递归
 * unlock 会把内层的 sti 提前执行，SB-14 已经在这上面栽过一次。 */
static uint64_t sched_lock_acquire(void);
static void sched_unlock_keep_cli(void);
static void sched_lock_release(uint64_t f);

/* 假定调用方已持 sched_lock */
static void add_to_ready_queue_locked(int idx)
{
    int prio = processes[idx].priority;
    if (prio < 0 || prio >= PRIORITY_COUNT) prio = PRIORITY_NORMAL;
    if (ready_queue_count[prio] < MAX_PROCESSES) {
        ready_queue[prio][ready_queue_count[prio]++] = idx;
        return;
    }
    /* 队列满：原来静默 return，进程留在 PROC_STATE_READY 却不在任何队列里，
     * 再也选不到 —— 变成僵尸态。至少让它可观测。 */
    {
        extern void vga_puts(const char *);
        extern void vga_put_hex(uint64_t);
        vga_puts("[SCHED] ready queue full prio=");
        vga_put_hex((uint64_t)prio);
        vga_puts(" idx=");
        vga_put_hex((uint64_t)idx);
        vga_puts("\n");
    }
}

/* SB-25: 入队后叫醒目标核。
 * 没有这一步时，新进程被 create 分到 AP，而 AP 正在 hlt 等下一个定时器；
 * 父进程紧接着 waitpid/yield，很容易在子进程第一次被调度前就看到 READY。
 * 只对待运行核发 RESCHEDULE，BSP 自身由调用方继续执行，不发自环 IPI。 */
static void kick_target_cpu(int idx)
{
    extern uint32_t smp_get_current_cpu(void);
    extern int smp_cpu_is_online(uint32_t cpu_id);
    extern int smp_ipi_send(int target, int type, uint64_t arg);
    int target = processes[idx].cpu_id;
    uint32_t self = smp_get_current_cpu();
    if (target < 0 || target >= 16 || target == (int)self) return;
    if (!smp_cpu_is_online((uint32_t)target)) return;
    smp_ipi_send(target, 1 /* IPI_MSG_RESCHEDULE */, 0);
}

static void add_to_ready_queue(int idx)
{
    uint64_t f = sched_lock_acquire();
    add_to_ready_queue_locked(idx);
    sched_lock_release(f);
    kick_target_cpu(idx);
}

/* 假定调用方已持 sched_lock */
static void remove_from_ready_queue_locked(int idx)
{
    int prio = processes[idx].priority;
    if (prio < 0 || prio >= PRIORITY_COUNT) return;
    for (int i = 0; i < ready_queue_count[prio]; i++) {
        if (ready_queue[prio][i] == idx) {
            for (int j = i; j < ready_queue_count[prio] - 1; j++) {
                ready_queue[prio][j] = ready_queue[prio][j+1];
            }
            ready_queue_count[prio]--;
            return;
        }
    }
}

static void remove_from_ready_queue(int idx)
{
    uint64_t f = sched_lock_acquire();
    remove_from_ready_queue_locked(idx);
    sched_lock_release(f);
}

/* K2.1: 进程创建串行锁。
 * 桌面切到 ring3 后，AP 的 fork 与 BSP 的后台服务监督会并发创建进程；
 * 旧实现无锁找空槽并共享 g_create_no_enqueue，曾把两个进程写进同一 PCB
 * （现场退化成 kernel STACK SMASHING / ut_wake_expired_locked canary RIP）。
 * 此锁只串行住 PCB 初始化 + 入队，顺序固定为 create_lock -> sched_lock。 */
static spinlock_t g_proc_create_lock = { 0u, 0xFFFFFFFFu, 0u };

static uint64_t proc_create_lock_acquire(void)
{
    uint64_t f;
    __asm__ volatile("pushfq\n\tpopq %0" : "=r"(f) :: "memory");
    __asm__ volatile("cli" ::: "memory");
    spinlock_lock(&g_proc_create_lock);
    return f;
}

static void proc_create_lock_release(uint64_t f)
{
    spinlock_unlock(&g_proc_create_lock);
    if (f & 0x200ULL) __asm__ volatile("sti" ::: "memory");
}

static int process64_create_ex(const char *name, void (*entry)(void), int priority, int no_enqueue);

/* 创建进程 */
int process64_create(const char *name, void (*entry)(void), int priority)
{
    return process64_create_ex(name, entry, priority, 0);
}

static int process64_create_ex(const char *name, void (*entry)(void), int priority, int no_enqueue)
{
    if (!process_initialized) return -1;
    uint64_t __lk = proc_create_lock_acquire();

    /* 找空闲PCB */
    int idx = -1;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) {
            idx = i;
            break;
        }
    }
    if (idx == -1) {
        vga_puts("[PROC64] No free process slot\n");
        proc_create_lock_release(__lk);
        return -1;
    }

    /* 初始化PCB */
    { extern void syscall64_clear_fork_snap(int); syscall64_clear_fork_snap(idx); }
    proc_memset(&processes[idx], 0, sizeof(process_t));
    { extern int user_process_set_proc64_slot(int, int);
      user_process_set_proc64_slot(idx, -1); }
    proc_init_fx(&processes[idx]);
    processes[idx].pid = next_pid++;
    processes[idx].state = PROC_STATE_READY;
    processes[idx].priority = (priority >= 0 && priority < PRIORITY_COUNT) ? priority : PRIORITY_NORMAL;
    processes[idx].mem_pages = 4;  /* 初始估计：代码页+栈页 */

    /* 轮询分配CPU */
    extern uint32_t smp_get_cpu_count(void);
    uint32_t cpu_cnt = smp_get_cpu_count();
    if (cpu_cnt == 0) cpu_cnt = 1;
    processes[idx].cpu_id = next_cpu_assign % cpu_cnt;
    next_cpu_assign++;
    /* OPEN-C2-09: 新内核线程的内核态 GS 约定是 GS_BASE=0、
     * KERNEL_GS_BASE=本核 percpu。旧代码 memset 后两者都是 0，若调度器
     * 从 idle/内核上下文切入，KERNEL_GS_BASE 被写 0，之后该线程调用
     * user_process_switch 进用户态时首次 syscall 就会因为 swapgs 后
     * GS=0 去读 BIOS IVT 而 double fault（AP 上 residentd 首个 syscall）。 */
    {
        extern uint64_t syscall64_percpu_addr(int cpu);
        processes[idx].context.gsbase = 0;
        processes[idx].context.kernel_gsbase = syscall64_percpu_addr((int)processes[idx].cpu_id);
    }
    processes[idx].default_slice = DEFAULT_TIME_SLICE * (PRIORITY_REALTIME - processes[idx].priority + 1) / 2;
    if (processes[idx].default_slice < 10) processes[idx].default_slice = 10;
    processes[idx].time_slice = processes[idx].default_slice;
    processes[idx].runtime = 0;
    processes[idx].context_switches = 0;
    processes[idx].create_time = scheduler_ticks;
    processes[idx].running_on = -1;  /* 新建进程还没在任何核上跑 */
    processes[idx].parent_pid = sched_cur_pid_internal();
    processes[idx].domain_id = domain64_env_to_id(processes[idx].env_type);

    /* 复制名称。V0.58.3: 先清零再拷 —— 槽位复用时会残留上一条进程的名字尾巴,
     * ps 里表现为 NAME 后面跟着乱码字节。 */
    proc_memset(processes[idx].name, 0, 32);
    if (name) {
        int i = 0;
        while (name[i] && i < 31) {
            processes[idx].name[i] = name[i];
            i++;
        }
        processes[idx].name[i] = 0;
    } else {
        processes[idx].name[0] = 'u';
        processes[idx].name[1] = 'n';
        processes[idx].name[2] = 'k';
        processes[idx].name[3] = 0;
    }

    /* 设置入口点和栈 */
    processes[idx].context.rip = (uint64_t)entry;
    processes[idx].context.cs = 0x08;
    processes[idx].context.ss = 0x10;
    processes[idx].context.rflags = 0x202; /* IF=1 */

    /* 分配内核线程栈（16KB） */
    /* SYS-06: fork 子进程在 SMP2 下会走 direct-wait，用自己独立的内核栈；
     * 16KB 在 syscall + 异常 + 串口打印的嵌套下会踩 canary（实测 forktest）。
     * 统一给 64KB，和 UP 的核内核栈同量级，避免 fork 路径出现两套栈深度。 */
    processes[idx].stack_size = 65536;
    uint64_t stack_phys = pmm64_alloc_pages(16);  /* 16页 = 64KB */
    if (!stack_phys) {
        vga_puts("[PROC64] Failed to allocate stack\n");
        /* V0.57.0: 失败即回收槽位。原实现直接 return -1, 把已经 memset 过、pid 已分配的
         * PCB 留在 READY 之外却又不是 UNUSED 的状态 —— 反复失败会耗尽 32 个槽位。 */
        processes[idx].state = PROC_STATE_UNUSED;
        processes[idx].pid = -1;
        proc_create_lock_release(__lk);
        return -1;
    }
    /* 注意: pmm64_alloc_pages 返回的是物理地址, 这里直接当虚拟地址用 —— 依赖内核段
     * 恒等映射(rdi 覆盖全部 RAM)。一旦以后引入非恒等映射的内核地址空间, 这里必须先把
     * 物理页映射进内核虚拟区再写栈顶, 否则就是往映射外的地址写。 */
    processes[idx].stack = (uint8_t *)stack_phys;

    /* 设置线程栈：栈顶压入入口地址，context_switch的ret会跳转 */
    uint64_t *stack_top = (uint64_t *)(processes[idx].stack + processes[idx].stack_size);
    *(--stack_top) = (uint64_t)entry;  /* 返回地址 = 入口函数 */
    processes[idx].context.rsp = (uint64_t)stack_top;
    processes[idx].context.rbp = (uint64_t)(processes[idx].stack + processes[idx].stack_size);

    /* 初始化所有寄存器为0（避免旧线程值导致问题） */
    processes[idx].context.rax = 0;
    processes[idx].context.rcx = 0;
    processes[idx].context.rdx = 0;
    processes[idx].context.rsi = 0;
    processes[idx].context.rdi = 0;
    processes[idx].context.r8 = 0;
    processes[idx].context.r9 = 0;
    processes[idx].context.r10 = 0;
    processes[idx].context.r11 = 0;
    processes[idx].context.rbx = 0;
    processes[idx].context.r12 = 0;
    processes[idx].context.r13 = 0;
    processes[idx].context.r14 = 0;
    processes[idx].context.r15 = 0;

    /* 添加到就绪队列 —— 挂起创建的线程从源头就不入队(no_enqueue 局部化，避免跨核串扰) */
    if (!no_enqueue) add_to_ready_queue(idx);
    int out_pid = processes[idx].pid;
    vga_puts("[PROC64] Created process: ");
    vga_puts(processes[idx].name);
    vga_puts(" (pid=");
    char pidbuf[8];
    int n = processes[idx].pid, i = 0;
    if (n == 0) pidbuf[i++] = '0';
    while (n > 0) { pidbuf[i++] = '0' + n % 10; n /= 10; }
    pidbuf[i] = 0;
    for (int j = 0; j < i / 2; j++) {
        char t = pidbuf[j]; pidbuf[j] = pidbuf[i-1-j]; pidbuf[i-1-j] = t;
    }
    vga_puts(pidbuf);
    vga_puts(", prio=");
    char priobuf[4];
    priobuf[0] = '0' + processes[idx].priority;
    priobuf[1] = 0;
    vga_puts(priobuf);
    vga_puts(")\n");
    proc_create_lock_release(__lk);
    return out_pid;
}

/* V0.57.0: 常驻内核服务线程入口。
 * 契约: 内核线程入口永不返回(返回会 ret 到栈顶之上的未定义地址), 且必须主动让出,
 * 否则单核上会把桌面主循环饿死。这里只做一次计数 + yield, 不做重活。 */
volatile uint64_t g_ksvc_beat = 0;

void process64_yield(void);   /* 前向声明: 定义在本文件靠后, 否则会隐式声明成 int() */

void ksvc_beat_entry(void)
{
    extern void vga_puts(const char *s);
    extern uint64_t pit64_get_ms(void);
    uint64_t last_log = 0;
    for (;;) {
        g_ksvc_beat++;
        /* 探针按时间节流。原来按次数(每 1000 次)根本节制不住: 空转循环一秒能跑上万轮,
         * 串口又慢, 实测把日志刷到 6 万行并把整机拖住。 */
        uint64_t now = pit64_get_ms();
        if (now - last_log >= 5000) { last_log = now; vga_puts("[KSVC] beat alive\n"); }
        process64_yield();
    }
}

/* V0.57.1: 另外两个常驻服务线程。
 * 都不是"凑数进程": 各自有真实职责与可观测产出, 没有职责就不建。
 *   khouse: 每秒唤醒一次桌面合成 —— 按需合成模式下, 时钟/温度这类"自己会变"的内容
 *           没有输入事件就不会重绘, 需要一个外部心跳。
 *   kstat : 维护 uptime 秒计数, 任务管理器摘要行直接读它显示。
 */
volatile uint32_t g_ksvc_uptime_s = 0;

/* SB-08 验收用的整行日志: 一次 vga_puts 拼好整行,
 * 分多次调用会被别的核插进来(实测打出 "fail=[KEYBOARD64] Keyboard initialized") */
static void sb08_log(uint32_t cpu, uint32_t ok, uint32_t fail, uint32_t bad, int has_bad)
{
    extern void vga_puts(const char *);
    char b[80]; int n = 0;
    const char *p1 = "[SB08] fpu probe cpu=";
    while (*p1) b[n++] = *p1++;
    b[n++] = '0'; b[n++] = 'x'; b[n++] = (char)(cpu < 10 ? '0' + cpu : 'a' + cpu - 10);
    const char *p2 = " ok=";
    while (*p2) b[n++] = *p2++;
    { uint32_t v = ok; char t[8]; int k = 0; if (!v) t[k++] = '0'; while (v) { uint32_t d = v & 0xF; t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; } while (k) b[n++] = t[--k]; }
    const char *p3 = " fail=";
    while (*p3) b[n++] = *p3++;
    { uint32_t v = fail; char t[8]; int k = 0; if (!v) t[k++] = '0'; while (v) { uint32_t d = v & 0xF; t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; } while (k) b[n++] = t[--k]; }
    if (has_bad) {
        const char *p4 = " first_bad_cpu=";
        while (*p4) b[n++] = *p4++;
        { uint32_t v = bad; char t[8]; int k = 0; if (!v) t[k++] = '0'; while (v) { uint32_t d = v & 0xF; t[k++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; } while (k) b[n++] = t[--k]; }
    }
    b[n++] = '\n'; b[n] = 0;
    vga_puts(b);
}

void khouse_entry(void)
{
    extern uint64_t pit64_get_ms(void);
    extern int sb08_fpu_probe(void);
    extern uint32_t smp_get_current_cpu(void);
    uint64_t last = 0;
    uint32_t ok = 0, fail = 0, beats = 0;
    for (;;) {
        uint64_t now = pit64_get_ms();
        if (now - last >= 1000) {
            last = now;
            /* S4：内核态 hpdesk 已从 64 位内核退役；ring3 桌面自带帧循环，
             * 这里不再往旧桌面置脏。 */
            /* SB-08: AP 侧浮点负载。放在 khouse 而不是 kstat ——
             * kstat 优先级最低, 实测会被调度到 BSP 并占住桌面主循环(desk=0)。
             * 每拍 200 次, 与 desktop64 主循环里的 BSP 负载并发跑。 */
            if (smp_get_current_cpu() != 0) {
                for (int k = 0; k < 200; k++) {
                    if (sb08_fpu_probe()) ok++; else fail++;
                }
                if (++beats <= 3) sb08_log(smp_get_current_cpu(), ok, fail, 0, fail ? 1 : 0);
            }
        }
        process64_yield();
    }
}

void kstat_entry(void)
{
    extern uint64_t pit64_get_ms(void);
    for (;;) {
        g_ksvc_uptime_s = (uint32_t)(pit64_get_ms() / 1000);
        process64_yield();
    }
}

/* OPEN-06 常驻用户态 daemon 的 AP 执行体。
 * 用户态返回现场已在 user_process.c 按 CPU 拆分，允许 BSP 同时运行另一个
 * 用户进程；但本线程仍被 hepu_exec 独占，不是通用 daemon 调度器。
 * g_resident_user_alive 供服务监督判断用户 ELF 是否还在跑；hepu_exec 返回
 * 即表示用户进程退出/失败，服务应报 FAILED。
 */
volatile int g_resident_user_alive = 0;
volatile int g_resident_exit_requested = 0;
int g_resident_thread_pid = 0;

static void residentd_entry(void)
{
    const char *argv[1];
    argv[0] = "/bin/resident.elf";
    extern int hepu_exec(const char *path, int argc, const char *const argv[]);
    vga_puts("[RESIDENT] launching user ELF on AP\n");
    g_resident_user_alive = 1;
    int rc = hepu_exec("/bin/resident.elf", 1, argv);
    g_resident_user_alive = 0;
    vga_puts("[RESIDENT] exec returned rc=");
    vga_put_hex((uint64_t)rc);
    vga_puts("\n");
    /* 用户 ELF 退出/崩溃后本线程不再有用户上下文，直接自摘成 ZOMBIE。
     * 旧实现只在 g_resident_exit_requested 时自摘，崩溃后线程留在就绪队列
     * 空转，监督器再 start 又会叠一个新线程。 */
    {
        extern int process64_set_zombie_current(int code);
        process64_set_zombie_current(0);
    }
    for (;;) process64_yield();
}

int resident64_spawn(void)
{
    extern uint32_t smp_get_cpu_count(void);
    extern int smp_cpu_is_online(uint32_t cpu_id);
    extern void process64_enqueue_pid(int pid);
    extern void process64_set_parent_pid(int pid, int parent_pid);

    if (!process64_ap_sched_ready()) return -2;   /* AP 调度未就绪 */
    uint32_t cnt = smp_get_cpu_count();
    if (cnt < 2) return -3;                       /* 单核没有 AP */
    int ap = -1;
    for (uint32_t c = 1; c < cnt && c < 16; c++) {
        if (smp_cpu_is_online(c)) { ap = (int)c; break; }
    }
    if (ap < 0) return -4;

    int pid = process64_create_suspended("residentd", residentd_entry, PRIORITY_NORMAL);
    if (pid <= 0) return pid;

    /* parent_pid=0 避免 process64_enqueue_pid 把亲和性改回发起核；
     * affinity 先落到 AP，再显式入队。 */
    process64_set_parent_pid(pid, 0);
    process64_set_affinity(pid, ap);
    process64_enqueue_pid(pid);

    g_resident_thread_pid = pid;
    g_resident_user_alive = 1;
    g_resident_exit_requested = 0;
    vga_puts("[RESIDENT] spawn pid=");
    vga_put_hex((uint64_t)pid);
    vga_puts(" cpu=");
    vga_put_hex((uint64_t)ap);
    vga_puts("\n");
    return pid;
}

/* V0.57.1: 创建"只登记、不参与调度"的线程。
 *
 * 为什么需要: 当前调度器只在 ready_queue 里挑人, 而 idle(PID0) 从未被放进就绪队列 ——
 * 于是只要有 >=2 个会主动 yield 的线程, 它们就会互相切换、永远不回到桌面主循环
 * (BSP 上跑的就是 idle 上下文)。实测: 建 3 个线程后整机停在启动阶段, 串口只剩心跳。
 * 所以除 kbeat 之外的常驻线程先"登记 PCB + 摘出就绪队列", 等 idle 能被正常切回
 * 再启用。任务管理器按真实状态显示, 不假装它们在跑。 */
int process64_create_suspended(const char *name, void (*entry)(void), int priority)
{
    int pid = process64_create_ex(name, entry, priority, 1);
    if (pid <= 0) return pid;
    int idx = -1;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid) { idx = i; break; }
    }
    if (idx < 0) return pid;
    int prio = processes[idx].priority;
    if (prio < 0 || prio >= PRIORITY_COUNT) return pid;
    for (int i = 0; i < ready_queue_count[prio]; i++) {
        if (ready_queue[prio][i] == idx) {
            for (int j = i; j < ready_queue_count[prio] - 1; j++)
                ready_queue[prio][j] = ready_queue[prio][j + 1];
            ready_queue_count[prio]--;
            break;
        }
    }
    return pid;
}

/* 按 pid 找进程槽索引（-1 = 没找到） */
int process64_index_of_pid(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) return i;
    }
    return -1;
}

/* 内核态同步 hepu_exec（桌面/Shell）执行期间，把本核调度槽临时切到本核 idle。
 * 游戏会话里 BSP 可能被调度到 fork 子进程槽(如 slot 6)，会话返回后 BSP
 * 继续跑桌面主循环，但 per_cpu_current_idx 仍是那个子进程槽；随后 hepu_exec
 * 拉起 logd 时会被绑到该槽，退出时被残留 fork 快照误判为 fork 子进程并永久 hlt。
 * enter/leave 保存并恢复调用前的槽位，使同步 exec 不继承历史调度槽身份。 */
static int g_kexec_saved_idx[16];
static int g_kexec_saved_pid[16];
static int g_kexec_depth[16];

void process64_kernel_exec_enter(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t c = smp_get_current_cpu();
    if (c >= 16) return;
    if (g_kexec_depth[c] == 0) {
        g_kexec_saved_idx[c] = per_cpu_current_idx[c];
        g_kexec_saved_pid[c] = per_cpu_current_pid[c];
        int target = (g_cpu_idle_idx[c] >= 0 && g_cpu_idle_idx[c] < MAX_PROCESSES)
                     ? g_cpu_idle_idx[c] : 0;
        per_cpu_current_idx[c] = target;
        per_cpu_current_pid[c] = processes[target].pid;
        { extern void syscall64_clear_fork_snap(int); syscall64_clear_fork_snap(target); }
    }
    g_kexec_depth[c]++;
}

void process64_kernel_exec_leave(void)
{
    extern uint32_t smp_get_current_cpu(void);
    uint32_t c = smp_get_current_cpu();
    if (c >= 16 || g_kexec_depth[c] <= 0) return;
    g_kexec_depth[c]--;
    if (g_kexec_depth[c] == 0) {
        per_cpu_current_idx[c] = g_kexec_saved_idx[c];
        per_cpu_current_pid[c] = g_kexec_saved_pid[c];
    }
}

/* 当前 CPU 上正在运行的进程槽索引（无有效值时 -1）。
 * sys_fork 用它给"父进程一份专属快照槽"，避免多进程并发 fork 互踩。 */
int process64_current_index(void)
{
    extern uint32_t smp_get_current_cpu(void);
    if (!process_initialized) return -1;
    uint32_t c = smp_get_current_cpu();
    if (c >= 16) return -1;
    int idx = per_cpu_current_idx[c];
    if (idx < 0 || idx >= MAX_PROCESSES) return -1;
    return idx;
}

/* 获取当前进程 */
process_t* process64_get_current(void)
{
    if (!process_initialized) return NULL;
    /* 返回当前CPU运行的进程 */
    extern uint32_t smp_get_current_cpu(void);
    uint32_t cur_cpu = smp_get_current_cpu();
    int idx = per_cpu_current_idx[cur_cpu];
    if (idx >= 0 && idx < MAX_PROCESSES && processes[idx].state != PROC_STATE_UNUSED) {
        return &processes[idx];
    }
    /* 回退：通过本 CPU 的当前 PID 查找 */
    int cur_pid = (cur_cpu < 16) ? per_cpu_current_pid[cur_cpu] : 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == cur_pid) {
            return &processes[i];
        }
    }
    return NULL;
}

/* SMP: 为每个在线 AP 建立专属 idle PCB 并绑定 per-CPU 当前进程。
 * 由 process64_init 末尾调用（此时 smp_init 的 online 表已有效）。 */
static void proc_bind_cpu_idles(void)
{
    extern uint32_t smp_get_current_cpu(void);
    extern int smp_cpu_is_online(uint32_t cpu_id);

    uint32_t bsp = smp_get_current_cpu();
    int bound = 0;

    for (int i = 0; i < 16; i++) g_cpu_idle_idx[i] = -1;
    if (bsp < 16) g_cpu_idle_idx[bsp] = 0;   /* BSP 的 idle 就是 processes[0] */

    for (int c = 0; c < 16; c++) {
        if (c == (int)bsp) continue;
        if (!smp_cpu_is_online((uint32_t)c)) continue;
        int slot = -1;
        for (int s = 1; s < MAX_PROCESSES; s++) {
            if (processes[s].state == PROC_STATE_UNUSED) { slot = s; break; }
        }
        if (slot < 0) break;
        process_t *p = &processes[slot];
        proc_memset(p, 0, (int)sizeof(process_t));
        p->pid = PROC_CPU_IDLE_PID_BASE + c;
        p->state = PROC_STATE_RUNNING;
        p->priority = PRIORITY_IDLE;
        p->cpu_id = c;
        p->domain_id = DOMAIN_ID_KERNEL;
        p->default_slice = 10;
        p->time_slice = 10;
        p->context.rsp = 0;
        p->context.rbp = 0;
        p->context_switches = 0;
        p->parent_pid = 0;
        p->running_on = c;
        proc_init_fx(p);
        proc_memset(p->name, 0, 32);
        p->name[0] = 'i'; p->name[1] = 'd'; p->name[2] = 'l'; p->name[3] = 'e';
        p->name[4] = (char)('0' + (c % 10));
        g_cpu_idle_idx[c] = slot;
        per_cpu_current_idx[c] = slot;
        per_cpu_current_pid[c] = p->pid;
        bound++;
    }

    g_ap_sched_ready = 1;
    {
        extern void vga_puts(const char *);
        extern void vga_put_hex(uint64_t);
        vga_puts("[SMP] per-CPU idle bound: ");
        vga_put_hex((uint64_t)bound);
        vga_puts("\n");
    }
}

/* AP 调度是否可用(process64_init 完成且每核 idle 已绑定) */
int process64_ap_sched_ready(void) { return g_ap_sched_ready; }

/* C2 OPEN-C2-02: BSP 侧是否有归属 cpu 0 的可运行进程。
 * BSP 的顶层用户程序跑在 idle(pid 0) 上下文里，平时不参与 process64 轮转；
 * 但父进程在 AP 时 fork 出的子进程可被放到 BSP，BSP 必须能在定时 tick
 * 中把这类 READY 进程切上去执行（否则等父进程的主动让出路径永远等不到）。
 * 只在确有归属本核的就绪进程时返回 1，普通 shell/桌面路径零变化。 */
extern int uthread_is_remote_runner_pid(int pid);
extern int uthread_remote_runner_needed(int cpu);
int process64_schedule(void);
static int process64_cpu_has_ready_flag(uint32_t cpu_id, int tick_only)
{
    if (!process_initialized) return 0;
    uint64_t f = sched_lock_acquire();
    int found = 0;
    for (int prio = PRIORITY_REALTIME; prio >= PRIORITY_IDLE && !found; prio--) {
        for (int i = 0; i < ready_queue_count[prio]; i++) {
            int idx = ready_queue[prio][i];
            if (processes[idx].state != PROC_STATE_READY) continue;
            if (processes[idx].running_on >= 0 &&
                processes[idx].running_on != (int)cpu_id) continue;
            int eligible = tick_only ? processes[idx].bsp_tick_placed
                                     : processes[idx].bsp_fork_placed;
            if (eligible && tick_only &&
                uthread_is_remote_runner_pid(processes[idx].pid) &&
                !uthread_remote_runner_needed((int)cpu_id)) continue;
            if (eligible && processes[idx].cpu_id == (int)cpu_id) {
                found = 1; break;
            }
        }
    }
    sched_lock_release(f);
    return found;
}

/* 定时 tick 用：只主动切入由其它核 fork 到 BSP 的子进程，避免 BSP 父进程
 * 仅是在 sleep 时被本核 fork 子进程抢占（子进程不阻塞就回不到父进程）。 */
int process64_cpu_has_ready(uint32_t cpu_id)
{
    return process64_cpu_has_ready_flag(cpu_id, 1);
}

/* waitpid 显式让出时用：包含 BSP 本核 fork 的子进程。 */
int process64_cpu_has_wait_ready(uint32_t cpu_id)
{
    return process64_cpu_has_ready_flag(cpu_id, 0);
}

/* C2 OPEN-C2-05: 把 uthread_runner 放到 BSP（cpu0）执行远程兼容线程时，
 * 需要让 BSP 的 idle 上下文能重新接管顶层桌面；runner 空闲时自摘为
 * READY 并入队，再让调度器回退到 idle。 */
void process64_set_bsp_runner_placement(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) {
            processes[i].bsp_fork_placed = 1;
            processes[i].bsp_tick_placed = 1;
            return;
        }
    }
}

void process64_bsp_runner_yield(void)
{
    __asm__ volatile("cli" ::: "memory");
    uint64_t f = sched_lock_acquire();
    process_t *cur = process64_get_current();
    if (cur && cur->state == PROC_STATE_RUNNING && !proc_is_cpu_idle(cur)) {
        cur->state = PROC_STATE_READY;
        add_to_ready_queue_locked((int)(cur - processes));
    }
    sched_unlock_keep_cli();
    (void)process64_schedule();   /* 以 IF=0 进入，避免入队后本核 tick 重入 */
    __asm__ volatile("sti" ::: "memory");
}

/* 当前 CPU 是否正处于 wait4 的直接切换等待中。定时器/线程轮转必须让路，
 * 否则 tick 会在子进程的栈上跑调度或 uthread，破坏直接切换。 */
int process64_direct_wait_active(uint32_t cpu_id)
{
    /* SEC-02: 直接 wait 只应让“等待中的父进程”让路，不能让整颗核上的
     * 其他用户进程也停掉 uthread tick。此前只比较 cpu_id，父进程一阻塞，
     * 同核上的 fork 子进程就再也轮转不到自己的 clone 线程（实测子进程
     * 6 条线程全部 created 后一条也不 exit，最终被 watchdog 杀掉）。 */
    if (g_up_wait_depth <= 0) return 0;
    int t = g_up_wait_depth - 1;
    if (g_up_wait_owner_cpu[t] >= 0 && g_up_wait_owner_cpu[t] != (int)cpu_id) return 0;
    extern int process64_get_current_pid(void);
    return process64_get_current_pid() == g_up_wait_parent_pid[t];
}

/* Dev-1: 导出当前进程的 domain_id，供 hepu_dev 等模块使用 */
int process64_get_current_domain_id(void)
{
    process_t *cur = process64_get_current();
    return cur ? cur->domain_id : -1;
}

/* 获取进程上下文指针（用于测试） */
void* process64_get_context(int pid)
{
    if (!process_initialized) return NULL;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid) return &processes[i].context;
    }
    return NULL;
}

/* 服务存活检测：进程槽存在且非 UNUSED/ZOMBIE。 */
process_t* process64_get_by_pid(int pid);
int process64_is_alive(int pid)
{
    process_t *p = process64_get_by_pid(pid);
    if (!p) return 0;
    return p->state != PROC_STATE_UNUSED && p->state != PROC_STATE_ZOMBIE;
}

/* 通过PID获取进程 */
process_t* process64_get_by_pid(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid) {
            return &processes[i];
        }
    }
    return NULL;
}

/* V0.58.4: 调度器自旋锁。
 * process64_schedule 会被时钟中断(smp_timer_tick)与普通上下文同时调用, SMP 下
 * 两个核会并发改 ready_queue[]/current_pid/per_cpu_current_idx[] —— 原实现全程
 * 无锁。这里补一把锁, 并在加锁时 cli: spinlock 本身不关中断, 若持锁时被本核
 * 中断打断、而中断里又要同一把锁, 就会自死锁。
 * 关键约束: 绝不能在持锁状态下 context_switch —— 切完是另一个线程在跑,
 * 锁会永远留在上一个线程手里。所以切换点都是"先释放, 再切"。 */
/* SB-23: 改为静态初始化。原来的懒初始化（if (!ready) spinlock_init()）
 * 有两个核同时首次进入的可能：B 核的 spinlock_init 会把 A 核正持有的锁
 * 清成 {lock=0, owner=0xFFFFFFFF}，第三个核随即直接进临界区。
 * 启动期 BSP 与 AP 的定时器几乎同时开始 tick，这个窗口是真实存在的。 */
static spinlock_t g_sched_lock = { 0u, 0xFFFFFFFFu, 0u };

static uint64_t sched_lock_acquire(void)
{
    uint64_t f;
    __asm__ volatile("pushfq\n\tpopq %0" : "=r"(f) :: "memory");
    __asm__ volatile("cli" ::: "memory");
    spinlock_lock(&g_sched_lock);
    return f;
}

static void sched_irq_restore(uint64_t f)
{
    if (f & 0x200ULL) __asm__ volatile("sti" ::: "memory");  /* 只恢复调用方原本的 IF */
}

static void sched_unlock_keep_cli(void)
{
    spinlock_unlock(&g_sched_lock);
    /* 从状态提交到 context_switch 执行完之间绝不能开中断：
     * 此时 per_cpu_current_idx 已指向新进程，但栈还是旧进程的。
     * 若此处 sti 后立刻来本核定时器中断，嵌套的 smp_timer_tick 会再次进
     * process64_schedule，把旧栈的 RSP 写进新进程 context.rsp，两个上下文
     * 的内核栈从此互串（G3 SMP2 PANIC-0D/0E 的根因）。 */
}

static void sched_lock_release(uint64_t f)
{
    spinlock_unlock(&g_sched_lock);
    sched_irq_restore(f);
}

/* 回收 parent_pid=0 的孤儿 ZOMBIE。
 *
 * residentd 的 AP 内核线程在用户 ELF 退出后会自摘成 ZOMBIE；它没有父进程，
 * 不会被 waitpid 回收。若只置 ZOMBIE 不释放，32 个 process64 槽会被历次
 * 重启/恢复逐次耗尽。这里由「拥有该 PCB 的 CPU」在自己的调度上下文里回收：
 *   - running_on==-2：线程还在退出/切走路径上，不能释放它的内核栈；
 *   - running_on==-1：已经不在任何核上执行，可以安全释放；
 *   - cpu_id 必须等于当前核，避免 BSP 去释放 AP 仍在使用的栈；
 *   - 当前核的 current slot 和 idle 永远跳过。
 * 调用方必须持有 g_sched_lock。 */
static int proc_reap_orphans_locked(uint32_t cpu)
{
    extern void pmm64_free_pages(uint64_t phys_addr, size_t count);
    int reaped = 0;
    if (cpu >= 16) return 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &processes[i];
        if (p->state != PROC_STATE_ZOMBIE) continue;
        if (p->parent_pid != 0) continue;
        if (p->running_on != -1) continue;
        if (p->cpu_id != (int)cpu) continue;
        if (i == per_cpu_current_idx[cpu]) continue;
        if (proc_is_cpu_idle(p)) continue;

        if (p->page_table) {
            pmm64_free_page((uint64_t)p->page_table);
            p->page_table = 0;
        }
        if (p->stack) {
            size_t pages = p->stack_size / 4096;
            if (pages) pmm64_free_pages((uint64_t)p->stack, pages);
            p->stack = 0;
        }
        p->state = PROC_STATE_UNUSED;
        p->pid = -1;
        p->stack_size = 0;
        p->mem_pages = 0;
        p->parent_pid = 0;
        p->running_on = -1;
        p->name[0] = 0;
        reaped++;
    }
    return reaped;
}

/* 供 shell/服务监督的空闲路径主动回收本核孤儿僵尸；AP 的定时器调度也会
 * 在 process64_schedule() 入口调用同一逻辑。 */
int process64_reap_orphans(void)
{
    if (!process_initialized) return 0;
    extern uint32_t smp_get_current_cpu(void);
    uint64_t f = sched_lock_acquire();
    int n = proc_reap_orphans_locked(smp_get_current_cpu());
    sched_lock_release(f);
    return n;
}

/* M2-07: syscall 入口用 per-CPU %gs:0x00 作为内核栈顶。进程切换时必须
 * 同步切到新进程自己的内核栈，否则多个用户进程的 syscall 会共用一个栈，
 * 互相踩掉 context_switch 保存在栈上的返回地址。 */
static void process64_set_syscall_stack(int idx)
{
    extern void gdt64_set_kernel_stack_tag(uint64_t stack, uint64_t tag);
    extern uint64_t gdt64_kstack_top_for_cpu(int cpu);
    extern uint32_t smp_get_current_cpu(void);
    uint64_t top = 0;
    if (idx >= 0 && idx < MAX_PROCESSES &&
        processes[idx].stack && processes[idx].stack_size > 0) {
        top = (uint64_t)processes[idx].stack + processes[idx].stack_size;
    } else {
        /* idle/无 PCB 栈的上下文：回落到本核初始内核栈，避免 TSS.RSP0 指向
         * 已退出进程或即将释放的栈。 */
        top = gdt64_kstack_top_for_cpu((int)smp_get_current_cpu());
    }
    if (!top) return;
    /* OPEN-C2-09: 调度器可能从 AP idle（GS_BASE=0）首次切入用户进程；此时
     * %gs:0x00 会落到线性 0 而不是 percpu 槽。统一走 C 侧 per-CPU 指针，
     * 不依赖当前 GS_BASE。 */
    { extern uint64_t *syscall64_kstack_slot_ptr(void);
      uint64_t *slot = syscall64_kstack_slot_ptr();
      if (slot) *slot = top; }
    /* C2 OPEN-C2-03: 旧实现只切 syscall 内核栈，TSS.RSP0 仍是每核固定栈。
     * 中断从用户态进入内核时硬件按 RSP0 切栈；AP 上两个用户进程轮转时
     * 会把对方留在该固定栈上的中断帧覆盖，恢复后 RIP 变成 stack canary。
     * 进程切换必须同步 TSS.RSP0 到新进程的私有内核栈。 */
    gdt64_set_kernel_stack_tag(top, 0x10);
}

static void process64_switch_user_stack(process_t *old, int new_idx)
{
    extern uint64_t *syscall64_ustack_slot_ptr(void);
    uint64_t *slot = syscall64_ustack_slot_ptr();
    if (!slot) return;
    uint64_t cur_ustack = *slot;
    if (old) old->user_stack_slot = cur_ustack;
    if (new_idx >= 0 && new_idx < MAX_PROCESSES) {
        *slot = processes[new_idx].user_stack_slot;
    }
}

int process64_current_is_idle(void)
{
    process_t *cur = process64_get_current();
    return (!cur || proc_is_cpu_idle(cur)) ? 1 : 0;
}

void process64_retire_switched_old(uint32_t cpu)
{
    if (cpu >= 16) return;
    int old_idx = g_switch_old_idx[cpu];
    if (old_idx < 0 || old_idx >= MAX_PROCESSES) return;
    if (processes[old_idx].state != PROC_STATE_UNUSED &&
        processes[old_idx].running_on >= 0) {
        processes[old_idx].running_on = -1;
    }
    g_switch_old_idx[cpu] = -1;
}

extern int uthread_is_remote_runner_pid(int pid);
extern int uthread_remote_runner_needed(int cpu);

int process64_schedule(void)
{
    if (!process_initialized) return -1;

    /* 获取当前CPU ID */
    extern uint32_t smp_get_current_cpu(void);
    uint32_t cur_cpu = smp_get_current_cpu();

    uint64_t sched_iflags = sched_lock_acquire();

    /* C2 OPEN-C2-02: BSP 顶层用户程序跑在 idle 上下文里，平时不参与
     * process64 轮转；只有为它显式放置的 fork 子进程（bsp_fork_placed）
     * 才允许在 cpu0 被选中。否则 kbeat 等内核线程会在一次调度后永久占住
     * BSP 顶层上下文，shell/测试进程再也拿不回控制权。 */
    int bsp_limited = (cur_cpu == 0 &&
        (process64_current_is_idle() ||
         (process64_get_current() && process64_get_current()->bsp_fork_placed)));

    /* 先回收本核孤儿僵尸，避免 residentd 反复重启把 32 个槽耗尽。 */
    (void)proc_reap_orphans_locked(cur_cpu);

    scheduler_ticks++;

    /* 从高优先级到低优先级查找就绪进程（优先选择分配给当前CPU的进程）
     * P2-3: 同优先级内按域 QoS 权重加权选择 */
    extern uint32_t qos_get_weight(int domain_id);
    for (int prio = PRIORITY_REALTIME; prio >= PRIORITY_IDLE; prio--) {
        /* 收集当前CPU的候选进程 */
        int cands[64];
        uint32_t weights[64];
        int cn = 0;
        for (int i = 0; i < ready_queue_count[prio] && cn < 64; i++) {
            int idx = ready_queue[prio][i];
            /* OPEN-C2-05: runner 仅在 AP 有远程 uthread 待处理时才参与调度；
             * 否则它会以 RT 优先级每 tick 抢占本地用户进程，导致 ctx_sw 暴增。 */
            if (uthread_is_remote_runner_pid(processes[idx].pid) &&
                !uthread_remote_runner_needed((int)cur_cpu)) continue;
            if (bsp_limited && !processes[idx].bsp_fork_placed) continue;
            /* 归属过滤: 已被别的核占着的进程不能被本核选中 —— 否则两个核会
               对同一个进程各做一次 context_switch, 把它的栈指针写串。 */
            int ro = processes[idx].running_on;
            if (ro >= 0 && ro != (int)cur_cpu) continue;
            /* SYS-06: 与兜底窃取一致，cpu_id 必须精确等于本核。
             * 旧的 cpu_id==0 通配会让 AP 直接把 BSP 上正在跑的 fork 父子
             * 抢过去，两核同时执行同一上下文，用户栈/内核栈一起被踩。 */
            if (processes[idx].cpu_id == (int)cur_cpu) {
                cands[cn] = idx;
                int did = processes[idx].domain_id;
                weights[cn] = (did >= 0) ? qos_get_weight(did) : 1u;
                cn++;
            }
        }
        if (cn == 0) continue;

        /* 加权选择 */
        int chosen = cands[0];
        if (cn > 1) {
            uint32_t total = 0;
            for (int i = 0; i < cn; i++) total += weights[i];
            if (total > 0) {
                uint32_t pick = scheduler_ticks % total;
                uint32_t acc = 0;
                for (int i = 0; i < cn; i++) {
                    acc += weights[i];
                    if (pick < acc) { chosen = cands[i]; break; }
                }
            }
        }

        /* 从队列移除选中的进程 */
        int chosen_pos = -1;
        for (int i = 0; i < ready_queue_count[prio]; i++) {
            if (ready_queue[prio][i] == chosen) { chosen_pos = i; break; }
        }
        if (chosen_pos >= 0) {
            for (int j = chosen_pos; j < ready_queue_count[prio] - 1; j++) {
                ready_queue[prio][j] = ready_queue[prio][j+1];
            }
            ready_queue_count[prio]--;
        }

        int idx = chosen;
        /* 切换到这个进程 */
        process_t *old = process64_get_current();
        if (old && old->state == PROC_STATE_RUNNING) {
            old->state = PROC_STATE_READY;
            old->time_slice = old->default_slice;
            /* 本核 idle 只置 READY, 不入队: 它靠"无活可干"时的回退切回,
               入队会和其它核重复入队(队列不去重)导致同一 idle 被切多次。 */
            if (!proc_is_cpu_idle(old)) add_to_ready_queue_locked(old - processes);
        }

        processes[idx].state = PROC_STATE_RUNNING;
        processes[idx].context_switches++;
        per_cpu_current_pid[cur_cpu] = processes[idx].pid;
        per_cpu_current_idx[cur_cpu] = idx;
        { extern void syscall64_bind_fork_snap(int);
          syscall64_bind_fork_snap(idx); }
        /* 归属交接: old 不再由本核执行, new 改由本核执行。
         * old->running_on 延迟到新上下文恢复后清理，防止父核 waitpid 过早回收。 */
        g_switch_old_idx[cur_cpu] = old ? (int)(old - processes) : -1;
        processes[idx].running_on = (int)cur_cpu;

        /* 实际上下文切换 —— 必须先释放调度锁并恢复调用方的 IF, 见函数头注释 */
        {
            extern void context_switch_64(uint64_t *old_ctx, uint64_t *new_ctx);
            int ret_pid = processes[idx].pid;
            sched_unlock_keep_cli();
            process64_set_syscall_stack(idx);
            process64_switch_user_stack(old, idx);
            if (old) {
                { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
                context_switch_64((uint64_t *)&old->context, (uint64_t *)&processes[idx].context);
            }
            process64_retire_switched_old(cur_cpu);
            sched_irq_restore(sched_iflags);
            return ret_pid;
        }
    }

    /* 如果当前CPU没有专属进程，选择任意就绪进程（工作窃取） */
    for (int prio = PRIORITY_REALTIME; prio >= PRIORITY_IDLE; prio--) {
        if (ready_queue_count[prio] > 0) {
            /* 归属过滤: 队列首项可能被别的核占着, 换一个 */
            int pick_pos = -1;
            for (int i = 0; i < ready_queue_count[prio]; i++) {
                int cand = ready_queue[prio][i];
                if (uthread_is_remote_runner_pid(processes[cand].pid) &&
                    !uthread_remote_runner_needed((int)cur_cpu)) continue;
                if (bsp_limited && !processes[cand].bsp_fork_placed) continue;
                int ro = processes[cand].running_on;
                /* SB-25/SEC-02: 兜底窃取同样必须尊重 cpu_id 归属。
                 * 旧代码只看 running_on，BSP 会把分配给 AP 的 fork 子进程偷走，
                 * 于是子进程在父核上跑、AP 永远不执行，跨核路径等于没验证。 */
                /* SYS-06: 不再把 cpu_id==0 当成「任意核可偷」。fork 子进程
                 * 固定挂在父核(0)，若 AP 仍可窃取，就会和 BSP 的 direct-wait
                 * 同时跑同一份上下文，表现为子进程栈 canary 随机被踩。
                 * 现在按 cpu_id 精确归属：核 0 的进程只由核 0 执行。 */
                int affinity_ok = (processes[cand].cpu_id == (int)cur_cpu);
                if ((ro < 0 || ro == (int)cur_cpu) && affinity_ok) { pick_pos = i; break; }
            }
            if (pick_pos < 0) continue;
            int idx = ready_queue[prio][pick_pos];
            for (int i = pick_pos; i < ready_queue_count[prio] - 1; i++) {
                ready_queue[prio][i] = ready_queue[prio][i+1];
            }
            ready_queue_count[prio]--;

            process_t *old = process64_get_current();
            if (old && old->state == PROC_STATE_RUNNING) {
                old->state = PROC_STATE_READY;
                old->time_slice = old->default_slice;
                if (!proc_is_cpu_idle(old)) add_to_ready_queue_locked(old - processes);
            }

            processes[idx].state = PROC_STATE_RUNNING;
            processes[idx].context_switches++;
            per_cpu_current_pid[cur_cpu] = processes[idx].pid;
            per_cpu_current_idx[cur_cpu] = idx;
            { extern void syscall64_bind_fork_snap(int);
              syscall64_bind_fork_snap(idx); }
            g_switch_old_idx[cur_cpu] = old ? (int)(old - processes) : -1;
            processes[idx].running_on = (int)cur_cpu;

            {
                extern void context_switch_64(uint64_t *old_ctx, uint64_t *new_ctx);
                int ret_pid = processes[idx].pid;
                sched_unlock_keep_cli();
                process64_set_syscall_stack(idx);
                process64_switch_user_stack(old, idx);
                if (old) {
                    { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
                    context_switch_64((uint64_t *)&old->context, (uint64_t *)&processes[idx].context);
                }
                process64_retire_switched_old(cur_cpu);
                sched_irq_restore(sched_iflags);
                return ret_pid;
            }
        }
    }

    /* SEC-02: AP 定时器每个 tick 都会进来；如果当前进程还在 RUNNING
     * （尤其是刚 sysret 进用户态、还没执行第一条输出指令的 fork 子进程），
     * 而队列里没有别的候选，不能把它切回 idle —— 否则子进程只拿到
     * 不到一个 tick，表现为“APSCHED 有 pid=4，但 CHILD 一行都没有”。
     * 保持当前上下文继续跑，等它自己 exit/yield 或时间片用完。 */
    {
        process_t *cur = process64_get_current();
        if (cur && cur->state == PROC_STATE_RUNNING && !proc_is_cpu_idle(cur)) {
            sched_lock_release(sched_iflags);
            return -1;
        }
    }

    /* 无活可干: 本核若有专属 idle, 切回去。
     * AP 靠这一步回到 hlt 循环; 没有它, AP 会在最后一个进程(可能已 ZOMBIE)
     * 的上下文里继续执行。BSP 的 idle 就是当前上下文, 不需要切。 */
    {
        process_t *old = process64_get_current();
        int idle_idx = (cur_cpu < 16) ? g_cpu_idle_idx[cur_cpu] : -1;
        if (old && idle_idx >= 0 && (int)(old - processes) != idle_idx) {
            extern void context_switch_64(uint64_t *old_ctx, uint64_t *new_ctx);
            process_t *ip = &processes[idle_idx];
            int ret_pid = ip->pid;
            ip->state = PROC_STATE_RUNNING;
            per_cpu_current_idx[cur_cpu] = idle_idx;
            { extern void syscall64_bind_fork_snap(int);
              syscall64_bind_fork_snap(idle_idx); }
            per_cpu_current_pid[cur_cpu] = ip->pid;
            if (old->state == PROC_STATE_RUNNING) old->state = PROC_STATE_READY;
            g_switch_old_idx[cur_cpu] = (int)(old - processes);
            ip->running_on = (int)cur_cpu;
            sched_unlock_keep_cli();
            process64_set_syscall_stack(idle_idx);
            process64_switch_user_stack(old, idle_idx);
            /* AP 的 idle 是 sti; hlt 循环，切回 idle 前不能提前开中断：
             * 开中断会重演上面“状态已提交但栈未切换”的嵌套调度窗口。
             * 切完由 idle 自己那次 schedule 调用的保存 IF 恢复 sti。 */
            { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
            context_switch_64((uint64_t *)&old->context, (uint64_t *)&ip->context);
            process64_retire_switched_old(cur_cpu);
            sched_irq_restore(sched_iflags);
            return ret_pid;
        }
    }

    sched_lock_release(sched_iflags);
    return -1;  /* 没有可运行的进程 */
}

/* SB-25/SEC-02: 先挂起创建、填完 fork 快照，再显式入队。
 * 不允许在 child_pml4/rip/rsp/rflags 还是 0 的时候就把子进程挂上 AP 就绪队列：
 * AP 会被 RESCHEDULE 立刻叫醒并在 sysretq 时读到全 0 快照，触发 double fault。 */
void process64_enqueue_pid(int pid)
{
    int idx = -1;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) { idx = i; break; }
    }
    if (idx < 0) return;

    /* C2 OPEN-C2-02: fork 子进程放置从“首个其他在线核”改为按负载选择：
     *   - 普通 fork 在可用在线核（排除父核/远程 uthread 独占核/direct-wait 核）
     *     中选 READY+RUNNING 进程最少的；平手从父核下一颗开始轮转，使连续
     *     fork 自然铺开；父进程在 AP 时 BSP 也作为候选，从而可被放到 BSP。
     *   - 桌面合成器特例保留：udesk 在 BSP idle 上下文 fork 应用时优先第一颗
     *     在线 AP，避免 idle 上下文不能直接调度子进程。
     *   - 选择与入就绪队列在同一把 g_sched_lock 内完成，避免两颗核同时 fork
     *     基于旧负载选中同一颗核。 */
    int target_cpu = processes[idx].cpu_id;
    int parent_pid = processes[idx].parent_pid;
    uint64_t f = sched_lock_acquire();
    if (parent_pid > 0) {
        extern uint32_t smp_get_current_cpu(void);
        extern uint32_t smp_get_cpu_count(void);
        extern int smp_cpu_is_online(uint32_t cpu_id);
        extern int process64_ap_sched_ready(void);
        extern int desk_udesk_exec_active(void);
        extern int process64_current_is_idle(void);
        uint32_t __self = smp_get_current_cpu();
        uint32_t __cnt = smp_get_cpu_count();
        target_cpu = (int)__self;
        if (__cnt > 1 && process64_ap_sched_ready()) {
            if (desk_udesk_exec_active() && process64_current_is_idle()) {
                for (uint32_t __c = 1; __c < __cnt && __c < 16; __c++) {
                    if ((int)__c == (int)__self) continue;
                    if (smp_cpu_is_online(__c)) { target_cpu = (int)__c; break; }
                }
            } else {
                extern int uthread_remote_active_cpu(int cpu);
                extern int process64_direct_wait_active(uint32_t cpu_id);
                int best_cpu = -1, best_load = 0x7fffffff;
                uint32_t n = (__cnt < 16) ? __cnt : 16;
                /* 从父核下一颗开始环形扫描，平手时依次落在后继核上。 */
                for (uint32_t k = 1; k < n; k++) {
                    uint32_t __c = (__self + k) % n;
                    if ((int)__c == (int)__self) continue;
                    if (!smp_cpu_is_online(__c)) continue;
                    /* K2: 用户态桌面在 BSP idle 上下文运行；其会话内 fork
                     * 的子进程若落到 CPU0 会抢占 idle 并直到退出才归还 CPU，
                     * 桌面主循环被饿死。桌面活跃期间不把 GUI 子进程放到 BSP。 */
                    if (desk_udesk_exec_active() && __c == 0) continue;
                    if (uthread_remote_active_cpu((int)__c)) continue;
                    if (process64_direct_wait_active(__c)) continue;
                    int load = 0;
                    for (int pi = 0; pi < MAX_PROCESSES; pi++) {
                        process_t *pp = &processes[pi];
                        if (pp->state == PROC_STATE_UNUSED || pp->state == PROC_STATE_ZOMBIE) continue;
                        if (proc_is_cpu_idle(pp)) continue;
                        if (pp->cpu_id != (int)__c) continue;
                        if (pp->state == PROC_STATE_READY || pp->state == PROC_STATE_RUNNING)
                            load++;
                    }
                    if (load < best_load) {
                        best_load = load;
                        best_cpu = (int)__c;
                        if (load == 0) break;   /* 空核无需继续比较 */
                    }
                }
                if (best_cpu >= 0) target_cpu = best_cpu;
            }
        }
        processes[idx].cpu_id = target_cpu;
    }
    /* C2 BSP-special: BSP 顶层用户程序跑在 idle(pid0) 上下文里，只要
     * 当前是 idle 或某个 bsp_fork_placed 子进程，scheduler 的 bsp_limited
     * 就只放行带 bsp_fork_placed 的候选。用户 fork 子进程一旦落到 CPU0
     * （AP 的 fork 主动放置，或 AP 被 uthread/direct-wait 独占时 BSP
     * 父进程回落到本核），都必须带这个标记，否则入队后无人可调度
     * （xash-session 在 BSP 上 fork xash3d 时实测卡死在这里）。
     * 内核线程 parent_pid=0，不受影响，仍不能抢占 BSP 顶层上下文。 */
    processes[idx].bsp_fork_placed = (parent_pid > 0 && target_cpu == 0);
    {
        extern uint32_t smp_get_current_cpu(void);
        processes[idx].bsp_tick_placed =
            (parent_pid > 0 && target_cpu == 0 && smp_get_current_cpu() != 0);
    }
    add_to_ready_queue_locked(idx);
    sched_lock_release(f);

    /* 子进程若被分配到另一颗核，必须主动叫醒那颗核（BSP 由下一次定时 tick
     * 接管，smp_ipi_post 不支持向 BSP 投递 RESCHEDULE）。 */
    extern uint32_t smp_get_cpu_count(void);
    extern uint32_t smp_get_current_cpu(void);
    extern int smp_ipi_post(int target, int type, uint64_t arg);
    if (smp_get_cpu_count() > 1) {
        int target = processes[idx].cpu_id;
        if (target >= 0 && target != (int)smp_get_current_cpu()) {
            /* 定向验证点：父在 AP 时子进程落到 BSP。整行打印避免串口交错。 */
            if (target == 0) {
                extern uint64_t print_lock_acquire(void);
                extern void print_lock_release(uint64_t);
                extern void vga_puts_nolock(const char *);
                extern void vga_put_hex_nolock(uint64_t);
                uint64_t pf = print_lock_acquire();
                vga_puts_nolock("[FORKPLACE] parent_cpu=");
                vga_put_hex_nolock((uint64_t)smp_get_current_cpu());
                vga_puts_nolock(" target_cpu=0x0 pid=");
                vga_put_hex_nolock((uint64_t)pid);
                vga_puts_nolock("\n");
                print_lock_release(pf);
            }
            (void)smp_ipi_post(target, 1 /* IPI_MSG_RESCHEDULE */, 0);
        }
    }
}

/* SEC-02: fork 的父子进程各自记录用户 PML4，供 context_switch 在跨核
 * 切回父/子时恢复正确 CR3。普通进程切换仍走 user_process_switch 的显式加载。 */
int process64_pid_at_index(int idx)
{
    if (idx < 0 || idx >= MAX_PROCESSES) return -1;
    return processes[idx].pid;
}

int process64_set_context_cr3(int pid, uint64_t cr3)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid == pid) {
            processes[i].context.cr3 = cr3;
            return 1;
        }
    }
    return 0;
}

int process64_set_page_table(int pid, uint64_t pml4)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid == pid) {
            processes[i].page_table = (uint8_t *)pml4;
            return 1;
        }
    }
    return 0;
}

/* SEC-02: fork 子进程退出不能走 user_exit_to_kernel() —— 那个路径会释放
 * 全局 current_user_proc（实际是父进程的用户槽）并把父上下文当自己的。
 * 这里改为：切到内核 CR3 → 销毁子进程自己的用户地址空间 → 调用调度器
 * 让出 CPU。父进程若在阻塞 waitpid，会由调度器重新选中并回收 ZOMBIE。 */
void process64_fork_exit_to_scheduler(uint64_t child_pml4)
{
    extern uint64_t vmm64_get_kernel_pml4(void);
    uint64_t kernel_cr3 = vmm64_get_kernel_pml4();
    if (kernel_cr3) {
        __asm__ volatile("mov %0, %%cr3" : : "r"(kernel_cr3) : "memory");
    }
    if (child_pml4) {
        extern int uaspace_fork_destroy(uint64_t pml4_phys, uint64_t cur_cr3);
        uaspace_fork_destroy(child_pml4, kernel_cr3);
    }
    int idx = process64_current_index();
    int exiting_pid = -1;
    if (idx >= 0 && idx < MAX_PROCESSES) {
        exiting_pid = processes[idx].pid;
        processes[idx].page_table = 0;
        /* 保留 running_on 直到调度器切到新上下文；父进程 waitpid 以
         * running_on<0 作为可回收条件，不能在这里提前放行，否则父核会
         * 在 AP 仍位于退出路径时复用该 PCB/栈。 */
    }
    if (exiting_pid > 0) {
        extern void user_process_fork_release(int pid);
        extern void user_process_release_proc64_slot(int proc64_slot);
        user_process_release_proc64_slot(idx);
        user_process_fork_release(exiting_pid);
    }
    extern uint32_t smp_get_current_cpu(void);
    if (g_up_wait_depth > 0 &&
        idx >= 0 && idx < MAX_PROCESSES) {
        int t = g_up_wait_depth - 1;
        uint32_t curcpu = smp_get_current_cpu();
        int wait_match = (processes[idx].pid == g_up_wait_child_pid[t]);
        if (!wait_match && g_up_wait_any_parent_key[t] > 0 &&
            processes[idx].parent_pid == g_up_wait_any_parent_key[t])
            wait_match = 1;
        if ((g_up_wait_owner_cpu[t] < 0 || g_up_wait_owner_cpu[t] == (int)curcpu) &&
            wait_match) {
            process_t *old = &processes[idx];
            if (g_up_wait_parent_kstack[t]) {
                __asm__ volatile("movq %0, %%gs:0x00" :: "r"(g_up_wait_parent_kstack[t]) : "memory");
                __asm__ volatile("movq %0, %%gs:0x08" :: "r"(g_up_wait_parent_ursp[t]) : "memory");
            }
            if (g_up_wait_parent_idx[t] >= 0) {
                per_cpu_current_idx[curcpu] = g_up_wait_parent_idx[t];
                per_cpu_current_pid[curcpu] = g_up_wait_parent_pid[t];
            }
            extern void context_switch_64(uint64_t *old_ctx, uint64_t *new_ctx);
            old->running_on = -1;
            { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
            context_switch_64((uint64_t *)&old->context, (uint64_t *)&g_up_wait_ctx[t]);
            while (1) { __asm__ volatile("hlt"); }
        }
    }
    extern int process64_schedule(void);
    process64_schedule();
    while (1) { __asm__ volatile("hlt"); }
}

/* 进程让出CPU */
void process64_yield(void)
{
    process_t *curr = process64_get_current();
    if (curr) {
        curr->time_slice = 0; /* 时间片用完，触发调度 */
    }
    process64_schedule();
}

/* 调度器tick（从PIT中断调用） */
static int need_resched = 0;

static uint32_t g_total_ticks = 0;
static uint32_t g_idle_ticks = 0;

/* V0.13.39: CPU使用率统计 (idle=PID0, 基于调度tick) */
int process64_cpu_usage(void)
{
    if (g_total_ticks < 50) return 0;
    uint32_t busy = g_total_ticks - g_idle_ticks;
    return (int)((uint64_t)busy * 100 / g_total_ticks);
}

/* V0.56.1: 供任务管理器计算进程级 CPU 占比(runtime / 总 tick) */
uint32_t process64_total_ticks(void)
{
    return g_total_ticks;
}

void process64_tick(void)
{
    process_t *curr = process64_get_current();
    if (!curr) return;

    g_total_ticks++;
    if (curr->pid == 0) g_idle_ticks++;

    curr->runtime++;

    if (curr->time_slice > 0) {
        curr->time_slice--;
    }

    /* 时间片用完时触发调度 */
    if (curr->time_slice == 0) {
        curr->time_slice = curr->default_slice;
        scheduler_ticks++;
        need_resched = 1;
        /* V0.57.4: 用户态中断里绝对不能切内核上下文。
         * 这条 tick 是在用户态被打断时进来的，当前 CPU 栈上正躺着用户中断帧；
         * context_switch 会把栈换掉，IRQ 返回时就从别人的栈上弹寄存器，
         * 表现就是 rip/rax 变成垃圾（实测 rip=0、子线程 rax!=0）。
         * 用户线程由 uthread64.c 的轮转负责，这里直接让路。 */
        extern int user_process_in_user_mode(void);
        if (user_process_in_user_mode()) return;
        /* G2 修复: 桌面主循环跑在 BSP idle(pid 0) 上下文里, 不是可恢复的调度线程。
         * 若 timer tick 在此把 BSP 切到 kbeat/fork_child, 桌面上下文会被永久挂起
         * (实测 quit 退出后 logd 周期任务时被切到 kbeat, 屏幕黑屏且 CPU 空转)。
         * 外部 X11 会话期间 pin=0, 照常让 Xorg/Xash 子进程参与调度。 */
        {
            extern volatile int g_desktop64_bsp_pin;
            if (g_desktop64_bsp_pin && curr->pid == 0) return;
        }
        /* 直接调用调度器（当前只有内核线程，上下文切换安全） */
        if (ready_queue_count[PRIORITY_NORMAL] > 0 ||
            ready_queue_count[PRIORITY_LOW] > 0 ||
            ready_queue_count[PRIORITY_HIGH] > 0) {
            process64_schedule();
        }
    }
}

/* 检查是否需要调度（中断返回前调用） */
int process64_need_resched(void)
{
    return need_resched;
}

/* OPEN-C2-10: AP 的 LAPIC 定时器每次 tick 都直接调 process64_schedule，
 * 没扣时间片，导致 AP 上每个 1ms tick 都强制切进程（ctx_sw 与 AP tick
 * 数 1:1，约 30 万）。这里按时间片扣减，只有时间片到期或当前是 idle
 * 才允许调度；空闲核仍立即接就绪进程，不增加 fork/唤醒延迟。
 *
 * 时间片扣减必须放在所有 uthread 等待/远程判断之前，否则本地 uthread
 * worker 活跃的 tick 全部被跳过，时间片会被拉长十倍以上，饿死同核另一
 * 个进程（实测 Xorg/Xash 退出同步卡死）。到期标志 sticky 到下一次安全
 * 调度点，worker 让出后立即切换。 */
static volatile uint8_t g_ap_slice_expired[16];
void process64_ap_tick_charge(uint32_t cpu)
{
    if (cpu >= 16) return;
    process_t *curr = process64_get_current();
    if (!curr) { g_ap_slice_expired[cpu] = 1; return; }
    if (proc_is_cpu_idle(curr)) { g_ap_slice_expired[cpu] = 0; return; }
    curr->runtime++;
    if (curr->time_slice > 0) curr->time_slice--;
    if (curr->time_slice == 0) {
        curr->time_slice = curr->default_slice;
        g_ap_slice_expired[cpu] = 1;
    }
}
int process64_ap_tick_should_schedule(uint32_t cpu)
{
    if (cpu >= 16) return 0;
    process_t *curr = process64_get_current();
    if (!curr || proc_is_cpu_idle(curr)) {
        g_ap_slice_expired[cpu] = 0;
        return 1;
    }
    if (!g_ap_slice_expired[cpu]) return 0;
    g_ap_slice_expired[cpu] = 0;
    return 1;
}

void process64_clear_resched(void)
{
    need_resched = 0;
}

/* 进程阻塞 */
int process64_block(int pid)
{
    /* SB-23: 「查状态 -> 改状态 -> 出队」整段持锁。原来三步分开，
     * 另一个核在中间看到 READY 就把它选走，本核随后又把 RUNNING 进程
     * 从队列里摘掉 —— 该进程凭空消失。 */
    uint64_t f = sched_lock_acquire();
    process_t *proc = process64_get_by_pid(pid);
    if (!proc || proc->state != PROC_STATE_READY) {
        sched_lock_release(f);
        return -1;
    }

    proc->state = PROC_STATE_BLOCKED;
    remove_from_ready_queue_locked(proc - processes);
    sched_lock_release(f);
    return 0;
}

/* 进程唤醒 */
int process64_wakeup(int pid)
{
    uint64_t f = sched_lock_acquire();
    process_t *proc = process64_get_by_pid(pid);
    if (!proc || proc->state != PROC_STATE_BLOCKED) {
        sched_lock_release(f);
        return -1;
    }

    proc->state = PROC_STATE_READY;
    add_to_ready_queue_locked(proc - processes);
    sched_lock_release(f);
    return 0;
}

/* UP waitpid：父进程直接切到 fork 子进程，子进程退出时切回保存的
 * g_up_wait_ctx。父进程不是 process64 调度槽（跑在 idle 上下文），
 * 不能用 ready queue/wakeup 的常规路径。 */
static int process64_up_wait_switch_ex(int child_pid, int any_parent_key)
{
    extern uint32_t smp_get_cpu_count(void);
    extern uint32_t smp_get_current_cpu(void);
    uint32_t wait_cpu = smp_get_current_cpu();
    /* SMP2 只有 BSP 的 idle 上下文能这样等；AP 上的父进程必须走迁移。 */
    if (smp_get_cpu_count() > 1 && wait_cpu != 0) return -1;
    int cidx = process64_index_of_pid(child_pid);
    if (cidx < 0) return -1;
    process_t *child = &processes[cidx];
    if (!child->context.rsp) return -1;
    if (smp_get_cpu_count() > 1 &&
        (child->cpu_id != (int)wait_cpu ||
         (child->running_on >= 0 && child->running_on != (int)wait_cpu))) return -1;
    /* 切栈后代码在栈副本上继续执行，上下文切换会还原子进程的调用者
     * 保存寄存器；slot/cpu 必须从栈副本重读，不能留在易失寄存器里。 */
    volatile int slot = g_up_wait_depth;
    if (slot < 0 || slot >= UP_WAIT_MAX) return -1;

    volatile uint32_t cpu = wait_cpu;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    g_up_wait_ctx[slot].cr3 = cr3;   /* 子进程退出切回时恢复父页表 */

    uint64_t kstack_top;
    __asm__ volatile("movq %%gs:0x00, %0" : "=r"(kstack_top));
    uint64_t kstack_base = kstack_top - 65536;
    uint64_t cur_rsp, cur_rbp;
    __asm__ volatile("movq %%rsp, %0" : "=r"(cur_rsp));
    __asm__ volatile("movq %%rbp, %0" : "=r"(cur_rbp));
    if (cur_rsp < kstack_base || cur_rsp >= kstack_top) {
        kstack_top = (cur_rsp + 65535ULL) & ~65535ULL;
        kstack_base = kstack_top - 65536;
        if (cur_rsp < kstack_base || cur_rsp >= kstack_top) return -1;
        __asm__ volatile("movq %0, %%gs:0x00" :: "r"(kstack_top) : "memory");
    }
    uint8_t *stk = g_up_wait_stack[slot];
    for (uint64_t i = 0; i < 65536; i++) stk[i] = ((uint8_t *)kstack_base)[i];

    /* 栈快照成功后才动就绪队列，避免校验失败留下「READY 但不在队列」的孤儿。 */
    remove_from_ready_queue(cidx);
    child->cpu_id = (int)cpu;
    g_up_wait_parent_idx[slot] = per_cpu_current_idx[cpu];
    g_up_wait_parent_pid[slot] = per_cpu_current_pid[cpu];
    child->state = PROC_STATE_RUNNING;
    child->running_on = (int)cpu;
    per_cpu_current_idx[cpu] = cidx;
    per_cpu_current_pid[cpu] = child->pid;
    { extern void syscall64_bind_fork_snap(int); syscall64_bind_fork_snap(cidx); }
    uint64_t new_rsp = (uint64_t)stk + (cur_rsp - kstack_base);
    uint64_t new_rbp = cur_rbp;
    if (cur_rbp >= kstack_base && cur_rbp < kstack_top)
        new_rbp = (uint64_t)stk + (cur_rbp - kstack_base);

    g_up_wait_owner_cpu[slot] = (smp_get_cpu_count() > 1) ? (int)cpu : -1;
    g_up_wait_child_pid[slot] = child_pid;
    g_up_wait_any_parent_key[slot] = any_parent_key;
    g_up_wait_depth = slot + 1;
    {
        uint64_t child_top = (uint64_t)child->stack + child->stack_size;
        __asm__ volatile("movq %%gs:0x00, %0" : "=r"(g_up_wait_parent_kstack[slot]));
        __asm__ volatile("movq %%gs:0x08, %0" : "=r"(g_up_wait_parent_ursp[slot]));
        __asm__ volatile("movq %0, %%gs:0x00" :: "r"(child_top) : "memory");
        { uint64_t cu = child->user_stack_slot;
          __asm__ volatile("movq %0, %%gs:0x08" :: "r"(cu) : "memory"); }
    }
    { extern void context_switch_64(uint64_t *old_ctx, uint64_t *new_ctx);
      __asm__ volatile("movq %0, %%rsp\n\tmovq %1, %%rbp" :: "r"(new_rsp), "r"(new_rbp) : "memory");
      { extern void irq_ctx_switch_note(void); irq_ctx_switch_note(); }
      context_switch_64((uint64_t *)&g_up_wait_ctx[slot], (uint64_t *)&child->context); }
    /* 子进程退出把执行流切回这里（在本层栈副本上继续）。收尾并弹出本层。 */
    if (g_up_wait_parent_kstack[slot]) {
        __asm__ volatile("movq %0, %%gs:0x00" :: "r"(g_up_wait_parent_kstack[slot]) : "memory");
        __asm__ volatile("movq %0, %%gs:0x08" :: "r"(g_up_wait_parent_ursp[slot]) : "memory");
        g_up_wait_parent_kstack[slot] = 0;
        g_up_wait_parent_ursp[slot] = 0;
    }
    g_up_wait_owner_cpu[slot] = -1;
    g_up_wait_child_pid[slot] = -1;
    g_up_wait_any_parent_key[slot] = 0;
    if (g_up_wait_parent_idx[slot] >= 0) {
        per_cpu_current_idx[cpu] = g_up_wait_parent_idx[slot];
        per_cpu_current_pid[cpu] = g_up_wait_parent_pid[slot];
        g_up_wait_parent_idx[slot] = -1;
        g_up_wait_parent_pid[slot] = -1;
    }
    g_up_wait_depth = slot;
    return 0;
}

int process64_up_wait_switch(int child_pid)
{
    return process64_up_wait_switch_ex(child_pid, 0);
}

int process64_up_wait_switch_any(int child_pid, int parent_key)
{
    return process64_up_wait_switch_ex(child_pid, parent_key > 0 ? parent_key : 0);
}

/* 顶层用户进程（/sdlinput_cmd 启动、没有 process64 槽、current_idx==0）
 * 在管道 read 等资源时，找一个同核可运行的子进程切入；子进程退出时由
 * process64_fork_exit_to_scheduler 沿 up_wait 栈切回这里。 */
int process64_up_wait_switch_any_child(int parent_pid)
{
    if (parent_pid <= 0) return -1;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        process_t *p = &processes[i];
        if (p->pid <= 0 || p->parent_pid != parent_pid) continue;
        if (p->state != PROC_STATE_READY && p->state != PROC_STATE_RUNNING) continue;
        if (p->running_on >= 1) continue;
        if (!p->context.rsp) continue;
        return process64_up_wait_switch(p->pid);
    }
    return -1;
}

/* SMP2 waitpid：父进程阻塞时，如果 fork 子进程与父同核且还没跑，
 * 把它迁到另一颗在线 CPU。父核只轮询 ZOMBIE；直接切换路径只用于
 * BSP 上的同核 READY 子进程。
 * 返回 0 表示无需迁移或迁移成功；-1 表示当前无法迁移（调用方继续轮询）。 */
int process64_migrate_same_core_child(int pid, uint32_t cur_cpu)
{
    int cidx = process64_index_of_pid(pid);
    if (cidx < 0) return -1;

    uint64_t f = sched_lock_acquire();
    process_t *child = &processes[cidx];

    /* SYS-06: 子进程已被分到 AP 且仍是 READY（AP 尚未真正把它切上核）时，
     * 父进程不能干等一个可能永远等不到的 IPI。等待路径允许把「还没跑过」
     * 的子进程抢回父核，随后由 process64_up_wait_switch 直接切过去。
     * 这不会和 AP 并发执行同一个上下文：running_on<0 且队列项已摘除。 */
    if (child->state != PROC_STATE_READY || child->running_on >= 0) {
        sched_lock_release(f);
        return -1;
    }
    if (child->cpu_id == (int)cur_cpu) {
        sched_lock_release(f);
        return 0;
    }
    /* C2 OPEN-C2-03: 子进程已分配给另一颗在线核时，不要把它抢回父核。
     * 抢回是 SYS-06 在 AP fork 返回未验证时的规避；现在由 AP IPI/定时器
     * 调度该子进程，父进程在 waitpid 里轮询 ZOMBIE 即可。只有目标核不在线
     * 或 AP 调度未就绪时才允许迁回父核。 */
    {
        extern uint32_t smp_get_cpu_count(void);
        extern int smp_cpu_is_online(uint32_t cpu_id);
        extern int process64_ap_sched_ready(void);
        uint32_t __cnt = smp_get_cpu_count();
        int __t = child->cpu_id;
        /* 注意目标核也可能是 BSP(cpu 0)：父进程在 AP 上 fork 时子进程
         * 会被放到 BSP，等待路径不能因为 __t==0 就把它抢回 AP。 */
        if (__t >= 0 && __t < (int)__cnt && __t < 16 &&
            __t != (int)cur_cpu &&
            smp_cpu_is_online((uint32_t)__t) && process64_ap_sched_ready()) {
            sched_lock_release(f);
            return 0;
        }
    }

    remove_from_ready_queue_locked(cidx);
    child->cpu_id = (int)cur_cpu;
    add_to_ready_queue_locked(cidx);
    sched_lock_release(f);
    return 0;
}

/* 进程退出 */
void process64_exit(int exit_code)
{
    process_t *proc = process64_get_current();
    if (!proc) return;

    proc->state = PROC_STATE_ZOMBIE;
    proc->exit_code = exit_code;
    remove_from_ready_queue(proc - processes);

    vga_puts("[PROC64] Process ");
    vga_puts(proc->name);
    vga_puts(" exited with code ");
    char codestr[8];
    int n = exit_code, i = 0;
    char tmp[8];
    if (n < 0) n = -n;
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    if (exit_code < 0) tmp[i++] = '-';
    int j = 0;
    while (i > 0) codestr[j++] = tmp[--i];
    codestr[j] = 0;
    vga_puts(codestr);
    vga_puts("\n");

    /* 释放资源 */
    proc->state = PROC_STATE_UNUSED;
    proc->pid = -1;
    {
        extern uint32_t smp_get_current_cpu(void);
        uint32_t _cur = smp_get_current_cpu();
        if (_cur < 16) per_cpu_current_pid[_cur] = 0;
    }
}

/* 按当前调度槽置 ZOMBIE。
 * fork 子进程没有独立 user_process 槽，getpid() 仍返回父 PID；用 PID 反查
 * 会命中 idle/父进程而不是子进程槽。sys_exit 在子进程上下文里能拿到准确的
 * current index，用它落 ZOMBIE，并按 parent_pid 唤醒父进程。 */
int process64_set_zombie_current(int code)
{
    int idx = process64_current_index();
    if (idx >= 0 && idx < MAX_PROCESSES && processes[idx].state != PROC_STATE_UNUSED) {
        /* SYS-06: fork 子进程的页表仍被它自己的 CR3 使用；如果这里先把
         * running_on 置 -1，另一核上的父进程会立刻 waitpid 回收并
         * pmm64_free_page(page_table)，子进程下一条内核指令就在已释放的
         * 页表下取指 -> #PF -> 双重故障 -> triple fault。
         * 因此 fork 子进程的 running_on 延迟到 process64_fork_exit_to_scheduler
         * 切到内核 CR3、销毁用户地址空间之后再置 -1。 */
        int is_fork_child = processes[idx].parent_pid > 0;
        { extern void syscall64_clear_fork_snap(int); syscall64_clear_fork_snap(idx); }
        processes[idx].state = PROC_STATE_ZOMBIE;
        processes[idx].exit_code = code;
        if (!is_fork_child) {
            /* parent_pid=0 的孤儿没有 waitpid 回收者。先标 -2，表示仍在
             * 退出/切走路径上；调度器真正切走它后改成 -1，下一次本核调度
             * 再释放内核栈/page_table。直接标 -1 会让另一条路径提前释放
             * 仍在使用的栈。 */
            processes[idx].running_on = -2;
            { extern void user_process_fork_release(int pid);
              user_process_fork_release(processes[idx].pid); }
        }
        remove_from_ready_queue(idx);  /* 僵尸不能留在就绪队列里被再次选中 */
        if (processes[idx].parent_pid > 0) {
            extern int process64_wakeup(int pid);
            (void)process64_wakeup(processes[idx].parent_pid);
        }
        return processes[idx].pid;
    }
    return -1;
}


/* fork 子进程槽的 parent_pid 在 create 时取的是调度器当前 PID；用户态
 * 进程(如 PID100)在 process64 里不是一个正在运行的调度槽，会记成 0。
 * sys_fork 建完子槽后用用户态父 PID 校正，waitpid 才能被唤醒。 */
void process64_set_parent_pid(int pid, int parent_pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) {
            processes[i].parent_pid = parent_pid;
            return;
        }
    }
}

int process64_get_parent_pid(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED)
            return processes[i].parent_pid;
    }
    return 0;
}

/* V0.20.19: 判断 pid 是否是 parent 的子进程 */
int process64_is_child(int pid, int parent)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].parent_pid == parent) return 1;
    }
    return 0;
}

/* V0.20.17: waitpid - 找已退出的子进程, 回收 */
int process64_waitpid(int pid, int *status)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid == pid) {
            if (processes[i].state == PROC_STATE_ZOMBIE) {
                /* 子进程已经置 ZOMBIE，但可能还在退出路径上；必须等它
                 * 真正被调度器切走（running_on=-1）后再回收槽位。 */
                if (processes[i].running_on >= 0) return -11; /* still exiting */
                if (status) *status = processes[i].exit_code;
                int found_pid = processes[i].pid;
                /* V0.34.4: 释放子进程页表。fork 子进程已经在自己的退出
                 * 路径里销毁用户地址空间，这里只兜底处理残留 root。 */
                if (processes[i].page_table) {
                    pmm64_free_page((uint64_t)processes[i].page_table);
                    processes[i].page_table = 0;
                }
                { extern void syscall64_clear_fork_snap(int); syscall64_clear_fork_snap(i); }
                processes[i].state = PROC_STATE_UNUSED;
                processes[i].pid = -1;
                return found_pid;
            }
            /* 子进程还在跑, 非阻塞返回 */
            return -11; /* EAGAIN */
        }
    }
    /* 没找到: 非阻塞返回 -ECHILD */
    return -10;
}

/* M2-07: waitpid(-1) —— 等任意子进程。dash 的 waitforjob 用 waitpid(-1)，
 * 以前 pid<=0 直接落到 process64_waitpid 的精确匹配返回 ECHILD，dash 以为
 * 子进程都没了，立即以 255 退出。按 parent_pid == 当前用户 PID 找孩子。 */
int process64_waitpid_any(int parent_key, int *status, int *running_pid)
{
    if (running_pid) *running_pid = -1;
    int exiting = 0;  /* 已有 ZOMBIE、但退出路径还没切离本核的子进程 */
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid <= 0) continue;
        if (processes[i].parent_pid != parent_key) continue;
        if (processes[i].state == PROC_STATE_ZOMBIE) {
            /* 与 process64_waitpid() 一致：ZOMBIE 但 running_on>=0 表示
             * 子进程仍在退出/context_switch 路径上，不能当成 ECHILD 返回。
             * 旧代码直接 continue 后落入 -10，跨核 fork 的 sh/dash 刚看到
             * 子进程置 ZOMBIE（running_on 尚未清 -1）就把 waitpid(-1) 当成
             * 没有孩子，dash 立刻 exit(255)，Xorg 的 xkbcomp 启动随之失败。 */
            if (processes[i].running_on >= 0) { exiting = 1; continue; }
            if (status) *status = processes[i].exit_code;
            int found_pid = processes[i].pid;
            if (processes[i].page_table) {
                pmm64_free_page((uint64_t)processes[i].page_table);
                processes[i].page_table = 0;
            }
            { extern void syscall64_clear_fork_snap(int); syscall64_clear_fork_snap(i); }
            processes[i].state = PROC_STATE_UNUSED;
            processes[i].pid = -1;
            return found_pid;
        }
        if (running_pid && *running_pid < 0) *running_pid = processes[i].pid;
    }
    if ((running_pid && *running_pid > 0) || exiting) return -11;
    return -10;
}

/* M5-00: i386 compat waitid 需要先窥视子进程状态（支持 WNOHANG / WNOWAIT）。 */
int process64_peek_child(int parent_key, int which, int id,
                         int *pid_out, int *status_out, int *code_out)
{
    int running = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid <= 0) continue;
        if (which == 1 /* P_PID */ && processes[i].pid != id) continue;
        if (which != 0 && which != 1 && which != 2) return -10;
        if (processes[i].parent_pid != parent_key) continue;
        if (processes[i].state == PROC_STATE_ZOMBIE) {
            if (processes[i].running_on >= 0) { running = 1; continue; }
            if (pid_out) *pid_out = processes[i].pid;
            if (status_out) *status_out = processes[i].exit_code;
            if (code_out) *code_out = 1;
            return 1;
        }
        running = 1;
    }
    return running ? 0 : -10;
}

/* SEC-02: 只查询状态，不回收。fork 父进程在返回用户态前用它等子进程退出；
 * 不能用 process64_waitpid()，那会把 ZOMBIE 立刻回收成 UNUSED，
 * 随后子进程的 fork_return_to_parent 还在用同一份快照，父进程再 waitpid 就 ECHILD。 */
int process64_pid_is_zombie(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid == pid)
            return processes[i].state == PROC_STATE_ZOMBIE && processes[i].running_on < 0;
    }
    return 0;
}

/* 列出所有进程 */
int process64_list(process_t *list, int max)
{
    int count = 0;
    for (int i = 0; i < MAX_PROCESSES && count < max; i++) {
        if (processes[i].state != PROC_STATE_UNUSED) {
            list[count++] = processes[i];
        }
    }
    return count;
}

/* 获取进程数量 */
int process64_count(void)
{
    int count = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROC_STATE_UNUSED) count++;
    }
    return count;
}

/* 获取调度器tick数 */
uint64_t process64_get_ticks(void)
{
    return scheduler_ticks;
}

/* P2 性能诊断：所有存活/曾用槽的上下文切换总和（不改变调度状态）。 */
uint64_t process64_total_context_switches(void)
{
    uint64_t sum = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        sum += processes[i].context_switches;
    }
    return sum;
}

/* 获取进程统计 */
int process64_get_stats(int pid, uint64_t *runtime, uint64_t *switches, int *priority)
{
    process_t *proc = process64_get_by_pid(pid);
    if (!proc) return -1;
    if (runtime) *runtime = proc->runtime;
    if (switches) *switches = proc->context_switches;
    if (priority) *priority = proc->priority;
    return 0;
}

/* 设置信号handler：用户进程状态在 user_process.c，委托过去。 */
void process64_set_signal_handler(int pid, int signum, uint64_t handler) {
    extern void user_process_set_signal_handler(int pid, int signum, uint64_t handler);
    user_process_set_signal_handler(pid, signum, handler);
}

/* P0-4b: 保存 sa_restorer。handler 返回后必须落到用户态 restorer，
 * 由 restorer 发 rt_sigreturn；没有 restorer 的 handler 不能安全投递。 */
void process64_set_signal_restorer(int pid, int signum, uint64_t restorer) {
    extern void user_process_set_signal_restorer(int pid, int signum, uint64_t restorer);
    user_process_set_signal_restorer(pid, signum, restorer);
}

uint64_t process64_get_signal_restorer(int pid, int signum) {
    extern uint64_t user_process_get_signal_restorer(int pid, int signum);
    return user_process_get_signal_restorer(pid, signum);
}

/* P0-4b: rt_sigreturn 把用户栈上的帧交给投递出口应用。
 * 状态挂在 user_process_t，避免 SMP 下两核互相覆盖全局变量。 */
int process64_schedule_sigreturn(int pid, const hepu_sigframe64_t *frame) {
    extern int user_process_schedule_sigreturn(int pid, const hepu_sigframe64_t *frame);
    return user_process_schedule_sigreturn(pid, frame);
}

/* 发送信号到进程：设置pending bitmap */
void process64_send_signal(int pid, int signum) {
    extern void user_process_send_signal(int pid, int signum);
    user_process_send_signal(pid, signum);
}

/* 获取当前进程待处理信号位图 */
int process64_get_pending(int pid) {
    extern int user_process_get_pending(int pid);
    return user_process_get_pending(pid);
}

/* 清除已处理的信号 */
void process64_clear_pending(int pid, int signum) {
    (void)pid; (void)signum;
    /* P0-4b: 投递路径在 user_process_deliver_signals 内直接清位图，
     * 该接口保留给旧调用方，不再操作 process_t 的无关表。 */
}

/* 获取信号handler */
uint64_t process64_get_handler(int pid, int signum) {
    extern uint64_t user_process_get_signal_handler(int pid, int signum);
    return user_process_get_signal_handler(pid, signum);
}

/* 信号投递入口：真正的用户进程信号状态在 user_process_t，
 * 这里只做一层委托，保持 entry_64.S 的调用点不变。 */
void process64_deliver_signals(uint64_t *kstack) {
    extern int user_process_deliver_signals(uint64_t *kstack);
    (void)user_process_deliver_signals(kstack);
}

/* 修改进程优先级
 * V0.59.3: 时间片要跟着一起重算 —— 旧实现只改了 priority，default_slice 仍是
 * 创建时的值，调度器按 slice 判轮转，于是 renice 看起来生效、实际权重没变。
 * 公式与 process64_create 保持一致。 */
int process64_set_priority(int pid, int prio) {
    if (prio < 0 || prio >= PRIORITY_COUNT) return -1;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) {
            processes[i].priority = prio;
            processes[i].default_slice = DEFAULT_TIME_SLICE * (PRIORITY_REALTIME - prio + 1) / 2;
            if (processes[i].default_slice < 10) processes[i].default_slice = 10;
            if (processes[i].time_slice > processes[i].default_slice)
                processes[i].time_slice = processes[i].default_slice;
            return 0;
        }
    }
    return -1;
}

/* 按环境类型统计进程数（内部按 domain_id 过滤） */
int process64_count_by_env(int env) {
    int count = 0;
    int dom = domain64_env_to_id(env);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROC_STATE_UNUSED && processes[i].domain_id == dom)
            count++;
    }
    return count;
}

/* OOM killer：杀掉该域内存最大的进程（内部按 domain_id 过滤） */
/* ============================================================================
 * V0.59.3: 外部控制 API —— kill / killall / renice / taskset 的内核侧入口
 *
 * 只改 PCB 字段与状态，不碰栈、页表、CR3：真正的资源回收交给父进程 waitpid
 * 或进程退出路径。两处同时释放同一块内存是这类"加一个 kill 却引出随机崩溃"
 * 的典型来路，所以这里刻意只做标记。
 * ========================================================================== */
static int proc_name_eq(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i] && a[i] == b[i]) i++;
    return a[i] == 0 && b[i] == 0;
}

static process_t *proc_find(int pid)
{
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) return &processes[i];
    }
    return 0;
}

/* 按 pid 终止：标 SIGKILL、置 ZOMBIE。返回 0 成功 / -1 无此进程 / -2 拒绝(idle 或自己) */
int process64_kill_pid(int pid, int code)
{
    if (pid <= 0) return -2;                 /* idle 与 pid 0 不允许杀 */
    if (pid == sched_cur_pid_internal()) return -2;
    process_t *pr = proc_find(pid);
    if (!pr) return -1;
    pr->pending_signals |= (1 << 9);         /* SIGKILL 记账, 供信号分发看 */
    pr->state = PROC_STATE_ZOMBIE;
    pr->exit_code = code;
    return 0;
}

/* 按名字终止：返回被杀数量 */
int process64_kill_by_name(const char *name, int code)
{
    if (!name || !name[0]) return -1;
    int cur = sched_cur_pid_internal();
    int n = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].pid <= 0 || processes[i].pid == cur) continue;
        if (!proc_name_eq(processes[i].name, name)) continue;
        processes[i].pending_signals |= (1 << 9);
        processes[i].state = PROC_STATE_ZOMBIE;
        processes[i].exit_code = code;
        n++;
    }
    return n;
}

/* 改 CPU 亲和性。注意本系统 AP 调度尚未开放（SB-25），绑到 AP 只是记账，
 * 真正生效要等 SB-25 —— 命令输出里会明确提示，不假装成功。 */
int process64_set_affinity(int pid, int cpu)
{
    extern uint32_t smp_get_cpu_count(void);
    uint32_t cnt = smp_get_cpu_count();
    if (cnt == 0) cnt = 1;
    if (cpu < 0) cpu = 0;
    if (cpu >= (int)cnt) cpu = (int)cnt - 1;
    process_t *pr = proc_find(pid);
    if (!pr) return -1;
    pr->cpu_id = cpu;
    return cpu;
}

int process64_get_priority(int pid)
{
    process_t *pr = proc_find(pid);
    return pr ? pr->priority : -1;
}

int process64_get_affinity(int pid)
{
    process_t *pr = proc_find(pid);
    return pr ? pr->cpu_id : -1;
}

int process64_oom_kill(int env) {
    int worst = -1;
    uint64_t worst_mem = 0;
    int dom = domain64_env_to_id(env);
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        if (processes[i].domain_id != dom) continue;
        if (processes[i].pid == 1) continue;  /* 不杀init */
        if (processes[i].mem_pages > worst_mem) {
            worst_mem = processes[i].mem_pages;
            worst = i;
        }
    }
    if (worst >= 0) {
        vga_puts("[OOM] killing pid=");
        vga_put_hex(processes[worst].pid);
        vga_puts(" (");
        vga_put_hex(worst_mem);
        vga_puts(" pages)\n");
        extern int user_process_kill(int pid);
        user_process_kill(processes[worst].pid);
        return processes[worst].pid;
    }
    return -1;
}

/* 能力定义(域ACL) */
#define CAP_SYS_ADMIN    (1 << 0)  /* 系统管理 */
#define CAP_NET_RAW      (1 << 1)  /* 原始网络 */
#define CAP_RAW_DISK     (1 << 2)  /* 裸盘访问 */
#define CAP_X11          (1 << 3)  /* 图形访问 */

/* 检查进程是否有指定能力 */
int process64_has_cap(int pid, uint32_t cap) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) {
            return (processes[i].cap_mask & cap) != 0;
        }
    }
    return 0;
}

/* 设置进程能力 */
void process64_set_cap(int pid, uint32_t cap, int enable) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].pid == pid && processes[i].state != PROC_STATE_UNUSED) {
            if (enable) processes[i].cap_mask |= cap;
            else processes[i].cap_mask &= ~cap;
            return;
        }
    }
}

/* ============================================================
 * 域统计（domain64.h 声明，实现在此因需访问 processes[]）
 * ============================================================ */

/* 按域 ID 统计内存占用（页） */
uint64_t domain64_mem_usage(int domain_id)
{
    uint64_t total = 0;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state != PROC_STATE_UNUSED &&
            processes[i].domain_id == domain_id)
            total += processes[i].mem_pages;
    }
    return total;
}

/* 刷新所有域的 proc_count / mem_pages 统计 */
void domain64_refresh_stats(void)
{
    /* 先清零所有活动域的统计 */
    for (int d = 0; d < DOMAIN64_MAX_SLOTS; d++) {
        domain_t *dom = domain64_get(d);
        if (dom) {
            dom->proc_count = 0;
            dom->mem_pages = 0;
        }
    }
    /* 遍历进程，按 domain_id 累加 */
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (processes[i].state == PROC_STATE_UNUSED) continue;
        domain_t *dom = domain64_get(processes[i].domain_id);
        if (dom) {
            dom->proc_count++;
            dom->mem_pages += processes[i].mem_pages;
        }
    }
}

/* 兼容旧接口：按 env_type 统计内存（内部转 domain_id） */
uint64_t process64_domain_mem_usage(int env)
{
    return domain64_mem_usage(domain64_env_to_id(env));
}
