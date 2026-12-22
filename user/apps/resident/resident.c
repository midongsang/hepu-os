/* 常驻用户态 daemon：residentd
 *
 * 这不再只是 ticker。它在 /data 上提供最小文件请求/响应数据链路：
 *   /data/resident.in   外部写入的单行请求（shell: write <path> <cmd>）
 *   /data/resident.out  最近一次响应
 *   /data/residentd.log 追加式启动/心跳/请求处理日志
 *
 * 命令：ping / status / events / echo:<text>。events 会读取内核
 * /hepu_events.log 并返回当前行数，作为 daemon 读取真实内核数据的入口。
 *
 * M67 起同时提供 64 位用户态邮箱：启动 create 自己的 IPC 队列并把 PID
 * 写到 /data/resident.pid，客户端按 PID 发送请求，daemon 按 sender_pid
 * 回包。旧文件链路保留为回退/诊断路径。没有 /data 时保持纯 ticker，
 * 不把缺盘说成成功。
 */
#include <stdint.h>

#define SYS_OPEN   8
#define SYS_READ   9
#define SYS_WRITE  10
#define SYS_CLOSE  11
#define SYS_LSEEK  14
#define SYS_SLEEP  15
#define SYS_UNLINK 27
#define SYS_RENAME 28
#define SYS_GETPID 7
#define SYS_IPC_SEND 12
#define SYS_IPC_RECV 13
#define SYS_IPC_QUEUE_CREATE 243

#define O_RDONLY 0
#define O_WRONLY 1
#define O_CREAT  0x40
#define SEEK_SET 0
#define SEEK_END 2

#define PATH_LOG  "/data/residentd.log"
#define PATH_LOG_OLD "/data/residentd.log.1"
#define PATH_REQ  "/data/resident.in"
#define PATH_RESP "/data/resident.out"
#define PATH_PID  "/resident.pid"        /* IPC 汇合点，不依赖 /data */
#define PATH_PID_DATA "/data/resident.pid" /* /data 可用时额外发布一份 */
#define PATH_EVENTS "/hepu_events.log"

#define REQ_MAX 96
#define IPC_DATA_MAX 256
#define LOG_MAX 8192

/* M67: 与 kernel/arch/x86_64/ipc64.h 完全一致的 268 字节用户 ABI。 */
typedef struct {
    uint32_t sender_pid;
    uint32_t type;
    uint32_t length;
    uint8_t  data[IPC_DATA_MAX];
} ipc64_message_t;

static int g_ipc_ready;
static int g_ipc_reply_to;
static int g_ipc_reply_active;

int main(void);

__attribute__((naked, used)) void _start(void)
{
    __asm__ volatile(
        "andq $-16, %rsp\n"
        "call main\n"
        "movl %eax, %edi\n"
        "movl $5, %eax\n"
        "syscall\n");
}

static long sc6(long nr, long a1, long a2, long a3, long a4, long a5, long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8")  = a5;
    register long r9  __asm__("r9")  = a6;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}

