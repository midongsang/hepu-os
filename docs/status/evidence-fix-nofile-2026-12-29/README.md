---
title: "修复证据：OPEN-FS-NOFILE-01 RLIMIT_NOFILE 统一约束 pipe/dup/dup2/dup3/F_DUPFD（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-FS-NOFILE-01`（P3，RLIMIT_NOFILE 可被 pipe/dup 绕过）

## 1. 问题与根因

- `HEAD` 中仅有 `fs_fd_alloc()` 取 `user_process_nofile_cur()` 限制 open 的扫描上限；`sys_pipe_ex()` 固定扫到 `MAX_FILES=256`，`fd_dup_to()` 的查找空号与显式 `newfd` 校验也只检查 `<MAX_FILES`，`fcntl(F_DUPFD)` 直接复用该路径。
- 后果：`prlimit(RLIMIT_NOFILE, cur=4)` 后仍可通过 `pipe/pipe2` 拿到 fd 5/6，通过 `dup`/`F_DUPFD` 拿到 >=cur 的 fd；同时 `F_DUPFD` 传入已占用 `arg` 时旧 `fd_dup_to` 按“覆盖 newfd”语义直接返回/覆写该 fd，未按 Linux 语义查找 `>=arg` 的最小空号。
- 未修对照 QEMU/OVMF 实测 14 项失败：`cur=5` 下第二次 pipe 成功取得 5/6；`cur=4` 下 pipe 成功；`cur=6` 下 dup 返回 9、F_DUPFD 返回 11/12；`F_DUPFD(arg=4)` 返回 4 覆写占用槽；`dup2/dup3(fd,6)` 在 `cur=6` 下成功；见 `serial-prefix.txt`。

## 2. 修复内容

仅修改 `kernel/arch/x86_64/syscall64_full.c`（产品差异见 `syscall64-nofile-fix.diff`）：

- 新增 `fd_nofile_limit()`：取当前进程 `user_process_nofile_cur()` 并夹到 `MAX_FILES`；`fs_fd_alloc()` 与 `sys_pipe_ex()` 共用。
- 重构 `fd_dup_to(oldfd,arg,mode)`，统一在 `g_fd_lock` 内读写 fd 表：
  - `FD_DUP_LOWEST`（`dup`）：从 fd 3 起找 `<cur` 的最小空号，无空号返回 `HEPU_EMFILE`（-24）；
  - `FD_DUP_FROM`（`F_DUPFD`）：`arg<0` 或 `arg>=cur` 返回 `HEPU_EINVAL`（-22）；否则从 `max(arg,3)` 起找最小空号，不覆盖已有 fd，无空号返回 `HEPU_EMFILE`；
  - `FD_DUP_EXACT`（`dup2`/`dup3`）：目标 `newfd>=cur` 或越界返回 `HEPU_EBADF`（-9）；`oldfd==newfd` 保持 no-op（`dup3` 仍由调用方先判 `EINVAL`）。
- `sys_pipe_ex()` 的 fd 扫描上限改为 `fd_nofile_limit()`，保留既有 `-1` 失败返回契约与 `O_NONBLOCK`/`O_CLOEXEC` 语义；保留 `g_fd_lock -> g_pipe_lock` 锁序。
- 语义按 Linux man-pages 核对：dup2/dup3 目标越界为 `EBADF`，F_DUPFD `arg` 越界/负数为 `EINVAL`、无空号为 `EMFILE`（`dup(2)`、`F_DUPFD(2const)`）。未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `5206e022` 干净 `git archive HEAD` 副本 `/tmp/hepu-nofile-verify` 应用补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,400 B（md5 `641c9fb921d281df224573ff761577d8`）；用户态 `rc=0`、3 warnings；gnu-efi/hepboot UEFI 均 `rc=0`。
- 临时探针 `nofile_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）在 QEMU/OVMF 1024MB SMP2 `-nic none` 执行 36 项检查，`[NOFILE] RESULT: PASS`、退出码 0、0 fault：
  - `cur=5`：pipe 得 fd 3/4，槽满后再次 pipe 失败且 fds 未被改写；`cur=4`：pipe 失败（只剩一个槽），open 得 fd 3、第二次 open 失败；
  - `cur=6`：pipe 占 3/4 后 dup 得 5，再 dup/F_DUPFD 均 `EMFILE(-24)`；`F_DUPFD` `arg=6`/`-1` 均 `EINVAL(-22)`；`cur=7` 下 `F_DUPFD(arg=4)` 正确取最小空号 6 且不覆盖 fd 4；
  - `cur=6`：`dup2(fd,6)`/`dup3(fd,6,0)` 均 `EBADF(-9)` 且 fd 6 保持未用；`dup2(fd,5)` 成功；`dup2(fd,fd)` no-op 返回 fd；`dup3(fd,fd,0)` `EINVAL`；
  - `cur=5`：`pipe2(O_NONBLOCK|O_CLOEXEC)` 得 fd<5 且 `F_GETFL` 的 `O_NONBLOCK` 与 `FD_CLOEXEC` 保持。
- 负向对照：同一探针在恢复 `HEAD` 版 `syscall64_full.c` 的对照内核（md5 `0b146430e2a23cc1d7719445832bf578`）上 14 项 FAIL、`[NOFILE] RESULT: FAIL count=14`，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本。
- `run_probe.py`：QEMU/OVMF SMP2 启动、串口登录并执行 `/bin/nofile_probe.elf` 的取证脚本（`NOFILE_IMGDIR`/`NOFILE_RUN`/`NOFILE_EXPECT` 控制）。
- `nofile_probe.c`：用户态 RLIMIT_NOFILE/pipe/dup 探针源码（临时夹具，未纳入产品代码）。
- `syscall64-nofile-fix.diff`：`HEAD` 到修复版本的 `syscall64_full.c` 差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-FS-NOFILE-01` 已关闭（P3）；修复过程中发现 `socket64.c` 的 `alloc_sock()` 仍在 256..1023 高号段无锁无视 `RLIMIT_NOFILE` 分配 socket fd（默认上限 2048 掩盖），未在本次改动范围内顺手修改，已按规则登记为 `OPEN-FS-NOFILE-SOCK-01`（P3）并记入 `ROADMAP.md`。
- 验证仅覆盖 64 位内核 SMP2 QEMU/OVMF、本探针路径；未跑 32 位内核、未上真机、未 push；主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
