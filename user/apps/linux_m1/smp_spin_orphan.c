/* M1/C2 探针：owner 主线程退出时回收 AP 上仍在用户态运行的远程线程。
 * 主线程创建一个只做用户态自旋的 pthread worker，让 BSP 用户态 tick 把
 * 它 offer 给 AP runner；随后主线程不 join，直接 SYS_exit 退出进程。内核
 * 必须在释放页表前取消 AP 上的 active 远程线程（串口 [UTREMOTE] cancel），
 * 然后正常返回 shell；不能带着已释放 CR3 继续跑或挂死。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>

static volatile int g_spin = 1;
static volatile int g_entered;

static void *spin_worker(void *arg)
{
    (void)arg;
    __sync_synchronize();
    g_entered = 1;
    while (g_spin) __asm__ volatile("pause" ::: "memory");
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
    printf("[M1:smpmulti] orphan start\n");
    pthread_t th;
    if (pthread_create(&th, NULL, spin_worker, NULL) != 0) {
        printf("[M1:smpmulti] orphan FAIL pthread_create\n");
        return 1;
    }
    uint64_t t0 = now_ms();
    while (!g_entered && now_ms() - t0 < 3000)
        __asm__ volatile("pause" ::: "memory");
    if (!g_entered) {
        printf("[M1:smpmulti] orphan FAIL worker not entered\n");
        return 1;
    }
    /* 留在用户态，让 BSP tick 把 worker offer 到 AP runner 并真正 dispatch；
     * 然后主线程不 join 直接退出整个进程。 */
    spin_user_ms(800);
    printf("[M1:smpmulti] orphan owner-exit\n");
    syscall(SYS_exit, 0);
    for (;;) __asm__ volatile("pause" ::: "memory");
}
