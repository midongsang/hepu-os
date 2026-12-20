/* SysV 共享内存最小实现（Linux ABI 兼容）。
 *
 * 背景：Mesa swrast GLX 与 SDL/X11 的 XShm 路径依赖 shmget/shmat/shmdt/shmctl。
 * 32 位 glibc 走 int80 ipc(117) 的 SHMAT=21/SHMDT=22/SHMGET=23/SHMCTL=24；
 * 64 位 Xorg 走独立 syscall 29/30/31，经 compat_gate 映射到 SYS_LNX64_SHM*。
 *
 * 语义只覆盖 XShm 实际用到的子集：
 *   - shmget：key 查段 / IPC_PRIVATE 新建 / IPC_CREAT / IPC_EXCL；
 *   - shmat：把段物理页映射进当前进程用户 VA，PTE 带 UA_SHM 软件位；
 *   - shmdt：解除本进程映射，归还 VA 空洞；
 *   - shmctl：IPC_RMID（有映射时延迟回收）、IPC_STAT 返回最小字段。
 * 段物理页由段表持有，进程退出/地址空间销毁时 UA_SHM 页不会被释放；
 * 进程退出钩子只摘除映射引用，等 IPC_RMID + 无映射时统一释放。
 */
#include <stdint.h>
#include <stddef.h>
#include "spinlock.h"

#define SYSV_SHM_MAX_SEGS    8
#define SYSV_SHM_MAX_PAGES   1024       /* 单段上限 4 MiB */
#define SYSV_SHM_MAX_MAPS    8
#define SYSV_SHM_PAGE_SIZE   4096ULL
#define SYSV_SHM_PTE_SHM     0x400ULL   /* 与 user_aspace64.c 的 UA_SHM 一致 */
#define SYSV_SHM_PTE_FLAGS   (0x001ULL | 0x002ULL | 0x004ULL | \
                              SYSV_SHM_PTE_SHM | (1ULL << 63))

#define SYSV_IPC_PRIVATE     0
#define SYSV_IPC_CREAT       01000
#define SYSV_IPC_EXCL        02000
#define SYSV_SHM_RDONLY      010000

#define SYSV_IPC_RMID        0
#define SYSV_IPC_SET         1
#define SYSV_IPC_STAT        2
#define SYSV_SHM_STAT        13
#define SYSV_SHM_INFO        14

typedef struct {
    int pid;
    int pages;
    uint64_t va;
    int writable;
} sysv_shm_map_t;

typedef struct {
    int used;
    int id;
    int key;
    int removed;
    int owner_pid;
    int pages;
    int nmap;
    sysv_shm_map_t maps[SYSV_SHM_MAX_MAPS];
    uint64_t phys[SYSV_SHM_MAX_PAGES];
} sysv_shm_seg_t;

static sysv_shm_seg_t g_sv_segs[SYSV_SHM_MAX_SEGS];
static spinlock_t g_sv_lock;
static int g_sv_next_id = 1;
static int g_sv_inited = 0;

extern uint64_t user_process_current_pml4(void);
extern int user_process_current_pid(void);
extern int64_t mm64_alloc_user_va(uint64_t length);
extern void mm64_free_user_va(uint64_t start, uint64_t end);
extern int vmm64_map_page(uint64_t pml4, uint64_t virt, uint64_t phys, uint64_t flags);
extern void vmm64_unmap_page(uint64_t pml4, uint64_t virt);
extern uint64_t pmm64_alloc_page(void);
extern void pmm64_free_page(uint64_t phys);
extern uint64_t vmm64_phys_to_virt(uint64_t phys);
extern int copy_to_user(void *user_dst, const void *kernel_src, size_t size);
static void sv_zero_page(uint64_t phys)
{
    uint8_t *p = (uint8_t *)vmm64_phys_to_virt(phys);
    if (!p) return;
    for (uint64_t i = 0; i < SYSV_SHM_PAGE_SIZE; i++) p[i] = 0;
}

void sysv_shm_init(void)
{
    for (int i = 0; i < SYSV_SHM_MAX_SEGS; i++) {
        g_sv_segs[i].used = 0;
        g_sv_segs[i].id = 0;
        g_sv_segs[i].key = 0;
        g_sv_segs[i].removed = 0;
        g_sv_segs[i].owner_pid = 0;
        g_sv_segs[i].pages = 0;
        g_sv_segs[i].nmap = 0;
    }
    g_sv_next_id = 1;
    g_sv_inited = 1;
    spinlock_init(&g_sv_lock);
}

static void sv_ensure_init(void)
{
    if (!g_sv_inited) sysv_shm_init();
}

