/* ============================================================================
 * 赫普OS 64位 - 用户态进程切换
 * 支持：用户态创建、独立页表、上下文切换、系统调用入口
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "types.h"
#include "hepu_smap.h"
#include "elf64.h"
#include "domain64.h"
#include "capability64.h"
#include "spinlock.h"
#include "uproc.h"
#include "uproc_loader64.h"
#include "user_cred.h"
#include "hepu_sig64.h"
#include "ipc64.h"        /* M67: 进程退出销毁邮箱队列 */
#include "hepu_task.h"    /* S3d-1: ring3 Tasks 快照/受控结束 ABI */

extern void vga_putchar(char c);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
int user_process_current_slot(void);
static void uproc64_put_dec(int v);

/* P3-1：周期短命 worker（logd）的安静 exec 计数；>0 时只抑制成功路径的
 * 逐行加载/退出诊断，不抑制错误与用户 stdout。 */
static int g_uproc_exec_log_quiet = 0;
int uproc_exec_log_quiet(void)
{
    return g_uproc_exec_log_quiet > 0;
}

/* V0.13.43: 与 GDT Linux 标准布局一致 (0x18=用户数据, 0x20=用户代码) */
#define USER_CS 0x20  /* 用户代码段选择子 */
#define USER_DS 0x18  /* 用户数据段选择子 */
#define KERNEL_CS 0x08
#define KERNEL_DS 0x10

#define USER_STACK_TOP 0x70000000
/* V0.33: 用户栈页数（1MB）。必须与 user_stack64.c 的 HEPU_STACK_PAGES 一致：
 * 初始栈内容按「栈顶页 = 物理页 0」的约定写入，两边页数不一致就会写错页。 */
#define HEPU_USER_STACK_PAGES 256
#define USER_CODE_BASE 0x40000000  /* 4GB以上，避免与内核前64MB恒等映射冲突 */
/* 进程入口初始 RSP。GCC 按普通函数编译 _start, 假设入口 rsp ≡ 8 (mod 16)
 * (调用方 call 已压 8 字节); 真实 Linux ELF 的 crt1 自带 and $-16 重对齐, 不受影响。
 * 若直接给 16 对齐的栈顶, 内联系统调用的 movaps 会因栈未对齐触发 #GP(0xD)。 */
/* V0.57.2: 留一页余量，别贴栈顶。
 * 原生 ELF 的 _start 是按普通 C 函数编译的（没有 crt 入口再对齐），
 * SysV 函数入口约定 RSP ≡ 8 (mod 16)；入口给 0 会让新 GCC 在 _start/被调
 * 函数里生成的 movaps 对齐到错误地址触发 #GP(0)（CI GCC13 的 sec_test/ps/
 * udesk 实测）。这里给 8 字节偏移满足函数入口对齐。 */
#define USER_INIT_RSP   (USER_STACK_TOP - 0x1000 + 8)

#define PAGE_PRESENT  (1 << 0)
#define PAGE_WRITABLE (1 << 1)
#define PAGE_USER     (1 << 2)
#define PAGE_NX       (1ULL << 63)

/* H3：ELF 页权限（PROT_READ=1/PROT_WRITE=2/PROT_EXEC=4）→ PTE 标志。
 * 默认 NX；只有显式 PROT_EXEC 才清除 NX。 */
static uint64_t prot_to_pte_flags(uint8_t prot)
{
    uint64_t f = PAGE_PRESENT | PAGE_USER;
    if (prot & 2) f |= PAGE_WRITABLE;
    if (!(prot & 4)) f |= PAGE_NX;
    return f;
}

/* 按 ELF PT_LOAD 的 p_flags 取该页权限；找不到覆盖段时退化为只读 NX，
 * 绝不把空洞页默认为可写/可执行。 */
static uint8_t elf_page_prot(void *raw_elf, uint64_t raw_elf_size,
                             uint64_t image_origin, uint64_t map_base, uint64_t va)
{
    uint8_t p = ELF_PROT_READ;
    if (raw_elf) {
        uint8_t got = 0;
        if (elf_image_page_prot(raw_elf, raw_elf_size, image_origin,
                                map_base, va, &got) == 1 && got)
            p = got;
    }
    return p;
}

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t val);
extern uint64_t pmm64_alloc_page(void);
extern uint64_t vmm64_get_pml4(void);
extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
extern int vmm64_map_page_local(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);

/* SEC-19: 映射必须可观测。
 * vmm64_map_page 有五种失败路径（PDPT/PD/PT 分配失败、2MB 大页拆不出来），
 * 一律返回 -1；而这里原来 7 处调用点全部丢弃返回值 —— 物理页照常记进
 * g_user_stack_phys，页表里却没这一页，exec 继续跑，用户第一次碰到就是
 * 「页面不在却毫无提示」的 #PF。改成统一走这个包装：失败打日志并把
 * 地址/物理页暴出来，调用方按需中止。 */
static int upc_map_page_checked(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags)
{
    int r = vmm64_map_page(pml4, virt, phys, flags);
    if (r != 0) {
        extern void vga_puts(const char *);
        extern void vga_put_hex(uint64_t);
        vga_puts("[USER64] map failed virt=");
        vga_put_hex(virt);
        vga_puts(" phys=");
        vga_put_hex(phys);
        vga_puts(" flags=");
        vga_put_hex(flags);
        vga_puts("\n");
    }
    return r;
}

/* exec 新建的用户页表尚未装进任何 CR3，其他核没有它的 TLB 项。
 * 这里用 no-shootdown 变体，避免目标核关中断时每个页都等 IPI ACK 超时。 */
static int upc_map_page_new_aspace(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags)
{
    int r = vmm64_map_page_local(pml4, virt, phys, flags);
    if (r != 0) {
        vga_puts("[USER64] map failed (new aspace) virt=");
        vga_put_hex(virt);
        vga_puts(" phys=");
        vga_put_hex(phys);
        vga_puts("\n");
    }
    return r;
}
extern int vmm64_page_present(uint64_t pml4, uint64_t virt);
extern void pmm64_free_page(uint64_t addr);
extern void kfree(void *ptr);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
extern int hepu_is_user_address(uintptr_t addr, size_t size);
extern uint64_t *syscall64_ustack_slot_ptr(void);
extern uint64_t uaspace_create(uint64_t kernel_pml4, int want_isolation, int *isolated_out);
int user_process_get_current_pid(void);
extern int uaspace_free_isolated(uint64_t pml4_phys, uint64_t cur_cr3);

/* 用户地址空间隔离（阶段1，见 docs/security/AUDIT_64BIT.md 漏洞 A、user_aspace64.c）。
 * 默认开启（Makefile 传 -DHEPU_USER_ISOLATION=1）；make USER_ISOLATION=0 临时关闭。
 * 仅作用于 ELF 进程（user_process_exec）；内核函数当入口的内置测试进程
 * （user_process_create）需要 ring3 执行内核镜像，始终走旧模式。 */
#ifndef HEPU_USER_ISOLATION
#define HEPU_USER_ISOLATION 1
#endif
#define UWIN_START 0x0000000040000000ULL   /* 用户窗口（PDPT[1]） */
#define UWIN_END   0x0000000080000000ULL

/* SEC-04: 每进程凭据。fork 出的子进程不在 user_procs 表里，另有快照表，
 * 见 user_process_cred_fork_prepare()。 */
typedef struct {
    int active;
    int uid;
    int gid;
    int euid;
    int egid;
    int umask;
    uint32_t caps;      /* HEPU_PROC_CAP_* 位图 */
    int cap_uid;        /* 授权时绑定的 uid；uid 变更后能力位自动失效 */
    int cap_subject;    /* SEC-04: capability 进程主体槽位，-1=无 */
    int cap_handles[3]; /* 每项能力对应的进程句柄，-1=未派生 */
} proc_cred_t;

#define USER_MMAP_HOLES 512
/* 用户进程结构 */
typedef struct {
    int pid;
    int active;
    uint64_t rip;
    uint64_t rsp;
    uint64_t rflags;
    uint64_t page_table;  /* PML4物理地址 */
    uint8_t *kernel_stack;
    uint64_t kernel_rsp;
    char name[32];
    char exe_path[160];  /* /proc/self/exe：完整可执行文件路径 */
    char cmdline[512];   /* /proc/self/cmdline：argv 以 NUL 分隔（含末尾 NUL） */
    int cmdline_len;
    uint64_t nofile_cur; /* RLIMIT_NOFILE：真实可写并参与 fd 分配校验 */
    uint64_t nofile_max;
    int nofile_set;
    int kill_requested;   /* V0.13.46: 进程终止请求（未响应强制结束） */
    uint64_t start_tick;  /* V0.13.46: 切换运行时的tick（未响应看门狗） */
    int stdin_waiting;    /* 阻塞在 SYS_READ(0) 等键盘：合法空闲，不算未响应 */
    int child_waiting;    /* 阻塞在 wait4 等子进程：fork 子进程借用本槽运行，
                             看门狗不能拿父进程的 start_tick 判未响应 */
    int blocked;          /* V0.20.85: futex阻塞标志 */
    uint64_t futex_wait_addr; /* 等待的futex地址 */
    uint64_t fsbase;     /* V0.21.2: 用户FS_BASE */
    int faulted;         /* V0.33: 是否因异常终止（区别于正常退出/被强杀） */
    uint64_t fault_vector; /* V0.33: 终止时的异常向量号 */
    int env_type;        /* V0.33: 0=原生ABI, 1=Linux兼容（按进程判定，不做全局开关） */
    int domain_id;       /* V0.54: 所属隔离域 ID */
    uint64_t brk_cur;    /* V0.33: 本进程的用户堆 break（每进程独立，不能用全局静态量） */
    int tls_reserved;    /* V0.33: TLS 预留区是否已为本进程映射好 */
    uint64_t mem_pages;       /* P1: 本域已计入的物理页（mmap/brk/模块） */
    uint64_t mem_limit_pages; /* P1: 本域内存配额（页），0=不限制 */
    uint64_t mmap_heap;       /* M2-08: 每进程低区匿名映射游标（0x64000000 起） */
    uint64_t mmap_heap_hi;    /* M2-08: 每进程高位补充游标（0x70000000 起） */
    uint64_t mmap_heap_nat;   /* M5-00: ENV_LINUX32 专用第三 arena 游标
                                 [0x40000000,0x50000000) —— 该区间是原生程序区，
                                 32 位 Linux 进程不用它；回收给 compat 的 mmap
                                 把可用 VA 从 312MB 扩到 568MB */
    /* M5-00: munmap 回收的匿名映射虚拟区间（按进程隔离，首适配复用）。
     * 旧实现只有单调游标，Steam 反复创建/销毁线程与 malloc arena 会把
     * 312MB 的匿名 arena 推尽；虚拟地址不回收与实际物理内存无关。 */
    struct { uint64_t start, end; } mmap_holes[USER_MMAP_HOLES];
    int mmap_hole_count;
    proc_cred_t cred;         /* SEC-04: 本进程凭据（fork 子进程另见快照表） */
    /* P0-4b: 64 位信号状态。信号只对 ELF 用户进程有意义；内核调度器的
     * process_t 是另一张表，不能拿它存用户进程的 handler。 */
    uint64_t signal_handlers[32];
    uint64_t signal_restorers[32];
    uint64_t signal_sa_masks[32]; /* SYS-04b: 每个 handler 的 sa_mask，bit n = 信号 n */
    uint64_t signal_flags[32];    /* OPEN-SIG-FLAGS-01: SA_RESTART/SA_NODEFER */
    int pending_signals;
    uint64_t signal_mask;        /* SYS-04b: 进程级屏蔽字，bit n = 信号 n（bit0 不用） */
    int sigreturn_valid;
    hepu_sigframe64_t sigreturn_frame;
    /* SYS-06: fork 子进程在 user_procs 里有自己的槽，但调度器仍按
     * process64 槽运行它。fork_child 标记该槽不能按普通 exec 进程回收
     * （页表归 process64 的 fork 快照所有）。 */
    int fork_child;
    int parent_user_slot;
    int proc64_slot;
    int owner_cpu;             /* OPEN-06: 当前进入用户态的核；-1=未运行 */
    uint64_t cpu_ticks;        /* P1-4: 定时器在 CPL=3 记 1ms/次，供 Tasks 计算 CPU% */
    /* 每个用户进程槽保存自己的内核返回现场：fork 子进程 exec 会创建新
     * 用户槽并调用 user_process_switch，不能再覆盖同核外层进程的
     * saved_rsp（否则外层退出时沿错误栈返回，rip 变成 stack canary）。 */
    uint64_t saved_rsp;
    uint64_t saved_cr3;
    int in_user_mode;
    /* 本槽由 uproc_exec_impl 切来时占用了一层 exec 栈；fork-child 退出路径
     * 不会返回该调用帧，需要在销毁该槽时显式归还这一层。 */
    int exec_level_active;
    int exec_level_cpu;
    int exec_stack_layer;      /* 本槽 exec 私有内核栈层（-1=无） */
    int exec_stack_cpu;
    /* SYS_EXECVE 同步调用链中的“内层 exec 目标”：调用者不是 fork 子进程
     * （如 GUI 终端里已 exec 过的 shell 再 run 外部程序）。目标退出必须走
     * 普通 user_exit_to_kernel 返回调用者，不能被外层残留的 fork 快照误判
     * 成 fork 子进程退出。 */
    int nested_exec_target;
} user_process_t;

/* P2-2 S2e-2: 桌面窗口上限 32, 每窗一个应用进程 + 桌面/日志/常驻服务与
 * 启动器 fork 临时槽共留 12 槽（32+12=44）；仍与 process64 64 槽留存余量。 */
#define MAX_USER_PROCS 44
user_process_t user_procs[MAX_USER_PROCS];
static uint8_t g_proc_isolated[MAX_USER_PROCS];   /* 该槽位的页表是否为隔离模式（不改 user_process_t 布局） */

/* 桌面回退的延迟回收：udesk 退出时不能立刻拆它的页表/内核栈，否则
 * residentd 正在建立自己的页表时可能踩到刚释放的共享映射。先把这份
 * 资源挂起，等下一次 user_process_create 完整建好新进程后再还。 */
#define DEFERRED_ASPACE_MAX MAX_USER_PROCS
static spinlock_t g_deferred_aspace_lock;
static uint64_t g_deferred_aspace_pml4[DEFERRED_ASPACE_MAX];
static uint64_t g_deferred_kernel_stack[DEFERRED_ASPACE_MAX];
static int g_deferred_aspace_count;
static void user_process_reap_deferred_aspace(void);

/* SEC-04: 内核上下文/无用户进程时的根凭据。默认 umask 022。 */
static proc_cred_t g_kernel_cred = {
    .active = 1, .uid = 0, .gid = 0, .euid = 0, .egid = 0, .umask = 022,
    .caps = 0, .cap_uid = 0, .cap_subject = -1,
    .cap_handles = { -1, -1, -1 }
};
/* fork 子进程凭据快照：sys_fork 创建子进程时按 fork 快照槽复制一份；
 * 调度器切到该 process64 槽时由 user_process_cred_bind_proc64() 激活。
 * 这样 fork 后子进程 setuid 不会改到父进程，父进程返回时又自动落回自己的槽。 */
#define FORK_CRED_SLOTS 32
static proc_cred_t g_fork_creds[FORK_CRED_SLOTS];
static int g_active_proc64[16];   /* 每 CPU 当前 process64 槽；-1 = 非 fork 子进程 */

/* SYS-06: process64 槽 → user_process 槽。fork 子进程在 user_procs 里有
 * 独立槽，但 current_user_proc 仍是父进程的槽；调度器切到子进程时，
 * 按 process64 槽查这张表，getpid/信号/brk 才能落到子进程自己的状态。 */
#define MAX_PROC64_SLOTS 64
static int g_proc64_user_slot[MAX_PROC64_SLOTS];

/* OPEN-06: 用户态返回现场从全局单例拆成每 CPU 槽。
 * BSP 与 AP 可以各自处于一个用户进程；旧全局单值会让后进入用户态的核
 * 覆盖前一核的返回 rsp/cr3，退出时跳到错误的栈/页表。 */
extern uint32_t smp_get_current_cpu(void);
int user_process_switch(int pid);   /* user_switch.S 固定栈帧 wrapper */
static int g_current_user_proc[16];
uint64_t g_user_saved_rsp[16];
uint64_t g_user_saved_cr3[16];
int g_user_in_user_mode[16];

static uint32_t user_cpu_index(void)
{
    uint32_t c = smp_get_current_cpu();
    return c < 16 ? c : 0;
}

int user_process_in_user_mode(void)
{
    int idx = user_process_current_slot();
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active)
        return user_procs[idx].in_user_mode;
    return g_user_in_user_mode[user_cpu_index()];
}

uint64_t user_process_current_saved_rsp(void)
{
    int idx = user_process_current_slot();
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active &&
        user_procs[idx].saved_rsp)
        return user_procs[idx].saved_rsp;
    return g_user_saved_rsp[user_cpu_index()];
}

uint64_t user_process_current_saved_cr3(void)
{
    int idx = user_process_current_slot();
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active &&
        user_procs[idx].saved_rsp)
        return user_procs[idx].saved_cr3;
    return g_user_saved_cr3[user_cpu_index()];
}

void user_process_restore_return_ctx(uint64_t rsp, uint64_t cr3, int mode)
{
    uint32_t c = user_cpu_index();
    int idx = user_process_current_slot();
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active) {
        user_procs[idx].saved_rsp = rsp;
        user_procs[idx].saved_cr3 = cr3;
        user_procs[idx].in_user_mode = mode;
    }
    g_user_saved_rsp[c] = rsp;
    g_user_saved_cr3[c] = cr3;
    g_user_in_user_mode[c] = mode;
}

int user_process_slot_for_proc64_slot(int pidx)
{
    if (pidx < 0 || pidx >= MAX_PROC64_SLOTS) return -1;
    return g_proc64_user_slot[pidx];
}

/* 反向查询：活动用户进程槽自己记录的 process64 槽号（唯一权威）。
 * 不能扫描 g_proc64_user_slot[]：PCB 槽位复用后旧映射可能残留，
 * 会把别的 PCB（例如 uthread_runner）的栈当成该用户的进程内核栈。 */
int user_process_proc64_slot(int uslot)
{
    if (uslot < 0 || uslot >= MAX_USER_PROCS) return -1;
    if (!user_procs[uslot].active) return -1;
    return user_procs[uslot].proc64_slot;
}

/* C2 OPEN-C2-06: 指定 CPU 的当前用户进程槽，语义同 user_process_current_slot()
 * 但可跨核读取（smp_timer_tick guard 需要核对本核 uthread owner）。 */
int user_process_current_slot_on_cpu(int cpu)
{
    extern int process64_get_idx_on_cpu(int cpu);
    if (cpu < 0 || cpu >= 16) return -1;
    int pidx = process64_get_idx_on_cpu(cpu);
    if (pidx >= 0 && pidx < MAX_PROC64_SLOTS) {
        int sidx = g_proc64_user_slot[pidx];
        if (sidx >= 0 && sidx < MAX_USER_PROCS && user_procs[sidx].active)
            return sidx;
    }
    return g_current_user_proc[cpu];
}

/* P1-4: 由定时器在确认中断帧 CPL=3 时每毫秒调用一次。只给当前核上
 * 真正在用户态执行的进程加 1 tick；不在内核/睡眠中的进程不记账。
 * 调用方已保证中断帧来自用户态，这里不再依赖 in_user_mode 标志。 */
void user_process_tick_account(void)
{
    uint32_t cpu = smp_get_current_cpu();
    if (cpu >= 16) cpu = 0;
    int idx = user_process_current_slot_on_cpu((int)cpu);
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active) {
        user_procs[idx].owner_cpu = (int)cpu;
        user_procs[idx].cpu_ticks++;
    }
}

int user_process_current_slot(void)
{
    extern int process64_current_index(void);
    int pidx = process64_current_index();
    if (pidx >= 0 && pidx < MAX_PROC64_SLOTS) {
        int sidx = g_proc64_user_slot[pidx];
        if (sidx >= 0 && sidx < MAX_USER_PROCS && user_procs[sidx].active)
            return sidx;
    }
    return g_current_user_proc[user_cpu_index()];
}

/* OPEN-06: 按 pid 查用户进程槽是否仍 active。服务 stop 必须等槽位真正
 * 释放，不能只看名字消失；否则紧接着 start 会拿到下一个槽位。 */
/* 当前执行流是否是 SYS_EXECVE 同步调用的内层目标。 */
int user_process_current_is_nested_exec(void)
{
    int s = user_process_current_slot();
    return (s >= 0 && s < MAX_USER_PROCS && user_procs[s].active &&
            user_procs[s].nested_exec_target) ? 1 : 0;
}

int user_process_pid_active(int pid)
{
    if (pid <= 0) return 0;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) return 1;
    }
    return 0;
}

/* OPEN-06: 按 ELF 路径查活动用户进程 pid；找不到返回 -1。
 * 服务停止路径需要知道 AP 上 resident 的实际用户 PID，不能只看内核线程。 */
int user_process_pid_by_name(const char *path)
{
    if (!path) return -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (!user_procs[i].active) continue;
        int k = 0;
        while (path[k] && k < 31 && user_procs[i].name[k] == path[k]) k++;
        if (k < 31 && path[k] == 0 && user_procs[i].name[k] == 0)
            return user_procs[i].pid;
    }
    return -1;
}

/* OPEN-06: 查询用户进程当前 owner CPU；-1 表示尚未进入用户态/已退出。
 * 服务 start 用它跨过“active 已置位但还没切 CR3”的窗口。 */
int user_process_owner_cpu(int pid)
{
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid)
            return user_procs[i].owner_cpu;
    }
    return -1;
}

/* 兼容原有大量直接读 current_user_proc 的函数；写路径统一走
 * g_current_user_proc[当前 CPU]，避免把函数调用当成左值。 */
#define current_user_proc (user_process_current_slot())

static proc_cred_t *cred_active(void)
{
    uint32_t cpu = smp_get_current_cpu();
    if (cpu < 16) {
        int idx = g_active_proc64[cpu];
        if (idx >= 0 && idx < FORK_CRED_SLOTS && g_fork_creds[idx].active)
            return &g_fork_creds[idx];
    }
    if (current_user_proc >= 0 && current_user_proc < MAX_USER_PROCS &&
        user_procs[current_user_proc].active)
        return &user_procs[current_user_proc].cred;
    return &g_kernel_cred;
}

/* SEC-04: 进程能力位 ↔ capability 进程句柄的桥。
 * 能力位是策略，句柄是内核对象；两者在授权/撤销时必须一起走。 */
static int g_cap_ids[3] = { -1, -1, -1 };

static uint32_t cred_cap_rights(int slot)
{
    switch (slot) {
    case 0: return CAP_RIGHT_READ | CAP_RIGHT_WRITE;          /* raw disk */
    case 1: return CAP_RIGHT_WRITE | CAP_RIGHT_EXECUTE;       /* mkfs */
    case 2: return CAP_RIGHT_EXECUTE;                         /* reboot */
    default: return 0;
    }
}

static uint64_t cred_cap_resource(int slot)
{
    return 0x100ULL + (uint64_t)slot;
}

static void cred_cap_handles_release(proc_cred_t *c)
{
    if (!c || c->cap_subject < 0) return;
    for (int i = 0; i < 3; i++) {
        if (c->cap_handles[i] >= 0) {
            cap64_proc_release(c->cap_subject, c->cap_handles[i]);
            c->cap_handles[i] = -1;
        }
    }
}

/* 把当前 caps 位图重新派生到 subject 的进程句柄表。
 * 句柄与 euid 绑定；派生失败的能力位会被清掉，不留下“有位无权”的状态。 */
static int cred_cap_bind(proc_cred_t *c, int subject)
{
    if (!c) return -1;
    c->cap_subject = subject;
    for (int i = 0; i < 3; i++) c->cap_handles[i] = -1;
    if (subject < 0) return -1;

    int ok = 1;
    for (int i = 0; i < 3; i++) {
        uint32_t bit = 1u << i;
        if (!(c->caps & bit)) continue;
        if (g_cap_ids[i] < 0) {
            g_cap_ids[i] = cap64_mint(DOMAIN_ID_KERNEL, CAP_TYPE_DEVICE,
                                      CAP_RIGHT_ALL, cred_cap_resource(i));
        }
        if (g_cap_ids[i] < 0) { c->caps &= ~bit; ok = 0; continue; }
        int h = cap64_proc_derive(g_cap_ids[i], subject, cred_cap_rights(i), c->euid);
        if (h < 0) { c->caps &= ~bit; ok = 0; continue; }
        c->cap_handles[i] = h;
    }
    return ok;
}

static int cred_has_cap(const proc_cred_t *c, uint32_t cap)
{
    if (!c || cap == 0 || (c->caps & cap) != cap) return 0;
    /* 能力位绑定授权时的 uid；setuid 后 uid 不再匹配则自动失效 */
    if (c->cap_uid != c->uid || c->cap_uid != c->euid) return 0;

    /* 新路径：位图必须对应仍有效的进程 capability 句柄。
     * cap_subject<0 仅用于内核根凭据/自测里的纯位图副本。 */
    if (c->cap_subject >= 0) {
        for (int i = 0; i < 3; i++) {
            if (!(cap & (1u << i))) continue;
            if (c->cap_handles[i] < 0) return 0;
            if (!cap64_proc_check(c->cap_subject, c->cap_handles[i],
                                  cred_cap_rights(i), c->euid))
                return 0;
        }
    }
    return 1;
}

/* P0-4b: 槽位复用/exec 时必须清空上一进程的信号状态。 */
static void user_process_signal_reset(int idx)
{
    if (idx < 0 || idx >= MAX_USER_PROCS) return;
    for (int s = 0; s < 32; s++) {
        user_procs[idx].signal_handlers[s] = 0;
        user_procs[idx].signal_restorers[s] = 0;
        user_procs[idx].signal_sa_masks[s] = 0;
        user_procs[idx].signal_flags[s] = 0;
    }
    user_procs[idx].pending_signals = 0;
    user_procs[idx].sigreturn_valid = 0;
    user_procs[idx].fork_child = 0;
    user_procs[idx].parent_user_slot = -1;
    user_procs[idx].proc64_slot = -1;
    user_procs[idx].saved_rsp = 0;
    user_procs[idx].saved_cr3 = 0;
    user_procs[idx].in_user_mode = 0;
    user_procs[idx].cpu_ticks = 0;   /* P1-4: 槽位复用不继承上一进程 CPU 记账 */
    user_procs[idx].exec_level_active = 0;
    user_procs[idx].exec_level_cpu = -1;
    user_procs[idx].exec_stack_layer = -1;
    user_procs[idx].exec_stack_cpu = -1;
    user_procs[idx].nested_exec_target = 0;
}

static user_process_t *user_process_find(int pid)
{
    if (pid <= 0) return NULL;
    for (int i = 0; i < MAX_USER_PROCS; i++)
        if (user_procs[i].active && user_procs[i].pid == pid) return &user_procs[i];
    return NULL;
}

void user_process_set_signal_handler(int pid, int signum, uint64_t handler)
{
    if (signum < 1 || signum >= 32) return;
    user_process_t *p = user_process_find(pid);
    if (p) p->signal_handlers[signum] = handler;
}

uint64_t user_process_get_signal_handler(int pid, int signum)
{
    if (signum < 1 || signum >= 32) return 0;
    user_process_t *p = user_process_find(pid);
    return p ? p->signal_handlers[signum] : 0;
}

void user_process_set_signal_restorer(int pid, int signum, uint64_t restorer)
{
    if (signum < 1 || signum >= 32) return;
    user_process_t *p = user_process_find(pid);
    if (p) p->signal_restorers[signum] = restorer;
}

uint64_t user_process_get_signal_restorer(int pid, int signum)
{
    if (signum < 1 || signum >= 32) return 0;
    user_process_t *p = user_process_find(pid);
    return p ? p->signal_restorers[signum] : 0;
}

/* SYS-04b: sigaction 的 sa_mask 随 handler 保存；投递期间叠加到进程屏蔽字，
 * rt_sigreturn 再恢复投递前的旧屏蔽字。 */
void user_process_set_signal_sa_mask(int pid, int signum, uint64_t mask)
{
    if (signum < 1 || signum >= 32) return;
    user_process_t *p = user_process_find(pid);
    if (p) p->signal_sa_masks[signum] = mask & 0xFFFFFFFEULL;
}

uint64_t user_process_get_signal_sa_mask(int pid, int signum)
{
    if (signum < 1 || signum >= 32) return 0;
    user_process_t *p = user_process_find(pid);
    return p ? p->signal_sa_masks[signum] : 0;
}

/* OPEN-SIG-FLAGS-01: 每信号保存 SA_RESTART/SA_NODEFER；exec 清零，fork 继承。 */
void user_process_set_signal_flags(int pid, int signum, uint64_t flags)
{
    if (signum < 1 || signum >= 32) return;
    user_process_t *p = user_process_find(pid);
    if (p) p->signal_flags[signum] = flags & (HEPU_SA_RESTART | HEPU_SA_NODEFER);
}

uint64_t user_process_get_signal_flags(int pid, int signum)
{
    if (signum < 1 || signum >= 32) return 0;
    user_process_t *p = user_process_find(pid);
    return p ? p->signal_flags[signum] : 0;
}

void user_process_send_signal(int pid, int signum)
{
    if (signum < 1 || signum >= 32) return;
    user_process_t *p = user_process_find(pid);
    if (p) p->pending_signals |= (1 << signum);
}

