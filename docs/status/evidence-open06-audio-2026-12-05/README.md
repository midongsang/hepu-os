# OPEN-06 audio AC97 条件真实后端（2026-12-05）

本目录记录 `audio` 服务从“无条件 STUB”改为“AC97 设备存在才升级为真实后端”的取证。它不是用户态 daemon，也不声称音频播放链路已闭环。

## 1. 改动

- `kernel/sched/services.c`
  - 新增 `svc_audio_status()`：`hs_audio_is_ready()` 为真才返回 0。
  - 新增 `services_audio_refresh()`：在 `ac97_init()` 之后调用 `hs_audio_init()`，只有 AC97 真实枚举成功才把 `audio` 服务置 `stub=0`、挂 `status_func`、health=`HEALTHY`；无设备保持 STUB。
- `kernel/kernel_main_64.c`：`ac97_init()` 之后调用 `services_audio_refresh()`；服务表启动早于 PCI/AC97 枚举，因此必须晚绑定。
- `kernel/include/services.h`：新增 `services_audio_refresh()` 声明。
- `tools/regress/ac97_audio_status.py`：可复现探针，分别用 `-device AC97` 与无设备启动 P1-5 镜像，查询 `service status audio` / `service list`。

## 2. 取证

### 2.1 有 AC97（QEMU `-device AC97`）

启动：

```text
[AC97] Found audio device: dev=3 vendor=0x8086 device=0x2415
[AC97] Initialized successfully
[AUDIO] Service initialized (AC97 ready)
[SERVICES] audio backend ready (AC97)
```

服务查询：

```text
hepu@os:~$ service status audio
  audio  active  healthy  enabled=1 restarts=0 pid=0
  desc=AC97 audio backend (kernel device, no daemon) deps=0

hepu@os:~$ service list
[SVC] services=6 active=6 healthy=2
  network  active  stub ...
  audio    active  healthy ...
  wifi     active  stub ...
  bluetooth active stub ...
  gui      active  stub ...
  heartbeat active healthy enabled=1 restarts=0 pid=1
```

### 2.2 无 AC97（默认 QEMU）

```text
[AC97] No AC97 audio device found
[SERVICES] audio backend absent, keep stub

hepu@os:~$ service status audio
  audio  active  stub  enabled=1 restarts=0 pid=0
  (stub: no real daemon/process, state machine only)

hepu@os:~$ service list
[SVC] services=6 active=6 healthy=1
  audio    active  stub ...
  heartbeat active healthy enabled=1 restarts=0 pid=1
```

## 3. 复现

```bash
TC=../.toolchain/pkg/root2
export LD_LIBRARY_PATH=$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu

python3 tools/regress/ac97_audio_status.py \
  --img build_x86_64/p15/p15-3part.img --device ac97 --workdir /tmp/ac97_probe
python3 tools/regress/ac97_audio_status.py \
  --img build_x86_64/p15/p15-3part.img --device none --workdir /tmp/ac97_none
```

两个探针分别输出 `AC97-PROBE ac97: PASS`、`AC97-PROBE none: PASS`。

## 4. 回归

- `bash tools/gate_p15.sh`（默认无 AC97）：`P15M RESULT: PASS`、`FSCK RESULT: CLEAN`；`service list` 仍为 `audio stub`。
- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`；KUnit 48/48。
- 32 位 `make -j4` 通过；32 位无 AC97 路径仍保持 STUB。

## 5. 边界

- `audio` 的 `healthy` 只表示 **AC97 控制器初始化成功**，没有播放/录音流、DMA 传输或音频输出验收；不能据此说“音频功能完整”。
- 它是**内核设备后端**，不是用户态 daemon；`pid=0`。
- `network/wifi/bluetooth/gui` 仍是 STUB；OPEN-06 的“真实用户态 daemon + 崩溃恢复”仍未做。
