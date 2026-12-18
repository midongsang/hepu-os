/* M67 OPEN-06: 两个客户端并发访问 residentd 的 64 位邮箱。
 *
 * 父进程 fork 两个客户端，每个客户端：
 *   1) create 自己的邮箱（owner=自身 PID）；
 *   2) 从 /data/resident.pid 读取 daemon PID；
 *   3) 连续发 20 条 ping，并只从自己的邮箱收 pong；
 *   4) 全部成功才 exit(0)。
 * 父进程 waitpid 两个子进程，验证两个独立 PID 的并发请求/响应不串包。
 */
#include "../ulib.h"

#define IPC_DATA_MAX 256
#define PATH_PID "/resident.pid"
#define PATH_PID_DATA "/data/resident.pid"
#define O_RDONLY 0
#define ROUNDS 20

typedef struct {
    uint32_t sender_pid;
    uint32_t type;
    uint32_t length;
    uint8_t  data[IPC_DATA_MAX];
} ipc64_message_t;

/* 268 字节接收缓冲必须整块落在同一可写页内：若链接器把它排到页尾，
 * copy_to_user 的第二页校验会失败并返回 -1。页对齐后不会再跨页。 */
static ipc64_message_t g_recv_msg __attribute__((aligned(4096)));

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

static int read_resident_pid(void)
{
    for (int retry = 0; retry < 40; retry++) {
        int fd = open(PATH_PID, O_RDONLY);
        if (fd < 0) fd = open(PATH_PID_DATA, O_RDONLY);
        if (fd >= 0) {
            char buf[24];
            int n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n > 0) {
                buf[n] = 0;
                int pid = 0, seen = 0;
                for (int i = 0; i < n; i++) {
                    if (buf[i] >= '0' && buf[i] <= '9') {
                        pid = pid * 10 + (buf[i] - '0');
                        seen = 1;
                    } else if (seen) break;
                }
                if (pid > 0) return pid;
            }
        }
        sleep(10);
    }
    return -1;
}

static int run_client(int id, int target)
{
    if ((int)syscall0(SYS_IPC_QUEUE_CREATE) < 0) {
        out("[IPC] client "); out_dec(id); out(" queue create failed\n");
        return 2;
    }

    for (int r = 0; r < ROUNDS; r++) {
        const char *ping = "ping";
        int s = -1;
        /* 邮箱满/瞬时调度让 resident 还没取走时重试；不是无限重试，
         * 2 秒仍发不出去就按失败退出，避免把真实故障拖成超时。 */
        for (int attempt = 0; attempt < 200; attempt++) {
            s = (int)syscall4(SYS_IPC_SEND, (uint64_t)target, 1,
                              (uint64_t)ping, 4);
            if (s == 0) break;
            sleep(10);
        }
        if (s != 0) {
            out("[IPC] client "); out_dec(id); out(" send failed r=");
            out_dec(r); out(" rc="); out_dec(s); out("\n");
            return 3;
        }

        int got = 0;
        /* 用户态 sleep(10) 是忙等（ulib.h），300 轮约 0.3~0.5s，而
         * residentd 每 1s 才 poll 一次邮箱，等待窗口必须长于其睡眠周期，
         * 否则第 8 条后 residentd 回去 sleep 会被误判超时。发现时刻
         * 有回复会立即 break，所以正常轮次不会多等。 */
        for (int spin = 0; spin < 3000; spin++) {
            ipc64_message_t *msg = &g_recv_msg;
            int rc = (int)syscall1(SYS_IPC_RECV, (uint64_t)msg);
            if (rc == 1) {
                if (msg->sender_pid == (uint32_t)target && msg->type == 1 &&
                    msg->length >= 4 && msg->data[0] == 'p' && msg->data[1] == 'o' &&
                    msg->data[2] == 'n' && msg->data[3] == 'g') {
                    got = 1;
                    break;
                }
                /* 不是本客户端等待的回复：继续取，不把串包当成成功。 */
            }
            sleep(10);
        }
        if (!got) {
            out("[IPC] client "); out_dec(id); out(" timeout r=");
            out_dec(r); out("\n");
            return 4;
        }
    }
    out("[IPC] client "); out_dec(id); out(" ok="); out_dec(ROUNDS); out("\n");
    return 0;
}

int main(void)
{
    int target = read_resident_pid();
    if (target <= 0) {
        out("[IPC] RESULT: FAIL no resident.pid\n");
        return 1;
    }
    out("[IPC] target pid="); out_dec(target); out("\n");

    int c1 = fork();
    if (c1 < 0) { out("[IPC] RESULT: FAIL fork1\n"); return 1; }
    if (c1 == 0) exit(run_client(1, target));

    int c2 = fork();
    if (c2 < 0) { out("[IPC] RESULT: FAIL fork2\n"); return 1; }
    if (c2 == 0) exit(run_client(2, target));

    int s1 = -1, s2 = -1;
    int w1 = waitpid(c1, &s1, 0);
    int w2 = waitpid(c2, &s2, 0);

    out("[IPC] waitpid1="); out_dec(w1); out(" status1="); out_dec(s1);
    out(" waitpid2="); out_dec(w2); out(" status2="); out_dec(s2); out("\n");

    if (w1 == c1 && s1 == 0 && w2 == c2 && s2 == 0) {
        out("[IPC] RESULT: PASS\n");
        return 0;
    }
    out("[IPC] RESULT: FAIL\n");
    return 1;
}

void _start(void) { exit(main()); }
