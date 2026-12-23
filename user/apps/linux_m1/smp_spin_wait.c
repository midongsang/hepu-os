/* M1/C2 探针：远程用户线程的 futex 阻塞/唤醒与退出生命周期。
 * 与 smp_spin 一样按可执行文件名 opt-in 到 AP runner。主线程留在用户态
 * 自旋让 BSP tick 把 worker offer 给 AP；worker 在 AP 上进入 FUTEX_WAIT
 * （远程阻塞），主线程写入并 FUTEX_WAKE 后在 AP 原地恢复，重复 3 轮，
 * 最后 pthread_join 验证 CLONE_CHILD_CLEARTID -> futex 唤醒与远程 exit。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/futex.h>

static volatile int g_word;
static volatile int g_entered[3];
static volatile int g_done[3];
static volatile int g_wait_ret[3];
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
    (void)arg;
    for (int i = 0; i < 3; i++) {
        g_word = 0;
        __sync_synchronize();
        g_entered[i] = 1;
        long r = futex_wait(&g_word, 0);
        g_wait_ret[i] = (int)r;
        if (r != 0 || g_word != 1) g_bad = 1;
        __sync_synchronize();
        g_done[i] = 1;
    }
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

static int wait_flag(volatile int *p, uint64_t ms)
{
    uint64_t t0 = now_ms();
    while (!*p && now_ms() - t0 < ms)
        __asm__ volatile("pause" ::: "memory");
    return *p != 0;
}

int main(void)
{
    printf("[M1:smpwait] start\n");
    pthread_t th;
    if (pthread_create(&th, NULL, wait_worker, NULL) != 0) {
        printf("[M1:smpwait] FAIL pthread_create\n");
        return 1;
    }
    for (int i = 0; i < 3; i++) {
        if (!wait_flag(&g_entered[i], 3000)) {
            printf("[M1:smpwait] FAIL round %d not entered\n", i);
            return 1;
        }
        /* 用户态自旋让 BSP tick 把 worker offer 给 AP，并等它在 AP 上阻塞。 */
        spin_ms(60);
        g_word = 1;
        __sync_synchronize();
        long wk = futex_wake(&g_word, 1);
        if (!wait_flag(&g_done[i], 3000)) {
            printf("[M1:smpwait] FAIL round %d not woken (wk=%ld)\n", i, wk);
            return 1;
        }
    }
    int j = pthread_join(th, NULL);
    printf("[M1:smpwait] ret=%d,%d,%d done=%d,%d,%d join=%d bad=%d\n",
           g_wait_ret[0], g_wait_ret[1], g_wait_ret[2],
           g_done[0], g_done[1], g_done[2], j, g_bad);
    if (j != 0 || g_bad || g_wait_ret[0] || g_wait_ret[1] || g_wait_ret[2] ||
        !g_done[0] || !g_done[1] || !g_done[2]) {
        printf("[M1:smpwait] RESULT: FAIL\n");
        return 1;
    }
    printf("[M1:smpwait] RESULT: PASS\n");
    return 0;
}
