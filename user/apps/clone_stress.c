/* SEC-02: SMP2 下 clone 线程生命周期压力
 *
 * 父进程 fork 一个子进程；两个进程分别在 BSP/AP 上并发创建 6 条
 * CLONE_VM 线程，每条线程在共享地址空间里做原子计数后 thread_exit。
 * 断言：
 *   1) 两个进程各 6 条线程都真正跑起来（started==6）；
 *   2) 所有线程都完成计数并退出（done==6）；
 *   3) 计数没有丢失（sum==6*20000）。
 * 这覆盖父/子进程各自的共享页表、线程槽位和 clone 引用计数在 SMP2
 * 下的并发创建/回收；不把线程迁移到另一核（当前 clone 保持同核亲和）。
 */
#include "../ulib.h"

#define CLONE_VM             0x00000100
#define CLONE_PARENT_SETTID  0x00100000
#define THREADS              6
#define ITERS                20000

static volatile long g_started;
static volatile long g_done;
static volatile long g_sum;
static int g_tid[THREADS];

/* 不用 sleep(10)：它在 ulib 里是 1,000,000 次 volatile 递减，QEMU 下
 * 被时钟抢占后一轮睡眠要跨很多个 tick，会把 watchdog 窗口耗光。
 * 这里只要一个短忙等，让主线程频繁检查 g_done，同时仍被时钟抢占。 */
static void short_pause(void)
{
    volatile long n = 20000;
    while (n > 0) n--;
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

static int run_stress(const char *tag)
{
    g_started = 0; g_done = 0; g_sum = 0;
    for (int i = 0; i < THREADS; i++) g_tid[i] = 0;

    for (int i = 0; i < THREADS; i++) {
        uint64_t stack = 0x6D000000ULL + (uint64_t)i * 0x20000ULL;
        long r = (long)syscall5(SYS_CLONE, CLONE_VM | CLONE_PARENT_SETTID,
                                stack, (uint64_t)&g_tid[i], 0, 0);
        if (r == 0) {
            __sync_fetch_and_add(&g_started, 1);
            for (int k = 0; k < ITERS; k++)
                __sync_fetch_and_add(&g_sum, 1);
            __sync_fetch_and_add(&g_done, 1);
            thread_exit();
            /* thread_exit 的正常语义是不返回；若内核找不到可切换的兄弟
             * 线程而返回，绝不能落进 sleep() 的栈写入（实测 rsp 正好在
             * 线程栈顶时会写栈外页触发 #PF，掩盖真正的调度问题）。
             * 这里显式报错退出，让门禁看到可诊断的失败。 */
            out("[CSTRESS] thread_exit returned\n");
            exit(4);
        }
        if (r < 0) {
            out("[CSTRESS] "); out(tag); out(" clone fail at "); out_dec(i); out("\n");
            return 2;
        }
    }

    long spin = 0;
    while (g_done < THREADS && spin < 5000) {
        short_pause(); spin++;
    }

    out("[CSTRESS] "); out(tag);
    out(" started="); out_dec(g_started);
    out(" done="); out_dec(g_done);
    out(" sum="); out_dec(g_sum); out("\n");

    if (g_started == THREADS && g_done == THREADS && g_sum == (long)THREADS * ITERS)
        return 0;
    return 3;
}

int main(void)
{
    int child = fork();
    if (child < 0) {
        out("[CSTRESS] RESULT: FAIL fork\n");
        return 1;
    }
    if (child == 0) {
        int rc = run_stress("child");
        out("[CSTRESS] child rc="); out_dec(rc); out("\n");
        exit(rc);
    }

    int prc = run_stress("parent");
    int status = -1;
    int wr = waitpid(child, &status, 0);

    out("[CSTRESS] parent rc="); out_dec(prc);
    out(" waitpid="); out_dec(wr);
    out(" status="); out_dec(status); out("\n");

    if (prc == 0 && wr == child && status == 0) {
        out("[CSTRESS] RESULT: PASS\n");
        return 0;
    }
    out("[CSTRESS] RESULT: FAIL\n");
    return 1;
}

void _start(void) { exit(main()); }
