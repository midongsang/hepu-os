# OPEN-06 network 条件真实后端 — 2026-12-05

本目录记录 64 位 `network` 服务从“启动期固定 STUB”改为“按真实 NIC 条件升级”的最小闭环。

## 1. 改动范围

- `kernel/sched/services.c`：新增 `svc_network_status()` 与 `services_network_refresh()`。服务启动时（`services_start_boot()` 早于 PCI/NIC 枚举）仍登记为 STUB；e1000/RTL8139 初始化完成后，只有 `e1000_available()` 或 `rtl8139_available()` 为真才去掉 STUB、挂状态检查、置 `HEALTHY`，并把描述改为 `E1000/RTL8139 network backend (kernel device, no daemon)`。
- `kernel/kernel_main_64.c`：NIC 初始化与静态 IP 配置之后调用 `services_network_refresh()`；无网卡时保持 STUB 并打印 `network backend absent, keep stub`。
- `kernel/include/services.h`：声明 `services_network_refresh()`。
- `tools/regress/nic_network_status.py`：在 P1-5 镜像上以 `e1000` / `rtl8139` / `none` 三种 QEMU 配置启动，进入 pre-desktop shell 后查询并断言 `service status network` 与 `service list`。

## 2. 复现命令

```bash
# 生成 P1-5 镜像（本证据使用 /tmp 隔离目录，不覆盖仓库内旧证据）
HEPU_P15_EVIDENCE=/tmp/p15-ev-network \
HEPU_P15_WORK=/tmp/p15-work-network \
bash tools/gate_p15.sh

python3 tools/regress/nic_network_status.py \
  --img /tmp/p15-work-network/p15-3part.img \
  --nic e1000 --workdir /tmp/nic-probe-e1000
python3 tools/regress/nic_network_status.py \
  --img /tmp/p15-work-network/p15-3part.img \
  --nic rtl8139 --workdir /tmp/nic-probe-rtl
python3 tools/regress/nic_network_status.py \
  --img /tmp/p15-work-network/p15-3part.img \
  --nic none --workdir /tmp/nic-probe-none
```

QEMU 设备参数：

- e1000：`-netdev user,id=n0 -device e1000,netdev=n0`
- rtl8139：`-netdev user,id=n0 -device rtl8139,netdev=n0`
- none：不附加网卡，并保留 `-nic none`

## 3. 实测结果

### 3.1 e1000

启动：

```text
[OK] Network up (E1000 + TCP/IP, static 10.0.2.15)
[SERVICES] network backend ready (NIC)
```

服务：

```text
  network  active  healthy  enabled=1 restarts=0 pid=0
  desc=E1000/RTL8139 network backend (kernel device, no daemon) deps=0
[SVC] services=6 active=6 healthy=2
```

`healthy=2` 为 network + heartbeat；audio/wifi/bluetooth/gui 仍为 STUB。

### 3.2 RTL8139

启动：

```text
[RTL8139] Found at I/O port 0xC000
[OK] RTL8139 initialized
[OK] Network up (RTL8139 + TCP/IP, static 10.0.2.15)
[SERVICES] network backend ready (NIC)
```

服务输出与 e1000 相同：`network active healthy`、`healthy=2`，证明状态检查不是只认 e1000。

### 3.3 无网卡对照

```text
[DRV] No NIC present, network driver not registered
[NET] No NIC found, network stack idle
[SERVICES] network backend absent, keep stub

  network  active  stub  enabled=1 restarts=0 pid=0
  desc= net mgr service (stub: 无真实 daemon/进程) deps=0
[SVC] services=6 active=6 healthy=1
```

`healthy=1` 仅 heartbeat；network 保持 STUB，不把“初始化函数返回”当成网卡存在。

## 4. 回归

- P1-5：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`（默认 `-nic none`，network 仍 STUB）。
- 全量 64 位：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`；KUnit 48/48（5+5+5+10+7+13+3）。
- 32 位内核 `make -j4` 通过。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。

## 5. 边界

- 这是**内核设备后端**，不是用户态 daemon；`pid=0` 表示没有服务进程。
- 只证明 e1000/RTL8139 控制器初始化成功，不证明链路 up、DHCP、DNS、TCP 收发或真实外网可达。QEMU 配置使用静态 IP `10.0.2.15`。
- `network` 服务在启动期仍先登记为 STUB，只有 NIC 枚举后才能升级；无网卡不会伪造 healthy。
- `wifi/bluetooth/gui` 仍是 STUB；用户态 daemon、socket activation、崩溃自动拉起仍未完成。

## 6. 产物

- `raw/service-e1000.txt`、`raw/service-rtl8139.txt`、`raw/service-none.txt`：三种配置的 `service status/list` 原始输出。
- `raw/serial-*.txt`：完整串口日志。
- `raw/boot-lines-*.txt`：启动关键行摘录。
- `raw/gate64.txt`、`raw/gate-p15.txt`、`raw/build32.txt`、`raw/check-docs.txt`：回归日志。
