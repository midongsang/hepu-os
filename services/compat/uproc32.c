/* ============================================================================
 * 赫普OS 32位 - 统一用户程序加载 ABI 实现
 *
 * 复用既有 initrd 解析 + binfmt 加载链（ELF32/PE32/Mach-O），只做：
 *   1. 参数校验与口径适配（BINFMT_* → HEPU_E_* / pid）；
 *   2. 结构化 argv 通道下发到加载器；
 *   3. 两侧一致的 [UPROC] 取证标记。
 * 不重写任何程序加载逻辑；旧 sys_execve_impl / binfmt_exec 薄壳保留。
 * ========================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "uproc.h"
#include "binfmt.h"
#include "initrd.h"
#include "vfs.h"
#include "kheap.h"
#include "process.h"
#include "vga.h"
#include "serial.h"

#define UPROC_SERIAL 0x3F8

/* 串口十进制有符号数（32 位 vga_puts 不镜像串口，取证走 serial_puts） */
static void uproc_serial_dec(int v)
{
    char buf[12];
    int n = 0;
    if (v < 0) { buf[n++] = '-'; v = -v; }
    char tmp[10];
    int t = 0;
    if (v == 0) tmp[t++] = '0';
    while (v) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
    while (t) buf[n++] = tmp[--t];
    buf[n] = 0;
    serial_puts(UPROC_SERIAL, buf);
}

/* 拼一条 "prog arg1 arg2" 整串（PE/Mach-O 加载器仍按整串分词，沿用旧路径） */
static void uproc_join_cmdline(const char *const argv[], int argc, char *out, int outsz)
{
    int c = 0;
    for (int i = 0; i < argc && c < outsz - 2; i++) {
        if (i) out[c++] = ' ';
        const char *s = argv[i];
        while (*s && c < outsz - 1) out[c++] = *s++;
    }
    out[c] = 0;
}

/* 32 位 hepu_exec 原先只查 initrd；64 位查 ext2/VFS。这里补 VFS 兜底，
 * 让 32 位也能按 /bin/xxx.elf 的文件路径运行，不再要求程序必须烧进 initrd。
 * 小文件走静态缓冲，避免 32 位 kheap 的碎片问题；大文件才 kmalloc。 */
#define UPROC_EXEC_BUF_SIZE (16u * 1024u)
static uint8_t s_uproc_exec_buf[UPROC_EXEC_BUF_SIZE];

/* ext2 直读兜底：32 位启动时 ext2 已挂载，但根 VFS 别名未必可用；
 * 按 Linux 的“内核拿着根 fs 读 /bin”思路，直接从 ext2 inode 读。 */
static int uproc_read_ext2(const char *path, uint8_t **out, uint32_t *out_size)
{
    char dir[96];
    char name[64];
    const char *base = path;
    uint32_t dl = 0, nl = 0;

    if (!path || path[0] != '/') return -1;
    for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;
    if (base == path + 1) {
        dir[dl++] = '/';
    } else {
        uint32_t n = (uint32_t)(base - path - 1);
        if (n >= sizeof(dir)) return -1;
        for (uint32_t i = 0; i < n; i++) dir[dl++] = path[i];
    }
    dir[dl] = 0;
    while (base[nl] && nl < sizeof(name) - 1) { name[nl] = base[nl]; nl++; }
    name[nl] = 0;
    if (!name[0]) return -1;

    extern int ide_ext2_mount(void);
    extern int ide_ext2_get_file_size(const char *, const char *);
    extern int ide_ext2_read_file(const char *, const char *, char *, int);
    if (ide_ext2_mount() != 0) return -1;
    /* 不把大文件放进 BSS：32 位内核的静态区增长会改变 BSS 布局，
     * 进而踩到 binfmt 注册表。按 Linux 的“按 inode 大小分配临时页”做法走堆；
     * 不再固定 64KB，避免稍大的用户程序被静默截断。 */
    int fsz = ide_ext2_get_file_size(dir, name);
    if (fsz <= 0 || fsz > 16 * 1024 * 1024) return -1;
    uint8_t *buf = (uint8_t *)kmalloc((uint32_t)fsz + 1);
    if (!buf) return -1;
    int n = ide_ext2_read_file(dir, name, (char *)buf, fsz + 1);
    if (n <= 0) { kfree(buf); return -1; }
    *out = buf;
    *out_size = (uint32_t)n;
    return 0;
}

