---
title: P3 desk_shell 配置驱动面板几何/字号（/etc/hepushell/config.hsqml UI 键）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P3 desk_shell 配置驱动面板几何/字号（2026-12-28）

> 起因：`OPEN-DESK-SHELL-02` 剩余 P3 中“面板几何/字号由 `config.hsqml` UI 键驱动”长期硬编码；本轮按 hpdesk 0.69.x `config.hsqml` 的 UI 默认值接入 `desk_shell`，并回归默认 100%、默认 200% 与一组非默认自定义配置。
> 结论：**该子项已完成并留证**：`desk_shell` 启动读取 `/etc/hepushell/config.hsqml` 的 `UI { key: 整数 }` 块，驱动顶栏/时钟岛/托盘胶囊、侧栏、天气卡、桌面时钟、控制中心、Dock 的几何与字号/圆角；默认配置行为与 hpdesk 默认值一致。未改内核、无新增 syscall/ABI、无配置热重载（设置里的 Dock 宽/高/图标仍按原逻辑热更新并优先于 config 默认）。`OPEN-DESK-SHELL-02` 整体仍开放（灵动岛展开态需拍板、每应用规格、触摸/捏合、驱动在线检查等未做）。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | 新增 `desk_ui_cfg_t g_ui_cfg` 与内置默认值、`load_ui_cfg()`、`ui_cfg_assign()`、`ui_clamp/ui_bar_h/ui_radius/ui_font_small/normal/large/dock_margin_bottom/sidebar_x/y/w/h`；启动打印 `[DESK-SHELL] ui cfg loaded path=... bar=... ...`。顶栏高度/inset/图标命中/工作区点/时钟岛与托盘胶囊；侧栏 x/y/w/h、圆角、字号、紧凑网格起点；天气卡 `weather_card_geom()` 与重绘；桌面时钟坐标/字号；控制中心 `cc_geometry()` 与响应式布局；Dock 底部边距与 config 默认宽/高/图标回落。 |
| `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md`、`docs/planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md`、`docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md` | 状态/规划同步。 |
| `docs/status/evidence-hpdesk-p3-ui-config-2026-12-28/` | 18 张截图 + 3 份串口 + 3 份 stdout + 脚本 + 构建/镜像/门禁/系统调用/文档日志 + 哈希 + README。 |

## 2. 配置键与语义

### 2.1 解析口径
- 只解析 `UI { ... }` 块内 `key: 整数` 行；忽略 `Theme`/`Panel`/`Panels` 块、字符串、`#RRGGBB` 十六进制、`//` 注释及其他非整数值。
- 文件缺失/打开失败：打印 `ui cfg missing ... using builtin defaults` 并回落内置默认；键缺失或非整数保留该键默认值。
- 内置默认与 `rootfs/etc/hepushell/config.hsqml` 一致：`clock 380,200/48/20`；`weather margin 140,160 / 120×120 / temp 36 / desc 16`；`sidebar 10,50 / 280×500 / collapsed=1`；`cc 360×390`；`bar_height=32`；`island 120×28 / font 20`；`dock 400×64 / margin 12 / icon 44`；`corner_radius=12`；`fonts 12/14/18`。
- 启动日志（串口证据）：`[DESK-SHELL] ui cfg loaded path=/etc/hepushell/config.hsqml bar=... sidebar=... island=... weather=... clock=... cc=... dock_margin=... radius=... fonts=...`。

