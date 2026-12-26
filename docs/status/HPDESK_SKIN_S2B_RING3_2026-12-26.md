---
title: "hpdesk 外观迁入 S2b：壁纸/布局持久化与主题联动（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观迁入 S2b：壁纸/布局持久化与主题联动（2026-12-26）

> 范围：完成 S2 路线第⑤项——壁纸选择与布局持久化（`wallpaper 0..5`、`wallpaper_layout 0..4`）。S2 第③项（hpdesk 图标位图/字体精度）与第④项（窗口布局/workspace 指示/通知视觉）以及 S3 能力仍开放，不写成 S2 全部完成。
> 口径：`hpdesk` 仍是正统外观基线；ring3 `/bin/udesk64.elf` 是唯一实现载体；本轮不改内核、不删除旧 `hpdesk.c`、不改变文本回退。

## 1. 完成内容

- **持久化键与默认值**：新增 `/data/k2_wallpaper`（`0..5`，缺省 `0`）与 `/data/k2_wallpaper_layout`（`0..4`，缺省 `0`），由 `settings_gui` 写入、`desk_shell` 每帧读取；非法/缺失值回退默认。
- **壁纸预设（程序化）**：`desk_shell` 新增 `wp_sample(style, theme, u, v)`：`0=DEFAULT`（保持 S1/S2a 主题渐变）、`1=DUSK`（紫→橙天空 + 近似落日）、`2=OCEAN`（深青→蓝）、`3=SUNRISE`（紫红→暖橙）、`4=FOREST`（深绿→浅绿）、`5=SOLID`（当前主题 `g_pal.bg`）；`desk_pal_t` 新增 `bg` 字段，三主题（1/2/3）分别对应浅暖/深色/暖琥珀底色。
- **壁纸布局**：`desk_shell` 的 `build_bg_cache(theme, style, layout, w, h)` 支持 `0=FILL`（铺满）、`1=FIT`（居中 16:9 区域，其余填 `g_pal.bg` 形成上下留边）、`2=STRETCH`（当前与 FILL 相同铺满，按 16:9 虚拟源拉伸）、`3=TILE`（256×144 重复平铺）、`4=CENTER`（512×288 居中、其余填底色）；缓存键含 theme/wp/layout/宽高，状态变化时串口打印 `[DESK-SHELL] wallpaper=<NAME>(n) layout=<NAME>(n)`。
- **Settings 控制**：`settings_gui.c` 窗口高度 `420→540`；在主题卡（`THEME_Y=112`）下新增 `WALLPAPER - CLICK A STYLE` 6 个按钮（`WP_Y=238`，88×30）与 `WALLPAPER LAYOUT` 5 个按钮（`LAYOUT_Y=306`，106×28），选中项用 `HUI_COLOR_ACCENT` 高亮；点击写 `/data/k2_wallpaper` / `/data/k2_wallpaper_layout` 并重绘，串口分别打印 `[SETTINGS-GUI] wallpaper=<n>` / `layout=<n>`；启动时读取三份配置并打印 `READY pid=... theme=... wallpaper=... layout=...`。底部状态行显示 `THEME ... WALLPAPER ... LAYOUT ... ESC=EXIT`，STARTUP/SERVICES 文案下移不重叠。
- **同步与去闪回**：`settings_gui` 写配置改为同名 1 字节覆盖写、不先 `unlink`，避免 `desk_shell` 在删/建间隙读到缺省值造成一帧默认壁纸；`user/ulib.h` 的 `open()` 包装由 `syscall2` 改为 `syscall3(..., 0)`，显式把创建 mode 传 0，避免内核把 `rdx` 残留值当创建权限位（FS 收到 mode=0 才默认落 0644）。
- **与 hpdesk 的差异（如实标注）**：当前 0..5 是程序化预设，不是 hpdesk 的 PNG 图片壁纸；编号并非与 hpdesk 图片壁纸一一等价（例如本处 2=OCEAN、hpdesk 的 PNG 编号语义不同）；`STRETCH` 目前与 `FILL` 等价，PNG 解码/图片壁纸目录（`/usr/share/wallpapers/wallpaper*.png`）与逐像素缩放仍属后续工作。
- **未改动**：窗口 IPC/SHM 协议、启动器、外部 HUG3 应用入口与缺库横幅不变；未改 32 位桌面。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG，1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 构建 `udesk64.elf`、`settings_gui.elf`、`libhepuui.a`、6 个内置 GUI 应用等 | 通过；无编译告警 | `artifact_sha256.txt` |
| `gate64.py --mode desktop --smp 2` | `GATE64-DESKTOP smp=2: PASS` | `gate64_desktop_smp2.txt`、`gate64_desktop_smp2.serial.txt` |
| Settings 新界面 | 首启 `READY ... theme=1 wallpaper=0 layout=0`；窗口 620×540 内主题卡、6 壁纸按钮、5 布局按钮、STARTUP/SERVICES 与底部状态行无重叠 | `02-settings-default.png`、`serial_s2b_ui.txt` |
| 壁纸切换 | 点击 `DUSK`→`[SETTINGS-GUI] wallpaper=1`、`[DESK-SHELL] wallpaper=DUSK(1) layout=FILL(0)`，桌面右侧/底部可见紫橙渐变+落日；点击 `OCEAN`→`wallpaper=2`、`DESK-SHELL wallpaper=OCEAN(2)`，桌面变深青→蓝渐变 | `03-wallpaper-dusk.png`、`04-wallpaper-ocean.png`、`serial_s2b_ui.txt` |
| 布局切换（Ocean） | 点击 `TILE`→`layout=3`，`DESK-SHELL wallpaper=OCEAN(2) layout=TILE(3)`，桌面可见 256×144 平铺分带；点击 `FIT`→`layout=1`，`DESK-SHELL wallpaper=OCEAN(2) layout=FIT(1)`，桌面上下出现主题底色留边、16:9 区域居中 | `05-ocean-tile.png`、`06-ocean-fit.png`、`serial_s2b_ui.txt` |
| Solid + 深色主题 | 点击 `SOLID`→`wallpaper=5`，`DESK-SHELL wallpaper=SOLID(5) layout=FIT(1)`，桌面与窗口随底色一致；点击 `DEEP TEAL`→`theme=2`，`[HEPUUI] theme changed=2`，窗口与底色切换为深色 | `07-solid-fit.png`、`08-solid-dark.png`、`serial_s2b_ui.txt` |
| 持久化启动读取 | 镜像副本 ext2 根分区预置 `/data/k2_wallpaper=2`、`/data/k2_wallpaper_layout=1`，全新启动串口即报 `[DESK-SHELL] wallpaper=OCEAN(2) layout=FIT(1)`，空桌面呈 Ocean 16:9 居中 + 上下主题底色，顶部时钟/日期/天气卡正常 | `10-persist-ocean-fit.png`、`serial_s2b_persist.txt` |
| 稳定性 | 交互测试与持久化测试全程串口无 PANIC/EXCEPTION/STACK SMASH；桌面主循环结束仍存活；Settings 连接在最终镜像上又连续 2 次快速启动复测通过 | `serial_s2b_ui.txt`、`serial_s2b_persist.txt` |
| 回归边界 | 未重跑 32 位门禁、`gate64 --mode shell`、D2a 外部应用夹具与全量 `tools/gate.sh`；本轮验证对象为全新默认镜像的桌面/内置应用/壁纸布局链路 | 同上 |

