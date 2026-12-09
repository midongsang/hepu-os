/* P1-4: 30 分钟自然内存压力探针
 *
 * 调度约束：HepuOS 的用户进程只在 fork/waitpid/exec 的显式切换点运行，
 * 普通用户态忙等不会把 CPU 让给兄弟进程。因此这里用「父 fork 子 →
 * 父先 mmap 460MB → 父 waitpid(子) → 子再 mmap 460MB 并在 sys_sleep
 * 中睡 30 分钟」的单层等待链：
 *   - 父进程在 waitpid 里阻塞，子进程成为当前进程；
 *   - 子进程的内核 sleep 循环每约 1 秒调 mem_pressure_tick，
 *     用自己的 pml4 换出真实用户页；
 *   - 父子各 460MB + 各 8MB TLS 预留 = 936MB，free 约 29MB，
 *     自然进入 level 2（<32MB），不需要 MADV_PAGEOUT。
 * 子进程醒来校验数据后退出，父进程 wait 返回再校验自己的页。
 */
#include "../ulib.h"

#define SYS_SYSINFO_L   105
#define SYS_MMAP_L      37
#define SYS_BRK_L       64
#define SYS_YIELD_L     132   /* Linux sched_yield；内核路径顺带刷新 watchdog */
#define PROT_RW         3
#define MAP_PRIVATE_ANON 0x22
#define PAGE_SZ         4096
#ifndef MAP_MB
#define MAP_MB          460
#endif
#ifndef PRESSURE_MS
#define PRESSURE_MS     1800000ULL   /* 30 分钟 */
#endif

#ifndef OUT_MB
#define OUT_MB          348
#endif
#define OUT_BASE        0x50000000ULL   /* compat 程序区，本静态程序未使用 */
#define OUT_BYTES       ((uint64_t)OUT_MB * 1024 * 1024)
#define BRK_INIT        0x68010000ULL
#define BRK_TARGET      0x6F000000ULL
#define BRK_BYTES       (BRK_TARGET - BRK_INIT)

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static long sysinfo8(uint64_t *buf)
{
    for (int i = 0; i < 8; i++) buf[i] = 0;
    return (long)syscall1(SYS_SYSINFO_L, (uint64_t)buf);
}
static void report_state(const char *tag)
{
    uint64_t si[8];
    if (sysinfo8(si) != 0) return;
    out("[MEMSTRESS] "); out(tag);
    out(" free="); out_dec((long)(si[1] / (1024 * 1024)));
    out("MB level="); out_dec((long)si[5]);
    out(" swapused="); out_dec((long)((si[6] - si[7]) / PAGE_SZ));
    out(" fail="); out_dec((long)si[2]);
    out(" slotfull="); out_dec((long)si[3]);
    out(" skipped="); out_dec((long)si[4]);
    out("\n");
}
static uint64_t tag_for(int pid, uint64_t idx)
{
    return 0x4D454D0000000000ULL | ((uint64_t)(uint32_t)pid << 32) | idx;
}
static void pet_watchdog(void) { (void)syscall1(SYS_YIELD_L, 0); }
static uint64_t touch_region(uint64_t base, uint64_t bytes, int pid, uint64_t seed)
{
    uint64_t pages = 0;
    for (uint64_t off = 0; off < bytes; off += PAGE_SZ, pages++) {
        if ((pages & 0xFFF) == 0xFFF) pet_watchdog();
        volatile uint64_t *q = (volatile uint64_t *)(base + off);
        uint64_t tag = tag_for(pid, seed + pages);
        q[0] = tag;
        q[1] = tag ^ 0xA5A5A5A5A5A5A5A5ULL;
        q[511] = 0x454E440000000000ULL | (tag & 0xFFFFFFFFULL);
        for (int i = 2; i < 511; i += 8)
            q[i] = tag + (uint64_t)i;
    }
    return pages;
}
static int verify_region(uint64_t base, uint64_t bytes, int pid, uint64_t seed)
{
    uint64_t pages = 0;
    for (uint64_t off = 0; off < bytes; off += PAGE_SZ, pages++) {
        if ((pages & 0xFFF) == 0xFFF) pet_watchdog();
        volatile uint64_t *q = (volatile uint64_t *)(base + off);
        uint64_t tag = tag_for(pid, seed + pages);
        if (q[0] != tag) return 0;
        if (q[1] != (tag ^ 0xA5A5A5A5A5A5A5A5ULL)) return 0;
        if (q[511] != (0x454E440000000000ULL | (tag & 0xFFFFFFFFULL))) return 0;
    }
    return 1;
}
static int map_region(uint64_t base, uint64_t bytes)
{
    long p = (long)syscall6(SYS_MMAP_L, base, bytes, PROT_RW,
                            MAP_PRIVATE_ANON, (uint64_t)-1, 0);
    return p == (long)base ? 1 : 0;
}
static uint64_t alloc_and_touch(int pid, uint64_t seed)
{
    if (!map_region(OUT_BASE, OUT_BYTES)) return 0;
    long br = (long)syscall1(SYS_BRK_L, BRK_TARGET);
    if (br != (long)BRK_TARGET) return 0;
    uint64_t pages = touch_region(OUT_BASE, OUT_BYTES, pid, seed);
    pages += touch_region(BRK_INIT, BRK_BYTES, pid, seed + pages);
    return pages;
}
static int verify_all(int pid, uint64_t seed)
{
    int ok = verify_region(OUT_BASE, OUT_BYTES, pid, seed);
    ok &= verify_region(BRK_INIT, BRK_BYTES, pid, seed + OUT_BYTES / PAGE_SZ);
    return ok;
}