int user_process_get_pending(int pid)
{
    user_process_t *p = user_process_find(pid);
    return p ? p->pending_signals : 0;
}

/* SYS-04b: 进程级信号屏蔽字。内部位图约定 bit n = 信号 n（bit0 留空），
 * 与 pending_signals 保持一致；syscall 入口负责 Linux bit(sig-1) 的平移。 */
int user_process_sigprocmask_current(int how, uint64_t mask, uint64_t *old_out)
{
    int pid = user_process_get_current_pid();
    user_process_t *p = user_process_find(pid);
    if (!p) return -1;

    if (old_out) *old_out = p->signal_mask;

    if (how == 0) {          /* SIG_BLOCK */
        p->signal_mask |= mask;
    } else if (how == 1) {   /* SIG_UNBLOCK */
        p->signal_mask &= ~mask;
    } else if (how == 2) {   /* SIG_SETMASK */
        p->signal_mask = mask;
    } else {
        return -1;           /* EINVAL */
    }

    /* SIGKILL(9)/SIGSTOP(19) 在 Linux 语义下不可屏蔽，静默丢弃这两位。 */
    p->signal_mask &= ~((1ULL << 9) | (1ULL << 19));
    return 0;
}

/* SYS-04b: 读当前屏蔽字（sigprocmask 的 set=NULL 分支不能改动它）。 */
int user_process_get_signal_mask_current(uint64_t *out)
{
    if (!out) return -1;
    int pid = user_process_get_current_pid();
    user_process_t *p = user_process_find(pid);
    if (!p) return -1;
    *out = p->signal_mask;
    return 0;
}

/* SYS-04b: prlimit64 的只读资源快照。HepuOS 目前没有可写的硬限制执行器，
 * 所以这里返回真实内核容量，而不是让 setrlimit 假成功。 */
int user_process_get_rlimit_current(int resource, uint64_t *cur, uint64_t *max)
{
    if (!cur || !max) return -1;
    if (resource < 0 || resource > 15) return -1;

    uint64_t c = 0, m = 0;
    switch (resource) {
    case 0:  /* RLIMIT_CPU   */ c = m = ~0ULL; break;
    case 1:  /* RLIMIT_FSIZE */ c = m = ~0ULL; break;
    case 2:  /* RLIMIT_DATA  */ c = m = 0x07000000ULL; break;  /* brk 区 112MB */
    case 3:  /* RLIMIT_STACK */ c = m = 0x00100000ULL; break;  /* 用户栈 1MB */
    case 4:  /* RLIMIT_CORE  */ c = m = 0; break;               /* 不写 core */
    case 5:  /* RLIMIT_RSS   */ c = m = ~0ULL; break;
    case 6:  /* RLIMIT_NPROC */ c = m = (uint64_t)MAX_USER_PROCS; break;
    case 7:  /* RLIMIT_NOFILE*/
        /* 必须覆盖真实 fd 号空间：文件 3..MAX_FILES-1，socket 从 256 起。
         * 之前填 16，而 socket fd 是 200 → Xtrans 的
         *   ciptr->fd >= sysconf(_SC_OPEN_MAX)
         * 判定「socket() 失败」，Xorg 四种传输全部当场放弃。 */
        {
            int pid = user_process_get_current_pid();
            user_process_t *p = user_process_find(pid);
            if (p && p->nofile_set) { c = p->nofile_cur; m = p->nofile_max; }
            else { c = m = 2048; }
        }
        break;
    case 8:  /* RLIMIT_MEMLOCK*/ c = m = ~0ULL; break;            /* P1-4 未换出 */
    case 9:  /* RLIMIT_AS    */ {
        int pid = user_process_get_current_pid();
        user_process_t *p = user_process_find(pid);
        uint64_t pages = p ? p->mem_limit_pages : 0;
        c = m = pages ? (pages * 4096ULL) : ~0ULL;
        break;
    }
    case 10: /* RLIMIT_LOCKS */ c = m = ~0ULL; break;
    case 11: /* RLIMIT_SIGPENDING */ c = m = 31; break;          /* 每位一个 pending 信号 */
    case 12: /* RLIMIT_MSGQUEUE */ c = m = 0; break;             /* 无 POSIX mqueue */
    case 13: /* RLIMIT_NICE */ c = m = 0; break;
    case 14: /* RLIMIT_RTPRIO */ c = m = 0; break;
    case 15: /* RLIMIT_RTTIME */ c = m = 0; break;
    default: return -1;
    }
    *cur = c;
    *max = m;
    return 0;
}

/* RLIMIT_NOFILE 可写子集：限制值真实保存，并在 fd 分配时校验。
 * 其他资源仍保持只读快照（写回 EPERM），避免制造未执行的限制。 */
int user_process_set_nofile_limit(uint64_t cur, uint64_t max)
{
    if (cur > max) return -22;            /* EINVAL */
    if (max > 2048) return -1;            /* EPERM：不能超过内核实际容量 */
    int pid = user_process_get_current_pid();
    user_process_t *p = user_process_find(pid);
    if (!p) return -1;
    p->nofile_cur = cur;
    p->nofile_max = max;
    p->nofile_set = 1;
    return 0;
}

uint64_t user_process_nofile_cur(void)
{
    int pid = user_process_get_current_pid();
    user_process_t *p = user_process_find(pid);
    if (p && p->nofile_set) return p->nofile_cur;
    return 2048;
}

int user_process_pid_exists(int pid)
{
    return user_process_find(pid) ? 1 : 0;
}

int user_process_schedule_sigreturn(int pid, const hepu_sigframe64_t *frame)
{
    if (!frame) return -1;
    user_process_t *p = user_process_find(pid);
    if (!p) return -1;
    p->sigreturn_frame = *frame;
    /* SYS-04b: 帧里保存的是进入 handler 前的屏蔽字；handler 期间叠加的
     * sa_mask 和当前信号到这里一起撤销，嵌套信号也按各自帧恢复。 */
    p->signal_mask = frame->sigmask[0] & 0xFFFFFFFEULL;
    p->signal_mask &= ~((1ULL << 9) | (1ULL << 19));
    p->sigreturn_valid = 1;
    return 0;
}

/* P0-4b: 在 sysret 之前构造/恢复用户信号现场。
 * 由 process64_deliver_signals 委托调用；本函数直接持有 user_process_t，
 * 因为真正的用户进程表在 user_process.c，而不是内核调度器的 process_t 表。 */
int user_process_deliver_signals(uint64_t *kstack)
{
    int pid = user_process_get_current_pid();
    user_process_t *p = user_process_find(pid);
    if (!p || !kstack) return 0;

    if (p->sigreturn_valid) {
        hepu_sigframe64_t *f = &p->sigreturn_frame;
        kstack[0x00/8] = f->r15;
        kstack[0x08/8] = f->r14;
        kstack[0x10/8] = f->r13;
        kstack[0x18/8] = f->r12;
        kstack[0x20/8] = f->r11;
        kstack[0x28/8] = f->r10;
        kstack[0x30/8] = f->r9;
        kstack[0x38/8] = f->r8;
        kstack[0x40/8] = f->rbp;
        kstack[0x48/8] = f->rdi;
        kstack[0x50/8] = f->rsi;
        kstack[0x58/8] = f->rdx;
        kstack[0x60/8] = f->rip;      /* rcx = 用户 RIP */
        kstack[0x68/8] = f->rbx;
        kstack[0x70/8] = f->rax;      /* 被中断 syscall 的返回值 */
        *syscall64_ustack_slot_ptr() = f->rsp;
        p->sigreturn_valid = 0;
        vga_puts("[SIG] restored user context\n");
        return 0;
    }

    int pending = p->pending_signals;
    if (!pending) return 0;

    for (int sig = 1; sig < 32; sig++) {
        if (!(pending & (1 << sig))) continue;
        if (p->signal_mask & (1ULL << sig)) continue;  /* SYS-04b: 被屏蔽，保持 pending */
        uint64_t handler = p->signal_handlers[sig];
        if (!handler || handler == 1) return 0;  /* SIG_DFL/SIG_IGN 暂不处理 */

        uint64_t restorer = p->signal_restorers[sig];
        if (!restorer) {
            vga_puts("[SIG] no restorer, drop signal\n");
            p->pending_signals &= ~(1 << sig);
            return 0;
        }

        uint64_t user_rsp = *syscall64_ustack_slot_ptr();
        if (user_rsp < sizeof(hepu_sigframe64_t)) {
            vga_puts("[SIG] user stack too low\n");
            return 0;
        }

        uint64_t frame_base = (user_rsp - sizeof(hepu_sigframe64_t)) & ~0xFULL;
        if (!hepu_is_user_address(frame_base, sizeof(hepu_sigframe64_t))) {
            vga_puts("[SIG] frame outside user range\n");
            return 0;
        }

        hepu_sigframe64_t f;
        for (uint64_t i = 0; i < sizeof(f); i++) ((uint8_t *)&f)[i] = 0;
        f.pretcode = restorer;
        f.r15 = kstack[0x00/8];
        f.r14 = kstack[0x08/8];
        f.r13 = kstack[0x10/8];
        f.r12 = kstack[0x18/8];
        f.r11 = kstack[0x20/8];
        f.r10 = kstack[0x28/8];
        f.r9  = kstack[0x30/8];
        f.r8  = kstack[0x38/8];
        f.rbp = kstack[0x40/8];
        f.rdi = kstack[0x48/8];
        f.rsi = kstack[0x50/8];
        f.rdx = kstack[0x58/8];
        f.rcx = kstack[0x60/8];
        f.rbx = kstack[0x68/8];
        f.rax = kstack[0x70/8];
        f.rip = f.rcx;
        f.rsp = user_rsp;
        f.rflags = f.r11;

        /* SYS-04b: handler 期间屏蔽 sa_mask + 当前信号，旧屏蔽字存进帧，
         * rt_sigreturn 时恢复。SIGKILL/SIGSTOP 始终不可屏蔽。 */
        uint64_t old_mask = p->signal_mask;
        uint64_t sig_block = p->signal_sa_masks[sig];
        /* OPEN-SIG-FLAGS-01: SA_NODEFER 时 handler 期间不额外屏蔽当前信号；
         * 未设置时保持原语义（当前信号 + sa_mask 都屏蔽）。 */
        if (!(p->signal_flags[sig] & HEPU_SA_NODEFER)) sig_block |= (1ULL << sig);
        p->signal_mask |= sig_block;
        p->signal_mask &= ~((1ULL << 9) | (1ULL << 19));
        f.sigmask[0] = old_mask;

        if (copy_to_user((void *)(uintptr_t)frame_base, &f, sizeof(f)) != 0) {
            p->signal_mask = old_mask;
            vga_puts("[SIG] frame copy failed\n");
            return 0;
        }

        *syscall64_ustack_slot_ptr() = frame_base;
        kstack[0x60/8] = handler;       /* rcx = handler */
        kstack[0x48/8] = (uint64_t)sig; /* rdi = signum */
        p->pending_signals &= ~(1 << sig);
        vga_puts("[SIG] delivered to handler\n");
        return 0;
    }
    return 0;
}

/* 新进程槽默认继承调用者凭据；首次启动（current_user_proc=-1）回落 root。 */
static void user_process_cred_init_slot(int idx)
{
    if (idx < 0 || idx >= MAX_USER_PROCS) return;
    proc_cred_t *src = cred_active();
    user_procs[idx].cred = src ? *src : g_kernel_cred;
    user_procs[idx].cred.active = 1;
    /* 句柄主体必须换成本槽位：不能沿用父进程/上一个槽的句柄索引。 */
    if (user_procs[idx].cred.caps)
        (void)cred_cap_bind(&user_procs[idx].cred, idx);
    else {
        user_procs[idx].cred.cap_subject = idx;
        for (int i = 0; i < 3; i++) user_procs[idx].cred.cap_handles[i] = -1;
    }
}
/* V0.57.3: clone 线程的页表共享引用计数。
 * clone 出的子线程与父线程共用同一张 PML4，父线程退出时不能直接释放它——
 * 只要还有线程活着，释放后线程一触碰内存就 #PF。这里记账，release 时看计数。 */
static int g_pt_ref[MAX_USER_PROCS];
static int g_clone_thr_pid[MAX_USER_PROCS][8];
static int g_clone_thr_n[MAX_USER_PROCS];
static int g_last_isolated;                        /* 最近一次创建页表实际使用的模式 */
static void user_free_aspace(int idx);

/* OPEN-04: 安装器白名单（定义见 user_process_get_current_pid 之后） */
static int installer_name_match(const char *path);
void user_process_grant_installer(int pid);
int user_process_is_installer(void);
static int user_proc_initialized = 0;

/* SB-10: 用户进程表锁（表级粗锁，irqsave 版）。
 * 保护「扫描空闲槽 + 占用槽」这一对判断与写：两核同时 scan 会拿到同一槽，
 * 后写者覆盖前者的 pid/page_table，进程凭空消失或页表串位。
 * 只覆盖判断+写槽，不覆盖页表构建等重活，避免把临界区拉长成瓶颈。 */
static spinlock_t g_proc_table_lock;
static volatile int g_pt_lock_holder = -1;   /* 诊断：当前持锁槽位/pid */
static volatile uint32_t g_pt_lock_wait;     /* 诊断：等待次数 */

/* 返回当前隔离 ELF 进程的页表 PML4 物理地址；无活动用户进程返回 0 */
uint64_t user_process_current_pml4(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    if (!user_procs[current_user_proc].active) return 0;
    return user_procs[current_user_proc].page_table;
}

/* V0.33: 最近一次创建的进程的用户栈物理页（4页，栈顶那页在前）
 * 初始栈内容（argc/argv/envp/auxv）要写进这些页。 */
static uint64_t g_user_stack_phys[HEPU_USER_STACK_PAGES];

/* 用户态退出后返回 Shell 的上下文。rsp/cr3/mode 已按 CPU 拆分，
 * 见文件顶部的 g_user_saved_rsp[16] / g_user_saved_cr3[16] /
 * g_user_in_user_mode[16]；rip 始终是同一个 trampoline。 */
uint64_t g_user_saved_rip = 0;

/* V0.13.46: 进程释放（前向声明，供user_return_point清理） */
static void user_process_release(int idx);

/* P1: 域内存配额（前向声明，创建路径在定义之前调用） */
static void user_process_mem_init(int slot);

/* 汇编函数：切换到用户态 */
extern void user_enter(uint64_t rip, uint64_t rsp, uint64_t rflags) __attribute__((noreturn));

/* 创建用户页表：复制内核PML4条目（用户态可访问内核），添加用户栈和代码段映射 */
static void ua_fail(uint64_t pml4_phys, int isolated)
{
    if (isolated) {
        uint64_t cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
        uaspace_free_isolated(pml4_phys, cr3);
    }
}

/* AT_PHDR 的正确值：程序头表在用户空间的地址 =
 *   映像基址（首个 PT_LOAD 的 map_at - 该段 p_vaddr）+ e_phoff。
 * PIE 的 p_vaddr 常常从 0x40000 起（Xorg amd64 就是），直接用
 * map_at + e_phoff 会整体偏移 0x40000，ld.so 据此算出的 l_addr 是错的，
 * 解析 DT_* 时读到文件偏移量（实测 CR2=0x2A8）。 */
static uint64_t hepu_image_base_from_ehdr(const uint8_t *eh)
{
    if (!eh || eh[0] != 0x7F || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F') return 0;
    int is64 = (eh[4] == 2);
    uint64_t phoff = is64 ? *(const uint64_t *)(eh + 0x20) : *(const uint32_t *)(eh + 0x1C);
    uint16_t phentsize = is64 ? *(const uint16_t *)(eh + 0x36) : *(const uint16_t *)(eh + 0x2A);
    uint16_t phnum = is64 ? *(const uint16_t *)(eh + 0x38) : *(const uint16_t *)(eh + 0x2C);
    uint64_t minv = ~0ULL;
    for (int i = 0; i < phnum; i++) {
        const uint8_t *ph = eh + phoff + (uint64_t)i * phentsize;
        uint32_t type = *(const uint32_t *)ph;
        if (type != 1) continue;                     /* PT_LOAD */
        uint64_t vaddr = is64 ? *(const uint64_t *)(ph + 0x10) : *(const uint32_t *)(ph + 0x08);
        if (vaddr < minv) minv = vaddr;
    }
    if (minv == ~0ULL) minv = 0;
    return minv;
}

/* ELF 头所在的虚拟地址：包含文件偏移 0 的 PT_LOAD 的 p_vaddr。
 * ET_EXEC 的镜像原点就是链接地址（如 0x50000000），不能把
 * code_vaddr - minv 当基址，否则 AT_PHDR 会变成 0x34/0x40。 */
static uint64_t hepu_ehdr_vaddr_from_ehdr(const uint8_t *eh)
{
    if (!eh || eh[0] != 0x7F || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F') return 0;
    int is64 = (eh[4] == 2);
    uint64_t phoff = is64 ? *(const uint64_t *)(eh + 0x20) : *(const uint32_t *)(eh + 0x1C);
    uint16_t phentsize = is64 ? *(const uint16_t *)(eh + 0x36) : *(const uint16_t *)(eh + 0x2A);
    uint16_t phnum = is64 ? *(const uint16_t *)(eh + 0x38) : *(const uint16_t *)(eh + 0x2C);
    uint64_t first = ~0ULL;
    for (int i = 0; i < phnum; i++) {
        const uint8_t *ph = eh + phoff + (uint64_t)i * phentsize;
        uint32_t type = *(const uint32_t *)ph;
        if (type != 1) continue;                     /* PT_LOAD */
        uint64_t off = is64 ? *(const uint64_t *)(ph + 0x08) : *(const uint32_t *)(ph + 0x04);
        uint64_t vaddr = is64 ? *(const uint64_t *)(ph + 0x10) : *(const uint32_t *)(ph + 0x08);
        if (off == 0) return vaddr;
        if (first == ~0ULL) first = vaddr;
    }
    return first == ~0ULL ? 0 : first;
}

static uint64_t create_user_page_table_ex(void *code_data, uint64_t code_size, uint64_t code_vaddr,
                                          uint64_t image_origin,
                                          int want_isolation, int *isolated_out, void *raw_elf,
                                          uint64_t raw_elf_size)
{
    uint64_t kernel_pml4 = vmm64_get_pml4();
    int isolated = 0;
    if (isolated_out) *isolated_out = 0;

    /* 旧模式：逐项复制内核PML4（共享下层页表）；隔离模式：私有PML4/PDPT，内核映射 ring3 不可访问 */
    uint64_t user_pml4_phys = uaspace_create(kernel_pml4, want_isolation, &isolated);
    if (!user_pml4_phys) return 0;
    if (isolated_out) *isolated_out = isolated;

    /* 隔离模式下代码必须落在用户窗口内：窗口外的虚拟地址会写进与内核共享的页表 */
    if (isolated && (code_data || raw_elf) && code_size > 0) {
        uint64_t pages = (code_size + 4095) / 4096;
        if (code_vaddr < UWIN_START || pages > (UWIN_END - UWIN_START) / 4096 ||
            code_vaddr + pages * 4096 > UWIN_END) {
            vga_puts("[USER64] isolated exec: code range outside user window 0x40000000-0x7FFFFFFF\n");
            ua_fail(user_pml4_phys, isolated);
            return 0;
        }
    }

    /* 分配用户栈物理页（1MB = 256 页）
     * V0.33: 记下这些物理页 —— 初始栈内容（argc/argv/envp/auxv）
     * 要写进栈顶那几页，见 hepu_build_initial_stack。
     * 页数从 4（16KB）提到 256（1MB）：glibc static-PIE 启动阶段就要几十 KB 栈，
     * 16KB 必然爆栈。 */
    for (int i = 0; i < HEPU_USER_STACK_PAGES; i++) {
        uint64_t phys = pmm64_alloc_page();
        if (!phys) { ua_fail(user_pml4_phys, isolated); return 0; }
        uint64_t virt = USER_STACK_TOP - (i + 1) * 4096;
        /* SEC-19: 栈页映射失败必须中止 —— 已经分配了物理页却没进页表，
         * 用户一跨到那页就是 #PF，而且现场看不出任何线索。 */
        /* H3 W^X：栈页可读写但不可执行（NX） */
        if (upc_map_page_new_aspace(user_pml4_phys, virt, phys,
                                 PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER | PAGE_NX) != 0) {
            ua_fail(user_pml4_phys, isolated);
            return 0;
        }
        g_user_stack_phys[i] = phys;
    }

    /* SEC-19 自检：逐页核对 1MB 栈是否都真正可被用户态访问。
     * 只看返回值不够 —— map_page 成功也可能落在不该落的表里，
     * 这里从用户页表出发重走一遍，任何一页 present+U 不成立都报出来。 */
    {
        extern int vmm64_check_user_page(uint64_t pml4, uint64_t virt);
        extern void vga_puts(const char *);
        extern void vga_put_hex(uint64_t);
        int bad = 0;
        uint64_t first_bad = 0;
        for (int i = 0; i < HEPU_USER_STACK_PAGES; i++) {
            uint64_t v = USER_STACK_TOP - (i + 1) * 4096;
            if (vmm64_check_user_page(user_pml4_phys, v) != 1) {
                if (!bad) first_bad = v;
                bad++;
            }
        }
        /* 顺带确认整个栈区间所在的 PD 项已经不是 2MB 大页：
         * 若仍是大页(PS=1)，说明 split 没发生，256 页要么写进了大页数据区、
         * 要么根本没生效 —— 这是 SEC-19 第 4 条的可判定证据。 */
        {
            extern uint64_t vmm64_get_pde(uint64_t pml4, uint64_t virt);
            uint64_t pde = vmm64_get_pde(user_pml4_phys, USER_STACK_TOP - 4096);
            if (pde & 0x80ULL) {
                vga_puts("[SEC19] stack PD entry STILL a huge page: pde=");
                vga_put_hex(pde);
                vga_puts("\n");
            }
        }
        if (bad) {
            vga_puts("[SEC19] stack pages not user-accessible: ");
            vga_put_hex((uint64_t)bad);
            vga_puts(" first=");
            vga_put_hex(first_bad);
            vga_puts("\n");
        }
    }

    /* 映射用户代码段（按4KB页对齐）。
     * P1-2: code_data==NULL 且 raw_elf!=NULL 表示 loader 走了直映路径：
     * 不再有扁平化的 kernel load_base，直接按 PT_LOAD 从 raw_elf 取文件字节、
     * BSS/空洞页只清零一次。code_data!=NULL 的旧路径保持逐字节等价。 */
    if ((code_data || raw_elf) && code_size > 0) {
        /* V0.20.93: 如果code_vaddr不是页对齐到0x40000000, 补一页放ELF头 */
        if (code_vaddr > 0x40000000ULL && raw_elf) {
            /* 镜像原点以下的 PT_LOAD 段（典型是 PIE 的 ELF 头 + .rodata/.dynstr
             * 那一段，vaddr 从 0 起）不在 elf64_load_biased 的 code_data 里，
             * 但它们必须可读：ld.so 解析 DT_STRTAB / AT_PHDR 都要读。
             * 这里按文件内容整段补映射到 img_base + p_vaddr。 */
            const uint8_t *eh0 = (const uint8_t *)raw_elf;
            if (eh0[0] == 0x7F && eh0[1] == 'E' && eh0[2] == 'L' && eh0[3] == 'F') {
                int is64 = (eh0[4] == 2);
                uint64_t phoff = is64 ? *(const uint64_t *)(eh0 + 0x20)
                                      : *(const uint32_t *)(eh0 + 0x1C);
                uint16_t phent = is64 ? *(const uint16_t *)(eh0 + 0x36)
                                      : *(const uint16_t *)(eh0 + 0x2A);
                uint16_t phnum = is64 ? *(const uint16_t *)(eh0 + 0x38)
                                      : *(const uint16_t *)(eh0 + 0x2C);
                uint64_t img_base0 = code_vaddr - image_origin;
                extern uint64_t vmm64_phys_to_virt(uint64_t phys);
                for (int pi = 0; pi < phnum; pi++) {
                    const uint8_t *ph = eh0 + phoff + (uint64_t)pi * phent;
                    if (*(const uint32_t *)ph != 1) continue;            /* PT_LOAD */
                    uint64_t pv   = is64 ? *(const uint64_t *)(ph + 0x10)
                                         : *(const uint32_t *)(ph + 0x08);
                    uint64_t poff = is64 ? *(const uint64_t *)(ph + 0x08)
                                         : *(const uint32_t *)(ph + 0x04);
                    uint64_t pfsz = is64 ? *(const uint64_t *)(ph + 0x20)
                                         : *(const uint32_t *)(ph + 0x10);
                    if (pv >= image_origin || pfsz == 0) continue;       /* 镜像内的段由 code_data 映射 */
                    uint64_t vstart = img_base0 + pv;
                    uint64_t vend   = vstart + pfsz;
                    for (uint64_t va = vstart & ~0xFFFULL; va < vend; va += 4096) {
                        uint64_t phys = pmm64_alloc_page();
                        if (!phys) { ua_fail(user_pml4_phys, isolated); return 0; }
                        uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
                        memset(dst, 0, 4096);
                        uint64_t lo = (va < vstart) ? (vstart - va) : 0;
                        uint64_t hi = (vend - va < 4096) ? (vend - va) : 4096;
                        if (hi > lo)
                            memcpy(dst + lo, eh0 + poff + (va + lo - vstart), hi - lo);
                        uint8_t pp = elf_page_prot(raw_elf, raw_elf_size,
                                                   image_origin, code_vaddr, va);
                        if (upc_map_page_new_aspace(user_pml4_phys, va, phys,
                                       prot_to_pte_flags(pp)) != 0) {
                            ua_fail(user_pml4_phys, isolated); return 0;
                        }
                    }
                }
            }
        }
        uint64_t code_pages = (code_size + 4095) / 4096;
        uint8_t *src = (uint8_t *)code_data;
        const uint8_t *raw = (const uint8_t *)raw_elf;
        int direct_map = (code_data == NULL);
        int raw_is64 = 0;
        uint64_t raw_phoff = 0, raw_phent = 0, raw_phnum = 0;
        if (direct_map) {
            /* loader 只会在已校验的 ELF64 上置 loaded=NULL；这里仍做防御性
             * 头解析，坏头直接失败而不是映射垃圾。 */
            if (!raw || raw_elf_size < 64 || raw[0] != 0x7F || raw[1] != 'E' ||
                raw[2] != 'L' || raw[3] != 'F' || raw[4] != 2) {
                ua_fail(user_pml4_phys, isolated);
                return 0;
            }
            raw_is64 = 1;
            raw_phoff = *(const uint64_t *)(raw + 0x20);
            raw_phent = *(const uint16_t *)(raw + 0x36);
            raw_phnum = *(const uint16_t *)(raw + 0x38);
            if (raw_phent != sizeof(elf64_phdr_t) || raw_phnum == 0 ||
                raw_phnum > ELF64_MAX_PHNUM || raw_phoff > raw_elf_size ||
                raw_phnum * sizeof(elf64_phdr_t) > raw_elf_size - raw_phoff) {
                ua_fail(user_pml4_phys, isolated);
                return 0;
            }
        }
        (void)raw_is64;
        for (uint64_t i = 0; i < code_pages; i++) {
            uint64_t phys = pmm64_alloc_page();
            if (!phys) { ua_fail(user_pml4_phys, isolated); return 0; }
            uint64_t virt = code_vaddr + i * 4096;
            /* 复制代码到物理页 */
            extern uint64_t vmm64_phys_to_virt(uint64_t phys);
            uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
            uint64_t copy_len = 4096;
            if (i * 4096 + 4096 > code_size) copy_len = code_size - i * 4096;
            if (direct_map) {
                /* BSS 页/页尾空洞清零一次；再把落在本页的 PT_LOAD 文件字节
                 * 直接拷进来（偏移以 image_origin/code_vaddr 反算，和旧
                 * load_base 里的布局逐字节一致）。 */
                memset(dst, 0, 4096);
                const elf64_phdr_t *ph = (const elf64_phdr_t *)(raw + raw_phoff);
                for (uint64_t pi = 0; pi < raw_phnum; pi++) {
                    if (ph[pi].p_type != PT_LOAD) continue;
                    if (ph[pi].p_vaddr < image_origin) continue;
                    if (ph[pi].p_filesz == 0) continue;
                    uint64_t seg_va = code_vaddr + (ph[pi].p_vaddr - image_origin);
                    uint64_t seg_end = seg_va + ph[pi].p_filesz;
                    uint64_t page_end = virt + 4096;
                    uint64_t lo = (seg_va > virt) ? seg_va : virt;
                    uint64_t hi = (seg_end < page_end) ? seg_end : page_end;
                    if (hi <= lo) continue;
                    uint64_t n = hi - lo;
                    if (lo < virt || n > 4096 || (lo - virt) + n > 4096) continue;
                    memcpy(dst + (lo - virt),
                           raw + ph[pi].p_offset + (lo - seg_va), n);
                }
            } else {
                memcpy(dst, src + i * 4096, copy_len);
            }
            /* H3 W^X：按 ELF PT_LOAD 的 p_flags 映射（.text RX、.rodata R、
             * .data/.bss RW NX），空洞页退化为只读 NX。 */
            uint8_t pp = elf_page_prot(raw_elf, raw_elf_size,
                                       image_origin, code_vaddr, virt);
            if (upc_map_page_new_aspace(user_pml4_phys, virt, phys,
                           prot_to_pte_flags(pp)) != 0) {
                ua_fail(user_pml4_phys, isolated);
                return 0;
            }
        }
        if (!uproc_exec_log_quiet()) {
            vga_puts("[USER64] Mapped code: ");
            char buf[16];
            int n = code_pages, i = 0;
            char tmp[16];
            do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
            int j = 0;
            while (i > 0) buf[j++] = tmp[--i];
            buf[j] = 0;
            vga_puts(buf);
            vga_puts(" pages @ ");
            char hex[] = "0123456789ABCDEF";
            char hbuf[19];
            uint64_t addr = code_vaddr;
            hbuf[0]='0'; hbuf[1]='x';
            for (int i = 0; i < 16; i++) { hbuf[17-i] = hex[addr & 0xF]; addr >>= 4; }
            hbuf[18] = 0;
            vga_puts(hbuf);
            vga_puts("\n");
        }
    }

    /* V0.20.58: vDSO 页 - 映射到用户空间固定地址 0x7FFF0000 */
    {
        extern uint64_t pit64_get_ticks(void);
        uint64_t vdso_phys = pmm64_alloc_page();
        if (vdso_phys) {
            uint8_t *vdso = (uint8_t *)vdso_phys;
            memset(vdso, 0, 4096);
            /* vDSO 数据布局: offset 0 = jiffies (ms) */
            uint64_t ticks = pit64_get_ticks();
            vdso[0] = ticks & 0xFF; vdso[1] = (ticks>>8)&0xFF;
            vdso[2] = (ticks>>16)&0xFF; vdso[3] = (ticks>>24)&0xFF;
            vdso[4] = (ticks>>32)&0xFF; vdso[5] = (ticks>>40)&0xFF;
            vdso[6] = (ticks>>48)&0xFF; vdso[7] = (ticks>>56)&0xFF;
            /* offset 8 = wall_sec */
            upc_map_page_new_aspace(user_pml4_phys, 0x7FFF0000, vdso_phys,
                           PAGE_PRESENT | PAGE_USER);
        }
    }

    return user_pml4_phys;
}

/* ELF 进程：按编译开关 HEPU_USER_ISOLATION 决定是否隔离 */
static uint64_t create_user_page_table_with_code(void *code_data, uint64_t code_size, uint64_t code_vaddr,
                                                 uint64_t image_origin, void *raw_elf, uint64_t raw_elf_size)
{
    int iso = 0;
    uint64_t p = create_user_page_table_ex(code_data, code_size, code_vaddr, image_origin,
                                           HEPU_USER_ISOLATION, &iso, raw_elf, raw_elf_size);
    g_last_isolated = p ? iso : 0;
    return p;
}

/* 创建用户页表（仅栈，内核函数入口的内置测试进程；始终旧模式） */
static uint64_t create_user_page_table(void)
{
    int iso = 0;
    uint64_t p = create_user_page_table_ex(NULL, 0, 0, 0, 0, &iso, NULL, 0);
    g_last_isolated = 0;
    return p;
}

/* 初始化用户态进程管理 */
void user_process_init(void)
{
    extern void fs_mm_sys_init(void);
    spinlock_init(&g_proc_table_lock);
    fs_mm_sys_init();
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        user_procs[i].active = 0;
        user_procs[i].pid = -1;
        user_procs[i].owner_cpu = -1;
    }
    for (int i = 0; i < 16; i++) {
        g_active_proc64[i] = -1;
        g_current_user_proc[i] = -1;
        g_user_saved_rsp[i] = 0;
        g_user_saved_cr3[i] = 0;
        g_user_in_user_mode[i] = 0;
    }
    for (int i = 0; i < MAX_PROC64_SLOTS; i++) g_proc64_user_slot[i] = -1;
    for (int i = 0; i < FORK_CRED_SLOTS; i++) g_fork_creds[i].active = 0;
    user_proc_initialized = 1;
    vga_puts("[USER64] User process manager initialized\n");
}

/* ---- SEC-04: 当前凭据访问 ---- */
int user_process_cred_get_uid(void)   { return cred_active()->uid; }
int user_process_cred_get_gid(void)   { return cred_active()->gid; }
int user_process_cred_get_euid(void)  { return cred_active()->euid; }
int user_process_cred_get_egid(void)  { return cred_active()->egid; }
int user_process_cred_get_umask(void) { return cred_active()->umask; }

int user_process_cred_setuid(int uid)
{
    proc_cred_t *c = cred_active();
    if (uid < 0) return HEPU_EINVAL;
    if (c->euid != 0 && uid != c->uid && uid != c->euid) return HEPU_EPERM;
    if (uid != c->uid) {
        /* 凭据主体变更：能力位和进程 capability 句柄都不能跨 uid 保留 */
        cred_cap_handles_release(c);
        c->caps = 0;
        c->cap_uid = uid;
    }
    c->uid = uid;
    c->euid = uid;
    return 0;
}

int user_process_cred_setgid(int gid)
{
    proc_cred_t *c = cred_active();
    if (gid < 0) return HEPU_EINVAL;
    if (c->euid != 0 && gid != c->gid && gid != c->egid) return HEPU_EPERM;
    c->gid = gid;
    c->egid = gid;
    return 0;
}

int user_process_cred_setumask(int mask)
{
    proc_cred_t *c = cred_active();
    int old = c->umask;
    c->umask = mask & 0777;
    return old;
}

int user_process_cred_has_cap(uint32_t cap)
{
    return cred_has_cap(cred_active(), cap);
}

int user_process_grant_cap(int pid, uint32_t cap)
{
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) {
            proc_cred_t *c = &user_procs[i].cred;
            c->caps |= cap;
            c->cap_uid = c->euid;
            /* 重新派生整张位图：旧句柄先释放，避免槽位复用/重复授权泄漏。 */
            cred_cap_handles_release(c);
            (void)cred_cap_bind(c, i);
            return (c->caps & cap) == cap ? 0 : -1;
        }
    }
    return -1;
}

