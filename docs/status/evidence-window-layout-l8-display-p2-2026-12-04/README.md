# L8 Settings 屏幕页 P2：真实分辨率切换（Bochs VBE）

日期：2026-12-04
范围：`kernel/arch/x86_64/gfx64.c`、`kernel/shared/desktop/hpdesk.c`、`kernel/arch/x86_64/hsinput.c`
基线：`b97e2a6 feat(ui): L8 Settings 屏幕页 P1 控件`

## 目标

在 P1 的 Windows 设置式“屏幕 / Display”页上，把分辨率区从“写 `HEPBOOT.CFG`、重启生效”升级为可立即切换；没有运行时能力的后端必须继续诚实回退，不伪造切换。

## 实现

- `gfx64` 新增四项运行时模式表：`1024x768`、`1280x720`、`1600x900`、`1920x1080`。只有 Bochs dispi ID 在 `0xB0C0..0xB0C5` 时才报告能力。
- `gfx64_switch_runtime_mode()` 写 XRES/YRES/BPP=32/VIRT_W/VIRT_H，回读校验并确认 LFB BAR 不变；失败恢复旧模式。
- 切换成功后 `gfx64_clear_all()` 按新 pitch 清前台与后台缓冲，避免旧 pitch 数据形成斜纹/残影。
- 后台缓冲按支持的最大模式 `1920×1080×4` 一次分配；避免启动在小分辨率时只分配 3 MB，运行中切回 1920 越界。
- `hpdesk_apply_screen_size()` 同步桌面宽高：最大化/全屏铺满；普通窗口超屏时缩到 `screen - 8 DIP` 并夹紧；不按比例缩放字号。
- `hs_input_set_screen()` 同步输入层边界；`desk_surface_get()` 重同步桌面表面宽度。
- 壁纸缓存重建前释放旧缓存，`WP_CACHE_MAX_W=1280`；分配失败铺主题底色，不黑屏。
- 设置页分辨率按钮统一走 `hs_display_apply_res()`：有运行时模式时立即切换并写启动配置；无运行时模式时只写配置并提示重启。推荐行仍为“需要 EDID（当前未检测到）”，不硬写 2560×1440。

## 运行环境

- QEMU：`qemu-system-x86_64`，`-vga std`（Bochs VBE/dispi）
- 内存：1024 MB，SMP 1
- 显示：QMP `screendump`，无窗口
- 镜像：单 BIOS 镜像，ext2 根分区，已注入最终 64 位内核
- 配置：`display.conf` 为 `scale=100` 或 `scale=200`，`resolution=1920x1080`

## 取证矩阵

| # | 起点 | 操作 | 结果 | 证据 |
|---|---|---|---|---|
| 1 | 1920×1080 @100% | 打开 Settings → 屏幕 | 显示 4 个运行时模式，当前 1920×1080，`Applies now (Bochs VBE)` | `01_100_display_1920.png` |
| 2 | 1920×1080 | 点 1280×720 | `[DISPLAY] live mode 1920x1080 -> 1280x720 rc=0`，截图 1280×720，当前徽标 1280×720，Settings 夹到右下 | `02_100_switch_1280.png` |
| 3 | 1280×720 | 点 1024×768 | `[DISPLAY] live mode 1280x720 -> 1024x768 rc=0`，截图 1024×768，当前徽标 1024×768 | `03_100_switch_1024.png` |
| 4 | 1024×768 | 点 1600×900 | `[DISPLAY] live mode 1024x768 -> 1600x900 rc=0`，截图 1600×900，窗口仍保持 600×560 并夹紧 | `04_100_switch_1600.png` |
| 5 | 1600×900 | 点 1920×1080 | `[DISPLAY] live mode 1600x900 -> 1920x1080 rc=0`，截图 1920×1080，背景正常、无残影 | `05_100_back_1920.png` |
| 6 | 1920×1080 @200% | 打开屏幕页 | 200% 首屏，运行时模式表可见 | `06_200_display_1920.png` |
| 7 | 1920×1080 @200% | 点 1280×720 | `[DISPLAY] live mode 1920x1080 -> 1280x720 rc=0`；Settings 由 1200×920 夹到 1200×704，页面仍完整滚动，当前 1280×720 | `07_200_switch_1280.png` |
| 8 | 1280×720 @200% | 点 1920×1080 | `[DISPLAY] live mode 1280x720 -> 1920x1080 rc=0`；窗口恢复 1200×920 | `08_200_back_1920.png` |

完整串口日志：`serial_100.log`、`serial_200.log`。

## 关键串口

```text
[DISPLAY] runtime modes available: 1024x768 1280x720 1600x900 1920x1080
[GFX64] Mode set: 0x500x0x2D0x0x20 pitch=0x1400
[DISPLAY] desktop screen -> 1280x720
[DISPLAY] resolution write failed
[DISPLAY] live mode 1920x1080 -> 1280x720 rc=0
[GFX64] Mode set: 0x400x0x300x0x20 pitch=0x1000
[DISPLAY] live mode 1280x720 -> 1024x768 rc=0
[GFX64] Mode set: 0x640x0x384x0x20 pitch=0x1900
[DISPLAY] live mode 1024x768 -> 1600x900 rc=0
[GFX64] Mode set: 0x780x0x438x0x20 pitch=0x1E00
[DISPLAY] live mode 1600x900 -> 1920x1080 rc=0
```

`resolution write failed` 是预期：本测试镜像为单 BIOS 镜像，没有 FAT32 ESP 可写 `HEPBOOT.CFG`。设置页会提示 `Applied now (boot config not writable).`，不伪装持久化；切换本身仍成功。

## 已知限制

- 运行时切换仅 64 位 Bochs VBE/dispi；32 位仍走“写配置、重启生效”。
- 模式表最大 1920×1080；1440p/4K 未支持（后台缓冲按启动分辨率一次分配，约 8.3 MB）。
- 200% 启动仍有既有 `KHEAP OOM req=4416000`，页面可正常渲染；`08_200_back_1920.png` 中桌面背景回落到主题底色，属于该既有内存限制，不是本次切换引入的黑屏/残影。
- 窗口被小分辨率夹紧后，切回大分辨率不会自动回到原位置；当前明确保留物理尺寸与夹紧位置，不按比例重排。
- 无 EDID，推荐行保持“需要 EDID”，不推断显示器原生分辨率。
- 持久化依赖 UEFI `HEPBOOT.CFG`；需在带 FAT32 ESP 的 UEFI 镜像验证写成功路径。

## 校验

```sh
sha256sum -c SHA256SUMS
```

## 统一门禁

`bash tools/gate.sh` 最终结果：`GATE: PASS`，8/8 全过；日志见 `gate.log`。

```text
[3/8] VFS 跨启动 PASS
[4/8] p3-security 带盘真实 2/2/0
[5/8] kunit 连续 3 次启动 ALL PASS
[6/8] 64 位运行时 shell UP/SMP2 + desktop SMP2 PASS
[7/8] 布局审计 PASS，矩阵 612 单元格 0 失败
[8/8] GATE: PASS
```
