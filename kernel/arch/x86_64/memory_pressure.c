/* ============================================================================
 * 赫普OS 64位 - 内存压力管理（P1, V0.13.51）
 * 统一视图: 物理内存 + 内核堆(KHEAP) + 块缓存
 * 低内存响应: 优先回收块缓存（可回收数据页）
 * 压力等级: 0=正常 1=低(物理free<64MB) 2=紧急(free<32MB 或 KHEAP失败累计)
 * ========================================================================== */
#include <stdint.h>
#include "include/vmm64_swap.h"

#define MEM_LOW_THRESHOLD     (64u * 1024 * 1024)  /* 低内存阈值 */
#define MEM_CRITICAL_THRESHOLD (32u * 1024 * 1024)  /* 紧急阈值 */

typedef struct {
    uint64_t phys_total;       /* 物理内存总字节 */
    uint64_t phys_used;
    uint64_t phys_free;
    uint64_t kheap_total;      /* 内核堆 */
    uint64_t kheap_used;
    uint64_t kheap_peak;
    uint64_t cache_bytes;      /* 块缓存占用(数据页) */
    int      cache_slots_used;
    int      pressure_level;   /* 0/1/2 */
    uint64_t reclaim_count;    /* 累计回收次数 */
} mem_pressure_stats_t;

extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
extern void kheap64_get_stats(uint64_t *total, uint64_t *used,
                              uint64_t *free, uint64_t *alloc_count,
                              uint64_t *free_count);
extern void ext2_cache_get_stats(uint32_t *hits, uint32_t *misses);
extern void ext2_cache_flush_all(void);

int mem_pressure_reclaim_user_range_stats(uint64_t pml4, uint64_t start,
                                          uint64_t end, uint32_t max_pages,
                                          vmm64_swap_stats_t *out);

static uint64_t g_reclaim_count = 0;
static uint64_t g_swapout_count = 0;
static uint64_t g_swapout_fail_count = 0;
static uint64_t g_swapout_slot_full_count = 0;
static uint64_t g_swapout_skipped_count = 0;
static int g_slot_full_latched = 0;
static uint64_t g_pressure_cursor = 0;

/* 压力扫描只覆盖匿名 mmap + brk 堆区，不主动换出代码/栈页。
 * 0x64000000 是 USER_MMAP_BASE，0x70000000 覆盖 USER_BRK_LIMIT 之后的余量。 */
#define MEM_SCAN_BASE 0x64000000ULL
#define MEM_SCAN_END  0x70000000ULL

/* 收集内存压力统计 */
void mem_pressure_collect(mem_pressure_stats_t *st)
{
    uint64_t total = 0, used = 0, free = 0;
    uint64_t kt = 0, ku = 0, kf = 0, ac = 0, fc = 0;
    uint32_t hits = 0, misses = 0;

    pmm64_get_stats(&total, &used, &free);
    kheap64_get_stats(&kt, &ku, &kf, &ac, &fc);
    ext2_cache_get_stats(&hits, &misses);

    st->phys_total = total;
    st->phys_used = used;
    st->phys_free = free;
    st->kheap_total = kt;
    st->kheap_used = ku;
    st->kheap_peak = ku;
    /* 块缓存占用: 已用槽数 x 4KB（数据页动态分配） */
    st->cache_bytes = 0;
    st->cache_slots_used = 0;
    extern int ext2_cache_used_count(void);
    st->cache_slots_used = ext2_cache_used_count();
    st->cache_bytes = (uint64_t)st->cache_slots_used * 4096;

    if (free < MEM_CRITICAL_THRESHOLD) {
        st->pressure_level = 2;
    } else if (free < MEM_LOW_THRESHOLD) {
        st->pressure_level = 1;
    } else {
        st->pressure_level = 0;
    }
    st->reclaim_count = g_reclaim_count;
}

/* 回收块缓存（低内存响应第一步） */
void mem_pressure_reclaim_cache(void)
{
    extern int ext2_cache_used_count(void);
    ext2_cache_flush_all();
    g_reclaim_count++;
}

/* P1-4: 压力等级触发用户页换出。只在当前用户页表里挑选私有、未锁定、
 * 非 COW 的页；一次最多 16（低）/64（紧急）页，避免主循环被大量 ext2
 * 写放大拖死。返回实际换出页数。 */
int mem_pressure_reclaim_user_range(uint64_t pml4, uint64_t start,
                                    uint64_t len, uint32_t max_pages)
{
    vmm64_swap_stats_t st;
    if (mem_pressure_reclaim_user_range_stats(pml4, start, start + len,
                                              max_pages, &st) != 0)
        return -1;
    return (int)st.swapped;
}

