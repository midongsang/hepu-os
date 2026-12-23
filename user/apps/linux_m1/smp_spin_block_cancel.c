/* M1/C2 探针：owner 退出时远程线程正停在非 sleep 阻塞 syscall（pipe read）。
 * 主线程创建 worker，worker 在无数据且写端保持打开的 pipe 上阻塞 read；
 * 主线程约 0.8 秒后不 join 直接 SYS_exit。远程线程必须在内核等待循环的
 * 安全取消点被回收（[UTREMOTE] cancel-kernel），不能拖到 3s cancel timeout，
 * 也不能让 AP 继续使用即将释放的 owner 页表。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>

static int g_pipe[2];

/* 单核没有远程 runner；且本地 uthread 在 pipe read 内核循环中会独占
 * 唯一 CPU（内核态收不到用户态 tick），主线程无法退出。该边界已登记
 * OPEN-UT-BLOCK-01，本探针只在 >=2 CPU 时进入阻塞 read 场景。 */
static int online_cpus(void)
{
    int fd = open("/proc/cpuinfo", O_RDONLY);
    if (fd < 0) return 1;
    char buf[4096];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 1;
    buf[n] = 0;
    int cpus = 0;
    char *p = buf;
    while ((p = strstr(p, "processor")) != NULL) { cpus++; p += 9; }
    return cpus;
}
static volatile int g_entered;

static void *block_worker(void *arg)
{
    (void)arg;
    char c;
    g_entered = 1;
    /* 无数据、写端仍开：阻塞在 pipe read 内核等待循环。 */
    ssize_t rr;
    do { rr = read(g_pipe[0], &c, 1); } while (rr < 0 && errno == EINTR);
    (void)rr;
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
    printf("[M1:blockcancel] start\n");
    if (online_cpus() < 2) {
        printf("[M1:blockcancel] skip-smp1 (no remote runner)\n");
        return 0;
    }
    if (pipe(g_pipe) != 0) {
        printf("[M1:blockcancel] FAIL pipe\n");
        return 1;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, block_worker, NULL) != 0) {
        printf("[M1:blockcancel] FAIL pthread_create\n");
        return 1;
    }
    uint64_t t0 = now_ms();
    while (!g_entered && now_ms() - t0 < 3000)
        __asm__ volatile("pause" ::: "memory");
    if (!g_entered) {
        printf("[M1:blockcancel] FAIL worker not entered\n");
        return 1;
    }
    /* 留时间让 BSP tick offer、AP dispatch，并让 worker 进入 pipe read 等待循环。 */
    spin_user_ms(800);
    printf("[M1:blockcancel] owner-exit\n");
    syscall(SYS_exit, 0);
    for (;;) __asm__ volatile("pause" ::: "memory");
}
