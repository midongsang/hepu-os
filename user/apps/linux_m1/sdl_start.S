/* raw SDL 探针的入口：main 返回后按 i386 exit 号退出。 */
.globl _start
_start:
    call main
    movl %eax, %ebx
    movl $1, %eax
    int $0x80
