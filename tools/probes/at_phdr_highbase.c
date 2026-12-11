/* ============================================================================
 * at_phdr_highbase —— AT_PHDR 高基址探针（无 libc，直接读初始栈）
 *
 * 目的：验证内核给的 AT_PHDR 是否真的指向程序头表。
 * 不依赖 glibc，避免启动阶段先崩、看不到探针结论。
 *
 * 构建：
 *   gcc -static-pie -nostdlib -fno-stack-protector -Wl,-e,_start \
 *       -o at_phdr_highbase.elf at_phdr_highbase.c
 *   高基址版本再加 -Wl,-Ttext=0x10000000。
 *
 * 输出：
 *   PROBE AT_PHDR=...
 *   PROBE AT_ENTRY=...
 *   PROBE AT_PHENT=...
 *   PROBE AT_PHNUM=...
 *   PROBE PTYPE=...          ← AT_PHDR 处的第一个程序头 p_type
 *   PROBE RESULT=OK|BAD      ← p_type==PT_LOAD(1) 且 phent==56 且 phnum>0
 * ========================================================================== */
typedef unsigned long u64;

static long sys_write(long fd, const void *buf, u64 n)
{
    long r;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(1), "D"(fd), "S"(buf), "d"(n)
                     : "rcx", "r11", "memory");
    return r;
}

static void puthex(u64 v)
{
    char b[19];
    b[0] = '0';
    b[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int shift = (15 - i) * 4;
        int d = (v >> shift) & 0xf;
        b[2 + i] = d < 10 ? '0' + d : 'a' + d - 10;
    }
    b[18] = '\n';
    sys_write(1, b, 19);
}

static void out(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys_write(1, s, n);
}

void probe_main(u64 *sp)
{
    u64 argc = *sp++;
    sp += argc + 1;              /* argv[] + NULL */
    while (*sp) sp++;            /* envp[] */
    sp++;                        /* envp NULL */

    u64 phdr = 0, phent = 0, phnum = 0, entry = 0;
    while (sp[0]) {
        u64 type = sp[0], val = sp[1];
        if (type == 3) phdr = val;       /* AT_PHDR */
        else if (type == 4) phent = val;  /* AT_PHENT */
        else if (type == 5) phnum = val;  /* AT_PHNUM */
        else if (type == 9) entry = val;  /* AT_ENTRY */
        sp += 2;
    }

    out("PROBE AT_PHDR=");  puthex(phdr);
    out("PROBE AT_ENTRY="); puthex(entry);
    out("PROBE AT_PHENT="); puthex(phent);
    out("PROBE AT_PHNUM="); puthex(phnum);

    unsigned int ptype = phdr ? *(volatile unsigned int *)phdr : 0;
    out("PROBE PTYPE="); puthex(ptype);
    int ok = phdr != 0 && ptype == 1 && phent == 56 && phnum > 0;
    out(ok ? "PROBE RESULT=OK\n" : "PROBE RESULT=BAD\n");

    __asm__ volatile("syscall" :: "a"(60), "D"(0));
    for (;;) {}
}

/* 必须在序言之前抓初始 rsp；C 函数序言会先把 rsp 减掉一片。 */
__asm__(".global _start\n"
        "_start:\n"
        "mov %rsp, %rdi\n"
        "and $-16, %rsp\n"
        "call probe_main\n");
