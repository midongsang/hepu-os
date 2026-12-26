---
title: 当前未关闭问题清单
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: kernel/arch/x86_64/
---

# 当前未关闭问题清单（OPEN BUGS）

> 本文件只保留**当前仍需处理**的开放项。已关闭/已修条目、逐轮取证和长历史讨论全部移到
> [`docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`](../history/OPEN_BUGS_HISTORY_2026-12-01.md)。
> 状态口径同 `docs/status/DOC_FACT_CORRECTION_2026-12-02.md`：源码存在、编入构建、调用链可达、运行证据四层全过才算可用。
> 0.65.0 → 0.68.0 开发期的功能/修复/硬化登记见
> [`DEVELOPMENT_LEDGER_0_65_TO_0_68.md`](DEVELOPMENT_LEDGER_0_65_TO_0_68.md)；普通修复不 bump 版本。
>
> **2026-12-26 桌面口径纠偏**：用户确认 `hpdesk` 是正统桌面外观与能力基线；下方历史已关闭条目中“`hpdesk` 待退役/源码退役”的旧口径已撤销。`hpdesk.c` 继续保留为基线/参考，ring3 统一桌面逐项迁入其外观/能力；当前路线见 [DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。外观首版 S1、S2a（单标题栏/主题同步）、S2b 第⑤项（壁纸/布局持久化）、S2b③a（字体/图标/光标/桌面几何）、S2b③a+（顶栏显示模式 FULL/COMPACT/HIDDEN）与 S2b③b（PNG 图片壁纸/五布局）已完成并留证，残留登记为 `OPEN-DESK-SKIN-01`；S3b 切片 5（ring3 拼音 IME、Settings Input 后端、锁屏揭示/解锁淡出、CJK 3813 字、ext2 SMP 并发修复）已完成并留证，见 [S3b5 状态](HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)。

## 2026-12-26 开放（桌面外观 S1/S2/S3a/S3d-1/S3b 切片1–5 完成；S2b④ 通知视觉与 S3c/S3d-2/S3e 残留）

- `OPEN-DESK-SKIN-01` **hpdesk 外观迁入 ring3 S1/S2a 完成；S2b 壁纸/布局持久化、③a 字体/图标/光标、③a+ 顶栏显示模式、③b PNG 壁纸/五布局、D2a 新网格复测、S2c 启动器/侧栏、S2d 设置中心、S2e 窗口管理/工作区、S2f Files/交互修复、S2g 真实 resize/reflow、S3a 控制中心/通知/实时状态/电源菜单与 S3d-1 内置应用基础（Tasks/Files 文件动作+查看器/Editor/About）、S3b 切片1（锁屏/口令登录/SYS_AUTH）、切片2（图形 OOBE 首启向导，[S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)）与切片3（Settings Accounts 真实后端/锁屏登录账户切换，[S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)）、切片4（CJK 字体回退/English·中文实时切换/`SYS_AUTH ABI=4`，[S3b4 状态](HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）与切片5（ring3 拼音 IME/Settings Input 后端/锁屏揭示与解锁淡出/CJK 3813 字/ext2 SMP 并发修复，[S3b5 状态](HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）完成，S3b 切片 1–5 主体完成；通知视觉与 S3c/S3d-2/S3e 仍待迁（P1，2026-12-27 更新）**：现象/现状：S1 已迁入 hpdesk 0.69.3 浅暖色桌面外观首版（[HPDESK_SKIN_RING3_2026-12-26.md](HPDESK_SKIN_RING3_2026-12-26.md)）；S2a 已完成：① 6 个内置 GUI 应用移除内部 34 px 重复顶栏、内容上移 34 px，只保留 compositor 圆角标题栏（双标题栏消除）；② `libhepuui` 新增 `g_hui_pal` 与 `hui_theme_read/apply/load/poll`，`HUI_COLOR_*` 指向运行时调色板，6 个内置应用每 32 tick 轮询 `/data/k2_theme` 同步换肤，Settings 切主题立即生效，主题 1/2/3 与 `desk_shell` 调色板一致（[HPDESK_SKIN_S2_RING3_2026-12-26.md](HPDESK_SKIN_S2_RING3_2026-12-26.md)）。S2b 第⑤项已完成：`/data/k2_wallpaper` 0..5（DEFAULT/DUSK/OCEAN/SUNRISE/FOREST/SOLID 程序化预设）与 `/data/k2_wallpaper_layout` 0..4（FILL/FIT/TILE/CENTER，STRETCH 暂同 FILL）持久化，Settings 新增 6 壁纸 + 5 布局按钮并高亮选中项，`desk_shell` 每帧读盘重绘并打印 `wallpaper=<NAME>(n) layout=<NAME>(n)`，持久化启动（预置 OCEAN+FIT）与三主题底色联动验证通过（[HPDESK_SKIN_S2B_RING3_2026-12-26.md](HPDESK_SKIN_S2B_RING3_2026-12-26.md)）；同轮修复 `user/ulib.h open()` 未显式传第 3 参 mode（易把 `rdx` 残留当权限位）与 Settings 写配置先 `unlink` 造成合成器读到一帧缺省值。S2b③a 已完成（2026-12-26）：把 `hs_icons_data.h` 同源图标位图复制为 `user/libhepuui/include/hepu/hpdesk_icons_data.h`，`libhepuui` 增加 TTF 解析/渲染（`/fonts/DejaVuSans-Subset.ttf`，实机 `glyphs=137 upm=2048`）与 32×32/64×64 图标绘制，`desk_shell` 按 hpdesk 0.69.3 实拍修正全宽半透明顶栏、120×28 居中时钟岛、4 枚 24px 状态图标、48px 时钟/20px 日期（`December 26, Saturday`）、124×6 底部金条、280×500 侧栏与 80×88 图标格/48×48 图标块/10px 换行标签、18px 窗口标题图标，光标换为 hpdesk 同源 `/usr/share/cursors/default.xcur`（24×24，hot=(1,0)）；终端新增 ASCII 子集 `/fonts/OpenMonoNerd-ASCII.ttf`（18,272 B，96 glyphs，upm=1000，14px/cell9，`COLS=78`）并实拍 `echo hi`→`hi` 键盘回显，6 个内置应用按真实像素宽度适配 TTF（Settings/Notes/Calculator/Files/Terminal），构建脚本均写入新字体；全新 256MB 默认镜像 QEMU SMP2 `gate64 --mode desktop` 与 `--mode shell` 均 PASS，11 张截图+串口无 PANIC/EXCEPTION/STACK SMASH（[HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md](HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)）。S2b③a+ 已完成（2026-12-26）：Settings 新增 `TOP BAR` 三模式 `FULL`/`COMPACT`/`HIDDEN`（`/data/k2_topbar` 0..2，默认 FULL），点击即时写盘并触发 `desk_shell` 重绘与串口 `[DESK-SHELL] topbar=...`；`COMPACT` 为三胶囊悬浮样式（左 132×32 点+`HEPU`、中 132×32 时钟、右 154×32 状态图标），`FULL`/`COMPACT` 均随主题 1/2/3 换色；`HIDDEN` 隐藏顶栏/时钟岛并关闭电源热区，窗口可上移至 y=12、顶部裁剪同步放宽，仍可经侧栏进入 Settings 切回；冷启动预置 `/data/k2_topbar=1` 实测 `topbar=COMPACT(1)`，8 张截图 + `gate64 --mode desktop` PASS（[HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md](HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)）。S2b③b 已完成（2026-12-26）：新增用户态 PNG 解码器 `user/apps/desk_shell/wp_png.c/.h`（静态缓冲，zlib inflate + 5 种行滤波，支持 8-bit 非隔行灰度/RGB/索引色/灰+A/RGBA，1600×900 上限，多 IDAT 合并），壁纸编号对齐 hpdesk `0=DEFAULT(wallpaper.png)/1=WARM(wallpaper-1.png)/2=SANTORINI(wallpaper-2.png)/3=DUSK/4=OCEAN/5=SOLID`；旧 S2b 编号在缺 `/data/k2_wp_schema` 时一次迁移（1→3、2→4、3/4→0、5→5），全新镜像构建写入 schema=2 与三张 PNG；`FILL/FIT/STRETCH/TILE/CENTER` 五种布局真实实现（STRETCH 非等比铺满不再等同 FILL；DUSK/OCEAN 用 0..1024 连续坐标平滑渲染；FIT/CENTER 留 `g_pal.bg`；TILE 按源图原始尺寸，DEFAULT/WARM 512×288 可见平铺、SANTORINI 1600×900 大于屏幕按 hpdesk 语义显示左上角）；PNG 缺失/损坏/格式不支持打印 `fallback=gradient` 并回退主题渐变。QEMU 1024×768 SMP2 完成 15 张截图：默认 PNG、Settings 新按钮、SANTORINI 五布局、DEFAULT TILE、WARM、DUSK 平滑落日、主题 3 重截、持久化 SANTORINI+STRETCH、损坏 PNG 回退、旧编号迁移；`gate64 --mode desktop` 与 `--mode shell` 双 PASS，全程无 PANIC/EXCEPTION/STACK SMASH（[HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md](HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md)）。S2d 已完成（2026-12-26）：`settings_gui` 重写为 800×540 8 页壳（Appearance 真实后端：3 主题/6 壁纸/5 布局/3 顶栏模式写 `/data/k2_*` 并联动 `desk_shell`；About 只读基线信息；Panels/System/Display/Accounts/Battery/Input 禁用并标 `PENDING BACKEND`，点击只打日志不改状态；鼠标/UpDown/Esc 导航），QEMU 1024×768 SMP2 14 张截图 + `gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH（[HPDESK_SETTINGS_S2D_RING3_2026-12-26.md](HPDESK_SETTINGS_S2D_RING3_2026-12-26.md)、`evidence-hpdesk-settings-s2d-2026-12-26/`）。S2c 已完成（2026-12-26）：独立程序启动器（500×350 卡片、468×40 搜索框大小写不敏感前缀过滤、6 列×3 可见行图标网格、方向键/回车/Esc/鼠标点选/滚动条、空格与 FULL 顶栏左区/COMPACT 左胶囊入口，内置 6 + 外部 16 统一列出，外部走 `hepu-runapp`，缺库改为模态 `LAUNCH FAILED` 弹窗）+ 侧栏 `MAX_EXT_APPS` 8→16、4 行×3 列可见（修正旧 5 行末行溢出）、右侧滚动条点击与空桌面 Up/Down/PgUp/PgDn 滚动、收起状态持久化 `/data/k2_sidebar_open`；修复初版把 ASCII `g/i/j/l`(103/105/106/108) 误作方向键别名的输入 bug；默认镜像 + 22 应用夹具 QEMU 1024×768 SMP2 16 张截图、`gate64 desktop/shell --smp 2` 双 PASS、5 组串口 0 PANIC/EXCEPTION/STACK SMASH（[HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md](HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)）。仅鼠标滚轮滚动受 ring3 输入 ABI 无滚轮字段限制未迁，登记 `OPEN-DESK-WHEEL-01`（P2）。S2e 已完成（2026-12-26）：16 窗口上限、边缘缩放、拖拽贴靠/最大化还原、F9 平铺/F10 焦点贴靠/F11 基础全屏、F1 任务切换器、4 个真实工作区（切换/移动/指示条）、桌面与窗口单层右键菜单（贴边翻转 + 24px 热区 + 180ms 延迟关闭）；同步修复 usb-tablet 右键解析、XHCI 按钮位宽、SHM 8→32、用户进程槽 16→24、IPC 队列 16→24 与 Stage2 页表迁到 0x3100000（见 `OPEN-DESK-S2E-CAP-01` 与 [S2e 状态](HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md)，证据 `docs/status/evidence-hpdesk-wm-s2e-2026-12-26/`）。S2f 已完成（2026-12-26）：内置 6 应用单实例（重复点聚焦原窗）、Files `NAME/MODIFIED/SIZE` 日期列 + 行右键 `PROPERTIES/CANCEL` 属性浮层（类型/大小/MODIFIED/CHANGED/创建时间如实 `N/A (EXT2 NO BIRTH TIME)`/OPENS WITH/权限 R/W/X + `SYS_CHMOD` APPLY）、应用内容区右键转发（标题栏/桌面保留合成器菜单）、平铺盒式滤波可读性、ext2 inode 时间戳与 `ulib.h` printf `%03o`/`libhepu stdio.c` `%o` 修复（见 [S2f 状态](HPDESK_FILES_S2F_RING3_2026-12-26.md)，证据 `docs/status/evidence-hpdesk-files-s2f-2026-12-26/`）；残留登记 `OPEN-DESK-TILE-RESIZE-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`。S2g 已完成（2026-12-26）：内置 6 应用真实 resize/reflow、平铺/贴靠/全屏不再拉伸（[S2g 状态](HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)，证据 `docs/status/evidence-hpdesk-tile-reflow-s2g-2026-12-26/`）；极小车窗滚动/拖拽实时重排/外部旧应用缩放回退见 `OPEN-DESK-TINY-REFLOW-01`。残留：CJK 字体回退与中文界面已由 S3b 切片4 迁入（`HepuCJK.ttf` 初版 829 字已在 S3b5 扩至 3813 字，中英目录已扩至 537 条，新增界面中文仍需检查 cmap 覆盖；Terminal shell 自身输出仍英文）；④ 通知视觉未对齐；外部 HUG3 应用新 80×88 网格已用全新 256MB 夹具镜像复测并截图（[DEV_D2A_GRID_RETEST_2026-12-26.md](DEV_D2A_GRID_RETEST_2026-12-26.md)）；hpdesk 独立程序启动器页（`hs_launcher_render`，空格/顶栏入口唤起 500×350 搜索卡片 + 6 列程序网格 + 过滤/方向键/回车/滚动）已迁入并留证（[HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md](HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)），仅鼠标滚轮受输入 ABI 限制未做（`OPEN-DESK-WHEEL-01`，P2）；hpdesk 完整多页 Settings 已迁入 8 页壳（S2d：Appearance 完整真实后端 + About 只读，其余 6 页禁用标 `PENDING BACKEND` 待 S3a/S3b/S3c/S3d-2/S3e 后端逐项启用）；主题 3 已在 S2b③b 重截（WARM AMBER + SANTORINI FIT）；S3a 已完成（2026-12-26）：`SYS_SYSTEM_STATUS(261)`/`SYS_POWER_ACTION(262)`、FULL/COMPACT 顶栏实时状态图标与命中、控制中心 6 卡/可拖音量条/亮度明确 N/A/POWER/NOTIFICATIONS、32 条通知队列/6 秒 toast/四角位置持久化/DND/通知中心 5 行分页/逐条关闭/清空/键盘翻页与 Esc、电池面板、Settings Battery 只读 ACPI 行、Panels 通知位置、电源菜单 EXIT DESKTOP/REBOOT/SHUT DOWN（真实 flush+ACPI），16 张 QEMU 截图 + 4 份串口 + 双门禁 PASS（[S3a 状态](HPDESK_SHELL_S3A_RING3_2026-12-26.md)、`docs/status/evidence-hpdesk-shell-s3a-2026-12-26/`）；后端边界登记为 `OPEN-DESK-S3A-BACKEND-01`（P2）。⑥ 锁屏与口令登录（S3b 切片1）、图形 OOBE 首启（S3b 切片2）、Settings Accounts 真实后端/登录账户切换（S3b 切片3）、CJK 字体回退/English·中文实时切换（S3b 切片4）与 S3c-2b 运行时分辨率切换（[S3c-2b 状态](HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)）已完成，IME/解锁淡出动画、联网天气、应用商店/设备/磁盘管理入口未迁；天气卡 link up 已明确显示 `Weather N/A / Online - no feed`，仍无联网天气数据。根因判断：按阶段先迁外观壳、标题栏与主题联动、壁纸布局持久化、字体/图标/光标资源与 PNG 解码/五布局，剩余 ④ 布局视觉与 S3 能力按阶段迁入；无 PANIC/EXCEPTION/STACK SMASH，属分阶段功能边界而非运行缺陷。影响范围：默认桌面已呈 hpdesk 风格、6 个内置应用单标题栏并随三主题换肤，但不能宣称与 hpdesk 功能等价；主题同步为文件轮询约 0.3s，外部 HUG3 应用自行绘制不强制换肤；D2a 原右侧面板坐标仍仅作历史证据。复现证据：`docs/status/evidence-hpdesk-skin-2026-12-26/`、`docs/status/evidence-hpdesk-skin-s2-2026-12-26/`、`docs/status/evidence-hpdesk-skin-s2b-2026-12-26/`、`docs/status/evidence-hpdesk-skin-s2b3-2026-12-26/`、`docs/status/evidence-hpdesk-topbar-display-2026-12-26/`、`docs/status/evidence-hpdesk-png-wallpaper-2026-12-26/`、`docs/status/evidence-dev-d2-grid-2026-12-26/`、`docs/status/evidence-hpdesk-launcher-s2c-2026-12-26/`、`docs/status/evidence-hpdesk-settings-s2d-2026-12-26/`、`docs/status/evidence-hpdesk-shell-s3a-2026-12-26/`（S1 9 张 + S2a 10 张 + S2b 9 张 + S2b③a 11 张 + S2b③a+ 8 张 + S2b③b 15 张 + D2a 新网格 4 张 + S2c 16 张 + S2d 14 张 + S3a 16 张截图、主题/壁纸/布局/字体/光标与终端输入串口、持久化启动串口、损坏 PNG 回退与旧编号迁移串口、S3a 4 份串口与双门禁、产物哈希）。下一步：S3d-1 内置应用基础（Tasks/Files/Editor/About）、S3b 切片1（锁屏/口令登录/SYS_AUTH）、切片2（图形 OOBE）、切片3（Settings Accounts 真实后端 + 登录账户切换）与切片4（CJK 字体回退 + English/中文实时切换 + `SYS_AUTH ABI=4`）已完成（[S3d-1 状态](HPDESK_SHELL_S3D1_RING3_2026-12-26.md)、[S3b 状态](HPDESK_SHELL_S3B_RING3_2026-12-26.md)、[S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)、[S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)、[S3b4 状态](HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)），按 [DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 继续 **S3c（显示缩放/分辨率/屏保/自定义色）→ S3d-2（USB/磁盘系统工具）→ S3e（联网天气/桌面组件/系统工具套件）**（S2e 窗口管理/工作区与 S3a 控制中心/通知/实时状态已完成，滚轮见 `OPEN-DESK-WHEEL-01`，S3a 后端边界见 `OPEN-DESK-S3A-BACKEND-01`，预测锥留待多级子菜单出现时实现），逐项补截图/门禁；S4 与用户确认命名及旧 `hpdesk.c` 处置后关闭。

- `OPEN-DESK-PARITY-01` **hpdesk → ring3 能力差距已按源码盘点；S2c 启动器/侧栏、S2d 设置中心、S2e 窗口管理/工作区、S3a 控制中心/通知/实时状态/电源、S3b 切片1 锁屏/口令登录、切片2 图形 OOBE、切片3 Accounts/登录账户切换、切片4 CJK/中英文切换与切片5 ring3 拼音 IME/Settings Input 后端/锁屏揭示解锁淡出/CJK 3813 字已完成，仍有应用深度/S3c/S3d-2/S3e 系统工具等未迁（P1，2026-12-27 更新）**：现象/现状：外观已迁 S1/S2a/S2b③a/③a+/③b/S2c/S2d（独立程序启动器、侧栏 16 外部槽位/滚动/收起持久化、8 页设置中心与 Appearance 真实后端、About 只读信息），但对照 `kernel/shared/desktop/hpdesk.c`（及 `hs_apps.c`/`hs_simple_apps.c`/`hs_systools64.c`）与 `user/apps/desk_shell`/`user/apps/k2apps`：程序启动器已迁（S2c，见 [HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md](HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)）；Settings 已迁 8 页壳（S2d；Appearance 真实后端 + About 只读，6 页禁用标 `PENDING BACKEND` 待后端）；窗口管理基础已迁（S2e：16 窗口、边缘缩放、贴靠/平铺/全屏、任务切换器、4 工作区、单层右键菜单；仍余 16 vs 32、高级布局、多级菜单预测锥，见 [S2e 状态](HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md)）；内置应用原生 resize/reflow 已补（S2g，见 [S2g 状态](HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)，极小窗/拖拽实时/外部应用边界见 `OPEN-DESK-TINY-REFLOW-01`）；S3a 已于 2026-12-26 迁入控制中心/通知中心/实时状态/电源菜单（音量真实后端、电量只读 ACPI、亮度明确 N/A；托盘/媒体/亮度无后端边界见 `OPEN-DESK-S3A-BACKEND-01`，见 [S3a 状态](HPDESK_SHELL_S3A_RING3_2026-12-26.md)）；锁屏/口令登录已由 S3b 切片1 迁入（SYS_AUTH + 纸面锁屏/登录页（含 VKB/PWR）+ 错误拒绝/未配置直通，见 [S3b 状态](HPDESK_SHELL_S3B_RING3_2026-12-26.md)）；OOBE 已由 S3b 切片2 迁入（[S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)）；登录账户切换与 Settings Accounts 身份/角色/改密已由 S3b 切片3 迁入（`SYS_AUTH ABI=3` LIST/LOGIN/CHANGE_PW，[S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)）；CJK 字体回退与 English/中文实时切换已由 S3b 切片4 迁入（`SYS_AUTH ABI=4` SET_LANG + Settings System 语言行，[S3b4 状态](HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）；IME 与解锁淡出动画未迁；6 个内置应用为精简版（Files 已于 S2f 补日期列/行右键属性/权限 R/W/X 与 chmod，仍缺复制/删除/重命名/查看器/直接打开；Tasks 无选行结束任务、Notes 无独立 Editor，缺 About/Device Manager/Disk Manager/Log Viewer）；天气仅离线占位；UI 缩放/分辨率切换/屏保/阴影/光标主题/取色未迁。根因判断：S1–S2 阶段只迁外观与基础窗口，其余能力此前散落在 S3 一句话里未拆项；属分阶段功能边界，非运行缺陷；Browser/App Store/Image 独立窗口在 hpdesk 本身为占位或外部依赖，不计入基线。影响范围：ring3 桌面可看可开关内置应用，但尚不能宣称具备 hpdesk 日常桌面能力；完整清单见 [HPDESK_RING3_GAP_INVENTORY_2026-12-26.md](../planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)。复现证据：差距清单逐项引用源码函数（`hpdesk.c` 的 `hs_launcher_render`、`hs_window_resize_begin_at`、`hs_switcher_render`、`hs_control_center_render`、`hs_notification_*`、`hs_lock_*`、`hs_settings_window_render`、`hs_panel_registry_init` 等）与 ring3 `desk_shell.c`/`k2apps/*` 现状。下一步：按清单 P1 顺序执行——D2a 外部应用网格复测（已完成，[DEV_D2A_GRID_RETEST_2026-12-26.md](DEV_D2A_GRID_RETEST_2026-12-26.md)）→ S2c 启动器页（已完成）→ S2d 设置中心（已完成，[HPDESK_SETTINGS_S2D_RING3_2026-12-26.md](HPDESK_SETTINGS_S2D_RING3_2026-12-26.md)）→ S2e 窗口管理与工作区（已完成，[HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md](HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md)）→ S2f 应用与交互修复（已完成，[HPDESK_FILES_S2F_RING3_2026-12-26.md](HPDESK_FILES_S2F_RING3_2026-12-26.md)）→ S3a 控制中心/通知/状态（已完成，[S3a 状态](HPDESK_SHELL_S3A_RING3_2026-12-26.md)）→ S3d-1 内置应用基础（已完成，[S3d-1 状态](HPDESK_SHELL_S3D1_RING3_2026-12-26.md)）→ S3b 切片1 锁屏/登录（已完成，[S3b 状态](HPDESK_SHELL_S3B_RING3_2026-12-26.md)）→ S3b 切片2 图形 OOBE（已完成，[S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)）→ S3b 切片3 Accounts 真实后端 + 登录账户切换（已完成，[S3b3 状态](HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)）→ S3b 切片4 CJK 字体回退 + English/中文切换 + `SYS_AUTH ABI=4`（已完成，[S3b4 状态](HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)）→ S3b 切片5 ring3 拼音 IME + Settings Input 后端 + 锁屏揭示/解锁淡出 + CJK 3813 字（已完成，[S3b5 状态](HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)）→ S3c/S3d-2/S3e；每阶段截图/门禁/证据/文档同步后关闭对应子项，未完成前保持本项开放。 **S2e 右键菜单已完成单层版（2026-12-26）**：桌面 4 项（REFRESH/OPEN FILES/DISPLAY/TASKS）与窗口 2 项（CLOSE/CANCEL）做贴边翻转、24px 容错热区与 180ms 悬停延迟关闭，QEMU 已实测（见 S2e 状态文档）；hpdesk 原版右键为单层菜单，本阶段不引入多级子菜单，因此预测锥（prediction cone）尚无子菜单走廊可测，留待未来出现子菜单/飞出项时与该多级菜单一起实现并验证，不宣称已实现；详见 `docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md` 与 `HPDESK_RING3_GAP_INVENTORY_2026-12-26.md`。
- `OPEN-FS-INODE-ATTR-01` **64 位 ext2 单 inode 属性读改写跨两次锁调用，并发 chmod/chown 同一 inode 可能丢失一次更新（P2，2026-12-27 S3b5 修复 ext2 并发元数据损坏时审计登记）**：现象/现状：`syscall64_full.c do_chmod_path()` 先 `ext2_64_lookup()` 后分别调用 `ext2_read_inode()` 与 `ext2_write_inode()`；S3b5 已给这两个入口各自加 `fs_lock_enter/exit`，修复了共享块缓冲被并发覆盖写坏 inode 表的问题，但“读 inode→改 i_mode/uid/gid→写 inode”两次调用之间会释放锁，两个 CPU 同时 chmod/chown 同一 inode 时后写者可能覆盖先写者的属性；本轮 QEMU 未观察到实际故障。根因判断：属性 RMW 未在 ext2 层构成单事务，`do_chmod_path` 及同类 syscall 在 VFS/syscall 层拆分读写。影响范围：P2；并发修改同一 inode 权限/属主，可能丢一次权限/属主更新；不影响普通读/写文件，也不影响本轮 `freq_probe` 4/4 与 fsck PASS。复现证据/依据：`kernel/arch/x86_64/syscall64_full.c` `do_chmod_path` 约 1334 行；`kernel/arch/x86_64/ext2_64.c` `ext2_read_inode`/`ext2_write_inode` 锁包装约 284/1165 行；`docs/status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md` 第 7/9 节。下一步：在 `ext2_64.c` 增加 `ext2_64_patch_inode(ino, callback)` 单事务 RMW 接口并让 chmod/chown 改走该接口；`ext2_64_recount_free`/`ext2_64_repair_inode_dirs` 等离线维护入口非运行时路径，后续补锁即可。

- `OPEN-DESK-PID-01` **S2b 迭代中曾两次出现 `[HEPUUI] FAIL desk.pid not found` 致 GUI 应用连接失败，重建后暂未复现（P2，2026-12-26 新登记）**：现象/现状：S2b 首次两轮测试（当时镜像由未带 `ulib.h open()` mode=0 修复的 `settings_gui.elf` 构建）点击 Settings 后串口出现 `[SETTINGS-GUI] start pid=104`、随后 `[HEPUUI] FAIL desk.pid not found`、`[SETTINGS-GUI] FAIL connect`，应用退出；`desk_shell` 侧有 `publish_pid()` 写 `/desk.pid` 与 `/data/desk.pid` 的代码路径，调试镜像曾打印 `pub /desk.pid=101 wn=3` 后再读成功。之后重建（`ulib.h open()` 改 `syscall3(...,0)`、Settings 写配置去 `unlink`）在最终镜像上完成 1 轮完整交互 + 1 轮持久化启动 + 2 轮快速复测，Settings 均 `[HEPUUI] CONNECTED`/`READY`，未再复现。根因判断：未最终定位；疑与启动期 `/desk.pid`（或 `/data/desk.pid`）创建/可见性或两参 `open()` 把 `rdx` 残留当 mode 有关，但无确证；也可能为早期构建/时序偶发。影响范围：若复现，桌面启动后立刻点击 GUI 应用可能连接失败一次（约 3–6 秒重试后退出），需重新点击；不涉及内核崩溃，桌面主循环保持存活。复现证据：首次两轮失败仅见当轮临时串口（/tmp 已被重建覆盖，未及归档原文）；通过后证据见 `docs/status/evidence-hpdesk-skin-s2b-2026-12-26/serial_s2b_ui.txt`、`serial_s2b_persist.txt`（`CONNECTED`/`READY`），以及同会话快速复测两轮均 `connected=True settings_ready=True pid_fail=False`。S2b③a 迭代（2026-12-26）又完成 1 轮 6 内置应用连续启动（全部 `CONNECTED`/`READY`）与 desktop/shell SMP2 门禁，仍未复现；证据见 `docs/status/evidence-hpdesk-skin-s2b3-2026-12-26/serial_s2b3_ui.txt`。S2b③a+ 顶栏模式迭代（2026-12-26）中 Settings 连续两次启动（含 `HIDDEN` 后经侧栏恢复）均 `READY`、`gate64 --mode desktop` PASS，仍未见 `desk.pid not found`；证据 `docs/status/evidence-hpdesk-topbar-display-2026-12-26/`。S2b③b PNG 壁纸迭代（2026-12-26）交互轮 Settings 连续 9 次启动均 `READY`/`EXIT`、desktop/shell 双 PASS，仍未见 `desk.pid not found`；证据 `docs/status/evidence-hpdesk-png-wallpaper-2026-12-26/serial_ui.txt`。下一步：在 SMP2 下连续 10 次冷启动并点击 Settings，保留失败串口；若复现，在 `user/libhepuui/src/desk_client.c:read_desk_pid()` 对 `open` 返回值/`read` 字节数与失败码打印（区分 ENOENT/EACCES/空文件），并核查 `desk_shell.c:publish_pid()` 与根目录/ext2 目录项可见时序；定位根因前不关闭本项。


- `OPEN-DESK-S2E-CAP-01` **S2e 16 窗口暴露的 3 处容量上限与 1 处 USB 右键解析缺陷已修复并验证（已关闭，2026-12-26，P1）**：现象：S2e QEMU 中（1）`usb-tablet` 右键点击完全无事件，桌面右键菜单无法触发；（2）连续打开 Calculator 第 9 个窗口 `FAIL shm_create bytes=576000`；（3）第 13 个窗口 `No free process slot` / `FAIL ipc queue create`。根因：（1）`kernel/arch/x86_64/usb64.c` 把 `report[0]==2` 一律当 Report ID 2 右移 1 字节，QEMU 无 Report ID 的 6 字节报告仅按右键时 b0=0x02 被误切；同时审计发现 `xhci64.c` 按钮 usage 只取首个 1-bit report_size 而非累计宽度；（2）`shm64.c` `SHM64_MAX_SEGS 8`；（3）`MAX_USER_PROCS 16`、`IPC64_MAX_QUEUES 16` 及对齐表 `MM_VMA_PROC_SLOTS/SECCOMP_SLOTS/MAX_FD_TABLES`。修复：usb64 新增 `no_report_id` 判定（见到 b0!=2 后 b0 直接作按钮位图；真带 Report ID 2 设备仍走旧路径），xhci64 累计按钮 usage 位宽（上限 32 bit）；SHM 段 8→32；用户进程槽 16→24、IPC 队列 16→24、三张对齐表同步 24/25；用户槽扩容使 `__bss_end=0x3016880` 越过旧 `PT_BASE=0x2F00000` 和 48MB 映射，Stage2 低/高映射 24→25×2MB（50MB）、`PT_BASE` 移到 `0x3100000`，`tools/boot_layout.env` 与 `pmm64.c` 保留区同步。验证：QEMU 1024×768 SMP2 右键菜单正常打开（kind=window/desktop），连续 16 窗口 `CONNECT count=1..16`/`shm=1..16`，第 17 个 `reject CONNECT pid=120 (window table full)`，任务条 16 chip 压缩单行；`gate64 desktop/shell --smp 2` 双 PASS、`check_boot_layout.py` OK（1,017,224/1,441,792 B）、三组串口 0 PANIC/EXCEPTION/STACK SMASH。证据：`docs/status/HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md`、`docs/status/evidence-hpdesk-wm-s2e-2026-12-26/`。
- `OPEN-DESK-TILE-RESIZE-01` **内置 6 应用真实 resize/reflow 已实现并验证（已关闭，2026-12-26，P2）**：现象：S2f F9 两窗平铺 506×638 时 Files 与 Calculator 整窗位图被缩放拉伸。修复：`desk.h` 新增向后兼容能力协商 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE` 与 `HDESK_EV_RESIZE`（`desk_client.c hdesk_set_resizable/hdesk_poll_event`）；`desk_shell` 连接时分配整屏上限表面（1024×768×4=3 MiB，`surf_stride` 固定）并在贴靠/还原/全屏/平铺/拖拽还原/边缘 resize 结束发送 resize 事件；Files/Calculator/Terminal/Notes/Tasks/Settings 均按新尺寸原生重排；未声明能力的旧应用保留盒式滤波缩放回退。配套 `shm64.c` 单段上限 512→1024 页（2→4 MiB）并修复段槽复用失败清理 double-free 风险。验证：全新 256MB 默认镜像 QEMU 1024×768 SMP2 6 张截图（两窗/全屏/贴靠/设置+终端/笔记+任务/六窗）、4 轮串口、Calculator 点击 7+8=15、`gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH、boot-layout OK（kernel 1,018,120/1,441,792 B）；见 [S2g 状态](HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-tile-reflow-s2g-2026-12-26/`。残余边界转 `OPEN-DESK-TINY-REFLOW-01`。
- `OPEN-DESK-TINY-REFLOW-01` **极小窗口/六窗平铺的 Settings 滚动、拖拽中实时 reflow 与外部应用 resize 适配未做（P2，2026-12-26 S2g 新登记）**：现象/现状：（1）六内置应用 F9 平铺到 506×191 时，Settings 因高 <340 只显示 `SETTINGS WINDOW TOO SMALL / RESIZE OR MAXIMIZE TO VIEW CONTROLS` 提示页，尚未实现 Appearance 页纵向滚动/紧凑布局，控件需放大窗口才能操作（`evidence-hpdesk-tile-reflow-s2g-2026-12-26/06-six-window-tiny.png`）；Calculator 已在矮窗压缩显示区后四行按键完整可用，其余应用裁剪正常。（2）边缘拖拽缩放过程中仍由合成器缩放旧表面，松开鼠标后才发送 `HDESK_EV_RESIZE` 重排；拖拽中无实时重排（避免拖拽移动事件刷满 IPC 队列）。（3）未声明 `HDESK_CAP_RESIZE` 的旧/外部 HUG3 应用仍走盒式滤波缩放，尚无外部适配指南/示例。根因判断：S2g 先覆盖内置 6 应用在常规平铺槽位（506×638/1024×768）的原生 reflow；极小车窗滚动布局、拖拽 IPC 节流实时重排与第三方 APP 接入属于下一层体验增强，不是现有平铺拉伸回归。影响范围：两窗及常规贴靠/全屏已无拉伸；六窗平铺下 Settings 需放大窗口；拖拽缩放过程中与外部旧应用仍可能看到缩放过渡。复现证据：`docs/status/HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md` 第 2/3 节与 `evidence-hpdesk-tile-reflow-s2g-2026-12-26/{06-six-window-tiny.png,serial_04_six_window.txt}`。下一步：为 Settings Appearance 增加内容滚动/紧凑断点，或调整多窗平铺网格减少极端矮槽位；评估拖拽中每 N ms 合并发送 resize 的 IPC 限流方案；补外部应用 `hdesk_set_resizable` 接入说明与示例；补小窗滚动与拖拽实时重排截图/门禁回归。
- `OPEN-DESK-FILETIME-01` **EXT2 无 birth time，Files 属性“创建时间”只能显示 N/A；`vfs_stat.mtime` 对 ext2 内部仍为 0（P2，2026-12-26 S2f 登记）**：现象/现状：Files 属性浮层按用户要求展示 CREATED，但 ext2 inode 无创建时间字段，当前如实显示 `N/A (EXT2 NO BIRTH TIME)`（`evidence-hpdesk-files-s2f-2026-12-26/03-properties-overlay.png`）；`CHANGED` 为 ctime，`MODIFIED` 为 mtime。`SYS_STAT` 路径已通过 `ext2_64_stat_attrs_time()` 返回 atime/mtime/ctime，但 `vfs64_ext2.c ext2_stat()` 的 `vfs_stat.mtime` 仍置 0（避免给 ELF 装载调用链增加 wrapper 栈帧触发 `STACK SMASHING`，见 S2f 状态 1.5）。根因判断：ext2 磁盘格式无 birth time（ext4 才有 crtime），且当前内核栈深度对 `vfs64_stat` 路径敏感；属文件系统格式/内核 ABI 能力缺口，不是 UI 遗漏。影响范围：用户无法看到真正创建时间；内核内部依赖 `vfs_stat.mtime` 的模块拿到 0；用户态 `SYS_STAT` 时间正常。复现证据：`docs/status/HPDESK_FILES_S2F_RING3_2026-12-26.md` 1.2/1.5 与 `evidence-hpdesk-files-s2f-2026-12-26/serial_ui.txt`（`props open name=fonts mode=755 type=FOLDER openwith=FILES (FOLDER)` 与 `CREATED N/A` 截图）。下一步：评估在只读/可写 ext2 上用未用 inode 字段/xattr 或 `/data` 元数据 sidecar 记录首次创建时间（需说明迁移/兼容与伪造风险），或提供从 ext4 crtime 读取的挂载路径；另评估把 `ext2_stat` 时间读取做成不增栈帧的内联/静态缓冲方案，统一 `vfs_stat.mtime`，补创建时间与内部 mtime 探针。
- `OPEN-DESK-TZ-01` **RTC 墙钟、UTC 时间戳与 Files 固定 +8h 显示三套时间约定未统一（P2，2026-12-26 S2f 登记；2026-12-27 S3b2 OOBE 更新）**：现象/现状：QEMU `-rtc base=localtime` 下 `rtc64_get_timestamp()` 把本地墙钟字段当 UTC 做历法，桌面顶栏 `time()` 使用该墙钟；rootfs 镜像由宿主 mke2fs 写真实 UTC epoch；S2f 为让 Files 时间与顶栏一致，ext2 inode 时间/chmod ctime 写 `rtc64_get_utc_timestamp()`（`rtc64_get_timestamp() - g_utc_offset_min*60`，默认 480），Files `fmt_time()` 显示固定 +8h，实测目录时间与顶栏同为 20:25（修复前镜像 12:16 vs 顶栏 20:16）。S3b 切片2 已让 OOBE 时区选择写入 `/system.conf` 的 `utc_offset_min`，启动 `rtc64_load_system_conf()` 恢复 `g_utc_offset_min`（东京重启串口 `[TZ] utc_offset_min=540 source=/system.conf`），但 ring3 顶栏仍直接绘制 `time()` 墙钟、Files 仍固定 +8，显示未随配置偏移变化。根因判断：`rtc64.c` 历史同时提供墙钟字段与本地历法 API，未明确 Unix epoch/本地偏移契约；Files 只是消费者，无法单独解决。影响范围：文件时间与顶栏显示在非 UTC+8 时区/夏令时下不正确；日志时间、内核其他 `time()` 调用与新 `rtc64_get_utc_timestamp()` 可能继续不一致；时区现已可经 OOBE 配置并恢复内核偏移，但无 Settings 时区页、显示链路未统一。复现证据：`docs/status/HPDESK_FILES_S2F_RING3_2026-12-26.md` 1.5、`evidence-hpdesk-files-s2f-2026-12-26/{01-files-date-column.png,serial_ui.txt}`、[S3b2 状态](HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md) 与 `evidence-hpdesk-shell-s3b2-2026-12-27/{serial-tz-restore.txt,tz-01-tokyo-reboot.png}`。下一步：统一内核时间契约（`rtc64_get_utc_timestamp()` 为唯一 epoch，新增/明确本地偏移转换 API，去除把墙钟当 UTC 的歧义），Settings 增加时区/UTC 偏移页复用 `utc_offset_min`，Files/顶栏/日志统一走同一本地化函数，补不同时区与 DST 回归。
- `OPEN-DESK-S3A-BACKEND-01` **S3a 无表 QEMU 仅验证 EVT/ACPI DECLARED 边界；亮度/媒体/托盘/WiFi 软开关等无后端，VALID 电量与越权负向未实测（P2，2026-12-26 S3a 新登记）**：现象/现状：（1）QEMU 默认命令无 ACPI 表，电池只验证 `DECLARED / NO READING` 与 AC `NOT DECLARED`，`VALID` 电量/充放电方向/健康度/剩余时间与 AC 在线分支未在真实 ACPI 电池或可注入 `_BIF/_BST/_PSR` 的固件环境验证；（2）ring3 无背光控制后端，控制中心/顶栏亮度明确显示 `NO BACKLIGHT DRIVER`/`N/A`，Settings 无亮度滑条，不放可点假控件；（3）无媒体控制后端（播放/上一首/下一首）、无外部托盘协议、无 WiFi 软开关/扫描后端，控制中心只显示 NETWORK/AUDIO 卡真实状态，不提供假开关；（4）AC97 用 `-audiodev none` 验证了音量读写链路（`status ... vol=59`、`cc volume=59`），没有音频输出可听 QA；（5）`SYS_SYSTEM_STATUS` 写命令与 `SYS_POWER_ACTION` 仅允许 `/bin/udesk64.elf` 的权限门禁为代码审查，未跑普通 ring3 应用越权负向探针；（6）ACPI 初始化失败缓存后默认 QEMU 仅一次 `[BAT] aml: no acpi tables`，但真实 ACPI 表解析后的轮询行为未测。根因判断：S3a 目标是把控制中心/通知/实时状态骨架与真实可接的后端（ACPI 只读、AC97 音量、e1000 link、电源）接通，缺失的硬件/服务后端必须留空并明确不可用，不造 UI 假功能。影响范围：默认 QEMU 下桌面状态区与控制中心如实显示不可用；真实笔记本/带 ACPI 表的 QEMU 上电池/AC 展示尚未验收；无背光/媒体/托盘/WiFi 开关能力；安全边界未做动态负向证明。复现证据：`docs/status/evidence-hpdesk-shell-s3a-2026-12-26/{serial_default.txt,serial_live_net_audio.txt,serial_shutdown.txt,serial_reboot.txt,03-control-center-default.png,11-control-center-live.png,12-control-center-volume.png}`、`HPDESK_SHELL_S3A_RING3_2026-12-26.md` 第 4 节。下一步：在带真实/模拟 ACPI 电池表的 QEMU/真机验证 VALID 读数与 AC 在线/离线切换并留证；设计 ring3 背光/媒体/托盘/WiFi 后端 ABI 后逐项接线（未接通前继续显示不可用）；补一个普通 ring3 探针调用写状态/电源 syscall 验证返回拒绝且无副作用；用可听音频输出做 AC97 音量/静音 QA；同步补 Settings Display/Media 页面时只暴露真实后端。
- `OPEN-DESK-WHEEL-01` **ring3 输入 ABI 无鼠标滚轮字段，侧栏/启动器暂不能滚轮滚动（P2，2026-12-26 新登记）**：现象/现状：`kernel/include/input_uapi.h` 的 `input_uapi_event_t` 固定 20 字节（type/code/x/y/buttons），`sys_input64_poll()` 只产生 `INPUT_UAPI_KEY` / `INPUT_UAPI_MOUSE`，不传递滚轮增量；hpdesk 的侧栏 `hs_sidebar_handle_wheel()` 与启动器滚轮滚动因此无法在 ring3 原样迁入。S2c 已用替代交互完成滚动：侧栏右侧滚动条点击定位、空桌面 Up/Down/PgUp/PgDn 与启动器方向键/滚动条点击，均有 QEMU 截图与串口验证（`docs/status/HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md`、`docs/status/evidence-hpdesk-launcher-s2c-2026-12-26/`）。根因判断：64 位 ring3 输入 UAPI 是 20 字节固定布局，仅有键盘与鼠标按键/位置，未定义滚轮事件字段或新 syscall；属 ABI 能力缺口，不是渲染/命中缺陷。影响范围：ring3 桌面侧栏、启动器及任何需要滚轮滚动的 ring3 应用（32 位 `SYS_INPUT_POLL` 同 ABI）；当前滚动功能可用但滚轮手势无效。下一步：设计向后兼容的滚轮扩展（新增 syscall 或 ABI 版本/扩展事件，保持既有 20 字节结构与 32 位调用兼容），把 `REL_WHEEL`/鼠标滚轮增量接到 `desk_shell` 侧栏与启动器滚动，补 QMP `input-send-event` wheel 注入回归并确认旧应用不受影响；完成前 `OPEN-DESK-SKIN-01` 与 `OPEN-DESK-PARITY-01` 中滚轮子项保持开放。

## 2026-12-27 开放（S3c-2c 后续边界）

### OPEN-DESK-OOBE-SCALE-01（P2，按 200% 上限重写）：首启 OOBE 在 200% UI 缩放下账户类型说明溢出卡片

- 现象：预置 `/data/k2_uiscale=200` 且无 `/system.conf`（进入首启 OOBE）时，step1 语言页两卡完整可读、step2 时区 6 卡完整可读；**step3 账户类型页说明文字超出卡片右缘**（“No admin password required…”被右侧裁切，Developer 卡片“Requires an admin password.”溢出到卡外），底部 “Press 1/2 or click” 压住卡片下沿。此前 250% 上限时更严重（语言卡即重叠、English 卡出屏，见 `legacy-250/26-oobe-250-open-bug.png`）；上限已收口 200%，旧 `/data/k2_uiscale=250` 冷启被钳为 200%。
- 根因判断：`oobe_ui` 仍使用固定像素坐标/双列卡片，未接入 S3c-2c 的逻辑表面紧凑断点或换行；全局 UI 缩放放大字形后超出固定卡片/视口。全新盘默认 `/data/k2_uiscale` 不存在（100%），常规首启不受影响；触发条件为“重置系统配置但保留 k2_uiscale=200”。
- 影响范围：首启 OOBE 第 3 步账户类型说明在 200% 高缩放下可读性受损（文字溢出但选项仍可点击）；删除 `/data/k2_uiscale` 回到 100% 即恢复；不影响已进入桌面的用户。
- 复现证据：`docs/status/evidence-hpdesk-shell-s3c2c-2026-12-27/14-oobe-200-step1.png`、`15-oobe-200-step2.png`、`16-oobe-200-step3-overflow.png`、`22-serial-oobe200-step1.txt`、`23-serial-oobe200-step2.txt`（`testoobe200.img`：`s3c.img` + `/data/k2_uiscale=200`，无 system/account 配置；QEMU 1024×768，HMP `sendkey 2`→`sendkey 1` 推进并在 step3 截屏）。
- 下一步：OOBE 卡片说明在紧凑尺寸下换行/缩短文案或缩小卡片内字号，并验证 200% 四步完成进入桌面；或 OOBE 激活时临时钳制显示缩放 ≤150%。

### OPEN-DESK-SMALLRES-01（P2，2026-12-27 S3c-2c 已关闭）：800×600 及以下固定尺寸 Settings 页面底部轻微挤压/裁剪

- **关闭结论（2026-12-27）**：S3c-2c 引入全局 UI 缩放逻辑表面 + Settings `settings_compact()=w<640||h<480`（4×2 页签+右侧滚动）后，800×600@100（窗口 776×474）、640×480@100（616×354）、800×600@150、1024×768@125/150/200 的 Settings 均完整可读/可滚动（UI 缩放上限按用户决定收口 200%，250 档位已移除并钳制为 200）；侧栏/启动器/About/Tasks/Editor 也增加紧凑重排。证据：`docs/status/evidence-hpdesk-shell-s3c2c-2026-12-27/{05-display-100-four-options.png,12-display-scrolled-200.png,23-800x600-100-settings.png,24-640x480-settings.png}`。

- 现象：S3c-2b 运行时切到 800×600 后，Settings 窗口被夹到新屏内（800×600 桌面、最大化内容 788×470），Display 页三行 footer 与最底状态行贴近，Appearance 页最底部说明被窗口下沿裁剪；控件本体仍可点击，未冻结/未崩溃。
- 根因判断：S3c 系列设置页（800×540 壳）控件/行距/文案按 1024×768 固定像素布局，S3c-2b 只做了窗口缩放 clamp 与原生 reflow，尚未引入 UI 缩放/小屏紧凑断点或纵向滚动；属既定 S3c-2c 范围。
- 影响范围：640×480/800×600 下 Settings 部分页（尤其 Display/Appearance）底部文案显示不全；1024×768 及以上正常。
- 复现证据：`docs/status/evidence-hpdesk-shell-s3c2b-2026-12-27/04-settings-at-800x600.png`、`06-maximized-reflow-800x600.png`、`serial-run4-maximize-reflow.txt`。
- 下一步：S3c-2c UI 缩放 100–200% 统一处理文字/控件尺寸与布局断点；在此之前为 Settings 小屏增加紧凑行距或滚动区域，并补 640×480/800×600 截图回归。

## 2026-12-26 开放（HUG3 工具链 D1）

- `OPEN-DEV-HUG3-01` **HUG3 工具链 D1 与 D2a 启动链路已验证通过；剩余 D2b X11 会话、D3、HUG3 写入压缩/Ed25519 验签与回归重跑（P1，2026-12-26 更新）**：现象/现状：`hug` v0.3.0 与 `hbuild` v0.2.0 已在宿主与 HepuOS QEMU 内通过 D1 验证（`p14_gate.sh`/`d1_hug3_gate.sh`、HUG3 pack/verify/info/install/unpack/run、HUG0–HUG2 旧路径回归、assets、`/cfg` 保留、release entry JSON），期间修复 Linux 兼容层 `fsync/fdatasync` 与 64 位 `sys_openat` 相对路径。D2a 已完成：manifest `requires` 解析/校验/`hug info`/`info --json` 与注册表第 9 列；`hepu-runapp` 启动 helper（`--check`、缺运行库 token 列表与 `/tmp/hepu-runapp.err`、`HOME=/cfg/<app_id>`、Linux `LD_LIBRARY_PATH`/`XDG_CONFIG_HOME`、`session-x11` 显式边界）；`desk_shell` 外部应用入口（D2a 原为右侧面板；2026-12-26 外观迁移后并入左侧栏 Apps 图标网格，最多 8 项、约每秒刷新注册表、点击启动、缺库红色错误横幅）；`tools/make_single_img64.sh` 注入 `/bin/hepu-runapp.elf` 并创建 `/tmp`；64 位内核 `hepu_exec` 私有栈整块 64 KiB 复制与已有槽识别，消除旧夹具 `UPROC-EXEC no owned stack range`。全新 256MB 默认镜像 SMP2 QEMU 已验证 native64 应用、缺 requires 提示、linux64 应用（HOME/`LD_LIBRARY_PATH`/cwd 正确）三条链路，全程无 PANIC/EXCEPTION/STACK SMASH。仍未完成：D2b 通用 `session-x11` 桌面交接/`/usr/bin/hepu-x11-session.sh`、CS 资源迁 `/data/apps/cs16`、manifest `args`/`env`/`min_memory_mb` 检查与启动器路径统一（另登记 `OPEN-D2-X11-01`）；HUG3 写入器仅写未压缩块；Ed25519 仅结构校验无信任库验签；`hug info --json` 仅 HUG3；D3 安卓 `hbuild --target android-arm64` 仍为 HUG2 且不支持 assets/HUG3/schema 2；`p32_gate.sh`/`gate64.py` 全量回归未在本轮重跑。根因判断：D1/D2a 主路径已完成并有证据，剩余为分阶段功能边界与回归覆盖缺口，非已确认阻塞缺陷。影响范围：HUG3 打包/校验/安装与 native64/linux64 非 X11 应用从默认桌面启动已可用；D2 全量（X11 会话）与 D3 安卓端尚不可宣称完成。复现证据：`docs/status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md`、`docs/status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md`、`docs/status/evidence-dev-d1-2026-12-26/`、`docs/status/evidence-dev-d2-2026-12-26/`。下一步：先推进 `OPEN-D2-X11-01`（D2b）→ D3，并补 HUG3 写入压缩、Ed25519 验签、HUG2 `info --json` 与 `p32_gate.sh`/`gate64.py` 回归。

- `OPEN-DESK-FIXTURE-01` **D1 旧夹具 rootfs 探针后默认桌面 STACK SMASH 仍复现；`UPROC-EXEC no owned stack range` 已修复（P2，2026-12-26 更新）**：现象：旧 3GB D1 夹具 `/tmp/hepu_d1_test.img` 在 `p14_gate.sh`/`d1_hug3_gate.sh` 完成后 late-boot 启动 `/bin/udesk64.elf`，旧日志先出现 `[UPROC-EXEC] no owned stack range for rsp=0x...`，再出现 `!!! STACK SMASHING DETECTED !!!`（调用点曾记录 `sys_write.part.0` RIP 0x114269、`spinlock_unlock` RIP 0x1912D2，rsp 约 0x23F150/0x23F250；有时能进入 `[UDESK] main loop alive, input active` 后仍触发）。本轮 `kernel/arch/x86_64/user_process.c` 改为 64 KiB 整块栈复制、64 KiB 窗口并识别已有 `uproc_exec_stack` 槽后，旧夹具日志中的 `[UPROC-EXEC] no owned stack range` 已消除，但 STACK SMASH 仍复现。全新 256MB 默认镜像（`tools/make_single_img64.sh` + 最终内核 `28c0a25724bb4867227ab2d077f6e40fbcd9e6a22accb758640da79cf4b45e78`）SMP2 QEMU 测试（桌面+3 外部应用）全程 `panic=False exception=False smash=False`，未复现。根因判断：部分定位——嵌套 exec 的私有栈复制范围问题已修复并消除告警；旧夹具 late-boot 的栈 canary 破坏仍未最终定位，疑与旧夹具 rootfs/探针后内核态嵌套 exec 返回现场或 SMP2 残留状态有关，官方全新默认镜像未复现。影响范围：仅旧 D1 夹具探针后的桌面常驻性；D1 探针本身在桌面启动前已完成并 PASS；官方默认镜像本轮桌面/应用链路无 smash，但完整 `gate64.py`/旧夹具 `d1_hug3_gate.sh` 未在本轮重跑。复现证据：`docs/status/evidence-dev-d1-2026-12-26/p14_gate_serial.txt`、`d1_hug3_gate_serial.txt` 末尾；baseline/fsync-only 临时对照 `/tmp/p14_base.serial.txt`、`/tmp/p14_fsync_only.serial.txt`；新镜像结果见 `docs/status/evidence-dev-d2-2026-12-26/d2_ui_summary.txt` 与 `d2_ui_serial.txt`。下一步：在全新默认镜像上重跑 `d1_hug3_gate.sh`/`p14_gate.sh`（避免只依赖旧 3GB 夹具）；若仍复现，在 `sys_write`/`spinlock_unlock`/嵌套 `hepu_exec` 返回上下文处加 canary 检查定位破坏源；若仅在旧夹具复现则记录并退役旧夹具后再关闭条目。

- `OPEN-D2-X11-01` **D2b `session-x11` 桌面交接、CS 迁移与 manifest 运行时字段未实现（P1，2026-12-26 新登记）**：现象/现状：`hepu-runapp` 已识别 `session-x11`/`session=x11` 并尝试 `/bin/dash /usr/bin/hepu-x11-session.sh <app_id> <app_dir> <entry>`，但脚本不存在时只打印 `session-x11 not available yet` 并退出 126；`desk_shell` 尚未实现停渲染/释放 FB 所有权/交出输入→Xorg+应用→退出恢复桌面的握手，也无“同一时刻仅一个 X 会话”的锁；`rootfs/usr/bin/xash-session.sh` 仍只处理 `/data/apps/cs16/xash` 或 `/root/xash`，CS 资源仍在 `/root/xash`+`/root/hlds2`，未迁 `/data/apps/cs16`；manifest `args`/`env` 未解析，`min_memory_mb` 只写入注册表未在启动前检查，`min_os_version` 未校验；规格中的 `/usr/bin/hepu-runapp.sh` 与当前 `/bin/hepu-runapp.elf` 名称/位置需统一。根因判断：D2a 只收口非 X11 启动链，X11 交接与桌面子系统状态机耦合，需要新增通用会话脚本与桌面交接协议，属分阶段功能边界而非已定位代码缺陷。影响范围：native64/linux64 非 X11 应用可从默认桌面一键启动并获得缺库提示；所有依赖 `session-x11` 的 X11 软件与 CS 1.6 尚不能从默认桌面启动，D2 全量不能宣称完成。复现证据：`docs/status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md` 第 3 节；`tools/runapp/hepu_runapp.c` X11 分支；`rootfs/usr/bin/xash-session.sh`；`docs/status/evidence-dev-d2-2026-12-26/d2_ui_serial.txt`。下一步：实现 `desk_shell` FB/输入交接与通用 `/usr/bin/hepu-x11-session.sh`、单会话锁和异常恢复；用 Dillo（X11）或本地合法 CS 1.6 资源在全新默认镜像验收“安装→桌面点击→X11 窗口→退出恢复桌面”；迁移 CS 资源 `/data/apps/cs16`，补 `args`/`env`/`min_memory_mb` 检查并统一启动器路径契约。

## 2026-12-25 已关闭

- `OPEN-IDE-FLUSH-BUSY-01` **32 位 IDE PIO 写完未等 BSY 清零就发 FLUSH，偶发 `wait_ready FAIL`（已关闭，2026-12-25，P1）**：现象：修完 KUnit ext2 同步后，完整门禁第二轮在个别干净测试盘首次启动时 `p3-security` 两项失败并大量打印 `[IDE] write: wait_ready FAIL`，同盘后续启动通过；冷盘循环/负载下复现不稳定。根因判断：`kernel/drivers/ide.c:ide_write_sectors()` 在 `ide_write_pio()` 写最后一批扇区后立即发 `IDE_CMD_FLUSH`，未先等设备 BSY 清零；ATA 要求下命令前 BSY=0，QEMU 宿主写回较慢时设备仍 BUSY，FLUSH 被拒绝/中止并置 ERR，下一笔 WRITE 的 `ide_wait_ready()` 读到残留 ERR 后连续失败。修复：PIO 数据阶段完成后调用 `ide_wait_not_busy(io_base, 40000)` 再发 FLUSH，失败路径打印状态寄存器 `st=` 十六进制（wait_ready/post_pio/flush 三类）。验证：修复后确定性新盘连续 50 次 `hepu.kunit=1` 冷启动全部 `ALL PASS`（`kunit32_fresh_boot_stress50.txt`），完整 `tools/gate.sh` 阶段 5 连续 3 次 `ALL PASS` 且总判定 `GATE: PASS`（`full_gate_pass.txt`、`kunit32_gate_pass_run1..3.txt`）。历史条目见 `docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`。

- `OPEN-FS32-SYNC-01` **32 位 KUnit 结束后未回写 ext2 脏缓存，带盘门禁第二次启动写盘失败（已关闭，2026-12-25，P1）**：现象：`tools/gate.sh` 阶段 5 的三次 `hepu.kunit=1` 启动中第 1 次 `ALL PASS`，第 2/3 次 `p3-security` 两项均失败，串口出现 `[IDE] write: wait_ready FAIL` 与 `create own.txt`/`create keep` 断言失败。根因判断：KUnit 套件把 ext2 修改只留在 4 槽块缓存/页缓存，`hepu.kunit=1` 随后进入桌面，门禁按 120s 超时回收 QEMU，不走正常关机/umount；脏块部分淘汰、部分丢失导致下次启动看到写回顺序不一致的目录/位图/inode 表（host `e2fsck -fn` 报 inode 18 refcount 12≠9、目录计数与位图差异），写路径随后卡在 IDE `wait_ready`。修复：`kernel/arch/x86/kernel.c` 的 `kunit_autorun()` 在 `kunit_run_all()` 返回后调用 `vfs_sync()`（`ide_ext2_sync`: superblock+GDT + 全部脏缓存/页缓存回写），并串口打印 `[KTEST] ext2 sync OK/FAIL`；不是给门禁换软盘或跳过写用例。验证：同一 64MB 确定性盘连续两次 `hepu.kunit=1` 启动均 `[KTEST] ext2 sync OK`、`p3-security 2/2`、`[KTEST] RESULT: ALL PASS`（`kunit32_after_sync_boot1.txt`、`boot2.txt`）；完整 `tools/gate.sh` 回归结果见 C6 状态。证据：`docs/status/evidence-c6-system-2026-12-25/full_gate_kunit32_fail.txt`、`kunit32_second_boot_fail_before_sync.txt`、`kunit32_third_boot_fail_before_sync.txt`、`kunit32_after_sync_boot1.txt`、`kunit32_after_sync_boot2.txt`；完整 `tools/gate.sh` 最终 `GATE: PASS`（阶段 5 三次启动 3/3 ALL PASS），见 `full_gate_pass.txt` 与 C6 状态。历史条目见 `docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`。

- `OPEN-C2-11` **SMP2 shell 门禁 `m1_smp_spin` 超时与 uthread 远程路径栈损坏（已关闭，2026-12-25，P1）**：旧 C2 收口的单 BSP runner 与 shell 探针主线程同在 cpu0，远程自旋 worker 抢占主线程形成同核死锁；同时 `process64_stack_top_for_user_slot()` 扫描 `g_proc64_user_slot[]` 会命中槽位复用后残留的 runner 映射，把 runner 内核栈顶当成用户进程主线程栈，syscall 帧覆盖 runner 保存帧（`0x3E17F50`）导致返回地址变 `0x0`/`0x100286`、用户态 `#PF vector=0xE` 或内核栈 canary 损坏，`smp_timer_tick` 未在 `sti;hlt`/中断恢复路径清理旧进程 `running_on` 又使僵尸子进程 `waitpid` 无限返回 `-11`。修复：用户进程槽反向查询只认活动 `user_procs[uslot].proc64_slot`，`process64_create()` 清槽位映射；`smp_timer_tick()` 调 `process64_retire_switched_old()` 兜底；改为每在线 CPU 一个 runner（BSP runner 空闲让回 idle），offer 只投递到「非当前核、非 owner 主线程所在核」的空闲 runner，清理残留 `run_cpu` 时要求 runner 空闲；远程 runner 忙时同 owner 的 READY 非主线程最多延迟 30 个 tick 本地轮转，保证同 owner 多条线程也能走远程 dispatch，超时回退本地避免长自旋饿死兄弟线程。验证：最终内核 sha256 `c254e4f0845bbcf13a801e5790429f8c67b51fef1f5a6d96202916e3989862e2`（1,427,424 字节，上限 1,441,792）连续 3 次 `gate64.py --mode shell --smp 2` PASS，均含 `[CSTRESS] RESULT: PASS`、`[M1:futex] RESULT: PASS`、`[M1:smp] RESULT: PASS`（`c0`/`c1` 均非零）、`[M1:smpmulti] RESULT: PASS`，串口 0 PANIC/0 `STACK SMASHING`/0 `[TLB] WARN`；完整 `tools/gate.sh` 最终 `GATE: PASS`（`full_gate_pass.txt`），定向 3 次 PASS 见 `docs/status/evidence-c6-system-2026-12-25/c2_11_shell_smp2_pass_summary.txt`（含 `serial_c2_11_shell_smp2_run1.txt`、`gate64_shell_smp2_pass_run1..3.txt`）。详见 `docs/status/C6_SYSTEM_IFACES_2026-12-25.md`，历史条目见 `docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`。

- `OPEN-M2-05b-01` **第三方 `.so` 在场时原版 32 位动态 ELF 报 GLIBC 版本归属错误（已关闭）**：Debian 原版 `sopwith`（不重编、`NEEDED libSDL-1.2.so.0 + libc.so.6`）在 Debian glibc 2.36 与旧 Ubuntu glibc 2.35 rootfs 上均正常加载，无 `GLIBC_2.x not found`；在当前内核上完成 640x400 彩色标题页、按 `c` 进入对局、键盘操作移动并得分 100、退出 `code 0`。`readelf -V` 确认可执行文件 verneed 仅含 libc、libSDL 自带 `SDL_1.2` verdef 与 libc/libm verneed，未改 libc 版本表。排查中修复 `sys_ioctl` 将 `FBIOPUT_VSCREENINFO(0x4601)` 当 no-op 提前返回导致 SDL 按 8bpp 写 32bpp 帧缓冲的近黑画面回归；保留 `glibchello` 与 Xorg/XTEST 回归通过。详情与证据见 `docs/status/C5_VERNEED_FBDEV_2026-12-25.md`、`docs/status/evidence-c5-verneed-2026-12-25/`；历史条目见 `docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`。保留边界：pre-desktop serial shell 退出全屏 SDL 后帧缓冲不重绘（无桌面合成器，模式/owner 已恢复），非内核状态泄漏。

- `OPEN-IN-01` **输入设备没有真正互斥（已关闭，2026-12-25，C6）**：旧实现 `EVIOCGRAB` 直接返回 0 不建锁，桌面和游戏同时读 `event1` 会互相抢包。C6 改为按 `(user_slot << 16) | fd` 记录唯一属主：grab 后第二个 `open` 返回 `EBUSY`，非属主 `read` 返回 `EBUSY`，`arg=0`/close/进程 fd 表重置释放 grab；QEMU 探针 `second_open_rc=-1 errno=16`、`second_read_rc=-1 errno=16`、`ungrab_rc=0 reopen_rc=5`，`[C6] RESULT PASS fails=0`。详情与证据见 `docs/status/C6_SYSTEM_IFACES_2026-12-25.md`、`docs/status/evidence-c6-system-2026-12-25/`；历史条目见 `docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`。保留边界：未实现内核侧多客户端事件分发（`OPEN-C6-02`）；严格拒绝 grab 后的新 open 是 C6 验收口径。

## 2026-12-25 已关闭（K2.0 用户态桌面）

- `OPEN-DESK-K2-SCHED-01` **用户态桌面主循环被 fork 子进程抢占饿死（已关闭，2026-12-25，P0）**：现象：点击 Dock 启动计算器后桌面主循环停摆约 8.5 秒，直到应用等待 WELCOME 超时才恢复处理 CONNECT。根因：K2 桌面运行在 BSP(CPU0) idle 上下文且 `desk_udesk_exec_active()` 为真，AP 启动器 `fork` 应用时 `process64_enqueue_pid()` 负载均衡把子进程放到 CPU0，抢占不在 ready queue 的 idle 上下文，调度器不会在应用运行期间切回桌面。修复：`process64_enqueue_pid()` 在桌面会话期间跳过 CPU0 候选。验证：点击到 `launch request` 约 2s（QEMU TCG），CONNECT/SHM attach/WELCOME/首帧 commit 全通；证据 `docs/status/K2_USERSPACE_DESKTOP_2026-12-25.md`、`docs/status/evidence-k2-userspace-desktop-2026-12-25/`。
- `OPEN-DESK-K2-SLEEP-01` **单线程用户应用 `SYS_SLEEP` 退化为忙等（已关闭，2026-12-25，P1）**：现象：hello-gui 退出统计 `ticks≈79361`（约 0.15ms/次而非 10ms），连接偶发超时。根因：`uthread_has_runnable_sibling()` 把当前进程自己的主线程槽误判为可运行兄弟，`sys_sleep` 直接返回 0。修复：`kernel/arch/x86_64/uthread64.c` 统计 owner 名下 `used` 线程数，`owned <= 1` 返回 0。验证：单线程应用睡眠按 tick 工作，Dock 启动与双窗口交互稳定；证据同上。
- `OPEN-SHM64-LEAK-01` **用户态桌面关闭窗口泄漏 SHM 段表，重复 8 次耗尽（已关闭，2026-12-25，P1）**：现象：`shm64` 仅 8 段（S2e 已扩到 32 段，见 `OPEN-DESK-S2E-CAP-01`），桌面作为 owner 关闭窗口只移除窗口表、不解除桌面映射，`shm64_release_pid(app_pid)` 只摘应用 mapper，段永久残留。修复：`shm64_seg_t` 记录每 mapper 的 `vas[]`；新增 `shm64_detach()` 解除当前进程映射、摘 mapper、清 owner，无 mapper 时销毁段；新增 `SYS_SHM_RELEASE(260)` 系统调用并在 `desk_shell.c` 的 `remove_win()`/attach 失败路径调用。验证：连续开关 HELLO 窗口 10 次，段号 `1..0xA` 全部出现 `detach-destroy`/`release` 回收日志，无耗尽；证据 `docs/status/evidence-k2-userspace-desktop-2026-12-25/serial_k2_cycle10.log`。

## 2026-12-25 已关闭（K2 默认桌面收口）

- `OPEN-DESK-K2-01` **用户态桌面 shell 默认切换与 K2.1/K2.2 收口（已关闭，2026-12-25，P1）**：原阻塞：默认构建仍为 `DESK_DEFAULT=hpdesk`；`desk_udesk.c` 同步 `hepu_exec` 期间后台泵停摆；`desk_shell` 只有计算器/hello-gui 且缺最小化/最大化/任务栏。处理：默认 `DESK_DEFAULT ?= udesk`、`HEPU_DESK_DEFAULT="udesk"`，x86_64 不注册/不回退 `hpdesk`；`desktop64_run()` 启动 `desk_shell` 前同步拉起 `services_start_boot_late()`，`sys_sleep` 的 hlt 醒来泵 `desktop64_service_poll()`，`sys_input64_poll()` 泵 `usb64_poll()`，`sys_waitpid` 非 `WNOHANG` 不刷屏，resident 启动防重复，容量扩到 `MAX_USER_PROCS 16`/`MAX_FD_TABLES 17`/`SECCOMP_SLOTS 17`/`MM_VMA_PROC_SLOTS 16`；`desk_shell` Dock 7 项 `TERM/FILES/TASKS/SET/NOTES/CALC/EXIT`，新增 `terminal_gui`/`files_gui`/`tasks_gui`/`settings_gui`/`notes_gui`，支持拖拽/最小化/最大化/还原/任务栏恢复/关闭/主题；桌面失败或退出切 80×25 帧缓冲文本控制台并回内核 shell，不落 `hpdesk`。验证：默认构建镜像 `gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；16 步交互全 PASS、0 异常关键字；64 位内核 1,016,968/1,441,792 B（70.54%，余量 424,824 B）；kernel sha256 `c243fe17a7688ee168c6f7c0278fe01eeb64719043241ae40f0d322c4c3d4bb6`，镜像 sha256 `a60680c4ee0b11a84a579a1562771a4589ba7b1cd97f1d45a94772ea28e4de76`。证据：`docs/status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md`、`docs/status/evidence-k2-default-desktop-2026-12-25/`（`gate64_desktop_smp2.txt`、`gate64_shell_smp2.txt`、`summary.txt`、`serial.log`、`01..16-*.png`、`boot_layout.txt`、`sha256.txt`）。保留边界：文本回退仅 ASCII 32..126 无中文字形；`hs_oobe` 图形首启未接入 `desk_shell`（默认 `skip_oobe=1`）；默认桌面无锁屏/登录/控制中心/侧栏；`hpdesk.c` 仍链接但 x86_64 默认/回退均不选用，后续稳定回归后从源码树退役。
- `OPEN-EXEC-STACK-01` **`hepu_exec` 私有内核栈副本过小，内核 shell `service status gui` 触发 PANIC-06（已关闭，2026-12-25，P1）**：现象：`gate64.py --mode shell --smp 2` 在 `service status gui` 后立即 `[EXCEPTION] vector=0x6 rip=0x10B cs=0x8 rsp=0x8DAA28` → `PANIC-06 Invalid Opcode`，确定性复现。根因：`uproc_exec_stack` 每层仅 16KB；`hepu_exec` 在返回后让内核调用链继续运行在该私有副本上；`shell_cmd_service()` 的 `service_t list[SERVICE_MAX]` 约 15KB 栈帧叠加其他帧后溢出 16KB 副本，RSP 落到相邻 BSS 的 `history` 数组，返回地址被踩成 0x10B。修复：`kernel/arch/x86_64/user_process.c` 把 `UPROC_EXEC_STACK_SIZE` 提到 65536（16 CPU × 4 层共 4MB BSS），仍只拷贝原栈顶 16KB 活动窗口并放到副本顶部，使 `hepu_exec` 返回后的内核调用链拥有完整 64KB 栈空间。验证：同一镜像 `gate64 --mode shell --smp 2` PASS（`[KTEST64] RESULT: PASS ... total=49`），desktop gate 与 16 步交互 PASS，串口 0 PANIC/EXCEPTION/STACK SMASHING；证据同上。
- `OPEN-BOOT-MARGIN-01` **64 位内核镜像余量不足风险（已关闭，2026-12-25，P2）**：K2.0 时余量 12,960 B（1,428,832/1,441,792，99.10%），已逼近 Stage2 44×32KB 上限。K2 源码清理与配置调整后当前默认构建 `kernel=1,016,968/1,441,792 bytes (70.54%), margin=424,824`（`evidence-k2-default-desktop-2026-12-25/boot_layout.txt`），余量恢复到 29.46%；打包脚本 `check_boot_layout.py` 的“<5% 提示、超限拒绝”硬规则保持不变。后续大改内核仍需在提交前跑布局审计。

## 2026-12-25 开放（C6 后续）

- `OPEN-DIST-01` **默认 256MB 发布镜像不含用户态图形栈，README 宣称的 Xorg/Mesa/GLX 与游戏无法从下载镜像直接运行（P1，2026-12-25 核验报告时登记）**：现象：对 `dist/v0.69.3/hepu64_single.img` 的 ext2 分区（LBA13000，224MB）实查：`/usr` 下只有 `share`，`/usr/bin` 无 `Xorg`，`/lib` 无 Mesa/GLVND，`/bin` 无 `xash3d`/`dillo`；可用块 50,699×4KB=198MB，即便把 Xorg+llvmpipe+32 位 GL 运行时+Ren'Py（约 231MB）直接塞入也装不下。根因判断：默认镜像按“试用+安装介质”设计，只放内核/桌面/探针/`hepkg`/`xash-session.sh`；完整 Xorg/Mesa/llvmpipe/32 位运行库与 3GB 游戏资源留在
  外部测试盘，原计划 G0b 的 `tools/make_xash_img64.sh` 可复现游戏镜像脚本至今未写；`hepkg` I1 只支持安装单个 HUG2 ELF64 包，尚无 HUG3/运行时依赖包（I3+ 未做）。影响范围：下载默认 Release 的用户能看到桌面与 `hepkg`，但按 README 去跑 `Xorg`/`glxgears`/CS 1.6 会因缺二进制和库失败；`hepkg install` 也无法带入图形运行时依赖。核验证据：`dist/v0.69.3/manifest.json`（commit `96bb924b`，version 0.69.3）、ext2 实查（`dumpe2fs -h` + `debugfs ls`），步骤记录见 `docs/status/REPORT_OVERVIEW_VERIFY_2026-12-25.md`。下一步：优先完成 G0b 独立可复现“桌面/游戏镜像”脚本（默认 256MB 最小镜像不膨胀，镜像内含 Xorg/Mesa/llvmpipe/32 位 glibc+SDL/Dillo/hepkg，版权游戏资源只从本地缓存注入并校验），同步 README/下载页区分“最小试用镜像”与“完整桌面/游戏镜像”；并在 `hepkg` 路线补运行时依赖包（HUG3/I3）。未完成前不把“默认镜像可直接跑 Xorg/CS 1.6”写成已完成。
- `OPEN-IOCTL-01` **`sys_ioctl` 未知命令统一返回 ENOSYS，且未实现 FIOCLEX/FIONCLEX（P2，2026-12-25 核验报告时登记）**：现象：`kernel/arch/x86_64/syscall64_full.c:2566` 的 `sys_ioctl()` 末尾直接 `return HEPU_ENOSYS`；全仓无 `FIOCLEX(0x5451)`/`FIONCLEX(0x5450)` 处理；`FIONBIO(0x5421)` 已在 :2527 实现，`F_GETFD/F_SETFD`/`FD_CLOEXEC` 已在 :3273 起支持。外部运行 Ren'Py 的探针记录 `[S36 a=3 b=21585] ret=-38`（b=0x5451=FIOCLEX），与该源码缺口一致。根因判断：`sys_ioctl` 只按已知 req 分支，未处理 fd 级 CLOEXEC 标志位，也未按 Linux 惯例对未知 ioctl 返回 `-ENOTTY(-25)`；历史支持面只到 fbdev/input/dsp/终端几个 ioctl。影响范围：调用 `ioctl(fd, FIOCLEX/FIONCLEX)` 或依赖“未知 ioctl=ENOTTY”探测的第三方 Linux 运行时/库可能直接放弃初始化或走错分支；Xorg/SDL/当前 G3 主路径未触发。下一步：在 `sys_ioctl` 增加 FIOCLEX/FIONCLEX（复用 `fd_flags` 的 FD_CLOEXEC 读写，与 `fcntl(F_SETFD, FD_CLOEXEC)` 保持同一语义；当前 `execve` 是新建进程的 spawn 语义、不继承父 fd 表，故不额外承诺跨 exec 继承关闭）；未知 ioctl 默认改为 `-ENOTTY`，仅对明确不支持的语义保留 ENOSYS；补 64 位/32 位探针并回归 Xorg、SDL、游戏与 Ren'Py（若环境可用）。注：未知 ioctl 改 ENOTTY 会影响依赖旧 ENOSYS 的脚本，需同步检查已有探针期望。
- `OPEN-C6-01` **`/proc/self/maps` 只枚举 VMA 表，未包含主可执行文件与 `ld.so` 的 ELF 段（P2）**：现象：C6 探针在 QEMU 中读取 `/proc/self/maps` 得到 9 行，含 `libc.so.6` 的 6 个文件映射段（含路径与文件偏移）、匿名/堆/栈及测试 `mmap` 覆盖范围，但没有 `/bin/c6probe` 主程序和 `/lib64/ld-linux-x86-64.so.2` 的段。根因判断：C6 按“基于 VMA”口径实现，仅输出 `mm64_vma_snapshot_current()` 能看到的 VMA 项；ELF loader 直接映射主可执行文件和解释器时未登记 VMA（DSO 文件映射已登记）。影响范围：解析自身 maps 以定位主程序/ld.so 段或做自省的工具会看到不完整视图；glibc/ps 当前主路径未阻塞。复现证据：`docs/status/evidence-c6-system-2026-12-25/serial_c6probe.txt`（`maps_lines=9`、`maps_after_begin` 段列表）。下一步：在 ELF loader 登记主程序/interpreter 的 VMA（或其页表扫描回填），补探针断言主程序与 `ld.so` 行存在，再回归 `ld.so`/Xorg/游戏。
- `OPEN-UP-UTHREAD-01` **`gate64.sh` 的 UP `shell-smp1` 在 `m1_smp_spin_multi` 偶发用户态 `#PF`（P1，2026-12-25 P4-A 回归时发现，先于 P4-A 存在）**：现象：`gate64` shell UP 探针 `m1_smp_spin_multi.elf`（父进程 fork 两个子进程，每子进程两个 pthread worker）在 `child1 worker1 enter` 后偶发 `[EXCEPTION] vector=0xE error=0x4 rip=0x6405A2AB cs=0x23 cr2=0xC8236E4B cr3=0x3955000`（PML4e 存在、PDPTe=0x2EE2023、PDe=0），子进程被终止、探针 `rc=100`，整个 `gate64.sh` 判 `GATE64: FAIL`；同轮后续 `shell-smp2`、`desktop-smp2` 仍 PASS。根因判断：不是 P4-A 回归——把 `gfx64.c` 回退到 HEAD（`c254e4f0...`）注入同一镜像/用户程序，UP 5 次仍 1 次以完全相同 rip/cr2 失败；新内核 7 次 UP 为 3 PASS/4 FAIL。失败点在用户态动态链接进程内（`r9=0xCCCCCCCCCCCCCCCD` 为除 10 魔数，疑在 libc `printf` 整数格式化/惰性绑定或 uthread 栈/TLS 复用），UP 下缺少 AP runner 分流时更容易暴露；尚未定位到具体函数/指令归属（rootfs libc 与宿主 libc 偏移未对齐，未确认精确符号）。影响范围：仅 64 位 UP shell 门禁的 `m1_smp_spin_multi` 探针偶发失败，导致 `gate64.sh`/门禁结果不稳定；SMP2 shell 与 desktop 路径未见该失败，未发现普通桌面/游戏场景触发。复现证据：`docs/status/evidence-p4a-backbuffer-2026-12-25/up_flake_trials.txt`、`up_flake_new_serial.txt`、`up_flake_old_serial.txt`、`gate64_run1.txt`、`gate64_run2.txt`、`gate64_run3_pass.txt`。下一步：取镜像内真实 libc 对 `0x6405A2AB` 反汇编定位符号（确认是否 `__vfprintf_internal`/`memcpy`）；对比失败与通过时 child1 的 uthread 内核栈/TLS/用户栈映射；若为 `fork+printf`/libc 锁/惰性绑定竞态，用 `LD_BIND_NOW=1` 或固定单线程复现隔离后再修，并在 UP 连续 10 次稳定后关闭。
- `OPEN-P4A-01` **`gfx64_fb_mode_set()` 在后台缓冲扩容失败时不回滚已切换的硬件模式（P2，P4-A 收口时登记）**：现象：`gfx64_fb_mode_set()` 先切 bochs dispi 并调用 `gfx64_set_mode()` 改 `gfx_width/gfx_height`，随后调用 `gfx64_back_buffer_reserve(ow, oh)` 但忽略返回值；若新尺寸需要更大后台缓冲且 `pmm64_alloc_pages()` 连续页不足，模式已变大而后台缓冲仍是旧的小缓冲，后续按新尺寸绘制可能越界。根因判断：P4-A 之前 reserve 只在超过 8.3 MB 的最小缓冲时失败（4K 33 MB 等），调用方一直未处理失败路径；P4-A 改为按模式精确分配后，任意尺寸切换若连续页不足都会返回 -1，风险面扩大。影响范围：仅在内存紧张/碎片严重时切到更大显示模式（如 4K）可能触发；常规 1024x768↔640x480 分配成功（3 MB/1.17 MB）。复现证据：源码审计 `kernel/arch/x86_64/gfx64.c` 的 `gfx64_fb_mode_set()`/`gfx64_fb_mode_restore()` 未检查 `gfx64_back_buffer_reserve()` 返回值；当前 QEMU 2 GB 下未构造出分配失败。下一步：reserve 失败时尝试回滚到旧 dispi 模式并恢复 `gfx64_set_mode()`，或预留最小安全缓冲/返回错误给 `FBIOPUT_VSCREENINFO` 调用方；补 ENOMEM 注入探针后回归 RandR 切换。
- `OPEN-C6-02` **`EVIOCGRAB` 已实现强互斥，但尚无内核侧多客户端输入事件分发（P2）**：现象：C6 实现了“设备唯一读者”：grab 后第二 `open` 失败 `EBUSY`，grab 前已打开的第二 fd `read` 返回 `EBUSY`；非属主不会收到事件副本。根因判断：C6 验收口径是独占与阻塞抢包修复，未实现 Linux evdev 式的多客户端订阅/广播语义。影响范围：需要两个以上进程同时观察同一输入设备且不经过 X/桌面事件分发时，后打开者会被拒绝；Xorg 已 grab 时游戏直接 raw open 返回 `EBUSY` 属预期边界。复现证据：`docs/status/evidence-c6-system-2026-12-25/serial_c6probe.txt`（`grab_rc=0`、`second_open_rc=-1 errno=16`、`second_read_rc=-1 errno=16`）。下一步：若出现多观察者需求，增加内核事件订阅/分发队列并保持 `EVIOCGRAB` 独占语义，补多客户端探针并回归 Xorg/游戏输入。

## 2026-12-23 已关闭

- `OPEN-C2-02` **uthread 跨核状态锁按职责拆细，非 sleep 阻塞 syscall 远程取消安全点审计完成（已闭环）**：现象/背景：此前 `g_ut_lock` 同时保护线程槽表、远程 runner 状态机、futex/sleep 状态与统计计数，且除 `sys_sleep` 外的阻塞 syscall 远程取消未逐项确认。处理：`uthread64.c` 将远程状态机/offer/active/owner/cancel/return_kind/runner 初始化与远程计数迁入独立 `g_remote_lock`，锁序固定 `g_ut_lock -> g_remote_lock`；`ut_remote_yield_slot`/`ut_remote_resume_runner`/`ut_remote_run_slot` dispatch 计数与 `uthread_remote_init` 只持远程锁；统计计数器改为 `__atomic_*` 无锁读写；`ut_remote_claim/abort/finish/cancel/exit/clear_owner/timer offer` 按锁序短暂持双锁；`uthread_remote_active_*`/`cancel_pending` 保持无锁快读，AP 私有现场数组仅本核访问。非 sleep 阻塞 syscall 取消安全点已接入 stdin/tty/pipe/input/accept/socket/waitpid/epoll/poll/pselect/sched_yield，`m1_smp_spin_block_cancel` 在 SMP2 实证 `[UTREMOTE] dispatch` → `owner-exit` → `[UTREMOTE] cancel-kernel`。证据：`docs/status/C2_BLOCK_CANCEL_2026-12-23.md`、`docs/status/C2_LOCK_SPLIT_2026-12-23.md`、`docs/status/evidence-c2-block-cancel-2026-12-23/`、`docs/status/evidence-c2-lock-split-2026-12-23/`；最终内核 sha256 `3527416eecf893ef64c88bbb1a6b19363e8af0c656d4b05581c0b2bf2b26abfc`，shell SMP1 PASS、shell SMP2 连续两轮 PASS、desktop SMP2 PASS，均 0 PANIC/0 `[TLB] WARN`/0 `cancel timeout`。保留边界：`g_ut_lock` 仍是 64 槽线程表的全局锁（未做 per-owner 分片，保证跨 owner offer/claim 槽位原子性，待 profiling 证明瓶颈再评估）；SMP1 本地阻塞让出独立登记 `OPEN-UT-BLOCK-01`；C2 剩余为 `LP_NUM_THREADS=2` A/B 与 G3 验收，以及 `OPEN-C2-04/OPEN-EXEC-02/OPEN-SMP4-01` 观察项。

- `OPEN-PIPE-PATH-01` **64 位 `sys_pipe()` 复用 fd 槽位残留旧 `path` 导致 pipe read 被 `/proc` 等分流劫持（已修复）**：现象：`m1_smp_spin_block_cancel` 在 `pipe()` 前读取 `/proc/cpuinfo` 后，worker 对无数据 pipe 的阻塞 `read` 立即返回 1 字节 `112('p')`，线程在 owner 退出前自行结束，未进入远程取消路径。根因判断：`sys_files[fd]` 的 `path` 在 close 后未清零，`sys_pipe()` 分配读写端时只重置 `is_pipe/mode/desc/offset/...` 未清 `path`；`sys_read()` 在管道分支之前先按 `fi.path` 分流 `/proc`、`/dev/tty`、`/dev/input` 等特殊文件，残留 `/proc/cpuinfo` 命中 proc 分支并把伪文件内容当作 pipe 数据返回。影响范围：64 位进程关闭 `/proc/...` 或 `/dev/...` fd 后立即 `pipe()`（或复用同一 fd 槽位的特殊 fd）时，pipe read 可能被旧路径劫持；小概率导致数据错乱/阻塞语义失效。复现证据：`docs/status/evidence-c2-block-cancel-2026-12-23/pipe-stale-path-bug-serial-snippet.txt`（`worker read ret=1 errno=0 fd=3 byte=112`）。修复：`sys_pipe()` 给读写端 `path[0]=0` 并注释该不变量；修复后同探针在 SMP2 稳定进入 `[UTREMOTE] dispatch` → `owner-exit` → `[UTREMOTE] cancel-kernel`（见 `docs/status/C2_BLOCK_CANCEL_2026-12-23.md`）。

- `OPEN-C2-04` **SMP2 `m1_futex_stress` 多线程远程路径偶发栈损坏 `PANIC-0D` 与 futex 丢失唤醒（已修复）**：现象：2026-12-23 内核（sha256 `b4884ab2655d3d303db8b59fe3f8144b83ce05ff1763611b7b0e4537678f3e38`）首次 SMP2 shell 门禁在 `m1_futex_stress` 阶段出现 `[EXCEPTION] vector=0xD rip=0xDEADBEEFCAFEBABE` → `PANIC-0D`；后续高密度条件变量压力还暴露主线程与两个 worker 全部 BLOCKED、无 READY 的卡死。根因：① 远程线程 yield/exit/cancel 在切回 runner 栈前过早清 `g_remote_active/owner/cur` 与槽位占用，BSP tick 把同一线程再选到本地，两核共用同一 uthread 内核栈踩坏 canary/返回地址；② `sys_futex` 锁外预检值与 `uthread_futex_wait_current64/32` 锁内入队 BLOCKED 之间存在 unlock+wake 丢失唤醒窗口；③ 高密度 cond 探针本身用 `pthread_cond_signal` 唤醒主线程而同一条件变量还有等 `cv_go` 的 worker，POSIX 允许唤醒任意等待者，host Linux glibc 2.35 2 CPU 用原始 signal 探针 3/3 卡死、改 `broadcast` 后 2/2 PASS。修复：① 新增 `g_remote_return_kind`/`ut_remote_finish_return()`，远程占位保留到 `uthread_remote_enter64` 回到 runner 栈（IF=0）后回收；② `uthread_futex_wait_current64/32` 接收 `expected`，持 `g_ut_lock` 用 SMAP 保护直接重查用户 futex 字，值变返回 `3`→`-EAGAIN`、地址失效 `-14`，`syscall64_full.c`/`int80_32.c` 同步处理；③ 官方 `user/apps/linux_m1/futex_stress.c` 的 `cond_worker` 两处 signal 改 broadcast。证据：`docs/status/C2_FUTEX_OPEN_C2_04_2026-12-23.md`、`docs/status/evidence-c2-futex-open-c2-04-2026-12-23/`（最终内核 sha256 `9df5f37f6266d5b6d4349e6b6cde1f2e288c378ec00a39facc7b5b832976a5aa`；shell SMP1/SMP2、desktop SMP2 PASS；官方 futex_stress SMP2 独立 30/30 PASS；修正版 cond_mix4 20000 次条件循环 PASS；宿主 glibc 对照；死锁现场状态）。残余边界：诊断用 ring/静默日志代码已移除；当时剩余的 `OPEN-C2-02` 锁粒度与非 sleep 阻塞 syscall 取消审计已于 2026-12-23 收口（见上方 `OPEN-C2-02` 条目），另 `OPEN-EXEC-02`/`OPEN-SMP4-01` 独立观察。

- `OPEN-C2-03` **fork 子进程固定父核与跨核 fork 返回/wait4 未验证（已修复）**：现象与根因：`process64_enqueue_pid()` 原对所有 `parent_pid>0` 子进程设 `cpu_id=smp_get_current_cpu()`，仅保留 udesk 特例，导致 fork 子进程不能利用空闲 AP，跨核 fork 返回/等待路径未验证；另在放开跨核时暴露三个根因：`process64_set_syscall_stack()` 未同步本核 `TSS.RSP0` 造成 AP 用户中断栈互踩（`PANIC-0D/06`），`sys_sleep`/pipe 非阻塞让出/SMP1 waitpid 三处先 `sti` 再 `process64_schedule()` 被 AP 定时器嵌套调度踩调度帧，`process64_fork_exit_to_scheduler()` 切换前过早清 `running_on` 导致父核 waitpid 提前回收 PCB 与 AP 旧退出路径复用竞态。修复：`process64_enqueue_pid()` 改为选择首个在线、非远程 uthread/direct-wait 占用的其他 CPU（保留 udesk 特例），`process64_migrate_same_core_child()` 不再抢回跨核 READY 子进程；每进程/远程 uthread 切换同步 `TSS.RSP0`；三处让出路径保持 IF=0 完成 `process64_schedule()` 后再 `sti; hlt; cli`；新增 `g_switch_old_idx[16]`/`process64_retire_switched_old()` 由新上下文恢复后的第一段 C 代码延迟清旧进程 `running_on`；`ut_remote_run_slot()` 设远程线程自身 `kstack_top`。证据：`docs/status/C2_FORK_CROSS_CORE_2026-12-23.md`、`docs/status/evidence-c2-fork-cross-core-2026-12-23/summary-c2-fork-cross-core.json`、`forktramp-smp2.txt`（SMP2 10 次 `[FORKTRAMP] cpu=0x1`）、最终内核 `sha256 b9d4dc9dc363d050e8da0cdac4ccc8951b0e6b08cdd7d3e9f3856f2bf27d227d` 的 shell SMP1/SMP2 与 desktop SMP2 门禁全 PASS、0 PANIC/0 `[TLB] WARN`；`forktest`/`fork_sig_test`/`dup_test`/`clone_stress`/`wait4_test`/`smp_spin`/`smp_spin_wait`/外部 `hello` 全过。残余边界：父进程在 AP 时 fork 到 BSP 无独立定向探针，当前放置是首个可用其他在线核而非负载均衡，AP 被远程 uthread/direct-wait 占用时仍回退父核；归入 `OPEN-C2-02` 通用调度/迁移边界，不影响本条关闭。
- `OPEN-WX-COW-01` **64 位写只读用户页时无条件走 COW 绕过 W^X（已修复）**：现象：H3 的 `.text` 写探针（`sec_h3_textwrite.elf`）触发 `[EXCEPTION] vector=0xE error=0x7` 后串口打印 `[COW] page copied, resuming`，随后写成功并输出 `[H0] probe=write_text rc=0 verdict=VULN`。根因判断：`kernel/arch/x86_64/lib64.c` 的 64 位用户态 `#PF` 写分支只判断 `present+write` 就调用 `cow_handle_fault()`，而 `pmm64.c` 的 `cow_handle_fault()` 不检查 `PAGE_COW(bit9)`，把任意只读页（含 `.text`/只读数据页）当成 COW 页复制并置为可写，绕过页表 NX/W^X。影响范围：64 位用户态所有 `present` 只读映射页（代码页、只读数据页、只读 mmap 页）可被写时复制绕过只读保护。复现证据：`docs/status/evidence-h3-2026-12-23/serial-h3-before-cow-fix.txt`、`summary-h3-before-cow-fix.json`、`h3_gate_before_cow_fix.log`。修复：`lib64.c` 改调 `vmm64_cow_break()`（内部只处理 `PAGE_COW` 页并保留 NX），`pmm64.c` 的 `cow_handle_fault()` 增加 `if (!(old_pte & (1ULL << 9))) return -1;` 防护；修复后同探针被 `error=0x7` 正确终止，`H0-GATE: PASS (h3)`。32 位遗留内核 `kernel/mm/paging.c` 本来检查 `PAGE_COW_FLAG`，不受此条影响。
- `OPEN-BOOT-PT-01` **内核 BSS 增长后 `vmm64_init` 复位（已修复）**：现象为启动停在 `[OK] PIT timer initialized`，随后 Stage2 反复重启。根因判断：`pmm64_init` 把 Stage2 页表保留区写成旧地址 `0x200000..0x206FFF`，但 Stage2 实际 `PT_BASE=0x2E00000`（`PT_BASE..PT_BASE+0x7FFF` 8 页）；旧内核 `_end=0x2DF7F40` 时距页表仅余 8 页，H1 新增代码使 `.bss` 起点后移一页到 `0x253000`、`_end=0x2DF8F40`，剩余 7 页被 `vmm64_init` 分配完并清零正在使用的 Stage2 PML4，返回取指 `#PF`（CR2=RIP=0x102199，CR3=0x2E00000）并 triple fault。影响范围：64 位启动路径（新增任一使镜像跨 4KB 的代码即可触发）。复现证据：`docs/status/evidence-h1-2026-12-23/pre_fix_reset_gate.log`（修复前 PIT 后复位串口）与 `qemu_boot_pt_debug.log`（QEMU `-d int,cpu_reset,guest_errors` 显示返回取指 `#PF`、CR2=RIP=0x102199、CR3=0x2E00000）。修复：`pmm64.c` 按真实 `0x2E00000..0x2E07FFF` 保留 Stage2 页表，`tools/boot_layout.env` + `tools/check_boot_layout.py` 增加单一真源与源码一致性护栏；H1 门禁 `PASS`。

## 2026-12-23 开放（C1 后续边界）
## 2026-12-24 已关闭

- `OPEN-C2-06` **SMP2 远程 Xorg 64 位事件线程多轮 offer/dispatch/yield 后用户态异常（已修复闭环）**：现象：SMP2 G3 中 Xorg `0x3EA`（owner=4）远程线程在数百至数千次 dispatch/yield 后出现用户态 `#GP/#PF/#PF`，`lp2_diag7` 在xash 启动阶段 `CR2=0x1A0` 空指针，`lp2_stop10`（内核 `58832cf6699a4a0e`）Xorg 主线程 `#PF vector=0xE error=0x6 rip=0x644F5B2D CR2=0x99DC8C48 cr3=0x46C0000`，随后 xash 32 位 `#PF CR2=0x651011A0`、`rc=136`，G3 零帧且无 `[FRAMESTAT]`。根因（两处叠加）：① 本地轮转 `ut_restore/ut_restore_syscall64/ut_restore32_frame` 把主线程 `TSS.RSP0` 指向独立 uthread kstack，而 `process64` 进程调度主线程使用共享 process64 内核栈，造成主线程 IRQ/syscall 帧与进程调度栈交错；② `lp2_stop10` 起本地非主线程在 `epoll_wait` 中通过 `uthread_pause_current64` 让出到主线程时走 `ut_restore_syscall64`→`sysretq` 返回，`sysretq` 强制用 `RCX/R11` 装 RIP/RFLAGS，覆盖被时钟中断保存在任意用户指令处的主线程原始 `RCX/R11`，破坏主线程现场并引发野指针 `#PF`（且此前把 `uthread_apply_redirect` 改用 process64 栈会导致 dash fork 后 `#GP rip=0xF`→`PANIC-0D`，已回退）。修复：① `process64_full.c` 新增 `process64_get_idx_on_cpu()`/`process64_stack_top_for_user_slot()`，`user_process.c` 新增 `user_process_current_slot_on_cpu()`；`uthread64.c` 新增 `ut_effective_kstack()`，主线程统一用所属进程 process64 内核栈顶，非主线程用自身 `kstack_top`，接入 `ut_restore`/`ut_restore_syscall64`/`ut_restore32_frame`；② 新增 `uthread_enter_user_iret()`（`entry_64.S`）与 `ut_enter_slot_user_iret()`：从 `uthread_pause_current64` 让出时不再走 sysret，而是按目标线程保存的 `raw[15]/rip/rsp/rflags` 直接 `swapgs; iretq` 完整恢复全部 GPR（含 `RCX/R11`），同时安装目标 `TSS.RSP0`/syscall 栈/FX/FS；③ `uthread_local_worker_active()` 只保护本地非主 uthread，不阻断主线程/整核进程调度；`epoll64` 本地非主 uthread 无 READY 兄弟时 `sti; hlt` 等待下一 tick，不再 0 事件空转。验证：SMP2 最终内核 `sha256 e69c8a36162e434ba5eabdce44dc8c3e2fb0f3f3b88f6eefe03c621e2fdec5e6` 用 `gate_xash_desktop` 同源压力脚本完整 PASS（1055.1s）：`xorg ready +65.2s`、`xash3d exec`、`de_dust_select_team` PASS（932.3s）、`spawned_with_hud` PASS、`mouse_look diff=227396`、`keyboard_input 按3 diff=657148`、`F10` 正常退出、桌面恢复（luma=140.9+输入 diff=141932）、`serial_hygiene` 0 PANIC/0 `#PF`/`#GP`、`xash/session rc=0`；期间 `[FRAMESTAT]` 共 32 帧，gameplay 14 帧。证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/iter3-lp2-stop12/`（`serial.log`、`gate_stdout.log`、`perf_probe.json`、`01..11` 截图、`kernel-sha256.txt`），现场 `.m5work/c2/dbg25/lp2_stop12/`。保留边界：本轮是 SMP2 LP2 单轮功能 PASS；`OPEN-C2-05` 性能退化（本轮总时长 1055.1s、map_load 874.4s、gameplay swap p50 4.8s、ctx_sw 360k）与 `OPEN-C2-07` 两轮 LP1/LP2 稳定性验收仍独立跟踪；环形/`[UTDBG]`/`[UTRING]` 诊断代码尚未清理。

- `OPEN-C2-05` **C2 跨核放置后 SMP2 G3 严重变慢，LP2 相对 LP1 仍无一致收益（已修复闭环）**：现象（修复前）：最终内核 `77011337`/`051c18ad` 上 G3 LP2 单轮 816~852s、map_load 639~669s、gameplay swap p50 16.4~16.9s、ctx_sw 0.58~0.64M、vCPU1 57~61%；LP1 有零帧/未 ready 超时样本。根因与修复分三阶段：① AP 的 `uthread_runner`（RT 4）每 tick 抢占本地 RUNNING 用户进程——新增 `uthread_is_remote_runner_pid()`/`uthread_remote_runner_needed()`，`process64_schedule` 专属/窃取循环在无远程工作时跳过 runner，总时长降到 498~540s、ctx_sw 降到约 14 万；② LP2 的 32 位 llvmpipe worker 是 compat32 uthread，`ut_try_offer_remote_locked` 明确跳过 compat32，只能在 AP 本地竞争且 BSP 空闲（vCPU0 约 9%）——新增 `uthread_remote_enter32()`（`entry_64.S`，按 raw[8..14] 恢复 rbp/rdi/rsi/rdx/rcx/rbx/rax、清 r8-r15、`iretq` 到 CS=0x2B/SS=0x33），`ut_remote_run_slot` 按 `t->compat32` 设置 GS_BASE=用户 TLS 基址/KERNEL_GS_BASE=percpu 并选择 32 位入口，`ut_try_offer_remote_locked` 取消 compat32 过滤，`uthread_futex_wait_current32`/`uthread_sleep_current32`/`uthread_exit_current32` 在 `g_remote_active` 下保存 32 位帧后经 `ut_remote_yield_slot`/`ut_remote_resume_runner` 回 runner（不再本地轮转到兄弟线程）；③ runner 仍与主线程同在 AP，不能真正并行——将 `uthread_runner` 改放 BSP cpu0（`process64_full.c` 新增 `process64_set_bsp_runner_placement()` 设置 `bsp_fork_placed/bsp_tick_placed`、`process64_bsp_runner_yield()` 空闲时自摘 READY 并以 IF=0 进入调度回 idle；`process64_cpu_has_ready_flag` 对无远程工作的 runner 不触发 BSP tick 调度；runner 循环无 offer 时在 cpu0 调用该 yield，不再 `sti;hlt` 独占）。验证（最终内核 `sha256 8d2deb30f79ef2096b351c13ac1754c11c7ecdbd47bdf0ff48d26bf78f3b76f4`，SMP2 G3 全 PASS，0 PANIC/#PF/#GP）：LP2 `lp2_bsp_4` 442.3s / map_load 304.8s / gameplay swap p50 2275ms p95 2542ms / vCPU0 31.7% vCPU1 81.3% / ctx_sw 139018 / gameplay 34 帧；LP1 `lp1_bsp_1` 475.6s / map_load 342.8s / swap p50 4311ms p95 4978ms / vCPU0 8.5% vCPU1 83.7% / ctx_sw 145473 / gameplay 18 帧；另 `lp2_bsp_2`（内核 `ca52db3a`，BSP runner 初版、IF 保护前）450.1s / map_load 316.8s / swap p50 2312ms p95 2535ms / vCPU0 30.8% vCPU1 81.0% / 33 帧，同样 PASS。LP2 两轮相对 LP1 的 gameplay swap p50/p95 分别下降约 47%/49%，总时长下降约 7%，vCPU0 由 8.5% 升至 31%，证明 compat32 LP worker 已在 BSP 与 AP 主线程真正并行；原验收“至少两轮 p50/p95 下降”满足。证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/perf-c205-bsp-c32/`（`lp2_bsp_2/`、`lp2_bsp_4/`、`lp1_bsp_1/`、失败样本 `lp2_bsp_3-fail-stacksmash/`、`kernel-sha256.txt`）。保留边界：`OPEN-C2-08` 输入丢失与 `OPEN-C2-07` 启动观察项未关闭；本轮另出现 1 次启动期 dash fork 栈损坏，登记 `OPEN-C2-09`；`ctx_sw` 约 14 万延续为 `OPEN-C2-10`（P2）；`[UTDBG]`/`[UTRING]`/`[UTDUMP]` 诊断代码仍未清理。

## 2026-12-24 开放（C3 后续）

- `OPEN-C3-01` **系统根 fs 的 32 位 `libSDL-1.2.so.0` 仍是 `--disable-audio` 构建，默认镜像不能直接给 SDL1.2 游戏出声（P2）**：现象：当前测试镜像 `/lib/i386-linux-gnu/libSDL-1.2.so.0` 由 `tools/build_sdl12_shared.sh` 基于 `--disable-audio` 的 fbcon-only 源码树生成，`SDL_Init(SDL_INIT_AUDIO)` 无可用音频后端；C3 的 SDL1.2 `dsp` 验收使用另行在 `/tmp/SDL1oss` 构建的 OSS-enabled 共享库（通过 `/root/sdl1oss` rpath 注入）通过，证明内核 `/dev/dsp` 与 SDL 1.2 `dsp` 后端可用，但默认发行镜像尚未部署该库。根因判断：静态 SDL1.2 构建历史配置关闭了 audio/threads，`build_sdl12_shared.sh` 只抽取该树的对象并加版本脚本，未编译 OSS/线程后端。影响范围：依赖系统 `libSDL-1.2.so.0` 的发行版游戏/程序（如 `sopwith`）无法使用 OSS 音频；不影响 64 位 `/dev/dsp` 与 32 位 SDL2 `dsp`（`/root/xash/libSDL2-2.0.so.0` 已实测）。复现证据：`docs/status/C3_AUDIO_OSS_2026-12-24.md`、`docs/status/evidence-c3-audio-2026-12-24/`（SDL1.2 OSS 探针 PASS + WAV 逐样本校验；默认库 strings 无 dsp/audio 驱动字符串）。下一步：在 `tools/build_sdl12_fbcon.sh` 增加 OSS-enabled 构建分支（保留 fbcon/输入补丁与 `SDL_1.2` 版本脚本），产出带音频的 `libSDL-1.2.so.0` 注入发行镜像，并回归 M2-05 fbcon/输入门禁与 SDL1.2 `dsp` 探针；未完成前不把“默认镜像 SDL1.2 可出声”写成已完成。

## 2026-12-24 开放（C4 后续）

- `OPEN-C4-01` **64 位用户 VA 窗口限制导致单次 1GB `mmap` 返回 ENOMEM（P1）**：现象：C4 探针 T7 `mmap(1GB)` 返回 `-12`（ENOMEM），而 T6/T8 的 240MB 懒映射与 5 轮累计 1.2GB map/unmap 均成功；`mmstat` 显示 `pcache full=0`，排除 32MB 页缓存耗尽。根因判断：64 位进程高位用户 VA arena 上限约 256MB（`USER_WIN`/`USER_MMAP_HI_LIMIT` 与现有栈/ELF 布局约束），单次连续 1GB 找不到合法 VA 区间。影响范围：需要单次 ≥256MB 连续映射的程序/资产加载会失败；按 240MB 级分块或反复 map/unmap 的游戏加载路径可继续。复现证据：`docs/status/evidence-c4-mmap-2026-12-24/serial_c4_probe.log`（`[C4] T7 mmap_1g rc=-12`、`T8 ... OK`）、`serial_probe_mmstat.log`。下一步：评估扩大 64 位高区 VA 窗口或引入分段大映射回退（必须保持现有 ELF/栈/`ld.so` 布局与 W^X 不变），让 T7 转为 PASS 并回归 G3。
- `OPEN-C4-02` **匿名 `MAP_SHARED|MAP_ANONYMOUS` 仍按私有 COW 处理，不跨进程共享（P2）**：现象：`sys_mmap` 只对 file-backed 映射按 `MAP_SHARED` 选 `MM_VMA_KIND_FILE_SHARED`；匿名映射仍统一登记 `MM_VMA_KIND_ANON`，fork 后是私有副本。根因判断：C4 页缓存/共享语义只覆盖文件路径，未建立匿名共享对象。影响范围：依赖共享匿名内存的 Linux 程序（部分 runtime/IPC/图形缓冲）语义退化为私有；当前 Xorg/CS1.6 G3 主路径未触发。复现证据：`kernel/arch/x86_64/fs_mm_sys.c` 的 `sys_mmap` 匿名分支与 `mm64_vma_register_range`；C4 探针未覆盖该路径。下一步：增加匿名共享对象/页缓存承载 `MAP_SHARED|MAP_ANONYMOUS`，补 fork 两进程读写同一匿名共享页的探针。
- `OPEN-C4-03` **文件映射的 `mremap` 移动/增长退化为匿名复制，丢失文件与共享页缓存语义（P2）**：现象：`mm64_mremap` 对移动/增长后的 VMA 未保留 `kind/file_id/file_page_off/file_size` 的文件后端语义，复制后成为匿名私有页，后续写回/跨进程一致失效。根因判断：mremap 路径只按匿名 VMA 复制，未接入 C4 文件 VMA 重登记。影响范围：对文件映射做 `mremap(MREMAP_MAYMOVE)` 或扩容的程序可能读到私有副本且不再写回文件；G3 主路径未触发。复现证据：`kernel/arch/x86_64/fs_mm_sys.c: mm64_mremap` 源码路径；C4 探针 T0–T8 未覆盖。下一步：为文件/共享 VMA 的 mremap 保留或重建文件后端并处理页缓存映射，补针对性探针后回归 `ld.so`/G3。
- `OPEN-C4-04` **共享文件页缓存固定 32MB/8192 页，无淘汰、无回收、无 dirty 位（P2）**：现象：`g_pcache[8192]` 满后共享文件缺页直接返回 ENOMEM；缓存页归内核永久占用，解除共享映射后不回收；`msync`/`munmap`/进程退出对范围内全部已缓存页写回，没有 dirty 位区分。根因判断：C4 采用固定容量数组与全量回写以先闭合正确性，未实现 LRU/CLOCK 淘汰和页级脏追踪。影响范围：大量共享文件映射或长期运行会耗尽缓存/产生写放大；本轮探针 `pcache full=0`、`flush_pages=18` 未触顶。复现证据：`kernel/arch/x86_64/fs_mm_sys.c`（`MM_PCACHE_MAX=8192`、`mm_pcache_get_or_load` 满槽返回 `-12`、`mm_pcache_flush_range` 全量写回）；`serial_probe_mmstat.log`。下一步：加 dirty 位与按页回写、CLOCK/LRU 淘汰和解除映射后的引用回收，补容量压力与写放大探针。
- `OPEN-C4-05` **`write(2)`/`ftruncate` 与已缓存 `MAP_SHARED` 页缺双向一致性（P1）**：现象：`fs_do_write`/`fs_do_ftruncate` 只调用 `fs_mm_invalidate_prefetch()` 清私有预读缓冲，不更新或失效 `g_pcache` 中的共享文件页；若程序先建立共享映射读入页缓存，再用 `write(2)` 改写文件，共享映射仍可能读到旧页；随后 `munmap`/`msync` 回写旧缓存页还会覆盖 `write(2)` 的新内容。根因判断：C4 写路径只接入了私有读缓存失效，未把写/截断纳入共享页缓存一致性。影响范围：混用 `write(2)` 与 `MAP_SHARED` 的程序可能出现文件/映射数据不一致或丢写；当前 G3 与 C4 探针只在映射内写，未覆盖混合路径。复现证据：`kernel/arch/x86_64/fs_rw_sys.c` 仅调用 `fs_mm_invalidate_prefetch()`、`kernel/arch/x86_64/fs_mm_sys.c` 的 `g_pcache`/`mm_pcache_flush_range`；C4 探针未覆盖。下一步：让写/截断按 file_id/范围失效或更新 `g_pcache` 并标脏，补“映射缓存→write(2)→映射读/回写”混合探针。
- `OPEN-C4-06` **VMA 查表仍线性扫描，P3-3 采样显示平均约 224 步/次（P2）**：现象：`mmstat` 采样输出 `vma calls=23 hits=18 steps=5164 avg_x10=2245`，即平均 224.5 步/次；VMA 槽位较多时每次 mmap/munmap/mprotect/fault 都要线性扫描。根因判断：C4 只加采样统计，未改 `mm_vma_lookup_locked` 的线性查找结构。影响范围：映射数量多时加载/缺页/mmap 延迟；当前 CS1.6 主路径未阻塞，G3 仍通过。复现证据：`docs/status/evidence-c4-mmap-2026-12-24/serial_probe_mmstat.log`（`[MMSTAT] vma calls=23 hits=18 steps=5164 avg_x10=2245`）。下一步：按地址有序 VMA 表 + 二分/区间树（或热点缓存），用 `mmstat` 对比 `avg_x10` 与缺页/加载耗时，再做 SMP2 G3 回归。

## 2026-12-24 开放（C2 性能与观察）

- `OPEN-C2-07` **SMP2 G3 间歇性启动停滞：xash/uthread 创建后零帧或未 ready 超时（根因逐项修复，最终内核连续 3 轮完整 G3 PASS，已关闭，2026-12-24 深夜）**：现象：内核 `77011337` 与 `051c18ad` 上 LP1/LP2 均有 xash/Xorg 创建 uthread 后零帧或 `xorg ready` 超时。2026-12-24 夜间用内核热键 `Ctrl+Alt+D` 现场快照（`[UTDUMP]`）抓到两类明确现场：① Xorg `0x3EA`（slot6）`READY compat=0 run=1`、但 `c1_pid=8`（uthread_runner）且 `active[1]=0/offer=-1`、`dispatches` 停在 7~9，根因是进程级切换后 `run_cpu` 残留，owner 后续 offer 因 `run_cpu>=0` 永久跳过该 READY 线程；② 在 `c0_pid=0`（BSP 内核空闲）时 BSP 不走 CPL3 `uthread_timer_tick`，AP runner 虽空闲却无人再 offer，形成双方互等；同时抓到 32 位 xash 0x3EB 的 `futex_until` 为 epoch 毫秒（约 57 年后到期），来自 int80 futex `FUTEX_WAIT_BITSET` 未处理 `FUTEX_CLOCK_REALTIME`。已修：`uthread_timer_tick` 清理同核其它 stale `run_cpu`；`ut_try_offer_remote_locked` 在 AP 当前为 runner 进程 PID 时清理该核残留 `run_cpu/g_ut_cur`；新增 `uthread_offer_remote_tick()` 由 BSP 定时器（PIT/APIC/HPET，5ms 节流）在 CPL0 也补 offer；`int80_32.c` futex WAIT_BITSET realtime 绝对超时换算为 uptime 基准；`[UTDUMP]` 调试输出与门禁快照触发放量。验证：修复后 LP2 的 Xorg 0x3EA 可由 AP 远程调度，`dispatches/yields` 从 9 增至 3892（`f4da7a73`，175s 快照），offer 停滞消失；32 位 futex `until` 不再出现 epoch 值。当前仍 FAIL：Xorg 0x3EA 在数千次 dispatch 后触发 `OPEN-C2-06` 用户态异常，游戏零帧；`c0_pid=0` 的根因（为何 BSP 无用户进程时 owner 主线程未运行）未变。影响范围：SMP2 G3 LP1/LP2 稳定性与启动。复现证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/iter2-2026-12-24/fix3-offer-stall/`（9 次 offer 停滞）、`fix5-gpr-crash/`、`fix6-eintr-crash/`、`C2_G3_SMP2_AB_2026-12-24.md`。最新复测（2026-12-24 下午，BSP runner/compat32 远程修复后最终内核 `8d2deb30...`）：LP2 `lp2_bsp_4`、LP1 `lp1_bsp_1` 均一次 PASS（另有 `lp2_bsp_2` PASS），未再出现 xorg ready 超时或零帧；但另一次 `lp2_bsp_3` 启动期 dash fork 触发 `STACK SMASHING DETECTED`（见 `OPEN-C2-09`），启动稳定性仍不能宣称收口。下一步：结合 `OPEN-C2-09` 连续多轮 SMP2 G3 复测并核对 `run_cpu/g_ut_cur` 日志与离线 CPU dump 清洁度。最新复测与关闭（2026-12-24 深夜，最终内核 `4011d17f...`）：`lp2_fix24`（422.5s）、`lp2_fix25`（410.2s）、`lp2_fix26`（413.5s）连续三轮完整 G3 PASS，均未出现 xorg ready 超时、零帧、输入丢失、PANIC/STACK SMASH 或 xash 异常退出；`fix26` 指标 `ctx_sw=62000`、`ticks0=416984`、`ticks1=189053`、map_load 278.7s、gameplay 82.2s、vCPU0/1=38.9/84.0。此前暴露的 stale `run_cpu`、BSP CPL0 无 offer、32 位 futex realtime、远程 Xorg 异常与 C2-10 调度/stack_busy 边界均已单独闭环。证据：`docs/status/evidence-c2-open-c2-10-2026-12-24/fix24-g3-pass/`、`fix25-g3-pass/`、`fix26-g3-pass/`。`OPEN-C2-07` 关闭；若后续新内核版本再出现启动停滞，按新问题登记并回归本组样本。


- `OPEN-C2-08` **SMP2 G3 偶发选队/职业屏幕按键丢失（观察中，P1/P2）**：现象：内核 `65f519cf` 的 LP1 第 2 轮（`lp1_stop14`）在 `de_dust_select_team` PASS 后，门禁发送 `2`→`5` 并重试 3 次仍停在 `CHOOSE A CLASS` 屏幕，最终 `FAIL 未等到生成标记 (Scoring will not start)`；`fail_no_spawn.png` 显示职业选择界面、无高亮项，全程 0 PANIC/#PF/#GP。同内核 LP1 重跑 `lp1_stop14b` 与 LP2 两轮均 PASS，历史 `lp2_stop12/13/14` 也 PASS（部分轮次需要 1~2 次重试）。现场 `[UTDUMP]`（`lp1_stop14/serial.log`）显示 `c1_pid=11`（xash）占 AP、Xorg 64 位事件线程 `0x3E9` 为 `READY compat=0 run=-1 rem=-1` 但 `no_remote=1`（进入 epoll_wait 后被止血标记禁止远程），xash 本地非主线程 `0x3EB compat=1 run=1` 正在运行。根因判断（待验证）：`smp_timer_tick` 在 `uthread_local_worker_active(cpu)` 为真时跳过 `process64_schedule`，若 xash compat32 worker 长时间占用本地轮转，Xorg 进程/主线程可能在一段时间内得不到 AP 调度，导致输入事件未及时派发；同时 `no_remote=1` 使 Xorg 事件线程无法去远程 runner，两个因素叠加。也可能包含门禁按键时序在慢帧下的偶发丢失。影响范围：SMP2 G3 选队/HUD 输入偶发卡在职业选择；不导致崩溃，但会造成门禁失败和真实交互输入无响应。证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/perf-c205-stop13-14/lp1_stop14/`（`serial.log`、`gate_stdout.log`、`fail_no_spawn.png`、`03_de_dust_select_team.png`）及同目录 4 个 PASS 对照。最新复测（2026-12-24 下午，最终内核 `8d2deb30...`，runner 改到 BSP + compat32 worker 可远程执行）：LP2 `lp2_bsp_2`/`lp2_bsp_4` 与 LP1 `lp1_bsp_1` 共 3 轮均无需重试直接通过选队/职业/生成，未再复现；但根因未定位（调度放置已变化，可能降低 Xorg 饿死概率，也可能只是样本不足），仍保留观察。下一步：继续连续多轮 G3 复测并仅在复现时抓 AP/BSP 调度延迟与按键时间线；在定位前不关闭本条。
- `OPEN-C2-09` **SMP2 启动期 `/bin/dash` fork 子进程后偶发 `STACK SMASHING DETECTED`（新观察，开放，P1）**：现象：内核 `sha256 ca52db3a67a019df624cc6cef942d2dceebae8fd1693e11f2c5178bf93430269`（BSP runner 初版，IF 保护修复前）运行 `lp2_bsp_3` 时，引导阶段 `/bin/dash` 执行 `/usr/bin/xash-session.sh` 后 `[SYSCALL] fork()`→`[FORKTRAMP] cpu=0x1 idx=0x6 pid=0x5`→`[WAIT] pid=-1 opt=0`，随后串口打印 `!!! STACK SMASHING DETECTED !!!` / `Return addr: 0x5300000000000000`，无后续输出，门禁在 135.5s 以 `xorg ready` 120s 超时 FAIL。该次启动尚未创建任何 uthread（串口无 `[UTREMOTE]`）。根因判断：未定位；故障发生在 BSP idle 顶层 dash 向 AP 放置 fork 子进程后的 wait 阶段，疑与 `process64` 跨核 fork/wait 栈帧或 BSP 顶层 idle 上下文调度竞态有关（与 `OPEN-EXEC-02` 同类启动/fork 稳定性边界，但表现为此处栈 canary 检查失败而非静默复位）；不能确认与 BSP runner/cpu_has_ready 改动有因果关系（最终内核 `8d2deb30...` 连续 LP2 `lp2_bsp_4`、LP1 `lp1_bsp_1` 均未复现，成功率 4/5）。影响范围：SMP2 G3 启动可能直接失败，属门禁阻断级偶发。复现证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/perf-c205-bsp-c32/lp2_bsp_3-fail-stacksmash/`（`serial.log`、`gate_stdout.log`、`perf_probe.json`、`99_failure_state.png`）、成功对照同目录 `lp2_bsp_2/`、`lp2_bsp_4/`、`lp1_bsp_1/`。下一步：用 `-d int,cpu_reset,guest_errors` 复现启动 fork（可循环短门禁/启动脚本）抓 CPU0/CPU1 RIP/RSP/CR3 与 canary 值，核对 `FORKTRAMP` 子进程入口栈与 `sys_wait4` 调度切换；定位前继续多轮 SMP2 G3 统计复现率并保留 `OPEN-C2-07`。
- `OPEN-C2-09` **最新进展（2026-12-24 晚，仍未闭环，P1）**：`OPEN-BOOT-IF-01`（Stage2 `enter_pm_64` 补 `cli`）已修复并验证，证据 `evidence-c2-open-c2-09-2026-12-24/boot-triple-fault/`、`fix-c209/serial-r70-newkernel.log`。AP 启动期 double fault 根因链已确认并修复：内核线程 `context.kernel_gsbase` 未初始化 + `context_switch_64` 不保存/恢复 `GS_BASE`，以及 `process64_set_syscall_stack`/`switch_user_stack` 不可依赖 `GS_BASE=percpu`；已在 `process64_full.c`/`entry_64.S`/`syscall64_simple.c` 修复，`lp2_fix5` 起启动/桌面/launch CS1.6 均正常。但地图加载/游玩长跑仍有 32 位 uthread kstack 损坏：`lp2_fix5` map poll42 PANIC-0E（3ED kstack `0x15FE7000`）、`lp2_fix6` map poll42 PANIC-06（同 kstack）、`lp2_fix7`（GS修复+IPI guard+`ut_sync_current` 返回 -1+READY stale 清理）通过 map poll41、HUD、鼠标、键盘槽3 后在 F10 退出阶段 PANIC-0E（3EC kstack `0xEA8E000`）、`lp2_fix8`（+`stack_busy`）在 HUD 后 `STACK SMASHING DETECTED`（Return addr `0x53F000FF53F000E2`）、`lp2_fix9`（+本地切出后延迟到下一次 tick 再清 `stack_busy`，避免解锁到 iretq 窗口被 offer）在 map poll42 PANIC-0E（rip=0x739AF7 落入内核 .bss 数据区，rsp=0x15FE4C48 仍在 3ED kstack）。现有日志证明 3ECD/3ED 私有 kstack 仍被另一执行流覆盖；高可疑剩余路径：跨核 offer/本地恢复之间仍有未覆盖的切换窗口（定时 tick 本地轮转、futex/sleep/sem 切出、exit slot 复用、owner clear 等）。证据：`docs/status/evidence-c2-open-c2-09-2026-12-24/fix-c209/g3-fix5-map-panic0e-*`、`g3-fix6-map-panic06-*`、`g3-fix7-f10pan-panic0e-*`、`g3-fix8-stacksmash-*`、`g3-fix9-map-panic0e-*`、`sha256.txt`（fix7 `9ab26419...`/fix8 `e53dafba...`/fix9 `115e2dea...`）。下一步：继续用最小诊断锁定剩余清 `run_cpu/stack_busy` 或复用 kstack 的路径，修复后必须再跑完整 SMP2 G3 PASS 才能关闭；`OPEN-C2-07/08/10` 保持开放，不把本轮写为已解决。
- `OPEN-C2-09` **根因定位与修复验证（2026-12-24 深夜，根因已闭环；P1 保持开放待 C2-08 解除后完整 G3 PASS 关闭，P1）**：根因不是 32 位 uthread 跨核双跑，而是 **timer IRQ 尾部在非主 uthread 的 kstack 上执行 `process64_schedule()`**。`uthread_timer_tick()` 在 IRQ 内把当前核从本地 worker 轮转回主线程后（`ut_restore32_frame` 改写返回帧），IRQ 处理仍在旧 worker kstack 上继续执行到 iretq；此时 `g_ut_cur[c]` 已指向主线程，`uthread_local_worker_active()` 旧判定按 `g_ut_cur` 返回 false，于是 `smp_timer_tick()` 调用 `process64_schedule()`，把 Xash 进程的 `process_context_t` 保存到这条 worker kstack 上。之后该 kstack 被 uthread 本地/远程切换复用覆盖，恢复进程时 RIP/RSP 从被改写栈弹出 → `PANIC-0E`/`PANIC-06`/`STACK SMASHING`。本轮日志直接印证：`lp2_fix9` 崩溃 `rip=0x739AF7` 落在 `processes[]`（`&processes[7]=0x739AD0` 的 +0x27），栈上 `0x739AD0`/`0x8E5BA0` 分别是进程表与 `g_ut[]` 数据指针，`rsp=0x15FE4C48` 在 3ED kstack；`[UTDBG] tss_last c=0x1 tag=0x10 new=0x4AD0000` 对应进程级 `process64_set_syscall_stack` 的 TSS 切换。修复：`uthread_local_worker_active(cpu)` 除检查 `g_ut_cur` 非主 worker 外，再按当前真实 RSP 是否落在任一非主 uthread 的 64KB kstack 区间内判定，命中则禁止 `smp_timer_tick` 调 `process64_schedule()`；这样既挡住 worker→main 切换后的 IRQ 尾部窗口，又保留主线程在进程主栈上的正常进程调度。另试过 compat32 线程 CPU 亲和 pin（fix10~fix13，及等待循环补 offer/pause），会造成 AP hlt 唤醒停滞/画面冻结，已全部回退未保留。验证（新内核 `sha256 1804ff1fd24992d5140116dce000ee1d51c72e9ccc6dee7eb2d926968109798c`，Stage2 `30e3ea55...`）：SMP2 G3 连续两轮长跑均 0 PANIC / 0 STACK SMASH、完整等到 `de_dust` 选队界面：`lp2_fix14` 门禁 764s 到 `de_dust_select_team`（总门禁 894s，boot 慢样本），`lp2_fix15` 518s 到 `de_dust_select_team`（总门禁 603s），两轮均通过启动/桌面/launch/选队，随即卡在选队按键输入（2/5 未生效，重试 3 次仍停在 `SELECT TEAM`，鼠标指针可见），最终 GATE_XASH FAIL 原因为既有 `OPEN-C2-08` 输入丢失，而非 `OPEN-C2-09` 崩溃；与修复前 fix5/6/9 在 map poll42 必现崩溃、fix7 F10 退出崩溃、fix8 STACK SMASH 相比，长跑崩溃症状已消失。证据：`docs/status/evidence-c2-open-c2-09-2026-12-24/fix-c209/g3-fix14-*`、`g3-fix15-*`、`g3-fix14-sha256.txt`。下一步：先处理 `OPEN-C2-08`（SMP2 长跑后 Xorg/Xash 键盘输入丢失，需查 Xorg 输入线程调度/事件队列），拿到完整 SMP2 G3 全 PASS（含生成、HUD、鼠标、键盘槽3、F10 回桌面）后再将 `OPEN-C2-09` 标记闭环；`OPEN-C2-07/10` 仍开放。
- `OPEN-C2-08` **根因修复并完整 G3 PASS（已关闭，2026-12-24 深夜）**：根因是 `uthread_mark_epoll_user()` 的 OPEN-C2-06 临时止血标记 `no_remote=1` 仍在生效：Xorg 64 位事件线程 `0x3EA` 首次进入 `epoll_wait` 后被永久禁止交给 CPU0 远程 runner，只能等 CPU1 本地轮转；xash compat32 worker 持续占用本地调度时，Xorg 输入事件线程长期得不到运行，门禁 `2/5` 选队按键停在 `SELECT TEAM`（fix14/fix15 两轮复现，鼠标指针可见但按键不生效）。修复：C2-06 的 iret/sysret 上下文修复与 C2-09 的 kstack 调度窗口修复均已落地后，取消 `uthread_mark_epoll_user()` 的 `no_remote=1` 写入（函数保留为空入口），允许 Xorg 事件线程恢复远程调度。验证：新内核 `sha256 ee6fce2694ba98bd15832c7bd410673057dac4d23fc12eeb176bf43ac6536129`、Stage2 `30e3ea55...`，SMP2 G3 `lp2_fix16` 完整 **PASS**（683.1s）：`desktop_ready`、`launcher_start_cs`、`xorg_xash_launched`、`de_dust_select_team`（577.8s）、`spawned_with_hud`（608.4s，串口 `Scoring will not start` + 截图 luma=126.3）、`mouse_look`（diff=693789）、`keyboard_input` 按3（diff=17409）、`quit_direct_via_f10`（桌面恢复）、`desktop_restored`/`desktop_restore_redraw`（luma=140.9）、`desktop_input_after_restore`（diff=141932）、`serial_hygiene` 0 PANIC/#PF/#GP、`xash_clean_exit` rc=0；期间 `0x3EA` 远程 dispatch 154 次、`[FRAMESTAT]` 40 帧，未再出现 C2-06 用户态异常。证据：`docs/status/evidence-c2-open-c2-08-2026-12-24/fix16-g3-pass/`（`serial.log`、`gate_stdout.log`、`perf_probe.json`、`01/03/04/05/06b/11` 截图、`sha256.txt`）。`OPEN-C2-08/09` 至此关闭；`OPEN-C2-07/10` 等仍按原状态跟踪。
- `OPEN-C2-09` **关闭（2026-12-24 深夜）**：在 `OPEN-C2-08` 根因修复后，内核 `ee6fce26...` 的 SMP2 G3 `lp2_fix16` 完成全链路 PASS（含选队、生成 HUD、鼠标、键盘槽3、F10 退出回桌面、桌面输入恢复，0 PANIC/0 STACK SMASH），满足“完整 SMP2 G3 PASS 才能关闭”的验收条件，本条关闭；长跑崩溃根因与修复记录见上条。

- `OPEN-C2-10` **SMP2 AP 定时器每 tick 强制调度导致 `ctx_sw` 暴涨（根因定位、修复并完整 G3 PASS，已关闭，2026-12-24 深夜）**：现象：`OPEN-C2-05` 之后 LP2 `lp2_bsp_2`/`lp2_bsp_4` 的 `ctx_sw` 为 144288/139018，完整 G3 `lp2_fix16` 为 305065（与 AP tick 数 302590 近似 1:1），总时长 683.3s、map_load 528.0s。根因：`smp_timer_tick()` 在 AP 上每个 LAPIC tick（1kHz）直接调用 `process64_schedule()`，完全绕过 `process64_tick()` 的时间片扣减；当前进程时间片从未消费，AP 每个 tick 都在排队进程之间强制切换。修复：`process64_full.c` 增加 `process64_ap_tick_charge(cpu)` 每 tick 扣减当前进程时间片并维护 sticky 到期标志，`smp_timer_tick()` 在 uthread guard 之前记账、guard 放行后只在到期或当前 idle 时调度。迭代中暴露并修复两个被更长调度窗口放大的死锁边界：① 本地非主 uthread worker 活跃时 tick 被 guard 跳过的旧位置记账会拉长进程时间片，已改为 guard 前记账 + 到期 sticky；② uthread 阻塞等待循环只靠 timer tick 清 deferred `stack_busy`，兄弟线程永久被 `ut_find_ready64/32` 跳过导致整核饿死：`lp2_fix21` 的 `[UTDUMP]` 现场为 64 位 Xorg `0x3EA BLOCKED run=1` + 主线程 `0x68 READY sb=1`，`lp2_fix23` 为 32 位 Xash `0x3F0 BLOCKED run=1 sb=1` + 主线程 `0x67 READY sb=1`；已在 64 位 futex 等待/唤醒循环、`uthread_pause_current64`、32 位 futex/sleep/sem 切换循环内补 `ut_flush_unbusy_locked(c)`，并给 `[UTDUMP]` 增补 `sb=`。验证：最终内核 `sha256 4011d17f5d078c5c3866b518388969aa303f0d7f50f1e7ce32d1c4ae76fcd56e`、Stage2 `30e3ea55...`，SMP2 G3 `lp2_fix24` 完整 **PASS**（422.5s，比 fix16 缩短 38.2%）：`ctx_sw=65484`（比 305065 降 78.5%），AP ticks 302590→200642，`ticks0=426951`；map_load 528.0→290.8s（-44.9%），gameplay 82.3s、50 帧、`0x3EA` 远程 dispatch 124 次，选队/生成 HUD/鼠标/键盘槽3/F10 回桌面/桌面输入恢复全过，0 PANIC/0 STACK SMASH/rc=0。中间内核 `5f5bdede...` 的 `lp2_fix22` 同样 PASS（427.7s、`ctx_sw=62675`、map_load 290.8s），但复测 `lp2_fix23` 暴露上述 32 位 compat32 边界，故最终以 `4011d17f...` 的 fix24 为准；同最终内核的连续第二轮 `lp2_fix25` 也完整 **PASS**（410.2s、`ctx_sw=66510`、`ticks0=414255`、`ticks1=197643`、map_load 280.7s、gameplay 82.3s、vCPU0/1=35.5/84.9，全项通过）。证据：`docs/status/evidence-c2-open-c2-10-2026-12-24/fix22-g3-pass/`、`fix24-g3-pass/`、`fix25-g3-pass/`（`serial.log`、`gate_stdout.log`、`perf_probe.json`、`report.txt`、截图、`sha256.txt`），失败现场 `fix21-futex-stack-busy-deadlock/`、`fix23-compat32-futex-stack-busy-deadlock/`。保留边界：`ctx_sw` 仍有约 6.5 万（422.5s 内约 155 次/秒），主要来自 idle/多进程时间片与唤醒切换，已不再与 AP tick 1:1；后续如需继续优化，按进程/原因计数再拆，不阻塞主线。`OPEN-C2-10` 关闭。

- `OPEN-INT80-02` **32 位 xash/兼容程序仍有若干未处理 i386 syscall（开放观察，低优先）**：现象：G3 SMP2 串口反复打印 `[INT80] unhandled i386 syscall` 编号 `0x1B3`、`0x14C`、`0x9C`、`0xF1`、`0x61`、`0x164`（`eip=0x644768A0` / `0x6001B5A2`）；本轮 LP2/LP1 均未阻断选队、HUD、键鼠、退出与桌面恢复。根因判断：32 位 syscall 表尚未映射这些编号（含疑似 `clock_nanosleep_time64` 等较新时间 ABI），当前落到统一 ENOSYS 日志；影响范围：依赖这些 ABI 的 32 位 Linux 程序可能退化或功能缺失，当前 Xorg/Xash 主路径未受影响。复现证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/lp2_2/serial.log`、`lp1_2/serial.log`。下一步：对照 i386 syscall 表确认编号与语义，能补的补真实实现，不能补的显式记录并补探针；排在 `OPEN-C2-05` 性能修复之后。

## 2026-12-23 开放（C2 后续边界）

- `OPEN-UT-BLOCK-01` **SMP1 本地 uthread 阻塞在 pipe read 等内核等待循环时饿死同 owner 兄弟线程（开放）**：现象：初始 `m1_smp_spin_block_cancel` 在 SMP1 打印 `[M1:blockcancel] start`、`[UTHREAD] created tid=0x408 owner=0x1` 后不再推进，owner 主线程无法运行到 `owner-exit`，门禁超时。根因判断：SMP1 无 AP 远程 runner；本地 uthread 进入 pipe read 内核等待循环后虽调用 `process64_schedule()`，但只在进程调度层切换，不会切回同 owner 的就绪用户线程，且 CPL0 下的时钟 IRQ 不会做用户态 uthread 轮转，唯一 CPU 被阻塞线程占住。影响范围：单核（`-smp 1`）下同一进程内一个 pthread 阻塞在 pipe read（以及同类内核等待循环）而另一个线程必须先运行时可能死锁/饿死；SMP2 远程 runner 路径不受影响，单线程程序不受影响。复现证据：`docs/status/evidence-c2-block-cancel-2026-12-23/smp1-local-block-hang-serial.txt`。现状：探针通过 `/proc/cpuinfo` 统计在线 CPU，SMP1 明确打印 `skip-smp1 (no remote runner)` 并返回 0，不宣称覆盖该边界。下一步：为本地阻塞等待提供可恢复到内核等待点的 uthread 让出/唤醒（保存 syscall 上下文或采用可重入等待队列），再移除探针 SMP1 跳过并补 SMP1 门禁断言。

- `OPEN-C2-01` **已闭环（2026-12-23）：跨核 TLB shootdown 并发压测、有限重试/降级与 PCID 决策已收口**：现象：`m1_smp_spin_tlb` 在 BSP 主线程与 AP 远程 uthread 间对共享 PML4 并发执行 80 轮匿名 mmap/缺页写读/mprotect/munmap，SMP1/SMP2 均 PASS 且 SMP2 有 `[UTREMOTE] dispatch` 实证；`smp_tlb_shootdown()` 改为 3 轮有限重试并重发未 ACK 目标，仍超时则把 VA 记入目标核 lock-free stale 位图（64 槽满则整表刷新），由目标核下次 0x50 IPI 入口先补做 `invlpg`/重载 CR3 再 ACK；`[UTHREAD] created/exit`、`[UT] exit`、`drop unmapped`、`[TLB] WARN` 已整行打印锁。PCID 明确暂不启用（`CR4=0x620`），理由：当前 CR3 重载全刷 + 按 VA `invlpg` 已满足正确性，启用需配套 per-process PCID 分配、地址空间复用前回收全刷与按 PCID 目标化 shootdown，属后续性能优化而非 C2 阻塞项。期间 `check_stage2_bss.py` 暴露 BSS 增长越过 Stage2 `PT_BASE=0x2E00000` 导致启动复位，已把页表移到 `0x2F00000` 并同步 PMM 保留区/`boot_layout.env`。最终内核 shell SMP1/SMP2（重复两轮）/desktop SMP2 全 PASS，0 PANIC/0 `[TLB] WARN`（见 `docs/status/C2_TLB_STRESS_2026-12-23.md`、`evidence-c2-tlb-stress-2026-12-23/`）。下一步：仅将 PCID 作为后续性能项跟踪；C2 转入 `OPEN-C2-02` 剩余 opt-in/锁粒度/放置均衡/长 syscall 取消边界。

## 2026-12-23 开放（回归观察）

- `OPEN-SMP4-01` **探索性 4 核 SMP 启动后在 fork 测试后触发 PANIC-0D（栈损坏）**：现象：最终内核（sha256 `406137db8d5d8e48836dcc88399b33b19687584316d1b8142eab411efb3f3433`）执行 `gate64.py --mode shell --smp 4`，4 颗 CPU 均启动完成（`[OK] SMP done`，CPU1/2/3 均有 `[SB18]/[SB17]/[SB19]` 输出）并通过 `forktest`，随后串口刷出多条 `[SPINLOCK] ERR addr=0x0000000000000065 owner=0xU cur=0xV rec=V lock_at=0x0 unlock_at=0x140bf1`（`sched_lock_release` 的 `spinlock_unlock`，addr 值异常），继而 `!!! STACK SMASHING DETECTED !!!`、`[EXCEPTION] vector=0xD rip=0x195C17 __stack_chk_fail`、`PANIC-0D`，门禁失败。根因判断：未定位；addr 已损坏说明 `sched_lock_release` 栈帧/调用栈被破坏，疑及 >2 核每核内核栈/TSS.RSP0 或用户进程内核栈分配/切换，以及 `process64` 调度在多 AP 下的栈边界；SMP2 门禁全 PASS，非当前 SMP2 目标范围回归。影响范围：`-smp 4`（及可能更多核）用户态调度稳定性；当前主线 SMP1/SMP2 不受影响。复现证据：`docs/status/evidence-c2-fork-placement-2026-12-23/gate64-shell-smp4-observation.log`、`serial-shell-smp4-observation.txt`、`forkap-smp4-observation.txt`。下一步：先用 QEMU `-d int,cpu_reset,guest_errors` 抓故障时刻各核栈指针/CR3 与 `sched_lock_release` 调用者，核对 `gdt64_kstack_top_for_cpu`/`process64_set_syscall_stack`/每核栈分配是否覆盖 CPU2/CPU3；补充 4 核最小 fork 探针确定是否与负载均衡放置到 CPU3 路径叠加。

- `OPEN-EXEC-02` **SMP2 用户 shell 外部 `hello` 的 fork+exec 偶发无 PANIC 复位（观察中）**：现象：2026-12-23 C2 uthread 锁门禁首次 `gate64.py --mode shell --smp 2`（内核 sha256 `c65b3492defa071adf15d4e01906a5104f03f77066c6748d5d148e23211bb5fd`，镜像 `hepu_c2_lock3.img`）在通过全部前置探针、`ktest` 和 `ush` 的 `pid/time/date/ls` 后，串口从 `ush$` 直接回到 `[Stage2_64] Starting...`，gate 报 `external hello timeout (execve/waitpid stuck)`；全程无 `PANIC`、无 `[TLB] WARN`。同一镜像第二次重跑 `GATE64-SHELL smp=2: PASS`（含外部 `hello`），同镜像 `GATE64-SHELL smp=1` 与 `GATE64-DESKTOP smp=2` 也 PASS。根因判断：未定位；故障发生在用户 shell 首次外部命令 `fork+exec/waitpid`，疑似 PMM/页表复用或 SMP2 fork/exec 竞态，不能确认与历史 `OPEN-EXEC-01` 同类；本轮内核相对上一轮 `45b7c2e` TLB 阶段只新增 uthread 锁，首次失败与通过样本为同一内核/同一镜像，单次偶发但必须保留样本。影响范围：SMP2 用户 shell 外部 fork+exec 偶发整机复位，会打断交互和门禁；单次概率低，未在桌面门禁复现。复现证据：`docs/status/evidence-c2-uthread-locks-2026-12-23/first-attempt-gate-shell-smp2.log`、`first-attempt-serial-shell-smp2.txt`（失败）；`gate64-shell-smp2.log`、`serial-shell-smp2.txt`（同镜像通过对照）。2026-12-23 C2 跨核 fork 最终内核（sha256 `b9d4dc9dc363d050e8da0cdac4ccc8951b0e6b08cdd7d3e9f3856f2bf27d227d`）的 shell SMP1/SMP2 与 desktop SMP2 三条门禁一次通过，SMP2 含外部 `hello`，0 PANIC/0 `[TLB] WARN`；候选关联本轮修复的 AP `TSS.RSP0` 栈共享、嵌套调度踩栈与 PCB 延迟回收竞态，但未用旧失败样本复现确认，仍保留观察。下一步：连续多轮 SMP2 shell 门禁并在失败时用 QEMU `-d int,cpu_reset,guest_errors` 抓 CR2/CR3/异常链；排查 fork 子进程页表/PMM 借用页回收、user shell fork+exec 与 uthread 槽/锁顺序；定位前不宣称 SMP2 外部命令零复位。

- `OPEN-FUTEX-01` **64 位 futex 仅实现 WAIT/WAIT_BITSET/WAKE/WAKE_BITSET + clear_tid，其余命令返回 ENOSYS**：现象：`sys_futex()` 对 `FUTEX_REQUEUE`/`FUTEX_CMP_REQUEUE`/`FUTEX_WAKE_OP`/PI futex/`set_robust_list` 等返回 `-38(ENOSYS)`。根因判断：C1 聚焦 64 位按线程阻塞、超时与条件变量/join 主路径，未实现 requeue 与 robust/PI 语义。影响范围：依赖 requeue 做批量条件变量唤醒的扩展场景退化为逐线程 wake/重试；`PTHREAD_MUTEX_ROBUST`/优先级继承不可用，owner 异常退出后的互斥锁恢复未支持；常规 glibc mutex/condvar/join 与 C1 探针不受影响。复现证据：`kernel/arch/x86_64/syscall64_full.c` 的 `sys_futex()` 末尾 `return -38;`、`docs/status/C1_FUTEX_BLOCK_2026-12-23.md` 第 5 节。下一步：按应用需求补 `FUTEX_REQUEUE`/`FUTEX_CMP_REQUEUE`（复用 `uthread_futex_wake_bitset` 的匹配/唤醒并支持超时），再评估 PI/robust；优先级排在 C2 多核之后，不改变当前主线顺序。
- `OPEN-FUTEX-02` **32 位 int80 futex 的 WAKE_BITSET 忽略 val3 位掩码（WAIT_BITSET realtime 已修，余项开放）**：现象：`kernel/arch/x86_64/int80_32.c` case 240 的 `WAKE_BITSET` 仍调用 `uthread_futex_wake(a1, a3)` 未传 `val3` 位掩码，等价位掩码全 1；未知高位标志未拒绝。2026-12-24 已修 `WAIT_BITSET`（cmd==9 且 `FUTEX_CLOCK_REALTIME(0x100)`）：用 `rtc64_get_timestamp()*1000 + pit64_get_ticks()%1000` 得到 epoch 毫秒，换算 delta 后写 `futex_until = now_ms + delta`，已过期直接 `-110`；现场快照确认 xash 0x3EB `futex_until` 不再出现 epoch 值（见 `OPEN-C2-07` 证据）。根因判断（余项）：历史简化实现只为 64 位路径补齐位掩码，32 位兼容路径未对齐。影响范围：32 位程序按位选择性 futex 唤醒退化为全部唤醒、未知标志校验缺失；realtime 绝对超时已不受影响。复现证据：`int80_32.c` case 240 源码、`docs/status/evidence-c2-g3-smp2-2026-12-24/iter2-2026-12-24/`。下一步：给 32 位 `WAKE_BITSET` 传入 `val3` 并补位掩码探针；排在 `OPEN-C2-06` 后。

## 2026-12-23 开放（H2 后续边界）

- `OPEN-32-MAPPHYS-01` **32 位遗留内核 `SYS_MMAP` 的 `MAP_PHYS` 仍无权限闸门**：现象：在 32 位内核（`kernel/arch/x86`）中，用户进程调用 `SYS_MMAP` 并传自定义 flag `0x1000`（`MAP_PHYS`）即可把任意物理地址映射进自己的地址空间。根因判断：`kernel/arch/x86/sys_mem.c` 的 `sys_mmap` 在 `if (flags & MAP_PHYS)` 分支直接 `paging_map`，未校验调用者凭据/能力；同时 `kernel/arch/x86/sys_fb.c` 的 `sys_fb_acquire` 与 `sys_mmap_selftest` 也复用同一个用户可见 flag 作为内部路径。影响范围：32 位遗留内核上的 uid 隔离与地址空间隔离（可读写内核/其他进程物理页）；64 位主线 H2 已改为用户一律 `EPERM` 并走 `mm64_map_phys_internal`，不受此条影响。复现证据：静态路径 `kernel/arch/x86/sys_mem.c` 的 `sys_mmap`（`flags & MAP_PHYS` 分支）、调用方 `kernel/arch/x86/sys_fb.c` 的 `sys_mmap(..., 0x1000u)`、`kernel/arch/x86/sys_mem.c` 的 `sys_mmap_selftest`；尚未构建 32 位 runtime 负向探针。下一步：抽出 32 位内部 helper `sys_mmap_phys_internal`，让用户 `sys_mmap` 拒绝 `MAP_PHYS`（并记录拒绝），`sys_fb_acquire` / `sys_mmap_selftest` 改调 helper，补 32 位负向探针与启动回归。已排入 [SECURITY_HARDENING_ROADMAP_2026-12-22.md](../planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md) 的 **H2b（P1）**。

## 2026-12-23 开放（H1 后续边界）

- `OPEN-FS-STAT-TRAVERSE` **`stat/lstat` 路径解析尚未检查父目录 search(X) 权限**：现象：非 root 对 `0700` 无权限目录内文件执行 `stat/lstat` 仍可取得 `st_mode/st_uid/st_gid/st_size/st_ino`（文件内容读写与 `open/access/chdir/unlink` 已由 H1 闸门拒绝）。根因判断：`sys_stat` → `resolve_stat` → `vfs64_stat/ext2_64_stat_attrs` 未调用 `fs_perm_check_path(kp, 0)` 的目录穿越判定。影响范围：元数据可见性（低危），不影响写入隔离；`chmod/chown` 同路径也依赖 lookup 而未做父目录 search 检查，但均要求属主/root。复现证据：源码路径 `kernel/arch/x86_64/fs_stat_sys.c` 的 `sys_stat/resolve_stat`（无 `fs_perm` 调用）与 `user/apps/sec_h0_probe.c` 的 `/h1_priv` 0700 夹具。下一步：在 H6 审计中给 `sys_stat/sys_newfstatat` 路径分支接入仅目录穿越判定，并补 uid=1000 的 `stat(/h1_priv/file)` 负向探针。

## 2026-12-22 已关闭

- `OPEN-EXEC-01` **64 位 pre-desktop serial shell 连续两次 `exec` 用户程序时第二次复位（已修复）**：根因是 H0 `MAP_PHYS` 探针把物理页 `0x100000` 借映射进用户态后，`munmap`/进程退出路径把它当普通用户页调用 `pmm64_free_page()`，污染 PMM 位图；下一次 `exec` 分配新 PML4 得到 `CR3=0x0000000000100000`，内核被覆盖复位。修复：`vmm64.c` 新增 PTE 软件位 `PAGE_BORROWED (1ULL << 11)`，`fs_mm_sys.c` 的 `MAP_PHYS`（含 `/dev/fb0` 复用）打 `0x800` 标记并在 `munmap`/`MAP_FIXED` 替换/`mremap` 收缩/释放时跳过归还物理页，`user_aspace64.c` 在 fork 继承与销毁清理路径同样跳过释放借用页，`vmm64_swap_out()` 拒绝换出。H0 门禁改为单次 QEMU 启动内顺序执行三个探针并加入 `seq_exec_no_reset` 回归判定；`H0-GATE: PASS (baseline)`、G3 三段全 PASS。证据：修复前 `docs/status/evidence-h0-2026-12-22/serial-first-sequential-exec-reset.txt`，修复后 `docs/status/evidence-h0-2026-12-22/fix-exec01/`。边界：`MAP_PHYS` 本身仍允许用户映射物理地址（H0 仍为 `VULN`），能力闸门留待 H2。

## 2026-12-18 网络栈已知边界（不阻塞当前主线，见 `NET64_STACK_2026-12-18.md`）

- IPv6 未实现 DHCPv6 / DAD / MLDv2 report / ICMPv6 Redirect / IPsec ESP；分片重组上限 1600 字节（IPv4 为 1500）。
- DNS 仅 IPv4 UDP 的 A 记录；AAAA/CNAME/PTR/TXT/MX/NS/SRV、TCP fallback、TTL 缓存未实现。
- HTTPS 仍为 TLS1.2 RSA-AES128-GCM GET；无 TLS1.3/ECDHE/ECDSA/ChaCha20/ALPN/会话恢复，HTTPS POST/HEAD 不支持。
- DHCPv4 仅实测首次获取；T1/T2/REBIND/到期/RELEASE 未做运行验收，RELEASE 未接关机流程。
- `g_tcp_lock` 内调用 `ipv6_send_ex/net64_poll` 有理论重入风险；`ifconfig` 显示 `15.2.0.10` 与实际 DHCP `10.0.2.15` 不一致未查。

## 2026-12-17 关闭

- `OPEN-M2-08-02` **ATA PIO 错误锁存导致重建镜像后偶发 `/bin/dash` 加载 libc 失败**：x201/x203/x206 的 `ret=0xFFFFFFFFFFFFFFFF` 连锁根因是 `ide_wait_idle()` 在新命令前看到锁存的 ERR/DF 就返回 `-2`，从不写 Command 寄存器刷新错误位，一次瞬态错误把后续所有块读永久卡死。修复：`ide_wait_idle()` 只等 BSY/DRQ，读/写失败打印 `step/st/err` 并做 SRST 软复位、读路径自动重试一次；端口 I/O 补 `"memory"` clobber。确定性自检 `st=0x41 err=0x4 → 软复位 rc=0 → 锁存 ERR 后公共读 rc=0 pass=1`；20/20 冷启动通过（均完成事件写盘与 Xorg exec，无 IDE 错误）。证据 `docs/status/evidence-p0-1-ide-recovery/`。边界：原始首次瞬态错误未再复现；若再现，串口保留 `[IDE64] read fail` 与 reset retry 行。

## 2026-12-14 新增（M1 第二轮）

- `M1-01` **TCP 回环 echo 收不到**（已关闭）：根因是探针自身——服务线程读完
  `ping` 后没有回写，诊断打印删改时把 echo `write` 丢掉；内核的 socket 收发与
  accept 链路正常。补回回写后 `[M1:sock] unix=PASS tcp=PASS RESULT: PASS`。
  同时保留一项内核硬化：`uthread_timer_tick` 遇到 IRQ 帧 `cs` 的 CPL=0（syscall/hlt
  等待中）直接返回，不把内核态 RIP/RSP 存进用户线程槽，避免后续 `ut_restore`
  sysret 到内核地址或按内核栈 RSP 认错线程。
- `M1-03` **`/proc` 未建**（已关闭，最小集）：新增 `kernel/arch/x86_64/proc64.c`，
  提供 `/proc/cpuinfo`、`/proc/self/maps`、`/proc/self/stat`、`/proc/uptime` 四个只读伪文件；
  `fs_do_open` 直接给伪文件分配 fd，`sys_read` 按 offset 生成内容。
  `[M1:proc] RESULT: PASS`。边界：没有 `/proc/<pid>/`、没有目录枚举、没有进程表；
  `self/maps` 只列当前线程 text/stack/heap 三段。
- `M1-02` **fork 子进程 #GP**（已关闭）：根因不是 fork 快照，而是 **COW 后没刷 TLB**。
  `uaspace_fork_copy()` 把父子 PTE 都清 `W` 并打 COW 标记，但父进程 TLB 里仍是旧的可写
  映射；fork 返回后父进程继续写栈时直接写穿共享物理页，把子进程的 fork 快照（返回地址、
  局部变量）覆盖掉。子进程在 `_Fork` 的 `ret` 处弹出随机非规范地址 → `vector=0xD`。
  另一个缺口是 `cow_handle_fault()` 更新 PTE 后没有 `invlpg`，CPU 会用旧只读映射重放指令。
  修复：fork 复制完重载 CR3 刷整表；COW 处理完 `invlpg` 单页。另外 `sys_waitpid` 回填
  status 改为 Linux `wait(2)` 语义（正常退出码 `code<<8`，`>=128` 的 shell 信号码保持原样），
  glibc 的 `WIFEXITED/WEXITSTATUS` 才能正确判断。证据：`fork_test` 在 UP 与 SMP2 均
  `RESULT: PASS`（子进程 `child alive`、父进程 `wait status=0x700`），六探针与 `GATE64`
  （serial shell UP/SMP2 + desktop SMP2）全过。`user/apps/linux_m1/fork_test.c` 已进打包列表。
- `M1-04` **未知 syscall 静默返 0**（已关闭）：删除 `compat_gate_lenient_unknown()`
  的“全部返回 0”策略，越界号与未实现表项统一返回 `-ENOSYS`，并做一次去重日志
  `[SYSCALL64] ENOSYS: n`。理由：假成功对“创建/映射/打开”类调用是灾难（clone3 就是
  假成功后把 glibc 当成子线程、在父线程栈上跑 `start_thread` 炸栈）；ENOSYS 能让
  glibc 走自己的 fallback。当前启动路径实测没有命中任何 ENOSYS：glibc hello、
  六个 M1 探针、`GATE64`（serial shell UP/SMP2 + desktop SMP2）全过。
- `M1-06` **32 位 Linux 动态 ELF（已关闭）**：IA32 兼容层打通，`hello32.elf`（i386
  glibc PIE）真实 QEMU 运行输出 `[M1:hello32] Hello, 32-bit Linux! sizeof(long)=4`，
  退出码 0。落地链路：ELF32 解析/偏置铺段（`elf32.c`/`uproc_loader32.c`）→ GDT
  compat code/data（`0x28/0x30`，TSS 后移到 `0x38`）→ `user_enter32` 以 `iretq`
  进 ring3 → IDT `0x80` DPL3 门 → `int80_entry` 按长模式 40 字节帧消费 → i386 号表
  翻译（`int80_32.c`）→ 32 位 SysV 初始栈（`user_stack32.c`）。`set_thread_area`
  必须写 `MSR_KERNEL_GS_BASE`（`int80_entry` 已 `swapgs`），TLS 描述符 base 要带
  `base[31:24]<<56`，否则 `%gs:0x8` 取到 0x1048 触发 #PF。
  **根因记录**：曾在 `set_thread_area` 后跳到 `0xC001C810`（未映射取指）。该地址
  = `0xC0000000 + ld.so 的 __kernel_vsyscall 偏移 0x1C810`，即 ld.so 把自身基址
  算成了 `0xC0000000`。加载器在 ELF32 里预应用 `R_386_RELATIVE`，ld.so 启动时又按
  `l_addr` 加了一次，`0x60000000 + 0x60000000 = 0xC0000000`。修复：带
  `PT_INTERP` 的 ELF32 完全交给 ld.so 重定位，加载器不再提前加基址。
  边界：i386 `statx(383)` 仍未实现（返 `ENOSYS`，glibc 回退 `fstatat64`）；
  `clock_gettime`/`clock_gettime64`/`getrandom`/`ugetrlimit` 已在后续提交补齐。
- `M1-05` **阻塞 `accept`（已关闭）**：`sys_accept` 不再直接返 `EAGAIN`。没有待接受
  连接时把当前线程 `process64_yield()` 切走，等对端 `connect` 或同进程其他线程跑起来
  再重试；不在内核态 `sti;hlt`，避免时钟 IRQ 在 syscall 栈存帧、多线程按内核 RSP 认错
  线程（M1-01 的老问题）。`m1_sock_test.elf` 在 SMP2 实测 `unix=PASS tcp=PASS`。
- 32 位补齐：i386 `ugetrlimit(191)`、`clock_gettime(265)`、`clock_gettime64(403)`、
  `getrandom(355)` 已映射；`hello32` 复测只剩 `statx(383)` 未实现（回退 `fstatat64`，
  不影响运行）。


## 2026-12-14 M2 进行中

- `M2-01` **Linux fbdev `/dev/fb0`（已关闭）**：32 位 raw 探针走 Linux ABI
  `open("/dev/fb0") → FBIOGET_VSCREENINFO(0x4600)/FBIOGET_FSCREENINFO(0x4602)
  → mmap2(MAP_SHARED)`，实测 `1024x768 bpp=32 pitch=0x1000 smem=0xfd000000`、
  `mmap=0x64000000`；QEMU screendump 采样上半屏 `(255,0,0)`、下半屏 `(0,255,0)`。
  mmap 时取前台所有权，内核合成器停止提交。当时 `FBIOPUT_VSCREENINFO` 是 no-op，
  已在 `M2-03` 换成真切换；`FBIOPAN_DISPLAY` 仍是 no-op（单缓冲，不需要翻页）。
- `M2-02` **SDL 1.2 fbcon（已关闭）**：动态库路线在本内核 ld.so 上不可行（verneed
  版本记录 / `_dl_check_map_versions` 断言）；改为**不依赖 glibc 的 raw SDL**：源码重编
  fbcon-only 静态 `libSDL.a`，`rawlibc.c` 提供 SDL 所需 libc 符号，`fb32_sys.S` 走裸
  `int 0x80`。真实 QEMU 中 `SDL_VideoInit("fbcon")` 成功、`SDL_SetVideoMode(640,480,32)`
  成功、`SDL_FillRect`+`SDL_Flip` 把 640×480 橙色帧写进 `/dev/fb0`；证据
  `docs/status/evidence-m2-02-sdlfb/`。关键根因：`fb_fix_screeninfo.line_length` 的
  i386 偏移是 44、x86_64 是 48，内核原按 52 写，SDL 读到 0 导致 video surface
  `pitch=0`、`SDL_Flip` 只写左上角一个像素；改为同时写 44/48 后整帧落屏。

- `M2-03` **fbdev 运行时改模式（已关闭）**：`FBIOPUT_VSCREENINFO` 接
  `gfx64_fb_mode_set()` → `gfx64_dispi_try_mode()` 真切换（32bpp，320–4096×200–2304），
  成功后更新 `gfx_pitch/width/height` 与 `gfx64_fb_desc()`，退出时
  `gfx64_fb_mode_restore()` 切回桌面模式。QEMU 实测 `[GFX64] Mode set: 0x280x0x1E0`，
  screendump 640×480 整屏 `(255,128,0)` 无黑边；退出后回 1024×768。
  过程中修掉三个真缺陷：
  1. `bits_per_pixel` 偏移错：只拷 3 个 `u32` 时 `want[2]` 是 `xres_virtual`，
     SDL 请求 640×480 被算成 bpp=640 → `EINVAL`。bpp 在偏移 24（第 7 个 u32）。
  2. `FB_ACTIVATE_TEST` 被当真切换：SDL 1.2 的 `FB_CheckMode` 用
     `activate=2` 连试 1600×1200…320×200 一串模式，内核每次都真切，最后停在
     1600×1200，写 `0xFD300000` 越出 3MB LFB 映射 → PANIC-0E。`activate` 在
     偏移 84，TEST 现在只校验参数。
  3. 切到更大模式时 LFB 没补页表：新增 `gfx64_lfb_map_cover()` 按新几何追加
     显存页（`g_lfb_map_bytes` 记已覆盖范围）。
  另补：`mmap("/dev/fb0")` 首次接管与切模式后都整屏清黑，消掉上一帧桌面残影。
  证据 `docs/status/evidence-m2-03-mode/`。
- `OPEN-FB-01` **无 bochs dispi 时无法全屏**：真机没有 dispi，`gfx64_dispi_try_mode()`
  返回 -1 → ioctl `EINVAL` → SDL 认为模式设置失败。路线里的“居中 + 黑边”兜底还没做。
- `OPEN-FB-02` **退出全屏后桌面重绘未复测**：桌面 16ms 主循环无条件重画，设计上会
  自愈；但 M2-03 的自动化会话停在 pre-desktop shell（桌面主循环未启动），截图只能是
  黑屏。需要在桌面会话里跑一次 `m1_sdlfb_once.elf` 确认。
- `M2-04` **`/dev/input/*` 设备节点（内核部分已通过）**：`event0`/`event1`/`mice` 三个节点
  可用，`EVIOCGNAME`/`EVIOCGBIT(0)` 正确，`EV_KEY code=30`、`EV_REL value=40`、
  `mice 包 0x28 0x28 0xE2` 全部取到，探针 `[IN] RESULT: PASS`。修掉两个真缺陷：
  1. 鼠标是纯轮询驱动，`ps2mouse_poll()` 只在桌面主循环里被调 → 预桌面 shell 永远没鼠标
     事件。改为读设备时自泵（`inputdev64_read()` 在锁外调 `keyboard64_poll()`/`ps2mouse_poll()`）。
  2. raw 路径没有 `fcntl` 符号，探针链接失败；补 `c_fcntl` + `fcntl` 包装。
  仍差 **SDL 层验收**（`KEYDOWN`/`MOUSEMOTION`）：SDL 1.2 fbcon 的键盘走 `keyboard_fd`
  （`/dev/tty0`，要**原始扫描码**含 0x80 断码位）并用 `select()` 门控，鼠标走
  `/dev/input/mice`；`/dev/tty0` 的扫描码流与 `select()` 就绪判定还没接。
  证据 `docs/status/evidence-m2-04-input/`。
- ~~`OPEN-IN-02` **开机残留字节变成幽灵按键**~~ **（已解决 2026-12-15）**：根因是
  `kbd_raw` 环里残留 `0x61 / 0xfa / 0x41` 三个字节（`0x41`=F7 make、`0x61`=右 Ctrl、
  `0xfa`=键盘 ACK），而 SDL 1.2 fbcon 读的正是 `/dev/tty` 原始扫描码。修法：
  `keyboard64_flush_raw()` 在 `/dev/tty` open 时清环，`inputdev64_flush_backlog()`
  对 evdev 环做同样处理并抽干 8042 残留字节。证据
  `evidence-m2-05-gameprobe/serial_ghostkey_{diag,fixed}.txt`。
- `OPEN-IN-03` **HMP `mouse_move` 在 `-display none` 下无效**：headless 没有当前图形控制台，
  必须用 QMP `input-send-event` 注入相对位移/按钮。属测试基建，记在这里避免下次再踩。
- `OPEN-FB-03` **SMP 切模式竞态**：`g_gfx_lock` 只保护 `gfx64_set_mode` 内部，另一核
  若正处在 `present` 中，可能往新几何的屏上写一帧。当前靠“先抢前台再切”把窗口压到
  一帧内，没有加栅栏。
## 2026-12-11 关闭

- `GFX32-BOOTMODE-DISPI` 32 位引导模式与 dispi 模式不一致（M70-5 过程中暴露）：`kernel.c` 只接受 32bpp 的 `0x6000` 引导模式，stage2 按 EDID/请求选中 24bpp（如 1024×768×24）时被整条丢掉，`vbe_*` 为空；`kernel_init.c` 的 dispi 却已把硬件切到 1920×1080×32，`init_sequence` 再走 `vga_gfx_init()` 的 320×200×8 分支（`vbe_fb` 为空），`present` 按错 stride 提交，表现为整屏重复条纹。修复：`kernel.c` 接受 16/24/32bpp 引导模式（M70-4 后 present 已支持 32/24/16/8）；`kernel_init.c` 在 dispi 成功后调用 `gfx_set_vbe_info()` 把引导模式记录同步成 dispi 实际模式。实测 32 位 std（stage2 EDID 选中 1024×768×24）启动后 `[GFX-INIT] mode=1920x1080@32bpp`，桌面正常；证据 `docs/status/evidence-m70-5-edid-2026-12-11/shots/std32_desktop_after_edid.png`。

## 2026-12-10 关闭

- `GFX-16BPP` 16bpp 扫描输出黑屏（Limbo/`cirrus`）：`v0.68.0` 在 1024×768×16bpp 帧缓冲上桌面已经初始化、`present` 没有可用路径，屏幕停在引导器文本。根因是 `gfx64.c` 把 32bpp 当全局前提（`uint32_t` 指针 + `gfx_pitch/4` 步进，多处 `if (gfx_bpp != 32) return`）。修复对齐 Linux `simpledrm/fbdev`：后台缓冲/窗口 surface 固定 32bpp XRGB8888 紧排，`present`/`present_region` 经 `gfx64_blit_rect32()` 按扫描输出写 32bpp/RGB565/BGR888，只转脏区；`put_pixel`/`get_pixel`/`fill_rect`/blend/快照/清屏/早期文本/`display_mirror` 全部按目标格式分支；`fb_desc_t` 的 `pitch/bpp/format` 明确描述扫描输出，新增 `FB_DESC_FLAG_ACQUIRE_32BPP` 说明 `SYS_FB_ACQUIRE` 得到 32bpp 后台，结构仍 7 字段/32 字节；`gfx64_display_backend_selftest()` 在 16/24bpp 下比较显存原生字节与后台打包期望值。QEMU 6.2 实测 `cirrus` 1024×768×16 走到完整桌面（锁屏→登录→桌面），`[GFXDB] backend equivalence PASS bpp=0x10 lfb=0x37B19DC5 exp=0x37B19DC5`；`std` 1920×1080×32 与 `adb77ff` 基线同 RTC 逐像素 `diff bbox=None`；完整 `tools/gate.sh` `GATE: PASS`，`check_docs` 0 error。证据 `docs/status/evidence-m69-16bpp-2026-12-10/`。边界：24bpp 无 QEMU 模式可实测；`font64_draw_char()` 点阵兜底仍按 32bpp；Limbo 真机未实测，`CPU n270` 为 32 位无 long mode，必须改 `qemu64` 等 x86_64 模型；分辨率/EDID 策略归 M70。

## 2026-12-06 关闭

- `OPEN-06 residentd 用户态 daemon 服务化（子项）`：`residentd` 已注册为 `SERVICE_TYPE_DAEMON`、`SERVICE_START_BOOT_LATE`、`stub=0`、`restart_on_failure=1`；`service start` 在 AP 创建线程并 `hepu_exec("/bin/resident.elf")`，`status` 同时检查内核线程槽、`g_resident_user_alive` 与用户进程名，`stop` 跨核 kill owner CPU 上的用户 PID 后让线程自摘。SMP2 实测单次 start `active healthy pid=4`，stop 后 `inactive unknown pid=0` 且 shell 存活；SMP1 下 `service start` 明确 `code=-3` 且 shell 可用；`hepu gui` 场景下 BSP `logd`（PID 101，16 条事件，退出）与 AP resident tick 6..14 并发。同 boot 重启已修复：新地址空间建页表改用 `vmm64_map_page_local()` 跳过无意义的跨核 TLB shootdown（原路径每页等 IPI ACK，BSP 关中断时表现为卡住）；`sys_sleep` 在 hlt 醒来后检查 `kill_requested` 并走 `user_exit_to_kernel`，stop 按 PID 等槽位 active 清零，`services_stop` 传播 stop 失败。连续 5 次 start/stop/restart/stop PASS（pid 4→5，用户 PID 100 复用 slot 0）。2026-12-06 继续做崩溃自动恢复：用户 ELF 退出/被 kill 后 `residentd_entry` 无条件自摘、预桌面 shell 空闲分支跑 `services_monitor_poll()`、`restart_on_failure=1`；`recover` 探针 kill 100 后实测 `liveness lost` → 1 tick 退避 → 新线程 pid=5 → 重新 exec → tick，恢复后 active healthy，再 stop 到 inactive；recover 3/3、lifecycle 3/3 PASS。2026-12-06 继续打通 late boot 自动拉起：`SERVICE_START_BOOT_LATE` + `services_monitor_poll()` 首次空闲轮询调用 `services_start_boot_late()`，SMP2 下 `service list` 直接见 `services=7 active=7 healthy=2`、`residentd active healthy pid=4`，autostart 3/3；SMP1 保持 `INACTIVE`，manual start 仍 `-3`。同日补孤儿 ZOMBIE 回收：`parent_pid=0` 的 residentd 线程退出后先标 `running_on=-2`，调度器切走后由同核空闲/调度路径释放 64KB 内核栈与残留 page_table；`stress` 40 轮 start/stop 连续 2 次 PASS（pid 5..45，超过 32 槽未耗尽，`No free process slot` 0 次，`ps` 无 residentd）。`gate64` PASS、`gate_p15` PASS、32 位 `make` exit 0、`check_docs` warns=0 errors=0。2026-12-06 继续补持久化启停配置：启用状态与默认启动策略写入 `/cfg/services.conf`，`/cfg` 挂载后加载；residentd 禁用后重启不再 late boot，重新启用后恢复；BOOT 服务禁用会停掉自身及依赖者，启用后恢复。`persist`/`corrupt`/`bootsvc` 三种双重重启探针 PASS，配置损坏整份回退默认；`gate64`、`gate_p15`、32 位构建、`check_docs` 全 PASS。证据 `docs/status/evidence-open06-residentd-2026-12-06/`、`docs/status/evidence-open06-resident-restart-2026-12-06/`、`docs/status/evidence-open06-resident-recovery-2026-12-06/`、`docs/status/evidence-open06-resident-autostart-2026-12-06/`、`docs/status/evidence-open06-resident-reap-2026-12-06/`、`docs/status/evidence-open06-services-config-2026-12-06/`。边界：文件轮询是最小数据链路，不是通用 daemon；自动启动发生在 shell/桌面首次空闲轮询，不是任何 UI 之前；`service disable` 已立即停当前 active 实例及其依赖者，重启后配置加载继续阻止 disabled 服务及依赖者启动，早 BOOT 服务在加载点前会短暂启动；32 位尚未接 `/cfg` 持久化；healthy 只表示已建槽并切 CR3，不表示第一条用户指令已执行；崩溃恢复只验证第 1 次退避；`parent_pid=0` 的孤儿 ZOMBIE 已回收并做 40 轮×2 压测，fork 子进程僵尸仍走父进程 waitpid；CPU 密集不 sleep 的用户 daemon 仍依赖用户态 IRQ 截获，通用跨核终止未设计。 2026-12-06 继续打通文件请求/响应数据链路：`residentd` 从 ticker 升级为 `/data/resident.in` -> `/data/resident.out` 最小 daemon，支持 `ping`/`status`/`events`/`echo:<text>`，请求消费后删除，`/data/residentd.log` 追加 start/heartbeat/req；`resident_data_probe.py` PASS，覆盖 fresh boot、同 boot stop->start（pid 4->5，日志追加第二个 start）与 QEMU reset 后 P3 日志保留、late 自启、再次 ping；调试中定位 AP per-CPU 内核栈 16KB 溢出到相邻 `pmm64`，导致 `free_pages=0` 与 `Failed to allocate stack`，扩到 64KB 后修复；证据 `docs/status/evidence-open06-resident-data-2026-12-06/`。2026-12-06 继续补底层语义：`SYS_LSEEK SEEK_END` 对 ext2 路径返回真实 `i_size`，查询与偏移回写分两次持锁并在回写前复核 fd desc/path；`SYS_RENAME` 接 `ext2_64_rename`，相对路径按 cwd 归一化；residentd 日志改用 `SEEK_END` 追加，达到 8192B 先 `residentd.log -> residentd.log.1` 轮转（rename 失败退化为 unlink 当前日志），并新增 `logfill:<n>` 诊断命令；`meminfo` 括号页数改为字节/4096。`resident_data_probe.py` 新增 `logstat`/`logfill` 轮转断言，连续 3 次 PASS（实测 `log=215 old=-1` 到 `log=1733 old=8211`，`ls /data` 见 `residentd.log.1`），`resident_service_probe lifecycle`、`gate64`、`gate_p15`、32 位 `make -B -j4`、`check_docs` 全 PASS；证据 `docs/status/evidence-open06-resident-lseek-rotate-2026-12-06/`。边界：`SEEK_END` 只支持 ext2 路径，管道/设备节点/已 unlink fd 返回 -1；`rename` 只走 ext2，不更新 VFS 内存树；轮转只保留一代 `.1`，rename 失败会丢弃当前日志；日志仍无 fsync、并发/认证；`logfill` 仅诊断用；调试期 `logfill:120` 曾出现偶发单行写失败，`log_line` 改为每次从 append offset 重写整行、最多 3 次，去掉 `residentd` 每请求的串口打印后，run41–run50 连续 10 次 `fail=0`；但随后 run56 出现轮转 `.1` 未生成、run58 出现 `SYS_LSEEK(SEEK_END)` 瞬时失败，给 `ext2_64_stat_ino` 补事务锁后 run61–run65 仍有 run64 `logstat` 请求被吞。最终 `read_request()` 改为读失败不删除请求文件、响应等待放宽到 15s，run71–run80 连续 10 次 PASS（每次初始 `logstat log=215 old=-1`、`logfill:120 filled 120 fail=0 err=0`、轮转后 `log=1733 old=8211`），`lifecycle`、`gate64`、`gate_p15`、32 位 `make -B -j4`、`check_docs` 全 PASS（`docs/status/evidence-open06-resident-probe-harden-2026-12-06/`）。底层 ext2 偶发失败未完全归因，按残余风险保留。
- `OPEN-06 64 位常驻用户态调度可行性 spike（子项）`：在 `process64_full.c` 增加 `resident64_spawn()`，用 `process64_create_suspended("residentd", ...)` 建 AP 专属内核线程，`set_parent_pid(0)` 防止入队改回发起核，`set_affinity(ap)` 后显式入队；线程入口 `hepu_exec("/bin/resident.elf")`，用户 ELF 每秒打印 tick 且不退出。SMP2 实测 `residentd pid=4 cpu=1`、用户 PID=100，shell 立即回提示符；随后 `hepu gui` 桌面输出 `[DESKTOP64] Desktop running with mouse support`、`gui active healthy`，同时 `[RESIDENT] tick 6/8/10/12/14` 持续输出。SMP1 明确 `refused: single CPU (no AP)` 且 shell 仍可用。`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）、`gate_p15`、32 位 `make`、`check_docs` 均通过。证据 `docs/status/evidence-open06-resident-2026-12-06/`。边界：当时 `g_current_user_proc`/`g_user_in_user_mode`/`g_user_saved_*` 与 `uproc_exec_stack` 仍是全局单例，只允许一个用户态上下文；`resident` 是调试命令，不是服务，无自动启动/停止/崩溃恢复；AP 线程被 `hepu_exec` 独占，未验证 fork/clone/信号/真实 daemon 数据链路。2026-12-06 已把这些返回现场按核拆分并验证 AP `resident` 与 BSP `logd` 并发，见 `docs/status/evidence-open06-percpu-2026-12-06/`；该调试命令随后已收敛为 residentd 服务，见本日 `OPEN-06 residentd 用户态 daemon 服务化（子项）`。
- `OPEN-06 gui 条件桌面后端（子项）`：`gui` 在 `services_start_boot()` 时（桌面尚未初始化）仍登记为 STUB；`desktop64_run()` 进入事件循环前设置 `g_gui64_running`/`g_gui64_heartbeat` 并调用 `services_gui_refresh()`，只有 `desktop64_gui_ready()` 为真才去掉 STUB、挂 `svc_gui_status()`、置 `HEALTHY`，描述改为 `Hepu Desktop compositor (kernel desktop, no daemon)`；主循环每轮递增 heartbeat。预桌面 shell 实测 `gui active stub`；SMP2 与 SMP1 桌面实测 `[SERVICES] gui active healthy`。`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）、`gate_p15` 与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-gui-2026-12-06/`。边界：只证明事件循环已进入且心跳推进过一次，没有独立看门狗判断桌面冻结；不是用户态 daemon（`pid=0`）。

## 2026-12-05 关闭

- `OPEN-06 network 条件真实后端（子项）`：`network` 启动时（`services_start_boot()` 早于 PCI/NIC 枚举）仍登记为 STUB；e1000/RTL8139 初始化完成后 `services_network_refresh()` 仅在 `e1000_available()` 或 `rtl8139_available()` 为真时去掉 STUB、挂 `svc_network_status()`、置 `HEALTHY`，描述改为 `E1000/RTL8139 network backend (kernel device, no daemon)`；无网卡保持 STUB 并输出 `network backend absent, keep stub`。QEMU e1000 与 rtl8139 两配置实测均 `network active healthy`、`services=6 active=6 healthy=2`；`none` 对照 `network active stub`、`healthy=1`。`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-network-2026-12-05/`。边界：只验证控制器初始化与静态 IP 配置，不验证链路 up/DHCP/DNS/TCP 收发；不是用户态 daemon（`pid=0`）。
- `OPEN-06 audio 条件真实后端（子项）`：`audio` 启动时因 PCI/AC97 尚未枚举只能是 STUB；`ac97_init()` 后 `services_audio_refresh()` 仅在 AC97 真实存在时把 audio 置为非 STUB、health=`HEALTHY`，并挂 `svc_audio_status()` 做设备就绪检查。QEMU `-device AC97` 实测 `audio active healthy`、`services=6 active=6 healthy=2`；无设备对照仍 `audio active stub`、`healthy=1`。`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-audio-2026-12-05/`。边界：只验证 AC97 控制器初始化，不验证播放/录音/DMA；不是用户态 daemon。
- `OPEN-06 heartbeat 服务化（子项）`：把已在运行的 `kbeat` 内核线程登记为 `heartbeat` 非 STUB 服务，`service status/list` 显示 `pid=1`、`healthy`；`services_monitor_tick` 对 ACTIVE、非 STUB、带 `status_func` 的服务做进程槽存活检测，丢失时置 `FAILED` 并记 `SVC_EV_LIVENESS_LOST` 事件。P1-5 实测 `services=6 active=6 healthy=1`；在无 AC97、无 NIC 的默认 P1-5 预桌面/文本路径下其余四项内置仍是 `stub`（AC97 环境 audio、NIC 环境 network、桌面环境 gui 可升级，见 `evidence-open06-audio-2026-12-05`、`evidence-open06-network-2026-12-05` 与 `evidence-open06-gui-2026-12-06`）；`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-heartbeat-2026-12-05/`。边界：不是用户态 daemon，无自动崩溃恢复；实测 `kill kbeat` 后 `sleep` 不再返回，故关闭监控路径自动重建，只保留显式 `service start heartbeat`。
- `OPEN-08 多用户/组账户库`：新增 `/users.conf`、`/groups.conf` 持久化注册表，`useradd <name> <password> [group]`、`userdel`、`groupadd`、`groupdel`、`users`、`groups`、`usercheck` 接入 64 位 shell；P1-5 实测重启后 `alice/bob` 与 `staff` 保留，重复用户名/错误密码/有成员组删除均明确拒绝，host `e2fsck` clean。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-open08-accounts-2026-12-05/`。M67 已把账户库接入 64 位图形登录：登录页列出机主与 `/users.conf` 附加账户，Tab/点击用户名切换，机主走 `auth64`、附加账户走 `accounts64_authenticate()`；新增只驻留内存的 `auth64_session_*` 会话覆盖层，注销清回机主。边界：仍是同一个桌面会话，不保留前一账户窗口/进程，不是并发多会话；32 位桌面保持单机主；密码 hash 无 salt，shell 参数会出现在串口历史；整文件 rewrite 无 rename 原子替换。证据 `docs/status/evidence-m67-open08-2026-12-09/`。

- `OPEN-08 64 位 fsck --fix 安全子集`：64 位 `fsck --fix` 不再空转，按块位图/inode 位图重算超级块 `s_free_blocks_count`/`s_free_inodes_count` 并写回；只修计数漂移，不移动/删除数据块或 inode。P1-5 驱动故意把 P1 的空闲块计数改大 13，客户机执行后输出 `corrected superblock free counts`，`[FSCK] RESULT: CLEAN`，`/cfg`、`/data` 文件仍可读，host `e2fsck -fn` 对 P1 切片 clean。证据 `docs/status/evidence-p15-cfg-data-2026-12-05/raw/fsck-fix.txt`、`raw/e2fsck-fsckfix-p1.txt`。M67 追加安全修复子集：目录项非法 `rec_len` 收敛到块尾、越界/未分配 inode 的目录项清 inode、零块孤儿 inode 回收；带数据块/间接块的孤儿 inode 只计 `skipped_orphans` 不自动释放。QEMU 注入 `rec_len=4` 与零块孤儿后 `fsck --fix` 修复、`cat` 原文件仍可读、host `e2fsck -fn` clean。边界：仍不重建目录、不修间接块指针、无块引用图，不是 e2fsck 等价物；带数据块孤儿需人工处理。证据 `docs/status/evidence-m67-open08-2026-12-09/`。

- `OPEN-08 内核内 mkfs（子项）`：64 位 shell `mkfs hd0p4` 可格式化非启动 P4（5000 扇区），格式化后挂载、写入 `P4_MKFS_OK`、host `e2fsck` clean；P1/P2/P3 与已挂载槽位明确拒绝。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-open08-mkfs-2026-12-05/`。边界：只开放 P4；无交互确认；失败注入未做。

- `OPEN-08 第二 ext2 实例 + 64 位 busy（子项）`：VFS ext2 后端改为 `translate=0`，新增 `vfs64_mount_ext2_slot()` 与 ext2 “挂载前缀 -> 槽位”别名表，P2/P3/P4 可分别用槽 1/2/3 挂到任意目录；`syscall64_fd_path_busy()` 扫描全部 fd 表，`sys_umount(2)` 与 shell `umount` 在路径被打开时返回 `EBUSY`。实测 `vfs_test64` 25 项全 PASS（含持 fd 时 `umount=-16`、关闭后 `=0`），shell 可挂 `hd0p2`/`hd0p3` 并读写，P1-5 全链路和 host `e2fsck` 仍 clean，完整 `gate64` 一次 PASS（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）。证据 `docs/status/evidence-open08-multi-ext2-2026-12-05/`。边界：本条写作时仍余 `fsck --fix` 的 inode/目录自动修复、图形登录两项；两项已由 M67 `85c1384` 关闭，仍是单会话账户切换，不是并发多会话。alias 表 SMP2 并发压力未做。

- `P1-5 KUnit64`：64 位 KUnit 已接入 `tools/gate64.sh`。`ktest` 注册 `syscall` 10、`fs` 7、`time & timer` 13、`socket` 3，加共享 `string/math/bitops` 15，共 48 条；`shell-up` 串口 `[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0`。`ktest` 放在 `wait4_test` 之后、用户 shell 之前，避免其 socket/heap 活动改变 `swap_test` 扫描前提。最终镜像连续 3 次完整 gate 均为 `GATE64: PASS`（UP/SMP2 shell + SMP2 desktop）。证据 `docs/status/evidence-kunit64-2026-12-05/`。

- `P1-5 /cfg /data 目标盘`：四分区目标盘首次启动 P2/P3 自动 mkfs 成功，`/cfg`、`/data` 自动挂载；`mkdir`、直接 `write` 新建文件、`cat`、`stat` 全部通过，同镜像重启后 `/cfg` 保留、`/data` 可写。host `e2fsck -fn` 对 create 后与重启后的 P2/P3 切片均 clean。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-p15-cfg-data-2026-12-05/`。边界：手工 MBR 分区，不是 installer（OPEN-04）路径；仍不覆盖 OPEN-08 的 fsck inode/目录修复与图形登录。

- `P1-4 swap` 单扇区写丢失：`swap_test` 曾在 600 页校验出现 `q511=0`，磁盘槽位内容同样缺最后一扇区。根因是 IDE PIO 写完最后扇区只等 `BSY=0` 就发 `FLUSH CACHE`（`DRQ` 未清时 FLUSH 可能被忽略），且 `ext2_64_write_file_offset_inner` 不检查 `ext2_write_block` 返回值，块没落盘仍向 swap 报成功并释放物理页。修复：`ide64.c` 增加 `BSY=0 && DRQ=0` 完成等待（读写单/多扇区均覆盖）；`ext2_write_block_inner`/`ext2_read_block_inner` 整块重试 3 次；文件偏移写路径传播数据块与 inode 写失败，`vmm64_swap_out` 不再错误释放页。修复后单独 SMP2 swap 探针 30/30 PASS，最终镜像连续 3 次完整 gate PASS。证据同上目录的 `swap-probe-30x.log` 与三次 gate 串口。
- `SEC-02 / gate64` shell SMP2 `fork_sig` 回归：`fork_sig_test` 在 SMP2 下超时，根因是 QEMU 6.2 TCG 的 `sysret` 后首条用户指令定时器中断/`iret` 不回用户态窗口、SMP2 全局 syscall 返回快照被另一核覆盖、direct wait 的 `gs:0x00` 残留子进程栈顶。修复为 per-CPU 返回 RIP/RFLAGS/kstack（GS:0x18/0x20/0x28）、`sys_fork` 使用本核快照、hypervisor 下 fork 子进程首指令 IF=0 且首个 syscall 恢复 IF、kstack 校验失败时按 64KB 对齐反推修回 `gs:0x00`。`fork_sig_test` 标准 `0x40000000` 链接，`user/Makefile` 无改动；`tools/gate64.sh` 单次全量三段 PASS：`GATE64-SHELL smp=1`、`GATE64-SHELL smp=2`、`GATE64-DESKTOP smp=2`，最终 `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。证据 `docs/status/evidence-sec02-gate64-2026-12-05/`。边界：本项仅关闭 gate64 shell SMP2 回归；SEC-02 的 clone 跨核共享页表、每核运行队列、迁移/负载均衡仍未闭环。

## 2026-12-02 关闭

- `SYS-02` `rt_sigreturn` 用户现场恢复：已实现 `sa_restorer` 保存、用户栈 `hepu_sigframe64_t` 构造、`rt_sigreturn` 读回并恢复完整 GPR/RIP/RSP/RFLAGS；`sig_test` 在 UP 与 SMP2 均通过 64 位门禁。证据 `docs/status/evidence-p04b-signal-2026-12-02/`。
- `SYS-03` SMP2 同核阻塞 `wait4`：`sys_waitpid` 改为 BSP 直接切换（父内核栈复制到私有副本、`gs:0x00` 切到子进程内核栈，父进程阻塞挂起）+ 子进程已在 AP 时迁移/轮询；直切窗口内定时器与 `uthread` 让路，EOI 提前到调度前，AP idle 切回恢复 IF。`forktest` 与 `wait4_test` 在 UP/SMP2 文本 shell 均 PASS，SMP2 桌面 PASS。最终以 `tools/gate64.sh` 单次全量取证：`GATE64: PASS`（UP/SMP2 shell + SMP2 desktop），镜像 `/tmp/hepu64_p04b_v24.img`。证据 `docs/status/evidence-p04b-wait4-smp2-2026-12-02/`。
- `SYS-06` fork 子进程独立用户信号身份：子进程分配独立 `user_process` 槽与真实 PID，`getpid()` 子≠父；父→子 `SIGUSR1` 形成 pending 并投递到子 handler；`forktest`/`wait4_test`/`fork_sig` 在 UP 与 SMP2 shell 均 PASS，SMP2 桌面 PASS。单次全量 `GATE64: PASS`，镜像 `/tmp/hepu64_sys06_v14.img`。证据 `docs/status/evidence-p1-sys06-fork-sig-2026-12-02/`。
- `DYN-04` 动态 glibc 回归：根因是 `sys_openat()` 在 ring0 内误调用户侧 `sys_open()` wrapper，嵌套 `syscall` 二次 `swapgs` 后 `GS_BASE=0`，入口从 BIOS IVT 取到 `0xF000FF53F000FF53` 作栈，`push` 触发 `vector=0x8`。改为内核受理端 `fs_do_open()` 后，真实 QEMU 连续 3 次输出 `Hello, World!` 且退出码 0；`gui_test.py --scenario dyn` 返回 0；单次全量 `GATE64: PASS`。证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`。
- `TLS-E2E` TLS 1.2 完整握手证据：`TLS_E2E_SELFTEST=1` 测试构建在 QEMU e1000 + slirp 中对宿主 `openssl s_server` 完成证书链/SAN/信任锚校验、RSA 密钥交换、双向 Finished、AES-128-GCM 记录层，解出 `HTTP/1.0 200` 正文 1692 字节，串口 `[TLS-E2E] TLS1.2 端到端通过`。复跑入口 `tools/tls12_e2e.sh`，测试 CA 只走临时头；生产编译期锚仍为空，但已支持 `/cfg/tls-ca.der` 运行期装载。证据 `docs/status/evidence-p1-tls12-e2e-2026-12-02/`。
- `TLS-SESSION` 64 位 TLS 会话化与运行期 CA：`tls12_client.c` 拆出 `open/write/read/close` 不透明会话 API，`tls12_client_run` 改为兼容 HTTP 包装；`x509_clear_trusted_cas()` 修掉重复追加 CA 耗尽 16 槽的问题；编译期锚优先，否则从 `/cfg/tls-ca.der` 读单张 DER CA。`tools/tls12_e2e.sh` PASS（cipher=0x9c、正文 1686 字节、`[HTTP-E2E] status=200`）；空锚构建 + 793 字节 `/cfg/tls-ca.der` 运行期装载 PASS（正文 1694 字节）；默认 64 位构建与 `gate64.sh` PASS；32 位根 Makefile rc=0。2026-12-09 已在 session API 上接 `SYS_SYSLOG_TLS_SEND(242)` 与 64 位 `logd` 的 `tls` 配置：测试 CA SAN=IP:10.0.2.2、目标 `10.0.2.2:6514`，串口 `cipher=0x9c`、`已从 /cfg/tls-ca.der 装载信任锚 (801 字节)`、双向 Finished 通过，宿主服务端收到 `hepu-os logd` RFC5424 报文，`tools/logd_tls_e2e.sh` PASS。边界：242 是专用 syslog 发送，不是通用 `SYS_TLS_*`；单槽无并发；仅 TLS1.2 RSA-GCM；32 位仍无 TLS；主机名按目标 IP 校验，证书需 IP SAN/CN。证据 `docs/status/evidence-tls12-session-ca-2026-12-08/`、`docs/status/evidence-open05-tls-syslog-2026-12-09/`。
- `HTTPS` HTTPS GET 路由接线：`net64_http` 新增 `http_url_t`，支持 `http://`/`https://`/无 scheme、显式端口与默认 80/443；`http64_get_timeout` 的 `https` 分支调 `tls12_client_run`，返回解密后的原始响应供 `http64_get_status/body` 复用。HTTP/TLS 每次连接递增本地端口，修掉同一远程四元组二次 SYN-ACK 被旧 `FIN_WAIT` 吞掉的问题；非 443 的 TLS `Host` 带端口；shell 新增 `https <url>`。自检在直连 TLS GET 通过后再经 `http64_get_timeout("https://10.0.2.2:4433/")` 解出 `[HTTP-E2E] status=200 bytes=1690`；shell `https` 返回 `HTTP 200, 1644 bytes`；默认重建后全量 `GATE64: PASS`。边界：生产默认空信任锚、仅 TLS1.2 RSA-GCM、HTTPS POST 未支持、不跟随重定向/不拆 chunked。证据 `docs/status/evidence-p1-https-2026-12-02/`。
- `OPEN-04` 安装器 HEAD 双盘复跑：当前 HEAD + 本轮修复在 OVMF 双盘上完成五步安装（`INSTALL_DONE=True elapsed=29.0`），目标盘 P1 在首次独立启动前与源盘 P1 `cmp` 0 差异、SHA-256 相同；ESP 四文件逐一相同；P2/P3 为 ext2；拔掉源盘后目标盘独立启动进入 1920×1080 桌面并截图。改动后 `GATE64: PASS`。复跑入口 `tools/regress/open04_uefi_install.py`、`tools/regress/open04_standalone.py`。证据 `docs/status/evidence-p1-open04-install-2026-12-02/`。
- `SYS-01` 64 位 socket 组接线：`syscall64_full.c` 的 `socket/bind/listen/accept/connect/sendto/recvfrom/socketpair/getsockname/getpeername/shutdown/setsockopt/getsockopt` 全部由 ENOSYS 桩改为调用 `socket64_*`；`socket64.c` 重写为 32 槽本机 loopback，`socketpair` 参数改为 `uint64_t` 不再截断用户指针。`socket_test64` 在 `-smp 1/2` 均输出 `SYS-01: PASS`，覆盖 socketpair、`bind/listen/getsockname`、`connect/accept`、双向 echo；`dup_test` 的旧 `socket ENOSYS` 断言改为校验可返回 fd。全量 `tools/gate64.sh` 为 `GATE64: PASS`。证据 `docs/status/evidence-sys01-socket64-2026-12-02/`。
- `SYS-04a` POSIX 高频语义：`copy_user_path` 成为唯一的用户路径入口，按 `MAX_FD_TABLES` 每进程槽位 cwd 拼接相对路径并归一化 `.`/`..`/重复斜杠；`sys_chdir` 校验目录后写 cwd，`sys_getcwd` 返回真实 cwd；`fcntl` 的 `F_GETFD/F_SETFD` 保存 `FD_CLOEXEC`，`F_GETFL/F_SETFL` 保存 `O_NONBLOCK`；fd 表项新增 `desc`，`dup/dup2/dup3/F_DUPFD` 共享 `open_desc_t.offset` 并带引用计数。`dup_test` 新增共享 offset、相对路径 `open("hello.elf")`、`chdir ..`、`ENOTDIR/ENOENT` 断言，UP/SMP2 均 `[DUP] RESULT: PASS`；全量 `GATE64: PASS`。证据 `docs/status/evidence-sys04a-posix-2026-12-02/`。
- `VFS open/mount` 64 位 VFS 节点与挂载：`SYS_MOUNT/SYS_UMOUNT` 已进 dispatch；`vfs64_mount_alias` 在锁内注册带前缀翻译的挂载，lookup/create/iterate/stat/unlink/mkdir/rmdir 统一按最长前缀翻译；`sys_mount` 只接受 boot ext2、空 flag 或 `MS_MGC_VAL`，错误码 `ENOENT/ENOTDIR/ENODEV/EBUSY/EINVAL` 明确；`sys_umount` 拒绝内置根/`/dev`。`vfs_test64` 覆盖 ENOENT 不分配 fd、`/dev/vfsdemo` 节点 open/read/close、别名绝对/相对读、umount 后消失；UP/SMP2 均 `[VFS] RESULT: PASS`，全量 `GATE64: PASS`。边界：单 ext2 实例、无 `MS_RDONLY`；`fsck` 已报坏块指针但只读不修复。证据 `docs/status/evidence-vfs-open-mount-2026-12-02/`。
- `DOC-03` OVERVIEW 逐条证据挂接：`docs/status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md` 已把每个 ✅ 对到 64 位串口/截图/门禁/安装日志；无 64 位运行证据的自动扩展、三区制挂载、RTL8139、AHCI、AC97、EHCI、XHCI、USB HID、2.4G、SMEP、SMAP、brk NX、CSPRNG、PS/2 鼠标、系统设置（部分）、mbrtool、hello_linux 已降 ⚠️；同时修正 `3.1` DYN-04 过期 double fault 叙述与 `5.4` TLS “E2E 未保留” 过期叙述。64 位串口基线 `docs/status/evidence-doc03-overview-audit-2026-12-02/`。
- `SYS-05` 32 位运行时/桌面回归：`tools/gate.sh` 整体 `GATE: PASS`（32/64 构建 0 error、VFS 跨启动、p3-security 2/2/0、KUnit 连续 3 次 ALL PASS）；`desktop32_direct.sh` 直启 1920×1080 全屏非黑 `2073600/2073600`，截图含正确日期与 UTC 时钟。证据 `docs/status/evidence-p04c-gate32-2026-12-02/`。锁屏未单独截图。

> 2026-12-13 路线重排：执行顺序以 `ROADMAP.md` 的 `R0–R5` / `M0–M6` 为准；本表只保留开放边界，不按本表编号排序。

## P0 当前阻塞

当前无 P0 阻塞。原 `P0-5` 蓝牙已于 2026-12-13 按用户决定降为 `P3-11`；`SWAP-01` 已于 2026-12-09 关闭。

## P1 功能 / 验证缺口

> 2026-12-02 的历史执行顺序保留；2026-12-13 起以 `ROADMAP` 的 `R0–R5` 为准，本表只保留逐项边界，不按本表编号排序。

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| SYS-04b | **POSIX 长尾：7 项已接线（含只读/部分边界），3 项仍明确 ENOSYS** | 2026-12-03 已关闭 `link/readlink`（ext2_64 硬链接 + 快速符号链接）、`mlock`（逐页映射校验 + P1-4 每页 `PAGE_LOCKED` 锁定位，换出扫描跳过锁定页）、`madvise`（NORMAL/RANDOM/SEQUENTIAL/WILLNEED，DONTNEED 明确 EINVAL）、`sigprocmask`（进程屏蔽字 + fork 继承）、`prlimit64`（只读真实容量，写限制 EPERM）。2026-12-05 已接 `mremap`：原地收缩回收尾部页；增长必须带 `MREMAP_MAYMOVE`，先建新匿名区再逐页复制，权限沿用旧区第一页；`MREMAP_FIXED` 目标必须未映射。2026-12-05 已接 `sa_mask`：handler 期间叠加 `sa_mask` 与当前信号，帧内保存旧屏蔽字，`rt_sigreturn` 恢复。仍开放：`vfork/set_robust_list/rseq` 明确 ENOSYS；`readlink` 慢速链接未实现；`mlock` 仍无 `munlock`/每页锁计数 | 后续按真实使用场景补剩余三项；`mremap` 不保留文件关联、增长不做原地扩张、`MREMAP_DONTUNMAP` 未实现；P1-4 已用锁定位避免锁定页换出；`munlock` 与锁计数仍开放；不要用 `return 0` 冒充成功。证据 `docs/status/evidence-p1-sys04b-2026-12-03/`、`docs/status/evidence-sys04b-mremap-2026-12-05/` 与 `docs/status/evidence-sys04b-sa-mask-2026-12-05/` 与 `docs/status/evidence-p1-4-swap-2026-12-05/`，UP/SMP2 均 PASS、`GATE64: PASS` |
| OPEN-02 | **USB 写路径残余边界** | 32 位主路径、64 位步长抽样、全盘逐扇区读已闭环；**写中途掉电/部分写原子性、e2fsck 文件级一致性、STALL/NAK 注入恢复、真机 U 盘未测** | 保持“已读未写死”口径；需要掉电夹具与真机才能关闭；证据 `docs/status/evidence-open02-*-2026-11-27/` |
| OPEN-05 | **事件日志外围未闭环** | 64 位 logd 与 32 位 logd32 均已落地；32 位已验证 256 条全量追加、启动清游标、同盘二次启动无漏事件；32 位 6s 周期节拍已接（shell/键盘空闲按 PIT 秒 `hepu_exec` logd32，仅 ext2 就绪，60s 8 次/180s 28 次），掉电尾部半行补 `\n` 修复（预置无换行尾实测 `repair=1`）；2026-12-06 补容量淘汰缺口标记：32 位 `SYS_EVENT_LOG_PULL cmd=2` 回写环 oldest/newest，`logd32` 发现盘上游标落后超过 256 条时先写 `# lost <n> seq <a>-<b> newest <c>`，再从仍可读的最旧条目继续，探针 `logd-gap` 实测 `lost=341`、日志 `# lost 341 seq 2-342 newest 598` 后接 256 条 343..598、`.cursor=598`；2026-12-07 补日志尾部游标恢复：`logd32` 读完 `.cursor` 后扫描当日日志尾部，若最后一条事件 seq 大于游标则抬到该 seq，避免掉电后游标晚写把整批重复追加；正常 boot 探针 `cursor=1 newest=298` 恢复为 `from=298 consumed=0 recover=298`，gap 探针 `cursor=1 newest=598` 恢复为 `from=598 consumed=1 bytes=72 recover=598 after=599`、`.cursor=599`。2026-12-07 补 32 位远程 syslog：`logd32` 读取可选 `/var/log/hepu/syslog.conf`（格式 `a.b.c.d port`），每条事件用 `SYS_SYSLOG_SEND(240)` 发一条 UDP `<PRI>`+日志行；内核侧短命 `udp_socket/udp_sendto`，首条失败即关闭本轮远端发送，本地落盘不受影响；QEMU socket 后端 + `net_sim` 实测 `remote=1/0`，采集端收到 `5514->514 <14>00000600 ... remote syslog probe`。常驻 daemon/崩溃恢复仍未闭环；append+cursor 原子性已于 2026-12-09 出结论：不是物理单事务，日志文件是提交记录、cursor 是派生检查点，语义 at-least-once、重复窗口≤最后一批；`8fec1fb` 把 cursor 改为 tmp+rename 两阶段写，尾部恢复只认换行完整行；详见 `docs/design/OPEN05_LOG_ATOMICITY_DECISION.md`；缺口后的历史恢复在 2026-12-08 补齐；远程 syslog 的持久重试队列在 2026-12-08 补齐；64 位 logd 已接同一 `/var/log/hepu/syslog.conf` 与 `SYS_SYSLOG_SEND(240)`，经 `udp64_send`/e1000 发 UDP，QEMU socket + `net_sim` 实测 `remote=1/0`、采集端收到 `5514->514 <14>00000023 ...`、盘上 `.cursor=23`。2026-12-07 补 64 位 logd 尾部保护：启动无条件清 `.cursor`；`SYS_FSYNC(234)` 接线（64 位写穿 + IDE FLUSH，幂等屏障）；`O_TRUNC` 先删旧 inode 再 create，避免短内容留旧尾；`recover_cursor_from_log` 从日志尾部抬游标；QEMU 正常 `read=0 recover=0 remote=1/0`，恢复探针 `read=1 recover=600 consumed=0`，截断探针 `.cursor=21` 仅 2 字节；`GATE64: PASS`。2026-12-08 补 64 位两阶段日志提交：`logd` 先写 `tmp` 并 `fsync`，再 `current -> .old`、`tmp -> current`、删 `.old`；启动先 `atomic_log_recover()`，current 缺失时从 `.old`/`.tmp` 恢复完整副本。探针 `logd-atomic`/`logd-atomic-tmp` 均 `recover=600 consumed=0`，盘上 current 98 B 为伪造副本、旧路径清空；正常提交 1352 B、`.cursor=16`。桌面触发改为每 6s 无条件执行，logd 空轮静默、失败非 0 下一周期自然重试；64 位桌面 32s 实测 6 次 tick。修正非共享 `ext2_find_in_dir` 跳过 `inode==0`。`GATE64: PASS`、32 位 `make -B -j4`、远程 syslog `remote=1/0`、`check_docs 0/0`、`SYSCALL_ABI PASS`；证据 `docs/status/evidence-open05-logd64-atomic-2026-12-08/`。2026-12-08 补 32/64 位远程 syslog RFC5424 头：`<PRI>1 TIMESTAMP hepu-os logd/logd32 - - - MSG`，TIMESTAMP 取 RTC 本地时间、`+08:00`，无时间时写 `-`；64 位采集端收到 `<14>1 2026-12-08T00:34:55+08:00 ...`，32 位 `-rtc base=localtime` 收到 `<14>1 2026-12-08T00:37:56+08:00 ...`，两端 `remote=1/0`、本地落盘不变；证据 `docs/status/evidence-open05-rfc5424-2026-12-08/`。2026-12-08 补事件墙钟 ABI：`event_log_entry_t` 末尾加 `wall_date`/`wall_time`（32 位 192 B、64 位 200 B），由 32/64 RTC 平台钩子在追加时盖章；`logd`/`logd32` 按条目日期分组写文件，跨午夜不再整批归启动日。64 位 `logd-wall` 夹具实测 `20261207.log` 72 B、`20261208.log` 99 B（# boot+第二条）、`.cursor=24`；32 位盘上夹具实测 `20261207.log` 73 B、`20261208.log` 独立；日志路径统一为 `YYYYMMDD.log`，P1 探针已同步到新路径，旧格式历史文件不续写。2026-12-08 补远程失败持久队列：32/64 位失败报文写 `/var/log/hepu/syslog.queue`，下次启动重试，成功删除、失败保留，8 KB 上限、至少一次语义；64 位实测入队 `queue=0/0/1/0`、二次启动出队 `queue=1/0/0/0`，32 位预置队列实测 `queue=1/0/0/0`。2026-12-08 补 1024 条增量历史环：热环仍 256 条，`event_log_pull_after()` 从历史环补齐；32 位 gap 探针清环灌 300 条、游标 `oldest-1`，实测 `consumed=300 lost=0`、盘上 seq 299..598 无 `# lost`；64 位连续 20 轮 logd 落盘 300 条 seq 23..322 无 `# lost`。历史环溢出后仍写 `# lost`，保留上限 1024 条。证据 `docs/status/evidence-open05-wallclock-2026-12-08/`、`docs/status/evidence-open05-syslog-queue-2026-12-08/`、`docs/status/evidence-open05-history-2026-12-08/`。2026-12-08 补 32/64 位队列两阶段提交：64 位复用 `write_log_atomic`，32 位新增 `write_queue_atomic`，启动先恢复 `.old/.tmp`，入队/重写先写 `.tmp` 再改名；64 位无网入队 `queue=0/1/1/0`、重试 `queue=18/0/0/0`、`.old` 恢复 2561 B；32 位预置 `.old` 后首轮 `queue=2/0/0/0`、队列删除。证据 `docs/status/evidence-open05-queue-atomic-2026-12-08/`。2026-12-08 修 32 位 ARP 等待：`kernel/net/ip.c` 不再依赖 PIT ticks，改为 300 轮固定忙等+收包泵；`-nic none` 下 `[IP] ARP timeout` 后 `logd32` 入队，`queue=0/0/1/0`、盘上 140 B 头 `00000131`，32 位“发送失败后入队”已独立取证。2026-12-08 补队列损坏隔离：32/64 `logd` 在长度头非法或尾部不足 9 字节时，把剩余原始字节追加到 `syslog.queue.bad`（16 KB 上限），主队列继续处理完整记录，状态加 `bad=<bytes>`；64 位 `queue=0/1/16/0 bad=6`、32 位 `queue=0/1/1/0 bad=6`，`.bad` 均为 6 B `BADBAD`。2026-12-08 P3c 常驻 logd 可行性判定：AP 唯一用户态现场已被 residentd 的 `hepu_exec` 长期占用，不能在同一 AP 再起第二个常驻 ELF；BSP 无抢占用户调度，常驻 while(1) 会冻结桌面。只保留“并入 residentd tick”或“等 OPEN-06 通用 daemon 调度”两条路线，详情见 `docs/design/P3C_RESIDENT_LOGD_DECISION.md`；未落地前不得标记 P3c 完成。2026-12-08 P3e 传输判定：TCP 在 32/64 都有真实 `tcp_*` 栈基础，可加 `SYS_SYSLOG_TCP_SEND` 与配置字段，列为 P0；TLS 仅 64 位内核内有 `tls12_client`，未暴露用户 syscall，32 位只有非加密 `tls.c`，列为 P1 单独立项，不并入本轮，详情见 `docs/design/P3E_TLS_TCP_TRANSPORT_DECISION.md`。2026-12-08 补队列满策略：32/64 `logd` 在 8 KB 队列写不下时淘汰队首完整旧记录，按原 framing 追加到 `syslog.queue.drop`（16 KB 上限），再入新报文；空队列仍放不下时新报文直接写 `.drop` 并计 `queue_drop`；状态加 `evict=<n>`，`.drop`/`.bad` 共用两阶段 side append，不参与重放、不改变至少一次语义。32 位 8154 B 夹具实测 `queue=0/54/1/0 evict=1`、主队列 8143 B 首条 `OLD01`、`.drop` 151 B `OLD00`；64 位预置 8154 B + 无网 16 条启动事件实测 `queue=0/54/16/0 evict=15`、主队列 8174 B 首条 `OLD15`、`.drop` 2265 B 从 `OLD00` 起 15 条；证据 `docs/status/evidence-open05-queue-full-2026-12-08/`。2026-12-08 补跨午夜游标补扫：`prev_date()` 处理月末/年末/闰年，`logd`/`logd32` 在当天日志缺失或尾部低于游标时补扫前一天 `YYYYMMDD.log`，取较大值；`after==0` 不补扫，避免新 boot 被旧日志跳过；恢复值大于旧游标时立即写 `.cursor`，即使无新事件。32 位夹具游标 800 + 前一天 seq900、当天日志缺失，实测 `from=900 after=900 recover=900`、盘上 `.cursor=900`；64 位自动 logd `read=800 recover=900`、`.cursor=900`；证据 `docs/status/evidence-open05-crossday-2026-12-08/`。2026-12-08 补 TCP 远程 syslog：新增 `SYS_SYSLOG_TCP_SEND(241)`、`SYS_MAX=242`，`syslog.conf` 第三段可选 `tcp`/`udp`（缺省 udp），线上 RFC6587 octet-counting，每条事件一条短连接、FIN 后立即释放，源端口 `5514..5545` 轮转。32 位终版 `remote=1/0 queue=0/0/0/0`、采集端 `5514->514 len=131`、`.cursor=600`；32 位旧两段配置回归 `remote=1/0`；64 位终版 23 条全 TCP（`5514..5536`）、`remote=16/0`+`7/0`、`.cursor=23`；32 位发布构建与 `smoke32.sh` PASS。同时修 32 位 `tcp_send` 窗口误判（改用 `send_buffer_len`）与发送失败回滚。证据 `docs/status/evidence-open05-tcp-syslog-2026-12-08/`。2026-12-09 补 64 位 TLS syslog：新增 `SYS_SYSLOG_TLS_SEND(242)`、`SYS_MAX=243`，`syslog.conf` 第三段可选 `tls`；每条事件一条 TLS1.2 短会话，目标 IP 转点分十进制作为 TLS 主机名，证书需 IP SAN/CN，信任锚走编译期锚或 `/cfg/tls-ca.der`。QEMU + 宿主 TLS 服务端实测 `LOGD-TLS-E2E: PASS`：`cipher=0x9c`、`/cfg/tls-ca.der` 801 B 装载、双向 Finished 通过，服务端收到 `<14>1 ... hepu-os logd ... INFO boot64 ...` RFC5424；32 位 `logd32` 仍不认 `tls`，32 位内核构建 rc=0。边界：242 是专用 syslog 发送，不是通用 `SYS_TLS_*`；单槽、无复用、仅 TLS1.2 RSA-GCM；`/cfg/tls-ca.der` 单张 DER、无轮换；每条事件一次握手。证据 `docs/status/evidence-open05-tls-syslog-2026-12-09/`。 | 按残余项逐条排期；证据 `docs/status/evidence-open05-2026-11-26/`、`docs/status/evidence-open05-logd32-2026-12-06/`、`docs/status/evidence-open05-logd32-tick-2026-12-06/`、`docs/status/evidence-open05-logd32-gap-2026-12-06/`、`docs/status/evidence-open05-logd32-fsync-2026-12-07/`、`docs/status/evidence-open05-logd32-recover-2026-12-07/`、`docs/status/evidence-open05-logd32-syslog-2026-12-07/`、`docs/status/evidence-open05-syslog64-2026-12-07/`、`docs/status/evidence-open05-logd64-tail-2026-12-07/` |
| OPEN-06 | **服务监督已接入首个真实用户态 daemon，具备最小崩溃自动恢复、late boot 自启、孤儿 ZOMBIE 回收与 `/cfg` 启停策略持久化，并已打通 64 位通用 IPC 邮箱（文件链路保留回退）** | `heartbeat`（`pid=1`）、`audio`（AC97）、`network`（e1000/RTL8139）、`gui`（桌面事件循环）均已按真实后端/线程升级 health；2026-12-06 用户态返回现场按核拆分，AP `resident` 与 BSP `logd` 并发通过；`residentd` 已注册为真实用户态 daemon（late boot、`stub=0`），SMP2 单次 `start/stop/status` 通过，stop 可跨核终止 AP 用户 PID，桌面下 logd 与 resident tick 并发；2026-12-06 同 boot 重启已修复（连续 5 次 start/stop/restart/stop PASS），崩溃自动恢复已打通（kill 用户进程后监督器退避重建，recover 3/3），SMP2 late boot 自动启动已打通（autostart 3/3，SMP1 保持 inactive），`parent_pid=0` 的孤儿 ZOMBIE 已由同核调度/监督空闲路径回收（stress 40/40×2，pid 5..45 未耗尽），`/cfg/services.conf` 启停策略持久化已打通（residentd 禁用/启用、BOOT 服务及依赖者停启、损坏配置回退默认，persist/corrupt/bootsvc PASS），`resident_data_probe.py` PASS（fresh/restart/reboot），2026-12-06 继续补 `SYS_LSEEK SEEK_END` 真实文件尾、`SYS_RENAME`、8192B 日志轮转与 `meminfo` 页数单位，`resident_data_probe.py` 连续 3 次 PASS（`log=1733 old=8211`），wifi 仍空壳；蓝牙已转 `P3-11`。2026-12-09 已打通 64 位通用 IPC 邮箱（`da86a41`）：新增独立 `ipc64`，16 队列/每队列 32 条/消息 268 B，owner 先 create、send 不自动建队列、recv 只取当前 PID 队列、进程退出销毁；residentd 启动即建邮箱并把 PID 发布到 `/resident.pid`；双 fork 客户端并发 ping 20 轮，最终提交镜像 `gate64 --smp 2` 10/10 PASS，每次串口 `[IPC] RESULT: PASS`；同提交 32/64 全量 `tools/gate.sh` PASS，`SYSCALL_ABI --check` PASS。同提交还修复 SMP2 全局 `g_syscall64_handled` 竞争导致合法 syscall 被误判 Unknown，以及 IPC 256/268 B 内核栈缓冲触发 stack canary。边界：无认证/ACL/审计、无持久化、无非阻塞以外的发送语义；未做 16 队列/32 消息上限压力；多线程并发消费同一邮箱只按 at-least-once 设计。证据 `docs/status/evidence-m67-ipc-2026-12-09/`、设计 `docs/design/M67_OPEN06_IPC.md` | 把 residentd 文件链路扩展为通用 IPC（并发/认证/fsync）；audio/network/gui 只验证后端启动，不验证数据链路/桌面冻结恢复；证据 `docs/status/evidence-open06-heartbeat-2026-12-05/`、`docs/status/evidence-open06-audio-2026-12-05/`、`docs/status/evidence-open06-network-2026-12-05/`、`docs/status/evidence-open06-gui-2026-12-06/`、`docs/status/evidence-open06-resident-2026-12-06/`、`docs/status/evidence-open06-percpu-2026-12-06/`、`docs/status/evidence-open06-residentd-2026-12-06/`、`docs/status/evidence-open06-resident-recovery-2026-12-06/`、`docs/status/evidence-open06-resident-autostart-2026-12-06/`、`docs/status/evidence-open06-resident-reap-2026-12-06/`、`docs/status/evidence-open06-services-config-2026-12-06/`、`docs/status/evidence-open06-resident-data-2026-12-06/`、`docs/status/evidence-open06-resident-lseek-rotate-2026-12-06/`、`docs/status/evidence-open06-2026-11-26/` |
| OPEN-07 | **布局卫生阶段 1 已完成** | `seccomp64.h` 已归位，布局审计 0 error；32 位历史契约头消费方、架构平行件等价性未复核 | 逐头复核消费方；等价性未证明前不合并；证据 `docs/status/evidence-layout-2026-11-26/` |
| OPEN-08 | **系统管理命令收口（M67）** | 第二 ext2 实例挂载、64 位 busy 判定、内核内 mkfs（P4）、`fsck --fix` 目录/inode 安全修复、多用户/组账户库、64 位图形登录单会话账户切换均已完成。边界：桌面仍是同一会话，不保留前一账户窗口/进程，不是并发多会话；fsck 不是 e2fsck 等价物，带数据块孤儿只报不释放；密码 hash 无 salt | 不伪造全量能力；证据 `docs/status/evidence-m67-open08-2026-12-09/`、`docs/status/evidence-open08-multi-ext2-2026-12-05/`、`docs/status/evidence-open08-mkfs-2026-12-05/`、`docs/status/evidence-open08-accounts-2026-12-05/`、`docs/status/evidence-p15-cfg-data-2026-12-05/`，原始边界 `docs/status/evidence-sysadmin-cmds-2026-11-26/` |
| SEC-02 / SB-25 | **SMP2 父子并发 clone 生命周期已闭环；跨核迁移/负载均衡仍未闭环** | fork COW、双核 fork/waitpid 最小闭环已验证；2026-12-09 `8a83e22` 关闭同核 clone 生命周期：direct wait 只阻塞等待中的父进程、线程时间片按 owner 记账、fork 子进程登记主线程槽。`clone_stress` 在同一镜像 `gate64` 4/4 PASS，父子各 6 条 `CLONE_VM` 线程均 `done=6 sum=120000`，32/64 全量 `gate.sh` PASS。clone 跨核迁移、每核运行队列、负载均衡、分钟级长时间压力仍属方案阶段（gate64 shell SMP2 `fork_sig` 回归已于 2026-12-05 修复，见上） | 按 `SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md` 推进；证据 `docs/status/evidence-m66-clone-2026-12-09/`、`docs/status/sec02-*-2026-11-30/` |
| SEC-11 | **ext2 底层读失败静默吞掉（上层已修）** | 上层已修；底层未复现，`block_buf` 同址复用已改独立 `ind_buf`；仍需长观察窗与故障注入 | 保持备查；不要因未复现而标记彻底关闭；参考 `docs/security/AUDIT_64BIT_R2.md` |
| GATE-FLAKE-01 | **gate64 SMP2 串口/线程抖动（2026-12-13 QEMU 10/10 已过；KVM/真机待跑）** | 用例本身已在串口打印 `[VERIFY]`/`RESULT: PASS`，但 `residentd` 的 `[RESIDENT] tick` 与 shell 提示符交织成 `hepu@os:[R~$ ESIDENT]`，`tools/regress/gate64.py` 的 `kcmd()` 认不出提示符，重复投递同一条命令，第二次运行等不到输出而超时。2026-12-10 发布 `v0.68.1` 时首轮 Legacy 第 10 轮命中；用已发布 `v0.68.0` 镜像做 4 次 `gate64 --mode shell --smp 2` 对照，同样 1 次失败（`sig_test timeout`），确认与 16bpp 改动无关。 | 2026-12-13 已修：用户态 stdout 镜像与内核共用 `print_lock`，`vga_printf` 整条原子化，`[MEMPRESS]` 行改为单次 `vga_printf`；`thread_exit` 重定向标志改为 per-CPU `GS:0x30`，消除 SMP2 下另一颗核消费标志的竞态；fork/exec 主线程登记真实 `rip/rsp`，线程当前槽按用户 RSP 同步；`clone_stress` 的 `thread_exit` 返回兜底改为显式失败；用户 `printf` 改为缓冲后单次 write。最终镜像 `gate64` 连续 10/10 PASS（UP/SMP2 shell + SMP2 desktop，每轮含 `PARENT: child pid=` 与 `CSTRESS PASS`）；0.69.3 发布资产 `96bb924` 已通过 Legacy 10/10 + UEFI 3/3 + `check_docs`。KVM/真机基线仍待跑；RSP 近邻识别仍有 64KB 启发式边界。证据 `docs/status/evidence-m0-gate-flake-2026-12-13/`、`docs/status/evidence-v0693-release-2026-12-13/`。2026-12-10 M70-4 后 `tools/gate.sh` 内嵌 desktop-SMP2 一次缺 `[DESKTOP64] Desktop running with mouse support`（早期初始化形态），同一镜像随后单跑 `gate64.sh` 3/3 PASS、再复跑 1 次 PASS，按同一抖动处理，不重复登记。 2026-12-11 M70-5b 后 `tools/gate.sh` 内嵌 gate64 又在 IDE 初始化后停住（无 `[DESKTOP64]`），同镜像单跑 `gate64.sh` 该轮 PASS、两轮复跑 1 PASS 1 同点 FAIL，仍按同一抖动处理。 |
| N-1 | **2560×1600 壁纸缓存余量偏薄（风险已缓解）** | 缓存宽度封顶 1920 后 kheap 余量抬高；未做大分辨率写实壁纸/内存压力极限压测 | 补极限压测后再关闭；证据 `docs/status/evidence-membudget/` |

## P1 图形 / 电源（2026-12-13 新开）

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| SHTDWN-01 | **关机卡住、没有关机动画** | 旧实现直接 `arch_poweroff()`：只往 0x604 写 `outl 0x2000`，在 i440fx / Limbo 上写不通，然后 `hlt` 死循环，屏幕停在原处。已修：① UI 先走关机动画（黑屏 + `Shutting down` + 进度条，按帧推进，12 帧），② `arch_poweroff_try()` 依次试 0x604 / 0xB004 / 0x4004 三个 PM1a 端口 × SLP_TYP 0..7，且改用 `outw`（PM1_CNT 是 16 位寄存器），③ 仍未断电则画 `It is now safe to power off` 停机屏，不再假装还在关机。QEMU i440fx 实测：点锁屏 PWR / 顶栏菜单"关机" 均 `[POWEROFF] stage1: animation` → `stage1 done` → 虚拟机 1 秒内退出。代码在 `kernel/shared/desktop/hpdesk.c` 与 `kernel/arch/x86{,_64}/arch_port_*`。 |
| CURSOR-01 | **整帧刷新时光标闪一下（软件模拟下明显）** | `hs_present_with_cursor` 旧顺序是"整帧 present → 切前台 → 画光标"：present 要几到几十毫秒，期间前台已被新内容覆盖、光标还没画，于是每帧闪一次。已修：改成「光标方块先用后台刷一次（顺便擦掉上一位置）→ 光标画到前台 → 其余区域按上/下/左/右四条带提交，跳过光标方块」。光标整帧都在，也不会有残影。（中间试过把光标烘进后台再整帧提交，会留残影，已回退。） | 真机复测：锁屏/登录/整帧刷新时光标应常亮；调试叠加层（`HEPU_PTR_DEBUG`）属于诊断镜像特性，正式镜像不带。 |

## P2 文档 / 代码卫生

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| DOC-01 | **7 个文件编入 64 位但无调用方或仅 init** | `security64`、`kernel_contracts`、`window64`、`gfx_algo`、`lib_shared`、`debug_shared`、`appstore64`，至少 2,132 行；部分已证实为影子实现 | 逐个决定：接线、标注、或移出构建；不要在文档里当当前实现；见 `FULL_AUDIT_2026-12-01.md` 第 4 节 |
| DOC-02 | **其余现行文档仍有旧路径引用** | `OVERVIEW/ROADMAP/KERNEL/DESKTOP_SHELL/GRAPHICS_BOUNDARY/VISUAL_SPEC/DESIGN` 已校正；`ARCHITECTURE_LAYERS` 的迁移表和 `PLAN_SMP_HARDENING_R5` 的 window64 处置段仍按旧实现叙述 | 按 `DOC_FACT_CORRECTION_2026-12-02.md` 同口径清理；历史计划保留但标注“基于旧 window64”，不再当当前实现 |

## P3 远期

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| P3-11（原 P0-5） | **蓝牙输入栈未开始（已降为 P3 远期）** | `usb64_bt.c` 不存在；2.4G HID 已支持，蓝牙鼠标/键盘需要 HCI/L2CAP/HID-over-GATT。当前 0.69.x 发布门禁未包含蓝牙。 | 需要 USB BT 适配器、fuzz 与签名校验；不排当前发布，等硬件/需求明确后再启动。 |

## 发布状态

- **`v0.65.0` Release 已于 2026-12-09 撤下（tag 保留）**：3/3 资产复核虽通过，但连续 10 轮
  `gate64` 复现 `SWAP-01` 整页数据失败，属于用户数据可能被静默破坏，不再作为稳定版本对外提供。
  初次上传资产问题与 3/3 复核证据仍保留在 `docs/status/evidence-release-gate-v065-2026-12-09/`；
  10 轮失败证据见 `docs/status/evidence-swap-smp2-2026-12-09/`。
- **`v0.65.1` Release 已于 2026-12-09 发布**：`https://github.com/midongsang/hepu-os/releases/tag/v0.65.1`，
  资产 `hepu64_single.img` / `hepu64_uefi.img` 的 API digest 与本地 manifest 一致，线上回读字节
  复跑 Legacy 10/10、UEFI 3/3、docs 全过；证据 `docs/status/evidence-v0651-2026-12-09/`。
- **`v0.68.1` Release 已于 2026-12-10 发布**：`https://github.com/midongsang/hepu-os/releases/tag/v0.68.1`，16bpp 扫描输出兼容（渲染目标 32bpp 固定、present 按 RGB565/BGR888 转换、`fb_desc_t` 格式语义修正）。首次上传的两个大镜像在 GitHub 侧 digest 与本地不一致，已用 `--clobber` 重传并回读校验；线上回读字节复跑 Legacy 10/10、UEFI 3/3、docs 0 error。证据 `docs/status/evidence-v0681-release-2026-12-10/`。
- 本地 `main` 与 `origin/main` 同步（含 SEC-02 gate64 shell SMP2 `fork_sig` 修复，以及 OPEN-06 heartbeat/audio/network/gui 子项、用户态按核拆分、residentd 服务化、同 boot 重启、崩溃自动恢复、late boot 自启与孤儿 ZOMBIE 回收）。
- 历史提交 `584e770`、`aad1b44`、`ae5e619`、`0c81fc7`、`ef64cad`、`e558dda`、`b062f28`、`44c66d7` 均已在远端。

### 2026-12-10 追加证据：早期初始化卡住（同族）

M70 分支运行 `tools/gate64.sh` 时出现另一形态：`desktop smp=2` 未打印
`[DESKTOP64] Desktop running with mouse support`，串口停在 `[INIT] Initializing APIC`
（一次）或 `[INIT] Enabling NXE` 之后（一次）。用已发布 `v0.68.1`
（`dist/v0.68.1/hepu64_single.img`, sha256 `08337887…e911`）以同一命令跑 4 次，
2 次失败、2 次 PASS；M70 构建 3 次里 1 次失败。判定与 M70 改动无关，归入本单
（早期启动阶段的时间敏感抖动，非图形差异）。处置：门禁失败先同字节重跑，
连续 3 次同点失败才按真回归处理。

## 2026-12-10：32 位内核不吃引导器的 VBE 结果（P2，已修复）

**现象**：legacy 单镜像选 32 位内核时，stage2 已经把模式设成 800×600×16
（串口 `[M70] req=0320x0258`、`[M70] req picked=0320x0258x0010`），但 32 位内核
紧接着打印 `[GFX] no VBE/GOP framebuffer -> entering VGA mode 0x13`、
`[GFX-INIT] vbe_fb=0x0 w=0 h=0 bpp=0`，最终桌面回到 320×200×8。

**原因**：32 位内核只从 multiboot 的 framebuffer 字段（GRUB 路径）拿分辨率
（`kernel/boot/multiboot.c:160-190`），从不读 stage2 写在 `0x6000` 的模式块；
而 32 位绘制路径只实现 8/24/32bpp，没有 16bpp（M69 只做了 64 位）。

**影响**：不是本次改动引入（M70 之前 stage2 的固定阶梯同样被丢弃），但"三条路
全部受益"目前只覆盖 64 位线。32 位线要么补 `0x6000` 解析 + 16bpp present，
要么明确标注"32 位仅 VGA 320×200"。

**处置（已修复，M70-4）**：
1. `multiboot.c` 接受 16bpp；`gfx32` 的绘制/扫描格式拆开（绘制固定 32bpp，
   `present` 逐行转 32/24/16/8bpp），`gfx_flip`/`vbe_present` 同一转换；
2. 引导器给了 VBE 模式时强制 `vga_gfx_init()` 接管（原来被 `gfx_has_vbe_fb()`
   挡掉，`gfx_*` 停在 320×200×8）；
3. 16bpp 的 alpha 混合与字体抗锯齿补 RGB565；stage2 同一尺寸优先选 ≥24bpp。
实测：32 位内核 + cirrus 1280×1024×16 / 1024×768×24 / 800×600×24、std
1920×1080×32 均正常进桌面；gate64 3/3 PASS。证据
`docs/status/evidence-m70-4-32bit-display-2026-12-10/`。

### OPEN-IN-04：SDL 1.2 fbcon 的 hidden->mouse_fd / keyboard_fd 被清成 0
- 现象：`FB_OpenMouse()` 返回 5，进 `FB_PumpEvents()` 时 `this->hidden->mouse_fd`
  已是 0，`FD_SET(0)` 变成等 stdin，鼠标事件永远不读；键盘同理会丢。
- 现状：已在 `tools/build_sdl12_fbcon.sh` 里自动打补丁，用文件内静态变量
  `hepu_mouse_fd_cache` / `hepu_kbd_fd_cache` 记住真实 fd（见
  `tools/patches/sdl12-fbcon-mousefd.md`）。
- 未查清：为什么 hidden 里这两个字段会被清 0（怀疑后续 `SDL_memset` 或
  某条 ioctl 写越界）。补丁只是绕开症状，根因仍待定。

### OPEN-M2-05-01：rawlibc 缺 stdio 格式化，第三方 SDL 程序链接失败
- 现象：编译 SDL 自带 `test/testtimer.c` 时链接报
  `undefined reference to __fprintf_chk` / `stderr`。
- 影响：凡是用 `fprintf(stderr, ...)` 做诊断的现成程序都进不来，
  这挡住了 M2-05「跑一个现成 SDL 1.2 游戏」的验收。
- 下一步：给 rawlibc 补最小 `stderr`（当作 fd 2 的 FILE* 占位）+ `fprintf`
  的有限格式子集（`%s/%d/%u/%x/%c/%%`），必要时再补 `vfprintf`。

### OPEN-M2-05-02：testtimer 在 QEMU 里用户态 page fault（已修复）
- 根因：`sdl_start.S` 直接 `call main`，没按 Linux i386 ABI 传 argc/argv，
  `argv[1]` 是野指针 `0x5F316D2F`（`"/m1_"` 的小端），`atoi→strtol` 解引用即崩。
- 修复：启动桩从栈顶取 `[argc][argv...]` 后压栈再 call；见 `sdl_start.S` 注释。
- 教训：探针一律写 `main(void)`，把参数 ABI 的缺口藏了很久。

### OPEN-M2-05-03：SDL 定时回调（单定时器已通，多定时器未通）
- 已解决：`SDL_SetTimer` 的回调现在会被调用（`ticks != 0`，testtimer 打印
  `Timer resolution ... actual` 那行）。做法是软定时器：`HEPU_TimerPump()`
  由 `FB_PumpEvents` 每帧 + `SDL_Delay` 的 <=10ms 切片驱动。
- 关键坑：`SDL_SYS_TimerInit` 里**不能**调 `SDL_SetTimerThreaded(1)`。
  threaded 模式在 `--disable-threads` 下没有 mutex，`SDL_SetTimer` 会走
  `SDL_AddTimer` 分支，`SDL_alarm_callback` 永远为空（实测 `[TP] cb=0 iv=0`）。
- 仍未通：`SDL_AddTimer` 报 `This platform doesn't support multiple timers`。
  下一步：给 `--disable-threads` 下的 `SDL_CreateMutex` 提供真实实现
  （哪怕是无锁自旋），再把 threaded 打开，走多条定时器队列。

### OPEN-M2-05-04：定时回调里的 printf 没出现在串口
- 现象：`ticks` 递增证明 `ticktock()` 被执行，但它内部的
  `printf("Timer %d : param = %d\n", ...)` 在串口日志里没有。
- 可能：`%d` 之前的字符串里有 `%` 之外的解析分支出错，或 fd 1 在该进程里
  与 stdout 不一致（SDL 切 KD_GRAPHICS 后 tty 状态变化）。
- 待查：在 `ticktock` 里改成 `write(1, "T\n", 2)` 验证 fd 是否可写。

### OPEN-KERNEL-01：i386 nanosleep 恒返回 EINVAL（已修复）
- 根因：`int80_32.c` 的 `case 162` 直接把 i386 的 8 字节 `timespec` 交给
  64 位 `sys_clock_nanosleep`，后者按 16 字节读，`ts[1]` 越界成垃圾 → EINVAL。
- 影响面很大：用户态任何 `usleep/nanosleep/SDL_Delay` 都变成忙等，CPU 空转、
  桌面掉帧，是"系统感觉不流畅"的一条硬根因。
- 修复：新增 `i386_nanosleep()` 按 8 字节解析并换算毫秒，走
  `hepu_kernel_sleep_ms()`；探针 `user/apps/linux_m1/nssleep.c` 实测
  50×10ms = 507ms。

### OPEN-M2-05-05（已解决）：fb 只支持 32bpp，8/16bpp 请求一律 EINVAL
- 实测：`try bpp=8 r=-22`、`try bpp=16 r=-22`、`try bpp=32 r=0`。
- 修法（**不动内核**）：`tools/patches/apply_sdl_fb_bpp_fallback.py` 让
  `FB_SetVideoMode` 在改模式失败后保住请求分辨率、bpp 退回硬件当前值；
  SDL core 随之建 `SDL_ShadowSurface`（请求 bpp）并在 `SDL_UpdateRects`
  做格式转换。
- 证据：`evidence-m2-05-gameprobe/serial_sdl8bpp.txt`（`surface ok:
  640x480 bpp=8 / is_shadow=1`）、`shot_sdl8bpp_bands.png`（三条色带
  像素值与调色板逐项相等）。
- 遗留：16bpp 请求走同一条路（未单独取证），真机若硬件给 16bpp 亦兼容。



### OPEN-M2-05b-03（已解决）：i386 的 `select()` 实际是 308 `pselect6`，被当成 `set_robust_list` 空实现
- 现象：sopwith 标题页能出画，但键盘完全没反应。SDL fbcon 的 `FB_PumpEvents`
  里 `select()` 恒返回 0，`handle_keyboard()` 从不被调用；而内核侧已确认扫描码
  进了 raw 环、`/dev/tty` 打开成功（`keyboard_fd=4`）、`FD_SET` 置位（`rw=0x30`）。
- 定位：在按键时刻 dump i386 int80 环形缓冲，看到游戏真实发出的序列是
  `nr=0x134 a1=0x6 a2=0x6FFFFCB0` —— **308**，参数就是 `(nfds, fdset)`。
- 根因：**i386 的 300+ 系统调用号和 x86_64 不同**：`fchmodat=306`、`faccessat=307`、
  `pselect6=308`、`ppoll=309`、`set_robust_list=311`。我们按 x86_64 的记忆把 308 当
  `set_robust_list` 写成 `return 0;`，于是 glibc 2.35 的 `select()`
  （`__select` → `__select64` → `pselect6`）永远拿到"无事件"。
- 修复：`case 308` 实现真 `pselect6`（32 位 timespec，4+4 字节）；`set_robust_list`
  挪回 `case 311`；另补 `case 413 pselect6_time64`（time64 ABI，timespec 64+64）。
  `pselect_core` 拆出 `pselect_loop(nfds, readfds, has_timeout, ms)`，82/308/413/64 位
  四条入口共用同一等待循环。
- 教训（写进判据）：**i386 ABI 的 syscall 号一律以 `~/hepu-cache/i386sys` 的头文件为准，
  不许按 x86_64 记忆填**；新加号之前先 `grep __NR_<name>` 核对。
- 证据：`evidence-m2-05b-sopwith/serial_sopwith_gameplay.txt`（按键后
  `[kbd] fd=4 nread=2`、`[ev] type=0x2 sym=0x73`）、`shot_sopwith_gameplay_moved.png`。

### OPEN-M2-05b-02（已解决）：sopwith 起视频模式后跳到野地址崩（向量 0xE）
- 现象：自编 sopwith 加载、`set_thread_area` 成功、打印 `swloadconf:
  cant open .sopwithrc: Bad address`、`[GFX64] Mode set: 0x280x0x190x0x20`
  （= 640x480x32，**SDL 已经成功接管 fbdev**），随后
  `[EXCEPTION] vector=0xE error=0x5 rip=0x640A45EA CR2=0x0` —— rip 落在
  mmap 区（0x64000000 段），不是代码段，属**跳飞**。
- 紧随其后内核态也 fault 一次：`vector=0xE error=0x0 rip=0x14D015 cs=0x8
  CR2=0x640010C0`，CR2 恰好等于用户 `set_thread_area` 写下的 TLS 基址。
  怀疑：用户 `%gs` 基址在进内核/回用户时没有正确切换（内核态走了用户 gs）。
- 另注：`open` 返回 `EFAULT`（"Bad address"）说明有 i386 路径的用户指针
  校验过严或 `errno` 读取路径异常，需一并查。
- 证据：`evidence-m2-05b-sopwith/serial_sopwith_boot.txt`、
  `shot_after_modeset.png`（模式切换成功但画面仍黑）。

#### 2026-12-15 更新：GS 换错已修，真正的崩点还没找到
- 用新增的诊断（异常现场打印 `gs_base`/`kgs_base` + 最近 24 条 int80 环形缓冲）
  抓到实锤：32 位用户态发生异常时，**中断入口没有 swapgs**，内核带着用户的
  GS（`0x640010C0`，glibc TLS）在跑；紧接着 `hepu_exec` 里
  `mov %gs:0x0, %rsi`（取当前进程指针）就 #PF 到 `CR2=0x640010C0`。
- 修法（`entry_64.S`）：`IRQ_ENTRY` / `IRQ_ENTRY_ERR` 两个宏，入口按压栈的
  CS 判断来源，来自用户态就 `swapgs`；出口在 `iretq` 前再按 CS 换回去。
  修后同一个异常现场：`gs_base=0x367A40`（percpu）、`kgs_base=0x640010C0`
  （用户 TLS），内核**不再二次崩溃**，能正常回收进程并回桌面。
- 这条修复对日常稳定性是通用收益：定时器中断打在用户态时，内核过去一直在用
  用户的 GS 跑 tick（`smp_timer_tick` 读当前进程指针），鼠标抖动/窗口残影
  一类问题的时钟源干扰也在这个范围内。
- **仍未解决**：用户进程自己在 `rip=0x640A45EA`（mmap 区地址）上执行，
  `CR2=0`（`error=0x5` 保护违规读）。崩溃前最后一条系统调用是
  `mmap2(0, 0x3F000)`（SDL 在模式切换后分配影子面），所以怀疑是 mmap 返回后
  SDL 通过某个函数指针跳飞，需继续在 SDL 侧打印。
- 新增线索：`swloadconf: cant open .sopwithrc: Bad address`。同一个二进制在
  宿主 Linux 上跑是 `No such file or directory` —— 说明**路径字符串的
  `copy_from_user` 在我们这边失败**（返回 EFAULT）。见下一条。

### OPEN-INT80-01（已撤回，根因不是页表）：相对路径的 open/stat 一律 EFAULT
- 原判断有误：`copy_from_user` 并不要求页已 present（64 位实现 `ua_page_ok`
  只在写时要求 R/W，普通读仍按范围校验）。真正的 EFAULT 来自
  `syscall64_full.c:sys_fd_path_copy()`：它对 `AT_FDCWD(-100)` 直接 `return -1`，
  于是 `fstatat/openat(AT_FDCWD, "相对名")` 全部 EFAULT —— glibc 的
  `fopen/stat` 默认就走这条，所以 `cant open .sopwithrc: Bad address`。
- 修法：`sys_fd_path_copy()` 对 `fd == -100` 返回根目录 `/`（本内核没有
  per-process cwd）。修后同一句变成 `No such file or directory`，与宿主 Linux 一致。
- 教训：报错文字（Bad address）会牵着人往页表方向想，应该先看返回值来源。



#### 2026-12-15 最终定位：`getenv("HOME")` 返回 NULL，不是"跳飞"
- 之前把它当"跳到 mmap 数据区执行"，方向错了。加了页表读回 + 调用栈诊断后看清：
  `rip` 落在 **libc 文本段**（libc 首段映射 R+X 从 `0x64022000` 起），
  用户栈 `[rsp]` 是 `keysdown+0x30`、`Vid_SetMode+0x1dd` 的返回地址，
  故障是 libc 内部读地址 0（`CR2=0`，`error=0x5`）。
- 再往里走：把 sopwith 的 printf 改成 stderr（无缓冲），逐步打印得到
  `initialised → enable_unicode → keysdown → wm_caption → setcolors ok`，
  下一条就是 `Create_Custom_File()` —— 它用 `getenv("HOME")` 拼配置路径。
- 根因：`user_stack32.c` 造初始栈时 `envp` 直接是 NULL，glibc 的 `getenv`
  自然返回 NULL，随后在 libc 里对 NULL 做 strlen/strcpy。
- 修法：初始栈补最小环境 `HOME=/`、`PATH=/bin`、`TERM=linux`（envp 非空）。
- 结果：`vid_setmode done → atexit ok → lock ok`，接着渲染出 **sopwith 1.8.4
  标题画面**（640×400，SDL 1.2、8bpp 影子面、真现成游戏）。
  证据：`evidence-m2-05b-sopwith/shot_sopwith_title.png`、`serial_title_screen.txt`。
- 仍未通：注入按键没被游戏收到（标题页"Press F1.."没反应），输入链是下一个
  待办（见 M2-05b）。

### OPEN-WD-01（已解决）：看门狗的 10 秒阈值会把整屏 blit 当 hung 杀掉
- 现象：标题画面出来后进程被杀，`[WATCHDOG] stuck at RIP=0x50024350`
  （`nm` 定位 = `Blit1to4+0x160`，SDL 的 8bpp→32bpp 整屏转换）。
- 判定："长时间不进系统调用"不等于卡死；QEMU TCG 下单帧 640×400 的
  Blit1to4 要十几秒，10 秒阈值必然误杀。
- 修法：`user_process_timeout_triggered()` 阈值 10000 → 60000 tick，
  真死循环仍有 60 秒兜底。

### OPEN-M2-06-01（部分解决：arena 已扩到 256 MB 高区）：mmap arena 只有 56 MB，巨库装不下
- 现象：加载 Debian bullseye 的 `libLLVM-11.so.1`（75 MB）失败：
  `error while loading shared libraries: libLLVM-11.so.1: failed to map segment from shared object`。
- 根因：`fs_mm_sys.c` 的 `USER_MMAP_BASE 0x64000000` / `USER_MMAP_LIMIT 0x67800000`
  只有 56 MB；且 `sys_mmap` 是逐页 eager 分配 + 逐页清零 + 整文件直读，大 DSO
  即便装得下也会极慢。
- 影响：Steam 的 CEF 库比 LLVM 还大，M5 之前必须解决（扩 arena，或给文件映射做
  按需分页）。M2-06 用 classic swrast 绕过了它，但绕不过 M5。
- 部分解决（2026-12-15）：新增**高位补充 arena** `0x70000000-0x7FFF0000`（256 MB，
  栈顶到 vDSO 之间原本是空的），低区放不下就落高区，两个 arena 各自单调向前。
  实测 `mmap` 96 MB → `0x70000000`、再 64 MB → `0x76000000`，每页写满回读校验
  全对；32 MB 仍回低区 `0x64237000`（低区布局没变，老程序不受影响）。
  证据：`evidence-m2-06-osmesa/serial_mmap_arena.txt`。
- 仍缺：真要装下 75 MB 的 `libLLVM-11.so.1` 还得换测试镜像（现镜像 ext2 只剩
  26 MB 空闲），而且 `sys_mmap` 是逐页 eager 分配 + 整文件直读，75 MB 会很慢 ——
  惰性文件映射（按需从 ext2 取页）仍是 M5 前必须做的一步。
- 规避（当前）：Mesa 选 Debian jessie 的 10.3.2 classic swrast，依赖只有
  libglapi/libc/libstdc++/libgcc。

### OPEN-M2-06-02（已解决）：用户态计时链不可靠（gettimeofday 全 0 / sleep 不睡）
- 现象：OSMesa 探针 `gettimeofday` 返回全 0（`12 frames in 0.0 ms`），
  `sleep(25)` 立即返回；`time()` 返回 −1 或一个「开机秒数」。
- 三层独立根因：
  1. `int80_32.c` **从未实现** i386 `gettimeofday(78)` 和 `time(13)`，glibc 拿 ENOSYS。
     已补：i386 `timeval` 是 4+4 字节（不能按 64 位写，否则踩 `tz` 指针）。
  2. `CLOCK_REALTIME` 的 `tv_nsec` 恒为 0 —— 而 glibc 2.35 的 `gettimeofday()`
     就是 `clock_gettime(CLOCK_REALTIME)` 填 timeval。已改为「秒取 RTC + 纳秒取毫秒 tick」。
  3. 中断计数的 tick 在 TCG 下会丢：1 kHz LAPIC/HPET 周期中断被合并丢弃，
     `sleep(10)` 实际过 10 s、内核只数到 ~5 s。已改为 **HPET 标定的 TSC** 时间基准
     （`tsc64_get_ms()`，保留 HPET 直读与中断计数两级兜底）。
  4. 附带：glibc `time()` 发的是 `clock_gettime64(CLOCK_REALTIME_COARSE=5)`，
     以前只接 0/1/4 → `time()` 直接失败。已补 5/6/7。
- 验收：`[gl] sleep(10): mono=10001 ms wall=10 s`，宿主机侧独立量到 10.0 s；
  `t0=1797347341808`（真 Unix 毫秒）。证据 `evidence-m2-06-osmesa/serial_osmesa_timing.txt`。

### OPEN-M2-07-01（已关闭 2026-12-17）：fork 子进程首条指令 page fault（vector=0xE）

现象：i386 `fork()`（glibc 走 clone(120)）返回成功、子进程被创建（pid=4），但子进程立刻
`terminated by exception, vector=0xE`，父进程 `wait4` 取不到状态。证据
`docs/status/evidence-m2-07-xorg/serial_fork_child_fault.txt`（`before fork` → created → fault）。

影响：Xorg 无法 fork+exec `xkbcomp`，X 服务器在 XKB 阶段退出（`cmd returned 100`）。

待办：克隆用户页表/栈/堆或实现 COW；再补 `execve(11)`、`pipe(42)`、`pipe2(344)`；
用 `rootsrc/bin/forkprobe.elf` 验收（期望 `child pid=..` / `parent got 4 status=1792` / `FORKPROBE DONE`）。
- 结论（2026-12-17）：已由 `b55e66e`（A3 i386 fork/exec/pipe2）、`7d7f527`（每槽返回上下文 +
  fork-child exec 槽清理）、`2a348ce`（P0-4 envp/阻塞 pipe/fork fd）修复；P0-3 单次 QEMU 启动内
  `forkprobe.elf` + `forkexecprobe.elf` 各连续 10 次 PASS（`P03-GATE` 10/10，status=1792，
  `FORKPROBE DONE` ×10、`FORKEXEC PASS` ×10，无 PANIC/vector=0xD）；真实 i386 动态程序
  `udevadm --version/--help`、`systemd-hwdb --version` rc=0 无 ENOSYS。证据
  `docs/status/evidence-p0-3-32bit-runtime/`。


### OPEN-M2-07-02（已关闭）：64 位用户线程轮转破坏 sysretq 返回 RIP
- 根因：4KB uthread 内核栈被 Xorg syscall+中断帧踩穿（canary 变 `0xDEADBEEFCAFEBABE`，
  x146 `PANIC-0D`）；另 `epoll_wait` 在 CPL0 忙等时不切换 uthread，饿死同 owner 线程。
- 修复：uthread 内核栈改 64KB（`pmm64_alloc_pages(16)`）；多线程 owner 的
  `epoll_wait` 无事件时 `process64_yield()` 后返回 0；移除临时禁用轮转。
- 验证：x157 键鼠链路与 `KeyPress` 47 条、x160 鼠标 `Motion/ButtonPress` 46 次，均无 panic。
- 证据：`docs/status/evidence-m2-07-xorg/serial_xorg_xtest_key_x157.txt`、
  `serial_xorg_mouse_x160.txt`。


## 2026-12-16 新增（M2-08 收口后遗留）

### OPEN-M2-08-01（已关闭 2026-12-17）：`glxprobe` 退出时用户态 vector=0，随后 Xorg 退出触发 PANIC-0D

- 现象：`glxprobe` 完成 60 帧 `glXSwapBuffers` 后，进程退出路径仍出现用户态
  `vector=0`（`rip=0x6425D76D`）；Xorg 随后退出时内核打印 `PANIC-0D`（#GP）。
- 影响：不影响 M2-08 `glxgears` 35–37 FPS 验收，但影响 X 客户端正常退出与
  Xorg 清理路径的可靠性；M5 跑 Steam/CS 前必须定位。
- 证据：`docs/status/evidence-m2-08-glx/serial_glxgears_x205.txt` 尾部及
  x188/x189 `glxprobe` 日志；待专项复现确认是 GLX 资源清理、用户栈返回还是
  uthread 退出上下文问题。
- 结论与修复：首因是 Mesa 10.3.2 llvmpipe `LP_NUM_THREADS=0` 的 barrier count=0 除零
  （第三方库 bug，宿主可复现）；内核放大链为 exec 目标异常退出后调用者槽恢复失败 +
  `lib64.c` 诊断页表空指针二次 #GP → PANIC-0D，另有 exec 目标槽资源泄漏与 waitpid(-1)
  只等首个子进程。内核链路已修（见 `docs/status/evidence-p0-2-glx-exit/README.md`），
  QEMU 两轮共 10/10 轮 glxprobe+glxgears rc=0、无 vector=0/EXCEPTION/PANIC。
- 边界：探针以 LP=0 + cleanup1-3 后 `_exit(0)` 规避 Mesa `XCloseDisplay` bug；带 worker
  线程的 LP=1 清理竞态另见 OPEN-M2-08-03。


## 2026-12-17 新增（P0-2 边界）

### OPEN-M2-08-03（已关闭 2026-12-17）：llvmpipe worker 线程清理竞态（LP_NUM_THREADS=1 偶发 #PF）

- 现象：gate10b 第 2 轮 glxprobe 完成 60 帧后的清理阶段出现一次用户态
  `vector=0xE error=0x14 rip=0x65DC03B3`（位于 `swrast_dri.so`，运行在 0x7292xxxx 的
  worker 线程栈）；内核查到该页 PTE 为 0（`CR2=0x65DC03B3`, `PTe=0x0`）。
- 根因：worker 线程的保存 RIP 所在代码页被 `dlclose/munmap` 回收后，定时器轮转
  仍把该线程上下文恢复到用户态执行。
- 修复（P0-4，2026-12-17）：`kernel/arch/x86_64/uthread64.c` 新增
  `ut_rip_mapped()`（`user_process_current_pml4` + `vmm64_page_present`）；
  `uthread_timer_tick()` 与 `uthread_apply_redirect()` 在恢复/切换线程前校验
  保存 RIP 页是否仍映射，失效则摘除线程槽（`[UTHREAD] drop unmapped ...`），
  不再恢复已解除映射的 RIP。
- 验收：真实 QEMU，Xorg + `LP_NUM_THREADS=1 /bin/glxprobe_lp1` 4/4 轮 rc=0，
  `[LP1-GATE] 4x done`；无 `terminated by exception`、无 PANIC、无
  `vector=0xE error=0x14`；证据 `docs/status/evidence-p04-uthread-unmapped/`。
- 边界：原 #PF 偶发，4 连未触发；本修复是机制层防护（失效 RIP 永不恢复）。
  曾尝试 FUTEX_WAIT 真阻塞方案，在 SMP2 Xorg 出现动态链接器崩溃，已回退未提交。
  `LP_NUM_THREADS=1` + `XCloseDisplay` 仍会触发 Mesa 10.3.2 barrier 除零（已知边界，
  探针用 `_exit(0)` 跳过）。
