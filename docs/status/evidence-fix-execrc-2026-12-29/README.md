---
title: 关闭 OPEN-EXEC-RC-01 证据（64 位 exec 返回码按调用帧回传）
status: active
updated: 2026-12-29
owner: quality
---

# OPEN-EXEC-RC-01 关闭证据（2026-12-29）

## 结论与根因

`OPEN-EXEC-RC-01` 登记时存在 `s_uproc_last_pid[cpu]` 每核静态槽：外层同步 exec 返回前，若同核另一个 exec（如 `logd`）覆盖该槽，外层 `[UPROC] exec ... rc=` 会读到别的进程 pid。当前源码已在 `7d7f5273`（2026-12-16 P0-1 用户态返回上下文修复）改为 `uproc_exec_impl()` 直接 `return pid;`，并让 `hepu_exec_env()` 直接使用局部返回值，不再读取静态槽；残留的 `s_uproc_last_pid[16]` 只剩一次写入、无任何读取，旧注释仍描述已失效的静态槽方案。

## 修改

- 删除 `kernel/arch/x86_64/user_process.c` 中已无读取方的 `s_uproc_last_pid[16]`、写入语句及对应旧注释；行为保持 `uproc_exec_impl()` 返回建槽 pid（成功 >0，失败 `HEPU_E_*`）。
- 同步状态/设计文档，关闭 `OPEN-EXEC-RC-01`。

## 验证

| 检查 | 结果 | 证据 |
|---|---|---|
| 干净 `git archive HEAD` 副本 + 新 `user_process.c` 构建 64 位内核 | rc=0，`hepu-kernel64.bin` 1,067,064 B，sha256 `66aedf6926b06eb9f10098f130c77e80aba6cb7cea5da3c7b101d4b7e11bf35c` | `clean-build.log`、`kernel-sha256.txt` |
| 全新 256MB 镜像 QEMU/OVMF `gate64.py --mode shell --smp 2` | `GATE64-SHELL smp=2: PASS`；串口 0 fault | `gate64-shell-smp2.txt`、`serial-shell-smp2.txt` |
| 嵌套同步 exec 返回码 | 外层 `shell.elf` PID=101 内层执行 `hello.elf` PID=102：内层 `[UPROC] exec path=/bin/hello.elf rc=102`，回到外层 `[UPROC] exec path=/bin/shell.elf rc=101`，未被内层 pid 覆盖；全部 65 条 exec/created 记录无错配 | `exec-rc-lines.txt` |

## 边界

- 验证场景为全新镜像 SMP2 内核 shell 的同步嵌套用户 shell 链路（`shell.elf` → `hello.elf`），未单独复刻 2026-12-27 桌面终端里 `edit` 与 `logd` 并发时序；但当前实现已无任何跨 exec 共享的返回槽，返回值来自本次调用帧局部 `pid`，不存在同核静态槽覆盖路径。
- 未修改 syscall ABI、用户态程序或 WIP 中的 `syscall64_full.c`。