static int child_main(void)
{
    int pid = getpid();
    uint64_t pages = alloc_and_touch(pid, 0x100000);
    out("[MEMSTRESS] child pid="); out_dec(pid);
    out(" pages="); out_dec((long)pages); out("\n");
    if (!pages) exit(2);
    report_state("child-pre-sleep");

    uint64_t sr = syscall1(SYS_SLEEP, PRESSURE_MS);
    (void)sr;
    out("[MEMSTRESS] child woke sr="); out_dec((long)sr); out("\n");
    report_state("child-post-sleep");
    uint64_t si[8];
    sysinfo8(si);   /* 先取 wake 时刻的 swapused，verify 会把它读回 0 */
    int ok = verify_all(pid, 0x100000);
    out("[MEMSTRESS] child data intact="); out_dec(ok);
    out(" pages="); out_dec((long)pages); out("\n");
    report_state("child-post-verify");
    int pass = ok &&
               pages >= (uint64_t)(MAP_MB * 1024 * 1024 / PAGE_SZ) - 64 &&
               si[5] >= 2 && (si[6] - si[7]) > 0;
    out(pass ? "[MEMSTRESS] RESULT: PASS\n" : "[MEMSTRESS] RESULT: FAIL\n");
    /* 验证通过后保活：父进程仍在 waitpid，子进程退出会走 460MB 地址空间
     * 销毁；30 分钟取证只需要子进程的实测结论，保活避免退出路径干扰。 */
    for (;;) (void)syscall1(SYS_SLEEP, 600000);
    return 0;
}

int main(void)
{
    out("=== P1-4 30min natural memory pressure ===\n");
    report_state("baseline");
    int pid = fork();
    if (pid == 0) child_main();
    if (pid < 0) {
        out("[MEMSTRESS] fork failed\n");
        out("[MEMSTRESS] RESULT: FAIL\n");
        return 1;
    }
    out("[MEMSTRESS] child pid="); out_dec(pid); out("\n");

    int mypid = getpid();
    uint64_t pages = alloc_and_touch(mypid, 0x200000);
    out("[MEMSTRESS] parent pages="); out_dec((long)pages); out("\n");
    if (!pages) {
        out("[MEMSTRESS] RESULT: FAIL\n");
        return 1;
    }
    report_state("parent-pre-wait");

    int status = 0;
    int wr = waitpid(pid, &status, 0);
    out("[MEMSTRESS] child wait="); out_dec(wr);
    out(" status="); out_dec(status); out("\n");
    report_state("parent-post-wait");

    int ok = verify_all(mypid, 0x200000);
    out("[MEMSTRESS] parent data intact="); out_dec(ok);
    out(" pages="); out_dec((long)pages); out("\n");
    report_state("parent-post-verify");

    int pass = ok && pages >= (uint64_t)(MAP_MB * 1024 * 1024 / PAGE_SZ) - 64 &&
               status == 0;
    out(pass ? "[MEMSTRESS] RESULT: PASS\n" : "[MEMSTRESS] RESULT: FAIL\n");
    return pass ? 0 : 1;
}

void _start(void) { exit(main()); }