### 2.2 已接入键（29 个）
| 分组 | 键 | 作用与钳制 |
|---|---|---|
| 桌面时钟 | `clock_x` `clock_y` `clock_font_size` `date_font_size` | 逻辑坐标绘制主时钟与日期；保留原防越界夹取（`cx≥20`、`cx≤fw/8`、高缩放 y 随 `fh/768` 缩放、日期宽≤360/屏余宽）。 |
| 天气卡 | `weather_margin_right` `weather_margin_bottom` `weather_width` `weather_height` `weather_temp_font` `weather_desc_font` | 沿用 hpdesk 语义：`x=fw-margin_right`、`y=fh-margin_bottom` 为卡片左上锚点，再钳制整卡在屏内 8px 边距；`temp_font 18..48`、`desc_font 10..24`。默认 100% 卡片由旧硬编码 152×106(x858,y642) 改为 120×120(x884,y608)。 |
| 侧栏 | `sidebar_x` `sidebar_y` `sidebar_width` `sidebar_height` `sidebar_collapsed` | `x∈[0,fw-160]`、`y∈[0,fh-120]`、`w 160..640` 且不超 `fw-x-8`、`h 120..900` 且不超 `fh-y-4`；`/data/k2_sidebar_open` 缺失时默认 `!sidebar_collapsed`。紧凑模式（逻辑高<420）保持 3 行网格，起点改为 `y+58` 避免 `Applications` 标题压首行图标。 |
| 控制中心 | `cc_width` `cc_height` | 宽 `280..640`、高 `300..700`，再按屏与顶栏 inset 钳制（默认 100% 360×390；200% 逻辑 512×384 高度仍钳到 322）。`cc_margin_right`、`cc_y` 未接入（hpdesk 在 `hpdesk.c:8547` 同样不读固定 `cc_y`，而是与顶栏下沿对齐）。 |
| 顶栏/时钟岛 | `bar_height` `island_width` `island_height` `island_font_size` | `bar_height 24..64`；FULL/COMPACT 顶部内容起点 `8+bar_height+4`（HIDDEN 保持 8）；顶栏图标/工作区点/托盘胶囊按 `bar_h` 垂直居中；时钟岛宽/高/字号按配置并在窄屏上限幅（dense/compact 回退）。 |
| Dock | `dock_width` `dock_height` `dock_margin_bottom` `dock_icon_size` | `dock_margin_bottom 0..60` 驱动命中/布局/绘制；宽/高/图标仅在 `/data/k2_dock_*` 设置文件缺失时作为默认偏好（映射到原选项索引，默认 400/64/44 → 212），Settings 已写盘时仍以 Settings 为准。 |
| 全局外观 | `corner_radius` `font_small` `font_normal` `font_large` | 圆角 `4..28`；字号 small `8..18`、normal `10..24`、large `12..30`；接入侧栏卡片/标题/标签、控制中心面板与导航/页脚/砖块/设备行、天气卡文字。 |

### 2.3 配置驱动后的响应式适配（避免“默认更窄”产生新截断/重叠）
- 文本：新增 `draw_text_shrink()` / `draw_text_right_shrink()`（逐级缩字号到下限，不截断关键状态），用于天气卡主/副文案（`No network`、`Offline - tap card` 在 120 宽完整）、控制中心 QUICK 砖标题/值/提示、DEVICES 行值与详情、亮度行右值。
- QUICK（`h<370`）：隐藏亮度区，VOLUME 标签/右值在 `y+236`、轨道 `y+252`，让开第三行砖底（`y+230`）与页脚按钮（`y+h-50`）；200% 高度 322 实测不重叠。
- DEVICES：`h<368` 四行卡压缩为 `y+50+idx*44`、高 40，`OPEN SETTINGS`/`TASK MANAGER` 移到 `y+228..264`，页脚 `y+272..308` 完整；`h<460` 仍隐藏底部说明行。
- AUDIO：`h<388` 卡片改为 `y+206`、高 `h-260`（底边停在页脚上方 4px），内容用 3 行紧凑摘要（`OUTPUT DEVICE` / `NO AUDIO OUTPUT` / `NO AC97 - VOLUME/MUTE DISABLED`；有音频时第二行为 `AC97 AUDIO`，第三行显示状态与音量）。200% 高度 322 实测不再盖住页脚。
- 侧栏 Weather 页：默认 500 高时页脚仍在 `y+424/y+442`；配置更矮时上移为 `sh-34/sh-16`；`sh<436` 时隐藏两行页脚，避免溢出面板（如自定义 440 高时页脚在面板内完整显示）。

