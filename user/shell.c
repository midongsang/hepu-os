/* ============================================================================
 * 赫普OS 64位 - 用户态Shell程序
 * 独立ELF64用户态Shell，通过系统调用与内核交互
 * V0.10.106: P0-3 用户态Shell初始版本
 * P1-2: 对齐 hpdesk 终端常用文件/系统命令；新增 ring3 终端 UI 握手模式
 *       （终端窗口本地承担提示符/行编辑/历史/补全/滚动，Shell 无回显执行）。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>

/* 系统调用号唯一真源：kernel/include/syscall.h（构建已带 -I kernel/include）。 */
#include "syscall.h"
#include "version.h"
#include "hepu_systools.h"
#include "hepu_task.h"
#include "hepu_auth.h"

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT  0x40
#define O_TRUNC  0x200

#define TERM_UI_MAGIC  0x1E  /* terminal_gui -> shell: 进入 UI 模式 */
#define TERM_UI_READY  0x1D  /* shell -> terminal_gui: banner 丢弃结束 / 命令完成 */

/* 系统调用内联汇编 */
static inline uint64_t syscall0(uint64_t nr)
{
    register uint64_t ret asm("rax");
    asm volatile("syscall" : "=a"(ret) : "a"(nr) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall1(uint64_t nr, uint64_t a1)
{
    register uint64_t ret asm("rax");
    asm volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall2(uint64_t nr, uint64_t a1, uint64_t a2)
{
    register uint64_t ret asm("rax");
    asm volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    return ret;
}

static inline uint64_t syscall3(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3)
{
    register uint64_t ret asm("rax");
    asm volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}

/* 基础函数 */
static size_t ush_strlen(const char *s)
{
    size_t len = 0;
    while (s[len]) len++;
    return len;
}

static int ush_strcmp(const char *s1, const char *s2)
{
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return *(const uint8_t *)s1 - *(const uint8_t *)s2;
}

static void ush_copy(char *dst, const char *src, size_t cap)
{
    size_t i = 0;
    if (!dst || cap == 0) return;
    if (src) {
        for (; src[i] && i < cap - 1; i++) dst[i] = src[i];
    }
    dst[i] = 0;
}

static void ush_append(char *dst, const char *src, size_t cap)
{
    size_t n = ush_strlen(dst);
    size_t i = 0;
    if (!dst || !src || n >= cap) return;
    for (; src[i] && n + i < cap - 1; i++) dst[n + i] = src[i];
    dst[n + i] = 0;
}

static void ush_puts(const char *s)
{
    if (!s) return;
    syscall3(SYS_WRITE, STDOUT_FILENO, (uint64_t)s, ush_strlen(s));
}

static void ush_write(const char *s, size_t n)
{
    if (s && n) syscall3(SYS_WRITE, STDOUT_FILENO, (uint64_t)s, n);
}

static void ush_putchar(char c)
{
    syscall3(SYS_WRITE, STDOUT_FILENO, (uint64_t)&c, 1);
}

static void ush_putint(int64_t num)
{
    char buf[32];
    int i = 0;
    int neg = 0;
    uint64_t u;
    if (num < 0) { neg = 1; u = (uint64_t)0 - (uint64_t)num; }
    else u = (uint64_t)num;
    if (u == 0) { ush_putchar('0'); return; }
    while (u > 0 && i < 31) { buf[i++] = (char)('0' + (u % 10)); u /= 10; }
    if (neg) ush_putchar('-');
    while (i > 0) ush_putchar(buf[--i]);
}

static void ush_putu64(uint64_t u)
{
    char buf[32];
    int i = 0;
    if (u == 0) { ush_putchar('0'); return; }
    while (u > 0 && i < 31) { buf[i++] = (char)('0' + (u % 10)); u /= 10; }
    while (i > 0) ush_putchar(buf[--i]);
}

static void ush_hex32(uint32_t v)
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 7; i >= 0; i--) ush_putchar(hx[(v >> (i * 4)) & 0xF]);
}

/* 读取一行输入；negotiate=1 时首字节 0x1E 切换到终端 UI 模式（返回 -2）。 */
static int ush_readline(char *buf, int maxlen, int negotiate)
{
    int i = 0;
    char c;
    while (i < maxlen - 1) {
        int64_t n = syscall3(SYS_READ, STDIN_FILENO, (uint64_t)&c, 1);
        if (n <= 0) break;
        if (negotiate && i == 0 && (unsigned char)c == TERM_UI_MAGIC) return -2;
        if (c == '\n' || c == '\r') break;
        if (c == '\b' || c == 0x7F) {
            if (i > 0) {
                /* S3b-5: 按 UTF-8 码点退格，终端里中文一次删整字。 */
                int j = i - 1;
                while (j > 0 && ((unsigned char)buf[j] & 0xC0) == 0x80) j--;
                int n2 = i - j;
                for (int k = 0; k < n2; k++) ush_puts("\b \b");
                i = j;
            }
            continue;
        }
        buf[i++] = c;
        ush_putchar(c);  /* 回显 */
    }
    buf[i] = 0;
    return i;
}

/* UI 模式：terminal_gui 已做本地回显/行编辑，Shell 只按行读取。 */
static int ush_readline_raw(char *buf, int maxlen)
{
    int i = 0;
    char c;
    while (i < maxlen - 1) {
        int64_t n = syscall3(SYS_READ, STDIN_FILENO, (uint64_t)&c, 1);
        if (n <= 0) return -1;
        if (c == '\n' || c == '\r') break;
        buf[i++] = c;
    }
    buf[i] = 0;
    return i;
}

/* ------------------------------- 路径辅助 ------------------------------- */
static void ush_getcwd(char *out, int cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    long n = (long)syscall3(SYS_GETCWD, (uint64_t)out, (uint64_t)cap, 0);
    if (n <= 0) ush_copy(out, "/", (size_t)cap);
    out[cap - 1] = 0;
}

static void ush_resolve(const char *in, char *out, int cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!in || !in[0]) { ush_copy(out, "/", (size_t)cap); return; }
    if (in[0] == '/') { ush_copy(out, in, (size_t)cap); return; }
    char cwd[220];
    ush_getcwd(cwd, sizeof(cwd));
    ush_copy(out, cwd, (size_t)cap);
    if (out[0] != '/') { ush_copy(out, "/", (size_t)cap); }
    if (!(out[0] == '/' && out[1] == 0)) ush_append(out, "/", (size_t)cap);
    ush_append(out, in, (size_t)cap);
}

