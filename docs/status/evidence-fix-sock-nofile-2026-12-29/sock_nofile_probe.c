#include "../ulib.h"

#define RLIMIT_NOFILE_ 7
#define AF_UNIX_ 1
#define AF_INET_ 2
#define SOCK_STREAM_ 1

static int fail_count = 0;
static void out(const char *s) { int n=0; while(s[n]) n++; if(n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i=0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void check(const char *name, long got, long want) {
    if (got == want) { out("[SNOFILE] ok   "); out(name); out(" = "); out_dec(got); out("\n"); }
    else { out("[SNOFILE] FAIL "); out(name); out(" = "); out_dec(got); out(" (want "); out_dec(want); out(")\n"); fail_count++; }
}
static long sys_prlimit_set(uint64_t cur, uint64_t max) {
    uint64_t lim[2] = { cur, max };
    return (long)syscall4(SYS_LNX64_PRLIMIT, 0, RLIMIT_NOFILE_, (uint64_t)lim, 0);
}
static long sys_socket_raw(int domain, int type, int proto) {
    return (long)syscall3(SYS_SOCKET, (uint64_t)domain, (uint64_t)type, (uint64_t)proto);
}
static void close_fd(int fd) { if (fd >= 0) syscall1(SYS_CLOSE, (uint64_t)fd); }

int main(void)
{
    uint64_t old[2] = {0,0};
    check("prlimit get", (long)syscall4(SYS_LNX64_PRLIMIT,0,RLIMIT_NOFILE_,0,(uint64_t)old), 0);
    check("default max 2048", (long)old[1], 2048);

    long s = sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
    check("default socket >=256<1024", (s >= 256 && s < 1024) ? 1 : 0, 1);
    close_fd((int)s);

    /* cur=4：所有 socket 高号段 fd >=256 都应被限制拒绝，返回 EMFILE(-24)。 */
    check("set cur=4", sys_prlimit_set(4, 8), 0);
    s = sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
    check("socket cur=4 EMFILE", s, -24);
    if (s >= 0) close_fd((int)s);
    int pair[2] = { -1, -1 };
    long pr = (long)syscall4(SYS_LNX64_SOCKETPAIR, AF_UNIX_, SOCK_STREAM_, 0, (uint64_t)pair);
    check("socketpair cur=4 EMFILE", pr, -24);
    if (pr == 0) { close_fd(pair[0]); close_fd(pair[1]); }

    /* cur=257：只允许 fd=256 一个 socket，第二个必须 EMFILE。 */
    check("set cur=257", sys_prlimit_set(257, 300), 0);
    int first = (int)sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
    check("socket cur=257 first=256", first, 256);
    int second = (int)sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
    check("socket cur=257 second EMFILE", second, -24);
    if (second >= 0) close_fd(second);
    close_fd(first);

    /* cur=300：允许 256..299 共 44 个，第 45 个必须 EMFILE。 */
    check("set cur=300", sys_prlimit_set(300, 300), 0);
    int fds[44]; int ok = 1; int count = 0;
    for (int i = 0; i < 44; i++) {
        int fd = (int)sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
        fds[i] = fd;
        if (fd < 256 || fd >= 300) { ok = 0; break; }
        count++;
    }
    check("44 sockets within 256..299", ok && count == 44 ? 1 : 0, 1);
    int extra = (int)sys_socket_raw(AF_INET_, SOCK_STREAM_, 0);
    check("45th socket cur=300 EMFILE", extra, -24);
    if (extra >= 0) close_fd(extra);
    for (int i = 0; i < count; i++) close_fd(fds[i]);

    check("restore cur=2048", sys_prlimit_set(2048, 2048), 0);
    if (fail_count == 0) { out("[SNOFILE] RESULT: PASS\n"); return 0; }
    out("[SNOFILE] RESULT: FAIL count="); out_dec(fail_count); out("\n");
    return 1;
}
void _start(void) { exit(main()); }
