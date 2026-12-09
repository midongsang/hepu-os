/* P0-5: Unix epoch / monotonic ABI 探针 */
#include "../ulib.h"

static void out(const char *s) { int n = 0; while (s[n]) n++; if (n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v)
{
    char b[24]; int i = 0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}
static int check(const char *name, long got, long want)
{
    out(got == want ? "[TIME] ok   " : "[TIME] FAIL ");
    out(name); out(" = "); out_dec(got);
    out(" (want "); out_dec(want); out(")\n");
    return got == want;
}

struct timeval64 { uint64_t sec; uint64_t usec; };

int main(void)
{
    int ok = 1;
    struct timeval64 tv = {0, 0};
    uint64_t real[2] = {0, 0}, mono0[2] = {0, 0}, mono1[2] = {0, 0};

    long t = (long)syscall0(SYS_TIME);
    ok &= check("time epoch >= 2020", t >= 1577836800L ? 1 : 0, 1);
    ok &= check("time epoch < 2100", t < 4102444800L ? 1 : 0, 1);

    ok &= check("gettimeofday rc", (long)syscall1(SYS_GETTIMEOFDAY, (uint64_t)&tv), 0);
    uint64_t tt = (uint64_t)t;
    long d = tv.sec > tt ? (long)(tv.sec - tt) : (long)(tt - tv.sec);
    ok &= check("gettimeofday within 2s", d <= 2 ? 1 : 0, 1);

    ok &= check("clock_gettime REALTIME rc", (long)syscall2(SYS_LNX64_CLOCK_GETTIME, 0, (uint64_t)real), 0);
    long dr = real[0] > (uint64_t)t ? (long)(real[0] - (uint64_t)t) : (long)((uint64_t)t - real[0]);
    ok &= check("realtime within 2s", dr <= 2 ? 1 : 0, 1);

    ok &= check("clock_gettime MONOTONIC rc", (long)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)mono0), 0);
    uint64_t req[2] = {1, 0};  /* 1s */
    ok &= check("clock_nanosleep 1s", (long)syscall4(SYS_LNX64_CLOCK_NANOSLEEP, 1, 0, (uint64_t)req, 0), 0);
    ok &= check("clock_gettime MONOTONIC2 rc", (long)syscall2(SYS_LNX64_CLOCK_GETTIME, 1, (uint64_t)mono1), 0);
    long elapsed = (long)((mono1[0] - mono0[0]) * 1000 + (mono1[1] - mono0[1]) / 1000000);
    ok &= check("monotonic elapsed >= 900ms", elapsed >= 900 ? 1 : 0, 1);
    ok &= check("monotonic advances", (mono1[0] > mono0[0] || mono1[1] > mono0[1]) ? 1 : 0, 1);

    out(ok ? "[TIME] RESULT: PASS\n" : "[TIME] RESULT: FAIL\n");
    return ok ? 0 : 1;
}

void _start(void) { exit(main()); }
