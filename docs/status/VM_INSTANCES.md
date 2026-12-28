---
title: "QEMU 实例隔离与并发规范"
status: active
updated: 2026-11-18
owner: status
---
# QEMU 实例隔离与并发规范

> **2026-12-29 工具迁移注记**：除未提交 WIP `tools/check32.sh` 外，旧 helper（`ext2_meta_guard.sh`、`hepu_qemu_boot.sh`、`mount_full_test.sh`、`quick_run.sh`、`regression.sh`、`regress32.sh`、`regress_linux.sh`、`run_hepu.sh`、`stress_long.sh`、`start_qemu.sh`）已改为 `mktemp -d` 独立运行目录、按自身 `$!`/pidfile 精确回收、无全局 `pkill`/`pgrep`；`mini_nat_proxy.py` 支持 `HEPU_NAT_PORT`/`HEPU_NAT_LOG`，`vgaread.py` 支持 monitor 路径参数。证据见 `docs/status/evidence-fix-toolconc-2026-12-29/README.md`；残留 WIP `check32.sh` 登记 `OPEN-TOOL-CONCURRENCY-CHECK32-01`。
>
> **2026-12-28 校对注记**：脚本已从旧 `shots/` 目录移到 `tools/vmshot/`（`shot.sh`、`shot_w.sh`、`bootmenu.sh`、`record.sh`；下文路径已同步）；`hepboot_uefi.c` 行号因后续改动已漂移，`load_config()` 现为 `:1698`、`init_gop()` 为 `:1703`（2026-12-28 源码核对）；其余 QEMU 实例隔离规则未改。

> 2026-11-17 引入。起因：多个 agent 同时验证时，全部抢同一把 `device.lock`，
> 一次排队十几分钟；而排队本身不是 QEMU 的限制，是**共用可变文件**的结果。

## 结论先行

不要再用全局 `device.lock` 串行化 QEMU。改用两个脚本，它们自带实例隔离：

```bash
# 64 位桌面截图（等 'hs_window|frame=' 出现后再截）
bash tools/vmshot/shot.sh <TAG> [OUT.png]

# 引导菜单截图（只按固定秒数等待，因为此时内核还没起来）
bash tools/vmshot/bootmenu.sh <TAG> [WAIT_SEC] [OUT.png]
```

`TAG` 是这次任务的短名字，例如 `d64test`、`menu`、`kern-protect`。**同一个 TAG 重复跑会清理自己上一次的实例，不会碰别人的。**

## 原来为什么会卡

| 共用资源 | 原来的名字 | 现在的名字 |
|---|---|---|
| 磁盘镜像 | `run/shot.img`（一个文件，各任务 cp 覆盖） | 基础镜像只读，写进 QEMU 私有 overlay（`snapshot=on`） |
| 串口日志 | `run/ser_kill.log` | `run/inst/<TAG>/ser.log` |
| monitor socket | `run/mon_kill.sock` | `run/inst/<TAG>/mon.sock` |
| pid 文件 | `run/qemu_kill.pid` | `run/inst/<TAG>/qemu.pid` |
| OVMF vars | `run/V_shot.fd` | `run/inst/<TAG>/V.fd` |

四条一拆，锁就没必要了。`snapshot=on` 是关键：QEMU 把所有写操作放进自己的临时 overlay，**多个实例可以同时以只读方式打开同一份基础镜像**。

## 并发额度

脚本内部用 `flock` 的 slot 文件限流，额度 = `nproc / 2`，封顶 3，下限 1。

为什么除以 2：每个实例是 `-smp 2`，TCG 软件模拟下 vCPU 是并行翻译线程，**一个实例就吃满 2 个核**。这台机器 2 核、无 KVM，所以额度 1 —— 等价于串行，但不再需要全局锁，也不会误杀别人的进程。

想覆盖额度：`HEPU_SLOTS=2 bash shots/.shot.sh ...`（多核机器才建议调）。

## 三条硬禁止

1. **禁止 `pkill -9 -x qemu-system-x86_64`** —— 会杀掉所有 agent 的实例。要清就按自己的 `run/inst/<TAG>/qemu.pid` 精确杀。
2. **禁止 `pkill -f '<含自身命令行的字符串>'`** —— 会匹配到脚本自己（本项目已经踩过两次，表现为 exit 137 但 QEMU 反而活着）。
3. **禁止在脚本里 `cd` 到 `run/` 再写固定文件名** —— 那是老方案的形状，会重新引入冲突。

## 录屏

```bash
bash tools/vmshot/record.sh <TAG> [DUR_SEC] [FPS] [OUT.mp4]
```

QEMU 没有内建录屏，这台机也没有 X 装 vnc2mpg 一类工具。走 QMP 循环 `screendump`
抓帧再合成 —— 启动过程对帧率要求低（默认 4fps 够看），这条路比装 VNC 流工具稳。

合成用 `concat` + 每帧真实 `duration`，所以**视频时长 == 真实启动时长**，
不会因为 TCG 下抓帧不稳而变成快放。

### 历史结论（已作废）：曾以为 `-display none` 会锁死 640×480

> 以下是 2026-11-17 早些时候的错误判断，保留作经验记录，**不要再引用为现状**。
>
> ~~`-display none` 时 QEMU 的 VGA surface 停在固件默认的 640×480，即使 Guest 内部
> 已经是 1920×1080，`screendump` 出来的还是 640×480；必须挂真实 display 后端
> （`-vnc 127.0.0.1:<port>`），surface 才会跟随 VGA 模式变化。~~

