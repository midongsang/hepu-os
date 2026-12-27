---
title: "hpdesk 能力迁入 S3e-1：Panels 真实开关 + 桌面系统组件"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3e-1：Panels 真实开关 + 桌面组件（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）与 `settings_gui` 的 Panels 页。承接 S3d-2；不合并 32/64 内核，`hpdesk.c` 保留为基线。本切片把 Panels 前 6 项从“禁用/待后端”改为真实开关并持久化，新增桌面 CPU / 内存 / 工作区 / 电池组件；联网天气、hpdesk 悬停展开式图标 Dock 与面板毛玻璃精修仍留 S3e 后续切片。

## 1. Settings Panels 页（`user/apps/k2apps/settings_gui.c`）

- Panels 页 7 行（100%：`y=86 + i*48`、高 40；紧凑/200%：`y=70 + i*40`、高 34）：
  1. `APPS SIDEBAR` → `/data/k2_panel_sidebar`
  2. `WEATHER CARD` → `/data/k2_panel_weather`
  3. `DESKTOP CLOCK` → `/data/k2_panel_clock`
  4. `DESKTOP WIDGETS` → `/data/k2_panel_widgets`
  5. `TASKBAR / DOCK` → `/data/k2_panel_taskbar`
  6. `WORKSPACE DOTS` → `/data/k2_panel_wsdots`
  7. `NOTIFICATIONS`（保留 S3a：点击循环 `TOP-RIGHT / TOP-LEFT / BOTTOM-RIGHT / BOTTOM-LEFT`，写 `/data/k2_notif_pos`）
- 前 6 行每行右侧 54×22 `ON/OFF` 胶囊：点击翻转并写单字节 `0/1` 到 `/data/k2_panel_*`（默认全 1，同字节覆盖写不 unlink），串口 `[SETTINGS-GUI] panel=<i> name=<...> value=<0|1> path=/data/k2_panel_*`；`READY` 日志追加 `panels=111111` 摘要。
- 页面底部注明 `PANEL SWITCHES ARE LIVE: /DATA/K2_PANEL_* (DESKTOP APPLIES WITHIN 1 S).` 与工作区提示；`PG_PANELS` 从旧 `PENDING BACKEND` 禁用路径移除；紧凑模式内容底部按 7 行计算并支持上下键滚动；200% 中文两屏滚动后 7 行与说明均可见。
- 中文化：`ui_lang_catalog.h` 按 UTF-8 排序扩到 606 条，新增 `DESKTOP CLOCK`、`DESKTOP WIDGETS`、`TASKBAR / DOCK`、`WORKSPACE DOTS`、Panels 副标题/脚注与组件词条（`LIVE`、` CORES`、`MEM`、`WORKSPACE`、` CHG`、`NO BATTERY (AC)` 等）。

## 2. desk_shell 面板开关联动（`user/apps/desk_shell/desk_shell.c`）

- 启动时 `load_panel_prefs()` 读 6 个 `/data/k2_panel_*`（缺省全开），串口 `[DESK-SHELL] panels sidebar=… weather=… clock=… widgets=… taskbar=… wsdots=… (persist=1)`；主循环每 16 tick `panel_prefs_poll()`，变化时立即应用并打印 `... source=settings`，置 `g_redraw=1`。
- 关闭后的行为全部是真实隐藏并关闭命中，不是仅不画：
  - `WEATHER CARD`：`draw_weather_card`/`hit_weather_card` 同时禁用；
  - `DESKTOP CLOCK`：`draw_desktop_clock` 直接返回；
  - `DESKTOP WIDGETS`：`draw_desktop_widgets`/`hit_widget_ws` 禁用；
  - `TASKBAR / DOCK`：`draw_taskbar`/`hit_taskbar` 禁用（窗口仍可聚焦/操作，任务栏恢复入口暂时不可用）；
  - `WORKSPACE DOTS`：`draw_bottom_indicator`/`hit_ws_dot` 禁用（数字键 1..4、F6–F8 与组件工作区方块仍可切换）；
  - `APPS SIDEBAR`：关闭时立即收起并隐藏左侧把手、跳过把手命中；不回写 `/data/k2_sidebar_open`，重新开启时恢复上次展开/收起状态。
