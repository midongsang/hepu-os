---
title: "桌面外观迁入与 hpdesk 正统基线路线（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: planning
based_on: bd42609
supersedes: null
---
# 桌面外观迁入与 hpdesk 正统基线路线（2026-12-26）

> 依据：用户 2026-12-26 确认 **hpdesk 是正统桌面**（外观与能力基线），并要求“先迁外观”；[桌面外观首版状态](../status/HPDESK_SKIN_RING3_2026-12-26.md)（S1 已完成）。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源；本文只规定桌面外观/能力迁入顺序与口径。

## 1. 原则与口径纠偏

1. **hpdesk 是正统基线**：以 `docs/assets/desktop-0.69.3-2026-12-19.png`、`sidebar-apps-0.69.3-2026-12-19.png` 与 `kernel/shared/desktop/hpdesk.c` 现有外观/能力为验收参照。
2. **唯一实现载体是 ring3 统一桌面**：当前为 `/bin/udesk64.elf`（`user/apps/desk_shell`）。不把桌面塞回内核，也不长期维护两套产品；`hpdesk.c` 保留为基线/参考实现，**不再按“待退役/源码退役清理”处理**，最终命名与旧源码处置在功能对齐后由用户确认。
3. **迁移不等于重写产品**：能迁到 ring3 的 hpdesk 外观与能力逐项迁入；不复制平行两套实现，不回填旧内核 `hpdesk` 新功能；桌面失败/退出仍回退 80×25 文本控制台 + shell。
4. **不写成已完成**：每阶段以 QEMU 截图/串口/门禁与 `OPEN_BUGS.md`/`ROADMAP.md` 同步为完成依据。

## 2. 阶段与优先级