static int slen(const char *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static void puts(const char *s)
{
    sc6(SYS_WRITE, 1, (long)s, slen(s), 0, 0, 0);
}

static void put_dec(uint32_t v)
{
    char b[12];
    int n = 0;
    do { b[n++] = (char)('0' + (v % 10)); v /= 10; } while (v);
    char out[12];
    int k = 0;
    while (n) out[k++] = b[--n];
    sc6(SYS_WRITE, 1, (long)out, k, 0, 0, 0);
}

static int same(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static int starts_with(const char *s, const char *p)
{
    while (*p) {
        if (*s++ != *p++) return 0;
    }
    return 1;
}

static void trim(char *s)
{
    int n = slen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = 0;
    }
}

/* 取文件当前长度。SEEK_END 已返回真实文件尾；缺失或失败返回 -1。 */
static int g_log_error;

static int log_size(const char *path)
{
    int fd = (int)sc6(SYS_OPEN, (long)path, O_RDONLY, 0, 0, 0, 0);
    if (fd < 0) return -1;
    int size = (int)sc6(SYS_LSEEK, fd, 0, SEEK_END, 0, 0, 0);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    return size;
}

/* 一代轮转：residentd.log -> residentd.log.1。先删旧 .1；rename 失败时
 * 退化为删除当前日志，保证后续日志还能继续写，不把 daemon 卡死。 */
static int rotate_log(void)
{
    sc6(SYS_UNLINK, (long)PATH_LOG_OLD, 0, 0, 0, 0, 0);
    if (sc6(SYS_RENAME, (long)PATH_LOG, (long)PATH_LOG_OLD, 0, 0, 0, 0) == 0)
        return 0;
    if (sc6(SYS_UNLINK, (long)PATH_LOG, 0, 0, 0, 0, 0) == 0)
        return 0;
    return -1;
}

/* 追加一行到 /data/residentd.log。日志达到 LOG_MAX 时先轮转再写。
 * 每次 open/seek(END)/write/close，不把 fd 长期挂在 16 槽表里。 */
static int log_line(const char *tag, uint32_t tick, const char *detail)
{
    char line[192];
    int n = 0;
    const char *p = "[residentd] ";
    while (*p && n < (int)sizeof(line) - 1) line[n++] = *p++;
    p = tag;
    while (*p && n < (int)sizeof(line) - 1) line[n++] = *p++;
    p = " tick=";
    while (*p && n < (int)sizeof(line) - 1) line[n++] = *p++;

    char num[12];
    int k = 0;
    do { num[k++] = (char)('0' + (tick % 10)); tick /= 10; } while (tick);
    while (k > 0 && n < (int)sizeof(line) - 1) line[n++] = num[--k];

    if (detail && *detail) {
        line[n++] = ' ';
        p = detail;
        while (*p && n < (int)sizeof(line) - 1) line[n++] = *p++;
    }
    line[n++] = '\n';

    g_log_error = 0;
    int fd = (int)sc6(SYS_OPEN, (long)PATH_LOG, O_WRONLY | O_CREAT, 0, 0, 0, 0);
    if (fd < 0) { g_log_error = 1; return -1; }
    int size = (int)sc6(SYS_LSEEK, fd, 0, SEEK_END, 0, 0, 0);
    if (size < 0) {
        sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
        g_log_error = 2;
        return -1;
    }
    if (size >= LOG_MAX) {
        sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
        if (rotate_log() != 0) { g_log_error = 3; return -1; }
        fd = (int)sc6(SYS_OPEN, (long)PATH_LOG, O_WRONLY | O_CREAT, 0, 0, 0, 0);
        if (fd < 0) { g_log_error = 4; return -1; }
        size = 0;
    }
    if (size > 0) {
        if (sc6(SYS_LSEEK, fd, size, SEEK_SET, 0, 0, 0) != size) {
            sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
            g_log_error = 5;
            return -1;
        }
    }
    /* 单次 write 可能只写进一部分（ext2 块边界/瞬时 IO 失败）；日志行不能
     * 半截留盘。每次尝试都从 append_pos 重写整行：失败时 ext2 不更新 i_size，
     * 上次部分写的块对上层不可见，重写不会产生重复行。最多重试 3 次。 */
    int ok = 0;
    for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        if (sc6(SYS_LSEEK, fd, size, SEEK_SET, 0, 0, 0) != size) break;
        int off = 0;
        while (off < n) {
            long w = sc6(SYS_WRITE, fd, (long)(line + off), n - off, 0, 0, 0);
            if (w <= 0) break;
            off += (int)w;
        }
        if (off == n) ok = 1;
    }
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    if (!ok) { g_log_error = 7; return -1; }
    return 0;
}

