---
title: "修复证据：OPEN-FS-NOFILE-SOCK-01 socket64 高号段 fd 受 RLIMIT_NOFILE 约束（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/socket64.c
---

# 修复证据：`OPEN-FS-NOFILE-SOCK-01`（P3，socket64 分配绕过 RLIMIT_NOFILE）

## 1. 问题与根因

- `HEAD` 中 `kernel/arch/x86_64/socket64.c` 的 `alloc_sock()` 固定从 256..1023（768 个号）找空号，不读取 `user_process_nofile_cur()`；`socket()/socketpair()/accept/loopback connect` 都经它分配 socket fd。
- 后果：进程 `prlimit(RLIMIT_NOFILE, cur=4)` 后 `socket()` 仍返回 fd 256+，`socketpair()` 仍能成功；默认 `cur=2048` 掩盖该问题。分配失败时 `socket()`/`socketpair()` 统一返回 `EAGAIN(-11)` 而非 `EMFILE(-24)`。
- 未修对照 QEMU/OVMF 实测 6 项失败：`cur=4` 下 socket 返回 257、socketpair 成功；`cur=257` 下首个 socket 返回 260（非 256）且第二个返回 261；`cur=300` 循环出现 fd≥300，第 45 个返回 301；见 `serial-prefix.txt`。

## 2. 修复内容

仅修改 `kernel/arch/x86_64/socket64.c`（产品差异见 `socket64-nofile-fix.diff`）：

- 新增 `sock64_nofile_limit()`：取 `user_process_nofile_cur()` 并夹到 1024（`FD_SETSIZE` 上限）。
- `alloc_sock()` 拆为 `alloc_sock_ex(..., int *limit_hit)`：扫描范围从固定 768 改为 `range = limit - 256`，候选取模也按 `range`；`limit <= 256` 或无可用号时置 `limit_hit=1`；表内 `g_socks` 无槽位时保持 `limit_hit=0`。`alloc_sock()` 保留为 `limit_hit=NULL` 包装，原循环/accept 路径的扫描同样被限制。
- `socket64_socket()` 与 `socket64_socketpair()` 改用 `alloc_sock_ex`：因限制/范围内号耗尽返回 `SOCK64_EMFILE(-24)`，仅内部表满返回 `SOCK64_EAGAIN(-11)`；`socketpair` 两个端点分别记录 `limit_hit`，任一受限则释放已分配端点并返回 `EMFILE`。
- 默认 `cur=2048` 行为不变（仍完整使用 256..1023）；未改 fd 号段设计、未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `299bbd14` 干净 `git archive HEAD` 副本 `/tmp/hepu-socknofile-verify` 应用补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,528 B（md5 `cf28a3ef9328c9a8048436784d293dbd`）；用户态 `rc=0`、3 warnings；gnu-efi/hepboot UEFI 均 `rc=0`。
- 临时探针 `sock_nofile_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）QEMU/OVMF 1024MB SMP2 `-nic none` 13 项检查全部通过，`[SNOFILE] RESULT: PASS`、退出码 0、0 fault：
  - 默认 `cur=2048` 下 socket fd 落在 256..1023；
  - `cur=4` 下 `socket()`、`socketpair(AF_UNIX, SOCK_STREAM)` 均返回 `EMFILE(-24)`；
  - `cur=257` 下首个 socket 返回 256、第二个返回 `EMFILE(-24)`；
  - `cur=300` 下连续 44 个 socket 返回 256..299，第 45 个返回 `EMFILE(-24)`。
- 负向对照：同一探针在恢复 `HEAD` 版 `socket64.c` 的对照内核（md5 `6ebf2e518fa471459085001a6be8fe5b`）上 6 项 FAIL、`[SNOFILE] RESULT: FAIL count=6`，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本。
- `run_probe.py`：QEMU/OVMF SMP2 启动、串口登录并执行 `/bin/sock_nofile_probe.elf` 的取证脚本（`SNOFILE_IMGDIR`/`SNOFILE_RUN`/`SNOFILE_EXPECT` 控制）。
- `sock_nofile_probe.c`：用户态 socket NOFILE 探针源码（临时夹具，未纳入产品代码）。
- `socket64-nofile-fix.diff`：`HEAD` 到修复版本的 `socket64.c` 差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-FS-NOFILE-SOCK-01` 已关闭（P3）；2026-12-28 分区实际余 0 个 P1/P2 + 11 个 P3（当时“12”沿用了含已关闭 `OPEN-HYG-STR-01` 的旧计数；后续见 `evidence-fix-static-2026-12-29/README.md` 校正）。
- 验证仅覆盖 64 位内核 QEMU/OVMF SMP2、`socket()`/`socketpair()` 失败与边界用例；未跑 32 位内核、未跑 accept/loopback 低限额回归、未上真机、未 push。边界：`socket64` 是全局 fd 号段（非每进程独立），`accept`/loopback 内部 `alloc_sock()` 在低限额下会因 `limit_hit` 以现有 `EAGAIN` 失败（不再突破限制，但错误码未统一为 `EMFILE`）。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
