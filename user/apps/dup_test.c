/* P0-4: dup / dup2 / dup3 / fcntl 最小语义探针 */
#include "../ulib.h"

static void out(const char *s) { while (*s) write(STDOUT_FILENO, s++, 1); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static int check(const char *name, long got, long want)
{
    out(got == want ? "[DUP] ok   " : "[DUP] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}

int main(void)
{
    int fd = open("/bin/hello.elf", 0);
    if (fd < 3) { out("[DUP] FAIL open\n"); return 1; }
    out("[DUP] base fd = "); out_dec(fd); out("\n");

    int ok = 1;
    int d1 = (int)syscall1(SYS_DUP, (uint64_t)fd);
    ok &= check("dup != old", d1 != fd ? 1 : 0, 1);
    ok &= check("dup >= 3", d1 >= 3 ? 1 : 0, 1);
    out("[DUP] dup fd = "); out_dec(d1); out("\n");
    if (d1 >= 0) close(d1);

    int d2 = (int)syscall2(SYS_DUP2, (uint64_t)fd, 10);
    ok &= check("dup2->10", d2, 10);
    ok &= check("F_GETFL(10)", (long)syscall3(SYS_FCNTL, 10, 3, 0), 0);
    close(10);

    int d3 = (int)syscall3(SYS_LNX64_DUP3, (uint64_t)fd, 11, 0);
    ok &= check("dup3->11", d3, 11);
    if (d3 >= 0) close(11);

    ok &= check("fcntl F_GETFD", (long)syscall3(SYS_FCNTL, fd, 1, 0), 0);
    ok &= check("fcntl F_SETFD(0)", (long)syscall3(SYS_FCNTL, fd, 2, 0), 0);
    ok &= check("dup bad fd", (long)syscall1(SYS_DUP, 99), -9);
    ok &= check("chdir ENOSYS", (long)syscall1(SYS_CHDIR, (uint64_t)"/"), -38);

    int cf = (int)syscall2(SYS_CREAT, (uint64_t)"/p0_creat.txt", 0644);
    ok &= check("creat >= 3", cf >= 3 ? 1 : 0, 1);
    if (cf >= 0) close(cf);

    unsigned short ws[4] = {0, 0, 0, 0};
    ok &= check("TIOCGWINSZ", (long)syscall3(SYS_IOCTL, 1, 0x5413, (uint64_t)ws), 0);
    ok &= check("winsize rows", ws[0], 24);
    ok &= check("winsize cols", ws[1], 80);

    int pfds[2] = { -1, -1 };
    if ((int)syscall1(SYS_PIPE, (uint64_t)pfds) == 0) {
        char pc = 'q';
        int n = 0;
        write(pfds[1], &pc, 1);
        int iorc = (int)syscall3(SYS_IOCTL, pfds[0], 0x541B, (uint64_t)&n);
        ok &= check("FIONREAD rc", iorc, 0);
        ok &= check("FIONREAD bytes", n, 1);
        close(pfds[0]); close(pfds[1]);
    } else {
        ok &= check("pipe", 0, 1);
    }
    ok &= check("ioctl unknown ENOSYS", (long)syscall3(SYS_IOCTL, 1, 0xdead, 0), -38);
    ok &= check("link ENOSYS", (long)syscall2(SYS_LINK, (uint64_t)"/p0_creat.txt", (uint64_t)"/p0_link.txt"), -38);
    ok &= check("readlink ENOSYS", (long)syscall3(SYS_LNX64_READLINK, (uint64_t)"/p0_creat.txt", (uint64_t)ws, 8), -38);
    ok &= check("vfork ENOSYS", (long)syscall0(SYS_VFORK), -38);
    ok &= check("mlock ENOSYS", (long)syscall2(SYS_LNX64_MLOCK, (uint64_t)ws, 8), -38);
    ok &= check("madvise ENOSYS", (long)syscall3(SYS_LNX64_MADVISE, (uint64_t)ws, 8, 0), -38);

    uint64_t t0[2] = {0, 0}, t1[2] = {0, 0};
    uint64_t req[2] = {0, 100000000ULL};  /* 100ms */
    if ((long)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)t0) != 0) {
        ok &= check("clock_gettime t0", 1, 0);
    } else if ((long)syscall4(SYS_LNX64_CLOCK_NANOSLEEP, 1, 0, (uint64_t)req, 0) != 0) {
        ok &= check("clock_nanosleep", 1, 0);
    } else if ((long)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)t1) != 0) {
        ok &= check("clock_gettime t1", 1, 0);
    } else {
        long elapsed_ms = (long)((t1[0] - t0[0]) * 1000 + (t1[1] - t0[1]) / 1000000);
        ok &= check("nanosleep elapsed >= 80ms", elapsed_ms >= 80 ? 1 : 0, 1);
    }

    int rf = open("/bin/hello.elf", 0);
    char rb1[4] = {0}, rb2[4] = {0};
    uint64_t iov[4] = { (uint64_t)rb1, 4, (uint64_t)rb2, 4 };
    if (rf >= 3) {
        char direct[4] = {0};
        ok &= check("read direct > 0", read(rf, direct, 4) > 0 ? 1 : 0, 1);
        ok &= check("readv > 0", (long)syscall3(SYS_LNX64_READV, rf, (uint64_t)iov, 2) > 0 ? 1 : 0, 1);
        close(rf);
    } else {
        ok &= check("readv open", 0, 1);
    }
    /* SYS-01: socket 组已接 socket64 loopback，不再断言 ENOSYS；只验证
     * 调用成功返回可关闭的 fd，避免把“已接线”本身当回归。 */
    int sk = (int)syscall3(SYS_SOCKET, 2, 1, 0);
    ok &= check("socket wired", sk >= 0 ? 1 : 0, 1);
    if (sk >= 0) close(sk);

    close(fd);
    out(ok ? "[DUP] RESULT: PASS\n" : "[DUP] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
