---
title: "hpdesk 外观迁入 ring3 桌面首版（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---

# hpdesk 外观迁入 ring3 桌面首版（2026-12-26）

> **后续进展（2026-12-26）**：S2a 已完成统一标题栏（消除双标题栏）与主题 1/2/3 桌面/内置应用同步换肤，见 [HPDESK_SKIN_S2_RING3_2026-12-26.md](HPDESK_SKIN_S2_RING3_2026-12-26.md)；下文第 3 节第 1、5 条为 S1 当时边界，现已被 S2a 解决。
>
> 本轮只做“先迁外观”：把 hpdesk 0.69.3 浅暖色默认桌面外观迁到当前 64 位 ring3 桌面骨架（`/bin/udesk64.elf`，`user/apps/desk_shell/desk_shell.c`），保留已跑通的 ring3 窗口合成、IPC/SHM、外部 HUG3 应用启动、文本回退与 K2 窗口能力。完整 hpdesk 能力（锁屏/登录/OOBE/控制中心/壁纸设置/实时天气等）尚未迁完，不写成“已经和 hpdesk 等价”。
>
> 方向纠偏：hpdesk 是正统桌面外观与能力基线，不再写成“待退役/源码退役清理”；当前 ring3 桌面是唯一实现载体，后续逐项把 hpdesk 外观与能力迁入；旧 `kernel/shared/desktop/hpdesk.c` 继续保留为基线/参考，最终命名与旧源码处置在功能对齐并确认后再决定。详见 [桌面迁入路线](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。

## 1. 完成内容

- **壁纸与空桌面**：1024×768 渐变壁纸（深青蓝→橄榄绿，缓存 1024×768 像素，超出时回落分段渐变）；左上大号暖金时钟 + 日期（读取 RTC，`time()` 本地墙钟，每分钟刷新）；底部居中浅色胶囊指示条（仅无窗口时显示）。
- **顶部胶囊栏**：左侧状态胶囊（3 圆点 + HEPU）；居中时钟胶囊（实时 HH:MM）；右侧状态胶囊（WiFi/音量/设置/电源图标）；电源按钮沿用“3 秒内再次点击确认退出”，退出后仍走内核文本回退；不再有底部 7 项 Dock。
- **左侧可收起侧栏**：默认收起为左侧圆角把手 `>`；展开为 280×566 奶油面板，顶部 `APPS` / `WEATHER` 两个胶囊 tab 与 `<<` 折叠按钮；`APPS` 页 3 列图标网格（内置 6 个应用 + 最多 8 个注册表外部应用，最多 5 行 15 格）；`WEATHER` 页为离线占位卡。
- **外部 HUG3 应用入口并入侧栏**：原右侧 `INSTALLED APPS` 面板移除，`/data/apps/registry.tsv` 的 `name` 作为图标网格项显示（首字母图标 + 11 字符截断标签），点击仍调用 `/bin/hepu-runapp.elf <app_id>`；缺运行库仍写 `/tmp/hepu-runapp.err` 并在底部显示红色错误横幅（约 450 tick）。
- **桌面天气卡片**：右下角 152×106 奶油圆角卡片 `WEATHER / NO NETWORK / OFFLINE - TAP CARD / CHANGE`；点击打开侧栏 Weather tab；当前无联网天气取数，不伪装实时数据。
- **窗口外观与任务条**：浅暖色圆角窗口（阴影、奶油标题栏、深棕文字、细描边、三枚圆形标题按钮：关闭/最大化/最小化）；任务条只在有窗口时出现于底部居中（奶油胶囊 + 窗口 chip，最小化仍可恢复），最多 6 窗口逻辑不变。
- **内置应用浅色化**：`user/libhepuui/include/hepu/desk.h` 全局调色板切换为 hpdesk 浅暖色；`terminal_gui`/`files_gui`/`tasks_gui`/`notes_gui`/`calculator_gui` 内部硬编码深色内容区改为浅米色，`settings_gui` 主题名/色块/文案更新为 `CREAM TEAL` / `DEEP TEAL` / `WARM AMBER` 与 `HPDESK RING3 APPEARANCE`。
- **主题**：默认 `/data/k2_theme` 缺失/为 1 时为 hpdesk 浅暖色；2/3 保留深青与暖琥珀桌面调色板；本轮未让内置应用随 2/3 动态换肤（记入 `OPEN-DESK-SKIN-01`）。
- **侧栏交互**：点击把手打开；点 tab 切换；点击应用图标启动并自动收起侧栏；点面板空白不发事件；点面板外关闭侧栏后继续处理窗口/任务条/桌面点击；ESC 在无顶层窗口时关闭侧栏。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG，1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 构建 `udesk64.elf` + 6 个 GUI 应用 | 通过；`udesk64.elf` 35,776 B（BSS 3.15 MiB 壁纸缓存），无编译告警 | `artifact_sha256.txt` |
| `gate64.py --mode desktop --smp 2` | `GATE64-DESKTOP smp=2: PASS`；串口有 `[UDESK] main loop alive, input active`，无 PANIC/EXCEPTION/STACK SMASH | `gate64_desktop_smp2.txt` |
| 空桌面启动/截图 | 渐变壁纸、胶囊顶栏、大时钟日期、左侧把手、天气卡、底部胶囊指示条正常；RTC 日期 `SATURDAY DECEMBER 26`、时间实时 | `01-desktop.png`、`serial_desktop_ui.txt` |
| 侧栏 Apps 页 + 内置应用启动 | 6 个内置应用 3 列网格显示；点击 Terminal 启动并出窗口，`[TERM-GUI] READY`，窗口可交互 | `02-sidebar-apps.png`、`03-terminal-window.png`、`04-sidebar-over-window.png`、`serial_desktop_ui.txt` |
| 侧栏点击 Files | 点击图标启动 Files 窗口；浅色文件列表/路径栏可读，任务条显示 TERMINAL + FILES 两 chip | `05-files-window.png` |
| Weather tab / Settings | 点击 Weather tab 显示离线天气页；点击 Settings 图标出设置窗口（三主题色块 + 当前主题）；均无异常关键字 | `06-weather-tab.png`、`07-settings-window.png`、`serial_weather_settings.txt` |
| D2a 外部 HUG3 应用（外观迁移后回归） | 3 个测试外部应用出现在侧栏第 3 行（D2 DEMO / MISSING X11 / D2 LINUX）；native64 `D2-NATIVE-APP-OK`、缺 requires 报错并出红横幅、linux64 `D2-LINUX-APP-OK cwd=/data/apps/com.hepu.d2linux` 全通过；全程无 PANIC/EXCEPTION/STACK SMASH | `08-sidebar-installed-hug3-apps.png`、`09-missing-requires-banner.png`、`serial_d2_external_apps.txt` |
| 临时夹具说明 | D2a 外部应用回归在 `/tmp/hpdesk_d2.img`（基于 D2a 夹具镜像替换新 `/bin/*.elf`，snapshot 启动，不改仓库/旧证据）执行 | 同上 |

## 3. 尚未完成与保留边界（不写成已完成）

1. **窗口双标题栏**：ring3 外壳标题栏与内置应用自带的 34 px 顶栏同时存在（如 `TERMINAL` + `TERMINAL /BIN/SHELL.ELF`），是本轮外观首版的明显视觉差距；需在 S2 统一应用顶栏/标题栏设计。登记 `OPEN-DESK-SKIN-01`。
2. **完整外观与能力未迁**：锁屏/登录、OOBE 首启、控制中心、通知/右键菜单、壁纸选择与布局持久化（0..5 / 0..4）、主题切换时应用同步换肤、实时天气联网取数均未迁入；当前天气卡与 Weather tab 只显示离线占位。
3. **字体/图标精度**：仍使用 5×7 ASCII 像素字库；侧栏图标为本轮用矩形/圆/文字重绘的近似图标，不是 hpdesk `hs_icons_data.h` 位图集；无中文字形。
4. **D2 外部应用回归交互变化**：入口从右侧面板改为侧栏 Apps 网格，旧 D2a 文档/脚本中的 `(914,96)` 等坐标只适用于旧右侧面板历史证据；功能链路已回归通过。
5. **主题 2/3**：桌面调色板有深青/暖琥珀两套，但内置应用仍固定浅暖色 `HUI_COLOR_*`，切换后会出现浅色应用内容区；默认主题 1 为 hpdesk 浅暖色。

## 4. 代码落点与证据

- 代码：`user/apps/desk_shell/desk_shell.c`、`user/libhepuui/include/hepu/desk.h`、`user/apps/k2apps/{terminal_gui,files_gui,tasks_gui,notes_gui,settings_gui}.c`、`user/apps/calculator_gui/calculator_gui.c`。
- 展示页截图：`docs/assets/desktop-hpdesk-skin-2026-12-26.png`、`docs/assets/sidebar-apps-hpdesk-skin-2026-12-26.png`。
- 证据目录：`docs/status/evidence-hpdesk-skin-2026-12-26/`（9 张截图、3 份串口、gate64 输出、产物/截图/镜像 sha256）。
- 后续路线与优先级：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。
