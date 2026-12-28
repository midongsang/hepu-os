---
title: VISUAL_SPEC
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: architecture
source_of_truth: rootfs/etc/hepushell/config.hsqml（UI 数值键）、user/apps/desk_shell/desk_shell.c（默认值/色板）、user/apps/k2apps（应用内部）
supersedes: null
---

# Hepu OS 视觉规格表（Visual Spec）

> **2026-12-28 按源码与实跑校正**：S4（2026-12-27）起 64 位默认桌面是 ring3 Hepu Desktop（`/bin/udesk64.elf`，源码 `user/apps/desk_shell/desk_shell.c` + `user/libhepuui` + `user/apps/k2apps/*_gui.c`）。
> 旧版本表里的 `hpdesk.c` / `hs_*` 函数 / `HS_*` 宏属于已退役的内核态 hpdesk（仅 32 位兜底），不再是 64 位现状，已移到文末“历史基线”。
> 运行证据：`docs/status/evidence-verify-head-2026-12-28/`（1920×1080、`ui_scale=100%`，串口打印的实测配置值与下表一致）。

---

## 0. 换算式与缩放档位

- ring3 逻辑尺寸按 `g_ui_scale_pct` 换算：`physical = dip * g_ui_scale_pct / 100`。
- 缩放档位来自 `/data/k2_uiscale`（**100–200%**，默认 100）；自动策略开关是 `/data/k2_uiscale_auto`（`desk_shell.c` 的 `ui_scale_poll()` / `k2_ui_scale_*`）。
- 2026-12-28 实跑：1920×1080 下日志为 `[DESK-SHELL] ui_scale auto boot target=100% active`、`[DESK-SHELL] ui_scale=100% (default/active)`、`display backend switch=1 modes=16 cur=1920x1080 scale=100%`。`display.conf` 里旧的 `scale=150` 不再直接决定 ring3 缩放。

---

## 1. 布局（ring3 `desk_shell.c` 的 `desk_ui_cfg_t`）

默认值在 `ui_cfg_defaults()`（`desk_shell.c:118`），可由 `/etc/hepushell/config.hsqml` 的 `UI { ... }` 整数键覆盖（`load_ui_cfg()` 只解析 `UI` 块里的整数，忽略 `Theme` 块/十六进制/字符串）。
下表“默认”与实跑日志 `[DESK-SHELL] ui cfg loaded ... bar=32 sidebar=10,50 280x500 island=120x28/20 weather=140,160 120x120/36/16 clock=380,200/48/20 cc=360x390 dock_margin=12 radius=12 fonts=12/14/18` 一致。

| 元素 | 配置键 / 常量 | 逻辑值（DIP） | 代码位置 |
|---|---|---|---|
| 顶栏高度 | `UI.bar_height` → `g_ui_cfg.bar_height` | **32** | `desk_shell.c` `ui_cfg_defaults()` / `ui_bar_h()` |
| 时钟岛宽×高 / 字号 | `island_width` / `island_height` / `island_font_size` | 120 × 28 / 20 | 同上 |
| 桌面大时钟位置与字号 | `clock_x=380`、`clock_y=200`、`clock_font_size=48`、`date_font_size=20` | 380, 200 / 48 / 20 | 同上 |
| 控制中心 | `cc_width` / `cc_height` | 360 × 390 | 同上 |
| 侧边栏位置/尺寸 | `sidebar_x=10`、`sidebar_y=50`、`sidebar_width=280`、`sidebar_height=500` | 10, 50 / 280 × 500 | 同上 |
| 侧边栏默认状态 | `sidebar_collapsed` | **1（收起）**，实跑 `panels sidebar=1` | 同上；`read_sidebar_open()` 读持久化 |
| 天气卡尺寸 | `weather_width` / `weather_height` | 120 × 120 | 同上 |
| 天气卡边距 | `weather_margin_right` / `weather_margin_bottom`（卡片到屏右/下缘） | 140 / 160 | 同上 |
| 天气卡字号 | `weather_temp_font` / `weather_desc_font` | 36 / 16 | 同上 |
| Dock | `dock_width` / `dock_height` / `dock_icon_size` | 400 / 64 / 44 | 同上；`dock_prefs` 可被 `/data/k2_dock_*` 覆盖 |
| Dock 底边距 | `dock_margin_bottom` | 12 | 同上 |
| 窗口圆角 | `corner_radius` | 12 | 同上；面板/窗口绘制 helper 使用 |
| 字体档位 | `font_small` / `font_normal` / `font_large` | 12 / 14 / 18 | 同上（`config.hsqml`：`UI.font_small=12` 等） |

