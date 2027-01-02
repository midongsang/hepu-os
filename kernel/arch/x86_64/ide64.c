/* ============================================================================
 * 赫普OS - 64位IDE驱动（简化版）
 * V0.10.6: 初始实现（PIO模式读写）
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "spinlock.h"

/* --------------------------------------------------------------------------
 * SMP 存储总线锁：ATA PIO 是「写端口 -> 等 BSY/DRQ -> 读数据」的全局状态机，
 * 两个核同时发命令会互相偷数据/偷状态。ext2 有 g_fs_lock，块缓存有
 * g_cache_lock，但两者是两把不同的锁：ext2 直读 ide64 与缓存层写盘仍可
 * 并发。所有路径最终都经过 ide64_read/write_sector(s)，在这里串行化。
 * 内部 _locked 版本不再加锁，公共入口只加一次。
 * -------------------------------------------------------------------------- */
static spinlock_t g_ide_bus_lock;

/* IDE端口 */
#define IDE_PRIMARY_DATA    0x1F0
#define IDE_PRIMARY_ERROR   0x1F1
#define IDE_PRIMARY_SECTOR  0x1F2
#define IDE_PRIMARY_LBA0    0x1F3
#define IDE_PRIMARY_LBA1    0x1F4
#define IDE_PRIMARY_LBA2    0x1F5
#define IDE_PRIMARY_DRIVE   0x1F6
#define IDE_PRIMARY_STATUS  0x1F7
#define IDE_PRIMARY_COMMAND 0x1F7
#define IDE_PRIMARY_CONTROL 0x3F6

/* IDE状态位 */
#define IDE_STATUS_BSY      0x80
#define IDE_STATUS_DRDY     0x40
#define IDE_STATUS_DF       0x20
#define IDE_STATUS_DRQ      0x08
#define IDE_STATUS_ERR      0x01

/* IDE命令 */
#define IDE_CMD_READ        0x20
#define IDE_CMD_WRITE       0x30
#define IDE_CMD_IDENTIFY    0xEC

/* 磁盘选择：0=master, 1=slave */
static int ide64_drive = 0;

/* 设置当前磁盘 */
void ide64_set_drive(int drive)
{
    ide64_drive = drive;
}

/* 获取当前磁盘 */
int ide64_get_drive(void)
{
    return ide64_drive;
}

/* 外部函数 */
extern void vga_puts(const char *str);
extern void vga_put_hex(uint64_t val);
extern void *memcpy(void *dst, const void *src, size_t n);

/* 端口读写 */
static inline uint8_t inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

