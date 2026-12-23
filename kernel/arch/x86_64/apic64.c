/* ============================================================================
 * 赫普OS 64位 - APIC高级可编程中断控制器
 * 支持本地APIC、I/O APIC、中断路由
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

/* I/O端口读写 */
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t val);

/* APIC基地址（使用低规范地址0xF0000000，避免PML4第511项冲突） */
#define APIC_BASE_ADDR      0xF0000000  /* Local APIC虚拟地址 */
#define APIC_PHYS_ADDR      0xFEE00000  /* Local APIC物理地址 */

/* 外部函数 */
extern int vmm64_map_page(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
extern uint64_t vmm64_get_pml4(void);

#define PAGE_PRESENT    0x1
#define PAGE_WRITABLE   0x2

/* APIC寄存器偏移 */
#define APIC_ID             0x020  /* ID寄存器 */
#define APIC_VERSION        0x030  /* 版本寄存器 */
#define APIC_TPR            0x080  /* 任务优先级寄存器 */
#define APIC_EOI            0x0B0  /* 中断结束寄存器 */
#define APIC_LDR            0x0D0  /* 逻辑目标寄存器 */
#define APIC_DFR            0x0E0  /* 目标格式寄存器 */
#define APIC_SVR            0x0F0  /* 假中断向量寄存器 */
#define APIC_ISR_BASE       0x100  /* 中断服务寄存器基址 */
#define APIC_TMR_BASE       0x180  /* 触发模式寄存器基址 */
#define APIC_IRR_BASE       0x200  /* 中断请求寄存器基址 */
#define APIC_ESR            0x280  /* 错误状态寄存器 */
#define APIC_ICR_LOW        0x300  /* 中断命令寄存器低32位 */
#define APIC_ICR_HIGH       0x310  /* 中断命令寄存器高32位 */
#define APIC_LVT_TIMER      0x320  /* LVT定时器寄存器 */
#define APIC_LVT_THERMAL    0x330  /* LVT温度传感器寄存器 */
#define APIC_LVT_PERF       0x340  /* LVT性能监控寄存器 */
#define APIC_LVT_LINT0      0x350  /* LVT LINT0寄存器 */
#define APIC_LVT_LINT1      0x360  /* LVT LINT1寄存器 */
#define APIC_LVT_ERROR      0x370  /* LVT错误寄存器 */
#define APIC_TIMER_ICR      0x380  /* 定时器初始计数寄存器 */
#define APIC_TIMER_CCR      0x390  /* 定时器当前计数寄存器 */
#define APIC_TIMER_DCR      0x3E0  /* 定时器分频配置寄存器 */

/* I/O APIC基地址（低规范地址，紧跟APIC之后） */
#define IOAPIC_BASE_ADDR    0xF0001000  /* I/O APIC虚拟地址 */
#define IOAPIC_PHYS_ADDR    0xFEC00000  /* I/O APIC物理地址 */

/* I/O APIC寄存器 */
#define IOAPIC_REGSEL       0x00   /* 寄存器选择 */
#define IOAPIC_WINDOW       0x10   /* 数据窗口 */
#define IOAPIC_ID           0x00   /* ID寄存器 */
#define IOAPIC_VER          0x01   /* 版本寄存器 */
#define IOAPIC_ARB          0x02   /* 仲裁ID寄存器 */
#define IOAPIC_REDTBL_BASE  0x10   /* 重定向表基址 */

/* APIC寄存器读写 */
static inline uint32_t apic_read(uint32_t reg)
{
    /* V0.55.1: APIC_BASE_ADDR 是 int 字面量, int->指针在 64 位下行为依编译器而定
     * (可能符号扩展成 0xFFFFFFFFF0000000), 显式经 uintptr_t 零扩展。 */
    return *(volatile uint32_t *)(uintptr_t)((uintptr_t)APIC_BASE_ADDR + reg);
}

static inline void apic_write(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t *)(uintptr_t)((uintptr_t)APIC_BASE_ADDR + reg) = val;
}

/* I/O APIC寄存器读写 */
static inline uint32_t ioapic_read(uint32_t reg)
{
    *(volatile uint32_t *)(IOAPIC_BASE_ADDR + IOAPIC_REGSEL) = reg;
    return *(volatile uint32_t *)(IOAPIC_BASE_ADDR + IOAPIC_WINDOW);
}

static inline void ioapic_write(uint32_t reg, uint32_t val)
{
    *(volatile uint32_t *)(IOAPIC_BASE_ADDR + IOAPIC_REGSEL) = reg;
    *(volatile uint32_t *)(IOAPIC_BASE_ADDR + IOAPIC_WINDOW) = val;
}