**规则**

1. 颜色与面板几何的持久化/运行时改动由 Settings 写 `/data/k2_*`（如 `/data/k2_panel_*`、`/data/k2_dock_*`、`/data/k2_uiscale`），启动时 `desk_shell` 读回；`config.hsqml` 是静态默认值来源。
2. 面板（控制中心/侧栏/天气卡）的位置用逻辑屏尺寸做钳制，UI 缩放到 200% 时不得越界（`ui_clamp` / `desk_shell.c` 面板 helper）。
3. 顶栏右区固定状态位：tray / 天气胶囊 / 网络 / 音量 / 电源等，均为 ring3 自绘（`libhepuui` + 顶层 `g_pal`）。

### 1.1 视觉量阶

当前没有单独的 `HS_SP_*`/`HS_RADIUS_*` 宏族在 ring3 生效（那套宏在已退役的 `hpdesk.c` 顶部）。ring3 的数值集中在 `desk_ui_cfg_t` 默认值 + 各 `k2apps` 内部常量；新增界面优先进 `desk_ui_cfg_t` 或 `libhepuui` 的 `hui_*` 绘图参数，不要再引用 `hs_*` 旧宏。

---

## 2. 颜色与主题

### 2.1 现役色板（`desk_shell.c` `load_pal()`，按 `read_theme()` 选择）

`config.hsqml` 的 `Theme` 块（`background #F0EBE0` 等）是 hpdesk 时代的配置，ring3 的 `load_ui_cfg()` 明确忽略 `Theme` 块；现役色板写死在 `desk_shell.c:5533-5575`：

| 主题 | 分支 | 典型值 |
|---|---|---|
| 默认浅暖（hpdesk 0.69.3 light warm，`theme` 为 0/1/其它） | `else` | topbar `#E8DFD0`、topfg `#3D3226`、side `#FAF6EE`、sidefg `#5C4A32`、muted `#8A7A66`、border `#D4C8B0`、accent `#A87F42`、tile `#C9A96E`、window `#FAF6EE`、title `#E8DFD0`、text `#3D3226`、bg `#1B3D46` |
| `DEEP TEAL`（`theme==2`） | 深色 | topbar `#211F26`、topfg `#F0EBE0`、side `#26232B`、accent `#C9A96E`、window `#1F1D24`、bg `#161B20` |
| `WARM AMBER`（`theme==3`） | 琥珀 | topbar `#F0E0C7`、topfg `#402D1E`、accent `#A56830`、window `#FFF9F0`、bg `#523A2A` |

实跑为默认浅暖主题：顶栏 `#E8DFD0` 羊皮纸色、壁纸深青 `#1B3D46` 底（加载 `/usr/share/wallpapers/wallpaper.png` 512×288 PNG）。
玻璃/软阴影：实跑 `[DESK-SHELL] glass+soft-shadow enabled glass_radius=10 shadow_passes=3`，并打印各槽 `soft shadow slot=16/20/21 mask=...`（顶栏、时钟胶囊、侧栏等）。

### 2.2 终端配色（`user/apps/k2apps/terminal_gui.c`）

| 常量 | 值 | 用途 |
|---|---|---|
| `TERM_BG_COLOR` | `#000000` | 终端内容底 / 窗口内底色 |
| `TERM_FG_COLOR` | `#47E27A` | 终端正文（绿色） |
| `TERM_MUTED_COLOR` | `#5FC98F` | 弱化提示文字 |
| `TERM_FRAME_COLOR` | `#303030` | 终端内容框描边（中性深灰） |
| `TERM_ERR_COLOR` | `#FF9070` | 错误文字 |

