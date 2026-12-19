/* ============================================================================
 * Hepu OS - mmap / munmap / mprotect 业务实现
 *
 * 从 syscall64_full.c 切出的第四批（KERNEL_SCOPE §5-5 第 4 步）。
 *
 * 这批和前几批不同: 校验逻辑**散在业务里** —— 窗口校验(5 处)、长度溢出、
 * 保留区相交、配额检查、arena 推进、部分失败回滚。搬家时漏掉任何一条 if,
 * 都变成"以前拒绝的地址现在不拒绝了", 而标准回归看不出来(正常程序不碰
 * 非法地址)。所以先有 user/apps/mmprobe.c: 20 项边界用例, 旧代码上先跑
 * 全绿(那一步证明判据本身对), 搬完再跑, 逐项比对。
 *
 * 用户地址窗口常量也一起搬过来。理由: 它们不是"分发层的知识", 而是
 * **用户地址空间的定义** —— 谁定义这个空间, 谁能判断地址合不合法, 就该
 * 和判断逻辑住在一起。留在 syscall 层的结果是: 搬出去的文件还得重写一份
 * 窗口常量, 于是同一件事有两个真相。
 *
 * 注意 user_access64.c 里另有一份 HEPU_USER_WIN_END(边界校验用, 语义相同
 * 但字面不同源)。这批没合并它 —— 它属"用户指针访问"那条路径, 与本文件
 * 的 mm 分区契约是两件事, 合并要先确认两者真的一致。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "fs_sys.h"
#include "display_backend.h"
#include "include/vmm64_swap.h"

/* P0-A: 用户虚拟地址窗口与分区契约。
 * 与 user_process.c（UWIN_START/UWIN_END）、sys_brk、vDSO 映射保持一致。
 * 任何 mmap/munmap 都必须先落在 [USER_WIN_BASE, USER_WIN_END) 内，
 * 否则会改写内核共享页表（PDPT[0]/高半区）——这是跨进程的破坏性越权。 */
#define USER_WIN_BASE   0x40000000ULL
#define USER_WIN_END    0x80000000ULL
#define USER_MMAP_BASE  0x64000000ULL   /* 匿名/文件映射区起点
                                         * V0.54.6: 原 0x50000000 与兼容程序区
                                         * [0x50000000,0x60000000) 重叠 —— 动态
                                         * 链接器一 mmap 就把 PIE 主程序页覆盖掉。
                                         * 移到共享库区上方，避开：兼容程序区
                                         * 0x50000000-0x60000000、解释器/库区
                                         * 0x60000000-0x70000000、TLS 预留 0x67810000。
                                         * 上界收在 TLS 预留区之前。 */
#define USER_MMAP_LIMIT 0x67800000ULL
/* V0.70.x: 高位补充 arena —— 栈顶 0x70000000 到 vDSO 0x7FFF0000 之间这 256MB
 * 一直是空的。低区只有 56MB，装不下 libLLVM-11（75MB）这类巨库，也装不下
 * Xorg 那种一口气映射几十个模块的进程。策略：低区优先（保持既有布局稳定），
 * 放不下时落到高区，两个 arena 各自单调向前。 */
#define USER_MMAP_HI_BASE  0x70000000ULL
#define USER_MMAP_HI_LIMIT 0x7FFF0000ULL
#define USER_BRK_LO     0x68000000ULL   /* brk 堆 [0x68000000,0x6F000000) */
#define USER_BRK_HI     0x6F000000ULL
#define USER_STACK_LO   0x6FF00000ULL   /* 1MB 栈 [0x6FF00000,0x70000000) */
#define USER_STACK_HI   0x70000000ULL
#define USER_VDSO_LO    0x7FFF0000ULL   /* vDSO 页 [0x7FFF0000,0x7FFF1000) */
#define USER_VDSO_HI    0x7FFF1000ULL

