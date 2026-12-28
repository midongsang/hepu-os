#include "../ulib.h"

#define O_NONBLOCK 00004000
#define O_CLOEXEC  02000000

static void out(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    if (n) write(STDOUT_FILENO, s, n);
}

static int child_stress(int id)
{
    int fail = 0;
    for (int i = 0; i < 2500; i++) {
        int fds[2] = { -1, -1 };
        long pr = (long)syscall2(SYS_PIPE2, (uint64_t)fds, O_NONBLOCK | O_CLOEXEC);
        if (pr != 0 || fds[0] < 3 || fds[1] < 3 || fds[0] == fds[1]) {
            fail = 1; break;
        }
        unsigned char ob[16], ib[16];
        for (int j = 0; j < 16; j++)
            ob[j] = (unsigned char)((id * 37 + i * 11 + j) & 0xff);
        for (int j = 0; j < 16; j++) ib[j] = 0;
        int w = (int)write(fds[1], ob, sizeof(ob));
        int r = (int)read(fds[0], ib, sizeof(ib));
        if (w != (int)sizeof(ob) || r != (int)sizeof(ib)) {
            fail = 2;
        } else {
            for (int j = 0; j < 16; j++)
                if (ib[j] != ob[j]) { fail = 3; break; }
        }
        close(fds[0]);
        close(fds[1]);
        if (fail) break;
    }
    return fail;
}

int main(void)
{
    /* 非法用户指针 16 次：MAX_PIPES=8，若回滚泄漏则后续正常 pipe 会失败。 */
    for (int i = 0; i < 16; i++) {
        long bad = (long)syscall1(SYS_PIPE, 0);
        if (bad != -1) { out("[PIPE-RACE] FAIL bad ptr accepted\n"); return 1; }
    }
    int sanity[2] = { -1, -1 };
    if ((long)syscall2(SYS_PIPE2, (uint64_t)sanity, O_NONBLOCK | O_CLOEXEC) != 0 ||
        sanity[0] < 3 || sanity[1] < 3 || sanity[0] == sanity[1]) {
        out("[PIPE-RACE] FAIL rollback leaked pipe/fd\n"); return 2;
    }
    char c = 'z';
    if (write(sanity[1], &c, 1) != 1 || read(sanity[0], &c, 1) != 1 || c != 'z') {
        out("[PIPE-RACE] FAIL sanity io\n"); return 3;
    }
    close(sanity[0]); close(sanity[1]);

    /* 两子进程 + 父进程同时做 pipe 创建/读写/关闭，SMP2 暴露共享槽竞争。 */
    int startp[2] = { -1, -1 };
    if ((long)syscall1(SYS_PIPE, (uint64_t)startp) != 0) {
        out("[PIPE-RACE] FAIL barrier pipe\n"); return 4;
    }
    int p1 = fork();
    if (p1 == 0) {
        char ch = 0;
        read(startp[0], &ch, 1);
        close(startp[0]); close(startp[1]);
        exit(child_stress(1));
    }
    int p2 = fork();
    if (p2 == 0) {
        char ch = 0;
        read(startp[0], &ch, 1);
        close(startp[0]); close(startp[1]);
        exit(child_stress(2));
    }
    if (p1 < 0 || p2 < 0) { out("[PIPE-RACE] FAIL fork\n"); return 5; }
    close(startp[0]);
    char go[2] = { 'a', 'b' };
    if (write(startp[1], go, 2) != 2) { out("[PIPE-RACE] FAIL barrier go\n"); return 6; }
    close(startp[1]);

    int pf = child_stress(3);
    int st1 = 0, st2 = 0;
    waitpid(p1, &st1, 0);
    waitpid(p2, &st2, 0);
    if (pf || st1 != 0 || st2 != 0) {
        out("[PIPE-RACE] FAIL child stress\n");
        return 7;
    }
    out("[PIPE-RACE] RESULT: PASS\n");
    return 0;
}

void _start(void) { exit(main()); }
