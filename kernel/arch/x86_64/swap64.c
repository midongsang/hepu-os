/* ============================================================================
 * 赫普OS 64位 - 交换区 (Swap) V0.13.59
 * - 槽位位图管理(页粒度 4096B)
 * - 后端: /rootfs/swap.hepu ext2 文件(懒扩展, 只写实际使用的页)
 * - 配合 vmm64 页换出原语: 内存压力时页面落盘换出
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include "swap64.h"

#define SWAP_FILE "/swap.hepu"

static int g_swap_inited = 0;
static uint32_t g_swap_map[(SWAP_MAX_PAGES + 31) / 32];  /* 槽位图: 1=已用 */
static uint32_t g_swap_used = 0;
static volatile uint32_t g_swap_lock = 0;

#ifdef HEPU_SWAP_DEBUG
int swap64_read(int slot, uint8_t *page);
/* SWAP-01 定位：记录每个槽最后一次写入的首/尾 qword，读回不一致时打印。 */
static uint32_t g_slot_valid[(SWAP_MAX_PAGES + 31) / 32];
static uint64_t g_slot_q0[SWAP_MAX_PAGES];
static uint64_t g_slot_q511[SWAP_MAX_PAGES];
static uint64_t g_slot_q1[SWAP_MAX_PAGES];
static uint64_t g_slot_q64[SWAP_MAX_PAGES];
#endif

static void swap64_lock(void)
{
    while (__sync_lock_test_and_set(&g_swap_lock, 1)) {
        __asm__ volatile("pause");
    }
}
static void swap64_unlock(void) { __sync_lock_release(&g_swap_lock); }

extern void *memset(void *dst, int val, unsigned long n);
extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);

extern int ext2_64_write_file_offset(const char *path, const uint8_t *data,
                                     uint32_t size, uint32_t offset);
extern int ext2_64_read_file_offset(const char *path, uint8_t *buffer,
                                    uint32_t max_size, uint32_t offset);
extern uint32_t ext2_64_lookup(const char *path);

/* 初始化(懒): 建 swap 文件(若不存在) */
int swap64_init(void)
{
    if (g_swap_inited) return 0;

    memset(g_swap_map, 0, sizeof(g_swap_map));
    g_swap_used = 0;

    /* 检查文件是否存在 */
    if (ext2_64_lookup(SWAP_FILE) == 0) {
        extern int ext2_64_create_file(const char *p);
        int rc = ext2_64_create_file(SWAP_FILE);
        if (rc != 0) {
            vga_puts("[SWAP] create file failed\n");
            return -1;
        }
        vga_puts("[SWAP] swap file created\n");
    }

    g_swap_inited = 1;
    vga_puts("[SWAP] ready (2MB, 512 slots)\n");
    return 0;
}

/* 分配槽 */
int swap64_alloc_slot(void)
{
    if (!g_swap_inited && swap64_init() != 0) return -1;

    swap64_lock();
    for (uint32_t i = 0; i < SWAP_MAX_PAGES; i++) {
        if (!(g_swap_map[i / 32] & (1u << (i % 32)))) {
            g_swap_map[i / 32] |= (1u << (i % 32));
            g_swap_used++;
            swap64_unlock();
            return (int)i;
        }
    }
    swap64_unlock();
    return -1;  /* swap 满 */
}

/* 释放槽 */
int swap64_free_slot(int slot)
{
    if (!g_swap_inited || slot < 0 || slot >= SWAP_MAX_PAGES) return -1;
    swap64_lock();
    if (!(g_swap_map[slot / 32] & (1u << (slot % 32)))) {
        swap64_unlock();
        return -1;
    }
    g_swap_map[slot / 32] &= ~(1u << (slot % 32));
    g_swap_used--;
#ifdef HEPU_SWAP_DEBUG
    g_slot_valid[slot / 32] &= ~(1u << (slot % 32));
#endif
    swap64_unlock();
    return 0;
}

/* 写一页到槽 */
int swap64_write(int slot, const uint8_t *page)
{
    if (!g_swap_inited || slot < 0 || slot >= SWAP_MAX_PAGES) return -1;
    if (!page) return -1;

    uint32_t file_off = (uint32_t)slot * SWAP_PAGE_SIZE;
    int r = ext2_64_write_file_offset(SWAP_FILE, page, SWAP_PAGE_SIZE, file_off);
#ifdef HEPU_SWAP_DEBUG
    if (r == SWAP_PAGE_SIZE) {
        const uint64_t *q = (const uint64_t *)page;
        g_slot_q0[slot] = q[0];
        g_slot_q1[slot] = q[1];
        g_slot_q64[slot] = q[64];
        g_slot_q511[slot] = q[511];
        g_slot_valid[slot / 32] |= (1u << (slot % 32));
    }
#endif
    return (r == SWAP_PAGE_SIZE) ? 0 : -1;   /* 归一化为0=成功 */
}

/* 从槽读一页 */
int swap64_read(int slot, uint8_t *page)
{
    if (!g_swap_inited || slot < 0 || slot >= SWAP_MAX_PAGES) return -1;
    if (!page) return -1;

    uint32_t file_off = (uint32_t)slot * SWAP_PAGE_SIZE;
    int r = ext2_64_read_file_offset(SWAP_FILE, page, SWAP_PAGE_SIZE, file_off);
#ifdef HEPU_SWAP_DEBUG
    if (r == SWAP_PAGE_SIZE && (g_slot_valid[slot / 32] & (1u << (slot % 32)))) {
        const uint64_t *q = (const uint64_t *)page;
        if (q[0] != g_slot_q0[slot] || q[511] != g_slot_q511[slot]) {
            vga_puts("[SWAPDBG] slot=0x");
            vga_put_hex((uint64_t)slot);
            vga_puts(" wrote_q0=0x");
            vga_put_hex(g_slot_q0[slot]);
            vga_puts(" wrote_q511=0x");
            vga_put_hex(g_slot_q511[slot]);
            vga_puts(" wrote_q1=0x");
            vga_put_hex(g_slot_q1[slot]);
            vga_puts(" wrote_q64=0x");
            vga_put_hex(g_slot_q64[slot]);
            vga_puts(" read_q0=0x");
            vga_put_hex(q[0]);
            vga_puts(" read_q1=0x");
            vga_put_hex(q[1]);
            vga_puts(" read_q64=0x");
            vga_put_hex(q[64]);
            vga_puts(" read_q511=0x");
            vga_put_hex(q[511]);
            vga_puts("\n");
        }
    }
#endif
    return (r == SWAP_PAGE_SIZE) ? 0 : -1;
}

/* 统计 */
int swap64_get_stats(uint32_t *used, uint32_t *total)
{
    if (!g_swap_inited && swap64_init() != 0) return -1;
    if (used) *used = g_swap_used;
    if (total) *total = SWAP_MAX_PAGES;
    return 0;
}
