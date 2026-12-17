# P0-4 / OPEN-M2-08-03：卸载后线程 RIP 防护（LP_NUM_THREADS=1）

日期：2026-12-17

## 问题

旧证据 `gate10b` 中，`LP_NUM_THREADS=1` 的 glxprobe 清理阶段偶发用户态 #PF：
`vector=0xE error=0x14 rip=0x65DC03B3`，该地址位于已 `dlclose`/`munmap` 的
`swrast_dri.so`，PTE=0；调度器把保存的 worker 线程上下文重新恢复到用户态后
在已解除映射的代码页取指。

## 修复

`kernel/arch/x86_64/uthread64.c`：
- 新增 `ut_rip_mapped()`：用 `user_process_current_pml4()` +
  `vmm64_page_present()` 检查线程保存 RIP 所在页是否仍映射。
- `uthread_timer_tick()` 轮转前摘除保存 RIP 已失效的线程槽（不再恢复）。
- `uthread_apply_redirect()` 切换前同样校验目标线程 RIP，失效则另选同 owner
  的 READY 线程。
- 摘除时打印 `[UTHREAD] drop unmapped tid=... rip=...`（前 4 次）。

## 验收

真实 QEMU 启动，Xorg + `LP_NUM_THREADS=1 /bin/glxprobe_lp1`（60 帧 +
cleanup + `_exit(0)`，跳过 Mesa 10.3.2 `XCloseDisplay` barrier 除零）4 轮：

- `[LP1-GATE] iter 1..4 glxprobe_lp1_rc=0`
- `[LP1-GATE] 4x done`
- `[USER64] ... terminated by exception` = 0、`PANIC` = 0、`vector=0xE error=0x14` = 0

原始串口日志：`serial_lp1_4x.txt`；门禁脚本：`tools/probes/glx_lp1_gate.sh`；
探针：`tools/probes/glxprobe_lp1.c`。

## 边界与尝试记录

- 原 #PF 为偶发，本轮 4 连未触发该故障；修复是机制层防护（失效 RIP 永不
  恢复用户态），非概率统计证明。
- 曾尝试实现同 owner 线程的 FUTEX_WAIT 真阻塞（保存 syscall 帧 + 重定向）。
  LP=1 探针可跑通，但在 SMP2 Xorg 启动阶段出现动态链接器用户态崩溃
  （`vector=0xE rip=0x60012F28`），且线程唤醒/跨核状态不完整；该方案已回退，
  未提交。后续若重做需先补齐每线程状态机与跨核保护。
- `LP_NUM_THREADS=1` 下调用 `XCloseDisplay` 仍会触发 Mesa 10.3.2 barrier
  除零（已知边界）；探针仍用 `_exit(0)` 跳过。