## 3. 验证（最终 clean 构建与镜像，2026-12-28）

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c`、`legacy/libtest.c`）；`make -C kernel/arch/x86_64 -j4` rc=0（内核源码未改，产物未重建）。
- 最终镜像 `/tmp/hepu64_single.img` sha256 `852b0ea60ba786abc43d26d78cfb9f6c2c3984e3ea70caad2ce3b16f8d250954`；`/tmp/hepu64_build/rootfs.ext2` sha256 `28f7da9fcc3da4639ce0ada04481f1ae82292626b1eacc09727b965d222aec2f`；内核 `build_x86_64/hepu-kernel64.bin` sha256 `ca4a9cd35a63c72486060e130cfd3373773ec26c49f14679b0261d16c5f5c8fa`（未改）；`user/build/udesk64.elf` sha256 `f1541ab9e8cc763187741183574128a0c3d7baf36f019347c656d23b896fca32`；`user/apps/desk_shell/desk_shell.c` sha256 `efc4e68f19494ad45dc85d810ade238050133298ec5988a2a8637f25ebf812e6`（全表见证据 `image-sha256.txt`）。
- QEMU 1024×768 SMP2 最终 fixture 3 组交互、18 张截图、3 份串口，`PANIC/EXCEPTION/STACK SMASH` 计数均为 0：
  - **100% 默认配置（`base100`，6 图）**：串口 `ui cfg loaded ... bar=32 sidebar=10,50 280x500 island=120x28/20 weather=140,160 120x120/36/16 clock=380,200/48/20 cc=360x390 dock_margin=12 radius=12 fonts=12/14/18`；空闲桌面、侧栏 Apps、控制中心 QUICK/DEVICES/AUDIO、侧栏 Weather 全部完整。
  - **200% 默认配置（`base200`，6 图）**：串口 `logical=512x384 scale=200%`；覆盖空闲桌面、紧凑侧栏 Apps（标题不压首行）、控制中心三页（高度钳到 322：QUICK 不叠字、DEVICES 四行+按钮+页脚、AUDIO 紧凑卡不盖页脚）、紧凑侧栏 Weather（高度 330 全内容在面板内）。
  - **自定义 100% 配置（`custom100`，6 图）**：串口 `ui cfg loaded ... bar=40 sidebar=30,64 300x440 island=140x30/18 weather=176,190 160x130/28/14 clock=90,150/40/16 cc=420x460 dock_margin=24 radius=8 fonts=11/13/17`，`dock prefs ... idx=212 (persist=1 source=config)`；截图验证顶栏加高、岛加宽/字号、天气卡 160×130 与字号、时钟位置/字号、侧栏位置/宽高/圆角/字号、CC 420×460 三页、侧栏 Weather 440 高页脚内收、Dock 边距上移。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`。
- 证据：`docs/status/evidence-hpdesk-p3-ui-config-2026-12-28/`（18 截图 + 3 串口 + 3 stdout + 脚本 + 构建/镜像/门禁/系统调用/文档日志 + 哈希 + README）。

## 4. 边界与后续

- 配置只在 `desk_shell` 启动时读取一次，未做运行中热重载；Dock 宽/高/图标仍由 Settings 的 `/data/k2_dock_*` 热更新优先。
- `cc_margin_right` / `cc_y` 未接入（hpdesk 控制中心对齐顶栏下沿，不使用固定 `cc_y`），其余 `UI` 键已接入。
- 测试覆盖默认 100%、默认 200% 与一组自定义 100%；125%/150% 缩放与自定义配置叠加 200% 未逐一重拍；极窄 `sidebar_width`/极矮 `sidebar_height` 的逐值枚举未做（`sh<436` 时 Weather 页脚按设计隐藏；非紧凑侧栏核心内容按约 400 逻辑高设计）。
- `OPEN-DESK-SHELL-02` 其余 P3（灵动岛展开态需产品拍板、每应用 default/min/fullscreen/rank 规格、联网驱动仓库检查通知、触摸手势/捏合硬件依赖、EDID DPI>200 实机/定制 EDID、图标托盘 >12 行滚动与跨区聚焦自动化）与既有 P2 项保持开放；本轮未改内核，无新增 syscall/ABI。
