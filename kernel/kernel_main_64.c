/* ============================================================================
 * 赫普OS - 64位内核主入口
 * V0.10.6: 初始64位内核实现（简化版，仅核心功能）
 * ========================================================================== */

#include <stdint.h>
#include <version.h>
#include <stddef.h>
#include "uproc.h"
#include "boot_guard.h"

/* V0.54.8: COM1 serial (headless CI boot test) */
extern int uart64_init(int com);
extern int uart64_puts(int com, const char *str);

/* V0.55: 内核环形日志 (日志查看器数据源) */
extern void klog64_log(const char *s);

/* 本地基础库函数 */
extern void vga_clear(void);
extern void vga_puts(const char *str);
extern void vga_put_hex(uint64_t val);
extern void *memset(void *dst, int val, size_t n);

/* x86_64功能函数 */
extern int x86_64_detect(void);
extern int x86_64_is_long_mode(void);
extern void x86_64_enable_sce(void);
extern void x86_64_enable_nxe(void);
extern uint64_t x86_64_read_msr(uint32_t msr);

/* 中断处理 */
extern void irq64_init(void);

/* GDT/TSS初始化 */
extern void gdt64_init(void);
extern void tss64_init(void);

/* 系统调用 */
extern void syscall64_init(void);
extern void syscall64_test(void);

/* 进程管理 */
extern void process64_init(void);
extern int process64_create(const char *name, void (*entry)(void), int priority);
extern void process64_list(void);

/* 虚拟内存管理 */
extern void vmm64_init(uint64_t pml4_addr);
extern void vmm64_load_cr3(uint64_t pml4_addr);

/* IDE驱动 */
extern void ide64_init(void);
extern void ide64_test(void);
extern uint64_t ide64_get_capacity(int drive);
extern int ide64_read_sector(int drive, uint8_t *buf);

/* ext2文件系统 */
extern int ext2_64_init(void);
extern void ext2_64_set_partition_offset(uint32_t lba);
extern int ext2_64_read_file(const char *path, uint8_t *buffer, uint32_t max_size);

/* TrueType字体 */
extern int ttf64_init(const uint8_t *data, uint32_t size);
extern uint64_t pmm64_alloc_pages(int count);

/* RTL8139网卡 */
extern int rtl8139_init(void);

/* 图形子系统 */
extern int gfx64_init_from_bootloader(void);

/* 启动参数解析 (hepu.graphics=0 / hepu.lock=0 等) */
extern void bootopts64_init(uint32_t magic, uint64_t mb_info_addr);
extern int  bootopts_nographics(void);
extern int  bootopts_nographics_forced(void);

/* 网络协议栈 */
extern void net64_init(void);
extern void net64_poll(void);

/* 完整系统调用 */
extern void syscall64_full_init(void);

/* DHCP和DNS */
extern void dhcp64_init(void);
extern int dhcp64_poll(void);
extern void dns64_init(void);

/* HTTP客户端 */
extern void http64_init(void);

/* 进程管理 */
extern void process64_init(void);

/* Shell */
extern void shell64_run(void);

/* 桌面环境 */
extern int desktop64_init(void);
extern int desktop64_run(void);

/* 用户态进程 */
extern void user_process_init(void);
extern void user_process_test(void);
extern int user_process_create(const char *name, void (*entry)(void));
extern int user_process_switch(int pid);
extern void user_program_hello(void);

/* PS/2鼠标 */
extern int ps2mouse_init(void);
extern int mouse64_init(int width, int height);
extern void mouse64_update(int width, int height);

/* AHCI/SATA */
extern void ahci64_init(void);

/* 字体管理器 */
extern void font64_init(void);

/* 窗口管理器 */
extern void window64_init(void);

/* 文件管理器 */
extern void fm64_init(void);

/* 系统设置 */
extern void syssettings64_init(void);

/* 记事本 */
extern void notes64_init(void);

/* 终端增强 */
extern void term64_init(void);

/* 应用商店 */
extern void appstore64_init(void);

/* 键盘驱动 */
extern void keyboard64_init(void);
extern void keyboard64_test(void);

/* RTC驱动 */
extern void rtc64_init(void);
extern void rtc64_load_system_conf(void);

/* V0.55 P2/P3: 账户权限 + 首启向导 */
extern void auth64_init(void);
extern int  auth64_is_configured(void);
extern void oobe64_run(void);

/* 物理内存管理 */
extern void pmm64_init(uint64_t memory_size, uint64_t bitmap_addr);
extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
extern uint64_t pmm64_alloc_page(void);

/* 内核堆分配器 */
extern void kheap64_init(void *start, uint64_t size);
extern void* kmalloc(size_t size);
extern void kfree(void *ptr);

/* 用户空间访问安全 */
extern void user_access64_init(void);

/* PIT定时器 */
extern void pit64_init(void);

/* APIC中断控制器 */
extern void apic64_init(void);

/* 内核栈（16KB） */
#define KERNEL_STACK_SIZE 16384
uint8_t kernel_stack[KERNEL_STACK_SIZE] __attribute__((aligned(16)));
uint8_t *kernel_stack_top = kernel_stack + KERNEL_STACK_SIZE;

/* Multiboot信息指针（从引导器传递）
 * 必须放在 .data section 而不是 BSS：BSS zeroing 会覆盖它们！ */
uint64_t g_mb_info_addr __attribute__((section(".data"))) = 0;
uint32_t g_mb_magic __attribute__((section(".data"))) = 0;

/* V0.13.54: 根分区信息 (MBR解析保存, ext2挂载后自动扩展用) */
uint32_t g_root_lba = 0;
uint32_t g_root_size = 0;

/* 64位内核主函数 */

/* ============================================================================
 * A-1 启动基准（NEXT_PHASE_PLAN 主线 A）
 * 在 7 个 phase 边界读 TSC 打点，用于"同一镜像连跑多次的可比性"。
 * QEMU 的 TSC 频率不代表真机，这里只输出周期数，便于改动前后做相对比较，
 * 不换算绝对秒数、不对外声称 fps 或启动秒数。
 * ========================================================================== */
static uint64_t g_boot_tsc0;

static uint64_t boot_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static void boot_mark(const char *tag)
{
    extern void vga_puts(const char *str);
    extern void vga_put_hex(uint64_t val);
    extern int uart64_puts(int com, const char *str);
    uint64_t c = boot_rdtsc() - g_boot_tsc0;
    vga_puts("[BOOT] ");
    vga_puts(tag);
    vga_puts(" cycles=");
    vga_put_hex(c);
    vga_puts("\n");
    uart64_puts(0, "[BOOT] ");
    uart64_puts(0, tag);
    uart64_puts(0, "\n");
}

#ifdef __x86_64__
/* P1: /data/boot.log 追加。ext2 没有 append，读旧内容后整体重写；
 * 旧日志 + 本次超过 64KB 时把旧日志轮转成 boot.log.1。 */
int boot_ev_platform_flush(const char *data, int len)
{
    extern int ext2_64_stat(const char *, uint32_t *, uint8_t *);
    extern int ext2_64_read_file(const char *, uint8_t *, uint32_t);
    extern int ext2_64_write_file(const char *, const uint8_t *, uint32_t);
    extern int ext2_64_create_dir(const char *);
    extern void *kmalloc(size_t);
    extern void kfree(void *);

    uint32_t old = 0;
    uint8_t isdir = 0;
    char *buf;
    int cap;

    if (!data || len <= 0) return -1;
    if (len > 8192) len = 8192;
    if (ext2_64_stat("/data/boot.log", &old, &isdir) != 0 || isdir) {
        old = 0;
        ext2_64_create_dir("/data");   /* 单分区试用镜像没有 /data 挂载点 */
    }
    if (old > 65536) old = 65536;
    cap = 65536 + len + 1;
    buf = (char *)kmalloc((size_t)cap);
    if (!buf) return -1;

    if (old > (uint32_t)(65536 - len)) {
        if (old > 0 &&
            ext2_64_read_file("/data/boot.log", (uint8_t *)buf, old) > 0) {
            ext2_64_write_file("/data/boot.log.1", (const uint8_t *)buf, old);
        }
        for (int i = 0; i < len; i++) buf[i] = data[i];
        if (ext2_64_write_file("/data/boot.log", (const uint8_t *)buf, (uint32_t)len) != 0) {
            kfree(buf);
            return -1;
        }
    } else {
        int n = 0;
        if (old > 0) n = ext2_64_read_file("/data/boot.log", (uint8_t *)buf, old);
        if (n < 0) n = 0;
        for (int i = 0; i < len; i++) buf[n + i] = data[i];
        if (ext2_64_write_file("/data/boot.log", (const uint8_t *)buf, (uint32_t)(n + len)) != 0) {
            kfree(buf);
            return -1;
        }
    }

    kfree(buf);
    return 0;
}

#endif

