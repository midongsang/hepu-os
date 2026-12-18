/* VFS open/mount 64 位验收探针
 *
 * 覆盖：open 不存在不分配 fd；/dev/vfsdemo 节点 open/read/close；
 *       mount boot ext2 到 /mnt 后绝对/相对路径可读；umount 后路径消失；
 *       mount/umount 的主要错误码。
 *
 * 只依赖 64 位 boot ext2；不伪造第二块设备或第二套块驱动。
 */
#include "../ulib.h"

int main(void);

/* 无 libc 的最小入口：内核 ELF 加载器直接跳到 ELF entry。 */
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
    out(got == want ? "[VFS] ok   " : "[VFS] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}
static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static long mount_ext2(const char *dev, const char *mp, const char *type)
{
    return (long)syscall5(SYS_MOUNT, (uint64_t)dev, (uint64_t)mp,
                          (uint64_t)type, 0, 0);
}

int main(void)
{
    int ok = 1;

    /* 1) ENOENT 必须在分配 fd 之前返回；失败不占号。
     * 不假设从 3 开始：residentd/登录会话可能已占用更低号，
     * 这里先用一次成功 open 记录下一个可用号，再验证失败不改变它。 */
    int probe = open("/bin/hello.elf", 0);
    int expect_fd = probe;
    if (probe >= 0) close(probe);
    ok &= check("open missing ENOENT", open("/no_such_vfs", 0), -2);
    int fd = open("/bin/hello.elf", 0);
    ok &= check("ENOENT did not consume fd", fd, expect_fd);
    if (fd >= 0) close(fd);

    /* 2) VFS 节点 ops：/dev/vfsdemo 走 open/read/close。 */
    int dfd = open("/dev/vfsdemo", 0);
    ok &= check("open vfsdemo", dfd >= 3 ? 1 : 0, 1);
    if (dfd >= 0) {
        char dbuf[32] = {0};
        int dn = read(dfd, dbuf, sizeof(dbuf));
        ok &= check("vfsdemo read", dn > 0 ? 1 : 0, 1);
        ok &= check("vfsdemo payload", dbuf[0] == 'H' ? 1 : 0, 1);
        close(dfd);
    }

    /* 3) mount boot ext2 到 /mnt；错误码必须明确。 */
    ok &= check("mount hd0 /mnt", mount_ext2("hd0", "/mnt", "ext2"), 0);
    ok &= check("mount duplicate EBUSY", mount_ext2("hd0", "/mnt", "ext2"), -16);
    ok &= check("mount bad dev ENODEV", mount_ext2("no_such_dev", "/mnt2", "ext2"), -19);
    ok &= check("mount missing ENOENT", mount_ext2("hd0", "/no_such_mnt", "ext2"), -2);
    ok &= check("mount file ENOTDIR", mount_ext2("hd0", "/bin/hello.elf", "ext2"), -20);
    ok &= check("mount bad type ENODEV", mount_ext2("hd0", "/mnt2", "xfs"), -19);

    /* 4) 别名路径可读：/mnt/bin/hello.elf 翻译为 /bin/hello.elf。 */
    int mfd = open("/mnt/bin/hello.elf", 0);
    ok &= check("open /mnt absolute", mfd >= 3 ? 1 : 0, 1);


    char cwd[32] = {0};
    ok &= check("chdir /mnt", (long)syscall1(SYS_CHDIR, (uint64_t)"/mnt"), 0);
    /* Linux getcwd(2) 返回写入字节数（含结尾 NUL）："/mnt" = 5 字节。 */
    ok &= check("getcwd /mnt", (long)syscall2(SYS_GETCWD, (uint64_t)cwd, sizeof(cwd)), 5);
    ok &= check("cwd is /mnt", streq(cwd, "/mnt") ? 1 : 0, 1);
    int rfd = open("bin/hello.elf", 0);
    ok &= check("open relative through mount", rfd >= 3 ? 1 : 0, 1);
    if (rfd >= 0) close(rfd);

    /* 4b) 持有打开文件时 umount 必须 EBUSY；关闭后才允许卸载。 */
    ok &= check("umount busy while fd open",
                (long)syscall2(SYS_UMOUNT, (uint64_t)"/mnt", 0), -16);
    if (mfd >= 0) close(mfd);
    ok &= check("umount after fd close",
                (long)syscall2(SYS_UMOUNT, (uint64_t)"/mnt", 0), 0);

    /* 5) umount 后别名路径立即消失，但 cwd 字符串仍是旧值。 */
    ok &= check("umount already done", (long)syscall2(SYS_UMOUNT, (uint64_t)"/mnt", 0), -2);
    ok &= check("open after umount ENOENT", open("/mnt/bin/hello.elf", 0), -2);
    ok &= check("relative after umount ENOENT", open("bin/hello.elf", 0), -2);
    ok &= check("umount again ENOENT", (long)syscall2(SYS_UMOUNT, (uint64_t)"/mnt", 0), -2);
    ok &= check("umount root EBUSY", (long)syscall2(SYS_UMOUNT, (uint64_t)"/", 0), -16);
    ok &= check("chdir / after umount", (long)syscall1(SYS_CHDIR, (uint64_t)"/"), 0);

    out(ok ? "[VFS] RESULT: PASS\n" : "[VFS] RESULT: FAIL\n");
    return ok ? 0 : 1;
}