static void sv_seg_free_phys(sysv_shm_seg_t *s)
{
    for (int i = 0; i < s->pages; i++) {
        if (s->phys[i]) {
            pmm64_free_page(s->phys[i]);
            s->phys[i] = 0;
        }
    }
    s->used = 0;
    s->id = 0;
    s->key = 0;
    s->removed = 0;
    s->owner_pid = 0;
    s->pages = 0;
    s->nmap = 0;
}

static sysv_shm_seg_t *sv_find_by_id_locked(int id)
{
    for (int i = 0; i < SYSV_SHM_MAX_SEGS; i++)
        if (g_sv_segs[i].used && g_sv_segs[i].id == id) return &g_sv_segs[i];
    return NULL;
}

static sysv_shm_seg_t *sv_find_by_key_locked(int key)
{
    for (int i = 0; i < SYSV_SHM_MAX_SEGS; i++)
        if (g_sv_segs[i].used && !g_sv_segs[i].removed && g_sv_segs[i].key == key)
            return &g_sv_segs[i];
    return NULL;
}

static int64_t sv_shmget(int key, uint64_t size, int flags)
{
    sv_ensure_init();
    /* Linux: size==0 只在查已有 key 时允许；新建必须 >0 */
    if (size > (uint64_t)SYSV_SHM_MAX_PAGES * SYSV_SHM_PAGE_SIZE) return -22; /* EINVAL */

    uint64_t lk = spinlock_lock_irqsave(&g_sv_lock);
    if (key != SYSV_IPC_PRIVATE) {
        sysv_shm_seg_t *old = sv_find_by_key_locked(key);
        if (old) {
            if (flags & SYSV_IPC_EXCL) {
                spinlock_unlock_irqrestore(&g_sv_lock, lk);
                return -17; /* EEXIST */
            }
            if (size == 0 || size <= (uint64_t)old->pages * SYSV_SHM_PAGE_SIZE) {
                int id = old->id;
                spinlock_unlock_irqrestore(&g_sv_lock, lk);
                return id;
            }
            spinlock_unlock_irqrestore(&g_sv_lock, lk);
            return -22;
        }
        if (!(flags & SYSV_IPC_CREAT)) {
            spinlock_unlock_irqrestore(&g_sv_lock, lk);
            return -2; /* ENOENT */
        }
    }
    if (size == 0) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -22;
    }
    int pages = (int)((size + SYSV_SHM_PAGE_SIZE - 1) / SYSV_SHM_PAGE_SIZE);
    int slot = -1;
    for (int i = 0; i < SYSV_SHM_MAX_SEGS; i++) {
        if (!g_sv_segs[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -12; /* ENOMEM */
    }
    sysv_shm_seg_t *s = &g_sv_segs[slot];
    s->used = 1;
    s->id = g_sv_next_id++;
    if (g_sv_next_id <= 0) g_sv_next_id = 1;
    s->key = key;
    s->removed = 0;
    s->owner_pid = user_process_current_pid();
    s->pages = pages;
    s->nmap = 0;
    for (int i = 0; i < pages; i++) s->phys[i] = 0;
    for (int i = 0; i < pages; i++) {
        uint64_t phys = pmm64_alloc_page();
        if (!phys) {
            for (int j = 0; j < i; j++) {
                if (s->phys[j]) pmm64_free_page(s->phys[j]);
                s->phys[j] = 0;
            }
            s->used = 0;
            s->id = 0;
            s->pages = 0;
            spinlock_unlock_irqrestore(&g_sv_lock, lk);
            return -12;
        }
        sv_zero_page(phys);
        s->phys[i] = phys;
    }
    int id = s->id;
    spinlock_unlock_irqrestore(&g_sv_lock, lk);
    return id;
}

/* 把段映射到指定 pid 当前地址空间；失败返回 -errno */
static int64_t sv_do_shmat(int shmid, uint64_t req_addr, int shmflg)
{
    sv_ensure_init();
    (void)req_addr; /* 只支持系统选地址；XShm 传 0 */
    uint64_t lk = spinlock_lock_irqsave(&g_sv_lock);
    sysv_shm_seg_t *s = sv_find_by_id_locked(shmid);
    /* Linux 允许对已 IPC_RMID 但仍被映射（nattch>0）的段继续 shmat，
     * 直到最后一个引用解除才真正销毁；XShm 客户端常先 shmat 再立即 RMID。 */
    if (!s) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -22; /* EINVAL */
    }
    int mi = -1;
    for (int i = 0; i < s->nmap; i++) {
        if (s->maps[i].pid == 0) { mi = i; break; }
    }
    if (mi < 0 && s->nmap >= SYSV_SHM_MAX_MAPS) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -12; /* ENOMEM */
    }
    uint64_t pml4 = user_process_current_pml4();
    int pid = user_process_current_pid();
    if (!pml4 || pid <= 0) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -22;
    }
    uint64_t bytes = (uint64_t)s->pages * SYSV_SHM_PAGE_SIZE;
    int64_t va_i = mm64_alloc_user_va(bytes);
    if (va_i < 0) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -12;
    }
    uint64_t va = (uint64_t)va_i;
    int writable = !(shmflg & SYSV_SHM_RDONLY);
    uint64_t pte_flags = SYSV_SHM_PTE_FLAGS;
    if (!writable) pte_flags &= ~0x002ULL;
    int mapped = 0;
    for (int i = 0; i < s->pages; i++) {
        if (vmm64_map_page(pml4, va + (uint64_t)i * SYSV_SHM_PAGE_SIZE,
                           s->phys[i], pte_flags) != 0) break;
        mapped++;
    }
    if (mapped != s->pages) {
        for (int i = 0; i < mapped; i++)
            vmm64_unmap_page(pml4, va + (uint64_t)i * SYSV_SHM_PAGE_SIZE);
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -12;
    }
    if (mi < 0) mi = s->nmap++;
    s->maps[mi].pid = pid;
    s->maps[mi].pages = s->pages;
    s->maps[mi].va = va;
    s->maps[mi].writable = writable;
    (void)s->pages;
    spinlock_unlock_irqrestore(&g_sv_lock, lk);
    return (int64_t)va;
}

