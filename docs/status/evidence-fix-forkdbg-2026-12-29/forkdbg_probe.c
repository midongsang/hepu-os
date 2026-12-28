#include "../ulib.h"

static int fails = 0;
static void out(const char *s) { int n=0; while(s[n]) n++; if(n) write(STDOUT_FILENO, s, n); }
static void out_dec(long v) {
    char b[24]; int i=0;
    if (v < 0) { write(STDOUT_FILENO, "-", 1); v = -v; }
    if (!v) b[i++] = '0';
    while (v > 0) { b[i++] = (char)('0' + v % 10); v /= 10; }
    while (i > 0) write(STDOUT_FILENO, &b[--i], 1);
}

int main(void)
{
    int p[2] = {-1, -1};
    if ((long)syscall1(SYS_PIPE, (uint64_t)p) != 0) { out("[FORK] FAIL pipe\n"); return 1; }
    int pid = fork();
    if (pid == 0) {
        close(p[0]);
        char ch = 0x5A;
        (void)write(p[1], &ch, 1);
        close(p[1]);
        exit(7);
    }
    close(p[1]);
    if (pid < 0) { out("[FORK] FAIL fork\n"); return 2; }
    char ch = 0;
    int r = read(p[0], &ch, 1);
    close(p[0]);
    int st = -1;
    int wr = waitpid(pid, &st, 0);
    if (r != 1 || ch != (char)0x5A || wr != pid || (st >> 8) != 7) {
        out("[FORK] FAIL sync r="); out_dec(r); out(" ch="); out_dec((unsigned char)ch);
        out(" wr="); out_dec(wr); out(" st="); out_dec(st); out("\n");
        fails++;
    }
    if (fails == 0) {
        out("[FORK] child sync ok\n");
        out("[FORK-PROBE] RESULT: PASS\n");
    } else {
        out("[FORK-PROBE] RESULT: FAIL count="); out_dec(fails); out("\n");
    }
    return fails ? 1 : 0;
}

void _start(void) { exit(main()); }
