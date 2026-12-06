---
title: OPEN-06 residentd 晚启动自动拉起证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd late boot 自动拉起

## 结论

SMP2 默认启动路径不再需要手工 `service start residentd`。系统进入预桌面 shell（或桌面事件循环）后的第一次服务监督轮询会拉起 `residentd`：`service list` 直接显示 `services=7 active=7 healthy=2`，`residentd active healthy pid=4`，随后 AP 用户 ELF 输出 `[RESIDENT] start` 和 tick。

`autostart` 探针连续 3/3 PASS（最终镜像再跑 1 次 PASS）；`lifecycle`、`recover` 各 3/3 PASS（探针先识别并停掉自动拉起的实例，再走显式 start/stop/restart 与 kill 恢复）；desktop、SMP1 refuse、`gate64`、`gate_p15`、32 位 `make`、`check_docs` 均通过。

## 机制

- 新增启动策略 `SERVICE_START_BOOT_LATE`，`residentd` 由 `SERVICE_START_MANUAL` 改为该策略；早于 `process64_init()` 的 `services_start_boot()` 不会碰它。
- 新增 `services_start_boot_late()`，在 `services_monitor_poll()` 里一次性调用（`done` 守卫），SMP1 直接跳过并把 residentd 留为 `INACTIVE`，继续保留 `service start` 的 `-3` 拒绝。
- 没有放在 `process64_init()` 刚返回的窗口：实测该窗口里首次 `hepu_exec` 返回 `-5`（NOMEM），监督器要再退避重建；移到 shell/桌面空闲轮询后第一次即成功，pid=4，无额外失败事件。
- 探针新增 `autostart` 模式；其余模式在 `service list` 阶段识别自动实例、等 2 个 tick、stop 后得到 `services=7 active=6 healthy=1` 的干净基线，再执行原场景。

## 实测

节选 `autostart-run1`：

```text
 service list
[SVC] services=7 active=7 healthy=2
...
  residentd  active  healthy  enabled=1 restarts=0 pid=4
  heartbeat  active  healthy  enabled=1 restarts=0 pid=1
 service status residentd
residentd  active  healthy  enabled=1 restarts=0 pid=4
 service stop residentd
[SVC] stop residentd: ok (rc=0)
residentd  inactive  unknown  enabled=1 restarts=0 pid=0
shell-alive
```

启动日志对应：

```text
[SERVICES] start late boot service ...
[SERVICES] start: residentd
[PROC64] Created process: residentd (pid=4, prio=2)
[RESIDENT] spawn pid=0x4 cpu=0x1
[RESIDENT] launching user ELF on AP
...
[RESIDENT] start
[SERVICES] late boot services started: 1
```

回归矩阵：

- `--mode autostart --smp 2`：3/3 PASS。
- `--mode lifecycle --smp 2`：3/3 PASS。
- `--mode recover --smp 2`：3/3 PASS。
- `--mode desktop --smp 2`：PASS，桌面/logd 与 AP resident tick 并发。
- `--mode refuse --smp 1`：PASS，`code=-3`，shell 存活。
- `bash tools/gate64.sh`：UP/SMP2 shell + SMP2 desktop 全 PASS。
- 单跑 `gate64.py --mode shell --smp 1/2`：各 3/3 PASS（构建期中间镜像）。
- 最终镜像 `--mode autostart`：PASS；最终 `gate64` 全量 PASS。
- `bash tools/gate_p15.sh`：PASS。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,346,328 字节 / 分区上限 1,376,256 字节，余量 29,928 字节。

## 明确边界

- 自动拉起发生在 shell 或桌面第一次空闲监督轮询，不是在任何 UI 之前；无 shell/桌面的纯内核路径不会启动 residentd。
- 当前没有持久化的启用/禁用配置；`services_enable/disable` 只改运行时策略，重启后回到默认 late boot。
- `services_enable("residentd")` 会恢复 `SERVICE_START_BOOT_LATE`（而不是通用服务的 `BOOT`）；`service disable` 后 `enable` 不会把它错误地变成早启动。该路径只做了运行时表完整性/启停冒烟（`raw/service-enable-toggle.txt`），未做重启后持久化验证。
- SMP1 不自动启动，保持 `INACTIVE`；这是有意语义，不把“无 AP”伪装成 FAILED。
- 32 位内核明确跳过 late boot 启动，避免把仅 64 位可用的 AP 用户态服务在 32 位路径上报成 FAILED。
- `residentd` 仍是 ticker 探针；自动启动只证明服务监督能重建首个真实用户态 daemon，不证明业务数据链路。
- 本证据提交时停止/恢复仍留下 process64 ZOMBIE PCB；同日后续补丁 `docs/status/evidence-open06-resident-reap-2026-12-06/` 已回收 `parent_pid=0` 孤儿并做 40 轮×2 压测，本条边界已被该证据取代。
- `services_start_boot_late` 的一次性 `done` 守卫在首次 start 失败时不会再次补拉；依赖 `restart_on_failure` 的退避路径，若该服务被放弃则不会重试。
- 未验证 >2 CPU、fork/clone/信号、swap 压力、CPU 密集不 sleep 的 daemon。

## 证据文件

`raw/`：

- `autostart-run1..3/` 与 `autostart-final/`：`service-list-autostart.txt`、`service-list.txt`、`service-autostart.txt`、`serial.txt`
- `lifecycle-run1..3/`、`recover-run1..3/`、`desktop/`、`refuse/`
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`build64-size.txt`、`check-docs.txt`
- `service-enable-toggle.txt`：`service disable residentd` → `enable` → `list` 表完整、再 `start/stop` 的运行时冒烟

## 代码位置

- `kernel/include/services.h`：`SERVICE_START_BOOT_LATE` 与 `services_start_boot_late()` 声明。
- `kernel/sched/services.c`：`services_register_resident()` 策略改为 late boot；`services_start_boot_late()`；`services_monitor_poll()` 首次轮询触发；`services_enable()` 对 `residentd` 恢复 late boot 策略。
- `tools/regress/resident_service_probe.py`：`autostart` 模式、自动实例基线清理、SMP 交错容错断言。
