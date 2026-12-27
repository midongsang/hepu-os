/* ============================================================================
 * HepuOS - 最小只读 procfs（M1-03，C6 扩展）
 *
 * 只提供真实存在的伪文件，够 glibc / ps / top / 运行时库第一步：
 *   /proc/cpuinfo        CPU 厂商 + processor 行
 *   /proc/self/maps      当前进程 VMA 快照（mmap/brk/TLS/堆栈，不伪造 ELF 段）
 *   /proc/self/stat      "pid (name) S ppid ..."
 *   /proc/uptime         秒 + 百分秒（两列，Linux 同格式）
 *   /proc/self/cmdline   当前进程命令行
 *   /proc/meminfo        内核内存统计（pmm/kheap/页缓存/swap）
 *   /proc/self/status    Name/Pid/PPid/Uid/Gid/VmSize/VmRSS/Umask
 *   /proc/cmdline        内核启动命令行（bootopts64 解析的同一份 cmdline）
 *
 * 不做进程表、不做 /proc/<pid>/、不做目录枚举；open 由 fs_do_open 分流，
 * read 由 sys_read 分流（见 fs_open_sys.c / syscall64_full.c 的 proc64_id 调用）。
 * ========================================================================== */
#include <stdint.h>
#include <stddef.h>
#include "proc64.h"
#include "include/mm_vma_snapshot.h"

#define PROC_BUF 65536
#define PROC_VMA_MAX 1024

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

static int p_append_kb(int pos, uint64_t bytes)
{
    pos = p_append_u64(pos, (bytes + 1023) >> 10);
    return p_append(pos, " kB");
}

static int p_streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