static void write_response(const char *s)
{
    char line[128];
    int n = 0;
    while (*s && n < (int)sizeof(line) - 1) line[n++] = *s++;
    line[n++] = '\n';

    /* IPC 请求按 sender_pid 回包；文件请求仍写 resident.out。 */
    if (g_ipc_reply_active && g_ipc_reply_to > 0) {
        sc6(SYS_IPC_SEND, g_ipc_reply_to, 1, (long)line, n, 0, 0);
        return;
    }

    /* 先删除旧响应，避免 ext2 写入不截断时留下上次长行尾巴。 */
    sc6(SYS_UNLINK, (long)PATH_RESP, 0, 0, 0, 0, 0);
    int fd = (int)sc6(SYS_OPEN, (long)PATH_RESP, O_WRONLY | O_CREAT, 0, 0, 0, 0);
    if (fd < 0) return;
    sc6(SYS_WRITE, fd, (long)line, n, 0, 0, 0);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

/* 读 /hepu_events.log，最多扫 4096 字节，返回行数；失败返回 -1。 */
static int count_event_lines(void)
{
    char buf[128];
    int fd = (int)sc6(SYS_OPEN, (long)PATH_EVENTS, O_RDONLY, 0, 0, 0, 0);
    if (fd < 0) return -1;

    int lines = 0;
    int total = 0;
    long n;
    while (total < 4096 && (n = (long)sc6(SYS_READ, fd, (long)buf, sizeof(buf), 0, 0, 0)) > 0) {
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n') lines++;
        }
        total += n;
    }
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    return lines;
}

/* 读取请求并删除请求文件；返回 1 表示拿到非空请求。 */
static int read_request(char *out, int cap)
{
    char buf[REQ_MAX];
    int fd = (int)sc6(SYS_OPEN, (long)PATH_REQ, O_RDONLY, 0, 0, 0, 0);
    if (fd < 0) return 0;

    long n = (long)sc6(SYS_READ, fd, (long)buf, sizeof(buf) - 1, 0, 0, 0);
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    /* 读失败/读空时保留请求文件，下一轮重试。旧实现无条件 unlink，会把
     * ext2 瞬时读失败变成“请求被吞掉”，表现为 shell 一直等不到响应。 */
    if (n <= 0) return 0;
    sc6(SYS_UNLINK, (long)PATH_REQ, 0, 0, 0, 0, 0);

    buf[n] = 0;
    trim(buf);
    if (buf[0] == 0) return 0;

    int i = 0;
    while (buf[i] && i < cap - 1) {
        out[i] = buf[i];
        i++;
    }
    out[i] = 0;
    return 1;
}

static void append_str(char *dst, int *n, int cap, const char *s)
{
    while (*s && *n < cap - 1) dst[(*n)++] = *s++;
}

static void append_int(char *dst, int *n, int cap, int v)
{
    char num[12];
    int k = 0;
    unsigned int u;
    if (v < 0) {
        if (*n < cap - 1) dst[(*n)++] = '-';
        u = (unsigned int)(-v);
    } else {
        u = (unsigned int)v;
    }
    do { num[k++] = (char)('0' + (u % 10)); u /= 10; } while (u);
    while (k > 0 && *n < cap - 1) dst[(*n)++] = num[--k];
}

/* 发布 daemon PID。客户端先读这个文件，再向该 PID 的邮箱发送。
 * 先删后建，避免旧 pid 留下的长数字尾巴；文件很小，失败就下一 tick 重试。 */
static int write_one_pid(const char *path, uint32_t pid)
{
    char buf[16];
    int n = 0;
    append_int(buf, &n, sizeof(buf), (int)pid);
    buf[n++] = '\n';

    sc6(SYS_UNLINK, (long)path, 0, 0, 0, 0, 0);
    int fd = (int)sc6(SYS_OPEN, (long)path, O_WRONLY | O_CREAT, 0, 0, 0, 0);
    if (fd < 0) return -1;
    int off = 0;
    while (off < n) {
        long w = sc6(SYS_WRITE, fd, (long)(buf + off), n - off, 0, 0, 0);
        if (w <= 0) break;
        off += (int)w;
    }
    sc6(SYS_CLOSE, fd, 0, 0, 0, 0, 0);
    return off == n ? 0 : -1;
}

static int write_pid_file(uint32_t pid, int data_ready)
{
    int rc = write_one_pid(PATH_PID, pid);
    if (data_ready) (void)write_one_pid(PATH_PID_DATA, pid);
    return rc;
}

