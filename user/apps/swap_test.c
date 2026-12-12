/* P1-4: memory_pressure 进程页换出/换入回归探针
 *
 * 覆盖：
 *   - MADV_PAGEOUT 触发匿名用户页换出，sysinfo 的 swap used 增加
 *   - 逐页读回触发 #PF swap-in，数据与换出前一致，槽位归还
 *   - mlock 锁定位：锁定页不被 MADV_PAGEOUT 换出，未锁页正常换出
 *   - 参数/边界：未知 advice、未映射范围、零长度
 */
#include "../ulib.h"

#define SYS_MMAP_L      37
#define SYS_MUNMAP_L    38
#define SYS_MLOCK_L     103
#define SYS_MADVISE_L   104
#define SYS_SYSINFO_L   105

#define PROT_RW         3
#define MAP_PRIVATE_ANON 0x22
#define MADV_PAGEOUT_   21

#define SWAP_PAGES      32
#define PAGE_SZ         4096

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void out_hex(uint64_t v)
{
    char b[17]; int i = 0;
    if (!v) b[i++] = '0';
    while (v > 0) { int d = (int)(v & 15); b[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static int check(const char *name, long got, long want)
{
    out(got == want ? "[SWAP] ok   " : "[SWAP] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}
/* 600 页循环里的诊断不要只靠循环内 write：用户栈正好跨页时 write 的
 * copy_from_user 可能失败，日志会只剩 “data intact = 0”。先把第一处
 * 不一致记到 bss，循环结束再打，保证失败现场一定可见。 */
static long g_bad_page = -1;
static uint64_t g_bad_q0, g_bad_q511, g_bad_tag;
static long g_bad_qidx = -1;
static uint64_t g_bad_qwant, g_bad_qgot;

/* 返回第一个不匹配的 qword 下标；-1 表示全部匹配。 */
static long first_bad_q(unsigned char *p, uint64_t tag, uint64_t *want_out, uint64_t *got_out)
{
    volatile uint64_t *q = (volatile uint64_t *)p;
    for (long j = 0; j < 512; j++) {
        uint64_t want;
        if (j == 0) want = 0x5357415000000000ULL | tag;
        else if (j == 511) want = 0x454E440000000000ULL | tag;
        else if (j >= 1 && j <= 62) want = tag * 0x10001ULL + (uint64_t)(j * 8);
        else continue;
        if (q[j] != want) {
            *want_out = want;
            *got_out = q[j];
            return j;
        }
    }
    return -1;
}
static long sysinfo8(uint64_t *buf)
{
    for (int i = 0; i < 8; i++) buf[i] = 0;
    return (long)syscall1(SYS_SYSINFO_L, (uint64_t)buf);
}
static long swap_used_pages(void)
{
    uint64_t si[8];
    if (sysinfo8(si) != 0) return -1;
    if (si[6] == 0) return -2;
    return (long)((si[6] - si[7]) / PAGE_SZ);
}
static unsigned char *map_pages(uint64_t n)
{
    long p = (long)syscall6(SYS_MMAP_L, 0, n * PAGE_SZ, PROT_RW,
                            MAP_PRIVATE_ANON, (uint64_t)-1, 0);
    return (p > 0) ? (unsigned char *)p : 0;
}
static void fill_page(unsigned char *p, uint64_t tag)
{
    volatile uint64_t *q = (volatile uint64_t *)p;
    q[0] = 0x5357415000000000ULL | tag;
    q[511] = 0x454E440000000000ULL | tag;
    for (int i = 8; i < 504; i += 8) q[i / 8] = tag * 0x10001ULL + (uint64_t)i;
}
static int verify_page(unsigned char *p, uint64_t tag)
{
    volatile uint64_t *q = (volatile uint64_t *)p;
    if (q[0] != (0x5357415000000000ULL | tag)) return 0;
    if (q[511] != (0x454E440000000000ULL | tag)) return 0;
    for (int i = 8; i < 504; i += 8)
        if (q[i / 8] != tag * 0x10001ULL + (uint64_t)i) return 0;
    return 1;
}

int main(void)
{
    int ok = 1;
    out("=== P1-4 swap regression ===\n");

    long used0 = swap_used_pages();
    ok &= check("swap stats available", used0 >= 0 ? 1 : 0, 1);
    if (used0 < 0) {
        out("[SWAP] FATAL: sysinfo swap fields unavailable\n");
        out("[SWAP] RESULT: FAIL\n");
        return 1;
    }
    ok &= check("swap initially empty", used0, 0);

    unsigned char *area = map_pages(SWAP_PAGES);
    ok &= check("mmap 32 pages", area ? 1 : 0, 1);
    if (!area) { out("[SWAP] RESULT: FAIL\n"); return 1; }
    for (uint64_t i = 0; i < SWAP_PAGES; i++) fill_page(area + i * PAGE_SZ, i + 1);

    ok &= check("MADV_PAGEOUT 32 pages",
                (long)syscall3(SYS_MADVISE_L, (uint64_t)area,
                               SWAP_PAGES * PAGE_SZ, MADV_PAGEOUT_), 0);
    long used1 = swap_used_pages();
    ok &= check("32 pages in swap", used1, SWAP_PAGES);

    /* 逐页读回：每一页都应触发 swap-in，且内容完整。 */
    int data_ok = 1;
    for (uint64_t i = 0; i < SWAP_PAGES; i++) {
        if (!verify_page(area + i * PAGE_SZ, i + 1)) {
            volatile uint64_t *q = (volatile uint64_t *)(area + i * PAGE_SZ);
            out("[SWAP] DBG bad page "); out_dec((long)i);
            out(" q0=0x"); out_hex(q[0]);
            out(" q511=0x"); out_hex(q[511]); out("\n");
            data_ok = 0;
        }
    }
    ok &= check("all pages data intact", data_ok, 1);
    long used2 = swap_used_pages();
    ok &= check("swap slots released", used2, 0);

    /* fork：父进程先把 4 页换出，fork 必须先把父进程页换回再深拷贝；
     * 子进程读回并校验，父进程 wait 后再校验自己的副本。 */
    unsigned char *farea = map_pages(4);
    ok &= check("mmap 4 pages for fork", farea ? 1 : 0, 1);
    if (farea) {
        for (uint64_t i = 0; i < 4; i++) fill_page(farea + i * PAGE_SZ, 0x100 + i);
        ok &= check("PAGEOUT before fork",
                    (long)syscall3(SYS_MADVISE_L, (uint64_t)farea,
                                   4 * PAGE_SZ, MADV_PAGEOUT_), 0);
        ok &= check("4 pages in swap before fork", swap_used_pages(), 4);
        int pid = fork();
        if (pid == 0) {
            int child_ok = 1;
            for (uint64_t i = 0; i < 4; i++)
                if (!verify_page(farea + i * PAGE_SZ, 0x100 + i)) child_ok = 0;
            exit(child_ok ? 0 : 1);
        }
        ok &= check("fork with swapped parent", pid > 0 ? 1 : 0, 1);
        if (pid > 0) {
            int status = 0;
            ok &= check("wait swapped fork child", waitpid(pid, &status, 0), pid);
            ok &= check("swapped fork child exit", status, 0);
            int parent_ok = 1;
            for (uint64_t i = 0; i < 4; i++)
                if (!verify_page(farea + i * PAGE_SZ, 0x100 + i)) parent_ok = 0;
            ok &= check("parent data after fork", parent_ok, 1);
            ok &= check("fork swap slots released", swap_used_pages(), 0);
        }
        (void)syscall2(SYS_MUNMAP_L, (uint64_t)farea, 4 * PAGE_SZ);
    }

    /* 子进程把页换出后直接退出；父进程 wait 后 swap 槽必须归零。 */
    int pid2 = fork();
    if (pid2 == 0) {
        unsigned char *c = map_pages(4);
        if (!c) exit(1);
        for (uint64_t i = 0; i < 4; i++) fill_page(c + i * PAGE_SZ, 0x200 + i);
        if (syscall3(SYS_MADVISE_L, (uint64_t)c, 4 * PAGE_SZ, MADV_PAGEOUT_) != 0)
            exit(1);
        exit(0);   /* 不读回，故意让 4 个 swap 槽留到退出清理 */
    }
    ok &= check("fork slot-release child", pid2 > 0 ? 1 : 0, 1);
    if (pid2 > 0) {
        int status2 = 0;
        ok &= check("wait slot-release child", waitpid(pid2, &status2, 0), pid2);
        ok &= check("slot-release child exit", status2, 0);
        ok &= check("child exit released swap slots", swap_used_pages(), 0);
    }

    /* mlock：锁一页，MADV_PAGEOUT 两页，只应换出未锁的那一页。 */
    unsigned char *pair = map_pages(2);
    ok &= check("mmap 2 pages", pair ? 1 : 0, 1);
    if (!pair) { out("[SWAP] RESULT: FAIL\n"); return 1; }
    fill_page(pair, 0xAA);
    fill_page(pair + PAGE_SZ, 0xBB);
    ok &= check("mlock first page",
                (long)syscall2(SYS_MLOCK_L, (uint64_t)pair, PAGE_SZ), 0);
    ok &= check("MADV_PAGEOUT pair",
                (long)syscall3(SYS_MADVISE_L, (uint64_t)pair,
                               2 * PAGE_SZ, MADV_PAGEOUT_), 0);
    long used3 = swap_used_pages();
    ok &= check("locked page stayed resident", used3, 1);
    ok &= check("locked page data intact", verify_page(pair, 0xAA), 1);
    ok &= check("unlocked page swap-in", verify_page(pair + PAGE_SZ, 0xBB), 1);
    ok &= check("pair slots released", swap_used_pages(), 0);

    /* 锁定页再次 PAGEOUT：成功但不应新增换出页。 */
    ok &= check("MADV_PAGEOUT locked only",
                (long)syscall3(SYS_MADVISE_L, (uint64_t)pair,
                               PAGE_SZ, MADV_PAGEOUT_), 0);
    ok &= check("locked only no swap", swap_used_pages(), 0);

    /* swap 槽满：SWAP_MAX_PAGES=512，映射 600 页并全部换出。
     * 期望 512 页进 swap、1 次失败、slot_full 锁存；读回后数据完整、槽归零。 */
    uint64_t si_full[8];
    ok &= check("sysinfo before slot-full", sysinfo8(si_full), 0);
    uint64_t fail_before = si_full[2];
    uint64_t latched_before = si_full[3];
    unsigned char *big = map_pages(600);
    ok &= check("mmap 600 pages", big ? 1 : 0, 1);
    if (big) {
        for (uint64_t i = 0; i < 600; i++) fill_page(big + i * PAGE_SZ, i + 1);
        /* 换出前先验一遍：区分「填页/页表映射坏」与「swap 读写坏」。 */
        int pre_ok = 1;
        for (uint64_t i = 0; i < 600; i++) {
            if (!verify_page(big + i * PAGE_SZ, i + 1)) {
                volatile uint64_t *pq = (volatile uint64_t *)(big + i * PAGE_SZ);
                out("[SWAP] PRE-FILL bad page "); out_dec((long)i);
                out(" q0=0x"); out_hex(pq[0]);
                out(" q511=0x"); out_hex(pq[511]); out("\n");
                pre_ok = 0;
                break;
            }
        }
        ok &= check("600 pages intact before pageout", pre_ok, 1);
        ok &= check("MADV_PAGEOUT 600 pages",
                    (long)syscall3(SYS_MADVISE_L, (uint64_t)big,
                                   600 * PAGE_SZ, MADV_PAGEOUT_), 0);
        ok &= check("swap filled to 512", swap_used_pages(), 512);
        ok &= check("sysinfo after slot-full", sysinfo8(si_full), 0);
        ok &= check("slot-full failed delta",
                    (long)(si_full[2] - fail_before) >= 1 ? 1 : 0, 1);
        ok &= check("slot-full latched delta",
                    (long)(si_full[3] - latched_before) >= 1 ? 1 : 0, 1);
        int big_ok = 1;
        for (uint64_t i = 0; i < 600; i++) {
            if (!verify_page(big + i * PAGE_SZ, i + 1)) {
                if (big_ok) {
                    volatile uint64_t *dbg = (volatile uint64_t *)(big + i * PAGE_SZ);
                    g_bad_page = (long)i;
                    g_bad_tag = i + 1;
                    g_bad_q0 = dbg[0];
                    g_bad_q511 = dbg[511];
                    g_bad_qidx = first_bad_q(big + i * PAGE_SZ, i + 1,
                                             &g_bad_qwant, &g_bad_qgot);
                }
                big_ok = 0;
            }
        }
        if (g_bad_page >= 0) {
            out("[SWAP] first bad page ");
            out_dec(g_bad_page);
            out(" tag=");
            out_dec((long)g_bad_tag);
            out(" q0=0x");
            out_hex(g_bad_q0);
            out(" q511=0x");
            out_hex(g_bad_q511);
            out(" qidx=");
            out_dec(g_bad_qidx);
            out(" qwant=0x");
            out_hex(g_bad_qwant);
            out(" qgot=0x");
            out_hex(g_bad_qgot);
            out("\n");
            /* HEPU_SWAP_DEBUG 内核会打印该页物理地址、PMM 事件和全部映射；
             * 正常内核返回 EINVAL，忽略即可。 */
            (void)syscall3(SYS_MADVISE_L,
                           (uint64_t)(big + (uint64_t)g_bad_page * PAGE_SZ),
                           8, 0x5A17);
        }
        ok &= check("600 pages data intact", big_ok, 1);
        ok &= check("big mapping slots released", swap_used_pages(), 0);
        (void)syscall2(SYS_MUNMAP_L, (uint64_t)big, 600 * PAGE_SZ);
    }

    /* 边界。 */
    ok &= check("madvise unknown EINVAL",
                (long)syscall3(SYS_MADVISE_L, (uint64_t)pair, PAGE_SZ, 22), -22);
    ok &= check("madvise zero len EINVAL",
                (long)syscall3(SYS_MADVISE_L, (uint64_t)pair, 0, MADV_PAGEOUT_), -22);
    ok &= check("madvise unmapped ENOMEM",
                (long)syscall3(SYS_MADVISE_L, 0x50000000ULL, PAGE_SZ, MADV_PAGEOUT_), -12);
    ok &= check("mlock unmapped ENOMEM",
                (long)syscall2(SYS_MLOCK_L, 0x50000000ULL, PAGE_SZ), -12);
    ok &= check("mlock zero len EINVAL",
                (long)syscall2(SYS_MLOCK_L, (uint64_t)pair, 0), -22);

    (void)syscall2(SYS_MUNMAP_L, (uint64_t)area, SWAP_PAGES * PAGE_SZ);
    (void)syscall2(SYS_MUNMAP_L, (uint64_t)pair, 2 * PAGE_SZ);

    out(ok ? "[SWAP] RESULT: PASS\n" : "[SWAP] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
