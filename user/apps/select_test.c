/* P0-4: select(2) 语义探针
 * 先对空管道做零超时 select（必须返回 0），写入后再 select（必须返回 1 且回写读位）。
 */
#include "../ulib.h"

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void check(const char *name, long got, long want) {
    out(got == want ? "[SELECT] ok   " : "[SELECT] FAIL ");
    out(name); out(" = "); out_dec(got); out(" (want "); out_dec(want); out(")\n");
}
struct tv { long sec; long usec; };
/* Linux fd_set 固定 1024 bit（128 字节）；select 会回写整块，不能用 uint64_t。 */
struct fdset { uint64_t w[16]; };
static void fs_zero(struct fdset *s) { for (int i = 0; i < 16; i++) s->w[i] = 0; }
static void fs_set(struct fdset *s, int fd) { s->w[fd >> 6] |= (uint64_t)1 << (fd & 63); }
static int fs_isset(const struct fdset *s, int fd) { return (int)((s->w[fd >> 6] >> (fd & 63)) & 1); }

int main(void) {
    int fds[2] = { -1, -1 };
    if ((int)syscall1(SYS_PIPE, (uint64_t)fds) != 0 || fds[0] < 3) {
        out("[SELECT] FAIL pipe\n"); return 1;
    }
    int ok = 1;
    struct fdset rfds;
    fs_zero(&rfds);
    fs_set(&rfds, fds[0]);
    struct tv zero = { 0, 0 };
    int n = (int)syscall5(SYS_LNX64_SELECT, fds[0] + 1, (uint64_t)&rfds, 0, 0,
                           (uint64_t)&zero);
    check("empty select", n, 0);
    check("empty bitmap", fs_isset(&rfds, fds[0]), 0);

    char c = 'x';
    { int wr = write(fds[1], &c, 1);
      if (wr != 1) {
          out("[SELECT] FAIL write pipe rc="); out_dec(wr);
          out(" fds="); out_dec(fds[0]); out(","); out_dec(fds[1]); out("\n");
          return 1;
      } }
    fs_zero(&rfds);
    fs_set(&rfds, fds[0]);
    n = (int)syscall5(SYS_LNX64_SELECT, fds[0] + 1, (uint64_t)&rfds, 0, 0,
                       (uint64_t)&zero);
    check("ready select", n, 1);
    check("ready bitmap", fs_isset(&rfds, fds[0]), 1);

    close(fds[0]); close(fds[1]);
    out("[SELECT] RESULT: ");
    if (ok && n == 1) { out("PASS\n"); return 0; }
    out("FAIL\n");
    return 1;
}

void _start(void) { exit(main()); }
