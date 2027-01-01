/* P0 性能基线探针（2027-01-01）
 *
 * 在 HepuOS 64 位用户态直接测文件 I/O、syscall、fork/wait、exec 的墙钟耗时。
 * 输出统一为 [PERFIO] 行，供 tools/perf_baseline.py 解析；只做基线，不调参。
 *
 * 构建：bash tools/build_perf_probe.sh <out.elf>
 * 运行：内核串口 shell 执行 exec /bin/perf_probe.elf
 */
#include "../user/ulib.h"

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void out_kv(const char *k, long v)
{
    out(" "); out(k); out("="); out_dec(v);
}
static uint64_t now_us(void)
{
    uint64_t ts[2] = {0, 0};
    long rc = (long)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)ts);
    if (rc != 0) return 0;
    return ts[0] * 1000000ULL + ts[1] / 1000ULL;
}
static long diff_us(uint64_t t0, uint64_t t1)
{
    return t1 >= t0 ? (long)(t1 - t0) : -(long)(t0 - t1);
}

static unsigned char g_buf[65536];
static char g_path[64];

static void build_path(int i)
{
    const char *pfx = "/perf_io_";
    int n = 0;
    while (pfx[n]) { g_path[n] = pfx[n]; n++; }
    char tmp[12]; int k = 0;
    if (i == 0) tmp[k++] = '0';
    while (i > 0) { tmp[k++] = (char)('0' + i % 10); i /= 10; }
    while (k > 0) g_path[n++] = tmp[--k];
    const char *sfx = ".tmp";
    for (int j = 0; sfx[j]; j++) g_path[n++] = sfx[j];
    g_path[n] = 0;
}

static int test_4k(int iter)
{
    build_path(iter);
    syscall1(SYS_UNLINK, (uint64_t)g_path);
    uint64_t t0 = now_us();
    int fd = open(g_path, 0x40 | 1); /* O_CREAT|O_WRONLY */
    uint64_t t1 = now_us();
    if (fd < 0) return -1;
    long w = write(fd, g_buf, 4096);
    uint64_t t2 = now_us();
    long fr = syscall1(SYS_FSYNC, (uint64_t)fd);
    uint64_t t3 = now_us();
    close(fd);
    if (w != 4096 || fr != 0) return -1;
    uint64_t t4 = now_us();
    fd = open(g_path, 0);
    uint64_t t5 = now_us();
    if (fd < 0) return -1;
    long r = read(fd, g_buf, 4096);
    uint64_t t6 = now_us();
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)g_path);
    if (r != 4096) return -1;
    out("[PERFIO] case=4k iter="); out_dec(iter);
    out_kv("open_us", diff_us(t0, t1));
    out_kv("write_us", diff_us(t1, t2));
    out_kv("fsync_us", diff_us(t2, t3));
    out_kv("close_us", diff_us(t3, t4));
    out_kv("reopen_us", diff_us(t4, t5));
    out_kv("read_us", diff_us(t5, t6));
    out("\n");
    return 0;
}

static int test_1m(int iter)
{
    build_path(16 + iter);
    syscall1(SYS_UNLINK, (uint64_t)g_path);
    uint64_t t0 = now_us();
    int fd = open(g_path, 0x40 | 1);
    uint64_t t1 = now_us();
    if (fd < 0) return -1;
    int ok = 1;
    for (int i = 0; i < 16; i++) if (write(fd, g_buf, 65536) != 65536) ok = 0;
    uint64_t t2 = now_us();
    if (syscall1(SYS_FSYNC, (uint64_t)fd) != 0) ok = 0;
    uint64_t t3 = now_us();
    close(fd);
    if (!ok) return -1;
    fd = open(g_path, 0);
    uint64_t t4 = now_us();
    if (fd < 0) return -1;
    for (int i = 0; i < 16; i++) if (read(fd, g_buf, 65536) != 65536) ok = 0;
    uint64_t t5 = now_us();
    close(fd);
    syscall1(SYS_UNLINK, (uint64_t)g_path);
    if (!ok) return -1;
    out("[PERFIO] case=1m iter="); out_dec(iter);
    out_kv("open_us", diff_us(t0, t1));
    out_kv("write_us", diff_us(t1, t2));
    out_kv("fsync_us", diff_us(t2, t3));
    out_kv("reopen_us", diff_us(t3, t4));
    out_kv("read_us", diff_us(t4, t5));
    out("\n");
    return 0;
}

