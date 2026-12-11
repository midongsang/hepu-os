# P2 默认桌面切换证据（2026-12-12）

## 结论

`udesk` 已注册为默认桌面，优先于内核 `hpdesk`：

- 32 位默认启动 `/bin/udesk.elf`
- 64 位默认启动 `/bin/udesk64.elf`
- 文件缺失或加载失败时回退 `hpdesk`，并跳过 `autostart.cmd`，避免再次拉起用户桌面形成循环

## 32 位默认桌面

镜像：`/tmp/hepu_default32.img`（已删除 `/etc/hepushell/autostart.cmd`）

串口关键输出见 `32-serial.log`：

```text
[EDESKTOP] desk_start on 32-bit
[UPROC] exec path=/bin/udesk.elf
[UDESK] start: 32-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
```

没有出现 `[Hepu Desktop] Initialized`，说明启动者是用户桌面，不是内核桌面。

截图：`32-default.jpg`

## 64 位默认桌面

镜像：`/tmp/hepu_default64.img`，由 `tools/make_single_img64.sh` 生成，包含 `/bin/udesk64.elf`。

串口关键输出见 `64-serial.log`：

```text
[DESKTOP64] Desktop initialized: 1920x1080
[UDESK] start: 64-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
```

没有出现 `[Hepu Desktop] Initialized` 或 `[DESKTOP64] Hepu Desktop started via desk_registry`。

截图：`64-default.jpg`

## 64 位回退验证

从 64 位测试镜像中删除 `/bin/udesk64.elf`，重新启动。

串口关键输出见 `64-fallback-serial.log`：

```text
[UPROC] exec path=/bin/udesk64.elf rc=-2
[Hepu Desktop] Initialized (1920x1080)
[DESKTOP64] Hepu Desktop started via desk_registry
```

没有出现 `[UDESK] start`，说明加载失败后确实回退到内核桌面。

截图：`64-fallback.jpg`

## 验证环境

- QEMU：仓库内 `.toolchain/pkg` 提供的 `qemu-system-x86_64`
- 显示：`-display none -vnc`
- 串口：`-serial file:...`
- 截图：QMP `screendump`

## 未覆盖

- 32 位文件缺失回退未单独构造；回退分支由 64 位实测覆盖。
- 用户桌面启动后立即崩溃的自动回退未实现。

## 64 位交互

同一 64 位默认镜像，QEMU `usb-tablet` + `input-send-event`：

- 标题栏拖拽：`64-drag.jpg`，WM 窗口从默认位置拖到 (650,384)
- 关闭窗口：`64-close-system.jpg`，SYSTEM 窗口关闭后只剩 WM

说明：QMP 只发按键不发移动时，PS/2 按钮状态不会被轮询到；拖拽/关闭前需要同时发一次相对移动，这是测试夹具行为，不是桌面逻辑。

## 32 位磁盘完整引导

以前 32 位只用 QEMU `-kernel` 验证，磁盘引导仍是旧 CD-ROM/LBA500 路径。现补成标准
BIOS 磁盘链路：

- 构建：`tools/make_32bit_disk.sh`
- 布局：MBR@LBA0 → stage2@LBA34 → 32 位内核@LBA100
- 全流程不传 `-kernel`，QEMU 直接 `-drive file=...`

串口关键输出见 `32-disk-serial.txt`：

```text
[EDESKTOP] desk_start on 32-bit
[UPROC] exec path=/bin/udesk.elf src=initrd size=18448
[UDESK] start: 32-bit user desktop
[UDESK] fb_acquire ok, owner=this pid
[UDESK] main loop alive, input active
```

截图：`32-disk.jpg`

### 根因

`tools/hepboot/hepboot.S` 在 `CS.D=0` 的 16 位代码段里用 `.long` 编码远跳转，CPU 只读
16 位 offset，随后把 0x0008 的高半当作选择子 0，触发 #GP → 三重故障。改为 16 位
远跳转进入低地址 `pm_final`，进入 32 位代码段后再用 32 位远跳转跳到 1MB 内核。
