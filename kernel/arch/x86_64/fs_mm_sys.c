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
#include <string.h>
#include "fs_sys.h"
#include "display_backend.h"
#include "include/vmm64_swap.h"
#include "include/pmm64.h"
#include "spinlock.h"
#include "shared/capability/hepu_cap.h"
#include "include/mm_vma_snapshot.h"

extern int ext2_64_read_file_offset(const char *path, uint8_t *buffer,
                                    uint32_t max_size, uint32_t offset);
extern int ext2_64_read_contig(const char *path, uint32_t offset,
                               uint32_t size, uint8_t *buffer);
extern int ext2_64_write_file_offset(const char *path, const uint8_t *buffer,
                                     uint32_t size, uint32_t offset);
extern uint64_t pmm64_alloc_page(void);
extern void pmm64_free_page(uint64_t phys);
extern uint64_t vmm64_phys_to_virt(uint64_t phys);
extern void vga_puts(const char *s);
extern void vga_printf(const char *fmt, ...);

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
/* M5-00: ENV_LINUX32 第三 arena。原生程序区 [0x40000000,0x50000000) 只被
 * Hepu 原生 ELF 按链接地址映射，32 位 Linux 进程（steamcmd 等）的 PIE 在
 * 兼容区 [0x50000000,0x60000000)、库在 [0x60000000,...)，这 256MB 完全闲置。
 * Steam 下载时线程/malloc arena 把 56MB 低区 + 256MB 高区推尽（run85 在
 * 41.6% OOM），把该空闲区并入 compat 的匿名 arena，总可用 VA 312→568MB。 */
#define USER_MMAP_NAT_BASE 0x40000000ULL
#define USER_MMAP_NAT_LIMIT 0x50000000ULL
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
/* Linux mmap flags（与 i386/x86_64 同值）。glibc 2.35 的线程 arena
 * new_heap() 用 MAP_FIXED_NOREPLACE 在已 munmap 的对齐地址上预留（32 位 glibc 2.35 实测 HEAP_MAX_SIZE=1MB，预留 2MB）：
 * 若目标已被别的线程 mmap 占住，内核必须返回 EEXIST，绝不能覆盖。
 * 旧实现把任何非零 addr 都当 MAP_FIXED 盲目覆盖 PTE，导致并发建
 * arena 时把另一线程的活映射/线程栈换掉（实测 free() 报 heap 损坏）。 */
#define MAP_FIXED_          0x10ULL
#define MAP_FIXED_NOREPLACE_ 0x100000ULL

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

/* M5-00 / S0-1: mmap VA 分配与 munmap 空洞表共用一把锁。
 *
 * 之前 sys_mmap 在入口读 mmap_heap、结束再写回，既没有锁，读取与写回
 * 也隔着一整轮页表映射。两个线程同时 mmap 会拿到同一个地址、给同一段
 * VA 装两套物理页（后到者清零），这正是 app90 downloading 阶段新线程
 * 运行后 RIP=0 / 栈全零的直接可疑源。空洞表（take/remove/add）和两个
 * arena 游标必须作为一个整体串行化。锁只在选 VA / 改表时持有，不压在
 * 物理页分配、文件读和跨核 TLB shootdown 上，避免长临界区与 IPI 死锁。 */
static spinlock_t g_mmap_lock;
static spinlock_t g_pcache_lock;
static spinlock_t g_pf_lock;
static int g_pf_file_id;
static uint32_t g_pf_chunk_base;
static uint32_t g_pf_chunk_len;
static int g_pf_last_file_id;
static uint32_t g_pf_last_base;

/* C4 / P3-3: VMA 查表与文件页缓存热点采样计数。只在观察点做单字长自增，
 * 不引入新锁；多核下允许近似（pprof 性质，不做账本语义）。 */
typedef struct {
    uint64_t vma_calls, vma_hits, vma_steps;
    uint64_t pcache_hit, pcache_miss, pcache_full;
    uint64_t flush_pages, flush_err;
    uint64_t fault_anon, fault_priv, fault_shared;
    uint64_t pf_hit, pf_miss;
} mm_stats_t;
static mm_stats_t g_mm_stats;

void fs_mm_print_stats(void)
{
    uint64_t calls = g_mm_stats.vma_calls;
    uint64_t avg10 = calls ? (g_mm_stats.vma_steps * 10ull) / calls : 0;
    vga_printf("[MMSTAT] vma calls=%llu hits=%llu steps=%llu avg_x10=%llu\n",
               (unsigned long long)calls,
               (unsigned long long)g_mm_stats.vma_hits,
               (unsigned long long)g_mm_stats.vma_steps,
               (unsigned long long)avg10);
    vga_printf("[MMSTAT] pcache hit=%llu miss=%llu full=%llu flush_pages=%llu flush_err=%llu\n",
               (unsigned long long)g_mm_stats.pcache_hit,
               (unsigned long long)g_mm_stats.pcache_miss,
               (unsigned long long)g_mm_stats.pcache_full,
               (unsigned long long)g_mm_stats.flush_pages,
               (unsigned long long)g_mm_stats.flush_err);
    vga_printf("[MMSTAT] fault anon=%llu priv=%llu shared=%llu prefetch hit=%llu miss=%llu\n",
               (unsigned long long)g_mm_stats.fault_anon,
               (unsigned long long)g_mm_stats.fault_priv,
               (unsigned long long)g_mm_stats.fault_shared,
               (unsigned long long)g_mm_stats.pf_hit,
               (unsigned long long)g_mm_stats.pf_miss);
}

void fs_mm_sys_init(void)
{
    spinlock_init(&g_mmap_lock);
    spinlock_init(&g_pcache_lock);
    spinlock_init(&g_pf_lock);
    g_pf_file_id = -1;
    g_pf_chunk_base = 0;
    g_pf_chunk_len = 0;
    g_pf_last_file_id = -1;
    g_pf_last_base = 0;
}

/* S1: 每进程匿名 VMA 表（只登记可按需分页的匿名/堆/TLS 区间）。
 *
 * 旧模型只有页表：mmap 时一次性把整个区间逐页分配物理帧并清零。
 * 8MB 线程栈、glibc 8MB TLS 预留、只 touch 一页的大 mmap 都会占满物理内存。
 * 现在先把区间登记为 VMA，首次访问在 #PF 里分配清零页；文件映射和 MAP_PHYS
 * 仍保持原来的急切映射（文件页缓存留到下一步）。表规模与 MAX_USER_PROCS 对齐。
 *
 * G2: 128 项会被 llvmpipe/LLVM JIT 的频繁 mmap/mprotect 分片耗尽，导致
 * LLVM ERROR: Unable to allocate section memory!（Xash 在 de_dust 客户端
 * 连接后崩溃）；提高到 1024 后通过同一路径验证。沟槽清理由进程释放/fork
 * 生命周期驱动。 */
#define MM_VMA_PROC_SLOTS 44 /* P2-2 S2e-2: 与 MAX_USER_PROCS 对齐（32 窗 + 余量） */
#define MM_VMA_MAX        1024
#define MM_VMA_KIND_ANON          0
#define MM_VMA_KIND_FILE_PRIVATE  1
#define MM_VMA_KIND_FILE_SHARED   2
typedef struct {
    uint64_t start;
    uint64_t end;
    uint32_t prot;       /* PROT_READ=1 / PROT_WRITE=2 / PROT_EXEC=4 */
    uint32_t used;
    uint8_t  kind;       /* MM_VMA_KIND_* */
    uint8_t  pad0[3];
    uint16_t file_id;    /* 文件路径表下标（kind=FILE_* 有效） */
    uint16_t pad1;
    uint64_t file_page_off; /* 映射起点对应的文件偏移（字节） */
    uint32_t file_size;  /* mmap 时的文件大小，超出部分按零页/拒绝处理 */
    uint32_t pad2;
} mm_vma_t;
static mm_vma_t g_mm_vmas[MM_VMA_PROC_SLOTS][MM_VMA_MAX];

/* C4: 文件对象表。同路径映射跨进程复用同一个 file_id，作为文件页缓存的
 * 键；表项永不复用（256 个路径对单次启动足够），避免 VMA/页缓存悬空引用。
 * 由 g_mmap_lock 保护。 */
#define MM_FILE_MAX        256
#define MM_FILE_PATH_MAX   256
typedef struct {
    uint32_t used;
    char path[MM_FILE_PATH_MAX];
} mm_file_t;
static mm_file_t g_mm_files[MM_FILE_MAX];

static int mm_file_find_or_add_locked(const char *path)
{
    if (!path || !path[0]) return -1;
    for (int i = 0; i < MM_FILE_MAX; i++) {
        if (!g_mm_files[i].used) continue;
        int same = 1;
        for (int j = 0; j < MM_FILE_PATH_MAX; j++) {
            if (g_mm_files[i].path[j] != path[j]) { same = 0; break; }
            if (!path[j]) break;
        }
        if (same) return i;
    }
    for (int i = 0; i < MM_FILE_MAX; i++) {
        if (g_mm_files[i].used) continue;
        int j = 0;
        for (; j < MM_FILE_PATH_MAX - 1 && path[j]; j++)
            g_mm_files[i].path[j] = path[j];
        g_mm_files[i].path[j] = 0;
        g_mm_files[i].used = 1;
        return i;
    }
    return -1;
}

