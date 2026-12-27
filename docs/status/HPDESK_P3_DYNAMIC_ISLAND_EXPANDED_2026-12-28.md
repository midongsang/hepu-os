---
title: P3 desk_shell 灵动岛展开态（点击打开 / 360×120 缓动 / 时间·日期·天气·CPU·MEM·WiFi）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P3 desk_shell 灵动岛展开态（2026-12-28）

> 起因：`OPEN-DESK-SHELL-02` P3 剩余项“灵动岛展开态”长期未迁，旧 ring3 行为是点击顶栏中央时钟岛直接打开通知中心；用户本轮拍板：**“灵动岛展开态，点击就打开。”**
> 结论：**灵动岛展开态已完成并留证**。点击顶栏中央时钟岛按 hpdesk `hs_dynamic_island_render` / `hs_island_tick` 语义缓动展开为居中 360×120 浮层（时间大字号 + 日期 + 实时天气 + CPU/MEM/WiFi 状态条）；再次点击岛内、点击外部、右键或 ESC 收起；动画期间仍可再次点击岛切换。通知中心不再由时钟岛直接打开，仍保留控制中心 `Notifications` 按钮与桌面 toast 两个入口。`OPEN-DESK-SHELL-02` 整体仍开放（每应用规格、触摸/捏合、联网驱动仓库更新通知、EDID DPI>200 实机、托盘滚动/跨区聚焦自动化等未做）。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | 新增 `g_island_expanded / g_island_t / g_island_target` 与 CPU/MEM 采样状态；`island_ease_out_cubic()`、`island_geometry()`（绘制/命中/点击共用矩形）、`island_set_expanded()`、`island_anim_tick()`、`island_stats_poll()`；`draw_clock_island()` 统一 FULL/COMPACT 收起态与展开态绘制；顶栏时钟点击由“打开通知中心”改为“切换灵动岛展开态”；`overlays_handle_mouse()` 展开态模态命中（岛内收起/外部收起/右键收起）；`overlays_handle_key()` ESC 收起；锁屏进入自动复位；`g_island_layer_px` 扩大为 `768×256`（覆盖 200% 展开态物理 720×240）。 |
| `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md`、`docs/planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md`、`docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md` | 状态/规划同步。 |
| `docs/status/evidence-hpdesk-p3-island-2026-12-28/` | 21 张截图 + 3 份串口 + 3 份 stdout + 脚本 + 构建/镜像/门禁/系统调用/文档日志 + 哈希 + README。 |

## 2. 实现口径（对齐 hpdesk，并使用 ring3 真实数据）

### 2.1 几何与缓动
- 收起态沿用配置驱动时钟岛：`clock_width = topbar_geometry().clock_w`（默认 120，dense 108/140 上限），`height = clamp(island_height,20,bar_h)`，居中于顶栏槽位；描边 hover/open 用 accent，收起态保留未读通知圆点。
- 展开态目标来自 hpdesk `hs_island_rect`：逻辑 `360×120`（不随 `UI.island_*` 配置改变，展开为大卡），按当前逻辑屏钳制 `w≤fw-16`、`h≤fh-bar_top-8`；顶部固定在 `y=8`，由顶栏上沿向下展开；圆角保持顶栏岛 15/16。
- 缓动同 hpdesk：`ease_out_cubic(t) = 100 - (100-t)^3/10000`，`island_anim_tick()` 每次主循环 `±8`（hpdesk `hs_island_tick` 同值，约 120ms @60fps；本循环 10ms/tick 名义约 130ms，QEMU TCG 下玻璃模糊每帧较慢）。每 tick 置 `g_redraw` 并打印 `[DESK-SHELL] island t=... target=...`。
- 层级：`draw_topbar()` 在窗口之后绘制，`draw_clock_island()` 移到右侧胶囊与托盘胶囊之后，展开态压在所有顶栏元素与窗口之上；200% 逻辑 512×384 下展开面板物理 720×240，位于顶栏下方并覆盖中央顶栏区（模态浮层，点外部即收起）。

