/* M1/C2 spike 探针：两个自旋 pthread 是否真能分跑两核。
 * 主线程在 BSP 记录 1 秒窗口内两条 worker 的计数增量；SMP2 下内核会把
 * 其中一条 READY 线程 offer 给 AP 上的 uthread runner（仅本探针 opt-in）。
 * 探针只要求两条 worker 都真实推进并能经 pthread_join 完整退出；
 * 双核并行度由宿主侧的 vCPU0/vCPU1 线程 CPU 采样佐证。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

static volatile int g_stop;
static volatile uint64_t g_ctr[2];

static void *spin_worker(void *arg)
{
    int id = (int)(intptr_t)arg;
    uint64_t n = 0;
    while (!g_stop) {
        n++;
        if ((n & 0xffff) == 0) {
            g_ctr[id] = n;
            __asm__ volatile("pause" ::: "memory");
        }
    }
    g_ctr[id] = n;
    return NULL;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

int main(void)
{
    pthread_t t0, t1;
    g_stop = 0;
    g_ctr[0] = g_ctr[1] = 0;
    printf("[M1:smp] start\n");
    if (pthread_create(&t0, NULL, spin_worker, (void *)(intptr_t)0) != 0 ||
        pthread_create(&t1, NULL, spin_worker, (void *)(intptr_t)1) != 0) {
        printf("[M1:smp] FAIL pthread_create\n");
        return 1;
    }

    /* 等两条 worker 至少各跑过一次；超时则直接失败，不伪造结果。 */
    uint64_t w0 = now_ms();
    while ((g_ctr[0] == 0 || g_ctr[1] == 0) && now_ms() - w0 < 3000) {
        __asm__ volatile("pause" ::: "memory");
    }
    if (g_ctr[0] == 0 || g_ctr[1] == 0) {
        g_stop = 1;
        printf("[M1:smp] FAIL workers did not start c0=%llu c1=%llu\n",
               (unsigned long long)g_ctr[0], (unsigned long long)g_ctr[1]);
        return 1;
    }

    uint64_t t_start = now_ms();
    uint64_t a0 = g_ctr[0], a1 = g_ctr[1];
    while (now_ms() - t_start < 1000)
        __asm__ volatile("pause" ::: "memory");
    uint64_t b0 = g_ctr[0], b1 = g_ctr[1];
    uint64_t elapsed = now_ms() - t_start;

    g_stop = 1;
    int j0 = pthread_join(t0, NULL);
    int j1 = pthread_join(t1, NULL);

    printf("[M1:smp] c0=%llu c1=%llu total0=%llu total1=%llu ms=%llu join=%d,%d\n",
           (unsigned long long)(b0 - a0), (unsigned long long)(b1 - a1),
           (unsigned long long)g_ctr[0], (unsigned long long)g_ctr[1],
           (unsigned long long)elapsed, j0, j1);
    if (j0 != 0 || j1 != 0 || b0 <= a0 || b1 <= a1) {
        printf("[M1:smp] RESULT: FAIL\n");
        return 1;
    }
    printf("[M1:smp] RESULT: PASS\n");
    return 0;
}
