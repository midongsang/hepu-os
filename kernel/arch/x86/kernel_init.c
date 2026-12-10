/* ============================================================================
 * 赫普OS - 内核初始化函数
 * 从 kernel.c 拆分（大文件拆分目标<500行）
 * 包含：hepu_sched_init/hepu_mem_init/hepu_irq_init
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "hepu.h"
extern void syscall_dbg_check(const char *);
extern void serial_puts(unsigned short, const char *);
#include "vga.h"
#include "types.h"
#include "gdt.h"
#include "idt.h"
#include "fingerprint.h"
extern hepu_fingerprint_t hepu_fingerprint;
#include "mm.h"
#include "paging.h"
#include "kheap.h"
#include "iosched.h"
#include "sched.h"
#include "process.h"
#include "syscall.h"
#include "hal.h"
#include "ipc.h"
#include "string.h"
#include "pic.h"
#include "pit.h"
#include "irq.h"
#include "keyboard.h"
#include "tss.h"
#include "initrd.h"
#include "vfs.h"
#include "devfs.h"
#include "net.h"
#include "touch.h"
#include "smp.h"
#include "dynld.h"
#include "../drivers/usb/usb_core.h"
#include "pm.h"
#include "security.h"
#include "dtb.h"
#include "audio.h"
#include "camera.h"
#include "bluetooth.h"
#include "wifi.h"
#include "arp.h"
#include "dhcp.h"
#include "dns.h"
#include "icmp.h"
#include "http.h"
#include "tls.h"
#include "tcp.h"
#include "websocket.h"
#include "x509.h"
#include "csprng.h"
#include "ecdhe.h"
#include "sha.h"
#include "hmac.h"
#include "hkdf.h"
#include "rsa.h"
#include "http2.h"
#include "tls_handshake.h"
#include "quic.h"
#include "http3.h"
#include "doq.h"
#include "quic_0rtt.h"
#include "quic_migration.h"
#include "quic_recovery.h"
#include "mp_quic.h"
#include "quic_datagram.h"
#include "qpack_dynamic.h"
#include "init_sequence.h"
#include "klog.h"
#include "kunit.h"
#include "kbench.h"
#include "kunit_log.h"
#include "services.h"
#include "gpu.h"
#include "sensors.h"
#include "gps.h"
#include "ota.h"
#include "codec.h"
#include "compositor.h"
#include "input.h"
#include "trace.h"
#include "media.h"
#include "camera_hal.h"
#include "ril.h"
#include "appframework.h"
#include "packagemanager.h"
#include "notification.h"
#include "windowsystem.h"
#include "share.h"
#include "account.h"
#include "systemui.h"
#include "webengine.h"
#include "ai.h"
#include "security2.h"
#include "media2.h"
#include "desktopmode.h"
#include "gameframework.h"

/* 进程与调度初始化——从 hepu_kernel_main 提取 */
void hepu_sched_init(void)
{
    vga_puts("=== process subsystem ===\n");
    sched_init();
    syscall_dbg_check("after-sched");
    process_init();
    syscall_dbg_check("after-proc");
    extern void domain_init(void);
    domain_init();
    extern void qos_init(void);
    qos_init();
    ipc_init();
    extern void ipc_sem_init(void);
    ipc_sem_init();
    extern void ipc_mutex_init(void);
    ipc_mutex_init();
    extern void ipc_cond_init(void);
    ipc_cond_init();
    extern void ipc_fifo_init(void);
    ipc_fifo_init();
    extern void ipc_perm_init(void);
    ipc_perm_init();
    /* V6.64: 服务注册表初始化（微内核服务发现） */
    extern void service_init(void);
    service_init();
    syscall_dbg_check("after-ipc");
    unified_driver_init();
    /* V6.88: AHCI/SATA驱动初始化（真机磁盘访问必需） */
    extern void ahci_init(void);
    ahci_init();
    /* V6.50: 显存分配器初始化 */
    extern void vram_init(void);
    vram_init();
    extern void vram_selftest(void);
    vram_selftest();
    /* V6.50: IO调度器初始化（在IDE驱动初始化之后） */
    extern void iosched_init(int);
    iosched_init(IOSCHED_NOOP);
    extern void iosched_selftest(void);
    iosched_selftest();
    /* V6.50: 文件系统日志初始化和自测 */
    extern void journal_init(void);
    journal_init();
    extern void journal_selftest(void);
    journal_selftest();
    /* V6.50: 存储加密自测 */
    extern void crypto_selftest(void);
    crypto_selftest();
    /* V6.50: 快照初始化和自测 */
    extern int snapshot_init(void);
    snapshot_init();
    extern void snapshot_selftest(void);
    snapshot_selftest();
    /* V6.50: 统一内存初始化和自测 */
    extern int umem_init(void);
    umem_init();
    extern void umem_selftest(void);
    umem_selftest();
    /* V6.50: 透明压缩文件系统初始化和自测 */
    extern int transcomp_init(void);
    transcomp_init();
    extern void transcomp_selftest(void);
    transcomp_selftest();
    /* V6.50: Hepu虚拟显存初始化和自测
     * V6.76: 使用VVRAM_DEFAULT_SIZE(64MB), 内部会动态降级到可用大小 */
    extern int vvram_init(uint32_t);
    vvram_init(0);  /* 0=使用默认大小 */
    extern void vvram_selftest(void);
    vvram_selftest();
    /* V6.80: 图形系统自测
     * V0.10.5: 暂时禁用旧版gfx_selftest(BIOS环境下vga_gfx_init设置VGA模式13h可能卡住),
     * 新版可插拔图形子系统(gfx_subsystem_selftest)会处理VGA文本模式/VBE降级 */
    /* extern void gfx_selftest(void); gfx_selftest(); */
    extern void serial_puts(uint16_t, const char *);
    serial_puts(0x3F8, "[GFX-TEST] legacy gfx_selftest disabled (using pluggable gfx subsystem)\n");
    /* V7.00: 可插拔图形子系统初始化和自测 */
    /* D-7 第二步: 32 位真彩色。
     * 桌面是按 24 位真彩色画的（0x2D3748 这类 0xRRGGBB），VGA 0x13 只有 8bpp
     * 索引色 —— 0x2D3748 会被当成调色板索引 0x48 去查，查不到就是黑屏。
     * 这里用 bochs dispi 把显示切成 32bpp 并回填 gfx_* 全局量,
     * 必须在下面 gfx_*_register / gfx_probe_backend 之前 —— 后端探测看的就是它们。
     *
     * 此刻分页还没开(第 295 行才 paging_enable), LFB 物理地址可直接访问,
     * 所以只设模式不映射; 映射放到 paging_enable 之后补。 */
    {
        extern int bochs_dispi_init(uint32_t, uint32_t, uint32_t);
        extern uint32_t bochs_dispi_fb_phys(void);
        extern uint32_t bochs_dispi_width(void);
        extern uint32_t bochs_dispi_height(void);
        extern uint32_t bochs_dispi_bpp(void);
        extern int gfx_width, gfx_height, gfx_bpp;
        extern uint8_t *gfx_fb_addr;
        /* P1-2: 与 64 位桌面同分辨率。64 位 hpdesk 按 1920x1080 / 150% 设计
         * (VISUAL_SPEC.md), 32 位若停在 640x480, 侧栏 500 逻辑像素直接装不下,
         * 共用桌面前提就是两边同屏。 */
        if (bochs_dispi_init(1920, 1080, 32) == 0) {
            gfx_width  = (int)bochs_dispi_width();
            gfx_height = (int)bochs_dispi_height();
            gfx_bpp    = (int)bochs_dispi_bpp();
            gfx_fb_addr = (uint8_t *)bochs_dispi_fb_phys();
            {   /* M70-4c: dispi 走 32bpp，扫描格式与绘制格式一致 */
                extern int gfx_out_bpp, gfx_out_pitch, gfx_pitch;
                gfx_out_bpp = gfx_bpp;
                gfx_out_pitch = (int)(bochs_dispi_width() * (bochs_dispi_bpp() / 8));
                (void)gfx_pitch;
            }
            /* 行跨距必须一起改：gfx_pitch 默认是 GFX_WIDTH(320)，那是 8bpp 的老口径。
             * 真彩色下一行 640*4=2560 字节，凡是按 gfx_pitch 算行偏移的直写路径
             * （字符、图标符号等不走 backend 的老函数）都会错位 —— 表现就是整屏
             * 横向条纹。 */
            /* 单缓冲直写: framebuffer 必须指向 LFB。
             * 32 位图形有两条并存的绘制路径 —— graphics.h 的 gfx_* 走 backend
             * 直写 LFB，而 gfx_write_pixel_rgb / gfx_draw_string 这类老 API 写的是
             * 全局 framebuffer。它默认 = back_buffer（按 8bpp 320x200 分配的数组），
             * 在 32bpp 640x480 下写就是越界+错位，屏幕表现为整片横向条纹。
             * 把 framebuffer 指到 LFB 之后两条路一致；gfx_flip() 里已有
             * "framebuffer == gfx_fb_addr 就 return" 的单缓冲判定。 */
            {
                extern uint8_t *framebuffer;
                extern uint8_t *gfx_draw_target;
                /* 绘制目标 -> back_buffer, 不再是 LFB。
                 * 这样三条绘制路径都落在一块内存缓冲, 由 present 一次提交,
                 * 才有双缓冲(和无残影); 直写 LFB 时"画"和"显示"是同一件事,
                 * 没有任何中间状态可观测。 */
                framebuffer = gfx_draw_target;
                serial_puts(0x3F8, "[GFX] framebuffer -> draw target (double-buffer)\n");
            }
            {
                extern int gfx_pitch;
                gfx_pitch = (int)(bochs_dispi_width() * (bochs_dispi_bpp() / 8));
                serial_puts(0x3F8, "[GFX] gfx_pitch=");
                extern void serial_puthex(uint16_t, uint32_t);
                serial_puthex(0x3F8, (uint32_t)gfx_pitch);
                serial_puts(0x3F8, "\n");
            }
            /* P3-13: 显存到这里才真正存在, 而分页早在 hepu_mem_init 里就开了
             * （那段 D-7 映射跑在 bochs_dispi_init 之前, 读到的还只是 0）。
             * 所以 LFB 的映射必须在这里补 —— 错过这一步, 之后所有对
             * 0xFD000000 的直写都落在未映射地址上, 桌面永远黑。 */
            {
                extern page_directory_t *paging_get_kernel_dir(void);
                extern int paging_map(page_directory_t *, uint32_t, uint32_t, uint32_t);
                uint32_t lbase = (uint32_t)(uintptr_t)gfx_fb_addr;
                if (lbase >= 0x10000000u) {
                    uint32_t lbytes = (uint32_t)gfx_width * (uint32_t)gfx_height * 4u;
                    int lok = 1;
                    for (uint32_t off = 0; off < lbytes; off += 4096u) {
                        if (paging_map(paging_get_kernel_dir(), lbase + off,
                                       lbase + off, PAGE_PRESENT | PAGE_WRITE) != 0) {
                            lok = 0; break;
                        }
                    }
                    serial_puts(0x3F8, lok ? "[GFX] LFB mapped (after dispi init)\n"
                                           : "[GFX] LFB map FAILED (after dispi init)\n");
                }
            }
            /* VBE 后端内部状态同样要跟上, 否则它仍按 320x200@8bpp 算行跨距 */
            {
                extern void gfx_vbe_sync_mode(void);
                gfx_vbe_sync_mode();
            /* 绘制目标动态扩展 —— 位置有讲究:
             * 必须在 bochs_dispi_init 之后(此刻 gfx_width/height 才是真实分辨率),
             * 也必须在 hepu_mem_init 之后(此刻 kmalloc 才可用)。
             * 之前放在 hepu_mem_init 末尾是错的: 那个函数跑在显卡初始化之前,
             * 读到的还是 1920x1080, need <= GFX_MAX_BUF, 永远 no-op ——
             * 实测 2560x1600 下只有前 810 行有内容, 正是"静默退回静态缓冲"。 */
            {
                extern int gfx_target_realloc(int w, int h);
                gfx_target_realloc(gfx_width, gfx_height);
            }
            }
            /* M70-5: 引导期模式（stage2 按 EDID/请求挑的）可能与 dispi 不同。
             * 这里把"引导模式记录"同步成 dispi 实际设下的模式 ——
             * 否则 init_sequence 的 gfx_boot_vbe_present() 分支会拿旧引导
             * 模式再跑一次 vga_gfx_init，把 gfx_* 改回旧分辨率，而硬件
             * 已经是 1920x1080x32，present 按错 pitch 提交就是整屏条纹。 */
            {
                extern void gfx_set_vbe_info(int w, int h, uint8_t *fb, int pitch, int bpp);
                extern int gfx_out_bpp, gfx_out_pitch;
                gfx_set_vbe_info(gfx_width, gfx_height, gfx_fb_addr, gfx_out_pitch, gfx_out_bpp);
            }
            serial_puts(0x3F8, "[GFX] true-color mode applied: ");
            extern void serial_puthex(uint16_t, uint32_t);
            serial_puthex(0x3F8, (uint32_t)gfx_width);
            serial_puts(0x3F8, "x");
            serial_puthex(0x3F8, (uint32_t)gfx_height);
            serial_puts(0x3F8, "@32bpp fb=0x");
            serial_puthex(0x3F8, (uint32_t)(uintptr_t)gfx_fb_addr);
            serial_puts(0x3F8, "\n");
        } else {
            serial_puts(0x3F8, "[GFX] dispi unavailable, keep default 320x200@8bpp\n");
        }
    }
    extern void gfx_vga_register(void);
    extern void gfx_gop_register(void);
    extern void gfx_virtio_register(void);
    extern void gfx_vbe_register(void);
    extern int gfx_probe_backend(void);
    extern void gfx_subsystem_selftest(void);
    gfx_vga_register();
    gfx_gop_register();
    gfx_virtio_register();
    gfx_vbe_register();
    gfx_probe_backend();
    gfx_subsystem_selftest();
    /* V7.12: 字体管理器初始化 */
    extern void font_manager_init(void);
    font_manager_init();
    /* V7.17: TrueType字体解析器初始化 */
    extern void tt_font_init(void);
    tt_font_init();

    /* FPU 初始化。
     * TrueType 光栅化(32 位直接编译 64 位 ttf64.c)用 float 做贝塞尔细分与扫描线求交, 需要硬件
     * x87。32 位此前从来没有 fninit 过(只有 64 位 arch/x86_64/x86_64.c 有),
     * 而且 context_switch 不保存 FPU 状态 —— 所以这里必须显式清 CR0.EM/TS。
     * 当前用户态程序(user/*.c)都不含 float/double, 所以不存在与用户态争用
     * FPU 上下文的情况; 一旦将来用户态开始用浮点, 就必须在进程切换里
     * fxsave/fxrstor, 否则状态会串。 */
    __asm__ volatile("fninit");
    {
        uint32_t cr0;
        __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
        cr0 &= ~((1u << 2) | (1u << 3));   /* 清 EM(bit2) 与 TS(bit3) */
        cr0 |=  (1u << 1);                 /* 置 MP(bit1): 等 WAIT/FWAIT 生效 */
        __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
    }

    /* 加载 32 位 UI 字体：DejaVu ASCII + M5 中文轮廓合并字体。
     * 旧 42KB DejaVuSans-Subset 不含汉字，32 位切到中文后所有 UI 汉字
     * 都会空白；合并字体由 tools/gen_ui_font32.py 生成，仍走同一 ttf64
     * 解析器。失败不致命: font32.c 会退回点阵兜底。 */
    {
        extern const unsigned char hepu_ui_font32_data[];
        extern const unsigned int hepu_ui_font32_data_len;
        extern int f32_ttf_init(const unsigned char *data, uint32_t size);
        int rc = f32_ttf_init(hepu_ui_font32_data, hepu_ui_font32_data_len);
        extern void serial_puts(uint16_t port, const char *s);
        if (rc == 0) serial_puts(0x3F8, "[FONT32] TrueType loaded\n");
        else         serial_puts(0x3F8, "[FONT32] TTF load failed, bitmap fallback\n");
    }
    /* V7.15: 应用字体大小设置 */
    extern int settings_apply_font_size(void);
    settings_apply_font_size();
    /* V6.50: 多队列块层初始化和自测 */
    extern int blk_mq_init(uint32_t, uint32_t);
    blk_mq_init(4, 2);  /* 4个SW队列，2个HW队列 */
    extern void blk_mq_selftest(void);
    blk_mq_selftest();
    /* V6.50: 显存虚拟化初始化和自测 */
    extern int vram_virt_init(void);
    vram_virt_init();
    extern void vram_virt_selftest(void);
    vram_virt_selftest();
    /* V6.50: 任务管理器自测 */
    extern void task_manager_selftest(void);
    task_manager_selftest();
    extern void hal_device_init(void);
    hal_device_init();
    extern void hotplug_init(void);
    hotplug_init();
    extern void hal_irq_init(void);
    hal_irq_init();
    extern void hal_clock_init(uint32_t);
    hal_clock_init(1000);
    extern void hal_gpio_init(void);
    hal_gpio_init();
    extern void dma_init(void);
    dma_init();
    /* V6.50: DMA自测 */
    extern void dma_selftest(void);
    dma_selftest();
    extern void power_init(void);
    power_init();
    extern void pm_init(void);
    pm_init();
    syscall_dbg_check("after-drv");
    syscall_init();
    syscall_dbg_check("after-syscall-init");
    vga_putc('\n');
    serial_puts(0x3F8, "[M1] after newline\n");
}