| 阶段 | 优先级 | 内容 | 完成标志 | 状态 |
|---|---|---|---|---|
| **S1 外观首版** | P1（已完成 2026-12-26） | 渐变壁纸、胶囊顶栏（左状态/中时钟/右状态+电源）、大时钟日期、可收起左侧 Apps/Weather 侧栏、3 列图标网格（内置 6 + 外部 HUG3 应用）、天气卡、浅暖圆角窗口、窗口存在时才显示的任务条、底部指示条；内置应用浅暖调色板；默认主题 hpdesk 浅暖色 | 全新 256MB 镜像 QEMU SMP2 `gate64 --mode desktop` PASS；空桌面/侧栏/窗口/设置/天气/外部应用截图与串口证据；D2a 外部应用链路回归 PASS | ✅ 已完成，见 [HPDESK_SKIN_RING3_2026-12-26.md](../status/HPDESK_SKIN_RING3_2026-12-26.md) |
| **S2 外观收口** | P1 | ① 统一窗口标题栏与应用顶栏，消除双标题栏；② 主题 1/2/3 与内置应用同步换肤（或明确仅保留浅暖色主题）；③ 图标资源采用 hpdesk 图标语义/位图集，字体与圆角/阴影精度提升；④ 窗口布局/workspace 指示/通知视觉对齐；⑤ 壁纸选择与布局持久化（`wallpaper 0..5`、`wallpaper_layout 0..4`） | S2 各项均有截图对照与交互验证；`OPEN-DESK-SKIN-01` 关闭或拆分尾项 | **S2a ✅ 已完成（2026-12-26）**：① 双标题栏消除（6 个内置应用去内部顶栏、内容上移）；② 运行时调色板 `g_hui_pal` + `hui_theme_load/poll`，主题 1/2/3 与 6 个内置应用同步换肤并留证，见 [S2a 状态](../status/HPDESK_SKIN_S2_RING3_2026-12-26.md)。**S2b 部分完成（2026-12-26）**：⑤ 壁纸/布局持久化已实现并留证——`/data/k2_wallpaper` 0..5（DEFAULT/DUSK/OCEAN/SUNRISE/FOREST/SOLID 程序化预设）、`/data/k2_wallpaper_layout` 0..4（FILL/FIT/TILE/CENTER，STRETCH 暂同 FILL）、Settings 按钮与选中态、启动读盘持久化、三主题底色 `g_pal.bg` 联动；同步修复 `ulib.h open()` 未显式传 mode 的隐患与 Settings 写配置先去 `unlink` 的一帧回退，见 [S2b 状态](../status/HPDESK_SKIN_S2B_RING3_2026-12-26.md)。**S2b ③a ✅ 已完成（2026-12-26）**：hpdesk 同源 TTF 字体（DejaVuSans-Subset + OpenMonoNerd-ASCII 终端等宽子集）、32/64 位图标位图（`hs_icons_data.h` → `hpdesk_icons_data.h`）、Xcursor 光标、全宽顶栏/时钟岛/底部指示条与 280×500 侧栏几何修正、6 个内置应用比例字体适配，见 [S2b③a 状态](../status/HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)。**S2b③a+ 顶栏显示模式已完成（2026-12-26）**：Settings 新增 `TOP BAR` 显示模式 `FULL`（默认 hpdesk 全宽胶囊）/ `COMPACT`（三胶囊悬浮样式）/ `HIDDEN`（隐藏顶栏，窗口可上移），写 `/data/k2_topbar` 即时生效并在冷启动持久化；三种模式均随主题 1/2/3 换色，`HIDDEN` 下关闭电源热区但仍可通过侧栏进入 Settings 恢复；见 [S2b③a+ 状态](../status/HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)。**S2b③b ✅ 已完成（2026-12-26）**：ring3 用户态 PNG 解码（`wp_png.c/.h`，8-bit 非隔行，支持灰度/RGB/索引色/灰+A/RGBA，1600×900 上限，失败回退主题渐变）+ 壁纸编号对齐 hpdesk `0=DEFAULT(wallpaper.png)/1=WARM(wallpaper-1.png)/2=SANTORINI(wallpaper-2.png)/3=DUSK/4=OCEAN/5=SOLID` + 旧配置一次性迁移（`/data/k2_wp_schema`）+ 五种布局真实实现（FILL 覆盖裁剪、FIT 完整留边、STRETCH 非等比铺满、TILE 源图原尺寸平铺、CENTER 原尺寸居中）；全新 256MB 镜像 QEMU SMP2 完成 15 张截图（五种布局、主题 3、持久化 STRETCH、损坏 PNG 回退、旧编号迁移）与 desktop/shell 双 PASS，见 [S2b③b 状态](../status/HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md)。**剩余 S2b**：④ 布局/workspace/通知视觉；D2a 外部 HUG3 应用新网格已在全新 256MB 夹具镜像复测并截图（[DEV_D2A_GRID_RETEST_2026-12-26.md](../status/DEV_D2A_GRID_RETEST_2026-12-26.md)） |
| **S2c 程序启动器页** | P1（✅ 已完成 2026-12-26） | 迁入 hpdesk 独立程序页/启动器（`hs_launcher_render`）：FULL 顶栏左区（`APPS`）/COMPACT 左 `HEPU` 胶囊/空桌面空格唤起 500×350 圆角卡片，顶部搜索框按名称不区分大小写前缀过滤、6 列×3 可见行程序网格（图标+标签）、方向键选择、回车/Esc、鼠标点选、滚动条；内置应用与外部 HUG3（槽位 8→16，当前总 22）统一列出，外部沿用 `hepu-runapp`，缺库显示模态 `LAUNCH FAILED` 弹窗（OK/Enter/Esc 关闭）；侧栏 4×3 可见 + 滚动条点击/空桌面方向键、PgUp/PgDn + `/data/k2_sidebar_open` 收起持久化 | 默认镜像 + 16 外部夹具 QEMU 1024×768 SMP2 16 张截图：打开卡片、过滤 `set`/`d2`/`app`/`term`/`missing`/`zzz`、方向键/回车启动 Terminal 与 D2 Linux、鼠标点选 Calculator/Golf One、键盘下滚启动 App Nine、缺库红横幅、侧栏滚底启动 App Twelve、冷启动侧栏展开持久化；`gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH；`OPEN-DESK-WHEEL-01`（P2）仅余鼠标滚轮受输入 ABI 限制 | ✅ 已完成，见 [S2c 状态](../status/HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-launcher-s2c-2026-12-26/` |
| **S2d 完整设置中心** | P1（✅ 已完成 2026-12-26） | 重写 ring3 `settings_gui` 为 800×540 设置中心：左侧 8 页导航（Appearance / Panels / System / About / Display / Accounts / Battery / Input）+ 右侧内容页 + 底部真实状态栏；**Appearance 接完整真实后端**（3 主题/6 壁纸/5 布局/3 顶栏模式，写 `/data/k2_*` 即时生效并持久化）；**About** 为真实只读信息（OS 0.69.3 / `/bin/udesk64.elf` ring3 / x86_64 / IPC+SHM / 文本回退 / S2d 页壳）；**Panels/System/Display/Accounts/Battery/Input** 无后端项禁用并标注 `PENDING BACKEND`，点击只打日志不改状态、不放假开关；支持鼠标点击左栏导航、Up/Down 翻页、Esc 关闭 | 全新默认镜像 QEMU 1024×768 SMP2：启动器 `set` 打开设置中心、8 页逐页截图、Input 禁用项点击日志、主题 2 深色即时换肤、DUSK+STRETCH+COMPACT 生效（`desk_shell` 串口确认）、恢复默认、键盘 Up/Down 翻页、Esc 关闭；`gate64 --mode desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH；详见 [S2d 状态](../status/HPDESK_SETTINGS_S2D_RING3_2026-12-26.md) | ✅ 已完成，证据 `docs/status/evidence-hpdesk-settings-s2d-2026-12-26/`（14 张截图） |
| **S2e 窗口管理与工作区** | P1（✅ 已完成 2026-12-26） | 窗口上限 6→16；边缘缩放、拖拽贴靠/平铺焦点窗口、任务切换器、全屏基础；真实工作区（切换/移动窗口/指示条，替换固定高亮 0 号）；**右键菜单**：桌面四操作（刷新/Files/Display/Tasks）+ 窗口关闭/取消，菜单贴边翻转；**交互容错/预测锥**：菜单若含子菜单或飞出项，加入预测锥（prediction cone）——指针从父项斜向移向子菜单的三角走廊内不切换/不关闭菜单，并保留短暂悬停延迟关闭与≥24px 容错热区；hpdesk 原版右键为单层菜单，单层阶段只做延迟关闭/热区，不引入多级复杂度；高级 TILE/BSP/COLUMNS 布局与窗口规则放 P2 | QEMU 截图：缩放/贴靠/切换器/桌面与窗口右键菜单/工作区切换与移动窗口；右键菜单贴边翻转；若存在子菜单，验证斜向移动指针穿过预测锥不误关、移出锥外才关闭；`gate64 --mode desktop` PASS、串口无 PANIC/EXCEPTION/STACK SMASH | ✅ 已完成，证据 `docs/status/evidence-hpdesk-wm-s2e-2026-12-26/`（27 张截图 + 3 份串口 + 双门禁）；实现 16 窗口上限、边缘缩放、拖拽贴靠/最大化还原、F9 平铺/F10 焦点贴靠/F11 全屏、F1 任务切换器、4 个工作区切换/移动/指示条、桌面与窗口单层右键菜单（贴边翻转 + 24px 热区 + 180ms 延迟关闭），并顺手修复 usb-tablet 右键解析、XHCI 按钮位宽、SHM/进程/IPC 容量与 Stage2 页表迁移；单层菜单不引入多级子菜单，预测锥待未来多级菜单时实现；详见 [S2e 状态](../status/HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md) |
| **S2f 应用与交互修复** | P1（✅ 已完成 2026-12-26） | 内置 6 应用单实例（重复点聚焦原窗，不再开多份）；Files 文件管理器补 `MODIFIED` 日期列、行右键 `PROPERTIES/CANCEL` 菜单、属性浮层（文件类型/大小/MODIFIED/CHANGED/创建时间如实 N/A/OPENS WITH/权限 R/W/X 开关 + `SYS_CHMOD` APPLY）；应用内容区右键转发、标题栏/桌面保留合成器右键菜单；平铺非原生尺寸盒式滤波改善文字可读性；内核 ext2 inode atime/ctime/mtime + `SYS_STAT` 时间 + `rtc64_get_utc_timestamp`；`user/ulib.h` printf 补 `%o` 与 `%0<width>` 零填充、`user/libhepu/stdio.c` 补 `%o` | 全新默认 256MB 镜像 QEMU 1024×768 SMP2：9 张截图 + 串口日志 + `gate64 --mode desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH、boot-layout OK；残留 `OPEN-DESK-TILE-RESIZE-01`（真实应用 resize/reflow）、`OPEN-DESK-FILETIME-01`（ext2 无创建时间）、`OPEN-DESK-TZ-01`（时间契约统一） | ✅ 已完成，见 [S2f 状态](../status/HPDESK_FILES_S2F_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-files-s2f-2026-12-26/` |
| **S3a 控制中心与通知** | P1（2026-12-26 登记） | 顶栏状态图标实时化/可点击；控制中心（网络/音量/亮度/电量/电源菜单/主题快捷）；通知 toast/中心/位置/关闭清空；ACPI 电量接入；托盘/媒体仅在后端就绪时接入；电源菜单区分关机与退出桌面 | 截图+串口验证状态刷新、控制中心开关、通知收发/关闭清空、电量读取；无后端项明确不可用；门禁 PASS | 未开始（详见差距清单） |
| **S3b 锁屏/登录/账户/OOBE/输入** | P1/P2（2026-12-26 登记） | 锁屏快照+时钟、登录/账户切换/改密、OOBE 首启；中文字体子集与 English/中文切换；IME 模式/候选/词频（Settings Input 页后端） | 锁屏/登录/解锁/错误口令/账户切换、OOBE 首启跳过、CJK 渲染与语言切换截图+串口；门禁 PASS | 未开始（详见差距清单） |
| **S3c 显示与高级外观** | P2（2026-12-26 登记） | 界面缩放 100–250%、运行时分辨率/方向/EDID 信息、屏保、窗口阴影开关、光标主题、壁纸切换淡入与取色、自定义强调色/背景色板 | 各项真实生效并可恢复；截图与门禁 | 未开始（详见差距清单） |
| **S3d 应用与系统工具补齐** | P1/P2（2026-12-26 登记） | P1：Tasks 行选择+结束任务、Files 复制/删除/重命名/打开/查看器浮层、Editor 独立应用与从 Files 打开、About；P2：Device Manager、Disk Manager+USB 挂载、Log Viewer、注册表/文件关联查看、驱动/系统更新检查、Terminal 深度对齐 | 各应用截图/交互/串口与门禁；后端缺失项明确不可用；不把 hpdesk 占位（Browser/App Store）当基线 | 未开始（详见差距清单） |
| **S3e 组件与面板** | P2（2026-12-26 登记） | CPU/内存/工作区/电量等桌面组件；联网天气（无网明确离线）；Dock 与面板显隐配置；面板玻璃/阴影精修 | 截图+联网/断网回退验证；门禁 PASS | 未开始（详见差距清单） |
| **S4 收口与旧基线处置** | P2 | 对照 hpdesk 外观/能力清单逐项核对；用户确认最终桌面命名（`hpdesk` / `udesk`）、旧 `hpdesk.c` 退役/保留历史开关方案 | 清单全部有结论；文档口径统一；再决定旧源码处置 | 未开始 |

## 3. 与当前主线的衔接

- S1 完成后，桌面外观按 **S2（P1）** 推进：S2a（统一标题栏 + 主题同步）、S2b 第⑤项（壁纸/布局持久化）与 S2b ③a（字体/图标/光标/桌面几何与 6 应用字体适配，含 11 张 QEMU 截图、串口、`gate64 --mode desktop/shell --smp 2` PASS）已完成并留证（[S2a 状态](../status/HPDESK_SKIN_S2_RING3_2026-12-26.md)、[S2b 状态](../status/HPDESK_SKIN_S2B_RING3_2026-12-26.md)、[S2b③a 状态](../status/HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)、[S2b③a+ 顶栏模式状态](../status/HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)、[S2b③b PNG 壁纸状态](../status/HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md)）；剩余 S2b 的布局/workspace/通知视觉与 S2e 窗口管理继续推进（D2a 外部应用新网格复测、S2c 程序启动器/侧栏、S2d 设置中心、S2e 窗口管理/工作区均已完成；滚轮 ABI 见 `OPEN-DESK-WHEEL-01`），可与既有主线穿插，不阻塞 `OPEN-UP-UTHREAD-01`/`OPEN-DIST-01`/D2b 的 P1 项。
- 完整差距清单（按源码逐类核对 hpdesk 面板/窗口管理/启动器/应用/8 页 Settings/控制中心/通知/锁屏/系统工具/显示）与 P1/P2 顺序见 [HPDESK_RING3_GAP_INVENTORY_2026-12-26.md](HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)。
- 开发者安装链路仍按 [DEV_ENABLEMENT_ROUTE_2026-12-26.md](DEV_ENABLEMENT_ROUTE_2026-12-26.md)：D2a 外部应用入口已随 S1 从右侧面板迁入左侧栏 Apps 网格，D2b `session-x11` 仍开放（`OPEN-D2-X11-01`）。
- 旧 `docs/planning/ROUTE_AND_PRIORITIES_2026-12-25.md`、`docs/status/K2_USERSPACE_DESKTOP_2026-12-25.md`、`docs/status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md` 中“hpdesk 待退役/源码退役清理”为 2026-12-25 的历史决策记录，已被本文纠偏取代；历史证据保留不改。

## 4. 不做

- 不把 ring3 桌面重新塞回内核；不维护两套桌面产品；不把深色骨架当 hpdesk 正统外观。
- 不在 S1 假装完成锁屏/登录/控制中心/联网天气/主题联动。
- 不未经确认删除 `hpdesk.c` 或改最终产品命名。
