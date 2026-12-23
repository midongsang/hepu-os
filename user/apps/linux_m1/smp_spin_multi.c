/* M1/C2 探针：跨 owner（进程）共享 AP uthread runner + 远程阻塞让出。
 * 两个子进程各自创建一个 pthread worker，worker 进入 FUTEX_WAIT 时远程
 * runner 让出 AP；主线程在用户态自旋并稍后唤醒。探针要求两个子进程都
 * 完成 futex 阻塞/唤醒/退出，且串口出现 yield 与不同 owner 的远程调度。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/futex.h>

static volatile int g_word;
static volatile int g_entered;
static volatile int g_done;
static volatile int g_wait_ret = -1;
static volatile int g_bad;

static long futex_wait(volatile int *addr, int val)
{
    return syscall(SYS_futex, (int *)addr, FUTEX_WAIT, val, NULL, NULL, 0);
}

static long futex_wake(volatile int *addr, int n)
{
    return syscall(SYS_futex, (int *)addr, FUTEX_WAKE, n, NULL, NULL, 0);
}

static void *wait_worker(void *arg)
{
    int id = (int)(intptr_t)arg;
    printf("[M1:smpmulti] child%d worker enter\n", id);
    __sync_synchronize();
    g_entered = 1;
    long r = futex_wait(&g_word, 0);
    printf("[M1:smpmulti] child%d worker wait_ret=%ld\n", id, r);
    g_wait_ret = (int)r;
    if (r != 0 || g_word != 1) g_bad = 1;
    __sync_synchronize();
    g_done = 1;
    return NULL;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void spin_ms(uint64_t ms)
{
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < ms)
        __asm__ volatile("pause" ::: "memory");
}

/* 让父进程留在用户态自旋（偶尔查时间），给 BSP 用户态 tick 机会把两个
 * 子进程的 READY worker 都 offer 给 AP runner；若直接 waitpid，BSP 停在
 * 内核循环里收不到用户态 tick，第二个 owner 的 worker 只能在 AP 本地跑。 */
static void spin_user_ms(uint64_t ms)
{
    uint64_t t0 = now_ms();
    volatile uint64_t k = 0;
    for (;;) {
        if ((k & 0x3FFFFULL) == 0 && now_ms() - t0 >= ms) break;
        k++;
        __asm__ volatile("pause" ::: "memory");
    }
}

static int wait_flag(volatile int *p, uint64_t ms)
{
    uint64_t t0 = now_ms();
    while (!*p && now_ms() - t0 < ms)
        __asm__ volatile("pause" ::: "memory");
    return *p != 0;
}

static int run_child(int id)
{
    g_word = 0;
    g_entered = 0;
    g_done = 0;
    g_wait_ret = -1;
    g_bad = 0;
    pthread_t th;
    if (pthread_create(&th, NULL, wait_worker, (void *)(intptr_t)id) != 0) {
        printf("[M1:smpmulti] child%d FAIL pthread_create\n", id);
        return 1;
    }
    if (!wait_flag(&g_entered, 3000)) {
        printf("[M1:smpmulti] child%d FAIL worker not entered\n", id);
        _exit(1);
    }
    /* 保持用户态自旋，让 BSP tick 有机会把本进程及其他进程的 READY 线程
     * 轮流 offer 给共享 AP runner；远程 worker 此时应在 futex_wait 让出。 */
    spin_ms(500);
    g_word = 1;
    __sync_synchronize();
    long wk = futex_wake(&g_word, 1);
    printf("[M1:smpmulti] child%d wake wk=%ld\n", id, wk);
    if (!wait_flag(&g_done, 3000)) {
        printf("[M1:smpmulti] child%d FAIL worker not woken (wk=%ld)\n", id, wk);
        _exit(1);
    }
    int j = pthread_join(th, NULL);
    printf("[M1:smpmulti] child%d ret=%d join=%d bad=%d\n",
           id, g_wait_ret, j, g_bad);
    return (j != 0 || g_bad || g_wait_ret != 0) ? 1 : 0;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[M1:smpmulti] start\n");
    pid_t pids[2];
    for (int i = 0; i < 2; i++) {
        pid_t p = fork();
        if (p < 0) {
            printf("[M1:smpmulti] FAIL fork %d\n", i);
            return 1;
        }
        if (p == 0)
            _exit(run_child(i));
        pids[i] = p;
    }
    spin_user_ms(1200);
    int fails = 0;
    for (int i = 0; i < 2; i++) {
        int st = 0;
        pid_t w = waitpid(pids[i], &st, 0);
        if (w != pids[i] || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
            printf("[M1:smpmulti] FAIL wait child%d w=%d st=0x%x\n",
                   i, (int)w, st);
            fails++;
        }
    }
    printf("[M1:smpmulti] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}