/* fork 子进程凭据快照：复制当前生效凭据，等调度器切到子进程时启用。 */
int user_process_cred_fork_prepare(int child_idx)
{
    if (child_idx < 0 || child_idx >= FORK_CRED_SLOTS) return -1;
    proc_cred_t *src = cred_active();
    if (!src) return -1;
    g_fork_creds[child_idx] = *src;
    g_fork_creds[child_idx].active = 1;
    g_fork_creds[child_idx].cap_subject = -1;
    for (int i = 0; i < 3; i++) g_fork_creds[child_idx].cap_handles[i] = -1;
    /* 子进程句柄主体用保留槽 8..15；超过 8 个带能力 fork 时直接收掉能力，
     * 不共享父句柄表。 */
    if (g_fork_creds[child_idx].caps) {
        if (child_idx < 8) {
            (void)cred_cap_bind(&g_fork_creds[child_idx], 8 + child_idx);
        } else {
            g_fork_creds[child_idx].caps = 0;
            g_fork_creds[child_idx].cap_uid = -1;
        }
    }
    return 0;
}

void user_process_cred_bind_proc64(int proc_idx)
{
    uint32_t cpu = smp_get_current_cpu();
    if (cpu < 16) {
        g_active_proc64[cpu] = (proc_idx >= 0 && proc_idx < FORK_CRED_SLOTS) ? proc_idx : -1;
    }
}

void user_process_cred_fork_leave(int child_idx)
{
    if (child_idx >= 0 && child_idx < FORK_CRED_SLOTS) {
        cred_cap_handles_release(&g_fork_creds[child_idx]);
        g_fork_creds[child_idx].active = 0;
    }
}

int user_process_cred_selftest(void)
{
    proc_cred_t c = g_kernel_cred;
    c.caps = HEPU_PROC_CAP_RAW_DISK | HEPU_PROC_CAP_MKFS | HEPU_PROC_CAP_REBOOT;
    c.cap_uid = c.uid;
    if (!cred_has_cap(&c, HEPU_PROC_CAP_RAW_DISK)) {
        vga_puts("[CRED] selftest FAIL: root cap not visible\n");
        return -1;
    }
    /* 模拟 setuid 到普通用户：能力位必须失效 */
    c.uid = c.euid = 1000;
    if (cred_has_cap(&c, HEPU_PROC_CAP_RAW_DISK)) {
        vga_puts("[CRED] selftest FAIL: cap survived uid change\n");
        return -1;
    }
    /* 普通用户不应有高危能力 */
    c.caps = 0;
    if (cred_has_cap(&c, HEPU_PROC_CAP_MKFS)) {
        vga_puts("[CRED] selftest FAIL: unprivileged cap\n");
        return -1;
    }

    /* SEC-04: 走真实授权同一条 cred_cap_bind() 路径：
     * 位图 → 进程句柄 → cred_has_cap 放行；换 uid 后同一句柄必须拒绝。 */
    {
        proc_cred_t bc = g_kernel_cred;
        bc.uid = bc.euid = 0;
        bc.caps = HEPU_PROC_CAP_RAW_DISK;
        bc.cap_uid = 0;
        if (cred_cap_bind(&bc, CAP64_PROC_SUBJECTS - 2) <= 0 ||
            bc.cap_handles[0] < 0 ||
            !cred_has_cap(&bc, HEPU_PROC_CAP_RAW_DISK)) {
            vga_puts("[CRED] selftest FAIL: grant-path cap bind\n");
            cred_cap_handles_release(&bc);
            return -1;
        }
        bc.uid = bc.euid = 1000;
        bc.cap_uid = 1000;
        if (cred_has_cap(&bc, HEPU_PROC_CAP_RAW_DISK)) {
            vga_puts("[CRED] selftest FAIL: grant-path cap survived uid\n");
            cred_cap_handles_release(&bc);
            return -1;
        }
        cred_cap_handles_release(&bc);
        vga_puts("[CRED] selftest: grant-path cap bind PASS\n");
    }

    /* SEC-04: 位图必须能落到真实进程句柄，且句柄按 uid 判失效。
     * 用保留 subject 15 做一次 mint→derive→check→uid mismatch→release。 */
    {
        int cap_id = cap64_mint(DOMAIN_ID_KERNEL, CAP_TYPE_DEVICE,
                                CAP_RIGHT_ALL, 0x1FF);
        int h = (cap_id >= 0)
              ? cap64_proc_derive(cap_id, CAP64_PROC_SUBJECTS - 1,
                                  cred_cap_rights(0), 0)
              : -1;
        if (cap_id < 0 || h < 0) {
            vga_puts("[CRED] selftest FAIL: cap handle derive\n");
            return -1;
        }
        proc_cred_t hc = g_kernel_cred;
        hc.uid = hc.euid = 0;
        hc.caps = HEPU_PROC_CAP_RAW_DISK;
        hc.cap_uid = 0;
        hc.cap_subject = CAP64_PROC_SUBJECTS - 1;
        hc.cap_handles[0] = h;
        if (!cred_has_cap(&hc, HEPU_PROC_CAP_RAW_DISK)) {
            vga_puts("[CRED] selftest FAIL: valid proc cap handle denied\n");
            cap64_proc_release(hc.cap_subject, h);
            cap64_revoke(cap_id);
            return -1;
        }
        /* 同一句柄，切到另一个 uid 必须失效（句柄主体仍是 uid 0）。 */
        hc.uid = hc.euid = 1000;
        hc.cap_uid = 1000;
        if (cred_has_cap(&hc, HEPU_PROC_CAP_RAW_DISK)) {
            vga_puts("[CRED] selftest FAIL: cap handle survived uid change\n");
            cap64_proc_release(hc.cap_subject, h);
            cap64_revoke(cap_id);
            return -1;
        }
        cap64_proc_release(hc.cap_subject, h);
        cap64_revoke(cap_id);
        vga_puts("[CRED] selftest: proc cap handle uid binding PASS\n");
    }

    vga_puts("[CRED] selftest PASS (per-process cred + cap uid binding)\n");
    return 0;
}

/* 创建用户态进程 */
int user_process_create(const char *name, void (*entry)(void))
{
    if (!user_proc_initialized) return -1;

    uint64_t pt_flags = spinlock_lock_irqsave(&g_proc_table_lock);
    g_pt_lock_holder = current_user_proc;
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (!user_procs[i].active) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        g_pt_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
        vga_puts("[USER64] No free process slot\n");
        return -1;
    }

    user_process_t *proc = &user_procs[idx];
    proc->pid = idx + 100;  /* 用户进程PID从100开始 */
    proc->active = 1;       /* 占槽与 pid 同在锁内，避免两核拿到同槽 */
    g_pt_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
    user_process_signal_reset(idx);   /* P0-4b: 槽位可能复用 */
    user_process_cred_init_slot(idx);   /* SEC-04: 继承调用者凭据，首次启动回落 root */
    proc->env_type = ENV_NATIVE;   /* P1: 内置测试进程属于原生交互域 */
    proc->domain_id = domain64_env_to_id(ENV_NATIVE);
    proc->stdin_waiting = 0;       /* 新进程不得继承上一个槽位的 stdin 等待态 */
    user_process_mem_init(idx);    /* P1: 初始化域内存配额 */
    proc->rip = (uint64_t)entry;
    proc->rsp = USER_INIT_RSP;
    proc->rflags = 0x202;  /* IF=1 */

    /* 创建独立用户页表（复制内核映射+用户栈） */
    proc->page_table = create_user_page_table();
    g_proc_isolated[idx] = 0;
    if (!proc->page_table) {
        vga_puts("[USER64] Failed to create user page table\n");
        proc->active = 0;
        return -1;
    }

    /* 分配内核栈（16KB） */
    proc->kernel_stack = (uint8_t *)pmm64_alloc_page();
#ifdef HEPU_TRACE_LINUX_SYSCALL
    {
        /* V0.33 诊断：核对用户栈页与内核栈页有没有撞车（PMM 重复分配） */
        vga_puts("[USER64] phys user stack pages:");
        for (int i = 0; i < 4; i++) { vga_puts(" "); vga_put_hex(g_user_stack_phys[i]); }
        vga_puts(" kstack="); vga_put_hex((uint64_t)proc->kernel_stack);
        vga_puts("\n");
    }
#endif
    if (!proc->kernel_stack) {
        proc->active = 0;
        return -1;
    }
    proc->kernel_rsp = (uint64_t)proc->kernel_stack + 4096;

    /* 复制名称 */
    if (name) {
        int i = 0;
        while (name[i] && i < 31) {
            proc->name[i] = name[i];
            i++;
        }
        proc->name[i] = 0;
    }
    vga_puts("[USER64] Created user process ");
    vga_puts(proc->name);
    vga_puts(" (PID=");
    char pidstr[8];
    int n = proc->pid, i = 0;
    char tmp[8];
    do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
    int j = 0;
    while (i > 0) pidstr[j++] = tmp[--i];
    pidstr[j] = 0;
    vga_puts(pidstr);
    vga_puts(")\n");

    return proc->pid;
}

/* SYS-06: 给 fork 子进程分配独立的 user_process 槽。
 *
 * 旧行为：子进程继续借用父进程的槽，于是 getpid() 返回父 PID，
 * user_process_find(child_pid) 找不到槽，父→子信号没有 pending 落点。
 * 新行为：从 user_procs 里占一个槽，pid 用调度器子进程的真实 PID，
 * 复制父进程的 handler/restorer/凭据/brk/fsbase；process64 槽 → user 槽
 * 的映射让子进程在 syscall 入口按自己的槽取状态。
 *
 * 注意：子进程的页表归 process64 的 fork 快照所有，user_process_release
 * 不能按普通进程调用 uaspace_free_isolated；fork_child 标记用于区分。 */
int user_process_fork_clone(int parent_slot, int child_pid, uint64_t child_pml4)
{
    if (!user_proc_initialized) return -1;
    if (parent_slot < 0 || parent_slot >= MAX_USER_PROCS) return -1;
    if (child_pid <= 0) return -1;

    extern int process64_index_of_pid(int pid);
    int cslot = process64_index_of_pid(child_pid);
    if (cslot < 0 || cslot >= MAX_PROC64_SLOTS) {
        vga_puts("[USER64] fork: no process64 slot for user identity\n");
        return -1;
    }

    uint64_t flags = spinlock_lock_irqsave(&g_proc_table_lock);
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (!user_procs[i].active) { idx = i; break; }
    }
    if (idx < 0) {
        spinlock_unlock_irqrestore(&g_proc_table_lock, flags);
        vga_puts("[USER64] fork: no free user_process slot\n");
        return -1;
    }

    user_process_t *parent = &user_procs[parent_slot];
    user_process_t *proc = &user_procs[idx];
    for (unsigned i = 0; i < sizeof(*proc); i++) ((uint8_t *)proc)[i] = 0;
    proc->pid = child_pid;
    proc->active = 1;
    proc->fork_child = 1;
    /* 子进程由 fork_trampoline_64 直接 sysret 进用户态，不经过
     * user_process_switch()，此前漏设 in_user_mode 让 PIT tick 误判
     * 子进程在内核态，从 TSS 共享 kernel_stack 上调用 process64_schedule()
     * 把中断栈切走，后续中断覆盖同一块栈导致 canary 被踩、
     * ipc_client 超时（SMP2 shell 门禁）。子进程槽位从诞生起就是用户态。 */
    proc->in_user_mode = 1;
    proc->cpu_ticks = 0;
    proc->parent_user_slot = parent_slot;
    proc->proc64_slot = cslot;
    proc->page_table = child_pml4 ? child_pml4 : parent->page_table;
    g_proc_isolated[idx] = child_pml4 ? 1 : g_proc_isolated[parent_slot];
    proc->rip = parent->rip;
    proc->rsp = parent->rsp;
    proc->rflags = parent->rflags;
    proc->fsbase = parent->fsbase;
    proc->brk_cur = parent->brk_cur;
    proc->tls_reserved = parent->tls_reserved;
    proc->env_type = parent->env_type;
    proc->domain_id = parent->domain_id;
    proc->mem_pages = parent->mem_pages;
    proc->mem_limit_pages = parent->mem_limit_pages;
    proc->mmap_heap = parent->mmap_heap;
    proc->mmap_heap_hi = parent->mmap_heap_hi;
    proc->mmap_heap_nat = parent->mmap_heap_nat;
    proc->mmap_hole_count = parent->mmap_hole_count;
    for (int hi = 0; hi < parent->mmap_hole_count; hi++)
        proc->mmap_holes[hi] = parent->mmap_holes[hi];
    /* S1: 子进程继承父进程的匿名 VMA 表（未 present 的页在子进程首访时独立分配）。 */
    { extern int mm64_vma_copy_slot(int src_slot, int dst_slot);
      (void)mm64_vma_copy_slot(parent_slot, idx); }
    proc->cred = parent->cred;
    proc->cred.active = 1;
    for (int k = 0; k < (int)sizeof(proc->exe_path); k++) proc->exe_path[k] = parent->exe_path[k];
    for (int k = 0; k < (int)sizeof(proc->cmdline); k++) proc->cmdline[k] = parent->cmdline[k];
    proc->cmdline_len = parent->cmdline_len;
    proc->nofile_cur = parent->nofile_cur;
    proc->nofile_max = parent->nofile_max;
    proc->nofile_set = parent->nofile_set;
    for (int s = 0; s < 32; s++) {
        proc->signal_handlers[s] = parent->signal_handlers[s];
        proc->signal_restorers[s] = parent->signal_restorers[s];
        proc->signal_sa_masks[s] = parent->signal_sa_masks[s];
        proc->signal_flags[s] = parent->signal_flags[s];
    }
    proc->pending_signals = 0;
    proc->signal_mask = parent->signal_mask;   /* POSIX: fork 继承信号屏蔽字 */
    proc->sigreturn_valid = 0;
    /* 名字只用于 logs/ps；不复制父名，避免 ps 里两个同名项。 */
    {
        const char *n = "fork_child";
        int i = 0;
        while (n[i] && i < 31) { proc->name[i] = n[i]; i++; }
        proc->name[i] = 0;
    }
    g_proc64_user_slot[cslot] = idx;
    /* SEC-02: fork 子进程也必须有主线程槽。此前只在 exec 路径 bind_main，
     * fork 出来的子进程没有 owner 的“当前线程”，第一次 tick 会把它的
     * 第一条 clone 线程误当成主线程并把该线程的入口帧覆盖掉，导致这条
     * 线程永远不执行（实测 6 条 clone 只 started=5）。 */
    { extern int uthread_bind_main_ctx(int, int, uint64_t, uint64_t, uint64_t);
      extern uint64_t syscall64_pcpu_ret_rip(void);
      /* 子进程主线程的用户栈和父进程是同一份 COW 映射；用 parent->rsp
       * （exec 时的 USER_INIT_RSP）作主线程栈标识，不能拿 syscall 的
       * per-CPU 槽兜底——SMP2 下该槽可能还留着上一条 clone 的 0x6Dxxxxxx，
       * 后面按 RSP 认线程时会把主线程误认成 clone 线程。 */
      uthread_bind_main_ctx(idx, child_pid, syscall64_pcpu_ret_rip(),
                            parent->rsp, 0x202); }
    spinlock_unlock_irqrestore(&g_proc_table_lock, flags);

    vga_puts("[USER64] fork child user slot pid=");
    vga_put_hex((uint64_t)child_pid);
    vga_puts(" slot=");
    vga_put_hex((uint64_t)idx);
    vga_puts(" proc64=");
    vga_put_hex((uint64_t)cslot);
    vga_puts("\n");
    return idx;
}

/* SYS-06: 子进程退出时只摘掉用户槽映射，不释放它的页表（由 fork 退出路径负责）。 */
void user_process_fork_release(int pid)
{
    if (!user_proc_initialized) return;
    { extern int ipc64_queue_destroy(uint32_t); ipc64_queue_destroy((uint32_t)pid); }
    { extern void shm64_release_pid(int); shm64_release_pid(pid); }
    { extern void sysv_shm_release_pid(int); sysv_shm_release_pid(pid); }
    int found = -1;
    uint64_t flags = spinlock_lock_irqsave(&g_proc_table_lock);
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid &&
            user_procs[i].fork_child) {
            int cslot = user_procs[i].proc64_slot;
            if (cslot >= 0 && cslot < MAX_PROC64_SLOTS &&
                g_proc64_user_slot[cslot] == i) {
                g_proc64_user_slot[cslot] = -1;
            }
            user_procs[i].active = 0;
            user_procs[i].fork_child = 0;
            user_procs[i].proc64_slot = -1;
            user_procs[i].parent_user_slot = -1;
            user_procs[i].saved_rsp = 0;
            user_procs[i].saved_cr3 = 0;
            user_procs[i].in_user_mode = 0;
            user_procs[i].exec_level_active = 0;
            user_procs[i].exec_level_cpu = -1;
            user_procs[i].exec_stack_layer = -1;
            user_procs[i].exec_stack_cpu = -1;
            user_procs[i].nested_exec_target = 0;
            g_proc_isolated[i] = 0;
            found = i;
            break;
        }
    }
    spinlock_unlock_irqrestore(&g_proc_table_lock, flags);
    if (found >= 0) {
        /* V0.65.2: process64 的 fork 子进程退出路径直接调用本函数，
         * 不经过 user_process_release()。必须在这里摘掉该 owner 的
         * clone 线程，否则线程会带着已释放的 fork 地址空间继续跑。 */
        extern void syscall_fd_table_reset(int slot);
        syscall_fd_table_reset(found);   /* P0-4: 释放 fork 子进程继承的 fd/管道引用 */
        extern void uthread_clear_owner(int);
        uthread_clear_owner(found);
        g_clone_thr_n[found] = 0;
        g_pt_ref[found] = 0;
    }
}

/* fork 子进程 exec 后，process64 调度槽与用户槽的 pid 不再相同
 * （process64 pid=4，用户槽 pid=102）。按 proc64 槽位释放当前绑定的用户槽，
 * 并归还该子进程 exec 时占用、但因 fork-child 直退而永远不会返回的 exec 栈层。 */
static void uproc_exec_stack_free(int cpu, int layer);
void user_process_release_proc64_slot(int proc64_slot)
{
    if (!user_proc_initialized) return;
    if (proc64_slot < 0 || proc64_slot >= MAX_PROC64_SLOTS) return;
    int released = -1, layer = -1, layer_cpu = -1;
    uint64_t flags = spinlock_lock_irqsave(&g_proc_table_lock);
    int i = g_proc64_user_slot[proc64_slot];
    if (i >= 0 && i < MAX_USER_PROCS && user_procs[i].active &&
        user_procs[i].proc64_slot == proc64_slot) {
        released = i;
        /* 嵌套同步 exec 目标退出后会回到 uproc_exec_impl，由其在
         * user_process_switch() 返回后释放栈层；这里只处理不会再返回的
         * fork-child 直退路径，避免同一层被释放两次。 */
        if (!user_procs[i].nested_exec_target) {
            layer = user_procs[i].exec_stack_layer;
            layer_cpu = user_procs[i].exec_stack_cpu;
        }
        g_proc64_user_slot[proc64_slot] = -1;
        user_procs[i].proc64_slot = -1;
        user_procs[i].exec_stack_layer = -1;
        user_procs[i].exec_stack_cpu = -1;
    }
    spinlock_unlock_irqrestore(&g_proc_table_lock, flags);
    if (released >= 0) {
        /* 走统一 release：exec 目标是非 fork_child 槽，必须释放页表/内核栈/
         * fd 表/VA 账本。旧实现只清元数据，连续 exec 几次就把 ext2 打开
         * 文件状态和地址空间耗光（10 连退出第 3 轮起 swrast/libX11 打开失败）。 */
        user_process_release(released);
        if (layer >= 0) uproc_exec_stack_free(layer_cpu, layer);
    }
}

/* 创建带ELF代码段的用户进程（真正的用户空间映射） */
/* ==========================================================================
 * V0.33: R_X86_64_IRELATIVE 重定位（通用实现）
 *
 * 为什么要内核做这件事：
 *   static-PIE（ET_DYN 且没有 PT_INTERP）里，glibc 的 _dl_relocate_static_pie
 *   只处理 R_X86_64_RELATIVE，**不处理 IRELATIVE**。
 *   IRELATIVE 的语义是「这个函数指针的真实地址由 resolver 在运行时算出来」，
 *   Linux 上由内核在加载时逐个调用 resolver 并把结果写回 GOT。
 *   少这一步，GOT 里就留着未初始化的桩地址，glibc 启动时 __ctype_init
 *   之类会通过空指针读 —— 表现为“在 __ctype_init 里读 0 地址崩溃”。
 *
 * 契约（与 ELF/Linux 一致）：
 *   - 内核负责映射段 + 处理 IRELATIVE；
 *   - RELATIVE 之类的常规重定位由加载器（这里是 glibc 自己）负责，
 *     内核不重复做，避免同一批指针被加两次基址。
 * ========================================================================== */
#define HEPU_R_X86_64_IRELATIVE 37

extern uint64_t vmm64_phys_to_virt(uint64_t phys);

/* 在 ELF 文件里把虚拟地址换成文件偏移；换不了返回 0 */
static uint64_t hepu_elf_vaddr_to_fileoff(const uint8_t *elf, uint64_t elf_size, uint64_t vaddr, uint64_t *out_size)
{
    if (!elf || elf_size < 64) return 0;
    uint64_t e_phoff = *(uint64_t *)(elf + 0x20);
    uint16_t e_phnum = *(uint16_t *)(elf + 0x38);
    uint16_t e_phentsize = *(uint16_t *)(elf + 0x36);
    if (e_phoff == 0 || e_phnum == 0 || e_phnum > 128 || e_phentsize < 56) return 0;
    if (e_phoff + (uint64_t)e_phnum * e_phentsize > elf_size) return 0;
    for (int i = 0; i < e_phnum; i++) {
        const uint8_t *ph = elf + e_phoff + (uint64_t)i * e_phentsize;
        if (*(uint32_t *)(ph + 0) != 1 /* PT_LOAD */) continue;
        uint64_t p_offset = *(uint64_t *)(ph + 8);
        uint64_t p_vaddr = *(uint64_t *)(ph + 16);
        uint64_t p_filesz = *(uint64_t *)(ph + 32);
        if (p_offset + p_filesz > elf_size) continue;
        if (vaddr >= p_vaddr && vaddr < p_vaddr + p_filesz) {
            uint64_t off = p_offset + (vaddr - p_vaddr);
            if (out_size) *out_size = p_filesz - (vaddr - p_vaddr);
            return off;
        }
    }
    return 0;
}

/* 通过用户页表把虚拟地址翻译成内核可写的指针；失败返回 0 */
/* 2026-12-14 恢复：HEPU_TRACE_LINUX_SYSCALL 诊断构建用到（v0.55.1 清理时
 * 误删了实现，普通构建因 #ifdef 不编诊断函数所以一直没暴露）。 */
static void *hepu_user_ptr(uint64_t pml4_phys, uint64_t vaddr)
{
    if (vaddr < 0x40000000ULL || vaddr >= 0x80000000ULL) return 0;
    uint64_t *l4 = (uint64_t *)vmm64_phys_to_virt(pml4_phys);
    uint64_t e4 = l4[(vaddr >> 39) & 0x1FF];
    if (!(e4 & 1) || !(e4 & 4)) return 0;
    uint64_t *l3 = (uint64_t *)vmm64_phys_to_virt(e4 & 0x000FFFFFFFFFF000ULL);
    uint64_t e3 = l3[(vaddr >> 30) & 0x1FF];
    if (!(e3 & 1) || !(e3 & 4)) return 0;
    if (e3 & 0x80) {
        uint64_t phys = e3 & 0x000FFFFFE00000ULL;
        return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0x1FFFFF);
    }
    uint64_t *l2 = (uint64_t *)vmm64_phys_to_virt(e3 & 0x000FFFFFFFFFF000ULL);
    uint64_t e2 = l2[(vaddr >> 21) & 0x1FF];
    if (!(e2 & 1) || !(e2 & 4)) return 0;
    if (e2 & 0x80) {
        uint64_t phys = e2 & 0x000FFFFFFFE00000ULL;
        return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0x1FFFFF);
    }
    uint64_t *l1 = (uint64_t *)vmm64_phys_to_virt(e2 & 0x000FFFFFFFFFF000ULL);
    uint64_t e1 = l1[(vaddr >> 12) & 0x1FF];
    if (!(e1 & 1) || !(e1 & 4)) return 0;
    uint64_t phys = e1 & 0x000FFFFFFFFFF000ULL;
    return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0xFFF);
}