> 约束（用户 2026-12 反馈）：终端只在内部正文使用绿色；标题栏、窗口按钮、边框由 `desk_shell` 的统一窗口框架绘制，保持中性深色，不把绿色扩到标题栏。

---

## 3. 阴影与壁纸

- 桌面级浮层（顶栏、时钟胶囊、侧栏、控制中心、天气卡）由 `desk_shell` 用 `glass_radius=10`、`shadow_passes=3` 的软阴影绘制（实跑日志见上）；窗口阴影由 ring3 窗口框架统一处理。
- 壁纸：`/usr/share/wallpapers/wallpaper.png`（512×288 PNG）经 ring3 `user/apps/desk_shell/wp_png.c` 解码显示；壁纸/外观配置由 `desk_shell` 持久化在 `/data/k2_*`（如 `/data/k2_display.conf`）。
- 旧文中的 `hs_sh_paint()` 槽位表（`HS_SHC_N=4`、10 MB 缓存、`KHEAP_SIZE=32MB` 提醒）是 hpdesk 实现细节，见文末历史基线。

---

## 4. 启动链路画面连续性（沿用）

UEFI 引导器的加载屏通过 `0x6010 = "HLDY"` 交接给内核保留，直到桌面第一帧覆盖；详见 `BOOT_FLOW.md` 3.1。ring3 OOBE/锁屏的纸面底色 `#DADAD2` 在 `desk_shell.c` 的 OOBE/锁屏绘制中（2026-12-27 P1-1）。实跑首启（无 `/account.conf`）显示 OOBE “创建你的账户 步骤 4/4”，页脚“赫普 OS 0.69.3”。

---

## 5. 一致性状态与落地规则

- **先改码后登记**仍适用：新增视觉数值先进 `desk_ui_cfg_t` 默认值（或 `config.hsqml` UI 键），再在绘制里引用；不要写死两套。
- 现役已知欠账：`config.hsqml` 的 `Theme` 块与 ring3 `load_pal()` 的色板是两套来源（ring3 只认后者）；`VISUAL_SPEC` 里旧 hpdesk 的阴影槽/令牌数值不再驱动 64 位桌面。
- 应用窗口布局（默认/最小尺寸、全屏资格等）不在本表，见 `WINDOW_LAYOUT_SYSTEM.md` 与 `user/apps/desk_shell/desk_shell.c` 的 `g_app_specs`（9 个内置应用，实跑 `app specs n=9`）。

---

## 6. 历史基线（S4 前的内核态 hpdesk，已退役；原文摘要保留）

以下数值仅适用于已不在 64 位构建中的 `kernel/shared/desktop/hpdesk.c`（32 位兜底或历史参考），不要当作 ring3 现状：

| 项 | 旧 hpdesk 值 |
|---|---|
| 顶栏/胶囊 | `UI.bar_height` 32（宏 `HS_BAR_HEIGHT_DEFAULT=32`）、`island_width` 120、`island_height` 28、`hs_s(15)` 圆角 |
| 控制中心/侧栏/天气 | 360×390 / 280×500 / 120×120，天气边距 140/160 |
| 面板半透明 | `HS_PANEL_TOP_BAR`/`HS_PANEL_DYNAMIC_ISLAND` 合成不透明度 224/255，其余 255 |
| 阴影槽 | `hs_sh_paint(slot,x,y,w,h,rc,div)`；`HS_SHC_N=4`（控制中心/侧栏/胶囊/天气卡），约 10 MB 缓存；窗口阴影半径 `min(w,h)/18` 钳 10–40、`off=3`、`pad=3r+6` |
| 终端旧配色 | `#121814` 底 / `#8FD6B0` 正文 / `#C9A96E` 强调 / `#1A211C` 输入条（已被 `terminal_gui.c` 现值取代） |
| 设计令牌 | `HS_SP_*` / `HS_RADIUS_*` / `HS_ICON_*` / `HS_CONTROL_*` / `HS_WEATHER_PAD`（hpdesk.c 顶部） |
| 历史基线工具 | `tools/regress/desktop_visual.sh` + `compare_visual.py`（面向 hpdesk；ring3 的新视觉基线见 `docs/status/` 12 月证据） |