/* 从 *pp 取下一个空格分隔 token；无可取返回 0。 */
static char *ush_next_tok(char **pp)
{
    char *p = *pp;
    if (!p) return 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { *pp = p; return 0; }
    char *s = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    if (*p) { *p = 0; p++; }
    *pp = p;
    return s;
}

static int ush_parse_int(const char *s, int *out)
{
    int neg = 0, v = 0, any = 0;
    if (!s) return 0;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; any = 1; }
    if (!any) return 0;
    *out = neg ? -v : v;
    return 1;
}

/* ------------------------------ 文件命令 ------------------------------- */
static void cmd_help(void)
{
    ush_puts("HepuOS User Shell Commands:\n");
    ush_puts("  help                 - Show this help\n");
    ush_puts("  ls [dir]             - List files (default: cwd)\n");
    ush_puts("  pwd                  - Print working dir\n");
    ush_puts("  cd [dir]             - Change directory\n");
    ush_puts("  cat F                - Print file\n");
    ush_puts("  head [-n N] F        - Print first N lines (default 10)\n");
    ush_puts("  wc F                 - Count lines, words, bytes\n");
    ush_puts("  cp SRC DST           - Copy file\n");
    ush_puts("  mv SRC DST           - Move/rename file (alias: rename)\n");
    ush_puts("  rm F                 - Remove file\n");
    ush_puts("  rmdir D              - Remove empty directory\n");
    ush_puts("  mkdir D              - Create directory\n");
    ush_puts("  touch F              - Create empty file\n");
    ush_puts("  sha256sum F          - SHA-256 checksum\n");
    ush_puts("  edit F               - Open F in desktop Editor (desktop only)\n");
    ush_puts("  echo [text]          - Echo arguments\n");
    ush_puts("  pid                  - Show current PID\n");
    ush_puts("  time                 - Show epoch/UTC time\n");
    ush_puts("  date                 - Show UTC date/time\n");
    ush_puts("  sleep N              - Sleep N milliseconds\n");
    ush_puts("  clear / cls          - Clear screen\n");
    ush_puts("  uname / ver          - Show system info\n");
    ush_puts("  whoami               - Show signed-in user (if configured)\n");
    ush_puts("  mem                  - Show /proc/meminfo counters\n");
    ush_puts("  net                  - Show network tx/rx byte counters\n");
    ush_puts("  ps                   - List ring3 user tasks\n");
    ush_puts("  drv / usb            - Show driver/USB snapshots\n");
    ush_puts("  disk                 - Show disk/fs snapshot (read-only)\n");
    ush_puts("  reg [get KEY]        - List/read registry (read-only)\n");
    ush_puts("  lang [set zh|en]     - Show language; set is desktop-only\n");
    ush_puts("  devmode              - Show role; toggle is desktop-only\n");
    ush_puts("  run P / exec P       - Run ELF path (default /bin/P.elf)\n");
    ush_puts("  exit / quit          - Exit shell\n");
    ush_puts("  Note: fsck / USB mount / log clear require desktop System Tools.\n");
}

static void cmd_ls(char *args)
{
    static char buf[4096];
    char path[240];
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) ush_copy(path, ".", sizeof(path));
    else ush_resolve(arg, path, sizeof(path));
    long n = (long)syscall3(SYS_READDIR, (uint64_t)path, (uint64_t)buf, sizeof(buf));
    if (n < 0) {
        ush_puts("ls: cannot list ");
        ush_puts(path);
        ush_puts("\n");
        return;
    }
    if (n == 0) { ush_puts("(empty)\n"); return; }
    int off = 0;
    while (off < (int)n) {
        const char *name = buf + off;
        int len = 0;
        while (off + len < (int)n && name[len]) len++;
        if (off + len + 2 > (int)n) break;
        char type = name[len + 1];
        if (name[0]) {
            ush_puts(name);
            if (type == 'd') ush_puts("/");
            ush_puts("\n");
        }
        off += len + 3;
    }
}

static void cmd_cd(char *args)
{
    char path[240];
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) ush_copy(path, "/", sizeof(path));
    else ush_resolve(arg, path, sizeof(path));
    int rc = (int)syscall2(SYS_CHDIR, (uint64_t)path, 0);
    if (rc != 0) {
        ush_puts("cd: no such directory: ");
        ush_puts(path);
        ush_puts("\n");
    }
}