/* V0.33.5: W^X 写保护版本 — 拒绝写到可执行页。
 * 内核写用户页时(GOT重定位等), 如果该页 NX=0(可执行), 拒绝写。 */
static void *hepu_user_write_ptr(uint64_t pml4_phys, uint64_t vaddr)
{
    if (vaddr < 0x40000000ULL || vaddr >= 0x80000000ULL) return 0;
    uint64_t *l4 = (uint64_t *)vmm64_phys_to_virt(pml4_phys);
    uint64_t e4 = l4[(vaddr >> 39) & 0x1FF];
    if (!(e4 & 1) || !(e4 & 4)) return 0;
    uint64_t *l3 = (uint64_t *)vmm64_phys_to_virt(e4 & 0x000FFFFFFFFFF000ULL);
    uint64_t e3 = l3[(vaddr >> 30) & 0x1FF];
    if (!(e3 & 1) || !(e3 & 4)) return 0;
    if (e3 & 0x80) {
        if (!(e3 & (1ULL << 63))) return 0; /* NX=0, 可执行页, 拒绝写 */
        uint64_t phys = e3 & 0x000FFFFFE00000ULL;
        return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0x1FFFFF);
    }
    uint64_t *l2 = (uint64_t *)vmm64_phys_to_virt(e3 & 0x000FFFFFFFFFF000ULL);
    uint64_t e2 = l2[(vaddr >> 21) & 0x1FF];
    if (!(e2 & 1) || !(e2 & 4)) return 0;
    if (e2 & 0x80) {
        if (!(e2 & (1ULL << 63))) return 0;
        uint64_t phys = e2 & 0x000FFFFFFFE00000ULL;
        return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0x1FFFFF);
    }
    uint64_t *l1 = (uint64_t *)vmm64_phys_to_virt(e2 & 0x000FFFFFFFFFF000ULL);
    uint64_t e1 = l1[(vaddr >> 12) & 0x1FF];
    if (!(e1 & 1) || !(e1 & 4)) return 0;
    if (!(e1 & (1ULL << 63))) return 0; /* NX=0, 可执行页, 拒绝写 */
    uint64_t phys = e1 & 0x000FFFFFFFFFF000ULL;
    return (uint8_t *)vmm64_phys_to_virt(phys) + (vaddr & 0xFFF);
}

/* 对已建好页表的 Linux 兼容进程执行 IRELATIVE 重定位，返回处理条数 */
static int hepu_apply_irelative(user_process_t *proc, const uint8_t *elf, uint64_t elf_size, uint64_t load_bias)
{
    if (!proc || !elf || !proc->page_table || elf_size < 64) return 0;
    if (elf[0] != 0x7F || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') return 0;

    uint64_t e_phoff = *(uint64_t *)(elf + 0x20);
    uint16_t e_phnum = *(uint16_t *)(elf + 0x38);
    uint16_t e_phentsize = *(uint16_t *)(elf + 0x36);
    /* 边界检查：程序头表必须整体落在文件内（避免 e_phoff/e_phnum 溢出越界读） */
    if (e_phentsize < 56 || e_phoff > elf_size ||
        (uint64_t)e_phnum > (elf_size - e_phoff) / e_phentsize) return 0;

    /* 找 PT_DYNAMIC */
    uint64_t dyn_fileoff = 0, dyn_size = 0;
    for (int i = 0; i < e_phnum; i++) {
        const uint8_t *ph = elf + e_phoff + (uint64_t)i * e_phentsize;
        if (*(uint32_t *)(ph + 0) != 2 /* PT_DYNAMIC */) continue;
        dyn_fileoff = *(uint64_t *)(ph + 8);
        dyn_size = *(uint64_t *)(ph + 32);
        break;
    }
    if (!dyn_fileoff || dyn_size < 16) return 0;
    /* 边界检查：动态段必须整体落在文件内 */
    if (dyn_fileoff > elf_size || dyn_size > elf_size - dyn_fileoff) return 0;

    /* 扫 DT_ 找 DT_JMPREL / DT_PLTRELSZ */
    uint64_t jmprel_vaddr = 0, pltrelsz = 0;
    uint64_t rela_vaddr = 0, relasz = 0;
    for (uint64_t off = 0; off + 16 <= dyn_size; off += 16) {
        int64_t d_tag = *(int64_t *)(elf + dyn_fileoff + off);
        uint64_t d_val = *(uint64_t *)(elf + dyn_fileoff + off + 8);
        if (d_tag == 0 /* DT_NULL */) break;
        if (d_tag == 23 /* DT_JMPREL */) jmprel_vaddr = d_val;
        else if (d_tag == 2 /* DT_PLTRELSZ */) pltrelsz = d_val;
        else if (d_tag == 7 /* DT_RELA */) rela_vaddr = d_val;
        else if (d_tag == 8 /* DT_RELASZ */) relasz = d_val;
    }
#ifdef HEPU_TRACE_LINUX_SYSCALL
    vga_puts("[IREL] dyn_off="); vga_put_hex(dyn_fileoff);
    vga_puts(" dyn_size="); vga_put_hex(dyn_size);
    vga_puts(" jmprel="); vga_put_hex(jmprel_vaddr);
    vga_puts(" pltrelsz="); vga_put_hex(pltrelsz);
    vga_puts("\n");
#endif
    /* .rela.dyn 里的 IRELATIVE 也要处理（ifunc 解析器常在这里）。
     * 注意：static-PIE 的链接器**不一定**在动态段里留 DT_RELA，
     * 所以除了 DT_RELA 还要直接看 section header 里的 .rela.dyn / .rela.plt。 */
    uint64_t rela2_size = 0, rela2_off = 0;
    if (rela_vaddr && relasz) {
        rela2_off = hepu_elf_vaddr_to_fileoff(elf, elf_size, rela_vaddr, &rela2_size);
        if (relasz > rela2_size) relasz = rela2_size;
    }
    uint64_t rela_size = 0;
    uint64_t rela_off = 0;
    if (jmprel_vaddr && pltrelsz) {
        rela_off = hepu_elf_vaddr_to_fileoff(elf, elf_size, jmprel_vaddr, &rela_size);
        if (pltrelsz > rela_size) pltrelsz = rela_size;
    }
    /* 收集所有 SHT_RELA 段：IRELATIVE 可能落在 .rela.dyn / .rela.plt /
     * .rela.iplt（glibc static-PIE 的 ifunc 解析器就在 .rela.iplt 里）。
     * 动态段未必留 DT_RELA，所以 section header 才是可靠的来源。 */
    uint64_t tab_off[8], tab_size[8];
    int ntab = 0;
    {
        uint64_t e_shoff = *(uint64_t *)(elf + 0x28);
        uint16_t e_shnum = *(uint16_t *)(elf + 0x3C);
        uint16_t e_shentsize = *(uint16_t *)(elf + 0x3A);
        /* 边界检查：节头表必须整体落在文件内，每项至少 64 字节 */
        if (e_shoff && e_shnum && e_shentsize >= 64 &&
            e_shoff <= elf_size &&
            (uint64_t)e_shnum <= (elf_size - e_shoff) / e_shentsize) {
            for (int i = 0; i < e_shnum && ntab < 8; i++) {
                const uint8_t *sh = elf + e_shoff + (uint64_t)i * e_shentsize;
                if (*(uint32_t *)(sh + 4) != 4 /* SHT_RELA */) continue;
                uint64_t off = *(uint64_t *)(sh + 0x18);
                uint64_t sz  = *(uint64_t *)(sh + 0x20);
                /* 边界检查：重定位表必须整体落在文件内 */
                if (off > elf_size || sz > elf_size - off) continue;
                tab_off[ntab] = off;
                tab_size[ntab] = sz;
                ntab++;
            }
        }
    }
    /* DT_JMPREL 指向的表也要在列表里（有些产物没有对应 section 名字）。
     * V0.33 修复：必须去重 —— 绝大多数产物的 .rela.plt 同时出现在
     * section header 列表和 DT_JMPREL 里，不去重就会把同一批
     * IRELATIVE 应用两遍（resolver 被调两次，浪费且行为不确定）。 */
    if (rela_off && ntab < 8) {
        int dup = 0;
        for (int i = 0; i < ntab; i++) {
            if (tab_off[i] == rela_off) { dup = 1; break; }
        }
        if (!dup) {
            tab_off[ntab] = rela_off;
            tab_size[ntab] = pltrelsz;
            ntab++;
        }
    }
    /* V0.55.1 修复: DT_RELA 指向的 .rela.dyn 此前只算偏移(rela2_off)却从未加入
     * 上表, 若 IRELATIVE 只出现在 DT_RELA 而不在 section header 列表里, 这些
     * ifunc 解析器会被完全跳过。此处按与上面相同的去重规则补入。 */
    if (rela2_off && relasz && ntab < 8) {
        int dup2 = 0;
        for (int i = 0; i < ntab; i++) {
            if (tab_off[i] == rela2_off) { dup2 = 1; break; }
        }
        if (!dup2) { tab_off[ntab] = rela2_off; tab_size[ntab] = relasz; ntab++; }
    }
    if (ntab == 0) return 0;

#ifdef HEPU_TRACE_LINUX_SYSCALL
    vga_puts("[IREL] rela_off="); vga_put_hex(rela_off);
    vga_puts(" rela_size="); vga_put_hex(rela_size);
    vga_puts(" rela2_off="); vga_put_hex(rela2_off);
    vga_puts(" relasz="); vga_put_hex(relasz);
    vga_puts("\n");
#endif
    if (!rela_off && !ntab) return 0;

    /* 切到该进程的用户页表, 写GOT槽位 */
    uint64_t saved_cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(saved_cr3));
    __asm__ volatile("mov %0, %%cr3" : : "r"(proc->page_table) : "memory");
    int ac_prev = hepu_user_access_enter();

    /* V0.33.2 安全修复: 不再在 ring0 调用用户态 resolver (SMEP/SMAP绕过)。
     * 直接把 r_addend+load_bias 写进 GOT。
     * 代价: ifunc 的 CPU 特性检测不执行 (memcmp/strcmp 用通用版本, 慢)。
     * 正确长期方案: glibc 静态PIE自己 _dl_relocate_static_pie, 内核不管。 */
    int applied = 0;
    for (int which = 0; which < ntab; which++) {
    uint64_t tbl_off  = tab_off[which];
    uint64_t tbl_size = tab_size[which];
    for (uint64_t off = 0; off + 24 <= tbl_size; off += 24) {
        const uint8_t *rela = elf + tbl_off + off;
        uint64_t r_offset = *(uint64_t *)(rela);
        uint64_t r_info = *(uint64_t *)(rela + 8);
        int64_t r_addend = *(int64_t *)(rela + 16);
        uint32_t type = (uint32_t)(r_info & 0xFFFFFFFF);
        if (type != HEPU_R_X86_64_IRELATIVE) continue;

        /* 直接写 resolver 地址到 GOT (不调用它) */
        uint64_t resolved = (uint64_t)r_addend + load_bias;
        void *slot = hepu_user_write_ptr(proc->page_table, r_offset + load_bias);
        if (slot) {
            *(uint64_t *)slot = resolved;
            applied++;
        }
    }
    }

    hepu_user_access_exit(ac_prev);
    __asm__ volatile("mov %0, %%cr3" : : "r"(saved_cr3) : "memory");
    return applied;
}

int user_process_create_elf(const char *name, void *code_data, uint64_t code_size,
                            uint64_t code_vaddr, uint64_t image_origin, uint64_t entry_vaddr,
                            void *raw_elf, uint64_t raw_elf_size,
                            int env_type, uint64_t at_entry_va, uint64_t interp_base,
                            int argc, const char *const argv[],
                            int envc, const char *const envp[])
{
    if (!user_proc_initialized) return -1;

    uint64_t pt_flags = spinlock_lock_irqsave(&g_proc_table_lock);
    g_pt_lock_holder = current_user_proc;
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (!user_procs[i].active) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        g_pt_lock_holder = -1;
        spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
        vga_puts("[USER64] No free process slot\n");
        return -1;
    }
    user_process_t *proc = &user_procs[idx];
    proc->pid = idx + 100;
    proc->active = 1;      /* SB-10: 占槽与 pid 在锁内完成 */
    g_pt_lock_holder = -1;
    spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
    user_process_signal_reset(idx);   /* P0-4b: exec 不继承旧 handler */
    user_process_cred_init_slot(idx);   /* SEC-04: exec 继承调用者凭据，不重置为 root */
    proc->kill_requested = 0;
    proc->env_type = env_type;   /* V0.33: 进程级 ABI 标记 */
    proc->domain_id = domain64_env_to_id(env_type);
    user_process_mem_init(idx);  /* P1: 按域（原生/兼容）初始化内存配额 */
    proc->brk_cur = 0;           /* V0.33: 每进程独立的堆 break（槽位复用时要清） */
    proc->tls_reserved = 0;      /* V0.33: TLS 预留区标记同理（槽位复用会沿用旧值） */
    proc->rip = entry_vaddr;  /* 用户空间入口点 */
    proc->rsp = USER_INIT_RSP;
    proc->rflags = 0x202;  /* IF=1 */
    /* V0.57.4: 登记主线程，让用户态时钟中断有切换单元 */
    { extern int uthread_bind_main_ctx(int, int, uint64_t, uint64_t, uint64_t);
      uthread_bind_main_ctx(idx, proc->pid, entry_vaddr, USER_INIT_RSP, 0x202); }

    /* 创建带代码段的用户页表 */
    proc->page_table = create_user_page_table_with_code(code_data, code_size, code_vaddr,
                                                        image_origin, raw_elf, raw_elf_size);
    g_proc_isolated[idx] = proc->page_table ? (uint8_t)g_last_isolated : 0;
    if (!proc->page_table) {
        vga_puts("[USER64] Failed to create user page table with code\n");
        proc->active = 0;
        return -1;
    }

    /* V0.33: Linux ABI 兼容进程要带一套完整的初始栈（argc/argv/envp/auxv）。
     * Hepu 原生进程不用这套约定（ulib 体系不需要），栈保持空栈 —— 
     * 按 ABI 类型区分，不给所有进程都塞一套隐式语义。 */
    /* M1-06: i386 进程用 32 位 SysV 初始栈（argc/argv/envp/auxv 全是 4 字节槽）。
     * 32 位 glibc 的 ld.so 必须从这里拿 AT_PHDR/AT_BASE/AT_ENTRY。 */
    if (env_type == ENV_LINUX32) {
        
extern uint64_t hepu_build_initial_stack32(const uint64_t *stack_phys, const char *path,
                                                   uint64_t entry_va, uint64_t phdr_va,
                                                   uint32_t phnum, uint32_t phent,
                                                   uint64_t user_pml4,
                                                   uint64_t at_entry_va, uint64_t interp_base,
                                                   int argc, const char *const argv[],
                                                   int envc, const char *const envp[]);
        uint64_t phdr_va = 0;
        uint32_t phnum = 0, phent = 0;
        if (raw_elf && raw_elf != code_data) {
            uint8_t *eh = (uint8_t *)raw_elf;
            if (eh[0] == 0x7F && eh[1] == 'E' && eh[2] == 'L' && eh[3] == 'F' && eh[4] == 1) {
                uint32_t e_phoff = *(uint32_t *)(eh + 0x1C);
                phnum = *(uint16_t *)(eh + 0x2C);
                phent = *(uint16_t *)(eh + 0x2A);
                { extern uint64_t g_elf_last_code_start;
                    /* 不能用 g_elf_last_code_start：加载解释器时会把它改成
                     * 0x60000000（ld.so 的基址），主程序 phdr 就跑到 ld.so 里去了
                     * （实测 phdr_va=0x60000040）。主程序的 code_vaddr 由参数给出。 */
                    uint64_t ehdr_vaddr = hepu_ehdr_vaddr_from_ehdr((const uint8_t *)raw_elf);
                    phdr_va = code_vaddr - image_origin + ehdr_vaddr + e_phoff; }
            }
        }
        uint64_t rsp32 = hepu_build_initial_stack32(g_user_stack_phys, name,
                                                    entry_vaddr, phdr_va, phnum, phent,
                                                    proc->page_table,
                                                    at_entry_va ? at_entry_va : entry_vaddr,
                                                    interp_base, argc, argv, envc, envp);
        if (!rsp32) {
            vga_puts("[USER64] Failed to build 32-bit initial stack\n");
            proc->active = 0;
            return -1;
        }
        proc->rsp = rsp32;
    } else if (env_type == ENV_LINUX_COMPAT) {
        extern uint64_t hepu_build_initial_stack(const uint64_t *stack_phys, const char *path,
                                                 uint64_t entry_va, uint64_t phdr_va,
                                                 uint32_t phnum, uint32_t phent,
                                                 uint64_t user_pml4,
                                                 uint64_t at_entry_va, uint64_t interp_base,
                                                 int argc, const char *const argv[],
                                                 int envc, const char *const envp[]);
        uint64_t phdr_va = 0;
        uint32_t phnum = 0, phent = 0;
        if (raw_elf && raw_elf != code_data) {
            /* 程序头表在 ELF 映像里的虚拟地址 = 映射基址 + e_phoff
             * （映像原点 code_start 已包含在 g_elf_last_code_start 里） */
            uint8_t *eh = (uint8_t *)raw_elf;
            if (eh[0] == 0x7F && eh[1] == 'E' && eh[2] == 'L' && eh[3] == 'F') {
                uint64_t e_phoff = *(uint64_t *)(eh + 0x20);
                phnum = *(uint16_t *)(eh + 0x38);
                phent = *(uint16_t *)(eh + 0x36);
                { uint64_t ehdr_vaddr = hepu_ehdr_vaddr_from_ehdr((const uint8_t *)raw_elf);
                    phdr_va = code_vaddr - image_origin + ehdr_vaddr + e_phoff; }
            }
        }
        { extern int copy_from_user(void *, const void *, unsigned long);
          uint64_t ph0 = 0, ph1 = 0;
          int ok = copy_from_user(&ph0, (const void *)phdr_va, 8) ? 0 : 1;
          copy_from_user(&ph1, (const void *)(phdr_va + 8), 8);
          vga_puts("[EXECDBG] phdr_va="); vga_put_hex(phdr_va);
          vga_puts(" ok="); vga_put_hex((uint64_t)ok);
          vga_puts(" ph0="); vga_put_hex(ph0);
          vga_puts(" ph1="); vga_put_hex(ph1);
          vga_puts(" interp="); vga_put_hex(interp_base);
          vga_puts(" ent="); vga_put_hex(at_entry_va);
          vga_puts(" phnum="); vga_put_hex(phnum);
          vga_puts(" phent="); vga_put_hex(phent);
          vga_puts(" rawm="); vga_put_hex(raw_elf?((uint8_t*)raw_elf)[0]:0);
          vga_puts("\n"); }
        uint64_t rsp = hepu_build_initial_stack(g_user_stack_phys, name,
                                                entry_vaddr, phdr_va, phnum, phent,
                                                proc->page_table,
                                                at_entry_va ? at_entry_va : entry_vaddr,
                                                interp_base, argc, argv, envc, envp);
        if (!rsp) {
            vga_puts("[USER64] Failed to build initial stack\n");
            proc->active = 0;
            return -1;
        }
        proc->rsp = rsp;

        /* V0.33: TLS 预留区 —— glibc 的 static-PIE 在 __libc_setup_tls 里
         * 自己去 brk(0) 拿程序断点，把 TLS 块放在断点下方约 2.6MB 处，
         * 然后直接把 TLS 初始化镜像 memcpy 进去。Linux 上这段内存是内核
         * 通过 PT_TLS 预留的；Hepu 没有这个机制 → glibc 往没人映射的地址
         * 写 → #PF（CR2 落在堆起点下方）。
         *
         * S1 内存模型优化：这段 8MB 预留区和初始 brk 页以前在进程创建时
         * 逐页分配清零物理帧 —— 每个 ELF64 compat 进程白吃 8MB 物理内存。
         * 现在只登记匿名 VMA（RW/NX），glibc 真正写 TLS/堆时在 #PF 里按需
         * 分配零页；语义（可读写、零初始化）不变。 */
        {
            extern int mm64_vma_add_range_slot(int slot, uint64_t start,
                                               uint64_t end, uint32_t prot);
            #define HEPU_TLS_RESERVE_LO 0x67810000ULL
            #define HEPU_TLS_RESERVE_HI 0x68010000ULL
            #define HEPU_BRK_INIT_PAGE  0x68010000ULL
            if (mm64_vma_add_range_slot(idx, HEPU_TLS_RESERVE_LO,
                                        HEPU_TLS_RESERVE_HI, 3) != 0 ||
                mm64_vma_add_range_slot(idx, HEPU_BRK_INIT_PAGE,
                                        HEPU_BRK_INIT_PAGE + 0x1000ULL, 3) != 0 ||
                mm64_vma_add_range_slot(idx, USER_STACK_TOP - HEPU_USER_STACK_PAGES * 4096ULL,
                                        USER_STACK_TOP, 3) != 0) {
                vga_puts("[USER64] Failed to register TLS/brk lazy VMA\n");
                proc->active = 0;
                return -1;
            }
            proc->tls_reserved = 1;
        }

        /* V0.33: IRELATIVE 重定位 —— static-PIE 的 glibc 自己不做这个，
         * 必须由内核在装载时调用 resolver 并写回 GOT，
         * 否则 GOT 里留着桩地址，glibc 启动会踩空指针。 */
        if (raw_elf && !elf64_has_interp(raw_elf, raw_elf_size)) {
            /* 仅 static-PIE：内核代跑 IRELATIVE。
             * 动态 ELF（PT_INTERP）的 IRELATIVE 必须由 ld.so 在符号表/重定位
             * 全部就绪之后处理 —— 内核提前跑 resolver 会在未重定位的 GOT 上跑飞。 */
            /* 装载偏置 = 实际映射基址 - 映像原点(最低 PT_LOAD 的 p_vaddr) */
            uint64_t code_start = 0;
            int have_start = 0;
            {
                uint8_t *eh = (uint8_t *)raw_elf;
                uint64_t e_phoff = *(uint64_t *)(eh + 0x20);
                uint16_t e_phnum = *(uint16_t *)(eh + 0x38);
                uint16_t e_phesz = *(uint16_t *)(eh + 0x36);
                for (int i = 0; i < e_phnum; i++) {
                    uint8_t *ph = eh + e_phoff + (uint64_t)i * e_phesz;
                    if (*(uint32_t *)(ph + 0) != 1) continue;
                    uint64_t pva = *(uint64_t *)(ph + 16);
                    /* V0.33 修复：原来用 `code_start == 0` 当「还没找到」哨兵，
                     * 而 static-PIE 的最低 PT_LOAD 恰好 p_vaddr == 0 ——
                     * 于是哨兵和合法值撞车，code_start 被改成**第二个**段的
                     * p_vaddr（0x9000），load_bias 少算 0x9000，
                     * 所有 IRELATIVE resolver 都被加到错的地址上。 */
                    if (!have_start || pva < code_start) { code_start = pva; have_start = 1; }
                }
            }
            uint64_t load_bias = code_vaddr - code_start;
#ifdef HEPU_TRACE_LINUX_SYSCALL
            vga_puts("[IREL0] code_vaddr="); vga_put_hex(code_vaddr);
            vga_puts(" code_start="); vga_put_hex(code_start);
            vga_puts(" load_bias="); vga_put_hex(load_bias);
            vga_puts("\n");
#endif
            int n = hepu_apply_irelative(proc, (const uint8_t *)raw_elf, raw_elf_size, load_bias);
            if (n > 0) {
                vga_puts("[USER64] IRELATIVE applied: ");
                char nb[8]; int k = 0, m = n;
                do { nb[k++] = (char)('0' + m % 10); } while ((m /= 10) > 0);
                for (int q = k - 1; q >= 0; q--) vga_putchar(nb[q]);
                vga_puts("\n");
            }
        }

        vga_puts("[USER64] initial stack: rsp=");
        vga_put_hex(rsp);
        vga_puts(" argc/argv/envp/auxv ready\n");
    }

    /* 分配内核栈（16KB） */
    proc->kernel_stack = (uint8_t *)pmm64_alloc_page();
    if (!proc->kernel_stack) {
        user_free_aspace(idx);
        proc->active = 0;
        return -1;
    }
    proc->kernel_rsp = (uint64_t)proc->kernel_stack + 4096;

    /* 复制名称 */
    if (name) {
        int i = 0;
        while (name[i] && i < 31) {
            proc->name[i] = name[i];
            i++;
        }
        proc->name[i] = 0;
    }
    /* /proc/self/exe 与 /proc/self/cmdline：steamcmd 启动要读回自己的
     * 可执行路径来定位 steam 根目录；cmdline 也用于错误报告进程识别。 */
    proc->exe_path[0] = 0;
    if (name) {
        int i = 0;
        while (name[i] && i < (int)sizeof(proc->exe_path) - 1) {
            proc->exe_path[i] = name[i];
            i++;
        }
        proc->exe_path[i] = 0;
    }
    proc->cmdline_len = 0;
    if (argc > 0 && argv) {
        for (int a = 0; a < argc && proc->cmdline_len < (int)sizeof(proc->cmdline) - 1; a++) {
            const char *q = argv[a] ? argv[a] : "";
            while (*q && proc->cmdline_len < (int)sizeof(proc->cmdline) - 1)
                proc->cmdline[proc->cmdline_len++] = *q++;
            proc->cmdline[proc->cmdline_len++] = 0;
        }
    } else if (name) {
        int i = 0;
        while (name[i] && proc->cmdline_len < (int)sizeof(proc->cmdline) - 1)
            proc->cmdline[proc->cmdline_len++] = name[i++];
        proc->cmdline[proc->cmdline_len++] = 0;
    }
    proc->nofile_cur = 2048;
    proc->nofile_max = 2048;
    proc->nofile_set = 1;

    if (!uproc_exec_log_quiet()) {
        vga_puts("[USER64] Created ELF user process ");
        vga_puts(proc->name);
        vga_puts(" (PID=");
        char pidstr[8];
        int n = proc->pid, i = 0;
        char tmp[8];
        do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
        int j = 0;
        while (i > 0) pidstr[j++] = tmp[--i];
        pidstr[j] = 0;
        vga_puts(pidstr);
        vga_puts(", entry=");
        char hex[] = "0123456789ABCDEF";
        char hbuf[19];
        uint64_t addr = entry_vaddr;
        hbuf[0]='0'; hbuf[1]='x';
        for (int i = 0; i < 16; i++) { hbuf[17-i] = hex[addr & 0xF]; addr >>= 4; }
        hbuf[18] = 0;
        vga_puts(hbuf);
        vga_puts(")\n");
    }

    /* V0.33: 旧的「按文件名含 gli 就走专用 auxv/IRELATIVE 路径」已删除。
     *
     * 旧实现的问题：
     *   - AT_PHDR 硬编码 0x40000040、IRELATIVE 表硬编码文件偏移 0x2e8、条数硬编码 24；
     *   - 只对名字含 "gli" 的程序生效，其余 Linux ELF 拿不到正确的初始栈；
     *   - 与通用路径重复装载，两条路都写一遍栈/重定位。
     * 现在统一由上面的 ENV_LINUX_COMPAT 分支处理：
     *   hepu_build_initial_stack() 按 ELF 实际 phdr 计算 AT_PHDR/AT_PHENT/AT_PHNUM，
     *   hepu_apply_irelative() 扫描全部 SHT_RELA 段并加装载偏置。
     * 「原生 ABI 优先、兼容层是附加层」—— 兼容语义由 env_type 决定，不由文件名决定。
     */

    user_process_reap_deferred_aspace();
    return proc->pid;
}

