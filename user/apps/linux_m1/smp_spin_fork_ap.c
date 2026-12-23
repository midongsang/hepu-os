/* M1/C2 定向探针：父进程在 AP 上 fork，子进程应被放到 BSP 并真正运行，
 * 而不是被 waitpid 迁移回父核。
 * 主进程在 BSP fork 出 child（放置策略将其放到 AP）；child 在 AP 上再
 * fork 出 grandchild（父核为 AP，唯一其他在线核是 BSP），随后 child 在
 * AP 上 waitpid。SMP2 阶段串口应出现 [FORKPLACE] parent_cpu=0x1
 * target_cpu=0x0，且 grandchild 在 BSP 完成并正常退出。 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include <sys/wait.h>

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

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[M1:forkap] start\n");
    pid_t child = fork();
    if (child < 0) {
        printf("[M1:forkap] FAIL fork child\n");
        return 1;
    }
    if (child == 0) {
        printf("[M1:forkap] child pid=%d fork grandchild\n", (int)getpid());
        pid_t grand = fork();
        if (grand < 0) {
            printf("[M1:forkap] FAIL child fork grandchild\n");
            _exit(2);
        }
        if (grand == 0) {
            printf("[M1:forkap] grandchild pid=%d running\n", (int)getpid());
            spin_ms(120);
            printf("[M1:forkap] grandchild done\n");
            _exit(0);
        }
        printf("[M1:forkap] child pid=%d waiting grandchild=%d\n",
               (int)getpid(), (int)grand);
        int st = 0;
        pid_t w = waitpid(grand, &st, 0);
        int ok = (w == grand && WIFEXITED(st) && WEXITSTATUS(st) == 0);
        printf("[M1:forkap] child wait w=%d st=0x%x ok=%d\n",
               (int)w, st, ok);
        _exit(ok ? 0 : 3);
    }
    printf("[M1:forkap] parent pid=%d child=%d waiting\n",
           (int)getpid(), (int)child);
    int st = 0;
    pid_t w = waitpid(child, &st, 0);
    int ok = (w == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    printf("[M1:forkap] parent wait w=%d st=0x%x ok=%d\n",
           (int)w, st, ok);
    printf("[M1:forkap] RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
