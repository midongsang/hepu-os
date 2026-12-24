#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <stdint.h>

#define EVIOCGRAB _IOW('E', 0x90, int)

static int fails;
static void check(int ok, const char *what) {
    printf("[C6] %s=%d\n", what, ok ? 1 : 0);
    if (!ok) fails++;
}
static char *read_file(const char *path, int *outlen) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    size_t cap = 65536, n = 0;
    char *b = malloc(cap + 1);
    if (!b) { close(fd); return NULL; }
    for (;;) {
        if (n == cap) { cap *= 2; char *nb = realloc(b, cap + 1); if (!nb) { free(b); close(fd); return NULL; } b = nb; }
        ssize_t r = read(fd, b + n, (int)(cap - n));
        if (r < 0) { if (errno == EINTR) continue; free(b); close(fd); return NULL; }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    b[n] = 0;
    if (outlen) *outlen = (int)n;
    return b;
}
static void show_small_file(const char *path) {
    int n = 0;
    char *b = read_file(path, &n);
    if (!b) { printf("[C6] read_%s=FAIL errno=%d\n", path, errno); fails++; return; }
    printf("[C6] %s: %s", path, b);
    if (n == 0 || b[n - 1] != '\n') printf("\n");
    free(b);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[C6] probe start\n");

    /* 1. /proc/self/maps: 映射后应出现包含该地址范围的 VMA；并含 stack/anon。 */
    int ml = 0;
    char *m0 = read_file("/proc/self/maps", &ml);
    printf("[C6] maps_before_len=%d\n", ml);
    free(m0);
    void *mp = mmap(NULL, 0x30000, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int mmap_ok = (mp != MAP_FAILED);
    if (mmap_ok) ((volatile char *)mp)[0] = 7;
    char *maps = read_file("/proc/self/maps", &ml);
    int line_count = 0, has_stack = 0, has_anon = 0, has_mmap = 0;
    if (maps) {
        char *maps_raw = strdup(maps);
        char *save = NULL;
        for (char *ln = strtok_r(maps, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
            line_count++;
            unsigned long a = 0, b = 0;
            if (sscanf(ln, "%lx-%lx", &a, &b) == 2 && mmap_ok) {
                unsigned long pa = (unsigned long)(uintptr_t)mp;
                if (a <= pa && pa + 0x30000UL <= b) has_mmap = 1;
            }
            if (strstr(ln, "[stack]")) has_stack = 1;
            if (strstr(ln, "[anon]")) has_anon = 1;
        }
        printf("[C6] maps_after_begin\n%s[C6] maps_after_end\n", maps_raw ? maps_raw : maps);
        free(maps_raw);
        free(maps);
    }
    printf("[C6] mmap_ok=%d addr=%p\n[C6] maps_lines=%d\n[C6] maps_has_stack=%d\n[C6] maps_has_anon=%d\n[C6] maps_has_mmap=%d\n",
           mmap_ok, mp, line_count, has_stack, has_anon, has_mmap);
    check(mmap_ok && line_count >= 2 && has_stack && has_mmap, "maps_vma_real");

    /* 2. /proc/meminfo 与 /proc/self/status */
    int mi_len = 0;
    char *mi = read_file("/proc/meminfo", &mi_len);
    int mi_ok = mi && strstr(mi, "MemTotal:") && strstr(mi, "MemFree:") &&
                strstr(mi, "MemAvailable:") && strstr(mi, "SwapTotal:");
    if (mi) { printf("[C6] meminfo_begin\n%s[C6] meminfo_end\n", mi); free(mi); }
    check(mi_ok, "meminfo_fields");

    int st_len = 0;
    char *st = read_file("/proc/self/status", &st_len);
    char *vmsz = st ? strstr(st, "VmSize:") : NULL;
    int st_ok = st && strstr(st, "Name:\t") && strstr(st, "Pid:\t") &&
                strstr(st, "PPid:\t") && strstr(st, "Uid:\t") &&
                strstr(st, "Gid:\t") && vmsz && strstr(st, "VmRSS:\t");
    if (st) { printf("[C6] status_begin\n%s[C6] status_end\n", st); free(st); }
    check(st_ok, "status_fields");

    /* 3. sysfs 只读输入属性 */
    show_small_file("/sys/class/input/event0/name");
    show_small_file("/sys/class/input/event0/phys");
    show_small_file("/sys/class/input/event0/dev");
    show_small_file("/sys/class/input/event0/uevent");
    show_small_file("/sys/class/input/event1/name");
    show_small_file("/sys/class/input/mice/dev");
    int sf_len = 0;
    char *sf = read_file("/sys/class/input/event0/name", &sf_len);
    int sf_ok = sf && strstr(sf, "PS/2 Keyboard");
    free(sf);
    check(sf_ok, "sysfs_name");
    struct stat sb;
    int stf = stat("/sys/class/input/event0/name", &sb);
    check(stf == 0 && S_ISREG(sb.st_mode), "sysfs_stat_regular");
    int wfd = open("/sys/class/input/event0/name", O_WRONLY);
    int werr = 0;
    if (wfd >= 0) { ssize_t wr = write(wfd, "x", 1); werr = (wr < 0 && errno == EROFS); close(wfd); }
    printf("[C6] sysfs_write_erofs=%d\n", werr);
    check(werr, "sysfs_ro");

    /* 4. EVIOCGRAB 独占：先开两个 fd，再 grab；第二打开 EBUSY，第二读者 read EBUSY。 */
    int fd1 = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
    int fd2 = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
    printf("[C6] ev_open fd1=%d fd2=%d errno=%d\n", fd1, fd2, errno);
    int g1 = -1; errno = 0;
    if (fd1 >= 0) g1 = ioctl(fd1, EVIOCGRAB, 1);
    printf("[C6] grab_rc=%d errno=%d\n", g1, errno);
    int e_open_errno = 0, e_open_rc = -99;
    if (fd1 >= 0) {
        errno = 0;
        e_open_rc = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
        e_open_errno = errno;
    }
    printf("[C6] second_open_rc=%d errno=%d\n", e_open_rc, e_open_errno);
    int e_read_errno = 0, e_read_rc = -99;
    if (fd2 >= 0) {
        unsigned char evbuf[64];
        errno = 0;
        e_read_rc = (int)read(fd2, evbuf, sizeof(evbuf));
        e_read_errno = errno;
    }
    printf("[C6] second_read_rc=%d errno=%d\n", e_read_rc, e_read_errno);
    check(fd1 >= 0 && fd2 >= 0 && g1 == 0 && e_open_rc < 0 && e_open_errno == EBUSY,
          "ev_grab_open_ebusy");
    check(e_read_rc < 0 && e_read_errno == EBUSY, "ev_grab_reader_ebusy");
    int g0 = (fd1 >= 0) ? ioctl(fd1, EVIOCGRAB, 0) : -1;
    int fd4 = open("/dev/input/event1", O_RDONLY | O_NONBLOCK);
    printf("[C6] ungrab_rc=%d reopen_rc=%d\n", g0, fd4);
    check(g0 == 0 && fd4 >= 0, "ev_ungrab_reopen");
    if (fd1 >= 0) close(fd1);
    if (fd2 >= 0) close(fd2);
    if (e_open_rc >= 0) close(e_open_rc);
    if (fd4 >= 0) close(fd4);

    printf("[C6] RESULT %s fails=%d\n", fails == 0 ? "PASS" : "FAIL", fails);
    printf("[C6] done\n");
    return fails == 0 ? 0 : 1;
}
