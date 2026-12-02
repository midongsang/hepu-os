# P0-4b 信号返回闭环证据（2026-12-02）

## 范围

- `rt_sigreturn` 用户 `sigcontext` / `sa_restorer` 闭环。
- SMP2 同核阻塞 `wait4` 调度：本证据只覆盖信号；`SYS-03` 随后在同一 P0-4b 收口，证据见 `docs/status/evidence-p04b-wait4-smp2-2026-12-02/`。

## 实现

- `kernel/arch/x86_64/include/hepu_sig64.h` 定义 `hepu_sigframe64_t`，35 个 `uint64_t`，280 字节：
  `pretcode` + 15 个通用寄存器 + `rip/rsp/rflags` + `sigmask[16]`。
- 信号状态挂在 `user_process_t`（`user_process.c`），不再挂在调度器 `process_t`：
  `signal_handlers[32]`、`signal_restorers[32]`、`pending_signals`、`sigreturn_valid`、`sigreturn_frame`。
  旧实现把状态写进 `process_t`，而 ELF 用户进程根本不在这张表里，`sigaction`/`kill` 实际从未生效。
- `sys_sigaction` 保存 `sa_restorer` 并校验 handler/restorer 用户地址；`SA_RESTORER=0x04000000` 回填到 `oldact`。
- 投递时在用户栈构造完整帧，`pretcode=sa_restorer`，用户 RSP 改为帧基址；handler `ret` 弹出 `pretcode` 后进入 restorer。
- `sys_rt_sigreturn` 从 `user_rsp - 8` 读帧，校验 `rip/rsp/rflags`，再交给 `user_process_deliver_signals` 在 sysret 前写回内核栈槽。
- 新增 `user/apps/sig_test.c`：`sigaction(SIGUSR1, handler, restorer)` → `kill(getpid(), SIGUSR1)`，验证 handler 执行两次并正常返回。

## 门禁

`HEPU_GATE_IMG=/tmp/hepu64_p04b_final.img HEPU_GATE_BUILD=/tmp/hepu64_p04b_final_build HEPU_GATE_RUNDIR=/tmp/hepu64_p04b_final_run bash tools/gate64.sh`

结果：

- `GATE64-SHELL smp=1: PASS`
- `GATE64-SHELL smp=2: PASS`
- `GATE64-DESKTOP smp=2: PASS`
- `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`

`tools/regress/gate64.py` 在两条 shell 路径都断言 `[SIG] RESULT: PASS`。

原始串口：

- [`sig-smp1-serial.txt`](sig-smp1-serial.txt)：UP 路径，两次 `delivered to handler` / `restored user context`，计数 1→2。
- [`sig-smp2-serial.txt`](sig-smp2-serial.txt)：SMP2 路径，同样两次投递与恢复，计数 1→2。

## 已知边界

- `sigprocmask` 仍明确 `ENOSYS`；没有进程级信号屏蔽字。
- 信号只支持 1–31，SIGKILL/SIGTERM 仍走直接终止；`SIG_DFL/SIG_IGN` 只记录不执行默认动作。
- fork 子进程借用父 `user_process` 槽，`getpid()` 返回父 PID；本探针只验证 self-kill，**未验证 parent→child 信号**，见 `SYS-06`。
- `wait4` SMP2 同核：本目录的 `gate64.txt` 是信号提交时的快照，当时 `SYS-03` 仍开放；后续收口见 `docs/status/evidence-p04b-wait4-smp2-2026-12-02/`，不要把旧快照当成当前状态。