/* V0.20.78: 动态链接 — 把额外内存映射到已创建进程的地址空间 */
int user_process_map_extra(int pid, void *data, uint64_t size, uint64_t vaddr)
{
    (void)size; (void)vaddr;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) {
            uint64_t pml4 = user_procs[i].page_table;
            if (!pml4) return -1;
            extern uint64_t vmm64_phys_to_virt(uint64_t phys);
            /* V0.20.78: 正确解析ELF PT_LOAD段, 按p_vaddr映射 */
            uint8_t *elf = (uint8_t *)data;
            uint64_t e_phoff = *(uint64_t*)(elf + 0x20);
            uint16_t e_phnum = *(uint16_t*)(elf + 0x38);
            uint16_t e_phentsize = *(uint16_t*)(elf + 0x36);
            for (int si = 0; si < e_phnum; si++) {
                uint8_t *ph = elf + e_phoff + si * e_phentsize;
                uint32_t p_type = *(uint32_t*)(ph + 0);
                if (p_type != 1) continue;  /* PT_LOAD */
                uint64_t p_offset = *(uint64_t*)(ph + 0x08);
                uint64_t p_vaddr = *(uint64_t*)(ph + 0x10);
                uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
                uint32_t p_flags = *(uint32_t*)(ph + 0x04);
                if (p_filesz == 0) continue;
                if (p_vaddr < 0x40000000ULL) continue;  /* 跳过低位ELF头段 */
                uint8_t seg_prot = 0;
                if (p_flags & 4) seg_prot |= ELF_PROT_READ;
                if (p_flags & 2) seg_prot |= ELF_PROT_WRITE;
                if (p_flags & 1) seg_prot |= ELF_PROT_EXEC;
                if (!seg_prot) seg_prot = ELF_PROT_READ;
                uint64_t seg_pte_flags = prot_to_pte_flags(seg_prot);
                uint64_t start_page = p_vaddr & ~0xFFFULL;
                uint64_t end_page = (p_vaddr + p_filesz + 0xFFF) & ~0xFFFULL;
                for (uint64_t pg = start_page; pg < end_page; pg += 4096) {
                    uint64_t phys = pmm64_alloc_page();
                    if (!phys) return -1;
                    uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
                    /* zero page first */
                    memset(dst, 0, 4096);
                    /* copy file bytes for this page */
                    /* V0.55.1: 旧代码用 uint64 做 "<0" 判断(恒假), copy_lo 从未生效;
                     * 页内偏移实际由下面的 copy_start/copy_end 正确裁剪, 故删除。 */
                    uint64_t seg_start = p_vaddr;
                    uint64_t seg_end = p_vaddr + p_filesz;
                    uint64_t copy_start = (pg > seg_start) ? pg : seg_start;
                    uint64_t copy_end = (pg + 4096 < seg_end) ? pg + 4096 : seg_end;
                    if (copy_start < copy_end) {
                        uint64_t off_in_file = p_offset + (copy_start - p_vaddr);
                        uint64_t off_in_page = copy_start - pg;
                        uint64_t n = copy_end - copy_start;
                        memcpy(dst + off_in_page, elf + off_in_file, n);
                    }
                    upc_map_page_checked(pml4, pg, phys, seg_pte_flags);
                }
            }
            return 0;
        }
    }
    return -1;
}

/* V0.20.78: 动态链接 — 写用户内存 (GOT重定位用) */
int user_process_write_mem(int pid, uint64_t vaddr, const void *data, uint64_t len)
{
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) {
            uint64_t pml4 = user_procs[i].page_table;
            if (!pml4) return -1;
            /* 临时切到该进程页表, 直接写 */
            uint64_t saved_cr3;
            __asm__ volatile("mov %%cr3, %0" : "=r"(saved_cr3));
            __asm__ volatile("mov %0, %%cr3" : : "r"(pml4) : "memory");
            /* 允许内核访问用户页（仅当 CR4.SMAP 置位时才发 STAC，否则会 #UD） */
            int ac_prev = hepu_user_access_enter();
            for (uint64_t j = 0; j < len; j++) {
                ((volatile uint8_t*)vaddr)[j] = ((const uint8_t*)data)[j];
            }
            hepu_user_access_exit(ac_prev);
            __asm__ volatile("mov %0, %%cr3" : : "r"(saved_cr3) : "memory");
            return 0;
        }
    }
    return -1;
}

/* ==========================================================================
 * P1: 域内存水位与 OOM 限流
 *
 * 域分类（当前实现）：
 *   交互域 = ENV_NATIVE（原生程序）；兼容/代理域 = ENV_LINUX_COMPAT。
 * 策略：
 *   1. 每个域有独立配额，超配额直接拒绝分配；
 *   2. 物理内存低于紧急水位时，只对兼容/代理域限流，原生交互域不受阻断；
 *   3. 限流前先回收块缓存（可回收页），回收后仍不足才拒绝；不杀进程。
 * ========================================================================== */
#define MEM_MIN_NATIVE_PAGES    (32UL * 1024 * 1024 / 4096)
#define MEM_MIN_COMPAT_PAGES    (16UL * 1024 * 1024 / 4096)
#define MEM_CRITICAL_FREE_PAGES (32UL * 1024 * 1024 / 4096)

extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
extern void mem_pressure_reclaim_cache(void);

static int mem_domain_is_interactive(const user_process_t *proc)
{
    return proc->env_type == ENV_NATIVE;
}

/* 进程创建/槽位复用时初始化配额。配额按物理内存总量比例给出，并设下限。 */
static void user_process_mem_init(int slot)
{
    if (slot < 0 || slot >= MAX_USER_PROCS) return;
    uint64_t total = 0, used = 0, freeb = 0;
    pmm64_get_stats(&total, &used, &freeb);
    uint64_t total_pages = total / 4096;
    uint64_t limit;
    if (user_procs[slot].env_type == ENV_LINUX_COMPAT) {
        limit = total_pages / 4;
        if (limit < MEM_MIN_COMPAT_PAGES) limit = MEM_MIN_COMPAT_PAGES;
    } else {
        limit = total_pages / 2;
        if (limit < MEM_MIN_NATIVE_PAGES) limit = MEM_MIN_NATIVE_PAGES;
    }
    user_procs[slot].mem_pages = 0;
    user_procs[slot].mem_limit_pages = limit;
    user_procs[slot].mmap_heap = 0x64000000ULL;
    user_procs[slot].mmap_heap_hi = 0x70000000ULL;
    user_procs[slot].mmap_heap_nat = 0x40000000ULL;
    user_procs[slot].mmap_hole_count = 0;
    /* S1: 复用槽位前清掉上一进程的匿名 VMA 账本。 */
    { extern void mm64_vma_clear_slot(int); mm64_vma_clear_slot(slot); }
}

/* M2-08: mmap 游标按进程隔离。旧实现是 fs_mm_sys.c 里的文件级 static，
 * 多个进程共享同一条单调推进的游标：Xorg/glxprobe/xkbcomp 的库映射互相
 * 挤占，fork 子进程还继承父进程的地图，最终把 256MB 高位补充 arena 耗尽，
 * exec 加载 libc/libXdmcp 时 mmap 失败（x172）。 */
uint64_t user_process_mmap_heap(int hi)
{
    int slot = user_process_current_slot();
    if (slot < 0 || slot >= MAX_USER_PROCS || !user_procs[slot].active)
        return hi == 0 ? 0x64000000ULL : (hi == 1 ? 0x70000000ULL : 0);
    if (hi == 2) {
        if (user_procs[slot].env_type != ENV_LINUX32) return 0;
        return user_procs[slot].mmap_heap_nat;
    }
    return hi ? user_procs[slot].mmap_heap_hi : user_procs[slot].mmap_heap;
}

void user_process_set_mmap_heap(int hi, uint64_t v)
{
    int slot = user_process_current_slot();
    if (slot < 0 || slot >= MAX_USER_PROCS || !user_procs[slot].active) return;
    if (hi == 2) {
        if (user_procs[slot].env_type == ENV_LINUX32) user_procs[slot].mmap_heap_nat = v;
        return;
    }
    if (hi) user_procs[slot].mmap_heap_hi = v;
    else user_procs[slot].mmap_heap = v;
}

/* M5-00: 从 munmap 留下的空洞里首适配取 bytes；低区优先，再高区。
 * 空洞一定在对应游标之下，复用不会与后续单调推进相撞。 */
uint64_t user_process_mmap_hole_take(uint64_t bytes, int *is_hi)
{
    int slot = user_process_current_slot();
    if (slot < 0 || slot >= MAX_USER_PROCS || !user_procs[slot].active || !bytes) return 0;
    user_process_t *p = &user_procs[slot];
    int allow_nat = (p->env_type == ENV_LINUX32);
    for (int pass = 0; pass < (allow_nat ? 3 : 2); pass++) {
        for (int i = 0; i < p->mmap_hole_count; i++) {
            uint64_t s = p->mmap_holes[i].start, e = p->mmap_holes[i].end;
            int arena = pass;
            if (pass == 0 && !(s >= 0x64000000ULL && e <= 0x67800000ULL)) continue;
            if (pass == 1 && !(s >= 0x70000000ULL && e <= 0x7FFF0000ULL)) continue;
            if (pass == 2 && !(s >= 0x40000000ULL && e <= 0x50000000ULL)) continue;
            if (e - s < bytes) continue;
            uint64_t va = s;
            if (bytes == e - s) {
                p->mmap_holes[i] = p->mmap_holes[p->mmap_hole_count - 1];
                p->mmap_hole_count--;
            } else {
                p->mmap_holes[i].start = s + bytes;
            }
            if (is_hi) *is_hi = arena;
            return va;
        }
    }
    return 0;
}

/* 显式地址映射落进空洞区时，把该区间从空洞表里切走，防止后续匿名
 * mmap 复用同一段 VA 覆盖活映射。 */
void user_process_mmap_hole_remove(uint64_t start, uint64_t end)
{
    int slot = user_process_current_slot();
    if (slot < 0 || slot >= MAX_USER_PROCS || !user_procs[slot].active) return;
    if (start >= end) return;
    user_process_t *p = &user_procs[slot];
    for (int i = 0; i < p->mmap_hole_count; i++) {
        uint64_t s = p->mmap_holes[i].start, e = p->mmap_holes[i].end;
        if (end <= s || start >= e) continue;
        if (start <= s && end >= e) {
            p->mmap_holes[i] = p->mmap_holes[p->mmap_hole_count - 1];
            p->mmap_hole_count--;
            i--;
        } else if (start <= s) {
            p->mmap_holes[i].start = end;
        } else if (end >= e) {
            p->mmap_holes[i].end = start;
        } else {
            /* 中间被占：前段留下，后段另开一项（表满则丢后段，只损失复用机会） */
            p->mmap_holes[i].end = start;
            if (p->mmap_hole_count < USER_MMAP_HOLES) {
                int n = p->mmap_hole_count++;
                p->mmap_holes[n].start = end;
                p->mmap_holes[n].end = e;
                i++;
            }
        }
    }
}

/* 把一段已 munmap 的匿名区间记入空洞表并合并相邻/重叠项。 */
void user_process_mmap_hole_add(uint64_t start, uint64_t end)
{
    int slot = user_process_current_slot();
    if (slot < 0 || slot >= MAX_USER_PROCS || !user_procs[slot].active) return;
    if (start >= end) return;
    user_process_t *p = &user_procs[slot];
    int in_lo = start >= 0x64000000ULL && end <= 0x67800000ULL;
    int in_hi = start >= 0x70000000ULL && end <= 0x7FFF0000ULL;
    int in_nat = p->env_type == ENV_LINUX32 &&
                 start >= 0x40000000ULL && end <= 0x50000000ULL;
    if (!in_lo && !in_hi && !in_nat) return;
    for (int i = 0; i < p->mmap_hole_count; i++) {
        uint64_t s = p->mmap_holes[i].start, e = p->mmap_holes[i].end;
        if (end < s || start > e) continue;   /* 不邻接也不重叠 */
        if (s < start) start = s;
        if (e > end) end = e;
        p->mmap_holes[i] = p->mmap_holes[p->mmap_hole_count - 1];
        p->mmap_hole_count--;
        i = -1;
    }
    if (p->mmap_hole_count < USER_MMAP_HOLES) {
        int n = p->mmap_hole_count++;
        p->mmap_holes[n].start = start;
        p->mmap_holes[n].end = end;
    } else {
        /* 表满：丢掉最小的一块为新区间腾位（此前直接丢弃新项，实测被丢的
         * 正是 mremap/munmap 归还的大块 VA，导致 312MB arena 耗尽）。 */
        int mi = -1; uint64_t msz = ~0ULL;
        for (int i = 0; i < p->mmap_hole_count; i++) {
            uint64_t sz = p->mmap_holes[i].end - p->mmap_holes[i].start;
            if (sz < msz) { msz = sz; mi = i; }
        }
        if (mi >= 0 && msz < end - start) {
            p->mmap_holes[mi].start = start;
            p->mmap_holes[mi].end = end;
        }
    }
}

/* 记入 pages 页；成功返回 0，超配额或系统水位不足返回 -1（不修改计数）。 */
static int user_process_mem_charge_slot(int slot, uint64_t pages)
{
    if (pages == 0) return 0;
    if (slot < 0 || slot >= MAX_USER_PROCS) return 0;   /* 内核上下文不配额 */
    user_process_t *proc = &user_procs[slot];
    if (!proc->active || !proc->mem_limit_pages) return 0;

    if (proc->mem_pages + pages > proc->mem_limit_pages) return -1;

    if (!mem_domain_is_interactive(proc)) {
        uint64_t total = 0, used = 0, freeb = 0;
        pmm64_get_stats(&total, &used, &freeb);
        if (freeb / 4096 < MEM_CRITICAL_FREE_PAGES) {
            mem_pressure_reclaim_cache();      /* 先回收可回收页 */
            pmm64_get_stats(&total, &used, &freeb);
            if (freeb / 4096 < MEM_CRITICAL_FREE_PAGES) return -1;
        }
    }
    proc->mem_pages += pages;
    return 0;
}

static void user_process_mem_uncharge_slot(int slot, uint64_t pages)
{
    if (pages == 0 || slot < 0 || slot >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[slot];
    if (pages > proc->mem_pages) proc->mem_pages = 0;
    else proc->mem_pages -= pages;
}

/* 当前进程记入/退还页数；无活动进程时视为内核上下文，直接放行。 */
int user_process_mem_charge(uint64_t pages)
{
    return user_process_mem_charge_slot(current_user_proc, pages);
}

/* S1: #PF 按需分页专用配额记账——只看本域上限，不在异常上下文里调用
 * ext2 缓存回写/内存压力回收（pmm64_alloc_page 自己会在无页时失败）。 */
int user_process_mem_charge_fault(uint64_t pages)
{
    if (pages == 0) return 0;
    int slot = current_user_proc;
    if (slot < 0 || slot >= MAX_USER_PROCS) return 0;
    user_process_t *proc = &user_procs[slot];
    if (!proc->active || !proc->mem_limit_pages) return 0;
    if (proc->mem_pages + pages > proc->mem_limit_pages) return -1;
    proc->mem_pages += pages;
    return 0;
}

void user_process_mem_uncharge(uint64_t pages)
{
    user_process_mem_uncharge_slot(current_user_proc, pages);
}

/* ==========================================================================
 * V0.20.79: 用户态模块加载器 (dlopen 雏形)
 * - 每个模块独立VA区间, 不复用旧地址
 * - 解析PT_DYNAMIC, 自动符号查找+重定位
 * - 支持unload
 * ========================================================================== */
#define HEPU_MAX_MODULES 8
typedef struct {
    int used;
    uint64_t base;       /* 用户空间基址 */
    uint64_t size;       /* 总大小(页对齐) */
    uint64_t refcount;
    char name[32];
    /* V0.20.80: 符号表信息 */
    uint64_t dynsym;    /* 模块内.dynsym偏移 */
    uint64_t dynstr;    /* 模块内.dynstr偏移 */
    uint64_t syment;
    uint64_t strsz;
    uint64_t link_base; /* 链接时基址 */
    uint8_t *kbuf;      /* 保留内核缓冲用于符号查找 */
} hepu_module_t;

/* V0.33 P1: 每进程一份模块表。
 * 模块的加载基址与保留缓冲都属于该进程的地址空间/资源，
 * 全局共享会导致 A 进程的符号泄漏给 B 进程、卸载后槽位无法回收。 */
static hepu_module_t g_module_slots[MAX_USER_PROCS][HEPU_MAX_MODULES];

/* ==========================================================================
 * V0.20.83: VA区间管理器 (独立模块)
 * 用户空间 [0x40000000, 0x80000000)
 * - 模块/库加载区间: [0x60000000, 0x70000000)
 * - 堆区间: 未来扩展
 * - 栈: 0x70000000 (固定)
 * ========================================================================== */
#define VA_REGION_MAX 16
typedef struct {
    uint64_t start;
    uint64_t end;
    int used;
} va_region_t;

/* V0.33: 用户窗口分区（契约，别随手改）
 *   [0x40000000,0x50000000)  原生程序区：Hepu 原生 ELF 按链接地址原样映射
 *   [0x50000000,0x60000000)  兼容程序区：Linux PIE 按加载偏置摆进来
 *   [0x60000000,0x70000000)  共享库区：DT_NEEDED 加载的 .so
 *   [0x70000000,...)         用户栈
 * 三个区间互不重叠，VA 区间管理器按区分配，互不串味。
 * 兼容区/库区边界常量见 uproc_loader64.h（loader 与本模块共用）。 */

/* V0.33 P1: 每进程一份 VA 区间表。
 * exec 在进程槽位创建之前就要为 PIE 预留基址，故另设 pending 表，
 * 进程创建成功后再移交到该进程的区间表。 */
static va_region_t g_va_regions[MAX_USER_PROCS][VA_REGION_MAX];
static va_region_t g_va_pending[VA_REGION_MAX];
#define VA_OWNER_PENDING (-1)

/* pid → 进程槽位；不存在返回 -1 */
static int user_proc_slot_by_pid(int pid)
{
    if (pid <= 0) return -1;
    uint64_t pt_flags = spinlock_lock_irqsave(&g_proc_table_lock);
    int found = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) { found = i; break; }
    }
    spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
    return found;
}

static va_region_t *va_table_for_owner(int owner)
{
    if (owner == VA_OWNER_PENDING) return g_va_pending;
    if (owner < 0 || owner >= MAX_USER_PROCS) return 0;
    return g_va_regions[owner];
}

/* 在 [pool_base, pool_end) 区间里分配 size 字节的 VA，返回起始地址 (0=失败)
 * owner: 进程槽位，或 VA_OWNER_PENDING（exec 创建进程前的临时预留） */
static uint64_t va_alloc_in(int owner, uint64_t pool_base, uint64_t pool_end, uint64_t size)
{
    va_region_t *regions = va_table_for_owner(owner);
    if (!regions || size == 0) return 0;
    size = (size + 0xFFFF) & ~0xFFFFULL;  /* 64K对齐 */
    if (size > pool_end - pool_base) return 0;

    for (uint64_t base = pool_base; base + size <= pool_end; base += 0x10000) {
        int conflict = 0;
        for (int i = 0; i < VA_REGION_MAX; i++) {
            if (!regions[i].used) continue;
            if (base < regions[i].end && base + size > regions[i].start) {
                conflict = 1; break;
            }
        }
        if (!conflict) {
            for (int i = 0; i < VA_REGION_MAX; i++) {
                if (!regions[i].used) {
                    regions[i].used = 1;
                    regions[i].start = base;
                    regions[i].end = base + size;
                    return base;
                }
            }
            return 0;  /* 表满 */
        }
    }
    return 0;
}

/* 分配 size 字节的共享库区 VA，返回起始地址 (0=失败) */
static uint64_t va_alloc(int owner, uint64_t size)
{
    return va_alloc_in(owner, VA_LIB_BASE, VA_LIB_END, size);
}

static void va_free(int owner, uint64_t base)
{
    va_region_t *regions = va_table_for_owner(owner);
    if (!regions) return;
    for (int i = 0; i < VA_REGION_MAX; i++) {
        if (regions[i].used && regions[i].start == base) {
            regions[i].used = 0;
            return;
        }
    }
}

/* 进程创建成功：把 exec 预留的 PIE 区间移交给该进程的区间表 */
static void user_va_adopt_pending(int pid)
{
    int slot = user_proc_slot_by_pid(pid);
    if (slot < 0) return;
    for (int p = 0; p < VA_REGION_MAX; p++) {
        if (!g_va_pending[p].used) continue;
        for (int i = 0; i < VA_REGION_MAX; i++) {
            if (!g_va_regions[slot][i].used) {
                g_va_regions[slot][i] = g_va_pending[p];
                g_va_pending[p].used = 0;
                break;
            }
        }
    }
}

/* ---- P3-6 §5-3: 暴露给 uproc_loader64.c 的 PENDING VA 账本薄壳 ----
 * loader 在创建进程槽位之前预留 PIE/解释器 VA，建槽成功后由本模块移交。 */
uint64_t uproc_va_alloc_pending(uint64_t pool_base, uint64_t pool_end, uint64_t size)
{
    return va_alloc_in(VA_OWNER_PENDING, pool_base, pool_end, size);
}

void uproc_va_free_pending(uint64_t base)
{
    va_free(VA_OWNER_PENDING, base);
}

void uproc_va_adopt_pending(int pid)
{
    user_va_adopt_pending(pid);
}

/* 槽位释放：清空该进程的 VA 区间与模块表，回收模块保留的内核缓冲。
 * 页表的物理页由 user_free_aspace 统一回收，这里只清账本。 */
static void user_va_release_slot(int slot)
{
    if (slot < 0 || slot >= MAX_USER_PROCS) return;
    for (int i = 0; i < VA_REGION_MAX; i++) g_va_regions[slot][i].used = 0;
    for (int m = 0; m < HEPU_MAX_MODULES; m++) {
        if (!g_module_slots[slot][m].used) continue;
        if (g_module_slots[slot][m].kbuf) kfree(g_module_slots[slot][m].kbuf);
        g_module_slots[slot][m].kbuf = 0;
        g_module_slots[slot][m].used = 0;
    }
}

/* 在用户进程页表映射一段内存（H3：按页权限位图映射，缺省只读 NX） */
static int module_map_pages(uint64_t pml4, uint64_t vaddr, const void *data,
                            uint64_t size, const uint8_t *page_prot)
{
    extern uint64_t vmm64_phys_to_virt(uint64_t phys);
    uint64_t pages = (size + 4095) / 4096;
    const uint8_t *src = (const uint8_t *)data;
    for (uint64_t pg = 0; pg < pages; pg++) {
        uint64_t phys = pmm64_alloc_page();
        if (!phys) return -1;
        uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
        memset(dst, 0, 4096);
        uint64_t copy_len = 4096;
        if (pg * 4096 + 4096 > size) copy_len = size - pg * 4096;
        memcpy(dst, src + pg * 4096, copy_len);
        uint8_t pp = page_prot ? page_prot[pg] : ELF_PROT_READ;
        if (!pp) pp = ELF_PROT_READ;
        upc_map_page_checked(pml4, vaddr + pg * 4096, phys, prot_to_pte_flags(pp));
    }
    return 0;
}

/* P1-7: 把一块已加载的镜像（解释器 ld.so）映射进指定进程的用户地址空间。
 * H3：按 ELF 段权限映射（RX/R/RW NX），不再整块 RWX。 */
int user_process_map_image(int pid, const void *data, uint64_t size, uint64_t vaddr,
                           const uint8_t *page_prot)
{
    if (!data || !size) return -1;
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) { idx = i; break; }
    }
    if (idx < 0) return -1;
    return module_map_pages(user_procs[idx].page_table, vaddr, data, size, page_prot);
}

/* 加载一个共享模块到用户进程, 返回基址 (0=失败) */
uint64_t hepu_module_load(int pid, const char *path)
{
    /* 找进程 */
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) { idx = i; break; }
    }
    if (idx < 0) return 0;
    /* 本进程的模块表视图（每进程独立，避免跨进程符号泄漏） */
    hepu_module_t *g_modules = g_module_slots[idx];
    uint64_t pml4 = user_procs[idx].page_table;

    /* 读文件 */
    extern void *kmalloc(uint32_t size);
    uint8_t *buf = (uint8_t *)kmalloc(65536);
    if (!buf) return 0;
    extern int ext2_64_read_file(const char *path, uint8_t *buf, int max);
    int fsize = ext2_64_read_file(path, buf, 65536);
    if (fsize < 64) { kfree(buf); return 0; }

    /* 解析ELF头计算VA需求 */
    uint64_t e_phoff = *(uint64_t*)(buf + 0x20);
    uint16_t e_phnum = *(uint16_t*)(buf + 0x38);
    uint16_t e_phesize = *(uint16_t*)(buf + 0x36);
    uint64_t map_start = 0, map_end = 0;
    uint64_t link_base = 0;
    for (int si = 0; si < e_phnum; si++) {
        uint8_t *ph = buf + e_phoff + si * e_phesize;
        uint32_t p_type = *(uint32_t*)(ph);
        if (p_type != 1) continue;
        uint64_t p_vaddr = *(uint64_t*)(ph + 0x10);
        uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
        uint64_t seg_start = p_vaddr & ~0xFFFULL;
        uint64_t seg_end = (p_vaddr + p_filesz + 0xFFF) & ~0xFFFULL;
        if (seg_start < map_start || map_start == 0) map_start = seg_start;
        if (seg_end > map_end) map_end = seg_end;
        if (link_base == 0) link_base = p_vaddr;
    }
    uint64_t total = map_end - map_start;

    /* V0.20.83: 使用VA区间管理器分配 */
    uint64_t base = va_alloc(idx, total);
    if (!base) { kfree(buf); return 0; }
    /* P1: 账本之外再核对页表，区间内不得已有映射 */
    for (uint64_t v = base; v < base + total; v += 4096) {
        if (vmm64_page_present(pml4, v)) {
            vga_puts("[MODULE] VA range already mapped, reject\n");
            va_free(idx, base);
            kfree(buf);
            return 0;
        }
    }

    /* P1: 记入本域内存配额，超配额/水位不足则拒绝加载 */
    uint64_t module_charge_pages = (total + 4095) / 4096;
    if (user_process_mem_charge_slot(idx, module_charge_pages) != 0) {
        vga_puts("[MODULE] Domain memory quota exceeded, reject\n");
        va_free(idx, base);
        kfree(buf);
        return 0;
    }

    /* 映射PT_LOAD段到 base + (p_vaddr - map_start) */
    uint64_t module_map_lo = 0, module_map_hi = 0, module_mapped_pages = 0;
    for (int si = 0; si < e_phnum; si++) {
        uint8_t *ph = buf + e_phoff + si * e_phesize;
        uint32_t p_type = *(uint32_t*)(ph);
        if (p_type != 1) continue;
        uint64_t p_offset = *(uint64_t*)(ph + 0x08);
        uint64_t p_vaddr = *(uint64_t*)(ph + 0x10);
        uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
        uint32_t p_flags = *(uint32_t*)(ph + 0x04);
        if (p_filesz == 0) continue;
        uint8_t seg_prot = 0;
        if (p_flags & 4) seg_prot |= ELF_PROT_READ;
        if (p_flags & 2) seg_prot |= ELF_PROT_WRITE;
        if (p_flags & 1) seg_prot |= ELF_PROT_EXEC;
        if (!seg_prot) seg_prot = ELF_PROT_READ;
        uint64_t seg_pte_flags = prot_to_pte_flags(seg_prot);
        /* 逐页拷贝 */
        uint64_t start_page = p_vaddr & ~0xFFFULL;
        uint64_t end_page = (p_vaddr + p_filesz + 0xFFF) & ~0xFFFULL;
        extern uint64_t vmm64_phys_to_virt(uint64_t phys);
        for (uint64_t pg = start_page; pg < end_page; pg += 4096) {
            uint64_t phys = pmm64_alloc_page();
            if (!phys) goto module_map_fail;
            uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
            memset(dst, 0, 4096);
            uint64_t seg_start = p_vaddr;
            uint64_t seg_end = p_vaddr + p_filesz;
            uint64_t copy_start = (pg > seg_start) ? pg : seg_start;
            uint64_t copy_end = (pg + 4096 < seg_end) ? pg + 4096 : seg_end;
            if (copy_start < copy_end) {
                uint64_t off_in_file = p_offset + (copy_start - p_vaddr);
                uint64_t off_in_page = copy_start - pg;
                uint64_t n = copy_end - copy_start;
                memcpy(dst + off_in_page, buf + off_in_file, n);
            }
            if (vmm64_map_page(pml4, base + (pg - map_start), phys,
                               seg_pte_flags) != 0) {
                pmm64_free_page(phys);
                goto module_map_fail;
            }
            {
                uint64_t va = base + (pg - map_start);
                if (!module_map_lo) module_map_lo = va;
                module_map_hi = va + 4096;
                module_mapped_pages++;
            }
        }
    }
    goto module_map_done;

module_map_fail: ;
    /* P1: 映射中途失败必须回滚已映射页与配额，否则区间/计数永久泄漏 */
    {
        extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
        extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
        uint64_t freed = 0;
        for (uint64_t va = module_map_lo; va < module_map_hi; va += 4096) {
            uint64_t phys = vmm64_virt_to_phys(pml4, va);
            vmm64_unmap_page(pml4, va);
            if (phys) { pmm64_free_page(phys & ~0xFFFULL); freed++; }
        }
        user_process_mem_uncharge_slot(idx, module_charge_pages);
        va_free(idx, base);
        kfree(buf);
        return 0;
    }

