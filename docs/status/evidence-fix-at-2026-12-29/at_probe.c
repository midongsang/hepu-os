#include "../ulib.h"

#define AT_FDCWD_          (-100)
#define AT_SYMLINK_NOFOLLOW_ 0x100
#define AT_NO_AUTOMOUNT_     0x800
#define AT_EMPTY_PATH_       0x1000

static int fails = 0;

static void out(const char *s) { int n=0; while(s[n]) n++; if(n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i=0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void check(const char *name, long got, long want) {
    if (got == want) { out("[AT] ok   "); out(name); out(" = "); out_dec(got); out("\n"); }
    else { out("[AT] FAIL "); out(name); out(" = "); out_dec(got); out(" (want "); out_dec(want); out(")\n"); fails++; }
}
static void check_true(const char *name, int cond) { check(name, cond ? 1 : 0, 1); }

static long sys_fstatat(long dirfd, const char *path, void *st, long flags) {
    return (long)syscall4(SYS_LNX64_NEWFSTATAT, (uint64_t)dirfd, (uint64_t)path,
                          (uint64_t)st, (uint64_t)flags);
}
static uint64_t st_ino(const unsigned char *st) { uint64_t v; __builtin_memcpy(&v, st+8, 8); return v; }
static uint32_t st_mode(const unsigned char *st) { uint32_t v; __builtin_memcpy(&v, st+24, 4); return v; }
static uint64_t st_size(const unsigned char *st) { uint64_t v; __builtin_memcpy(&v, st+48, 8); return v; }

static int make_file(const char *path, char ch, int len)
{
    char buf[512];
    int fd = (int)syscall2(SYS_CREAT, (uint64_t)path, 0644);
    if (fd < 0) return -1;
    for (int i = 0; i < len && i < (int)sizeof(buf); i++) buf[i] = ch;
    int done = 0;
    while (done < len) {
        int chunk = len - done;
        if (chunk > (int)sizeof(buf)) chunk = (int)sizeof(buf);
        int w = write(fd, buf, (size_t)chunk);
        if (w <= 0) break;
        done += w;
    }
    close(fd);
    return done == len ? 0 : -1;
}

int main(void)
{
    const char *da_path = "/data/atprobe_a";
    const char *db_path = "/data/atprobe_b";
    const char *fa = "/data/atprobe_a/rel";
    const char *fb = "/data/atprobe_b/rel";
    unsigned char st[160];

    (void)syscall1(SYS_UNLINK, (uint64_t)fa);
    (void)syscall1(SYS_UNLINK, (uint64_t)fb);
    (void)syscall1(SYS_RMDIR, (uint64_t)da_path);
    (void)syscall1(SYS_RMDIR, (uint64_t)db_path);
    (void)syscall2(SYS_MKDIR, (uint64_t)"/data", 0755);
    if ((long)syscall2(SYS_MKDIR, (uint64_t)da_path, 0755) != 0) { out("[AT] FAIL mkdir a\n"); return 1; }
    if ((long)syscall2(SYS_MKDIR, (uint64_t)db_path, 0755) != 0) { out("[AT] FAIL mkdir b\n"); return 1; }
    if (make_file(fa, 'A', 123) != 0) { out("[AT] FAIL create fa\n"); return 2; }
    if (make_file(fb, 'B', 456) != 0) { out("[AT] FAIL create fb\n"); return 3; }
    int da = open(da_path, 0);
    int db = open(db_path, 0);
    if (da < 0 || db < 0) { out("[AT] FAIL open dirs da="); out_dec(da); out(" db="); out_dec(db); out("\n"); return 4; }
    if ((long)syscall1(SYS_CHDIR, (uint64_t)db_path) != 0) { out("[AT] FAIL chdir b\n"); return 5; }

    long rc = sys_fstatat(AT_FDCWD_, "rel", st, 0);
    check("AT_FDCWD rc", rc, 0);
    check_true("AT_FDCWD cwd size=456", rc == 0 && st_size(st) == 456);
    rc = sys_fstatat(da, "rel", st, 0);
    check("dirfd rel rc", rc, 0);
    check_true("dirfd rel size=123", rc == 0 && st_size(st) == 123);
    check_true("dirfd rel regular mode", rc == 0 && (st_mode(st) & 0xF000) == 0x8000);
    check_true("dirfd rel nonzero ino", rc == 0 && st_ino(st) != 0);

    rc = sys_fstatat(da, "rel", st, AT_SYMLINK_NOFOLLOW_);
    check("SYMLINK_NOFOLLOW rc", rc, 0);
    check_true("SYMLINK_NOFOLLOW size=123", rc == 0 && st_size(st) == 123);
    rc = sys_fstatat(da, "rel", st, AT_NO_AUTOMOUNT_);
    check("NO_AUTOMOUNT rc", rc, 0);
    check_true("NO_AUTOMOUNT size=123", rc == 0 && st_size(st) == 123);

    rc = sys_fstatat(da, "rel", st, AT_EMPTY_PATH_);
    check("EMPTY_PATH nonempty rc", rc, 0);
    check_true("EMPTY_PATH nonempty size=123", rc == 0 && st_size(st) == 123);
    rc = sys_fstatat(da, "", st, AT_EMPTY_PATH_);
    check("EMPTY_PATH empty rc", rc, 0);
    check_true("EMPTY_PATH empty dir mode", rc == 0 && (st_mode(st) & 0xF000) == 0x4000);
    check("empty path without EMPTY_PATH ENOENT", sys_fstatat(da, "", st, 0), -2);

    check("unknown flags EINVAL", sys_fstatat(da, "rel", st, 0x2000), -22);
    check("bad dirfd EBADF", sys_fstatat(-1, "rel", st, 0), -9);
    rc = sys_fstatat(db, "../atprobe_a/rel", st, 0);
    check("dirfd dotdot rc", rc, 0);
    check_true("dirfd dotdot size=123", rc == 0 && st_size(st) == 123);
    rc = sys_fstatat(da, fb, st, 0);
    check("absolute path ignores dirfd rc", rc, 0);
    check_true("absolute path size=456", rc == 0 && st_size(st) == 456);
    check("bad path EFAULT", sys_fstatat(da, (const char *)0x1000, st, 0), -14);

    close(da); close(db);
    (void)syscall1(SYS_CHDIR, (uint64_t)"/");
    (void)syscall1(SYS_UNLINK, (uint64_t)fa);
    (void)syscall1(SYS_UNLINK, (uint64_t)fb);
    (void)syscall1(SYS_RMDIR, (uint64_t)da_path);
    (void)syscall1(SYS_RMDIR, (uint64_t)db_path);

    if (fails == 0) out("[AT-PROBE] RESULT: PASS\n");
    else { out("[AT-PROBE] RESULT: FAIL count="); out_dec(fails); out("\n"); }
    return fails ? 1 : 0;
}

void _start(void) { exit(main()); }
