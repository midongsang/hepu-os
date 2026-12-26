/* HepuOS S3d-1：ring3 只读系统信息采集（About 窗口 / Settings About 共用）。
 * 数据源全部为真实内核伪文件：/proc/cpuinfo、/proc/meminfo、/proc/uptime，
 * 显示分辨率来自 SYS_FB_DESC(229)。不缓存：每次重读都反映当前状态。 */
#ifndef HEPU_HUI_SYSINFO_H
#define HEPU_HUI_SYSINFO_H

#include "ulib.h"
#include "version.h"

typedef struct {
    char     cpu_vendor[24];
    char     cpu_model[48];
    int      cpu_cores;
    uint64_t mem_total_kb;
    uint64_t mem_free_kb;
    uint64_t mem_avail_kb;
    uint64_t uptime_sec;
    uint32_t fb_w, fb_h, fb_bpp;
    int      fb_ok;
} hui_sysinfo_t;

static inline int hui_si_strncmp_head(const char *s, const char *pre, int n)
{
    for (int i = 0; i < n; i++) {
        if (!pre[i]) return 1;
        if (s[i] != pre[i]) return 0;
    }
    return 1;
}

static inline int hui_si_readfile(const char *path, char *buf, int cap)
{
    if (cap <= 0) return -1;
    buf[0] = 0;
    int fd = open(path, 0);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)(cap - 1));
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

static inline void hui_si_copy(char *d, int cap, const char *s)
{
    int i = 0;
    for (; s && s[i] && i < cap - 1; i++) d[i] = s[i];
    d[i] = 0;
}

static inline uint64_t hui_si_parse_u64(const char *p, int *used)
{
    while (*p == ' ' || *p == '\t') p++;
    uint64_t v = 0;
    int n = 0;
    while (*p >= '0' && *p <= '9' && n < 18) { v = v * 10 + (uint64_t)(*p - '0'); p++; n++; }
    if (used) *used = n;
    return v;
}

static inline const char *hui_si_find_key(const char *buf, const char *key)
{
    for (const char *p = buf; *p; p++) {
        if ((p == buf || p[-1] == '\n') && hui_si_strncmp_head(p, key, 1)) {
            int k = 0;
            while (key[k] && p[k] == key[k]) k++;
            if (!key[k]) return p + k;
        }
    }
    return 0;
}

static inline void hui_sysinfo_read(hui_sysinfo_t *si)
{
    char buf[2048];
    hui_si_copy(si->cpu_vendor, sizeof(si->cpu_vendor), "UNKNOWN");
    hui_si_copy(si->cpu_model, sizeof(si->cpu_model), "HepuOS Virtual CPU");
    si->cpu_cores = 0;
    si->mem_total_kb = si->mem_free_kb = si->mem_avail_kb = 0;
    si->uptime_sec = 0;
    si->fb_w = si->fb_h = si->fb_bpp = 0;
    si->fb_ok = 0;

    int n = hui_si_readfile("/proc/cpuinfo", buf, sizeof(buf));
    if (n > 0) {
        for (const char *p = buf; *p; p++) {
            if ((p == buf || p[-1] == '\n') && hui_si_strncmp_head(p, "processor", 9))
                si->cpu_cores++;
        }
        const char *v = hui_si_find_key(buf, "vendor_id");
        if (v) {
            while (*v == ' ' || *v == '\t' || *v == ':') v++;
            int i = 0;
            for (; v[i] && v[i] != '\n' && v[i] != '\r' && i < (int)sizeof(si->cpu_vendor) - 1; i++)
                si->cpu_vendor[i] = v[i];
            si->cpu_vendor[i] = 0;
        }
        const char *m = hui_si_find_key(buf, "model name");
        if (m) {
            while (*m == ' ' || *m == '\t' || *m == ':') m++;
            int i = 0;
            for (; m[i] && m[i] != '\n' && m[i] != '\r' && i < (int)sizeof(si->cpu_model) - 1; i++)
                si->cpu_model[i] = m[i];
            si->cpu_model[i] = 0;
        }
    }
    if (si->cpu_cores <= 0) si->cpu_cores = 1;

    n = hui_si_readfile("/proc/meminfo", buf, sizeof(buf));
    if (n > 0) {
        int u = 0;
        const char *p = hui_si_find_key(buf, "MemTotal:");
        if (p) si->mem_total_kb = hui_si_parse_u64(p, &u);
        p = hui_si_find_key(buf, "MemFree:");
        if (p) si->mem_free_kb = hui_si_parse_u64(p, &u);
        p = hui_si_find_key(buf, "MemAvailable:");
        if (p) si->mem_avail_kb = hui_si_parse_u64(p, &u);
    }

    n = hui_si_readfile("/proc/uptime", buf, sizeof(buf));
    if (n > 0) si->uptime_sec = hui_si_parse_u64(buf, 0);

    struct {
        uint64_t phys;
        uint32_t width, height, pitch, bpp, format, flags;
    } fb;
    memset(&fb, 0, sizeof(fb));
    if ((int64_t)syscall1(SYS_FB_DESC, (uint64_t)(uintptr_t)&fb) >= 0 && fb.width > 0) {
        si->fb_w = fb.width;
        si->fb_h = fb.height;
        si->fb_bpp = fb.bpp;
        si->fb_ok = 1;
    }
}

/* (kb) -> "NNN MB" 或 "N.N GB" */
static inline void hui_si_fmt_mem(uint64_t kb, char *out, int cap)
{
    char nb[24];
    if (kb >= 1024ULL * 1024ULL) {
        uint64_t whole = kb / (1024ULL * 1024ULL);
        uint64_t dec = ((kb % (1024ULL * 1024ULL)) * 10ULL) / (1024ULL * 1024ULL);
        itoa((int)whole, nb, 10);
        hui_si_copy(out, cap, nb);
        int p = (int)strlen(out);
        if (p < cap - 1) out[p++] = '.';
        if (p < cap - 1) out[p++] = (char)('0' + (int)dec);
        out[p] = 0;
        int q = (int)strlen(out);
        for (int i = 0; " GB"[i] && q < cap - 1; i++) out[q++] = " GB"[i];
        out[q] = 0;
    } else {
        itoa((int)(kb / 1024ULL), nb, 10);
        hui_si_copy(out, cap, nb);
        int q = (int)strlen(out);
        for (int i = 0; " MB"[i] && q < cap - 1; i++) out[q++] = " MB"[i];
        out[q] = 0;
    }
}

#endif /* HEPU_HUI_SYSINFO_H */
