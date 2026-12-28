#include "../ulib.h"
#include "event_log.h"

#define SYS_MMAP_ 37
#define MAP_PHYS_ 0x1000ULL

typedef struct {
    uint64_t ts;
    int32_t domain_id;
    int32_t handle_idx;
    uint32_t required_rights;
    uint8_t reason;
} cap_rec_local_t;

static void out(const char *s) { int n=0; while(s[n]) n++; if(n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i=0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

static long ev_pull(uint32_t after, event_log_entry_t *buf, uint32_t max, uint32_t *last)
{
    return (long)syscall6(SYS_EVENT_LOG_PULL, 0, after, (uint64_t)buf,
                          max, (uint64_t)last, 0);
}

static event_log_entry_t g_base[64];
static uint32_t g_base_n;

static int event_worker_a(void)
{
    static event_log_entry_t buf[64];
    for (int it = 0; it < 5000; it++) {
        uint32_t last = 0;
        long n = ev_pull(0, buf, 64, &last);
        if (n < 2 || n > 64) return 11;
        uint32_t m = (uint32_t)n < g_base_n ? (uint32_t)n : g_base_n;
        for (uint32_t i = 0; i < m; i++) {
            if (buf[i].seq != g_base[i].seq) return 12;
            if (i && buf[i].seq <= buf[i-1].seq) return 13;
        }
        if (last != buf[(uint32_t)n - 1].seq) return 14;
    }
    return 0;
}

static int event_worker_b(uint32_t after_seq, uint32_t expect_first)
{
    static event_log_entry_t buf[64];
    for (int it = 0; it < 5000; it++) {
        uint32_t last = 0;
        long n = ev_pull(after_seq, buf, 64, &last);
        if (n < 1 || n > 64) return 21;
        if (buf[0].seq != expect_first) return 22;
        for (uint32_t i = 0; i < (uint32_t)n; i++) {
            if (buf[i].seq <= after_seq) return 23;
            if (i && buf[i].seq <= buf[i-1].seq) return 24;
        }
        if (last != buf[(uint32_t)n - 1].seq) return 25;
    }
    return 0;
}

static int cap_worker(int child, int iters)
{
    static cap_rec_local_t buf[64];
    for (int it = 0; it < iters; it++) {
        (void)syscall6(SYS_MMAP_, 0, 4096, 3, MAP_PHYS_, (uint64_t)-1, 0);
        long n = (long)syscall6(SYS_CAP_AUDIT, (uint64_t)buf, 64, 0, 0, 0, 0);
        if (n != 64) return 30 + child;
        for (int i = 0; i < 64; i++) {
            if (buf[i].ts != 0 || buf[i].reason != 5 ||
                buf[i].required_rights != 3 || buf[i].handle_idx != -1)
                return 40 + child;
        }
    }
    return 0;
}

static int barrier_pipe[2];

static int start_child_and_go(int (*fn)(void))
{
    int p[2];
    if ((long)syscall1(SYS_PIPE, (uint64_t)p) != 0) return -1;
    barrier_pipe[0] = p[0]; barrier_pipe[1] = p[1];
    int pid = fork();
    if (pid == 0) {
        char ch = 0;
        read(p[0], &ch, 1);
        close(p[0]); close(p[1]);
        exit(fn());
    }
    if (pid < 0) { close(p[0]); close(p[1]); return -1; }
    close(p[0]);
    return pid;
}

static void go(void)
{
    char b[2] = {'g', 'o'};
    (void)write(barrier_pipe[1], b, 2);
    close(barrier_pipe[1]);
}

static int child_event_entry(void) { return event_worker_a(); }
static int child_cap_entry(void) { return cap_worker(0, 2000); }

static int run_event_pair(uint32_t after_seq, uint32_t expect_first)
{
    int pid = start_child_and_go(child_event_entry);
    if (pid < 0) return 90;
    go();
    int prc = event_worker_b(after_seq, expect_first);
    int st = -1;
    waitpid(pid, &st, 0);
    out("[STATIC] event parent="); out_dec(prc);
    out(" child="); out_dec(st); out("\n");
    return (prc == 0 && st == 0) ? 0 : 91;
}

static int run_cap_pair(void)
{
    int pid = start_child_and_go(child_cap_entry);
    if (pid < 0) return 92;
    go();
    int prc = cap_worker(1, 2000);
    int st = -1;
    waitpid(pid, &st, 0);
    out("[STATIC] cap_audit parent="); out_dec(prc);
    out(" child="); out_dec(st); out("\n");
    return (prc == 0 && st == 0) ? 0 : 93;
}

int main(void)
{
    static event_log_entry_t base[64];
    uint32_t last = 0;
    long bn = ev_pull(0, base, 64, &last);
    out("[STATIC] event baseline n="); out_dec(bn); out("\n");
    if (bn < 2) { out("[STATIC] FAIL baseline too small\n"); return 1; }
    for (int i = 0; i < bn; i++) g_base[i] = base[i];
    g_base_n = (uint32_t)bn;

    if (run_event_pair(base[0].seq, base[1].seq) != 0) {
        out("[STATIC] FAIL event concurrent\n");
        return 2;
    }

    for (int i = 0; i < 300; i++)
        (void)syscall6(SYS_MMAP_, 0, 4096, 3, MAP_PHYS_, (uint64_t)-1, 0);
    if (run_cap_pair() != 0) {
        out("[STATIC] FAIL cap_audit concurrent\n");
        return 3;
    }

    out("[STATIC] RESULT: PASS\n");
    return 0;
}

void _start(void) { exit(main()); }
