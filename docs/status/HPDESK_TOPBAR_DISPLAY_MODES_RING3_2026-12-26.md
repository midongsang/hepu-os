---
title: "hpdesk 外观 S2b③a+：顶栏显示模式 FULL/COMPACT/HIDDEN 可切换与持久化（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观 S2b③a+：顶栏显示模式 FULL/COMPACT/HIDDEN 可切换与持久化（2026-12-26）

> 范围：在 ring3 `desk_shell` + `settings_gui` 增加**用户可切换的顶栏显示模式**：`FULL`（默认，hpdesk 全宽胶囊）、`COMPACT`（三胶囊悬浮样式，对应早期 S1/S2b 实拍）、`HIDDEN`（隐藏顶栏）。设置写入 `/data/k2_topbar` 并即时驱动桌面重绘；三种模式均使用当前主题调色板（主题 1/2/3 同步换色）。
> 口径：仍以 `hpdesk` 为正统外观基线；ring3 `/bin/udesk64.elf` 是唯一载体；本轮未改内核、未改变窗口 IPC、未改 32 位桌面与文本回退。

## 1. 完成内容

- **Settings 新增 `TOP BAR - CLICK A DISPLAY MODE` 区域**：3 个按钮 `FULL` / `COMPACT` / `HIDDEN`，选中项用强调色高亮，底部状态行显示 `TOP BAR n`；窗口高度 `540→590` 容纳该区域，原有主题/壁纸/布局按钮与点击逻辑不变。点击后写 `/data/k2_topbar`（1 字节覆盖写，不先 unlink），串口打印 `[SETTINGS-GUI] topbar=<n>`；启动读取并打印 `READY pid=... theme=... wallpaper=... layout=... topbar=<n>`。
- **`desk_shell` 顶栏模式**：
  - `0=FULL`（默认）：保持 S2b③a 的 hpdesk 0.69.3 全宽 1004×32 圆角胶囊 + 居中 120×28 时钟岛 + 4 枚 24 px 状态位图。
  - `1=COMPACT`：三胶囊悬浮样式（左 132×32 胶囊：金色圆点 + 两灰点 + TTF `HEPU`；中 132×32 时钟胶囊；右 154×32 胶囊：wifi/speaker/gear/power 4 枚 24 px hpdesk 位图），阴影/描边/224 alpha 合成与 FULL 同源，颜色取 `g_pal.topbar/topfg/sideborder`，因此主题 1/2/3 下不再固定奶油色。
  - `2=HIDDEN`：不绘制顶栏/时钟岛，电源按钮命中区关闭；窗口可上移至 `y=topbar_inset()+4`（隐藏时 `topbar_inset()=8`），窗口裁剪同步放宽；桌面大时钟、日期、天气卡、侧栏把手与底部指示条保持。恢复入口：左侧 `>` 侧栏 → Settings → `FULL`/`COMPACT`。
  - 模式读取 `read_digit_file("/data/k2_topbar", 0, 2, 0)`，每帧/交互按文件当前值生效，变化时串口打印 `[DESK-SHELL] topbar=FULL(0)|COMPACT(1)|HIDDEN(2)`；非法/缺失值回退 `FULL`。
