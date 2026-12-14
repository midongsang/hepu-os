/* i386 raw syscall 垫片：只用 int 0x80，不依赖 glibc。
 * 必须保存 ebx/esi/edi/ebp —— 它们是 i386 C ABI 的 callee-saved 寄存器，
 * 早期版本只 push ebp，调用 c_write 后调用方的 ebx 被改成 fd=1，
 * 于是 open 的返回值在 put() 之后变成了 1。 */
.text
.globl c_open
c_open:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    mov $5, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

.globl c_ioctl
c_ioctl:
    push %ebp
    push %ebx
    push %esi
    push %edi
    mov 20(%esp), %ebx
    mov 24(%esp), %ecx
    mov 28(%esp), %edx
    mov $54, %eax
    int $0x80
    pop %edi
    pop %esi
    pop %ebx
    pop %ebp
    ret

.globl c_mmap2
c_mmap2:
    push %ebp
    push %ebx
    push %esi
    push %edi
    mov 20(%esp), %ebx   /* addr */
    mov 24(%esp), %ecx   /* len */
    mov 28(%esp), %edx   /* prot */
    mov 32(%esp), %esi   /* flags */
    mov 36(%esp), %edi   /* fd */
    mov 40(%esp), %ebp   /* pgoff */
    mov $192, %eax
    int $0x80
    pop %edi
    pop %esi
    pop %ebx
    pop %ebp
    ret

.globl c_write
c_write:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov 20(%esp), %edx
    mov $4, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

.globl c_exit
c_exit:
    push %ebp
    mov 8(%esp), %ebx
    mov $1, %eax
    int $0x80
    hlt

.globl __stack_chk_fail_local
__stack_chk_fail_local:
    ret

.globl c_read
c_read:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov 20(%esp), %edx
    mov $3, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

.globl c_close
c_close:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov $6, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

.globl c_fcntl
c_fcntl:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov 20(%esp), %edx
    mov $55, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

.globl c_select
c_select:
    push %ebp
    push %ebx
    sub $20, %esp
    /* 栈：ret(0), nfds(4) ... 经过 push ebp/push ebx/sub 20 之后各加 28，
     * 参数实际在 32/36/40/44/48。早先按 28 起算把 nfds 当成了返回地址。 */
    mov 32(%esp), %eax
    mov %eax, 0(%esp)
    mov 36(%esp), %eax
    mov %eax, 4(%esp)
    mov 40(%esp), %eax
    mov %eax, 8(%esp)
    mov 44(%esp), %eax
    mov %eax, 12(%esp)
    mov 48(%esp), %eax
    mov %eax, 16(%esp)
    mov %esp, %ebx
    mov $82, %eax
    int $0x80
    add $20, %esp
    pop %ebx
    pop %ebp
    ret

.globl c_nanosleep
c_nanosleep:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov $162, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret

/* clock_gettime(clk, timespec*) —— i386 syscall 265，配合内核 CLOCK_MONOTONIC
 * (PIT uptime) 给 SDL_GetTicks 提供真时间。 */
.globl c_clock_gettime
c_clock_gettime:
    push %ebp
    push %ebx
    mov 12(%esp), %ebx
    mov 16(%esp), %ecx
    mov $265, %eax
    int $0x80
    pop %ebx
    pop %ebp
    ret
