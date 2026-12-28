/* OPEN-SIG-FLAGS-01: rt_sigaction sa_flags 保存/回读、未支持标志拒绝、
 * SA_NODEFER 屏蔽语义与 fork 继承探针。临时验证夹具，不纳入产品代码。 */
#include "../ulib.h"

#define SIGUSR1_       10
#define SIGUSR2_       12
#define SA_SIGINFO_    0x00000004ULL
#define SA_RESTORER_   0x04000000ULL
#define SA_RESTART_    0x10000000ULL
#define SA_ONSTACK_    0x08000000ULL
#define SA_NODEFER_    0x40000000ULL

static volatile long fails = 0;
static volatile long seen_count = 0;
static volatile long last_sig = 0;
static volatile uint64_t seen_mask = ~0ULL;

struct ksa {
    void (*handler)(int);
    uint64_t flags;
    void (*restorer)(void);
    uint64_t mask;
};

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
    char b[18]; int i = 0;
    out("0x");
    if (!v) { write(STDOUT_FILENO, "0", 1); return; }
    while (v > 0 && i < 16) { int d = (int)(v & 0xF); b[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void okmsg(const char *name, int ok)
{
    out(ok ? "[SIGFLAGS] ok   " : "[SIGFLAGS] FAIL ");
    out(name); out("\n");
    if (!ok) fails++;
}
static int check_dec(const char *name, long got, long want)
{
    int ok = (got == want);
    okmsg(name, ok);
    if (!ok) { out("  got="); out_dec(got); out(" want="); out_dec(want); out("\n"); }
    return ok;
}
static int check_u64(const char *name, uint64_t got, uint64_t want)
{
    int ok = (got == want);
    okmsg(name, ok);
    if (!ok) { out("  got="); out_hex(got); out(" want="); out_hex(want); out("\n"); }
    return ok;
}

static void on_sig(int sig)
{
    last_sig = sig;
    seen_mask = ~0ULL;
    (void)syscall3(SYS_LNX64_SIGPROCMASK, 99, 0, (uint64_t)&seen_mask);
    seen_count++;
}

__attribute__((naked)) static void sig_restorer(void)
{
    __asm__ volatile(
        "mov $75, %rax\n"
        "syscall\n"
        "ud2\n");
}

static long sa_call(int signo, const struct ksa *act, struct ksa *old)
{
    return (long)syscall3(SYS_LNX64_SIGACTION, (uint64_t)signo,
                          (uint64_t)act, (uint64_t)old);
}
static void clear_sa(struct ksa *sa)
{
    for (unsigned i = 0; i < sizeof(*sa); i++) ((unsigned char *)sa)[i] = 0;
}
static void fill_sa(struct ksa *sa, void (*handler)(int), uint64_t flags,
                    void (*restorer)(void), uint64_t mask)
{
    clear_sa(sa);
    sa->handler = handler;
    sa->flags = flags;
    sa->restorer = restorer;
    sa->mask = mask;
}
static void read_mask(uint64_t *m)
{
    *m = ~0ULL;
    (void)syscall3(SYS_LNX64_SIGPROCMASK, 99, 0, (uint64_t)m);
}

int main(void)
{
    struct ksa sa, old;
    uint64_t m = 0;
    int mypid = (int)syscall0(SYS_GETPID);

    /* 1. 初始读取应为零化动作。 */
    clear_sa(&old);
    check_dec("initial read rc", sa_call(SIGUSR1_, 0, &old), 0);
    check_dec("initial handler 0", (long)old.handler, 0);
    check_u64("initial flags 0", old.flags, 0);

    /* 2. 安装 SA_RESTORER|SA_RESTART|SA_NODEFER，回读必须保留 flags。 */
    uint64_t f1 = SA_RESTORER_ | SA_RESTART_ | SA_NODEFER_;
    uint64_t m1 = 1ULL << (SIGUSR2_ - 1);
    fill_sa(&sa, on_sig, f1, sig_restorer, m1);
    check_dec("install flags action", sa_call(SIGUSR1_, &sa, 0), 0);
    clear_sa(&old);
    check_dec("readback flags rc", sa_call(SIGUSR1_, 0, &old), 0);
    check_dec("readback handler", (long)old.handler == (long)on_sig, 1);
    check_dec("readback restorer", (long)old.restorer == (long)sig_restorer, 1);
    check_u64("readback flags full", old.flags, f1);
    check_u64("readback mask", old.mask, m1);

    /* 3. 未支持 flags 必须 EINVAL 且不能部分改写动作。 */
    fill_sa(&sa, on_sig, SA_RESTORER_ | SA_SIGINFO_, sig_restorer, 0);
    check_dec("reject SA_SIGINFO", sa_call(SIGUSR1_, &sa, 0), -22);
    fill_sa(&sa, on_sig, SA_RESTORER_ | SA_ONSTACK_, sig_restorer, 0);
    check_dec("reject SA_ONSTACK", sa_call(SIGUSR1_, &sa, 0), -22);
    fill_sa(&sa, on_sig, SA_RESTORER_ | 0x20ULL, sig_restorer, 0);
    check_dec("reject unknown flag", sa_call(SIGUSR1_, &sa, 0), -22);
    clear_sa(&old);
    check_dec("reject kept read rc", sa_call(SIGUSR1_, 0, &old), 0);
    check_u64("reject kept flags", old.flags, f1);
    check_u64("reject kept mask", old.mask, m1);

    /* 4. SA_NODEFER：handler 内当前信号不被额外屏蔽，sa_mask 仍生效。 */
    seen_count = 0;
    last_sig = 0;
    check_dec("kill for NODEFER", (long)syscall2(SYS_KILL, (uint64_t)mypid, SIGUSR1_), 0);
    check_dec("NODEFER handler count", seen_count, 1);
    check_dec("NODEFER sig", last_sig, SIGUSR1_);
    check_dec("NODEFER self bit clear", (long)((seen_mask >> (SIGUSR1_ - 1)) & 1ULL), 0);
    check_dec("NODEFER sa_mask applied", (long)((seen_mask >> (SIGUSR2_ - 1)) & 1ULL), 1);
    read_mask(&m);
    check_u64("NODEFER mask restored", m, 0);

    /* 5. 默认行为（未设 SA_NODEFER）：handler 内当前信号被屏蔽。 */
    uint64_t f2 = SA_RESTORER_ | SA_RESTART_;
    fill_sa(&sa, on_sig, f2, sig_restorer, 0);
    check_dec("install default action", sa_call(SIGUSR1_, &sa, 0), 0);
    clear_sa(&old);
    check_dec("readback default rc", sa_call(SIGUSR1_, 0, &old), 0);
    check_u64("readback RESTART+restorer", old.flags, f2);
    seen_count = 0;
    seen_mask = 0;
    check_dec("kill for default mask", (long)syscall2(SYS_KILL, (uint64_t)mypid, SIGUSR1_), 0);
    check_dec("default handler count", seen_count, 1);
    check_dec("default self bit blocked", (long)((seen_mask >> (SIGUSR1_ - 1)) & 1ULL), 1);

    /* 6. fork 继承 handler/restorer/flags/mask。 */
    fill_sa(&sa, on_sig, f1, sig_restorer, m1);
    check_dec("install before fork", sa_call(SIGUSR1_, &sa, 0), 0);
    int child = fork();
    if (child == 0) {
        clear_sa(&old);
        if (sa_call(SIGUSR1_, 0, &old) != 0) exit(21);
        if ((long)old.handler != (long)on_sig) exit(22);
        if ((long)old.restorer != (long)sig_restorer) exit(23);
        if (old.flags != f1) exit(24);
        if (old.mask != m1) exit(25);
        exit(0);
    }
    if (child < 0) {
        okmsg("fork child", 0);
    } else {
        int st = -1;
        int wr = waitpid(child, &st, 0);
        check_dec("fork waitpid", wr, child);
        check_dec("fork inherited flags exit", (st >> 8) & 0xff, 0);
    }

    /* 7. 重置为 SIG_DFL 后 flags/restorer/mask 清空。 */
    fill_sa(&sa, 0, 0, 0, 0);
    check_dec("reset action", sa_call(SIGUSR1_, &sa, 0), 0);
    clear_sa(&old);
    check_dec("reset read rc", sa_call(SIGUSR1_, 0, &old), 0);
    check_dec("reset handler 0", (long)old.handler, 0);
    check_dec("reset restorer 0", (long)old.restorer, 0);
    check_u64("reset flags 0", old.flags, 0);
    check_u64("reset mask 0", old.mask, 0);

    if (fails == 0) out("[SIGFLAGS] RESULT: PASS\n");
    else { out("[SIGFLAGS] RESULT: FAIL count="); out_dec(fails); out("\n"); }
    return fails ? 1 : 0;
}

void _start(void) { exit(main()); }