- **命中与布局联动**：`hit_power_button()` 在 `HIDDEN` 直接返回 0，`FULL`/`COMPACT` 继续用右上角 `fw-54,8,44×32` 命中区；`clamp_win()`、`toggle_maximize()`、`handle_connect()` 最大窗口高度与 `blit_window()` 顶部裁剪改用动态 `topbar_inset()`；侧栏/任务条坐标与窗口拖拽/最小化/关闭逻辑不变。
- **主题联动**：`FULL`/`COMPACT` 均使用 `g_pal` 三主题调色板，切主题后顶栏底色/前景/描边同步变化；不再出现旧版深色桌面下顶栏仍固定奶油色的问题。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG，1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 用户态重建与全量镜像 | `make -C user ... udesk64.elf settings_gui.elf` 无告警；`tools/make_single_img64.sh` 成功，镜像内 ELF 大小 58,576 / 31,928 B | `artifact_sha256.txt` |
| 默认启动 | `[DESK-SHELL] topbar=FULL(0)`；`SETTINGS-GUI READY ... topbar=0` | `serial_s2b4_topbar_ui.txt`、`01-settings-topbar-section.png` |
| 切换 COMPACT（浅暖） | 点击 `COMPACT` → `[SETTINGS-GUI] topbar=1` → `[DESK-SHELL] topbar=COMPACT(1)`；顶栏呈三胶囊，左胶囊 3 点 + `HEPU` | `02-compact-light.png`、`serial_s2b4_topbar_ui.txt` |
| 切换主题（深色）下的 COMPACT | 点击 `DEEP TEAL` → `[HEPUUI] theme changed=2`，三胶囊顶栏变深色（底色/前景/描边同步） | `03-compact-dark.png` |
| 切回 FULL（深色） | 点击 `FULL` → `topbar=0` → `[DESK-SHELL] topbar=FULL(0)`，全宽顶栏恢复深色 | `04-full-dark.png` |
| 切换 HIDDEN | 点击 `HIDDEN` → `topbar=2` → `[DESK-SHELL] topbar=HIDDEN(2)`；顶栏/时钟岛消失，Settings 窗口保持；关窗后空桌面无顶栏，侧栏把手/大时钟/天气卡仍在 | `05-hidden-settings.png`、`06-desktop-hidden.png` |
| HIDDEN 下恢复入口 | 顶栏隐藏后仍可点击左侧 `>` 打开侧栏 → Settings 再次启动 `READY ... topbar=2` → 点 `FULL` 恢复；切回浅暖主题 `theme=1` 后全宽顶栏恢复奶油色 | `07-full-light-restored.png`、`serial_s2b4_topbar_ui.txt` |
| 持久化启动 | 镜像预置 `/data/k2_topbar=1` 后全新冷启动：串口 `[DESK-SHELL] topbar=COMPACT(1)`，空桌面直接呈三胶囊顶栏 | `08-persist-compact.png`、`serial_persist_compact.txt` |
| 门禁 | `gate64.py --mode desktop --smp 2` → `GATE64-DESKTOP smp=2: PASS`；`check_boot_layout.py` → `[BOOT-LAYOUT] OK: constants consistent` | `gate64_desktop_smp2.txt/.serial.txt` |
| 稳定性 | 全交互与持久化测试串口 `PANIC`/`EXCEPTION`/`STACK SMASH` 计数 0 | `serial_s2b4_topbar_ui.txt`、`serial_persist_compact.txt` |

## 3. 未完成与保留边界

1. **S2b 剩余**：③b PNG 图片壁纸与真实缩放/STRETCH；④ 窗口布局/workspace 指示/通知视觉；既有 TTF 子集仍仅 ASCII 32..126（不含中文/CJK）。
2. **顶栏模式边界**：`HIDDEN` 只隐藏顶栏视觉与电源热区，不隐藏桌面大时钟/天气卡/侧栏/底部指示条；隐藏后无法通过顶栏电源退出（可通过侧栏打开 Settings 切回 `FULL`/`COMPACT`）；`COMPACT`/`HIDDEN` 下原有工作区点仍固定高亮 0 号（属 ④ 范围）。
3. **未重跑的回归**：本轮未重跑 `gate64 --mode shell`、32 位门禁、全量 `tools/gate.sh`、外部 HUG3 应用网格与主题 3 实拍；S2b③a 的桌面字体/图标/终端验证证据仍有效，本轮只新增顶栏模式交互与 `gate64 --mode desktop` 回归。
4. **验证边界**：`Settings` 窗口高度改为 590，旧 S2b/S2b③a 证据与文档中的 620×540 窗口坐标仅作历史参考；按新口径更新后的截图见本轮证据目录。
5. **既有开放项**：`OPEN-DESK-SKIN-01` 仍保留（③b/④/S3 未迁）；`OPEN-DESK-PID-01` 仍按原条件（连续 10 次冷启动）待关闭；本轮 UI 交互与持久化各 1 次启动均未见 `desk.pid not found`。

## 4. 代码落点与证据

- 代码：`user/apps/k2apps/settings_gui.c`（新增 `g_topbar`/`read_topbar`/`write_topbar`/`topbar_rect`、TOP BAR 区域与点击处理、窗口高 590、`READY` 日志带 `topbar=`）；`user/apps/desk_shell/desk_shell.c`（`read_topbar_mode`/`topbar_inset`、`draw_topbar` 分发、`draw_topbar_compact`、`[DESK-SHELL] topbar=` 日志、电源命中/窗口钳制/最大化/顶部裁剪联动）。
- 证据目录：`docs/status/evidence-hpdesk-topbar-display-2026-12-26/`（8 张截图：`01-settings-topbar-section.png`、`02-compact-light.png`、`03-compact-dark.png`、`04-full-dark.png`、`05-hidden-settings.png`、`06-desktop-hidden.png`、`07-full-light-restored.png`、`08-persist-compact.png`；`serial_s2b4_topbar_ui.txt`、`serial_persist_compact.txt`、`gate64_desktop_smp2.txt/.serial.txt`、`qemu_ui.log`、`qemu_persist.log`、`artifact_sha256.txt`）。
- 展示资产：`docs/assets/settings-topbar-modes-2026-12-26.png`、`docs/assets/desktop-topbar-compact-2026-12-26.png`、`docs/assets/desktop-topbar-hidden-2026-12-26.png`。
- 前置：[HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md](HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)（S2b③a）；路线：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。