### 真实根因：引导器 cfg 加载顺序 bug（`init_gop` 早于 `load_config`）

- **现象**：`-display none` 下 `screendump` 分辨率停在 640×480，而 Guest 日志已报
  1920×1080。
- **根因**：`tools/hepboot/uefi/hepboot_uefi.c` 里 `init_gop()` 被调到 `load_config()`
  之前。`init_gop` 选模式要用 `g_config.res_w/res_h`（来自 cfg 的 `resolution=1920x1080`，
  覆盖评分见 `hepboot_uefi.c:426-429`）；配置还没读进来，目标分辨率拿不到，于是回退到
  固件默认 640×480。这是 cfg 解析顺序问题，**与 `-display none` / VGA surface 无关**。
- **回归引入**：`65483b4`（引导菜单搬到 GOP 图形模式）把 `init_gop()` 提前到
  `load_config()` 之前。
- **修复**：`5d890c4`（系统加载屏）把两者换回 `load_config()` → `init_gop()`，并在代码
  注释写明顺序关键（`hepboot_uefi.c` 约 1698/1703 行（2026-12-28 复核；旧注 `:1655-1658`/`:1658`/`:1663` 已漂移））。
- **修复后实测**：`-display none` 实例 `nodisp4`（2026-11-17 21:19）串口记录
  `[FBDESC] phys=0x80000000 w=1920 h=1080 pitch=7680 bpp=32`、
  `[DESKTOP64] Desktop initialized: 1920x1080`；`screendump` 原始 PPM 头
  `P6 1920 1080`。
  - 串口摘录：`evidence-docs-sync/nodisp-none/nodisp4-serial.txt`
  - 原始帧转存：`evidence-docs-sync/nodisp-none/nodisp4-1920x1080.png`（1920×1080）
- **现状**：`-display none` 下可拿到 1920×1080 真桌面。脚本默认挂 VNC 是为了交互与
  录屏观察，不是因为 none 后端会锁分辨率。

另外启动途中分辨率会从 640×480（固件/文本阶段）跳到 1920×1080（GOP 生效后），所以
录制时每帧都**等比缩放后居中贴到 1280×720 画布**，两边留黑边不变形 ——
直接 thumbnail 会让不同尺寸的帧混进 concat，ffmpeg 要么报错要么退化到第一帧尺寸。

## 减少启动次数（比并行更有效）

一个 QEMU 启动约 20 秒级（TCG 无 KVM），改 5 处就起 5 次是浪费。判据能合并就合并：**一次启动同时验引导菜单 → 进内核 → 串口日志 → 桌面 NONBLACK → SELFTEST**。

32 位已有 `tools/regress32.sh` 是这种形态；64 位目前还是一次改动一次启动，属于待改项。

镜像的菜单停留时间由 `HEPBOOT.CFG` 的 `timeout` 决定，默认 5 秒窗口太窄，截图常抓不到菜单就进内核了。要截菜单先把 timeout 调到 15~30：

```bash
printf 'timeout=30\ndefault=0\nkernel_arch=64\ncmdline=\n' > /tmp/cfg30.cfg
mcopy -o -i /tmp/x_menu.img@@1M /tmp/cfg30.cfg ::/HEPBOOT.CFG
```

## 已知限制

- **没有 KVM**（`/dev/kvm` 不存在），全部走 TCG，所以 20 秒级启动是下限，不是配置问题。
- `snapshot=on` 下实例跑完**不落盘**。需要保留改动后的镜像就显式 `cp` 出来，别指望 QEMU 帮你保存。
- 磁盘镜像必须能被多个实例同时以只读打开；如果某个流程需要写镜像（`mkfs`/`mcopy`），**那一步仍应独占**，写完再交给截图脚本。

## 网络取证判据：本构建 e1000 MMC 计数器恒读 0，不能当收包证据（2026-11-17 核实）

- **现象**：QEMU 6.2 构建里 e1000 的 MMC 收包计数器（`PRC`/`MPTC`/`MPC`/`RFC`/`ROC`/
  `RUC`/`RLEC`/`CRCERR`）在串口诊断 dump 中恒为 `0x00000000`；同期 `RDH` 已从 0 推进到 2、
  `rx_cur=2`、两帧已上送 UDP（Offer op=2/xid/msg_type=2 字段解析见旧档 `evidence-rxnet-2026-11-17/serial/rxnet-dbg2.log`）。
- **口径**：在本 QEMU 构建里，**MMC 计数器不能作为"硬件是否收到帧"的判据**；PRC=0 不代表
  网卡没收到包。收包是否成功以 `RDH`/`RDT` 推进、`rx_cur` 增长、帧上送 UDP 与 Offer 字段
  核对为准。
- **证据**：`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log`（RDH=2/rx_cur=2 时
  MMC 全 0）；`evidence-rxnet-2026-11-17/serial/rxnet-dbg2.log`（Offer 字段）；修前基线 `evidence-rxnet-2026-11-17/serial/rxnet-baseline.log` MMC 同样全 0。
- 下次排查网络收发时，不要因 MMC PRC=0 判"硬件没收到"；先看 RDH/RDT 与上层 UDP 上送记录。