/* MSR读写 */
static inline uint64_t rdmsr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val)
{
    uint32_t lo = (uint32_t)val;
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ volatile ("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
}

/* IA32_APIC_BASE MSR */
#define IA32_APIC_BASE_MSR  0x1B
#define APIC_BASE_ENABLE    (1 << 11)
#define APIC_BASE_BSP       (1 << 8)

/* SB-19: LAPIC 的 ID / 版本 / 初始化标志改成 per-CPU。
 * 之前是三个全局单值, BSP 初始化时写一次, AP 既读不到自己的 ID,
 * 也会把 BSP 的初始化状态当成自己的。这里每核一份, BSP 只写 0 号槽,
 * AP 由 apic64_enable_for_ap() 写本核槽。
 *
 * apic_mode 仍是全局的 —— 它是"整机用 PIC 还是 IOAPIC"这个系统级选择,
 * 由 BSP 单方面决定; 但 SB-19 之后的约定是 AP 绝不回写它。 */
#define APIC_PCPU_MAX 16
typedef struct {
    uint32_t id;          /* 本核 LAPIC ID (原始 8 位) */
    uint32_t version;     /* 本核 LAPIC 版本 */
    uint32_t initialized; /* 本核是否已完成 LAPIC enable */
    uint32_t tpr;         /* 本核最近一次写入的 TPR */
    uint32_t svr;         /* 本核最近一次写入的 SVR */
    uint32_t lvt_timer;   /* 本核最近一次写入的 LVT Timer */
} apic_pcpu_t;

static apic_pcpu_t apic_pcpu[APIC_PCPU_MAX];

static volatile int apic_mode = 0;  /* 0=PIC模式, 1=APIC模式（仅 BSP 写） */

/* LAPIC MMIO 页是否已映射。apic64_init() 之前读 0xF0000020 会 #PF
 * (实测 CR2=0xF0000020, PDPTe=0), 所以映射前一律不碰硬件。 */
static volatile int apic_mapped = 0;

/* 本核 LAPIC ID: 直读硬件寄存器。
 * PIC 模式下同样要读 —— 不能像旧代码那样回落到 BSP 的全局 apic_id,
 * 否则 AP 会误判成 CPU0 (smp_get_current_cpu 直接依赖本函数)。
 * 映射未建立时(启动早期 BSP)回落到已缓存的槽值, 避免 #PF。 */
static uint32_t apic_hw_id(void)
{
    if (!apic_mapped) return apic_pcpu[0].id;
    return (apic_read(APIC_ID) >> 24) & 0xFF;
}

/* 当前核在 per-CPU 表里的下标(用 LAPIC ID 直接映射) */
static int apic_cur_slot(void)
{
    uint32_t id = apic_hw_id();
    return (id < APIC_PCPU_MAX) ? (int)id : 0;
}
static int ioapic_available = 0;
static uint32_t ioapic_version = 0;
static uint32_t ioapic_max_redir = 0;

/* 函数原型 */
int apic64_enable_irq(uint8_t irq, uint8_t vector);
int apic64_disable_irq(uint8_t irq);

/* 静态页表用于映射高地址设备（APIC/IOAPIC） */
static uint64_t apic_pdpt[512] __attribute__((aligned(4096)));
static uint64_t apic_pd[512] __attribute__((aligned(4096)));
static uint64_t apic_pt[512] __attribute__((aligned(4096)));
static uint64_t ioapic_pd[512] __attribute__((aligned(4096)));
static uint64_t ioapic_pt[512] __attribute__((aligned(4096)));

/* 直接映射高地址（使用静态页表，避免动态分配） */
/* V0.55.1: 预留, 供将来高地址 LAPIC 映射使用 */
static __attribute__((unused)) void apic_map_high_address(uint64_t virt, uint64_t phys)
{
    vga_puts("[MAP] start\n");
    /* 读取CR3获取PML4 */
    uint64_t pml4_addr;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(pml4_addr));
    uint64_t *pml4 = (uint64_t *)pml4_addr;
    vga_puts("[MAP] cr3 read\n");

    uint64_t pml4_idx = (virt >> 39) & 0x1FF;
    uint64_t pdpt_idx = (virt >> 30) & 0x1FF;
    uint64_t pd_idx = (virt >> 21) & 0x1FF;
    uint64_t pt_idx = (virt >> 12) & 0x1FF;

    /* PML4 -> PDPT（不覆盖已有条目） */
    uint64_t *pdpt;
    if (pml4[pml4_idx] & 1) {
        pdpt = (uint64_t *)(pml4[pml4_idx] & ~0xFFF);
        vga_puts("[MAP] using existing PDPT\n");
    } else {
        pdpt = apic_pdpt;
        pml4[pml4_idx] = (uint64_t)pdpt | PAGE_PRESENT | PAGE_WRITABLE;
        vga_puts("[MAP] created new PDPT\n");
    }

    /* PDPT -> PD（不覆盖已有条目） */
    uint64_t *pd;
    vga_puts("[MAP] reading PDPT entry\n");
    if (pdpt[pdpt_idx] & 1) {
        pd = (uint64_t *)(pdpt[pdpt_idx] & ~0xFFF);
        vga_puts("[MAP] using existing PD\n");
    } else {
        pd = (virt == APIC_BASE_ADDR) ? apic_pd : ioapic_pd;
        pdpt[pdpt_idx] = (uint64_t)pd | PAGE_PRESENT | PAGE_WRITABLE;
        vga_puts("[MAP] created new PD\n");
    }

    /* PD -> PT（不覆盖已有条目） */
    uint64_t *pt;
    vga_puts("[MAP] reading PD entry\n");
    if (pd[pd_idx] & 1) {
        pt = (uint64_t *)(pd[pd_idx] & ~0xFFF);
        vga_puts("[MAP] using existing PT\n");
    } else {
        pt = (virt == APIC_BASE_ADDR) ? apic_pt : ioapic_pt;
        pd[pd_idx] = (uint64_t)pt | PAGE_PRESENT | PAGE_WRITABLE;
        vga_puts("[MAP] created new PT\n");
    }

    /* PT -> 物理页 */
    vga_puts("[MAP] setting PT entry\n");
    pt[pt_idx] = phys | PAGE_PRESENT | PAGE_WRITABLE;

    /* 刷新TLB */
    vga_puts("[MAP] flush TLB\n");
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
    vga_puts("[MAP] done\n");
}

/* 发送EOI（中断结束） */
void apic64_send_eoi(void)
{
    apic_write(APIC_EOI, 0);
}

/* 初始化本地APIC - PIC兼容模式（LINT0保持ExtINT，不切换IMCR） */
void apic64_init(void)
{
    /* 映射APIC和IOAPIC地址
       MMIO必须标记为Uncacheable（PCD=bit4|PWT=bit3），否则AP核可能
       从缓存读到BSP的LAPIC ID值，导致CPU识别错误。 */
    uint64_t pml4 = vmm64_get_pml4();
    if (pml4) {
        vmm64_map_page(pml4, APIC_BASE_ADDR, APIC_PHYS_ADDR,
                       PAGE_PRESENT | PAGE_WRITABLE | (1 << 4) | (1 << 3));
        vmm64_map_page(pml4, IOAPIC_BASE_ADDR, IOAPIC_PHYS_ADDR,
                       PAGE_PRESENT | PAGE_WRITABLE | (1 << 4) | (1 << 3));
        apic_mapped = 1;   /* SB-19: 之后才允许读 LAPIC MMIO */
    }

    /* 读取APIC ID和版本 —— SB-19: 写本核(BSP=0 号)槽, 不再写全局 */
    {
        int slot = apic_cur_slot();
        apic_pcpu[slot].id = apic_hw_id();
        apic_pcpu[slot].version = apic_read(APIC_VERSION) & 0xFF;
    }
    uint32_t apic_id = apic_pcpu[apic_cur_slot()].id;
    uint32_t apic_version = apic_pcpu[apic_cur_slot()].version;
    vga_puts("[APIC64] Local APIC ID=");
    char buf[8];
    int n = apic_id, i = 0;
    if (n == 0) buf[i++] = '0';
    while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
    buf[i] = 0;
    for (int j = 0; j < i / 2; j++) {
        char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
    }
    vga_puts(buf);
    vga_puts(" Ver=");
    vga_put_hex(apic_version);
    vga_puts("\n");

    /* 设置TPR=0（允许所有中断） */
    apic_write(APIC_TPR, 0);

    /* 设置SVR：启用APIC，spurious向量0xFF */
    apic_write(APIC_SVR, 0x1FF);

    /* 设置LVT错误：屏蔽（避免APIC内部错误触发中断） */
    apic_write(APIC_LVT_ERROR, 0x100FE);

    /* PIC兼容模式：LINT0保持默认ExtINT模式（PIC中断通道），不屏蔽
     * LINT1和TIMER屏蔽 */
    apic_write(APIC_LVT_LINT1, 0x10000);
    apic_write(APIC_LVT_TIMER, 0x10000);

    {
        int slot = apic_cur_slot();
        apic_pcpu[slot].initialized = 1;
        apic_pcpu[slot].tpr = 0;
        apic_pcpu[slot].svr = 0x1FF;
        apic_pcpu[slot].lvt_timer = 0x10000;
    }
    apic_mode = 0;  /* PIC模式（仅 BSP 写） */
    ioapic_available = 0;
    vga_puts("[APIC64] Local APIC initialized (PIC compatible mode)\n");
}

/* 设置I/O APIC中断重定向 */
int apic64_set_irq_redirect(uint8_t irq, uint8_t vector, uint8_t delivery_mode,
                              uint8_t dest_mode, uint8_t polarity,
                              uint8_t trigger_mode, uint8_t dest_id)
{
    if (!ioapic_available) return -1;
    if (irq > ioapic_max_redir) return -1;

    uint32_t low = vector |
                   (delivery_mode << 8) |
                   (dest_mode << 11) |
                   (polarity << 13) |
                   (trigger_mode << 15);
    uint32_t high = dest_id << 24;

    ioapic_write(IOAPIC_REDTBL_BASE + irq * 2, low);
    ioapic_write(IOAPIC_REDTBL_BASE + irq * 2 + 1, high);

    return 0;
}

/* 启用IRQ */
int apic64_enable_irq(uint8_t irq, uint8_t vector)
{
    if (!ioapic_available) return -1;
    /* 固定投递模式、物理目标、高电平有效、边沿触发、目标CPU0 */
    return apic64_set_irq_redirect(irq, vector, 0, 0, 0, 0, apic_hw_id());
}

