---
title: OPEN-06 residentd 崩溃自动恢复证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 崩溃自动恢复

## 结论

`residentd` 已具备最小崩溃自动恢复：用户 ELF 被 `kill` 后，内核线程不再留在就绪队列空转，服务监督在桌面未启动的纯 shell 路径下也能检测 `liveness lost`，按默认 3 次退避重建线程并重新 exec 用户 ELF。连续 3 次 `--mode recover` 均 PASS；恢复后 `service status` 为 `active healthy pid=5`，随后手动 `stop` 仍能收口到 `inactive`，shell 存活。

## 改动

1. **用户 ELF 退出后线程自摘**：`residentd_entry` 在 `hepu_exec()` 返回后无条件 `process64_set_zombie_current(0)`。旧实现只在 `g_resident_exit_requested` 时自摘，崩溃/被 kill 后线程留在就绪队列空转，监督器重建时会叠加新线程。
2. **预桌面 shell 空闲时跑监督**：`shell_read_line()` 的串口/键盘空闲分支调用 `services_monitor_poll()`，否则 shell 阻塞在串口轮询时 `services_monitor_tick()` 不会执行，自动恢复只能等桌面事件循环。
3. **residentd 开启失败重启**：`services_register_resident()` 的 `restart_on_failure` 从 0 改为 1，沿用默认 `svc_max_retries` 的 3 次退避；手动 `service stop` 置 `INACTIVE`，不触发自动恢复。
4. **探针新增 `recover`**：start → 等 2 个 tick → `kill 100` → 等 `liveness lost` / `retry after backoff` / 新 `Created process` / 新 tick → `active healthy` → stop → inactive → shell 存活。

## 实测

节选 `recover-run2`：

```text
 kill 100
[USER64] Cross-CPU kill requested for PID 0x64 (owner=0x1)
[USER64] User process exiting, returning to kernel...
kill: pid 100 terminated (sig 15)
[USER64] Terminated unresponsive process PID 0x64
[USER64] Returned to kernel from user mode
[UPROC] exec path=/bin/resident.elf rc=100
[RESIDENT] exec returned rc=0x64
[SERVICES] liveness lost: residentd (fail=1)
[SERVICES] backoff after liveness: retry 1/3 residentd in 1 ticks
[SERVICES] retry after backoff: residentd
[SERVICES] start: residentd
[PROC64] Created process: residentd (pid=5, prio=2)
[RESIDENT] spawn pid=0x5 cpu=0x1
...
[UPROC] pid=100 slot=0 active=1
[RESIDENT] start
[RESIDENT] tick 2
 service status residentd
residentd  active  healthy  enabled=1 restarts=0 pid=5
 service stop residentd
[SVC] stop residentd: ok (rc=0)
residentd  inactive  unknown  enabled=1 restarts=0 pid=0
shell-alive
```

- `--mode recover --smp 2`：3/3 PASS（`recover-run1..3`）。
- `--mode lifecycle --smp 2`：3/3 PASS（`lifecycle-run1..3`），覆盖 start/stop/restart/stop。
- `--mode desktop --smp 2`：PASS，桌面、logd 退出与 AP resident tick 并发。
- `--mode refuse --smp 1`：PASS，`code=-3`，shell 存活。

## 探针噪声修正

复测时曾出现 `recover`/`lifecycle` 偶发失败：串口里服务实际已启动，但 `[RESIDENT] start` 被 SMP 下 BSP 的 `[SVC] start ... ok` 插入拆成 `[RESIDENT] st[SVC] ... art`，探针按完整字符串匹配因此误判。已把重启/恢复断言改为以 `[PROC64] Created process`、`[RESIDENT] spawn pid=`、tick 增长和 `[SERVICES] started` 为准，不再依赖可能被交错的单行标记。放宽后 recover 3/3、lifecycle 3/3 通过。

## 回归

- `bash tools/gate64.sh`：`GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`。首次运行在 shell-up 因 HMP 输入把 `pid` 录成 `ppid` 失败；原样重跑通过，随后同镜像单跑 shell-up 3/3 通过，未复现。
- `bash tools/gate_p15.sh`：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`。
- 32 位 `make -j4`：exit 0（`build_v250/hepu-kernel.bin` 4.0M）。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,345,880 字节 / 分区上限 1,376,256 字节，余量 30,376 字节。

## 明确边界

- 只覆盖“用户 ELF 被 kill/退出后重建”的最小路径；没有开机自动启动，`residentd` 仍是 ticker 探针，不是业务数据链路。
- `restart_count` 在成功 `services_start()` 后会被清零，`restarts=0` 不代表没有发生自动恢复；事件日志与串口才是恢复凭据。
- `residentd_entry` 无条件自摘会留下 process64 的 ZOMBIE PCB；没有父进程回收，多次同 boot 重启/恢复会消耗 32 个进程槽，未做槽位耗尽压测。
- 只验证默认 3 次退避中的第 1 次；连续崩溃到 `give up`、`services_start` 自身失败后的重试语义未逐一取证。
- `services_stop()` 传播 `stop_func` 失败影响所有带 stop 的函数；heartbeat/audio/network/gui 的 stop 语义未逐一回归。
- `shell_read_line()` 内新增监督轮询可能把服务启停打印插入用户输入过程，未做交互体验回归。
- 未验证 >2 CPU、fork/clone/信号、swap 压力、CPU 密集不 sleep 的 daemon；通用跨核终止仍未设计。

## 证据文件

`raw/`：

- `recover-run1..3/recover-kill.txt`、`recover-body.txt`、`recover-status.txt`、`recover-lifecycle.txt`、`service-start.txt`、`service-status.txt`、`service-list.txt`、`serial.txt`
- `lifecycle-run1..3/service-list.txt`、`service-start.txt`、`service-status.txt`、`service-stop.txt`、`service-start2.txt`、`service-status2.txt`、`service-lifecycle.txt`、`serial.txt`
- `desktop/`、`refuse/`
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`build64-size.txt`、`check-docs.txt`

## 代码位置

- `kernel/arch/x86_64/process64_full.c`：`residentd_entry()` 用户返回后自摘。
- `kernel/arch/x86_64/shell64.c`：`shell_read_line()` 空闲分支调用 `services_monitor_poll()`。
- `kernel/sched/services.c`：`services_register_resident()` 的 `restart_on_failure=1`；`services_monitor_tick()` 负责 liveness/backoff/retry。
- `tools/regress/resident_service_probe.py`：`recover` 模式与 SMP 交错容错断言。
