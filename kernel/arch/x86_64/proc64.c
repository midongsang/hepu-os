/* ============================================================================
 * HepuOS - 最小只读 procfs（M1-03）
 *
 * 只提供四个真实存在的伪文件，够 glibc / ps / top / Steam 运行库的第一步：
 *   /proc/cpuinfo      CPU 厂商 + processor 行
 *   /proc/self/maps    当前线程的 text/stack 两段，格式 "[addr]-[addr] r-xp ..."
 *   /proc/self/stat    "pid (name) S ppid ..."，至少要有 ')' 供解析器切分
 *   /proc/uptime       秒 + 百分秒（两列，Linux 同格式）
 *
 * 不做进程表、不做 /proc/<pid>/、不做目录枚举；open 由 fs_do_open 分流，
 * read 由 sys_read 分流（见 fs_open_sys.c / syscall64_full.c 的 proc64_id 调用）。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "proc64.h"

#define PROC_BUF 4096

static char g_proc_buf[PROC_BUF];

static int p_append(int pos, const char *s)
{
    while (*s && pos < PROC_BUF - 1) g_proc_buf[pos++] = *s++;
    g_proc_buf[pos] = 0;
    return pos;
}

static int p_append_u64(int pos, uint64_t v)
{
    char tmp[24];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < 23) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && pos < PROC_BUF - 1) g_proc_buf[pos++] = tmp[--n];
    g_proc_buf[pos] = 0;
    return pos;
}

static int p_append_hex(int pos, uint64_t v)
{
    static const char hx[] = "0123456789abcdef";
    char tmp[20];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < 19) { tmp[n++] = hx[v & 0xF]; v >>= 4; }
    while (n > 0 && pos < PROC_BUF - 1) g_proc_buf[pos++] = tmp[--n];
    g_proc_buf[pos] = 0;
    return pos;
}

int proc64_id(const char *path)
{
    if (!path) return 0;
    static const char *names[5] = {
        "/proc/cpuinfo", "/proc/self/maps", "/proc/self/stat", "/proc/uptime",
        "/proc/self/cmdline"
    };
    for (int i = 0; i < 5; i++) {
        const char *q = names[i];
        const char *p = path;
        int k = 0;
        while (q[k] && p[k] == q[k]) k++;
        if (q[k] == 0 && p[k] == 0) return i + 1;
    }
    return 0;
}

static int build_cpuinfo(void)
{
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    (void)a; (void)c;
    char vendor[13];
    vendor[0] = (char)(b & 0xFF); vendor[1] = (char)((b >> 8) & 0xFF);
    vendor[2] = (char)((b >> 16) & 0xFF); vendor[3] = (char)((b >> 24) & 0xFF);
    vendor[4] = (char)(d & 0xFF); vendor[5] = (char)((d >> 8) & 0xFF);
    vendor[6] = (char)((d >> 16) & 0xFF); vendor[7] = (char)((d >> 24) & 0xFF);
    vendor[8] = (char)(c & 0xFF); vendor[9] = (char)((c >> 8) & 0xFF);
    vendor[10] = (char)((c >> 16) & 0xFF); vendor[11] = (char)((c >> 24) & 0xFF);
    vendor[12] = 0;
    extern uint32_t smp_get_cpu_count(void);
    uint32_t ncpu = smp_get_cpu_count();
    if (ncpu < 1) ncpu = 1;
    if (ncpu > 16) ncpu = 16;
    int pos = 0;
    for (uint32_t cpu = 0; cpu < ncpu; cpu++) {
        pos = p_append(pos, "processor\t: ");
        pos = p_append_u64(pos, (uint64_t)cpu);
        pos = p_append(pos, "\nvendor_id\t: ");
        pos = p_append(pos, vendor);
        pos = p_append(pos, "\nmodel name\t: HepuOS Virtual CPU\ncpu MHz\t\t: 1000.000\n"
                           "cache size\t: 0 KB\n\n");
    }
    return pos;
}

static int build_maps(void)
{
    extern uint64_t g_syscall_ret_rip;
    extern uint64_t *syscall64_ustack_slot_ptr(void);
    uint64_t rip = g_syscall_ret_rip;
    uint64_t rsp = *syscall64_ustack_slot_ptr();
    uint64_t text = rip & ~0xFFFULL;
    uint64_t stack = rsp & ~0xFFFULL;
    int pos = 0;
    pos = p_append_hex(pos, text);
    pos = p_append(pos, "-");
    pos = p_append_hex(pos, text + 0x1000);
    pos = p_append(pos, " r-xp 00000000 00:00 0 /bin/app\n");
    pos = p_append_hex(pos, stack);
    pos = p_append(pos, "-");
    pos = p_append_hex(pos, stack + 0x1000);
    pos = p_append(pos, " rw-p 00000000 00:00 0 [stack]\n");
    pos = p_append(pos, "00000000-00000000 rw-p 00000000 00:00 0 [heap]\n");
    return pos;
}

static int build_stat(void)
{
    extern int user_process_current_pid(void);
    extern int user_process_current_name(char *out, int cap);
    char name[32];
    if (user_process_current_name(name, sizeof(name)) != 0) {
        name[0] = 'p'; name[1] = 'r'; name[2] = 'o'; name[3] = 'c'; name[4] = 0;
    }
    int pid = user_process_current_pid();
    if (pid < 0) pid = 0;
    int pos = 0;
    pos = p_append_u64(pos, (uint64_t)pid);
    pos = p_append(pos, " (");
    pos = p_append(pos, name);
    pos = p_append(pos, ") S 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
    return pos;
}

static int build_uptime(void)
{
    extern uint64_t pit64_get_ticks(void);
    uint64_t ms = pit64_get_ticks();     /* 1000Hz → ms */
    uint64_t sec = ms / 1000, cs = (ms % 1000) / 10;
    int pos = 0;
    pos = p_append_u64(pos, sec);
    pos = p_append(pos, ".");
    if (cs < 10) pos = p_append(pos, "0");
    pos = p_append_u64(pos, cs);
    pos = p_append(pos, " ");
    pos = p_append_u64(pos, sec);        /* 第二列：idle，同值即可 */
    pos = p_append(pos, ".");
    if (cs < 10) pos = p_append(pos, "0");
    pos = p_append_u64(pos, cs);
    pos = p_append(pos, "\n");
    return pos;
}

static int build_cmdline(void)
{
    extern int user_process_current_cmdline(char *out, int cap);
    int n = user_process_current_cmdline(g_proc_buf, PROC_BUF);
    if (n < 0) return 0;
    return n;
}

int proc64_read(const char *path, int offset, char *ubuf, int count)
{
    extern int copy_to_user(void *dst, const void *src, unsigned long size);
    int id = proc64_id(path);
    if (id <= 0 || !ubuf || count <= 0) return -1;
    g_proc_buf[0] = 0;
    int len = 0;
    switch (id) {
    case 1: len = build_cpuinfo(); break;
    case 2: len = build_maps(); break;
    case 3: len = build_stat(); break;
    case 4: len = build_uptime(); break;
    case 5: len = build_cmdline(); break;
    default: return -1;
    }
    if (offset < 0) offset = 0;
    if (offset >= len) return 0;
    int n = len - offset;
    if (n > count) n = count;
    if (copy_to_user(ubuf, g_proc_buf + offset, (unsigned long)n) != 0) return -14;
    return n;
}
