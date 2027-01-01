---
title: 赫普OS 系统调用 ABI（源码自动生成）
status: active
sys_version: 0.69.1
updated: 2027-01-01
generator: tools/gen_syscall_doc.py
source_of_truth: kernel/include/syscall.h + kernel/arch/x86_64/syscall64_full.c
---

# 系统调用 ABI（SYSCALL_ABI）

> 本文件由 `tools/gen_syscall_doc.py` 自动生成，**禁止手写**。
> 重新生成：`python3 tools/gen_syscall_doc.py > docs/specs/SYSCALL_ABI.md`
> 双重事实源：`SYS_xxx` 号在 `kernel/include/syscall.h`，`SYSCALL_xxx` 映射与注册表在 `syscall64_full.c`。
> **「已注册」只表示表项存在；本表会读取处理器函数体，区分语义实现、包装/外部实现、纯返回桩和明确 ENOSYS。**
> 调用约定：`syscall64_dispatch(number, arg1..arg5)`；64 位入口 `syscall` 指令带 6 个参数寄存器（rdi/rsi/rdx/r10/r8/r9），32 位 `int 0x80` 入口只带 4 个。

## 已注册（运行时可达）

共 155 项已注册：
- ✅ 语义实现 114 项
- ⚠️ 已接线（外部实现，本文件无法验证） 39 项
- ❌ 纯桩（stub） 0 项（其中假成功 0 项）
- ⛔ 明确 ENOSYS 2 项
- ❌ 未找到处理器 0 项