static int test_files100(void)
{
    uint64_t t0 = now_us();
    for (int i = 0; i < 100; i++) {
        build_path(100 + i);
        syscall1(SYS_UNLINK, (uint64_t)g_path);
        int fd = open(g_path, 0x40 | 1);
        if (fd < 0) return -1;
        if (write(fd, g_buf, 4096) != 4096) { close(fd); return -1; }
        close(fd);
    }
    uint64_t t1 = now_us();
    for (int i = 0; i < 100; i++) {
        build_path(100 + i);
        if ((int)syscall1(SYS_UNLINK, (uint64_t)g_path) != 0) return -1;
    }
    uint64_t t2 = now_us();
    out("[PERFIO] case=files100");
    out_kv("create_write_close_us", diff_us(t0, t1));
    out_kv("unlink_us", diff_us(t1, t2));
    out("\n");
    return 0;
}

static void test_syscalls(void)
{
    const int N = 1000;
    uint64_t t0 = now_us();
    long sink = 0;
    for (int i = 0; i < N; i++) sink += getpid();
    uint64_t t1 = now_us();
    out("[PERFIO] case=getpid n="); out_dec(N);
    out_kv("total_us", diff_us(t0, t1));
    out("\n");

    const int M = 200;
    t0 = now_us();
    for (int i = 0; i < M; i++) {
        int fd = open("/bin/hello.elf", 0);
        if (fd >= 0) { sink += read(fd, g_buf, 16); close(fd); }
    }
    t1 = now_us();
    out("[PERFIO] case=openreadclose n="); out_dec(M);
    out_kv("total_us", diff_us(t0, t1));
    out_kv("sink", sink & 1);
    out("\n");
}

static void test_forkwait(void)
{
    const int N = 20;
    uint64_t t0 = now_us();
    for (int i = 0; i < N; i++) {
        int pid = fork();
        if (pid == 0) exit(0);
        if (pid > 0) { int st = 0; waitpid(pid, &st, 0); }
    }
    uint64_t t1 = now_us();
    out("[PERFIO] case=forkwait n="); out_dec(N);
    out_kv("total_us", diff_us(t0, t1));
    out("\n");
}

static void test_exec(void)
{
    const int N = 8;
    uint64_t t0 = now_us();
    for (int i = 0; i < N; i++) {
        int pid = fork();
        if (pid == 0) {
            close(STDOUT_FILENO);
            close(STDERR_FILENO);
            char *argv[] = { "/bin/hello.elf", 0 };
            char *envp[] = { 0 };
            execve("/bin/hello.elf", argv, envp);
            exit(1);
        }
        if (pid > 0) { int st = 0; waitpid(pid, &st, 0); }
    }
    uint64_t t1 = now_us();
    out("[PERFIO] case=exec_hello n="); out_dec(N);
    out_kv("total_us", diff_us(t0, t1));
    out("\n");
}

int main(void)
{
    out("[PERFIO] start\n");
    for (int i = 0; i < 65536; i++) g_buf[i] = (unsigned char)(i * 31 + 7);
    for (int i = 0; i < 5; i++) if (test_4k(i) != 0) { out("[PERFIO] FAIL case=4k\n"); return 1; }
    for (int i = 0; i < 3; i++) if (test_1m(i) != 0) { out("[PERFIO] FAIL case=1m\n"); return 1; }
    if (test_files100() != 0) { out("[PERFIO] FAIL case=files100\n"); return 1; }
    test_syscalls();
    test_forkwait();
    test_exec();
    out("[PERFIO] done\n");
    return 0;
}

void _start(void) { exit(main()); }