static int uproc_read_vfs(const char *path, uint8_t **out, uint32_t *out_size)
{
    char cand[128];
    const char *try_path = path;

    if (!path || !path[0] || !out || !out_size) return -1;
    if (path[0] != '/') {
        int n = 0;
        const char *pfx = "/bin/";
        while (pfx[n] && n < (int)sizeof(cand) - 1) { cand[n] = pfx[n]; n++; }
        while (*path && n < (int)sizeof(cand) - 1) cand[n++] = *path++;
        cand[n] = 0;
        try_path = cand;
    }

    int fd = vfs_open(try_path, VFS_O_RDONLY);
    if (fd < 0) return uproc_read_ext2(try_path, out, out_size);

    int fsz = vfs_fsize(fd);
    if (fsz <= 0) { vfs_close(fd); return -1; }

    uint8_t *buf;
    if ((uint32_t)fsz <= sizeof(s_uproc_exec_buf)) buf = s_uproc_exec_buf;
    else buf = (uint8_t *)kmalloc((size_t)fsz);
    if (!buf) { vfs_close(fd); return -1; }

    int n = vfs_read_kernel(fd, buf, (uint32_t)fsz);
    vfs_close(fd);
    if (n != fsz) {
        if (buf != s_uproc_exec_buf) kfree(buf);
        return -1;
    }

    *out = buf;
    *out_size = (uint32_t)fsz;
    return 0;
}

static void uproc_release_vfs(uint8_t *buf)
{
    if (buf && buf != s_uproc_exec_buf) kfree(buf);
}