- 全屏窗口下桌面时钟/组件/天气卡仍按既有语义不绘制。

## 3. 桌面系统组件（hpdesk `hs_widget_*` 基线）

- 新增右上系统卡片（逻辑坐标 176×124，`x=g_fw-190, y=topbar_inset()+12`；100% 下实测位于顶栏下方 y≈56，200% 下随逻辑视口位于时钟右侧、不遮挡顶栏/时钟/天气卡），继承当前主题 `g_pal.side/sideborder` 与圆角阴影。
- 4 行实时数据 + 标题 `SYSTEM` / 右侧 `LIVE`（状态就绪绿色）：
  - **CPU**：`hui_sysinfo_read()` 读 `/proc/cpuinfo` → `2 CORES`（中文 `2 核`）；
  - **内存**：`/proc/meminfo` 的 total/avail（无 avail 用 free）→ `92 / 512 MB`，每 300 tick（约 3 秒）置脏重绘一次以反映变化；
  - **工作区**：4 个 16×16 数字方块，当前工作区强调色高亮、其余按钮色、悬停高亮；点击方块切换工作区（串口 `[DESK-SHELL] widget workspace clicked slot=N` + `workspace switch from=… to=…`），与底部工作区指示点双向同步；
  - **电池**：仅显示真实 `SYS_SYSTEM_STATUS`：`HEPU_BATTERY_VALID` 显示 `N%`（充电中追加 ` CHG`）、`ABSENT` 显示 `NO BATTERY` / `NO BATTERY (AC)`、`UNKNOWN/DECLARED` 显示 `N/A`；默认 QEMU 无 ACPI 表实测 `N/A`，不伪造电量。
- 动态值采用 raw 绘制 + 显式 `hui_tr` 片段拼接，中文模式下标签与单位随语言切换。

## 4. QEMU 验证（1024×768，SMP2，最终源码重建镜像）

