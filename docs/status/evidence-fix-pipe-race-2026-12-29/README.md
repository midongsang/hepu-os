---
title: "修复证据：OPEN-FS-PIPE-RACE-01 sys_pipe_ex 共享管道槽/fd 分配未持锁（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# 修复证据：`OPEN-FS-PIPE-RACE-01`（P2，SMP 并发 pipe/pipe2 无锁相撞）

## 1. 问题与根因

- `HEAD` 中 `sys_pipe_ex()` 直接扫描全局 `g_pipes[MAX_PIPES]` 与当前进程 `sys_files_tbl[ti]` 的 fd 表，随后写 `used/head/tail/readers/writers` 和 fd 表项，全程未取 `g_fd_lock` / `g_pipe_lock`；同文件其他管道路径（read/write/close/dup/fork）均按原有锁协议持锁，`fs_fd_alloc()` 在 `g_fd_lock` 下登记 fd。
- 两核同时进入 `sys_pipe_ex` 时可选中同一 `g_pipes` 槽，后写者重置 ring/refcount，两个进程的 fd 指向同一管道；同进程两线程也可能选中同一对 fd。后果是管道数据串流/跨进程泄漏、refcount 失配提前回收与 fd 表覆盖。
- 未修对照 QEMU/OVMF 实测：同一压力探针在 SMP2 下子进程 `pid=5/pidx=7` 退出码 `3`（写入/读回字节不一致），父进程打印 `[PIPE-RACE] FAIL child stress` 并退出 7，复现共享槽竞争，见 `serial-prefix.txt`。

## 2. 修复内容

仅修改 `kernel/arch/x86_64/syscall64_full.c`（产品改动见 `syscall64-pipe-fix.diff`）：

- `pipe_t` 增加 `uint32_t gen`（每次槽位分配递增，跳过 0），新增 `static uint32_t g_pipe_gen`。
- 新增 `pipe_rollback_pair(ti, rfd, wfd, pslot, gen)`：按统一锁序 `g_fd_lock -> g_pipe_lock`（经 `fd_release_desc_locked`）二次加锁回滚；仅释放 fd 表项仍 `used && is_pipe && pipe_buf==pslot` 且槽位 `used && gen==gen` 的 fd，避免并发 close/槽位复用后误清新对象。
- `sys_pipe_ex()`：校验 flags 后取 `ti=fd_table_index()`；在 `g_fd_lock` + `g_pipe_lock` 同一临界区内查找空管道槽与两个空 fd（从 `FS_FD_STDIO_RESERVED=3` 起），不足则反序解锁返回 `-1`；初始化 `g_pipes[pslot]`（used/gen/head/tail/readers/writers）与两个 fd 的全部字段（含 `path[0]=0`），再按锁序释放；`copy_to_user` 留在锁外，失败调 `pipe_rollback_pair` 后返回 `-1`。
- 保持既有接口、flags 语义（`O_NONBLOCK`/`O_CLOEXEC`）与 fd 范围不变；未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `03188a2b` 干净 `git archive HEAD` 副本 `/tmp/hepu-pipe-verify` 应用同一补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,144 B（md5 `00b6864c1fe28bca721660409f88253f`）；用户态 `rc=0`、3 warnings；gnu-efi/hepboot UEFI 均 `rc=0`。
- 并发夹具 `pipe_race_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）：
  - 先对非法用户指针连续 16 次调用 `SYS_PIPE`（`MAX_PIPES=8`），全部返回 `-1`，随后正常 `pipe2(O_NONBLOCK|O_CLOEXEC)` 创建与一字节读写成功，确认 `copy_to_user` 失败回滚未泄漏槽位/fd。
  - 通过屏障管道同步释放 2 个子进程 + 父进程，三者在 SMP2 上并发各做 2500 次 `pipe2(O_NONBLOCK|O_CLOEXEC)` 创建→写入 16 字节唯一序列→读回逐字节比对→关闭（共 7500 次）；串口 `[FORKDBG] cpu=0x0` 与 `[FORKTRAMP] cpu=0x1` 表明父子分布两核。
  - 修复镜像实测：两子进程退出码均为 0，父进程输出 `[PIPE-RACE] RESULT: PASS`，串口 0 次 `PANIC/STACK SMASH/EXCEPTION`，见 `serial-fix.txt`。
- 负向对照：同一 `pipe_race_probe.elf` 放入恢复 `HEAD` 版 `syscall64_full.c` 的对照内核（md5 `c4d841b0265bf0cbe416b690a1982651`），子进程以退出码 3（数据不一致）失败，父进程输出 `[PIPE-RACE] FAIL child stress`，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（控制字符已转可读 `?`）。
- `run_probe.py`：QEMU/OVMF SMP2 启动、串口登录并执行 `/bin/pipe_race_probe.elf` 的取证脚本（`PIPE_IMGDIR`/`PIPE_RUN`/`PIPE_EXPECT` 控制）。
- `pipe_race_probe.c`：用户态并发压力探针源码（临时夹具，未纳入产品代码）。
- `syscall64-pipe-fix.diff`：`HEAD` 到修复版本的 `syscall64_full.c` 差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-FS-PIPE-RACE-01` 已关闭（P2）；当前 2026-12-28 分区新增开放项余 0 个 P1/P2 + 12 个 P3。
- 验证仅覆盖 64 位 64 位内核 SMP2 QEMU/OVMF、单进程/两子进程+父进程并发 `pipe2` 与非法指针回滚；未跑 32 位内核、未上真机、未 push；未覆盖同进程多线程并发 `pipe` 的专门探针（锁协议已统一，线程共享 fd 表同受 `g_fd_lock` 保护）。
- 主工作区 `syscall64_full.c` 仍保留用户未提交的 drvupd WIP；本次提交仅暂存 `HEAD+管道修复` 的文件内容，WIP 继续留在工作区未提交。
