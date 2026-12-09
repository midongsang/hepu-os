/* OPEN-08 第二 ext2 实例的 mount(2) 探针（仅 P1-5 三分区镜像运行）。
 *
 * 覆盖：用户态 mount hd0p2 -> 槽 1、读 P2 上已存在的 mntprobe 文件、
 *       持 fd 时 umount EBUSY、关 fd 后 umount 成功、卸载后路径 ENOENT。
 */
#include "../ulib.h"

int main(void);

__attribute__((naked, used)) void _start(void)
{
    __asm__ volatile(
        "andq $-16, %rsp\n"
        "call main\n"
        "movl %eax, %edi\n"
        "movl $5, %eax\n"
        "syscall\n");
}

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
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
    out(got == want ? "[P15M] ok   " : "[P15M] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}
static long mount_ext2(const char *dev, const char *mp, const char *type)
{
    return (long)syscall5(SYS_MOUNT, (uint64_t)dev, (uint64_t)mp,
                          (uint64_t)type, 0, 0);
}
static long umount_(const char *mp)
{
    return (long)syscall2(SYS_UMOUNT, (uint64_t)mp, 0);
}
static int starts_with(const char *s, const char *p)
{
    while (*p) { if (*s++ != *p++) return 0; }
    return 1;
}

int main(void)
{
    int ok = 1;
    char buf[32];
    for (unsigned i = 0; i < sizeof(buf); i++) buf[i] = 0;

    ok &= check("mount hd0p2 -> /mnt2", mount_ext2("hd0p2", "/mnt2", "ext2"), 0);

    int fd = open("/mnt2/mntprobe/only.txt", 0);
    ok &= check("open P2 mntprobe", fd >= 3 ? 1 : 0, 1);
    if (fd >= 0) {
        int n = read(fd, buf, sizeof(buf) - 1);
        ok &= check("read P2 mntprobe", n, 13);
        ok &= check("P2 payload", starts_with(buf, "MNT_ONLY_2026"), 1);

        /* fd 仍打开：busy 应拒绝；关闭后才允许卸载。 */
        ok &= check("umount P2 busy", umount_("/mnt2"), -16);
        close(fd);
        ok &= check("umount P2 after close", umount_("/mnt2"), 0);
    } else {
        ok = 0;
    }

    ok &= check("open after P2 umount", open("/mnt2/mntprobe/only.txt", 0), -2);
    out(ok ? "[P15M] RESULT: PASS\n" : "[P15M] RESULT: FAIL\n");
    return ok ? 0 : 1;
}
