/* 常驻用户态调度 spike 探针
 *
 * 目的：验证「AP 专属内核线程里 hepu_exec 一个永不退出的用户 ELF」是否能
 * 与 BSP 上的桌面主循环共存。程序只做两件事：打印启动标记、每秒打印一次
 * tick。没有退出路径，QEMU 结束时由外部终止。
 */

#include <stdint.h>

#define SYS_WRITE 10
#define SYS_SLEEP 15
#define SYS_EXIT  5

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

int main(void)
{
    puts("[RESIDENT] start\n");
    uint32_t tick = 0;
    for (;;) {
        sc6(SYS_SLEEP, 1000, 0, 0, 0, 0, 0);
        tick++;
        if ((tick % 2) == 0) {
            puts("[RESIDENT] tick ");
            put_dec(tick);
            puts("\n");
        }
    }
    return 0;
}
