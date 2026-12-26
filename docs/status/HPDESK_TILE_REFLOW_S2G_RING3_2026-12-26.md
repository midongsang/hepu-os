---
title: "hpdesk 能力迁入 S2g：内置应用真实 resize/reflow，平铺/贴靠/最大化/全屏不再拉伸"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 能力迁入 S2g：真实 resize/reflow（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell/desk_shell.c`）、`libhepuui` 桌面 ABI 与 6 个内置 GUI 应用。用户验收 S2f 时指出：F9 两窗平铺后 Files 与 Calculator 整窗被拉伸变形（1024×768 截图：Files 文字/行列横向拉长，Calculator 按键与字体变形）。S2f 的合成器面积平均（盒式滤波）只改善缩放观感，**不是**应用原生重排；S2g 改为应用收到尺寸变化后按新尺寸重画，只有未声明 resize 能力的旧/外部应用保留缩放回退。不涉及 32 位桌面，不合并 32/64 内核，不改变 hpdesk 正统外观基线。

## 1. 根因与设计

### 1.1 根因

- `desk_shell` 的平铺/贴靠/最大化/全屏此前只改窗口外框 `w/h`，应用的 SHM 表面 `surf_w/surf_h` 仍是连接时的原生尺寸（Files 720×460、Calculator 360×400）。`blit_window()` 只能把这张位图缩放绘制到 506×638 等槽位，导致文字、行高、按钮比例一起被拉伸。
- S2g 初版把连接时的表面缓冲从 `w×h` 改为整屏上限 1024×768，触及 `shm64.c` 旧的 `SHM64_MAX_PAGES=512`（单段 2 MiB）上限，出现 `[DESK-SHELL] FAIL shm_create bytes=3145728`；已把单段上限提升到 1024 页（4 MiB），覆盖 1024×768×4=3 MiB 的整屏表面。

### 1.2 桌面 ABI：向后兼容的 resize 能力协商

- `user/libhepuui/include/hepu/desk.h`：
  - `HDESK_MSG_CAPS = 8`（app → compositor，`a=HDESK_CAP_RESIZE`）；
  - `HDESK_EV_RESIZE = 3`（compositor → app，`x=新内容宽`、`y=新高`）；
  - `HDESK_CAP_RESIZE 1u`；
  - 新 API `hdesk_set_resizable(hdesk_t *d, int on)`。
- `user/libhepuui/src/desk_client.c`：
  - `hdesk_set_resizable()` 发送 `HDESK_MSG_CAPS`（`win_id` + 能力位）；
  - `hdesk_poll_event()` 收到 `HDESK_EV_RESIZE` 时先把 `d->surf.w/d->surf.h` 更新为新内容宽高（不超过连接时分配的 `stride`）再返回事件；应用在事件处理里重绘布局即可，无需重建 SHM。
- `user/apps/desk_shell/desk_shell.c`：
  - 连接时按整屏上限 `g_fw×g_fh`（默认 1024×768=3 MiB）分配 SHM 表面，`welcome.stride=alloc_w`，窗口记录 `surf_stride` 与 `cap_resize`；所有表面寻址（原生直拷、盒式缩放回落）统一用 `surf_stride`，不再用 `surf_w` 当行跨度。
  - `sync_window_surface()`：仅对 `cap_resize=1` 的窗口，在内容 `w/h` 变化时更新 `surf_w/surf_h`、打印 `[DESK-SHELL] resize-event win=<id> content=<w>x<h>`、发送 `HDESK_EV_RESIZE` 并请求重绘。
  - 触发点：`snap_apply`、`restore_from_snap`、`toggle_fullscreen_win`、`tile_workspace`、`begin_drag_window` 的贴靠还原、边缘拖拽结束（松开）以及松开事件丢失兜底；`process_messages()` 处理 `HDESK_MSG_CAPS` 后立即同步一次并打印 `[DESK-SHELL] caps win=<id> resize=<0|1>`。
  - 未声明 `HDESK_CAP_RESIZE` 的旧/外部 HUG3 应用保持原有 `surf_w/surf_h`，继续由 `blit_window()` 的盒式滤波缩放回退，不误用新 stride，不破坏旧应用。

### 1.3 6 个内置 GUI 应用原生重排

6 个应用都在 `hdesk_connect()` 后调用 `hdesk_set_resizable(&d, 1)`，事件循环处理 `HDESK_EV_RESIZE` 更新尺寸并重绘，串口打印 `[<APP>-GUI] resize <w>x<h> reflow`：

- **Files**（`user/apps/k2apps/files_gui.c`）：初始 720×460；`g_win_w/h` 动态尺寸；`files_cols()` 按宽计算 NAME/MODIFIED/SIZE 列，宽 <430 时隐藏 MODIFIED 列；`files_list_bottom()` 按高决定可见行数；属性浮层按窗口尺寸裁剪居中；行右键菜单/权限点击/列表命中/状态消息宽度/底栏全部跟随窗口尺寸；底栏在窄窗改为 `DIR=OPEN RCLICK=PROPERTIES ESC=EXIT`，同时修复 `draw_clipped()` 的 64 字节临时缓冲截断（现 128 字节，不再固定丢尾部文字）。
- **Calculator**（`user/apps/calculator_gui/calculator_gui.c`）：删除固定 `BTN_W/BTN_H`，`rect_for_button()` 按 `d->surf.w/h` 计算 4×4 网格；`calc_layout()` 在矮窗（h<320，如六窗平铺的 506×191）把显示区 60→30，避免按键盖住底栏；绘制与命中测试共用同一套几何。QEMU 在两窗平铺 506×638 下实际点击 `7 + 8 =` 得到 `15`，证明新布局命中正确。
- **Terminal**（`user/apps/k2apps/terminal_gui.c`）：`MAX_ROWS=32/MAX_COLS=110`，`terminal_grid()` 按内容宽高计算动态列行（`cols=(w-32)/9`、`rows=(h-54)/22`，带上下限），换行/回绕/行移位/绘制与提示符都按动态网格；仅保留最新可见行。
- **Notes**（`user/apps/k2apps/notes_gui.c`）：初始 720×460，`g_win_w/h` 动态尺寸；`wrap_text()` 按新宽度换行；绘制按高显示末尾可见行；SAVE 按钮、编辑区边框、底栏随尺寸调整；窄窗使用精简底栏 `ENTER=NL BKSP=DEL ESC=SAVE+EXIT`，不再被窗口右边界截断。
- **Tasks**（`user/apps/k2apps/tasks_gui.c`）：初始 720×460，`g_win_w/h` 动态尺寸；表头/行宽按窗口宽，行循环在底部前停止；底栏保持可见。
- **Settings**（`user/apps/k2apps/settings_gui.c`）：初始 800×540，`g_win_w/h` 动态尺寸；`appearance_layout()` 按内容宽计算主题卡（3 列）、壁纸按钮（宽 ≥583 时 6 列，否则 3 列换行）、壁纸布局（宽 ≥568 时 5 列，否则 3 列换行）、顶栏模式按钮（3 列）与说明区位置；绘制与点击共用 `rect_button()/wp_rect()/layout_rect()/topbar_rect()`；`pending_row()/info_row()/底栏` 使用 `content_w()`；窗口 <420×340 时不再画重叠控件，改为明确提示 `SETTINGS WINDOW TOO SMALL / RESIZE OR MAXIMIZE TO VIEW CONTROLS`（极小车窗滚动布局登记 `OPEN-DESK-TINY-REFLOW-01`）。

### 1.4 内核配套修复（`kernel/arch/x86_64/shm64.c`）

- `SHM64_MAX_PAGES 512 → 1024`（单段 2 MiB → 4 MiB）：S2g 连接时为每个窗口保留整屏上限 SHM 缓冲（1024×768×4=3 MiB），否则第 1 个应用就会 `FAIL shm_create bytes=3145728`。SHM 段数仍为 32，16 窗上限下最多约 48 MiB 表面缓冲，默认 256MB 镜像实测 6 窗平铺正常。
- 顺手修复 `shm64_create()` 失败清理的 double-free 风险：段槽位会复用，原实现分配中途失败时清理循环遍历整段 `phys[]`，可能把上一任段的残留物理页再释放一次；现分配前先清空本次 `pages` 的 `phys[]` 槽位。

## 2. QEMU 验证（1024×768，SMP2，全新默认 256MB 镜像 `/tmp/s2g_final.img`）

| 场景 | 结果 | 证据 |
|---|---|---|
| 启动进入 ring3 桌面 | `[UDESK] main loop alive, input active`；4 轮串口均 0 PANIC/EXCEPTION/STACK SMASH | `serial_ui.txt` 及 4 份分轮串口 |
| Files + Calculator F9 平铺 | 两窗均到 506×638；`resize-event` 与 `[FILES-GUI]/[CALC-GUI] resize 506x638 reflow`；Files 文字/行高为原生像素，Calculator 点击 `7+8=15` 命中正确 | `01-tiled-files-calc.png` |
| Files F11 全屏 | `resize-event content=1024x768`、`[FILES-GUI] resize 1024x768 reflow`，列表列宽/行高原生展开 | `02-files-fullscreen.png` |
| Files 退出全屏 + F10 左贴靠 | 退出后回 506×638 reflow；`snap win=2 mode=LEFT x=4 y=48 w=506 h=638`，原生重排 | `03-files-snap.png` |
| Settings + Terminal F9 平铺 | Settings 外观页 506 宽下按 3 列主题/3 列壁纸换行/3 列布局/顶栏按钮重排；Terminal 动态网格 | `04-settings-terminal-tiled.png` |
| Notes + Tasks F9 平铺 | Notes 编辑区/底栏按 506 宽重排（底栏完整显示 `ESC=SAVE+EXIT`）；Tasks 列表按高度裁剪 | `05-notes-tasks-tiled.png` |
| 6 个内置应用 F9 平铺 | 6 窗均 506×191 并各自 `reflow`；Calculator 压缩显示区后 4 行按键完整可操作；Settings 显示小窗提示，不画重叠控件 | `06-six-window-tiny.png` |
| `gate64 --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64 --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 引导布局审计 | OK：kernel 1,018,120/1,441,792 B（70.61%），margin 423,672 | `boot-layout.txt` |