static void cmd_cat(char *args)
{
    char path[240];
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: cat <file>\n"); return; }
    ush_resolve(arg, path, sizeof(path));
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path, O_RDONLY, 0);
    if (fd < 0) { ush_puts("cat: cannot open "); ush_puts(path); ush_puts("\n"); return; }
    char buf[512];
    long n;
    int last = '\n';
    while ((n = (long)syscall3(SYS_READ, fd, (uint64_t)buf, sizeof(buf))) > 0) {
        ush_write(buf, (size_t)n);
        last = (unsigned char)buf[n - 1];
    }
    syscall1(SYS_CLOSE, (uint64_t)fd);
    if (last != '\n') ush_puts("\n");
}

static void cmd_head(char *args)
{
    int lines = 10;
    char *tokp = args;
    char *a = ush_next_tok(&tokp);
    if (!a) { ush_puts("Usage: head [-n N] <file>\n"); return; }
    if (ush_strcmp(a, "-n") == 0) {
        char *ns = ush_next_tok(&tokp);
        if (!ns || !ush_parse_int(ns, &lines) || lines < 0) {
            ush_puts("head: bad -n count\n");
            return;
        }
        a = ush_next_tok(&tokp);
        if (!a) { ush_puts("Usage: head [-n N] <file>\n"); return; }
    }
    char path[240];
    ush_resolve(a, path, sizeof(path));
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path, O_RDONLY, 0);
    if (fd < 0) { ush_puts("head: cannot open "); ush_puts(path); ush_puts("\n"); return; }
    char buf[512];
    int got = 0, stop = 0;
    if (lines == 0) stop = 1;
    while (!stop) {
        long n = (long)syscall3(SYS_READ, fd, (uint64_t)buf, sizeof(buf));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) {
            ush_putchar(buf[i]);
            if (buf[i] == '\n') {
                got++;
                if (got >= lines) { stop = 1; break; }
            }
        }
    }
    syscall1(SYS_CLOSE, (uint64_t)fd);
}

static int ush_isspace(int c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

static void cmd_wc(char *args)
{
    char path[240];
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: wc <file>\n"); return; }
    ush_resolve(arg, path, sizeof(path));
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path, O_RDONLY, 0);
    if (fd < 0) { ush_puts("wc: cannot open "); ush_puts(path); ush_puts("\n"); return; }
    char buf[512];
    uint64_t bytes = 0, lines = 0, words = 0;
    int inword = 0;
    long n;
    while ((n = (long)syscall3(SYS_READ, fd, (uint64_t)buf, sizeof(buf))) > 0) {
        bytes += (uint64_t)n;
        for (long i = 0; i < n; i++) {
            int c = (unsigned char)buf[i];
            if (c == '\n') lines++;
            if (ush_isspace(c)) inword = 0;
            else if (!inword) { inword = 1; words++; }
        }
    }
    syscall1(SYS_CLOSE, (uint64_t)fd);
    ush_putu64(lines); ush_putchar(' ');
    ush_putu64(words); ush_putchar(' ');
    ush_putu64(bytes); ush_putchar(' ');
    ush_puts(path); ush_putchar('\n');
}

static void cmd_cp(char *args)
{
    char *tokp = args;
    char *sarg = ush_next_tok(&tokp);
    char *darg = ush_next_tok(&tokp);
    if (!sarg || !darg) { ush_puts("Usage: cp <src> <dst>\n"); return; }
    char spath[240], dpath[240];
    ush_resolve(sarg, spath, sizeof(spath));
    ush_resolve(darg, dpath, sizeof(dpath));
    long sfd = (long)syscall3(SYS_OPEN, (uint64_t)spath, O_RDONLY, 0);
    if (sfd < 0) { ush_puts("cp: cannot open source "); ush_puts(spath); ush_puts("\n"); return; }
    syscall1(SYS_UNLINK, (uint64_t)dpath);
    long dfd = (long)syscall3(SYS_OPEN, (uint64_t)dpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dfd < 0) {
        syscall1(SYS_CLOSE, (uint64_t)sfd);
        ush_puts("cp: cannot create destination "); ush_puts(dpath); ush_puts("\n");
        return;
    }
    char buf[1024];
    int fail = 0;
    for (;;) {
        long n = (long)syscall3(SYS_READ, (uint64_t)sfd, (uint64_t)buf, sizeof(buf));
        if (n < 0) { fail = 1; break; }
        if (n == 0) break;
        long off = 0;
        while (off < n) {
            long w = (long)syscall3(SYS_WRITE, (uint64_t)dfd, (uint64_t)(buf + off), (uint64_t)(n - off));
            if (w <= 0) { fail = 1; break; }
            off += w;
        }
        if (fail) break;
    }
    syscall1(SYS_CLOSE, (uint64_t)sfd);
    syscall1(SYS_CLOSE, (uint64_t)dfd);
    if (fail) ush_puts("cp: copy failed\n");
}

static void cmd_mv(char *args)
{
    char *tokp = args;
    char *sarg = ush_next_tok(&tokp);
    char *darg = ush_next_tok(&tokp);
    if (!sarg || !darg) { ush_puts("Usage: mv <src> <dst>\n"); return; }
    char spath[240], dpath[240];
    ush_resolve(sarg, spath, sizeof(spath));
    ush_resolve(darg, dpath, sizeof(dpath));
    int rc = (int)syscall2(SYS_RENAME, (uint64_t)spath, (uint64_t)dpath);
    if (rc != 0) ush_puts("mv: rename failed\n");
}

