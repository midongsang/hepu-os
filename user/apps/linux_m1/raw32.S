/* M1-06 最小 i386 探针：不依赖 glibc / ld.so，只验证三件事：
 *   1) ELF32 能被加载进 0x50000000 兼容区；
 *   2) iretq 能进入 32 位 compat 态（CS=0x2B、SS=0x33）；
 *   3) int 0x80 能回到 64 位内核并正确 iret 回 32 位。
 * 走 i386 Linux ABI：write=4 (ebx=fd, ecx=buf, edx=len)，exit=1。 */
.section .text
.global _start
_start:
    call 1f
1:
    popl %ebx
    addl $(msg - 1b), %ebx
    movl %ebx, %ecx
    movl $1, %ebx
    movl $msglen, %edx
    movl $4, %eax
    int $0x80

    movl $1, %eax
    movl $7, %ebx
    int $0x80
2:
    jmp 2b

.section .rodata
msg:
    .ascii "[RAW32] hello from i386 ring3 via int 0x80\n"
    .set msglen, . - msg