/* C4: 共享文件页缓存（MAP_SHARED 的同一文件页跨进程映射同一物理页）。
 * 键 = (file_id, 页起始文件偏移)。缓存页归内核页缓存所有，PTE 用
 * PAGE_SHM(0x400) 标记，进程 munmap/退出只拆 PTE，不归还物理页。
 * 当前容量固定 8192 页（32MB），满时返回 ENOMEM，不做淘汰/回写压力回收。 */
#define MM_PCACHE_MAX      8192
typedef struct {
    uint64_t file_off;   /* 页在文件中的起始偏移（通常页对齐） */
    uint64_t phys;
    uint16_t file_id;
    uint16_t used;
    uint32_t pad;
} mm_pcache_t;
static mm_pcache_t g_pcache[MM_PCACHE_MAX];
static spinlock_t g_pcache_lock;

/* C4: 文件私有页 fault 读缓冲（256KB）。顺序扫描 .so 时一次连续读覆盖
 * 64 个页面，避免每页一次 ext2 事务；只缓存最近一个 (file, chunk)。 */
#define MM_PF_CHUNK_BYTES  (256u * 1024u)
static uint8_t g_pf_buf[MM_PF_CHUNK_BYTES] __attribute__((aligned(4096)));
static spinlock_t g_pf_lock;
static int g_pf_file_id;
static uint32_t g_pf_chunk_base;
static uint32_t g_pf_chunk_len;

static int mm64_file_read_page(int file_id, int64_t file_off, uint32_t file_size,
                               uint8_t *dst)
{
    memset(dst, 0, 4096);
    if (file_id < 0 || file_id >= MM_FILE_MAX || !g_mm_files[file_id].used) return -1;
    if (file_off < 0 || (uint64_t)file_off >= (uint64_t)file_size) return 0;
    uint32_t want = file_size - (uint32_t)file_off;
    if (want > 4096) want = 4096;
    const char *path = g_mm_files[file_id].path;

    uint64_t lk = spinlock_lock_irqsave(&g_pf_lock);
    uint32_t fo = (uint32_t)file_off;
    uint32_t base = fo & ~(MM_PF_CHUNK_BYTES - 1u);
    if (g_pf_file_id == file_id && g_pf_chunk_base == base &&
        fo >= base && (fo - base) + want <= g_pf_chunk_len) {
        g_mm_stats.pf_hit++;
        g_pf_last_file_id = file_id;
        g_pf_last_base = base;
        memcpy(dst, g_pf_buf + (fo - base), want);
        spinlock_unlock_irqrestore(&g_pf_lock, lk);
        return 0;
    }
    /* C4 G3 修复：只对“同一文件同一 chunk 或相邻顺序 chunk”的缺页做 256KB
     * 预读。动态链接器启动时会在多个库/段的 chunk 间来回跳，若每次 miss
     * 都重填单槽 256KB 缓冲，一次 Xorg 启动放大成约 100MB 盘读并超时。
     * 非顺序 miss 退回精确 4KB 读且保留原缓冲，不再冲刷它。 */
    int sequential = 0;
    if (g_pf_file_id < 0) sequential = 1;
    else if (g_pf_last_file_id == file_id &&
             (base == g_pf_last_base ||
              base == g_pf_last_base + MM_PF_CHUNK_BYTES ||
              base + MM_PF_CHUNK_BYTES == g_pf_last_base))
        sequential = 1;
    else if (g_pf_file_id == file_id &&
             (base == g_pf_chunk_base + MM_PF_CHUNK_BYTES ||
              base + MM_PF_CHUNK_BYTES == g_pf_chunk_base))
        sequential = 1;
    g_pf_last_file_id = file_id;
    g_pf_last_base = base;
    if (!sequential) {
        g_mm_stats.pf_miss++;
        spinlock_unlock_irqrestore(&g_pf_lock, lk);
        int rr = ext2_64_read_file_offset(path, dst, want, fo);
        return rr < 0 ? -1 : 0;
    }
    g_mm_stats.pf_miss++;
    uint32_t rlen = file_size > base ? file_size - base : 0;
    if (rlen > MM_PF_CHUNK_BYTES) rlen = MM_PF_CHUNK_BYTES;
    g_pf_file_id = -1;
    g_pf_chunk_len = 0;
    if (rlen > 0) {
        int rr = ext2_64_read_contig(path, base, rlen, g_pf_buf);
        if (rr == (int)rlen) {
            g_pf_file_id = file_id;
            g_pf_chunk_base = base;
            g_pf_chunk_len = rlen;
        }
    }
    if (g_pf_file_id == file_id && g_pf_chunk_base == base &&
        fo >= base && (fo - base) + want <= g_pf_chunk_len) {
        memcpy(dst, g_pf_buf + (fo - base), want);
        spinlock_unlock_irqrestore(&g_pf_lock, lk);
        return 0;
    }
    spinlock_unlock_irqrestore(&g_pf_lock, lk);

    int rr = ext2_64_read_file_offset(path, dst, want, fo);
    return rr < 0 ? -1 : 0;
}

/* C4: write(2)/ftruncate(2) 改写文件后调用，使私有文件映射的顺序预读缓冲
 * 失效，避免随后新建的 MAP_PRIVATE 映射读到旧内容。 */
void fs_mm_invalidate_prefetch(void)
{
    uint64_t lk = spinlock_lock_irqsave(&g_pf_lock);
    g_pf_file_id = -1;
    g_pf_chunk_len = 0;
    spinlock_unlock_irqrestore(&g_pf_lock, lk);
}

/* 把 (file_id, [off_start, off_end)) 范围内所有已缓存页写回 ext2。
 * 不持 g_pcache_lock 做磁盘 I/O：先在锁内拷出批次，再锁外写回。 */
static int mm_pcache_flush_range(int file_id, uint64_t off_start,
                                 uint64_t off_end, uint64_t file_size)
{
    if (file_id < 0 || file_id >= MM_FILE_MAX || !g_mm_files[file_id].used)
        return -1;
    if (off_start >= off_end) return 0;
    int errors = 0;
    int idx = 0;
    while (idx < MM_PCACHE_MAX) {
        uint64_t phys[32], off[32];
        int n = 0;
        uint64_t lk = spinlock_lock_irqsave(&g_pcache_lock);
        for (; idx < MM_PCACHE_MAX && n < 32; idx++) {
            mm_pcache_t *e = &g_pcache[idx];
            if (!e->used || e->file_id != (uint16_t)file_id) continue;
            if (e->file_off < off_start || e->file_off >= off_end) continue;
            phys[n] = e->phys;
            off[n] = e->file_off;
            n++;
        }
        spinlock_unlock_irqrestore(&g_pcache_lock, lk);
        for (int i = 0; i < n; i++) {
            if (off[i] >= file_size) continue;
            uint32_t want = (uint32_t)(file_size - off[i]);
            if (want > 4096) want = 4096;
            const uint8_t *src = (const uint8_t *)vmm64_phys_to_virt(phys[i]);
            g_mm_stats.flush_pages++;
            int wr = ext2_64_write_file_offset(g_mm_files[file_id].path,
                                               src, want, (uint32_t)off[i]);
            if (wr != (int)want) {
                errors++;
                g_mm_stats.flush_err++;
                { static int logged; if (logged++ < 8)
                    vga_printf("[MM-PCACHE] writeback fail fid=%d off=%u n=%u wr=%d\n",
                               file_id, (unsigned)off[i], (unsigned)want, wr); }
            }
        }
        if (n > 0) {
            /* 写回改变了磁盘内容：让私有 fault 顺序读缓冲失效，避免同一个
             * 文件后续 MAP_PRIVATE 映射读到写回前的陈旧 chunk（C4 探针 T6 捕获）。 */
            uint64_t plk = spinlock_lock_irqsave(&g_pf_lock);
            if (g_pf_file_id == file_id) {
                g_pf_file_id = -1;
                g_pf_chunk_len = 0;
            }
            spinlock_unlock_irqrestore(&g_pf_lock, plk);
        }
    }
    return errors ? -5 : 0;
}

