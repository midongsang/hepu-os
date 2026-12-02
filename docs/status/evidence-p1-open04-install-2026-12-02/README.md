# OPEN-04：HEAD 双盘安装 + 目标盘独立启动进桌面

`OPEN-04` 已在当前 HEAD（`4f5b542` + 本轮未提交修复）上真实复跑：

- 源盘 UEFI 启动，安装器自动识别源盘 GPT ESP，五步安装全完成，`INSTALL_DONE=True elapsed=29.0`。
- 目标盘 P1（120MiB ext2 rootfs）与安装结束时的源盘 P1 **逐字节相同**：`cmp` 返回 0，差异 0 行，SHA-256 同为 `f1c594...6659`。
- 目标盘 ESP 四个引导文件与源盘逐一相同：`KERNEL64.BIN`、`KERNEL32.BIN`、`HEPBOOT.CFG`、`BOOTX64.EFI`。
- 目标盘 P2/P3 已格式化为 ext2，卷名分别为 `P2`、`P3`。
- 目标盘拔掉源盘后，OVMF 单盘独立启动，进入 1920×1080 桌面、解锁完成并截图。
- 改动后的 64 位全量门禁单次通过：`GATE64: PASS`（UP/SMP2 shell + SMP2 desktop）。

## 1. 环境与镜像

| 项 | 值 |
|---|---|
| 固件 | OVMF `OVMF_CODE_4M.fd` + 复制的 `OVMF_VARS_4M.fd` |
| QEMU | 工具链内 `qemu-system-x86_64` 6.2.0，`-m 2048 -smp 1 -machine pc -vga std` |
| 源盘 | `/tmp/hepu64_open04_nosnap.img`，256MiB，`HEPU_ESP_MB=128`、`HEPU_DATA_MB=120` |
| 源盘布局 | ESP 128MiB @ LBA 2048（262144 扇区）；P1 120MiB @ LBA 264192（245760 扇区） |
| 目标盘 | `/tmp/open04_target_nosnap.img`，初始为 256MiB 全零空白盘 |
| 安装脚本 | [`tools/regress/open04_uefi_install.py`](../../../tools/regress/open04_uefi_install.py) |
| 独立启动脚本 | [`tools/regress/open04_standalone.py`](../../../tools/regress/open04_standalone.py) |

本轮使用**可写源盘副本**而不是 `snapshot=on`。原因：源盘启动时会把启动/安装事件写进 `/hepu_events.log`，目标盘克隆的是“安装进行到 [4/5] 时的源盘”；两边都经历同一段启动写入，P1 才能逐字节相同。若源盘走只读快照，目标 P1 会多出这段运行期事件日志，只有载荷文件相同，整盘 `cmp` 不为 0。

## 2. 安装结果

安装串口完整日志见 [`install-serial.txt`](install-serial.txt)，驱动日志见 [`install-run.log`](install-run.log)，五步摘要见 [`install-steps.txt`](install-steps.txt)。

关键串口：

```text
[1/5] 读取源盘分区表...
[2/5] 目标盘分区布局:
  P1(系统) LBA=264192 扇区=245760
  P2(配置) LBA=509952 扇区=7152
  P3(自由) LBA=517104 扇区=7152
[3/5] 克隆引导链(MBR + GPT + ESP) ...
  源盘 GPT ESP: LBA=2048 扇区=262144
  MBR 已克隆。
  GPT 主表已克隆。
  ESP 已克隆。
  GPT 备份表已克隆。
[4/5] 拷贝 rootfs 到 P1 ...
rootfs 拷贝完成, 扇区=245760
[5/5] 格式化 P2/P3 ...
P2 格式化完成。
P3 格式化完成。
安装完成，即将重启...
[SYSCALL] Rebooting system...
```

`INSTALL_DONE=True elapsed=29.0`。ESP 起止来自源盘 GPT 实际分区，不再依赖写死的 128MiB 回退值；串口打印 `LBA=2048 扇区=262144` 与当前布局一致。

## 3. 目标盘校验

### 3.1 P1 逐字节相同

目标盘在**第一次独立启动之前**抽取 P1，避免启动本身追加 `/hepu_events.log`：

```text
dd if=<源盘> of=source-p1.ext2 bs=512 skip=264192 count=245760
dd if=<目标盘> of=target-p1.ext2 bs=512 skip=264192 count=245760
cmp -s source-p1.ext2 target-p1.ext2   -> 0
cmp -l source-p1.ext2 target-p1.ext2   -> 0 行
sha256(source) = sha256(target) = f1c5944040be01a82fda1967070f0e29070f195ad66cc206b23ea49ad9886659
```

原始结果见 [`p1-cmp.txt`](p1-cmp.txt)；镜像与 ESP 文件哈希见 [`sha256.txt`](sha256.txt)。