int hepu_exec(const char *path, int argc, const char *const argv[])
{
    /* ---- 参数校验 ---- */
    if (!path || !path[0]) return HEPU_E_ARG;
    if (argc < 1) return HEPU_E_ARG;
    if (argc > HEPU_EXEC_MAX_ARGC) return HEPU_E_ARG;
    if (!argv) return HEPU_E_ARG;
    for (int i = 0; i < argc; i++) {
        if (!argv[i]) return HEPU_E_ARG;
    }

    /* ---- 根文件系统优先，initrd 兜底 ----
     * Linux 的启动模型是“磁盘 rootfs 是正式的 /，initramfs 只负责把系统带起来”。
     * 32 位以前先查 initrd，导致 rootfs 里更新过的 /bin/udesk.elf 被 initrd 的旧副本
     * 盖住。这里对绝对路径先读 ext2，再回退 initrd/VFS；标准无分区镜像会立即
     * 落到原来的 initrd 路径。 */
    uint8_t *data = 0;
    uint32_t size = 0;
    int from_vfs = 0;

    if (path[0] == '/')
        if (uproc_read_ext2(path, &data, &size) == 0) from_vfs = 1;

    const char *base = path;
    for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;
    char full[80];
    int k = 0;
    while (base[k] && k < 70) { full[k] = base[k]; k++; }
    full[k] = 0;

    int fd = -1;
    if (!data && initrd_ready()) {
        fd = initrd_open(full);
        if (fd < 0 && k <= 71) {
            strcpy(full + k, ".elf");
            full[k + 4] = 0;
            fd = initrd_open(full);
        }
    }

    if (fd >= 0) {
        size = (uint32_t)initrd_size(fd);
        int idx = initrd_find(full);
        if (fd >= 0) initrd_close(fd);
        if (idx >= 0 && size > 0)
            data = initrd_get_data(idx);
    }

    if (data) {
        /* ext2 直读的堆缓冲已由 from_vfs=1 标记；initrd 数据保持 0，
         * 不能误当 VFS 堆指针释放。 */
    } else {
        if (uproc_read_vfs(path, &data, &size) != 0) {
            serial_puts(UPROC_SERIAL, "[UPROC] exec path=");
            serial_puts(UPROC_SERIAL, path);
            serial_puts(UPROC_SERIAL, " rc=");
            uproc_serial_dec(HEPU_E_NOENT);
            serial_puts(UPROC_SERIAL, " src=none\n");
            return HEPU_E_NOENT;
        }
        from_vfs = 1;
    }

    /* PE/Mach-O 走整串 cmdline；ELF32 走结构化 argv 通道（同一套 argc/argv） */
    /* 进入用户态前先记来源；桌面这类常驻程序不会返回，不能只靠返回后的日志。 */
    serial_puts(UPROC_SERIAL, "[UPROC] exec path=");
    serial_puts(UPROC_SERIAL, path);
    serial_puts(UPROC_SERIAL, " src=");
    serial_puts(UPROC_SERIAL, from_vfs ? "vfs" : "initrd");
    serial_puts(UPROC_SERIAL, " size=");
    uproc_serial_dec((int)size);
    serial_puts(UPROC_SERIAL, "\n");

    char cmdline[128];
    uproc_join_cmdline(argv, argc, cmdline, sizeof(cmdline));
    binfmt_set_cmdline(cmdline);
    binfmt_set_argv(argc, argv);

    int rc = binfmt_exec(base, data, size);
    if (from_vfs) uproc_release_vfs(data);

    int out;
    switch (rc) {
    case BINFMT_OK: {
        int pid = binfmt_last_pid();
        out = (pid > 0) ? pid : HEPU_E_LOAD;
        break;
    }
    case BINFMT_ERR_MEM:  out = HEPU_E_NOMEM; break;
    case BINFMT_ERR_IO:   out = HEPU_E_NOENT; break;
    case BINFMT_ERR_FORMAT:
    case BINFMT_ERR_UNSUP:
    default:               out = HEPU_E_LOAD; break;
    }

    serial_puts(UPROC_SERIAL, "[UPROC] exec path=");
    serial_puts(UPROC_SERIAL, path);
    serial_puts(UPROC_SERIAL, " src=");
    serial_puts(UPROC_SERIAL, from_vfs ? "vfs" : "initrd");
    serial_puts(UPROC_SERIAL, " size=");
    uproc_serial_dec((int)size);
    serial_puts(UPROC_SERIAL, " rc=");
    uproc_serial_dec(out);
    serial_puts(UPROC_SERIAL, "\n");
    return out;
}

int hepu_exec_static(const char *name, void (*entry)(void))
{
    if (!name || !name[0] || !entry) return HEPU_E_ARG;

    extern process_t *process_create(const char *, uint32_t,
                                      privilege_t, uint32_t);
    process_t *proc = process_create(name, (uint32_t)(uintptr_t)entry,
                                     PRIV_USER, 1 /* NORM */);
    if (!proc) {
        serial_puts(UPROC_SERIAL, "[UPROC] exec-static name=");
        serial_puts(UPROC_SERIAL, name);
        serial_puts(UPROC_SERIAL, " rc=");
        uproc_serial_dec(HEPU_E_NOMEM);
        serial_puts(UPROC_SERIAL, "\n");
        return HEPU_E_NOMEM;
    }

    serial_puts(UPROC_SERIAL, "[UPROC] exec-static name=");
    serial_puts(UPROC_SERIAL, name);
    serial_puts(UPROC_SERIAL, " rc=");
    uproc_serial_dec(proc->pid);
    serial_puts(UPROC_SERIAL, "\n");
    return proc->pid;
}
