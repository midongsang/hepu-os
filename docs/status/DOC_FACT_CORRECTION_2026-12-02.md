---
title: 文档说法与代码事实校正（2026-12-02）
status: active
sys_version: 0.64.0
updated: 2026-12-02
owner: status
source_of_truth: docs/status/FULL_AUDIT_2026-12-01.md
supersedes: null
---

# 文档说法与代码事实校正（2026-12-02）

本文件把 `FULL_AUDIT_2026-12-01.md` 第 5 节 16 条对照逐条落成可复核的处置记录。  
状态口径：**源码存在 / 编入构建 / 调用链可达 / 运行证据** 四层全过才算「可用」；只有源码或只编入构建的，标 ⚠️ 或 ❌，不再用单个 ✅ 包打天下。

> 后续更新（2026-12-02）：本文件第 1 条的 P1-7 临时重新打开已由 `DYN-04` 关闭——`/bin/glibchello.elf` 连续 3 次 `Hello, World!`，证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`。本文件其余条目保留当时校正口径。

| # | 原文档说法 | 现在的事实 | 处置 | 证据 |
|---|---|---|---|---|
| 1 | `ROADMAP.md` P1-7 动态链接 ✅，端到端 `Hello, World!` | `/bin/glibchello.elf` 在真实 QEMU 启动中复现 `vector=0x8` double fault（`rip=0x1001C5`、`cs=0x8`、`rsp=0xF000FF53`），`gui_test.py --scenario dyn` 无输出 | `ROADMAP` P1-7 改为 ⚠️ **回归，重新打开**；README 不再宣称动态 glibc 已通过；等重新取得端到端 PASS 再改回 ✅ | `docs/planning/EPOLL_REGRESSION_2026-11-18.md:36-58`、`docs/status/FULL_AUDIT_2026-12-01.md:196` |
| 2 | `OVERVIEW.md` Socket ✅；`ROADMAP.md` Socket 全套 ✅ | `socket64.c` 有实现，但 64 位 syscall 组 `socket/bind/listen/accept/connect/sendto/recvfrom/shutdown/setsockopt/getsockopt/getsockname/getpeername/socketpair` 全部明确返回 `ENOSYS` | `OVERVIEW`、`ROADMAP` 改为 ⚠️ **注册但未接通**；socket 组留 P1-1 接 `socket64`；不再写「socket 全套已接入」 | `docs/specs/SYSCALL_ABI.md`（109 注册、25 ENOSYS）、`python3 tools/gen_syscall_doc.py --check` PASS |
| 3 | `OVERVIEW.md:140/369` VFS 不在 64 位构建，64 位 ext2 硬编码 | 64 位已编入 `vfs64*.c`，node/ops/mount/路径解析 + ext2 后端已落地；read/write/pread/stat/open/readdir/mkdir/unlink 等已路由，未命中回退 ext2 | 改为 ✅ **常规路径已接入**；ioctl/mmap、多后端、getdents fd→路径映射仍属 P3-6 后续，不写成全部完成 | `docs/design/VFS64.md` 第 4 节、`docs/status/vfs-contract-2026-11-30/` |
| 4 | `OVERVIEW.md:184` clone 未实现（ENOSYS） | V0.57.6 起 `g_clone_threads_enabled=1`，trampoline + 独立内核栈 + 子 rax 清零 + 共享页表引用计数落地，单核内用户线程可调度 | 改为 ⚠️ **可用，边界未闭环**：fork COW 与双核 fork/waitpid 有证据；clone 跨核共享页表与长期并发仍属 SEC-02/SB-25 | `docs/status/sec02-crosscore-fork-2026-11-30/`、`docs/status/sec02-async-fork-2026-11-30/`、`docs/planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md` |
| 5 | `ROADMAP.md:153-156` fork/execve/exit/waitpid、pipe/ioctl/kill/sigaction/sigprocmask ✅ | fork/waitpid/wait4 已接；execve 是 **spawn 语义**（新进程，不保持 PID/fd）；ioctl 已真实支持 TIOCGWINSZ/FIONREAD；sigprocmask 仍 ENOSYS；SMP2 同核 wait4 已收口（BSP 直切 + AP 迁移/轮询） | 拆行改写：execve、waitpid/wait4、ioctl 按真实语义标注；sigprocmask 从「✅ 全套」移出；socket 组不在 ✅ 行 | `docs/specs/SYSCALL_ABI.md`；`user/apps/dup_test.c`、`wait4_test.c`、`select_test.c`；`tools/regress/gate64.py` |
| 6 | `OVERVIEW.md:169` 抗锯齿 ✅ 指向 `gfx_algo.c` | `shared/gfx/gfx_algo.c` 编入但 0 调用方；实际 AA 在 `gfx64.c`（SDF 圆角、圆/光标覆盖率混合）和 `vg64.c`（扫描线覆盖率 AA） | 改为 ⚠️ **实际在 gfx64/vg64**；`gfx_algo.c` 明确标为影子实现，不再当当前实现 | 源码 `kernel/arch/x86_64/gfx64.c`、`vg64.c`；`FULL_AUDIT_2026-12-01.md:234` |
| 7 | `OVERVIEW.md:170` 窗口管理 ✅ 指向 `window64.c` | `window64_init` 在启动路径被调用；`window64_create/draw_all` 无调用方；64 位窗口实际走 `hs_ui.c` + `hpdesk.c` | 改为 ⚠️ **window64 仅 init**；当前窗口实现改指 `hs_ui.c` + `hpdesk.c` | 源码 `kernel/arch/x86_64/window64.c`、`kernel/shared/desktop/hs_ui.c`；`FULL_AUDIT_2026-12-01.md:233` |
| 8 | `OVERVIEW.md:171` 桌面 ✅ 指向 `hepushell.c`；`ROADMAP.md:144/145/47`、`KERNEL.md:79` 沿用 | `hepushell.c` 不存在；当前桌面是 `desktop64.c` + `kernel/shared/desktop/hpdesk.c` + `hs_apps.c` | `OVERVIEW`、`ROADMAP`、`KERNEL` 的当前实现全部改指真实路径；历史版本叙述保留但明确「旧路径作废」 | `git ls-files | grep hepushell` 为空；源码 `desktop64.c`、`hpdesk.c` |
| 9 | `OVERVIEW.md:186` XTEA/XTS 页级加密在用 | 8 个页加密 API 与 `crypto_init` 当前 0 调用方；AES/SHA/RSA/X.509 由 TLS1.2 路径使用 | 改为 ⚠️ **编入但页加密未接线**；不再写「XTEA/XTS 在用」 | `FULL_AUDIT_2026-12-01.md:234`；源码 `kernel/crypto/crypto.c` 调用方扫描 |
| 10 | `KERNEL.md:42-48` 子系统只暴露 `xxx_ops` 契约 | `kernel_contracts` 零调用；模块直接函数调用 | 在 `KERNEL` 表头/说明标注 **设计目标，不是现状**；当前调用关系按直接函数调用描述 | `FULL_AUDIT_2026-12-01.md` 第 4 节；`kernel/arch/x86_64/include/kernel_contracts.h` 引用扫描 |
| 11 | `SYSCALL_ABI.md:18` 已注册（已实现） | 生成器旧规则「注册=实现」，把 37 个纯桩写成已实现 | 生成器改为函数体语义检测 + `--check`；`SYSCALL_ABI.md` 重生成，统计 109 注册 = 61 语义 + 23 外部 + 25 ENOSYS + 0 纯桩 | `tools/gen_syscall_doc.py`、`docs/specs/SYSCALL_ABI.md`；`python3 tools/gen_syscall_doc.py --check` 退出码 0 |
| 12 | `VFS64.md:145` open 不存在文件仍分配 fd | `fs_do_open` 先 `vfs64_lookup`；不存在且无 O_CREAT 返回 `-ENOENT(-2)`，不再先占 fd | 直接改写 VFS64 的 open 行；O_CREAT + 已存在按成功打开，不模拟 O_TRUNC | `kernel/arch/x86_64/fs_open_sys.c` |
| 13 | README `mount/umount`、64 位文件系统 | 64 位 dispatch 原无 `SYS_MOUNT/SYS_UMOUNT`；shell `mount/umount` 只记管理表，不改 VFS | VFS open/mount 已补：`SYS_MOUNT/SYS_UMOUNT` 接 boot ext2 别名挂载，shell 管理表与 VFS 别名同步；README 改为「64 位 dispatch 已接，单 ext2 别名边界」 | `kernel/arch/x86_64/vfs64.c`、`syscall64_full.c`、`shell_cmd_admin64.c`；`docs/status/evidence-vfs-open-mount-2026-12-02/` |
| 14 | `KERNEL.md:146` epoll/eventfd2 是桩 | `epoll64.c` 已真实实现，`epolltest.c` 23 项断言 PASS | 改为 ✅ **真实最小 LT 实现**；不再写「桩返回 0」 | `kernel/arch/x86_64/epoll64.c`、`user/apps/epolltest.c`、`docs/planning/EPOLL_REGRESSION_2026-11-18.md` |
| 15 | README 109 个系统调用表项 | 109 是注册数量事实，不等于 109 个可用 | 改为「111 个注册表项；65 语义 + 36 外部 + 10 明确 ENOSYS；注册≠可用」（VFS open/mount 后口径） | `docs/specs/SYSCALL_ABI.md`、`gen_syscall_doc.py --check` |
| 16 | README glibc 动态链接可跑部分 PIE | 当前 `/bin/glibchello.elf` double fault，动态 PIE 端到端不成立 | 改为 ⚠️ **静态 PIE/Linux ELF 可运行；动态 glibc 回归未通过** | `docs/planning/EPOLL_REGRESSION_2026-11-18.md`；`docs/status/FULL_AUDIT_2026-12-01.md:279` |

## 未在本次文档校正中冒充完成的事项

- ~~`rt_sigreturn` 仍明确 `ENOSYS`，用户 sigcontext 未构造~~ → 2026-12-02 P0-4b 已关闭 `SYS-02`：实现 `sa_restorer`、用户栈 `hepu_sigframe64_t` 与完整现场恢复；证据 `docs/status/evidence-p04b-signal-2026-12-02/`。本文件其余内容仍是当时（提交 `a005233`）的事实快照。
- ~~SMP2 下 fork 子进程与父进程同核时，父进程阻塞 `wait4` 会占住该核；`wait4_test` 只在 UP 路径跑；见 `SYS-03`。~~ **P0-4b 已补**：SMP2 同核 `wait4` 改为 BSP 直切/AP 迁移，`forktest`/`wait4_test` UP/SMP2 均 PASS；`SYS-03` 已关闭。
- ~~socket 组仍全部 `ENOSYS`，只有 `socket64.c` 实现存在；见 `SYS-01`。~~ → 2026-12-02 `SYS-01` 已关闭：64 位 socket 组接 `socket64_*`，`socket_test64` UP/SMP2 `SYS-01: PASS`，全量 `GATE64: PASS`；证据 `docs/status/evidence-sys01-socket64-2026-12-02/`。
- ~~`chdir` 无进程级 cwd/相对路径；`fcntl` 的 `FD_CLOEXEC/O_NONBLOCK` 未生效；`dup` 不共享 open file description offset。~~ → 2026-12-02 `SYS-04a` 已关闭：`copy_user_path` 统一按每进程槽位 cwd 解析相对路径并归一化 `.`/`..`；`chdir/getcwd` 落地；`fcntl` 保存 `FD_CLOEXEC/O_NONBLOCK`；`dup/dup2/dup3/F_DUPFD` 共享 `open_desc_t.offset`。`dup_test` UP/SMP2 均 `[DUP] RESULT: PASS`，全量 `GATE64: PASS`；证据 `docs/status/evidence-sys04a-posix-2026-12-02/`。
- 32 位最新 P0-4/P0-5 改动尚未复测；见 `SYS-05`。
