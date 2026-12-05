# SYS-04b sa_mask 证据（2026-12-05）

## 范围

`sigaction` 不再丢弃 `sa_mask`，handler 期间的屏蔽与恢复走完整闭环：

| 路径 | 行为 |
|---|---|
| `sys_sigaction` | 保存 `sa_mask`（Linux sigset 位 n 对应信号 n+1，转成内核位图） |
| 投递 | handler 的屏蔽字 = 原进程屏蔽字 ∪ `sa_mask` ∪ 当前信号；SIGKILL/SIGSTOP 始终不屏蔽 |
| `rt_sigreturn` | 从 `hepu_sigframe64_t.sigmask[0]` 恢复进入 handler 前的旧屏蔽字 |
| 嵌套 | 每个信号帧各自保存旧屏蔽字，内层返回不覆盖外层 |
| 回读/继承 | `sigaction(oldact)` 返回保存的 `sa_mask`；fork 子进程复制 |

实现位于 `kernel/arch/x86_64/user_process.c` 的信号投递与
`kernel/arch/x86_64/syscall64_full.c` 的 `sys_sigaction`。

## 边界

1. 内核信号位图只覆盖 1..31；Linux 128 字节 `sa_mask` 的高半部分（信号 32+）忽略。
2. `sa_mask` 里的 SIGKILL/SIGSTOP 被静默丢弃，不能屏蔽。
3. 当前没有 `SA_NODEFER`：投递时总是把当前信号加入屏蔽字。
4. 信号帧仍是 280 字节原生 ABI，`sigmask[0]` 只存一个 64 位内核位图；
   不伪装成 Linux 的 128 字节完整 sigset。

## 验证

- `user/apps/sys04b_test.c`：67 项断言；新增 8 项覆盖 `sa_mask` 安装/回读、
  handler 期间屏蔽、handler 内自投递 SIGUSR2、嵌套后两次投递、屏蔽字恢复。
- shell UP/SMP2 串口均 `[SYS04B] RESULT: PASS`（67 项）。
- 全量 `tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- 双架构 `tools/gate.sh`：`GATE: PASS`。

## 产物

- `gate64.log`：64 位门禁输出。
- `gate-full.log`：双架构全量门禁输出。
- `serial-up.txt` / `serial-smp2.txt`：shell UP/SMP2 完整串口。
- `desktop-smp2.ser`：桌面 SMP2 串口。
- `sha256.txt`：默认内核与 `sys04b_test.elf` 哈希；gate 镜像每次重建，不记录固定哈希。