static inline void outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t val;
    __asm__ volatile("inw %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

static inline void outw(uint16_t port, uint16_t val)
{
    __asm__ volatile("outw %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

static inline uint32_t inl(uint16_t port)
{
    uint32_t val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port) : "memory");
    return val;
}

static inline void outl(uint16_t port, uint32_t val)
{
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

/* PCI 配置空间访问（pci64.c 导出）；IDE BM-DMA 初始化在驱动 init 内完成，
 * 不依赖 pci64_init 的调用顺序。 */
extern uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
extern uint8_t  pci_config_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
extern void     pci_config_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val);
extern uint64_t vmm64_virt_to_phys(uint64_t pml4_addr, uint64_t virt);

/* BUG-13 修复（v0.59.1）：ATA PIO 等待逻辑整体重写。
 *
 * 原实现的三个硬伤：
 *   ① 写完 DRIVE/HEAD 寄存器后立刻读 STATUS —— ATA 规范要求先等 400 ns
 *      （读 4 次 status 即可），否则可能读到切换前那个驱动留下的旧值，
 *      "BSY 一直是 1" 就是这么来的：读到的根本不是新选中驱动器的状态。
 *   ② 等 DRQ 的循环里写着 `if (!(status & BSY)) return -1;` —— BSY 清零
 *      但 DRQ 尚未置位是**合法过渡态**（PIO 读：BSY=1 → BSY=0,DRQ=1），
 *      这里直接判失败，于是偶发"读不出来"。
 *   ③ 只查 ERR(0x01)，不查 DF(0x20) 设备故障位；超时也没有区分。
 *
 * 现在拆成两个语义清晰的等待器，并统一处理错误位。
 */
static void ide_delay_400ns(void)
{
    /* ATA 规范：读 4 次 alternate/fixed status 即可满足 400 ns 建立时间 */
    for (int i = 0; i < 4; i++) {
        (void)inb(IDE_PRIMARY_STATUS);
    }
}

/* 状态位语义：返回 0=就绪, -1=超时, -2=ERR/DF（设备报错） */
static int ide_status_error(uint8_t status)
{
    return (status & (IDE_STATUS_ERR | IDE_STATUS_DF)) ? -2 : 0;
}

/* 等 BSY 清零（不要求 DRDY，有些老盘 DRDY 是滞后置位的） */
static int ide_wait_not_busy(void)
{
    for (int i = 0; i < 200000; i++) {
        uint8_t status = inb(IDE_PRIMARY_STATUS);
        if (ide_status_error(status) != 0) return -2;
        if (!(status & IDE_STATUS_BSY)) return 0;
        __asm__ volatile("pause" ::: "memory");
    }
    return -1;
}

/* 等 BSY=0 且 DRQ=0：发新命令前必须真的空闲。
 * 只等 BSY 不够——上一条命令如果残留 DRQ=1，新命令的第一次 DRQ 等待
 * 会立刻“成功”，第一个扇区就写进上一条命令的数据窗口，表现为整页
 * 首扇区丢失/串到别的扇区（SWAP-01 的 q0/q1 垃圾、q511 正确）。 */
static int ide_wait_idle(void)
{
    for (int i = 0; i < 200000; i++) {
        uint8_t status = inb(IDE_PRIMARY_STATUS);
        /* OPEN-M2-08-02: ERR/DF 是上一条命令的锁存状态，不能让它挡住
         * 下一条命令。ATA 规定写 Command 寄存器即开始新命令并刷新错误位；
         * 旧实现一看到 ERR 就返回 -2，且从未发新命令，于是一次瞬态错误
         * 会把后续所有块读永久卡死（x201/x203/x206 的 ret=-1 连锁）。
         * 这里只等 BSY=0 且 DRQ=0；真正的命令级错误由 DRQ/完成阶段判定，
         * 失败后 public 入口会做一次软复位再重试。 */
        if (!(status & IDE_STATUS_BSY) && !(status & IDE_STATUS_DRQ)) return 0;
        __asm__ volatile("pause" ::: "memory");
    }
    return -1;
}

/* 等 BSY=0 且 DRQ=1（PIO 数据阶段的正确判据） */
static int ide_wait_drq(void)
{
    for (int i = 0; i < 200000; i++) {
        uint8_t status = inb(IDE_PRIMARY_STATUS);
        if (ide_status_error(status) != 0) return -2;
        if (!(status & IDE_STATUS_BSY)) {
            if (status & IDE_STATUS_DRQ) return 0;
            /* BSY=0 且 DRQ=0：过渡态，继续等；真失败靠上面的超时兜住 */
        }
        __asm__ volatile("pause" ::: "memory");
    }
    return -1;
}

/* 等待IDE就绪（初始化/命令间用） */
static int ide_wait_ready(void)
{
    ide_delay_400ns();
    return ide_wait_not_busy();
}

/* PIO 写完成：BSY=0 且 DRQ=0。只等 BSY 会在最后一个扇区仍占着 DRQ 时
 * 就去发 FLUSH CACHE，命令被设备忽略，最后扇区可能还留在写缓存里，
 * 紧接着读回就会偶发看到旧数据（表现为一页最后一扇区为 0）。 */
static int ide_wait_data_complete(void)
{
    for (int i = 0; i < 200000; i++) {
        uint8_t status = inb(IDE_PRIMARY_STATUS);
        if (ide_status_error(status) != 0) return -2;
        if (!(status & IDE_STATUS_BSY) && !(status & IDE_STATUS_DRQ)) return 0;
        __asm__ volatile("pause" ::: "memory");
    }
    return -1;
}

static void ide64_bm_probe(void);

/* 初始化IDE */
void ide64_init(void)
{
    vga_puts("[IDE64] Initializing IDE controller...\n");

    /* 选择主驱动器 */
    outb(IDE_PRIMARY_DRIVE, 0xA0);  /* LBA模式, 主驱动器 */

    /* 等待就绪 */
    if (ide_wait_ready() != 0) {
        vga_puts("[IDE64] WARNING: Drive not ready\n");
    } else {
        vga_puts("[IDE64] Drive ready\n");
    }

    ide64_bm_probe();
    vga_puts("[IDE64] IDE controller initialized\n");
}

/* OPEN-M2-08-02 取证：PIO 读失败时把步骤/状态/错误寄存器打到串口，
 * 便于区分“进入命令前已脏”“等 DRQ 超时”“数据完成超时”。 */
static void ide64_diag_read_fail(uint32_t lba, int step, uint8_t status, uint8_t err)
{
    vga_puts("[IDE64] read fail lba="); vga_put_hex(lba);
    vga_puts(" step="); vga_put_hex((uint64_t)step);
    vga_puts(" st="); vga_put_hex(status);
    vga_puts(" err="); vga_put_hex(err);
    vga_puts("\n");
}

/* OPEN-M2-08-02: 软复位 ATA 总线，清掉锁存的 ERR/DF/残留 DRQ/BSY。
 * SRST 会复位主/从设备；复位后重新选盘。调用方必须已持有 g_ide_bus_lock。 */
static void ide64_soft_reset_locked(void)
{
    outb(IDE_PRIMARY_CONTROL, 0x04);   /* SRST=1 */
    for (volatile int d = 0; d < 5000; d++) { }
    outb(IDE_PRIMARY_CONTROL, 0x00);   /* SRST=0 */
    for (int i = 0; i < 1000000; i++) {
        uint8_t st = inb(IDE_PRIMARY_STATUS);
        if (!(st & IDE_STATUS_BSY)) break;
        __asm__ volatile("pause" ::: "memory");
    }
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0));
    ide_delay_400ns();
}

static inline void ide_pio_insw(uint16_t port, void *buf, uint32_t words);
static inline void ide_pio_outsw(uint16_t port, const void *buf, uint32_t words);

