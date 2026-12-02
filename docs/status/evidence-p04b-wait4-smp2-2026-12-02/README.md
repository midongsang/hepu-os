# P0-4b：SMP2 同核阻塞 wait4 收口（SYS-03）

日期：2026-12-02
状态：**PASS**（单次全量门禁整体 `GATE64: PASS`）
镜像：`/tmp/hepu64_p04b_v24.img`
构建目录：`/tmp/hepu64_p04b_v24_build`

## 结论

`forktest`、`wait4_test`、`sig_test` 在 UP 与 SMP2 文本 shell 均真实跑通；
SMP2 桌面同时 PASS。阻塞 `wait4` 不再依赖“子进程恰好先被调度”的时序，
父进程在 BSP 上直接切到同核子进程，子进程退出时切回父上下文。

原始全量输出见 [`gate64-full.txt`](gate64-full.txt)：

```
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

关键串口断言行：

```
=== fork test start ===
PARENT: waitpid returned pid=4, status=7
WAITPID: OK - child exit code 7 received
=== fork test done ===
[WAIT4] RESULT: PASS
```

- UP 原始串口：[`serial-shell-up.txt`](serial-shell-up.txt)
- SMP2 原始串口（全量门禁同一次）：[`serial-shell-smp2.txt`](serial-shell-smp2.txt)
- SMP2 单独复跑原始串口（v23 中间版本，仅作对照）：[`serial-shell-smp2-clean.txt`](serial-shell-smp2-clean.txt)
- SMP2 桌面串口：[`desktop-smp2.ser`](desktop-smp2.ser)

`gate-shell-up.txt` / `gate-shell-smp2.txt` / `gate-desktop-smp2.txt` 是 v16
三次独立门禁的早期证据，保留作对照；最终验收以本目录的 v24 单次全量为准。

## 实现要点

1. **中断 EOI 前置**：timer `0x40` 先 `apic64_timer_eoi()`，HPET `0x42`
   先 `hpet64_tick_handler()` + EOI，IPI `0x50` 先 EOI，再进入可能发生
   `context_switch` 的调度函数。否则 handler 切走后 EOI 永远不执行，AP
   tick 冻结。
2. **IPI 先应答**：`smp_ipi_handler` 在分发 TLB/RESCHEDULE/STOP 前清
   `pending` 并递增 `ack`，`smp_ipi_wait_ack` 不再因 handler 切走而超时。
3. **AP idle 切回开中断**：`process64_schedule` 切到每核 idle 前 `sti`，
   避免从定时器/系统调用带 IF=0 进入 `hlt` 后永久停机。
4. **BSP 直切同核子进程**：`process64_up_wait_switch` 复制父内核栈到
   `g_up_wait_stack`，保存/切换 `gs:0x00`、`gs:0x08`，再
   `context_switch_64` 到子进程；子进程 `exit` 时
   `process64_fork_exit_to_scheduler` 恢复父栈槽并切回 `g_up_wait_ctx`。
5. **父 current 槽还原**：直切前记录本核 `per_cpu_current_idx/pid`，父恢复
   后还原。否则父进程会以已回收子进程槽作为 current，tick 把父上下文存进
   错误槽，表现为 `wait4` 返回后下一次系统调用落到 `rip=0`。
6. **直切窗口 tick 让路**：`smp_timer_tick`、IRQ0 的
   `uthread_timer_tick`、timer `0x40/0x42` 的 `uthread_timer_tick` 在
   `process64_direct_wait_active(cpu)` 为真时跳过调度/轮转。特别是
   `0x40/0x42` 路径此前漏了这道门，父进程恢复后可能带着子进程的用户栈
   返回，实测 `rip=0`。
7. **子进程入队叫醒目标核**：`process64_enqueue_pid` 在子进程被分配到另一
   颗核时发 `IPI_MSG_RESCHEDULE`，避免 AP 在 idle 中永远看不到新 READY
   子进程。
8. **测试 harness 稳定性**：串口 `send()` 改为按已发送偏移续传、最多重试
   10s；HMP 用户 shell按键间隔从 0.04s 调到 0.12s，避免 `pid` 被敲成
   `pidd` 的输入竞态。

## 失败方向（已排除，勿重复）

- 只把同核 READY 子进程迁到 AP + `smp_ipi_send`：IPI 槽 pending 时返回
  -1，AP 不调度。
- SMP2 直接 `context_switch` 但不复制父内核栈：子进程退出后父栈被
  `0xDEADBEEFCAFEBABE` 覆盖，GPF。
- 只切 `gs:0x00` 到子进程栈、不让 tick 让路：`uthread_timer_tick` 在子
  进程栈上 PF。
- EOI 放在 `context_switch` 之后：AP tick 冻结（`t1` 不再增长）。
- 切 idle 前不 `sti`：`hlt` 永久停机。

## 已知边界

- `SYS-06` 仍开放：fork 子进程借用父 `user_process` 槽，`getpid()` 返回父
  PID，父进程向子进程发信号不会形成 pending；P0-4b 只验证 self-kill。
- `sigprocmask` 仍为 ENOSYS。
- TLS 1.2 完整握手/加密 GET 的运行证据仍未随仓库保留，只有 ServerHello
  探针；不能据此宣称完整 E2E。
- 本轮提交只在本地，GitHub 远端无凭据，未推送。
- 测试环境注意：曾有一个 v15 desktop QEMU 残留 22 分钟抢占 CPU，造成
  串口 `TimeoutError`、启动卡在 `KSVC beat alive` 等假失败；跑门禁前应
  `ps` 确认无残留 QEMU。
