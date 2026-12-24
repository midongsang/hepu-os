/* ============================================================================
 * HepuOS - 最小只读 sysfs 输入设备属性（C6）
 *
 * 只暴露 Linux udev / libinput / 桌面启动脚本真正会读的一小撮属性：
 *   /sys/class/input/event0/{name,phys,dev,uevent}   键盘
 *   /sys/class/input/event1/{name,phys,dev,uevent}   鼠标
 *   /sys/class/input/mice/{name,phys,dev,uevent}     兼容鼠标
 *
 * 不建目录树、不做热插拔；open 由 fs_do_open_kernel 分流，read 由 sys_read
 * 分流，stat 由 fs_stat_sys.c 填伪文件元数据，写路径返回 EROFS。
 * ========================================================================== */
#include <stdint.h>
#include "sysfs64.h"

#define SYSFS_BUF 512
static char g_sysfs_buf[SYSFS_BUF];

static int sf_app(int pos, const char *s)
{
    while (*s && pos < SYSFS_BUF - 1) g_sysfs_buf[pos++] = *s++;
    g_sysfs_buf[pos] = 0;
    return pos;
}

static int sf_num(int pos, unsigned v)
{
    char t[12];
    int n = 0;
    if (!v) t[n++] = '0';
    while (v && n < 11) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && pos < SYSFS_BUF - 1) g_sysfs_buf[pos++] = t[--n];
    g_sysfs_buf[pos] = 0;
    return pos;
}

static int sf_eq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* 0=不在 sysfs 输入表；1=event0 name; 2=event0 phys; 3=event0 dev; 4=event0 uevent;
 * 5..8 event1；9..12 mice。其它 /sys/ 路径返回 0，由调用方当普通路径处理。 */
static int sf_id(const char *path)
{
    if (!path) return 0;
    static const char *base[3] = {
        "/sys/class/input/event0/", "/sys/class/input/event1/", "/sys/class/input/mice/"
    };
    static const char *attr[4] = { "name", "phys", "dev", "uevent" };
    for (int d = 0; d < 3; d++) {
        const char *p = path, *q = base[d];
        while (*q && *p == *q) { p++; q++; }
        if (*q) continue;
        for (int a = 0; a < 4; a++)
            if (sf_eq(p, attr[a])) return 1 + d * 4 + a;
    }
    return 0;
}

int sysfs64_id(const char *path)
{
    return sf_id(path);
}

int sysfs64_is_sys_path(const char *path)
{
    if (!path) return 0;
    return path[0] == '/' && path[1] == 's' && path[2] == 'y' &&
           path[3] == 's' && (path[4] == '/' || path[4] == 0);
}

int sysfs64_read(const char *path, int offset, char *ubuf, int count)
{
    extern int copy_to_user(void *dst, const void *src, unsigned long n);
    int id = sf_id(path);
    if (id <= 0 || !ubuf || count <= 0) return -1;
    int d = (id - 1) / 4;
    int a = (id - 1) % 4;
    const char *name = d == 0 ? "PS/2 Keyboard" : "PS/2 Mouse";
    const char *phys = d == 0 ? "isa0060/serio0/input0" : "isa0060/serio1/input0";
    unsigned minor = d == 0 ? 64u : (d == 1 ? 65u : 63u);
    const char *devname = d == 0 ? "input/event0" : (d == 1 ? "input/event1" : "input/mice");
    int pos = 0;
    g_sysfs_buf[0] = 0;
    if (a == 0) {
        pos = sf_app(pos, name);
        pos = sf_app(pos, "\n");
    } else if (a == 1) {
        pos = sf_app(pos, phys);
        pos = sf_app(pos, "\n");
    } else if (a == 2) {
        pos = sf_app(pos, "13:");
        pos = sf_num(pos, minor);
        pos = sf_app(pos, "\n");
    } else {
        pos = sf_app(pos, "MAJOR=13\nMINOR=");
        pos = sf_num(pos, minor);
        pos = sf_app(pos, "\nDEVNAME=");
        pos = sf_app(pos, devname);
        pos = sf_app(pos, "\n");
    }
    if (offset < 0) offset = 0;
    if (offset >= pos) return 0;
    int n = pos - offset;
    if (n > count) n = count;
    if (copy_to_user(ubuf, g_sysfs_buf + offset, (unsigned long)n) != 0) return -14;
    return n;
}