| 号 | 名称 | 处理器 / 实现链 | 实现状态 | 号来源 | 宏 |
|----|------|----------------|----------|--------|-----|
| 5 | EXIT | `wrap_exit` | ✅ 语义实现 | 原生 SYS_EXIT | `SYSCALL_EXIT` |
| 7 | GETPID | `wrap_getpid` → `sys_getpid` | ✅ 语义实现 | 原生 SYS_GETPID | `SYSCALL_GETPID` |
| 8 | OPEN | `wrap_open` → `fs_do_open` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_OPEN | `SYSCALL_OPEN` |
| 9 | READ | `wrap_read` → `sys_read` | ✅ 语义实现 | 原生 SYS_READ | `SYSCALL_READ` |
| 10 | WRITE | `wrap_write` → `sys_write` | ✅ 语义实现 | 原生 SYS_WRITE | `SYSCALL_WRITE` |
| 11 | CLOSE | `wrap_close` | ✅ 语义实现 | 原生 SYS_CLOSE | `SYSCALL_CLOSE` |
| 12 | IPC_SEND | `wrap_ipc_send` → `sys_ipc_send` | ✅ 语义实现 | 原生 SYS_IPC_SEND | `SYSCALL_IPC_SEND` |
| 13 | IPC_RECV | `wrap_ipc_recv` → `sys_ipc_recv` | ✅ 语义实现 | 原生 SYS_IPC_RECV | `SYSCALL_IPC_RECV` |
| 14 | LSEEK | `wrap_lseek` → `sys_lseek` | ✅ 语义实现 | 原生 SYS_LSEEK | `SYSCALL_LSEEK` |
| 15 | SLEEP | `wrap_sleep` → `sys_sleep` | ✅ 语义实现 | 原生 SYS_SLEEP | `SYSCALL_SLEEP` |
| 16 | PIPE | `wrap_pipe` → `sys_pipe` → `sys_pipe_ex` | ✅ 语义实现 | 原生 SYS_PIPE | `SYSCALL_PIPE` |
| 19 | KILL | `wrap_kill` → `sys_kill` | ✅ 语义实现 | 原生 SYS_KILL | `SYSCALL_KILL` |
| 21 | TIME | `wrap_time` → `sys_time` | ✅ 语义实现 | 原生 SYS_TIME | `SYSCALL_TIME` |
| 22 | GETTIMEOFDAY | `wrap_gettimeofday` → `sys_gettimeofday` | ✅ 语义实现 | 原生 SYS_GETTIMEOFDAY | `SYSCALL_GETTIMEOFDAY` |
| 24 | STAT | `wrap_stat` → `sys_stat` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_STAT | `SYSCALL_STAT` |
| 25 | FSTAT | `wrap_fstat` → `sys_fstat` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_FSTAT | `SYSCALL_FSTAT` |
| 26 | ACCESS | `wrap_access` → `sys_access` | ✅ 语义实现 | 原生 SYS_ACCESS | `SYSCALL_ACCESS` |
| 27 | UNLINK | `wrap_unlink` → `sys_unlink` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_UNLINK | `SYSCALL_UNLINK` |
| 28 | RENAME | `wrap_rename` → `sys_rename` | ✅ 语义实现 | 原生 SYS_RENAME | `SYSCALL_RENAME` |
| 29 | MKDIR | `wrap_mkdir` → `sys_mkdir` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_MKDIR | `SYSCALL_MKDIR` |
| 30 | RMDIR | `wrap_rmdir` → `sys_rmdir` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_RMDIR | `SYSCALL_RMDIR` |
| 31 | READDIR | `wrap_readdir` → `sys_readdir` | ✅ 语义实现 | 原生 SYS_READDIR | `SYSCALL_READDIR` |
| 32 | CHMOD | `wrap_chmod` → `sys_chmod` | ✅ 语义实现 | 原生 SYS_CHMOD | `SYSCALL_CHMOD` |
| 33 | CHOWN | `wrap_chown` → `sys_chown` | ✅ 语义实现 | 原生 SYS_CHOWN | `SYSCALL_CHOWN` |
| 34 | MOUNT | `wrap_mount` → `sys_mount` | ✅ 语义实现 | 原生 SYS_MOUNT | `SYSCALL_MOUNT` |
| 35 | UMOUNT | `wrap_umount` → `sys_umount` | ✅ 语义实现 | 原生 SYS_UMOUNT | `SYSCALL_UMOUNT` |
| 36 | IOCTL | `wrap_ioctl` → `sys_ioctl` | ✅ 语义实现 | 原生 SYS_IOCTL | `SYSCALL_IOCTL` |
| 37 | MMAP | `wrap_mmap` → `sys_mmap` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_MMAP | `SYSCALL_MMAP` |
| 38 | MUNMAP | `wrap_munmap` → `sys_munmap` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_MUNMAP | `SYSCALL_MUNMAP` |
| 39 | MPROTECT | `wrap_mprotect` → `sys_mprotect` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_MPROTECT | `SYSCALL_MPROTECT` |
| 40 | CLONE | `wrap_clone` → `sys_clone` | ✅ 语义实现 | 原生 SYS_CLONE | `SYSCALL_CLONE` |
| 41 | WAITPID | `wrap_waitpid` → `sys_waitpid` | ✅ 语义实现 | 原生 SYS_WAITPID | `SYSCALL_WAITPID` |
| 42 | EXECVE | `wrap_execve` → `sys_execve` → `sys_execve_common` | ✅ 语义实现 | 原生 SYS_EXECVE | `SYSCALL_EXECVE` |
| 43 | FORK | `wrap_fork` → `sys_fork` | ✅ 语义实现 | 原生 SYS_FORK | `SYSCALL_FORK` |
| 45 | POLL | `wrap_poll64` → `sys_poll64` → `poll64_impl` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS 直派 | `SYS_POLL` |
| 47 | SOCKET | `wrap_socket` → `sys_socket` → `socket64_socket` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_SOCKET | `SYSCALL_SOCKET` |
| 48 | BIND | `wrap_bind` → `sys_bind` → `socket64_bind` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_BIND | `SYSCALL_BIND` |
| 49 | LISTEN | `wrap_listen` → `sys_listen` → `socket64_listen` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LISTEN | `SYSCALL_LISTEN` |
| 50 | ACCEPT | `wrap_accept` → `sys_accept` | ✅ 语义实现 | 原生 SYS_ACCEPT | `SYSCALL_ACCEPT` |
| 51 | CONNECT | `wrap_connect` → `sys_connect` → `socket64_connect` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_CONNECT | `SYSCALL_CONNECT` |
| 54 | GETCWD | `wrap_getcwd` → `sys_getcwd` | ✅ 语义实现 | 原生 SYS_GETCWD | `SYSCALL_GETCWD` |
| 55 | CHDIR | `wrap_chdir` → `sys_chdir` | ✅ 语义实现 | 原生 SYS_CHDIR | `SYSCALL_CHDIR` |
| 56 | DUP | `wrap_dup` → `sys_dup` → `fd_dup_to` | ✅ 语义实现 | 原生 SYS_DUP | `SYSCALL_DUP` |
| 57 | DUP2 | `wrap_dup2` → `sys_dup2` | ✅ 语义实现 | 原生 SYS_DUP2 | `SYSCALL_DUP2` |
| 58 | FCNTL | `wrap_fcntl` → `sys_fcntl` | ✅ 语义实现 | 原生 SYS_FCNTL | `SYSCALL_FCNTL` |
| 59 | GETUID | `wrap_getuid` → `sys_getuid` → `user_process_cred_get_uid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_GETUID | `SYSCALL_GETUID` |
| 60 | GETEUID | `wrap_geteuid` → `sys_geteuid` → `user_process_cred_get_euid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_GETEUID | `SYSCALL_GETEUID` |
| 61 | GETGID | `wrap_getgid` → `sys_getgid` → `user_process_cred_get_gid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_GETGID | `SYSCALL_GETGID` |
| 62 | GETEGID | `wrap_getegid` → `sys_getegid` → `user_process_cred_get_egid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_GETEGID | `SYSCALL_GETEGID` |
| 64 | BRK | `wrap_brk` → `sys_brk` | ✅ 语义实现 | 原生 SYS_BRK | `SYSCALL_BRK` |
| 65 | GETPPID | `wrap_getppid` → `sys_getppid` | ✅ 语义实现 | 原生 SYS_GETPPID | `SYSCALL_GETPPID` |
| 66 | WAIT4 | `wrap_wait4` → `sys_wait4` | ✅ 语义实现 | 原生 SYS_WAIT4 | `SYSCALL_WAIT4` |
| 67 | FCHMOD | `wrap_fchmod` → `sys_fchmod` | ✅ 语义实现 | 原生 SYS_FCHMOD | `SYSCALL_FCHMOD` |
| 68 | FCHOWN | `wrap_fchown` → `sys_fchown` | ✅ 语义实现 | 原生 SYS_FCHOWN | `SYSCALL_FCHOWN` |
| 69 | LCHOWN | `wrap_lchown` → `sys_lchown` | ✅ 语义实现 | 原生 SYS_LCHOWN | `SYSCALL_LCHOWN` |
| 70 | GETPGRP | `wrap_getpgrp` → `sys_getpgrp` | ✅ 语义实现 | 原生 SYS_GETPGRP | `SYSCALL_GETPGRP` |
| 71 | VFORK | `wrap_vfork` → `sys_vfork` | ✅ 语义实现 | 原生 SYS_VFORK | `SYSCALL_VFORK` |
| 72 | SETUID | `wrap_setuid` → `sys_setuid` → `user_process_cred_setuid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_SETUID | `SYSCALL_SETUID` |
| 73 | SETGID | `wrap_setgid` → `sys_setgid` → `user_process_cred_setgid` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_SETGID | `SYSCALL_SETGID` |
| 74 | GETRUSAGE | `wrap_getrusage` → `sys_getrusage` | ✅ 语义实现 | 原生 SYS_GETRUSAGE | `SYSCALL_GETRUSAGE` |
| 75 | RT_SIGRETURN | `wrap_rt_sigreturn` → `sys_rt_sigreturn` | ✅ 语义实现 | 原生 SYS_RT_SIGRETURN | `SYSCALL_RT_SIGRETURN` |
| 76 | CREAT | `wrap_creat` → `sys_creat` → `fs_do_open` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_CREAT | `SYSCALL_CREAT` |
| 77 | LINK | `wrap_link` → `sys_link` | ✅ 语义实现 | 原生 SYS_LINK | `SYSCALL_LINK` |
| 100 | SECCOMP | `wrap_seccomp` → `sys_seccomp` | ✅ 语义实现 | 原生 SYS_LNX64_SECCOMP | `SYSCALL_SECCOMP` |
| 101 | DUP3 | `wrap_dup3` → `sys_dup3` | ✅ 语义实现 | 原生 SYS_LNX64_DUP3 | `SYSCALL_DUP3` |
| 102 | SELECT | `wrap_select` → `sys_select` → `select64_impl` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_SELECT | `SYSCALL_SELECT` |
| 103 | MLOCK | `wrap_mlock` → `sys_mlock` | ✅ 语义实现 | 原生 SYS_LNX64_MLOCK | `SYSCALL_MLOCK` |
| 104 | MADVISE | `wrap_madvise` → `sys_madvise` | ✅ 语义实现 | 原生 SYS_LNX64_MADVISE | `SYSCALL_MADVISE` |
| 105 | SYSINFO | `wrap_sysinfo` → `sys_sysinfo` | ✅ 语义实现 | 原生 SYS_LNX64_SYSINFO | `SYSCALL_SYSINFO` |
| 106 | ARCH_PRCTL | `wrap_arch_prctl` → `sys_arch_prctl` | ✅ 语义实现 | 原生 SYS_LNX64_ARCH_PRCTL | `SYSCALL_ARCH_PRCTL` |
| 107 | GETDENTS | `wrap_getdents` → `sys_getdents` | ✅ 语义实现 | 原生 SYS_LNX64_GETDENTS | `SYSCALL_GETDENTS` |
| 108 | SET_TID | `wrap_set_tid` → `sys_set_tid_address` | ✅ 语义实现 | 原生 SYS_LNX64_SET_TID | `SYSCALL_SET_TID` |
| 109 | SET_ROBUST | `wrap_set_robust` → `sys_set_robust_list` | ⛔ 明确 ENOSYS | 原生 SYS_LNX64_SET_ROBUST | `SYSCALL_SET_ROBUST` |
| 110 | RSEQ | `wrap_rseq` → `sys_rseq` | ⛔ 明确 ENOSYS | 原生 SYS_LNX64_RSEQ | `SYSCALL_RSEQ` |
| 111 | READV | `wrap_readv` → `sys_readv` | ✅ 语义实现 | 原生 SYS_LNX64_READV | `SYSCALL_READV` |
| 112 | WRITEV | `wrap_writev` → `sys_writev` | ✅ 语义实现 | 原生 SYS_LNX64_WRITEV | `SYSCALL_WRITEV` |
| 113 | PSELECT6 | `wrap_pselect6` → `sys_pselect6` → `pselect64_impl` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_PSELECT6 | `SYSCALL_PSELECT6` |
| 114 | EPOLL_CREATE | `wrap_epoll_create` → `sys_epoll_create` → `epoll64_create` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_EPOLL_CREATE | `SYSCALL_EPOLL_CREATE` |
| 115 | EPOLL_CTL | `wrap_epoll_ctl` → `sys_epoll_ctl` → `epoll64_ctl` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_EPOLL_CTL | `SYSCALL_EPOLL_CTL` |
| 116 | EPOLL_WAIT | `wrap_epoll_wait` → `sys_epoll_wait` → `epoll64_wait` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_EPOLL_WAIT | `SYSCALL_EPOLL_WAIT` |
| 117 | EVENTFD2 | `wrap_eventfd2` → `sys_eventfd2` → `eventfd64_create` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_EVENTFD2 | `SYSCALL_EVENTFD2` |
| 118 | CLOCK_GETTIME | `wrap_clock_gettime` → `sys_clock_gettime` | ✅ 语义实现 | 原生 SYS_LNX64_CLOCK_GETTIME | `SYSCALL_CLOCK_GETTIME` |
| 119 | NEWUNAME | `wrap_newuname` → `sys_newuname` | ✅ 语义实现 | 原生 SYS_LNX64_NEWUNAME | `SYSCALL_NEWUNAME` |
| 120 | FUTEX | `wrap_futex` → `sys_futex` | ✅ 语义实现 | 原生 SYS_LNX64_FUTEX | `SYSCALL_FUTEX` |
| 121 | GETRANDOM | `wrap_getrandom` → `sys_getrandom` | ✅ 语义实现 | 原生 SYS_LNX64_GETRANDOM | `SYSCALL_GETRANDOM` |
| 122 | SIGACTION | `wrap_sigaction` → `sys_sigaction` | ✅ 语义实现 | 原生 SYS_LNX64_SIGACTION | `SYSCALL_SIGACTION` |
| 123 | SIGPROCMASK | `wrap_sigprocmask` → `sys_sigprocmask` | ✅ 语义实现 | 原生 SYS_LNX64_SIGPROCMASK | `SYSCALL_SIGPROCMASK` |
| 124 | TGKILL | `wrap_tgkill` → `sys_tgkill` | ✅ 语义实现 | 原生 SYS_LNX64_TGKILL | `SYSCALL_TGKILL` |
| 125 | MREMAP | `wrap_mremap` → `sys_mremap` | ✅ 语义实现 | 原生 SYS_LNX64_MREMAP | `SYSCALL_MREMAP` |
| 126 | PRLIMIT | `wrap_prlimit` → `sys_prlimit64` | ✅ 语义实现 | 原生 SYS_LNX64_PRLIMIT | `SYSCALL_PRLIMIT` |
| 127 | OPENAT | `wrap_openat` → `sys_openat` | ✅ 语义实现 | 原生 SYS_LNX64_OPENAT | `SYSCALL_OPENAT` |
| 128 | READLINK | `wrap_readlink` → `sys_readlink` | ✅ 语义实现 | 原生 SYS_LNX64_READLINK | `SYSCALL_READLINK` |
| 129 | CLOCK_GETRES | `wrap_clock_getres` → `sys_clock_getres` | ✅ 语义实现 | 原生 SYS_LNX64_CLOCK_GETRES | `SYSCALL_CLOCK_GETRES` |
| 130 | CLOCK_NANOSLEEP | `wrap_clock_nanosleep` → `sys_clock_nanosleep` | ✅ 语义实现 | 原生 SYS_LNX64_CLOCK_NANOSLEEP | `SYSCALL_CLOCK_NANOSLEEP` |
| 131 | NEWFSTATAT | `wrap_newfstatat` → `sys_newfstatat` | ✅ 语义实现 | 原生 SYS_LNX64_NEWFSTATAT | `SYSCALL_NEWFSTATAT` |
| 132 | SCHED_YIELD | `wrap_sched_yield` → `sys_sched_yield` | ✅ 语义实现 | 原生 SYS_LNX64_SCHED_YIELD | `SYSCALL_SCHED_YIELD` |
| 133 | SETSOCKOPT | `wrap_setsockopt` → `sys_setsockopt` → `socket64_setsockopt` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_SETSOCKOPT | `SYSCALL_SETSOCKOPT` |
| 134 | GETSOCKOPT | `wrap_getsockopt` → `sys_getsockopt` → `socket64_getsockopt` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_GETSOCKOPT | `SYSCALL_GETSOCKOPT` |
| 135 | SOCKETPAIR | `wrap_socketpair` → `sys_socketpair` → `socket64_socketpair` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_SOCKETPAIR | `SYSCALL_SOCKETPAIR` |
| 136 | PREAD | `wrap_pread` → `sys_pread` | ✅ 语义实现 | 原生 SYS_LNX64_PREAD | `SYSCALL_PREAD` |
| 137 | CLONE3 | `wrap_clone3` → `sys_clone3` | ✅ 语义实现 | 原生 SYS_LNX64_CLONE3 | `SYSCALL_CLONE3` |
| 140 | GETSOCKNAME | `wrap_getsockname` → `sys_getsockname` → `socket64_getsockname` | ⚠️ 已接线（外部实现，未验证） | Linux 号直取 | `SYSCALL_GETSOCKNAME` |
| 141 | GETPEERNAME | `wrap_getpeername` → `sys_getpeername` → `socket64_getpeername` | ⚠️ 已接线（外部实现，未验证） | 源码数字 | `SYSCALL_GETPEERNAME` |
| 143 | SENDTO | `wrap_sendto` → `sys_sendto` → `socket64_sendto` | ⚠️ 已接线（外部实现，未验证） | 源码数字 | `SYSCALL_SENDTO` |
| 144 | RECVFROM | `wrap_recvfrom` → `sys_recvfrom` → `socket64_recvfrom` | ⚠️ 已接线（外部实现，未验证） | 源码数字 | `SYSCALL_RECVFROM` |
| 145 | SHUTDOWN | `wrap_shutdown` → `sys_shutdown` → `socket64_shutdown` | ⚠️ 已接线（外部实现，未验证） | 源码数字 | `SYSCALL_SHUTDOWN` |
| 159 | PIPE2 | `wrap_pipe2` → `sys_pipe_ex` | ✅ 语义实现 | 源码数字 | `SYSCALL_PIPE2` |
| 209 | UMASK | `wrap_umask` → `sys_umask` → `user_process_cred_setumask` | ⚠️ 已接线（外部实现，未验证） | 源码数字 | `SYSCALL_UMASK` |
| 222 | DISK_READ | `wrap_disk_read` → `sys_disk_read` | ✅ 语义实现 | 原生 SYS_DISK_READ | `SYSCALL_DISK_READ` |
| 223 | DISK_WRITE | `wrap_disk_write` → `sys_disk_write` | ✅ 语义实现 | 原生 SYS_DISK_WRITE | `SYSCALL_DISK_WRITE` |
| 224 | REBOOT | `wrap_reboot` → `sys_reboot` | ✅ 语义实现 | 原生 SYS_REBOOT | `SYSCALL_REBOOT` |
| 225 | NET_STATS | `wrap_net_stats` | ✅ 语义实现 | 原生 SYS_NET_STATS | `SYSCALL_NET_STATS` |
| 226 | MKFS | `wrap_mkfs` → `sys_mkfs` | ✅ 语义实现 | 原生 SYS_MKFS | `SYSCALL_MKFS` |
| 226 | MKFS | `wrap_mkfs` → `sys_mkfs` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_MKFS` |
| 227 | HEPU_PS | `wrap_ps` → `sys_ps` | ✅ 语义实现 | 原生 SYS_HEPU_PS | `SYSCALL_HEPU_PS` |
| 228 | EXIT_GROUP | `wrap_exit_group` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_EXIT_GROUP` |
| 229 | FB_DESC | `wrap_fb_desc` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_FB_DESC` |
| 230 | FB_ACQUIRE | `wrap_fb_acquire` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_FB_ACQUIRE` |
| 231 | FB_RELEASE | `wrap_fb_release` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_FB_RELEASE` |
| 232 | FB_FLIP | `wrap_fb_flip` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_FB_FLIP` |
| 233 | EVENT_LOG_PULL | `wrap_event_log` → `sys_event_log_pull` | ✅ 语义实现 | 原生 SYS_EVENT_LOG_PULL | `SYSCALL_EVENT_LOG_PULL` |
| 234 | FSYNC | `wrap_fsync` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_FSYNC` |
| 235 | HEPU_THREAD_EXIT | `wrap_thread_exit` | ✅ 语义实现 | 原生 SYS_HEPU_THREAD_EXIT | `SYSCALL_HEPU_THREAD_EXIT` |
| 236 | INPUT_POLL | `wrap_input_poll` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_INPUT_POLL` |
| 237 | CAP_AUDIT | `wrap_cap_audit` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_CAP_AUDIT` |
| 240 | SYSLOG_SEND | `wrap_syslog_send` | ✅ 语义实现 | 原生 SYS_SYSLOG_SEND | `SYSCALL_SYSLOG_SEND` |
| 241 | SYSLOG_TCP_SEND | `wrap_syslog_tcp_send` | ✅ 语义实现 | 原生 SYS_SYSLOG_TCP_SEND | `SYSCALL_SYSLOG_TCP_SEND` |
| 242 | SYSLOG_TLS_SEND | `wrap_syslog_tls_send` | ✅ 语义实现 | 原生 SYS_SYSLOG_TLS_SEND | `SYSCALL_SYSLOG_TLS_SEND` |
| 243 | IPC_QUEUE_CREATE | `wrap_ipc_queue_create` → `sys_ipc_queue_create` | ✅ 语义实现 | 原生 SYS_IPC_QUEUE_CREATE | `SYSCALL_IPC_QUEUE_CREATE` |
| 245 | LNX64_STATFS | `wrap_lnx64_statfs` → `sys_lnx64_statfs` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_STATFS` |
| 246 | LNX64_FSTATFS | `wrap_lnx64_fstatfs` → `sys_lnx64_fstatfs` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_FSTATFS` |
| 247 | LNX64_PRCTL | `wrap_lnx64_prctl` → `sys_lnx64_prctl` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_PRCTL` |
| 248 | LNX64_UMASK | `wrap_umask` → `sys_umask` → `user_process_cred_setumask` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS 直派 | `SYS_LNX64_UMASK` |
| 249 | LNX64_PPOLL | `wrap_ppoll64` → `sys_ppoll64` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_PPOLL` |
| 250 | LNX64_SHUTDOWN | `wrap_shutdown64` → `sys_shutdown` → `socket64_shutdown` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS 直派 | `SYS_LNX64_SHUTDOWN` |
| 251 | LNX64_SENDMSG | `wrap_sendmsg` → `sys_sendmsg64` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_SENDMSG` |
| 252 | LNX64_RECVMSG | `wrap_recvmsg` → `sys_recvmsg64` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_LNX64_RECVMSG` |
| 253 | ACCEPT4 | `wrap_accept4` → `sys_accept4` | ✅ 语义实现 | 原生 SYS_ACCEPT4 | `SYSCALL_ACCEPT4` |
| 254 | SHM_CREATE | `wrap_shm_create` | ✅ 语义实现 | 原生 SYS_SHM_CREATE | `SYSCALL_SHM_CREATE` |
| 255 | SHM_ATTACH | `wrap_shm_attach` | ✅ 语义实现 | 原生 SYS_SHM_ATTACH | `SYSCALL_SHM_ATTACH` |
| 256 | LNX64_SHMGET | `wrap_sysv_shmget` | ✅ 语义实现 | 原生 SYS_LNX64_SHMGET | `SYSCALL_LNX64_SHMGET` |
| 257 | LNX64_SHMAT | `wrap_sysv_shmat` | ✅ 语义实现 | 原生 SYS_LNX64_SHMAT | `SYSCALL_LNX64_SHMAT` |
| 258 | LNX64_SHMCTL | `wrap_sysv_shmctl` | ✅ 语义实现 | 原生 SYS_LNX64_SHMCTL | `SYSCALL_LNX64_SHMCTL` |
| 259 | MSYNC | `wrap_msync` → `sys_msync` | ⚠️ 已接线（外部实现，未验证） | 原生 SYS_LNX64_MSYNC | `SYSCALL_MSYNC` |
| 260 | SHM_RELEASE | `wrap_shm_release` | ✅ 语义实现 | 原生 SYS_SHM_RELEASE | `SYSCALL_SHM_RELEASE` |
| 261 | SYSTEM_STATUS | `wrap_system_status` → `sys_system_status` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_SYSTEM_STATUS` |
| 262 | POWER_ACTION | `wrap_power_action` → `sys_power_action` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_POWER_ACTION` |
| 263 | TASK_SNAPSHOT | `wrap_task_snapshot` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_TASK_SNAPSHOT` |
| 264 | TASK_KILL | `wrap_task_kill` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_TASK_KILL` |
| 265 | AUTH | `wrap_auth` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_AUTH` |
| 266 | DISPLAY | `wrap_display` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_DISPLAY` |
| 267 | SYSTOOLS | `wrap_systools` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_SYSTOOLS` |
| 268 | WEATHER_FETCH | `wrap_weather_fetch` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_WEATHER_FETCH` |
| 269 | TASK_SAMPLE | `wrap_task_sample` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_TASK_SAMPLE` |
| 270 | DRIVER_REPO_FETCH | `wrap_driver_repo_fetch` | ✅ 语义实现 | 原生 SYS 直派 | `SYS_DRIVER_REPO_FETCH` |

## 明确 ENOSYS

这些表项是诚实的“未实现”失败，不是假成功；调用方应能收到 `-ENOSYS`。

| 号 | 名称 | 处理器 | 行 |
|----|------|--------|----|
| 109 | SET_ROBUST | `wrap_set_robust` | 5290 |
| 110 | RSEQ | `wrap_rseq` | 5293 |

## 外部实现接线（本文件无法验证语义）

| 号 | 名称 | 处理器 / 外部符号 | 行 |
|----|------|-------------------|----|
| 8 | OPEN | wrap_open → fs_do_open | 4929 |
| 24 | STAT | wrap_stat → sys_stat | 5011 |
| 25 | FSTAT | wrap_fstat → sys_fstat | 5515 |
| 27 | UNLINK | wrap_unlink → sys_unlink | 4991 |
| 29 | MKDIR | wrap_mkdir → sys_mkdir | 4995 |
| 30 | RMDIR | wrap_rmdir → sys_rmdir | 4999 |
| 37 | MMAP | wrap_mmap → sys_mmap | 5015 |
| 38 | MUNMAP | wrap_munmap → sys_munmap | 5018 |
| 39 | MPROTECT | wrap_mprotect → sys_mprotect | 5022 |
| 45 | POLL | wrap_poll64 → sys_poll64 → poll64_impl | 5260 |
| 47 | SOCKET | wrap_socket → sys_socket → socket64_socket | 5150 |
| 48 | BIND | wrap_bind → sys_bind → socket64_bind | 5201 |
| 49 | LISTEN | wrap_listen → sys_listen → socket64_listen | 5204 |
| 51 | CONNECT | wrap_connect → sys_connect → socket64_connect | 5153 |
| 59 | GETUID | wrap_getuid → sys_getuid → user_process_cred_get_uid | 5135 |
| 60 | GETEUID | wrap_geteuid → sys_geteuid → user_process_cred_get_euid | 5141 |
| 61 | GETGID | wrap_getgid → sys_getgid → user_process_cred_get_gid | 5138 |
| 62 | GETEGID | wrap_getegid → sys_getegid → user_process_cred_get_egid | 5144 |
| 72 | SETUID | wrap_setuid → sys_setuid → user_process_cred_setuid | 5244 |
| 73 | SETGID | wrap_setgid → sys_setgid → user_process_cred_setgid | 5247 |
| 76 | CREAT | wrap_creat → sys_creat → fs_do_open | 5223 |
| 102 | SELECT | wrap_select → sys_select → select64_impl | 5257 |
| 113 | PSELECT6 | wrap_pselect6 → sys_pselect6 → pselect64_impl | 5302 |
| 114 | EPOLL_CREATE | wrap_epoll_create → sys_epoll_create → epoll64_create | 5306 |
| 115 | EPOLL_CTL | wrap_epoll_ctl → sys_epoll_ctl → epoll64_ctl | 5309 |
| 116 | EPOLL_WAIT | wrap_epoll_wait → sys_epoll_wait → epoll64_wait | 5312 |
| 117 | EVENTFD2 | wrap_eventfd2 → sys_eventfd2 → eventfd64_create | 5315 |
| 133 | SETSOCKOPT | wrap_setsockopt → sys_setsockopt → socket64_setsockopt | 5171 |
| 134 | GETSOCKOPT | wrap_getsockopt → sys_getsockopt → socket64_getsockopt | 5175 |
| 135 | SOCKETPAIR | wrap_socketpair → sys_socketpair → socket64_socketpair | 5213 |
| 140 | GETSOCKNAME | wrap_getsockname → sys_getsockname → socket64_getsockname | 5207 |
| 141 | GETPEERNAME | wrap_getpeername → sys_getpeername → socket64_getpeername | 5210 |
| 143 | SENDTO | wrap_sendto → sys_sendto → socket64_sendto | 5156 |
| 144 | RECVFROM | wrap_recvfrom → sys_recvfrom → socket64_recvfrom | 5159 |
| 145 | SHUTDOWN | wrap_shutdown → sys_shutdown → socket64_shutdown | 5168 |
| 209 | UMASK | wrap_umask → sys_umask → user_process_cred_setumask | 5111 |
| 248 | LNX64_UMASK | wrap_umask → sys_umask → user_process_cred_setumask | 5111 |
| 250 | LNX64_SHUTDOWN | wrap_shutdown64 → sys_shutdown → socket64_shutdown | 5266 |
| 259 | MSYNC | wrap_msync → sys_msync | 5027 |

## 生成器自检

⚠️ **号冲突：同一号被多个已注册宏占用**（注册表按源码顺序覆盖，必然有一个不可达）：

| 号 | 冲突宏 |
|-----|--------|
| 226 | `SYSCALL_MKFS`、`SYS_MKFS` |

## 口径说明

1. **本表按函数体语义生成，不再按“注册=实现”判断。** 处理器函数体只有 `return 常量/参数`
   时标为**纯桩（stub）**；有调用、赋值、分支或循环才标为**语义实现**；只有一次外部调用的包装
   标为**已接线（外部实现，未验证）**；`return -ENOSYS` 标为**明确 ENOSYS**。
2. 纯桩详情按返回表达式分开：`假成功` 是返回 0、fd、len、固定 10 等非负值；`固定失败`
   是返回 `-1` 一类负值。两者都不是可用实现。
3. **号空间混用**：`SYS_xxx` 原生号（0–99）、`SYS_LNX64_xxx` 自定义扩展号（100 段），
   以及少数直接采用 Linux x86_64 号（如 `SYSCALL_GETSOCKNAME=140`、`SYSCALL_SHUTDOWN=145`）。
   后者一旦与未来原生号扩张撞车，注册表会静默覆盖——新增号时必须先跑本生成器查冲突。
4. 32 位路径（`int 0x80`）与本表共用同一号空间，但入口只压 4 个参数寄存器，
   所以 `mmap(fd/offset)`、`clone(tls)`、`futex` 在 32 位路径上参数不全。
5. `python3 tools/gen_syscall_doc.py --check` 会对**任何纯桩**（含固定失败）和**缺失处理器**
   返回非零；`ENOSYS` 属于诚实未实现，不计入失败。P0-4 收口前它应保持 FAIL，不能被
   当作门禁通过。