static int mm_pcache_get_or_load(int file_id, uint64_t file_off,
                                 uint32_t file_size, uint64_t *phys_out)
{
    if (file_id < 0 || file_id >= MM_FILE_MAX || !g_mm_files[file_id].used)
        return -12;
    if (file_off >= file_size) return -12;
    uint64_t lk = spinlock_lock_irqsave(&g_pcache_lock);
    int free_idx = -1;
    for (int i = 0; i < MM_PCACHE_MAX; i++) {
        mm_pcache_t *e = &g_pcache[i];
        if (!e->used) { if (free_idx < 0) free_idx = i; continue; }
        if (e->file_id == (uint16_t)file_id && e->file_off == file_off) {
            uint64_t p = e->phys;
            g_mm_stats.pcache_hit++;
            spinlock_unlock_irqrestore(&g_pcache_lock, lk);
            *phys_out = p;
            return 0;
        }
    }
    if (free_idx < 0) {
        g_mm_stats.pcache_full++;
        spinlock_unlock_irqrestore(&g_pcache_lock, lk);
        { static int logged; if (logged++ < 4)
            vga_puts("[MM-PCACHE] FULL (8192 pages), refusing shared fault\n"); }
        return -12;
    }
    g_mm_stats.pcache_miss++;
    spinlock_unlock_irqrestore(&g_pcache_lock, lk);

    uint64_t phys = pmm64_alloc_page();
    if (!phys) return -12;
    uint8_t *dst = (uint8_t *)vmm64_phys_to_virt(phys);
    if (mm64_file_read_page(file_id, (int64_t)file_off, file_size, dst) != 0) {
        pmm64_free_page(phys);
        return -5;
    }

    lk = spinlock_lock_irqsave(&g_pcache_lock);
    free_idx = -1;
    for (int i = 0; i < MM_PCACHE_MAX; i++) {
        mm_pcache_t *e = &g_pcache[i];
        if (!e->used) { if (free_idx < 0) free_idx = i; continue; }
        if (e->file_id == (uint16_t)file_id && e->file_off == file_off) {
            uint64_t p = e->phys;
            spinlock_unlock_irqrestore(&g_pcache_lock, lk);
            pmm64_free_page(phys);
            *phys_out = p;
            return 0;
        }
    }
    if (free_idx < 0) {
        spinlock_unlock_irqrestore(&g_pcache_lock, lk);
        pmm64_free_page(phys);
        return -12;
    }
    g_pcache[free_idx].file_off = file_off;
    g_pcache[free_idx].phys = phys;
    g_pcache[free_idx].file_id = (uint16_t)file_id;
    g_pcache[free_idx].used = 1;
    spinlock_unlock_irqrestore(&g_pcache_lock, lk);
    *phys_out = phys;
    return 0;
}

static int mm_vma_slot_ok(int slot)
{
    return slot >= 0 && slot < MM_VMA_PROC_SLOTS;
}

static int mm_vma_find_free_locked(int slot)
{
    for (int i = 0; i < MM_VMA_MAX; i++)
        if (!g_mm_vmas[slot][i].used) return i;
    return -1;
}

typedef struct {
    uint64_t start;
    uint64_t end;
    uint32_t prot;
    uint8_t  kind;
    uint16_t file_id;
    uint64_t file_page_off;
    uint32_t file_size;
} mm_vma_info_t;

static int mm_vma_find_containing_locked(int slot, uint64_t addr, uint32_t *prot_out)
{
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (e->used && addr >= e->start && addr < e->end) {
            if (prot_out) *prot_out = e->prot;
            return 1;
        }
    }
    return 0;
}

static int mm_vma_lookup_locked(int slot, uint64_t addr, mm_vma_info_t *out)
{
    g_mm_stats.vma_calls++;
    for (int i = 0; i < MM_VMA_MAX; i++) {
        g_mm_stats.vma_steps++;
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (e->used && addr >= e->start && addr < e->end) {
            g_mm_stats.vma_hits++;
            if (out) {
                out->start = e->start;
                out->end = e->end;
                out->prot = e->prot;
                out->kind = e->kind;
                out->file_id = e->file_id;
                out->file_page_off = e->file_page_off;
                out->file_size = e->file_size;
            }
            return 1;
        }
    }
    return 0;
}

static void mm_vma_copy_file_fields_locked(mm_vma_t *dst, const mm_vma_t *src,
                                           uint64_t start_delta)
{
    dst->kind = src->kind;
    dst->file_id = src->file_id;
    dst->file_size = src->file_size;
    dst->file_page_off = src->file_page_off +
        (src->kind == MM_VMA_KIND_ANON ? 0 : start_delta);
    dst->pad0[0] = dst->pad0[1] = dst->pad0[2] = 0;
    dst->pad1 = 0;
    dst->pad2 = 0;
}

static int mm_vma_overlaps_locked(int slot, uint64_t start, uint64_t end)
{
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (e->used && start < e->end && end > e->start) return 1;
    }
    return 0;
}

static int mm_vma_covers_locked(int slot, uint64_t start, uint64_t end)
{
    if (start >= end) return 0;
    uint64_t cur = start;
    int guard = 0;
    while (cur < end && guard++ < MM_VMA_MAX * 2) {
        uint64_t best_end = 0;
        int best = -1;
        for (int i = 0; i < MM_VMA_MAX; i++) {
            mm_vma_t *e = &g_mm_vmas[slot][i];
            if (!e->used || e->start > cur || e->end <= cur) continue;
            if (e->end > best_end) { best_end = e->end; best = i; }
        }
        if (best < 0) return 0;
        cur = best_end;
    }
    return cur >= end;
}

/* 合并相邻且权限/后端相同的项，避免 munmap 分裂/mprotect 反复产生碎片。 */
static void mm_vma_merge_locked(int slot)
{
    int again = 1;
    while (again) {
        again = 0;
        for (int i = 0; i < MM_VMA_MAX && !again; i++) {
            mm_vma_t *a = &g_mm_vmas[slot][i];
            if (!a->used) continue;
            for (int j = i + 1; j < MM_VMA_MAX; j++) {
                mm_vma_t *b = &g_mm_vmas[slot][j];
                if (!b->used || a->prot != b->prot || a->kind != b->kind) continue;
                if (a->kind != MM_VMA_KIND_ANON) {
                    if (a->file_id != b->file_id || a->file_size != b->file_size)
                        continue;
                }
                if (a->end == b->start) {
                    if (a->kind != MM_VMA_KIND_ANON &&
                        a->file_page_off + (a->end - a->start) != b->file_page_off)
                        continue;
                    a->end = b->end; b->used = 0; again = 1; break;
                }
                if (b->end == a->start) {
                    if (a->kind != MM_VMA_KIND_ANON &&
                        b->file_page_off + (b->end - b->start) != a->file_page_off)
                        continue;
                    a->start = b->start;
                    if (a->kind != MM_VMA_KIND_ANON)
                        a->file_page_off = b->file_page_off;
                    b->used = 0; again = 1; break;
                }
            }
        }
    }
}

static int mm_vma_add_ex_locked(int slot, uint64_t start, uint64_t end,
                                uint32_t prot, uint8_t kind, uint16_t file_id,
                                uint64_t file_page_off, uint32_t file_size)
{
    if (start >= end) return -1;
    if (mm_vma_overlaps_locked(slot, start, end)) return -1;
    int idx = mm_vma_find_free_locked(slot);
    if (idx < 0) return -1;
    mm_vma_t *e = &g_mm_vmas[slot][idx];
    memset(e, 0, sizeof(*e));
    e->start = start;
    e->end = end;
    e->prot = prot;
    e->kind = kind;
    e->file_id = file_id;
    e->file_page_off = (kind == MM_VMA_KIND_ANON) ? 0 : file_page_off;
    e->file_size = (kind == MM_VMA_KIND_ANON) ? 0 : file_size;
    e->used = 1;
    mm_vma_merge_locked(slot);
    return 0;
}

/* 删除/切分 [start,end)。严格落在某项内部时需要 1 个空槽；先原子预检失败则不改表。 */
static int mm_vma_remove_locked(int slot, uint64_t start, uint64_t end)
{
    if (start >= end) return 0;
    int need_split = 0, active = 0;
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        active++;
        if (e->start < start && e->end > end) need_split = 1;
    }
    if (need_split && MM_VMA_MAX - active < 1) return -1;

    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        if (e->end <= start || e->start >= end) continue;
        if (start <= e->start && end >= e->end) {
            e->used = 0;
        } else if (start <= e->start) {
            uint64_t old_start = e->start;
            e->start = end;
            if (e->kind != MM_VMA_KIND_ANON)
                e->file_page_off += (end - old_start);
        } else if (end >= e->end) {
            e->end = start;
        } else {
            int f = mm_vma_find_free_locked(slot);
            if (f < 0) return -1;   /* 预检通过后不应发生 */
            uint64_t old_start = e->start, old_end = e->end;
            mm_vma_t old = *e;
            e->end = start;
            g_mm_vmas[slot][f] = old;
            g_mm_vmas[slot][f].start = end;
            g_mm_vmas[slot][f].end = old_end;
            if (old.kind != MM_VMA_KIND_ANON)
                g_mm_vmas[slot][f].file_page_off = old.file_page_off + (end - old_start);
            g_mm_vmas[slot][f].used = 1;
        }
    }
    mm_vma_merge_locked(slot);
    return 0;
}

