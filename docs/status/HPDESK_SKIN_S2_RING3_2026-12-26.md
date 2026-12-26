---
title: "hpdesk 外观迁入 S2a：统一标题栏与主题同步（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观迁入 S2a：统一标题栏与主题同步（2026-12-26）

> 范围：在 S1 浅暖外观首版基础上完成 S2 的前两项——消除内置应用双标题栏、让主题 1/2/3 在桌面与 6 个内置 GUI 应用间同步换肤。S2 剩余项（图标位图/字体精度、窗口布局/workspace/通知视觉、壁纸 0..5 与布局 0..4 持久化）与 S3 能力仍开放，不写成 S2 全部完成。
> 口径：`hpdesk` 仍是正统外观/能力基线；ring3 `/bin/udesk64.elf` 是唯一实现载体；本轮不改内核、不删除旧 `hpdesk.c`、不改变文本回退。

> **2026-12-26 后续进展**：S2b 第⑤项壁纸/布局持久化已完成，见 [HPDESK_SKIN_S2B_RING3_2026-12-26.md](HPDESK_SKIN_S2B_RING3_2026-12-26.md)；本页保留 S2a 当时状态与验证记录，S2 的第③（图标/字体精度）与第④（布局/workspace/通知视觉）项仍开放。

## 1. 完成内容

- **统一标题栏（消除双标题栏）**：6 个内置 GUI 应用（`terminal_gui`/`files_gui`/`tasks_gui`/`notes_gui`/`settings_gui`/`calculator_gui`）移除各自绘制的 34 px 内部顶栏与重复标题，只保留 compositor 的浅暖圆角窗口标题栏；各应用内容、按钮、列表/输入区、命中区整体上移 34 px 并重排，不改变窗口 IPC 协议与窗口尺寸。
- **运行时调色板**：`user/libhepuui/include/hepu/desk.h` 新增 `hui_palette_t g_hui_pal` 与 `hui_theme_read()/hui_theme_apply(theme)/hui_theme_load()/hui_theme_poll()`；`HUI_COLOR_*` 宏改为指向运行时调色板（未加载时默认仍为主题 1 hpdesk 浅暖色），新增 `HUI_COLOR_FIELD/ROW/ROW_ALT/INPUT` 语义色。
- **三主题调色对齐**：`hui_theme_apply(1/2/3)` 与 `desk_shell` 的 `load_pal(1/2/3)` 对齐：1=Cream Teal 浅暖色、2=Deep Teal 深色、3=Warm Amber 暖琥珀；窗口/标题/文字/弱化文字/按钮/边框/成功/错误/输入区/交替行均由同一调色板驱动。
- **应用同步换肤**：6 个内置应用启动时调用 `hui_theme_load()`；事件循环每 32 tick（约 0.3s）调用 `hui_theme_poll()`，检测 `/data/k2_theme` 变化后重绘并 `hdesk_commit`；`settings_gui` 点击主题色块写入 `/data/k2_theme` 后立即 `hui_theme_apply()` + 重绘；所有硬编码浅米色内容区替换为语义色（`HUI_COLOR_FIELD/ROW/ROW_ALT/INPUT`），计算器显示区/按键前景和设置主题卡标签背景也随主题变化。
- **未改动**：`desk_shell.c` 本步保持 S1 实现（已每帧 `read_theme`/`load_pal`）；IPC 消息、SHM 表面、启动器、外部 HUG3 应用入口与缺库错误横幅不变。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG，1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 构建 `udesk64.elf` + `libhepuui.a` + 6 个 GUI 应用 | 通过；无编译告警 | `artifact_sha256.txt` |
| `gate64.py --mode desktop --smp 2` | `GATE64-DESKTOP smp=2: PASS` | `gate64_desktop_smp2.txt` |
| 单标题栏 | Terminal/Settings/Files/Tasks/Notes/Calculator 截图均只见 compositor 圆角标题栏，无内部 34 px 顶栏；内容上移后无重叠、无越界 | `03-terminal-light.png`、`04-settings-light.png`、`11-six-windows-light.png` |
| 主题 2 深色同步 | Settings 点击 `DEEP TEAL` 后 `[SETTINGS-GUI] theme=2`；Settings、后台 Terminal、Calculator 与桌面均变深色；重新聚焦 Terminal 仍为深色 | `05-settings-dark.png`、`06-terminal-dark.png`、`07-calculator-dark.png`、`serial_s2_ui.txt` |
| 主题 3 暖琥珀同步 | Settings 切换到 `WARM AMBER` 后 `[SETTINGS-GUI] theme=3`；Settings/后台 Terminal/Calculator 与桌面均变暖琥珀 | `08-settings-amber.png`、`serial_s2_ui.txt` |
| 主题 1 浅暖恢复 | Settings 切回 `CREAM TEAL` 后 `[SETTINGS-GUI] theme=1`；桌面与后台应用恢复浅暖色 | `09-settings-light-restored.png`、`serial_s2_ui.txt` |
| 6 窗口/内置应用启动 | Terminal、Settings、Calculator、Files、Tasks、Notes 依次启动均打印 READY，任务条 6 chip，6 窗口截图正常 | `11-six-windows-light.png`、`serial_s2_ui.txt` |
| 稳定性 | 全程串口无 PANIC/EXCEPTION/STACK SMASH；桌面主循环结束仍存活 | `serial_s2_ui.txt` |
| 本轮回归边界 | 未重跑 32 位门禁、`gate64 --mode shell`、D2a 外部应用夹具与全量 `tools/gate.sh`；本轮验证为全新默认镜像的桌面/内置应用/主题链路 | 同上 |

## 3. 未完成（按路线继续）

1. **S2 剩余**：hpdesk 图标位图集/语义图标与字体/圆角/阴影精度；窗口布局、workspace 指示、通知视觉对齐；壁纸选择与布局持久化（`wallpaper 0..5`、`wallpaper_layout 0..4`）。
2. **S3 能力**：锁屏/登录、OOBE 首启、控制中心（网络/音量/亮度/电源）、通知/右键菜单、实时天气联网、应用商店/设备/磁盘管理等入口。
3. **S4 收口**：与用户确认最终命名及旧 `hpdesk.c` 处置。
4. 主题同步方式为应用轮询 `/data/k2_theme`（约 0.3s），不是 IPC 推送；当前已满足内置 6 应用同步，外部 HUG3 应用自行绘制，不强制其配色。

## 4. 代码落点与证据

- 代码：`user/libhepuui/include/hepu/desk.h`、`user/libhepuui/src/desk_client.c`、`user/apps/k2apps/{terminal_gui,files_gui,tasks_gui,notes_gui,settings_gui}.c`、`user/apps/calculator_gui/calculator_gui.c`。
- 证据目录：`docs/status/evidence-hpdesk-skin-s2-2026-12-26/`（10 张截图、`serial_s2_ui.txt`、`gate64_desktop_smp2.txt`、`artifact_sha256.txt`）。
- 前置 S1：[HPDESK_SKIN_RING3_2026-12-26.md](HPDESK_SKIN_RING3_2026-12-26.md)；路线：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。