/* MAP_PHYS: 自定义 flag, addr 解释为**物理地址**而非提示虚拟地址。
 * 与 32 位 kernel/arch/x86/sys_mem.c 的同名 flag 取同一个值, 让同一份用户态
 * 代码在双架构下行为一致。
 *
 * 用途: framebuffer 显存 / 设备 MMIO 窗口 —— 这些物理区间本来就存在,
 * 不需要也不应该 alloc 物理帧。所以这条路径**不分配物理页、不 charge
 * 物理页配额**(否则会把 MMIO 算成进程内存, 逼进程提前 OOM), 只建页表。
 */
#define MAP_PHYS        0x1000ULL

/* 区间 [start,end) 必须非空且完整落在用户窗口内 */
static int user_va_range_ok(uint64_t start, uint64_t end)
{
    return end > start && start >= USER_WIN_BASE && end <= USER_WIN_END;
}

/* 区间 [start,end) 是否与保留区 [rstart,rend) 相交 */
static int user_va_range_hits(uint64_t start, uint64_t end, uint64_t rstart, uint64_t rend)
{
    return start < rend && end > rstart;
}

/* 显式地址不得覆盖 brk / 栈 / vDSO 等内核或加载器维护的保留区 */
static int user_va_is_reserved(uint64_t start, uint64_t end)
{
    return user_va_range_hits(start, end, USER_BRK_LO, USER_BRK_HI) ||
           user_va_range_hits(start, end, USER_STACK_LO, USER_STACK_HI) ||
           user_va_range_hits(start, end, USER_VDSO_LO, USER_VDSO_HI);
}

/* SYS-04b: 供 mlock/madvise 判断“这段用户地址是否真的已映射”。
 * 不能只看窗口范围：brk 区里未分配的部分也在窗口内，mlock 返回 0 会
 * 把“锁定未映射页”说成成功。逐页走页表，任何一页不存在即返回 0。 */
int mm64_user_range_mapped(uint64_t addr, uint64_t len)
{
    extern uint64_t user_process_current_pml4(void);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);

    if (len == 0) return 0;
    if (len > USER_WIN_END - USER_WIN_BASE) return 0;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (len + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || start + bytes < start) return 0;
    if (!user_va_range_ok(start, start + bytes)) return 0;

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return 0;
    for (uint64_t v = start; v < start + bytes; v += 0x1000) {
        if (!vmm64_virt_to_phys(pml4, v)) return 0;
    }
    return 1;
}

/* K0: 为共享内存段从 mmap arena 划一段未映射 VA。
 * 与 sys_mmap 相同的低区优先/高区补充策略；调用方负责逐页建 PTE。
 * 返回 0 对齐 VA，失败返回 -1。 */
int64_t mm64_alloc_user_va(uint64_t length)
{
    extern uint64_t user_process_mmap_heap(int hi);
    extern void user_process_set_mmap_heap(int hi, uint64_t v);
    if (length == 0 || length > USER_WIN_END - USER_WIN_BASE) return -1;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || bytes > USER_WIN_END - USER_WIN_BASE) return -1;
    uint64_t va = user_process_mmap_heap(0);
    int hi = 0;
    if (va + bytes < va || va + bytes > USER_MMAP_LIMIT ||
        bytes > USER_MMAP_LIMIT - USER_MMAP_BASE) {
        va = user_process_mmap_heap(1);
        hi = 1;
        if (va + bytes < va || va + bytes > USER_MMAP_HI_LIMIT) return -1;
    }
    if (!user_va_range_ok(va, va + bytes)) return -1;
    if (user_va_is_reserved(va, va + bytes)) return -1;
    user_process_set_mmap_heap(hi, va + bytes);
    return (int64_t)va;
}

