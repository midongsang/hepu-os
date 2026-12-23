/* M1/C2 探针：owner 退出时远程线程正停在长内核 syscall（nanosleep 10s）。
 * 主线程创建 worker，等 kernel 把 worker offer/dispatch 到 AP 后不 join
 * 直接退出；worker 在 sys_sleep 内核等待循环中必须通过安全取消点
 * [UTREMOTE] cancel 回收，不能拖到 3s cancel timeout 或释放已用页表。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>

static volatile int g_entered;

static void *sleep_worker(void *arg)
{
    (void)arg;
    g_entered = 1;
    /* 10s 内核睡眠；owner 约 0.8s 后退出，正常应由安全取消点立刻打断。 */
    usleep(10000000ULL);
    return NULL;
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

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

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[M1:sleepcancel] start\n");
    pthread_t th;
    if (pthread_create(&th, NULL, sleep_worker, NULL) != 0) {
        printf("[M1:sleepcancel] FAIL pthread_create\n");
        return 1;
    }
    uint64_t t0 = now_ms();
    while (!g_entered && now_ms() - t0 < 3000)
        __asm__ volatile("pause" ::: "memory");
    if (!g_entered) {
        printf("[M1:sleepcancel] FAIL worker not entered\n");
        return 1;
    }
    /* 留时间让 BSP tick offer、AP dispatch，并让 worker 进入 usleep 内核等待。 */
    spin_user_ms(800);
    printf("[M1:sleepcancel] owner-exit\n");
    syscall(SYS_exit, 0);
    for (;;) __asm__ volatile("pause" ::: "memory");
}
