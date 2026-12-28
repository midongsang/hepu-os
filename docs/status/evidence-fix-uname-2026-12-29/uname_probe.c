#include "../ulib.h"

static void out(const char *s) { int n=0; while(s[n]) n++; if(n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i=0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

static int str_eq(const char *a, const char *b)
{
    int i = 0;
    while (a[i] && b[i] && a[i] == b[i]) i++;
    return a[i] == 0 && b[i] == 0;
}

static int field_padding_ok(const char *f)
{
    int i = 0;
    while (i < 65 && f[i]) i++;
    if (i >= 65) return 0;
    while (i < 65) { if (f[i] != 0) return 0; i++; }
    return 1;
}

int main(void)
{
    char uts[390];
    long rc;
    int fails = 0;

    for (int i = 0; i < 390; i++) uts[i] = (char)0x5A;
    rc = (long)syscall1(SYS_LNX64_NEWUNAME, (uint64_t)uts);
    if (rc != 0) { out("[UNAME-PROBE] FAIL valid rc="); out_dec(rc); out("\n"); fails++; }
    const char *expect[6] = {"Linux", "localhost", "6.0.0", "1", "x86_64", "*"};
    for (int i = 0; i < 6; i++) {
        if (!str_eq(uts + i * 65, expect[i]) || !field_padding_ok(uts + i * 65)) {
            out("[UNAME-PROBE] FAIL field "); out_dec(i); out("\n"); fails++;
        }
    }

    rc = (long)syscall1(SYS_LNX64_NEWUNAME, 0x1000ULL);
    if (rc != -14) { out("[UNAME-PROBE] FAIL bad-low rc="); out_dec(rc); out("\n"); fails++; }

    rc = (long)syscall1(SYS_LNX64_NEWUNAME, 0x7FFFFFF0ULL);
    if (rc != -14) { out("[UNAME-PROBE] FAIL cross-end rc="); out_dec(rc); out("\n"); fails++; }

    rc = (long)syscall1(SYS_LNX64_NEWUNAME, 0x7F000000ULL);
    if (rc != -14) { out("[UNAME-PROBE] FAIL unmapped rc="); out_dec(rc); out("\n"); fails++; }

    if (fails == 0) out("[UNAME-PROBE] RESULT: PASS\n");
    else { out("[UNAME-PROBE] RESULT: FAIL count="); out_dec(fails); out("\n"); }
    return fails ? 1 : 0;
}

void _start(void) { exit(main()); }