/* sys_mmap: 匿名页分配, 尊重 prot 权限
 * prot: PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4
 */
 int64_t sys_mmap(uint64_t addr, uint64_t length, int prot, int flags, int fd, int64_t off)
{
    if (length == 0) return 0;
    /* 长度上限：整个窗口最多 1GB；同时避免 length+4095 溢出 */
    if (length > USER_WIN_END - USER_WIN_BASE) return -1;
    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
    extern uint64_t pmm64_alloc_page(void);
    extern void pmm64_free_page(uint64_t phys);
    extern uint64_t vmm64_phys_to_virt(uint64_t phys);
    extern int user_process_mem_charge(uint64_t pages);
    extern void user_process_mem_uncharge(uint64_t pages);
    extern uint64_t user_process_mmap_heap(int hi);
    extern void user_process_set_mmap_heap(int hi, uint64_t v);
    uint64_t mmap_heap = user_process_mmap_heap(0);
    uint64_t mmap_heap_hi = user_process_mmap_heap(1);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;

    /* ---- MAP_PHYS: 把一段**已存在的**物理区间映射进当前进程 ---- */
    if (flags & MAP_PHYS) {
        uint64_t phys = addr & ~0xFFFULL;
        uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
        if (bytes == 0 || bytes > USER_MMAP_LIMIT - USER_MMAP_BASE) return -1;
        if (phys + bytes < phys) return -1;          /* 物理地址回绕 */

        uint64_t virt = mmap_heap;
        if (virt + bytes < virt) return -1;
        if (virt + bytes > USER_MMAP_LIMIT) {
            virt = mmap_heap_hi;
            if (virt + bytes < virt) return -1;
            if (virt + bytes > USER_MMAP_HI_LIMIT) return -1;
        }
        if (!user_va_range_ok(virt, virt + bytes)) return -1;
        if (user_va_is_reserved(virt, virt + bytes)) return -1;

        /* 权限: 只按 prot 给 READ/WRITE; MMIO 必须 NX(不可执行),
         * 即使调用方传 PROT_EXEC 也不清 NX —— 可执行 MMIO 没有任何正当用途,
         * 只会把设备窗口变成跳转目标。 */
        uint64_t pte_flags = 0x001 | 0x004;  /* PRESENT | USER */
        if (prot & 2) pte_flags |= 0x002;
        pte_flags |= (1ULL << 63);           /* NX 恒置 */

        uint64_t done = 0;
        for (; done < bytes; done += 4096) {
            if (vmm64_map_page(pml4, virt + done, phys + done, pte_flags) != 0) {
                /* 半途失败: 撤掉已建的那几页, 不留半个映射 */
                for (uint64_t back = 0; back < done; back += 4096) {
                    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
                    vmm64_unmap_page(pml4, virt + back);
                }
                return -1;
            }
        }
        user_process_set_mmap_heap(0, virt + bytes);
        return (int64_t)virt;
    }

    /* 文件映射：glibc 的 ld.so 用 mmap(fd, offset, MAP_PRIVATE|MAP_FIXED)
     * 把 .so 的每个 PT_LOAD 段映射进用户空间。旧实现无条件当作匿名映射，
     * 于是 ld.so 拿到的是一整片零页 —— 加载 libc 的第一步就失败。
     * 这里按「目标页虚拟地址 - 映射起点 + 文件偏移」逐页从 ext2 拷入。 */
    /* 文件映射要读 fd 指向的路径。不直接摸 fd 表 —— 表和锁都在 syscall 层,
     * 这里只要"这条 fd 指向哪个路径"这一件事(fs_fd_get_path 返回 -1 也顺带
     * 表达了"这条 fd 没被占用", 与原来的 sys_files[fd].used 判断等价)。 */
    char fpath[256];
    int file_backed = 0;
    uint32_t file_size = 0;
    if (!(flags & 0x20 /* MAP_ANONYMOUS */) && fd >= 0) {
        if (fs_fd_get_path(fd, fpath, sizeof(fpath)) == 0) {
            /* M2-01: /dev/fb0 的 mmap 不是文件映射，而是把 LFB 物理区间
             * 映射进用户态。复用 MAP_PHYS 路径；不 charge 物理页配额。
             * 映射时取前台所有权，内核合成器停止提交，用户程序直写显存。 */
            {
                const char *fb0 = "/dev/fb0";
                int same = 1;
                for (int i = 0; fb0[i] || fpath[i]; i++)
                    if (fb0[i] != fpath[i]) { same = 0; break; }
                if (same) {
                    extern const fb_desc_t *gfx64_fb_desc(void);
                    extern int desk_fb_owner_acquire(int);
                    extern int desk_fb_owner_pid(void);
                    extern int user_process_get_current_pid(void);
                    extern void gfx64_fb_clear(uint32_t color);
                    const fb_desc_t *d = gfx64_fb_desc();
                    if (!d || !d->phys || off < 0) return -1;
                    uint64_t total = (uint64_t)d->pitch * d->height;
                    if (length == 0 || length > total || (uint64_t)off >= total) return -1;
                    int pid = user_process_get_current_pid();
                    int first = (pid > 0 && desk_fb_owner_pid() != pid);
                    if (pid > 0 && desk_fb_owner_acquire(pid) != 0) return -16;
                    /* M2-03: 第一次拿到前台的进程先看到一块黑屏。以前不清场，
                     * 上一帧的桌面像素会留在没人重绘的区域（标题栏残影就是这么来的）。 */
                    if (first) gfx64_fb_clear(0);
                    return sys_mmap(d->phys + (uint64_t)off, length, prot,
                                    flags | 0x1000 /* MAP_PHYS */, -1, 0);
                }
            }
            uint8_t isdir = 0;
            extern int ext2_64_stat(const char *path, uint32_t *size, uint8_t *isdir);
            extern int ext2_64_read_file_offset(const char *path, uint8_t *buffer,
                                                uint32_t max_size, uint32_t offset);
            if (off < 0) return -1;
            if (ext2_64_stat(fpath, &file_size, &isdir) != 0 || isdir) return -1;
            file_backed = 1;
        }
    }

    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    uint64_t aligned;
    uint64_t end;
    uint64_t map_addr;
    int from_hole = 0;
    if (addr) {
        aligned = addr & ~0xFFFULL;
        map_addr = addr;               /* 保留未对齐的原始地址，文件偏移要用它换算 */
        if (!user_va_range_ok(aligned, aligned + bytes)) return -1;
        if (user_va_is_reserved(aligned, aligned + bytes)) return -1;
    } else {
        /* 内核分配的匿名区：先复用 munmap 回收的空洞（M5-00），
         * 没有合适空洞再低区优先、放不下换高位补充 arena，两个游标只向前推进。 */
        extern uint64_t user_process_mmap_hole_take(uint64_t, int *);
        extern void user_process_mmap_hole_add(uint64_t, uint64_t);
        aligned = user_process_mmap_hole_take(bytes, 0);
        if (aligned) {
            from_hole = 1;
        } else {
            aligned = mmap_heap;
            if (aligned + bytes > USER_MMAP_LIMIT || bytes > USER_MMAP_LIMIT - USER_MMAP_BASE) {
                aligned = mmap_heap_hi;
                if (aligned + bytes > USER_MMAP_HI_LIMIT) {
                    extern void vga_printf(const char *, ...);
                    static int dbga; if (dbga++ < 12)
                        vga_printf("[MMAP-FAIL] arena exhausted len=%x lo=%x hi=%x\n",
                                   (unsigned)bytes, (unsigned)mmap_heap, (unsigned)mmap_heap_hi);
                    return -12; /* ENOMEM */
                }
                if (!user_va_range_ok(aligned, aligned + bytes)) return -12;
            }
        }
        map_addr = aligned;
        if (!user_va_range_ok(aligned, aligned + bytes)) return -12;
        if (aligned + bytes > USER_MMAP_HI_LIMIT) return -12;
    }
    end = aligned + bytes;
    if (addr) {
        /* 显式映射占用了某段虚拟区间：从空闲空洞表里切走，避免被复用覆盖 */
        extern void user_process_mmap_hole_remove(uint64_t, uint64_t);
        user_process_mmap_hole_remove(aligned, end);
    }
    /* P1: 先记入本域配额/水位检查，超限直接拒绝 */
    uint64_t mem_pages = bytes / 4096;
    if (user_process_mem_charge(mem_pages) != 0) {
        extern void vga_printf(const char *, ...);
        static int dbgm; if (dbgm++ < 12)
            vga_printf("[MMAP-FAIL] mem quota bytes=%x pages=%x\n", (unsigned)bytes, (unsigned)mem_pages);
        return -12; /* ENOMEM */
    }
    /* PTE flags: PRESENT=1, USER=4, WRITABLE=2; NX=bit63 */
    uint64_t pte_flags = 0x001 | 0x004;  /* PRESENT | USER */
    if (prot & 2) pte_flags |= 0x002;    /* PROT_WRITE */
    /* 默认 NX=1 (不可执行); PROT_EXEC 时清 NX */
    pte_flags |= (1ULL << 63);
    if (prot & 4) pte_flags &= ~(1ULL << 63);  /* PROT_EXEC */
    /* 大文件先整段连续读入物理页，避免逐页 1KB PIO。 */
    uint8_t *bulk = 0; uint64_t bulk_phys = 0; uint64_t bulk_pages = 0;
    if (file_backed && file_size > 65536) {
        extern int ext2_64_read_contig(const char *path, uint32_t offset,
                                       uint32_t size, uint8_t *buffer);
        uint64_t need = (file_size + 4095) / 4096;
        uint64_t ph = pmm64_alloc_pages((size_t)need);
        if (ph) {
            uint8_t *kv = (uint8_t *)vmm64_phys_to_virt(ph);
            if (ext2_64_read_contig(fpath, 0, file_size, kv) == (int)file_size) {
                bulk = kv; bulk_phys = ph; bulk_pages = need;
            } else {
                for (uint64_t i = 0; i < need; i++) pmm64_free_page(ph + i * 4096);
            }
        }
    }
    uint64_t mapped = aligned;
    for (uint64_t v = aligned; v < end; v += 4096) {
        uint64_t phys = pmm64_alloc_page();
        if (!phys) goto fail;
        /* V0.20.86: 清零匿名页 (malloc需要) */
        uint8_t *kvirt = (uint8_t *)vmm64_phys_to_virt(phys);
        for (int z = 0; z < 4096; z++) kvirt[z] = 0;
        if (file_backed) {
            /* 关键：addr/off 的低 12 位相同但**不一定是 0**（glibc 映射
             * libc 的第 4 个 LOAD 时 addr=...+0xC60、off=...+0xC60）。
             * 页 v 对应的文件偏移必须是 off + (v - addr)，而不是
             * off + (v - 页对齐后的 addr)——后者会整体错位 0xC60 字节，
             * 读出来的 PT_DYNAMIC 是一堆垃圾（表现为 libc「没有版本信息」）。 */
            int64_t delta = (int64_t)v - (int64_t)map_addr;
            int64_t file_off = (int64_t)off + delta;
            if (file_off >= 0 && (uint64_t)file_off < file_size) {
                uint32_t want = 4096;
                if ((uint64_t)file_off + want > file_size)
                    want = (uint32_t)(file_size - (uint64_t)file_off);
                if (bulk) {
                    memcpy(kvirt, bulk + file_off, want);
                } else if (ext2_64_read_file_offset(fpath, kvirt, want,
                                             (uint32_t)file_off) < 0) {
                    pmm64_free_page(phys);
                    goto fail;
                }
            }
        }
        if (vmm64_map_page(pml4, v, phys, pte_flags) != 0) {
            pmm64_free_page(phys);
            goto fail;
        }
        mapped = v + 4096;
    }
    /* arena 只向前推进：显式映射落在 arena 上方时，后续匿名映射从其后开始，
     * 避免与已显式映射的区间相撞；显式低地址映射不得把 arena 拉回代码区。
     * 显式映射越过 arena 上界时，直接把 arena 标记为耗尽（保守但确定）。 */
    if (bulk) {
        for (uint64_t i = 0; i < bulk_pages; i++) pmm64_free_page(bulk_phys + i * 4096);
    }
    if (!addr && !from_hole) {
        if (aligned >= USER_MMAP_HI_BASE && aligned < USER_MMAP_HI_LIMIT)
            user_process_set_mmap_heap(1, end);
        else
            user_process_set_mmap_heap(0, end);
    } else if (end > mmap_heap) {
        user_process_set_mmap_heap(0, (end <= USER_MMAP_LIMIT) ? end : USER_MMAP_LIMIT);
    }
    return (int64_t)aligned;

fail:
    if (bulk) {
        for (uint64_t i = 0; i < bulk_pages; i++) pmm64_free_page(bulk_phys + i * 4096);
    }
    /* 部分失败时回收已映射页，避免"返回成功但只映射了一半" */
    {
        extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
        extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
        for (uint64_t v = aligned; v < mapped; v += 4096) {
            uint64_t phys = vmm64_virt_to_phys(pml4, v);
            vmm64_unmap_page(pml4, v);
            if (phys) pmm64_free_page(phys & ~0xFFFULL);
        }
        user_process_mem_uncharge(mem_pages);
        if (from_hole) {
            extern void user_process_mmap_hole_add(uint64_t, uint64_t);
            user_process_mmap_hole_add(aligned, end);
        }
        __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
    }
    return -12;
}