## 3. 未完成与保留边界

1. **S2 剩余**：③ hpdesk 图标位图集/语义图标与字体/圆角/阴影精度（**2026-12-26 更新：③a 字体/图标位图/Xcursor/顶栏侧栏几何已由 [HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md](HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md) 完成；PNG 图片壁纸与真实缩放/STRETCH 仍待做**）；④ 窗口布局、workspace 指示、通知视觉对齐。
2. **壁纸后续**：PNG 图片壁纸解码与 `wallpaper*.png` 资产迁入；`STRETCH` 与 `FILL` 的逐像素差异；非 16:9 屏幕的实际缩放策略。
3. **S2b 迭代遗留观察**：首次两轮 S2b 测试曾出现 `[HEPUUI] FAIL desk.pid not found`→Settings 连接失败；重建镜像（含 `ulib.h open()` mode=0 修复与写配置去 `unlink`）后未再复现（交互 1 轮 + 持久化 1 轮 + 快速复测 2 轮均 `CONNECTED/READY`）。根因尚未最终定位，已按用户偏好登记 `OPEN-DESK-PID-01`（P2），不静默跳过。
4. **S3 能力**：锁屏/登录、OOBE 首启、控制中心（网络/音量/亮度/电源）、通知/右键菜单、实时天气联网、应用商店/设备/磁盘管理等入口未迁。
5. **S4 收口**：与用户确认最终命名及旧 `hpdesk.c` 处置。

## 4. 代码落点与证据

- 代码：`user/apps/desk_shell/desk_shell.c`、`user/apps/k2apps/settings_gui.c`、`user/ulib.h`。
- 证据目录：`docs/status/evidence-hpdesk-skin-s2b-2026-12-26/`（9 张截图：`01-default-desktop.png`、`02-settings-default.png`、`03-wallpaper-dusk.png`、`04-wallpaper-ocean.png`、`05-ocean-tile.png`、`06-ocean-fit.png`、`07-solid-fit.png`、`08-solid-dark.png`、`10-persist-ocean-fit.png`；`serial_s2b_ui.txt`、`serial_s2b_persist.txt`、`gate64_desktop_smp2.txt`、`gate64_desktop_smp2.serial.txt`、`artifact_sha256.txt`）。
- 展示资产：`docs/assets/settings-wallpaper-s2b-2026-12-26.png`、`docs/assets/wallpaper-ocean-fit-s2b-2026-12-26.png`。
- 前置：[HPDESK_SKIN_S2_RING3_2026-12-26.md](HPDESK_SKIN_S2_RING3_2026-12-26.md)（S2a）；路线：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。