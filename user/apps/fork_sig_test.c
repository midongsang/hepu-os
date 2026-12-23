/* SYS-06: fork 子进程独立信号身份探针
 *
 * 父：fork -> 等 300ms -> kill(child, SIGUSR1) -> waitpid
 * 子：安装 SIGUSR1 handler + naked restorer -> 循环 getpid 触发 syscall 返回投递
 * 断言：子 getpid != 父 PID；父 kill 后子 handler 计数 1；子 exit 0。
 *
 * 这个探针故意不复用 sig_test.c 的 self-kill 路径：它要证明
 * user_process_find(child_pid) 真的能找到子进程槽，父→子 pending 能落地。
 */
#include "../ulib.h"

static volatile long handled_count = 0;
static volatile long last_sig = 0;

static void on_sig(int sig)
{
    last_sig = sig;
    handled_count++;
}

/* 与 sig_test.c 相同：handler ret 后 RSP 指向 pretcode 之后，不能再 push。 */
__attribute__((naked)) static void sig_restorer(void)
{
    __asm__ volatile(
        "mov $75, %rax\n"   /* 原生 SYS_RT_SIGRETURN */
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

static int install_handler(void)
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
    return (int)syscall3(SYS_LNX64_SIGACTION, 10, (uint64_t)&sa, 0);
}

int main(void)
{
    int parent_pid = (int)syscall0(SYS_GETPID);
    int child = fork();
    if (child < 0) {
        out("[FSIG] FAIL fork\n");
        return 1;
    }

    if (child == 0) {
        int mypid = (int)syscall0(SYS_GETPID);
        out("[FSIG] child pid="); out_dec(mypid);
        out(" parent="); out_dec(parent_pid); out("\n");

        int ir = install_handler();
        out("[FSIG] child sigaction="); out_dec(ir); out("\n");
        if (ir != 0) { out("[FSIG] RESULT: FAIL\n"); exit(2); }

        /* getpid 是 syscall，返回用户态时 process64_deliver_signals 会投递
         * pending；handler 跑完经 restorer/rt_sigreturn 回到这里。 */
        for (int i = 0; i < 5000000 && !handled_count; i++) {
            (void)syscall0(SYS_GETPID);
        }

        if (handled_count == 1 && last_sig == 10 && mypid != parent_pid) {
            out("[FSIG] child handler ran, pid distinct\n");
            out("[FSIG] RESULT: PASS\n");
            exit(0);
        }
        out("[FSIG] child FAIL handled="); out_dec(handled_count);
        out(" last="); out_dec(last_sig);
        out(" mypid="); out_dec(mypid);
        out(" parent="); out_dec(parent_pid); out("\n");
        out("[FSIG] RESULT: FAIL\n");
        exit(3);
    }

    out("[FSIG] parent pid="); out_dec(parent_pid);
    out(" child="); out_dec(child); out("\n");

    /* 不依赖子进程先跑：即使信号先 pending，子进程装好 handler 后
     * 第一次 getpid syscall 返回时也会投递。子进程循环上限放大到
     * 5M，避免快机器上 200k 次 syscall 在 300ms 内跑完先 exit(3)。 */
    sleep(300);

    long kr = syscall2(SYS_KILL, (uint64_t)child, 10);
    out("[FSIG] parent kill="); out_dec(kr); out("\n");

    int status = -1;
    int wr = waitpid(child, &status, 0);
    out("[FSIG] parent waitpid="); out_dec(wr);
    out(" status="); out_dec(status); out("\n");

    if (kr == 0 && wr == child && status == 0) {
        out("[FSIG] RESULT: PASS\n");
        return 0;
    }
    out("[FSIG] RESULT: FAIL\n");
    return 1;
}

void _start(void) { exit(main()); }