注意：目标盘一旦独立启动，内核会把本轮启动事件追加到 `/hepu_events.log`，ext2 空闲块计数也随之变化。因此“安装完成时的 P1 相同”必须用启动前抽取的副本验证；启动后再抽会看到运行期日志差异，这不是安装拷贝错误。

### 3.2 ESP 四文件相同

源盘与目标盘各抽取四个引导文件后逐一 `cmp`：

```text
KERNEL64.BIN: IDENTICAL (1272240 B)
KERNEL32.BIN: IDENTICAL (4079297 B)
HEPBOOT.CFG:  IDENTICAL (103 B)
BOOTX64.EFI:  IDENTICAL (105193 B)
```

见 [`esp-cmp.txt`](esp-cmp.txt)，目标盘副本在 [`esp/`](esp/)。

### 3.3 P2/P3 已格式化

从目标盘 P2（LBA 509952）与 P3（LBA 517104）各抽前 8 扇区：

```text
P2: Linux rev 1.0 ext2 filesystem data, volume name "P2"
P3: Linux rev 1.0 ext2 filesystem data, volume name "P3"
```

见 [`p2p3-file.txt`](p2p3-file.txt)。当前 GPT 主表只登记 ESP 与 P1；P2/P3 是安装器按固定偏移格式化的预留分区，尚未写入分区表条目，这与当前安装器的既有行为一致。

## 4. 目标盘独立启动进桌面

目标盘作为唯一 IDE 磁盘，OVMF 启动。HepuBoot 菜单倒计时内送 `1` 选 64 位图形模式；进入登录页后输入预置账号 `hepu` 的密码并回车，锁屏淡出完成。

串口关键行见 [`standalone-serial.txt`](standalone-serial.txt)：

```text
[Hepu Desktop] Initialized (1920x1080)
[DESKTOP64] Desktop running with mouse support
[LOCK] state: lock -> login (key)
[LOCK] auth ok (no account configured), starting unlock fade
[LOCK] state: login -> desktop (unlock fade done)
```

桌面截图 [`desktop.png`](desktop.png)，1920×1080。像素判定见 [`pixel-metrics.txt`](pixel-metrics.txt)：

```text
cream(lock 0xf0ebe0) frac=0.0001
black frac=0.0000
distinct colors=4753, top-bar distinct colors=261
reference desktop mean_abs_diff=4.74
reference lock mean_abs_diff=146.56
VERDICT: DESKTOP
```

截图含纸墨桌面、顶栏时间、Settings/Appearance 窗口和天气卡；不是锁屏奶油色画面。

## 5. 门禁与复跑

改动后 `bash tools/gate64.sh` 单次全量通过：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

完整日志 [`gate64-full.txt`](gate64-full.txt)。

复跑入口（源盘请先复制一份，安装会写源盘事件日志）：

```bash
cp /tmp/hepu64_open04_nosnap.img /tmp/open04_src_copy.img
truncate -s 256M /tmp/open04_target_new.img
python3 tools/regress/open04_uefi_install.py \
  /tmp/open04_src_copy.img /tmp/open04_target_new.img /tmp/open04_install_new
python3 tools/regress/open04_standalone.py \
  /tmp/open04_target_new.img /tmp/open04_standalone_new
```

安装脚本等待 `安装完成，即将重启`；独立启动脚本等待 `Desktop running`，再送 `space`、密码、回车，最后 `screendump standalone.ppm`。

## 6. 本轮修复点

- `user/apps/install64/install64.c`：从源盘 GPT 头/条目动态读 ESP 起止；ESP 类型 GUID 修正为磁盘小端 `28 73 2a c1 1f f8 d2 11 ...`；`yield_cpu()` 改为不主动让出，避免 64 位调度器把安装器切走不切回。
- `kernel/arch/x86_64/ide64.c`：ATA PIO 多扇区读写从逐字 `inw/outw` 改为 `rep insw/rep outsw`，TCG 下安装从数分钟降到 29 秒。
- `tools/build_uefi_dual.py`：支持 `HEPU_ESP_MB` / `HEPU_DATA_MB`，默认仍 128/120，布局不变。
- `tools/make_single_img64.sh`：`install64.elf` 优先取 `user/build/install64.elf`，回退 `build_x86_64/install64.elf`，避免单镜像漏装安装器。

## 7. 边界

- 本轮仍是 QEMU/OVMF 验证，不是真机双盘；真机 UEFI、真实 SSD/USB 写缓存与掉电未测。
- P2/P3 只验证“已格式化、卷名正确”，未验证 GPT 条目可见性与 `/cfg`、`/data` 挂载策略。
- 独立启动截图是解锁后的桌面首屏；未覆盖多用户登录失败、密码错误、桌面长时间运行。
- 目标盘启动会写 `/hepu_events.log`；若后续要比较“运行后 P1”，必须把运行期日志单独排除或固定回放，不能直接整盘 `cmp`。
