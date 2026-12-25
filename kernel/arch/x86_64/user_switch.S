/* ============================================================================
 * 赫普OS 64位 - 用户态切换汇编
 * ========================================================================== */

.section .text

/*
 * void user_enter(uint64_t rip, uint64_t rsp, uint64_t rflags)
 * 切换到用户态
 */
.global user_enter
user_enter:
    /* 参数：rdi=rip, rsi=rsp, rdx=rflags */
    /* V0.13.43: GDT 布局统一为 Linux 标准:
     *   GDT 条目3 (0x18) = 用户数据段, 条目4 (0x20) = 用户代码段
     *   IRETQ: SS=0x1B(数据), CS=0x23(代码) */

    pushq $0x1B        /* SS  = 0x18|RPL3 用户数据段 */
    pushq %rsi         /* 用户栈指针 */
    pushq %rdx         /* RFLAGS */
    pushq $0x23        /* CS  = 0x20|RPL3 用户代码段 */
    pushq %rdi         /* 用户指令指针 */

    /* V0.33: 遵守 Linux 进程入口 ABI（ELF_PLAT_INIT）。
     *
     * iretq 只恢复 RIP/CS/RFLAGS/RSP/SS，其余通用寄存器会带着**内核残留值**
     * 进入用户态。Linux 规定进程入口时这些寄存器必须为 0，glibc 静态程序
     * 尤其依赖这条约定：
     *   _start:  mov %rdx, %r9      ← rdx 被当作 rtld_fini 传给 __libc_start_main
     *   __libc_start_main: __cxa_atexit(rtld_fini, ...)  ← 把它注册成退出析构函数
     * 残留的 rdx（非 0）于是被注册进 __exit_funcs，进程退出时被当成函数指针
     * 调用，跳到野地址取指失败。
     *
     * 实测证据（V0.33 定位 glibc static-PIE 退出崩溃 rip=0x202）：
     *   - 崩溃 rip 0x202 == 内核 rflags 字面量 0x202，退出链解码后正好 0x202；
     *   - 同一批测试里另一个进程退出时跳到 0x6C2FCFD45B，同样是内核残留值。
     * 两者都是同一个根因：入口 GPR 未按 ABI 清零。
     *
     * 注：pushq 已经把 rip/rsp/rflags 存进中断帧，清零不会影响它们。 */
    xorq %rax, %rax
    xorq %rbx, %rbx
    xorq %rcx, %rcx
    xorq %rdx, %rdx
    xorq %rsi, %rsi
    xorq %rdi, %rdi
    xorq %rbp, %rbp
    xorq %r8,  %r8
    xorq %r9,  %r9
    xorq %r10, %r10
    xorq %r11, %r11
    xorq %r12, %r12
    xorq %r13, %r13
    xorq %r14, %r14
    xorq %r15, %r15
    iretq              /* 中断返回，切换到用户态 */

/*
 * void user_enter32(uint32_t rip, uint32_t rsp, uint32_t rflags)
 * M1-06: 首次进入 i386 兼容态。iretq 返回 compat 目标时用 32 位
 * CS=0x2B / SS=0x33（GDT 新增的 0x28/0x30），RIP/RSP 只取低 32 位。
 * 入参仍按 64 位寄存器传递（rdi/rsi/rdx），只是为了复用同一调用点。
 */
.global user_enter32
user_enter32:
    pushq $0x33        /* SS  = 0x30|RPL3 32 位用户数据段 */
    pushq %rsi         /* 用户栈指针（低 32 位有效） */
    pushq %rdx         /* RFLAGS */
    pushq $0x2B        /* CS  = 0x28|RPL3 32 位用户代码段 */
    pushq %rdi         /* 用户指令指针（低 32 位有效） */

    xorq %rax, %rax
    xorq %rbx, %rbx
    xorq %rcx, %rcx
    xorq %rdx, %rdx
    xorq %rsi, %rsi
    xorq %rdi, %rdi
    xorq %rbp, %rbp
    xorq %r8,  %r8
    xorq %r9,  %r9
    xorq %r10, %r10
    xorq %r11, %r11
    xorq %r12, %r12
    xorq %r13, %r13
    xorq %r14, %r14
    xorq %r15, %r15
    iretq