static void cmd_rm(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: rm <file>\n"); return; }
    char path[240];
    ush_resolve(arg, path, sizeof(path));
    int rc = (int)syscall1(SYS_UNLINK, (uint64_t)path);
    if (rc != 0) { ush_puts("rm: cannot remove "); ush_puts(path); ush_puts("\n"); }
}

static void cmd_rmdir(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: rmdir <dir>\n"); return; }
    char path[240];
    ush_resolve(arg, path, sizeof(path));
    int rc = (int)syscall1(SYS_RMDIR, (uint64_t)path);
    if (rc != 0) { ush_puts("rmdir: cannot remove "); ush_puts(path); ush_puts("\n"); }
}

static void cmd_mkdir(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: mkdir <dir>\n"); return; }
    char path[240];
    ush_resolve(arg, path, sizeof(path));
    int rc = (int)syscall2(SYS_MKDIR, (uint64_t)path, 0755);
    if (rc != 0) { ush_puts("mkdir: cannot create "); ush_puts(path); ush_puts("\n"); }
}

static void cmd_touch(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: touch <file>\n"); return; }
    char path[240];
    ush_resolve(arg, path, sizeof(path));
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) { ush_puts("touch: cannot create "); ush_puts(path); ush_puts("\n"); return; }
    syscall1(SYS_CLOSE, (uint64_t)fd);
}

/* ----------------------------- SHA-256 -------------------------------- */
typedef struct {
    uint32_t h[8];
    uint64_t total;
    uint8_t buf[64];
    uint32_t buflen;
} sha256_ctx_t;

static const uint32_t g_sha_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t sha_rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_block(sha256_ctx_t *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + g_sha_k[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(sha256_ctx_t *c)
{
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u;
    c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->total = 0; c->buflen = 0;
}

static void sha256_update(sha256_ctx_t *c, const uint8_t *p, size_t n)
{
    c->total += (uint64_t)n;
    while (n > 0) {
        uint32_t space = 64 - c->buflen;
        uint32_t take = (n < space) ? (uint32_t)n : space;
        for (uint32_t i = 0; i < take; i++) c->buf[c->buflen + i] = p[i];
        c->buflen += take;
        p += take; n -= take;
        if (c->buflen == 64) { sha256_block(c, c->buf); c->buflen = 0; }
    }
}

static void sha256_final(sha256_ctx_t *c, uint8_t out[32])
{
    uint64_t bits = c->total * 8u;
    uint8_t pad[72];
    uint32_t padlen = 0;
    pad[padlen++] = 0x80;
    while (((c->buflen + padlen) % 64) != 56) pad[padlen++] = 0;
    for (int i = 7; i >= 0; i--) pad[padlen++] = (uint8_t)(bits >> (i * 8));
    /* 逐块喂入，避免越过 c->buf 64 字节。 */
    uint32_t off = 0;
    while (off < padlen) {
        uint32_t take = padlen - off;
        if (take > 64 - c->buflen) take = 64 - c->buflen;
        for (uint32_t i = 0; i < take; i++) c->buf[c->buflen + i] = pad[off + i];
        c->buflen += take; off += take;
        if (c->buflen == 64) { sha256_block(c, c->buf); c->buflen = 0; }
    }
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(c->h[i]);
    }
}

static void cmd_sha256sum(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: sha256sum <file>\n"); return; }
    char path[240];
    ush_resolve(arg, path, sizeof(path));
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path, O_RDONLY, 0);
    if (fd < 0) { ush_puts("sha256sum: cannot open "); ush_puts(path); ush_puts("\n"); return; }
    static sha256_ctx_t ctx;
    sha256_init(&ctx);
    uint8_t buf[512];
    long n;
    while ((n = (long)syscall3(SYS_READ, fd, (uint64_t)buf, sizeof(buf))) > 0) {
        sha256_update(&ctx, buf, (size_t)n);
    }
    syscall1(SYS_CLOSE, (uint64_t)fd);
    uint8_t dig[32];
    sha256_final(&ctx, dig);
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        ush_putchar(hx[dig[i] >> 4]);
        ush_putchar(hx[dig[i] & 0xF]);
    }
    ush_puts("  ");
    ush_puts(path);
    ush_puts("\n");
}

static void cmd_edit(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: edit <file>\n"); return; }
    char path[220];
    ush_resolve(arg, path, sizeof(path));
    const char *req = "/data/k2_editor_request";
    syscall1(SYS_UNLINK, (uint64_t)req);
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)req, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0) {
        size_t n = ush_strlen(path);
        syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)path, (uint64_t)n);
        syscall3(SYS_WRITE, (uint64_t)fd, (uint64_t)"\n", 1);
        syscall1(SYS_CLOSE, (uint64_t)fd);
    } else {
        ush_puts("edit: cannot write editor request\n");
        return;
    }
    ush_puts("Opening Editor: ");
    ush_puts(path);
    ush_puts("\n");
    int64_t rc = (int64_t)syscall3(SYS_EXECVE, (uint64_t)"/bin/editor_gui.elf", 0, 0);
    if (rc < 0) ush_puts("edit: Editor unavailable (desktop session required)\n");
    else ush_puts("edit: Editor closed\n");
}

