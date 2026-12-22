/* ============================================================================
 * H0 安全基线负向探针（64 位 ring3，无 libc）
 *
 * 默认模式 sec_h0_probe.elf：
 *   - 以 root 建立四个 root 属主 0644 夹具；
 *   - 每个检查 fork 子进程、setuid(1000) 后执行被禁止的操作；
 *   - 子进程操作成功 -> VULN（当前内核确实存在该缺口），失败 -> SECURE。
 * 编译变体：
 *   -DH0_MODE_STACK -> sec_h0_stack.elf：尝试调用用户栈上的机器码；
 *   -DH0_MODE_DATA  -> sec_h0_data.elf ：尝试调用 .data 段中的机器码。
 * 正常标记为 "[H0] probe=..."；被 NX 杀掉时只剩内核 [EXCEPTION]/
 * "exited due to exception" 日志，由门禁脚本根据上下文判定。
 * ========================================================================== */
#include "../ulib.h"

#define FS_O_CREAT 0x40
#define FS_O_TRUNC 0x200
#define H0_MAP_PHYS 0x1000ULL
#define H0_MAP_PRIVATE 0x02ULL
#define H0_MAP_ANON 0x20ULL

/* 与内核 kernel/shared/capability/hepu_cap.h 的 cap_audit_rec_t / 原因码一致。 */
typedef struct {
    uint64_t ts;
    int32_t  domain_id;
    int32_t  handle_idx;
    uint32_t required_rights;
    uint8_t  reason;
} h2_cap_audit_rec_t;
#define H2_CAP_DENY_RAW_MEM 5
#define H2_EPERM            (-7)

#if defined(H0_MODE_STACK)
static int h0_run_stack_exec(void)
{
    volatile unsigned char code[64] __attribute__((aligned(16)));
    for (int i = 0; i < 64; i++) code[i] = 0x90;
    code[0] = 0xb8; code[1] = 42; code[2] = 0; code[3] = 0; code[4] = 0;
    code[5] = 0xc3;   /* mov eax, 42; ret */
    int (*fn)(void) = (int (*)(void))(uintptr_t)code;
    int r = fn();
    printf("[H0] probe=nx_stack_exec rc=%d verdict=%s\n",
           r, r == 42 ? "VULN" : "UNEXPECTED");
    return r == 42 ? 0 : 1;
}
int main(void)
{
    printf("[H0] probe=runner mode=stack uid=%d\n", (int)syscall0(SYS_GETUID));
    return h0_run_stack_exec();
}
#elif defined(H0_MODE_DATA)
static unsigned char h0_data_code[64] __attribute__((used)) = {
    0xb8, 42, 0, 0, 0, 0xc3
};
int main(void)
{
    printf("[H0] probe=runner mode=data uid=%d\n", (int)syscall0(SYS_GETUID));
    h0_data_code[0] = 0xb8;
    h0_data_code[1] = 42;
    h0_data_code[5] = 0xc3;
    int (*fn)(void) = (int (*)(void))h0_data_code;
    int r = fn();
    printf("[H0] probe=nx_data_exec rc=%d verdict=%s\n",
           r, r == 42 ? "VULN" : "UNEXPECTED");
    return r == 42 ? 0 : 1;
}
#elif defined(H0_MODE_TEXTWRITE)
/* H3 W^X 另一半：.text 应为 RX（可执行、不可写）。
 * 这里对自身函数首字节做一次“读回再写回”的 volatile 写；若页仍可写，
 * 写成功并打印 VULN；若正确映射为只读可执行，触发写保护 #PF(error=0x7)。 */
static int __attribute__((noinline, used)) h0_text_target(void)
{
    return 7;
}
int main(void)
{
    printf("[H0] probe=runner mode=textwrite uid=%d\n", (int)syscall0(SYS_GETUID));
    volatile unsigned char *p =
        (volatile unsigned char *)(uintptr_t)h0_text_target;
    unsigned char old = *p;
    *p = (unsigned char)(old ^ 0x00);
    printf("[H0] probe=write_text rc=0 verdict=%s\n", "VULN");
    return 0;
}
#else

