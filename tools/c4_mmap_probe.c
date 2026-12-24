/* C4 文件 mmap 共享语义 + 页缓存验收探针（freestanding x86_64，无 libc）。
 * 运行环境：HepuOS Linux 兼容层（ELF 链接在 0x50000000，使用 Linux x86_64 调用号）。
 * 覆盖：MAP_PRIVATE 私有写不影响文件；MAP_SHARED 同进程/跨进程共享页缓存；
 * msync 与 munmap 写回；大长度映射按 fault 加载（不再整段预分配）。
 * 依赖镜像内预置 /root/c4test.bin（16KB，byte[i]=(i*37+11)&0xff）。 */
typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned char u8;

static inline i64 sc6(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f)
{
    i64 r;
    register i64 r10 __asm__("r10") = d;
    register i64 r8 __asm__("r8") = e;
    register i64 r9 __asm__("r9") = f;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return r;
}
static inline i64 sc(i64 n, i64 a, i64 b, i64 c) { return sc6(n, a, b, c, 0, 0, 0); }

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void puts_raw(const char *s) { sc(1, 1, (i64)s, slen(s)); }
static void putint(int v)
{
    char b[24]; int i = 23; b[i--] = '\n';
    if (v == 0) b[i--] = '0';
    int neg = 0; if (v < 0) { neg = 1; v = -v; }
    while (v > 0) { b[i--] = (char)('0' + v % 10); v /= 10; }
    if (neg) b[i--] = '-';
    puts_raw(b + i + 1);
}
static void puthex(u64 v)
{
    char b[20]; const char *h = "0123456789abcdef";
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 16; i++) b[2 + i] = h[(v >> (60 - 4 * i)) & 15];
    b[18] = '\n'; b[19] = 0; puts_raw(b);
}
static int fail(const char *tag, i64 got)
{
    puts_raw("[C4] FAIL "); puts_raw(tag); puts_raw(" got=");
    if (got > 0xffff && got < 0x8000000000000000ULL) puthex((u64)got);
    else putint((int)got);
    return 1;
}

#define O_RDWR 2
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MS_SYNC 4

/* Linux x86_64 调用号（走 compat_gate 翻译） */
#define NR_READ 0
#define NR_WRITE 1
#define NR_OPEN 2
#define NR_CLOSE 3
#define NR_LSEEK 8
#define NR_MMAP 9
#define NR_MUNMAP 11
#define NR_PREAD64 17
#define NR_MSYNC 26
#define NR_FORK 57
#define NR_EXIT 60
#define NR_WAIT4 61

static unsigned char expect_byte(unsigned int i) { return (unsigned char)((i * 37u + 11u) & 0xffu); }

static int read_file_at(int fd, unsigned int off, unsigned char *buf, unsigned int n)
{
    i64 r = sc6(NR_PREAD64, fd, (i64)buf, n, off, 0, 0);
    return r == (i64)n ? 0 : -1;
}