/* 用一项 [start,end,kind) 替换范围内已有 VMA（MAP_FIXED/brk 扩展/TLS/文件登记）。 */
static int mm_vma_replace_ex_locked(int slot, uint64_t start, uint64_t end,
                                    uint32_t prot, uint8_t kind, uint16_t file_id,
                                    uint64_t file_page_off, uint32_t file_size)
{
    if (start >= end) return -1;
    int active = 0, full = 0, split = 0, overlap = 0;
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        active++;
        if (e->end <= start || e->start >= end) continue;
        overlap = 1;
        if (start <= e->start && end >= e->end) full++;
        if (start > e->start && end < e->end) split = 1;
    }
    int free_now = MM_VMA_MAX - active;
    if (split && free_now < 1) return -1;
    int after_remove = active - full + split;
    if (after_remove + 1 > MM_VMA_MAX) return -1;

    if (overlap) {
        if (mm_vma_remove_locked(slot, start, end) != 0) return -1;
    }
    return mm_vma_add_ex_locked(slot, start, end, prot, kind, file_id,
                                file_page_off, file_size);
}

static int mm_vma_replace_locked(int slot, uint64_t start, uint64_t end, uint32_t prot)
{
    return mm_vma_replace_ex_locked(slot, start, end, prot, MM_VMA_KIND_ANON,
                                    0, 0, 0);
}

/* 只修改已有 VMA 与 [start,end) 重叠的部分，绝不把范围里的空洞/文件映射吞进来。 */
static int mm_vma_mprotect_locked(int slot, uint64_t start, uint64_t end, uint32_t prot)
{
    if (start >= end) return 0;
    int active = 0, extra = 0, overlap = 0;
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        active++;
        if (e->end <= start || e->start >= end) continue;
        overlap = 1;
        if (e->start < start && e->end > end) extra += 2;
        else if (e->start < start || e->end > end) extra += 1;
    }
    if (!overlap) return 0;
    if (MM_VMA_MAX - active < extra) return -1;

    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        if (e->end <= start || e->start >= end) continue;
        uint64_t os = e->start, oe = e->end;
        uint32_t op = e->prot;
        if (start <= os && oe <= end) {
            e->prot = prot;
        } else if (os < start && oe > end) {
            int f1 = mm_vma_find_free_locked(slot);
            memset(&g_mm_vmas[slot][f1], 0, sizeof(mm_vma_t));
            g_mm_vmas[slot][f1].used = 1;
            g_mm_vmas[slot][f1].start = start;
            g_mm_vmas[slot][f1].end = end;
            g_mm_vmas[slot][f1].prot = prot;
            mm_vma_copy_file_fields_locked(&g_mm_vmas[slot][f1], e, start - os);
            int f2 = mm_vma_find_free_locked(slot);
            memset(&g_mm_vmas[slot][f2], 0, sizeof(mm_vma_t));
            g_mm_vmas[slot][f2].used = 1;
            g_mm_vmas[slot][f2].start = end;
            g_mm_vmas[slot][f2].end = oe;
            g_mm_vmas[slot][f2].prot = op;
            mm_vma_copy_file_fields_locked(&g_mm_vmas[slot][f2], e, end - os);
            e->end = start;
        } else if (os < start) {
            int f = mm_vma_find_free_locked(slot);
            memset(&g_mm_vmas[slot][f], 0, sizeof(mm_vma_t));
            g_mm_vmas[slot][f].used = 1;
            g_mm_vmas[slot][f].start = start;
            g_mm_vmas[slot][f].end = oe;
            g_mm_vmas[slot][f].prot = prot;
            mm_vma_copy_file_fields_locked(&g_mm_vmas[slot][f], e, start - os);
            e->end = start;
        } else {
            int f = mm_vma_find_free_locked(slot);
            memset(&g_mm_vmas[slot][f], 0, sizeof(mm_vma_t));
            g_mm_vmas[slot][f].used = 1;
            g_mm_vmas[slot][f].start = os;
            g_mm_vmas[slot][f].end = end;
            g_mm_vmas[slot][f].prot = prot;
            mm_vma_copy_file_fields_locked(&g_mm_vmas[slot][f], e, 0);
            e->start = end;
            if (e->kind != MM_VMA_KIND_ANON)
                e->file_page_off += (end - os);
        }
        mm_vma_merge_locked(slot);
    }
    return 0;
}

static int mm64_cur_slot(void)
{
    extern int user_process_get_current_slot(void);
    return user_process_get_current_slot();
}

int mm64_vma_snapshot_current(mm_vma_snap_t *out, int max, int *total)
{
    if (total) *total = 0;
    if (!out || max <= 0) return 0;
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int all = 0, n = 0;
    for (int i = 0; i < MM_VMA_MAX; i++) {
        mm_vma_t *e = &g_mm_vmas[slot][i];
        if (!e->used) continue;
        all++;
        if (n >= max) continue;
        mm_vma_snap_t *o = &out[n++];
        o->start = e->start;
        o->end = e->end;
        o->prot = e->prot;
        o->kind = e->kind;
        o->file_id = e->file_id;
        o->file_page_off = e->file_page_off;
        o->pad[0] = o->pad[1] = o->pad[2] = 0;
        o->pad2 = 0;
        o->name[0] = 0;
        if (e->kind != MM_VMA_KIND_ANON && e->file_id < MM_FILE_MAX &&
            g_mm_files[e->file_id].used) {
            const char *src = g_mm_files[e->file_id].path;
            int j = 0;
            for (; j < MM_VMA_SNAP_NAME_MAX - 1 && src[j]; j++) o->name[j] = src[j];
            o->name[j] = 0;
        }
    }
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    if (total) *total = all;
    /* 壳排序：最多 1024 项，O(n^1.3)，不在锁内，避免 procfs 读取拉长 mmap 临界区。 */
    for (int gap = n / 2; gap > 0; gap /= 2) {
        for (int i = gap; i < n; i++) {
            mm_vma_snap_t t = out[i];
            int j = i;
            while (j >= gap && out[j - gap].start > t.start) {
                out[j] = out[j - gap];
                j -= gap;
            }
            out[j] = t;
        }
    }
    return n;
}


/* 供进程创建（当前槽不是 idx）登记初始 TLS/堆 VMA。 */
int mm64_vma_add_range_slot(int slot, uint64_t start, uint64_t end, uint32_t prot)
{
    if (!mm_vma_slot_ok(slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int rc = mm_vma_replace_locked(slot, start, end, prot);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return rc;
}

void mm64_vma_clear_slot(int slot)
{
    if (!mm_vma_slot_ok(slot)) return;
    /* C4: 进程退出会隐含 munmap；对仍登记的共享文件 VMA 先把页缓存写回，
     * 再清表。磁盘 I/O 放在 g_mmap_lock 之外，按批处理。 */
    for (;;) {
        uint16_t fid[16];
        uint64_t off0[16], off1[16], fsz[16];
        int n = 0;
        uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
        for (int i = 0; i < MM_VMA_MAX && n < 16; i++) {
            mm_vma_t *e = &g_mm_vmas[slot][i];
            if (!e->used) continue;
            if (e->kind == MM_VMA_KIND_FILE_SHARED) {
                fid[n] = e->file_id;
                off0[n] = e->file_page_off;
                off1[n] = e->file_page_off + (e->end - e->start);
                fsz[n] = e->file_size;
                n++;
                e->used = 0;
            }
        }
        if (n == 0) {
            for (int i = 0; i < MM_VMA_MAX; i++) g_mm_vmas[slot][i].used = 0;
        }
        spinlock_unlock_irqrestore(&g_mmap_lock, lk);
        if (n == 0) break;
        for (int i = 0; i < n; i++)
            (void)mm_pcache_flush_range((int)fid[i], off0[i], off1[i], fsz[i]);
    }
}

int mm64_vma_copy_slot(int src_slot, int dst_slot)
{
    if (!mm_vma_slot_ok(src_slot) || !mm_vma_slot_ok(dst_slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    if (src_slot != dst_slot) {
        for (int i = 0; i < MM_VMA_MAX; i++) {
            g_mm_vmas[dst_slot][i] = g_mm_vmas[src_slot][i];
        }
    }
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return 0;
}

/* 当前进程登记/替换一个匿名惰性区间；mmap 与 brk 扩展共用。 */
int mm64_vma_register_range(uint64_t start, uint64_t end, uint32_t prot)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int rc = mm_vma_replace_locked(slot, start, end, prot);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return rc;
}

/* C4: 登记一个文件映射 VMA。shared=1 走共享页缓存，否则私有按 fault 加载。 */
static int mm64_vma_register_file(uint64_t start, uint64_t end, uint32_t prot,
                                  int shared, const char *path, uint32_t file_size,
                                  uint64_t file_page_off)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int fid = mm_file_find_or_add_locked(path);
    if (fid < 0) {
        spinlock_unlock_irqrestore(&g_mmap_lock, lk);
        { static int logged; if (logged++ < 2)
            vga_puts("[MM] file table full (256 paths), mmap refused\n"); }
        return -1;
    }
    int rc = mm_vma_replace_ex_locked(slot, start, end, prot,
                                      shared ? MM_VMA_KIND_FILE_SHARED
                                             : MM_VMA_KIND_FILE_PRIVATE,
                                      (uint16_t)fid, file_page_off, file_size);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return rc;
}

/* C4: 把当前进程 VMA 中与 [start,end) 相交的共享文件页写回。 */
static int mm64_file_flush_current_range(uint64_t start, uint64_t end)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot) || start >= end) return 0;
    int errors = 0;
    int idx = 0;
    while (idx < MM_VMA_MAX) {
        uint16_t fid[16];
        uint64_t off0[16], off1[16], fsz[16];
        int n = 0;
        uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
        for (; idx < MM_VMA_MAX && n < 16; idx++) {
            mm_vma_t *e = &g_mm_vmas[slot][idx];
            if (!e->used || e->kind != MM_VMA_KIND_FILE_SHARED) continue;
            if (e->end <= start || e->start >= end) continue;
            uint64_t a = start > e->start ? start : e->start;
            uint64_t b = end < e->end ? end : e->end;
            if (a >= b) continue;
            fid[n] = e->file_id;
            off0[n] = e->file_page_off + (a - e->start);
            off1[n] = e->file_page_off + (b - e->start);
            fsz[n] = e->file_size;
            n++;
        }
        spinlock_unlock_irqrestore(&g_mmap_lock, lk);
        for (int i = 0; i < n; i++) {
            if (mm_pcache_flush_range((int)fid[i], off0[i], off1[i], fsz[i]) != 0)
                errors++;
        }
    }
    return errors ? -5 : 0;
}