/* 内存管理初始化——从 hepu_kernel_main 提取 */
void hepu_mem_init(uint32_t mem_kb)
{
    vga_puts("=== memory subsystem ===\n");
    if (mem_kb > 0) {
        mm_init(mem_kb, 0x00200000);
    }
    /* 关键顺序：内核映像/BSS 必须在任何可能分配物理页的调用之前占位。
     * 原顺序是 mm_init → syscall_dbg_check → 保留内核区，中间这段窗口里
     * pmm 会把内核 BSS 当空闲页发出去；一旦这页被当成页表页写入，
     * BSS 里的全局变量（实测 kheap 的 heap_total/heap_end）会被页表项覆盖。 */
    extern char __bss_end[];
    (void)__bss_end;
    {
        extern uint8_t __kernel_end[];
        uint32_t kern_reserve_end = ((uint32_t)__kernel_end + 0xFFF) & ~0xFFF;
        mm_add_region(0x00000000, kern_reserve_end, MEM_REGION_KERNEL);
        vga_printf("[MM] reserved kernel+bss+stack region: 0x0 - 0x%x (%d MB)\n",
                   kern_reserve_end, kern_reserve_end / (1024 * 1024));
    }
    syscall_dbg_check("after-mm-init");
    extern uint8_t __kernel_end[];
    uint32_t heap_base = ((uint32_t)__kernel_end + 0xFFF) & ~0xFFF;
    /* V6.60: 动态内核堆大小, 避免小内存机器上堆覆盖所有可用内存
     * V6.76: 扩展分级支持更大内存: <128M=8M, <256M=16M, <512M=32M, <1G=64M, >=1G=128M */
    uint32_t heap_size = 128 * 1024 * 1024;
    /* P1-4: 256MB 档从 16MB 提到 32MB。hpdesk 的离屏层(顶栏 691KB、侧栏等)
     * 加上阴影缓存(单个最大 3MB, 3 个面板)在 16MB 下会 OOM, 表现是
     * [LY] no surface —— 顶栏没有半透明、面板也没有阴影。 */
    if (mem_kb < 128 * 1024) heap_size = 8 * 1024 * 1024;
    /* N-1: 2560x1600 双缓冲 16MB + 壁纸缓存 16MB = 32MB, 正好吃满 32MB 堆,
     * 后续分配全失败(画面撕裂/壁纸全黑). 256MB/512MB 两档提到 48MB.
     * <128MB 档保持 8MB —— 那个档机器本身就装不下 2560, 提了也没意义还挤内存. */
    else if (mem_kb < 256 * 1024) heap_size = 48 * 1024 * 1024;
    else if (mem_kb < 512 * 1024) heap_size = 48 * 1024 * 1024;
    else if (mem_kb < 1024 * 1024) heap_size = 64 * 1024 * 1024;
    mm_add_region(heap_base, heap_size, MEM_REGION_RESERVED);
    /* V6.60: 调试输出内存参数 */
    {
        extern void serial_puts(uint16_t, const char *);
        extern void serial_puthex(uint16_t, uint32_t);
        serial_puts(0x3F8, "[MEM-DBG] mem_kb=");
        serial_puthex(0x3F8, mem_kb);
        serial_puts(0x3F8, " kern_end=0x");
        serial_puthex(0x3F8, (uint32_t)__kernel_end);
        serial_puts(0x3F8, " heap_base=0x");
        serial_puthex(0x3F8, heap_base);
        serial_puts(0x3F8, " heap_size=");
        serial_puthex(0x3F8, heap_size);
        serial_puts(0x3F8, " heap_end=0x");
        serial_puthex(0x3F8, heap_base + heap_size);
        serial_puts(0x3F8, "\n");
    }
    /* V6.50: 初始化伙伴算法（在所有内存保留区域添加之后） */
    {
        uint32_t total_pages = (mem_kb * 1024) / 4096;
        extern void buddy_init(uint32_t);
        buddy_init(total_pages);
        vga_puts("[MM] buddy allocator initialized\n");
        extern void buddy_selftest(void);
        buddy_selftest();
    }
    paging_init(mem_kb);
    syscall_dbg_check("after-paging");
    paging_enable();
    /* D-7: bochs dispi 的真彩色 LFB 在 0xFD000000, 远超 256MB 直映区。
     * 分页一开, 之前能直接写的物理地址就变成#PF —— 必须补映射。 */
    {
        extern uint32_t bochs_dispi_fb_phys(void);
        extern uint32_t bochs_dispi_width(void);
        extern uint32_t bochs_dispi_height(void);
        extern page_directory_t *paging_get_kernel_dir(void);
        extern int paging_map(page_directory_t *, uint32_t, uint32_t, uint32_t);
        /* P3-13 根因: 这里原来只用 bochs_dispi_fb_phys()，但那个 static
         * 变量（.bss 里的 bd_fb_phys）会在 dispi init 成功之后、走到这里之前
         * 被清成 0 —— 函数内部实测是 0xFD000000，到这一行读到 0x00000000。
         * 结果是 if(fb && ...) 恒为假，8.29MB 的 LFB 从来没被映射过，
         * 分页开启后所有直写 0xFD000000 的操作都打在未映射地址上。
         *
         * 修法: 用实际绘制基址 gfx_fb_addr 兜底 —— 它在 dispi init 成功时
         * 已被设成同一个物理基址，且是绘制路径真正使用的那一个；两个来源
         * 任一可用即可映射，不再单点依赖那个会被清零的 static。 */
        extern uint8_t *gfx_fb_addr;
        extern uint32_t bochs_dispi_bar0(void);
        uint32_t fb = bochs_dispi_fb_phys();
        if (!fb) fb = bochs_dispi_bar0();          /* 现读 BAR0，避开被清零的 static */
        if (!fb && (uint32_t)(uintptr_t)gfx_fb_addr >= 0x10000000u)
            fb = (uint32_t)(uintptr_t)gfx_fb_addr;
        if (!fb) {
            /* BAR0 仍拿不到时，PCI 0:2.0 的标准 LFB 缺省位 0xFD000000 兜底 */
            extern uint32_t bochs_dispi_width(void);
            extern uint32_t bochs_dispi_height(void);
            if (bochs_dispi_width() > 0) fb = 0xFD000000u;
        }
        if (fb != (uint32_t)(uintptr_t)gfx_fb_addr && fb >= 0x10000000u)
            gfx_fb_addr = (uint8_t *)fb;           /* 把绘制基址也校正到真 LFB */
        serial_puts(0x3F8, "[GFX] LFB phys=0x");
        { extern void serial_puthex(uint16_t, uint32_t); serial_puthex(0x3F8, fb); }
        serial_puts(0x3F8, "\n");
        if (fb && fb >= 0x10000000u) {
            uint32_t bytes = bochs_dispi_width() * bochs_dispi_height() * 4u;
            int ok = 1;
            for (uint32_t off = 0; off < bytes; off += 4096u) {
                if (paging_map(paging_get_kernel_dir(), fb + off, fb + off,
                               PAGE_PRESENT | PAGE_WRITE) != 0) { ok = 0; break; }
            }
            serial_puts(0x3F8, ok ? "[GFX] LFB mapped after paging_enable\n"
                                 : "[GFX] LFB map failed after paging_enable\n");
        }
    }
    /* M70-4: 自研引导链设的 VBE 模式（不一定是 bochs dispi），
     * 只要绘制基址在 256MB 以上就必须补映射，否则分页一开全是 #PF。 */
    {
        extern uint8_t *gfx_fb_addr;
        extern int gfx_width, gfx_height, gfx_pitch;
        extern page_directory_t *paging_get_kernel_dir(void);
        extern int paging_map(page_directory_t *, uint32_t, uint32_t, uint32_t);
        uint32_t fb2 = (uint32_t)(uintptr_t)gfx_fb_addr;
        if (fb2 >= 0x10000000u && gfx_width > 0 && gfx_height > 0 && gfx_pitch > 0) {
            uint32_t bytes2 = (uint32_t)gfx_pitch * (uint32_t)gfx_height;
            int ok2 = 1;
            for (uint32_t off = 0; off < bytes2; off += 4096u) {
                if (paging_map(paging_get_kernel_dir(), fb2 + off, fb2 + off,
                               PAGE_PRESENT | PAGE_WRITE) != 0) { ok2 = 0; break; }
            }
            serial_puts(0x3F8, ok2 ? "[GFX32] boot-mode LFB mapped\n"
                                   : "[GFX32] boot-mode LFB map failed\n");
        }
    }

    /* V6.80: 映射GOP帧缓冲区（可能在256MB以上，如0x80000000） */
    {
        #include "multiboot.h"
        mb_framebuffer_t fb;
        if (multiboot_get_framebuffer(&fb) == 0 && fb.addr >= 0x10000000) {
            page_directory_t *kdir = paging_get_kernel_dir();
            uint32_t fb_size = fb.pitch * fb.height;
            uint32_t fb_end = fb.addr + fb_size;
            for (uint32_t p = fb.addr; p < fb_end; p += 4096) {
                paging_map(kdir, p, p, 0x7); /* PRESENT|WRITE|USER */
            }
            vga_printf("[INIT] GOP framebuffer mapped: 0x%x size=%dKB\n",
                       fb.addr, fb_size / 1024);
        }
    }
    kheap_init(heap_base, heap_size);
    /* V6.81: PAE切换测试（独立分支，默认不自动切换）
     * 已验证：pae_safe_switch可成功切换到PAE模式
     * PAE模式下页错误处理已修复（详细诊断+全地址按需分配）
     * 可通过Shell命令"pae_switch"手动触发
     */
    //
    /*
    {
        extern void serial_puts(uint16_t, const char *);
        serial_puts(0x3F8, "[PAE-INIT] starting PAE switch test...\n");
        vga_puts("[PAE-INIT] PAE switch test...\n");

        extern int pae_safe_switch(void);
        int ret = pae_safe_switch();
        if (ret == 0) {
            serial_puts(0x3F8, "[PAE-INIT] PAE switch SUCCESS!\n");
            vga_puts("[PAE-INIT] PAE mode enabled!\n");
            // 切换后验证内存访问
            volatile uint32_t *test = (volatile uint32_t *)0x3000;
            *test = 0xCAFEBABE;
            if (*test == 0xCAFEBABE) {
                serial_puts(0x3F8, "[PAE-INIT] memory access OK\n");
            }
        } else {
            serial_puts(0x3F8, "[PAE-INIT] PAE switch FAILED, using legacy paging\n");
            vga_printf("[PAE-INIT] PAE switch failed (code=%d), legacy paging\n", ret);
        }
    }
    */
    /* V6.50: VMA自测（需要kheap_init之后） */
    extern void vma_selftest(void);
    vma_selftest();
    /* V6.50: zram内存压缩初始化和自测（需要kheap_init之后）
     * V6.76: 从64页扩展到256页(1MB压缩存储, 可解压约2-4MB数据) */
    extern void zram_init(uint32_t);
    zram_init(256);
    extern void zram_selftest(void);
    zram_selftest();
    /* V7.98: PCI总线扫描 + 网卡驱动初始化（需要kheap_init之后） */
    extern int pci_scan_all(void);
    pci_scan_all();
    extern int rtl8139_init(void);
    rtl8139_init();
    /* V8.03: e1000网卡驱动初始化 */
    extern int e1000_init(void);
    e1000_init();
    /* V7.98: IP协议层初始化 */
    extern void ip_init(void);
    ip_init();
    /* V7.99: UDP协议层初始化 */
    extern void udp_init(void);
    udp_init();
    syscall_dbg_check("after-mm");
    extern void slab_init(void);
    slab_init();
    extern void reclaim_init(void);
    reclaim_init();
    extern void swap_init(void);
    swap_init();
    extern void hugetlb_init(void);
    hugetlb_init();
    /* V6.50: 大页自测 */
    extern void hugetlb_selftest(void);
    hugetlb_selftest();
    /* V6.77: PAE 仅在探测阶段；完整页表结构由 shell 手动触发，不进入生产启动路径 */
    extern void pae_detect(void);
    pae_detect();
    /* PAE 未启用时不在启动路径构造 PDPT/PD/PT：实验性页表写操作曾把
     * kheap 统计所在的 BSS 页写成 0 / 0x0024C007。需要时由 shell 手动触发。 */
    extern void mempool_init(void);
    mempool_init();
    extern void acpi_init(void);
    acpi_init();
}