static int64_t sv_shmdt(uint64_t addr)
{
    sv_ensure_init();
    if ((addr & (SYSV_SHM_PAGE_SIZE - 1)) != 0) return -22;
    uint64_t pml4 = user_process_current_pml4();
    int pid = user_process_current_pid();
    if (!pml4 || pid <= 0) return -22;
    uint64_t va = 0;
    uint64_t bytes = 0;
    int found_seg = 0;
    uint64_t lk = spinlock_lock_irqsave(&g_sv_lock);
    for (int si = 0; si < SYSV_SHM_MAX_SEGS && !found_seg; si++) {
        sysv_shm_seg_t *s = &g_sv_segs[si];
        if (!s->used) continue;
        for (int mi = 0; mi < s->nmap; mi++) {
            if (s->maps[mi].pid == pid && s->maps[mi].va == addr) {
                va = addr;
                bytes = (uint64_t)s->maps[mi].pages * SYSV_SHM_PAGE_SIZE;
                s->maps[mi].pid = 0;
                s->maps[mi].pages = 0;
                s->maps[mi].va = 0;
                /* 压缩映射数组 */
                for (int j = mi + 1; j < s->nmap; j++) s->maps[j - 1] = s->maps[j];
                s->nmap--;
                if (s->removed && s->nmap == 0) sv_seg_free_phys(s);
                found_seg = 1;
                break;
            }
        }
    }
    spinlock_unlock_irqrestore(&g_sv_lock, lk);
    if (!found_seg) return -22;
    for (uint64_t off = 0; off < bytes; off += SYSV_SHM_PAGE_SIZE)
        vmm64_unmap_page(pml4, va + off);
    mm64_free_user_va(va, va + bytes);
    return 0;
}

/* 填 Linux shmid64_ds。x86_64 布局 112 字节，i386 IPC_64 布局 84 字节。
 * Xorg 的 ProcShmAttach 会用 IPC_STAT 校验 shm_segsz，偏移必须对。 */
static int sv_fill_stat(void *buf, const sysv_shm_seg_t *s, int is64)
{
    if (!buf) return -14;
    if (is64) {
        uint8_t st[112];
        for (int i = 0; i < 112; i++) st[i] = 0;
        *(uint32_t *)(st + 0) = (uint32_t)s->key;
        *(uint32_t *)(st + 20) = 0666u;
        *(uint64_t *)(st + 48) = (uint64_t)s->pages * SYSV_SHM_PAGE_SIZE;
        *(uint32_t *)(st + 80) = (uint32_t)s->owner_pid;
        *(uint32_t *)(st + 84) = (uint32_t)s->owner_pid;
        *(uint64_t *)(st + 88) = (uint64_t)s->nmap;
        return copy_to_user(buf, st, sizeof(st)) == 0 ? 0 : -14;
    }
    uint8_t st[84];
    for (int i = 0; i < 84; i++) st[i] = 0;
    *(uint32_t *)(st + 0) = (uint32_t)s->key;
    *(uint16_t *)(st + 20) = 0666u;
    *(uint32_t *)(st + 36) = (uint32_t)((uint64_t)s->pages * SYSV_SHM_PAGE_SIZE);
    *(uint32_t *)(st + 64) = (uint32_t)s->owner_pid;
    *(uint32_t *)(st + 68) = (uint32_t)s->owner_pid;
    *(uint32_t *)(st + 72) = (uint32_t)s->nmap;
    return copy_to_user(buf, st, sizeof(st)) == 0 ? 0 : -14;
}