### 2.2 展开态内容（`g_island_t >= 50` 时显示）
- **时间**：28px 主色 `g_pal.topfg`，左上 `x+20`。
- **日期**：14px 次色 `g_pal.muted`，使用 `clock_date()`（英文/中文随 `/lang.conf` 本地化）。
- **天气**：14px 右对齐，来自实时 `g_weather`（`weather_make_main()` → `气温°C 天气`，如 `No network`/`Weather N/A` 无数据时如实显示），不写死 hpdesk 演示值 `26C Cloudy`。
- **系统状态条**：12px，`CPU n%  MEM n%  WiFi On/Off/N/A`；CPU/MEM 来自 `SYS_TASK_SAMPLE`（与 tasks_gui 同一 ABI）：内存为 `mem_used_bytes*100/mem_total_bytes`，CPU 为两次采样 `busy_ticks` 差分 / `(dt_ms*ncpu)`，首拍仅建基线 CPU 显示 `-`；WiFi 来自 `SYS_SYSTEM_STATUS.net_devices/net_link`（无网卡为 N/A）；不写死 hpdesk 演示的 `35%/60%`。
- 文字块高 `28+6+14+6+12=66`，在岛上/下至少 12px 内边距内垂直居中；日期与天气用 `draw_text_fit` / `draw_text_right_shrink` 防重叠，状态条 `draw_text_shrink` 防越界。

### 2.3 交互语义与入口关系
- **打开**：收起态点击时钟岛（`TB_ICON_CLOCK`）→ `close_all_popovers()` 后 `island_set_expanded(1, "topbar-clock")`，打印 `[DESK-SHELL] island expanded=1 target=100 source=topbar-clock` 与 `topbar click=clock island=1 target=100`。
- **收起**：展开态点击岛内（`island expanded=0 target=0 source=island-click`）、点击外部（`island expanded=0 target=0 source=outside-click`，这一次点击被吞掉不穿透窗口/顶栏）、右键（`source=outside-right`）、ESC（`island expanded=0 target=0 source=esc`，并打印 `overlay close key=ESC`）；`overlays_handle_mouse()` 在展开态为模态，鼠标事件全部被岛层消费；收起动画期间不拦截后续输入。
- **其它复位**：`lock_enter()` 立即复位 `g_island_expanded/g_island_t/g_island_target`，解锁不残留展开态。
- **通知中心**：时钟岛不再直接打开通知中心；入口仍为控制中心 `Notifications` 按钮（`cc button=notifications center=1`）与桌面 toast 点击（`notif center open=1 source=toast`）。`open/close/滚动` 逻辑未改。

