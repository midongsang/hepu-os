#include "../ulib.h"

#define RLIMIT_NOFILE_ 7
#define O_NONBLOCK_    00004000
#define O_CLOEXEC_     02000000

static int fail_count = 0;

static void out(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    if (n) write(STDOUT_FILENO, s, n);
}

static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

static void check(const char *name, long got, long want)
{
    if (got == want) {
        out("[NOFILE] ok   "); out(name); out(" = "); out_dec(got); out("\n");
    } else {
        out("[NOFILE] FAIL "); out(name); out(" = "); out_dec(got);
        out(" (want "); out_dec(want); out(")\n");
        fail_count++;
    }
}

static long sys_prlimit_set(uint64_t cur, uint64_t max)
{
    uint64_t lim[2] = { cur, max };
    return (long)syscall4(SYS_LNX64_PRLIMIT, 0, RLIMIT_NOFILE_,
                          (uint64_t)lim, 0);
}

static long sys_pipe_raw(int fds[2], long flags)
{
    if (flags == 0)
        return (long)syscall1(SYS_PIPE, (uint64_t)fds);
    return (long)syscall2(SYS_PIPE2, (uint64_t)fds, (uint64_t)flags);
}

int main(void)
{
    uint64_t old[2] = { 0, 0 };
    long rc = (long)syscall4(SYS_LNX64_PRLIMIT, 0, RLIMIT_NOFILE_,
                             0, (uint64_t)old);
    check("prlimit get", rc, 0);
    check("default max 2048", (long)old[1], 2048);

    /* cur=5: 仅 fd 3/4 可用，pipe 恰好占满两个槽；再 pipe 必须失败。 */
    check("set cur=5", sys_prlimit_set(5, 8), 0);
    int fds[2] = { -1, -1 };
    rc = sys_pipe_raw(fds, 0);
    check("pipe within cur=5 rc", rc, 0);
    check("pipe rfd<5", fds[0] < 5 ? 1 : 0, 1);
    check("pipe wfd<5", fds[1] < 5 ? 1 : 0, 1);
    check("pipe fds are 3,4", (fds[0] == 3 && fds[1] == 4) ? 1 : 0, 1);
    int fds2[2] = { -1, -1 };
    rc = sys_pipe_raw(fds2, 0);
    check("pipe beyond cur=5 fails", rc < 0 ? 1 : 0, 1);
    check("failed pipe leaves fds untouched", (fds2[0] == -1 && fds2[1] == -1) ? 1 : 0, 1);
    close(fds[0]); close(fds[1]);

    /* cur=4: 仅 1 个可用 fd，pipe 必须失败；open 仍能用 fd 3，第二个 open 失败。 */
    check("set cur=4", sys_prlimit_set(4, 8), 0);
    fds[0] = fds[1] = -1;
    rc = sys_pipe_raw(fds, 0);
    check("pipe beyond cur=4 fails", rc < 0 ? 1 : 0, 1);
    int ofd = open("/bin/hello.elf", 0);
    check("open within cur=4", ofd, 3);
    int ofd2 = open("/bin/hello.elf", 0);
    check("second open beyond cur=4 fails", ofd2 < 0 ? 1 : 0, 1);
    if (ofd >= 0) close(ofd);

    /* cur=6: pipe 占 3,4，dup 得 5；再 dup/F_DUPFD 必须 EMFILE，不得给 6+。 */
    check("set cur=6", sys_prlimit_set(6, 8), 0);
    fds[0] = fds[1] = -1;
    check("pipe cur=6 rc", sys_pipe_raw(fds, 0), 0);
    int d = (int)syscall1(SYS_DUP, (uint64_t)fds[0]);
    check("dup lowest below cur", d, 5);
    int d2 = (int)syscall1(SYS_DUP, (uint64_t)fds[0]);
    check("dup exhausted EMFILE", d2, -24);
    long fd_dup = (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 0, 0);
    check("F_DUPFD lowest exhausted EMFILE", fd_dup, -24);

    /* F_DUPFD arg 越界/负数按 Linux 返回 EINVAL。 */
    fd_dup = (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 0, 6);
    check("F_DUPFD arg>=cur EINVAL", fd_dup, -22);
    fd_dup = (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 0, (uint64_t)-1);
    check("F_DUPFD negative EINVAL", fd_dup, -22);

    /* F_DUPFD arg 指向已占用 fd 时，应从 arg 起找下一个空号而不是覆盖它。 */
    check("raise cur=7", sys_prlimit_set(7, 8), 0);
    fd_dup = (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 0, 4);
    check("F_DUPFD occupied arg picks 6", fd_dup, 6);
    if (fd_dup >= 0) close((int)fd_dup);
    if (d >= 0) close(d);

    /* dup2/dup3 显式目标 >=cur 必须 EBADF；oldfd==newfd 的 dup2 no-op / dup3 EINVAL。 */
    check("lower cur=6", sys_prlimit_set(6, 8), 0);
    long d2rc = (long)syscall2(SYS_DUP2, (uint64_t)fds[0], 6);
    check("dup2 newfd>=cur EBADF", d2rc, -9);
    long d3rc = (long)syscall3(SYS_LNX64_DUP3, (uint64_t)fds[0], 6, 0);
    check("dup3 newfd>=cur EBADF", d3rc, -9);
    check("dup2 newfd 6 still unused", (long)syscall3(SYS_FCNTL, 6, 1, 0), -9);
    check("dup2 newfd=5 succeeds", (long)syscall2(SYS_DUP2, (uint64_t)fds[0], 5), 5);
    close(5);
    check("dup2 oldfd==newfd no-op", (long)syscall2(SYS_DUP2, (uint64_t)fds[0], (uint64_t)fds[0]), fds[0]);
    check("dup3 oldfd==newfd EINVAL", (long)syscall3(SYS_LNX64_DUP3, (uint64_t)fds[0], (uint64_t)fds[0], 0), -22);
    close(fds[0]); close(fds[1]);

    /* pipe2 flags 仍生效且遵守 cur。 */
    check("set cur=5 again", sys_prlimit_set(5, 8), 0);
    fds[0] = fds[1] = -1;
    check("pipe2 O_NONBLOCK|O_CLOEXEC", sys_pipe_raw(fds, O_NONBLOCK_ | O_CLOEXEC_), 0);
    check("pipe2 rfd<5", fds[0] < 5 ? 1 : 0, 1);
    check("pipe2 wfd<5", fds[1] < 5 ? 1 : 0, 1);
    check("pipe2 F_GETFL nonblock", (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 3, 0), O_NONBLOCK_);
    check("pipe2 FD_CLOEXEC", (long)syscall3(SYS_FCNTL, (uint64_t)fds[0], 1, 0), 1);
    close(fds[0]); close(fds[1]);

    check("restore cur=2048", sys_prlimit_set(2048, 2048), 0);
    if (fail_count == 0) {
        out("[NOFILE] RESULT: PASS\n");
        return 0;
    }
    out("[NOFILE] RESULT: FAIL count=");
    out_dec(fail_count);
    out("\n");
    return 1;
}

void _start(void) { exit(main()); }