/* create 邮箱 + 发布 PID。重复调用安全：create 对同一 PID 幂等。 */
static int ipc_setup(int data_ready)
{
    if (sc6(SYS_IPC_QUEUE_CREATE, 0, 0, 0, 0, 0, 0) < 0) return 0;
    uint32_t pid = (uint32_t)sc6(SYS_GETPID, 0, 0, 0, 0, 0, 0);
    if (pid == 0) return 0;
    if (write_pid_file(pid, data_ready) != 0) return 0;
    puts("[RESIDENT] ipc mailbox ready pid=");
    put_dec(pid);
    puts("\n");
    return 1;
}

static void handle_request(const char *req, uint32_t tick, int data_ready);

/* 每 tick 最多取 64 条：一轮门禁两个客户端共 40 条 ping，若上限过小，
 * 一次唤醒处理完 8 条后就回去 sleep 1s，而客户端单轮超时窗口更短，
 * 会把（正常的）等待误判成超时。设上限仍可避免刷满队列饿死心跳。
 * SYS_IPC_RECV 是非阻塞的：1=有消息，0=空，-1=错误。 */
static void poll_ipc(uint32_t tick, int data_ready)
{
    static ipc64_message_t msg __attribute__((aligned(64)));
    for (int k = 0; k < 64; k++) {
        long rc = sc6(SYS_IPC_RECV, (long)&msg, 0, 0, 0, 0, 0);
        if (rc <= 0) break;
        if (msg.sender_pid == 0 || msg.length > IPC_DATA_MAX) continue;

        char req[REQ_MAX + 1];
        int n = (int)msg.length;
        if (n > REQ_MAX) n = REQ_MAX;
        for (int i = 0; i < n; i++) req[i] = (char)msg.data[i];
        req[n] = 0;
        trim(req);
        if (req[0] == 0) continue;

        g_ipc_reply_to = (int)msg.sender_pid;
        g_ipc_reply_active = 1;
        handle_request(req, tick, data_ready);
        g_ipc_reply_active = 0;
        g_ipc_reply_to = 0;
    }
}

static void handle_request(const char *req, uint32_t tick, int data_ready)
{
    char resp[96];

    if (same(req, "ping")) {
        char tmp[64];
        int n = 0;
        const char *p = "pong tick=";
        while (*p && n < (int)sizeof(tmp) - 1) tmp[n++] = *p++;
        uint32_t v = tick;
        char num[12];
        int k = 0;
        do { num[k++] = (char)('0' + (v % 10)); v /= 10; } while (v);
        while (k > 0 && n < (int)sizeof(tmp) - 1) tmp[n++] = num[--k];
        tmp[n] = 0;
        write_response(tmp);
        log_line("req", tick, "ping -> pong");
        return;
    }

    if (same(req, "status")) {
        int n = 0;
        const char *p = "status tick=";
        while (*p && n < (int)sizeof(resp) - 1) resp[n++] = *p++;
        uint32_t v = tick;
        char num[12];
        int k = 0;
        do { num[k++] = (char)('0' + (v % 10)); v /= 10; } while (v);
        while (k > 0 && n < (int)sizeof(resp) - 1) resp[n++] = num[--k];
        p = data_ready ? " data=ok" : " data=degraded";
        while (*p && n < (int)sizeof(resp) - 1) resp[n++] = *p++;
        resp[n] = 0;
        write_response(resp);
        log_line("req", tick, "status");
        return;
    }

    if (same(req, "events")) {
        int lines = count_event_lines();
        int n = 0;
        const char *p = "events lines=";
        while (*p && n < (int)sizeof(resp) - 1) resp[n++] = *p++;
        char num[12];
        int v = lines;
        if (v < 0) {
            resp[n++] = '-';
            v = -v;
        }
        int k = 0;
        do { num[k++] = (char)('0' + (v % 10)); v /= 10; } while (v);
        while (k > 0 && n < (int)sizeof(resp) - 1) resp[n++] = num[--k];
        resp[n] = 0;
        write_response(resp);
        log_line("req", tick, "events");
        return;
    }

    /* 轮转诊断：连续写 N 条填充日志，用来在探针里稳定触发 8192 字节阈值。
     * 上限 200 条，避免一次请求把 P3 写爆；轮转后最多保留两代 8KB 文件。 */
    if (starts_with(req, "logfill:")) {
        int count = 0;
        const char *p = req + 8;
        while (*p >= '0' && *p <= '9') {
            count = count * 10 + (*p - '0');
            if (count > 200) { count = 200; break; }
            p++;
        }
        int fails = 0;
        int fail_code = 0;
        for (int i = 0; i < count; i++)
            if (log_line("fill", tick + (uint32_t)i,
                         "rotation-padding-0123456789-abcdefghijklmnopqrstuvwxyz") != 0) {
                fails++;
                if (fail_code == 0) fail_code = g_log_error;
            }
        char tmp[80];
        int n = 0;
        append_str(tmp, &n, sizeof(tmp), "filled ");
        append_int(tmp, &n, sizeof(tmp), count);
        append_str(tmp, &n, sizeof(tmp), " fail=");
        append_int(tmp, &n, sizeof(tmp), fails);
        append_str(tmp, &n, sizeof(tmp), " err=");
        append_int(tmp, &n, sizeof(tmp), fail_code);
        tmp[n] = 0;
        write_response(tmp);
        log_line("req", tick, "logfill");
        return;
    }

    if (same(req, "logstat")) {
        char tmp[96];
        int n = 0;
        append_str(tmp, &n, sizeof(tmp), "log=");
        append_int(tmp, &n, sizeof(tmp), log_size(PATH_LOG));
        append_str(tmp, &n, sizeof(tmp), " old=");
        append_int(tmp, &n, sizeof(tmp), log_size(PATH_LOG_OLD));
        tmp[n] = 0;
        write_response(tmp);
        log_line("req", tick, "logstat");
        return;
    }

    if (starts_with(req, "echo:")) {
        const char *text = req + 5;
        int n = 0;
        while (*text && n < (int)sizeof(resp) - 1) resp[n++] = *text++;
        resp[n] = 0;
        write_response(resp);
        log_line("req", tick, req);
        return;
    }

    write_response("error unknown");
    log_line("req", tick, "unknown");
}