/* 禁用IRQ */
int apic64_disable_irq(uint8_t irq)
{
    if (!ioapic_available) return -1;
    if (irq > ioapic_max_redir) return -1;

    uint32_t low = ioapic_read(IOAPIC_REDTBL_BASE + irq * 2);
    low |= 0x10000;  /* 设置屏蔽位 */
    ioapic_write(IOAPIC_REDTBL_BASE + irq * 2, low);

    return 0;
}

/* 获取APIC ID
   注意：必须直接读取LAPIC硬件寄存器，而不是返回全局变量，
   否则SMP下所有AP核都会读到BSP初始化时的0，误认为自己是CPU0。
   每个CPU读取本地LAPIC（0xF0000020）得到自己的真实ID。 */
uint32_t apic64_get_tpr(void)
{
    return apic_read(APIC_TPR) & 0xFF;
}

void apic64_set_tpr(uint32_t v)
{
    apic_write(APIC_TPR, v & 0xFF);
}

uint32_t apic64_get_id(void)
{
    /* SB-19: 任何模式下都直读本核 LAPIC ID 寄存器。
     * 旧版在 PIC 模式下回落到 BSP 的全局 apic_id, 于是 AP 也报 0,
     * 所有 per-CPU 下标全部塌到 0 号槽。 */
    return apic_hw_id();
}

/* 检查APIC是否已初始化 —— 按本核判断(旧版返回 BSP 的全局标志) */
int apic64_is_initialized(void)
{
    return apic_pcpu[apic_cur_slot()].initialized;
}

/* SB-19: 读取指定核的 LAPIC 状态快照。返回 0 成功, -1 下标越界。
 * 供诊断使用 —— 各核 ID/版本/初始化/TPR/SVR/LVT 都能按核区分。 */
int apic64_get_pcpu_state(int cpu, apic_pcpu_t *out)
{
    if (!out || cpu < 0 || cpu >= APIC_PCPU_MAX) return -1;
    *out = apic_pcpu[cpu];
    return 0;
}

/* SB-19: 轻量 getter —— 调用方(如 smp.c 的 AP 启动路径)自己做串口输出,
 * 这里只提供按核查值, 避免 apic64 依赖某个特定的打印实现。 */
uint32_t apic64_pcpu_id(int cpu)
{
    if (cpu < 0 || cpu >= APIC_PCPU_MAX) return 0;
    return apic_pcpu[cpu].id;
}

uint32_t apic64_pcpu_version(int cpu)
{
    if (cpu < 0 || cpu >= APIC_PCPU_MAX) return 0;
    return apic_pcpu[cpu].version;
}

/* SB-19: 把全部已初始化核的 LAPIC 状态打到串口(启动期诊断, 仅 BSP 上下文调用) */
void apic64_dump_pcpu(void)
{
    extern void sb18_serial_puts(const char *s);
    extern void sb18_serial_hex(uint64_t v);
    for (int i = 0; i < APIC_PCPU_MAX; i++) {
        if (!apic_pcpu[i].initialized) continue;
        sb18_serial_puts("[APIC] cpu=");
        sb18_serial_hex((uint64_t)i);
        sb18_serial_puts(" id=");
        sb18_serial_hex((uint64_t)apic_pcpu[i].id);
        sb18_serial_puts(" ver=");
        sb18_serial_hex((uint64_t)apic_pcpu[i].version);
        sb18_serial_puts(" tpr=");
        sb18_serial_hex((uint64_t)apic_pcpu[i].tpr);
        sb18_serial_puts(" svr=");
        sb18_serial_hex((uint64_t)apic_pcpu[i].svr);
        sb18_serial_puts(" lvt=");
        sb18_serial_hex((uint64_t)apic_pcpu[i].lvt_timer);
        sb18_serial_puts("\n");
    }
}

/* 检查I/O APIC是否可用 */
int apic64_ioapic_available(void)
{
    return ioapic_available;
}

/* 检查当前是否为APIC模式 */
int apic64_is_apic_mode(void)
{
    return apic_mode;
}

/* 通过IMCR切换中断模式（0=PIC, 1=APIC） */
static void imcr_set_mode(int apic_mode)
{
    /* IMCR寄存器选择 */
    outb(0x22, 0x00);
    /* 写入模式值 */
    outb(0x23, apic_mode ? 0x01 : 0x00);
}

/* 初始化I/O APIC */
static void ioapic_init(void)
{
    /* 读取I/O APIC ID */
    uint32_t ioapic_id = (ioapic_read(IOAPIC_ID) >> 24) & 0xFF;
    /* 读取版本 */
    ioapic_version = ioapic_read(IOAPIC_VER) & 0xFF;
    /* 最大重定向条目数 */
    ioapic_max_redir = (ioapic_read(IOAPIC_VER) >> 16) & 0xFF;

    vga_puts("[IOAPIC] ID=");
    char buf[8];
    int n = ioapic_id, i = 0;
    if (n == 0) buf[i++] = '0';
    while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
    buf[i] = 0;
    vga_puts(buf);
    vga_puts(" Ver=");
    vga_put_hex(ioapic_version);
    vga_puts(" MaxRedir=");
    n = ioapic_max_redir + 1; i = 0;
    if (n == 0) buf[i++] = '0';
    while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
    buf[i] = 0;
    vga_puts(buf);
    vga_puts("\n");

    /* 屏蔽所有中断（先全部屏蔽，再逐个启用） */
    for (int irq = 0; (uint32_t)irq <= ioapic_max_redir; irq++) {
        ioapic_write(IOAPIC_REDTBL_BASE + irq * 2, 0x10000);  /* 屏蔽位 */
        ioapic_write(IOAPIC_REDTBL_BASE + irq * 2 + 1, 0);
    }

    ioapic_available = 1;
    vga_puts("[IOAPIC] Initialized\n");
}

/* 切换到纯APIC模式（IMCR + I/O APIC重定向） */
int apic64_switch_to_apic_mode(void)
{
    /* SB-19: 按本核判断, 不再看 BSP 的全局标志 */
    if (!apic_pcpu[apic_cur_slot()].initialized) {
        vga_puts("[APIC] ERROR: Local APIC not initialized\n");
        return -1;
    }

    vga_puts("[APIC] Switching to pure APIC mode...\n");

    /* 1. 初始化I/O APIC */
    ioapic_init();
    if (!ioapic_available) {
        vga_puts("[APIC] ERROR: I/O APIC init failed\n");
        return -1;
    }

    /* 2. 屏蔽PIC（所有中断） */
    outb(0x21, 0xFF);  /* 主PIC全部屏蔽 */
    outb(0xA1, 0xFF);  /* 从PIC全部屏蔽 */

    /* 3. 通过IMCR切换到APIC模式 */
    imcr_set_mode(1);

    /* 4. 配置关键中断重定向。
       注意：enable_irq 的第一个参数是 IOAPIC 引脚（= GSI），不是 ISA IRQ。
       必须经 MADT 中断源覆盖翻译，否则在 QEMU 上 PIT(ISA IRQ0 被覆盖到
       GSI 2) 会被错误配到 pin 0，中断永远不投递，桌面渲染计时冻结。 */
    extern int acpi_irq_to_gsi(int irq);
    /* PIT -> vector 32 (0x20) */
    apic64_enable_irq((uint8_t)acpi_irq_to_gsi(0), 0x20);
    /* 键盘 -> vector 33 (0x21) */
    apic64_enable_irq((uint8_t)acpi_irq_to_gsi(1), 0x21);
    /* COM1 串口 -> vector 36 (0x24) */
    apic64_enable_irq((uint8_t)acpi_irq_to_gsi(4), 0x24);
    /* IRQ2: 级联（通常不需要） */
    /* PS/2鼠标 -> vector 44 (0x2C) */
    if (ioapic_max_redir >= 12) {
        apic64_enable_irq((uint8_t)acpi_irq_to_gsi(12), 0x2C);
    }

    /* 5. 设置LINT0为固定投递模式（不再使用ExtINT/PIC通道） */
    apic_write(APIC_LVT_LINT0, 0x10000);  /* 屏蔽LINT0 */

    apic_mode = 1;  /* APIC模式 */
    vga_puts("[APIC] Switched to pure APIC mode\n");
    return 0;
}