/* munmap/mremap 收缩/brk 收缩：只移除懒 VMA 范围；文件/物理映射没有 VMA 时无操作。 */
int mm64_vma_trim_range(uint64_t start, uint64_t end)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot) || start >= end) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int rc = mm_vma_remove_locked(slot, start, end);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return rc;
}

int mm64_vma_protect_range(uint64_t start, uint64_t end, uint32_t prot)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot) || start >= end) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int rc = mm_vma_mprotect_locked(slot, start, end, prot);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return rc;
}

/* 查当前进程区间是否带 lazy VMA，并给出权限（mremap 在首页未 present 时取 prot）。 */
int mm64_vma_query_range(uint64_t start, uint64_t end, uint32_t *prot_out)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int covered = mm_vma_covers_locked(slot, start, end);
    uint32_t p = 0;
    if (covered) (void)mm_vma_find_containing_locked(slot, start, &p);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    if (covered && prot_out) *prot_out = p;
    return covered;
}

int mm64_vma_overlaps_current(uint64_t start, uint64_t end)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int ov = mm_vma_overlaps_locked(slot, start, end);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return ov;
}

int mm64_vma_covers_current(uint64_t start, uint64_t end)
{
    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return 0;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    int cov = mm_vma_covers_locked(slot, start, end);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return cov;
}

/* SYS-04b: 供 mlock/madvise/mremap 判断“这段用户地址是否真的已映射”。
 * 不能只看窗口范围：brk 区里未分配的部分也在窗口内，mlock 返回 0 会
 * 把“锁定未映射页”说成成功。S1 起未 touch 的匿名 VMA 页也算已映射，
 * 已换出页同样属于合法映射；文件/物理映射仍逐页走页表核对。 */
int mm64_user_range_mapped(uint64_t addr, uint64_t len)
{
    extern uint64_t user_process_current_pml4(void);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
    extern int vmm64_is_swapped(uint64_t pml4_addr, uint64_t virt);

    if (len == 0) return 0;
    if (len > USER_WIN_END - USER_WIN_BASE) return 0;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (len + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || start + bytes < start) return 0;
    if (!user_va_range_ok(start, start + bytes)) return 0;

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return 0;
    int slot = mm64_cur_slot();
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    for (uint64_t v = start; v < start + bytes; v += 0x1000) {
        if (vmm64_virt_to_phys(pml4, v) || vmm64_is_swapped(pml4, v)) continue;
        if (mm_vma_slot_ok(slot) && mm_vma_find_containing_locked(slot, v, 0)) continue;
        spinlock_unlock_irqrestore(&g_mmap_lock, lk);
        return 0;
    }
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    return 1;
}

/* S1: 给一个未 present 的匿名 VMA 页分配清零物理页并映射。
 * 页面权限来自 VMA；调用方已完成写/执行权限校验。配额按“实际驻留页”扣，
 * 用 fault 专用入口，避免在 #PF 异常上下文里触发缓存回写/换出路径。 */
static int mm64_lazy_alloc_page(uint64_t pml4, uint64_t page, uint32_t prot)
{
    extern int vmm64_map_page(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
    extern uint64_t pmm64_alloc_page(void);
    extern void pmm64_free_page(uint64_t phys);
    extern uint64_t vmm64_phys_to_virt(uint64_t phys);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4_addr, uint64_t virt);
    extern void *memset(void *dst, int val, size_t n);
    extern int user_process_mem_charge_fault(uint64_t pages);
    extern void user_process_mem_uncharge(uint64_t pages);

    if (prot == 0) return -1;
    if (vmm64_virt_to_phys(pml4, page)) return 0;
    if (user_process_mem_charge_fault(1) != 0) return -1;
    uint64_t phys = pmm64_alloc_page();
    if (!phys) {
        user_process_mem_uncharge(1);
        return -1;
    }
    memset((void *)vmm64_phys_to_virt(phys), 0, 4096);
    if (vmm64_virt_to_phys(pml4, page)) {   /* 与另一线程并发缺页：让给先到者 */
        pmm64_free_page(phys);
        user_process_mem_uncharge(1);
        return 0;
    }
    uint64_t flags = 0x001ULL | 0x004ULL;   /* PRESENT | USER */
    if (prot & 2) flags |= 0x002ULL;        /* WRITABLE */
    if (!(prot & 4)) flags |= (1ULL << 63); /* NX */
    extern int vmm64_map_page_if_absent(uint64_t pml4_addr, uint64_t virt, uint64_t phys, uint64_t flags);
    int mrc = vmm64_map_page_if_absent(pml4, page, phys, flags);
    if (mrc != 0) {
        pmm64_free_page(phys);
        user_process_mem_uncharge(1);
        return mrc > 0 ? 0 : -1;   /* 已被并发缺页的同伴映射：正常返回重试指令 */
    }
    return 0;
}

/* C4: 文件私有映射缺页。按 fault 从文件加载一页到本进程私有物理页，
 * 不在 mmap 时整段预分配；超出文件末尾的部分保持零页。 */
static int mm64_lazy_private_file_page(uint64_t pml4, uint64_t page,
                                       const mm_vma_info_t *v)
{
    extern int vmm64_map_page_if_absent(uint64_t pml4_addr, uint64_t virt,
                                        uint64_t phys, uint64_t flags);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4_addr, uint64_t virt);
    extern int user_process_mem_charge_fault(uint64_t pages);
    extern void user_process_mem_uncharge(uint64_t pages);
    if (!v || v->prot == 0) return -1;
    if (vmm64_virt_to_phys(pml4, page)) return 0;
    int64_t foff = (int64_t)v->file_page_off + (int64_t)(page - v->start);
    if (user_process_mem_charge_fault(1) != 0) return -1;
    uint64_t phys = pmm64_alloc_page();
    if (!phys) {
        user_process_mem_uncharge(1);
        return -1;
    }
    uint8_t *kv = (uint8_t *)vmm64_phys_to_virt(phys);
    if (mm64_file_read_page((int)v->file_id, foff, v->file_size, kv) != 0) {
        pmm64_free_page(phys);
        user_process_mem_uncharge(1);
        return -1;
    }
    if (vmm64_virt_to_phys(pml4, page)) {
        pmm64_free_page(phys);
        user_process_mem_uncharge(1);
        return 0;
    }
    uint64_t flags = 0x001ULL | 0x004ULL;
    if (v->prot & 2) flags |= 0x002ULL;
    if (!(v->prot & 4)) flags |= (1ULL << 63);
    int mrc = vmm64_map_page_if_absent(pml4, page, phys, flags);
    if (mrc != 0) {
        pmm64_free_page(phys);
        user_process_mem_uncharge(1);
        return mrc > 0 ? 0 : -1;
    }
    return 0;
}

/* C4: 共享文件映射缺页。命中/建立全局文件页缓存，再以 PAGE_SHM 标记
 * 映射到当前进程；页缓存页归内核所有，不扣本进程配额、退出不归还。 */
static int mm64_lazy_shared_file_page(uint64_t pml4, uint64_t page,
                                      const mm_vma_info_t *v)
{
    extern int vmm64_map_page_if_absent(uint64_t pml4_addr, uint64_t virt,
                                        uint64_t phys, uint64_t flags);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4_addr, uint64_t virt);
    if (!v || v->prot == 0) return -1;
    if (vmm64_virt_to_phys(pml4, page)) return 0;
    int64_t foff = (int64_t)v->file_page_off + (int64_t)(page - v->start);
    if (foff < 0 || (uint64_t)foff >= (uint64_t)v->file_size) return -1;
    uint64_t phys = 0;
    if (mm_pcache_get_or_load((int)v->file_id, (uint64_t)foff,
                              v->file_size, &phys) != 0)
        return -1;
    uint64_t flags = 0x001ULL | 0x004ULL | 0x400ULL; /* PAGE_SHM: 缓存所有 */
    if (v->prot & 2) flags |= 0x002ULL;
    if (!(v->prot & 4)) flags |= (1ULL << 63);
    int mrc = vmm64_map_page_if_absent(pml4, page, phys, flags);
    return mrc == 0 ? 0 : (mrc > 0 ? 0 : -1);
}

