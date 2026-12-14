/* P0-4: wait4 语义探针（UP）
 * 对 fork 子进程调用 wait4，必须返回子 PID 并回填退出码；
 * rusage 作为可选输出，当前只给零值，不能伪造统计。
 */
#include "../ulib.h"

static int checks;
static int failures;

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static void check(const char *name, long got, long want) {
    checks++;
    if (got == want) {
        out("[WAIT4] ok   "); out(name); out(" = "); out_dec(got); out("\n");
    } else {
        failures++;
        out("[WAIT4] FAIL "); out(name); out(" got="); out_dec(got);
        out(" want="); out_dec(want); out("\n");
    }
}

int main(void) {
    out("[WAIT4] start\n");
    int child = fork();
    if (child == 0) exit(7);
    if (child < 0) {
        check("fork", child, 1);
        out("[WAIT4] RESULT: FAIL\n");
        return 1;
    }
    int status = 0;
    char rusage[144];
    for (int i = 0; i < 144; i++) rusage[i] = (char)0x5a;
    int ret = (int)syscall4(SYS_WAIT4, (uint64_t)child, (uint64_t)&status,
                            (uint64_t)0, (uint64_t)rusage);
    check("wait4 pid", ret, child);
    check("wait4 status", status, 7 << 8);  /* Linux wait(2): 退出码在高 8 位 */
    int rusage_zero = 1;
    for (int i = 0; i < 144; i++) if (rusage[i] != 0) rusage_zero = 0;
    check("wait4 rusage zero", rusage_zero, 1);
    out("[WAIT4] RESULT: ");
    if (failures == 0) { out("PASS\n"); return 0; }
    out("FAIL\n");
    return 1;
}

void _start(void) { exit(main()); }
