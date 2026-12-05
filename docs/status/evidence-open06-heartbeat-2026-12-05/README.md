# OPEN-06 heartbeat 服务化与存活检测（2026-12-05）

本目录记录把已有 `kbeat` 内核线程纳入 64 位服务管理器的最小闭环。它不是“真实用户态 daemon”；在无 AC97、无 NIC 的默认 P1-5 预桌面/文本路径下内置五项仍是 STUB；AC97 场景下 audio、NIC 场景下 network、桌面启动后 gui 会升级（见 `../evidence-open06-audio-2026-12-05/README.md`、`../evidence-open06-network-2026-12-05/README.md` 与 `../evidence-open06-gui-2026-12-06/README.md`）。

## 1. 改动

- `kernel/sched/services.c`
  - 新增 `services_register_heartbeat(int pid)`、`services_set_pid()`。
  - `heartbeat` 服务：`stub=0`、`pid=kbeat`、`status_func` 检查 `process64_is_alive(kbeat_pid)`，并记录 `g_ksvc_beat` 是否推进。
  - `services_monitor_tick()` 增加 ACTIVE、非 STUB、带 `status_func` 服务的存活扫描；丢失时置 `FAILED`、写 `SVC_EV_LIVENESS_LOST(17)` 事件。
- `kernel/kernel_main_64.c`：`process64_create("kbeat", ...)` 返回 pid 后登记并启动 `heartbeat`，避免服务启动早于进程管理器。
- `kernel/arch/x86_64/process64_full.c` / `process64.h`：新增 `process64_is_alive(pid)`，只把非 UNUSED、非 ZOMBIE 的槽视为存活。
- `kernel/arch/x86_64/shell64.c`：`service status/list` 输出 `pid=`。
- `tools/regress/p15_cfg_data.py`：accounts 阶段追加 `service status heartbeat` 与 `service list`。

## 2. 实测

P1-5 启动：

```text
[PROC64] Created process: kbeat (pid=1, prio=0)
[SERVICES] registered: heartbeat
[SERVICES] start: heartbeat
[SERVICES] started: heartbeat (healthy)
```

账户阶段查询：

```text
hepu@os:~$ service status heartbeat
  heartbeat  active  healthy  enabled=1 restarts=0 pid=1
  desc= kernel kbeat thread (real thread, not stub) deps=0

hepu@os:~$ service list
[SVC] services=6 active=6 healthy=1
  network  active  stub ...
  audio    active  stub ...
  wifi     active  stub ...
  bluetooth active stub ...
  gui      active  stub ...
  heartbeat active healthy enabled=1 restarts=0 pid=1
```

门禁：

- `bash tools/gate_p15.sh`：`P15M RESULT: PASS`、`FSCK RESULT: CLEAN`。
- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- KUnit：`[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0`（UP 与 SMP2 各一次）。
- 32 位内核 `make -j4` 通过（服务表结构改动共享，`heartbeat` 注册函数在 32 位返回 -1）。

## 3. 边界（必须保留）

- `heartbeat` 观察的是**已存在的内核线程**，不是由服务管理器创建的用户态 daemon；在无 AC97、无 NIC 的默认 P1-5 预桌面/文本路径下 `network/audio/wifi/bluetooth/gui` 仍全部为 STUB；AC97 环境 audio、NIC 环境 network、桌面环境 gui 都是内核后端而非 daemon。
- `restart_on_failure=0`：实测在 shell 里 `kill 1` 杀掉 kbeat 后，后续 `sleep 1` 不再返回，调度器已依赖该心跳线程；因此不做监控路径自动重建，也不宣称崩溃恢复。若 kbeat 槽消失，服务只会明确报 `FAILED`，显式 `service start heartbeat` 才尝试重建。
- 存活判据是进程槽状态，不把 `g_ksvc_beat` 单独当判据：预桌面 shell 阶段 PIT 尚未驱动调度时，kbeat 可能长期 READY、计数不涨，若只认计数会误报。
- 未做：真实用户态 daemon、用户态服务注册、socket activation、真实崩溃恢复、SMP2 并发压测。
