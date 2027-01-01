/* ============================================================================
 * HepuOS P3: drvupd（非驻留驱动仓库检查 worker）
 *
 * 由 desk_shell 在解锁桌面、启动满 1800 tick 且链路 up 时 fork+exec 拉起一次：
 *   1. SYS_DRIVER_REPO_FETCH(270) 让内核向固定仓库索引发 3 秒超时 HTTP GET；
 *   2. 按旧 hpdesk/drv_mgr 口径逐行解析 name|category|chipset|desc|size，
 *      空行/# 注释/字段不足 4 个 '|' 的垃圾行丢弃，最多计 32 条；
 *   3. 成功且条数 >0：写 /data/k2_drvupd.state ok=1 count=N；
 *      失败或索引为空：写 ok=0 reason=...，由桌面按旧 hpdesk 文案提示
 *      “Driver store unreachable (network required)”，不伪造更新数量。
 *
 * 不做 while(1)、不后台常驻，单次执行后退出。
 * ========================================================================== */
#include "../../ulib.h"
#include "hepu_drvupd.h"

#define DU_O_RDONLY 0
#define DU_O_WRONLY 1
#define DU_O_CREAT  0x40
#define DU_O_TRUNC  0x200
#define DU_PATH_STATE "/data/k2_drvupd.state"
#define DU_BODY_MAX   HEPU_DRVUPD_BODY_MAX

static uint8_t g_body[DU_BODY_MAX + 1];
static char g_small[512];

