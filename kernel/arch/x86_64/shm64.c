/* K0: 64 位最小跨进程共享内存段。
 *
 * 设计取舍（见 docs/design/K0_USER_DESKTOP_PROTOCOL.md）:
 *   - 64 位 SYS_MMAP 只有匿名私有页与 MAP_PHYS，没有共享匿名映射；
 *     64 位 IPC 单条最多 256B，无法承载一帧窗口缓冲。
 *   - 这里只做最小、可审计的“共享段”原语，不引入 POSIX shm 文件系统语义：
 *     create 分配物理页并返回段 id，attach 把同一批物理页映射进调用进程。
 *   - PTE 打上软件位 UA_SHM(bit10)，进程退出/地址空间销毁时跳过这些页；
 *     段页生命周期由段表统一管理，防止退出路径把别人正在用的页还给 PMM。
 */
#include <stdint.h>
#include <stddef.h>
#include "shm64.h"
#include "spinlock.h"

/* V0.69.3 S3c-2b: 运行时最大模式 1600x1200x4=7,680,000 B（1875 页）；
 * 单段上限 2048 页（8 MiB）。P2-2 S2e-2 窗口上限 32：段表扩到 44 个
 * （32 窗 + 桌面/服务/余量），静态页表 44*2048*8=704KiB，仍在内核 BSS 预算内。 */
#define SHM64_MAX_SEGS    44
#define SHM64_MAX_PAGES   2048
#define SHM64_MAX_MAPPERS 16
#define SHM64_PAGE_SIZE   4096ULL
#define SHM64_PTE_SHM     0x400ULL     /* 软件位 bit10，与 user_aspace64.c 的 UA_SHM 一致 */

typedef struct {
    int used;
    int id;
    int owner_pid;
    int pages;
    int nmap;
    int mappers[SHM64_MAX_MAPPERS];
    uint64_t vas[SHM64_MAX_MAPPERS];
    uint64_t phys[SHM64_MAX_PAGES];
} shm64_seg_t;

static shm64_seg_t g_segs[SHM64_MAX_SEGS];
static spinlock_t g_shm64_lock;
static int g_next_id = 1;

extern uint64_t user_process_current_pml4(void);
extern int64_t mm64_alloc_user_va(uint64_t length);
extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
extern uint64_t pmm64_alloc_page(void);
extern void pmm64_free_page(uint64_t phys);
extern uint64_t vmm64_phys_to_virt(uint64_t phys);
extern void vga_puts(const char *s);
extern void vga_put_hex(uint64_t v);

static void zero_page(uint64_t phys)
{
    uint8_t *p = (uint8_t *)vmm64_phys_to_virt(phys);
    if (!p) return;
    for (uint64_t i = 0; i < SHM64_PAGE_SIZE; i++) p[i] = 0;
}

void shm64_init(void)
{
    for (int i = 0; i < SHM64_MAX_SEGS; i++) {
        g_segs[i].used = 0;
        g_segs[i].id = 0;
        g_segs[i].owner_pid = 0;
        g_segs[i].pages = 0;
        g_segs[i].nmap = 0;
        for (int j = 0; j < SHM64_MAX_MAPPERS; j++) {
            g_segs[i].mappers[j] = 0;
            g_segs[i].vas[j] = 0;
        }
    }
    g_next_id = 1;
    spinlock_init(&g_shm64_lock);
}

static int mapper_index(const shm64_seg_t *s, int pid)
{
    for (int i = 0; i < s->nmap; i++)
        if (s->mappers[i] == pid) return i;
    return -1;
}

static void seg_destroy_phys(shm64_seg_t *s)
{
    for (int i = 0; i < s->pages; i++) {
        if (s->phys[i]) {
            pmm64_free_page(s->phys[i]);
            s->phys[i] = 0;
        }
    }
    s->used = 0;
    s->id = 0;
    s->owner_pid = 0;
    s->pages = 0;
    s->nmap = 0;
}