## 3. 验证（最终 clean 构建与镜像，2026-12-28）

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c`、`legacy/libtest.c`）；`make -C kernel/arch/x86_64 -j4` rc=0（内核源码未改，产物未重建）。
- 最终镜像 `/tmp/hepu64_single.img` sha256 `352dc8217505309f6f1d60e16b6fb669a4a2176053d138409f3b3d3d89c62bdc`；`/tmp/hepu64_build/rootfs.ext2` sha256 `389655ded14742badecec773ed9aad7acdebd493c92edceb2aa340089d7827b9`；内核 `build_x86_64/hepu-kernel64.bin` sha256 `ca4a9cd35a63c72486060e130cfd3373773ec26c49f14679b0261d16c5f5c8fa`（未改）；`user/build/udesk64.elf` sha256 `1d2fc94c9de1ec9b8cf7a3dbba9dca3e77d6372f08d297a3021e9706d3bdaef3`；`user/apps/desk_shell/desk_shell.c` sha256 `10d351f13b12ed5a70ffcd9c35f6555582a517a63d31b4d52a4336c6bae52b9e`（全表见证据 `image-sha256.txt`）。`udesk64.elf` PT_LOAD RW MemSiz `0xc59411`（12,948,497 字节，约 12.35 MiB）仍低于内核 `ELF64_MAX_LOADSZ` 16 MiB。
- QEMU 1024×768 SMP2 最终 fixture 3 组交互，每组 7 张截图 + 1 份串口，共 21 图 + 3 串口；`PANIC/EXCEPTION/STACK SMASH/General protection/Page Fault` 计数均为 0。交互脚本等待串口出现 `island t=100 target=100` 或 `island t=0 target=0` 后再截图，确保落定：
  - **100% 默认配置（`base100`，7 图）**：点顶栏中心 `(512,24)` 展开（`glass slot=1 blur=360x120`）；串口 `island expanded=1 target=100 source=topbar-clock` → `topbar click=clock island=1 target=100`、岛内点 `(512,70)` `island expanded=0 target=0 source=island-click`、外部点 `(300,300)` `island expanded=0 target=0 source=outside-click`、ESC `island expanded=0 target=0 source=esc` + `overlay close key=ESC`、再次点击重新展开；截图 01 idle / 02 展开 / 03 展开 live 状态（CPU 数值随采样变化）/ 04 点击岛内收起 / 05 点外部收起 / 06 ESC 收起 / 07 重启后再展开。展开图时间/日期/天气 `No network`/状态条完整，无叠字或截断。
  - **200% 默认配置（`base200`，7 图）**：逻辑 512×384，物理顶栏岛点击 `(512,48)`；展开物理 `720×240`（串口 `glass slot=1 blur=720x240 r=20`），岛内点 `(512,140)`、外部点 `(200,500)`；7 图展示收起/展开/再次展开状态，200% 字体放大后四行内容完整在面板内、圆角干净；`g_island_layer_px` 768×256 覆盖最大物理尺寸无越界。
  - **自定义 100% 配置（`custom100`，7 图）**：`bar_height=40`, `island_width=140`, `island_height=30`, `island_font_size=18`，点击 `(512,28)`；收起态保持自定义 140×30 岛与 18px 时钟，展开态仍按 hpdesk 目标 360×120，内部布局/字体与默认一致；收起后恢复 140×30，无残留。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`。
- 证据：`docs/status/evidence-hpdesk-p3-island-2026-12-28/`（21 截图 + 3 串口 + 3 stdout + 脚本 + 构建/镜像/门禁/系统调用/文档日志 + 哈希 + README）。

## 4. 边界与后续

- 仅验证 1024×768 下默认 100%、默认 200% 与自定义 100%；125%/150% 缩放、800×600/1600×1200 其它分辨率与自定义配置叠加 200% 未逐一重拍；展开目标尺寸按逻辑屏钳制，极窄屏（逻辑宽 <376）会收窄面板，未枚举极窄极端值。
- 展开态玻璃实际每帧重算壁纸模糊（slot 1 随尺寸变化），QEMU TCG 下帧耗时较真实硬件慢，动画落定约 1s 级；名义 tick 节奏与 hpdesk 相同（±8，约 120ms @60fps）。GPU/真实硬件帧率未测。
- CPU/MEM 每 25 主循环 tick 采样一次（名义约 250ms，QEMU 下随主循环帧耗时）；首次采样仅建立 CPU 基线，短时打开可能先看到 `CPU -%`；`SYS_TASK_SAMPLE` 不可用时显示 `-`，不伪造。
- 通知中心不再由时钟岛点击打开（用户拍板点击岛=展开），仍由控制中心 Notifications 按钮与桌面 toast 打开；未新增独立通知铃铛图标。
- `OPEN-DESK-SHELL-02` 其余 P3（每应用 default/min/fullscreen/rank 规格、触摸手势/捏合硬件依赖、联网驱动仓库检查通知、EDID DPI>200 实机/定制 EDID、图标托盘 >12 行滚动与跨区聚焦自动化）与既有 P2 项保持开放；本轮未改内核，无新增 syscall/ABI。