/* ------------------------------ 系统命令 ------------------------------- */
static void cmd_pwd(void)
{
    char buf[240];
    buf[0] = 0;
    syscall3(SYS_GETCWD, (uint64_t)&buf, sizeof(buf), 0);
    buf[sizeof(buf) - 1] = 0;
    ush_puts(buf);
    ush_puts("\n");
}

static void cmd_echo(char *args)
{
    if (args) ush_puts(args);
    ush_puts("\n");
}

static void cmd_pid(void)
{
    ush_puts("PID: ");
    ush_putint((int64_t)syscall0(SYS_GETPID));
    ush_puts("\n");
}

static void ush_put2(int v)
{
    if (v < 10) ush_putchar('0');
    ush_putint(v);
}

static int is_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static int month_days(int y, int m)
{
    static const int md[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    return m == 2 && is_leap(y) ? 29 : md[m - 1];
}

/* Unix epoch -> UTC civil date/time；只用于展示，范围 1970..2100。 */
static void epoch_to_utc(int64_t t, int *year, int *month, int *day,
                         int *hour, int *minute, int *second)
{
    int64_t days = t / 86400;
    int64_t sod = t % 86400;
    int y = 1970, m = 1;
    while (days >= (is_leap(y) ? 366 : 365)) {
        days -= is_leap(y) ? 366 : 365;
        y++;
    }
    while (days >= month_days(y, m)) {
        days -= month_days(y, m);
        m++;
    }
    *year = y; *month = m; *day = (int)days + 1;
    *hour = (int)(sod / 3600);
    *minute = (int)((sod / 60) % 60);
    *second = (int)(sod % 60);
}

static void cmd_time(void)
{
    int64_t t = (int64_t)syscall0(SYS_TIME);
    if (t < 0) t = 0;
    int y, mo, d, h, mi, se;
    epoch_to_utc(t, &y, &mo, &d, &h, &mi, &se);
    ush_puts("Time: "); ush_putint(t); ush_puts("s (");
    ush_put2(h); ush_putchar(':'); ush_put2(mi); ush_putchar(':'); ush_put2(se);
    ush_puts(" UTC)\n");
}

static void cmd_sleep(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    int ms = 0;
    if (!arg || !ush_parse_int(arg, &ms) || ms < 0) {
        ush_puts("Usage: sleep <milliseconds>\n");
        return;
    }
    syscall1(SYS_SLEEP, (uint64_t)ms);
}

static void cmd_clear(void)
{
    ush_puts("\033[2J\033[H");
}

static void cmd_uname(void)
{
    ush_puts("HepuOS " HEPU_OS_VERSION " x86_64\n");
}

static void cmd_ver(void)
{
    ush_puts("HepuOS " HEPU_OS_VERSION " x86_64 (ring 3 user mode)\n");
}

static void cmd_date(void)
{
    int64_t t = (int64_t)syscall0(SYS_TIME);
    if (t < 0) t = 0;
    int y, mo, d, h, mi, se;
    epoch_to_utc(t, &y, &mo, &d, &h, &mi, &se);
    ush_putint(y); ush_putchar('-'); ush_put2(mo); ush_putchar('-'); ush_put2(d);
    ush_putchar(' '); ush_put2(h); ush_putchar(':'); ush_put2(mi); ush_putchar(':'); ush_put2(se);
    ush_puts(" UTC\n");
}

static int ush_auth_status(hepu_auth_status_t *st)
{
    static hepu_auth_status_t tmp;
    uint8_t *p = (uint8_t *)&tmp;
    for (size_t i = 0; i < sizeof(tmp); i++) p[i] = 0;
    tmp.abi = HEPU_AUTH_ABI;
    int64_t r = (int64_t)syscall2(SYS_AUTH, HEPU_AUTH_CMD_STATUS, (uint64_t)&tmp);
    if (r < 0) return 0;
    if (st) *st = tmp;
    return 1;
}

static void cmd_whoami(void)
{
    hepu_auth_status_t st;
    if (ush_auth_status(&st) && st.configured && st.user[0]) {
        st.user[31] = 0;
        ush_puts(st.user);
        ush_puts("\n");
    } else {
        ush_puts("user\n");
    }
}

static void cmd_devmode(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    hepu_auth_status_t st;
    int ok = ush_auth_status(&st);
    const char *role = "normal";
    if (ok && st.role == HEPU_AUTH_ROLE_DEVELOPER) role = "developer";
    ush_puts("devmode: role=");
    ush_puts(role);
    ush_puts("\n");
    if (arg) ush_puts("devmode: toggle is desktop-only (ring3 shell is read-only)\n");
}

static void cmd_lang(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (arg && ush_strcmp(arg, "set") == 0) {
        ush_puts("lang set: desktop Settings only (SYS_AUTH restricted)\n");
        return;
    }
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)"/lang.conf", O_RDONLY, 0);
    if (fd >= 0) {
        char buf[64];
        long n = (long)syscall3(SYS_READ, (uint64_t)fd, (uint64_t)buf, sizeof(buf) - 1);
        syscall1(SYS_CLOSE, (uint64_t)fd);
        if (n > 0) {
            buf[n] = 0;
            while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) buf[--n] = 0;
            ush_puts("language: ");
            ush_puts(buf);
            ush_puts("\n");
            return;
        }
    }
    ush_puts("language: en (default)\n");
}