/* 系统调用测试+硬件中断初始化——从 hepu_kernel_main 提取 */
void hepu_irq_init(void)
{
    vga_puts("=== syscall test ===\n");
    serial_puts(0x3F8, "[M2] after banner\n");
    vga_set_color(VGA_COLOR_GREEN, VGA_COLOR_BLACK);
    serial_puts(0x3F8, "[M3] after setcolor\n");
    serial_puts(0x3F8, "[M4] before handler\n");
    uint32_t ver = syscall_handler(SYS_HEPU_INFO, 0, 0, 0, 0);
    vga_printf("[SYSCALL] SYS_HEPU_INFO -> %s\n", (char *)ver);
    uint32_t fp_ok = syscall_handler(SYS_HEPU_FP_VERIFY, 0, 0, 0, 0);
    vga_printf("[SYSCALL] SYS_HEPU_FP_VERIFY -> %s\n",
               fp_ok == 0 ? " fingerprint has 效 " : " fingerprint invalid ");
    uint32_t alloc = syscall_handler(SYS_MALLOC, 128, 0, 0, 0);
    vga_printf("[SYSCALL] SYS_MALLOC(128) -> 0x%x\n", alloc);
    syscall_handler(SYS_FREE, alloc, 0, 0, 0);
    vga_puts("[SYSCALL] SYS_FREE -> ok");
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_putc('\n');
    vga_putc('\n');
    vga_puts("=== HW IRQ subsystem ===\n");
    pic_init();
    /* V6.89: APIC初始化（真机中断控制器，失败则回退PIC） */
    extern int apic_init(void);
    apic_init();
    irq_init();
    pit_init();
    keyboard_init();
    tss_init();
}

/* 版权指纹校验——从 hepu_kernel_main 提取 */
void hepu_fingerprint_check(void)
{
    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts("[HEPU] kernel fingerprint verify ...\n");
    fingerprint_result_t fp_result = fingerprint_verify(&hepu_fingerprint);
    if (fp_result.valid) {
        vga_set_color(VGA_COLOR_GREEN, VGA_COLOR_BLACK);
        vga_printf("[HEPU] fingerprint ok: %s\n", hepu_fingerprint.name);
        vga_printf("[HEPU] License: %s\n", hepu_fingerprint.license);
    } else {
        vga_set_color(VGA_COLOR_RED, VGA_COLOR_BLACK);
        vga_puts("[HEPU] warn: kernel fingerprint tampered !\n");
    }
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_putc('\n');
}