static int mm64_lazy_vma_page(uint64_t pml4, uint64_t page,
                              const mm_vma_info_t *v)
{
    if (!v) return -1;
    if (v->kind == MM_VMA_KIND_FILE_PRIVATE) {
        g_mm_stats.fault_priv++;
        return mm64_lazy_private_file_page(pml4, page, v);
    }
    if (v->kind == MM_VMA_KIND_FILE_SHARED) {
        g_mm_stats.fault_shared++;
        return mm64_lazy_shared_file_page(pml4, page, v);
    }
    g_mm_stats.fault_anon++;
    return mm64_lazy_alloc_page(pml4, page, v->prot);
}

/* 用户态 #PF 入口（lib64.c）：只有非 present 的用户窗口地址才尝试按需分配。
 * 已换出页由调用方先走 swap-in；present 写故障走 COW；其余返回 -1 交由原终止路径。 */
int mm64_handle_user_fault(uint64_t pml4, uint64_t cr2, uint64_t err)
{
    if (!pml4 || (err & 1)) return -1;
    uint64_t page = cr2 & ~0xFFFULL;
    if (page < USER_WIN_BASE || page >= USER_WIN_END) return -1;

    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    mm_vma_info_t v;
    int found = mm_vma_lookup_locked(slot, page, &v);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    if (!found || v.prot == 0) return -1;
    if ((err & 2) && !(v.prot & 2)) return -1;    /* 写只读 VMA */
    if ((err & 16) && !(v.prot & 4)) return -1;   /* 取指无 PROT_EXEC */
    return mm64_lazy_vma_page(pml4, page, &v);
}

/* 内核访问用户内存前调用（user_access64.c / mlock）：确保该页 present。
 * 若页已换出则换入；若是未 touch 的 VMA 则按后端分配；其余仍按原路径失败。 */
int mm64_ensure_user_page(uint64_t pml4, uint64_t va, int write)
{
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4_addr, uint64_t virt);
    extern int vmm64_is_swapped(uint64_t pml4_addr, uint64_t virt);
    extern int vmm64_swap_in(uint64_t pml4_addr, uint64_t virt);

    if (!pml4) return -1;
    uint64_t page = va & ~0xFFFULL;
    if (page < USER_WIN_BASE || page >= USER_WIN_END) return -1;
    if (vmm64_virt_to_phys(pml4, page)) return 0;
    if (vmm64_is_swapped(pml4, page))
        return vmm64_swap_in(pml4, page) == 0 ? 0 : -1;

    int slot = mm64_cur_slot();
    if (!mm_vma_slot_ok(slot)) return -1;
    uint64_t lk = spinlock_lock_irqsave(&g_mmap_lock);
    mm_vma_info_t v;
    int found = mm_vma_lookup_locked(slot, page, &v);
    spinlock_unlock_irqrestore(&g_mmap_lock, lk);
    if (!found || v.prot == 0) return -1;
    if (write && !(v.prot & 2)) return -1;
    return mm64_lazy_vma_page(pml4, page, &v);
}

/* 调用方必须已持 g_mmap_lock。从单调 arena 划 bytes；成功即推进游标。 */
static uint64_t mm64_reserve_bump_locked(uint64_t bytes, int *is_hi_out)
{
    extern uint64_t user_process_mmap_heap(int hi);
    extern void user_process_set_mmap_heap(int hi, uint64_t v);
    uint64_t lo = user_process_mmap_heap(0);
    uint64_t hi = user_process_mmap_heap(1);
    uint64_t nat = user_process_mmap_heap(2);
    if (lo && lo + bytes > lo && lo + bytes <= USER_MMAP_LIMIT) {
        user_process_set_mmap_heap(0, lo + bytes);
        if (is_hi_out) *is_hi_out = 0;
        return lo;
    }
    if (hi && hi + bytes > hi && hi + bytes <= USER_MMAP_HI_LIMIT) {
        user_process_set_mmap_heap(1, hi + bytes);
        if (is_hi_out) *is_hi_out = 1;
        return hi;
    }
    if (nat && nat + bytes > nat && nat + bytes <= USER_MMAP_NAT_LIMIT) {
        user_process_set_mmap_heap(2, nat + bytes);
        if (is_hi_out) *is_hi_out = 2;
        return nat;
    }
    return 0;
}

/* 调用方必须已持 g_mmap_lock。优先复用空洞；空洞候选若其实仍有活 PTE
 * （旧竞态留下的坏账），丢弃该洞并继续找，不能把活映射当空闲发出去。 */
static uint64_t mm64_reserve_va_locked(uint64_t bytes, int *from_hole, int *is_hi_out)
{
    extern uint64_t user_process_mmap_hole_take(uint64_t, int *);
    extern uint64_t user_process_current_pml4(void);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
    uint64_t pml4 = user_process_current_pml4();
    int slot = mm64_cur_slot();
    for (int tries = 0; tries < 64; tries++) {
        int hi = 0;
        uint64_t va = user_process_mmap_hole_take(bytes, &hi);
        if (!va) break;
        int live = 0;
        if (pml4) {
            for (uint64_t v = va; v < va + bytes; v += 4096) {
                if (vmm64_virt_to_phys(pml4, v)) { live = 1; break; }
            }
        }
        if (!live && mm_vma_slot_ok(slot) &&
            mm_vma_overlaps_locked(slot, va, va + bytes)) live = 1;
        if (!live) {
            *from_hole = 1;
            *is_hi_out = hi;
            return va;
        }
    }
    *from_hole = 0;
    return mm64_reserve_bump_locked(bytes, is_hi_out);
}

static void mm64_note_explicit_map(uint64_t start, uint64_t end)
{
    extern uint64_t user_process_mmap_heap(int hi);
    extern void user_process_set_mmap_heap(int hi, uint64_t v);
    extern void user_process_mmap_hole_remove(uint64_t, uint64_t);
    uint64_t flags = spinlock_lock_irqsave(&g_mmap_lock);
    user_process_mmap_hole_remove(start, end);
    uint64_t lo = user_process_mmap_heap(0);
    if (end > lo) {
        uint64_t nv = (end <= USER_MMAP_LIMIT) ? end : USER_MMAP_LIMIT;
        if (nv > lo) user_process_set_mmap_heap(0, nv);
    }
    if (start >= USER_MMAP_HI_BASE && start < USER_MMAP_HI_LIMIT) {
        uint64_t hi = user_process_mmap_heap(1);
        if (end > hi) {
            uint64_t nv = (end <= USER_MMAP_HI_LIMIT) ? end : USER_MMAP_HI_LIMIT;
            if (nv > hi) user_process_set_mmap_heap(1, nv);
        }
    }
    uint64_t nat = user_process_mmap_heap(2);
    if (nat && start >= USER_MMAP_NAT_BASE && start < USER_MMAP_NAT_LIMIT) {
        if (end > nat) {
            uint64_t nv = (end <= USER_MMAP_NAT_LIMIT) ? end : USER_MMAP_NAT_LIMIT;
            if (nv > nat) user_process_set_mmap_heap(2, nv);
        }
    }
    spinlock_unlock_irqrestore(&g_mmap_lock, flags);
}

static void mm64_release_va_range(uint64_t start, uint64_t end)
{
    extern void user_process_mmap_hole_add(uint64_t, uint64_t);
    if (start >= end) return;
    uint64_t flags = spinlock_lock_irqsave(&g_mmap_lock);
    user_process_mmap_hole_add(start, end);
    spinlock_unlock_irqrestore(&g_mmap_lock, flags);
}

/* SysV shm shmdt 归还段 VA 区间（与 mmap/munmap 共用空洞管理）。 */
void mm64_free_user_va(uint64_t start, uint64_t end)
{
    mm64_release_va_range(start, end);
}

/* K0: 为共享内存段从 mmap arena 划一段未映射 VA。
 * 与 sys_mmap 相同的低区优先/高区补充策略；调用方负责逐页建 PTE。
 * 返回 0 对齐 VA，失败返回 -1。 */
int64_t mm64_alloc_user_va(uint64_t length)
{
    if (length == 0 || length > USER_WIN_END - USER_WIN_BASE) return -1;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || bytes > USER_WIN_END - USER_WIN_BASE) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_mmap_lock);
    int hi = 0;
    uint64_t va = mm64_reserve_bump_locked(bytes, &hi);
    if (va && (!user_va_range_ok(va, va + bytes) || user_va_is_reserved(va, va + bytes))) va = 0;
    spinlock_unlock_irqrestore(&g_mmap_lock, flags);
    return va ? (int64_t)va : -1;
}

/* sys_mmap: 匿名页分配, 尊重 prot 权限
 * prot: PROT_READ=1, PROT_WRITE=2, PROT_EXEC=4
 */