/* V0.20.90: munmap 真实回收
 * P0-A: 先校验范围，非法调用不得触碰页表（尤其不能 unmap 内核高半区）。 */
 int64_t sys_munmap(uint64_t addr, uint64_t length)
{
    if (length == 0) return 0;

    if (length > USER_WIN_END - USER_WIN_BASE) return -1;
    extern uint64_t user_process_current_pml4(void);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
    extern void pmm64_free_page(uint64_t phys);
    extern void user_process_mem_uncharge(uint64_t pages);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (!user_va_range_ok(start, start + bytes)) return -1;
    uint64_t end = start + bytes;
    uint64_t freed = 0;
    for (uint64_t v = start; v < end; v += 4096) {
        /* P1: 真实回收物理页，并同步域内存计数 */
        uint64_t phys = vmm64_virt_to_phys(pml4, v);
        vmm64_unmap_page(pml4, v);
        if (phys) { pmm64_free_page(phys & ~0xFFFULL); freed++; }
    }
    if (freed) user_process_mem_uncharge(freed);
    /* M5-00: 归还虚拟区间，供后续匿名 mmap 复用（否则单调游标最终耗尽） */
    {
        extern void user_process_mmap_hole_add(uint64_t, uint64_t);
        user_process_mmap_hole_add(start, end);
    }
    /* TLB flush: reload CR3 */
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
    return 0;
}