static int64_t sv_shmctl_impl(int shmid, int cmd, void *buf, int is64)
{
    sv_ensure_init();
    cmd &= 0xff; /* 忽略 IPC_64 标志位 */
    uint64_t lk = spinlock_lock_irqsave(&g_sv_lock);
    sysv_shm_seg_t *s = sv_find_by_id_locked(shmid);
    if (!s) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return -22;
    }
    if (cmd == SYSV_IPC_RMID) {
        s->removed = 1;
        if (s->nmap == 0) sv_seg_free_phys(s);
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return 0;
    }
    if (cmd == SYSV_SHM_STAT || cmd == SYSV_IPC_STAT) {
        if (cmd == SYSV_SHM_STAT) {
            int id = s->id;
            spinlock_unlock_irqrestore(&g_sv_lock, lk);
            return id;
        }
        int64_t rc = sv_fill_stat(buf, s, is64);
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return rc;
    }
    if (cmd == SYSV_SHM_INFO) {
        spinlock_unlock_irqrestore(&g_sv_lock, lk);
        return 0;
    }
    spinlock_unlock_irqrestore(&g_sv_lock, lk);
    return 0; /* IPC_SET / SHM_LOCK / SHM_UNLOCK 等弱语义直接成功 */
}

/* ===== 供内核其他模块调用的入口 ===== */

int64_t sysv_shm_ipc_32(uint32_t call, uint32_t first, uint32_t second,
                        uint32_t third, uint64_t ptr, uint64_t fifth,
                        uint64_t *out_rax)
{
    (void)fifth;
    if (out_rax) *out_rax = 0;
    switch (call) {
    case 21: { /* SHMAT：i386 约定 second=shmflg, third=&raddr, ptr=shmaddr */
        int64_t va = sv_do_shmat((int)first, ptr, (int)second);
        if (va < 0) return va;
        extern int copy_to_user(void *, const void *, size_t);
        uint32_t va32 = (uint32_t)va;
        if (third == 0) return -14;
        if (copy_to_user((void *)(uintptr_t)third, &va32, sizeof(va32)) != 0)
            return -14;
        if (out_rax) *out_rax = 0;
        return 0;
    }
    case 22: /* SHMDT(shmaddr=ptr) */
        return sv_shmdt(ptr);
    case 23: /* SHMGET(key=first, size=second, shmflg=third) */
        return sv_shmget((int)first, (uint64_t)second, (int)third);
    case 24: /* SHMCTL(shmid=first, cmd=second, buf=ptr) */
        return sv_shmctl_impl((int)first, (int)second, (void *)(uintptr_t)ptr, 0);
    default:
        return -38; /* ENOSYS */
    }
}

int64_t sysv_shmget64(int64_t key, int64_t size, int64_t shmflg)
{
    return sv_shmget((int)key, (uint64_t)size, (int)shmflg);
}

int64_t sysv_shmat64(int64_t shmid, int64_t shmaddr, int64_t shmflg)
{
    return sv_do_shmat((int)shmid, (uint64_t)shmaddr, (int)shmflg);
}

int64_t sysv_shmdt64(int64_t shmaddr)
{
    return sv_shmdt((uint64_t)shmaddr);
}

int64_t sysv_shmctl64(int64_t shmid, int64_t cmd, int64_t buf)
{
    return sv_shmctl_impl((int)shmid, (int)cmd, (void *)(uintptr_t)buf, 1);
}

/* 进程退出引用清理：与 shm64_release_pid 一样在 PCB 回收时调用。
 * 只摘除映射并释放已 IPC_RMID 且无引用的段；不主动还 VA（进程正退出）。 */
void sysv_shm_release_pid(int pid)
{
    if (pid <= 0) return;
    sv_ensure_init();
    uint64_t lk = spinlock_lock_irqsave(&g_sv_lock);
    for (int si = 0; si < SYSV_SHM_MAX_SEGS; si++) {
        sysv_shm_seg_t *s = &g_sv_segs[si];
        if (!s->used) continue;
        for (int mi = 0; mi < s->nmap; ) {
            if (s->maps[mi].pid == pid) {
                for (int j = mi + 1; j < s->nmap; j++) s->maps[j - 1] = s->maps[j];
                s->nmap--;
                s->maps[s->nmap].pid = 0;
                s->maps[s->nmap].pages = 0;
                s->maps[s->nmap].va = 0;
            } else {
                mi++;
            }
        }
        if (s->removed && s->nmap == 0) sv_seg_free_phys(s);
    }
    spinlock_unlock_irqrestore(&g_sv_lock, lk);
}