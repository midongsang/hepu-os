#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
int main(void) {
    printf("P0-4 PROBE START\n");
    fflush(stdout);
    char *argv[] = { "/bin/env_printer", "arg1", NULL };
    char *envp[] = { "PATH=/hepu/bin", "HEPU_ENV_OK=1", "HOME=/root", NULL };
    pid_t p = fork();
    if (p == 0) {
        execve("/bin/env_printer", argv, envp);
        printf("ENVP EXEC RETURNED\n");
        _exit(99);
    }
    int st = 0;
    pid_t w = waitpid(p, &st, 0);
    printf("ENVP_WAIT pid=%d ret=%d st=0x%x\n", (int)p, (int)w, st);
    fflush(stdout);

    int fds[2];
    if (pipe(fds) != 0) { printf("PIPE CREATE FAIL\n"); return 1; }
    pid_t c = fork();
    if (c == 0) {
        close(fds[0]);
        const char *msg = "PIPEDATA";
        ssize_t wn = write(fds[1], msg, 8);
        if (wn != 8) _exit(98);
        close(fds[1]);
        _exit(7);
    }
    close(fds[1]);
    char buf[32];
    ssize_t n = read(fds[0], buf, 31);
    int got = (n == 8 && memcmp(buf, "PIPEDATA", 8) == 0);
    if (n > 0) { buf[n < 31 ? n : 31] = 0; printf("PIPE_READ n=%d data=%s\n", (int)n, buf); }
    else printf("PIPE_READ n=%d\n", (int)n);
    ssize_t n2 = read(fds[0], buf, 31);
    printf("PIPE_EOF n=%d\n", (int)n2);
    close(fds[0]);
    int st2 = 0;
    pid_t w2 = waitpid(c, &st2, 0);
    printf("PIPE_WAIT pid=%d ret=%d st=0x%x\n", (int)c, (int)w2, st2);
    printf("P0-4 PROBE %s\n", (got && n2 == 0) ? "PASS" : "FAIL");
    fflush(stdout);
    return (got && n2 == 0) ? 0 : 1;
}
