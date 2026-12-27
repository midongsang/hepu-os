---
title: "hpdesk 能力迁入 S3e-4：面板真毛玻璃模糊、窗口/面板软阴影与外高光、组件 VOLUME/NETWORK 收口"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3e-4：毛玻璃、软阴影与外高光、系统卡 VOLUME/NETWORK（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）。承接 S3e-1（Panels 6 开关 + 系统组件）、S3e-2（联网天气）、S3e-3（悬停展开图标 Dock 与 Panels 宽高/图标配置）。本切片完成后 **S3e 计划内功能项全部完成**；S4 的最终命名（`hpdesk`/`udesk`）与旧 `kernel/shared/desktop/hpdesk.c` 处置仍留给用户拍板，本轮未删旧桌面、未改内核。

## 1. 源码盘点事实（防止虚报迁移）

- 读 `kernel/shared/desktop/hpdesk.c` 的 `hs_panel_render`（约 2405–2440 行）：`switch (w->type)` 只有 `HS_WIDGET_CLOCK`、`HS_WIDGET_CPU`、`HS_WIDGET_MEMORY`、`HS_WIDGET_WORKSPACES` 四个有效 case，其余落 `default: x += 40;`；`hs_panel_registry_init`/`hpdesk_add_widget` 实际只加入 WORKSPACES/CPU/MEMORY/CLOCK。
- `HS_WIDGET_VOLUME`、`HS_WIDGET_NETWORK`、`HS_WIDGET_CUSTOM`（及枚举中的 BATTERY）只在 `hpdesk.h` 枚举与 `hpdesk.c` 配置解析中出现，**在 hpdesk 自身没有渲染器**。因此本切片不虚构“迁移了 hpdesk 的 Volume/Network/Custom 组件”：
  - ring3 桌面大时钟/日期（S2b③a 已迁，受 Panels `DESKTOP CLOCK` 控制）与系统卡 CPU/MEMORY/工作区/电池（S3e-1）已覆盖 hpdesk 有真实渲染器的组件。
  - 系统卡新增两行**来自 `SYS_SYSTEM_STATUS` 真实快照**的状态：`VOLUME`（无 status 或 `!audio_ready` 显示 `N/A`，`audio_muted` 显示 `MUTED`，否则 `<vol>%`）与 `NETWORK`（`net_devices>0 && net_link==1` 显示 `LINK UP`（中文 `网络已连接`，`g_pal.ok` 绿色），`net_link==0` 显示 `LINK DOWN`（`网络未连接`），无网卡 `N/A`）。语言目录已有对应词条（617 条不变）。
  - 系统卡逻辑高度 `124→168`（`cw=176`，`y=topbar_inset()+12`），`widget_ws_rect` 工作区方块坐标未变；100% 与 200% 下与右下天气卡（底边上移 126）均不重叠。VOLUME/NETWORK 同时已有顶栏状态图标与控制中心滑条/状态卡承载。

## 2. 毛玻璃模糊（`desk_shell.c`）

- 对照 hpdesk `hs_panel_glass_build/blit`（2282–2385 行，`PGLASS_RADIUS=10`、分离水平+垂直滑窗、只采样纯壁纸层）实现 `glass_panel` / `glass_card`：
  - 采样源严格为 `g_bg_cache`（纯壁纸物理像素缓存，不含窗口/桌面时钟），做 Pass H（读壁纸写共享 `g_glass_scratch`，全局边界钳制，窗口长 `n=2*br+1`）+ Pass V（读 scratch 写槽位缓存 `gs->px` 并同时混入 `tint` 与 `tint_a`）。
  - 模糊半径 `br=(10*sc)/100` 钳 3..32（100% 为 10、200% 为 20）；面板卡 `tint_a=206`、Dock 容器 214、顶栏 210、内时钟岛 216（略透明于顶栏以区分层次）。`g_bg_cache` 不可用时回退 `fill_round_rect` 纯色。
  - 缓存与内存：12 个 `glass_slot_t` 槽（缓存物理 `pw*ph` 像素、几何/颜色/`br`/`sc`/`bg_ver` 键）；`heap_scratch_grow` 用 `SYS_BRK` 按页对齐只增不减扩展进程堆（不 free）；`build_bg_cache` 重建后递增 `g_bg_ver`，壁纸/主题/布局/缩放切换或槽位尺寸变化才重算模糊，命中直接拷贝。串口打印 `[DESK-SHELL] glass slot=%d blur=%dx%d r=%d tint_a=%d (wallpaper blur)` 与一次性 `glass+soft-shadow enabled glass_radius=10 shadow_passes=3`。
- 接入位置：
  - `draw_topbar` FULL 整条胶囊（`slot=0`）与中央时钟岛（`slot=1`，`shadow=0`）；内容层去掉旧实心底色，改走 `composite_layer_a(..., 255)`（透明像素不覆盖玻璃）。
  - `draw_topbar_compact` 左/中/右三胶囊（`slot=0/1/2`），同样无底色内容层 255 合成。
  - 展开侧栏主卡（`slot=3`，收起 30×72 把手仍 `draw_card`）、天气卡（`slot=4`）、系统组件卡（`slot=5`）、任务条（`slot=6`）、Dock 展开容器（`slot=7`）、独立程序启动器主卡（`slot=8`）、控制中心主卡（`slot=9`）。