void x86_64_kernel_main(void)
{
    g_boot_tsc0 = boot_rdtsc();          /* A-1: 内核入口时间零点 */
    /* 最早期启用FPU/SSE，防止编译器生成的SSE指令在启用前触发#UD */
    extern void x86_64_enable_fpu_early(void);
    x86_64_enable_fpu_early();

    /* V0.54.8: 尽早初始化COM1串口 —— headless CI QEMU smoke test 只有 serial.log 非空才算过
     * 16550 UART (uart64_init 在 kernel/arch/x86_64/uart64.c)，纯 IO port 访问, 不依赖 paging/FPU. */
    uart64_init(0);
    uart64_puts(0, "=== HepuOS 64-bit Kernel booting ===\n");
    boot_ev_reset();
    boot_ev_stage(1, "BOOT64", 0, 0, 0, 0, 0, 0, "x86_64 entry");
    extern void event_log_platform_init64(void);
    event_log_platform_init64();
    {
        extern void services_init(void);
        extern void services_start_boot(void);
        /* 服务表在下方启动序列里注册探针夹具，其开关取自 cmdline；
         * 这里提前解析一次（269 行附近的常规解析保留，幂等重复解析）。 */
        extern void bootopts64_init(uint32_t, uint64_t);
        bootopts64_init(g_mb_magic, g_mb_info_addr);
        { extern void ipc64_init(void); ipc64_init(); }
        { extern void shm64_init(void); shm64_init(); }
        { extern void sysv_shm_init(void); sysv_shm_init(); }
        services_init();
        services_start_boot();
    }
#ifdef HEPU_EMERG_PROBE
    /* OPEN-05 取证夹具：默认构建不编入。仅 EMERG_PROBE=1 取证镜像在启动序列早期
     * （图形/文本两条路径都经过此处）向 emergency 异常环写一条探针 FATAL 条目，
     * 供 `journal` 验证异常环并入查询输出。不是产品路径，不进服务表。 */
    {
        extern void event_log_emergency_write(int level, const char *source,
                                              uint32_t code, const char *msg);
        event_log_emergency_write(4, "open05-probe", 99,
                                  "OPEN-05 emergency journal probe");
    }
#endif

    /* 显示启动信息 */
    vga_puts("========================================\n");
    vga_puts("  HepuOS 64-bit Kernel v" HEPU_OS_VERSION "\n");
    vga_puts("  x86_64 Long Mode\n");
    vga_puts("========================================\n\n");

    /* 检查长模式 */
    if (x86_64_is_long_mode()) {
        vga_puts("[OK] Long mode active\n");
    } else {
        vga_puts("[ERROR] Not in long mode!\n");
        while (1) { __asm__ volatile("hlt"); }
    }

    /* 显示CPU信息 */
    vga_puts("[INFO] CPU supports x86_64: ");
    if (x86_64_detect()) {
        vga_puts("Yes\n");
    } else {
        vga_puts("No\n");
    }

    /* 显示Multiboot信息 */
    vga_puts("[INFO] MB magic: ");
    vga_put_hex(g_mb_magic);
    vga_puts("\n");
    vga_puts("[INFO] MB info addr: ");
    vga_put_hex(g_mb_info_addr);
    vga_puts("\n");

    /* 解析 cmdline 启动参数(hepu.graphics=0 保护模式 / hepu.lock=0 等)。
     * 必须在任何图形子系统初始化之前完成: 保护模式下后面的 gfx64/桌面/OOBE
     * 整条图形路径都要跳过。 */
    bootopts64_init(g_mb_magic, g_mb_info_addr);

    /* 启用高级特性 */
    vga_puts("[INIT] Enabling SCE (System Call Extensions)...\n");
    x86_64_enable_sce();

    vga_puts("[INIT] Enabling NXE (No-Execute)...\n");
    x86_64_enable_nxe();

    vga_puts("[INIT] Enabling FPU/SSE...\n");
    extern void x86_64_enable_fpu(void);
    x86_64_enable_fpu();

    /* 初始化物理内存管理（2GB内存，位图使用静态数组） */
    /* P2-1: 64 位贴 7 个 phase 标签, 名字与 32 位 hepu_init_phase_name() 逐字一致,
     * 这样两边的启动日志能逐行 diff。32 位的 hepu_init_phase() 不能直接调
     * (它内部调 vfs_init/devfs_init 等只存在于 32 位的模块)。 */
    { boot_mark("cores"); vga_puts("[INIT] phase:  cores subsystem \n"); }
    vga_puts("[INIT] Initializing physical memory manager (2GB max)...\n");
    /* V0.13.63: 真机内存探测 — stage2(E820)/UEFI(EFI内存图) 写入 0x90100(64位字节)
     * 替代硬编码 2GB: 真机内存 <2GB 时硬编码会分配不存在的物理页 -> 启动即崩 */
    {
        uint64_t real_mem = *(volatile uint64_t *)0x90100;
        if (real_mem < (256ULL * 1024 * 1024)) real_mem = 256ULL * 1024 * 1024; /* 兜底 256MB */
        if (real_mem > (2ULL * 1024 * 1024 * 1024)) real_mem = 2ULL * 1024 * 1024 * 1024; /* 上限 2GB (VMM 上限) */
        pmm64_init(real_mem, 0);
        vga_puts("[INFO] PMM physical memory: ");
        vga_put_hex(real_mem / (1024 * 1024));
        vga_puts(" MB\n");
    }
    /* V0.33: 显式保留内核栈（.bss 里的静态数组）。
     * 链接符号 _end 只覆盖到 .bss 末尾，但内核栈那段必须保证
     * 不会被分配器当成空闲页发给用户栈 —— 一旦重叠，用户栈一写
     * 就把内核栈内容冲掉（auxv 里会莫名其妙出现内核地址）。 */
    {
        extern uint8_t hepu_kstack_bottom[], hepu_kstack_top[];
        extern void pmm64_reserve_range(uint64_t base, uint64_t length);
        uint64_t lo = (uint64_t)hepu_kstack_bottom;
        uint64_t hi = (uint64_t)hepu_kstack_top;
        if (hi > lo) {
            pmm64_reserve_range(lo, hi - lo);
            vga_puts("[PMM] reserved kernel stack: ");
            vga_put_hex(lo);
            vga_puts(" - ");
            vga_put_hex(hi);
            vga_puts("\n");
        }
    }
    vga_puts("[OK] Physical memory manager initialized\n");
    vga_puts("[BOOT] step1 done\n");

    /* 初始化统一驱动框架 */
    extern void drv_init(void);
    drv_init();
    klog64_log("[BOOT] driver framework initialized");
    vga_puts("[BOOT] step2 done (drv_init)\n");

    uint64_t mem_total, mem_used, mem_free;
    pmm64_get_stats(&mem_total, &mem_used, &mem_free);
    vga_puts("[INFO] Memory: total=");
    vga_put_hex(mem_total / (1024 * 1024));
    vga_puts("MB used=");
    vga_put_hex(mem_used / (1024 * 1024));
    vga_puts("MB free=");
    vga_put_hex(mem_free / (1024 * 1024));
    vga_puts("MB\n");

    /* V0.54.6 优化: kheap 从 4MB 扩容到 32MB
     * 64 位内核内存更大, 原始 4MB 是从 32 位继承的历史限制 */
    vga_puts("[INIT] Initializing kernel heap (32MB)...\n");
    kheap64_init((void*)0x300000, 32 * 1024 * 1024);
    vga_puts("[OK] Kernel heap initialized\n");

    /* Crypto 核心快速初始化（AES/SHA/HMAC/HKDF/CSPRNG — 启动必需）
     * RSA/ECDHE/X509/TLS 延迟到桌面启动后再做，节省 ~1500-2000ms */
    vga_puts("[INIT] Initializing crypto core...\n");
    extern void crypto_init_core(void);
    crypto_init_core();
    vga_puts("[OK] Crypto core initialized\n");

    /* 初始化用户空间访问安全 */
    vga_puts("[INIT] Initializing user space access protection...\n");
    user_access64_init();

    /* 初始化PIT定时器（1ms滴答） */
    vga_puts("[INIT] Initializing PIT timer...\n");
    pit64_init();
    vga_puts("[OK] PIT timer initialized\n");

    /* 初始化虚拟内存管理（4级页表） */
    vga_puts("[INIT] Initializing 64-bit virtual memory (4-level paging)...\n");
    uint64_t pml4_addr = pmm64_alloc_page();
    vga_puts("[INFO] PML4 allocated at: ");
    vga_put_hex(pml4_addr);
    vga_puts("\n");
    vmm64_init(pml4_addr);

    vmm64_load_cr3(pml4_addr);
    vga_puts("[OK] Switched to kernel page tables\n");

    vga_puts("[BOOT] step3 done (paging)\n");

    { boot_mark("hw_driver"); vga_puts("[INIT] phase:  HW driver \n"); }
    /* V0.20.59: 提前装 IDT，防止切页表后到 SMP/APIC 之间任何异常导致 triple fault 回 BIOS */
    vga_puts("[INIT] Early IDT (crash-safe)...\n");
    extern void irq64_init(void);
    irq64_init();

    vga_puts("[OK] Early IDT installed\n");


    /* 阶段2 ③：开 SMEP/SMAP。
     * 此时内核映射(低身份/高半区)均已 U=0，内核只在内核页执行，ring3 用户页不可被内核取指。
     *
     * V0.33 修正：SMEP/SMAP 在 x86-64 规范里是**可选**特性。
     *   - CPU 不支持时，CR4 对应位置不上，copy_*_user 里的 STAC 就是非法指令(#UD)；
     *     旧实现无条件执行 STAC，在默认 QEMU(qemu64) 和部分真机上内核一进用户程序就死机。
     *   - 现在：能力探测统一收口到 x86_64_detect_cpu_features()，
     *     「支不支持」与「置没置」分开；关掉 SMAP 时 copy 路径自动退化为普通访问（见 hepu_smap.h）。
     */
    {
        extern uint32_t x86_64_detect_cpu_features(void);
        x86_64_detect_cpu_features();
        extern int x86_64_enable_smep_if_supported(void);
        extern int x86_64_enable_smap_if_supported(void);
        extern int x86_64_enable_sse_if_supported(void);
        x86_64_enable_smep_if_supported();
        x86_64_enable_smap_if_supported();
        /* V0.33: 用户态 SSE 是 ABI 硬要求（glibc/gcc 默认生成 SSE 指令），
         * CR4.OSFXSR 不开的话用户程序在 movaps 处直接 #GP。 */
        x86_64_enable_sse_if_supported();
        /* 打印最终生效的硬件状态（单一事实源 = CR4） */
        extern int x86_64_smap_active(void);
        extern int x86_64_smep_active(void);
        vga_puts("[x86_64] hardware state: SMEP=");
        vga_puts(x86_64_smep_active() ? "on" : "off");
        vga_puts(" SMAP=");
        vga_puts(x86_64_smap_active() ? "on" : "off");
        vga_puts(" SSE=");
        {
            extern int x86_64_sse_active(void);
            vga_puts(x86_64_sse_active() ? "on" : "off");
        }
        vga_puts("\n");
    }

    /* V0.13.60: UEFI GOP 下启动日志双路输出(0xB8000 不可见, 画到帧缓冲)
     * 必须在 load_cr3 之后: fb 映射在新页表, 旧页表(stage2)未映射 0xFD000000,
     * 提前激活会在 vga_puts 时访问未映射 fb -> 页错误挂起 */
    extern void early_fb_text_init_from_bootloader(void);
    early_fb_text_init_from_bootloader();

    /* 初始化APIC中断控制器（VMM之后，可映射高地址） */
    vga_puts("[INIT] Initializing APIC (step 1: Local APIC only)...\n");
    apic64_init();
    vga_puts("[OK] APIC initialized\n");
    vga_puts("[BOOT] step4 done (APIC)\n");

    /* 先解析 MADT 中断源覆盖（如 QEMU 把 ISA IRQ0/PIT 重定向到 GSI 2）。
       只依赖分页，可在 SMP/中断切换前安全调用；失败时映射回退恒等。 */
    extern int acpi_init_irq_overrides(void);
    acpi_init_irq_overrides();

    /* 切换到纯APIC模式（必须在启动AP之前）：
       否则 apic_mode 全局标志保持0，AP核启动后 apic64_get_id() 与
       irq_handler_64 的FPU保存区选择都走PIC分支，导致所有AP核误判自己
       为CPU0、FXSAVE写入BSP的保存区，破坏多核渲染稳定性。 */
    extern int apic64_switch_to_apic_mode(void);
    apic64_switch_to_apic_mode();

    /* 初始化多处理器支持（SMP）。
       AP核启动后会在ap_c_entry中自旋等待BSP完成IDT初始化（g_apic_idt_ready），
       因此即使irq64_init在smp_init之后，AP核也不会在IDT无效时收到中断。 */
    /* V0.58.5 / SB-18: TSS 必须在 SMP 启动之前就位。
     * 原来 tss64_init() 排在 smp_init() 之后 —— AP 已经在跑, 它执行
     * ltr 0x38 时 GDT 里的 TSS 描述符还是空的, 直接 #GP -> 双重故障。
     * 这里提前: 先把每核 TSS 与描述符填好, 再启动 AP。 */
    extern void tss64_init(void);
    tss64_init();

    vga_puts("[INIT] SMP init...\n");
    extern int smp_init(void);
    int smp_r = smp_init();
    if (smp_r != 0) vga_puts("[WARN] SMP init failed, continuing UP\n");
    else vga_puts("[OK] SMP done\n");
    vga_puts("[BOOT] step5 done (SMP)\n");

    /* GDT/TSS已在汇编入口处加载（entry_64.S） */
    vga_puts("[INIT] 64-bit GDT/TSS verified (per-CPU TSS set before SMP)\n");

    /* 初始化中断处理（IDT已在前面提前装好） */
    vga_puts("[INIT] 64-bit IDT ready (early install)\n");

    /* 初始化系统调用
     *
     * V0.33 修复（初始化顺序）：原来顺序是 init → test → full_init，
     * 而 syscall64_test() 里那次 getpid 调用走的是 syscall64_dispatch，
     * 它检查 `syscall_initialized` —— 此刻 full_init 还没跑，标志还是 0，
     * 于是 dispatch 直接返回 -1，测试打印出 "PID: FFFFFFF"（-1 的十六进制）。
     * test 的目的是验证系统调用**能用**，前提是分发器已经就绪，
     * 所以 full_init 必须排在 test 之前。 */
    vga_puts("[INIT] Initializing 64-bit syscall...\n");
    syscall64_init();
    /* DESIGN.md 约束一第 1 步: 兼容层网关自检 —— 翻译表已从 syscall64_full.c
     * 抽出到 compat_gate.c, 这里验证关键映射(read/write/execve/futex/getdents)
     * 与"未映射返回 0"两条不变量。表错一个, 静态 glibc 就跑不起来。 */
    {
        extern int compat_gate_selftest(void);
        compat_gate_selftest();
    }
    syscall64_full_init();
    syscall64_test();

    { boot_mark("security"); vga_puts("[INIT] phase:  security encryption \n"); }
    /* P0-4: seccomp 沙箱状态初始化（全槽位 disabled） */
    extern void seccomp64_init(void);
    seccomp64_init();

    /* 初始化ELF64加载器 */
    extern void elf64_init(void);
    elf64_init();

    /* 初始化进程管理（移到后面统一初始化，避免重复） */
    /* process64_init();
    process64_create("init", 0x200000, 0x300000);
    process64_list(); */

    /* 初始化IDE驱动 */
    vga_puts("[INIT] Initializing 64-bit IDE driver...\n");
    ide64_init();
    /* ide64_test();  跳过测试，加快启动 */

    /* 检测磁盘容量 */
    vga_puts("[INIT] Detecting IDE drive capacity...\n");
    ide64_get_capacity(0);  /* master */
    ide64_get_capacity(1);  /* slave */

    /* 解析MBR分区表，找到ext2根分区 */
    vga_puts("[INIT] Parsing MBR partition table...\n");
    /* 出厂镜像根分区固定在 LBA13000; 若 MBR 中有可用的 0x83 ext2 分区,
     * 下面的扫描会用实际分区覆盖。这样 SATA/USB 启动(读不到 MBR)也能找到根。 */
    ext2_64_set_partition_offset(13000);
    g_root_lba = 13000;
    g_root_size = 0;
    int mbr_ext2_found = 0;
    {
        uint8_t mbr[512];
        if (ide64_read_sector(0, mbr) == 0) {
            /* 检查MBR签名 */
            if (mbr[510] == 0x55 && mbr[511] == 0xAA) {
                /* 收集所有Linux分区 */
                uint32_t part_lba[4] = {0, 0, 0, 0};
                uint32_t part_size[4] = {0, 0, 0, 0};
                int part_count = 0;

                for (int p = 0; p < 4; p++) {
                    uint8_t *entry = &mbr[446 + p * 16];
                    uint8_t type = entry[4];
                    uint32_t lba_start = entry[8] | (entry[9] << 8) |
                                        (entry[10] << 16) | (entry[11] << 24);
                    uint32_t sectors = entry[12] | (entry[13] << 8) |
                                      (entry[14] << 16) | (entry[15] << 24);

                    if (type == 0x83 && lba_start > 0) {
                        part_lba[part_count] = lba_start;
                        part_size[part_count] = sectors;
                        part_count++;

                        vga_puts("[INIT] Found Linux partition ");
                        char buf[16];
                        int n = part_count, i = 0;
                        if (n == 0) buf[i++] = '0';
                        while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
                        buf[i] = 0;
                        for (int j = 0; j < i / 2; j++) {
                            char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
                        }
                        vga_puts(buf);
                        vga_puts(": LBA=");
                        n = lba_start; i = 0;
                        if (n == 0) buf[i++] = '0';
                        while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
                        buf[i] = 0;
                        for (int j = 0; j < i / 2; j++) {
                            char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
                        }
                        vga_puts(buf);
                        vga_puts(" size=");
                        n = sectors / 2048; i = 0;
                        if (n == 0) buf[i++] = '0';
                        while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
                        buf[i] = 0;
                        for (int j = 0; j < i / 2; j++) {
                            char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
                        }
                        vga_puts(buf);
                        vga_puts("MB\n");
                    }
                }

                /* V0.13.51 修复: 三区制下根分区选择
                 * 旧逻辑选最后一个分区(P3自由分区无文件系统) -> 超级块全0 -> 除零崩溃
                 * 新逻辑: 遍历0x83分区, 校验ext2魔数(0xEF53), 选第一个有效的作根 */
                if (part_count > 0) {
                    int root_part = -1;
                    for (int pi = 0; pi < part_count; pi++) {
                        uint8_t sb_buf[2048];
                        if (ide64_read_sector(part_lba[pi] + 2, sb_buf) == 0) {
                            uint16_t magic = (uint16_t)sb_buf[56] |
                                             ((uint16_t)sb_buf[57] << 8);
                            if (magic == 0xEF53) { root_part = pi; break; }
                        }
                    }
                    if (root_part < 0) {
                        /* 没有可用的 ext2 分区(如 GPT 混合镜像的保护性 MBR 0xEE),
                         * 回退出厂固定布局 LBA13000, 而不是取最后一个分区 */
                        ext2_64_set_partition_offset(13000);
                        g_root_lba = 13000;
                        g_root_size = 0;
                        vga_puts("[INIT] No ext2 partition in MBR, fallback root LBA=13000\n");
                    } else {
                        mbr_ext2_found = 1;
                        ext2_64_set_partition_offset(part_lba[root_part]);
                        /* V0.13.54: 保存根分区信息供 ext2 自动扩展 */
                        g_root_lba = part_lba[root_part];
                        g_root_size = part_size[root_part];
                        vga_puts("[INIT] Using partition ");
                        char buf[16];
                        int n = root_part + 1, i = 0;
                        if (n == 0) buf[i++] = '0';
                        while (n > 0) { buf[i++] = '0' + n % 10; n /= 10; }
                        buf[i] = 0;
                        for (int j = 0; j < i / 2; j++) {
                            char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
                        }
                        vga_puts(buf);
                        vga_puts(" as root (");
                        vga_puts(root_part == 0 ? "initrd recovery" : "ext2 root");
                        vga_puts(")\n");
                    }
                } else {
                    /* MBR 中没有 0x83 分区 (GPT 混合镜像的保护性 0xEE):
                     * 使用出厂固定布局, 否则会误读 GPT 头当作 ext2 超级块 */
                    ext2_64_set_partition_offset(13000);
                    g_root_lba = 13000;
                    g_root_size = 0;
                    vga_puts("[INIT] No 0x83 partition in MBR, fallback root LBA=13000\n");
                }
            } else {
                vga_puts("[INIT] No MBR signature, using raw disk\n");
            }
        }
    }

    /* 提前初始化存储HAL（ext2需要通过它读取磁盘） */
    extern int storage_hal_init(void);
    storage_hal_init();
    klog64_log("[BOOT] storage HAL initialized");

    /* V0.20.10: AHCI 提前到 ext2 之前初始化，真机 SATA 盘直接走 AHCI */
    vga_puts("[INIT] Early AHCI/SATA init...\n");
    ahci64_init();
    {
        extern int ahci64_disk_present(void);
        extern int ahci64_read_disk(uint32_t, uint8_t, uint8_t *);
        extern void ext2_64_set_block_device(int (*rd)(uint32_t, uint8_t, uint8_t *));
        extern int usb64_init(void);
        extern int usb64_storage_present(void);
        extern int usb_storage_read_sectors(uint32_t, uint8_t, uint8_t *);
        int have_ahci = ahci64_disk_present();
        int ahci_has_root = 0;
        uint8_t probe[512];
        if (have_ahci && ahci64_read_disk(13002, 1, probe) == 0 &&
            probe[56] == 0x53 && probe[57] == 0xEF) {
            ahci_has_root = 1;
        }
        extern void storage_hal_set_ahci_root(int);
        storage_hal_set_ahci_root(ahci_has_root);

        /* 从 U 盘启动且机器内还有 SATA 盘时, 不能误把内部盘当根设备。
         * 仅当没有 MBR 0x83 根分区、且当前 SATA 盘不含出厂根分区时探测 U 盘。 */
        int usb_has_root = 0;
        if (!mbr_ext2_found && (!have_ahci || !ahci_has_root)) {
            vga_puts("[INIT] Probing USB boot...\n");
            usb64_init();
            if (!usb64_storage_present()) {
                /* UHCI可能没找到U盘, 试EHCI */
                vga_puts("[INIT] UHCI no storage, trying EHCI...\n");
                extern int ehci64_init(void);
                if (ehci64_init() == 0) {
                    extern void usb64_enumerate(void);
                    usb64_enumerate();
                }
            }
            if (usb64_storage_present() &&
                usb_storage_read_sectors(13002, 1, probe) == 0 &&
                probe[56] == 0x53 && probe[57] == 0xEF) {
                usb_has_root = 1;
            }
        }

        if (usb_has_root) {
            vga_puts("[INIT] USB mass storage found, using as root device\n");
            ext2_64_set_block_device(usb_storage_read_sectors);
            extern void storage_hal_set_device(int);
            storage_hal_set_device(1);
            ext2_64_set_partition_offset(13000);
            g_root_lba = 13000;
            g_root_size = 0;
        } else if (mbr_ext2_found) {
            /* IDE MBR 中已找到根分区, 保持 IDE 块设备 */
        } else if (have_ahci && ahci_has_root) {
            ext2_64_set_block_device(ahci64_read_disk);
        } else {
            vga_puts("[INIT] No SATA/USB disk, falling back to IDE\n");
        }
    }

    { boot_mark("fs"); vga_puts("[INIT] phase:  fs \n"); }
    /* 初始化ext2文件系统 */
    vga_puts("[INIT] Initializing 64-bit ext2 filesystem...\n");
    ext2_64_init();
    klog64_log("[BOOT] ext2 root mounted");
    vga_puts("[BOOT] step6 done (ext2)\n");
    {
        extern int event_log_save(void);
        int ev = event_log_save();
        uart64_puts(0, ev >= 0 ? "[EVENT] early save to /hepu_events.log\n"
                               : "[EVENT] early save skipped (no ext2)\n");
        /* OPEN-05: event_log seq 每次启动从 1 重计；64 位 logd 的 .cursor
         * 若跨启动保留，本次启动早期事件会被上一轮序号跳过。这里不依赖
         * event_log_save 成功：save 失败时也要清旧游标；无盘 delete 返回
         * 失败即可，桌面 logd 会自己 mkdir。 */
        {
            extern int ext2_64_delete_file(const char *);
            ext2_64_delete_file("/var/log/hepu/.cursor");
        }
    }

    /* V0.13.54: 根分区 ext2 自动扩展 (分区表 > 文件系统时扩展到全分区) */
    if (g_root_size > 0) {
        extern int ext2_64_expand_to_partition(uint32_t lba, uint32_t sectors);
        int xr = ext2_64_expand_to_partition(g_root_lba, g_root_size);
        vga_puts("[EXTRESIZE] root=");
        vga_put_hex((uint64_t)g_root_lba);
        vga_puts(" size=");
        vga_put_hex((uint64_t)g_root_size);
        vga_puts(" rc=");
        vga_put_hex((uint64_t)xr);
        vga_puts("\n");
    }

    /* V0.13.51: 分区表扫描 + 挂载状态 (P1: /cfg /data 挂载表地基) */
    {
        extern int partition64_scan(void *parts);
        typedef struct {
            int present; uint8_t type; uint32_t lba_start;
            uint32_t sectors; int fs_ext2;
        } part_t;
        part_t parts[4];
        extern void vga_put_hex(uint64_t v);
        int pr = partition64_scan(parts);
        vga_puts("[PARTS] MBR scan rc=");
        vga_put_hex((uint64_t)pr);
        vga_puts("\n");
        for (int i = 0; i < 4; i++) {
            if (parts[i].present) {
                vga_puts("[PARTS] P");
                vga_put_hex((uint64_t)(i + 1));
                vga_puts(" type=");
                vga_put_hex((uint64_t)parts[i].type);
                vga_puts(" lba=");
                vga_put_hex((uint64_t)parts[i].lba_start);
                vga_puts(" sz=");
                vga_put_hex((uint64_t)parts[i].sectors);
                vga_puts(" ext2=");
                vga_put_hex((uint64_t)(parts[i].fs_ext2 ? 1 : 0));
                vga_puts("\n");
            }
        }

        /* V0.13.56: 未格式化分区自动 mkfs (/cfg /data 就绪)
         * 出厂 P2(配置) P3(自由) 无文件系统 -> 开机自动创建 ext2 使其可用
         * 已格式化分区跳过(真机首次mkfs后不再重复)。
         * M67: 不能把 MBR 槽位号直接当 P2/P3 号——UEFI 盘槽 0 是保护性
         * 0xEE、槽 1 才是根 P1；必须跳过根分区，再按 0x83 顺序编号。 */
        extern int ext2_64_mkfs(uint32_t lba, uint32_t sectors, const char *label);
        extern uint32_t ext2_64_root_partition_offset(void);
        uint32_t root_lba = ext2_64_root_partition_offset();
        int root_idx = -1;
        for (int i = 0; i < 4; i++) {
            if (parts[i].present && parts[i].type == 0x83 &&
                parts[i].lba_start == root_lba) { root_idx = i; break; }
        }
        int aux = 0;
        for (int i = 0; i < 4; i++) {   /* P2/P3/P4 */
            if (!parts[i].present || parts[i].type != 0x83) continue;
            if (i == root_idx) continue;
            aux++;
            if (aux > 3) aux = 3;
            const char *lbl = (aux == 1) ? "HEPU_CFG" :
                              (aux == 2) ? "HEPU_DATA" : "HEPU_PART";
            if (!parts[i].fs_ext2) {
                int mr = ext2_64_mkfs(parts[i].lba_start, parts[i].sectors, lbl);
                vga_puts("[MKFS] P");
                vga_put_hex((uint64_t)(aux + 1));
                vga_puts(" (");
                vga_puts(lbl);
                vga_puts(") rc=");
                vga_put_hex((uint64_t)mr);
                vga_puts(mr == 0 ? " -> /cfg,/data ready\n" : "\n");
                parts[i].fs_ext2 = (mr == 0) ? 1 : 0;
            }
            if (parts[i].fs_ext2) {
                vga_puts("[MOUNT] P");
                vga_put_hex((uint64_t)(aux + 1));
                vga_puts(" = ");
                vga_puts(aux == 1 ? "/cfg (用户配置分区)\n" :
                         aux == 2 ? "/data (自由分区)\n" : "/part\n");
            }
        }

        /* V0.13.57: 多实例挂载 — P2(/cfg) P3(/data) 文件级访问。
         * M67: 按跳过根分区后的顺序映射槽 1/2/3，兼容 UEFI 保护性 MBR
         * （槽0=0xEE、槽1=根）与单分区盘的槽0=根两种布局。 */
        extern int ext2_64_mount_slot(int slot, uint32_t off);
        aux = 0;
        for (int i = 0; i < 4; i++) {
            if (!parts[i].present || parts[i].type != 0x83) continue;
            if (i == root_idx) continue;
            aux++;
            if (aux > 3) break;
            if (!parts[i].fs_ext2) continue;
            int ms = ext2_64_mount_slot(aux, parts[i].lba_start);
            vga_puts("[MOUNT-OK] P");
            vga_put_hex((uint64_t)(aux + 1));
            vga_puts(" rc=");
            vga_put_hex((uint64_t)ms);
            vga_puts(ms == 0 ? " mounted\n" : "\n");
        }

        /* OPEN-06: /cfg 挂载后再加载服务启停策略。
         * services_start_boot 在很早的启动序列跑过；加载后会把 disabled
         * 服务及依赖者停掉，保证当前 boot 末态一致。late boot 还没首次
         * 轮询，residentd 的 enabled 会在这里生效。 */
        extern int services_load_config(void);
        (void)services_load_config();



    }



#if defined(HEPU_S4_SELFTEST) && HEPU_S4_SELFTEST
    /* P4/S4: 64 位文件系统一致性自检（非根目录 getdents / 写回读）。
     * 失败只打印 FAIL，不阻断启动；回归脚本以串口断言判定。
     * M2-10c: 仅 S4_SELFTEST=1 回归构建运行，正常启动不跑（省 ~150M cycles）。 */
    {
        extern int fs_s4_selftest(void);
        int s4rc = fs_s4_selftest();
        vga_puts("[S4] result=");
        vga_put_hex((uint64_t)(s4rc == 0 ? 1 : 0));
        vga_puts("\n");
    }
#endif

    /* V0.13.51: 内存压力管理初始化 + 启动内存状态 */
    {
        extern void mem_pressure_collect(void *st);
        typedef struct {
            uint64_t phys_total, phys_used, phys_free;
            uint64_t kheap_total, kheap_used, kheap_peak;
            uint64_t cache_bytes;
            int cache_slots_used;
            int pressure_level;
            uint64_t reclaim_count;
        } mps_t;
        extern void vga_put_hex(uint64_t v);
        mps_t mps;
        mem_pressure_collect(&mps);
        vga_puts("[MEMPRESS] Phys free=");
        vga_put_hex(mps.phys_free);
        vga_puts(" KHEAP used=");
        vga_put_hex(mps.kheap_used);
        vga_puts("/");
        vga_put_hex(mps.kheap_total);
        vga_puts(" cache=");
        vga_put_hex(mps.cache_slots_used);
        vga_puts(" slots pressure=");
        vga_put_hex((uint64_t)mps.pressure_level);
        vga_puts("\n");
    }

    /* 注：字体加载由 gfx64_init_from_bootloader() 统一处理
     * (内嵌 DejaVuSans 子集 + NotoSansCJK 子集)，此处不再重复 */

    /* 初始化RTL8139网卡 */
    vga_puts("[INIT] Initializing 64-bit RTL8139 network...\n");
    rtl8139_init();

    /* 初始化图形子系统（VBE） */
    if (bootopts_nographics()) {
        /* 保护模式: 不 init VBE/GOP/dispi, 不建 back buffer, 不加载图形字体 */
        vga_puts("[INIT] graphics subsystem skipped (protect mode, text terminal only)\n");
    } else {
        vga_puts("[INIT] Initializing 64-bit graphics (VBE)...\n");
        gfx64_init_from_bootloader();
        /* 启用TrueType字体（如果已加载） */
        extern void gfx64_enable_ttf(int enable);
        extern void gfx64_set_font_size(int size);
        gfx64_set_font_size(16);
        gfx64_enable_ttf(1);
        vga_puts("[INIT] TrueType font enabled for graphics\n");
    }

    /* 在网络栈前显式（重新）初始化 CSPRNG：DHCP/DNS/TLS 及 getrandom
     * 都依赖它。crypto_init_core 此前已间接调用过一次 csprng_init，这里
     * 再收集一次新鲜熵并重新播种，确保网络栈使用前 CSPRNG 就绪。 */
    extern void csprng_init(void);
    csprng_init();

    { boot_mark("net"); vga_puts("[INIT] phase:  net proto \n"); }
    /* 初始化网络协议栈 */
    vga_puts("[INIT] Initializing 64-bit network stack...\n");
    net64_init();

    /* 初始化DHCP和DNS */
    vga_puts("[INIT] Initializing 64-bit DHCP client...\n");
    dhcp64_init();
    /* V0.13.19: 驱动管理器初始化(仓库延迟加载, 由 drv 命令触发) */
    vga_puts("[INIT] Initializing 64-bit DNS resolver...\n");
    dns64_init();

    /* 初始化HTTP客户端 */
    vga_puts("[INIT] Initializing 64-bit HTTP client...\n");
    http64_init();

    { boot_mark("sys_service"); vga_puts("[INIT] phase:  system service \n"); }
    /* 初始化进程管理 */
    vga_puts("[INIT] Initializing 64-bit process manager...\n");
    process64_init();

    /* V0.57.0: 注册常驻内核服务线程。
     * 进程模型此前是空转的 —— create / 就绪队列 / context_switch_64 三件套都在,
     * 但除了一行被注释掉的 init 之外, 全系统没有任何地方创建过 PCB, 所以任务管理器
     * 永远只有 idle(PID 0)、PROC: 1。这里创建真实线程: 每个都是"无限循环 + 主动让出",
     * 不返回(返回会 ret 到未定义地址), 也不做重活(不抢桌面主循环的轮询)。 */
    {
        extern int process64_create(const char *name, void (*entry)(void), int priority);
        extern void process64_yield(void);
        extern void ksvc_beat_entry(void);
        extern void khouse_entry(void);
        extern void kstat_entry(void);
        extern int process64_create_suspended(const char *name, void (*entry)(void), int priority);
        /* V0.57.0: kbeat 用最低优先级 —— 调度器是严格优先级抢占, 而桌面主循环跑在
           idle(PID0, 优先级 0)的上下文里。kbeat 若高于 idle, 它一旦可运行就永远压住
           主循环, 桌面停摆(表现为串口停在进程创建之后、画面停在 VBE 文字)。
           降到与 idle 同级后, 二者在同一队列里按 scheduler_ticks 轮转, 主循环能
           按时间片取回 CPU; 同时 kbeat 仍是真线程, 任务管理器里显示为运行态。 */
        int kbeat_pid = process64_create("kbeat", ksvc_beat_entry, 0);
        /* OPEN-06：kbeat 已存在后再登记 heartbeat，避免服务启动早于进程管理器。
         * 只登记/监督，不重复创建线程。 */
        {
            extern int services_register_heartbeat(int pid);
            extern int services_start(const char *name);
            if (kbeat_pid > 0 && services_register_heartbeat(kbeat_pid) == 0) {
                services_start("heartbeat");
            }
        }
        /* khouse / kstat: 仍然挂起。
         * 2026-11-14 试过激活(AP 调度打开 + idle 回退已就位), 结果 #GP:
         *   [EXCEPTION] vector=0xD rip=0x46 error=0xDEADBEEFCAFEBABE
         * 原因不是 idle 回不来了, 而是这两个线程干的事(hpdesk_mark_dirty /
         * g_ksvc_uptime_s)是**桌面内核上下文的共享状态**, 一旦可能在另一个核上
         * 跑, 桌面主循环正在用的状态就被并发改写。这是"桌面还没下沉到 ring3、
         * 没有契约边界"的直接后果 —— 不是加两把锁能解决的, 需要先把桌面状态
         * 收进一个明确的 owner。
         * 在此之前它们只登记、不参与调度(V0.57.1 的口径不变)。 */
        /* 2026-11-15 回退: khouse/kstat 恢复"只登记、不参与调度"。
         *
         * 昨天(SB-08)把它们改成 process64_create 让它们真跑起来, 结果冷启动
         * 4 轮里挂 1 轮、6 轮里挂 3 轮, 三种失败模式:
         *   a) [SPINLOCK] ERR addr=g_sched_lock owner=0x-1 cur=0x0(双重解锁);
         *   b) [EXCEPTION] vector=0xD rip=0xDEADBEEFCAFEBABE(跳到未初始化内存);
         *   c) 无异常无报错, 画面停在胶囊启动动画 t=0 后再不前进。
         * 共同点: AP 在**启动期**(PS/2 鼠标初始化前后)就开始调度这两个线程,
         * 而桌面那套状态(owner 槽位/z-order/脏矩形)此刻还没就位。
         *
         * 试过把 cpu_id 改成硬绑定(不再把 0 当"任意核"), 失败率反而升到 1/4 ——
         * 因为 AP 失去 kbeat 这个常驻候选后会频繁走"每核 idle 回退",
         * 那条路径的上下文初始化还不稳(DEADBEEF 就是从那出来的)。
         *
         * 结论: 启动期只允许 kbeat(prio 0, 与 idle 同级)参与调度。
         * khouse/kstat 保留为挂起态, 任务管理器里仍可见, 但不下场跑。
         * SB-08 的 AP 侧证据已经拿到(-smp 4: fpu probe cpu=0x1 ok=c8 fail=0),
         * 需要复验时临时改回 create 即可, 不作为默认配置。 */
        process64_create_suspended("khouse", khouse_entry, 2);
        process64_create_suspended("kstat", kstat_entry, 3);
    }

    /* 初始化用户态进程 */
    vga_puts("[INIT] Initializing 64-bit user process support...\n");
    user_process_init();
    { extern int user_process_cred_selftest(void);
      (void)user_process_cred_selftest(); }

#if defined(HEPU_S4_SELFTEST) && HEPU_S4_SELFTEST
    /* P4/S4: 用户态 getdents 非根目录（open("/s4dir") -> getdents64）。
     * 只在回归构建打开；发布内核不拉起任何用户自检程序。 */
    {
        extern int user_process_exec(const char *path);
        vga_puts("[S4U] Running /bin/s4getdents.elf...\n");
        if (user_process_exec("/bin/s4getdents.elf") < 0) {
            vga_puts("[S4U] s4getdents.elf not available (optional)\n");
        }
        vga_puts("[S4U] returned\n");

        /* SEC-04: 真实 ring3 负向探针 —— setuid(1000) 后裸盘读必须被拒。 */
        vga_puts("[CREDTEST] Running /bin/credtest.elf...\n");
        if (user_process_exec("/bin/credtest.elf") < 0) {
            vga_puts("[CREDTEST] credtest.elf not available (optional)\n");
        }
    }
#endif
    /* 内置 hello 自测以内核函数为入口、需旧模式映射栈到 0x6ff00000；在隔离模式下会把
     * PDPT[1] 泄漏进内核 PDPT，导致后续 ELF 进程的隔离判定误判为"与 RAM 恒等映射冲突"。
     * 故隔离模式下不创建内置 hello（它本就不适用隔离模型）。 */
#if defined(HEPU_USER_ISOLATION) && HEPU_USER_ISOLATION
    vga_puts("[USER64] isolation mode: skip built-in legacy hello self-test\n");
#else
    /* 只创建进程，不切换（切换在所有初始化完成后）；内置静态程序走 hepu_exec_static 旁路 */
    hepu_exec_static("hello", user_program_hello);
#endif

    /* ------------------------------------------------------------------
     * V0.33: 启动自检电池（HEPU_BOOT_SELFTEST 开关，默认关）
     *
     * 契约依据：OPEN_BUGS SEC-08「sec_test.elf 自动运行已改为 HEPU_BOOT_SELFTEST
     * 开关（默认关，make BOOT_SELFTEST=1 打开）」——这条约定 v0.13.68 就写下了，
     * 但代码里这十几个用户程序一直是无条件跑，约定没落地。
     *
     * 为什么要收回开关后面：
     *   1. 发布构建不该在每次开机时连跑十几个用户程序（拖慢启动、污染启动日志）；
     *   2. 自检是**验证手段**，不是系统功能 —— 它属于调试/回归通道；
     *   3. 现在用户态异常只终止该进程（SEC-07 已落地），自检失败不再拖垮整机，
     *      所以开关打开时也能安全地跑完整套。
     *
     * 打开方式：make BOOT_SELFTEST=1（见 kernel/arch/x86_64/Makefile）。
     * ------------------------------------------------------------------ */
#if defined(HEPU_BOOT_SELFTEST) && HEPU_BOOT_SELFTEST
        /* V0.33: 电池汇总用的「预期异常数」（crash_jump.elf 是故意的坏地址测试） */
        static uint64_t g_static_expected_exceptions = 0;
        extern int user_process_exec(const char *path);

        /* KERNEL_SCOPE §5-4 第 1 步: framebuffer 契约探针。
         * 验的是"用户态能不能拿到显存的物理基址与布局" —— 这是把合成搬到
         * ring3 的前提。拿不到，后面"用户态自己映射、自己合成"无从谈起。 */
        vga_puts("[FBDESC] Running /bin/fbdesc.elf...\n");
        if (user_process_exec("/bin/fbdesc.elf") < 0) {
            vga_puts("[FBDESC] fbdesc.elf not available (optional)\n");
        }
        vga_puts("[FBDESC] returned\n");

        /* KERNEL_SCOPE §5-4 第 2~4 步的实证: 光有 DESC 不够, 要有人真的
         * acquire -> 画 -> flip -> release 走一遍。这个程序覆盖的是「双缓冲
         * 下 acquire 拿到的是后台、flip 才上屏」这条语义 —— 也是整个 §5-4
         * 唯一能证明"接口真的能用"的地方。 */
        /* 注意: 这个实证程序为了"颜色明显不同于桌面", 直接把整屏画成
         * 左半纯绿(0x0000FF00)右半纯红(0x00FF0000)。开机自动跑过一次之后,
         * 那块花屏会一直留在显存里, 直到桌面第一帧把它盖掉 —— 实拍就是启动
         * 后那 6 秒"左右各一半绿红"。它是一次性判据, 不是常驻功能, 所以
         * 默认不跑; 要复核 §5-4 双缓冲语义时把下面的 0 改 1 再编一次即可。 */
        if (0) {
            vga_puts("[FBSYN] Running /bin/fbsyn.elf...\n");
            if (user_process_exec("/bin/fbsyn.elf") < 0) {
                vga_puts("[FBSYN] fbsyn.elf not available (optional)\n");
            }
            vga_puts("[FBSYN] returned\n");
        }

        /* TECH_DEBT_ROUTE §5-5 第 2 批前置: struct stat 布局探针。
         * 切 sys_stat 之前必须先能"看见"字段偏移 —— 偏移错了不会编译报错,
         * 标准回归也照样全绿, 只有 ld.so 会默默把 libc 认成主程序。 */
        vga_puts("[STATP] Running /bin/statprobe.elf...\n");
        if (user_process_exec("/bin/statprobe.elf") < 0) {
            vga_puts("[STATP] statprobe.elf not available (optional)\n");
        }
        vga_puts("[STATP] returned\n");

        /* §5-5 第 3 批前置: fd 表并发复用用例。
         * 两条真线程(CLONE_VM 共享 fd 表)各跑 400 轮 open→close, 检测
         * 号越界 / 同 fd 被两线程同时持有 / 结束后泄漏。 */
        vga_puts("[FDSTRESS] Running /bin/fdstress.elf...\n");
        if (user_process_exec("/bin/fdstress.elf") < 0) {
            vga_puts("[FDSTRESS] fdstress.elf not available (optional)\n");
        }
        vga_puts("[FDSTRESS] returned\n");

        /* §5-5 第 4 批前置: mmap/munmap/mprotect 边界用例。
         * 测的是"该拒绝的真的拒绝了" —— 校验逻辑散在业务里(5 处窗口校验、
         * 保留区相交、长度溢出), 搬家时漏一条 if 回归看不出来。 */
        vga_puts("[MMP] Running /bin/mmprobe.elf...\n");
        if (user_process_exec("/bin/mmprobe.elf") < 0) {
            vga_puts("[MMP] mmprobe.elf not available (optional)\n");
        }
        vga_puts("[MMP] returned\n");

        /* §5-5 第 5 批前置: read/write 语义用例。
         * 这批切出 fs_rw_sys.c 时牵两样不属于分发层的东西: fd offset 的读改
         * 回写(必须在 g_fd_lock 内), 和管道 IPC。只测"读一次有数据"证明不了
         * offset 还在前进, 所以要 seek(0)->读->再读->断言两段不同。 */
        vga_puts("[RW] Running /bin/rwprobe.elf...\n");
        if (user_process_exec("/bin/rwprobe.elf") < 0) {
            vga_puts("[RW] rwprobe.elf not available (optional)\n");
        }
        vga_puts("[RW] returned\n");

        /* 安全回归：用户地址访问限制（内核地址/未映射地址应被拒绝，不崩溃） */
        vga_puts("[SEC] Running user-address security regression /bin/sec_test.elf...\n");
        if (user_process_exec("/bin/sec_test.elf") < 0) {
            vga_puts("[SEC] sec_test.elf not available (optional)\n");
        }
        vga_puts("[SEC] Security regression returned, continuing boot\n");

        /* Linux 兼容层测试 */
        vga_puts("[LINUX] Running /bin/hello_linux.elf...\n");
        if (user_process_exec("/bin/hello_linux.elf") < 0) {
            vga_puts("[LINUX] hello_linux not available (optional)\n");
        }
        vga_puts("[LINUX] returned\n");

        /* V0.20.78: 动态链接测试 */
        vga_puts("[DYNLINK] Running /bin/dynhello.elf...\n");
        if (user_process_exec("/bin/dynhello.elf") < 0) {
            vga_puts("[DYNLINK] dynhello not available (optional)\n");
        }
        vga_puts("[DYNLINK] returned\n");

        /* V0.20.82: 带内部重定位的库测试 */
        vga_puts("[DYNLINK2] Running /bin/dynhello2.elf...\n");
        if (user_process_exec("/bin/dynhello2.elf") < 0) {
            vga_puts("[DYNLINK2] not available\n");
        }
        vga_puts("[DYNLINK2] returned\n");

        vga_puts("[STATIC] Running /bin/hello_static.elf...\n");
        {
            /* V0.33 SEC-12 更正：hello_static.elf **不是**故意的坏地址测试。
             *
             * 旧注释（以及旧版 expected 计数）把它当成「故意跳坏地址」，
             * 那是**误判** —— 反汇编显示它只是 write(1,msg,25) 然后 exit(42)，
             * 压根没有跳坏地址。它当时之所以炸，是因为它缺 .note.ABI-tag，
             * 被内核判成 Hepu 原生 ABI ⇒ Linux 号 exit(60) 在原生表里查不到
             * （原生 exit 是 6）⇒ 进程不肯退出 ⇒ 执行流落到后面的字符串
             * 数据上 ⇒ "He" 被解成 rex.W gs insb ⇒ CPL=3 执行 insb ⇒ #GP(0)。
             * 于是产生了那条 rip=0x4000102E 的假象。
             *
             * 现在 legacy/hello_static.c 补了 ABI note ⇒ exit(42) 正常生效 ⇒
             * 本程序干净退出，**不再产生任何异常**。
             * 真正需要「故意坏地址」来验证 SEC-07 的载体换成 crash_jump.elf。 */
            if (user_process_exec("/bin/hello_static.elf") < 0) {
                vga_puts("[STATIC] not available\n");
            }
            vga_puts("[STATIC] returned\n");
        }

        /* V0.33 SEC-12: 真正的「故意坏地址」异常测试 —— 验证 SEC-07
         * 「用户态异常只终止该进程、不整机 hlt」。
         * crash_jump.elf 显式往未映射地址 0xDEAD0000 写一个值 ⇒ #PF。
         * 它产生的 1 次用户态异常是**预期内**的，汇总判据时必须排除，
         * 否则每次都会误报 FAIL。 */
        vga_puts("[CRASH] Running /bin/crash_jump.elf (expected to fault)...\n");
        {
            extern volatile uint64_t g_user_exception_count;
            uint64_t exc_before_crash = g_user_exception_count;
            if (user_process_exec("/bin/crash_jump.elf") < 0) {
                vga_puts("[CRASH] not available\n");
            }
            g_static_expected_exceptions = g_user_exception_count - exc_before_crash;
            vga_puts("[CRASH] returned\n");
        }

        vga_puts("[GLIBC] Running /bin/glibc_test.elf...\n");
        if (user_process_exec("/bin/glibc_test.elf") < 0) {
            vga_puts("[GLIBC] not available\n");
        }
        vga_puts("[GLIBC] returned\n");

        vga_puts("[LINUX2] Running /bin/hello2.elf...\n");
        if (user_process_exec("/bin/hello2.elf") < 0) {
            vga_puts("[LINUX2] not available\n");
        }
        vga_puts("[LINUX2] returned\n");

        vga_puts("[LINUX3] Running /bin/hello3.elf...\n");
        if (user_process_exec("/bin/hello3.elf") < 0) {
            vga_puts("[LINUX3] not available\n");
        }
        vga_puts("[LINUX3] returned\n");

        vga_puts("[LINUX4] Running /bin/hello4.elf...\n");
        if (user_process_exec("/bin/hello4.elf") < 0) {
            vga_puts("[LINUX4] not available\n");
        }
        vga_puts("[LINUX4] returned\n");

        vga_puts("[L_C] Running /bin/hello_c2.elf...\n");
        if (user_process_exec("/bin/hello_c2.elf") < 0) {
            vga_puts("[L_C] not available\n");
        }
        vga_puts("[L_C] returned\n");

        /* V0.33: freestanding static-PIE 探针 —— 先用最小程序验证内核侧
         * （加载偏置 + RELATIVE 重定位 + 初始栈 auxv）是否正确，
         * 把 glibc 自身的 TLS/自重定位问题隔离在外。 */
        vga_puts("[PIEPROBE] Running /bin/pie_probe.elf...\n");
        if (user_process_exec("/bin/pie_probe.elf") < 0) {
            vga_puts("[PIEPROBE] not available (optional)\n");
        }
        vga_puts("[PIEPROBE] returned\n");

        /* V0.33: Linux 兼容层 PIE 测试（加载偏置 + Linux 号表翻译） */
        vga_puts("[LINUXPIE] Running /bin/linux_pie_demo.elf...\n");
        if (user_process_exec("/bin/linux_pie_demo.elf") < 0) {
            vga_puts("[LINUXPIE] not available (optional)\n");
        }
        vga_puts("[LINUXPIE] returned\n");

        /* fork 端到端测试 */
        vga_puts("[TEST] Running /bin/forktest.elf...\n");
        if (user_process_exec("/bin/forktest.elf") < 0) {
            vga_puts("[TEST] forktest not available (optional)\n");
        }
        vga_puts("[TEST] forktest returned\n");

        /* V0.33: 电池汇总 —— 给出可判定的结论（此前只有逐项日志，没有总判定）。
         * 判据：除 hello_static 的**故意**异常外，没有其它用户态异常
         *       （SEC-07 隔离路径计数为 0）。 */
        {
            extern volatile uint64_t g_user_exception_count;
            uint64_t total = g_user_exception_count;
            uint64_t unexpected = total - g_static_expected_exceptions;
            vga_puts("\n[SELFTEST] battery finished: exceptions total=");
            vga_put_hex(total);
            vga_puts(" expected(crash_jump)=");
            vga_put_hex(g_static_expected_exceptions);
            vga_puts(" unexpected=");
            vga_put_hex(unexpected);
            vga_puts(unexpected == 0 ? " [PASS]\n" : " [FAIL]\n");
        }

#else
    vga_puts("[SELFTEST] boot self-test battery disabled (build with BOOT_SELFTEST=1 to enable)\n");
#endif

    /* 初始化键盘驱动 */
    vga_puts("[INIT] Initializing 64-bit keyboard driver...\n");
    keyboard64_init();
    /* keyboard64_test();  跳过测试，加快启动 */



    /* 初始化PS/2鼠标 */
    vga_puts("[INIT] Initializing 64-bit PS/2 mouse...\n");
    /* 光标初始位置居中于真实分辨率, 不再写死 1024x768。
     * 写死之后在 1920x1080 上光标从 (512,384) 起步 —— 也就是偏左上, 用户第一眼
     * 看到的就是"鼠标不在屏幕中间"。mouse64_init 内部只是把坐标设为 (w/2, h/2),
     * 传真实值即可; 取不到图形信息时退回 1024x768(初始化早期可能还没设模式)。 */
    {
        int mw = 0, mh = 0, mbpp = 0;
        extern void gfx64_get_info(int *w, int *h, int *bpp);
        gfx64_get_info(&mw, &mh, &mbpp);
        if (mw <= 0 || mh <= 0) { mw = 1024; mh = 768; }
        mouse64_init(mw, mh);
    }

    /* 初始化AHCI/SATA */
    vga_puts("[INIT] Initializing 64-bit AHCI/SATA...\n");
    ahci64_init();

    /* V0.13.63: 真机 SATA 盘走 AHCI — 系统盘 ext2 块设备切换到 AHCI 读入口,
     * 否则 P2/P3 挂载仍走 IDE (真机 SATA 读不到) */
    {
        extern int ahci64_disk_present(void);
        extern int ahci64_read_disk(uint32_t, uint8_t, uint8_t *);
        extern void ext2_64_set_block_device(int (*rd)(uint32_t, uint8_t, uint8_t *));
        if (ahci64_disk_present()) ext2_64_set_block_device(ahci64_read_disk);
    }

    /* 初始化16550 UART串口 */
    extern int uart64_init(int com);
    vga_puts("[INIT] Initializing 16550 UART serial (COM1)...\n");
    uart64_init(0);  /* COM1 */

    /* 初始化AC97声卡 */
    extern int ac97_init(void);
    vga_puts("[INIT] Initializing AC'97 audio...\n");
    ac97_init();
    {
        /* services_start_boot 早于 AC97 枚举；这里只在设备真实存在时升级 audio。 */
        extern int services_audio_refresh(void);
        services_audio_refresh();
    }

    /* 初始化Hepu Desktop IPC */
    extern int hsipc_init(void);
    vga_puts("[INIT] Initializing Hepu Desktop IPC...\n");
    hsipc_init();

    /* 初始化Hepu Desktop服务 */
    extern int hs_services_init(void);
    vga_puts("[INIT] Initializing Hepu Desktop services...\n");
    hs_services_init();

    /* 初始化Hepu Desktop高级功能 */
    extern int hs_lock_init(const char *);
    extern int hs_animation_init(void);
    extern int hs_theme_engine_init(void);
    extern int hs_plugin_init(void);
    vga_puts("[INIT] Initializing Hepu Desktop extras...\n");
    hs_lock_init("hepu");
    hs_animation_init();
    hs_theme_engine_init();
    hs_plugin_init();

    /* 注册所有驱动到统一框架 */
    extern void drv_register_all64(void);
    drv_register_all64();
    extern int reg64_init(void);   /* V0.13.19: 系统注册表加载 */
    reg64_init();
    extern void gps64_init(void);   /* V0.13.20: GPS 定位服务 */
    gps64_init();
    extern int l10n64_init(void);   /* V0.13.23: 多语言框架 */
    l10n64_init();
    extern void drv_mgr64_init(void);   /* V0.13.18: 驱动管理器(仓库/下载/安装) */
    drv_mgr64_init();
    vga_puts("[OK] All drivers registered to unified framework\n");

    /* V0.13.9: 网卡驱动接线 (协议栈已由上方 net64_init 初始化)
     * V0.57.0: 这里原本只尝试 e1000_init()，曾导致部分机型网卡未初始化。
     * V0.59.x: 顺带修正了两处过时文案 —— 原来无条件打印 "RTL8139"，
     * 而实际上位的是哪种网卡由本次 init 返回值决定（QEMU 默认 e1000，
     * 老机型可能是 RTL8139），两者都不在位时才报 no NIC。 */
    extern int e1000_init(void);
    extern int rtl8139_init(void);
    extern int eth64_set_ip(uint32_t ip, uint32_t netmask, uint32_t gateway);
    int nic_rtl = (rtl8139_init() == 0);
    int nic_ok = nic_rtl ? 1 : ((e1000_init() == 0) ? 1 : 0);
    if (nic_ok) {
        /* V0.13.9: 静态 IP (10.0.2.15/24) — 测试环境无 DHCP 服务器 */
        eth64_set_ip(0x0A00020F, 0xFFFFFF00, 0x0A000202);  /* 10.0.2.15 / 10.0.2.2 */
        /* V0.57.0: 网卡初始化后再回写一次真实 MAC (eth64_init 早于网卡 init,
         * 当时只能拿到全 0 而退化成硬编码 MAC, 会让应答帧被硬件过滤丢掉) */
        extern void eth64_update_mac(void);
        eth64_update_mac();
        if (nic_rtl) {
            vga_puts("[OK] Network up (RTL8139 + TCP/IP, static 10.0.2.15)\n");
            klog64_log("[BOOT] network up (RTL8139, static IP)");
        } else {
            vga_puts("[OK] Network up (E1000 + TCP/IP, static 10.0.2.15)\n");
            klog64_log("[BOOT] network up (E1000, static IP)");
        }
    } else {
        vga_puts("[NET] No NIC found, network stack idle\n");
        klog64_log("[BOOT] no NIC found, network idle");
    }

    /* network 服务在 services_start_boot 时只能是 STUB（网卡尚未枚举）；
     * NIC 初始化完成后按真实驱动在位情况升级，无网卡保持 STUB。 */
    {
        extern int services_network_refresh(void);
        services_network_refresh();
    }

    /* 初始化存储硬件抽象层（已在前面初始化，这里跳过） */
    /* storage_hal_init();  已在ext2初始化前调用 */

    /* 初始化网络硬件抽象层 */
    extern int net_hal_init(void);
    net_hal_init();

    /* 初始化BSD Socket API */
    extern int socket64_init(void);
    socket64_init();

    /* 初始化字体管理器 */
    vga_puts("[INIT] Initializing 64-bit font manager...\n");
    font64_init();

    /* 初始化窗口管理器 */
    vga_puts("[INIT] Initializing 64-bit window manager...\n");
    window64_init();

    /* 初始化文件管理器 */
    vga_puts("[INIT] Initializing 64-bit file manager...\n");
    fm64_init();

    /* 初始化系统设置 */
    vga_puts("[INIT] Initializing 64-bit system settings...\n");
    syssettings64_init();

    /* 初始化记事本 */
    vga_puts("[INIT] Initializing 64-bit notepad...\n");
    notes64_init();

    /* 初始化终端增强 */
    vga_puts("[INIT] Initializing 64-bit terminal enhancement...\n");
    term64_init();

    /* 初始化应用商店 */
    vga_puts("[INIT] Initializing 64-bit app store...\n");
    appstore64_init();

    /* 初始化RTC */
    vga_puts("[INIT] Initializing 64-bit RTC...\n");
    rtc64_init();

    /* V0.55 P2/P3: 加载账户; 首启向导延迟到桌面/文本通道确定后运行 */
    auth64_init();
    rtc64_load_system_conf();
    int need_oobe = !auth64_is_configured();
    if (need_oobe) {
        vga_puts("\n[HepuOS] First boot detected, setup wizard pending...\n\n");
        klog64_log("[OOBE] first boot, wizard pending");
    } else {
        klog64_log("[ACCOUNT] configured, skip OOBE");
    }

    /* 显示内存信息 */
    vga_puts("\n[INFO] Kernel stack: ");
    vga_put_hex((uint64_t)kernel_stack);
    vga_puts(" - ");
    vga_put_hex((uint64_t)kernel_stack_top);
    vga_puts("\n");

    /* 显示EFER MSR */
    uint64_t efer = x86_64_read_msr(0xC0000080);
    vga_puts("[INFO] EFER MSR: ");
    vga_put_hex(efer);
    vga_puts("\n");

    /* 初始化完成 */
    vga_puts("\n========================================\n");
    vga_puts("  64-bit Kernel Initialization Complete!\n");
    vga_puts("  Starting Shell...\n");
    vga_puts("========================================\n");

    /* M2-10c: 启动阶段结束，恢复正常全量日志（桌面/用户态/测试输出原样保留） */
    { extern void console_set_boot_verbose(int verbose); console_set_boot_verbose(1); }

    /* 尝试启动桌面环境，失败则启动Shell */
    { boot_mark("app_framework"); vga_puts("[INIT] phase:  app framework \n"); }
    boot_ev_stage(5, "DESKTOP-BEGIN", 0, 1920, 1080, 32, 0, 0, "calling desktop64_init");
    if (desktop64_init() == 0) {
        vga_puts("[INIT] Desktop environment ready\n");
        {
            extern void gfx64_get_info(int *, int *, int *);
            int dw = 0, dh = 0, db = 0;
            gfx64_get_info(&dw, &dh, &db);
            boot_ev_stage(6, "DESKTOP-OK", 0, dw, dh, db, 0, 0, "GUI main loop ready");
            boot_ev_flush_disk();
        }

        /* V0.57.0 B组: Lua 5.4 解释器自检。放在桌面渲染之后执行 ——
           即使 Lua 侧出问题, 桌面画面已经画完, 串口日志也能拿到完整结果。
           跑通即证明: 1MB 加载区、内核版 libm/setjmp、kheap 分配器三者都可用。 */
        {
            extern int lua64_selftest(void);
            vga_puts("[LUA64] selftest start\n");
            lua64_selftest();
        }

        /* V0.57.0: 启动期校准若超时失败(smp_init 阶段 PIT tick 未必已推进), 定时器
           会退化到 ICR=6250 —— 那是"假设 100MHz 总线"的旧魔数, QEMU 实测约 31MHz,
           tick 会快约 4 倍(影响 CPU 占用率/uptime 精度)。此处 tick 已确定在跑,
           补做一次精确校准把频率拉回真实值。注意不能放在 irq64_init 之后立即做,
           那个时刻访问 APIC 寄存器会触发页错误(CR2=0xF00003E0)。 */
        extern int apic64_timer_needs_recal(void);
        extern int apic64_timer_recalibrate(void);
        if (apic64_timer_needs_recal() && apic64_timer_recalibrate() == 0)
            vga_puts("[OK] APIC timer recalibrated at desktop\n");

        {
            extern uint64_t g_kernel_tick64;
            extern uint64_t apic64_hpet_tick_count(void);
            vga_puts("[HPET] tick对账 kernel_tick="); vga_put_hex(g_kernel_tick64);
            vga_puts(" hpet_tick="); vga_put_hex(apic64_hpet_tick_count());
            vga_puts("\n");
        }
        klog64_log("[GUI] desktop environment ready");
        {
            extern int event_log_save(void);
            int ev = event_log_save();
            uart64_puts(0, ev >= 0 ? "[EVENT] saved to /hepu_events.log\n"
                                   : "[EVENT] save skipped (no ext2)\n");
        }

        /* Crypto 完整懒加载 + TLS (延迟到桌面后，启动更快) */
        extern void crypto_init_full_lazy(void);
        extern void hepu_tls_init(void);
        crypto_init_full_lazy();
        hepu_tls_init();
        vga_puts("[OK] Crypto full + TLS ready\n");

        /* TLS 1.2 端到端开机自检：默认关闭，仅 TLS_E2E_SELFTEST=1 测试构建
         * 编入。DHCP 就绪后自动跑一次真实握手 + 加密 GET，结果打串口；
         * 默认构建（gate.sh / regress64.sh）不进入这段代码。 */
#if defined(HEPU_TLS_E2E_SELFTEST) && HEPU_TLS_E2E_SELFTEST
        {
            extern void tls12_e2e_selftest(void);
            tls12_e2e_selftest();
        }
#endif

        /* ---------------------------------------------------------------
         * 用户程序注册与启动
         *
         * 背景：镜像构建脚本此前只往根分区写字体/壁纸/光标，**从未创建 /bin**
         * —— 于是 autostart 和自检电池里所有 /bin 下的 .elf 都是 "not found"，
         * 系统跑起来后一个用户进程都没有。现在 /bin 已打包（见 tools/build_uefi_dual.py 的 elf_dirs 打包步骤），这里把程序登记并启动。
         *
         * autorun 只放**确定会自己退出**的三个：hello 验证 ELF64 主路径、
         * ps 验证进程表读取、sec_test 验证地址访问限制。
         * forktest/comptest 有各自的测试通道（BOOT_SELFTEST），不在这里
         * 无条件跑 —— 它们会在启动阶段占用较长时间。
         * --------------------------------------------------------------- */
        {
            /* V0.58.3: ps 已修好并放回 autorun。
             * 修了三处：① 缺 _start 导致入口退化成段首 put_int 的地址；
             * ② sys_ps 自己 typedef 的 process_t 与真实结构字段顺序不符，
             *    NAME/PAGES 读到的是错位数据；③ 逐字符 write 让输出在串口上
             *    与内核日志交错。现在实测输出 idle/kbeat/khouse/kstat 四行正常。 */
            static const char *autorun[] = {
                "/bin/hello.elf",
                "/bin/sec_test.elf",
                "/bin/clone_test.elf",
                "/bin/ps.elf",
            };
            vga_puts("[REG] user programs registered, starting autorun set...\n");
            for (unsigned i = 0; i < sizeof(autorun) / sizeof(autorun[0]); i++) {
                const char *av[1] = { autorun[i] };
                vga_puts("[REG] exec ");
                vga_puts(autorun[i]);
                int pid = hepu_exec(autorun[i], 1, av);
                if (pid < 0) {
                    vga_puts(" -> not found\n");
                } else {
                    vga_puts(" -> exited (pid=");
                    vga_put_hex((uint64_t)pid);
                    vga_puts(")\n");
                }
            }
            vga_puts("[REG] autorun done\n");

            /* UPROC ABI 取证探针（不改变上面四条 autorun 清单）：
             * ① 不存在路径 → HEPU_E_NOENT(-2)；② 带 argv 的现有程序 → 栈回读 argv[1..]。 */
            {
                static const char *const noent_argv[] = { "/bin/no_such_uproc.elf" };
                vga_puts("[REG] uproc noent probe /bin/no_such_uproc.elf\n");
                hepu_exec("/bin/no_such_uproc.elf", 1, noent_argv);

                static const char *const argv_probe[] = { "/bin/comptest.elf", "uproc1", "uproc2" };
                vga_puts("[REG] uproc argv probe /bin/comptest.elf uproc1 uproc2\n");
                hepu_exec("/bin/comptest.elf", 3, argv_probe);
            }
        }

        /* SB-08: BSP 侧浮点自检一次(AP 侧由 kstat 持续跑) */
        { extern int sb08_fpu_probe(void);
          int r = sb08_fpu_probe();
          vga_puts("[SB08] bsp probe ");
          vga_puts(r ? "PASS" : "FAIL");
          vga_puts("\n"); }
        /* 三层模型第一层: 显示后端等价性自检(同一帧经 lfb 与 mirror 提交必须一致)。
         * 放在进桌面主循环之前 —— 之后画面就归桌面管了。 */
        { extern int gfx64_display_backend_selftest(void);
          gfx64_display_backend_selftest(); }
        /* 上次异常横幅: CMOS 里有崩溃摘要就报出来并清掉 */
        {
            extern int crash_nvram_load(uint32_t *stop, uint64_t *rip, uint64_t *cr2);
            extern void crash_nvram_clear(void);
            extern void serial_puts(uint16_t, const char *);
            extern void serial_hex(uint64_t);
            uint32_t stop; uint64_t rip, cr2;
            if (crash_nvram_load(&stop, &rip, &cr2)) {
                serial_puts(0x3F8, "[CRASH-LAST] previous abnormal halt: STOP=0x");
                serial_hex(stop);
                serial_puts(0x3F8, " rip=0x");
                serial_hex(rip);
                serial_puts(0x3F8, " cr2=0x");
                serial_hex(cr2);
                serial_puts(0x3F8, "\n");
                crash_nvram_clear();
            }
        }
        /* 诊断自检套件: 只验零件, 不停机 */
        {
            extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max_size);
            extern int diag_selftest64(void);
            uint8_t db[4];
            if (ext2_64_read_file("/diag_selftest", db, 4) > 0) {
                vga_puts("[SELFTEST] /diag_selftest found -> diag battery\n");
                diag_selftest64();
            }
        }
        /* 自测入口: 根分区里有 /bsod_selftest 时自动跑一次 bsod。
         * 目的是让诊断链路在无头环境也能验证 —— 不依赖串口注入，也不
         * 依赖桌面终端交互。正常镜像里没有这个文件，不会触发。 */
        {
            extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max_size);
            uint8_t sb[4];
            if (ext2_64_read_file("/bsod_selftest", sb, 4) > 0) {
                extern void cmd_bsod64(void);
                vga_puts("[SELFTEST] /bsod_selftest found -> bsod\n");
                cmd_bsod64();
            }
        }
        /* 串口 shell 旁路（V0.62.x）: 图形模式的桌面主循环是阻塞的，
         * 启动后无法再从串口敲命令。这里在进桌面之前给串口一个窗口——
         * 若 COM1 RX 已有字符（自动化脚本在启动阶段写入），先跑一次 shell，
         * 跑完再进桌面。这使 sysprof / 探针类命令可以纯串口驱动，
         * 不必依赖桌面终端的坐标点击。 */
        {
            extern int uart64_haschar(int com);
            if (uart64_haschar(0)) {
                vga_puts("[INIT] serial shell (pre-desktop) entered\n");
                shell64_run();
                vga_puts("[INIT] serial shell exited, entering desktop\n");
            }
        }
        /* M2-04b 取证旁路：根分区里有 /sdlinput_autorun 时，先进桌面初始化
         * 之后、桌面主循环之前跑一次 SDL 输入探针。桌面主循环是阻塞的，
         * 串口也只能在进桌面前抢一个窗口，靠敲命令跑探针太不稳（实测
         * 冷启动一半概率串口窗口没抢到）。用一个标记文件把探针固定在
         * 启动路径上，取证只看串口，不依赖时序。正常镜像没有这个文件。 */
        {
            extern int ext2_64_read_file(const char *path, uint8_t *buf, uint32_t max_size);
            extern int hepu_exec(const char *path, int argc, const char *const argv[]);
            uint8_t ar[4];
            /* M2-07: 除固定探针外，支持用 /sdlinput_cmd 指定任意命令（空格分
             * argv），这样跑 Xorg/steam 这类外部程序不用改内核、不用重编。
             * 格式：`/usr/bin/Xorg -version -logfile /dev/stderr`
             * 缺省仍走 /bin/m1_sdlinput.elf -c。 */
            static uint8_t cmdline[256];
            static char cmdbuf[256];
            static const char *argp[16];
            int nargs = 0;
            int cmdlen = 0;
            int have_cmd = 0;
            if (ext2_64_read_file("/sdlinput_cmd", cmdline, sizeof(cmdline) - 1) > 0) {
                cmdlen = 0;
                for (int i = 0; i < (int)sizeof(cmdline) - 1; i++) {
                    uint8_t c = cmdline[i];
                    if (!c) break;
                    if (c == '\r' || c == '\n') break;
                    cmdbuf[cmdlen++] = (char)c;
                }
                cmdbuf[cmdlen] = 0;
                have_cmd = (cmdlen > 0);
            }
            if (have_cmd) {
                int i = 0;
                while (i < cmdlen && nargs < 15) {
                    while (i < cmdlen && cmdbuf[i] == ' ') i++;
                    if (i >= cmdlen) break;
                    argp[nargs++] = &cmdbuf[i];
                    while (i < cmdlen && cmdbuf[i] != ' ') i++;
                    if (i < cmdlen) cmdbuf[i++] = 0;
                }
                argp[nargs] = 0;
            }
            if (have_cmd && nargs > 0) {
                vga_puts("[SELFTEST] /sdlinput_cmd -> ");
                vga_puts(argp[0]);
                vga_puts("\n");
                int rr = hepu_exec(argp[0], nargs, argp);
                vga_puts("[SELFTEST] cmd returned ");
                char nb[12]; int ni = 0, neg = (rr < 0);
                unsigned v = neg ? (unsigned)(-rr) : (unsigned)rr;
                do { nb[ni++] = (char)('0' + v % 10); v /= 10; } while (v && ni < 11);
                if (neg) vga_puts("-");
                while (ni > 0) { char c[2]; c[0] = nb[--ni]; c[1] = 0; vga_puts(c); }
                vga_puts("\n");
            } else if (ext2_64_read_file("/sdlinput_autorun", ar, 4) > 0) {
                /* M2-05b：sopwith 用 -c（单人 vs 电脑）直接开局，跳过
                 * 标题页的网络菜单 —— 那套菜单要 asyn/网络，跑不通。
                 * argv 由本探针给，游戏本体保持原样不改。 */
                static const char *const av[] = { "/bin/m1_sdlinput.elf", "-c" };
                vga_puts("[SELFTEST] /sdlinput_autorun -> /bin/m1_sdlinput.elf -c\n");
                int rr = hepu_exec("/bin/m1_sdlinput.elf", 2, av);
                vga_puts("[SELFTEST] sdlinput returned ");
                char nb[12]; int ni = 0, neg = (rr < 0);
                unsigned v = neg ? (unsigned)(-rr) : (unsigned)rr;
                do { nb[ni++] = (char)('0' + v % 10); v /= 10; } while (v && ni < 11);
                if (neg) vga_puts("-");
                while (ni > 0) { char c[2]; c[0] = nb[--ni]; c[1] = 0; vga_puts(c); }
                vga_puts("\n");
            }
        }
        (void)desktop64_run();
        /* K2：用户桌面未起来或运行后退出了。不再回退 hpdesk；
         * 把当前帧缓冲切成 80x25 文本控制台，落到文本 shell。 */
        vga_puts("[INIT] Final desktop ended, falling back to text mode\n");
        boot_ev_stage(6, "DESKTOP-FALLBACK", -3, 1920, 1080, 32, 0, 0,
                      "userspace desktop failed or exited, text mode");
        boot_ev_flush_disk();
        { extern void desktop64_text_fallback_begin(void); desktop64_text_fallback_begin(); }
    } else {
        boot_ev_stage(6, "DESKTOP-FALLBACK", -1, 1920, 1080, 32, 0, 0,
                      "desktop64_init failed, text shell");
        boot_ev_flush_disk();
    }
    vga_puts("[INIT] Falling back to text shell\n");
    /* 保护模式(hepu.graphics=0)下桌面初始化被跳过, 桌面路径里的 usb64_init()
     * 不会执行; 这里独立枚举 USB HID 键盘, 供文本 shell 双源合流(USB 优先 PS/2 兜底)。
     * 不依赖图形后端, 仅初始化主机控制器与 HID 队列。 */
    if (bootopts_nographics()) {
        extern int  usb64_init(void);
        extern void usb64_kbd_flush(void);
        extern void keyboard64_flush(void);
        if (usb64_init() == 0) {
            vga_puts("[INIT] USB HID subsystem ready (protect mode)\n");
        }
        keyboard64_flush();
        usb64_kbd_flush();
    }
    /* 图形化不可用或桌面失败: 文本模式作为首启向导兜底通道。
     * 保护模式(hepu.graphics=0)下图形化向导整体跳过, 直接进 shell。 */
    if (need_oobe && !bootopts_nographics_forced()) {
        vga_puts("[HepuOS] Text-mode setup wizard (GUI unavailable)\n");
        oobe64_run();
    }
    shell64_run();
}

/* 从汇编入口调用的C函数（设置Multiboot信息） */
void x86_64_set_boot_info(uint32_t magic, uint64_t mb_info)
{
    g_mb_magic = magic;
    g_mb_info_addr = mb_info;
}
