#include "../ulib.h"

static void out(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    if (n) write(STDOUT_FILENO, s, n);
}

static int exists(const char *p)
{
    int fd = open(p, 0);
    if (fd >= 0) { close(fd); return 1; }
    return 0;
}

static char long_old[300];
static char long_new[300];

int main(void)
{
    const char *a = "/data/rn_probe_a";
    const char *b = "/data/rn_probe_b";
    int fd;

    /* 短名正常改名仍须成功 */
    syscall1(SYS_UNLINK, (uint64_t)a);
    syscall1(SYS_UNLINK, (uint64_t)b);
    fd = (int)syscall2(SYS_CREAT, (uint64_t)a, 0644);
    if (fd < 0) { out("create short failed\n"); return 1; }
    close(fd);
    if ((int64_t)syscall2(SYS_RENAME, (uint64_t)a, (uint64_t)b) != 0) {
        out("rename short failed\n"); return 2;
    }
    if (exists(a) || !exists(b)) { out("rename short state bad\n"); return 3; }
    syscall1(SYS_UNLINK, (uint64_t)b);

    /* basename 127 字节仍应成功（旧缓冲上限 128，留 NUL） */
    for (int i = 0; i < 6; i++) { long_old[i] = "/data/"[i]; }
    for (int i = 0; i < 127; i++) long_old[6 + i] = 'x';
    long_old[6 + 127] = 0;
    syscall1(SYS_UNLINK, (uint64_t)long_old);
    fd = (int)syscall2(SYS_CREAT, (uint64_t)long_old, 0644);
    if (fd < 0) { out("create 127 failed\n"); return 4; }
    close(fd);
    for (int i = 0; i < 6; i++) { long_new[i] = "/data/"[i]; }
    for (int i = 0; i < 127; i++) long_new[6 + i] = 'y';
    long_new[6 + 127] = 0;
    syscall1(SYS_UNLINK, (uint64_t)long_new);
    if ((int64_t)syscall2(SYS_RENAME, (uint64_t)long_old, (uint64_t)long_new) != 0) {
        out("rename 127 failed\n"); return 5;
    }
    if (!exists(long_new)) { out("rename 127 state bad\n"); return 6; }
    syscall1(SYS_UNLINK, (uint64_t)long_new);

    /* 200 字节旧名 + 短新名：必须拒绝且不覆盖/不崩溃 */
    for (int i = 0; i < 6; i++) { long_old[i] = "/data/"[i]; }
    for (int i = 0; i < 200; i++) long_old[6 + i] = 'o';
    long_old[6 + 200] = 0;
    fd = (int)syscall2(SYS_CREAT, (uint64_t)long_old, 0644);
    if (fd < 0) { out("create 200 failed\n"); return 7; }
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)b);
    if ((int64_t)syscall2(SYS_RENAME, (uint64_t)long_old, (uint64_t)b) != -1) {
        out("rename long-old not rejected\n"); return 8;
    }
    if (!exists(long_old) || exists(b)) { out("rename long-old mutated fs\n"); return 9; }
    syscall1(SYS_UNLINK, (uint64_t)long_old);

    /* 200 字节新名 + 短旧名：必须拒绝，旧名文件保留 */
    for (int i = 0; i < 6; i++) { long_new[i] = "/data/"[i]; }
    for (int i = 0; i < 200; i++) long_new[6 + i] = 'n';
    long_new[6 + 200] = 0;
    fd = (int)syscall2(SYS_CREAT, (uint64_t)a, 0644);
    if (fd < 0) { out("create short2 failed\n"); return 10; }
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)long_new);
    if ((int64_t)syscall2(SYS_RENAME, (uint64_t)a, (uint64_t)long_new) != -1) {
        out("rename long-new not rejected\n"); return 11;
    }
    if (!exists(a) || exists(long_new)) { out("rename long-new mutated fs\n"); return 12; }
    syscall1(SYS_UNLINK, (uint64_t)a);

    out("[RENAME-PROBE] RESULT: PASS\n");
    return 0;
}

void _start(void) { exit(main()); }