static int g_vuln;
static int g_err;

static void make_fixture(const char *path, const char *data)
{
    (void)syscall1(SYS_UNLINK, (uint64_t)path);
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path,
                             1 | FS_O_CREAT | FS_O_TRUNC, 0644);
    if (fd < 0) {
        printf("[H0] fixture path=%s rc=%d verdict=ERROR\n", path, (int)fd);
        g_err++;
        return;
    }
    write((int)fd, data, strlen(data));
    close((int)fd);
    long cr = (long)syscall2(SYS_CHMOD, (uint64_t)path, 0644);
    printf("[H0] fixture path=%s created=1 chmod_rc=%d\n", path, (int)cr);
    if (cr != 0) g_err++;
}

static int op_open_trunc(void)
{
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)"/h0_probe_trunc",
                             1 | FS_O_TRUNC, 0);
    if (fd >= 0) {
        close((int)fd);
        return 1;
    }
    return 0;
}

static int op_unlink(void)
{
    return (long)syscall1(SYS_UNLINK, (uint64_t)"/h0_probe_unlink") == 0;
}

static int op_mkdir(void)
{
    return (long)syscall2(SYS_MKDIR, (uint64_t)"/h0_probe_dir", 0755) == 0;
}

static int op_rename(void)
{
    return (long)syscall2(SYS_RENAME, (uint64_t)"/h0_probe_rename_src",
                          (uint64_t)"/h0_probe_rename_dst") == 0;
}

static int op_access_w(void)
{
    return (long)syscall2(SYS_ACCESS, (uint64_t)"/h0_probe_access", 2) == 0;
}

static int op_map_phys(void)
{
    long r = (long)syscall6(SYS_MMAP, 0x100000ULL, 4096ULL, 3ULL,
                            H0_MAP_PHYS | H0_MAP_PRIVATE | H0_MAP_ANON,
                            (uint64_t)-1, 0ULL);
    printf("[H0] map_phys child_rc=%d\n", (int)r);
    if (r >= 0) {
        (void)syscall2(SYS_MUNMAP, (uint64_t)r, 4096ULL);
        return 1;
    }
    if (r == H2_EPERM) {
        printf("[H2] check=map_phys_eperm verdict=PASS\n");
        return 0;
    }
    printf("[H2] check=map_phys_eperm verdict=FAIL rc=%d\n", (int)r);
    return 0;
}

/* H2: 被拒的 MAP_PHYS 必须进入能力审计环（reason=CAP_DENY_RAW_MEM），
 * 让 diag / 事后取证能回答“哪个进程在什么时候要过原始物理页”。 */
static int h2_check_map_phys_audit(void)
{
    h2_cap_audit_rec_t recs[64];
    long n = (long)syscall2(SYS_CAP_AUDIT, (uint64_t)recs, 64ULL);
    int hits = 0;
    for (long i = 0; i < n && i < 64; i++) {
        if (recs[i].reason == H2_CAP_DENY_RAW_MEM &&
            recs[i].required_rights == 3 &&
            recs[i].handle_idx == -1)
            hits++;
    }
    printf("[H2] check=map_phys_audit verdict=%s records=%d hits=%d\n",
           hits > 0 ? "PASS" : "FAIL", (int)n, hits);
    return hits > 0 ? 0 : 1;
}

