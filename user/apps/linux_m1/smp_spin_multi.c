/* M1/C2 探针：跨 owner（进程）共享 AP uthread runner + 远程阻塞让出 +
 * 同 owner 多条远程线程。两个子进程各创建两个 pthread worker，worker 进入
 * FUTEX_WAIT 时远程 runner 让出 AP；主线程在用户态自旋并稍后唤醒。探针
 * 要求两个子进程的 4 个 worker 都完成 futex 阻塞/唤醒/退出，且串口出现
 * yield、跨 owner 调度与每个 owner 至少 2 条不同 tid 的远程 dispatch。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/futex.h>

#define NWORKERS 2
static volatile int g_word[NWORKERS];
static volatile int g_entered[NWORKERS];
static volatile int g_done[NWORKERS];
static volatile int g_wait_ret[NWORKERS];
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
    int id = (int)((intptr_t)arg & 0xFF);
    int wi = (int)(((intptr_t)arg >> 8) & 0xFF);
    printf("[M1:smpmulti] child%d worker%d enter\n", id, wi);
    __sync_synchronize();
    g_entered[wi] = 1;
    long r = futex_wait(&g_word[wi], 0);
    printf("[M1:smpmulti] child%d worker%d wait_ret=%ld\n", id, wi, r);
    g_wait_ret[wi] = (int)r;
    if (r != 0 || g_word[wi] != 1) g_bad = 1;
    __sync_synchronize();
    g_done[wi] = 1;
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
    for (int wi = 0; wi < NWORKERS; wi++) {
        g_word[wi] = 0;
        g_entered[wi] = 0;
        g_done[wi] = 0;
        g_wait_ret[wi] = -1;
    }
    g_bad = 0;
    pthread_t th[NWORKERS];
    for (int wi = 0; wi < NWORKERS; wi++) {
        if (pthread_create(&th[wi], NULL, wait_worker,
                           (void *)(intptr_t)(id | (wi << 8))) != 0) {
            printf("[M1:smpmulti] child%d FAIL pthread_create %d\n", id, wi);
            return 1;
        }
    }
    for (int wi = 0; wi < NWORKERS; wi++) {
        if (!wait_flag(&g_entered[wi], 3000)) {
            printf("[M1:smpmulti] child%d FAIL worker%d not entered\n", id, wi);
            _exit(1);
        }
    }
    /* 保持用户态自旋，让 BSP tick 有机会把同 owner 两条 READY 线程以及
     * 另一 owner 的线程轮流 offer 给共享 AP runner。 */
    spin_ms(700);
    for (int wi = 0; wi < NWORKERS; wi++) {
        g_word[wi] = 1;
        __sync_synchronize();
        long wk = futex_wake(&g_word[wi], 1);
        printf("[M1:smpmulti] child%d wake%d wk=%ld\n", id, wi, wk);
    }
    int fails = 0;
    for (int wi = 0; wi < NWORKERS; wi++) {
        if (!wait_flag(&g_done[wi], 3000)) {
            printf("[M1:smpmulti] child%d FAIL worker%d not woken\n", id, wi);
            _exit(1);
        }
    }
    for (int wi = 0; wi < NWORKERS; wi++) {
        int j = pthread_join(th[wi], NULL);
        printf("[M1:smpmulti] child%d worker%d ret=%d join=%d\n",
               id, wi, g_wait_ret[wi], j);
        if (j != 0 || g_wait_ret[wi] != 0) fails = 1;
    }
    printf("[M1:smpmulti] child%d bad=%d\n", id, g_bad);
    return (fails || g_bad) ? 1 : 0;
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
    spin_user_ms(1800);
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