static void cmd_mem(void)
{
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)"/proc/meminfo", O_RDONLY, 0);
    if (fd < 0) { ush_puts("mem: /proc/meminfo unavailable\n"); return; }
    char buf[512];
    long n;
    while ((n = (long)syscall3(SYS_READ, (uint64_t)fd, (uint64_t)buf, sizeof(buf))) > 0) {
        ush_write(buf, (size_t)n);
    }
    syscall1(SYS_CLOSE, (uint64_t)fd);
}

static void cmd_net(void)
{
    uint64_t tx = 0, rx = 0;
    (void)syscall3(SYS_NET_STATS, (uint64_t)&tx, (uint64_t)&rx, 0);
    ush_puts("NET tx_bytes="); ush_putu64(tx);
    ush_puts(" rx_bytes="); ush_putu64(rx);
    ush_puts("\n");
}

static void cmd_ps(void)
{
    static hepu_task_info_t tasks[HEPU_TASK_MAX];
    int n = (int)syscall2(SYS_TASK_SNAPSHOT, (uint64_t)tasks, HEPU_TASK_MAX);
    if (n < 0) { ush_puts("ps: snapshot unavailable\n"); return; }
    if (n > (int)HEPU_TASK_MAX) n = (int)HEPU_TASK_MAX;
    ush_puts("  PID  PPID   KB  NAME\n");
    for (int i = 0; i < n; i++) {
        if (tasks[i].pid <= 0) continue;
        ush_putint(tasks[i].pid);
        ush_putchar('\t');
        ush_putint(tasks[i].ppid);
        ush_putchar('\t');
        ush_putint((int64_t)tasks[i].mem_pages * 4);
        ush_putchar('\t');
        tasks[i].name[31] = 0;
        ush_puts(tasks[i].name);
        ush_putchar('\n');
    }
}

static void cmd_drv(void)
{
    static hepu_sys_devices_t dev;
    uint8_t *p = (uint8_t *)&dev;
    for (size_t i = 0; i < sizeof(dev); i++) p[i] = 0;
    dev.abi = HEPU_SYSTOOLS_ABI;
    int64_t rc = (int64_t)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DEV_SNAPSHOT, (uint64_t)&dev);
    if (rc < 0) { ush_puts("drv: snapshot unavailable\n"); return; }
    ush_puts("drivers="); ush_putint((int64_t)dev.driver_count);
    ush_puts(" active="); ush_putint((int64_t)dev.driver_active);
    ush_puts(" listed="); ush_putint((int64_t)dev.drivers_returned);
    ush_puts(" pci="); ush_putint((int64_t)dev.pci_count);
    ush_puts("\n");
    uint32_t n = dev.drivers_returned;
    if (n > HEPU_SYS_DRV_MAX) n = HEPU_SYS_DRV_MAX;
    for (uint32_t i = 0; i < n; i++) {
        dev.drivers[i].name[HEPU_SYS_DRV_NAME - 1] = 0;
        dev.drivers[i].category[HEPU_SYS_DRV_CAT - 1] = 0;
        dev.drivers[i].state[HEPU_SYS_DRV_STATE - 1] = 0;
        ush_puts("  ");
        ush_puts(dev.drivers[i].name);
        ush_puts(" [");
        ush_puts(dev.drivers[i].category);
        ush_puts("] ");
        ush_puts(dev.drivers[i].state);
        ush_puts("\n");
    }
}

static void cmd_usb(void)
{
    static hepu_sys_devices_t dev;
    uint8_t *p = (uint8_t *)&dev;
    for (size_t i = 0; i < sizeof(dev); i++) p[i] = 0;
    dev.abi = HEPU_SYSTOOLS_ABI;
    int64_t rc = (int64_t)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DEV_SNAPSHOT, (uint64_t)&dev);
    if (rc < 0) { ush_puts("usb: snapshot unavailable\n"); return; }
    ush_puts("usb_devices="); ush_putint(dev.usb_devices);
    ush_puts(" storage="); ush_putint(dev.usb_storage);
    ush_puts(" kbd="); ush_putint(dev.usb_kbd);
    ush_puts(" mouse="); ush_putint(dev.usb_mouse);
    ush_puts(" storage_backend=");
    ush_puts(dev.storage_backend == 1 ? "USB" : "ATA/IDE");
    ush_puts("\n");
    if (dev.usb_storage) ush_puts("usb mount/umount: desktop System Tools only\n");
}

