/* raw SDL 探针的入口。
 *
 * 内核按 Linux i386 ABI 在栈顶放好 [argc][argv...][NULL][envp...]，这里必须
 * 把它取出来传给 main —— 早期版本直接 `call main`，main 的 argc/argv 从栈上
 * 垃圾里读，argv[1] 于是变成野指针（实测 0x5F316D2F，即 "/m1_" 的小端），
 * 任何读 argv 的现成程序（如 SDL 的 testtimer）一进来就 page fault。
 * 探针自己写 main(void) 不读参数，所以这个缺陷一直没暴露。 */
.globl _start
_start:
    movl (%esp), %eax        /* argc */
    leal 4(%esp), %ecx       /* argv */
    pushl %ecx
    pushl %eax
    call main
    addl $8, %esp
    movl %eax, %ebx
    movl $1, %eax
    int $0x80