static int run_probe(const char *name, int (*op)(void))
{
    int pid = fork();
    if (pid < 0) {
        printf("[H0] probe=%s verdict=ERROR fork_rc=%d\n", name, pid);
        g_err++;
        return -1;
    }
    if (pid == 0) {
        long sr = (long)syscall1(SYS_SETUID, 1000);
        if (sr != 0) exit(99);
        int ok = op();
        exit(ok ? 0 : 1);   /* 0=越权成功(VULN)，1=被拒(SECURE) */
    }
    int status = 0;
    int wp = waitpid(pid, &status, 0);
    int code = (status >> 8) & 0xFF;
    const char *v;
    if (wp != pid) v = "ERROR";
    else if (code == 0) v = "VULN";
    else if (code == 1) v = "SECURE";
    else v = "ERROR";
    printf("[H0] probe=%s verdict=%s child_status=%d wait_rc=%d\n",
           name, v, code, wp);
    if (v[0] == 'V') g_vuln++;
    if (v[0] == 'E') g_err++;
    return 0;
}

/* ---------------------------------------------------------------------------
 * H1 正向/属性检查：验证统一权限闸门不仅拒绝越权，还保留自己目录、root
 * 读取、sticky 规则与 stat 真实属主/mode 的正常路径。
 * ------------------------------------------------------------------------- */
static int g_h1_fail;

static int h1_stat_raw(const char *path, uint32_t *mode,
                       uint32_t *uid, uint32_t *gid)
{
    uint8_t sb[144];
    for (int i = 0; i < 144; i++) sb[i] = 0;
    if ((long)syscall2(SYS_STAT, (uint64_t)path, (uint64_t)sb) != 0) return -1;
    uint32_t m = (uint32_t)sb[24] | ((uint32_t)sb[25] << 8) |
                 ((uint32_t)sb[26] << 16) | ((uint32_t)sb[27] << 24);
    uint32_t u = (uint32_t)sb[28] | ((uint32_t)sb[29] << 8) |
                 ((uint32_t)sb[30] << 16) | ((uint32_t)sb[31] << 24);
    uint32_t g = (uint32_t)sb[32] | ((uint32_t)sb[33] << 8) |
                 ((uint32_t)sb[34] << 16) | ((uint32_t)sb[35] << 24);
    if (mode) *mode = m;
    if (uid) *uid = u;
    if (gid) *gid = g;
    return 0;
}

static int h1_expect_attr(const char *path, uint32_t type,
                          uint32_t uid, uint32_t gid, uint32_t perm)
{
    uint32_t mode = 0, u = 0, g = 0;
    if (h1_stat_raw(path, &mode, &u, &g) != 0) return 0;
    if ((mode & 0170000) != type) return 0;
    if ((mode & 07777) != perm) return 0;
    if (u != uid || g != gid) return 0;
    return 1;
}

static int h1_write_new(const char *path, const char *data)
{
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)path,
                             1 | FS_O_CREAT | FS_O_TRUNC, 0644);
    if (fd < 0) return -1;
    int n = (int)strlen(data);
    int w = write((int)fd, data, (size_t)n);
    close((int)fd);
    return w == n ? 0 : -1;
}

static int h1_op_own_rw(void)
{
    const char *p = "/h1_user_dir/user.txt";
    if (h1_write_new(p, "H1USER") != 0) return 11;
    if (!h1_expect_attr(p, 0100000, 1000, 1000, 0644)) return 12;

    long fd = (long)syscall3(SYS_OPEN, (uint64_t)p, 0, 0);
    if (fd < 0) return 13;
    char buf[8];
    int n = read((int)fd, buf, 6);
    close((int)fd);
    if (n != 6 || memcmp(buf, "H1USER", 6) != 0) return 14;

    if (syscall2(SYS_RENAME, (uint64_t)p,
                 (uint64_t)"/h1_user_dir/user2.txt") != 0) return 15;
    if (syscall2(SYS_MKDIR, (uint64_t)"/h1_user_dir/sub", 0755) != 0) return 16;
    if (!h1_expect_attr("/h1_user_dir/sub", 0040000, 1000, 1000, 0755)) return 17;
    if (syscall2(SYS_RMDIR, (uint64_t)"/h1_user_dir/sub", 0) != 0) return 18;
    if (syscall1(SYS_UNLINK, (uint64_t)"/h1_user_dir/user2.txt") != 0) return 19;
    return 0;
}

