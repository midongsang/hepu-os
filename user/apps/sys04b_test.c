/* SYS-04b: POSIX 长尾探针
 *
 * 覆盖本批真正落地的七项：
 *   - link 硬链接（ext2_64 建目录项 + 链接计数）
 *   - readlink（快速符号链接读路径；普通文件必须 EINVAL）
 *   - mlock（范围必须已映射，未映射页 ENOMEM）
 *   - madvise（NORMAL/WILLNEED 等纯建议；DONTNEED 明确 EINVAL）
 *   - sigprocmask（屏蔽字真实阻塞投递，解除后 pending 才进 handler）
 *   - prlimit64（真实资源快照；写限制明确 EPERM，不假成功）
 *   - mremap（原地收缩；增长走 MAYMOVE 新映射复制，权限沿用旧页）
 *
 * 不在本批：vfork / set_robust_list / rseq 仍是明确 ENOSYS。
 */
#include "../ulib.h"

#define SYS_MMAP_L     37
#define SYS_MUNMAP_L   38
#define SYS_STAT_L     24

#define PROT_RW        3
#define MAP_PRIVATE_ANON 0x22
#define MREMAP_MAYMOVE   1

#define SIGUSR1_       10
#define SIGUSR2_       12
#define SIG_BLOCK_     0
#define SIG_UNBLOCK_   1
#define SIG_SETMASK_   2

#define RLIMIT_STACK_  3
#define RLIMIT_NOFILE_ 7
#define RLIMIT_AS_     9

static volatile long handled_count = 0;
static volatile long last_sig = 0;
static volatile long handler_mask = -1;
static volatile int test_nested_sa_mask = 0;

static void on_sig(int sig)
{
    last_sig = sig;
    if (sig == SIGUSR1_ && test_nested_sa_mask) {
        uint64_t m = 0;
        /* 读 handler 期间的屏蔽字；再由 handler 给自己发 SIGUSR2。 */
        (void)syscall3(SYS_LNX64_SIGPROCMASK, 99, 0, (uint64_t)&m);
        handler_mask = (long)m;
        (void)syscall2(SYS_KILL, (uint64_t)syscall0(SYS_GETPID), SIGUSR2_);
    }
    handled_count++;
}

