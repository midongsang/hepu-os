/* M1 探针：fork —— 子进程从 syscall 返回点继续、独立地址空间、waitpid 回收 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>

int main(void)
{
    printf("==== fork_test ====\n");
    int fails = 0;
    pid_t p = fork();
    if (p < 0) {
        printf("[M1:fork] FAIL fork errno=%d\n", errno);
        return 1;
    }
    if (p == 0) {
        /* 子进程：能回到用户态并执行 write 就算 fork 语义成立 */
        write(1, "[M1:fork] child alive\n", 22);
        _exit(7);
    }
    printf("[M1:fork] parent child=%d\n", (int)p);
    int st = 0;
    pid_t w = waitpid(p, &st, 0);
    if (w != p) {
        printf("[M1:fork] FAIL waitpid ret=%d errno=%d\n", (int)w, errno);
        fails++;
    } else {
        printf("[M1:fork] wait status=0x%x\n", st);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 7) {
            printf("[M1:fork] FAIL child status\n");
            fails++;
        }
    }
    printf("[M1:fork] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