/* ============================================================================
 * IPI（处理器间中断）发送 - V0.10.142
 * ========================================================================== */

/* 发送INIT IPI到指定APIC ID */
void apic64_send_init(uint32_t apic_id)
{
    vga_puts("[APIC] send INIT to CPU ");
    vga_put_hex(apic_id);
    vga_puts("\n");

    /* 设置目标APIC ID */
    apic_write(APIC_ICR_HIGH, apic_id << 24);

    /* 发送INIT IPI：delivery mode=5(INIT), level=1(assert), trigger=0(edge) */
    apic_write(APIC_ICR_LOW, (5 << 8) | (1 << 14) | (1 << 15));

    vga_puts("[APIC] INIT sent\n");
}

/* 发送STARTUP IPI到指定APIC ID */
void apic64_send_startup(uint32_t apic_id, uint8_t vector)
{
    vga_puts("[APIC] send STARTUP vector=");
    vga_put_hex(vector);
    vga_puts(" to CPU ");
    vga_put_hex(apic_id);
    vga_puts("\n");

    /* 设置目标APIC ID */
    apic_write(APIC_ICR_HIGH, apic_id << 24);

    /* 发送STARTUP IPI：delivery mode=6(STARTUP), vector=页框号 */
    apic_write(APIC_ICR_LOW, (6 << 8) | vector);

    vga_puts("[APIC] STARTUP sent\n");
}

/* 发送通用IPI到指定APIC ID（固定投递模式） */
void apic64_send_ipi(uint32_t apic_id, uint8_t vector)
{
    /* 设置目标APIC ID */
    apic_write(APIC_ICR_HIGH, apic_id << 24);

    /* 发送固定投递IPI：delivery mode=0(Fixed), level=1(assert), trigger=0(edge) */
    apic_write(APIC_ICR_LOW, (0 << 8) | (1 << 14) | vector);
}

/* 发送IPI到所有CPU（包括自己，广播模式） */
void apic64_send_ipi_all(uint8_t vector)
{
    /* 目标字段：11 = 所有CPU（包括自己） */
    apic_write(APIC_ICR_HIGH, 0xFF << 24);

    /* 发送固定投递IPI */
    apic_write(APIC_ICR_LOW, (0 << 8) | (1 << 14) | (3 << 18) | vector);
}

/* 发送IPI到所有其他CPU（不包括自己） */
void apic64_send_ipi_others(uint8_t vector)
{
    /* 目标字段：10 = 所有其他CPU */
    apic_write(APIC_ICR_HIGH, 0xFF << 24);

    /* 发送固定投递IPI，destination shorthand=2(others) */
    apic_write(APIC_ICR_LOW, (0 << 8) | (1 << 14) | (2 << 18) | vector);
}

/* APIC定时器向量 */
#define APIC_TIMER_VECTOR 0x40

/* 为当前AP核启用其本地APIC（SVR的软件使能位是per-CPU的，BSP的
   apic64_init() 不会启用AP核的LAPIC）。AP核在启动定时器前必须调用，
   否则LAPIC定时器不投递中断。 */
void apic64_enable_for_ap(void)
{
    /* 设置TPR=0（允许所有优先级中断） */
    apic_write(APIC_TPR, 0);

    /* 设置SVR：bit8=1 启用本地APIC，spurious向量0xFF */
    apic_write(APIC_SVR, 0x1FF);

    /* LVT错误屏蔽，避免APIC内部错误触发异常 */
    apic_write(APIC_LVT_ERROR, 0x100FE);

    /* 清掉可能存在的错误状态（写ESR再读） */
    apic_write(0x280, 0);
    (void)apic_read(0x280);

    /* SB-19: 只写本核槽 —— 读自己的 ID/版本, 记下自己的 TPR/SVR/LVT。
     * 绝不回写 apic_mode / apic_initialized 这类系统级全局。 */
    {
        int slot = apic_cur_slot();
        apic_pcpu[slot].id = apic_hw_id();
        apic_pcpu[slot].version = apic_read(APIC_VERSION) & 0xFF;
        apic_pcpu[slot].initialized = 1;
        apic_pcpu[slot].tpr = 0;
        apic_pcpu[slot].svr = 0x1FF;
        apic_pcpu[slot].lvt_timer = apic_read(APIC_LVT_TIMER);

    }
}

/* 校准窗口长度（毫秒）。基准是 PIT channel 0 的软件 tick（1ms/tick，
   由 1193182Hz 晶体分频得到，已确认精确）。窗口越长，tick 对齐抖动占比越小。 */
#define CAL_WINDOW_MS  50

/* 校准结果：LAPIC 定时器在 DCR=16 分频下的实际计数频率（Hz），0=未校准。
   BSP 校准后 AP 核直接复用，无需各自再测。 */
static uint32_t g_apic_timer_hz = 0;
/* 校准基准来源：0=未校准 1=HPET 主计数器 2=PIT ch2 门控 3=PIT ch0 tick */
static int g_calib_source = 0;

/* 启动期校准：用 PIT channel 0 的软件 tick 测量 LAPIC 在 16 分频下的实际
 * 计数频率。替代历史硬编码 ICR=6250——旧魔数假设 100MHz 总线，QEMU 实测
 * 总线约 400MHz 致 tick 漂移到约 4kHz，KVM/真机可漂移至 40kHz。
 * 返回 0 成功，-1 失败（调用方回退保守值）。
 * V0.54.12(R4): 早期版本用 PIT ch2 GATE2/OUT2 门控，QEMU 下该门控窗口与
 * 1193182Hz 假设不一致（实测窗口约 1.6 倍），校准高估 1.6 倍；改用 channel 0
 * 软件 tick 并对齐边界，中断保持使能（channel-0 中断不影响 LAPIC 自由计数）。 */
static int apic64_calibrate_timer_inner(void);

/* V0.58.4: 校准窗口靠 PIT tick 推进，而 PIT 中断只有在 IF=1 时才投递。
 * 启动早期这份代码由 smp_init 调用，调用方可能仍处于 cli 状态 —— 此时
 * 等待循环里的 pit64_get_ticks() 永远不动，必然超时失败，于是退回
 * ICR=6250，tick 频率漂移数倍，用户态调度 tick 随之失效（表现为 clone 测试
 * 偶发 child never ran）。这里显式开中断等完窗口，再恢复调用方原来的 IF。 */
static int apic64_calibrate_timer(void)
{
    uint64_t iflags;
    __asm__ volatile("pushfq\n\tpopq %0" : "=r"(iflags) :: "memory");
    __asm__ volatile("sti" ::: "memory");
    int rc = apic64_calibrate_timer_inner();
    if (!(iflags & 0x200ULL)) __asm__ volatile("cli" ::: "memory");
    return rc;
}

/* OBS-01 根因修复：PIT 通道 2 门控测窗口。
 *
 * 原来校准靠 pit64_get_ticks() 推进 —— 那是一条「等 PIT 中断送达」的路径。
 * 而启动早期已经切到纯 APIC 模式、IOAPIC 重定向表还没配好，PIT 的 IRQ0
 * 在某些启动里根本投递不进来 → tick 不走 → 校准必然失败（回归里的 timercal）。
 *
 * PIT ch2 门控不需要中断：把 ch2 配成 mode0 写一个计数值，硬件按
 * 1.193182 MHz 递减，读 0x42 就知道过了多久。用它当基准，校准与中断投递解耦。
 */