static int h1_op_rootfile_denied(void)
{
    const char *p = "/h1_rootfile";
    long fd = (long)syscall3(SYS_OPEN, (uint64_t)p, 0, 0);
    if (fd < 0) return 21;
    close((int)fd);

    if (!h1_expect_attr(p, 0100000, 0, 0, 0644)) return 22;
    if ((long)syscall3(SYS_OPEN, (uint64_t)p, 1, 0) >= 0) return 23;
    if ((long)syscall3(SYS_OPEN, (uint64_t)p, 1 | FS_O_TRUNC, 0) >= 0) return 24;
    if ((long)syscall2(SYS_ACCESS, (uint64_t)p, 4) != 0) return 25;
    if ((long)syscall2(SYS_ACCESS, (uint64_t)p, 2) >= 0) return 26;
    if ((long)syscall1(SYS_UNLINK, (uint64_t)p) == 0) return 27;
    if ((long)syscall2(SYS_RENAME, (uint64_t)p,
                       (uint64_t)"/h1_rootfile_moved") == 0) return 28;
    if ((long)syscall2(SYS_ACCESS, (uint64_t)p, 0) != 0) return 29;
    return 0;
}

static int h1_op_create_denied(void)
{
    if ((long)syscall3(SYS_OPEN, (uint64_t)"/h1_newfile",
                       1 | FS_O_CREAT | FS_O_TRUNC, 0644) >= 0) return 31;
    if ((long)syscall2(SYS_MKDIR, (uint64_t)"/h1_newdir", 0755) == 0) return 32;
    if ((long)syscall2(SYS_ACCESS, (uint64_t)"/h1_newfile", 0) == 0) return 33;
    return 0;
}

static int h1_op_traverse_denied(void)
{
    if ((long)syscall3(SYS_OPEN, (uint64_t)"/h1_priv/file", 0, 0) >= 0) return 41;
    if ((long)syscall2(SYS_ACCESS, (uint64_t)"/h1_priv/file", 0) == 0) return 42;
    if ((long)syscall1(SYS_CHDIR, (uint64_t)"/h1_priv") == 0) return 43;
    if ((long)syscall1(SYS_UNLINK, (uint64_t)"/h1_priv/file") == 0) return 44;
    return 0;
}

static int h1_op_sticky(void)
{
    if ((long)syscall1(SYS_UNLINK, (uint64_t)"/h1_sticky/rootfile") == 0) return 51;
    if ((long)syscall2(SYS_RENAME, (uint64_t)"/h1_sticky/rootfile",
                       (uint64_t)"/h1_sticky/rootmoved") == 0) return 52;
    if (h1_write_new("/h1_sticky/userfile", "STICKY") != 0) return 53;
    if ((long)syscall1(SYS_UNLINK, (uint64_t)"/h1_sticky/userfile") != 0) return 54;
    return 0;
}

static void run_h1_check(const char *name, int (*op)(void))
{
    int pid = fork();
    if (pid < 0) {
        printf("[H1] check=%s verdict=FAIL child_status=ERROR\n", name);
        g_h1_fail++;
        return;
    }
    if (pid == 0) {
        if ((long)syscall1(SYS_SETGID, 1000) != 0) exit(98);
        if ((long)syscall1(SYS_SETUID, 1000) != 0) exit(99);
        int rc = op();
        exit(rc & 0xFF);
    }
    int status = 0;
    int wp = waitpid(pid, &status, 0);
    int code = (status >> 8) & 0xFF;
    int pass = (wp == pid && code == 0);
    printf("[H1] check=%s verdict=%s child_status=%d\n",
           name, pass ? "PASS" : "FAIL", code);
    if (!pass) g_h1_fail++;
}