static void cmd_disk(void)
{
    static hepu_sys_disk_t dk;
    uint8_t *p = (uint8_t *)&dk;
    for (size_t i = 0; i < sizeof(dk); i++) p[i] = 0;
    dk.abi = HEPU_SYSTOOLS_ABI;
    int64_t rc = (int64_t)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_DISK_SNAPSHOT, (uint64_t)&dk);
    if (rc < 0) { ush_puts("disk: snapshot unavailable\n"); return; }
    dk.volume[HEPU_SYS_VOLUME_MAX - 1] = 0;
    ush_puts("volume="); ush_puts(dk.volume[0] ? dk.volume : "(none)");
    ush_puts(" storage="); ush_puts(dk.storage_initialized ? "ready" : "offline");
    ush_puts(" backend="); ush_puts(dk.storage_backend == 1 ? "USB" : "ATA/IDE");
    ush_puts(" ext2=");
    ush_puts(dk.ext2_mounted > 0 ? "mounted" : (dk.ext2_mounted == 0 ? "clean" : "error"));
    ush_puts("\n");
    uint64_t bs = dk.block_size ? dk.block_size : 4096u;
    ush_puts("blocks total="); ush_putu64(dk.total_blocks);
    ush_puts(" free="); ush_putu64(dk.free_blocks);
    ush_puts(" block_size="); ush_putu64(bs);
    ush_puts(" free_mb="); ush_putu64((dk.free_blocks * bs) / (1024u * 1024u));
    ush_puts("\n");
    for (int i = 0; i < 4; i++) {
        if (!dk.parts[i].present) continue;
        ush_puts("  part"); ush_putint(i + 1);
        ush_puts(" lba="); ush_putu64(dk.parts[i].lba_start);
        ush_puts(" sectors="); ush_putu64(dk.parts[i].sectors);
        ush_puts(" type=0x"); ush_hex32(dk.parts[i].type);
        ush_puts(" ext2="); ush_putint(dk.parts[i].fs_ext2);
        ush_puts("\n");
    }
    ush_puts("disk fsck: desktop System Tools only\n");
}

static void cmd_reg(char *args)
{
    static hepu_sys_registry_t reg;
    uint8_t *p = (uint8_t *)&reg;
    for (size_t i = 0; i < sizeof(reg); i++) p[i] = 0;
    reg.abi = HEPU_SYSTOOLS_ABI;
    int64_t rc = (int64_t)syscall2(SYS_SYSTOOLS, HEPU_SYS_CMD_REG_SNAPSHOT, (uint64_t)&reg);
    if (rc < 0) { ush_puts("reg: snapshot unavailable\n"); return; }
    char *tokp = args;
    char *a = ush_next_tok(&tokp);
    if (a && ush_strcmp(a, "get") == 0) {
        char *key = ush_next_tok(&tokp);
        if (!key) { ush_puts("Usage: reg get <key>\n"); return; }
        uint32_t n = reg.count;
        if (n > HEPU_SYS_REG_MAX) n = HEPU_SYS_REG_MAX;
        for (uint32_t i = 0; i < n; i++) {
            reg.items[i].key[HEPU_SYS_REG_KEY - 1] = 0;
            reg.items[i].value[HEPU_SYS_REG_VAL - 1] = 0;
            if (ush_strcmp(reg.items[i].key, key) == 0) {
                ush_puts(reg.items[i].key);
                ush_puts(" = ");
                ush_puts(reg.items[i].value);
                ush_puts("\n");
                return;
            }
        }
        ush_puts("reg: key not found: "); ush_puts(key); ush_puts("\n");
        return;
    }
    if (a && ush_strcmp(a, "set") == 0) {
        ush_puts("reg set: read-only in ring3 shell (desktop Settings only)\n");
        return;
    }
    ush_puts("registry entries="); ush_putint((int64_t)reg.total);
    ush_puts(" shown="); ush_putint((int64_t)reg.count); ush_puts("\n");
    uint32_t n = reg.count;
    if (n > HEPU_SYS_REG_MAX) n = HEPU_SYS_REG_MAX;
    for (uint32_t i = 0; i < n; i++) {
        reg.items[i].key[HEPU_SYS_REG_KEY - 1] = 0;
        reg.items[i].value[HEPU_SYS_REG_VAL - 1] = 0;
        ush_puts("  ");
        ush_puts(reg.items[i].key);
        ush_puts(" = ");
        ush_puts(reg.items[i].value);
        ush_puts("\n");
    }
}

static int ush_has_slash(const char *s)
{
    if (!s) return 0;
    while (*s) { if (*s == '/') return 1; s++; }
    return 0;
}

static void cmd_run(char *args)
{
    char *tokp = args;
    char *arg = ush_next_tok(&tokp);
    if (!arg) { ush_puts("Usage: run <path-or-name>\n"); return; }
    char path[240];
    if (ush_has_slash(arg)) {
        ush_resolve(arg, path, sizeof(path));
    } else {
        ush_copy(path, "/bin/", sizeof(path));
        ush_append(path, arg, sizeof(path));
        ush_append(path, ".elf", sizeof(path));
    }
    int64_t rc = (int64_t)syscall3(SYS_EXECVE, (uint64_t)path, 0, 0);
    if (rc < 0) {
        ush_puts("run: cannot execute ");
        ush_puts(path);
        ush_puts("\n");
    }
}