#define PIT_BASE_HZ 1193182ULL

/* ---- HPET 自由主计数器（首选校准基准）-------------------------------------
 * ACPI 枚举到 HPET 时（见 acpi.c），用其主计数器做时间基准：CFG_ENABLE 后计数器
 * 按能力寄存器给出的周期（fs/tick）单调递增，纯 MMIO 轮询，既不依赖中断投递
 * （启动早期 IOAPIC 重定向未必就绪），也不依赖 PIT ch2 的门控/回卷语义。
 * 这里只读计数器做校准基准，不安装 HPET 周期定时器驱动。 */
#define HPET_VBASE        0xF0002000UL
#define HPET_ID           0x000
#define HPET_CFG          0x010
#define HPET_COUNTER      0x0F0
#define HPET_CFG_ENABLE   0x1

static int      g_hpet_mapped = 0;
static uint64_t g_hpet_period_fs = 0;
static int      g_hpet_tick_armed = 0;
static int      hpet64_primary_tick_init(void);

static uint32_t hpet_read32(uint64_t reg)
{
    return *(volatile uint32_t *)(uintptr_t)(HPET_VBASE + reg);
}

static void hpet_write32(uint64_t reg, uint32_t v)
{
    *(volatile uint32_t *)(uintptr_t)(HPET_VBASE + reg) = v;
}

static uint64_t hpet_read_counter(void)
{
    uint32_t lo = hpet_read32(HPET_COUNTER);
    uint32_t hi = hpet_read32(HPET_COUNTER + 4);
    return (uint64_t)lo | ((uint64_t)hi << 32);
}

/* 对外暴露 HPET 自由计数器换算的毫秒时钟。
 *
 * 为什么需要它：LAPIC/HPET 的周期中断在 TCG（无 KVM）下会丢 tick —— 中断
 * 合并时 IRQ 不排队，handler 少跑几次，g_kernel_tick64 就比真实时间慢。
 * 实测 1kHz 配置在 QEMU TCG 下只有 ~227Hz，sleep(10) 实际过了 22 秒。
 * HPET 主计数器是纯 MMIO 自由计数器，读数不受中断投递影响，用它做时间基准
 * 才和墙钟一致。 */
static int hpet_calib_init(void);

static uint64_t g_tsc_per_ms = 0;

