/* M1 探针：/proc —— 读 cpuinfo、self/maps、self/stat、online，验证伪文件系统 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static int read_file(const char *path, char *buf, int cap, int *bytes)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    *bytes = n;
    return 0;
}

int main(void)
{
    char buf[4096];
    int n, fails = 0;

    if (read_file("/proc/cpuinfo", buf, sizeof(buf), &n) != 0) {
        printf("[M1:proc] FAIL open /proc/cpuinfo\n");
        fails++;
    } else {
        printf("[M1:proc] cpuinfo bytes=%d vendor=%s\n", n,
               strstr(buf, "GenuineIntel") ? "Intel" :
               strstr(buf, "AuthenticAMD") ? "AMD" : "unknown");
        if (!strstr(buf, "processor"))
            { printf("[M1:proc] FAIL cpuinfo no processor line\n"); fails++; }
    }

    if (read_file("/proc/self/maps", buf, sizeof(buf), &n) != 0) {
        printf("[M1:proc] FAIL open /proc/self/maps\n");
        fails++;
    } else {
        printf("[M1:proc] maps bytes=%d\n", n);
        if (!strstr(buf, "r-xp") && !strstr(buf, "rw-p"))
            { printf("[M1:proc] FAIL maps format\n"); fails++; }
    }

    if (read_file("/proc/self/stat", buf, sizeof(buf), &n) != 0) {
        printf("[M1:proc] FAIL open /proc/self/stat\n");
        fails++;
    } else {
        printf("[M1:proc] stat bytes=%d\n", n);
        if (!strchr(buf, ')'))
            { printf("[M1:proc] FAIL stat format\n"); fails++; }
    }

    if (read_file("/proc/uptime", buf, sizeof(buf), &n) != 0) {
        printf("[M1:proc] FAIL open /proc/uptime\n");
        fails++;
    } else {
        printf("[M1:proc] uptime=%s", buf);
    }

    printf("[M1:proc] RESULT: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