## 3. 软阴影与外高光（`desk_shell.c`）

- 对照 hpdesk `sh_build`（3639 行起）与 `hs_window_outer_highlight` 实现 `soft_shadow_phys` 与 `stroke_round_blend_phys`：
  - 物理坐标生成圆角掩膜（中心到圆角圆心 `dx²+dy²<=rc²` 判定环带，内部 alpha=0），跑 **3 遍分离盒式模糊**（`sh_u8_box_h/v`），`br=mn/18` 钳 10..40 且 `<=mn/4`、`pad=3*br+6`。
  - 28 个 `shadow_slot_t`（`uint8_t` alpha 掩膜缓存）：槽位 0..15 给窗口（`sh_slot = w - g_wins` 钳 0..15，窗口移动只改 blit 坐标、不重建掩膜），16..27 给各玻璃面板；按尺寸/`br` 缓存命中复用。
  - blit 跳过窗口/面板本体矩形内部像素，只在外圈环带按 `a=(mask*gain)>>8` 与背景做 `blend_rgb(drow, 0, a)`；窗口 gain 焦点 132 / 非焦点 88，面板 gain 80。
  - 窗口外观改为：软阴影 + 1px 圆角外框（焦点 `g_pal.border`）+ 阴影开启时外圈 1px 圆角白色 alpha=20 高光（`stroke_round_blend_phys`）；删除了旧 `ox+5,oy+8` 单色块硬阴影与 `-2` 外扩粗框。
  - 统一受 `g_disp_cfg.shadow`（Settings → Display `WINDOW SHADOWS` 开关写 `/data/k2_display.conf`）控制：关闭时窗口软阴影、窗口外高光与面板/Dock 软阴影同时不画，开启即恢复。

## 4. QEMU 验收中发现并已修的视觉缺陷

1. **内时钟岛阴影压顶栏 + 玻璃顶部白线**：初版内时钟岛 `shadow=1` 在顶栏胶囊内投下左右两条暗带，且 `glass_panel` 顶部 `y+1` alpha=48 白高光条让时钟岛和底部任务条上沿出现突兀白线。已去掉 `glass_panel` 的顶部高光条（保留 1px `draw_round_outline` 描边），内时钟岛改 `shadow=0`；外顶栏自身阴影保留。
2. **200% 圆角描边尖角外凸（既有 `draw_round_outline` bug）**：`draw_round_outline` 把 `x/y/w/h` 乘了 `ui_scale_pct` 转物理像素，却漏乘 `r`，导致 200% 下描边圆角半径只有玻璃填充半径的一半，四角露出 L 形尖角。已让 `r` 同步按 `us` 缩放，并在 `glass_panel` 内把物理 `pr` 钳到 `min(pw,ph)/2`、blit 行内缩统一调用 `round_rect_inset(ry, ph, pr)`，保证填充与描边圆角逐像素一致；200% 四角与 Settings 窗口圆角复测干净。

## 5. QEMU 验证（1024×768，SMP 2，最终源码重建镜像）

最终源码 `make -C user -j4` rc=0、0 error/0 warning；`tools/make_single_img64.sh` rc=0。未改内核、未重编内核。测试镜像 `skip_oobe=1`；100% 会话挂 `-nic user,model=e1000` 与 `-audiodev none,id=au0 -device AC97,audiodev=au0`（实测 `status ... audio=1 vol=75 mute=0 netdev=1 link=1`）；200% 中文预置 `/data/k2_uiscale=200` 与 `/lang.conf=zh`。最终镜像证据均出自本次最后一次构建。

