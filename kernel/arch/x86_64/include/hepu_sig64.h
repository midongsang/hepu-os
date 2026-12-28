/* ============================================================================
 * HepuOS 64-bit signal frame ABI
 *
 * 信号 handler 通过 sysret 进入，用户栈顶部先放 pretcode（restorer 地址）。
 * handler 返回时 ret 弹出 pretcode，RSP 指向 pretcode 之后；restorer 执行
 * rt_sigreturn，内核从 RSP-8 读回本结构并恢复全部通用寄存器、RIP、RSP、RFLAGS。
 *
 * 仅 64 位原生 ABI 使用；32 位信号路径不共享此布局。
 * ========================================================================== */
#ifndef HEPU_SIG64_H
#define HEPU_SIG64_H

/* Linux rt_sigaction sa_flags 子集（OPEN-SIG-FLAGS-01）。
 * 当前内核支持 SA_RESTORER/SA_RESTART/SA_NODEFER 的保存与回读；
 * SA_SIGINFO/SA_ONSTACK/SA_RESETHAND 等尚未实现的标志在 sigaction 入口
 * 明确返回 EINVAL，不静默丢弃。 */
#define HEPU_SA_SIGINFO  0x00000004ULL
#define HEPU_SA_RESTORER 0x04000000ULL
#define HEPU_SA_RESTART  0x10000000ULL
#define HEPU_SA_NODEFER  0x40000000ULL
#define HEPU_SA_SUPPORTED (HEPU_SA_RESTORER | HEPU_SA_RESTART | HEPU_SA_NODEFER)

#include <stdint.h>

typedef struct {
    uint64_t pretcode;   /* handler 的返回地址（restorer） */
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;        /* 用户 RFLAGS */
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;        /* 用户 RIP */
    uint64_t rbx;
    uint64_t rax;        /* 被中断系统调用的返回值 */
    uint64_t rip;
    uint64_t rsp;
    uint64_t rflags;
    uint64_t sigmask[16];/* 预留；当前没有进程级屏蔽字 */
} hepu_sigframe64_t;

#endif /* HEPU_SIG64_H */
