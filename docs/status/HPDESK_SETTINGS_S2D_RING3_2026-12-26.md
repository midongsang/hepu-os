---
title: "hpdesk 外观 S2d：ring3 完整设置中心 8 页壳与 Appearance 真实后端（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观 S2d：ring3 完整设置中心 8 页壳与 Appearance 真实后端（2026-12-26）

> 范围：重写 64 位 ring3 `settings_gui`（`user/apps/k2apps/settings_gui.c`）为 800×540 设置中心：左侧 8 页导航（Appearance / Panels / System / About / Display / Accounts / Battery / Input）+ 右侧内容页 + 底部真实设置状态栏；只改该应用，不改内核/桌面合成器/32 位桌面。

## 1. 完成内容

- **8 页导航壳**：左侧 168 px 导航栏（`SETTINGS` 标题 + `HEPUOS 0.69.3 - RING3` 副标题 + 8 项页面列表），当前页用强调色整行高亮；支持鼠标点击、键盘 Up/Down 翻页（`0x90/0x91`）、Esc 关闭；应用表面 800×540（窗口含 28 px 标题栏为 800×568），表面尺寸在 compositor 上限 800×600 内，1024×768 下 x=22,y=76 完整可见。
- **Appearance（真实后端，全部保留并重排）**：
  - 3 主题卡片（CREAM TEAL / DEEP TEAL / WARM AMBER）点击写 `/data/k2_theme`，`hui_theme_apply()` 即时换肤并高亮当前项（键盘 1/2/3 仅在 Appearance 生效）；
  - 6 壁纸（DEFAULT/WARM/SANTORINI/DUSK/OCEAN/SOLID）写 `/data/k2_wallpaper`；
  - 5 布局（FILL/FIT/STRETCH/TILE/CENTER）写 `/data/k2_wallpaper_layout`；
  - 3 顶栏模式（FULL/COMPACT/HIDDEN）写 `/data/k2_topbar`；底部状态栏只显示真实生效的 `THEME/WALLPAPER/LAYOUT/TOPBAR` 数值；
  - 保留启动回退文本控制台说明与 `/data/k2_*` 持久化说明。
- **About（真实只读信息）**：`OS VERSION`（HEPUOS 0.69.3）、`DESKTOP`（/BIN/UDESK64.ELF (RING3)）、`ARCHITECTURE`（X86_64）、`GRAPHICS`（IPC CONTROL + SHM SURFACES）、`FALLBACK`（80X25 TEXT CONSOLE + SHELL）、`SETTINGS CENTER`（S2D 8-PAGE SHELL）；只读行点击仅打印日志。
- **其余 6 页（无真实后端，禁用并标注 `PENDING BACKEND`）**：
  - Panels：APPS SIDEBAR / WEATHER CARD / TASKBAR / NOTIFICATIONS；
  - System：LANGUAGE & REGION / DATE & TIME / SERVICES & STARTUP / STORAGE & UPDATES；
  - Display：RESOLUTION / UI SCALE / REFRESH RATE / NIGHT LIGHT；
  - Accounts：USER ACCOUNTS / LOCK SCREEN / SIGN-IN OPTIONS / PASSWORD；
  - Battery：BATTERY STATUS / POWER MODE / CHARGE LIMIT / POWER PROFILES；
  - Input：KEYBOARD LAYOUT / MOUSE & TOUCHPAD / INPUT METHODS / IME / KEYBOARD SHORTCUTS；
  - 行样式为只读卡片 + 右侧 `PENDING BACKEND`，点击仅打印 `[SETTINGS-GUI] disabled page=N item=M name=...`，不改状态、不做假开关。
- 说明：顶栏三模式当前在 Appearance 中配置（真实后端）；Panels 的显隐开关等仍需 S3e 后端，未重复放置假控件。

## 2. QEMU 验证（1024×768，SMP2，全新默认镜像）

| 场景 | 结果 | 证据 |
|---|---|---|
| 启动器输入 `set` + 回车打开 Settings | 800×540 设置中心，Appearance 默认页完整渲染 | `01-appearance.png` |
| 点击左栏 8 页依次切换 | `page=1..7` 日志完整，每页标题/副标题/内容正确 | `02-panels.png` … `08-input.png`、`serial.txt` |
| Input 页点击第一项（禁用项） | 仅记录 `disabled page=7 item=0 name=KEYBOARD LAYOUT`，页面/状态不变 | `09-input-disabled-click.png` |
| Appearance 点击主题 2 | `theme=2`，立即切为 DEEP TEAL 深色主题，全窗口/顶栏换肤 | `10-appearance-theme2-dark.png` |
| 主题 2 下点击 DUSK / STRETCH / COMPACT | `wallpaper=3` / `layout=2` / `topbar=1`；`desk_shell` 串口出现 `wallpaper=DUSK(3) layout=STRETCH(2)`、`topbar=COMPACT(1)` | `11-appearance-theme2-dusk-stretch-compact.png`、`serial.txt` |
| 恢复主题 1 / DEFAULT / FILL / FULL | `theme=1`/`wallpaper=0`/`layout=0`/`topbar=0`，`desk_shell` 出现 `wallpaper=DEFAULT(0) layout=FILL(0)`、`topbar=FULL(0)` | `12-appearance-restored-defaults.png` |
| 键盘 Down/Up 翻页 | 从 Appearance → Panels → Appearance，日志 `page=1`/`page=0` | `13-keyboard-down-panels.png`、`serial.txt` |
| Esc 关闭设置窗口 | 窗口关闭回桌面，`[SETTINGS-GUI] EXIT` | `14-settings-closed.png` |
| 稳定性与门禁 | 0 `PANIC` / 0 `EXCEPTION` / 0 `STACK SMASH`；`gate64 --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS、`check_boot_layout.py` OK | `serial.txt`、`gate64-*.txt` |

## 3. 证据与展示图

- 证据目录：`docs/status/evidence-hpdesk-settings-s2d-2026-12-26/`（14 张截图、串口、门禁日志、`summary.txt`、`artifact_sha256.txt`）
- 展示图：`docs/assets/settings-s2d-appearance-2026-12-26.png`、`docs/assets/settings-s2d-dark-options-2026-12-26.png`、`docs/assets/settings-s2d-about-2026-12-26.png`、`docs/assets/settings-s2d-pending-2026-12-26.png`

## 4. 边界与后续

- 仅 Appearance 为完整真实设置页；About 为静态只读基线信息。Panels/System/Display/Accounts/Battery/Input 的禁用项待对应后端迁入后逐项启用：Display/取色/缩放 → S3c；Panels/组件 → S3e；Battery 电量 → S3a；Accounts/IME → S3b；System 存储/USB/注册表 → S3d-2。
- 左栏当前为文字导航（未叠加图标，避免引入未验证资源）；hpdesk 同源图标可在后续外观抛光阶段补上，不影响 S2d 能力契约。
- 窗口上限、右键菜单/预测锥、窗口管理/工作区等仍按 P1 下一项 **S2e** 推进。