/* 带统计的换出入口；mm64_pageout_range 与压力 tick 共用同一段扫描逻辑。 */
int mem_pressure_reclaim_user_range_stats(uint64_t pml4, uint64_t start,
                                          uint64_t end, uint32_t max_pages,
                                          vmm64_swap_stats_t *out)
{
    extern int vmm64_swap_out_range_stats(uint64_t pml4, uint64_t start,
                                          uint64_t end, uint32_t max_pages,
                                          vmm64_swap_stats_t *stats);
    extern void user_process_mem_uncharge(uint64_t pages);
    if (!pml4 || !out) return -1;
    int rc = vmm64_swap_out_range_stats(pml4, start, end, max_pages, out);
    if (rc != 0) return rc;

    if (out->swapped) {
        user_process_mem_uncharge((uint64_t)out->swapped);
        g_swapout_count += (uint64_t)out->swapped;
    }
    g_swapout_fail_count += out->failed;
    g_swapout_skipped_count += out->skipped;
    if (out->slot_full) {
        if (!g_slot_full_latched) {
            g_swapout_slot_full_count++;
            g_slot_full_latched = 1;
        }
    } else {
        g_slot_full_latched = 0;
    }
    return 0;
}

int mem_pressure_reclaim_user_pages(uint32_t max_pages)
{
    extern uint64_t user_process_current_pml4(void);
    extern int swap64_get_stats(uint32_t *used, uint32_t *total);
    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) return 0;

    /* swap 已满时不要再扫 176MB 的页表；只记录一次槽满，等有槽释放后恢复。 */
    uint32_t used = 0, total = 0;
    if (swap64_get_stats(&used, &total) == 0 && total && used >= total) {
        if (!g_slot_full_latched) {
            g_swapout_slot_full_count++;
            g_slot_full_latched = 1;
        }
        return 0;
    }

    if (g_pressure_cursor < MEM_SCAN_BASE || g_pressure_cursor >= MEM_SCAN_END)
        g_pressure_cursor = MEM_SCAN_BASE;

    vmm64_swap_stats_t st;
    int rc = mem_pressure_reclaim_user_range_stats(pml4, g_pressure_cursor,
                                                   MEM_SCAN_END, max_pages, &st);
    if (rc != 0) return 0;

    g_pressure_cursor = st.next;
    if (g_pressure_cursor >= MEM_SCAN_END) g_pressure_cursor = MEM_SCAN_BASE;
    return (int)st.swapped;
}

/* 内存压力检查: 低内存时先回收缓存，再按压力等级换出用户页。
 * 多次 tick 会持续推进，直到 free 回到阈值以上或 swap 满。 */
void mem_pressure_tick(void)
{
    mem_pressure_stats_t st;
    mem_pressure_collect(&st);
    static int last_level = -1;
    if (st.pressure_level != last_level) {
        extern void vga_printf(const char *fmt, ...);
        /* 一行必须整体原子：level= 和数值若分两次 vga_puts，
         * 另一颗核的用户 stdout 会插进中间，实测门禁里出现
         * `[MEMPRESS] level=P0x0` 把 forktest 的 PARENT 输出撕开。 */
        vga_printf("[MEMPRESS] level=0x%llx free=0x%llx\n",
                   (unsigned long long)st.pressure_level,
                   (unsigned long long)st.phys_free);
        last_level = st.pressure_level;
    }
    if (st.pressure_level >= 1) {
        if (st.cache_slots_used > 0) {
            mem_pressure_reclaim_cache();
        }
        uint32_t max_pages = (st.pressure_level >= 2) ? 64u : 16u;
        int swapped = mem_pressure_reclaim_user_pages(max_pages);
        if (swapped > 0) {
            extern void vga_printf(const char *fmt, ...);
            vga_printf("[MEMPRESS] swapout=0x%llx fail=0x%llx slotfull=0x%llx\n",
                       (unsigned long long)swapped,
                       (unsigned long long)g_swapout_fail_count,
                       (unsigned long long)g_swapout_slot_full_count);
            mem_pressure_collect(&st);
        }
    }
}

/* 供 shell/meminfo 展示（避免把 swap 计数塞进 mps_t 破坏既有手工布局）。 */
uint64_t mem_pressure_swapout_count(void) { return g_swapout_count; }
uint64_t mem_pressure_swapout_fail_count(void) { return g_swapout_fail_count; }
uint64_t mem_pressure_slot_full_count(void) { return g_swapout_slot_full_count; }
uint64_t mem_pressure_skipped_count(void) { return g_swapout_skipped_count; }
uint64_t mem_pressure_scan_cursor(void) { return g_pressure_cursor; }
int mem_pressure_level(void)
{
    mem_pressure_stats_t st;
    mem_pressure_collect(&st);
    return st.pressure_level;
}
