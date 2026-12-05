---
title: OPEN-06 residentd 同 boot 重启修复证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 同 boot 重启修复

## 结论

`residentd` 已不再受“本 boot 只能启停一次”限制。`service start` → `stop` → `start` → `stop` 在同一 boot 内连续 5 次通过：第二次 start 重新创建内核线程（pid=4 → 5）、重新 exec 用户 ELF（PID 100 复用 slot 0），`active healthy`、tick、跨核停止和 shell 存活均正常。

本次修复两个叠加的根因：

1. **新地址空间逐页 TLB shootdown 等 IPI ACK**：`create_user_page_table_ex()` 为新用户进程映射 1MB 栈（256 页）、代码页和 vDSO，每页都走 `vmm64_map_page()` 的 `VMM_FLUSH_OTHERS`。BSP 在 shell 串口轮询中保持 IF=0，AP 每页都等满 `smp_ipi_wait_ack` 的 20M 次 `pause`，表现为 `[ELF64] ELF loaded successfully` 后长时间无输出。新增 `vmm64_map_page_local()` / `vmm64_map_page_impl(..., flush_others=0)`，新地址空间尚未装入任何 CR3 时不发跨核 shootdown，只做本核 `invlpg`。
2. **跨核 kill 只在用户态 IRQ 截获，sleep 中的 daemon 收不到**：`resident` 每 1s 调用 `SYS_SLEEP`，`sys_sleep` 用 `sti; hlt; cli` 在内核态睡眠；`kill_requested` 的 IRQ 检查要求 `CS&3==3`，所以 stop 的 kill 请求可能一直不被处理。`svc_resident_stop` 又只按名字等待，`services_stop` 忽略 stop_func 返回值，导致“服务已 inactive”但旧用户槽仍 active；紧接着 start 分配到 slot 1，在 `[USER64] Switching to user process ...` 后触发 stack smash。修复为：
   - `sys_sleep` 每次 `hlt` 醒来检查 `user_process_kill_pending()`，命中则走 `user_exit_to_kernel()` → `user_return_trampoline` → `user_return_cleanup`，释放用户槽并返回 `hepu_exec`。
   - `svc_resident_stop` 按 PID 等 `active` 清零，不只等名字消失；超时返回 `-7`。
   - `services_stop` 传播 stop_func 非 0 返回值，置 `SERVICE_FAILED` / `HEALTH_FAILED`，不再把失败 stop 包装成 inactive。

## 实测

连续 5 次 `--mode lifecycle` 均 PASS，节选第 5 次：

```text
service start residentd
[PROC64] Created process: residentd (pid=4, prio=2)
[RESIDENT] spawn pid=0x4 cpu=0x1
[USER64] Created ELF user process /bin/resident.elf (PID=100, ...)
[RESIDENT] start
[SVC] start residentd: ok (rc=0)

service stop residentd
[USER64] Cross-CPU kill requested for PID 0x64 (owner=0x1)
[USER64] User process exiting, returning to kernel...
[USER64] Terminated unresponsive process PID 0x64
[USER64] Returned to kernel from user mode
[UPROC] exec path=/bin/resident.elf rc=100
[SVC] stop residentd: ok (rc=0)

service status residentd
residentd  inactive  unknown  enabled=1 restarts=0 pid=0

service start residentd
[PROC64] Created process: residentd (pid=5, prio=2)
[UPROC] pid=100 slot=0 active=1
[RESIDENT] start
residentd  active  healthy  enabled=1 restarts=0 pid=5

service stop residentd
[USER64] Terminated unresponsive process PID 0x64
residentd  inactive  unknown  enabled=1 restarts=0 pid=0
shell-alive
```

桌面并发与 SMP1 拒绝仍通过：

- `--mode desktop --smp 2`：`[DESKTOP64] Desktop running with mouse support`、`gui active healthy`、`logd` 消费 16 条事件并写日志，AP `[RESIDENT] tick` 持续。
- `--mode refuse --smp 1`：`service start residentd` 返回 `code=-3`，shell 存活。

## 明确边界

- `residentd` 仍是手动启动的 ticker 探针，不是业务 daemon；无自动启动、无崩溃自动恢复，`restart_on_failure=0`。
- `start` 返回 healthy 只表示内核线程已建槽、用户进程已切 CR3，不表示用户 ELF 已执行第一条指令或首个 tick 已输出。
- `stop` 的 kill 检查已覆盖 `sys_sleep` 的 hlt 窗口；CPU 密集、不进入 sleep 的用户 daemon 仍依赖用户态 IRQ 截获，通用跨核终止（IPI/锁/任意阻塞态）未设计。
- `stop` 失败现在返回 `-7` 且服务置 `FAILED`，这是有意的诚实语义；不再返回成功。
- 未验证 >2 CPU、fork/clone/信号并发、swap 压力下的重复重启。
- `services_stop` 的返回值传播影响所有带 stop_func 的服务；本轮只实测 residentd、desktop 场景，heartbeat/audio/network/gui 的 stop 语义未逐一压测。

## 回归

- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- `bash tools/gate_p15.sh`：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 内核 bin 1,345,880 字节 / 64 位分区上限 1,376,256 字节，余量 30,376 字节。

## 证据文件

`raw/`：

- `lifecycle-run1..run5/service-list.txt`、`service-start.txt`、`service-status.txt`、`service-stop.txt`、`service-start2.txt`、`service-status2.txt`、`service-lifecycle.txt`、`serial.txt`
- `desktop/service-list.txt`、`service-start.txt`、`service-status.txt`、`service-desktop.txt`、`serial.txt`
- `refuse/service-list.txt`、`service-refuse.txt`、`serial.txt`
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`build64-size.txt`、`check-docs.txt`

## 代码位置

- `kernel/arch/x86_64/vmm64.c`：`vmm64_map_page_impl()`、`vmm64_map_page()`、`vmm64_map_page_local()`。
- `kernel/arch/x86_64/include/vmm64.h`：`vmm64_map_page_local()` 声明。
- `kernel/arch/x86_64/user_process.c`：`upc_map_page_new_aspace()`、`user_process_pid_active()`。
- `kernel/arch/x86_64/syscall64_full.c`：`sys_sleep()` 的 kill 检查与 `user_exit_to_kernel()`。
- `kernel/sched/services.c`：`svc_resident_start/stop/status`、`services_stop()` 错误传播。
- `tools/regress/resident_service_probe.py`：lifecycle 改为 start/stop/restart/stop 断言。
