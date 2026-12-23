/* M1/C2 探针：BSP 主线程与 AP 远程 uthread 并发执行 mmap/mprotect/munmap
 * 与匿名页缺页，双向触发共享 PML4 的 TLB shootdown。每个线程独立做若干
 * 轮：映射 4 页匿名内存→逐页写读校验→mprotect 只读→恢复读写→munmap；
 * 同时另一核在改同一进程页表，验证并发 map/unmap/fault 下无数据错、无
 * shootdown 超时/卡死。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>

#define PAGE 4096UL
#define NPAGES 4UL
#define ROUNDS 80

static volatile int g_start;
static volatile int g_worker_entered;
static volatile int g_worker_rc = -1;
static volatile int g_main_rc = -1;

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

static int stress_loop(int id)
{
    int bad = 0;
    for (int r = 0; r < ROUNDS; r++) {
        uint8_t *p = mmap(NULL, PAGE * NPAGES, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            printf("[M1:smptlb] %s round=%d FAIL mmap\n", id ? "worker" : "main", r);
            return 1;
        }
        /* 触发匿名按需分页：两个线程同时在各自区间造成 PTE 并发映射。 */
        for (unsigned i = 0; i < NPAGES; i++)
            p[i * PAGE] = (uint8_t)(r + i + id * 37);
        for (unsigned i = 0; i < NPAGES; i++) {
            if (p[i * PAGE] != (uint8_t)(r + i + id * 37)) bad++;
        }
        /* 权限翻转也会修改 PTE 并触发跨核 shootdown。 */
        if (mprotect(p, PAGE * NPAGES, PROT_READ) != 0) bad++;
        for (unsigned i = 0; i < NPAGES; i++) {
            if (p[i * PAGE] != (uint8_t)(r + i + id * 37)) bad++;
        }
        if (mprotect(p, PAGE * NPAGES, PROT_READ | PROT_WRITE) != 0) bad++;
        for (unsigned i = 0; i < NPAGES; i++)
            p[i * PAGE] = (uint8_t)(r + i + id * 53 + 1);
        for (unsigned i = 0; i < NPAGES; i++) {
            if (p[i * PAGE] != (uint8_t)(r + i + id * 53 + 1)) bad++;
        }
        /* 解除映射同时释放物理页；另一核正在改同一 PML4，需要 shootdown。 */
        if (munmap(p, PAGE * NPAGES) != 0) bad++;
    }
    return bad ? 1 : 0;
}

static void *worker(void *arg)
{
    int id = (int)(intptr_t)arg;
    __sync_synchronize();
    g_worker_entered = 1;
    while (!g_start) __asm__ volatile("pause" ::: "memory");
    g_worker_rc = stress_loop(id);
    return NULL;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[M1:smptlb] start\n");
    pthread_t th;
    if (pthread_create(&th, NULL, worker, (void *)1) != 0) {
        printf("[M1:smptlb] FAIL pthread_create\n");
        return 1;
    }
    /* 用户态自旋：让 BSP tick 把 worker offer 给 AP runner 并等它先跑起来。 */
    uint64_t t0 = now_ms();
    int entered = 0;
    while (now_ms() - t0 < 2000) {
        if (g_worker_entered) { entered = 1; break; }
        __asm__ volatile("pause" ::: "memory");
    }
    if (!entered) {
        printf("[M1:smptlb] FAIL worker not entered\n");
        return 1;
    }
    spin_user_ms(50);
    g_start = 1;
    __sync_synchronize();
    g_main_rc = stress_loop(0);
    int j = pthread_join(th, NULL);
    printf("[M1:smptlb] main_rc=%d worker_rc=%d join=%d\n",
           g_main_rc, g_worker_rc, j);
    int fails = (g_main_rc != 0 || g_worker_rc != 0 || j != 0);
    printf("[M1:smptlb] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