static void out(const char *s) { while (*s) write(STDOUT_FILENO, s++, 1); }
static void out_dec(uint32_t v)
{
    char b[12]; int i = 0;
    if (v == 0) { write(STDOUT_FILENO, "0", 1); return; }
    while (v && i < 12) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void out_int(int v)
{
    if (v < 0) { write(STDOUT_FILENO, "-", 1); out_dec((uint32_t)(-v)); }
    else out_dec((uint32_t)v);
}
static int s_append(char *d, int cap, int p, const char *s)
{
    while (*s && p < cap - 1) d[p++] = *s++;
    d[p] = 0;
    return p;
}
static int s_dec(char *d, int cap, int p, long v)
{
    char b[16]; int n = 0; int neg = v < 0;
    unsigned long u = neg ? (unsigned long)(-v) : (unsigned long)v;
    if (neg && p < cap - 1) d[p++] = '-';
    if (u == 0) b[n++] = '0';
    while (u && n < 15) { b[n++] = (char)('0' + u % 10); u /= 10; }
    while (n > 0 && p < cap - 1) d[p++] = b[--n];
    d[p] = 0;
    return p;
}

/* ---- 最小文件 IO（整写 + fsync + rename 原子替换） ---- */
static int du_mkdir(const char *p) { return (int)syscall2(SYS_MKDIR, (uint64_t)p, 0); }
static int path_exists(const char *path)
{
    int fd = open(path, DU_O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}
static int write_whole(const char *path, const char *buf, int len)
{
    int fd = open(path, DU_O_WRONLY | DU_O_CREAT | DU_O_TRUNC);
    if (fd < 0) return -1;
    int off = 0;
    while (off < len) {
        int w = write(fd, buf + off, (size_t)(len - off));
        if (w <= 0) { close(fd); return -1; }
        off += w;
    }
    if ((int)syscall1(SYS_FSYNC, (uint64_t)fd) != 0) { close(fd); return -1; }
    close(fd);
    return len;
}
static int write_atomic(const char *path, const char *buf, int len)
{
    char tmp[72], old[72];
    int p = s_append(tmp, (int)sizeof(tmp), 0, path); s_append(tmp, (int)sizeof(tmp), p, ".tmp");
    p = s_append(old, (int)sizeof(old), 0, path); s_append(old, (int)sizeof(old), p, ".old");
    if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
    if (write_whole(tmp, buf, len) < 0) {
        if (path_exists(tmp)) syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(path)) {
        if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
        if ((int)syscall2(SYS_RENAME, (uint64_t)path, (uint64_t)old) != 0) {
            syscall1(SYS_UNLINK, (uint64_t)tmp);
            return -1;
        }
    }
    if ((int)syscall2(SYS_RENAME, (uint64_t)tmp, (uint64_t)path) != 0) {
        if (path_exists(old)) syscall2(SYS_RENAME, (uint64_t)old, (uint64_t)path);
        syscall1(SYS_UNLINK, (uint64_t)tmp);
        return -1;
    }
    if (path_exists(old)) syscall1(SYS_UNLINK, (uint64_t)old);
    return len;
}

/* 旧 drv_mgr_update 同口径：逐行，丢弃空行/#/不足 5 字段(4 个 '|')，最多 32 条。 */
static int count_repo_entries(int blen)
{
    int pos = 0;
    int count = 0;
    while (count < (int)HEPU_DRVUPD_REPO_MAX_ENTRIES && pos < blen) {
        char row[220];
        int rp = 0;
        while (pos < blen && g_body[pos] != '\n' && rp < 219) row[rp++] = (char)g_body[pos++];
        if (pos < blen) pos++;
        if (rp == 0) continue;
        if (row[rp - 1] == '\r') rp--;
        row[rp] = 0;
        if (row[0] == 0 || row[0] == '#') continue;

        int pipes = 0;
        for (int i = 0; row[i]; i++) if (row[i] == '|') pipes++;
        if (pipes < 4) continue;

        if (count < 5) {
            out("[DRVUPD] entry ");
            int n = 0;
            while (n < rp && row[n] && row[n] != '|') {
                char ch = row[n];
                if ((unsigned char)ch < 32 || (unsigned char)ch > 126) ch = '?';
                write(STDOUT_FILENO, &ch, 1);
                n++;
            }
            write(STDOUT_FILENO, "\n", 1);
        }
        count++;
    }
    return count;
}

static int write_state(int ok, uint32_t attempt, uint32_t count, const char *reason)
{
    int p = 0;
    p = s_append(g_small, (int)sizeof(g_small), p, "ver=1\nok=");
    p = s_append(g_small, (int)sizeof(g_small), p, ok ? "1" : "0");
    p = s_append(g_small, (int)sizeof(g_small), p, "\nattempt=");
    p = s_dec(g_small, (int)sizeof(g_small), p, (long)attempt);
    p = s_append(g_small, (int)sizeof(g_small), p, "\ncount=");
    p = s_dec(g_small, (int)sizeof(g_small), p, (long)count);
    p = s_append(g_small, (int)sizeof(g_small), p, "\nreason=");
    p = s_append(g_small, (int)sizeof(g_small), p, reason ? reason : "unknown");
    p = s_append(g_small, (int)sizeof(g_small), p, "\nend=1\n");
    return write_atomic(DU_PATH_STATE, g_small, p) > 0 ? 0 : -1;
}

int main(void)
{
    du_mkdir("/data");
    uint32_t now = (uint32_t)time();
    int r = (int)syscall3(SYS_DRIVER_REPO_FETCH, (uint64_t)(uintptr_t)g_body,
                          (uint64_t)DU_BODY_MAX, 3);
    out("[DRVUPD] fetch rc="); out_int(r); out("\n");
    if (r <= 0) {
        const char *reason = "http_failed";
        if (r == -2) reason = "no_ip";
        else if (r == -4) reason = "http_status";
        else if (r == -5) reason = "empty_body";
        write_state(0, now ? now : (uint32_t)time(), 0, reason);
        out("[DRVUPD] failed reason="); out(reason); out("\n");
        return 1;
    }
    if (r > (int)DU_BODY_MAX) r = (int)DU_BODY_MAX;
    g_body[r] = 0;
    int count = count_repo_entries(r);
    if (count <= 0) {
        write_state(0, now ? now : (uint32_t)time(), 0, "empty_index");
        out("[DRVUPD] failed reason=empty_index\n");
        return 1;
    }
    if (write_state(1, now ? now : (uint32_t)time(), (uint32_t)count, "ok") != 0) {
        out("[DRVUPD] failed reason=write_failed\n");
        return 1;
    }
    out("[DRVUPD] ok count="); out_dec((uint32_t)count); out("\n");
    return 0;
}

void _start(void) { exit(main()); }