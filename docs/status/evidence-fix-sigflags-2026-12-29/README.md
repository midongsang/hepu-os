---
title: "修复证据：OPEN-SIG-FLAGS-01 rt_sigaction 保存/校验 sa_flags 与 SA_NODEFER（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c, kernel/arch/x86_64/user_process.c, kernel/arch/x86_64/include/hepu_sig64.h
---

# 修复证据：`OPEN-SIG-FLAGS-01`（P3，`rt_sigaction` 丢弃 `sa_flags`）

## 1. 问题与根因

- `HEAD` 的 `sys_sigaction()` 从用户态复制 `struct k_sigaction`（含 `sa_flags`）后只保存 handler/restorer/sa_mask，`sa_flags` 完全未存储；回读时 `kold.sa_flags = kold.sa_restorer ? KSA_SA_RESTORER : 0`，把 `SA_RESTART`/`SA_NODEFER` 等调用者标志丢弃，也把未支持的 `SA_SIGINFO`/`SA_ONSTACK`/未知位静默接受。
- 根因是 SYS-04b 信号框架仅实现 handler/restorer/sa_mask 最小子集，没有按信号保存 flags 或做入口校验；`user_process_deliver_signals()` 也无条件把当前信号加入 handler 期屏蔽字，未区分 `SA_NODEFER`。
- 未修对照 QEMU/OVMF SMP2 实测：安装 `SA_RESTORER|SA_RESTART|SA_NODEFER` 后回读 flags 变为仅 `0x4000000`；`SA_SIGINFO`/`SA_ONSTACK`/未知位均返回 0；`SA_NODEFER` 下 handler 内当前信号仍被屏蔽；fork 子进程回读 flags 同样被截断并以 exit 24 结束，共 `RESULT: FAIL count=10`，见 `serial-prefix.txt`。

## 2. 修复内容

- `kernel/arch/x86_64/include/hepu_sig64.h`：新增 Linux `rt_sigaction` flag 常量子集 `HEPU_SA_SIGINFO/RESTORER/RESTART/NODEFER` 与支持掩码 `HEPU_SA_SUPPORTED`。
- `kernel/arch/x86_64/user_process.c`：`user_process_t` 新增每信号 `signal_flags[32]`；槽位/exec 重置清零，fork 子进程继承；新增 `user_process_set_signal_flags()`/`user_process_get_signal_flags()`（只保存 `SA_RESTART`/`SA_NODEFER`）；`user_process_deliver_signals()` 仅在未设 `SA_NODEFER` 时把当前信号加入 handler 期屏蔽字，`sa_mask` 照常叠加。
- `kernel/arch/x86_64/syscall64_full.c` 的 `sys_sigaction()`：在修改任何状态前检查 `sa_flags & ~(RESTORER|RESTART|NODEFER)`，未支持标志（含 `SA_SIGINFO`/`SA_ONSTACK`/未知位）返回 `EINVAL(-22)`；保存 `SA_RESTART`/`SA_NODEFER`；回读返回真实保存的 flags 并按 restorer 是否非空补 `SA_RESTORER`。
- 边界：`SA_RESTART` 被保存并回读；当前内核阻塞系统调用内部轮询/等待，不返回 `EINTR`，因此不存在被信号打断后需重启的路径，本次未新增中断重启机制。`SA_SIGINFO` 三参 handler 帧、`SA_ONSTACK`、`SA_RESETHAND` 等未实现语义明确返回 `EINVAL`，不再静默丢弃。未改 32 位信号路径，未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `b9ac1f70` 干净 `git archive HEAD` 副本 `/tmp/hepu-sigflags-verify` 应用补丁：64 位内核 `make clean && make -j2` 干净构建 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,912 B（md5 `a8f141cdb17588d4cb8cc2fb5e7a9b38`）；用户态 `rc=0`、3 warnings/0 errors；gnu-efi/hepboot UEFI `rc=0`。
- 临时探针 `sigflags_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）QEMU/OVMF 1024MB SMP2 `-nic none`：
  - 安装 `SA_RESTORER|SA_RESTART|SA_NODEFER` + `sa_mask=SIGUSR2` 后回读 handler/restorer/flags/mask 全匹配（flags `0x54000000`）；
  - `SA_SIGINFO`、`SA_ONSTACK`、未知位 `0x20` 均返回 -22，且原 handler/flags/mask 未被部分改写；
  - `SA_NODEFER` 下 handler 内当前信号位为 0、`sa_mask` 的 SIGUSR2 位为 1，返回后屏蔽字恢复 0；默认（未设 `SA_NODEFER`）handler 内当前信号位为 1；
  - fork 子进程回读继承的 handler/restorer/flags/mask 全匹配并 exit 0；重置 SIG_DFL 后 flags/restorer/mask 清零；
  - `[SIGFLAGS] RESULT: PASS`、退出码 0、0 fault。
- 负向对照：同一探针在干净重建 `HEAD` 源码对照内核（md5 `4a8190d6deca377f452790b66b067f5c`）上 flags 回读仅 `0x4000000`、三个未支持标志被接受（返回 0）、`SA_NODEFER` 无效、fork 子进程 exit 24，`RESULT: FAIL count=10`、退出码 1、0 fault，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（CR/控制字符已清洗为 `?`）。
- `run_probe.py`：QEMU/OVMF SMP2 启动并执行 `/bin/sigflags_probe.elf` 的取证脚本（`SIGFLAGS_IMGDIR`/`SIGFLAGS_RUN`/`SIGFLAGS_EXPECT` 控制）。
- `sigflags_probe.c`：用户态 sigaction flags/SA_NODEFER/fork 继承探针源码（临时夹具，未纳入产品代码）。
- `sigflags-fix.diff`：`HEAD` 到修复版本的三文件差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-SIG-FLAGS-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 7 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证覆盖 64 位内核 QEMU/OVMF SMP2 的 sigaction flags 保存/回读/拒绝、`SA_NODEFER` 屏蔽与 fork 继承；未覆盖 `SA_SIGINFO` 帧（明确拒绝）、`SA_RESTART` 中断重启（当前无 EINTR 路径）、32 位内核/真机/未 push。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