int shm64_create(uint64_t size, int owner_pid)
{
    if (owner_pid <= 0 || size == 0) return -1;
    uint64_t bytes = (size + SHM64_PAGE_SIZE - 1) & ~(SHM64_PAGE_SIZE - 1);
    if (bytes == 0 || bytes / SHM64_PAGE_SIZE > SHM64_MAX_PAGES) return -1;
    int pages = (int)(bytes / SHM64_PAGE_SIZE);

    uint64_t flags = spinlock_lock_irqsave(&g_shm64_lock);
    int slot = -1;
    for (int i = 0; i < SHM64_MAX_SEGS; i++) {
        if (!g_segs[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    shm64_seg_t *s = &g_segs[slot];
    for (int i = 0; i < SHM64_MAX_SEGS; i++) (void)i;
    s->used = 1;
    s->owner_pid = owner_pid;
    s->pages = pages;
    s->nmap = 0;
    s->id = g_next_id++;
    if (g_next_id <= 0) g_next_id = 1;
    int fail = 0;
    /* 段槽位会复用：先清空本次 pages 的页表槽，避免中途分配失败时
     * 失败清理循环误把上一任段的残留 phys 再释放一次（double free）。 */
    for (int i = 0; i < pages; i++) s->phys[i] = 0;
    for (int i = 0; i < pages; i++) {
        uint64_t phys = pmm64_alloc_page();
        if (!phys) { fail = 1; break; }
        zero_page(phys);
        s->phys[i] = phys;
    }
    if (fail) {
        /* 保持 s->pages 为已分配前缀长度，逐个释放 */
        int got = 0;
        for (int i = 0; i < pages; i++) {
            if (s->phys[i]) { pmm64_free_page(s->phys[i]); s->phys[i] = 0; got++; }
        }
        (void)got;
        s->used = 0;
        s->pages = 0;
        s->id = 0;
        s->owner_pid = 0;
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    int id = s->id;
    spinlock_unlock_irqrestore(&g_shm64_lock, flags);
    return id;
}

int64_t shm64_attach(int id, int pid)
{
    if (id <= 0 || pid <= 0) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_shm64_lock);
    shm64_seg_t *s = NULL;
    for (int i = 0; i < SHM64_MAX_SEGS; i++) {
        if (g_segs[i].used && g_segs[i].id == id) { s = &g_segs[i]; break; }
    }
    if (!s) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    int mi = mapper_index(s, pid);
    if (mi < 0 && s->nmap >= SHM64_MAX_MAPPERS) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }

    uint64_t pml4 = user_process_current_pml4();
    if (!pml4) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    uint64_t bytes = (uint64_t)s->pages * SHM64_PAGE_SIZE;
    int64_t va_i = mm64_alloc_user_va(bytes);
    if (va_i < 0) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    uint64_t va = (uint64_t)va_i;
    uint64_t pte_flags = 0x001ULL | 0x002ULL | 0x004ULL | SHM64_PTE_SHM | (1ULL << 63);
    int mapped = 0;
    for (int i = 0; i < s->pages; i++) {
        if (vmm64_map_page(pml4, va + (uint64_t)i * SHM64_PAGE_SIZE,
                           s->phys[i], pte_flags) != 0) break;
        mapped++;
    }
    if (mapped != s->pages) {
        for (int i = 0; i < mapped; i++)
            vmm64_unmap_page(pml4, va + (uint64_t)i * SHM64_PAGE_SIZE);
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    if (mi < 0) mi = s->nmap++;
    s->mappers[mi] = pid;
    s->vas[mi] = va;
    int pages = s->pages;
    spinlock_unlock_irqrestore(&g_shm64_lock, flags);

    vga_puts("[SHM64] attach id=");
    vga_put_hex((uint64_t)id);
    vga_puts(" pid=");
    vga_put_hex((uint64_t)pid);
    vga_puts(" pages=");
    vga_put_hex((uint64_t)pages);
    vga_puts("\n");
    return (int64_t)va;
}

/* K2: 主动解除当前进程对段的映射。桌面在 CLOSE 窗口时调用：若不解除，
 * owner 的映射会连同段表槽一起泄漏，重复开关窗口 8 次后 SHM 段耗尽。 */
int shm64_detach(int id, int pid)
{
    if (id <= 0 || pid <= 0) return -1;
    uint64_t flags = spinlock_lock_irqsave(&g_shm64_lock);
    shm64_seg_t *s = NULL;
    for (int i = 0; i < SHM64_MAX_SEGS; i++) {
        if (g_segs[i].used && g_segs[i].id == id) { s = &g_segs[i]; break; }
    }
    if (!s) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    int mi = mapper_index(s, pid);
    if (mi < 0) {
        spinlock_unlock_irqrestore(&g_shm64_lock, flags);
        return -1;
    }
    uint64_t pml4 = user_process_current_pml4();
    uint64_t va = s->vas[mi];
    if (pml4 && va) {
        for (int i = 0; i < s->pages; i++)
            vmm64_unmap_page(pml4, va + (uint64_t)i * SHM64_PAGE_SIZE);
    }
    for (int j = mi + 1; j < s->nmap; j++) {
        s->mappers[j - 1] = s->mappers[j];
        s->vas[j - 1] = s->vas[j];
    }
    s->nmap--;
    s->mappers[s->nmap] = 0;
    s->vas[s->nmap] = 0;
    if (s->owner_pid == pid) s->owner_pid = 0;
    if (s->owner_pid == 0 && s->nmap == 0) {
        int pages = s->pages;
        seg_destroy_phys(s);
        vga_puts("[SHM64] detach-destroy id=");
        vga_put_hex((uint64_t)id);
        vga_puts(" pid=");
        vga_put_hex((uint64_t)pid);
        vga_puts(" pages=");
        vga_put_hex((uint64_t)pages);
        vga_puts("\n");
    }
    spinlock_unlock_irqrestore(&g_shm64_lock, flags);
    return 0;
}

void shm64_release_pid(int pid)
{
    if (pid <= 0) return;
    uint64_t flags = spinlock_lock_irqsave(&g_shm64_lock);
    for (int i = 0; i < SHM64_MAX_SEGS; i++) {
        shm64_seg_t *s = &g_segs[i];
        if (!s->used) continue;
        if (s->owner_pid == pid) s->owner_pid = 0;
        int mi = mapper_index(s, pid);
        if (mi >= 0) {
            for (int j = mi + 1; j < s->nmap; j++) {
                s->mappers[j - 1] = s->mappers[j];
                s->vas[j - 1] = s->vas[j];
            }
            s->nmap--;
            s->mappers[s->nmap] = 0;
            s->vas[s->nmap] = 0;
        }
        if (s->owner_pid == 0 && s->nmap == 0) {
            int id = s->id;
            seg_destroy_phys(s);
            vga_puts("[SHM64] release id=");
            vga_put_hex((uint64_t)id);
            vga_puts(" pid=");
            vga_put_hex((uint64_t)pid);
            vga_puts("\n");
        }
    }
    spinlock_unlock_irqrestore(&g_shm64_lock, flags);
}