最终源码 `make -C user -j4`、`make -C kernel/arch/x86_64 -j4`、`tools/make_single_img64.sh` 均 rc=0、0 error/warning（`build-user.txt`、`build-kernel64.txt`、`build-image.txt`）。测试镜像 `skip_oobe=1`；200% 中文镜像预置 `/data/k2_uiscale=200` 与 `/lang.conf=zh`。

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认桌面 + 系统组件 | 1024×768 冷启：右上下方组件卡显示 `SYSTEM/LIVE`、`CPU 2 CORES`、`MEM 92 / 512 MB`、`WORKSPACE 1 2 3 4`（1 高亮）、`BATTERY N/A`；大时钟/天气卡/侧栏把手/工作区点保持 | `01-desktop-widgets.png` |
| Panels 页（英文） | 启动器搜 `set` 启动 Settings，Down 切 Panels：7 行 ON/OFF + NOTIFICATIONS `TOP-RIGHT`，脚注两行完整 | `02-launcher-set.png`、`03-panels-on.png` |
| 前三项真实关闭 | 点击 `WEATHER CARD`/`DESKTOP CLOCK`/`DESKTOP WIDGETS` → `panel=1/2/3 value=0`，`desk_shell` 依次 `weather=0`、`clock=0`、`widgets=0 source=settings`；Esc 后桌面仅剩顶栏/侧栏把手/工作区点 | `04-panels-three-off.png`、`05-desktop-three-hidden.png`、`panels_toggle.txt` |
| 六项全关 | 再关 `APPS SIDEBAR`/`TASKBAR / DOCK`/`WORKSPACE DOTS` → `panels=000000`；Settings 打开时底部任务栏 chip 消失；Esc 后桌面仅顶栏（无把手/时钟/组件/天气/任务条/工作区点） | `06-panels-all-off.png`、`07-desktop-all-hidden.png`、`panels_toggle.txt` |
| 六项恢复 | 逐项点回 ON → `panels=111111`，Esc 后桌面全部恢复（时钟/组件/天气卡/把手/工作区点） | `08-panels-all-on.png`、`09-desktop-restored.png`、`panels_toggle.txt` |
| 组件工作区点击 | 点组件方块 2 → `widget workspace clicked slot=1`、`workspace switch from=0 to=1`，组件方块 2 与底部指示点同步高亮；点 4 → `slot=3`；点 1 → `slot=0` | `10-widget-ws2.png`、`11-widget-ws1.png`、`widget_workspace.txt` |
| 200% 中文桌面 | 逻辑 512×384：组件卡显示 `系统/实时`、`处理器 2 核`、`内存 82 / 512 MB`、`工作区 1 2 3 4`、`电池 N/A`；大时钟 `14:40`、`12月27日 星期日`、天气卡 `天气/无网络`，无重叠/裁切 | `20-desktop-200-zh.png`、`zh_200_boot.txt` |
| 200% 中文 Panels | 4×2 页签，`面板` 页：`应用侧栏/天气卡片/桌面时钟/桌面组件/任务栏 / Dock/工作区指示点/通知` 与 `开/关闭` 胶囊清晰，Down×2 滚到底见说明；无重叠 | `21-launcher-200-zh.png`、`22-settings-200-zh.png`、`23-panels-200-zh-top.png`、`24-panels-200-zh-bottom.png`、`zh_200_panels.txt` |
| 持久化 | 实盘写入（`snapshot=off`）关闭 WEATHER CARD + DESKTOP WIDGETS 后退出重启：冷启桌面无时钟/组件/天气卡、保留把手与工作区点；`[DESK-SHELL] panels sidebar=1 weather=0 clock=1 widgets=0 taskbar=1 wsdots=1 (persist=1)`，Settings `panels=101011` | `30-persist-set.png`、`31-persist-reboot.png`、`32-persist-settings.png`、`persist_reboot.txt` |
| 门禁（最终源码镜像） | `gate64.py --mode shell --smp 2` PASS；`gate64.py --mode desktop --smp 2` PASS | `gate64-shell-smp2.txt`、`gate64-desktop-smp2.txt` |
| 异常 | 归档串口 0 `PANIC/EXCEPTION/STACK SMASH`；构建 0 error/warning | 全部 `*.txt` 检查 0 命中 |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3e1-2026-12-27/`（19 张截图 + 11 份日志）。
- 展示图：`docs/assets/desktop-s3e1-widgets-2026-12-27.png`、`desktop-s3e1-panels-2026-12-27.png`、`desktop-s3e1-hidden-2026-12-27.png`、`desktop-s3e1-desktop-200-zh-2026-12-27.png`、`desktop-s3e1-panels-200-zh-2026-12-27.png`。

## 5. 边界与下一步

- **S3e 尚未完成部分（不写成已完成）**：联网天气真实拉取与侧栏预报（S3e-2，待受控 HTTP/DNS 后端 + 非驻留 worker）；hpdesk `hs_dir_dock` 悬停展开图标 Dock（当前 `TASKBAR / DOCK` 是底部已开窗口任务条的显隐开关，不是可配置图标 Dock / 宽高配置）；面板毛玻璃/模糊与窗口阴影精修；桌面组件仅 CPU/内存/工作区/电池 4 项，hpdesk 的 Clock/Volume/Network/Custom 与面板内嵌小部件布局未迁。
- 电池组件默认 QEMU 无 ACPI 表只能显示 `N/A`；VALID/ABSENT 分支需真机或有 ACPI 表的虚拟固件补验（与 `OPEN-DESK-S3A-BACKEND-01` 同族）。
- 关闭 `TASKBAR / DOCK` 后窗口无任务栏恢复入口（可经 Alt/工作区/窗口区操作或 Settings 重新开启）；属面板显隐的预期语义，如需最小化恢复保底另列产品决定。
- 滚轮仍受 `OPEN-DESK-WHEEL-01` 限制；`OPEN-DESK-I18N-01` 动态值问题仍开放（本轮新增组件词条已中文化，未修 S3d-2 旧项）；其余既有 P2 保持：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。
- 下一步：S3e-2 联网天气后端（受控天气拉取 + 离线回退 + 侧栏 Today/Tomorrow）→ S3e-3 Dock/面板玻璃与阴影精修 → S4 收口。