int proc64_id(const char *path)
{
    if (!path) return 0;
    static const char *names[8] = {
        "/proc/cpuinfo", "/proc/self/maps", "/proc/self/stat", "/proc/uptime",
        "/proc/self/cmdline", "/proc/meminfo", "/proc/self/status",
        "/proc/cmdline"
    };
    for (int i = 0; i < 8; i++)
        if (p_streq(path, names[i])) return i + 1;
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

static const char *vma_label(const mm_vma_snap_t *v)
{
    if (v->kind != 0 && v->name[0]) return v->name;
    if (v->start >= 0x6FF00000ULL && v->end <= 0x70000000ULL) return "[stack]";
    if (v->start >= 0x68000000ULL && v->end <= 0x6F000000ULL) return "[heap]";
    if (v->start >= 0x7FFF0000ULL && v->end <= 0x7FFF1000ULL) return "[vdso]";
    return "[anon]";
}

static int build_maps(void)
{
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    int total = 0;
    mm_vma_snap_t *snaps = (mm_vma_snap_t *)kmalloc((uint32_t)(sizeof(*snaps) * PROC_VMA_MAX));
    if (!snaps) return 0;
    int n = mm64_vma_snapshot_current(snaps, PROC_VMA_MAX, &total);
    if (n <= 0) { kfree(snaps); return 0; }
    int pos = 0;
    for (int i = 0; i < n; i++) {
        const mm_vma_snap_t *v = &snaps[i];
        if (v->end <= v->start) continue;
        if (pos >= PROC_BUF - 256) break;   /* 预留单行最大长度，避免截出半行 */
        pos = p_append_hex(pos, v->start);
        pos = p_append(pos, "-");
        pos = p_append_hex(pos, v->end);
        pos = p_append(pos, " ");
        pos = p_append(pos, (v->prot & 1) ? "r" : "-");
        pos = p_append(pos, (v->prot & 2) ? "w" : "-");
        pos = p_append(pos, (v->prot & 4) ? "x" : "-");
        pos = p_append(pos, v->kind == 2 ? "s " : "p ");
        pos = p_append_hex(pos, v->kind == 0 ? 0 : v->file_page_off);
        pos = p_append(pos, " 00:00 0 ");
        pos = p_append(pos, vma_label(v));
        pos = p_append(pos, "\n");
    }
    kfree(snaps);
    return pos;
}

static int build_stat(void)
{
    extern int user_process_current_pid(void);
    extern int user_process_current_name(char *out, int cap);
    extern int user_process_current_ppid(void);
    char name[32];
    if (user_process_current_name(name, sizeof(name)) != 0) {
        name[0] = 'p'; name[1] = 'r'; name[2] = 'o'; name[3] = 'c'; name[4] = 0;
    }
    int pid = user_process_current_pid();
    if (pid < 0) pid = 0;
    int ppid = user_process_current_ppid();
    if (ppid < 0) ppid = 0;
    int pos = 0;
    pos = p_append_u64(pos, (uint64_t)pid);
    pos = p_append(pos, " (");
    pos = p_append(pos, name);
    pos = p_append(pos, ") S ");
    pos = p_append_u64(pos, (uint64_t)ppid);
    pos = p_append(pos, " 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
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

static int build_meminfo(void)
{
    extern void pmm64_get_stats(uint64_t *total, uint64_t *used, uint64_t *free);
    extern void kheap64_get_stats(uint64_t *total, uint64_t *used,
                                  uint64_t *free, uint64_t *ac, uint64_t *fc);
    extern int ext2_cache_used_count(void);
    extern int swap64_get_stats(uint32_t *used, uint32_t *total);
    uint64_t total = 0, used = 0, freeb = 0, cached_b = 0, kt = 0, ku = 0, kf = 0, ac = 0, fc = 0;
    pmm64_get_stats(&total, &used, &freeb);
    kheap64_get_stats(&kt, &ku, &kf, &ac, &fc);
    (void)kt; (void)kf; (void)ac; (void)fc;
    int cs = ext2_cache_used_count();
    if (cs > 0) cached_b = (uint64_t)cs * 4096ULL;
    uint64_t avail = freeb + cached_b;
    if (avail > total) avail = total;
    uint32_t swu = 0, swt = 0;
    int have_swap = (swap64_get_stats(&swu, &swt) == 0);
    uint64_t swt_b = have_swap ? (uint64_t)swt * 4096ULL : 0;
    uint64_t swu_b = have_swap ? (uint64_t)swu * 4096ULL : 0;
    int pos = 0;
    pos = p_append(pos, "MemTotal:       "); pos = p_append_kb(pos, total); pos = p_append(pos, "\n");
    pos = p_append(pos, "MemFree:        "); pos = p_append_kb(pos, freeb); pos = p_append(pos, "\n");
    pos = p_append(pos, "MemAvailable:   "); pos = p_append_kb(pos, avail); pos = p_append(pos, "\n");
    pos = p_append(pos, "Buffers:        0 kB\n");
    pos = p_append(pos, "Cached:         "); pos = p_append_kb(pos, cached_b); pos = p_append(pos, "\n");
    pos = p_append(pos, "SwapTotal:      "); pos = p_append_kb(pos, swt_b); pos = p_append(pos, "\n");
    pos = p_append(pos, "SwapFree:       "); pos = p_append_kb(pos, swt_b > swu_b ? swt_b - swu_b : 0); pos = p_append(pos, "\n");
    pos = p_append(pos, "Slab:           "); pos = p_append_kb(pos, ku); pos = p_append(pos, "\n");
    pos = p_append(pos, "SReclaimable:   0 kB\nSUnreclaim:     0 kB\n");
    return pos;
}

static int build_status(void)
{
    extern int user_process_current_pid(void);
    extern int user_process_current_ppid(void);
    extern int user_process_current_name(char *out, int cap);
    extern int user_process_current_mem_pages(void);
    extern int user_process_cred_get_uid(void);
    extern int user_process_cred_get_euid(void);
    extern int user_process_cred_get_gid(void);
    extern int user_process_cred_get_egid(void);
    extern int user_process_cred_get_umask(void);
    char name[32];
    if (user_process_current_name(name, sizeof(name)) != 0) name[0] = 0;
    int pid = user_process_current_pid(); if (pid < 0) pid = 0;
    int ppid = user_process_current_ppid(); if (ppid < 0) ppid = 0;
    int uid = user_process_cred_get_uid(), euid = user_process_cred_get_euid();
    int gid = user_process_cred_get_gid(), egid = user_process_cred_get_egid();
    int um = user_process_cred_get_umask();
    extern void *kmalloc(uint32_t size);
    extern void kfree(void *ptr);
    int total = 0;
    uint64_t vsz = 0;
    mm_vma_snap_t *snaps = (mm_vma_snap_t *)kmalloc((uint32_t)(sizeof(*snaps) * PROC_VMA_MAX));
    int n = snaps ? mm64_vma_snapshot_current(snaps, PROC_VMA_MAX, &total) : 0;
    for (int i = 0; i < n; i++)
        if (snaps[i].end > snaps[i].start)
            vsz += snaps[i].end - snaps[i].start;
    if (snaps) kfree(snaps);
    uint64_t rss = (uint64_t)user_process_current_mem_pages() * 4096ULL;
    int pos = 0;
    pos = p_append(pos, "Name:\t"); pos = p_append(pos, name[0] ? name : "proc"); pos = p_append(pos, "\n");
    {
        unsigned uv = (unsigned)(um & 0777);
        char ub[5];
        for (int i = 3; i >= 0; i--) { ub[i] = (char)('0' + (uv & 7)); uv >>= 3; }
        ub[4] = 0;
        pos = p_append(pos, "Umask:\t"); pos = p_append(pos, ub); pos = p_append(pos, "\n");
    }
    pos = p_append(pos, "State:\tR (running)\n");
    pos = p_append(pos, "Tgid:\t"); pos = p_append_u64(pos, (uint64_t)pid); pos = p_append(pos, "\n");
    pos = p_append(pos, "Pid:\t"); pos = p_append_u64(pos, (uint64_t)pid); pos = p_append(pos, "\n");
    pos = p_append(pos, "PPid:\t"); pos = p_append_u64(pos, (uint64_t)ppid); pos = p_append(pos, "\n");
    pos = p_append(pos, "Uid:\t"); pos = p_append_u64(pos, (uint64_t)uid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)euid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)uid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)euid); pos = p_append(pos, "\n");
    pos = p_append(pos, "Gid:\t"); pos = p_append_u64(pos, (uint64_t)gid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)egid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)gid); pos = p_append(pos, "\t");
    pos = p_append_u64(pos, (uint64_t)egid); pos = p_append(pos, "\n");
    pos = p_append(pos, "VmSize:\t"); pos = p_append_kb(pos, vsz); pos = p_append(pos, "\n");
    pos = p_append(pos, "VmRSS:\t"); pos = p_append_kb(pos, rss); pos = p_append(pos, "\n");
    return pos;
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
    case 6: len = build_meminfo(); break;
    case 7: len = build_status(); break;
    case 8: {
        extern const char *bootopts_cmdline(void);
        const char *cl = bootopts_cmdline();
        if (cl && cl[0]) {
            len = p_append(0, cl);
            if (len < PROC_BUF - 2) { g_proc_buf[len++] = '\n'; g_proc_buf[len] = 0; }
        }
        break;
    }
    default: return -1;
    }
    if (offset < 0) offset = 0;
    if (offset >= len) return 0;
    int n = len - offset;
    if (n > count) n = count;
    if (copy_to_user(ubuf, g_proc_buf + offset, (unsigned long)n) != 0) return -14;
    return n;
}