| 场景 | 结果 | 证据 |
|---|---|---|
| 100% 默认壁纸桌面/侧栏玻璃 | 顶栏/系统卡/天气卡毛玻璃生效，系统卡 `VOLUME 75%` / `NETWORK LINK UP`（或中文对应）无重叠；侧栏展开毛玻璃+软阴影 | `01-desktop-default-glass-100.png`、`02-sidebar-glass-100.png`、`100-serial.txt` |
| 100% SANTORINI 照片壁纸换壁纸重算 | Settings Appearance 点击 SANTORINI → `wallpaper=2`、16 帧淡入完成，`g_bg_ver` 递增后顶栏/卡片/Dock 玻璃槽自动重算（串口重新打印各 `glass slot=...`），橙色建筑与蓝天在顶栏与卡片下柔和模糊 | `03-settings-window-soft-shadow-santorini.png`、`08-desktop-clean-santorini-glass.png`、`100-serial.txt` |
| 100% 玻璃 Dock 悬停展开 | 悬停底部展开 7 图标并放大，`glass slot=7` 与 `soft shadow` 日志出现，玻璃容器圆角干净无高光白线 | `04-dock-glass-hover-santorini.png` |
| 窗口阴影开关 OFF/ON | Settings → Display `WINDOW SHADOWS`：OFF 打 `display set-shadow shadow=0 ... save=ok` 与 `display cfg shadow=0`；窗口下沿 y=664 像素由 `(181,179,179)` 变为无阴影壁纸 `(237,234,235)`；ON 后恢复 `(181,179,179)` 与 `shadow=1` | `05-display-shadow-on.png`、`06-display-shadow-off.png`、`07-display-shadow-restored.png`、`verify_shadow.py`（带断言脚本） |
| 200% 中文桌面与圆角修复 | 物理 1024×768、逻辑 512×384@200%；玻璃模糊半径物理 20（`blur=352x336 r=20`），组件卡扩高后 `音量 75%` / `网络 网络已连接` 清晰无重叠；圆角尖角外凸已消除；悬停非工作区点区展开 800×164 物理玻璃 Dock | `09-200zh-desktop-glass.png`、`10-200zh-dock-glass.png`、`200zh-serial.txt` |
| 200% Settings 窗口 | 窗口圆角描边干净、软阴影正常，中文紧凑页可读（截图中底部 Dock 因光标仍在底部 60 逻辑像素悬停带内而保持展开，属 S3e-3 既定行为） | `11-200zh-settings-window-shadow.png` |
| 门禁（最终源码镜像） | `gate64.py --mode desktop --smp 2 --img ... --workdir ...` PASS；`gate64.py --mode shell --smp 2 --img ... --workdir ...` PASS | `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`gate64-desktop-serial.txt`、`gate64-shell-serial.txt` |
| 异常与构建 | 2 份交互串口 + 2 份门禁串口 grep `PANIC/EXCEPTION/STACK SMASH` 均为 0；`build-user.log` 无 warning/error；无 brk 异常日志 | 全部 `*.txt`、`build-user.log`、`make-image.log` |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3e4-2026-12-27/`（11 张截图 + 8 份日志 + 2 个复现脚本 `ui.py`/`verify_shadow.py`，共 21 个文件）。
- 展示图：`docs/assets/desktop-s3e4-clean-glass-santorini-2026-12-27.png`、`desktop-s3e4-window-soft-shadow-2026-12-27.png`、`desktop-s3e4-dock-glass-hover-2026-12-27.png`、`desktop-s3e4-shadow-toggle-off-2026-12-27.png`、`desktop-s3e4-200zh-glass-2026-12-27.png`、`desktop-s3e4-200zh-dock-2026-12-27.png`。

## 6. 边界与下一步（不写成已完成）

- **毛玻璃模糊源是壁纸而非窗口**：与 hpdesk 面板玻璃同源口径（只采样 `g_bg_cache`），浮层叠在应用窗口上时模糊的是壁纸，不模糊后方窗口像素；底色 alpha 206–216（约 81–85%）使玻璃呈柔和半透明而非高透玻璃。
- **未单独截图项**：启动器主卡（`slot=8`）与控制中心主卡（`slot=9`）已接入 `glass_card` 并编译通过，本轮未单独截这两张图，不虚报其截图证据。
- **既有小视觉项（保持开放）**：S3e-3 隐藏态 Dock 120×6 把手（`fh-18..fh-12`）与底部工作区点（`fh-11..fh-5`）上下相邻仅隔约 1px，视觉上像白色横条叠在色点上方；本轮未改 S3e-3 几何，鼠标停在工作区点上抑制 Dock 展开为 S3e-3 既定防误触设计。`glass_slot_t`/`shadow_slot_t` 缓冲由 `SYS_BRK` 只增不减（桌面进程常驻，槽位尺寸变化时复用或扩容，无释放）。
- Dock 仍无运行指示点/最小化到 Dock/外部 HUG3 图标；200% Dock 展开为瞬态遮盖；Services & Startup 仍 `PENDING BACKEND`；电池 VALID/ABSENT 分支待 ACPI 真机；USB 真 U 盘挂载未验。
- 既有 P2 保持开放：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-I18N-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。
- 下一步：S4 收口——请用户确认最终桌面命名与旧 `kernel/shared/desktop/hpdesk.c` 的处置（保留参考 / 归档），再同步收尾 `OPEN-DESK-SKIN-01` 与 `OPEN-DESK-PARITY-01` 状态。

## 7. 后续：S4 已收口（2026-12-27）

S3e-4 交付后用户授权自行拍板；S4 已落地：对外统一名 Hepu Desktop（hpdesk），64 位内核不再编译 `hpdesk.c`/`desk_hpdesk.c`/`hs_apps.c`/`hs_simple_apps.c`/`hs_ui.c`/`hsqml.c`，EDID/DPI 迁 `kernel/shared/desktop/hs_edid.c`，详见 [HPDESK_S4_CLOSURE_2026-12-27.md](HPDESK_S4_CLOSURE_2026-12-27.md)。