/* SYS-04b: mremap。
 *
 * 当前内核没有 VMA 表，只有页表；因此这里按“一段连续、已全部映射的用户页”
 * 处理，并且只接受一种可靠路径：
 *   - 收缩：原地解映射尾部页并回收物理页；
 *   - 增长/移动：必须带 MREMAP_MAYMOVE，先 mmap 新匿名区，逐页复制旧内容，
 *     再解映射旧区。没有 MAYMOVE 时返回 ENOMEM，不猜测旧区后面是否空闲。
 *
 * 边界：不保留原文件映射的文件关联；权限取旧区第一页；MREMAP_FIXED 的目标
 * 区必须未映射（Linux 会替换目标映射，这里显式拒绝而不是悄悄泄漏旧页）；
 * MREMAP_DONTUNMAP 未实现。 */
#define MREMAP_MAYMOVE   1
#define MREMAP_FIXED     2
#define MREMAP_DONTUNMAP 4

int64_t mm64_mremap(uint64_t old_addr, uint64_t old_size,
                    uint64_t new_size, int flags, uint64_t new_addr)
{
    extern uint64_t user_process_current_pml4(void);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
    extern void pmm64_free_page(uint64_t phys);
    extern int vmm64_get_page_flags(uint64_t pml4, uint64_t virt, uint64_t *out_flags);
    extern int copy_from_user(void *dst, const void *src, size_t size);
    extern int copy_to_user(void *dst, const void *src, size_t size);
    extern void user_process_mem_uncharge(uint64_t pages);
    extern int64_t sys_mmap(uint64_t addr, uint64_t length, int prot,
                            int flags, int fd, int64_t off);
    extern int64_t sys_munmap(uint64_t addr, uint64_t length);

    if (!old_addr || (old_addr & 0xFFFULL) || !old_size || !new_size) return -22;
    if (flags & ~(MREMAP_MAYMOVE | MREMAP_FIXED | MREMAP_DONTUNMAP)) return -22;
    if (flags & MREMAP_DONTUNMAP) return -22;
    if ((flags & MREMAP_FIXED) && !(flags & MREMAP_MAYMOVE)) return -22;
    if ((flags & MREMAP_FIXED) && (!new_addr || (new_addr & 0xFFFULL))) return -22;

    if (old_size > USER_WIN_END - USER_WIN_BASE ||
        new_size > USER_WIN_END - USER_WIN_BASE) return -22;
    uint64_t old_bytes = (old_size + 0xFFFULL) & ~0xFFFULL;
    uint64_t new_bytes = (new_size + 0xFFFULL) & ~0xFFFULL;
    if (!old_bytes || !new_bytes) return -22;
    if (old_addr + old_bytes < old_addr) return -22;
    if ((flags & MREMAP_FIXED) && (new_addr + new_bytes < new_addr)) return -22;
    if (!user_va_range_ok(old_addr, old_addr + old_bytes)) return -14;
    if (!mm64_user_range_mapped(old_addr, old_bytes)) return -14;

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -14;

    uint64_t old_flags = 0;
    if (vmm64_get_page_flags(pml4, old_addr, &old_flags) != 0) return -14;
    int prot = 1;                         /* PROT_READ */
    if (old_flags & 0x002) prot |= 2;     /* PAGE_WRITABLE */
    if (!(old_flags & (1ULL << 63))) prot |= 4;  /* 可执行 */

    /* 原地收缩，或等长原地返回。 */
    if (new_bytes <= old_bytes &&
        (!(flags & MREMAP_FIXED) || new_addr == old_addr)) {
        uint64_t freed = 0;
        for (uint64_t v = old_addr + new_bytes; v < old_addr + old_bytes; v += 0x1000) {
            uint64_t phys = vmm64_virt_to_phys(pml4, v);
            vmm64_unmap_page(pml4, v);
            if (phys) { pmm64_free_page(phys & ~0xFFFULL); freed++; }
        }
        if (freed) user_process_mem_uncharge(freed);
        __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
        return (int64_t)old_addr;
    }

    /* 增长但没有 MAYMOVE：没有 VMA 表，不能安全判断旧区后面是否空闲。 */
    if (!(flags & MREMAP_MAYMOVE)) return -12;

    uint64_t dest = (flags & MREMAP_FIXED) ? new_addr : 0;
    if (dest) {
        if (!user_va_range_ok(dest, dest + new_bytes)) return -22;
        if (user_va_is_reserved(dest, dest + new_bytes)) return -22;
        /* 目标与旧区重叠会把复制源页表改掉，直接拒绝。 */
        if (dest < old_addr + old_bytes && dest + new_bytes > old_addr) return -22;
        if (mm64_user_range_mapped(dest, new_bytes)) return -16;
    }

    int64_t newp = sys_mmap(dest, new_bytes, prot,
                            (dest ? 0x10 : 0) | 0x22 /* MAP_FIXED|PRIVATE|ANON */,
                            -1, 0);
    if (newp <= 0) return -12;

    /* 复制 min(旧, 新) 页；新映射的尾部由 sys_mmap 清零。 */
    uint64_t copy_bytes = old_bytes < new_bytes ? old_bytes : new_bytes;
    uint8_t kbuf[512];
    for (uint64_t off = 0; off < copy_bytes; off += sizeof(kbuf)) {
        uint32_t chunk = sizeof(kbuf);
        if (copy_bytes - off < chunk) chunk = (uint32_t)(copy_bytes - off);
        if (copy_from_user(kbuf, (const void *)(uintptr_t)(old_addr + off), chunk) != 0) {
            sys_munmap((uint64_t)newp, new_bytes);
            return -14;
        }
        if (copy_to_user((void *)(uintptr_t)((uint64_t)newp + off), kbuf, chunk) != 0) {
            sys_munmap((uint64_t)newp, new_bytes);
            return -14;
        }
    }

    if (sys_munmap(old_addr, old_bytes) != 0) {
        sys_munmap((uint64_t)newp, new_bytes);
        return -14;
    }
    return newp;
}

