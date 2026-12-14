/* i386 raw syscall 垫片：只用 int 0x80，不依赖 glibc。 */
.text
.globl c_open
c_open:
    push %ebp
    mov 8(%esp), %ebx
    xor %ecx, %ecx
    xor %edx, %edx
    mov $5, %eax
    int $0x80
    pop %ebp
    ret

.globl c_ioctl
c_ioctl:
    push %ebp
    mov 8(%esp), %ebx
    mov 12(%esp), %ecx
    mov 16(%esp), %edx
    mov $54, %eax
    int $0x80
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
    mov 8(%esp), %ebx
    mov 12(%esp), %ecx
    mov 16(%esp), %edx
    mov $4, %eax
    int $0x80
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