/* H2: 内核内部专用物理区间映射 helper。
 *
 * 用户态永远不能通过 SYS_MMAP 的 MAP_PHYS 进入这里；只有内核自己确认过的
 * 设备区间（/dev/fb0 的 LFB、SYS_FB_ACQUIRE 的后台缓冲/显存）才能调用。
 * 保留原 MAP_PHYS 的边界：字节数上限、物理地址回绕、用户 VA 窗口与保留区
 * 检查、PTE NX 恒置、借用页标记（退出/munmap 不归还 PMM）、不 charge 配额。 */
int64_t mm64_map_phys_internal(uint64_t phys_addr, uint64_t length, int prot)
{
    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    uint64_t phys = phys_addr & ~0xFFFULL;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || bytes > USER_MMAP_LIMIT - USER_MMAP_BASE) return -1;
    if (phys + bytes < phys) return -1;              /* 物理地址回绕 */

    int hi_arena = 0;
    uint64_t lkflags = spinlock_lock_irqsave(&g_mmap_lock);
    uint64_t virt = mm64_reserve_bump_locked(bytes, &hi_arena);
    spinlock_unlock_irqrestore(&g_mmap_lock, lkflags);
    if (!virt) return -1;
    if (!user_va_range_ok(virt, virt + bytes)) {
        mm64_release_va_range(virt, virt + bytes);
        return -1;
    }
    if (user_va_is_reserved(virt, virt + bytes)) {
        mm64_release_va_range(virt, virt + bytes);
        return -1;
    }

    /* 权限: 只按 prot 给 READ/WRITE; MMIO 必须 NX(不可执行),
     * 即使调用方传 PROT_EXEC 也不清 NX —— 可执行 MMIO 没有任何正当用途,
     * 只会把设备窗口变成跳转目标。 */
    uint64_t pte_flags = 0x001 | 0x004;  /* PRESENT | USER */
    if (prot & 2) pte_flags |= 0x002;
    pte_flags |= (1ULL << 63);           /* NX 恒置 */
    /* 借用物理页标记：这些页帧不属于本地址空间；munmap/进程退出/换出只拆 PTE，
     * 绝不能归还 PMM。 */
    pte_flags |= 0x800ULL;               /* PTE_BORROWED (bit11) */

    uint64_t done = 0;
    for (; done < bytes; done += 4096) {
        if (vmm64_map_page(pml4, virt + done, phys + done, pte_flags) != 0) {
            /* 半途失败: 撤掉已建的那几页, 不留半个映射 */
            for (uint64_t back = 0; back < done; back += 4096)
                vmm64_unmap_page(pml4, virt + back);
            mm64_release_va_range(virt, virt + bytes);
            return -1;
        }
    }
    return (int64_t)virt;
}

 /* S3c-2b: 在已预留的用户 VA 区间上映射内核确认的物理页（FB 后台缓冲重映射）。
 * 调用方负责提前通过 mm64_alloc_user_va 预留容量，并先拆掉该区间的旧 PTE；
 * 这里只建 PTE，不推进 arena，也不归还物理页（BORROWED 语义与上面一致）。 */