module_map_done: ;
    /* 配额按实际映射页结算：预记的是整个 VA 区间，未映射的空洞必须退还 */
    if (module_charge_pages > module_mapped_pages)
        user_process_mem_uncharge_slot(idx, module_charge_pages - module_mapped_pages);
    /* 登记模块 */
    for (int m = 0; m < HEPU_MAX_MODULES; m++) {
        if (!g_modules[m].used) {
            g_modules[m].used = 1;
            g_modules[m].base = base;
            g_modules[m].size = total;
            g_modules[m].refcount = 1;
            g_modules[m].kbuf = buf;  /* 保留内核缓冲 */
            g_modules[m].dynsym = 0;
            g_modules[m].dynstr = 0;
            g_modules[m].syment = 24;
            g_modules[m].strsz = 0;
            g_modules[m].link_base = link_base;
            /* 解析PT_DYNAMIC找symtab/strtab */
            for (int si = 0; si < e_phnum; si++) {
                uint8_t *ph = buf + e_phoff + si * e_phesize;
                uint32_t p_type = *(uint32_t*)(ph);
                if (p_type != 2) continue;  /* PT_DYNAMIC */
                uint64_t p_offset = *(uint64_t*)(ph + 0x08);
                uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
                for (uint64_t d = 0; d + 16 <= p_filesz; d += 16) {
                    uint64_t tag = *(uint64_t*)(buf + p_offset + d);
                    uint64_t val = *(uint64_t*)(buf + p_offset + d + 8);
                    if (tag == 0) break;
                    if (tag == 5) g_modules[m].dynstr = val;       /* DT_STRTAB */
                    else if (tag == 6) g_modules[m].dynsym = val;  /* DT_SYMTAB */
                    else if (tag == 10) g_modules[m].strsz = val;  /* DT_STRSZ */
                    else if (tag == 11) g_modules[m].syment = val; /* DT_SYMENT */
                }
                break;
            }
            /* V0.20.82: 处理模块自身的RELA重定位 */
            for (int si = 0; si < e_phnum; si++) {
                uint8_t *ph = buf + e_phoff + si * e_phesize;
                if (*(uint32_t*)ph != 2) continue;
                uint64_t p_offset = *(uint64_t*)(ph + 0x08);
                uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
                uint64_t rela = 0, relasz = 0;
                for (uint64_t d = 0; d + 16 <= p_filesz; d += 16) {
                    uint64_t tag = *(uint64_t*)(buf + p_offset + d);
                    uint64_t val = *(uint64_t*)(buf + p_offset + d + 8);
                    if (tag == 0) break;
                    if (tag == 7) rela = val;        /* DT_RELA */
                    else if (tag == 8) relasz = val;  /* DT_RELASZ */
                }
                if (rela && relasz) {
                    int n = relasz / 24;
                    for (int r = 0; r < n; r++) {
                        uint64_t r_offset = *(uint64_t*)(buf + rela + r*24);
                        uint64_t r_info = *(uint64_t*)(buf + rela + r*24 + 8);
                        int64_t r_addend = *(int64_t*)(buf + rela + r*24 + 16);
                        uint32_t sym_idx = r_info >> 32;
                        uint32_t rtype = r_info & 0xFFFFFFFF;
                        /* 目标VA = base + (r_offset - link_base) */
                        uint64_t target = base + (r_offset - link_base);
                        uint64_t resolved = 0;
                        if (rtype == 1 || rtype == 6) {  /* R_X86_64_64 / GLOB_DAT */
                            /* 从本模块symtab找符号 */
                            uint64_t sym_off = g_modules[m].dynsym + sym_idx * g_modules[m].syment;
                            uint64_t st_value = *(uint64_t*)(buf + sym_off + 8);
                            resolved = base + (st_value - link_base) + r_addend;
                        } else if (rtype == 7) {  /* R_X86_64_RELATIVE */
                            resolved = base + r_addend;
                        }
                        if (resolved) {
                            user_process_write_mem(pid, target, &resolved, 8);
                        }
                    }
                    vga_puts("[MODULE] Applied ");
                    { char b[8]; int c=n,i=0; if(c==0)vga_puts("0");
                      else { do{b[i++]=c%10+'0';}while((c/=10)>0);
                        while(i>0){ char t[2]={b[--i],0}; vga_puts(t); } } }
                    vga_puts(" internal relocs\n");
                }
                break;
            }
            int k = 0; while (path[k] && k < 31) { g_modules[m].name[k]=path[k]; k++; }
            g_modules[m].name[k] = 0;
            break;
        }
    }

    vga_puts("[MODULE] Loaded "); vga_puts(path);
    vga_puts(" @ ");
    { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=base;
      h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0;
      vga_puts(h); }
    vga_puts("\n");

    /* buf保留在g_modules[m].kbuf用于符号查找, 不free */
    return base;
}

/* 卸载模块: unmap所有页 + 释放物理页 */
int hepu_module_unload(int pid, uint64_t base)
{
    /* 找进程页表 */
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) { idx = i; break; }
    }
    if (idx < 0) return -1;
    /* 本进程的模块表视图 */
    hepu_module_t *g_modules = g_module_slots[idx];
    uint64_t pml4 = user_procs[idx].page_table;

    for (int m = 0; m < HEPU_MAX_MODULES; m++) {
        if (g_modules[m].used && g_modules[m].base == base) {
            g_modules[m].refcount--;
            if (g_modules[m].refcount <= 0) {
                /* 真正unmap */
                if (pml4) {
                    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
                    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
                    extern void pmm64_free_page(uint64_t phys);
                    uint64_t pages = (g_modules[m].size + 4095) / 4096;
                    uint64_t freed = 0;
                    for (uint64_t pg = 0; pg < pages; pg++) {
                        uint64_t va = base + pg * 4096;
                        uint64_t phys = vmm64_virt_to_phys(pml4, va);
                        vmm64_unmap_page(pml4, va);
                        if (phys) { pmm64_free_page(phys & ~0xFFFULL); freed++; }
                    }
                    user_process_mem_uncharge_slot(idx, freed);
                    /* TLB刷新: 写CR3 */
                    uint64_t cr3;
                    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
                    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
                }
                if (g_modules[m].kbuf) { kfree(g_modules[m].kbuf); g_modules[m].kbuf = 0; }
                va_free(idx, base);
                g_modules[m].used = 0;
                vga_puts("[MODULE] Unloaded @ ");
                { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=base;
                  h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0;
                  vga_puts(h); }
                vga_puts("\n");
            }
            return 0;
        }
    }
    return -1;
}

/* V0.20.80: 在指定进程的已加载模块中按名查找符号, 返回用户空间地址 */
uint64_t hepu_module_lookup_symbol(int pid, const char *symname)
{
    if (!symname) return 0;
    int idx = user_proc_slot_by_pid(pid);
    if (idx < 0) return 0;
    hepu_module_t *g_modules = g_module_slots[idx];
    for (int m = 0; m < HEPU_MAX_MODULES; m++) {
        if (!g_modules[m].used || !g_modules[m].kbuf) continue;
        uint8_t *kbuf = g_modules[m].kbuf;
        uint64_t symtab = g_modules[m].dynsym;
        uint64_t strtab = g_modules[m].dynstr;
        uint64_t syment = g_modules[m].syment ? g_modules[m].syment : 24;
        if (!symtab || !strtab) continue;
        /* 最多扫256个符号 */
        for (int s = 0; s < 256; s++) {
            uint64_t off = symtab + s * syment;
            if (off + syment > 65536) break;
            uint32_t st_name = *(uint32_t*)(kbuf + off);
            uint64_t st_value = *(uint64_t*)(kbuf + off + 8);
            if (st_name == 0) continue;
            if (g_modules[m].strsz && st_name >= g_modules[m].strsz) continue;
            const char *name = (const char *)(kbuf + strtab + st_name);
            /* 比较字符串 */
            int match = 1;
            for (int i = 0; name[i] && symname[i]; i++) {
                if (name[i] != symname[i]) { match = 0; break; }
            }
            if (match && name[0] == symname[0]) {
                /* 完整比较 */
                int ok = 1;
                for (int i = 0; ; i++) {
                    if (name[i] != symname[i]) { ok = 0; break; }
                    if (name[i] == 0) break;
                }
                if (ok && st_value != 0) {
                    uint64_t addr = st_value - g_modules[m].link_base + g_modules[m].base;
                    vga_puts("[SYM] Found "); vga_puts(symname);
                    vga_puts(" @ ");
                    { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=addr;
                      h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0;
                      vga_puts(h); }
                    vga_puts("\n");
                    return addr;
                }
            }
        }
    }
    vga_puts("[SYM] NOT FOUND: "); vga_puts(symname); vga_puts("\n");
    return 0;
}

/* V0.20.80: 处理主程序的JUMP_SLOT重定位 */
int hepu_dynlink_relocate(int pid, uint8_t *exe_buf, uint64_t exe_size)
{
    if (!exe_buf || exe_size < 64) return -1;
    /* 找PT_DYNAMIC */
    uint64_t e_phoff = *(uint64_t*)(exe_buf + 0x20);
    uint16_t e_phnum = *(uint16_t*)(exe_buf + 0x38);
    uint16_t e_phesize = *(uint16_t*)(exe_buf + 0x36);
    uint64_t jmprel = 0, pltrelsz = 0, dynsym = 0, dynstr = 0;
    /* 先算load bias: 从最低p_vaddr的PT_LOAD段 */
    uint64_t bias = 0;
    for (int si = 0; si < e_phnum; si++) {
        uint8_t *ph = exe_buf + e_phoff + si * e_phesize;
        if (*(uint32_t*)ph != 1) continue;  /* PT_LOAD */
        uint64_t poff = *(uint64_t*)(ph + 0x08);
        uint64_t pva = *(uint64_t*)(ph + 0x10);
        if (bias == 0 || pva < bias + poff) {
            bias = pva - poff;
        }
    }
    vga_puts("[DYNLINK] load bias=");
    { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=bias;
      h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
    vga_puts("\n");
    /* 找PT_DYNAMIC */
    for (int si = 0; si < e_phnum; si++) {
        uint8_t *ph = exe_buf + e_phoff + si * e_phesize;
        if (*(uint32_t*)ph != 2) continue;  /* PT_DYNAMIC */
        uint64_t p_offset = *(uint64_t*)(ph + 0x08);
        uint64_t p_filesz = *(uint64_t*)(ph + 0x20);
        /* Pass 1: 先找dynstr */
        for (uint64_t d = 0; d + 16 <= p_filesz; d += 16) {
            uint64_t tag = *(uint64_t*)(exe_buf + p_offset + d);
            uint64_t val = *(uint64_t*)(exe_buf + p_offset + d + 8);
            if (tag == 0) break;
            if (tag == 6) dynsym = val - bias;
            else if (tag == 5) dynstr = val - bias;
        }
        /* Pass 2: 处理DT_NEEDED */
        for (uint64_t d = 0; d + 16 <= p_filesz; d += 16) {
            uint64_t tag = *(uint64_t*)(exe_buf + p_offset + d);
            uint64_t val = *(uint64_t*)(exe_buf + p_offset + d + 8);
            if (tag == 0) break;
            if (tag == 1 && dynstr) {  /* DT_NEEDED */
                const char *libname = (const char *)(exe_buf + dynstr + val);
                vga_puts("[DYNLINK] Needs: "); vga_puts(libname); vga_puts("\n");
                char libpath[64]; int k = 0;
                libpath[k++]='/';libpath[k++]='l';libpath[k++]='i';libpath[k++]='b';libpath[k++]='/';
                for (int j = 0; libname[j] && k < 60; j++) {
                    if (libname[j] == '/') { k = 5; continue; }
                    libpath[k++] = libname[j];
                }
                libpath[k] = 0;
                hepu_module_load(pid, libpath);
            }
            if (tag == 0x17) jmprel = val - bias;
            else if (tag == 0x2) pltrelsz = val;
        }
        break;
    }
    if (!jmprel || !pltrelsz || !dynsym || !dynstr) {
        vga_puts("[DYNLINK] No JMPREL/PLTRELSZ, skipping\n");
        return 0;
    }
    vga_puts("[DYNLINK] jmprel="); {
        char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=jmprel;
        h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
    vga_puts(" dynsym="); {
        char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=dynsym;
        h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
    vga_puts(" dynstr="); {
        char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=dynstr;
        h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
    vga_puts("\n");
    int count = pltrelsz / 24;  /* sizeof(Elf64_Rela) */
    vga_puts("[DYNLINK] Processing ");
    vga_puts(" JUMP_SLOT relocs\n");
    for (int i = 0; i < count; i++) {
        uint64_t rel_off = jmprel + i * 24;
        uint64_t r_offset = *(uint64_t*)(exe_buf + rel_off);
        uint64_t r_info = *(uint64_t*)(exe_buf + rel_off + 8);
        uint64_t r_addend = *(int64_t*)(exe_buf + rel_off + 16);
        uint32_t sym_idx = r_info >> 32;
        /* 取符号名 */
        uint64_t sym_off = dynsym + sym_idx * 24;
        uint32_t st_name = *(uint32_t*)(exe_buf + sym_off);
        const char *symname = (const char *)(exe_buf + dynstr + st_name);
        vga_puts("[DYNLINK] sym_idx=");
        { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=sym_idx;
          h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
        vga_puts(" st_name=");
        { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=st_name;
          h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
        vga_puts(" name='"); vga_puts(symname); vga_puts("'\n");
        uint64_t addr = hepu_module_lookup_symbol(pid, symname);
        if (addr) {
            addr += r_addend;
            user_process_write_mem(pid, r_offset, &addr, 8);
            vga_puts("[DYNLINK]   -> patched GOT\n");
        } else {
            vga_puts("[DYNLINK]   -> FAILED to resolve!\n");
        }
    }
    return 0;
}

/* 切换到用户态进程。
 * OPEN-06: 对外符号 user_process_switch 是 user_switch.S 的固定栈帧 wrapper；
 * 本函数只负责建槽/切 CR3/进入用户态。saved_rsp 由 wrapper 在固定 prologue
 * 之后传入，trampoline 的 epilogue 与之严格对应，不再依赖编译器本函数的
 * 寄存器保存数量。 */
int user_process_switch_impl(int pid, uint64_t saved_rsp)
{
    int idx = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return -1;
    if (!user_procs[idx].page_table) return -1;   /* 地址空间已回收（进程已退出） */

    uint32_t cpu = user_cpu_index();
    g_current_user_proc[cpu] = idx;
    /* fork 子进程 exec 会新建一个 user_process 槽（新 pid/新页表），但它的
     * process64 槽还指着 fork 时那个 fork_child 槽。user_process_current_slot()
     * 优先查 process64 映射，于是 syscall 里 current_pml4 一直是 fork 拷贝的旧
     * 页表：CR3 已是新镜像页表，mmap 却写进旧表 —— 第一次写 libc 的 BSS 就缺页。
     * exec 切换时把当前 process64 槽重新绑到新槽。 */
    {
        extern int process64_current_index(void);
        int pidx = process64_current_index();
        if (pidx >= 0 && pidx < MAX_PROC64_SLOTS) {
            int old = g_proc64_user_slot[pidx];
            g_proc64_user_slot[pidx] = idx;
            user_procs[idx].proc64_slot = pidx;
            /* 旧的 fork_child 身份槽到此作废：exec 之后这个执行流叫新 PID、
             * 用新页表。若留着 active，以后按 pid 再绑定时会把它翻出来，
             * 把 exec 后的进程（dash）错绑回 fork 拷贝的陈旧槽。 */
            if (old >= 0 && old < MAX_USER_PROCS && old != idx &&
                user_procs[old].active && user_procs[old].fork_child &&
                user_procs[old].proc64_slot == pidx) {
                /* 只有 fork 子进程的身份槽是 exec 后作废的陈旧槽。
                 * owner 进程直接 exec（shell 的 exec builtin）时，old 是
                 * sys_execve 要恢复的调用者本体，不能在这里释放：否则它
                 * 变成 active=0，崩溃/退出返回后 exec_slot_restore 失败，
                 * 调用者以兼容层状态丢失的姿态恢复并二次 #GP（x267）。 */
                user_process_release(old);
            }
        }
    }
    user_process_t *proc = &user_procs[idx];
    proc->owner_cpu = (int)cpu;
    extern uint64_t g_kernel_tick64;
    proc->start_tick = g_kernel_tick64;

    if (!uproc_exec_log_quiet()) {
        vga_puts("[USER64] Switching to user process ");
        vga_puts(proc->name);
        vga_puts(" (CR3=");
        char hex[] = "0123456789ABCDEF";
        char buf[19];
        uint64_t addr = proc->page_table;
        buf[0]='0'; buf[1]='x';
        for (int i = 0; i < 16; i++) { buf[17-i] = hex[addr & 0xF]; addr >>= 4; }
        buf[18] = 0;
        vga_puts(buf);
        vga_puts(")\n");
    }

    /* 保存返回上下文：用户态退出后，由全局汇编 user_return_trampoline 恢复栈并
     * 调用 user_return_cleanup，再返回本函数的调用者。
     * 不使用 GCC labels-as-values（GCC 11 在本函数结构下会把标签地址算错）。 */
    extern void user_return_trampoline(void);
    g_user_saved_rip = (uint64_t)user_return_trampoline;
    g_user_saved_rsp[cpu] = saved_rsp;
    __asm__ volatile("movq %%cr3, %0" : "=r"(g_user_saved_cr3[cpu]));
    g_user_in_user_mode[cpu] = 1;
    /* 按目标用户槽保存返回现场（兼容保留上面的每 CPU 镜像）。 */
    user_procs[idx].saved_rsp = saved_rsp;
    user_procs[idx].saved_cr3 = g_user_saved_cr3[cpu];
    user_procs[idx].in_user_mode = 1;

    /* 切换到用户页表 */
    __asm__ volatile("mov %0, %%cr3" : : "r"(proc->page_table));
    /* M2-07: exec 换成新页表后要同步 process64 context.cr3；否则该进程
     * 被调度器切走再切回时，context_switch 会恢复 fork 时的旧 CR3，
     * 用户代码在旧地址空间缺页。 */
    {
        extern int process64_get_current_pid(void);
        extern int process64_set_context_cr3(int, uint64_t);
        extern int process64_set_page_table(int, uint64_t);
        int _p64 = process64_get_current_pid();
        if (_p64 >= 0) {
            process64_set_context_cr3(_p64, proc->page_table);
            process64_set_page_table(_p64, proc->page_table);
        }
    }

    /* V0.21.2: 恢复FS_BASE (中断处理可能改了) */
    if (proc->fsbase) {
        __asm__ volatile("wrmsr" : : "c"(0xC0000100),
            "a"((uint32_t)proc->fsbase), "d"((uint32_t)(proc->fsbase>>32)));
    }

    /* SB-17: GS 段协议一致性。
     * 本系统的约定是「内核普通态 GS_BASE=0, syscall 入口 swapgs 后 GS_BASE=percpu」。
     * user_process_switch 常常是在 syscall handler 里被调用的(exec/切换进程),
     * 那时 GS_BASE 已经是 percpu —— 直接 iretq 会把 percpu 带进用户态,
     * 用户第一次 syscall 的 swapgs 又把它换回 0, 于是 %gs:0x00 读到 0,
     * 第一条 push 就 #PF -> #DF (实测 vector=0x8 rip=0x1001c1)。
     * 所以: 若当前 GS_BASE 非 0(说明还在 syscall 上下文), 先 swapgs 还原成 0。 */
    {
        uint32_t lo, hi; uint64_t gsb;
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000101));
        gsb = ((uint64_t)hi << 32) | lo;
        if (gsb != 0) __asm__ volatile("swapgs");
    }

    /* 切换到用户态（IRETQ）。M1-06: i386 进程走 compat 段 0x2B/0x33。 */
    if (proc->env_type == ENV_LINUX32) {
        extern void user_enter32(uint32_t rip, uint32_t rsp, uint32_t rflags);
        user_enter32((uint32_t)proc->rip, (uint32_t)proc->rsp, (uint32_t)proc->rflags);
    }
    user_enter(proc->rip, proc->rsp, proc->rflags);

    /* 不会到达：user_enter 是 noreturn。退出路径见 user_return_trampoline。 */
    return 0;
}

/* V0.20.85: futex 实现 */
#define FUTEX_WAIT 0
#define FUTEX_WAKE 1

/* 当前进程在futex地址上等待, 返回0=已阻塞, 非0=值不匹配 */
int hepu_futex_wait(uint64_t uaddr, uint32_t val) {
    int idx = current_user_proc;
    if (idx < 0 || idx >= MAX_USER_PROCS) return -1;
    /* 校验用户地址: 不合法直接返回-EFAULT, 防止ring0解引用野指针 */
    {
        extern int verify_user_read(const void *, size_t);
        if (!verify_user_read((const void *)uaddr, sizeof(uint32_t))) return -14;
    }
    /* 读用户空间的值 */
    uint32_t cur;
    {
        uint64_t saved_cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(saved_cr3));
        int ac_prev = hepu_user_access_enter();
        cur = *(volatile uint32_t *)uaddr;
        hepu_user_access_exit(ac_prev);
    }
    if (cur != val) return -11;  /* EAGAIN */
    user_procs[idx].blocked = 1;
    user_procs[idx].futex_wait_addr = uaddr;
    return 0;
}

/* 唤醒在uaddr上等待的n个进程, 返回唤醒数 */
int hepu_futex_wake(uint64_t uaddr, int n) {
    int woke = 0;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].blocked &&
            user_procs[i].futex_wait_addr == uaddr) {
            user_procs[i].blocked = 0;
            user_procs[i].futex_wait_addr = 0;
            woke++;
            if (woke >= n) break;
        }
    }
    return woke;
}

/* 用户进程退出后（CR3 已恢复为内核页表、栈已恢复）的清理逻辑。
 * 由全局汇编 user_return_trampoline 在 user_process_switch 的栈帧上调用，
 * 返回值即 user_process_switch 的返回值。 */
int user_return_cleanup(void)
{
    {
        int _ci = user_process_current_slot();
        if (_ci >= 0 && _ci < MAX_USER_PROCS) {
            user_procs[_ci].in_user_mode = 0;
            user_procs[_ci].saved_rsp = 0;
            user_procs[_ci].saved_cr3 = 0;
        }
    }
    g_user_in_user_mode[user_cpu_index()] = 0;
    /* V0.13.46: 强制终止清理（未响应进程被IRQ截获后在此释放） */
    if (current_user_proc >= 0 && user_procs[current_user_proc].kill_requested) {
        if (user_procs[current_user_proc].faulted) {
            /* V0.33: 因异常终止 —— 打印异常向量，便于定位是哪个程序/哪条指令炸的 */
            vga_puts("[USER64] Process PID ");
            vga_put_hex((uint64_t)user_procs[current_user_proc].pid);
            vga_puts(" exited due to exception, vector=");
            vga_put_hex(user_procs[current_user_proc].fault_vector);
            vga_puts("\n");
        } else {
            vga_puts("[USER64] Terminated unresponsive process PID ");
            vga_put_hex((uint64_t)user_procs[current_user_proc].pid);
            vga_puts("\n");
        }
        user_process_release(current_user_proc);
        if (user_cpu_index() < 16) g_current_user_proc[user_cpu_index()] = -1; /* 已释放：避免下方再次 release */
    }
    /* 进程正常退出：回收地址空间、内核栈与 fd 表，并释放槽位（active=0）以便后续 exec 复用。
     * 修复 SEC-09：此前只回收地址空间却保留 active=1，连续跑满 MAX_USER_PROCS(8) 个程序后
     * 无空闲槽，无法再启动新程序。任务管理器只列 active 进程，退出后即从列表移除（符合常见 OS 行为）。 */
    else if (current_user_proc >= 0 && current_user_proc < MAX_USER_PROCS) user_process_release(current_user_proc);
    if (!uproc_exec_log_quiet())
        vga_puts("[USER64] Returned to kernel from user mode\n");
    return 0;
}

/* 从用户态退出，返回到Shell（sys_exit 调用）。
 * 只恢复内核 CR3，然后跳到全局 trampoline；栈恢复与 epilogue 由 trampoline 完成。 */
void user_exit_to_kernel(void)
{
    uint32_t cpu = user_cpu_index();
    int idx = user_process_current_slot();
    int in_mode = g_user_in_user_mode[cpu];
    uint64_t saved_rsp = g_user_saved_rsp[cpu];
    uint64_t saved_cr3 = g_user_saved_cr3[cpu];
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active &&
        user_procs[idx].saved_rsp) {
        in_mode = user_procs[idx].in_user_mode;
        saved_rsp = user_procs[idx].saved_rsp;
        saved_cr3 = user_procs[idx].saved_cr3;
    }
    if (!in_mode || saved_rsp == 0) {
        return;  /* 不在用户态，直接返回 */
    }

    if (!uproc_exec_log_quiet())
        vga_puts("[USER64] User process exiting, returning to kernel...\n");

    /* 恢复本核内核页表 */
    __asm__ volatile("mov %0, %%cr3" : : "r"(saved_cr3));

    /* 跳到全局 trampoline（它会恢复栈、调用清理、返回调用者） */
    extern void user_return_trampoline(void);
    user_return_trampoline();

    /* 不会到达这里 */
}

/* M2-07: fork 子进程首次被调度时（syscall64_bind_fork_snap）把它的 process64 槽
 * 绑定到对应的 user_process 槽。此前只有 user_process_switch（同步 exec/第一次进入）
 * 会建映射，fork 出来的子进程在 syscall 里调 user_process_current_slot() 会拿到
 * 过期的槽号（实测 dash 的 vfork 子进程 execve 时用错了地址空间）。 */
/* C2 spike：给指定 process64 槽挂/摘 user_process 槽映射，以及给 runner
 * 查询 owner 页表和 opt-in 标记。 */
int user_process_set_proc64_slot(int pidx, int uslot)
{
    if (pidx < 0 || pidx >= MAX_PROC64_SLOTS) return 0;
    if (uslot >= MAX_USER_PROCS) return 0;
    if (uslot >= 0 && (!user_procs[uslot].active || user_procs[uslot].page_table == 0))
        return 0;
    g_proc64_user_slot[pidx] = uslot;
    return 1;
}

uint64_t user_process_slot_page_table(int slot)
{
    if (slot < 0 || slot >= MAX_USER_PROCS) return 0;
    if (!user_procs[slot].active) return 0;
    return user_procs[slot].page_table;
}

int user_process_slot_exe_contains(int slot, const char *needle)
{
    if (slot < 0 || slot >= MAX_USER_PROCS || !needle) return 0;
    if (!user_procs[slot].active || !user_procs[slot].exe_path[0]) return 0;
    const char *h = user_procs[slot].exe_path;
    const char *n = needle;
    while (*h) {
        const char *a = h, *b = n;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return 1;
        h++;
    }
    return 0;
}

void user_process_bind_proc64_pid(int pidx, int pid)
{
    if (pidx < 0 || pidx >= MAX_PROC64_SLOTS) return;
    int cur = g_proc64_user_slot[pidx];
    if (cur >= 0 && cur < MAX_USER_PROCS && user_procs[cur].active && user_procs[cur].pid == pid)
        return;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid && user_procs[i].proc64_slot == pidx) {
            g_proc64_user_slot[pidx] = i;
            return;
        }
    }
}

/* M2-07: exec 同步返回后恢复调用者的进程槽绑定（见 sys_execve）。
 * 新进程在 switch 时被绑到当前 process64 槽；它退出后要把映射和 current
 * 槽都换回 exec 调用者自己的槽。 */
int user_process_exec_slot_restore(int old_slot, int pidx)
{
    if (old_slot < 0 || old_slot >= MAX_USER_PROCS) return 0;
    if (!user_procs[old_slot].active) return 0;
    if (pidx >= 0 && pidx < MAX_PROC64_SLOTS) {
        g_proc64_user_slot[pidx] = old_slot;
        user_procs[old_slot].proc64_slot = pidx;
        /* 嵌套同步 exec（GUI 终端 shell -> 外部程序）切换时，switch_impl
         * 把本 process64 槽的 context.cr3 改成了内层程序页表；内层退出后
         * 必须把调度器保存的 CR3 也还原成调用者页表，否则调用者下一次
         * 阻塞/调度再被切回时会用已释放的内层页表运行，取指 #PF。 */
        extern int process64_get_current_pid(void);
        extern int process64_set_context_cr3(int, uint64_t);
        extern int process64_set_page_table(int, uint64_t);
        int _p64 = process64_get_current_pid();
        if (_p64 >= 0) {
            process64_set_context_cr3(_p64, user_procs[old_slot].page_table);
            process64_set_page_table(_p64, user_procs[old_slot].page_table);
        }
    }
    g_current_user_proc[user_cpu_index()] = old_slot;
    return 1;
}

/* 获取当前用户进程 */
user_process_t *user_process_current(void)
{
    if (current_user_proc < 0) return NULL;
    return &user_procs[current_user_proc];
}

/* 列出用户进程 */
int user_process_list(user_process_t *list, int max)
{
    int count = 0;
    for (int i = 0; i < MAX_USER_PROCS && count < max; i++) {
        if (user_procs[i].active) {
            list[count++] = user_procs[i];
        }
    }
    return count;
}

/* M68 P2-3: 桌面任务管理器的用户进程只读快照。只复制展示需要的标量字段，
 * 避免把 user_process_t 的页表/信号等内核内部状态带进 UI 层。 */
int user_process_ui_snapshot(user_process_ui_t *out, int max)
{
    int count = 0;
    if (!out || max <= 0) return 0;
    for (int i = 0; i < MAX_USER_PROCS && count < max; i++) {
        if (!user_procs[i].active) continue;
        user_process_ui_t *u = &out[count++];
        u->pid = user_procs[i].pid;
        u->owner_cpu = user_procs[i].owner_cpu;
        u->env_type = user_procs[i].env_type;
        u->kill_requested = user_procs[i].kill_requested;
        u->fork_child = user_procs[i].fork_child;
        u->mem_pages = user_procs[i].mem_pages;
        u->start_tick = user_procs[i].start_tick;
        int k = 0;
        const char *nm = user_procs[i].name;
        for (const char *q = nm; *q; q++) if (*q == '/') nm = q + 1;
        while (k < 31 && nm[k]) { u->name[k] = nm[k]; k++; }
        if (k > 4 && u->name[k-4] == '.' && u->name[k-3] == 'e' &&
            u->name[k-2] == 'l' && u->name[k-1] == 'f') k -= 4;
        u->name[k] = 0;
    }
    return count;
}