static inline uint64_t rdtsc64(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* TSC 时间源：启动时用 HPET 窗口标定 g_tsc_per_ms，之后纯 rdtsc 换算。
 * 调用方（pit64_get_ticks）原本依赖中断计数，TCG 下会丢 tick；TSC 不会。 */
/* PIT ch2 是无中断依赖的门控基准：HPET 校准不可用时用 20ms 窗口标定 TSC，
 * 保证 pit64_get_ms() 在纯 APIC + 无 HPET/中断不投递的 QEMU 配置下仍有单调时钟。 */
static uint16_t pit2_read_count(void);
static void tsc64_calibrate_via_pit2_once(void)
{
    const uint64_t window_ms = 20ULL;
    uint64_t count = (PIT_BASE_HZ * window_ms) / 1000ULL;
    if (count > 65535ULL) count = 65535ULL;
    if (count < 4ULL) count = 4ULL;
    uint8_t p61;
    __asm__ volatile("inb $0x61, %0" : "=a"(p61));
    __asm__ volatile("outb %0, $0x61" :: "a"((uint8_t)((p61 & (uint8_t)~0x02) | 0x01)));
    __asm__ volatile("outb %0, $0x43" :: "a"((uint8_t)0xB0));
    __asm__ volatile("outb %0, $0x42" :: "a"((uint8_t)(count & 0xFFULL)));
    __asm__ volatile("outb %0, $0x42" :: "a"((uint8_t)((count >> 8) & 0xFFULL)));
    for (int i = 0; i < 8; i++) { uint8_t d; __asm__ volatile("inb $0x61, %0" : "=a"(d)); }
    uint64_t t0 = rdtsc64();
    uint16_t prev = pit2_read_count();
    uint64_t spin = 0;
    for (;;) {
        uint16_t cur = pit2_read_count();
        if (cur == 0 || cur > prev) break;
        prev = cur;
        if (++spin > 4000000ULL) { __asm__ volatile("outb %0, $0x61" :: "a"(p61)); return; }
        __asm__ volatile("pause" ::: "memory");
    }
    uint64_t t1 = rdtsc64();
    __asm__ volatile("outb %0, $0x61" :: "a"(p61));
    if (t1 > t0) {
        uint64_t per_ms = (t1 - t0) / window_ms;
        if (per_ms > 1000ULL && per_ms < 1000000000ULL) g_tsc_per_ms = per_ms;
    }
}

uint64_t tsc64_get_ms(void)
{
    if (!g_tsc_per_ms) {
        static volatile int tried = 0;
        if (!tried) {
            tried = 1;
            tsc64_calibrate_via_pit2_once();
        }
        if (!g_tsc_per_ms) return 0;
    }
    return rdtsc64() / g_tsc_per_ms;
}

uint64_t hpet64_get_ms(void)
{
    static int ready = -1;
    if (ready < 0) ready = (hpet_calib_init() == 0) ? 1 : 0;
    if (!ready) return 0;
    uint64_t c = hpet_read_counter();
    uint64_t fs = c * g_hpet_period_fs;      /* 飞秒 */
    return fs / 1000000000000ULL;            /* -> 毫秒 */
}

static int hpet_calib_init(void)
{
    extern int acpi_hpet_present;
    extern uint64_t acpi_hpet_base_phys;
    if (!acpi_hpet_present || !acpi_hpet_base_phys) return -1;
    if (!g_hpet_mapped) {
        uint64_t pml4 = vmm64_get_pml4();
        if (!pml4) return -1;
        /* MMIO 标记 Uncacheable（PCD=bit4|PWT=bit3），与 APIC/IOAPIC 一致 */
        if (vmm64_map_page(pml4, HPET_VBASE, acpi_hpet_base_phys,
                           PAGE_PRESENT | PAGE_WRITABLE | (1 << 4) | (1 << 3)) != 0)
            return -1;
        g_hpet_mapped = 1;
    }
    /* HPET_ID 高 32 位 = 主计数器时钟周期（飞秒/tick） */
    g_hpet_period_fs = (uint64_t)hpet_read32(HPET_ID + 4);
    if (g_hpet_period_fs == 0 || g_hpet_period_fs > 1000000000ULL) return -1;
    hpet_write32(HPET_CFG, hpet_read32(HPET_CFG) | HPET_CFG_ENABLE);
    return 0;
}

/* 用 HPET 主计数器量出 APIC timer 在 window_ms 内的递减量，换算成 Hz。
 * 返回 0 成功并写 *hz_out；-1 表示 HPET 不可用/计数器停滞/CCR 未递减/数值越界。 */
static int apic64_calibrate_via_hpet(uint64_t window_ms, uint64_t *hz_out)
{
    if (hpet_calib_init() != 0) return -1;

    /* LAPIC 定时器：一次性、最大初值、DCR=16；LVT 屏蔽但 CCR 照常递减 */
    apic_write(APIC_TIMER_DCR, 0x3);
    apic_write(APIC_LVT_TIMER, APIC_TIMER_VECTOR | 0x10000);
    apic_write(APIC_TIMER_ICR, 0xFFFFFFFFu);

    uint64_t c0 = hpet_read_counter();
    uint64_t tsc0 = rdtsc64();
    uint32_t ccr_start = apic_read(APIC_TIMER_CCR);

    /* 目标 tick 数：window_ms 毫秒换算成 fs（1ms = 1e12 fs），再除以每 tick 的 fs */
    uint64_t target = window_ms * 1000000000000ULL / g_hpet_period_fs;
    if (target < 16ULL) target = 16ULL;

    uint64_t spin = 0, c1 = c0;
    while (c1 - c0 < target) {
        c1 = hpet_read_counter();
        if (++spin > 4000000ULL) {
            vga_puts("[APIC] hpet: counter stalled w=");
            vga_put_hex(window_ms);
            vga_puts("ms\n");
            return -1;
        }
        __asm__ volatile("pause" ::: "memory");
    }

    uint64_t tsc1 = rdtsc64();
    /* 同一窗口顺便标定 TSC：TSC 是 CPU 寄存器，任何 CR3 / 中断态都能读，
     * 不像 HPET 需要内核页表里的 MMIO 映射。后面时间源就走 TSC。 */
    if (tsc1 > tsc0 && window_ms) {
        uint64_t per_ms = (tsc1 - tsc0) / window_ms;
        if (per_ms > 1000ULL) g_tsc_per_ms = per_ms;
    }
    uint32_t ccr_end = apic_read(APIC_TIMER_CCR);
    uint32_t ticks = ccr_start - ccr_end;
    if (ticks == 0) {
        vga_puts("[APIC] hpet: CCR no-decay w=");
        vga_put_hex(window_ms);
        vga_puts("ms\n");
        return -1;
    }
    uint64_t hpet_hz = 1000000000000000ULL / g_hpet_period_fs;
    if (hpet_hz == 0) return -1;
    /* hz = APIC ticks / HPET elapsed seconds = ticks * hpet_hz / hpet_delta。
       不能先乘 1e15 再除：ticks*1e15 会溢出 64 位。 */
    uint64_t hz = (uint64_t)ticks * hpet_hz / (c1 - c0);
    if (hz < 500000ULL || hz > 100000000ULL) {
        vga_puts("[APIC] hpet: hz-oob w=");
        vga_put_hex(window_ms);
        vga_puts(" tgt="); vga_put_hex(target);
        vga_puts(" c0="); vga_put_hex(c0);
        vga_puts(" c1="); vga_put_hex(c1);
        vga_puts(" delta="); vga_put_hex(c1 - c0);
        vga_puts(" ticks="); vga_put_hex(ticks);
        vga_puts(" period="); vga_put_hex(g_hpet_period_fs);
        vga_puts(" hz="); vga_put_hex(hz);
        vga_puts("\n");
        return -1;
    }
    *hz_out = hz;
    return 0;
}

/* 读 PIT ch2 当前计数值（16 位）。
 *
 * 8254 规范：读计数器前必须先发「计数器锁存命令」冻结一份快照，再分低/高
 * 字节读出。控制字格式：通道选择(bit7-6)=10b(ch2)，锁存(bit5-4)=00b → 0x80。
 * 不发锁存时，低、高字节取自两个不同时刻的活计数器值；当计数恰好在两次读之间
 * 跨 256 边界（如 0x0100→0x00FF），会拼出假 0x0000。one-shot 等待循环据此
 * 提前退出，测量窗口被截短，APIC 递减量被高估数倍，校准必然落在合理区间外。 */
static uint16_t pit2_read_count(void)
{
    uint8_t lo, hi;
    __asm__ volatile("outb %0, $0x43" :: "a"((uint8_t)0x80));
    __asm__ volatile("inb $0x42, %0" : "=a"(lo));
    __asm__ volatile("inb $0x42, %0" : "=a"(hi));
    return (uint16_t)((uint16_t)lo | ((uint16_t)hi << 8));
}

/* 用 ch2 门控量出 APIC timer 在 window_ms 内的递减量，换算成 Hz。
 * 纯端口轮询，不依赖中断投递。注意 QEMU 2.4 的 mode0 模型：计数到 0 后按
 * 16 位回卷到 0xFFFF（不停在 0），所以终止判定除了 count==0 还要识别
 * 「计数上跳」（回卷）；只轮询 count==0 会在回卷后永久错过终止点。
 * 返回 0 成功并写 *hz_out；-1 表示门控停滞/CCR 未递减/数值不合理。 */
static int apic64_calibrate_via_pit2(uint64_t window_ms, uint64_t *hz_out)
{
    uint64_t count = (PIT_BASE_HZ * window_ms) / 1000ULL;
    if (count > 65535ULL) count = 65535ULL;
    if (count < 4ULL) count = 4ULL;

    uint8_t p61;
    __asm__ volatile("inb $0x61, %0" : "=a"(p61));
    /* GATE2(bit0)=1 允许 ch2 计数；SPKR 数据(bit1)=0 不驱动喇叭 */
    __asm__ volatile("outb %0, $0x61" :: "a"((uint8_t)((p61 & (uint8_t)~0x02) | 0x01)));

    /* 通道2, 先低后高, 模式0(一次计数到0停止), 二进制 */
    __asm__ volatile("outb %0, $0x43" :: "a"((uint8_t)0xB0));
    __asm__ volatile("outb %0, $0x42" :: "a"((uint8_t)(count & 0xFFULL)));
    __asm__ volatile("outb %0, $0x42" :: "a"((uint8_t)((count >> 8) & 0xFFULL)));

    /* 等计数装入完成，避免读到装载前的残留值（几轮端口读即足够） */
    for (int i = 0; i < 8; i++) {
        uint8_t dummy;
        __asm__ volatile("inb $0x61, %0" : "=a"(dummy));
    }

    /* LAPIC 定时器：一次性、最大初值、DCR=16；LVT 屏蔽但 CCR 照常递减 */
    apic_write(APIC_TIMER_DCR, 0x3);
    apic_write(APIC_LVT_TIMER, APIC_TIMER_VECTOR | 0x10000);
    apic_write(APIC_TIMER_ICR, 0xFFFFFFFFu);
    uint32_t ccr_start = apic_read(APIC_TIMER_CCR);

    uint16_t prev = pit2_read_count();
    uint64_t spin = 0;
    uint16_t cur;
    for (;;) {
        cur = pit2_read_count();
        if (cur == 0 || cur > prev) break;   /* 到 0，或回卷上跳 = 终止计数 */
        prev = cur;
        if (++spin > 4000000ULL) {
            __asm__ volatile("outb %0, $0x61" :: "a"(p61));
            vga_puts("[APIC] pit2 gate stalled: window=");
            vga_put_hex(window_ms);
            vga_puts("ms spin=");
            vga_put_hex(spin);
            vga_puts("\n");
            return -1;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    __asm__ volatile("outb %0, $0x61" :: "a"(p61));

    uint32_t ccr_end = apic_read(APIC_TIMER_CCR);
    uint32_t ticks = ccr_start - ccr_end;
    if (ticks == 0) {
        vga_puts("[APIC] pit2: CCR no-decay w=");
        vga_put_hex(window_ms);
        vga_puts(" cnt="); vga_put_hex(cur);
        vga_puts(" ccr0="); vga_put_hex(ccr_start);
        vga_puts(" ccr1="); vga_put_hex(ccr_end);
        vga_puts("\n");
        return -1;
    }
    uint64_t hz = (uint64_t)ticks * 1000ULL / window_ms;
    if (hz < 500000ULL || hz > 100000000ULL) {
        vga_puts("[APIC] pit2: hz-oob w=");
        vga_put_hex(window_ms);
        vga_puts(" cnt="); vga_put_hex(cur);
        vga_puts(" ticks="); vga_put_hex(ticks);
        vga_puts(" hz="); vga_put_hex(hz);
        vga_puts("\n");
        return -1;
    }
    *hz_out = hz;
    return 0;
}

static int apic64_calibrate_timer_inner(void)
{
    /* 1. LAPIC：一次性、最大计数、DCR=16（与最终周期配置一致）。
       LVT 置屏蔽位（bit16）：测量期间不投递中断，但 CCR 照常递减。 */
    apic_write(APIC_TIMER_DCR, 0x3);
    apic_write(APIC_LVT_TIMER, APIC_TIMER_VECTOR | 0x10000);
    apic_write(APIC_TIMER_ICR, 0xFFFFFFFFu);

    /* 基准优先级：HPET 自由计数器（纯 MMIO，不依赖中断与 PIT 门控）→
       PIT ch2 门控（纯端口轮询）→ PIT ch0 软件 tick（依赖 IRQ0 投递，早期可能不稳）。
       前两级各用两个不同长度窗口互校：基准是线性的，两次结果应当一致，
       偏差超过 20% 说明轮询/读数不可信，宁可退回下一级也不拿错频率配置调度 tick。 */
    {
        uint64_t hz_a = 0, hz_b = 0;
        /* M2-10d: 两个窗口从 10/30ms 缩到 5/10ms：40ms 忙等约 106M cycles，
         * 缩短后仍保留双窗口交叉校验与 20% 一致性门限。 */
        if (apic64_calibrate_via_hpet(5ULL, &hz_a) == 0 &&
            apic64_calibrate_via_hpet(10ULL, &hz_b) == 0) {
            uint64_t lo = hz_a < hz_b ? hz_a : hz_b;
            uint64_t hi = hz_a < hz_b ? hz_b : hz_a;
            if (hi * 10ULL <= lo * 12ULL) {      /* 两次相差不超过 20% */
                g_apic_timer_hz = (uint32_t)((hz_a + hz_b) / 2ULL);
                g_calib_source = 1;
                return 0;
            }
            vga_puts("[APIC] hpet calibration inconsistent: ");
            vga_put_hex(hz_a);
            vga_puts(" vs ");
            vga_put_hex(hz_b);
            vga_puts("\n");
        }
    }

    {
        uint64_t hz_a = 0, hz_b = 0;
        if (apic64_calibrate_via_pit2(5ULL, &hz_a) == 0 &&
            apic64_calibrate_via_pit2(20ULL, &hz_b) == 0) {
            uint64_t lo = hz_a < hz_b ? hz_a : hz_b;
            uint64_t hi = hz_a < hz_b ? hz_b : hz_a;
            if (hi * 10ULL <= lo * 12ULL) {      /* 两次相差不超过 20% */
                g_apic_timer_hz = (uint32_t)((hz_a + hz_b) / 2ULL);
                g_calib_source = 2;
                return 0;
            }
            vga_puts("[APIC] ch2 calibration inconsistent: ");
            vga_put_hex(hz_a);
            vga_puts(" vs ");
            vga_put_hex(hz_b);
            vga_puts("\n");
        }
    }

    extern uint64_t pit64_get_ticks(void);
    /* V0.57.0 INT-02: 两个等待循环原来都没有上限。校准靠 PIT tick 推进，而
       smp_init 运行在 irq64_init 之前——此时已经切到纯 APIC 模式
       (apic64_switch_to_apic_mode)，IOAPIC 重定向表尚未配置, PIT 的 IRQ0 可能
       根本投递不进来, pit64_get_ticks() 永不前进。无界自旋于是把整机永久卡在
       "AP trampoline copied to 0x8000" 这一行, 只能重跑 QEMU 撞运气。
       加有界超时: 超时直接返回 -1, 走调用方已有的 ICR=6250 回退路径,
       启动可以继续（PIT 1kHz 仍在投递调度 tick）, 把"偶发死机"降级为"偶发降级"。 */
    /* V0.58.4: 原值 20000000 实测每个循环要自旋约 2 秒（QEMU TCG 下 pause 约
       110ns/次）。而 PIT 不投递时"3 次重试 × BSP/AP 两核 = 6 次调用 × 2 个
       循环 ≈ 27 秒"，这正是 OBS-01 里"到桌面 43~57 秒"的来历。降到 2000000:
       单循环约 0.2 秒，最坏情况总开销压到 1 秒以内。 */
    #define CAL_SPIN_LIMIT  2000000ULL

    uint64_t t = pit64_get_ticks();
    uint64_t spin = 0;
    while (pit64_get_ticks() == t) {
        if (++spin > CAL_SPIN_LIMIT) return -1;   /* PIT tick 没在动, 校准无意义 */
        __asm__ volatile("pause" ::: "memory");
    }
    uint64_t start_tick = pit64_get_ticks();
    uint32_t ccr_start = apic_read(APIC_TIMER_CCR);

    /* 3. 等窗口结束（CAL_WINDOW_MS 个 1ms tick）, 同样有界 */
    uint64_t target = start_tick + CAL_WINDOW_MS;
    spin = 0;
    while (pit64_get_ticks() < target) {
        if (++spin > CAL_SPIN_LIMIT) return -1;
        __asm__ volatile("pause" ::: "memory");
    }
    uint32_t ccr_end = apic_read(APIC_TIMER_CCR);
    uint64_t end_tick = pit64_get_ticks();

    /* 4. 用真实窗口长度计算（64 位），CCR 递减量即窗口内计数 */
    uint32_t ticks = ccr_start - ccr_end;
    if (ticks == 0) return -1;
    uint64_t actual_ms = end_tick - start_tick;
    if (actual_ms == 0) return -1;
    uint64_t hz = (uint64_t)ticks * 1000 / actual_ms;
    /* 合理区间：16 分频下 0.5MHz（8MHz 总线）~ 100MHz（1.6GHz 总线） */
    if (hz < 500000ULL || hz > 100000000ULL) return -1;

    g_apic_timer_hz = (uint32_t)hz;
    g_calib_source = 3;
    return 0;
}

/* 初始化当前CPU的Local APIC定时器（周期模式，目标1000Hz） */
void apic64_init_timer(void)
{
    /* 设置分频配置：16分频 */
    apic_write(APIC_TIMER_DCR, 0x3);

    /* V0.54.12(R4): 启动期 PIT ch2 门控校准，删除硬编码 ICR=6250。
       旧魔数假设 100MHz 总线，QEMU 实测约 400MHz 致 tick 漂移 4 倍，
       KVM/真机可漂移至 40kHz；BSP 校准结果由 AP 核复用。 */
    uint32_t icr;
    /* V0.58.4: 校准窗口靠 PIT tick 推进, 启动早期 PIT 投递本来就不稳定(见
       calibrate 里的 INT-02 注释)。单次失败就退回 ICR=6250 代价太大 —— 那样
       tick 频率会漂移数倍, 用户态调度 tick 随之失效。这里最多重试 3 次。 */
    if (g_apic_timer_hz == 0) {
        /* V0.58.4: 去掉先前的 3 次重试。校准靠 PIT tick 推进，PIT 不投递时
           重试必然再失败，只是把同一段自旋乘以 3（实测把慢启动从约 15 秒额外
           放大到约 27 秒）。PIT 可用时单次校准本就成功，重试没有收益。 */
        apic64_calibrate_timer();
    }
    if (g_apic_timer_hz == 0) {
        /* 降级路径（可观测告警，不是静默兜底）：触发条件 = HPET 主计数器、
           ch2 门控两次窗口、PIT ch0 tick 三级基准全部被拒（计数器停滞/CCR
           未递减/hz 越界，或 tick 在有界自旋内没前进）。此时无法拿到真实总线
           频率，退回与实测量级相同的 ICR=35000（≈35MHz/1000Hz），避免再叠加
           一个数量级错误；启动到桌面就绪这段 tick 频率可能不准，桌面就绪后由
           apic64_timer_recalibrate() 补一次精确校准。正常启动不应走到这里。 */
        vga_puts("[APIC] WARN: timer calibration failed (HPET/ch2/tick all idle), fallback ICR=35000\n");
        icr = 35000;
    } else {
        icr = g_apic_timer_hz / 1000;  /* 目标 1kHz */
        if (icr < 100) icr = 100;       /* 下限保护 */
        vga_puts("[APIC] timer calibrated: tick_hz=");
        vga_put_hex(g_apic_timer_hz);
        vga_puts(" ICR=");
        vga_put_hex(icr);
        vga_puts(" src=");
        vga_puts(g_calib_source == 1 ? "HPET" :
                 g_calib_source == 2 ? "ch2" : "tick");
        vga_puts("\n");
    }

    /* V0.54.12(R4 INT-01 修正): 校准函数内部会把 LVT 改写为一次性模式，
       必须在其之后重新置为周期模式（旧代码在校准前写 LVT，被覆盖后定时器
       只触发一次即停）。bit17=周期，bit16=0 不屏蔽，向量 0x40。 */
    apic_write(APIC_LVT_TIMER, (1 << 17) | APIC_TIMER_VECTOR);
    apic_write(APIC_TIMER_ICR, icr);

    /* LAPIC/PIT 作为备用保留；HPET Timer0 周期中断由 BSP 先 arm 一次，AP 跳过。 */
    if (!g_hpet_tick_armed) hpet64_primary_tick_init();
}

/* V0.57.0: 启动期校准是否失败过(为 0 说明还没拿到真实频率, 值得在桌面就绪后补一次)。 */
int apic64_timer_needs_recal(void) { return g_apic_timer_hz == 0; }

/* V0.57.0: 运行期重校准。返回 0 成功并更新 ICR; 失败则保持当前 ICR 不动,
 * 只是精度差一些, 系统照常跑。 */
int apic64_timer_recalibrate(void)
{
    if (apic64_calibrate_timer() != 0) return -1;
    uint32_t icr = g_apic_timer_hz / 1000;
    if (icr < 100) icr = 100;
    apic_write(APIC_LVT_TIMER, (1 << 17) | APIC_TIMER_VECTOR);
    apic_write(APIC_TIMER_ICR, icr);
    vga_puts("[APIC] timer recalibrated: tick_hz=");
    vga_put_hex(g_apic_timer_hz);
    vga_puts(" ICR=");
    vga_put_hex(icr);
    vga_puts("\n");
    return 0;
}

/* APIC定时器中断处理（发送EOI） */
void apic64_timer_eoi(void)
{
    apic_write(APIC_EOI, 0);
}

/* ============================================================================
 * HPET 主 tick 源（提交 3）
 *
 * 旧实现：HPET 只在 apic64_calibrate_via_hpet() 里当校准基准读自由计数器，
 * 主调度 tick 由 LAPIC 周期定时器(向量0x40)投递，PIT 为备用。
 *
 * 本实现：配 HPET Timer0 为周期模式(1ms)，比较器到期经 IOAPIC 路由到专用
 * 向量 0x42；中断复用与 LAPIC tick 同一套调度主体（g_kernel_tick64 /
 * uthread 轮转 / smp_timer_tick，见 lib64.c 0x40/0x42 分支）。
 * LAPIC 定时器与 PIT 保持运行，作为 HPET 中断未投递时的备用 tick，不拆除。
 * ========================================================================== */
#define HPET_TIMER0_CONF   0x100u
#define HPET_TIMER0_CMP    0x108u
#define HPET_TN_TYPE_LEVEL 0x002u
#define HPET_TN_INT_EN     (1u << 2)
#define HPET_TN_PERIODIC   (1u << 3)
#define HPET_TN_ROUTE_SH   9
#define HPET_TN_ROUTE_MSK  0x7Fu
#define HPET_PRIMARY_VECTOR 0x42

extern void irq64_install_gate(int vector, uint64_t handler);
extern int  apic64_set_irq_redirect(uint8_t irq, uint8_t vector, uint8_t delivery_mode,
                                    uint8_t dest_mode, uint8_t polarity,
                                    uint8_t trigger_mode, uint8_t dest_id);
extern uint32_t apic64_get_id(void);

static volatile uint64_t g_hpet_tick_count = 0;

/* 向量 0x42 入口回调：计数留证；调度主体由 lib64.c 派发分支统一执行。 */
void hpet64_tick_handler(void)
{
    g_hpet_tick_count++;
}

/* 供桌面就绪后对账：HPET 投递次数（0 = 0x42 未投递，主 tick 仍由 LAPIC 备用承担）。 */
uint64_t apic64_hpet_tick_count(void) { return g_hpet_tick_count; }

static int hpet64_primary_tick_init(void)
{
    if (!g_hpet_mapped || g_hpet_period_fs == 0) return -1;

    uint32_t id = hpet_read32(HPET_ID);
    int num_timers = ((id >> 8) & 0x1F) + 1;

    /* 1ms 周期换算成 HPET 计数（period_fs = 飞秒/tick） */
    uint64_t period_ticks = 1000000000000ULL / g_hpet_period_fs;
    if (period_ticks < 16ULL) period_ticks = 16ULL;

    uint32_t t0conf_hi = hpet_read32(HPET_TIMER0_CONF + 4);
    /* 可路由 APIC 输入位图在 TN_CFG 高 32 位(intcap)，仅作诊断留证。
     * 选一个未被 PIT/RTC/IDE/网卡占用的空闲 GSI；定时器路由选择字段与
     * IOAPIC 重定向必须指向同一 GSI（QEMU 按 route 抬 irqs[route]）。 */
    uint32_t intcap = t0conf_hi;
    const uint32_t HPET_GSI = 16u;
    uint32_t route = HPET_GSI;
    uint32_t gsi = HPET_GSI;

    /* 先关 Timer0；先置周期模式再写比较值——QEMU 在 CMP 写入时按当前是否
     * 周期模式记录 period，若先写 CMP 再开周期，period=0 只会触发一次即停。 */
    hpet_write32(HPET_TIMER0_CONF, 0);
    hpet_write32(HPET_TIMER0_CONF, HPET_TN_PERIODIC);
    uint64_t ctr = hpet_read_counter();
    uint64_t cmp = ctr + period_ticks;
    hpet_write32(HPET_TIMER0_CMP,     (uint32_t)(cmp & 0xFFFFFFFFu));
    hpet_write32(HPET_TIMER0_CMP + 4, (uint32_t)(cmp >> 32));

    uint32_t conf = HPET_TN_INT_EN | HPET_TN_PERIODIC;
    conf |= (route << HPET_TN_ROUTE_SH);
    hpet_write32(HPET_TIMER0_CONF, conf);

    extern void irq_entry_66(void);
    irq64_install_gate(HPET_PRIMARY_VECTOR, (uint64_t)irq_entry_66);
    /* HPET 中断在 QEMU/真机多为级别触发、低电平有效；投递到 BSP。 */
    int rc = apic64_set_irq_redirect((uint8_t)gsi, HPET_PRIMARY_VECTOR,
                                     0, 0, 1, 1, (uint8_t)apic64_get_id());
    g_hpet_tick_armed = 1;

    vga_puts("[HPET] primary tick armed: timers="); vga_put_hex((uint64_t)num_timers);
    vga_puts(" period_ticks="); vga_put_hex(period_ticks);
    vga_puts(" gsi="); vga_put_hex(gsi);
    vga_puts(" route="); vga_put_hex(route);
    vga_puts(" intcap="); vga_put_hex(intcap);
    vga_puts(" vec="); vga_put_hex(HPET_PRIMARY_VECTOR);
    vga_puts(" rc="); vga_put_hex((uint64_t)rc);
    vga_puts("\n");
    return 0;
}