/*
 * M1-06: i386 int 0x80 入口。
 *
 * 从 compat 态进中断时 CPU 在 TSS.RSP0 栈上压的是 **20 字节** 32 位帧：
 *   [rsp+0]=EIP [4]=CS [8]=EFLAGS [12]=ESP [16]=SS
 * 而 iretq 在 64 位模式下要消费 **5 个 8 字节槽**（40 字节）。所以这里必须
 * 把 20 字节帧扩成 40 字节，并且让 iretq 结束时内核栈指针回到原帧之后，
 * 不能每次系统调用漏 20 字节。
 *
 * 布局（S = 压完 7 个通用寄存器后的 rsp）：
 *   S+0  rbp   S+8  rdi   S+16 rsi   S+24 rdx
 *   S+32 rcx   S+40 rbx   S+48 rax(nr)
 *   S+56..95 原始 compat 中断帧（长模式下仍是 5 个 8 字节槽）
 * iretq 消费完 40 字节后 rsp = S+96 = 原始帧之后，栈平衡。
 */
.global int80_entry
int80_entry:
    swapgs
    /* M5-00: 32 位 int80 必须使用当前进程自己的内核栈。
     * 此前直接从 TSS.RSP0 的 BSP 公共 kernel_stack 运行，调度器在
     * xash 的 int80 里保存的帧会被 idle / 其他 int80 入口从栈顶覆盖，
     * 实测表现为 process64_schedule 的 canary 被踩成返回地址并触发
     * STACK SMASHING DETECTED。CPU 已在旧栈压好 5 槽硬件帧，这里把
     * 40 字节原样搬到 %gs:0x00 指向的进程内核栈顶再继续。
     * r10/r11 不是 i386 ABI 寄存器，后续也不会恢复给用户，可作暂存。 */
    movq %rsp, %r10
    movq %gs:0x00, %rsp
    testq %rsp, %rsp
    jz 1f
    subq $40, %rsp
    movq 0(%r10), %r11
    movq %r11, 0(%rsp)
    movq 8(%r10), %r11
    movq %r11, 8(%rsp)
    movq 16(%r10), %r11
    movq %r11, 16(%rsp)
    movq 24(%r10), %r11
    movq %r11, 24(%rsp)
    movq 32(%r10), %r11
    movq %r11, 32(%rsp)
    jmp 2f
1:
    movq %r10, %rsp
2:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp

    movq %rsp, %rdi
    call int80_dispatch_c
    movl %eax, %r10d              /* 保存返回值；r10 不在 i386 ABI 可见寄存器里 */

    /* 先恢复会被 iret 帧覆盖的通用寄存器 */
    movq 0(%rsp),  %rbp
    movq 8(%rsp),  %rdi
    movq 16(%rsp), %rsi
    movq 24(%rsp), %rdx
    movq 32(%rsp), %rcx
    movq 40(%rsp), %rbx

    /* 关键：长模式下即使从 compat 态进中断，CPU 压的也是 5 个 **8 字节**
     * 槽（RIP/CS/RFLAGS/RSP/SS），不是 20 字节的 32 位帧。原先按 20 字节
     * 读，CS 会读到 RIP 的高 32 位 0，iretq 直接 #GP。这里不再搬帧，恢复
     * 通用寄存器后跳过 7 个寄存器槽即可，iretq 原样消费 CPU 的 40 字节帧。 */
    movl %r10d, %eax
    addq $56, %rsp                /* 跳过 7 个保存的通用寄存器 */
    swapgs
    iretq

/*
 * void context_switch(uint64_t *old_rsp, uint64_t new_rsp)
 * 保存当前上下文并切换到新上下文
 */
.global context_switch
context_switch:
    /* 保存当前寄存器 */
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    /* 保存当前栈指针 */
    movq %rsp, (%rdi)

    /* 切换到新栈 */
    movq %rsi, %rsp

    /* 恢复新上下文寄存器 */
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