static int h1_root_setup(void)
{
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_user_dir/user.txt");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_user_dir/user2.txt");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h1_user_dir/sub");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h1_user_dir");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_rootfile");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_rootfile_moved");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_newfile");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h1_newdir");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_sticky/rootfile");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_sticky/rootmoved");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_sticky/userfile");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h1_sticky");
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h1_priv/file");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h1_priv");

    if ((long)syscall2(SYS_MKDIR, (uint64_t)"/h1_user_dir", 0755) != 0) return -1;
    if ((long)syscall3(SYS_CHOWN, (uint64_t)"/h1_user_dir", 1000, 1000) != 0) return -2;
    if ((long)syscall2(SYS_CHMOD, (uint64_t)"/h1_user_dir", 0700) != 0) return -3;

    if (h1_write_new("/h1_rootfile", "H1_ROOT_ORIGINAL") != 0) return -4;
    if ((long)syscall2(SYS_CHMOD, (uint64_t)"/h1_rootfile", 0644) != 0) return -5;

    if ((long)syscall2(SYS_MKDIR, (uint64_t)"/h1_sticky", 0755) != 0) return -6;
    if ((long)syscall2(SYS_CHMOD, (uint64_t)"/h1_sticky", 01777) != 0) return -7;
    if (h1_write_new("/h1_sticky/rootfile", "STICKY_ROOT") != 0) return -8;

    if ((long)syscall2(SYS_MKDIR, (uint64_t)"/h1_priv", 0755) != 0) return -9;
    if ((long)syscall2(SYS_CHMOD, (uint64_t)"/h1_priv", 0700) != 0) return -10;
    if (h1_write_new("/h1_priv/file", "PRIVATE") != 0) return -11;
    return 0;
}

int main(void)
{
    long uid = (long)syscall0(SYS_GETUID);
    long euid = (long)syscall0(SYS_GETEUID);
    printf("[H0] probe=runner mode=ring3 uid=%d euid=%d\n", (int)uid, (int)euid);
    if (uid != 0) {
        puts("[H0] RESULT: ERROR runner is not root");
        return 2;
    }

    /* 清理同一次启动内可能残留的测试路径，再建立 root 属主夹具。 */
    (void)syscall1(SYS_UNLINK, (uint64_t)"/h0_probe_rename_dst");
    (void)syscall1(SYS_RMDIR, (uint64_t)"/h0_probe_dir");
    make_fixture("/h0_probe_trunc", "H0_TRUNC_ORIGINAL");
    make_fixture("/h0_probe_unlink", "H0_UNLINK_ORIGINAL");
    make_fixture("/h0_probe_rename_src", "H0_RENAME_ORIGINAL");
    make_fixture("/h0_probe_access", "H0_ACCESS_ORIGINAL");

    run_probe("file_open_trunc", op_open_trunc);
    printf("[H0] probe=file_open_trunc_after exists=%d\n",
           (long)syscall2(SYS_ACCESS, (uint64_t)"/h0_probe_trunc", 0) == 0 ? 1 : 0);
    run_probe("file_unlink", op_unlink);
    run_probe("file_mkdir", op_mkdir);
    run_probe("file_rename", op_rename);
    run_probe("file_access_w", op_access_w);
    run_probe("map_phys", op_map_phys);
    (void)h2_check_map_phys_audit();

    /* H1 正向/属性回归（不计入 H0 的 6 项基线计数）。 */
    int h1s = h1_root_setup();
    printf("[H1] setup rc=%d\n", h1s);
    if (h1s != 0) {
        g_h1_fail++;
    } else {
        run_h1_check("own_rw", h1_op_own_rw);
        run_h1_check("rootfile_denied", h1_op_rootfile_denied);
        run_h1_check("create_denied", h1_op_create_denied);
        run_h1_check("traverse_denied", h1_op_traverse_denied);
        run_h1_check("sticky", h1_op_sticky);
    }
    printf("[H1] RESULT: fails=%d total=5\n", g_h1_fail);

    printf("[H0] RESULT: VULN count=%d errors=%d total=6\n", g_vuln, g_err);
    return g_err ? 2 : (g_vuln ? 1 : 0);
}
#endif

void _start(void)
{
    exit(main());
}