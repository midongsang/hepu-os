# OPEN-06 gui 条件桌面后端 — 2026-12-06

本目录记录 64 位 `gui` 服务从“启动期固定 STUB”改为“桌面事件循环真实启动后升级”的最小闭环。

## 1. 改动范围

- `kernel/arch/x86_64/desktop64.c`：新增 `g_gui64_running`、`g_gui64_heartbeat` 与 `desktop64_gui_ready()`；`desktop64_run()` 在进入事件循环前置 running、heartbeat=1，并调用 `services_gui_refresh()`；主循环每轮递增 heartbeat。
- `kernel/sched/services.c`：新增 `svc_gui_status()` 与 `services_gui_refresh()`。`gui` 在 `services_start_boot()` 时仍是 STUB；只有 `desktop64_gui_ready()` 为真才去掉 STUB、挂状态检查、置 `HEALTHY`，描述改为 `Hepu Desktop compositor (kernel desktop, no daemon)`。
- `kernel/include/services.h`：声明 `services_gui_refresh()`。
- `tools/regress/gate64.py`：预桌面 shell 断言 `gui active stub`；桌面场景断言 `[SERVICES] gui active healthy`，并给串口 0.8s 收尾时间。

## 2. 复现命令

```bash
bash tools/gate64.sh

# 额外补单核桌面
python3 tools/regress/gate64.py --mode desktop --smp 1 \
  --img /tmp/hepu64_gate.img --workdir /tmp/gui-desktop-smp1
```

## 3. 实测结果

预桌面文本 shell（图形尚未启动）：

```text
hepu@os:~$ service status gui
  gui  active  stub  enabled=1 restarts=0 pid=0
    (stub: no real daemon/process, state machine only)
  desc= graphics 界面 service (stub: 无真实 daemon/进程) deps=2
```

桌面启动（SMP2，`[DESKTOP64] Desktop running with mouse support` 之后）：

```text
[SERVICES] gui active healthy
GATE64-DESKTOP smp=2: PASS
```

单核桌面补测：

```text
[SERVICES] gui active healthy
GATE64-DESKTOP smp=1: PASS
```

全量门禁：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

## 4. 回归

- P1-5：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`；P1-5 走文本兜底，`gui` 保持 STUB。
- 全量 64 位：`GATE64: PASS`；KUnit 48/48。
- 32 位内核 `make -j4` 通过。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。

## 5. 边界

- `gui` 是**内核桌面后端**，不是用户态 daemon；`pid=0` 表示没有服务进程。
- `desktop64_gui_ready()` 只证明 `desktop64_run()` 已进入事件循环且 heartbeat 至少推进过一次；没有独立看门狗判断桌面冻结。桌面主循环本身停住时，`services_monitor_tick()` 也不会运行。
- 未做崩溃自动重启；桌面退出路径不存在。
- `wifi/bluetooth` 仍是 STUB；OPEN-06 的用户态 daemon、socket activation、崩溃自动拉起仍未完成。

## 6. 产物

- `raw/shell-up-serial.txt`：预桌面 shell 完整串口，含 `service status gui` 的 `active stub`。
- `raw/desktop-serial.txt`：SMP2 桌面完整串口，含 `gui active healthy`。
- `raw/desktop-smp1-serial.txt`：SMP1 桌面串口，含 `gui active healthy`。
- `raw/desktop-smp1-gate.txt`：SMP1 桌面门禁输出 `GATE64-DESKTOP smp=1: PASS`。
- `raw/desktop-boot-lines.txt`：桌面关键行摘录。
- `raw/service-shell-stub.txt`：预桌面 `service status gui` 输出摘录。
- `raw/gate64.txt`、`raw/gate-p15.txt`、`raw/build32.txt`、`raw/check-docs.txt`：回归日志。