/* P1-4: 统计一个用户地址空间里实际驻留的用户页（RSS）。
 * mem_pages 只记 mmap/brk/模块配额，ELF 代码/数据/栈/SHM 映射并未记入，
 * 导致 Tasks 的 MEM 多数应用显示 0；这里直接走用户页表（只认 P+U 页），
 * 不依赖 swap/COW 软件位，统计开销只有每进程若干个 2MB PDE。 */
static uint64_t user_process_rss_pages_slot(int idx)
{
    uint64_t pml4_phys = user_procs[idx].page_table;
    if (!pml4_phys) return user_procs[idx].mem_pages;
    extern uint64_t vmm64_phys_to_virt(uint64_t phys);
    uint64_t *pml4 = (uint64_t *)vmm64_phys_to_virt(pml4_phys);
    uint64_t total = 0;
    /* 用户空间全部在 PML4 低 3 项（<1.5TB）；内核高半区在 256+ 项，不看。 */
    for (int i4 = 0; i4 < 3; i4++) {
        uint64_t e4 = pml4[i4];
        if ((e4 & 5ULL) != 5ULL) continue;  /* P + U */
        uint64_t *pdpt = (uint64_t *)vmm64_phys_to_virt(e4 & 0x000FFFFFFFFFF000ULL);
        for (int j = 0; j < 512; j++) {
            uint64_t ep = pdpt[j];
            if ((ep & 5ULL) != 5ULL) continue;
            uint64_t *pd = (uint64_t *)vmm64_phys_to_virt(ep & 0x000FFFFFFFFFF000ULL);
            for (int k = 0; k < 512; k++) {
                uint64_t pde = pd[k];
                if ((pde & 5ULL) != 5ULL) continue;
                if (pde & 0x80ULL) { total += 512ULL; continue; }  /* 2MB 大页 */
                uint64_t *pt = (uint64_t *)vmm64_phys_to_virt(pde & 0x000FFFFFFFFFF000ULL);
                for (int l = 0; l < 512; l++) {
                    uint64_t pte = pt[l];
                    if ((pte & 5ULL) == 5ULL) total++;
                }
            }
        }
        if (total > (1ULL << 22)) { total = 1ULL << 22; break; } /* 防坏页表，封顶 16GB */
    }
    if (total == 0) total = user_procs[idx].mem_pages;
    return total;
}

/* S3d-1: ring3 Tasks 用户进程只读快照。结构与 hepu_task.h 一致；
 * 只复制展示字段，不泄露页表/信号等内部状态。 */
int user_process_task_snapshot(hepu_task_info_t *out, int max)
{
    int count = 0;
    if (!out || max <= 0) return 0;
    if (max > (int)HEPU_TASK_MAX) max = (int)HEPU_TASK_MAX;
    for (int i = 0; i < MAX_USER_PROCS && count < max; i++) {
        if (!user_procs[i].active) continue;
        hepu_task_info_t *t = &out[count++];
        t->pid = user_procs[i].pid;
        t->ppid = 0;
        int ps = user_procs[i].parent_user_slot;
        if (ps >= 0 && ps < MAX_USER_PROCS && user_procs[ps].active &&
            user_procs[ps].pid > 0 && user_procs[ps].pid != t->pid)
            t->ppid = user_procs[ps].pid;
        uint64_t rss = user_process_rss_pages_slot(i);
        if (rss > 0x7FFFFFFFULL) rss = 0x7FFFFFFFULL;
        t->mem_pages = (int32_t)rss;
        t->cpu_ticks = user_procs[i].cpu_ticks;
        uint64_t kb64 = rss * 4ULL;
        t->mem_kb = (kb64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : (uint32_t)kb64;
        t->core = user_procs[i].owner_cpu;
        t->flags = 0;
        const char *exe = user_procs[i].exe_path;
        if (exe && exe[0]) {
            const char *want = "/bin/udesk64.elf";
            const char *a = exe, *b = want;
            while (*a && *b && *a == *b) { a++; b++; }
            if (*a == 0 && *b == 0) t->flags |= HEPU_TASK_FLAG_PROTECTED;
        }
        if (user_procs[i].owner_cpu >= 0)
            t->flags |= HEPU_TASK_FLAG_RUNNING;
        if (user_procs[i].kill_requested)
            t->flags |= HEPU_TASK_FLAG_STOPPING;
        int k = 0;
        const char *nm = user_procs[i].name;
        for (const char *q = nm; *q; q++) if (*q == '/') nm = q + 1;
        while (k < 31 && nm[k]) { t->name[k] = nm[k]; k++; }
        if (k > 4 && t->name[k-4] == '.' && t->name[k-3] == 'e' &&
            t->name[k-2] == 'l' && t->name[k-1] == 'f') k -= 4;
        t->name[k] = 0;
    }
    return count;
}

/* P1-4: 系统原始采样（CPU 用户态 busy tick / 物理内存 / 网卡累计字节）。
 * 不在这里算速率/百分比：两次采样间隔由 Tasks 自己掌握，避免内核共享状态
 * 被多个读者（desk_shell/shell）互相污染。 */
int user_process_task_sample(hepu_task_sample_t *out)
{
    if (!out) return -1;
    out->abi = HEPU_TASK_SAMPLE_ABI;
    out->size = (uint32_t)sizeof(*out);
    extern uint32_t smp_get_cpu_count(void);
    extern uint64_t pit64_get_ticks(void);
    extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
    extern void net64_get_bytes(uint64_t *rx, uint64_t *tx);
    uint32_t ncpu = smp_get_cpu_count();
    out->ncpu = ncpu ? ncpu : 1;
    out->proc_count = 0;
    uint64_t busy = 0;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (!user_procs[i].active) continue;
        out->proc_count++;
        busy += user_procs[i].cpu_ticks;
    }
    out->busy_ticks = busy;
    out->uptime_ms = pit64_get_ticks();
    uint64_t mt = 0, mu = 0, mf = 0;
    pmm64_get_stats(&mt, &mu, &mf);
    out->mem_total_bytes = mt;
    out->mem_used_bytes = mu;
    out->mem_free_bytes = mf;
    /* 必须取协议栈实际收发字节（eth64_get_bytes 汇总）。net_hal_get_stats
     * 只统计经 HAL 的路径，而 net64 栈直接走 eth64，导致任务管理器 RX/TX
     * 恒为 0（P2-1a 联调发现）；shell 的 SYS_NET_STATS 同源，一并修正。 */
    uint64_t tx = 0, rx = 0;
    net64_get_bytes(&rx, &tx);
    out->net_tx_bytes = tx;
    out->net_rx_bytes = rx;
    /* P2-1a: 线程规格行使用与 hpdesk 相同的 uthread_get_stats 口径。 */
    extern int uthread_get_stats(int *total, int *active, int *last_parent, int *last_child);
    int tt = 0, ta = 0;
    uthread_get_stats(&tt, &ta, 0, 0);
    out->threads_total = (uint32_t)(tt > 0 ? tt : 0);
    out->threads_active = (uint32_t)(ta > 0 ? ta : 0);
    return 0;
}

/* S3d-1: 受控结束用户进程。调用者已由 syscall 层校验为 tasks_gui；
 * 这里额外拒绝结束自己以及桌面/启动器（exe=/bin/udesk64.elf）。 */
int user_process_kill(int pid);
int user_process_task_kill(int target_pid)
{
    if (!user_proc_initialized) return -1;
    if (target_pid <= 0) return -1;
    int self_pid = (current_user_proc >= 0 && current_user_proc < MAX_USER_PROCS &&
                    user_procs[current_user_proc].active)
                   ? user_procs[current_user_proc].pid : 0;
    if (self_pid && target_pid == self_pid) return HEPU_TASK_KILL_SELF;
    int slot = -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == target_pid) { slot = i; break; }
    }
    if (slot < 0) return -1;
    const char *exe = user_procs[slot].exe_path;
    if (exe && exe[0]) {
        const char *want = "/bin/udesk64.elf";
        const char *a = exe, *b = want;
        while (*a && *b && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return HEPU_TASK_KILL_PROTECTED;
    }
    return user_process_kill(target_pid) == 0 ? 0 : -1;
}

/* 示例用户态程序：简单循环（不使用syscall，先测试切换） */
void user_program_hello(void)
{
    /* 用户态代码：先测试基本切换，不使用syscall */
    volatile int i = 0;
    while (1) {
        i++;
        if (i > 100000000) {
            /* 循环足够多次后，通过串口输出标记 */
            /* 暂时不做任何事，保持循环 */
            i = 0;
        }
    }
}

/* 用户态syscall测试程序（在user_app_test.c中定义） */
extern void user_program_syscall_test(void);

/* ELF64 读取/校验/偏置加载等纯加载逻辑已下沉到 uproc_loader64.c（P3-6 §5-3）；
 * 本文件只保留建槽、页表、初始栈、切态与 pid 回传。 */

/* hepu_exec 的私有内核栈副本：每个 CPU 一份、支持嵌套 exec（内核 shell
 * 启动的探针再 fork+exec 时，内层不能覆盖外层正在等待返回的栈副本）。
 * 旧实现每核只有一份，嵌套 exec 会踩坏外层返回帧，最终 rip=canary。 */
/* 每个活跃 user_process 槽至多占用一层 exec 私有内核栈；按需从 kheap
 * 分配 64KB 并位图管理，避免固定 4 层在高嵌套/常驻桌面进程下撞槽。
 * 旧的每核递增 depth 在 fork-child 常驻 exec 不返回时会永久占层，第 5 层
 * 起被 clamp 到同一缓冲区，嵌套 shell/编辑器退出时踩掉彼此的 sys_execve
 * 返回帧（实测编辑器中恰逢 logd 启动后 shell 被误判退出）。 */
#define UPROC_EXEC_STACK_DEPTH MAX_USER_PROCS
#define UPROC_EXEC_STACK_SIZE 65536
static uint8_t *uproc_exec_stack[16][UPROC_EXEC_STACK_DEPTH];
static uint32_t uproc_exec_stack_mask[16];
static spinlock_t g_uproc_exec_stack_lock;
extern void *kmalloc(uint32_t size);

static int uproc_exec_stack_alloc(uint32_t cpu, int *out_layer)
{
    if (cpu >= 16 || !out_layer) return -1;
    uint64_t f = spinlock_lock_irqsave(&g_uproc_exec_stack_lock);
    int layer = -1;
    for (int i = 0; i < UPROC_EXEC_STACK_DEPTH; i++) {
        if (!(uproc_exec_stack_mask[cpu] & (1u << i))) { layer = i; break; }
    }
    if (layer < 0) {
        spinlock_unlock_irqrestore(&g_uproc_exec_stack_lock, f);
        return -1;
    }
    if (!uproc_exec_stack[cpu][layer]) {
        uint8_t *p = (uint8_t *)kmalloc(UPROC_EXEC_STACK_SIZE);
        if (!p) {
            spinlock_unlock_irqrestore(&g_uproc_exec_stack_lock, f);
            return -1;
        }
        uproc_exec_stack[cpu][layer] = p;
    }
    uproc_exec_stack_mask[cpu] |= (1u << layer);
    spinlock_unlock_irqrestore(&g_uproc_exec_stack_lock, f);
    *out_layer = layer;
    return 0;
}

static void uproc_exec_stack_free(int cpu, int layer)
{
    if (cpu < 0 || cpu >= 16 || layer < 0 || layer >= UPROC_EXEC_STACK_DEPTH) return;
    uint64_t f = spinlock_lock_irqsave(&g_uproc_exec_stack_lock);
    uproc_exec_stack_mask[cpu] &= ~(1u << layer);
    spinlock_unlock_irqrestore(&g_uproc_exec_stack_lock, f);
}
static void uproc64_put_dec(int v);

/* 从ext2加载ELF用户程序并执行。
 * P3-6 §5-3 第一阶段：读文件 / 校验 / ABI 判定 / PT_INTERP / 偏置加载已下沉到
 * uproc_loader64.c；本路径只保留「建槽 → 解释器映射 → VA 移交 → 切态 →
 * pid 回传 → 错误映射」。函数签名与错误码口径与原实现一致。 */
static int uproc_exec_impl(const char *path, int argc, const char *const argv[],
                           int envc, const char *const envp[])
{
    uint32_t cpu = user_cpu_index();
    uproc_image_t img;
    int lrc = uproc64_load_image(path, argc, argv, &img);
    if (lrc < 0) return lrc;

    int pid = user_process_create_elf(path, img.loaded, img.exec_code_size,
                                      img.code_vaddr, img.image_origin, img.entry_vaddr,
                                      img.elf_buffer, (uint64_t)img.file_size,
                                      img.env_type, img.at_entry_vaddr,
                                      img.has_interp ? img.interp_code_vaddr : 0,
                                      argc, argv, envc, envp);
    kfree(img.loaded);   /* 代码已复制进用户页；旧版每次 exec 泄漏最多 16MB 内核堆 */
    if (pid < 0) {
        vga_puts("[USER64] exec ERROR: Failed to create ELF process\n");
        uproc64_image_release_pending(&img);   /* 释放 PIE 预留 */
        kfree(img.interp_loaded);              /* H3: 补漏，解释器缓冲随失败路径释放 */
        kfree(img.interp_page_prot);
        kfree(img.elf_buffer);   /* V0.33: 补漏（原来这条路径泄漏整个缓冲区） */
        return HEPU_E_NOMEM;
    }
    /* OPEN-04: 可执行文件名精确匹配安装器时，授予高危操作白名单（一次性登记 PID）。 */
    if (installer_name_match(path)) {
        char ipid[8]; int ii = pid, ij = 7;
        ipid[7] = 0;
        user_process_grant_installer(pid);
        do { ipid[--ij] = ii % 10 + '0'; } while ((ii /= 10) > 0);
        vga_puts("[USER64] installer whitelist granted PID=");
        vga_puts(&ipid[ij]);
        vga_puts("\n");
    }

    /* P1: 进程槽位已建立，把 exec 期间预留的 PIE 区间移交给该进程 */
    if (img.map_base) uproc_va_adopt_pending(pid);

    /* P1-7: 解释器镜像映射进该进程的地址空间（之后 CPU 从它的入口开始执行） */
    if (img.has_interp && img.interp_loaded) {
        if (user_process_map_image(pid, img.interp_loaded, img.interp_load_size,
                                   img.interp_code_vaddr, img.interp_page_prot) != 0) {
            vga_puts("[USER64] exec ERROR: failed to map interpreter pages\n");
            kfree(img.interp_loaded);
            kfree(img.interp_page_prot);
            kfree(img.elf_buffer);
            return HEPU_E_LOAD;
        }
        kfree(img.interp_loaded);
        img.interp_loaded = NULL;
        kfree(img.interp_page_prot);
        img.interp_page_prot = NULL;
        uproc_va_adopt_pending(pid);
    }

    if (!uproc_exec_log_quiet()) {
        vga_puts("[USER64] exec: process created (PID=");
        char pidstr[8];
        int n = pid, i = 0;
        char tmp[8];
        do { tmp[i++] = n % 10 + '0'; } while ((n /= 10) > 0);
        int j = 0;
        while (i > 0) pidstr[j++] = tmp[--i];
        pidstr[j] = 0;
        vga_puts(pidstr);
        vga_puts(")\n");
    }

    /* 原始 ELF 缓冲：建槽/重定位已完成，释放（V0.33 补漏口径不变）。 */
    kfree(img.elf_buffer);

    /* UPROC ABI 回读断言：在建槽成功、进入用户态之前，按 pid 反查进程表槽位，
     * 确认该 pid 真实存在且 active=1（不靠"数字看起来像 pid"）。 */
    {
        int slot = -1;
        for (int si = 0; si < MAX_USER_PROCS; si++) {
            if (user_procs[si].pid == pid) { slot = si; break; }
        }
        if (!uproc_exec_log_quiet()) {
            vga_puts("[UPROC] pid=");
            uproc64_put_dec(pid);
            vga_puts(" slot=");
            uproc64_put_dec(slot);
            vga_puts(" active=");
            uproc64_put_dec(slot >= 0 ? (int)user_procs[slot].active : -1);
            vga_puts("\n");
        }
    }

    /* M2-07: 新镜像继承调用者的 fd 表（popen 的管道 / stdio 重定向）。 */
    int exec_layer = -1;
    {
        extern int user_process_current_slot(void);
        extern void syscall_fd_table_copy(int, int);
        int old_slot = user_process_current_slot();
        int new_slot = -1;
        for (int si = 0; si < MAX_USER_PROCS; si++)
            if (user_procs[si].pid == pid && user_procs[si].active) { new_slot = si; break; }
        if (new_slot >= 0) {
            if (uproc_exec_stack_alloc(cpu, &exec_layer) != 0) {
                vga_puts("[UPROC] exec: no free exec stack layer\n");
                user_process_release(new_slot);
                return -1;
            }
            user_procs[new_slot].exec_stack_layer = exec_layer;
            user_procs[new_slot].exec_stack_cpu = (int)cpu;
            user_procs[new_slot].nested_exec_target =
                (old_slot >= 0 && old_slot < MAX_USER_PROCS &&
                 user_procs[old_slot].active && !user_procs[old_slot].fork_child) ? 1 : 0;
        }
        if (old_slot >= 0 && new_slot >= 0 && old_slot != new_slot)
            syscall_fd_table_copy(old_slot, new_slot);
    }

    /* syscall 入口和内核 shell 都跑在每核共享的 kernel_stack 上。切到用户
     * 进程后，用户进程的 syscall 会复用同一块栈并踩掉这里的返回帧。
     * 把当前内核栈复制到私有副本，在副本上调用 user_process_switch；
     * 用户退出后 trampoline 恢复到副本，原栈被踩也不影响。 */
    {
        extern uint8_t *kernel_stack_top;
        extern uint64_t *syscall64_kstack_slot_ptr(void);
        uint64_t cur_rsp, cur_rbp;
        __asm__ volatile("movq %%rsp, %0" : "=r"(cur_rsp));
        __asm__ volatile("movq %%rbp, %0" : "=r"(cur_rbp));
        /* GS_BASE!=0 才是 syscall 上下文，此时 %gs:0x00 才是本核栈顶；
         * 内核普通态（内核线程 / late boot 服务）GS_BASE=0，直接读 %gs:0x00
         * 会读到线性地址 0 的垃圾，导致下面区间判断失败、静默不切栈。 */
        uint64_t kstack_top = 0;
        uint64_t kstack_base = 0;
        {
            uint32_t lo, hi; uint64_t gsb;
            __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000101));
            gsb = ((uint64_t)hi << 32) | lo;
            if (gsb != 0) {
                __asm__ volatile("movq %%gs:0x00, %0" : "=r"(kstack_top));
                if (!(cur_rsp < kstack_top && cur_rsp >= kstack_top - UPROC_EXEC_STACK_SIZE)) kstack_top = 0;
            }
        }
        if (!kstack_top) {
            uint64_t t = *syscall64_kstack_slot_ptr();
            if (t && cur_rsp < t && cur_rsp >= t - UPROC_EXEC_STACK_SIZE) kstack_top = t;
        }
        if (!kstack_top) {
            uint64_t t = (uint64_t)kernel_stack_top;
            if (t && cur_rsp < t && cur_rsp >= t - UPROC_EXEC_STACK_SIZE) kstack_top = t;
        }
        if (!kstack_top) {
            /* entry_64.S 真正跑 boot/late-boot 路径的 64KB 内核栈。 */
            extern uint8_t hepu_kstack_bottom[], hepu_kstack_top[];
            uint64_t t = (uint64_t)hepu_kstack_top;
            if (t && cur_rsp < t && cur_rsp >= t - UPROC_EXEC_STACK_SIZE) kstack_top = t;
        }
        if (kstack_top) kstack_base = kstack_top - UPROC_EXEC_STACK_SIZE;
        if (!kstack_top) {
            /* 上一次 hepu_exec 返回后，内核调用链仍留在该层私有副本上
             *（例如 P14 探针返回后由同一核启动桌面）。当前 RSP 落在某层
             * exec 副本里时，该副本本身就是可信栈；若正好是即将复用的
             * 本层槽则不复制（同槽），否则整块复制。 */
            for (int d = 0; d < UPROC_EXEC_STACK_DEPTH; d++) {
                uint8_t *t = uproc_exec_stack[cpu][d];
                if (!t) continue;
                uint64_t base = (uint64_t)t;
                if (cur_rsp >= base && cur_rsp < base + UPROC_EXEC_STACK_SIZE) {
                    kstack_base = base;
                    kstack_top = base + UPROC_EXEC_STACK_SIZE;
                    break;
                }
            }
        }
        uint8_t *exec_stack = (exec_layer >= 0) ? uproc_exec_stack[cpu][exec_layer] : (uint8_t *)0;
        if (kstack_top) {
            /* 整块 64KB 复制到私有副本（原 16KB 窗口会在 late-boot 调用链
             * 较深时漏检/截断栈，导致私有栈恢复后踩坏桌面/内核 shell 返回帧）。
             * 帧相对栈顶位置不变，整栈私有化后 hepu_exec 返回后的内核调用链
             *（含 64KB 深度）都在副本上安全执行。源与目标是同一槽时不复制。 */
            uint64_t new_rsp, new_rbp;
            if ((uint64_t)exec_stack != kstack_base) {
                for (uint64_t i = 0; i < UPROC_EXEC_STACK_SIZE; i++)
                    exec_stack[i] = ((uint8_t *)kstack_base)[i];
                new_rsp = (uint64_t)exec_stack + (cur_rsp - kstack_base);
                new_rbp = cur_rbp;
                if (cur_rbp >= kstack_base && cur_rbp < kstack_top)
                    new_rbp = (uint64_t)exec_stack + (cur_rbp - kstack_base);
            } else {
                new_rsp = cur_rsp;
                new_rbp = cur_rbp;
            }
            __asm__ volatile("movq %0, %%rsp\n\tmovq %1, %%rbp" :: "r"(new_rsp), "r"(new_rbp) : "memory");
        } else if (!uproc_exec_log_quiet()) {
            vga_puts("[UPROC-EXEC] no owned stack range for rsp=");
            { char h[19]; char hex[]="0123456789ABCDEF"; uint64_t a=cur_rsp; h[0]='0';h[1]='x'; for(int i=0;i<16;i++){h[17-i]=hex[a&0xF];a>>=4;} h[18]=0; vga_puts(h); }
            vga_puts(" (exec stack copy skipped)\n");
        }
    }
    /* 切换到用户态 */
    user_process_switch(pid);
    if (exec_layer >= 0) {
        int c2 = (int)smp_get_current_cpu();
        if (c2 < 0 || c2 >= 16) c2 = 0;
        uproc_exec_stack_free(c2, exec_layer);
    }

    return pid;
}

/* ---- UPROC 统一 ABI 对外入口（32/64 同一套契约，见 kernel/include/uproc.h） ---- */

/* 十进制有符号数打印（64 位 vga_puts 镜像 COM1，即串口取证通道） */
static void uproc64_put_dec(int v)
{
    char buf[12];
    int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }
    char tmp[10];
    int t = 0;
    if (v == 0) tmp[t++] = '0';
    while (v) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
    while (t) buf[n++] = tmp[--t];
    buf[n] = 0;
    vga_puts(buf);
}

int hepu_exec_env(const char *path, int argc, const char *const argv[],
                  int envc, const char *const envp[])
{
    /* ---- 参数校验 ---- */
    if (!path || !path[0]) return HEPU_E_ARG;
    if (argc < 1) return HEPU_E_ARG;
    if (argc > HEPU_EXEC_MAX_ARGC) return HEPU_E_ARG;
    if (!argv) return HEPU_E_ARG;
    for (int i = 0; i < argc; i++) {
        if (!argv[i]) return HEPU_E_ARG;
    }
    if (envc < 0 || envc > HEPU_EXEC_MAX_ENVC) return HEPU_E_ARG;
    if (envc > 0 && !envp) return HEPU_E_ARG;
    for (int i = 0; i < envc; i++) {
        if (!envp[i]) return HEPU_E_ARG;
    }

    /* 跨 switch 存活约束：user_process_switch 往返后，返回 trampoline
     * （user_switch.S: user_return_trampoline）只恢复 rsp / rbx / rbp / r12，
     * 不恢复 r13 / r14 / r15。因此跨 switch 之后仍要使用的 path 必须留在栈槽，
     * 不能被编译器提升到 r13 这类未被恢复的寄存器。原实现里 path 由大函数
     * 内联、自然落在栈上；拆分后本函数帧变小，编译器会把它放进 r13，
     * 一旦跨 switch 就被踩成用户镜像地址（P3-6 §5-3 实测 panic CR2=0x400003E7）。
     * volatile 强制每次使用都从栈槽重读。 */
    const char * volatile path_stk = path;

    int rc = uproc_exec_impl(path, argc, argv, envc, envp);

    if (!uproc_exec_log_quiet() || rc < 0) {
        vga_puts("[UPROC] exec path=");
        vga_puts(path_stk);
        vga_puts(" rc=");
        uproc64_put_dec(rc);
        vga_puts("\n");
    }
    return rc;
}

int hepu_exec(const char *path, int argc, const char *const argv[])
{
    return hepu_exec_env(path, argc, argv, 0, 0);
}

int hepu_exec_quiet(const char *path, int argc, const char *const argv[])
{
    g_uproc_exec_log_quiet++;
    int rc = hepu_exec(path, argc, argv);
    g_uproc_exec_log_quiet--;
    return rc;
}

/* 旧入口薄壳保留：无 argv 入参，argv[0]=path，失败口径由 hepu_exec 统一映射 */
int user_process_exec(const char *path)
{
    const char *argv[1];
    argv[0] = path;
    return hepu_exec(path, 1, argv);
}

int hepu_exec_static(const char *name, void (*entry)(void))
{
    if (!name || !name[0] || !entry) return HEPU_E_ARG;

    int pid = user_process_create(name, entry);
    int rc = (pid > 0) ? pid : HEPU_E_NOMEM;

    vga_puts("[UPROC] exec-static name=");
    vga_puts(name);
    vga_puts(" rc=");
    uproc64_put_dec(rc);
    vga_puts("\n");
    return rc;
}

/* V0.55.1: 这里曾有一个 16KB 的静态 user_stack, 但无任何代码引用它
 * (用户栈实际由 g_user_stack_phys + hepu_build_initial_stack 构建), 已移除。 */

/* 启动示例用户程序 */
void user_process_test(void)
{
    vga_puts("[USER64] Starting user process test (syscall)...\n");
    int pid = user_process_create("syscall_test", user_program_syscall_test);
    if (pid > 0) {
        vga_puts("[USER64] User process created, entering user mode...\n");
        /* 实际切换到用户态（IRETQ + 独立CR3） */
        user_process_switch(pid);
        /* 如果切换成功，不会返回到这里 */
        vga_puts("[USER64] WARNING: returned from user mode (should not happen)\n");
    }
}

/* ============================================================================
 * V0.13.46: 进程终止 API（随时中断/未响应强制结束）
 * ========================================================================== */
/* 回收隔离模式的地址空间（页帧、PT、PD、私有PDPT/PML4）；旧模式页表仍保留。幂等。 */
static void user_free_aspace(int idx)
{
    if (idx < 0 || idx >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[idx];
    if (!g_proc_isolated[idx] || !proc->page_table) return;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    if (uaspace_free_isolated(proc->page_table, cr3)) {
        proc->page_table = 0;
        g_proc_isolated[idx] = 0;
    }
}

/* 暂存 udesk 回退时不能立刻释放的地址空间/内核栈。 */
static void user_process_defer_aspace(uint64_t pml4, uint64_t kstack)
{
    uint64_t flags = spinlock_lock_irqsave(&g_deferred_aspace_lock);
    if (g_deferred_aspace_count >= DEFERRED_ASPACE_MAX) {
        vga_puts("[USER64] deferred aspace queue full, keeping resource\n");
    } else {
        int i = g_deferred_aspace_count++;
        g_deferred_aspace_pml4[i] = pml4;
        g_deferred_kernel_stack[i] = kstack;
    }
    spinlock_unlock_irqrestore(&g_deferred_aspace_lock, flags);
}

/* 新进程完整建好页表后再回收上一批桌面地址空间；此时 residentd 不再
 * 依赖旧页表的共享下层映射。 */
static void user_process_reap_deferred_aspace(void)
{
    uint64_t pml4[DEFERRED_ASPACE_MAX];
    uint64_t kstack[DEFERRED_ASPACE_MAX];
    int n;
    uint64_t flags = spinlock_lock_irqsave(&g_deferred_aspace_lock);
    n = g_deferred_aspace_count;
    g_deferred_aspace_count = 0;
    for (int i = 0; i < n; i++) {
        pml4[i] = g_deferred_aspace_pml4[i];
        kstack[i] = g_deferred_kernel_stack[i];
        g_deferred_aspace_pml4[i] = 0;
        g_deferred_kernel_stack[i] = 0;
    }
    spinlock_unlock_irqrestore(&g_deferred_aspace_lock, flags);

    for (int i = 0; i < n; i++) {
        if (pml4[i]) {
            uint64_t cr3;
            __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
            if (uaspace_free_isolated(pml4[i], cr3))
                vga_puts("[USER64] deferred desktop aspace reclaimed\n");
        }
        if (kstack[i]) pmm64_free_page(kstack[i]);
    }
}

/* 当前用户进程槽位（供 syscall 层选择该进程自己的 fd 表）；无则返回 -1 */
int user_process_get_current_slot(void)
{
    if (current_user_proc >= 0 && current_user_proc < MAX_USER_PROCS &&
        user_procs[current_user_proc].active) {
        return current_user_proc;
    }
    return -1;
}

/* 释放进程槽位资源 */
/* V0.57.3: clone 线程登记（sys_clone 调用） */
int user_process_clone_track(int thread_pid)
{
    int idx = current_user_proc;
    if (idx < 0 || idx >= MAX_USER_PROCS) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_proc_table_lock);
    g_pt_ref[idx]++;
    if (g_clone_thr_n[idx] < 8) {
        g_clone_thr_pid[idx][g_clone_thr_n[idx]++] = thread_pid;
    }
    uint32_t ref = g_pt_ref[idx];
    spinlock_unlock_irqrestore(&g_proc_table_lock, flags);
    vga_puts("[CLONE] thread registered, pt_ref=");
    vga_put_hex((uint64_t)ref);
    vga_puts("\n");
    return 0;
}

