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

    close(fd);
    out(ok ? "[DUP] RESULT: PASS\n" : "[DUP] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