int64_t mm64_map_phys_internal_at(uint64_t virt, uint64_t phys_addr,
                                  uint64_t length, int prot)
{
    extern uint64_t user_process_current_pml4(void);
    extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
    extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    uint64_t phys = phys_addr & ~0xFFFULL;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (bytes == 0 || (virt & 0xFFFULL) || virt >= USER_WIN_END ||
        virt + bytes < virt || virt + bytes > USER_WIN_END)
        return -1;
    if (phys + bytes < phys) return -1;
    if (bytes > USER_MMAP_LIMIT - USER_MMAP_BASE) return -1;

    uint64_t pte_flags = 0x001 | 0x004;
    if (prot & 2) pte_flags |= 0x002;
    pte_flags |= (1ULL << 63);
    pte_flags |= 0x800ULL;

    uint64_t done = 0;
    for (; done < bytes; done += 4096) {
        if (vmm64_map_page(pml4, virt + done, phys + done, pte_flags) != 0) {
            for (uint64_t back = 0; back < done; back += 4096)
                vmm64_unmap_page(pml4, virt + back);
            return -1;
        }
    }
    return (int64_t)virt;
}

 int64_t sys_mmap(uint64_t addr, uint64_t length, int prot, int flags, int fd, int64_t off)
{
    if (length == 0) return 0;
    /* 长度上限：整个窗口最多 1GB；同时避免 length+4095 溢出 */
    if (length > USER_WIN_END - USER_WIN_BASE) return -1;

    /* H2: 用户态传自定义 MAP_PHYS 一律拒绝并记能力审计。任意物理页映射会
     * 直接绕过地址空间隔离；合法显示路径必须走 /dev/fb0 或 SYS_FB_ACQUIRE
     * 内部 helper（mm64_map_phys_internal），不再复用用户可见 flag。 */
    if (flags & MAP_PHYS) {
        extern void cap_audit_record(int domain_id, int handle_idx,
                                     uint32_t required_rights, uint8_t reason);
        extern int user_process_get_current_pid(void);
        int pid = user_process_get_current_pid();
        cap_audit_record(pid > 0 ? pid : 0, -1,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE,
                         CAP_DENY_RAW_MEM);
        return -7;                                   /* HEPU_EPERM */
    }

    extern uint64_t user_process_current_pml4(void);
    extern uint64_t pmm64_alloc_page(void);
    extern void pmm64_free_page(uint64_t phys);
    extern uint64_t vmm64_phys_to_virt(uint64_t phys);
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
    extern uint64_t user_process_mem_charge(uint64_t pages);
    extern void user_process_mem_uncharge(uint64_t pages);
    extern uint64_t user_process_mmap_heap(int hi);
    extern void user_process_set_mmap_heap(int hi, uint64_t v);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;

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
             * 映射进用户态。H2 起走显式内部 helper（不再复用用户态 MAP_PHYS
             * flag）；不 charge 物理页配额。映射时取前台所有权，内核合成器
             * 停止提交，用户程序直写显存。 */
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
                    /* H2 范围校验：offset 必须页对齐且 [off, off+length) 完整落在
                     * 帧缓冲区间内，不能借 /dev/fb0 越界映射到相邻物理页。 */
                    if (off < 0 || length == 0 || length > total ||
                        ((uint64_t)off & 0xFFFULL) || (uint64_t)off >= total ||
                        (uint64_t)off > total - length)
                        return -1;
                    int pid = user_process_get_current_pid();
                    int first = (pid > 0 && desk_fb_owner_pid() != pid);
                    if (pid > 0 && desk_fb_owner_acquire(pid) != 0) return -16;
                    /* M2-03: 第一次拿到前台的进程先看到一块黑屏。以前不清场，
                     * 上一帧的桌面像素会留在没人重绘的区域（标题栏残影就是这么来的）。 */
                    if (first) gfx64_fb_clear(0);
                    return mm64_map_phys_internal(d->phys + (uint64_t)off,
                                                  length, prot);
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
    uint64_t aligned = 0;
    uint64_t end;
    uint64_t map_addr;
    int from_hole = 0;
    int auto_va = 0;
    int fixed_req = (flags & MAP_FIXED_) != 0;
    int noreplace = (flags & MAP_FIXED_NOREPLACE_) != 0;
    if (addr) {
        aligned = addr & ~0xFFFULL;
        map_addr = addr;               /* 保留未对齐的原始地址，文件偏移要用它换算 */
        if (aligned + bytes < aligned ||
            !user_va_range_ok(aligned, aligned + bytes) ||
            user_va_is_reserved(aligned, aligned + bytes)) {
            if (fixed_req || noreplace) return -1;
            addr = 0;                  /* 纯 hint 落在保留/越界区：忽略 hint */
        }
    }
    if (addr) {
        /* H2: 先看目标区间有没有活 PTE。
         *  - MAP_FIXED_NOREPLACE 撞上活映射 → EEXIST，一个字节都不能动；
         *  - 普通 addr 只是提示，撞上就忽略提示走自动分配；
         *  - MAP_FIXED 才是真替换，必须逐页回收旧物理页并解除旧映射。 */
        int live = mm64_vma_overlaps_current(aligned, aligned + bytes);
        if (!live) {
            for (uint64_t v = aligned; v < aligned + bytes; v += 4096) {
                if (vmm64_virt_to_phys(pml4, v)) { live = 1; break; }
            }
        }
        if (noreplace && live)
            return -17;                                 /* EEXIST */
        if (!fixed_req && !noreplace && live)
            addr = 0;
        if (addr && fixed_req && !noreplace) {
            uint64_t old_freed = 0;
            extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
            extern int vmm64_get_page_flags(uint64_t pml4, uint64_t virt,
                                            uint64_t *out_flags);
            (void)mm64_file_flush_current_range(aligned, aligned + bytes);
            for (uint64_t v = aligned; v < aligned + bytes; v += 4096) {
                uint64_t oldp = vmm64_virt_to_phys(pml4, v);
                if (!oldp) continue;
                uint64_t oldf = 0;
                int have_f = (vmm64_get_page_flags(pml4, v, &oldf) == 0);
                vmm64_unmap_page(pml4, v);
                /* 借用页/共享页缓存页不归本进程，不能释放也不能扣配额。 */
                if (have_f && (oldf & (0x800ULL | 0x400ULL))) continue;
                pmm64_free_page(oldp & ~0xFFFULL);
                old_freed++;
            }
            if (old_freed) user_process_mem_uncharge(old_freed);
        }
    }
    if (!addr) {
        /* 内核分配的匿名区：先复用 munmap 回收的空洞（M5-00），
         * 没有合适空洞再低区优先、放不下换高位补充 arena，两个游标只向前推进。
         * 选地址 + 改空洞/游标在同一临界区里完成，防止并发 mmap 拿到同一段 VA。 */
        int is_hi = 0;
        uint64_t lkflags = spinlock_lock_irqsave(&g_mmap_lock);
        aligned = mm64_reserve_va_locked(bytes, &from_hole, &is_hi);
        spinlock_unlock_irqrestore(&g_mmap_lock, lkflags);
        if (!aligned) return -12; /* ENOMEM */
        map_addr = aligned;
        auto_va = 1;
        if (!user_va_range_ok(aligned, aligned + bytes) ||
            aligned + bytes > USER_MMAP_HI_LIMIT) {
            mm64_release_va_range(aligned, aligned + bytes);
            return -12;
        }
    }
    end = aligned + bytes;
    /* C4: 匿名与文件映射都只登记 VMA、不预分配物理页；首次访问在 #PF
     * 按 VMA 后端加载（匿名清零 / 文件私有页 / 共享页缓存）。 */
    if (file_backed) {
        int64_t file_off0 = off + ((int64_t)aligned - (int64_t)map_addr);
        if (file_off0 < 0) {
            if (auto_va) mm64_release_va_range(aligned, end);
            return -1;
        }
        int shared = (flags & 0x01) != 0;   /* MAP_SHARED / MAP_SHARED_VALIDATE */
        if (mm64_vma_register_file(aligned, end, (uint32_t)(prot & 7), shared,
                                   fpath, file_size, (uint64_t)file_off0) != 0) {
            if (auto_va) mm64_release_va_range(aligned, end);
            return -12;
        }
        { static int logged; if (logged++ < 8)
            vga_printf("[MM-FILE] %s fd=%d off=%llu len=%u -> va=%llx\n",
                       shared ? "SHARED" : "PRIVATE", fd,
                       (unsigned long long)file_off0, (unsigned)length,
                       (unsigned long long)aligned); }
    } else {
        if (mm64_vma_register_range(aligned, end, (uint32_t)(prot & 7)) != 0) {
            if (auto_va) mm64_release_va_range(aligned, end);
            return -12;
        }
    }
    if (!auto_va) {
        /* 显式映射占用了某段虚拟区间：切走空洞并推进对应 arena 游标，
         * 避免后续匿名 mmap 复用覆盖。已在锁内完成。 */
        mm64_note_explicit_map(aligned, end);
    }
    { extern void user_process_heartbeat(void); user_process_heartbeat(); }
    return (int64_t)aligned;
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
    extern int vmm64_get_page_flags(uint64_t pml4, uint64_t virt,
                                    uint64_t *out_flags);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return -1;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (!user_va_range_ok(start, start + bytes)) return -1;
    uint64_t end = start + bytes;
    /* C4: 共享文件页在解除映射前先写回，保证 munmap 后文件内容保留。 */
    (void)mm64_file_flush_current_range(start, end);
    /* S1: 先移除/切分 VMA；表满导致失败时不破坏任何页表。 */
    if (mm64_vma_trim_range(start, end) != 0) return -12;
    uint64_t freed = 0;
    for (uint64_t v = start; v < end; v += 4096) {
        /* P1: 真实回收物理页，并同步域内存计数；MAP_PHYS 借用页、共享页缓存页只拆映射。 */
        uint64_t phys = vmm64_virt_to_phys(pml4, v);
        uint64_t pflags = 0;
        int have_f = phys && (vmm64_get_page_flags(pml4, v, &pflags) == 0);
        vmm64_unmap_page(pml4, v);
        if (phys && !(have_f && (pflags & (0x800ULL | 0x400ULL)))) {
            pmm64_free_page(phys & ~0xFFFULL);
            freed++;
        }
    }
    if (freed) user_process_mem_uncharge(freed);
    /* M5-00: 归还虚拟区间，供后续匿名 mmap 复用（否则单调游标最终耗尽）
     * 与 mmap 选地址/切洞共用同一把锁，避免空洞表并发读写。 */
    {
        extern void user_process_mmap_hole_add(uint64_t, uint64_t);
        uint64_t lkflags = spinlock_lock_irqsave(&g_mmap_lock);
        user_process_mmap_hole_add(start, end);
        spinlock_unlock_irqrestore(&g_mmap_lock, lkflags);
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
    int prot = 1;                         /* PROT_READ */
    if (vmm64_get_page_flags(pml4, old_addr, &old_flags) == 0) {
        if (old_flags & 0x002) prot |= 2;     /* PAGE_WRITABLE */
        if (!(old_flags & (1ULL << 63))) prot |= 4;  /* 可执行 */
    } else {
        uint32_t vp = 0;
        if (!mm64_vma_query_range(old_addr, old_addr + 0x1000, &vp)) return -14;
        prot = (int)(vp & 7);
    }

    /* 原地收缩，或等长原地返回。 */
    if (new_bytes <= old_bytes &&
        (!(flags & MREMAP_FIXED) || new_addr == old_addr)) {
        if (new_bytes < old_bytes) {
            (void)mm64_file_flush_current_range(old_addr + new_bytes, old_addr + old_bytes);
            if (mm64_vma_trim_range(old_addr + new_bytes, old_addr + old_bytes) != 0)
                return -12;
        }
        uint64_t freed = 0;
        for (uint64_t v = old_addr + new_bytes; v < old_addr + old_bytes; v += 0x1000) {
            uint64_t phys = vmm64_virt_to_phys(pml4, v);
            uint64_t pflags = 0;
            int have_f = phys && (vmm64_get_page_flags(pml4, v, &pflags) == 0);
            vmm64_unmap_page(pml4, v);
            if (phys && !(have_f && (pflags & (0x800ULL | 0x400ULL)))) {
                pmm64_free_page(phys & ~0xFFFULL);
                freed++;
            }
        }
        if (freed) user_process_mem_uncharge(freed);
        /* 收缩释放出来的尾部 VA 必须归还空洞表：以前只 unmap 不记账，
         * 大量 realloc 收缩会在 bump arena 中间留下不可复用的 VA 洞，
         * 最终 255MB 高位 arena 耗尽、pthread_create 报 ENOMEM(0xc)。 */
        if (old_addr + new_bytes < old_addr + old_bytes)
            mm64_release_va_range(old_addr + new_bytes, old_addr + old_bytes);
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
    extern uint64_t vmm64_virt_to_phys(uint64_t pml4, uint64_t virt);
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
    /* S1: 整个范围必须已映射（已 present 或由匿名 VMA 覆盖）；未映射仍拒绝。 */
    if (!mm64_user_range_mapped(start, bytes)) return -1;
    if (mm64_vma_protect_range(start, end, (uint32_t)prot & 7) != 0) return -12;
    for (uint64_t v = start; v < end; v += 0x1000) {
        uint64_t phys = vmm64_virt_to_phys(pml4, v);
        if (phys) {
            if (vmm64_protect_page(pml4, v, (uint64_t)prot) != 0) return -1;
        } else {
            /* 未 touch 的匿名页没有 PTE，权限已记在 VMA，缺页时按新 prot 建表。 */
            uint32_t vp = 0;
            if (!mm64_vma_query_range(v, v + 0x1000, &vp)) return -1;
        }
    }
    return 0;
}


/* C4: msync(2)。MS_ASYNC/MS_INVALIDATE/MS_SYNC 都做同步写回（最保守且
 * 保证 msync 返回后文件内容可见）；只处理当前进程 VMA 中的共享文件映射。 */
int64_t sys_msync(uint64_t addr, uint64_t length, int flags)
{
    if (flags & ~(1 | 2 | 4)) return -22;
    if (length == 0) return 0;
    if (length > USER_WIN_END - USER_WIN_BASE) return -22;
    uint64_t start = addr & ~0xFFFULL;
    uint64_t bytes = (length + 0xFFFULL) & ~0xFFFULL;
    if (!user_va_range_ok(start, start + bytes)) return -22;
    return mm64_file_flush_current_range(start, start + bytes);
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
    if (!mm64_user_range_mapped(start, bytes)) return -12;

    for (uint64_t v = start; v < start + bytes; v += 0x1000) {
        if (!vmm64_page_present(pml4, v)) {
            /* S1: mlock 语义要求页面驻留，未 touch 的匿名页先按需分配。 */
            if (mm64_ensure_user_page(pml4, v, 0) != 0) return -12;
        }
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