/* V0.65.2: clone 线程退出时归还共享页表引用。此前只有 track()，没有 untrack()，
 * g_pt_ref 只增不减；父进程退出时会把已经全部结束的线程误判为“仍存活”，
 * 保留整个地址空间。track/untrack 都放在进程表锁内，避免后续跨核 clone 记账竞态。 */
int user_process_clone_untrack(int owner, int thread_pid)
{
    if (owner < 0 || owner >= MAX_USER_PROCS) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_proc_table_lock);
    if (g_pt_ref[owner] > 0) g_pt_ref[owner]--;
    for (int i = 0; i < g_clone_thr_n[owner]; i++) {
        if (g_clone_thr_pid[owner][i] == thread_pid) {
            for (int j = i + 1; j < g_clone_thr_n[owner]; j++)
                g_clone_thr_pid[owner][j - 1] = g_clone_thr_pid[owner][j];
            g_clone_thr_n[owner]--;
            break;
        }
    }
    spinlock_unlock_irqrestore(&g_proc_table_lock, flags);
    return 0;
}

/* 当前进程还有几个活着的 clone 线程 */
int user_process_clone_refcount(void)
{
    int idx = current_user_proc;
    if (idx < 0 || idx >= MAX_USER_PROCS) return 0;
    return g_pt_ref[idx];
}

static void user_process_release(int idx)
{
    extern void syscall_fd_table_reset(int slot);
    extern void seccomp64_reset(int slot);
    extern int desk_udesk_exec_active(void);
    /* 桌面回退：udesk 的页表/内核栈不能在这里立刻还给 PMM。user_free_aspace
     * 会释放与内核共享的下层页表，紧接着 residentd 在 AP 上创建新页表时会
     * 复制到已释放的映射，首个 wallpaper memcpy 就 #PF。先把这一份资源挂到
     * 延迟回收槽，等 residentd 完整建好新进程后由 user_process_create 统一
     * 回收；正常进程退出仍走原来的立即释放路径。 */
    int keep_aspace = desk_udesk_exec_active();
    user_process_t *proc = &user_procs[idx];
    /* S1: 进程身份释放即清匿名 VMA（fork_child 也走这里，必须先于提前 return）。 */
    { extern void mm64_vma_clear_slot(int); mm64_vma_clear_slot(idx); }
    /* 前台 owner 必须跟随进程一起释放：正常 SYS_EXIT 在 syscall 层release，
     * 但 #PF 等异常走 user_return_cleanup，不经过 sys_exit；若这里不兜底，
     * 崩溃回退后 hpdesk 会看到前台仍被已死进程占用，首帧黑屏。 */
    { extern void desk_fb_owner_release(int); desk_fb_owner_release((int)proc->pid); }
    /* M67: 邮箱队列属于进程身份，退出即销毁；否则 PID 复用会把旧消息
     * 交给新进程，64 个队列槽也会被崩溃重启逐步耗尽。 */
    { extern int ipc64_queue_destroy(uint32_t); ipc64_queue_destroy((uint32_t)proc->pid); }
    { extern void shm64_release_pid(int); shm64_release_pid((int)proc->pid); }
    { extern void sysv_shm_release_pid(int); sysv_shm_release_pid((int)proc->pid); }
    /* SYS-06: fork 子进程的页表由 process64 的 fork 退出路径释放；
     * 这里只摘用户身份槽，避免把父/子共用的地址空间提前 free。 */
    if (proc->fork_child) {
        /* V0.65.2: fork 子进程也可能有未收尾的 clone 线程。此前这里直接
         * 释放 fork 槽位，线程仍留在 uthread 表里，之后会带着已释放的
         * 地址空间继续跑。必须先摘掉该 owner 的全部用户线程并清记账。 */
        { extern void uthread_clear_owner(int); uthread_clear_owner(idx); }
        g_clone_thr_n[idx] = 0;
        g_pt_ref[idx] = 0;
        user_process_fork_release(proc->pid);
        return;
    }
    syscall_fd_table_reset(idx);   /* 安全修复：槽位复用前清掉上一个进程遗留的 fd */
    seccomp64_reset(idx);          /* P0-4：槽位复用前清除 sandbox 模式，避免继承 */
    cred_cap_handles_release(&proc->cred);
    proc->cred = g_kernel_cred;    /* SEC-04: 槽位复用不得继承上一个进程的能力 */
    proc->cred.active = 1;
    user_va_release_slot(idx);     /* P1: 清该进程的 VA 区间账本与模块表/kbuf */
    { extern void uthread_clear_owner(int); uthread_clear_owner(idx); }
    if (g_pt_ref[idx] > 0) {
        /* V0.65.2: 父进程退出时 clone 线程可能还没来得及全部 thread_exit。
         * 上面 uthread_clear_owner(idx) 已把本进程的全部用户线程摘掉；当前
         * clone 线程保持同核亲和，不会在另一核继续跑。因此这里必须连同地址
         * 空间一起释放，不能只清 g_pt_ref 就把槽位放回池子 —— 否则新进程复用
         * 槽位时会踩到旧线程留下的用户栈/映射，实测表现为 logd 的
         * "STACK SMASHING DETECTED"。
         * 若未来开放 clone 跨核迁移，这里必须先做远端停机/IPI 握手。 */
        vga_puts("[CLONE] release with live refs, clear+free: ref=");
        vga_put_hex((uint64_t)g_pt_ref[idx]);
        vga_puts("\n");
        g_clone_thr_n[idx] = 0;
        g_pt_ref[idx] = 0;
    }
    if (!keep_aspace) {
        user_free_aspace(idx);
        if (proc->kernel_stack) {
            pmm64_free_page((uint64_t)proc->kernel_stack);
            proc->kernel_stack = 0;
        }
    } else {
        uint64_t deferred_pml4 = 0;
        if (g_proc_isolated[idx] && proc->page_table) {
            deferred_pml4 = proc->page_table;
            proc->page_table = 0;
            g_proc_isolated[idx] = 0;
        }
        {
            uint64_t deferred_stack = (uint64_t)proc->kernel_stack;
            proc->kernel_stack = 0;
            user_process_defer_aspace(deferred_pml4, deferred_stack);
        }
    }
    /* 页表保留（内核共享PML4，后续复用由create重建） */
    {
        uint64_t pt_flags = spinlock_lock_irqsave(&g_proc_table_lock);
        proc->active = 0;          /* SB-10: 放槽与 current 复位同在锁内 */
        proc->kill_requested = 0;
        proc->stdin_waiting = 0;
        proc->owner_cpu = -1;
        if (current_user_proc == idx) {
            g_current_user_proc[user_cpu_index()] = -1;
        }
        spinlock_unlock_irqrestore(&g_proc_table_lock, pt_flags);
    }
}

/* 是否有待强制终止的当前进程（IRQ截获点检查） */
int user_process_kill_pending(void)
{
    if (!user_process_in_user_mode()) return 0;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    return user_procs[current_user_proc].kill_requested ? 1 : 0;
}

/* V0.33: 记录当前进程的 FS_BASE（glibc 通过 prctl(ARCH_SET_FS) 设置线程指针）
 *
 * 除了记账，还要**立刻**把 MSR 写回去：
 *   系统调用返回用户态时，sysretq 不会恢复 FS_BASE —— 它不是被调用者保存的寄存器。
 *   如果这里只记账不写 MSR，用户态的 FS 指针就一直是 0，
 *   glibc 读 TLS（__ctype_init / __libc_setup_tls 都要读）直接踩空指针。
 *   （实测：static-PIE 的 glibc 在 __ctype_init 里写 0 地址而崩。）
 */
uint64_t user_process_get_fsbase(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    if (!user_procs[current_user_proc].active) return 0;
    return user_procs[current_user_proc].fsbase;
}

void user_process_set_fsbase(uint64_t base)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    if (!user_procs[current_user_proc].active) return;
    user_procs[current_user_proc].fsbase = base;
    /* 立即生效：写 IA32_FS_BASE */
    __asm__ volatile("wrmsr" : :
                     "c"(0xC0000100),
                     "a"((uint32_t)(base & 0xFFFFFFFFULL)),
                     "d"((uint32_t)(base >> 32)));
}

/* V0.33: TLS 预留区是否已映射（每进程一次） */
int user_process_tls_reserve_done(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 1;
    return user_procs[current_user_proc].tls_reserved;
}

void user_process_tls_reserve_mark(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_procs[current_user_proc].tls_reserved = 1;
}

/* V0.33: 当前用户进程的 brk（每进程独立）
 * 之前 sys_brk 用的是文件级 static 变量 —— 多进程共享同一个 break，
 * 一个进程 brk 上去，另一个进程的堆就被踩了。 */
uint64_t user_process_get_brk(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    if (!user_procs[current_user_proc].active) return 0;
    return user_procs[current_user_proc].brk_cur;
}

void user_process_set_brk(uint64_t brk)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    if (!user_procs[current_user_proc].active) return;
    user_procs[current_user_proc].brk_cur = brk;
}

/* V0.33: 当前用户进程的 ABI 类型（0=原生, 1=Linux兼容）
 * 系统调用翻译层按这个判定要不要走 Linux 号表 —— 按进程判定，不做全局开关。
 * 没有活动用户进程时返回 ENV_NATIVE（内核自身走原生 ABI）。 */
int user_process_current_env_type(void)
{
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return ENV_NATIVE;
    if (!user_procs[current_user_proc].active) return ENV_NATIVE;
    return user_procs[current_user_proc].env_type;
}

/* 获取当前用户进程PID（供任务管理器显示） */
int user_process_get_current_pid(void)
{
    if (current_user_proc >= 0 && user_procs[current_user_proc].active) {
        return user_procs[current_user_proc].pid;
    }
    return -1;
}

/* OPEN-04 / SEC-04: 安装器最小授权白名单。
 * 裸盘读写 / mkfs / reboot 高危闸口原本只放行 PID==0（内核上下文）。安装器是
 * 用户态唯一需要这些操作的程序: exec 时按可执行文件名精确匹配，把其 PID 记入
 * 本白名单；闸口复核时同时校验 PID 与进程名，避免槽位复用后误授权。不拆闸、不做
 * 全局 capability 放宽。 */
/* OPEN-04: 安装器唯一可信的规范绝对路径。
 * 根文件系统由 tools/make_hybrid_img.sh 写到 /bin/install64.elf, 启动器
 * (autostart) 也以该绝对路径 exec(串口证据: `run /bin/install64.elf`)。
 * 旧实现只取 basename 精确比对, 任意同名不同路径(如 /tmp/install64.elf)都会
 * 被误授高危白名单。改为规范绝对路径整串相等匹配: 必须 '/' 开头且逐字节等于
 * 白名单路径, 裸 basename / 相对路径 / 前缀同名(install64.elfx)一律拒绝。 */
#define INSTALLER_CANON_PATH "/bin/install64.elf"
static int g_installer_pid = -1;

static int installer_name_match(const char *path)
{
    if (!path || path[0] != '/') return 0;
    const char *p = path;
    const char *q = INSTALLER_CANON_PATH;
    while (*q) {
        if (*p != *q) return 0;
        p++; q++;
    }
    return *p == 0;   /* 长度必须相等, 拒绝前缀同名 */
}

void user_process_grant_installer(int pid)
{
    g_installer_pid = pid;
    /* SEC-04: 安装器不只靠 PID 白名单，显式拿到三项高危能力位 */
    user_process_grant_cap(pid, HEPU_PROC_CAP_RAW_DISK | HEPU_PROC_CAP_MKFS |
                                HEPU_PROC_CAP_REBOOT);
}

int user_process_is_installer(void)
{
    int idx = current_user_proc;
    if (idx < 0 || !user_procs[idx].active) return 0;
    if (user_procs[idx].pid != g_installer_pid) return 0;
    return installer_name_match(user_procs[idx].name);
}

/* OPEN-04: 协作式长任务心跳。看门狗按「距上次调度切换的连续时长」判未响应;
 * 安装器做整盘扇区拷贝是合法的长任务, 每批主动让出 CPU 时调本接口刷新计时,
 * 避免被误判成死循环。纯死循环(不发任何让出/系统调用)仍会被看门狗兜住。 */
void user_process_child_wait_begin(void)
{
    extern uint64_t g_kernel_tick64;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return;
    proc->child_waiting = 1;
    proc->start_tick = g_kernel_tick64;
}

void user_process_child_wait_end(void)
{
    extern uint64_t g_kernel_tick64;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return;
    proc->child_waiting = 0;
    proc->start_tick = g_kernel_tick64;
}

void user_process_heartbeat(void)
{
    extern uint64_t g_kernel_tick64;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[current_user_proc];
    if (proc->active) proc->start_tick = g_kernel_tick64;
}

/* 阻塞式 stdin 等待：交互 shell 等键盘是合法空闲，不是死循环。
 * 进入时打标记并刷新计时，看门狗在等待期间直接放行；取到键后清除。 */
void user_process_stdin_wait_begin(void)
{
    extern uint64_t g_kernel_tick64;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return;
    proc->stdin_waiting = 1;
    proc->start_tick = g_kernel_tick64;
}

void user_process_stdin_wait_end(void)
{
    extern uint64_t g_kernel_tick64;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return;
    proc->stdin_waiting = 0;
    proc->start_tick = g_kernel_tick64;
}

/* 用户进程数（active槽位数，供任务管理器） */
int user_process_count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active) n++;
    }
    return n;
}

/* 获取进程信息（供任务管理器绘制） */
int user_process_get_info(int idx, int *pid, char *name, int *running)
{
    if (idx < 0 || idx >= MAX_USER_PROCS) return -1;
    user_process_t *proc = &user_procs[idx];
    if (!proc->active) return -1;
    *pid = proc->pid;
    int i = 0;
    while (proc->name[i] && i < 30) { name[i] = proc->name[i]; i++; }
    name[i] = 0;
    *running = (current_user_proc == idx && user_process_in_user_mode()) ? 1 : 0;
    return 0;
}

/* 终止进程：pid 为 user_procs 的 pid（100+idx）
 * - 非当前运行进程：立即释放
 * - 当前运行进程（含未响应/死循环）：标记 kill_requested，由下一次IRQ截获强制退出 */
int user_process_kill(int pid)
{
    if (!user_proc_initialized) return -1;
    for (int i = 0; i < MAX_USER_PROCS; i++) {
        if (user_procs[i].active && user_procs[i].pid == pid) {
            /* OPEN-06: 目标在另一核用户态时，不能按“非当前进程”直接释放页表；
             * 只登记 kill_requested，由目标核的下一次 IRQ 截获并走强制退出。 */
            if (user_procs[i].owner_cpu >= 0 &&
                user_procs[i].owner_cpu != (int)user_cpu_index()) {
                user_procs[i].kill_requested = 1;
                vga_puts("[USER64] Cross-CPU kill requested for PID ");
                vga_put_hex(pid);
                vga_puts(" (owner=");
                vga_put_hex((uint64_t)user_procs[i].owner_cpu);
                vga_puts(")\n");
                return 0;
            }
            /* active 已置位但 owner 还没落核：用户进程正在 switch 前的
             * 窗口里，直接 release 会把它即将使用的页表拆掉。登记请求，
             * 等它进入用户态后的 IRQ/清理路径处理。 */
            if (user_procs[i].owner_cpu < 0) {
                user_procs[i].kill_requested = 1;
                vga_puts("[USER64] Kill requested for pending PID ");
                vga_put_hex(pid);
                vga_puts("\n");
                return 0;
            }
            if (user_process_in_user_mode() && current_user_proc == i) {
                /* 正在运行：请求强制终止，等IRQ截获 */
                user_procs[i].kill_requested = 1;
                vga_puts("[USER64] Kill requested for PID ");
                vga_put_hex(pid);
                vga_puts(" (will terminate at next IRQ)\n");
                return 0;
            }
            /* SYS-06: fork 子进程的页表归 process64 fork 退出路径，
             * 不能在这里 user_process_release(i) 直接 free。 */
            if (user_procs[i].fork_child) {
                user_procs[i].kill_requested = 1;
                vga_puts("[USER64] Kill requested for fork PID ");
                vga_put_hex(pid);
                vga_puts(" (will terminate at next IRQ)\n");
                return 0;
            }
            /* S3d-1: 非当前进程也可能正被同核 process64 调度器挂起（被抢占的
             * Calculator 等）。此时直接 user_process_release 会释放页表/栈，
             * 但 process64 PCB 仍可再次被调度：它带着已释放的地址空间恢复，
             * 且旧 g_proc64_user_slot 指向被复用给新应用（如 About）的槽，
             * 实测 About 在多任务 kill 后 RIP 落到指令中间（PANIC-00/0E）。
             * 与非当前跨核路径一致：只登记 kill_requested，等目标恢复执行后
             * 在下一个用户态 IRQ 截获点由 user_return_cleanup 释放。 */
            user_procs[i].kill_requested = 1;
            vga_puts("[USER64] Kill requested for PID ");
            vga_put_hex(pid);
            vga_puts(" (will terminate at next user IRQ)\n");
            return 0;
        }
    }
    return -1;
}

/* V0.13.46: 强制结束当前用户进程（Ctrl+Alt+K 快捷键路径） */
int user_process_kill_current(void)
{
    if (!user_process_in_user_mode()) return -1;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return -1;
    if (!user_procs[current_user_proc].active) return -1;
    user_procs[current_user_proc].kill_requested = 1;
    vga_puts("[USER64] Force-kill current process PID ");
    vga_put_hex((uint64_t)user_procs[current_user_proc].pid);
    vga_puts(" (Ctrl+Alt+K)\\n");
    return 0;
}

/* ============================================================================
 * V0.33: 用户态异常 —— 只终止「该进程」，不整机挂死
 *
 * 契约依据：OPEN_BUGS SEC-07「用户态异常只终止该进程、不再整机 hlt」。
 * 旧实现里 64 位异常处理统一 `while(1) hlt` —— 一个用户程序随便踩个非法地址，
 * 整机就死了。这条契约在 v0.13.68 就写下了，但 64 位这条路径没落地，
 * 结果是启动自检里的 glibc_test 一旦缺 syscall 就把整个启动流程带崩，
 * 系统根本进不了桌面。
 *
 * 语义：
 *   - 返回 1：已标记该进程终止，调用方负责把中断帧改写成「返回内核」的路径；
 *   - 返回 0：当前不在用户态（或没有活动用户进程），调用方按内核态异常处理。
 * ========================================================================== */
int user_process_fault_current(uint64_t vector)
{
    if (!user_process_in_user_mode()) return 0;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return 0;

    proc->kill_requested = 1;
    proc->faulted = 1;
    proc->fault_vector = vector;

    vga_puts("[USER64] User process ");
    vga_puts(proc->name);
    vga_puts(" (PID ");
    vga_put_hex((uint64_t)proc->pid);
    vga_puts(") terminated by exception, vector=");
    vga_put_hex(vector);
    vga_puts("\n");
    return 1;
}

/* V0.33 诊断: 用户态异常时回溯用户栈。
 *
 * 用途: 定位「谁跳到了野指针」——把栈上落在 Linux 兼容 PIE 装载区间
 * (0x50000000-0x60000000) 内的返回地址按序打印, 即可还原调用链,
 * 从而判断 0x202 这类小地址是哪个函数指针被错误调用。
 *
 * 遵循 BUG_FIX_GUIDELINES「证据优先」: 不猜测, 先拿调用链证据。
 * 仅在 HEPU_TRACE_LINUX_SYSCALL 诊断构建下编译, 默认内核不包含。 */
#ifdef HEPU_TRACE_LINUX_SYSCALL
void user_process_dump_user_stack(uint64_t pml4, uint64_t rsp)
{
    if (!pml4 || !rsp) return;
    vga_puts("\n  user stack trace (compat PIE ret addrs):\n");
    int shown = 0;
    for (int i = 0; i < 1024 && shown < 16; i++) {
        void *p = hepu_user_ptr(pml4, rsp + (uint64_t)i * 8);
        if (!p) break;            /* 栈页不可读 → 走到头了 */
        uint64_t v = *(uint64_t *)p;
        if (v >= 0x50000000ULL && v < 0x60000000ULL) {
            vga_puts("   sp+");
            vga_put_hex((uint64_t)i * 8);
            vga_puts(" = ");
            vga_put_hex(v);
            vga_puts("\n");
            shown++;
        }
    }
    if (!shown) vga_puts("   (no PIE-range return address found)\n");
}

/* V0.33 诊断: dump 故障点的用户指令字节。
 *
 * 用途：判断「rip 是否落在指令边界上」。
 *   - rip 落在多字节指令中间 ⇒ 控制流被破坏（栈/GOT/返回地址被改写）；
 *   - rip 正好是某条指令的起点 ⇒ 是那条指令本身触发的异常。
 * 这是区分「代码写错了」和「控制流跑飞了」的关键证据。
 */
#ifdef HEPU_TRACE_LINUX_SYSCALL
void user_process_dump_fault_bytes(uint64_t pml4, uint64_t rip)
{
    if (!pml4) return;
    uint8_t *p = (uint8_t *)hepu_user_ptr(pml4, rip);
    if (!p) { vga_puts("\n  fault bytes: unreadable\n"); return; }
    vga_puts("\n  fault bytes @");
    vga_put_hex(rip);
    vga_puts(": ");
    for (int i = 0; i < 16; i++) {
        vga_put_hex((uint64_t)p[i]);
        vga_puts(" ");
    }
    vga_puts("\n");
}
#endif

/* V0.33 诊断: dump glibc 的退出处理链（__exit_funcs 节点）。
 *
 * glibc 把 atexit/dtor 的函数指针用 pointer guard 混淆后存进 __exit_funcs，
 * 调用时再 ror17+xor 解混淆。崩溃时 r14 正是 __exit_funcs 链表头，
 * 于是可以直接看到「存进去的是什么」和「解出来的是什么」。
 *
 * 结构（实测自 glibc 2.36 反汇编）：
 *   exit_function_list { next@0, idx@8, fns[]@0x10 }
 *   exit_function      { flavor@0, fn@8, arg@0x10, dso@0x18 }  (步长 32)
 */
void user_process_dump_exit_list(uint64_t pml4, uint64_t list_head, uint64_t fs_base)
{
    if (!pml4 || !list_head) return;
    void *hp = hepu_user_ptr(pml4, list_head);
    if (!hp) { vga_puts("\n  exit list: head unreadable\n"); return; }
    uint64_t node = *(uint64_t *)hp;
    vga_puts("\n  exit list: head="); vga_put_hex(list_head);
    vga_puts(" node="); vga_put_hex(node);
    if (fs_base) {
        uint64_t *g = (uint64_t *)hepu_user_ptr(pml4, fs_base + 0x30);
        uint64_t *c = (uint64_t *)hepu_user_ptr(pml4, fs_base + 0x28);
        vga_puts("\n   tcb guard="); vga_put_hex(g ? *g : 0);
        vga_puts(" canary="); vga_put_hex(c ? *c : 0);
    }
    for (int i = 0; i < 4; i++) {
        uint64_t *e = (uint64_t *)hepu_user_ptr(pml4, node + 0x10 + (uint64_t)i * 32);
        if (!e) break;
        vga_puts("\n   entry["); vga_put_hex((uint64_t)i);
        vga_puts("] flavor="); vga_put_hex(e[0]);
        vga_puts(" fn="); vga_put_hex(e[1]);
        vga_puts(" arg="); vga_put_hex(e[2]);
    }
    vga_puts("\n");
}
#endif

/* V0.13.46: 未响应超时看门狗（10秒无返回即标记未响应）
 * 返回1表示触发强制终止；由vec40每1ms调用 */
int user_process_timeout_triggered(void)
{
    extern uint64_t g_kernel_tick64;
    if (!user_process_in_user_mode()) return 0;
    if (current_user_proc < 0 || current_user_proc >= MAX_USER_PROCS) return 0;
    user_process_t *proc = &user_procs[current_user_proc];
    if (!proc->active) return 0;
    /* 交互 shell 正在阻塞等键盘：持续刷新计时并跳过未响应判定。
     * 不这样做的话，任何超过 10 秒的输入等待都会被看门狗强杀。 */
    if (proc->stdin_waiting || proc->child_waiting) {
        proc->start_tick = g_kernel_tick64;
        return 0;
    }
    uint64_t run = g_kernel_tick64 - proc->start_tick;
    /* 阈值从 10 秒放到 60 秒，再放到 300 秒（M5-00）：
     * TCG 下 32 位 xash3d 加载 libLLVM-15（128MB）后，动态链接器在用户态
     * 做重定位可连续执行远超 60 秒且中间没有系统调用；60 秒阈值会把正常
     * 加载误杀。放宽到 300 秒兜底真正死循环；长系统调用返回前应调用
     * user_process_heartbeat() 刷新计时（见 sys_mmap）。 */
    if (run > 300000) {  /* 300秒 */
        if (!proc->kill_requested) {
            proc->kill_requested = 1;
            vga_puts("[USER64] WATCHDOG: PID ");
            vga_put_hex((uint64_t)proc->pid);
            vga_puts(" unresponsive, force terminating...\n");
            extern uint64_t g_last_user_rip;
            vga_puts("[WATCHDOG] stuck at RIP=");
            vga_put_hex(g_last_user_rip);
            vga_puts("\n");
        }
        return 1;
    }
    return 0;
}

/* 当前用户进程PID */
int user_process_current_pid(void)
{
    int idx = user_process_current_slot();
    if (idx >= 0 && idx < MAX_USER_PROCS && user_procs[idx].active) {
        return user_procs[idx].pid;
    }
    return -1;
}

/* /proc/self/stat 需要进程名。返回 0 成功，-1 表示当前没有用户进程。 */
int user_process_current_name(char *out, int cap)
{
    if (!out || cap <= 0) return -1;
    int idx = user_process_current_slot();
    if (idx < 0 || idx >= MAX_USER_PROCS || !user_procs[idx].active) return -1;
    int i = 0;
    while (i < cap - 1 && user_procs[idx].name[i]) { out[i] = user_procs[idx].name[i]; i++; }
    out[i] = 0;
    return 0;
}

int user_process_current_exe(char *out, int cap)
{
    if (!out || cap <= 0) return -1;
    int idx = user_process_current_slot();
    if (idx < 0 || idx >= MAX_USER_PROCS || !user_procs[idx].active) return -1;
    if (!user_procs[idx].exe_path[0]) return -1;
    int i = 0;
    while (i < cap - 1 && user_procs[idx].exe_path[i]) { out[i] = user_procs[idx].exe_path[i]; i++; }
    out[i] = 0;
    return i;
}

int user_process_current_cmdline(char *out, int cap)
{
    if (!out || cap <= 0) return -1;
    int idx = user_process_current_slot();
    if (idx < 0 || idx >= MAX_USER_PROCS || !user_procs[idx].active) return -1;
    int n = user_procs[idx].cmdline_len;
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) out[i] = user_procs[idx].cmdline[i];
    return n;
}

/* C6: /proc/self/status 需要当前进程的物理页计数与父进程号。 */
uint64_t user_process_current_mem_pages(void)
{
    int idx = user_process_current_slot();
    if (idx < 0 || idx >= MAX_USER_PROCS || !user_procs[idx].active) return 0;
    return user_procs[idx].mem_pages;
}

int user_process_current_ppid(void)
{
    int idx = user_process_current_slot();
    if (idx < 0 || idx >= MAX_USER_PROCS || !user_procs[idx].active) return 0;
    int p = user_procs[idx].parent_user_slot;
    if (p >= 0 && p < MAX_USER_PROCS && user_procs[p].active && user_procs[p].pid > 0)
        return user_procs[p].pid;
    return 0;
}

/* V0.13.46 验证用: 64位死循环用户程序（看门狗强制结束测试） */
void user_program_loop64(void)
{
    for (;;) {
        __asm__ volatile("pause");
    }
}

/* V0.13.46: 未响应进程强制退出清理（由 trampoline 调用，中断上下文）
 * 释放当前进程并恢复全局状态，随后进入桌面主循环 */
void user_process_force_exit_cleanup(void)
{
    if (current_user_proc >= 0 && current_user_proc < MAX_USER_PROCS &&
        user_procs[current_user_proc].active) {
        vga_puts("[USER64] Terminated unresponsive process PID ");
        vga_put_hex((uint64_t)user_procs[current_user_proc].pid);
        vga_puts("\n");
        user_procs[current_user_proc].in_user_mode = 0;
        user_procs[current_user_proc].saved_rsp = 0;
        user_procs[current_user_proc].saved_cr3 = 0;
        user_process_release(current_user_proc);
    }
    g_user_in_user_mode[user_cpu_index()] = 0;
    vga_puts("[USER64] Forced exit cleanup done, resuming desktop\n");
}