/* 读取一个扇区（512字节） */
static int ide64_read_sector_locked(uint32_t lba, uint8_t *buffer)
{
    /* 先选择磁盘（bit4=0 master / 1 slave，高 4 位放 LBA27-24） */
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();               /* 切换驱动器必须等 400ns */

    /* 等待所选磁盘真正空闲（BSY=0 且 DRQ=0），避免把数据写进上一条命令 */
    if (ide_wait_idle() != 0) {
        uint8_t st = inb(IDE_PRIMARY_STATUS);
        uint8_t er = inb(IDE_PRIMARY_ERROR);
        ide64_diag_read_fail(lba, 1, st, er);
        return -1;
    }

    /* 发送LBA地址 */
    outb(IDE_PRIMARY_SECTOR, 1);  /* 读取1个扇区 */
    outb(IDE_PRIMARY_LBA0, (uint8_t)(lba & 0xFF));
    outb(IDE_PRIMARY_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(IDE_PRIMARY_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    /* 再次选择磁盘（有些控制器需要），带 LBA27-24 */
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();

    /* 发送读命令 */
    outb(IDE_PRIMARY_COMMAND, IDE_CMD_READ);
    ide_delay_400ns();

    /* 等 BSY=0 且 DRQ=1（合法的过渡态不再被误判为失败） */
    if (ide_wait_drq() != 0) {
        uint8_t st = inb(IDE_PRIMARY_STATUS);
        uint8_t er = inb(IDE_PRIMARY_ERROR);
        ide64_diag_read_fail(lba, 2, st, er);
        return -1;
    }

    /* 读取数据（256个16位字 = 512字节）：rep insw 批量搬运 */
    ide_pio_insw(IDE_PRIMARY_DATA, buffer, 256);

    if (ide_wait_data_complete() != 0) {
        uint8_t st = inb(IDE_PRIMARY_STATUS);
        uint8_t er = inb(IDE_PRIMARY_ERROR);
        ide64_diag_read_fail(lba, 3, st, er);
        return -1;
    }
    return 0;
}

/* 写入一个扇区 */
static int ide64_write_sector_noflush(uint32_t lba, const uint8_t *buffer)
{
    /* 先选择磁盘 */
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();

    /* 等待所选磁盘真正空闲（BSY=0 且 DRQ=0），避免把数据写进上一条命令 */
    if (ide_wait_idle() != 0) {
        return -1;
    }

    /* 发送LBA地址 */
    outb(IDE_PRIMARY_SECTOR, 1);  /* 写入1个扇区 */
    outb(IDE_PRIMARY_LBA0, (uint8_t)(lba & 0xFF));
    outb(IDE_PRIMARY_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(IDE_PRIMARY_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();

    /* 发送写命令 */
    outb(IDE_PRIMARY_COMMAND, IDE_CMD_WRITE);
    ide_delay_400ns();

    /* 等 BSY=0 且 DRQ=1 */
    if (ide_wait_drq() != 0) return -1;

    /* 写入数据：rep outsw 批量搬运 */
    ide_pio_outsw(IDE_PRIMARY_DATA, buffer, 256);

    if (ide_wait_data_complete() != 0) return -1;
    return 0;
}

/* 单个扇区写：兼容旧调用方，写完立即刷新缓存。 */
static int ide64_write_sector_locked(uint32_t lba, const uint8_t *buffer)
{
    if (ide64_write_sector_noflush(lba, buffer) != 0) return -1;
    outb(IDE_PRIMARY_COMMAND, 0xE7);  /* FLUSH CACHE */
    if (ide_wait_not_busy() != 0) return -1;
    return 0;
}

/* PIO 批量搬运：逐字 outw/inw 在 TCG 下每次端口访问都要退出到 QEMU，
 * 128MiB 安装克隆会退化到十几分钟。rep insw/outsw 用一条指令搬完一个
 * 扇区的 256 个 word，端口语义不变，安装器长拷贝不再被 PIO 拖死。 */
static inline void ide_pio_insw(uint16_t port, void *buf, uint32_t words)
{
    __asm__ volatile("rep insw" : "+D"(buf), "+c"(words) : "d"(port) : "memory");
}
static inline void ide_pio_outsw(uint16_t port, const void *buf, uint32_t words)
{
    __asm__ volatile("rep outsw" : "+S"(buf), "+c"(words) : "d"(port) : "memory");
}

/* --------------------------------------------------------------------------
 * PCI Bus-Master IDE DMA（2027-01-01 性能）
 *
 * 4KB ext2 块 = 8 扇区。此前所有 <=8 扇区读写都被拆成单扇区 PIO 命令：
 * 每块 8 次命令/DRQ 往返 + 2048 次 rep insw/outsw 端口退出，TCG 下块读写
 * 成为文件创建/启动的主要瓶颈。这里对多扇区块启用 BMDMA：PRDT 逐页映射
 * 调用方缓冲区（内核栈/kmalloc 物理页可能不连续，不假设连续），一次
 * ATA READ/WRITE DMA 命令完成整块传输，不再逐扇区走端口。
 *
 * 安全边界：
 *   - 仅识别到 PIIX3/PIIX4 兼容的 Intel IDE 控制器且 BAR4 为 I/O、总线
 *     主控可置位时启用；否则保持原 PIO 路径。
 *   - 缓冲区任意一页虚拟→物理翻译失败/物理地址 >=4GB/长度奇数时回退 PIO。
 *   - 任何一次 DMA 命令失败：清开始位/状态、置 g_bm_ok=0，公共入口软复位
 *     后用 PIO 重试；不会在未知状态下继续 DMA。
 *   - 写完仍沿用现有多扇区写语义（由公共写路径/每 256 块 FLUSH 控制），
 *     元数据块的写后读校验仍由 ext2_algo 保留。
 * -------------------------------------------------------------------------- */
#define IDE_CMD_READ_DMA    0xC8
#define IDE_CMD_WRITE_DMA   0xCA
#define IDE_BM_PRDT_MAX     64

typedef struct __attribute__((packed)) {
    uint32_t addr;
    uint16_t count;
    uint16_t flags;
} ide_bm_prd_t;

static ide_bm_prd_t g_bm_prdt[IDE_BM_PRDT_MAX] __attribute__((aligned(16)));
static uint16_t g_bm_base = 0;     /* BMIDE I/O 基址（主通道在 +0..+7） */
static int g_bm_ok = 0;            /* 1=检测成功且尚未失败 */
static int g_bm_probed = 0;
static uint32_t g_bm_flush_blocks = 0;

static inline uint8_t ide_bm_inb(uint16_t off)  { return inb((uint16_t)(g_bm_base + off)); }
static inline void    ide_bm_outb(uint16_t off, uint8_t v) { outb((uint16_t)(g_bm_base + off), v); }
static inline void    ide_bm_outl(uint16_t off, uint32_t v) { outl((uint16_t)(g_bm_base + off), v); }

/* 物理地址翻译：失败返回 0（调用方回退 PIO），不做“等于虚拟地址”的猜测。 */
static uint64_t ide64_virt_to_phys(const void *p)
{
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    return vmm64_virt_to_phys(cr3, (uint64_t)(uintptr_t)p);
}

static void ide64_bm_probe(void)
{
    if (g_bm_probed) return;
    g_bm_probed = 1;
    g_bm_ok = 0;
    g_bm_base = 0;

    /* 扫描 bus0 上 ATA IDE（class 0x01 / subclass 0x01）控制器。QEMU pc 默认
     * 为 00:01.1 PIIX3 IDE（8086:7010）；只接受 Intel PIIX3/PIIX4 兼容 ID，
     * 其他控制器宁可走 PIO 也不冒险用错误寄存器布局。 */
    for (uint8_t dev = 0; dev < 32; dev++) {
        for (uint8_t fn = 0; fn < 2; fn++) {
            uint32_t id = pci_config_read32(0, dev, fn, 0x00);
            uint16_t vendor = (uint16_t)(id & 0xFFFF);
            uint16_t device = (uint16_t)(id >> 16);
            if (vendor != 0x8086) continue;
            if (device != 0x7010 && device != 0x7111) continue;
            uint32_t classrev = pci_config_read32(0, dev, fn, 0x08);
            uint8_t base_class = (uint8_t)(classrev >> 24);
            uint8_t sub_class  = (uint8_t)(classrev >> 16);
            if (base_class != 0x01 || sub_class != 0x01) continue;

            uint32_t bar4 = pci_config_read32(0, dev, fn, 0x20);
            if (!(bar4 & 1u)) continue;
            uint16_t base = (uint16_t)(bar4 & ~3u);
            if (base == 0) continue;

            /* 置 PCI Command 的 I/O Space + Bus Master Enable 位。 */
            uint32_t cmdstat = pci_config_read32(0, dev, fn, 0x04);
            /* 只改低 16 位 Command（I/O + Bus Master），不要回写高 16 位
             * Status 的粘滞错误位。 */
            pci_config_write32(0, dev, fn, 0x04, (cmdstat & 0xFFFFu) | 0x05u);

            g_bm_base = base;
            /* 读一次状态寄存器确认端口可访问；写 0x06 清中断/错误位。 */
            (void)ide_bm_inb(2);
            ide_bm_outb(2, 0x06);
            ide_bm_outb(0, 0x00);
            g_bm_ok = 1;
            vga_puts("[IDE64] bus-master DMA enabled base=");
            vga_put_hex((uint64_t)g_bm_base);
            vga_puts("\n");
            return;
        }
    }
    vga_puts("[IDE64] bus-master DMA unavailable, using PIO\n");
}

/* 用调用方缓冲区构造 PRDT；成功返回总传输字节数（>0），失败返回 0。 */
static uint32_t ide64_bm_build_prdt(const void *buffer, uint32_t bytes)
{
    if (!buffer || bytes == 0 || (bytes & 1u)) return 0;
    if ((uintptr_t)buffer & 1u) return 0;

    uintptr_t va = (uintptr_t)buffer;
    uint32_t left = bytes;
    uint32_t n = 0;
    while (left > 0) {
        if (n >= IDE_BM_PRDT_MAX) return 0;
        uint32_t page_off = (uint32_t)(va & 0xFFFu);
        uint32_t chunk = 4096u - page_off;
        if (chunk > left) chunk = left;
        if (chunk == 0 || (chunk & 1u)) return 0;
        uint64_t pa = ide64_virt_to_phys((const void *)va);
        if (pa == 0 || pa >= 0x100000000ULL) return 0;
        if ((uint32_t)pa & 1u) return 0;
        /* ATA PRD 单条不得跨 64KB 物理边界；按页切分（4KB）天然满足。 */
        g_bm_prdt[n].addr = (uint32_t)pa;
        g_bm_prdt[n].count = (uint16_t)chunk;
        g_bm_prdt[n].flags = (left == chunk) ? 0x8000u : 0u;
        n++;
        va += chunk;
        left -= chunk;
    }
    /* 写 PRDT 后加编译器屏障，确保在 outl 启动 DMA 前内存已落地。 */
    __asm__ volatile("" ::: "memory");
    return bytes;
}

/* 尝试 DMA 传输；返回 0=成功，-2=不适用（调用方走 PIO），-1=DMA 已尝试但失败。 */
static int ide64_bm_transfer_locked(uint32_t lba, uint8_t count,
                                    void *buffer, int to_disk)
{
    if (!g_bm_ok || count < 2) return -2;
    /* 现有 LBA28 寄存器路径上限；越过则回退 PIO 原有处理（同样 LBA28）。 */
    if (count == 0 || lba >= 0x10000000u || (uint64_t)lba + count > 0x10000000u)
        return -2;
    uint32_t bytes = (uint32_t)count * 512u;
    if (!ide64_bm_build_prdt(buffer, bytes)) return -2;
    uint64_t prdt_pa = ide64_virt_to_phys(g_bm_prdt);
    if (prdt_pa == 0 || prdt_pa >= 0x100000000ULL || (prdt_pa & 3u)) return -2;

    /* 与多扇区 PIO 相同的发命令前状态检查：先排干净残留 DRQ/BSY。 */
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    if (ide_wait_idle() != 0) return -2;

    outb(IDE_PRIMARY_SECTOR, count);
    outb(IDE_PRIMARY_LBA0, (uint8_t)(lba & 0xFF));
    outb(IDE_PRIMARY_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(IDE_PRIMARY_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    if (ide_wait_idle() != 0) return -2;

    /* BMIDE 命令：bit3=1 表示设备写系统内存（磁盘读），0=内存读（磁盘写）。 */
    uint8_t dir_bit = to_disk ? 0x00 : 0x08;
    ide_bm_outb(0, (uint8_t)dir_bit);          /* 先设方向，清除之前的启动位 */
    ide_bm_outb(2, 0x06);                      /* 写 1 清中断/错误状态 */
    ide_bm_outl(4, (uint32_t)prdt_pa);         /* PRDT 物理地址 */

    outb(IDE_PRIMARY_COMMAND, to_disk ? IDE_CMD_WRITE_DMA : IDE_CMD_READ_DMA);
    ide_delay_400ns();
    ide_bm_outb(0, (uint8_t)(dir_bit | 0x01)); /* Start */

    int done = 0;
    for (int i = 0; i < 2000000; i++) {
        uint8_t st = ide_bm_inb(2);
        if (!(st & 0x01)) { done = 1; break; }
        __asm__ volatile("pause" ::: "memory");
    }

    uint8_t bmst = ide_bm_inb(2);
    /* 清 Start，写 1 清中断/错误位；无论成败都让控制器回到停止态。 */
    ide_bm_outb(0, (uint8_t)dir_bit);
    ide_bm_outb(2, 0x06);

    if (!done || (bmst & 0x02)) {
        g_bm_ok = 0;
        return -1;
    }
    if (ide_wait_data_complete() != 0) {
        g_bm_ok = 0;
        return -1;
    }
    /* 写方向沿用 PIO 4KB 块的每 256 块一次 FLUSH 策略；显式
     * ide64_flush_cache()/ext2 sync 仍可随时强制刷。 */
    if (to_disk) {
        if (++g_bm_flush_blocks >= 256) {
            g_bm_flush_blocks = 0;
            outb(IDE_PRIMARY_COMMAND, 0xE7);
            if (ide_wait_not_busy() != 0) return -1;
        }
    }
    return 0;
}

/* 读取多个扇区
 * BUG-13 附带优化：PIO 支持一条命令读多个扇区（SECTOR COUNT = 0x1F2）。
 * 原来逐扇区发 READ 命令，ext2 读一个文件要发几十上百条命令，每次还要
 * 等一轮 BSY/DRQ；改成一条命令连续读，命令数降为 1，加载明显变快。
 * 上限 255 扇区（寄存器 8 位，0 表示 256，这里不碰那个边界）。 */
static int ide64_read_sectors_locked(uint32_t lba, uint8_t count, uint8_t *buffer)
{
    if (count == 0) return 0;
    if (count == 1) return ide64_read_sector_locked(lba, buffer);
    {
        int dr = ide64_bm_transfer_locked(lba, count, buffer, 0);
        if (dr == 0) return 0;
        if (dr == -1) return -1;
    }
    /* SWAP-01 读侧对称修复：ext2 块现在是 4KB=8 扇区，多扇区 PIO 仍会
     * 偶发丢/串某个扇区。4KB 及以下全部拆成单扇区命令，用单扇区路径的
     * 完整 DRQ/完成等待兜住；安装器的大批量拷贝仍走多扇区快路径。 */
    if (count <= 8) {
        for (uint32_t s = 0; s < count; s++) {
            if (ide64_read_sector_locked(lba + s, buffer + (uint64_t)s * 512) != 0)
                return -1;
        }
        return 0;
    }

    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    if (ide_wait_idle() != 0) return -1;

    outb(IDE_PRIMARY_SECTOR, count);
    outb(IDE_PRIMARY_LBA0, (uint8_t)(lba & 0xFF));
    outb(IDE_PRIMARY_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(IDE_PRIMARY_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    /* SWAP-01: 第二次选盘后必须再确认 DRQ=0。若上一条命令残留 DRQ，
     * 下面第一个 ide_wait_drq() 会立刻成功，首扇区被写进上一条命令的
     * 数据窗口，表现为 4K 块首扇区丢失（q0 垃圾、q511 正确）。 */
    if (ide_wait_idle() != 0) return -1;

    outb(IDE_PRIMARY_COMMAND, IDE_CMD_READ);
    ide_delay_400ns();

    for (int s = 0; s < count; s++) {
        if (ide_wait_drq() != 0) return -1;
        ide_pio_insw(IDE_PRIMARY_DATA, buffer + (uint64_t)s * 512, 256);
    }
    return ide_wait_data_complete();
}

/* 写入多个扇区（同样一条命令写完，写后 FLUSH CACHE） */
static int ide64_write_sectors_locked(uint32_t lba, uint8_t count, const uint8_t *buffer)
{
    if (count == 0) return 0;
    {
        int dw = ide64_bm_transfer_locked(lba, count, (void *)buffer, 1);
        if (dw == 0) return 0;
        if (dw == -1) return -1;
    }
    /* SWAP-01: ext2 4KB 块(8 扇区)的多扇区 PIO 偶发丢/串扇区。
     * 4KB 及以下仍逐扇区写，但只在整块写完后做一次 FLUSH CACHE。
     * 旧实现每个 512B 扇区都 FLUSH，ext2 每个 4KB 块触发 8 次宿主
     * fsync，实测把写入拖到约 20KB/s（steamcmd 解压 40MB 要半小时）。
     * 逐扇区命令+DRQ/完成等待保留，稳定性不变，落盘次数降为 1/块。 */
    if (count <= 8) {
        for (uint32_t s = 0; s < count; s++) {
            if (ide64_write_sector_noflush(lba + s, buffer + (uint64_t)s * 512) != 0)
                return -1;
        }
        /* 1MB 批量落盘一次：每块都 FLUSH 仍是宿主 fsync 风暴（~50KB/s）。
         * QEMU raw 写回缓存下普通写本身直接进宿主页缓存，测试强杀 QEMU
         * 也不会丢数据；定期 FLUSH 只用来限制掉电丢页窗口。 */
        static uint32_t flush_blocks;
        if (++flush_blocks >= 256) {
            flush_blocks = 0;
            outb(IDE_PRIMARY_COMMAND, 0xE7);
            if (ide_wait_not_busy() != 0) return -1;
        }
        return 0;
    }

    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    if (ide_wait_idle() != 0) return -1;

    outb(IDE_PRIMARY_SECTOR, count);
    outb(IDE_PRIMARY_LBA0, (uint8_t)(lba & 0xFF));
    outb(IDE_PRIMARY_LBA1, (uint8_t)((lba >> 8) & 0xFF));
    outb(IDE_PRIMARY_LBA2, (uint8_t)((lba >> 16) & 0xFF));
    outb(IDE_PRIMARY_DRIVE, (ide64_drive ? 0xF0 : 0xE0) | ((lba >> 24) & 0x0F));
    ide_delay_400ns();
    /* 同读路径：发多扇区写命令前再排一次残留 DRQ，防止首扇区丢失。 */
    if (ide_wait_idle() != 0) return -1;

    outb(IDE_PRIMARY_COMMAND, IDE_CMD_WRITE);
    ide_delay_400ns();

    for (int s = 0; s < count; s++) {
        if (ide_wait_drq() != 0) return -1;
        ide_pio_outsw(IDE_PRIMARY_DATA, buffer + (uint64_t)s * 512, 256);
    }
    if (ide_wait_data_complete() != 0) return -1;
    outb(IDE_PRIMARY_COMMAND, 0xE7);   /* FLUSH CACHE */
    if (ide_wait_not_busy() != 0) return -1;
    return 0;
}

/* 公共入口：所有 IDE 访问在这里串行化。
 * OPEN-M2-08-02: 读失败先软复位再重试一次。瞬态超时/错误锁存时，
 * ext2 的三次重试此前会因为 ERR 永远挡住新命令而全部失败；
 * 现在先复位清状态，读路径可以在同一次调用内恢复。 */
int ide64_read_sector(uint32_t lba, uint8_t *buffer)
{
    uint64_t f = spinlock_lock_irqsave(&g_ide_bus_lock);
    int r = ide64_read_sector_locked(lba, buffer);
    if (r != 0) {
        vga_puts("[IDE64] read-sector reset retry lba="); vga_put_hex(lba); vga_puts("\n");
        ide64_soft_reset_locked();
        r = ide64_read_sector_locked(lba, buffer);
    }
    spinlock_unlock_irqrestore(&g_ide_bus_lock, f);
    return r;
}
int ide64_write_sector(uint32_t lba, const uint8_t *buffer)
{
    uint64_t f = spinlock_lock_irqsave(&g_ide_bus_lock);
    int r = ide64_write_sector_locked(lba, buffer);
    if (r != 0) ide64_soft_reset_locked();
    spinlock_unlock_irqrestore(&g_ide_bus_lock, f);
    return r;
}
int ide64_read_sectors(uint32_t lba, uint8_t count, uint8_t *buffer)
{
    uint64_t f = spinlock_lock_irqsave(&g_ide_bus_lock);
    int r = ide64_read_sectors_locked(lba, count, buffer);
    if (r != 0) {
        vga_puts("[IDE64] read-sectors reset retry lba="); vga_put_hex(lba); vga_puts("\n");
        ide64_soft_reset_locked();
        r = ide64_read_sectors_locked(lba, count, buffer);
    }
    spinlock_unlock_irqrestore(&g_ide_bus_lock, f);
    return r;
}
int ide64_write_sectors(uint32_t lba, uint8_t count, const uint8_t *buffer)
{
    uint64_t f = spinlock_lock_irqsave(&g_ide_bus_lock);
    int r = ide64_write_sectors_locked(lba, count, buffer);
    if (r != 0) ide64_soft_reset_locked();
    spinlock_unlock_irqrestore(&g_ide_bus_lock, f);
    return r;
}

/* 显式落盘：wrap_fsync 走 ide_ext2_sync() 到这里，保证 <=8 扇区写入
 * 在 256 块批量 FLUSH 阈值之前也能被 fsync 强制刷出设备写缓存。 */
int ide64_flush_cache(void)
{
    uint64_t f = spinlock_lock_irqsave(&g_ide_bus_lock);
    outb(IDE_PRIMARY_COMMAND, 0xE7);
    int r = ide_wait_not_busy();
    spinlock_unlock_irqrestore(&g_ide_bus_lock, f);
    return r == 0 ? 0 : -1;
}

/* 测试IDE */
void ide64_test(void)
{
    vga_puts("[IDE64] Testing IDE read...\n");

    uint8_t buffer[512];
    if (ide64_read_sector(0, buffer) == 0) {
        vga_puts("[IDE64] Read sector 0 OK\n");
        vga_puts("[IDE64] First bytes: ");
        for (int i = 0; i < 8; i++) {
            vga_put_hex(buffer[i]);
            vga_puts(" ");
        }
        vga_puts("\n");
    } else {
        vga_puts("[IDE64] Read sector 0 FAILED\n");
    }
}

/* OPEN-01 取证：高 LBA 读写回环自检。
 *
 * 历史记录说「QEMU 高 LBA(P2/P3) 写成功读全 0」，一直是"验证中"。这个
 * 自检直接在选定的盘上挑几个跨越 28 位边界附近和常规区的 LBA：
 * 写入递增 pattern -> FLUSH -> 读回逐字节比对。
 * 目的不是猜，而是把结论落在数据上：通过就关闭 OPEN-01，失败就把
 * 出错 LBA 与首个差异字节打出来。
 * 注意：只在调用方指定的盘上跑（用 slave 盘做测试，别写坏系统盘）。
 */
int ide64_selftest_high_lba(int drive, uint64_t n_lba, const uint32_t *lbas)
{
    uint8_t wr[512], rd[512];
    int saved = ide64_drive;
    ide64_set_drive(drive);
    int fails = 0;

    for (uint64_t k = 0; k < n_lba; k++) {
        uint32_t lba = lbas[k];
        for (int i = 0; i < 512; i++) wr[i] = (uint8_t)((lba + (uint64_t)i * 7u) & 0xFF);
        if (ide64_write_sector(lba, wr) != 0) {
            vga_puts("[ATA] write ERR lba="); vga_put_hex(lba); vga_puts("\n");
            fails++; continue;
        }
        for (int i = 0; i < 512; i++) rd[i] = 0;
        if (ide64_read_sector(lba, rd) != 0) {
            vga_puts("[ATA] read ERR lba="); vga_put_hex(lba); vga_puts("\n");
            fails++; continue;
        }
        int first = -1;
        for (int i = 0; i < 512; i++) { if (rd[i] != wr[i]) { first = i; break; } }
        if (first >= 0) {
            vga_puts("[ATA] mismatch lba="); vga_put_hex(lba);
            vga_puts(" first_off="); vga_put_hex((uint64_t)first);
            vga_puts(" want="); vga_put_hex(wr[first]);
            vga_puts(" got="); vga_put_hex(rd[first]);
            vga_puts("\n");
            fails++;
        }
    }
    /* 多扇区回环：验证一条命令读/写多个扇区（BUG-13 的附带改动） */
    {
        static uint8_t mw[8 * 512], mr[8 * 512];
        uint32_t base = 0x10000u;
        for (int i = 0; i < 8 * 512; i++) mw[i] = (uint8_t)((i * 13u + 0x5Au) & 0xFF);
        for (int i = 0; i < 8 * 512; i++) mr[i] = 0;
        if (ide64_write_sectors(base, 8, mw) != 0) {
            vga_puts("[ATA] multi-sector write ERR\n"); fails++;
        } else if (ide64_read_sectors(base, 8, mr) != 0) {
            vga_puts("[ATA] multi-sector read ERR\n"); fails++;
        } else {
            int first = -1;
            for (int i = 0; i < 8 * 512; i++) { if (mr[i] != mw[i]) { first = i; break; } }
            if (first >= 0) {
                vga_puts("[ATA] multi-sector mismatch off=");
                vga_put_hex((uint64_t)first);
                vga_puts("\n");
                fails++;
            }
        }
    }

    ide64_set_drive(saved);
    vga_puts("[ATA] high-lba selftest drive="); vga_put_hex((uint64_t)drive);
    vga_puts(" cases="); vga_put_hex(n_lba);
    vga_puts(" fails="); vga_put_hex((uint64_t)fails);
    vga_puts("\n");
    return fails;
}

/* 磁盘容量信息 */
static uint64_t ide64_drive_capacity[2] = {0, 0};  /* master/slave扇区数 */
static int ide64_drive_detected[2] = {0, 0};

/* IDENTIFY DEVICE - 获取磁盘信息 */
static int ide64_identify(int drive, uint16_t *identify_data)
{
    /* 选择磁盘 */
    outb(IDE_PRIMARY_DRIVE, drive ? 0xF0 : 0xE0);

    /* 等待就绪 */
    if (ide_wait_ready() != 0) {
        return -1;
    }

    /* 发送IDENTIFY命令 */
    outb(IDE_PRIMARY_COMMAND, IDE_CMD_IDENTIFY);

    /* ATA 规定命令写入后设备须在 400ns 内响应（BSY 或状态位）。
     * 空槽/未接从盘在 QEMU 和多数控制器上固定读回 0x00 或 0xFF（浮空总线）；
     * 旧循环会在这里空转 100000 次 inb 直到超时，TCG 下纯端口读就要 ~10ms。
     * 用 4 次状态读满足 400ns 建立时间后先判一次无设备签名，命中即退出；
     * 真实设备此时状态不会为 0x00/0xFF（至少有 DRDY/BSY/ERR 之一）。 */
    ide_delay_400ns();
    {
        uint8_t probe = inb(IDE_PRIMARY_STATUS);
        if (probe == 0x00 || probe == 0xFF) return -1;
    }

    /* 等待数据就绪 */
    for (int i = 0; i < 100000; i++) {
        uint8_t status = inb(IDE_PRIMARY_STATUS);
        if (status & IDE_STATUS_ERR) {
            return -1;  /* 不支持IDENTIFY（可能是ATAPI） */
        }
        if (status & IDE_STATUS_DRDY) {
            break;
        }
    }

    /* 读取512字节识别数据 */
    for (int i = 0; i < 256; i++) {
        identify_data[i] = inw(IDE_PRIMARY_DATA);
    }

    return 0;
}

/* 检测磁盘容量 */
uint64_t ide64_get_capacity(int drive)
{
    if (drive < 0 || drive > 1) return 0;
    if (ide64_drive_detected[drive]) {
        return ide64_drive_capacity[drive];
    }

    uint16_t identify[256];
    if (ide64_identify(drive, identify) != 0) {
        vga_puts("[IDE64] Drive ");
        vga_puts(drive ? "slave" : "master");
        vga_puts(": not detected\n");
        return 0;
    }

    /* LBA28容量：word 60-61 */
    uint32_t lba28_sectors = identify[60] | ((uint32_t)identify[61] << 16);

    /* LBA48容量：word 100-103 */
    uint64_t lba48_sectors = 0;
    if (identify[83] & 0x400) {  /* 支持LBA48 */
        lba48_sectors = (uint64_t)identify[100] |
                        ((uint64_t)identify[101] << 16) |
                        ((uint64_t)identify[102] << 32) |
                        ((uint64_t)identify[103] << 48);
    }

    uint64_t capacity = lba48_sectors ? lba48_sectors : lba28_sectors;
    ide64_drive_capacity[drive] = capacity;
    ide64_drive_detected[drive] = 1;

    vga_puts("[IDE64] Drive ");
    vga_puts(drive ? "slave" : "master");
    vga_puts(": ");
    char buf[16];
    uint64_t mb = capacity / 2048;  /* 扇区→MB（512字节/扇区） */
    int i = 0;
    if (mb == 0) buf[i++] = '0';
    while (mb > 0) { buf[i++] = '0' + mb % 10; mb /= 10; }
    buf[i] = 0;
    for (int j = 0; j < i / 2; j++) {
        char t = buf[j]; buf[j] = buf[i-1-j]; buf[i-1-j] = t;
    }
    vga_puts(buf);
    vga_puts("MB (");
    vga_puts(lba48_sectors ? "LBA48" : "LBA28");
    vga_puts(")\n");

    return capacity;
}

/* 获取磁盘容量（GB） */
uint64_t ide64_get_capacity_gb(int drive)
{
    uint64_t sectors = ide64_get_capacity(drive);
    return sectors / 2097152;  /* 1GB = 2097152扇区 */
}