__attribute__((naked)) static void sig_restorer(void)
{
    __asm__ volatile(
        "mov $75, %rax\n"
        "syscall\n"
        "ud2\n");
}

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static int check(const char *name, long got, long want)
{
    out(got == want ? "[SYS04B] ok   " : "[SYS04B] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}

static uint64_t rd64(const unsigned char *p)
{
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

int main(void)
{
    int ok = 1;

    /* ---- link / readlink ---- */
    (void)syscall1(SYS_UNLINK, (uint64_t)"/p0_sys04b_link.txt");
    int src = (int)syscall2(SYS_CREAT, (uint64_t)"/p0_sys04b_src.txt", 0644);
    ok &= check("creat link src", src >= 3 ? 1 : 0, 1);
    if (src >= 0) close(src);

    ok &= check("link create", (long)syscall2(SYS_LINK,
        (uint64_t)"/p0_sys04b_src.txt", (uint64_t)"/p0_sys04b_link.txt"), 0);

    unsigned char st[144];
    for (unsigned i = 0; i < sizeof(st); i++) st[i] = 0;
    ok &= check("stat link src", (long)syscall2(SYS_STAT_L,
        (uint64_t)"/p0_sys04b_src.txt", (uint64_t)st), 0);
    uint64_t src_ino = rd64(st + 8);

    for (unsigned i = 0; i < sizeof(st); i++) st[i] = 0;
    ok &= check("stat link dst", (long)syscall2(SYS_STAT_L,
        (uint64_t)"/p0_sys04b_link.txt", (uint64_t)st), 0);
    uint64_t dst_ino = rd64(st + 8);
    ok &= check("link shares inode", src_ino == dst_ino ? 1 : 0, 1);

    int dstfd = open("/p0_sys04b_link.txt", 0);
    ok &= check("open link dst", dstfd >= 3 ? 1 : 0, 1);
    if (dstfd >= 0) close(dstfd);

    ok &= check("link duplicate EEXIST", (long)syscall2(SYS_LINK,
        (uint64_t)"/p0_sys04b_src.txt", (uint64_t)"/p0_sys04b_link.txt"), -17);
    ok &= check("link missing ENOENT", (long)syscall2(SYS_LINK,
        (uint64_t)"/p0_sys04b_none.txt", (uint64_t)"/p0_sys04b_x.txt"), -2);

    char linkbuf[16];
    for (int i = 0; i < 16; i++) linkbuf[i] = 0;
    ok &= check("readlink regular EINVAL", (long)syscall3(SYS_LNX64_READLINK,
        (uint64_t)"/p0_sys04b_src.txt", (uint64_t)linkbuf, 16), -22);
    ok &= check("readlink missing ENOENT", (long)syscall3(SYS_LNX64_READLINK,
        (uint64_t)"/p0_sys04b_none.txt", (uint64_t)linkbuf, 16), -2);

    /* ---- mlock / madvise：真实映射页 ---- */
    long p = (long)syscall6(SYS_MMAP_L, 0, 4096, PROT_RW, MAP_PRIVATE_ANON,
                            (uint64_t)-1, 0);
    ok &= check("mmap page", p > 0 ? 1 : 0, 1);
    if (p > 0) {
        ok &= check("mlock mapped", (long)syscall2(SYS_LNX64_MLOCK,
            (uint64_t)p, 4096), 0);
        ok &= check("madvise NORMAL", (long)syscall3(SYS_LNX64_MADVISE,
            (uint64_t)p, 4096, 0), 0);
        ok &= check("madvise WILLNEED", (long)syscall3(SYS_LNX64_MADVISE,
            (uint64_t)p, 4096, 3), 0);
        ok &= check("madvise DONTNEED EINVAL", (long)syscall3(SYS_LNX64_MADVISE,
            (uint64_t)p, 4096, 4), -22);
        ok &= check("munmap page", (long)syscall2(SYS_MUNMAP_L,
            (uint64_t)p, 4096), 0);
    } else {
        ok = 0;
    }
    ok &= check("mlock unmapped ENOMEM", (long)syscall2(SYS_LNX64_MLOCK,
        (uint64_t)0x67FFF000ULL, 4096), -12);
    ok &= check("mlock zero EINVAL", (long)syscall2(SYS_LNX64_MLOCK,
        (uint64_t)0x67FFF000ULL, 0), -22);
    ok &= check("madvise unknown EINVAL", (long)syscall3(SYS_LNX64_MADVISE,
        (uint64_t)0x67FFF000ULL, 4096, 99), -22);

    /* ---- sigprocmask：屏蔽 -> pending 不投递 -> 解除后 handler ---- */
    struct {
        void (*handler)(int);
        uint64_t mask[16];
        int flags;
        void (*restorer)(void);
    } sa;
    for (unsigned i = 0; i < sizeof(sa); i++) ((unsigned char *)&sa)[i] = 0;
    sa.handler = on_sig;
    sa.flags = 0x04000000; /* SA_RESTORER */
    sa.restorer = sig_restorer;

    ok &= check("sigaction USR1", (long)syscall3(SYS_LNX64_SIGACTION,
        SIGUSR1_, (uint64_t)&sa, 0), 0);

    uint64_t one = 1ULL << (SIGUSR1_ - 1);
    uint64_t oldmask = 0xFFFFFFFFFFFFFFFFULL;
    ok &= check("sigprocmask BLOCK", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        SIG_BLOCK_, (uint64_t)&one, (uint64_t)&oldmask), 0);
    ok &= check("old mask clean", (long)oldmask, 0);
    ok &= check("kill while blocked", (long)syscall2(SYS_KILL,
        (uint64_t)syscall0(SYS_GETPID), SIGUSR1_), 0);
    ok &= check("blocked handler not run", handled_count, 0);

    ok &= check("sigprocmask UNBLOCK", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        SIG_UNBLOCK_, (uint64_t)&one, (uint64_t)&oldmask), 0);
    ok &= check("old mask had USR1", (long)oldmask, (long)one);
    ok &= check("unblocked handler ran", handled_count, 1);
    ok &= check("handler sig", last_sig, SIGUSR1_);

    uint64_t zero = 0;
    ok &= check("sigprocmask SETMASK", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        SIG_SETMASK_, (uint64_t)&zero, 0), 0);
    ok &= check("sigprocmask bad how", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        99, (uint64_t)&one, 0), -22);
    /* Linux: set==NULL 时 how 被忽略，仍应成功并回读当前屏蔽字。 */
    oldmask = 0xFFFFFFFFFFFFFFFFULL;
    ok &= check("sigprocmask NULL ignores how", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        99, 0, (uint64_t)&oldmask), 0);
    ok &= check("sigprocmask NULL old zero", (long)oldmask, 0);

    /* ---- sa_mask：handler 期间屏蔽 sa_mask + 当前信号，返回后恢复 ---- */
    sa.mask[0] = 0;
    ok &= check("sigaction USR2", (long)syscall3(SYS_LNX64_SIGACTION,
        SIGUSR2_, (uint64_t)&sa, 0), 0);

    sa.mask[0] = 1ULL << (SIGUSR2_ - 1);
    ok &= check("sigaction USR1 sa_mask", (long)syscall3(SYS_LNX64_SIGACTION,
        SIGUSR1_, (uint64_t)&sa, 0), 0);

    handled_count = 0;
    last_sig = 0;
    handler_mask = -1;
    test_nested_sa_mask = 1;
    ok &= check("kill USR1 for sa_mask", (long)syscall2(SYS_KILL,
        (uint64_t)syscall0(SYS_GETPID), SIGUSR1_), 0);
    (void)syscall0(SYS_GETPID); /* 让 rt_sigreturn 后的 pending USR2 投递 */
    test_nested_sa_mask = 0;

    ok &= check("sa_mask handler ran twice", handled_count, 2);
    ok &= check("sa_mask nested last sig", last_sig, SIGUSR2_);
    ok &= check("sa_mask handler mask", handler_mask,
                (long)((1ULL << (SIGUSR1_ - 1)) | (1ULL << (SIGUSR2_ - 1))));

    oldmask = 0xFFFFFFFFFFFFFFFFULL;
    ok &= check("sa_mask restored after return", (long)syscall3(SYS_LNX64_SIGPROCMASK,
        99, 0, (uint64_t)&oldmask), 0);
    ok &= check("sa_mask old mask zero", (long)oldmask, 0);
    sa.mask[0] = 0;

    /* ---- prlimit64：只读快照 + 写限制明确 EPERM ---- */
    uint64_t lim[2] = {0, 0};
    ok &= check("prlimit stack", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, RLIMIT_STACK_, 0, (uint64_t)lim), 0);
    ok &= check("stack cur 1MB", (long)lim[0], 0x100000);
    ok &= check("stack max 1MB", (long)lim[1], 0x100000);

    lim[0] = lim[1] = 0;
    ok &= check("prlimit nofile", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, RLIMIT_NOFILE_, 0, (uint64_t)lim), 0);
    /* m5-00 起默认 RLIMIT_NOFILE 提升为 2048（socket fd 高段 + 更多文件）。 */
    ok &= check("nofile max 2048", (long)lim[1], 2048);

    lim[0] = lim[1] = 0;
    ok &= check("prlimit AS", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, RLIMIT_AS_, 0, (uint64_t)lim), 0);
    ok &= check("AS max nonzero", lim[1] != 0 ? 1 : 0, 1);

    ok &= check("prlimit bad resource", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, 99, 0, (uint64_t)lim), -22);
    uint64_t newlim[2] = {0, 0};
    ok &= check("prlimit set EPERM", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, RLIMIT_STACK_, (uint64_t)newlim, 0), -1);
    ok &= check("prlimit no arg EINVAL", (long)syscall4(SYS_LNX64_PRLIMIT,
        0, RLIMIT_STACK_, 0, 0), -22);

    /* ---- mremap：收缩原地回收；增长走 MAYMOVE 并保留内容 ---- */
    long rm = (long)syscall6(SYS_MMAP_L, 0, 8192, PROT_RW, MAP_PRIVATE_ANON,
                             (uint64_t)-1, 0);
    ok &= check("mremap mmap 2 pages", rm > 0 ? 1 : 0, 1);
    if (rm > 0) {
        volatile unsigned char *q = (volatile unsigned char *)rm;
        q[0] = 0x5a; q[4095] = 0xa5; q[4096] = 0x11; q[8191] = 0x22;
    }
    long grew = (long)syscall5(SYS_LNX64_MREMAP, (uint64_t)rm, 8192, 16384,
                               MREMAP_MAYMOVE, 0);
    ok &= check("mremap grow returns new", grew > 0 ? 1 : 0, 1);
    if (grew > 0) {
        volatile unsigned char *q = (volatile unsigned char *)grew;
        ok &= check("mremap keeps byte 0", q[0], 0x5a);
        ok &= check("mremap keeps page0 tail", q[4095], 0xa5);
        ok &= check("mremap keeps page1 head", q[4096], 0x11);
        ok &= check("mremap keeps page1 tail", q[8191], 0x22);
        ok &= check("mremap new tail zero", q[8192], 0);
        ok &= check("mremap new end zero", q[16383], 0);
    }
    long shrunk = grew > 0 ? (long)syscall5(SYS_LNX64_MREMAP, (uint64_t)grew,
                                             16384, 4096, 0, 0) : -1;
    ok &= check("mremap shrink in place", shrunk, grew);
    if (shrunk > 0) {
        volatile unsigned char *q = (volatile unsigned char *)shrunk;
        ok &= check("mremap shrink keeps byte 0", q[0], 0x5a);
        ok &= check("mremap shrink keeps tail", q[4095], 0xa5);
        ok &= check("munmap mremap result", (long)syscall2(SYS_MUNMAP_L,
            (uint64_t)shrunk, 4096), 0);
    }
    ok &= check("mremap unaligned EINVAL", (long)syscall5(SYS_LNX64_MREMAP,
        (uint64_t)0x64000001ULL, 4096, 8192, MREMAP_MAYMOVE, 0), -22);
    ok &= check("mremap zero size EINVAL", (long)syscall5(SYS_LNX64_MREMAP,
        (uint64_t)0x67FFF000ULL, 0, 8192, MREMAP_MAYMOVE, 0), -22);
    ok &= check("mremap fixed without maymove EINVAL", (long)syscall5(SYS_LNX64_MREMAP,
        (uint64_t)0x67FFF000ULL, 4096, 8192, 2, 0x67000000ULL), -22);
    ok &= check("mremap unmapped EFAULT", (long)syscall5(SYS_LNX64_MREMAP,
        (uint64_t)0x67FFF000ULL, 4096, 8192, MREMAP_MAYMOVE, 0), -14);

    /* m5-00 起 vfork 复用 fork（dash 需要），不再是 ENOSYS；子进程立即退出并回收。 */
    {
        long vf = (long)syscall0(SYS_VFORK);
        if (vf == 0) exit(0);
        int vst = 0;
        int vwr = (vf > 0) ? waitpid((int)vf, &vst, 0) : -1;
        ok &= check("vfork forks child", (vf > 0 && vwr == (int)vf) ? 1 : 0, 1);
    }

    out(ok ? "[SYS04B] RESULT: PASS\n" : "[SYS04B] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
