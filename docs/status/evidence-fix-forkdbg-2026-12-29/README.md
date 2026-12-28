---
title: "修复证据：OPEN-HYG-DEBUG-01 sys_fork 调试日志与用户栈转储（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-HYG-DEBUG-01`（P3，`sys_fork` 无条件打印 FORKDBG 与用户栈）

## 1. 问题与根因

- `HEAD` 的 `sys_fork()` 每次调用无条件向 VGA/串口打印 `[SYSCALL] fork() called`，并读取用户栈前 8 个 qword 打印 `[FORKDBG] cpu/pcpu/retrip/ursp/w0..w7`，随后还打印 `[FORKDBG] proc_pml4/cr3`、`[SYSCALL] fork: cloned user address space` 和 `[SYSCALL] fork() created child pid`。
- 根因是调试期取证残留：既泄漏最多 64 字节用户栈内容和内核/进程地址，也拖慢所有 fork 密集路径。
- 未修对照 QEMU/OVMF SMP2 实测同一 fork 探针：探针功能本身 `RESULT: PASS`，但串口出现全部 4 类调试噪声 `[FORKDBG]`、`[SYSCALL] fork() called`、`[SYSCALL] fork: cloned`、`[SYSCALL] fork() created child pid`，见 `serial-prefix.txt`。

## 2. 修复内容

- `kernel/arch/x86_64/syscall64_full.c` 的 `sys_fork()`：用 `#ifdef HEPU_DEBUG_FORK` 门控上述 5 处 fork 调试输出（`[SYSCALL] fork() called`、用户栈 8 qword 转储段、`[FORKDBG] proc_pml4/cr3`、`[SYSCALL] fork: cloned user address space`、`[SYSCALL] fork() created child pid`）；默认构建不定义 `HEPU_DEBUG_FORK`，因此默认内核不输出这些日志。
- 保留 `[SYSCALL] fork() failed` 错误摘要，以及 `[ASPACE]`/`[PROC64]`/`[USER64]`/`[FORKTRAMP]` 等通用启动/调度日志；未改 fork 逻辑、地址空间克隆、子进程创建与调度同步。
- 残留检查：`git grep` 确认 kernel/tools 内唯一其他命中为 `tools/perf_smp_probe.py:235` 解析 `[FORKDBG] cpu=`；默认关闭后该性能探针只有在显式 `-DHEPU_DEBUG_FORK` 构建的内核上才能取到该行，属预期边界。
- 未触碰主工作区未提交的 drvupd WIP。

## 3. 验证

- 基线 `280a6a0b` 干净 `git archive HEAD` 副本 `/tmp/hepu-forkdbg-verify` 应用门控：64 位内核 `make clean && make -j2` 干净构建 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,656 B（md5 `df874c969ef513e6cc78702846063c70`）；用户态/gnu-efi/hepboot UEFI 构建 `rc=0`。
- 临时探针 `forkdbg_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）：pipe+fork，子进程写 `0x5A` 并 `exit(7)`，父进程校验 pipe 字节与 `waitpid` 状态 `(st>>8)==7`，输出 `[FORK] child sync ok` / `[FORK-PROBE] RESULT: PASS`。
- QEMU/OVMF 1024MB SMP2 `-nic none` 修复版：`[FORK-PROBE] RESULT: PASS`、退出码 0、0 fault，串口 `debug_noise=[]`（上述 4 类门控调试行均未出现）；通用 `[ASPACE]`/`[PROC64]`/`[USER64]`/`[FORKTRAMP]` 日志仍在。
- 负向对照：同一探针在干净重建 `HEAD` 源码对照内核（md5 `df3ee472a75570421d18f2118ab425e5`）上探针同样 PASS，但串口检出门控前 4 类调试噪声（`len(noise)==4`）、0 fault，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（CR/控制字符已清洗为 `?`）。
- `run_probe.py`：QEMU/OVMF SMP2 启动并执行 `/bin/forkdbg_probe.elf` 的取证脚本（`FORK_IMGDIR`/`FORK_RUN`/`FORK_EXPECT` 控制）。
- `forkdbg_probe.c`：用户态 pipe+fork 同步探针源码（临时夹具，未纳入产品代码）。
- `forkdbg-fix.diff`：`HEAD` 到修复版本的单文件差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-HYG-DEBUG-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 8 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证仅覆盖 64 位内核 QEMU/OVMF SMP2 的单子进程 fork 探针与默认构建；未测试显式 `-DHEPU_DEBUG_FORK` 构建、32 位内核/真机/未 push。
- `tools/perf_smp_probe.py` 的 `[FORKDBG] cpu=` 采集依赖显式 `-DHEPU_DEBUG_FORK` 编译开关；默认内核不再提供该调试行。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