/* 解析并执行命令 */
static void execute(char *line)
{
    /* 跳过前导空格 */
    while (*line == ' ' || *line == '\t') line++;
    if (*line == 0) return;

    /* 分离命令和参数 */
    char *cmd = line;
    char *args = line;
    while (*args && *args != ' ' && *args != '\t') args++;
    if (*args) { *args = 0; args++; }
    while (*args == ' ' || *args == '\t') args++;

    if (ush_strcmp(cmd, "help") == 0) {
        cmd_help();
    } else if (ush_strcmp(cmd, "ls") == 0) {
        cmd_ls(args);
    } else if (ush_strcmp(cmd, "cd") == 0) {
        cmd_cd(args);
    } else if (ush_strcmp(cmd, "cat") == 0) {
        cmd_cat(args);
    } else if (ush_strcmp(cmd, "head") == 0) {
        cmd_head(args);
    } else if (ush_strcmp(cmd, "wc") == 0) {
        cmd_wc(args);
    } else if (ush_strcmp(cmd, "cp") == 0) {
        cmd_cp(args);
    } else if (ush_strcmp(cmd, "mv") == 0 || ush_strcmp(cmd, "rename") == 0) {
        cmd_mv(args);
    } else if (ush_strcmp(cmd, "rm") == 0) {
        cmd_rm(args);
    } else if (ush_strcmp(cmd, "rmdir") == 0) {
        cmd_rmdir(args);
    } else if (ush_strcmp(cmd, "mkdir") == 0) {
        cmd_mkdir(args);
    } else if (ush_strcmp(cmd, "touch") == 0) {
        cmd_touch(args);
    } else if (ush_strcmp(cmd, "sha256sum") == 0) {
        cmd_sha256sum(args);
    } else if (ush_strcmp(cmd, "edit") == 0) {
        cmd_edit(args);
    } else if (ush_strcmp(cmd, "pwd") == 0) {
        cmd_pwd();
    } else if (ush_strcmp(cmd, "echo") == 0) {
        cmd_echo(args);
    } else if (ush_strcmp(cmd, "pid") == 0) {
        cmd_pid();
    } else if (ush_strcmp(cmd, "time") == 0) {
        cmd_time();
    } else if (ush_strcmp(cmd, "sleep") == 0) {
        cmd_sleep(args);
    } else if (ush_strcmp(cmd, "clear") == 0 || ush_strcmp(cmd, "cls") == 0) {
        cmd_clear();
    } else if (ush_strcmp(cmd, "uname") == 0) {
        cmd_uname();
    } else if (ush_strcmp(cmd, "ver") == 0 || ush_strcmp(cmd, "version") == 0) {
        cmd_ver();
    } else if (ush_strcmp(cmd, "date") == 0) {
        cmd_date();
    } else if (ush_strcmp(cmd, "whoami") == 0) {
        cmd_whoami();
    } else if (ush_strcmp(cmd, "devmode") == 0) {
        cmd_devmode(args);
    } else if (ush_strcmp(cmd, "lang") == 0) {
        cmd_lang(args);
    } else if (ush_strcmp(cmd, "mem") == 0) {
        cmd_mem();
    } else if (ush_strcmp(cmd, "net") == 0) {
        cmd_net();
    } else if (ush_strcmp(cmd, "ps") == 0) {
        cmd_ps();
    } else if (ush_strcmp(cmd, "drv") == 0) {
        cmd_drv();
    } else if (ush_strcmp(cmd, "usb") == 0) {
        cmd_usb();
    } else if (ush_strcmp(cmd, "disk") == 0) {
        cmd_disk();
    } else if (ush_strcmp(cmd, "reg") == 0) {
        cmd_reg(args);
    } else if (ush_strcmp(cmd, "run") == 0 || ush_strcmp(cmd, "exec") == 0) {
        cmd_run(args);
    } else if (ush_strcmp(cmd, "exit") == 0 || ush_strcmp(cmd, "quit") == 0) {
        ush_puts("Goodbye!\n");
        syscall1(SYS_EXIT, 0);
    } else if (ush_strcmp(cmd, "fontdemo") == 0) {
        ush_puts("fontdemo: GUI-only demo (not available in ring3 terminal)\n");
    } else {
        /* 尝试作为外部程序执行 /bin/<cmd>.elf */
        char path[256];
        int i = 0;
        path[i++] = '/'; path[i++] = 'b'; path[i++] = 'i'; path[i++] = 'n'; path[i++] = '/';
        for (int j = 0; cmd[j] && cmd[j] != ' ' && i < 240; j++) path[i++] = cmd[j];
        path[i++] = '.'; path[i++] = 'e'; path[i++] = 'l'; path[i++] = 'f'; path[i] = 0;

        /* 外部命令：64 位 execve 当前是"同步 spawn + 切回"的桥接语义，
         * 不 fork 子进程，避免父子 COW 栈页在子进程退出时被回收。 */
        int64_t rc = (int64_t)syscall3(SYS_EXECVE, (uint64_t)path, 0, 0);
        if (rc < 0) {
            ush_puts("Command not found: ");
            ush_puts(cmd);
            ush_puts("\n");
        }
    }
}

/* 用户态Shell入口 */
void _start(void)
{
    char line[512];

    ush_puts("\n========================================\n");
    ush_puts("  HepuOS 64-bit User Shell (ush)\n");
    ush_puts("  Running in ring 3 (user mode)\n");
    ush_puts("========================================\n");
    ush_puts("Type 'help' for available commands.\n\n");

    /* 第一轮 readline 同时承担与 terminal_gui 的 UI 模式握手：
     * 串口/内核 shell 下没有 magic，首字节照常作为普通行输入处理。 */
    int first_negotiate = 1;
    while (1) {
        ush_puts("ush$ ");
        int len = ush_readline(line, sizeof(line), first_negotiate);
        first_negotiate = 0;
        if (len == -2) {
            /* terminal_gui 交接成功：丢弃旧 banner 后的 UI 循环，
             * 由终端窗口本地提供提示符/编辑/历史/补全/滚动。 */
            ush_putchar((char)TERM_UI_READY);
            while (1) {
                int n = ush_readline_raw(line, sizeof(line));
                if (n < 0) break;
                if (n > 0) execute(line);
                ush_putchar((char)TERM_UI_READY);
            }
            syscall1(SYS_EXIT, 0);
        }
        ush_puts("\n");
        if (len > 0) execute(line);
    }
}