/* sys_mprotect: 真正改页权限
 * prot: PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4
 * P0-A 补齐：与 mmap/munmap 相同的窗口/长度/溢出校验，且只作用于当前用户页表。
 */
 int64_t sys_mprotect(uint64_t addr, uint64_t len, int prot) {
    extern int vmm64_protect_page(uint64_t pml4, uint64_t virt, uint64_t prot);
    extern uint64_t user_process_current_pml4(void);
    if (len == 0) return 0;
    /* 长度上限：整个用户窗口最多 1GB；同时避免 len+4095 溢出 */
    if (len > USER_WIN_END - USER_WIN_BASE) return -1;
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (len + 0xFFFULL) & ~0xFFFULL;
    /* start 向下取整后仍须落在窗口内，end 不得越出窗口 */
    if (!user_va_range_ok(start, start + bytes)) return -1;
    uint64_t end = start + bytes;
    for (uint64_t v = start; v < end; v += 0x1000) {
        if (vmm64_protect_page(pml4, v, (uint64_t)prot) != 0) return -1;
    }
    return 0;
}


/* P1-4: mlock 软件锁定位。只锁当前用户页表里已 present 的用户页；
 * 换出路径 vmm64_swap_out 会跳过 PAGE_LOCKED 页。 */
int mm64_mlock_range(uint64_t addr, uint64_t len, int locked)
{
    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_page_present(uint64_t pml4, uint64_t virt);
    extern int vmm64_set_page_locked(uint64_t pml4, uint64_t virt, int locked);

    if (len == 0) return 0;
    if (len > USER_WIN_END - USER_WIN_BASE) return -22;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (len + 0xFFFULL) & ~0xFFFULL;
    if (!user_va_range_ok(start, start + bytes)) return -22;
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -22;

    for (uint64_t v = start; v < start + bytes; v += 0x1000) {
        if (!vmm64_page_present(pml4, v)) return -12;
        if (vmm64_set_page_locked(pml4, v, locked) != 0) return -12;
    }
    return 0;
}

/* P1-4: MADV_PAGEOUT 的确定性换出入口。
 * 调用方已保证范围内每页都 present；锁定页会被 swap_out_range 跳过。 */
int mm64_pageout_range(uint64_t addr, uint64_t len)
{
    extern uint64_t user_process_current_pml4(void);
    extern int mem_pressure_reclaim_user_range_stats(uint64_t pml4, uint64_t start,
                                                     uint64_t end, uint32_t max_pages,
                                                     vmm64_swap_stats_t *stats);

    if (len == 0) return 0;
    if (len > USER_WIN_END - USER_WIN_BASE) return -22;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (len + 0xFFFULL) & ~0xFFFULL;
    if (!user_va_range_ok(start, start + bytes)) return -22;
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -14;
    if (!mm64_user_range_mapped(start, bytes)) return -14;

    vmm64_swap_stats_t st;
    if (mem_pressure_reclaim_user_range_stats(pml4, start, start + bytes,
                                              0, &st) != 0) return -14;
    __asm__ volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax", "memory");
    return 0;
}
