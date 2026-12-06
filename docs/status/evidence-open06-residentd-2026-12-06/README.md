---
title: OPEN-06 residentd 用户态 daemon 服务化证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 用户态 daemon 服务化

> 2026-12-06 后续：本文件记录的是单次生命周期与 `-6` 拒绝的历史证据。同 boot 重启已修复，`-6` 已取消；最新证据见 [`evidence-open06-resident-restart-2026-12-06/`](../evidence-open06-resident-restart-2026-12-06/README.md)。
>
> 2026-12-06 继续：`residentd` 文件请求/响应数据链路已打通，见 [`evidence-open06-resident-data-2026-12-06/`](../evidence-open06-resident-data-2026-12-06/README.md)；本文件里“只是 ticker / 无数据链路”的边界描述是当时状态。

## 结论

`residentd` 已从 shell 调试命令收敛为服务表里的真实用户态 daemon：

- 服务表启动时注册 `residentd`，类型 `SERVICE_TYPE_DAEMON`，手动启动，`stub=0`，`restart_on_failure=0`。
- `service start residentd` 在 AP 上创建专属内核线程，由线程 `hepu_exec("/bin/resident.elf")`；start 等到用户进程已建槽并记录 owner CPU 才返回。
- `service status residentd` 同时检查内核线程槽、`g_resident_user_alive` 和用户进程名；用户 ELF 退出后状态转 `FAILED`，不会继续报 healthy。
- `service stop residentd` 先对 owner CPU 发起跨核 kill，等用户进程退出，再请求内核线程自摘；只有用户进程和线程都消失才返回成功。

SMP2 手动验证：

- 单次生命周期：`start` 后 `residentd active healthy pid=4`，`[RESIDENT] start` 与 tick 正常；`stop` 触发 `[USER64] Cross-CPU kill requested for PID 0x64 (owner=0x1)`，AP 用户进程被终止，服务转为 `inactive unknown pid=0`，shell 继续响应。
- 桌面并发：start 后执行 `hepu gui`，BSP 桌面拉起 `/bin/logd.elf`（PID 101）消费 16 条事件、写日志后正常退出，同时 AP resident 持续 `tick 6..14`，`gui active healthy`。
- 同一 boot 二次 `start` 明确返回 `code=-6`，不再尝试已知会卡住的路径。

## 明确边界

- **同一 boot 只允许一次 start/stop 周期**。stop 后再次 start，当前代码在用户 ELF `ELF loaded successfully` 之后卡住，根因未定位；因此用 `g_resident_svc_used` 明确拒绝（`-6`），没有把卡住路径包装成“可重启”。重启需要 reboot，或后续单独修复 AP 调度/地址空间复用问题。
- `start` 返回 healthy 时用户 ELF 已完成建槽并切到用户 CR3，但尚未执行用户第一条指令；healthy 不等于“第一条 tick 已输出”。
- `residentd` 只是每 2 秒打印 tick 的探针 daemon，不是业务 daemon；没有数据链路、没有自动启动、没有崩溃自动恢复。
- `stop` 依赖目标核用户态 IRQ 截获 `kill_requested`；resident 每 1 秒 sleep，因此窗口设为 1500ms。通用跨核终止（IPI/锁/任意阻塞态）未设计。
- 服务表已从 6 项变为 7 项；未启动 residentd 时实测 `services=7 active=6 healthy=1`（`raw/lifecycle-service-list.txt`）。

## 实测串口

启动与单次 stop：

```text
service start residentd
[SERVICES] start: residentd
[PROC64] Created process: residentd (pid=4, prio=2)
[RESIDENT] spawn pid=0x4 cpu=0x1
[RESIDENT] launching user ELF on AP
[SERVICES] started: residentd (healthy)
[RESIDENT] start
[SVC] start residentd: ok (rc=0)

service status residentd
residentd  active  healthy  enabled=1 restarts=0 pid=4

service stop residentd
[SERVICES] stop: residentd
[USER64] Cross-CPU kill requested for PID 0x64 (owner=0x1)
[USER64] Terminated unresponsive process PID 0x64
[USER64] Returned to kernel from user mode
[UPROC] exec path=/bin/resident.elf rc=100
[SVC] stop residentd: ok (rc=0)

service status residentd
residentd  inactive  unknown  enabled=1 restarts=0 pid=0

service start residentd
[RESIDENT] one-shot residentd already used this boot
[SERVICES] start failed: residentd(code=-6)
```

桌面并发：

```text
[DESKTOP64] Desktop running with mouse support
[SERVICES] gui active healthy
[LOGD] spawn /bin/logd.elf
[LOGD] consumed=16 wrote=/var/log/hepu/2026-12-06.log bytes=1325 last_seq=16
[USER64] Returned to kernel from user mode
[RESIDENT] tick 6
[RESIDENT] tick 8
[RESIDENT] tick 10
[RESIDENT] tick 12
[RESIDENT] tick 14
```

## 回归

- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- `bash tools/gate_p15.sh`：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：见 `raw/check-docs.txt`。
- 新探针 `tools/regress/resident_service_probe.py` 两个场景均 PASS：
  - `--mode lifecycle`：start → status → stop → inactive → 二次 start 被 `-6` 拒绝 → shell 存活。
  - `--mode desktop`：start → `hepu gui` → logd 正常退出 → resident 继续 tick → gui healthy。
  - `--mode refuse`（`--smp 1`）：`service start residentd` 明确 `code=-3`，shell 继续响应。

## 证据文件

`raw/`：

- `lifecycle-service-list.txt`、`lifecycle-service-start.txt`、`lifecycle-service-status.txt`、`lifecycle-service-stop.txt`、`lifecycle-combined.txt`、`lifecycle-serial.txt`、`probe-lifecycle.txt`
- `desktop-service-list.txt`、`desktop-service-start.txt`、`desktop-service-status.txt`、`desktop-concurrent.txt`、`desktop-serial.txt`、`probe-desktop.txt`
- `refuse-service-list.txt`、`refuse-service.txt`、`refuse-serial.txt`、`probe-refuse.txt`
- `gate64.txt`、`gate-p15.txt`、`build32.txt`、`build64.txt`、`check-docs.txt`

## 代码位置

- `kernel/sched/services.c`：`svc_resident_start/stop/status`、`services_register_resident()`、`services_stop()` 清 pid。
- `kernel/arch/x86_64/process64_full.c`：`residentd_entry`、`resident64_spawn`、`g_resident_user_alive`、`g_resident_exit_requested`、`g_resident_thread_pid`。
- `kernel/arch/x86_64/user_process.c`：`owner_cpu`、`user_process_pid_by_name`、`user_process_owner_cpu`、跨核/pending kill。
- `kernel/include/services.h`：`services_register_resident()` 声明。
- `tools/regress/resident_service_probe.py`：本证据的生命周期/桌面探针。