- 说明：窗口消息几何与输入映射已按新尺寸使用 `w->w/h`；未声明 `HDESK_CAP_RESIZE` 的窗口仍按 `surf_w/h` 缩放并映射输入坐标。
- 证据目录：`docs/status/evidence-hpdesk-tile-reflow-s2g-2026-12-26/`（6 张 PNG 截图、4 份分轮串口、合并 `serial_ui.txt`、`gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`boot-layout.txt`、`summary.txt`、`artifact_sha256.txt`）。
- 展示图：`docs/assets/desktop-s2g-tiled-native-2026-12-26.png`、`desktop-s2g-fullscreen-2026-12-26.png`、`desktop-s2g-settings-terminal-2026-12-26.png`、`desktop-s2g-six-window-2026-12-26.png`。
- 镜像：`/tmp/s2g_final.img` sha256 `c4d6637312fc82a1f55b0c59607de7a3813386ce665220ef2d2308075bab3e40`；内核 `build_x86_64/hepu-kernel64.bin` sha256 `684c0ebf242ea3cc93762e0538f59aea0e0f8651bef5211c240790df46beaaf6`。

## 3. 完成项与剩余边界（同步 OPEN_BUGS / ROADMAP）

- **`OPEN-DESK-TILE-RESIZE-01` 已关闭（P2，2026-12-26）**：内置 6 应用的原生 resize/reflow 已实现并验证，平铺/贴靠/全屏不再拉伸整窗位图；旧应用仍可通过盒式滤波缩放回退。
- **`OPEN-DESK-TINY-REFLOW-01`（P2，2026-12-26 新登记）**：
  - 6 窗平铺槽位为 506×191，Settings 当前显示 `WINDOW TOO SMALL` 提示页，尚未实现 Appearance 页纵向滚动/紧凑布局；<420×340 时无法在 Settings 内操作控件，需调整窗口或最大化。
  - 边缘拖拽改变窗口大小的过程中仍由合成器缩放旧表面，松开鼠标后才发 `HDESK_EV_RESIZE` 重排（避免拖拽中 IPC 队列被 resize 事件淹没）。
  - 未声明 `HDESK_CAP_RESIZE` 的旧/外部 HUG3 应用继续使用合成器盒式滤波缩放，尚未提供外部应用 resize 适配指南/示例。
- **`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-PID-01` 不变**；`OPEN-DESK-SKIN-01` 的 S2g 子项已补，剩余 S2b④/S3a–S3e 能力仍按原路线开放。
- 下一步主线：按 P1 顺序进入 **S3a 控制中心/通知/实时状态**，P2 的 `OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01` 在 S3a 后按需穿插；不把 S2g 说成“所有尺寸/所有应用均已完美自适应”。