---
title: "hpdesk → ring3 桌面能力差距清单与迁移优先级（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: planning
based_on: 5e71c4a
---
# hpdesk → ring3 桌面能力差距清单与迁移优先级（2026-12-26）

> 目的：用户要求“先看 hpdesk 都有什么没迁，规划好”。本文按源码逐类对照 `kernel/shared/desktop/hpdesk.c` / `hpdesk.h` / `hs_apps.c` / `hs_simple_apps.c` / `kernel/arch/x86_64/hs_systools64.c`（hpdesk 正统基线）与 `user/apps/desk_shell/desk_shell.c` / `user/apps/k2apps/`（ring3 唯一实现载体）。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为准；外观阶段细节见 [DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。

图例：✅ 已迁并验证；🟡 部分可用/仅基础版；❌ 未迁；⛔ hpdesk 自身也只是占位或依赖外部会话，不作为能力基线。

## 1. 总览

- **已迁可用（2026-12-27 S3b-5 后）**：S3b 切片 1–5 已迁入纸面锁屏/登录、图形 OOBE（含中英文即时预览）、`SYS_AUTH ABI=4`（LIST/LOGIN/CHANGE_PW/SET_LANG）、登录多账户切换与 Settings Accounts 真实身份/角色/改密（[S3b3 状态](../status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)）、CJK 字体回退（3813 字，DroidSansFallbackFull Apache-2.0 + DejaVu 标点，`tools/fonts/build_hepu_cjk.py`）与 English/中文实时切换（[S3b4 状态](../status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）、ring3 拼音 IME（模式/候选/翻页/鼠标点选/词频/`Ctrl+Space`/`/data/ime.conf`）、Settings Input 页三控件真实后端、Editor/Notes/Terminal/shell UTF-8 输入与整字退格、锁屏揭示/解锁淡出动画及 64 位 ext2 SMP 并发元数据修复（[S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）；S3d-1 已补 Tasks 行选择+结束任务二次确认/保护、Files 新建/复制/粘贴/重命名/删除/查看器/用 Editor 打开/属性、独立 Editor（打开/保存/热加载）、独立 About 窗口（660 宽）与 Settings About 动态 CPU/内存；hpdesk 外观壳（顶栏/时钟岛/左侧栏/底部指示/浅暖窗口/三主题同步/字体图标光标/Xcursor）、PNG 壁纸与五种布局、独立程序启动器（S2c，含侧栏 16 外部槽位/滚动/收起持久化）、8 页设置中心壳与 Appearance 真实后端/About 只读（S2d）、16 窗口管理/边缘缩放/贴靠平铺/任务切换器/基础全屏/4 工作区/桌面与窗口右键菜单（S2e）、内置应用单实例与 Files 日期列/行右键属性/权限 R/W/X+chmod、应用内容区右键转发（S2f）、内置 6 应用真实 resize/reflow 与合成器能力协商（S2g，平铺/贴靠/全屏不再拉伸，极小车窗/拖拽实时/外部旧应用边界见 `OPEN-DESK-TINY-REFLOW-01`）、S3a 实时状态/控制中心/通知 toast 与通知中心/电池面板/电源菜单/ACPI 只读 Battery 页（2026-12-26，边界见 `OPEN-DESK-S3A-BACKEND-01`）、README 所列 6 个内置应用的启动与外观、外部 HUG3 非 X11 应用的启动链与缺库弹窗（D2a/S2c）；P1-2 Terminal/shell、P1-3 Files 基础/Notes/Calculator、P1-4 Tasks 内核 CPU/MEM 采样与按 CPU 降序列表（2026-12-27）。
- **最大缺口**：不是外观，而是剩余的 **桌面交互与系统能力**：锁屏/登录/OOBE/Accounts/IME（已迁至 S3b 切片 5，含 CJK 3813 字与中英文切换、拼音输入法、锁屏淡出）、内置应用深度（Tasks P1-4 数据列/CPU 降序/结束任务、Files 基础/Notes/Calculator/Editor/About 已补；Tasks P2 与 Files 高级/JPEG 均已补齐并留证（P2-1b，`OPEN-DESK-APPS-02` 收口））、系统工具（Device/Disk/Log）、显示缩放/分辨率/屏保/自定义色、联网天气（S3e-2 已接入固定常德源）/桌面组件（S3e-1/S3e-2 已补）/面板配置与玻璃/阴影（S3e-3 图标 Dock、S3e-4 毛玻璃与软阴影已补，S3e 收口）、以及设置中心其余页的后端接线；S3a 已补控制中心/通知/实时状态壳，但亮度和媒体/托盘等仍受后端边界限制（`OPEN-DESK-S3A-BACKEND-01`）。
- **原则**：继续在 ring3 `desk_shell` 与用户态应用里实现；不把桌面搬回内核、不平行维护第二套产品、不把 hpdesk 占位窗口（Browser/App Store 等）算成待迁真实能力；依赖后端未就绪的项在设置页明确禁用标“待后端”，不写假功能。

## 2. 差距清单

### 2.1 桌面外壳、面板与视觉

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 顶栏/时钟/状态图标/主题联动 | `hs_top_bar_render`、`hpdesk_set_theme` | 全宽顶栏、居中时钟、4 状态图标、三主题换色、FULL/COMPACT/HIDDEN | ✅ | — |
| 左侧栏 Apps / Weather | `hs_sidebar_render`：可收起把手并持久化、滚轮滚动、图标网格、最多 16 外部应用 | ✅ 收起持久化 `/data/k2_sidebar_open`；✅ 外部 8→16（当前总 22：6 内置+16 外部）；✅ 4 行×3 列可见 + 右侧滚动条点击/空桌面方向键/PgUp/PgDn 滚动（修旧 5 行溢出）；✅ 鼠标滚轮（P2-2，200% `scroll=1→2`） | ✅ | S2c 收口其余；P2-2 已扩展滚轮 ABI（`OPEN-DESK-WHEEL-01` 关闭）；内置扩到 16 归 S3d |
| 独立程序启动器 | `hs_launcher_render`：500×350 搜索卡片、6 列×3 可见行、过滤/方向键/回车/滚动 | ✅ S2c 已迁入（空格/顶栏左区/COMPACT 胶囊入口，前缀过滤、方向键/回车/Esc/鼠标点选/滚动条，内置+外部统一列出） | ✅ | 已完成，见 S2c 状态；滚轮 P2-2 已接（200% `scroll=1..3` 且选中同步，`OPEN-DESK-WHEEL-01` 关闭） |
| 灵动岛动态状态 | `hs_dynamic_island_render` + `hs_island_tick`：收起只显示时间，点击展开显示日期/天气/CPU/MEM 状态条 | 居中时钟岛；S3a 已接入未读通知圆点与点击打开通知中心；❌ hpdesk 的“点击展开（日期/天气/CPU/MEM）”未迁，且与 ring3 点击语义冲突 | 🟡 | 通知圆点已做；媒体/状态提示无后端，见 `OPEN-DESK-S3A-BACKEND-01`；展开态是否以长按/双击保留待定（P3，见 `OPEN-DESK-SHELL-02`） |
| 底部 Dock 面板 | `hs_dock_render`，可在 Panels 显隐/配置宽高 | ✅ S3e-1 底部窗口任务条接入 `TASKBAR / DOCK` 显隐并持久化；✅ S3e-3 悬停展开式 7 图标 Dock（隐藏 120×6 把手、底边 60 逻辑像素悬停区、400×64/图标 44 默认、110 内线性放大最多 1.5×、圆角半透明+阴影、点击启动/右键吞掉），`/data/k2_dock_width` / `k2_dock_height` / `k2_dock_icon` 持久化与 16 tick 热更新；Panels 三行 DOCK WIDTH/HEIGHT/ICON SIZE；`g_fh>=700` 任务条抬到 Dock 上方，200% 天气卡/侧栏/工作区点抑制展开；✅ S3e-4 Dock 容器接入壁纸模糊玻璃（`glass_panel` alpha 214 + 软阴影）；无运行指示点/最小化到 Dock/外部 HUG3 图标（第二轮核对：hpdesk Dock 自身也无这些，属 ring3 增强想法而非迁移缺口） | ✅（Dock 配置/悬停/玻璃模糊） | S3e-3/S3e-4 完成；Dock 玻璃模糊纯壁纸（同 hpdesk 面板口径）；运行点/最小化到 Dock 如产品需要另立增强项 |
| 桌面组件系统 | `hs_widget_*`：Clock/CPU/Memory/Workspaces/Battery/Volume/Network/Custom | ✅ 源码核对：`hs_panel_render` 仅 CLOCK/CPU/MEMORY/WORKSPACES 有渲染 case（BATTERY/VOLUME/NETWORK/CUSTOM 枚举在 hpdesk 无渲染器）；ring3 已有桌面时钟/日期（Panels 可控）+ 系统卡 CPU/内存/4 工作区可点切区/电池（S3e-1），S3e-4 系统卡扩高 168 补真实 `VOLUME`（N/A/MUTED/%）与 `NETWORK`（LINK UP/DOWN/N/A），均来自 `SYS_SYSTEM_STATUS` | ✅（按 hpdesk 实际渲染范围 + 状态行覆盖） | Custom 在 hpdesk 无渲染器故不伪造；电池 VALID/ABSENT 待 ACPI 真机 |
| 天气小组件 | `hs_weather_widget_render` + `hpdesk_fetch_weather` 联网，离线明确态 | ✅ S3e-2：受控 `SYS_WEATHER_FETCH(268)` 仅 `/bin/weatherd.elf`、固定常德源，非驻留 worker 原子写 `/data/k2_weather(.state)`；desk_shell 首次/60s 失败重试/10min 刷新；天气卡与侧栏 Today/Tomorrow 接真实温度/描述/湿度，支持 `No network / Offline - tap card`、`Weather N/A / Service unreachable`、`Stale - retrying / Stale data - retrying`；在线英文/200% 中文/断网/不可达/旧数据/60s 重试/权限负向探针与双门禁均通过 | ✅ | 固定单一城市 HTTP 源；城市切换/HTTPS 多源未做 |
| 壁纸与布局 | PNG + JPEG 壁纸（`jpeg64.h`）+ FILL/FIT/STRETCH/TILE/CENTER + 切换淡入 + 壁纸取色 | ✅ PNG 解码 + 五布局 + 持久化/回退/迁移；S3c-2a 16 帧切换淡入与 AUTO 壁纸取色；**P2-1b 补 JPEG 壁纸**：`wp_jpeg.{c,h}`+`wp_jpeg_stb.c`（STBI_ONLY_JPEG，≤2 MB/1600×900 RGBA，16 MB `SYS_BRK` arena）接入 `desk_shell`（style 优先 `.jpg` 再 `.png`，PNG 失败按魔数再试 JPEG，失败回退渐变），镜像随带 `wallpaper-2.jpg`（启动实测 `wallpaper JPEG ... ok 1600x900`） | ✅ | P2-1b 完成（[P2-1b 状态](../status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)）；JPEG 上限见状态 §6 |
| 主题与配色 | 三主题 + 背景色预设色板 + 取色强调色 + `hs_color_panel` | ✅ 三主题（S2d）+ S3c-2a：`/data/k2_colors.conf` 8 强调色预设/AUTO/主题 + 9 背景色板（与 hpdesk 同值）/主题，Settings Appearance 真实色块、`k2_colors.auto` 供内置应用同步、冷启动持久化 | ✅ | S3c-2a 完成（[S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)） |
| 面板玻璃/阴影细节 | `hs_panel_glass_*`、窗口阴影/外高亮 | ✅ S3e-4：纯壁纸采样水平+垂直模糊玻璃（顶栏/时钟岛/侧栏/天气/系统卡/任务条/Dock/启动器/控制中心）+ 3 遍盒式软阴影（窗口/面板缓存掩膜）与窗口 alpha=20 外高光；Display `WINDOW SHADOWS` 实时控制；修 `draw_round_outline` 200% 圆角半径缩放 | ✅ | 玻璃只模糊壁纸不模糊窗口（同 hpdesk 口径）；启动器/控制中心已接未单独截图；S2b④ 通知视觉仍归原项 |
| 电源按钮/关机 | 电源菜单、二次确认、关机进度动画 | ✅ S3a：电源菜单 `EXIT DESKTOP`（回文本）/`REBOOT`/`SHUT DOWN`（真实 flush+ACPI）；关机进度动画未做 | ✅ / 🟡 | S3a 已完成菜单与真实开关机；进度动画留后续精修 |
| OOBE 首启引导 | `hs_oobe_*`（独立模块，`skip_oobe` 配置） | ✅ S3b 切片 2：`oobe_ui.c/.h` 首启纸面向导（语言→时区→账户类型→创建账户→完成），`skip_oobe` 默认 0、1 为开发兜底；✅ 切片 4：`SYS_AUTH ABI=4` 兼容 CREATE，语言选择即时预览中英文，向导/欢迎/校验/角色文案中文化 | ✅ | 已迁并留证；OOBE 时区/Files 显示统一仍见 `OPEN-DESK-TZ-01` |

### 2.2 窗口管理与工作区

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 基础窗口操作 | 新建/聚焦/拖拽/最小化/最大化/还原/关闭/任务条 | 已有拖拽、最小化、最大化/还原、关闭、任务条恢复 | ✅ | — |
| 窗口数量上限 | `HS_MAX_WINDOWS` 32 | 32（P2-2 S2e-2：`MAX_WINS=32`；内核进程/VMA/SHM/IPC 44、seccomp/fd 45、`FORK_SNAP_SLOTS=64`、`HEPU_TASK_MAX=48`） | ✅ | P2-2 实测 32 窗全部 CONNECT、第 33 个 `reason=window-table-full max=32 n=32`；32 任务条 chip 在 1024 宽极窄为容量边界 |
| 边缘缩放 | `hs_window_resize_begin_at/move/end` | 6px 内侧+3px 外沿热区，仅最上层窗口，`resize start/end`；松开后发 `HDESK_EV_RESIZE` 原生 reflow（S2g） | ✅ | ✅ S2e 已完成并截图/串口验证；拖拽过程中仍为缩放过渡，见 `OPEN-DESK-TINY-REFLOW-01` |
| 应用真实 resize/reflow | hpdesk 直接重绘各窗口内容 | ✅ S2g：`HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE` + `HDESK_EV_RESIZE`，整屏上限 SHM + 固定 stride，6 内置应用原生重排；旧应用保留盒式滤波回退 | ✅（常规槽位）/ 🟡（极小车窗/拖拽实时/外部适配） | `OPEN-DESK-TILE-RESIZE-01` 已关闭；见 `OPEN-DESK-TINY-REFLOW-01`（P2） |
| 拖拽贴靠/平铺焦点窗口 | `hs_window_tile`、`hpdesk_tile_focused`、拖拽带 | Win+←/→ 焦点窗左右贴靠/还原（P1-1 已迁，同侧再按还原、全屏忽略）；F9 Columns↔Tile、F10 Columns 焦点列循环/自动滚动、六布局与规则已由 P2-2 补齐；拖拽带仍无 | ✅ | ✅ S2e 基础 + P1-1 Win 贴靠 + P2-2 高级布局/规则/Columns 横向滚动 |
| 窗口全屏模式 | `hs_window_set_fullscreen`（immersive/content 位）、`hpdesk_fullscreen_active` | F8 焦点窗基础全屏/还原（隐藏顶栏/任务栏/指示条，P1-1 对齐 hpdesk；原 F11 改打开 Files）；S2g 起内置应用收到 1024×768 `HDESK_EV_RESIZE` 原生重排（旧应用缩放回退） | ✅ | ✅ S2e 基础完成；S2g 全屏 reflow 已验证；P1-1 F8 语义已对齐；D2b/X11 走 `OPEN-D2-X11-01` |
| 任务切换器/循环焦点 | `hs_switcher_render`、`hpdesk_cycle_window_focus` | F1 卡片切换器（当前工作区、F1/Tab 循环、P1-1 修正真实码 `0xA0` 并支持 Shift 反向、Enter/点击切换、Esc 取消，暗化遮罩）；P1-1 另迁 Alt+Tab / Alt+Shift+Tab 按 `win_id` 顺序直接轮转焦点、恢复最小化并 raise | ✅ | ✅ S2e + P1-1 完成（Alt+Tab 为直接轮转，未另做卡片式 Alt+Tab 选择器） |
| 工作区 | `HS_MAX_WORKSPACES` 9：切换、移动窗口到上下工作区、指示（第二轮核对：源码未见工作区命名实现，旧“命名”表述撤回） | 9 个真实工作区（P2-2）：顶栏 9 点可点击/底部 9 胶囊/系统卡 `WS 1..9`/Ctrl+1..9/Ctrl+Tab/Ctrl+Shift+Tab/Ctrl+Alt+↑↓；任务条按区过滤、空区无任务条（P1-1）；每区独立布局/Columns scroll/焦点/show-desktop | ✅ | P2-2 已完成 9 工作区并实测全入口 |
| 右键菜单与菜单交互容错 | 桌面四操作菜单、窗口关闭菜单；嵌套菜单可用预测锥（prediction cone）保持子菜单 | 桌面 4 项（REFRESH/OPEN FILES/DISPLAY/TASKS）+ 窗口 2 项（CLOSE/CANCEL）；贴边翻转、24px 热区、180ms 延迟关闭、键盘操作 | 🟡 | ✅ S2e 单层菜单已完成并修复 usb-tablet 右键解析；预测锥待未来出现多级子菜单/飞出项时与该多级菜单一起实现（本阶段无子菜单，不宣称已实现） |
| 高级布局模式 | TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS（横向滚动列）+ 窗口规则 | ✅ P2-2 已完成六布局与 `MAX_WIN_RULES=8` 窗口规则（默认 Files/Terminal=tile、Settings=floating，启动默认 FLOATING，回 FLOATING 恢复原几何；F9 Columns↔Tile、F10 焦点列循环、右键循环六布局、Win+D、Ctrl+W） | ✅ | P2-2 S2e-2 已完成；TAB 为全窗标签页（hpdesk 原版 no-op） |
| 快捷操作 | 修饰键（`hsinput.c` 60–175 + `hpdesk.c` 12035–12160）：Alt+Tab / Alt+Shift+Tab 循环焦点、Ctrl+Alt+Delete 锁屏、Ctrl+Alt+上/下 切工作区、Ctrl+Tab / Ctrl+Shift+Tab 工作区循环、Ctrl+W 关闭焦点窗、Ctrl+S 保存、Ctrl+L 锁屏、Ctrl+T 切主题、Ctrl+E 开编辑器、Ctrl+1..9 直达工作区、Win+E Files、Win+T Terminal、Win+C Editor、Win+M Task Manager、Win+D show desktop、Win+L 锁屏、Win+R 启动器、Win+←/→ 焦点窗贴靠；裸键 F8 焦点窗全屏、F9 Tile↔Columns、F10 Columns 下一列（Files 焦点时让给粘贴）、F11 新 Files、F12 新 Terminal、L 锁屏、T 浅/深色、C 循环主题源色、W 循环壁纸、Tab 切侧栏标签、F2–F7 开关 7 个面板 | **P1-1 主体已迁**：`desk_shell` 在焦点窗前分发 Alt+Tab/Alt+Shift+Tab、Ctrl+Alt+Delete（0x7F/0x98）、Ctrl+Alt+↑↓、Ctrl+Tab/Ctrl+Shift+Tab、Ctrl+W、Ctrl+S（仅 Editor/Notes 合成 F5 保存，其余下传）、Ctrl+L/T/E、Ctrl+1..4、Win+E/T/C/M/D/L/R、Win+←/→；F2 顶栏 FULL↔HIDDEN、F3 时钟岛（写 `/data/k2_panel_island`）、F4 Dock、F5 时钟（Editor 让键保存）、F6 天气（Editor 让键 reload）、F7 侧栏、F8 全屏、F11 Files、F12 Terminal；空桌面裸键 1..4/Space/L/T/C/W/Tab/↑↓/Esc；`Ctrl+Space` 仍先给 IME。**P2-2 已补齐**：F9 Columns↔Tile / F10 Columns 焦点列循环与自动滚动已实现并实测；裸字母仅空桌面生效；F3 尚无 Settings Panels UI 开关（归 SHELL-02）；Ctrl+1..9 仅 1..4 | 🟡（主体完成） | **P1-1 已完成主体**（证据见 [P1-1 状态](../status/HPDESK_P1_1_HOTKEYS_BOOTLOCK_2026-12-27.md)）；F9/F10 Columns 随 S2e-2 补齐，不宣称全量完成 |

### 2.3 程序页、应用清单与外部应用

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 侧栏内置应用网格 | 内置应用 + 外部应用统一网格 | 6 内置 + 最多 16 外部（22 项）；4 行×3 列可见、滚动条/键控滚动、收起持久化、启动可用，缺库模态 `LAUNCH FAILED` 弹窗可用 | ✅ | 滚轮 ABI 已由 P2-2 完成（`OPEN-DESK-WHEEL-01` 关闭）；内置清单扩充归 S3d |
| 独立程序启动页 | `hs_launcher_render`：搜索、过滤、6 列网格、滚动、回车启动 | ✅ S2c 已迁入并验证（默认 6 应用 + 夹具 22 应用） | ✅ | 已完成；下一步 S3a |
| 内置应用清单 | `HEPU_APP_LIST` 16 项：Terminal/Files/Browser/Settings/Editor/Calculator/Notes/About/Task Manager/Device Manager/Disk Manager/Log Viewer/Image/Viewer/Game/App Store | 9 项：Terminal/Files/Tasks/Settings/Notes/Calculator/Editor/About/System Tools（Device/Disk/Log 合一为 System Tools 三标签） | 🟡 | S3d-2 已加 System Tools（[S3d-2 状态](../status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)）；Browser/App Store 为 hpdesk 占位不计基线；Game 走外部 HUG3 |
| 外部 HUG3 应用 | 16 外部槽位、注册表刷新、外部启动请求 | 16 槽位已生效（侧栏+启动器统一列出）；D2a 非 X11 启动可用，缺库模态 `LAUNCH FAILED` 弹窗可用；D2a 新网格已复测 | ✅ | X11 会话仍归 `OPEN-D2-X11-01`（D2b，P1 主线） |
| Browser / App Store / Image / Viewer 入口 | hpdesk 中 Browser/Store/Image/Viewer 落到 `hs_app_placeholder_render` 或依赖外部程序；真正看图在 Files 查看器浮层 | 无入口、无查看器 | ⛔ / 🟡 | 不算真实基线；Files 查看器浮层放 S3d-1，Browser 归 D2b，商店归独立应用商店路线 |

### 2.4 内置应用深度（ring3 `user/apps/k2apps` 对 hpdesk 应用）

| 应用 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| Settings | 8 页设置中心（见 2.5） | ✅ S2d 800×540 8 页壳；Appearance（真实后端）、Accounts（S3b3 真实身份/改密）、Battery（S3a 只读 ACPI）、Panels（S3e-1）+ System 语言切换（S3b4）、Input 输入法三项（S3b5）、Display 真实显示/屏保/阴影/光标（S3c-1）、S3c-2a/2b/2c 配色/分辨率/100–200% 缩放、S3d-2 System 存储/注册表/文件关联/驱动/日期时间/系统更新/语言均已启用；⚠️ 第二轮核对：`SERVICES & STARTUP` 与 Input 页 `KEYBOARD LAYOUT / MOUSE & TOUCHPAD / KEYBOARD SHORTCUTS` 均为 ring3 早期自造占位，**hpdesk 基线没有**（hpdesk System 无服务启动页、Input 仅 IME 三行）；Display 缺 EDID 自动缩放规则 | ✅（基线页）/ 🟡（自造占位文案待清理） | S3d-2/S3b5/S3c 已完成真实项；P3 清理自造占位副标题/占位行（`OPEN-DESK-SHELL-02`），不再当作 hpdesk 缺口追踪 |
| Files | `hs_files_*`（`hs_apps.c` 1140–4065）：最多 4 个多标签（各自 path/scroll/sel/view/sort）、可展开树侧栏、快捷目录钉选（`/hs-quick.txt`）、名称过滤、递归深度搜索、列表/网格视图 + PNG/JPEG 缩略图、多键排序升降序、多选标记、拖拽移动到目录、复制/删除带进度任务 + 取消 + 报告、右键菜单、查看器、交给 Editor、属性/权限 | **P1-3 + P2-1b 已完成（2026-12-27）**：P1-3 列表/网格、NAME/MODIFIED/SIZE 排序升降序、名称过滤、多选 marks、PNG 缩略图 12 槽、复制/删除进度/取消、右键/属性 chmod/文本查看器/Editor 保留；**P2-1b 追加**：最多 4 多标签（每标签 path/scroll/view/sort/filter；T 新建/X 关闭/1..4 切换）、64 节点目录树（展开/收起/当前路径定位、点击箭头/标签、指针悬停树时 Up/Down/PgUp/PgDn/Home/End 滚动）、快捷目录 `/hs-quick.txt` 持久化（默认 `/ /usr /fonts /usr/share`、最多 6、`+` 钉选）、递归搜索（64 目录/每目录 64 项/96 结果、`hits/trunc` 日志）、列表/网格 pending-drag 拖拽移动文件与目录（copy+delete、进度/取消、toast `MOVED name`）、JPEG/PNG 缩略图与 JPEG 查看器（1600×900）、`MAX_ENT=96`；边界：`OPEN-DESK-FILES-COMPACT-01`（200% 页脚截断，P3），树/列表/查看器滚轮已由 P2-2 接入（`OPEN-DESK-WHEEL-01` 关闭），真实创建时间见 `OPEN-DESK-FILETIME-01` | ✅ | P1-3 基础 + P2-1b 高级完成（[P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)、[P2-1b 状态](../status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)）；`OPEN-DESK-APPS-02` 收口 |
| Terminal | `hs_apps.c` 191–1145：内置命令 27+（help/drv/usb/reg/lang/clear/echo/whoami/ver/date/mem/devmode/disk/net/cd/ls/cat/cp/mkdir/mv/rename/rm/rmdir/edit/exec/run 等）、Tab 补全、上下键历史、PgUp/PgDn 回滚、读 `/etc/terminal.conf` 或注册表 `font.terminal.family` 的终端字体 | **P1-2 已完成（2026-12-27）**：`terminal_gui` 重写为 400 行滚动缓冲 + UTF-8 宽折行 + 行内光标编辑 + 50 条历史 + 命令/路径 Tab 补全 + PgUp/PgDn + ESC 不退 + 块光标/IME 光标 + `/etc/terminal.conf` 字体配置（`face=UI-fallback` 已验证）；`shell.c` 补齐 `cd/cp/mv/rename/mkdir/rmdir/rm/run/edit/exec/ver/version/whoami/mem/net/disk/devmode/drv/usb/reg/lang` 等常用命令并支持 GUI UI 握手；`desk_shell` TERMINAL 关闭发 `HDESK_KEY_CLOSE(0x9F)`；`edit` 同步打开独立 Editor，权限受限命令只读提示，`fontdemo` GUI-only | ✅（主体） | P1-2 完成并留证；终端残留边界见 [P1-2 状态](../status/HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md)，系统高权限动作/内置行编辑器不再作为终端迁移阻塞项；`OPEN-DESK-APPS-02` 继续追 Files/Tasks/Notes/Calculator/JPEG |
| Tasks/Task Manager | `hs_apps.c` 4067–4800：Processes/Devices 两标签；CPU/MEM/RX/TX 四条实时曲线（M_HIST 288）；OS/核数/总内存/磁盘占用/uptime/线程数规格行；进程表含每进程 CPU/MEM 且按 CPU 降序；行选择 End Task（含输入 PID）；Devices 页驱动状态与进程 CPU/MEM | **P1-4 + P2-1a 已完成（2026-12-27）**：`tasks_gui.c` 1391 行，Processes/Devices 双标签、四面积曲线（M_HIST 288）、`Hepu OS v0.69.3 / Kernel 64-bit SMP / N cores / 1023 MB / DSK 14% / UP` 规格行、`THREADS/ACTIVE/PROCS`、8 列表格、Devices 驱动摘要+状态表、行选中/`K` 与 `P` PID 输入结束+二次确认+保护拒绝；`SYS_TASK_SAMPLE` ABI 2（80B 含线程统计）、`SYS_NET_STATS`/RX·TX 改用 `net64_get_bytes` 真实计数；200% 488×258 compact 验证，双门禁 PASS | ✅（P2-1a 完成；未做鼠标 E2E/Devices 超行滚动见状态边界） | P1-4 + P2-1a 完成，详见 [P2-1a 状态](../status/HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md) |
| Notes | `hs_simple_apps.c` 380–608：4096 B 存 `/notes.txt`、Ctrl+S 保存、上下方向键移动光标、可滚动、F2/按钮清空、状态提示 | **P1-3 已完成（2026-12-27）**：4096 B，优先 `/data/notes.txt` 且兼容读旧 `/notes.txt`（LEGACY 提示），保存统一 `/data/notes.txt`；UTF-8 光标/Home/End/上下逻辑行、PgUp/PgDn 滚动；Ctrl+S/F5/SAVE、CLEAR/F2（NOTES 焦点让键）清空、ESC 保存退出；满 4096 拒绝并显示 `Buffer full` | ✅ | P1-3 完成（`OPEN-DESK-APPS-02`，[状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)） |
| Editor | `hs_apps.c` 4913–5240：16 KB、行号、Ctrl+S 保存、Ctrl+W 关闭 | S3d-1 独立 `editor_gui` 525 行：8 KB、方向键/Home/End/Delete/F5 保存/F6 reload/Esc/IME/reflow、Files 交接打开；功能基本持平，快捷键位与 hpdesk 不同归 `OPEN-DESK-HOTKEYS-01` | ✅ | 已完成；Ctrl+S/Ctrl+W 按键映射随快捷键片统一 |
| Calculator | `hs_simple_apps.c` 172–370：20 键 5×4，含 `.` 小数点、`<` 退格、`+-` 正负号，`calc_parse_cents` 分定点小数运算 | **P1-3 已完成（2026-12-27）**：5×4 20 键（含 `.`/`<`/`+-`）、分定点两位小数、除零/乘溢出 `Error` 与恢复、键盘输入；修复 `user/ulib.h` printf `%ld/%lld` 缺长度修饰崩溃 | ✅ | P1-3 完成（`OPEN-DESK-APPS-02`，[状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)） |
| About | 版本/硬件信息窗口 | ✅ S3d-1 独立 `about_gui` 660×452（版本/内核/桌面/CPU/厂商/内存/显示/uptime/回退，R 刷新，Esc 退出）；Settings About 动态行已补齐，2026-12-27 S4 更新 DESKTOP 行为 HPDESK RING3 | ✅ | 已完成 |
| Device Manager | `hs_devmgr_create`：设备信息三标签、刷新/滚动 | ✅ S3d-2：System Tools DEVICES 页（PCI/USB/DRIVERS 三子标签，PCI 6 项/驱动 8·8，刷新/键盘鼠标/滚动） | ✅ | 已并入 System Tools 三标签应用 |
| Disk Manager | `hs_diskmgr_create`：磁盘/挂载信息 | ✅ S3d-2：System Tools DISK 页（容量/ext2 卷与块 inode 用量/MBR 分区表 + MOUNT USB/UNMOUNT USB/RUN FSCK）与 Settings System STORAGE 行；无 USB 存储时挂载如实失败，fsck 真实通过 | ✅（真实 U 盘挂载未验） | U 盘实挂/卸载待接 USB 存储设备后补验 |
| Log Viewer | `hs_logview_create`：日志查看/刷新/滚动 | ✅ S3d-2：System Tools LOG 页（内核环形日志行数/字节、滚动、刷新、CLEAR LOG 真实清空后内核重写一条） | ✅ | 已完成 |

### 2.5 完整设置中心（hpdesk 8 页）

| 页 | hpdesk 内容 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| Appearance | 主题、壁纸、强调色/色板、背景色、字体语言 | ✅ 三主题/六壁纸/五布局/三顶栏模式（S2d）+ 8 强调色预设/AUTO/主题、9 背景色板/主题、壁纸 16 帧淡入（S3c-2a，全中文化）；语言切换已由 S3b4 落在 System 页（English/简体中文） | ✅ | S3c-2a 完成（[S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)） |
| Panels | 顶栏/Dock/侧栏/控制中心/桌面时钟/天气/灵动岛显隐，通知位置，侧栏收起 | ✅ S2d 页壳；✅ S3a `NOTIFICATIONS` 四角循环；✅ S3e-1：`APPS SIDEBAR` / `WEATHER CARD` / `DESKTOP CLOCK` / `DESKTOP WIDGETS` / `TASKBAR / DOCK` / `WORKSPACE DOTS` 六项 54×22 `ON/OFF` 真实开关写 `/data/k2_panel_*`，desk_shell 16 tick 轮询即时隐藏/恢复并持久化；✅ S3e-3：Panels 扩为 10 行，新增 `DOCK WIDTH`（320/360/400/440/480）、`DOCK HEIGHT`（56/64/72/80）、`DOCK ICON SIZE`（36/40/44/48）点击循环写 `/data/k2_dock_*` 并热更新，200% 中文方向键滚动无裁切；顶栏仍由 Appearance `TOP BAR` 三模式控制；⚠️ 第二轮核对 hpdesk 7 开关：缺 `DYNAMIC ISLAND` 与 `CONTROL CENTER` 两个独立开关（top_bar 显隐由 Appearance 三模式覆盖）；ring3 另有 DESKTOP WIDGETS / WORKSPACE DOTS / Dock 三行配置（ring3 自身设计） | 🟡（开关对等） | P2 补 DYNAMIC ISLAND / CONTROL CENTER 开关（`OPEN-DESK-SHELL-02`） |
| Display | 界面缩放 100–200%、分辨率、方向（横向固定）、屏保 Off/1/5/10 分钟、窗口阴影、光标主题现代/经典、EDID/DPI 信息 | ✅ S3c-1：`SYS_DISPLAY(266)` 只读 ABI；Display 页真实当前模式/色深/DPI/EDID/模式数与屏保 Off/1/5/10 分钟、窗口阴影 Off/On、光标经典/现代均真实生效并持久化到 `/data/k2_display.conf`（[S3c-1 状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)）；Appearance 自定义强调色/背景色板/AUTO 取色/16 帧壁纸淡入已由 S3c-2a 接入；运行时分辨率 6 模式切换（`/data/k2_resolution`）与窗口原生重排已由 S3c-2b 接入；UI 缩放 100–200% 已由 S3c-2c 接入（上限 200%，旧 250 钳为 200）；❌ 第二轮核对：hpdesk `hs_display_auto_scale` 规则未迁（默认 100%，仅 EDID 给出物理尺寸且 DPI>200 自动 150%），ring3 只读固定 `/data/k2_uiscale` 四档，无自动档与高级缩放说明 | 🟡（EDID 自动缩放未迁） | S3c-1/2a/2b/2c 完成；P2 补 EDID 自动档规则与高级缩放说明（`OPEN-DESK-SHELL-02`） |
| System | 存储/系统盘、USB 挂载/卸载、注册表查看、文件关联查看、日期时间、语言 | ✅ S3b4 语言；✅ S3d-2：STORAGE（`SYSTEM DISK EXT2 224 MB` + MOUNT/UNMOUNT USB）、REGISTRY（只读浮层/空态）、FILE ASSOCIATIONS（11 条+覆盖标记）、DRIVERS 8/8、DATE & TIME 实时 RTC、SYSTEM UPDATE `NO ONLINE UPDATE SOURCE` 均接 `SYS_SYSTOOLS(267)`；⚠️ 第二轮核对：`SERVICES & STARTUP` 并非 hpdesk 基线（hpdesk System 无服务启动页，属 ring3 早期自造占位行）；hpdesk 的联网驱动仓库检查未迁（见 2.8） | ✅（基线项） | S3d-2 已完成（[S3d-2 状态](../status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)）；P3 移除/改写自造占位行（`OPEN-DESK-SHELL-02`）；中文动态值见 `OPEN-DESK-I18N-01` |
| About | 版本、内核/架构、CPU/核心、内存、构建信息 | ✅ S2d About 页：真实只读 OS 0.69.3 / `/bin/udesk64.elf` ring3 / x86_64 / IPC+SHM / 文本回退 | 🟡 | CPU/内存/构建动态信息随 S3d-1 补齐 |
| Accounts | 当前用户、角色（开发者/普通/无）、修改密码 | ✅ S3b 切片 3：真实 `CURRENT USER`/`ROLE`（DEVELOPER/NORMAL）/`SIGN-IN ACCOUNTS` 与名单；`CHANGE PASSWORD` 三字段掩码表单（空/错旧口令/6-55/不一致校验）+ 内核 `CHANGE_PW`，guest 与机主改密、`/users.conf`/`/account.conf` 持久化（保留 role/adminhash）、重启验证 | ✅ | 已迁并留证，见 [S3b3 状态](../status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md) |
| Battery | ACPI 电池状态、电量、健康度、充放电预计、电源计划（hpdesk 仅固定显示“均衡”提示行）、设备类型 | ✅ S3a：真实只读 ACPI 行（状态/电量/充放电/健康/时间/AC）+ 顶栏电池/面板；❌ 第二轮核对：hpdesk 的固定电源计划提示行未画；真实电源计划/充电上限并非 hpdesk 后端（旧清单把固定提示误写成后端） | 🟡 | 只读已接；P3 补固定电源计划提示行；VALID 真机电量见 `OPEN-DESK-S3A-BACKEND-01` |
| Input | 输入法模式/候选/词频三行（第二轮核对：hpdesk Input 页只有这三行，没有键盘布局/鼠标/触控板设置项） | ✅ S3b5：IME 模式 `English/简体中文`、每页候选 `5/7/9`、记住词频 `关/开` 三行真实控件写 `/data/ime.conf` 并通知 `desk_shell`；`Ctrl+Space` 切换后 Settings 同步刷新；⚠️ 页副标题 `KEYBOARD, MOUSE AND INPUT METHODS` 与 `KEYBOARD LAYOUT / MOUSE & TOUCHPAD / KEYBOARD SHORTCUTS` 占位是 ring3 自造，非 hpdesk 缺口 | ✅（基线三项）/ 🟡（自造文案清理） | 输入法三项已完成（[S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）；P3 清理自造占位文案（`OPEN-DESK-SHELL-02`） |

### 2.6 控制中心、状态栏、通知、托盘与媒体

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 实时状态图标 | 音量/亮度/电量/网络/任务数渲染，`hs_status_update` 刷新 | ✅ S3a：全宽/COMPACT 顶栏电池/网络/音频/设置/电源实时绘制与点击；亮度无后端不显示假状态；任务数未显示 | ✅ / 🟡 | S3a 已完成；亮度/媒体/托盘边界见 `OPEN-DESK-S3A-BACKEND-01` |
| 控制中心 | `hpdesk.c` 8990–9075 左侧导航三页：QUICK CONTROLS（WiFi/BT/飞行/DND/定位/手电 6 开关砖 + 音量/亮度两条滑条；仅 DND 有后端，其余 N/A）、DEVICES（Ethernet/Audio/DND/WiFi/BT/Backlight 6 行）、AUDIO（两条滑条+说明） | ✅ S3a：400×520 单页 6 状态卡（THEME/NETWORK/AUDIO/BRIGHTNESS/BATTERY/DND）+ 音量滑条 + POWER/NOTIFICATIONS；亮度明确 N/A | 🟡（结构/外观对等） | 功能壳已完成；P2 对齐三页结构与 6 开关砖/Devices/Audio 页，无后端项保持明确 N/A（`OPEN-DESK-SHELL-02`） |
| 通知系统 | 32 条队列、紧急度/超时、右上/四角位置、通知中心、逐条关闭/清空 | ✅ S3a：32 条队列、6s toast、四角位置持久化、DND 持久化（抑制 toast 保留历史）、通知中心 5 行分页/逐条 X/CLEAR ALL/CLOSE/UpDown/Esc | ✅ | 已完成，见 [S3a 状态](../status/HPDESK_SHELL_S3A_RING3_2026-12-26.md) |
| 托盘图标 | `hs_tray_*` 最多 16、点击分发 | 无 | ❌ | 未做：无外部托盘后端；不属于假控件，见 `OPEN-DESK-S3A-BACKEND-01` |
| 媒体控制 | `hs_media_*` 播放/上一首/下一首/音量 | 无 | ❌ | 未做：无媒体后端，按要求不放可点假控件，见 `OPEN-DESK-S3A-BACKEND-01` |
| ACPI 电池/电源计划 | `hs_battery_*`（x86_64 ACPI） | ✅ S3a：SYS_SYSTEM_STATUS 接 ACPI _BIF/_BST/_PSR，顶栏/控制中心/电池面板/Settings 只读展示；QEMU 默认仅 DECLARED/NO READING | 🟡 | 只读接入完成；VALID 真机电量与 AC 在线分支待真机/带表 QEMU，见 `OPEN-DESK-S3A-BACKEND-01` |

### 2.7 锁屏、登录、账户、OOBE、语言与输入

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 锁屏 | `hs_lock_*`：纸面锁屏（HEPU/大时钟/日期/提示/版本）；桌面内锁屏另有快照暗玻璃分支（用户已否，不迁）；`hpdesk_init` 末尾默认 `g_locked=1` **开机进锁屏**（`hepu.lock=0` 或 `/system.conf lock=0` 关闭，OOBE 未完成不抢占） | ✅ 切片1：纸面 `#DADAD2` 锁屏（无卡片/无快照暗玻璃）+ 单时钟 + `CLICK ANY ACTION TO UNLOCK`；点击/Enter/Esc 进入登录；✅ S3b5：320ms 揭示登录页与解锁淡出回桌面；✅ **P1-1**：冷启在 OOBE 判定后默认 `lock_enter()` 纸面锁屏（`[LOCK] booting to lock screen`）；`lock_boot_cfg_disabled()` 读 `/proc/cmdline hepu.lock=0`（优先）/`/system.conf lock=0` 禁用直进桌面；OOBE active 时 `boot lock deferred` 不被抢占；启动通知仅非 OOBE 且非锁屏时推 | ✅ | P1-1 已完成并关闭 `OPEN-DESK-BOOTLOCK-01`；证据见 [P1-1 状态](../status/HPDESK_P1_1_HOTKEYS_BOOTLOCK_2026-12-27.md)；边界：产品 MBR stage2 不传 cmdline（测试用临时 stage2 变体验证 `hepu.lock=0`），UEFI 真测未做 |
| 登录/账户切换 | 登录界面、账户列表、密码校验/拒绝、owner 判断 | ✅ S3b 切片 3：`SYS_AUTH ABI=3` 新增 LIST/LOGIN/CHANGE_PW；纸面登录页默认选中当前用户，Tab/方向键/点击用户名在机主与 `/users.conf` 本地账户间循环，头像首字母与多账户提示联动；错误拒绝，机主/本地账户分别走 owner/role session | ✅ | 已迁并留证，见 [S3b3 状态](../status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md) |
| OOBE | `hs_oobe_*` 首启引导、`skip_oobe` | ✅ S3b 切片 2：`desk_shell` 接 `oobe_ui`（4 步 + 完成页，鼠/键可操作，校验/落盘/重启跳过/`skip_oobe=1` 均验证）；切片 4 补中英文即时预览与中文化文案；文本 `oobe64.c` 保留 | ✅ | 已对齐首启流程，中英文界面可用（[S3b4 状态](../status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)） |
| 中英文/CJK | 语言切换（English/中文） | ✅ S3b4：`/fonts/HepuCJK.ttf` + `libhepuui` CJK 回退/UTF-8/raw API + 537 条中英目录 + `/lang.conf` 状态；Settings System 页 English/简体中文实时切换，桌面/启动器/OOBE/锁屏/内置应用中文化；OOBE 选择即时预览；切换保留时区并重启持久化；✅ S3b5：`HepuCJK.ttf` 扩至 3813 字（678,624 B，DroidSansFallbackFull Apache-2.0 + DejaVu 标点，`tools/fonts/build_hepu_cjk.py`），`HUI_CJK_BUF_SIZE` 704 KB，覆盖 IME 词库 | ✅ | 已迁并留证（[S3b4 状态](../status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)、[S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）；新界面中文仍需检查 cmap 覆盖 |
| 输入法 IME | `hs_ime.h` 模式/候选/频率 + Settings Input 页 | ✅ S3b5：ring3 全局拼音 IME（`ui_ime.c` 移植 `kernel/shared/ime/ime.c`、`ui_ime_cfg.c` 读写 `/data/ime.conf`、词频 `/data/ime/freq.txt`）；`desk_shell` 全局状态与候选条 560×62 跟随光标、`1–9` 点选/`0` 翻页/鼠标点选、`Ctrl+Space` 切中英、无候选提交原始拼音；Editor/Notes/Terminal/shell UTF-8 提交与整字退格；锁屏/OOBE/口令框不进入 IME | ✅ | 已迁并留证（[S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）；外部应用需后续接入文本光标协议；shell 欢迎语/输出仍英文 |

### 2.8 系统工具与高级显示/外观

| 能力 | hpdesk 基线 | ring3 现状 | 状态 | 计划 |
|---|---|---|---|---|
| 设备/磁盘/日志查看 | `hs_systools64.c`：DevMgr/DiskMgr/LogView | ✅ S3d-2：ring3 `System Tools`（`systools_gui`）DEVICES/DISK/LOG 三标签，`SYS_SYSTOOLS(267)` 真实后端，单实例，200% 中文紧凑无裁切 | ✅ | 已完成（[S3d-2 状态](../status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)） |
| USB 挂载/卸载 | Settings System 与周期轮询 + 通知 | ✅ Settings System STORAGE 与 System Tools DISK 均有 MOUNT USB/UNMOUNT USB，接 `SYS_SYSTOOLS` 受控动作；默认 QEMU 无 USB 存储时 MOUNT 返回 rc=-1 红色失败提示 | 🟡 | 真实 U 盘挂载/卸载成功路径 + 周期轮询/通知待有设备验证 |
| 注册表/文件关联查看 | Settings System 行查看 | ✅ S3d-2：REGISTRY 空态浮层 `NO REGISTRY ENTRIES`（`0 ENTRIES`）；FILE ASSOCIATIONS 11 条只读浮层（`txt/md/log->notes` 等，支持 `* REGISTRY` 覆盖标记） | ✅ | 已完成 |
| 驱动/系统更新检查 | `hpdesk.c` `hs_check_driver_update_once`（11581–11603）：DHCP 就绪且帧数 >1800 调用 `drv_mgr_update()`，有更新/不可达分别发 System Update 通知（网络依赖） | ✅ S3d-2：DRIVERS 只读 `8 ACTIVE / 8 TOTAL`；SYSTEM UPDATE 明确 `NO ONLINE UPDATE SOURCE`，无假更新；❌ 第二轮核对：ring3 无联网驱动仓库检查/通知 | ✅（静态查看）/ 🟡（在线检查未迁） | P3 接在线驱动仓库检查（依赖网络/更新源，`OPEN-DESK-SHELL-02`） |
| 界面缩放 | 100–200% 全 UI 缩放；EDID DPI>200 自动 150%、默认 100% | 100/125/150/200%（逻辑表面+矢量重渲染，上限 200%，手动四档） | ✅ S3c-2c（手动）/ 🟡（EDID 自动档未迁，见 Display 行） | 自动档规则归 P2（`OPEN-DESK-SHELL-02`） |
| 小分辨率布局 | 800×600 及以下 Settings 等固定尺寸页底部说明/状态行挤压 | 运行时切分辨率/窗口重排已完成（S3c-2b），小屏滚动/紧凑断点未做 | 🟡 | `OPEN-DESK-SMALLRES-01` / S3c-2c |
| 运行时分辨率/EDID/方向 | `hs_display_*` + 固件支持探测 | 启动期定模式；S3c-1 展示了当前模式/EDID/DPI 与 6 模式；S3c-2b 已接入 `SYS_DISPLAY SET_MODE`、Settings 分辨率按钮、FB 重映射与 `/data/k2_resolution` 冷启持久化 | ✅ | 运行时切换/持久化已完成（[S3c-2b 状态](../status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)）；UI 缩放仍归 S3c-2c |
| 屏保/阴影开关/光标主题 | Settings Display 项 | S3c-1：屏保关/1/5/10 分钟（60s 实测黑屏/唤醒不穿透）、窗口阴影关/开、Classic(18×24)/Modern(14×24) 同高光标均实时生效并冷启动持久化 | ✅ | S3c-1 完成（[状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)）；UI 缩放随 S3c-2 |
| 触摸手势/捏合缩放 | `kernel/arch/x86_64/hstouch.c`：tap/drag/long_press/pinch/swipe 状态机，`hsinput.c` 捏合调 `hpdesk_pinch_resize(±1)` 改 UI 缩放 | `input_uapi.h` 只有 KEY/MOUSE 事件，无 touch 类型；ring3 无手势/捏合 | ❌（硬件依赖） | P3（`OPEN-DESK-SHELL-02`） |
| 每应用布局规格 | `HEPU_APP_LIST`（`hpdesk.h` 455–470）每应用 default/min 宽高、fullscreen 能力位（IMMERSIVE/CONTENT）、maximizable、launcher/dock rank；`hs_window_set_app_layout` 最小 320×200 | 各 app 自带 `WIN_W/H`；`clamp_geom_to_screen` 只钳屏幕上限；无 per-app 最小尺寸/全屏能力位矩阵；Dock 7 项为手选数组 | 🟡 | P3（`OPEN-DESK-SHELL-02`） |
| 面板几何/字号配置驱动 | `config.hsqml` Theme/Panels 键：bar_height、sidebar_width/height/x/y、island/weather/clock 几何与字号、cc 宽高、dock_margin_bottom、font_small/normal/large、corner_radius 等 | 仅 Dock 宽/高/图标与顶栏三模式可配，其余硬编码 | 🟡 | P3（`OPEN-DESK-SHELL-02`） |
| 高级窗口布局/规则 | 2.2 高级布局模式 + 窗口规则 `hs_window_rule_add` | ✅ P2-2 六布局 + 3 条默认规则（Files/Terminal=tile、Settings=floating），Settings 在 COLUMNS/TILE 保持浮动 | ✅ | P2-2 已完成 |

## 3. 迁移优先级与执行顺序

### P1：让 ring3 桌面从“能看”变成“能日常用”

1. **D2a 外部应用新网格复测**（验证收尾，不新增功能）：✅ 已完成（2026-12-26）——全新 256MB 夹具镜像注入 native64/缺库/linux64 三应用，截侧栏三列新网格、缺库红横幅并验证两条启动链，`gate64 desktop --smp 2` PASS；见 [DEV_D2A_GRID_RETEST_2026-12-26.md](../status/DEV_D2A_GRID_RETEST_2026-12-26.md)。
2. **S2c 程序启动器页**：✅ 已完成（2026-12-26）——空格/顶栏左区/COMPACT 胶囊入口唤起 500×350 搜索卡片；前缀过滤、6 列×3 可见行网格、方向键/回车/Esc/鼠标点选/滚动条；内置 6 + 外部 HUG3（16 槽，总 22）统一列出；侧栏 4×3 可见 + 滚动条/键控滚动 + 收起状态持久化 `/data/k2_sidebar_open`；鼠标滚轮已由 P2-2 扩展输入 ABI 接入并实测（`OPEN-DESK-WHEEL-01` 关闭）；见 [S2c 状态](../status/HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)。
3. **S2d 完整设置中心（页壳先行）**：✅ 已完成（2026-12-26）——左侧 8 页导航（Appearance/Panels/System/About/Display/Accounts/Battery/Input）+ 右侧内容页 + 底部真实状态栏；Appearance 接完整真实后端（3 主题/6 壁纸/5 布局/3 顶栏模式写 `/data/k2_*`；S3c-2a 增 8 强调色预设 + AUTO/主题与 9 背景色板/主题写 `/data/k2_colors.conf`、`k2_colors.auto` 与 16 帧壁纸淡入），About 为真实只读信息；其余 6 页禁用并标注 `PENDING BACKEND`，点击只打日志不改状态；QEMU 1024×768 SMP2 14 张截图 + `gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH；见 [S2d 状态](../status/HPDESK_SETTINGS_S2D_RING3_2026-12-26.md)。后续后端就绪后只逐项点亮，不重做页壳。
4. **S2e 窗口管理与工作区**：✅ 已完成（2026-12-26）——窗口上限 6→16、边缘缩放、拖拽贴靠/平铺、任务切换器、全屏基础、真实工作区（切换/移动窗口/指示条），替换当前固定高亮 0 号的假指示；**右键菜单**：桌面四操作 + 窗口关闭/取消、贴边翻转；**菜单交互容错**：单层桌面/窗口右键菜单已做贴边翻转、24px 热区 + 180ms 延迟关闭；预测锥（prediction cone）口径为“菜单含子菜单/飞出项时启用”，本阶段单层无子菜单未引入多级，故留待未来多级菜单一起实现并验证。QEMU 27 张截图 + 3 份串口 + `gate64 desktop/shell --smp 2` 双 PASS；详见 [S2e 状态](../status/HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md)。
5. **S2f 应用与交互修复**：✅ 已完成（2026-12-26）——内置应用单实例；Files 日期列/行右键属性/权限 R/W/X + `SYS_CHMOD`；应用内容区右键转发、标题栏/桌面保留合成器菜单；平铺盒式滤波提升可读性（已由 S2g 原生 reflow 取代）；ext2 inode 时间戳与 `ulib.h` printf `%03o` 支持；9 张截图 + 串口 + `gate64 desktop/shell --smp 2` 双 PASS。`OPEN-DESK-TILE-RESIZE-01` 已由 S2g 关闭，残留 `OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`（P2）。详见 [S2f 状态](../status/HPDESK_FILES_S2F_RING3_2026-12-26.md)。
5b. **S2g 真实 resize/reflow**：✅ 已完成（2026-12-26）——`desk.h`/`desk_client.c` 新增 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE`/`HDESK_EV_RESIZE` 与 `hdesk_set_resizable()`；`desk_shell` 连接按整屏上限（3 MiB）分配 SHM、固定 `surf_stride` 并在平铺/贴靠/还原/全屏/拖拽还原/边缘 resize 结束发送事件；Files/Calculator/Terminal/Notes/Tasks/Settings 原生重排；未声明能力旧应用保留盒式滤波缩放；`shm64.c` 单段上限 2→4 MiB 并修复失败清理 double-free 风险。6 张截图（两窗 506×638、Files 全屏/贴靠、Settings+Terminal、Notes+Tasks、六窗 506×191）+ 4 轮串口 + `gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH、boot-layout OK。新残留 `OPEN-DESK-TINY-REFLOW-01`（P2，极小车窗 Settings 滚动/紧凑、拖拽实时 reflow、外部应用适配）。详见 [S2g 状态](../status/HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-tile-reflow-s2g-2026-12-26/`。
6. **S3a 控制中心与通知**：✅ 已完成（2026-12-26）——`SYS_SYSTEM_STATUS(261)`/`SYS_POWER_ACTION(262)`；FULL/COMPACT 顶栏实时状态与命中；控制中心 6 卡/音量滑条/亮度明确 N/A/POWER/NOTIFICATIONS；32 条通知队列/6s toast/四角持久化/DND/通知中心分页/关闭清空/键盘；电池面板与 Settings Battery 只读行；Panels 通知位置；电源菜单 EXIT/REBOOT/SHUT DOWN；退出桌面回文本、关机 QEMU rc=0、重启第二次进桌面；16 张截图 + 4 份串口 + `gate64 desktop/shell --smp 2` 双 PASS + boot-layout OK；新登记 `OPEN-DESK-S3A-BACKEND-01`（P2，VALID 电量/AC 分支、亮度/媒体/托盘/WiFi 软开关、AC97 可听 QA、越权负向探针）。详见 [S3a 状态](../status/HPDESK_SHELL_S3A_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-shell-s3a-2026-12-26/`。
7. **S3d-1 内置应用基础补齐**：✅ 已完成（2026-12-26）——Tasks 行选择 + 结束任务二次确认；Files 复制/删除/重命名/打开与查看器浮层/属性；Editor 独立应用与从 Files 打开；About 窗口；修复 kill 生命周期 double-free 与同核非当前进程释放缺陷；27 张截图 + 双门禁 PASS，见 [S3d-1 状态](../status/HPDESK_SHELL_S3D1_RING3_2026-12-26.md)。
8. **S3b 锁屏/登录/账户/OOBE/语言与 IME**：🟡 **切片 1 已完成（2026-12-26）**——`SYS_AUTH(265)` + 纸面锁屏/登录页（头像/Unlock/VKB/PWR）+ 口令登录/错误拒绝/未配置直通 + 电源菜单 LOCK SCREEN，见 [S3b 状态](../status/HPDESK_SHELL_S3B_RING3_2026-12-26.md)；**切片 2 已完成（2026-12-27）**——`oobe_ui.c/.h` 图形 OOBE 4 步 + 完成页、`SYS_AUTH ABI=2` lang/tz、`skip_oobe` 开关、启动恢复偏移，24 张截图 + 双门禁 PASS，见 [S3b2 状态](../status/HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)；**切片 3 已完成（2026-12-27）**——`SYS_AUTH ABI=3`（LIST/LOGIN/CHANGE_PW）、锁屏登录多账户切换、Settings Accounts 真实身份/角色/改密表单、guest 与机主改密+`/users.conf`/`/account.conf` 持久化+重启新旧口令验证，30 张截图 + 双门禁 PASS，见 [S3b3 状态](../status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)；**切片 4 已完成（2026-12-27）**——`libhepuui` 回退/UTF-8/raw API + 中英目录 + `/lang.conf`、`SYS_AUTH ABI=4 CMD_SET_LANG`、Settings System 实时 English/简体中文切换、桌面/启动器/OOBE/锁屏/内置应用中文化与用户数据防误译、保留时区与重启持久化，30 张截图 + 双门禁 PASS，见 [S3b4 状态](../status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)；**切片 5 已完成（2026-12-27）**——ring3 拼音 IME（模式/候选条/翻页/鼠标点选/词频/`Ctrl+Space`/`/data/ime.conf`）、Settings Input 页三控件真实后端、Editor/Notes/Terminal/shell UTF-8 提交与整字退格、锁屏揭示/解锁 320ms 淡出动画、`HepuCJK.ttf` 扩至 3813 字（Droid + DejaVu 标点生成脚本）、修复 64 位 ext2 SMP 并发元数据损坏（`ext2_read_inode/write_inode` 与 lookup/list/read 事务锁，4/4 `freq_probe` + fsck PASS），28 张截图 + 双门禁 PASS，见 [S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)。S3c-1 已完成（Display 真实显示信息/屏保/窗口阴影/Modern 光标，见 [S3c-1 状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)）；S3c-2a 已完成（高级配色/壁纸淡入/取色，见 [S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)）；S3c-2b 已完成（运行时分辨率 SET_MODE/FB 同 VA 重映射/SHM 8 MiB/窗口原生重排/冷启持久化，见 [S3c-2b 状态](../status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)）；剩余下一批：S3c-2c UI 缩放 → S3d-2（USB/磁盘系统工具）→ S3e（联网天气/桌面组件/系统工具套件）；OOBE 时区显示全链路未统一见 `OPEN-DESK-TZ-01`，ext2 inode 属性跨调用 RMW 残留见 `OPEN-FS-INODE-ATTR-01`。

### P2：完整对齐与增强

- **S3c 显示与高级外观**：🟡 切片 1（2026-12-27）已完成——只读 `SYS_DISPLAY(266)` 显示信息（当前模式/色深/EDID/DPI/模式表）、Display 页真实控件、屏保 Off/1/5/10 分钟、窗口阴影、Classic/Modern 光标、`/data/k2_display.conf` 持久化（[S3c-1 状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)）；**切片 2a（2026-12-27）已完成**——`/data/k2_colors.conf` 8 强调色预设 + AUTO 壁纸取色 + 主题、9 背景色板 + 主题，Settings Appearance 真实色块与中文化，`desk_shell` 16 帧壁纸淡入与配色轮询同步、冷启动持久化（[S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)）；**切片 2b/2c 已完成（2026-12-27）**——运行时分辨率切换与恢复（[S3c-2b 状态](../status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)）、界面缩放 100–200%（[S3c-2c 状态](../status/HPDESK_SHELL_S3C2C_UI_SCALE_RING3_2026-12-27.md)）。
- **S3d-2 系统工具（✅ 已完成 2026-12-27）**：Device Manager、Disk Manager + USB 挂载/卸载、Log Viewer、注册表/文件关联查看、驱动/系统更新检查（按真实后端，没有则明确不可用）；ring3 `System Tools` + Settings System 真实项，`SYS_SYSTOOLS(267)`，28 张截图 + 双门禁 PASS；余项 Services & Startup 仍 `PENDING BACKEND`、USB 真实挂载/卸载待真 U 盘、中文动态值 `OPEN-DESK-I18N-01`。
- **S3d-3 Terminal 深度对齐**：行编辑/历史/滚动/字体与 hpdesk 逐项核对。
- **S3e 组件与面板**：🟡 **S3e-1 已完成（2026-12-27）**——CPU/内存/工作区/电池桌面组件、Panels 6 项显隐配置（`/data/k2_panel_*`）与持久化，见 [S3e-1 状态](../status/HPDESK_SHELL_S3E1_PANELS_WIDGETS_RING3_2026-12-27.md)；**S3e-2 已完成（2026-12-27）**——受控 `SYS_WEATHER_FETCH(268)` + 非驻留 `/bin/weatherd.elf` + 桌面天气卡/侧栏 Today·Tomorrow 联网数据、断网/失败/旧数据回退与 60s 重试，见 [S3e-2 状态](../status/HPDESK_SHELL_S3E2_WEATHER_RING3_2026-12-27.md)；**S3e-3 已完成（2026-12-27）**——悬停展开 7 图标 Dock、隐藏把手/悬停放大/半透明阴影、`/data/k2_dock_*` 持久化热更新、Panels DOCK WIDTH/HEIGHT/ICON SIZE 三行、200% 天气卡/侧栏/任务条兼容布局，100%/200% 中文/冷启持久化/双门禁 PASS，见 [S3e-3 状态](../status/HPDESK_SHELL_S3E3_DOCK_RING3_2026-12-27.md)；**S3e-4 已完成（2026-12-27）**——纯壁纸毛玻璃、窗口/面板软阴影与外高光（接 `WINDOW SHADOWS`）、系统卡真实 VOLUME/NETWORK 行（核实 hpdesk 枚举占位无渲染器）、200% 描边圆角半径修复，双门禁 PASS，见 [S3e-4 状态](../status/HPDESK_SHELL_S3E4_GLASS_SHADOW_RING3_2026-12-27.md)。**S3e 计划内功能项全部完成**；**S4 已完成（2026-12-27）**：对外统一名 Hepu Desktop（hpdesk），64 位内核退役 `hpdesk.c`/`desk_hpdesk.c`/`hs_apps.c`/`hs_simple_apps.c`/`hs_ui.c`/`hsqml.c`，EDID 迁 `hs_edid.c`，见 [S4 状态](../status/HPDESK_S4_CLOSURE_2026-12-27.md)。
- **S2e-2 高级窗口管理**：✅ P2-2 已完成（32 窗口、9 工作区、六布局与规则、F10 Columns、Win+D、Ctrl+W）；见 [P2-2 状态](../status/HPDESK_P2_2_WINDOW_MANAGER_ADVANCED_2026-12-27.md)。

### 不计入 hpdesk 能力迁移基线（按各自路线推进）

- **Browser**：hpdesk 内为占位渲染；桌面启动 Dillo/X11 第三方程序走 `OPEN-D2-X11-01`（D2b，主线 P1）。
- **App Store**：hpdesk 内为占位，无真实商店后端；走独立应用商店/软件源路线，不在桌面迁移里假装完成。
- **Image/Viewer 独立窗口**：hpdesk 内也是占位；真正看图能力放 S3d-1 Files 查看器浮层。

## 4. 验收口径与依赖

- 每个阶段必须：全新默认 64 位镜像 QEMU SMP2 截图 + 串口关键日志 + `gate64 --mode desktop` PASS（涉及 shell/应用时同时 `--mode shell` 回归）+ 证据归档 + 更新状态文档/`OPEN_BUGS.md`/`ROADMAP.md` 后提交推送；不把未完成写成已完成。
- 依赖关系：S3a 电量/亮度/音量依赖真实内核/固件/音频后端（无后端则按钮禁用并说明原因）；S3b 账户/改密依赖既有认证能力，IME 所需的 CJK 字体与语言目录已由 S3b4/S3b5 提供（IME 于 S3b5 完成）；S3c 分辨率/缩放依赖 64 位显示模式后端（S3c-1 已完成只读显示信息 ABI 与基础外观开关；S3c-2b/2c 再做运行时切换/缩放）；S3d-2 USB/磁盘依赖 ext2/USB 存储后端；D2b 与主线 `OPEN-D2-X11-01` 并行不重复实现。
- 当前已登记但未关闭：`OPEN-DESK-SKIN-01`（外观尾项 + S2c/S2d/S2e/S2f/S2g/S3a 等能力对齐持续挂靠）、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`（P2）、`OPEN-DESK-TINY-REFLOW-01`（P2，S2g）、`OPEN-DESK-S3A-BACKEND-01`（P2，S3a）、`OPEN-DESK-FILETIME-01`（P2）、`OPEN-DESK-TZ-01`（P2）、`OPEN-DESK-WHEEL-01`（已关闭 P2-2）、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`（P2，S3b5）；第二轮：`OPEN-DESK-HOTKEYS-01`（已完成，F9/F10 Columns 由 P2-2 补齐）、`OPEN-DESK-BOOTLOCK-01`（P1 已完成并关闭）、`OPEN-DESK-APPS-02`（P1+P2）、`OPEN-DESK-SHELL-02`（P2+P3）。

## 5. 当前唯一执行起点

D2a 外部应用网格复测、S2c 程序启动器页、S2d 完整设置中心、S2e 窗口管理/工作区、S2f 应用与交互修复、S2g 真实 resize/reflow、S3a 控制中心/通知/实时状态/电源、**S3d-1 内置应用基础（Tasks/Files/Editor/About）**与 **S3b 切片 1–5（锁屏/口令登录/SYS_AUTH、图形 OOBE 首启向导、Settings Accounts 改密/角色后端 + 登录账户切换、CJK 字体回退 + English/中文实时切换 + `SYS_AUTH ABI=4`、ring3 拼音 IME + Settings Input 后端 + 锁屏揭示/解锁淡出 + CJK 3813 字 + ext2 SMP 并发修复）**均已完成；S3c 切片 1（Display 真实信息/屏保/窗口阴影/Modern 光标）已完成（[S3c-1 状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)），S3c 切片 2a（高级配色与壁纸过渡）已完成（[S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)）。S3c-2b 已完成（[S3c-2b 状态](../status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)）；S3c-2c UI 缩放 100–200% 已完成（[S3c-2c 状态](../status/HPDESK_SHELL_S3C2C_UI_SCALE_RING3_2026-12-27.md)）；S3d-2 系统工具已完成（[S3d-2 状态](../status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)）；S3e-1 面板开关与桌面组件已完成（[S3e-1 状态](../status/HPDESK_SHELL_S3E1_PANELS_WIDGETS_RING3_2026-12-27.md)），S3e-2 联网天气已完成（[S3e-2 状态](../status/HPDESK_SHELL_S3E2_WEATHER_RING3_2026-12-27.md)），S3e-3 图标 Dock 已完成（[S3e-3 状态](../status/HPDESK_SHELL_S3E3_DOCK_RING3_2026-12-27.md)）；S3e-4 面板毛玻璃/软阴影与组件收口已完成（S3e 计划项收口，见 [S3e-4 状态](../status/HPDESK_SHELL_S3E4_GLASS_SHADOW_RING3_2026-12-27.md)）；**S4 已完成（2026-12-27，见 [S4 状态](../status/HPDESK_S4_CLOSURE_2026-12-27.md)）**；`OPEN-DESK-TZ-01`、`OPEN-FS-INODE-ATTR-01` 等 P2 按需穿插。S2g 残留 `OPEN-DESK-TINY-REFLOW-01`（P2）与 S3a 后端边界 `OPEN-DESK-S3A-BACKEND-01`（P2）、既有 `OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01` 按需穿插，不影响 P1 主线。主线内核 P1（`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 等）仍按 ROADMAP 穿插，不因桌面迁移降级。**P1-1（`HOTKEYS-01` 主体 + `BOOTLOCK-01`）已完成；P1-2 Terminal 已完成并留证（含嵌套 exec/CR3/exec 栈层 3 个内核修复）；**P1-3 Files 基础/Notes/Calculator 已完成并留证（2026-12-27，见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)）**，P1-4 Tasks、P2-1a/P2-1b 已完成并留证（`OPEN-DESK-APPS-02` 收口）；P2-2 S2e-2 + `OPEN-DESK-WHEEL-01` 已完成并留证（2026-12-27）；下一执行起点见文末 §6.5：P2-3 `OPEN-DESK-SHELL-02`。**

## 2026-12-27 更新：S3c-2c UI 缩放 100–200%

- 已实现并验证全局 UI 缩放 100/125/150/200%（逻辑表面+矢量重渲染，非整窗位图放大），`/data/k2_uiscale` 持久化，Settings Display 行与紧凑 4×2 页签滚动，desk_shell 顶栏/侧栏/启动器/锁屏/登录页高倍率适配，Files/About/Tasks/Editor 高倍率/小窗适配。
- `OPEN-DESK-SMALLRES-01` 关闭；`OPEN-DESK-OOBE-SCALE-01`（200% 首启 OOBE 第 3 步说明溢出）已修复关闭：`oobe_sf` 按物理屏高换算字号，200% OOBE 四步+欢迎页+创建账户进桌面全流程通过。详见 [S3c-2c 状态](../status/HPDESK_SHELL_S3C2C_UI_SCALE_RING3_2026-12-27.md)。
- 剩余验证缺口：F11 全屏 HMP 键、屏保/控制中心/通知中心 200%、1280×1024@150/200 与 640×480@150+ 组合未逐一交互；S3d-2 与 S3e-1–S3e-4 已完成（S3e 计划项收口），S4 已完成（命名与旧 `hpdesk.c` 处置收口，见 [S4 状态](../status/HPDESK_S4_CLOSURE_2026-12-27.md)）；桌面外观/能力主线按既有 P2 余项维护。

## 2026-12-27 更新：S3e-2 联网天气（已完成）

- 内核受控 `SYS_WEATHER_FETCH(268)`（`hepu_weather.h` ABI=1，固定源常德，仅 `/bin/weatherd.elf` 放行，非 weatherd 临时探针实测 `rc=-1`；无 IPv4 lease `-2`、非 2xx `-4`、空 body `-5`、超时 1..8s）；非驻留 `/bin/weatherd.elf` 成功原子写 `/data/k2_weather(.state)`，失败保留旧数据只写 state `ok=0 reason=...`。
- `desk_shell` 首次 tick≥200 拉起、60 秒失败重试、10 分钟正常刷新；桌面天气卡与侧栏 Today/Tomorrow 接真实数据并覆盖 `No network / Offline - tap card`、`Weather N/A / Service unreachable`、`Stale - retrying / Stale data - retrying`；在线英文/200% 中文、断网、不可达、预置旧数据 stale、60s 重试（`tick=200`→`tick=6200`）、权限负向探针、`gate64 shell/desktop --smp 2` 双 PASS 均已验证。
- 证据：`docs/status/evidence-hpdesk-shell-s3e2-2026-12-27/`（11 张截图 + 16 份日志/脚本）、6 张 `docs/assets/desktop-s3e2-weather-*.png`，详见 [S3e-2 状态](../status/HPDESK_SHELL_S3E2_WEATHER_RING3_2026-12-27.md)。
- S3e 仍余：面板毛玻璃/阴影精修、桌面组件 Clock/Volume/Network/Custom；既有 P2 保持。

## 2026-12-27 更新：S3e-3 悬停展开式图标 Dock（已完成）

- 范围：`desk_shell.c` Dock 本体/配置持久化/布局修正 + `settings_gui.c` Panels 10 行与 Dock 三行配置；未改内核，未新建桌面。
- 行为：隐藏 120×6 把手；鼠标进底部 60 逻辑像素展开 7 个内置应用（Terminal/Files/Settings/Editor/Calculator/Notes/About）；默认 400×64/图标 44，水平 110 内线性放大最多 base/2 且底边对齐，accent 圆角方格 + `tileglyph`，圆角容器半透明 alpha 232 + 描边/高光 + 阴影 alpha 56；点击 `launch_app`，Dock 右键被吞。
- 配置：`/data/k2_dock_width` 320–480、`/data/k2_dock_height` 56–80、`/data/k2_dock_icon` 36–48 单字节索引默认 `{2,1,2}`；启动 `dock_prefs_load()` 打印 `idx=212 (persist=1)`，16 tick `dock_prefs_poll()` 打印 `source=settings` 热更新。Panels 三行 `DOCK WIDTH / DOCK HEIGHT / DOCK ICON SIZE` 点击循环写盘，`READY ... dock=212`，200% 中文方向键滚到底可读。
- 布局修正：工作区点回 `fh-11`；任务条仅 `g_fh>=700` 抬到 Dock 最大高度上方（默认 y=630..662），否则保持 `fh-48` 防 200% 遮挡设置主体；`dock_visible_now()` 在侧栏打开、工作区点/天气卡/任务条矩形上抑制展开；非抬升有窗口任务条或侧栏盖住把手时不画隐藏把手。
- 验证：QEMU 1024×768 SMP2 最终源码重建镜像；100% 默认隐藏/展开 7 图标、Panels 400/64/44→440/72/48 逐项热更新、关窗悬停新尺寸且任务条抬升；冷启预置 440×72/48 即读取 `persist=1` 渲染，Dock 右键 0 次；200% 中文悬停天气卡“更换”不展开、侧栏打开时 Dock/把手均隐藏（最终补拍）、关闭侧栏后展开、Panels 滚底三行/页脚可读、点击 DOCK WIDTH 400→440；`gate64.py --mode desktop/shell --smp 2` 双 PASS；4 组交互串口 + 2 份门禁串口 0 PANIC/EXCEPTION/STACK SMASH。
- 证据：`docs/status/evidence-hpdesk-shell-s3e3-2026-12-27/`（12 张截图 + 11 份日志/脚本/说明）、6 张 `docs/assets/desktop-s3e3-*.png`，详见 [S3e-3 状态](../status/HPDESK_SHELL_S3E3_DOCK_RING3_2026-12-27.md)。
- S3e 仍余：面板毛玻璃/阴影精修、桌面组件 Clock/Volume/Network/Custom；Dock 为半透明+阴影非真正 backdrop blur，无运行指示点/最小化到 Dock/外部 HUG3 图标，Panels 滚轮输入链路已由 P2-2 完成（紧凑页与 System 浮层接入，System 浮层未单独截图）；既有 P2 保持。

## 2026-12-27 更新：S3e-4 毛玻璃/软阴影与组件收口（已完成，S3e 计划项收口）

- 面板毛玻璃：采样纯壁纸 `g_bg_cache` 的水平+垂直模糊（100%/200% 模糊半径物理 10/20）+ 主题底色混合，接入顶栏、时钟岛、展开侧栏、天气卡、系统卡、任务条、Dock、启动器、控制中心；`g_bg_ver` 在壁纸/布局/缩放缓存重建时自动失效重算。
- 窗口与面板阴影：圆角掩膜 3 遍盒式软阴影（缓存复用，窗口移动不重建）+ 窗口 1px 外框与 alpha=20 外高光，受 Settings Display `WINDOW SHADOWS` 实时开关控制（OFF/ON 像素采样与串口已验证）。
- 桌面组件：核对 `hpdesk.c` 的 `hs_panel_render` 仅渲染 CLOCK/CPU/MEMORY/WORKSPACES，VOLUME/NETWORK/CUSTOM 在 hpdesk 为无渲染枚举；ring3 桌面时钟已有，系统卡补真实 `VOLUME`/`NETWORK` 行（`SYS_SYSTEM_STATUS` 驱动，AC97 实测 75% 与 LINK UP）。
- 顺带修复：内时钟岛阴影压顶栏与玻璃顶部白高光线；既有 `draw_round_outline` 200% 圆角 `r` 未缩放导致尖角外凸。
- 证据：`docs/status/evidence-hpdesk-shell-s3e4-2026-12-27/`（11 图 + 8 日志 + 2 脚本）、6 张 `docs/assets/desktop-s3e4-*.png`，详见 [S3e-4 状态](../status/HPDESK_SHELL_S3E4_GLASS_SHADOW_RING3_2026-12-27.md)。
- 边界与下一步：玻璃只模糊壁纸不模糊窗口；启动器/控制中心已接未单独截图；S4 已完成（对外名 Hepu Desktop（hpdesk）、64 位内核退役旧 hpdesk 套件、内部标识不改名）；既有 P2 保持。

## 2026-12-27 第二轮深度核查（全源码逐文件，未改功能代码）

> 目的：回答“你确定全部迁完了？继续检查还有没有，没有了就规划路线优先级”。本轮只读复查 `kernel/shared/desktop/hpdesk.c` / `hpdesk.h` / `hs_apps.c` / `hs_simple_apps.c` / `kernel/arch/x86_64/hsinput.c` / `hstouch.c` / `hs_systools64.c` 与 ring3 `user/apps/desk_shell/desk_shell.c`、`wp_png.c`、`user/apps/k2apps/*`、`user/apps/calculator_gui/calculator_gui.c`、`user/shell.c`，基线版本 `c15113ab`。结论：**仍没有全部迁完**；但已能区分“真实缺口 / 旧清单误报 / 有意差异”。新登记 4 组开放项：`OPEN-DESK-HOTKEYS-01`、`OPEN-DESK-BOOTLOCK-01`、`OPEN-DESK-APPS-02`、`OPEN-DESK-SHELL-02`（见 [OPEN_BUGS.md](../status/OPEN_BUGS.md)）。

### 6.1 新发现 / 上一轮低估的真实缺口

| 编号 | 缺口 | hpdesk 基线（源码位置） | ring3 现状 | 优先级 |
|---|---|---|---|---|
| `OPEN-DESK-HOTKEYS-01` | 全局修饰键快捷键整套 + 裸键映射对齐 | `hsinput.c` 60–175 + `hpdesk.c` 12035–12160：Alt+Tab/Alt+Shift+Tab、Ctrl+Alt+Delete、Ctrl+Alt+上/下、Ctrl+Tab/Ctrl+Shift+Tab、Ctrl+W、Ctrl+S、Ctrl+L、Ctrl+T、Ctrl+E、Ctrl+1..9、Win+E/T/C/M/D/L/R/←/→；裸键 F8 全屏、F9 Tile↔Columns、F10 Columns 下滚、F11 新 Files、F12 新 Terminal、L/T/C/W、Tab 侧栏标签、F2–F7 开关 7 面板 | **P1-1 已完成主体**：修饰键分发、F1 真实码/反向、F2–F8/F11/F12、空桌面 L/T/C/W/Tab/Space、show desktop、关闭焦点窗、Ctrl+S 转发 Editor/Notes 已迁并验证；**P2-2 已补齐**：F9 Columns↔Tile / F10 Columns 焦点列循环与自动滚动已实测；F3 Settings UI 开关归 SHELL-02 | ✅（P2-2 收口） |
| `OPEN-DESK-BOOTLOCK-01` | 开机默认锁屏 + 关闭配置 | `hpdesk_init` 末尾默认 `g_locked=1` 进纸面锁屏；`lock_cfg_disabled()` 读 `hepu.lock=0` 或 `/system.conf lock=0`；OOBE 未完成不抢占 | **P1-1 已完成**：`desk_shell` 在 OOBE 判定后默认 `lock_enter()` 纸面锁屏；读 `/proc/cmdline hepu.lock=0`（优先）与 `/system.conf lock=0` 禁用直进桌面；OOBE active 时 deferred；启动通知避免锁屏前推送；QEMU 四夹具 + 双门禁验证 | P1-1（已完成并关闭） |
| `OPEN-DESK-APPS-02` | Terminal / Files / Tasks / Notes / Calculator 深度（见 6.2 分片） | `hs_apps.c` 191–1145 / 1140–4065 / 4067–4800、`hs_simple_apps.c` 380–608 / 172–370 | **P1-2/P1-3/P1-4/P2-1a/P2-1b 已完成并收口**：Terminal、Files 基础 + P2-1b 高级（多标签/目录树/快捷目录/递归搜索/拖拽/JPEG 缩略图/查看器）、Notes、Calculator、Tasks 数据+P2 详情、JPEG 壁纸均对齐并留证；Terminal 既有能力边界保留（见 P1-2 状态与 `OPEN-EXEC-RC-01`）；Files 200% 页脚截断见 `OPEN-DESK-FILES-COMPACT-01`，滚轮已由 P2-2 接入（`OPEN-DESK-WHEEL-01` 关闭） | P1 + P2（完成） |
| `OPEN-DESK-SHELL-02` | 控制中心三页式、Panels 开关对等、灵动岛展开态、EDID 自动缩放（+ P3 外观配置/触摸/每应用规格） | `hpdesk.c` 8990–9075、5003–5021、6500–6605、1250–1280；`hpdesk.h` 455–470、`hstouch.c` | 见 6.3 明细（JPEG 壁纸已由 P2-1b 完成，不在本条） | P2 + P3 |

### 6.2 内置应用深度明细（`OPEN-DESK-APPS-02`）

- **Terminal（P1-2 已完成，2026-12-27；保留边界）**：`terminal_gui` 已重写为 400 行滚动缓冲 + UTF-8 宽折行 + 行内光标编辑 + 50 条历史 + 命令/路径 Tab 补全 + PgUp/PgDn + ESC 不退 + 块状/IME 光标 + `/etc/terminal.conf` 字体配置与 UI 字体回退；`shell.c` 补 `cd/cp/mv/rename/mkdir/rmdir/rm/run/edit/exec/ver/version/whoami/mem/net/disk/devmode/drv/usb/reg/lang` 等常用命令，GUI 走 `0x1E`/`0x1D` 握手且串口交互保持兼容；`edit` 同步调用独立 Editor 并返回 shell；TERMINAL 标题栏 X/Ctrl+W/右键/退出通知走 `0x9F` 关闭并清理子进程。边界：高权限 syscall 动作只读提示/desktop-only、`fontdemo` GUI-only、`reg set` 只读、`edit` 非终端内逐行编辑、`hepu_exec_env` rc 口径登记 `OPEN-EXEC-RC-01`；验证见 [P1-2 状态](../status/HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md) 与 `evidence-hpdesk-p1-2-2026-12-27/`。
- **Files（P1-3 基础 + P2-1b 高级已完成，2026-12-27；`OPEN-DESK-APPS-02` 收口）**：hpdesk 有最多 4 多标签、可展开树侧栏、快捷目录钉选 `/hs-quick.txt`、名称过滤、递归深度搜索、列表/网格视图 + PNG/JPEG 缩略图、多键排序升降序、多选 marks、拖拽移动文件到目录、复制/删除带进度任务 + 取消 + 报告。ring3 P1-3 已对齐列表/网格双视图（108×82，六列宽屏/四列窄屏原生重排）、NAME/MODIFIED/SIZE 排序升降序、名称过滤、多选 marks 与 COPY/DELETE MARKED/CLEAR、PNG 缩略图（12 槽缓存、首帧占位后异步解码、路径复用）、复制/删除进度 + CANCEL 与报告、右键/新建/重命名/删除确认/属性 chmod/文本查看器/Editor；P2-1b 追加 4 多标签（各自 path/scroll/view/sort/filter，T/X/1..4）、64 节点目录树（展开/收起/tree_reveal_current，指针悬停树上时 Up/Down/PgUp/PgDn/Home/End 滚动）、快捷目录 `/hs-quick.txt` 持久化（默认 4 个/最多 6、`+` 钉选/卸下、click 导航）、递归搜索（`SEARCH_MAX_DIRS=64`、每目录 64 项、`MAX_ENT=96`、相对路径 63 B，路径栏 `SEARCH: q IN root`）、pending-drag 拖拽移动文件与目录（`copy+delete`、进度/取消、toast，修 base 指针错名）、JPEG/PNG 缩略图 12 槽缓存与 JPEG 查看器（1600×900、Esc）；`MAX_ENT=96`、单文件 4 MB、目录复制深度 4/128 项、删除深度 8 沿用。边界：200% compact 页脚截断 `OPEN-DESK-FILES-COMPACT-01`（P3），树/列表/查看器滚轮已由 P2-2 接入（`OPEN-DESK-WHEEL-01` 关闭）。验证见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md) 与 [P2-1b 状态](../status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)。
- **Tasks（P1-4 + P2-1a 已完成，2026-12-27）**：hpdesk Processes/Devices 双标签、CPU/MEM/RX/TX 四面积曲线（M_HIST 288）、OS/核数/内存/磁盘/uptime/线程数规格行、进程表每进程 CPU/MEM 按 CPU 降序、行选择 End Task 与输入 PID 结束、Devices 页驱动状态均已迁入。P2-1a：`HEPU_TASK_SAMPLE_ABI=2`（80B：`threads_total/threads_active` 与 hpdesk `uthread_get_stats` 同口径）+ `SYS_TASK_SAMPLE(269)`；修复 RX/TX 采样改用协议栈真实累计 `net64_get_bytes`（`SYS_NET_STATS` 同源修复），在线 HTTP 实测 `RX 2K/s TX 374B/s` 曲线尖峰；`tasks_gui.c` 1391 行实现双标签（鼠标/左右键/1·2）、规格行、四曲线、`THREADS/ACTIVE/PROCS`、8 列表格滚动、Devices 摘要+8 驱动表、`P` PID 输入（最多 5 位、Backspace/Enter/Esc）+ 二次确认 + 保护拒绝，compact（`w<620||h<380`）隐藏曲线/规格行保留双标签+5 列+三按钮。修复内核/用户态 Makefile 缺头依赖导致 ABI 变更后旧对象栈 canary 损坏（`-MMD -MP` + `PROJECT_ROOT :=`，touch `hepu_task.h` 增量验证内核两对象与 `shell`/`tasks_gui` 均重编）。验证：QEMU 1024×768 SMP2 宽窗/Devices/行选中/保护/PID 输入确认/结束 `kill pid=103 rc=0` 7→6、200% 488×258 compact 4 图、e1000+weatherd 流量曲线；`gate64 shell/desktop --smp 2` 双 PASS、`gen_syscall_doc --check` PASS；详见 [P2-1a 状态](../status/HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md) 与 [P1-4 状态](../status/HPDESK_P1_4_TASKS_SAMPLE_2026-12-27.md)。边界：鼠标点击标签/按钮/行未做 HMP 端到端实测；Devices 8 驱动未超行数未实测滚动；compact 保护提示未单独截图；`THREADS 0 ACTIVE n` 为 hpdesk 现有口径（无 clone 时 total=0，active 含主线程槽）。
- **Notes（P1-3 已完成，2026-12-27）**：hpdesk 4096 B、`/notes.txt`、Ctrl+S 保存、上下方向键移动光标、滚动、F2/按钮清空；ring3 已对齐 4096 B、优先 `/data/notes.txt` 并兼容读旧 `/notes.txt`、UTF-8 光标/Home/End/上下逻辑行、PgUp/PgDn 滚动、Ctrl+S/F5/SAVE、CLEAR/F2（NOTES 焦点时让键）清空、ESC 保存退出、满 4096 拒绝并显示 `Buffer full`；验证见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)。
- **Calculator（P1-3 已完成，2026-12-27）**：hpdesk 5×4 20 键含 `.`/`<` 退格/`+-` 正负号与分定点小数；ring3 已重写为 5×4 20 键、分定点两位小数、除零/溢出 `Error` 与恢复、键盘输入；顺手修复 `user/ulib.h` printf `%ld/%lld` 缺长度修饰导致的崩溃；验证见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)。
- **Editor**：ring3 独立 `editor_gui` 已覆盖方向键/Home/End/Delete/F5 保存/F6 reload/Esc/IME/reflow，功能基本持平；Ctrl+S/Ctrl+W 等快捷键位统一跟 `OPEN-DESK-HOTKEYS-01`。
- **JPEG（P2-1b 已完成，2026-12-27）**：hpdesk 壁纸与 Files 缩略图经 `jpeg64.h` 支持 JPEG；ring3 P2-1b 新增 `wp_jpeg.{c,h}` + `wp_jpeg_stb.c`（stb_image `STBI_ONLY_JPEG`、输入 ≤2 MB、输出 ≤1600×900 RGBA、16 MB `SYS_BRK` arena 每次解码重置），接入 `desk_shell` JPEG 壁纸（style 优先 `.jpg` 再 `.png`，PNG 失败按魔数再试 JPEG；镜像随带 `wallpaper-2.jpg`）与 Files 缩略图/JPEG 查看器（`thumb decode ... fmt=jpeg`、`viewer jpeg ... size=1600x900`），实测通过；见 [P2-1b 状态](../status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)。

### 6.3 外壳/设置/窗口明细（`OPEN-DESK-SHELL-02` 与既有 P2）

- **控制中心（P2）**：hpdesk 为左侧导航三页——QUICK CONTROLS（WiFi/BT/飞行/DND/定位/手电 6 开关砖 + 音量/亮度两条滑条，仅 DND 有后端）、DEVICES（Ethernet/Audio/DND/WiFi/BT/Backlight 6 行）、AUDIO；ring3 是 400×520 单页 6 状态卡 + 音量滑条，功能无缺口但结构/外观未对齐；无后端项继续保持明确 N/A。
- **Panels（P2）**：hpdesk 7 开关（top_bar / dynamic_island / dock / desktop_clock / weather / sidebar / control_center）；ring3 现有 6 开关 + 通知位置 + Dock 三行，缺 `DYNAMIC ISLAND`、`CONTROL CENTER` 两个独立开关（顶栏显隐由 Appearance 三模式覆盖）；ring3 的 DESKTOP WIDGETS / WORKSPACE DOTS / Dock 宽高图标为自身设计，不回退。
- **灵动岛展开态（P3）**：hpdesk 点击灵动岛展开日期/天气/CPU/MEM（`g_island_t` 0→100 缓动）；ring3 点击岛打开通知中心（S3a 既定）。需产品拍板是否以长按/双击保留展开态，不与通知中心冲突。
- **EDID 自动缩放（P2）**：hpdesk `hs_display_auto_scale` 默认 100%，仅 EDID 有物理尺寸且 DPI>200 时自动 150%；ring3 只读 `/data/k2_uiscale` 四档固定值，无自动档与“高级缩放设置”折叠说明。
- **JPEG 壁纸/缩略图（P2）**：见 6.2。
- **窗口与工作区（✅ P2-2 已完成）**：32 窗口上限、9 工作区、TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS 与窗口规则、F10 Columns 焦点/横向滚动、Win+D show desktop、Ctrl+W 关闭焦点窗均已迁入并留证（[P2-2 状态](../status/HPDESK_P2_2_WINDOW_MANAGER_ADVANCED_2026-12-27.md)）。
- **滚轮（✅ P2-2 完成，`OPEN-DESK-WHEEL-01` 关闭）**：64 位 `SYS_INPUT_POLL` 鼠标事件 `code` 携带 signed 滚轮增量（20 字节不变，32 位恒 0）；侧栏/启动器/Columns 顶栏/应用转发与 Files 列表·树·查看器/Terminal/Tasks/Settings compact 已接入并实测（Tasks 夹具 7 进程只验证路由+夹紧，Settings System 浮层未单独截图）。
- **通知视觉（既有 S2b④，P2）**、**极小窗/拖拽实时 reflow/外部应用适配（`OPEN-DESK-TINY-REFLOW-01`，P2）**、**S3A 后端边界（`OPEN-DESK-S3A-BACKEND-01`：亮度/媒体/托盘/WiFi 软开关/AC97 可听/ACPI VALID）**、**FILETIME/TZ/I18N** 保持开放。
- **P3 外观/配置/硬件**：面板几何/字号由配置驱动（hpdesk `config.hsqml` 的 bar/sidebar/island/weather/clock/cc 尺寸、字号、圆角等键，ring3 多数硬编码）；每应用 default/min 尺寸与 fullscreen 能力位/launcher·dock rank 规格（`HEPU_APP_LIST`、`hs_window_set_app_layout` 最小 320×200）；触摸手势/捏合缩放（`hstouch.c` + touch ABI，硬件依赖）；联网驱动仓库检查通知（`hs_check_driver_update_once`）；Settings 自造占位文案清理（Input 页副标题/键鼠占位项、System `SERVICES & STARTUP`、Battery 固定电源计划提示行）；启动器/控制中心玻璃单独留证；Dock 运行指示点/最小化到 Dock（如需要另立增强项）；终端字体配置；USB 真挂载/ACPI VALID 真机。

### 6.4 旧清单纠偏（第二轮核对）

- **不是 hpdesk 基线、不应再算缺口**：Settings Input 页除 IME 三项外的 KEYBOARD LAYOUT/MOUSE & TOUCHPAD/KEYBOARD SHORTCUTS 占位与副标题；Settings System 页 `SERVICES & STARTUP` 占位；Dock 运行指示点/最小化到 Dock/外部 HUG3 图标（hpdesk Dock 自身没有）；Battery“电源计划”仅为固定“均衡”提示行（真实后端不存在）；旧“工作区命名”在源码中未见实现。
- **旧状态修正**：Calculator 从 ✅ 改为 🟡（小数/退格/正负号缺失）；About/Settings About 从“🟡 动态补齐”改为 ✅（S3d-1 + S4 DESKTOP 行已完成）；Files/Terminal/Tasks 的“已对齐”描述改为按本轮明细列缺口；Wallpaper 从 ✅ 改为 🟡（JPEG 未迁）；Input 基线三项改标 ✅（仅留 P3 文案清理）。
- **有意差异（不回迁）**：锁屏不采用 hpdesk 桌面快照暗玻璃分支（用户 S3b 决定）；控制中心无后端项不放假开关；Dock 跳过了 hpdesk 的 Browser 占位槽（ring3 未内置 Browser）；ring3 额外提供的 DESKTOP WIDGETS / 工作区点 / Dock 宽高/图标 / 透明玻璃等保留。

### 6.5 推荐路线与优先级（S4 之后桌面执行入口）

**P1（日常可用性，先做）**

1. ✅ **P1-1 桌面输入补全（主体完成，2026-12-27）**：`OPEN-DESK-HOTKEYS-01` + `OPEN-DESK-BOOTLOCK-01` 已实施——修饰键/Ctrl·Win 系/F1 真实码与反向/F2–F8·F11·F12/空桌面 L/T/C/W/Tab/Space/show desktop/关闭焦点窗/Ctrl+S 转发均已迁；冷启默认纸面锁屏并支持 `hepu.lock=0`（优先）与 `/system.conf lock=0`，OOBE 不抢占。**P2-2 已补齐**：F9 Columns↔Tile / F10 Columns 焦点列循环与自动滚动；裸字母仅空桌面；F3 Panels UI 开关归 SHELL-02。证据见 [P1-1 状态](../status/HPDESK_P1_1_HOTKEYS_BOOTLOCK_2026-12-27.md) 与 `docs/status/evidence-hpdesk-p1-1-2026-12-27/`。
2. ✅ **P1-2 Terminal/shell 对齐（2026-12-27 完成）**：shell 常用文件/系统命令、历史、Tab 补全、PgUp/PgDn、ESC 不退、行内光标编辑、`/etc/terminal.conf` 字体配置与 `edit` 同步交接 Editor 已落地；验证中修复嵌套 exec 误判、process64 context CR3 未还原、exec 私有栈层碰撞 3 个内核 bug；`gate64 shell/desktop --smp 2` 双 PASS，详见 [P1-2 状态](../status/HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md) 与 `evidence-hpdesk-p1-2-2026-12-27/`。
3. ✅ **P1-3 Files 基础增强 + Notes/Calculator（2026-12-27 完成）**：Files 排序升降序（NAME/MODIFIED/SIZE）、名称过滤、多选 marks、网格视图 + PNG 缩略图（12 槽缓存/首帧占位异步解码）、复制/删除进度 + CANCEL；Notes 4096 B、旧 `/notes.txt` 兼容读取、UTF-8 光标/Home/End/上下行、PgUp/PgDn 滚动、Ctrl+S/F5/SAVE、CLEAR/F2 清空（NOTES 焦点让键）、ESC 保存退出、满缓冲拒绝提示；Calculator 5×4 20 键 + 分定点小数/退格/正负号/除零溢出 Error，并修复 `user/ulib.h` printf `%lld` 崩溃；顺带修 `desk_shell work_bottom` 被抬升任务条/Dock 遮挡窗口底边。`gate64 shell/desktop --smp 2` 双 PASS，详见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md) 与 `docs/status/evidence-hpdesk-p1-3-2026-12-27/`。
4. ✅ **P1-4 Tasks 数据补齐（2026-12-27 完成）**：`HEPU_TASK_ABI=2`（`cpu_ticks`/RSS `mem_kb`/`core`）+ `SYS_TASK_SAMPLE(269)` 系统原始采样；`tasks_gui` 显示 CPU/MEM 列与系统摘要并按 CPU 降序，END TASK 确认/成功/保护与 200% 紧凑布局验证；`gen_syscall_doc.py` 补直接 `[SYS_*]` 解析、`make_single_img64.sh` clean 后自动重建 M1 探针；`gate64 shell/desktop --smp 2` 双 PASS。证据见 [P1-4 状态](../status/HPDESK_P1_4_TASKS_SAMPLE_2026-12-27.md)、`docs/status/evidence-hpdesk-p1-4-2026-12-27/`、`docs/assets/desktop-p1-4-tasks-*.png`。**下一执行起点转入 P2-1。**

**P2（能力对齐与体验）**

- ✅ **P2-1a Tasks P2 详情（2026-12-27 完成）**：四曲线/Devices 页/规格行/线程统计/PID 输入结束已迁入并验证；同步修 `RX/TX` 真实计数与 Makefile 头依赖。详见 [P2-1a 状态](../status/HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md)、`docs/status/evidence-hpdesk-p2-1a-tasks-2026-12-27/`。
- ✅ **P2-1b Files 高级与 JPEG 解码/壁纸（2026-12-27 完成，`OPEN-DESK-APPS-02` 收口）**：4 多标签/64 节点目录树/快捷目录持久化/递归搜索/拖拽文件与目录/JPEG 缩略图与查看器；`wp_jpeg` 接入壁纸与 Files，`wallpaper-2.jpg` 入镜像；双门禁 PASS、200% compact 与持久化实测；详见 [P2-1b 状态](../status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)、`docs/status/evidence-hpdesk-p2-1b-files-2026-12-27/`。
- ✅ **P2-2 窗口管理高级版（S2e-2，已完成 2026-12-27）**：32 窗口上限、9 工作区、六布局与窗口规则、F10 Columns 横向滚动、show desktop/Ctrl+W、`OPEN-DESK-WHEEL-01` 滚轮 ABI 与桌面/应用接入已完成并留证；下一执行起点 **P2-3 `OPEN-DESK-SHELL-02`**。
- **P2-3 `OPEN-DESK-SHELL-02`**：控制中心三页式（QUICK CONTROLS 6 开关砖/DEVICES/AUDIO，无后端保持 N/A）、Panels 补 `DYNAMIC ISLAND`/`CONTROL CENTER` 开关、EDID DPI>200 自动 150% 档与说明。
- **既有 P2 并行**：`OPEN-DESK-SKIN-01`（通知视觉等）、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-I18N-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。

**P3（外观/配置/硬件相关/清理）**

- 面板几何/字号由 `config.hsqml` 键驱动；每应用 default/min 尺寸/全屏能力位/rank 矩阵；触摸手势/捏合缩放；联网驱动仓库检查通知；灵动岛展开态（长按/双击方案待定）；Settings 自造占位文案清理（Input 副标题与键盘/鼠标占位、System `SERVICES & STARTUP`、Battery 固定电源计划提示行）；Dock 运行指示点/最小化到 Dock（增强项，如产品需要）；启动器/控制中心玻璃单独截图；USB 真挂载与 ACPI VALID 真机验证；64 位内核旧桌面周边符号清理；终端字体/系统动态值中文。

**当前执行起点**：P1-1/P1-2/P1-3/P1-4/P2-1a/P2-1b 已完成 → **P2-2 窗口管理高级版（S2e-2：32 窗/9 工作区/六布局与规则/F10 Columns/Win+D/Ctrl+W）与 `OPEN-DESK-WHEEL-01` 滚轮 ABI 已完成并留证（2026-12-27）**；**下一执行起点为 P2-3 `OPEN-DESK-SHELL-02`**，其后既有 P2 并行项与 P3（含 `OPEN-DESK-FILES-COMPACT-01`）；每片按既有口径完成 QEMU 截图 + 串口 + `gate64 desktop/shell --smp 2` + 证据归档 + 状态/OPEN_BUGS/ROADMAP 同步再提交。