/*
 * int user_process_switch(int pid)
 * OPEN-06: 固定栈帧 wrapper。C 侧 user_process_switch_impl 的寄存器保存
 * 数量随编译器变化，trampoline 不能按固定 push 数弹栈。这里用 3 个
 * callee-saved + 0x30 局部区的固定布局，把 saved_rsp 作为第二参数传给
 * impl；user_return_trampoline 的 epilogue 与这段严格对应。
 */
.global user_process_switch
user_process_switch:
    pushq %r12
    pushq %rbp
    pushq %rbx
    subq $0x30, %rsp
    movq %rsp, %rsi
    call user_process_switch_impl
    addq $0x30, %rsp
    popq %r12
    popq %rbp
    popq %rbx
    ret

/*
 * 系统调用入口（syscall指令调用）
 * 系统调用号在rax，参数在rdi, rsi, rdx, r10, r8, r9
 */
.global syscall_entry
syscall_entry:
    /* 保存用户态寄存器 */
    pushq %rcx         /* 返回地址 */
    pushq %r11         /* 保存RFLAGS */
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %r10
    pushq %r8
    pushq %r9

    /* 调用C语言系统调用处理函数 */
    movq %rax, %rdi
    movq %rsi, %rdx    /* 调整参数顺序 */
    /* 这里应该调用 syscall64_dispatch(number, arg1, arg2, ...) */
    /* 简化：直接返回 */

    /* 恢复寄存器 */
    popq %r9
    popq %r8
    popq %r10
    popq %rdx
    popq %rsi
    popq %rdi
    popq %r11
    popq %rcx

    /* 返回用户态 */
    sysretq

/* ============================================================================
 * V0.13.46: 未响应进程强制退出 trampoline
 * iretq 跳到此处（内核态CS=0x08, rsp=中断处理栈）：
 *  1) 调用 C 清理（释放进程、恢复全局状态）
 *  2) 直接进入桌面主循环（等价于 kernel_main 完成初始化后的主循环）
 * 避免依赖 g_user_saved_rsp（10秒后内核栈内容已失效）
 * ========================================================================== */
.global user_force_exit_trampoline
user_force_exit_trampoline:
    /* 对齐栈后调用C清理函数 */
    andq $-16, %rsp
    call user_process_force_exit_cleanup
    /* 清理完成后直接进入桌面主循环 */
    call desktop64_run
    /* K2: 最终桌面失败/退出 -> 文本控制台 + 文本 shell，不再落 hpdesk */
    call desktop64_text_fallback_begin
    call shell64_run
.hang:
    hlt
    jmp .hang

/* ============================================================================
 * V0.13.68: 用户进程正常退出（sys_exit）的返回 trampoline
 * 由 user_exit_to_kernel 跳入（此时 CR3 已恢复为内核页表）。
 * 作用：
 *   1) 恢复 user_process_switch 保存的栈（g_user_saved_rsp）
 *   2) 调用 C 清理 user_return_cleanup（在恢复的栈帧上，返回值=switch 返回值）
 *   3) 执行 user_process_switch 的 epilogue 并返回其调用者
 * 注意：epilogue 必须与 user_process_switch 的 prologue 对应：
 *   prologue: push r12; push rbp; push rbx; sub $0x30, rsp
 *   故此处:  add $0x30; pop rbx; pop rbp; pop r12; ret
 * ========================================================================== */
.global user_return_trampoline
user_return_trampoline:
    /* OPEN-06: 返回 rsp 已按 CPU 拆分。先在不依赖返回栈的当前内核栈上
     * 调用 C helper 取本核槽位，再切到保存的 exec 栈。 */
    andq $-16, %rsp
    call user_process_current_saved_rsp
    movq %rax, %rsp                    /* 恢复本核 switch 栈 */
    call user_return_cleanup           /* 清理（自带栈对齐，返回值在 eax） */
    addq $0x30, %rsp                   /* epilogue：跳过局部区 */
    popq %rbx
    popq %rbp
    popq %r12
    ret                                /* 返回到 user_process_switch 的调用者 */
