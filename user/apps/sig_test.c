/* P0-4b: rt_sigreturn / sa_restorer 最小闭环探针
 *
 * 流程：安装 SIGUSR1 handler + naked restorer -> kill(self, SIGUSR1)
 *      -> 内核在用户栈构造 sigframe -> handler 返回 -> restorer 发 rt_sigreturn
 *      -> 内核恢复原 RIP/RSP/通用寄存器 -> 回到 kill 之后继续执行。
 */
#include "../ulib.h"

static volatile long handled_count = 0;
static volatile long last_sig = 0;

static void on_sig(int sig)
{
    last_sig = sig;
    handled_count++;
}

/* 必须保持 naked：handler ret 之后 RSP 正好指向 pretcode 之后，
 * 这里不能再 push，否则 rt_sigreturn 找不到帧头。 */
__attribute__((naked)) static void sig_restorer(void)
{
    __asm__ volatile(
        "mov $75, %rax\n"   /* 原生 SYS_RT_SIGRETURN = 75 */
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
    out(got == want ? "[SIG] ok   " : "[SIG] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}

int main(void)
{
    struct {
        void (*handler)(int);
        uint64_t flags;
        void (*restorer)(void);
        uint64_t mask;
    } sa;

    for (unsigned i = 0; i < sizeof(sa); i++) ((unsigned char *)&sa)[i] = 0;
    sa.handler = on_sig;
    sa.flags = 0x04000000; /* SA_RESTORER */
    sa.restorer = sig_restorer;

    int pid = (int)syscall0(SYS_GETPID);
    int ok = 1;
    ok &= check("getpid > 0", pid > 0 ? 1 : 0, 1);
    ok &= check("sigaction", (long)syscall3(SYS_LNX64_SIGACTION, 10, (uint64_t)&sa, 0), 0);
    ok &= check("kill USR1", (long)syscall2(SYS_KILL, (uint64_t)pid, 10), 0);

    /* kill 返回时投递出口已运行；handler/restorer 若失败，这里到不了。 */
    ok &= check("handler ran", handled_count, 1);
    ok &= check("handler sig", last_sig, 10);
    ok &= check("kill again", (long)syscall2(SYS_KILL, (uint64_t)pid, 10), 0);
    ok &= check("handler ran twice", handled_count, 2);

    out(ok ? "[SIG] RESULT: PASS\n" : "[SIG] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