void _start(void)
{
    puts_raw("[C4] begin\n");
    int fd = (int)sc(NR_OPEN, (i64)"/root/c4test.bin", O_RDWR, 0);
    if (fd < 0) { fail("open", fd); sc(NR_EXIT, 1, 0, 0); }

    unsigned char buf[64];
    if (read_file_at(fd, 0, buf, sizeof(buf)) != 0) { fail("pread_init", -1); sc(NR_EXIT, 1, 0, 0); }
    for (unsigned int i = 0; i < sizeof(buf); i++) {
        if (buf[i] != expect_byte(i)) { fail("init_pattern", i); sc(NR_EXIT, 1, 0, 0); }
    }
    puts_raw("[C4] T0 file pattern OK\n");

    /* T1: MAP_PRIVATE 写私有页，本映射可见，文件与另一私有映射不可见 */
    u8 *p = (u8 *)sc6(NR_MMAP, 0, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if ((i64)p < 0) { fail("mmap_private", (i64)p); sc(NR_EXIT, 1, 0, 0); }
    for (unsigned int i = 0; i < 4096; i++) {
        if (p[i] != expect_byte(i)) { fail("private_read0", i); sc(NR_EXIT, 1, 0, 0); }
    }
    if (p[12288 + 7] != expect_byte(12288 + 7)) { fail("private_read3", p[12288 + 7]); sc(NR_EXIT, 1, 0, 0); }
    p[100] = 0xAA;
    if (p[100] != 0xAA) { fail("private_write_self", p[100]); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 100, buf, 1) != 0 || buf[0] != expect_byte(100)) {
        fail("private_leaked_to_file", buf[0]); sc(NR_EXIT, 1, 0, 0);
    }
    u8 *q = (u8 *)sc6(NR_MMAP, 0, 16384, PROT_READ, MAP_PRIVATE, fd, 0);
    if ((i64)q < 0) { fail("mmap_private2", (i64)q); sc(NR_EXIT, 1, 0, 0); }
    if (q[100] != expect_byte(100)) { fail("private_not_shared", q[100]); sc(NR_EXIT, 1, 0, 0); }
    if (sc(NR_MUNMAP, (i64)q, 16384, 0) != 0) { fail("munmap_q", -1); sc(NR_EXIT, 1, 0, 0); }
    if (sc(NR_MUNMAP, (i64)p, 16384, 0) != 0) { fail("munmap_p", -1); sc(NR_EXIT, 1, 0, 0); }
    puts_raw("[C4] T1 MAP_PRIVATE isolated OK\n");

    /* T2: MAP_SHARED 两处映射共享同一文件页 */
    u8 *s = (u8 *)sc6(NR_MMAP, 0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if ((i64)s < 0) { fail("mmap_shared", (i64)s); sc(NR_EXIT, 1, 0, 0); }
    if (s[0] != expect_byte(0) || s[16383] != expect_byte(16383)) {
        fail("shared_read", s[0]); sc(NR_EXIT, 1, 0, 0);
    }
    s[0] = 0x5A; s[4095] = 0x5B; s[5000] = 0x5C; s[16383] = 0x5D;
    u8 *s2 = (u8 *)sc6(NR_MMAP, 0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if ((i64)s2 < 0) { fail("mmap_shared2", (i64)s2); sc(NR_EXIT, 1, 0, 0); }
    if (s2[0] != 0x5A || s2[4095] != 0x5B || s2[5000] != 0x5C || s2[16383] != 0x5D) {
        fail("shared_pagecache_miss", s2[0]); sc(NR_EXIT, 1, 0, 0);
    }
    puts_raw("[C4] T2 MAP_SHARED page cache OK\n");

    /* T3: fork 后子进程独立 mmap 同一文件，写别的页，父进程立即可见 */
    i64 pid = sc(NR_FORK, 0, 0, 0);
    if (pid < 0) { fail("fork", pid); sc(NR_EXIT, 1, 0, 0); }
    if (pid == 0) {
        /* 子进程：重新 mmap 经页缓存查找（不依赖继承的 PTE） */
        u8 *c = (u8 *)sc6(NR_MMAP, 0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if ((i64)c < 0) sc(NR_EXIT, 2, 0, 0);
        if (c[0] != 0x5A || c[5000] != 0x5C) sc(NR_EXIT, 3, 0, 0);
        c[4096] = 0x77;
        c[4100] = 0x66;
        sc(NR_MUNMAP, (i64)c, 16384, 0);
        sc(NR_EXIT, 0, 0, 0);
    }
    int st = 0;
    if (sc6(NR_WAIT4, pid, (i64)&st, 0, 0, 0, 0) != pid) { fail("wait4", -1); sc(NR_EXIT, 1, 0, 0); }
    if (st != 0) { fail("child_exit", st); sc(NR_EXIT, 1, 0, 0); }
    if (s[4096] != 0x77 || s[4100] != 0x66) {
        fail("crossproc_incoherent", s[4096]); sc(NR_EXIT, 1, 0, 0);
    }
    puts_raw("[C4] T3 cross-process coherence OK\n");

    /* T4: msync 后文件内容立即可读 */
    i64 ms = sc(NR_MSYNC, (i64)s, 16384, MS_SYNC);
    if (ms != 0) { fail("msync", ms); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 0, buf, 1) != 0 || buf[0] != 0x5A) { fail("msync_file0", buf[0]); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 4095, buf, 1) != 0 || buf[0] != 0x5B) { fail("msync_file4095", buf[0]); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 4096, buf, 1) != 0 || buf[0] != 0x77) { fail("msync_file4096", buf[0]); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 16383, buf, 1) != 0 || buf[0] != 0x5D) { fail("msync_file16383", buf[0]); sc(NR_EXIT, 1, 0, 0); }
    puts_raw("[C4] T4 msync writeback OK\n");

    /* T5: 不 msync，只 munmap 也必须写回 */
    s[200] = 0x99;
    if (sc(NR_MUNMAP, (i64)s, 16384, 0) != 0) { fail("munmap_s", -1); sc(NR_EXIT, 1, 0, 0); }
    if (read_file_at(fd, 200, buf, 1) != 0 || buf[0] != 0x99) { fail("munmap_no_writeback", buf[0]); sc(NR_EXIT, 1, 0, 0); }
    if (s2[200] != 0x99) { fail("shared_still_mapped", s2[200]); sc(NR_EXIT, 1, 0, 0); }
    if (sc(NR_MUNMAP, (i64)s2, 16384, 0) != 0) { fail("munmap_s2", -1); sc(NR_EXIT, 1, 0, 0); }
    puts_raw("[C4] T5 munmap writeback + cross-map OK\n");

    /* T6: 240MB 私有文件映射只登记 VMA；只 touch 首页和超出文件末尾的远页 */
    const u64 big_len = 240ULL * 1024ULL * 1024ULL;
    u8 *big = (u8 *)sc6(NR_MMAP, 0, (i64)big_len, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    if ((i64)big < 0) { fail("mmap_240m", (i64)big); sc(NR_EXIT, 1, 0, 0); }
    puts_raw("[C4] T6 big mmap -> "); puthex((u64)big);
    if (big[0] != 0x5A) { fail("big_first_page", big[0]); sc(NR_EXIT, 1, 0, 0); }
    if (big[4095] != 0x5B) { fail("big_first_last", big[4095]); sc(NR_EXIT, 1, 0, 0); }
    u64 far = 60000ULL * 4096ULL;   /* 234MB 处，远超 16KB 文件 */
    if (big[far] != 0) { fail("big_beyond_eof", big[far]); sc(NR_EXIT, 1, 0, 0); }
    big[far] = 0xCC;
    if (big[far] != 0xCC) { fail("big_beyond_write", big[far]); sc(NR_EXIT, 1, 0, 0); }
    if (sc(NR_MUNMAP, (i64)big, (i64)big_len, 0) != 0) { fail("munmap_big", -1); sc(NR_EXIT, 1, 0, 0); }
    puts_raw("[C4] T6 240MB lazy mapping OK\n");

    /* T7: 真正的 1GB 长度请求：当前用户窗口放不下整段连续 VA 时应明确 ENOMEM，
     * 而不是“整文件预分配把内存配额吃光”。老代码没有 VMA 前同样受窗口限制，
     * 这里只记录边界返回码，不作为通过条件。 */
    i64 huge = sc6(NR_MMAP, 0, 1024LL * 1024LL * 1024LL, PROT_READ, MAP_PRIVATE, fd, 0);
    puts_raw("[C4] T7 mmap_1g rc="); putint((int)huge);

    /* T8: 累计超过 1GB 的 240MB 映射/解映射序列，每次只 touch 首页。
     * 旧实现每次整段 eager 预分配 240MB（还要逐页读文件），在 2GB 机器 +
     * 进程配额下必然失败；按需 fault 只占 1 页，5 轮都应成功。 */
    for (int round = 0; round < 5; round++) {
        u8 *m = (u8 *)sc6(NR_MMAP, 0, (i64)big_len, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        if ((i64)m < 0) { fail("mmap_loop", (i64)m); sc(NR_EXIT, 1, 0, 0); }
        if (m[0] != 0x5A) { fail("loop_first", m[0]); sc(NR_EXIT, 1, 0, 0); }
        if (sc(NR_MUNMAP, (i64)m, (i64)big_len, 0) != 0) { fail("munmap_loop", -1); sc(NR_EXIT, 1, 0, 0); }
    }
    puts_raw("[C4] T8 5x240MB (1.2GB cumulative) lazy map/unmap OK\n");

    sc(NR_CLOSE, fd, 0, 0);
    puts_raw("[C4] PASS\n");
    sc(NR_EXIT, 0, 0, 0);
}