int main(void)
{
    puts("[RESIDENT] start\n");

    uint32_t tick = 0;
    int data_ready = (log_line("start", 0, "path=/data/residentd.log") == 0);
    if (data_ready) puts("[RESIDENT] data link ready\n");
    else puts("[RESIDENT] data unavailable\n");
    /* IPC 汇合点放根文件系统，不要求 /data 已挂载；这使纯 shell 门禁
     * 也能验证邮箱，而日志/文件链路仍按 /data 状态降级。 */
    g_ipc_ready = ipc_setup(data_ready);

    for (;;) {
        sc6(SYS_SLEEP, 1000, 0, 0, 0, 0, 0);
        tick++;

        /* P3-1：内部 tick 仍是 1s 心跳；串口只保留启动前两次（探针判活）
         * 和每 30 tick（约 30s）一次低频心跳，避免常驻日志刷屏。 */
        if (tick == 2 || tick == 4 || (tick % 30) == 0) {
            puts("[RESIDENT] tick ");
            put_dec(tick);
            puts("\n");
        }

        if (!data_ready && (tick % 10) == 0) {
            data_ready = (log_line("start", tick, "data retry") == 0);
            if (data_ready) puts("[RESIDENT] data link ready\n");
        }
        if (!g_ipc_ready && (tick % 10) == 0) g_ipc_ready = ipc_setup(data_ready);

        /* 邮箱会话已建立后，文件链路仍保留；先处理 IPC，低延迟客户端
         * 不必等旧的 /data/resident.in 轮询。 */
        if (g_ipc_ready) poll_ipc(tick, data_ready);

        if (data_ready && (tick % 5) == 0) {
            log_line("heartbeat", tick, "alive");
        }

        char req[REQ_MAX];
        if (data_ready && read_request(req, sizeof(req))) {
            /* 请求明细已写 /data/residentd.log；不再逐条打印到串口，
             * 避免 AP 用户态输出与 BSP shell 的 cat/提示符交叉。 */
            handle_request(req, tick, data_ready);
        }
    }
    return 0;
}
