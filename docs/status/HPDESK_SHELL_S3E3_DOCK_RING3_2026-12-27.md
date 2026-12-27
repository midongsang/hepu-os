---
title: "hpdesk 能力迁入 S3e-3：悬停展开式图标 Dock、宽高/图标配置与高缩放布局修正"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3e-3：图标 Dock 与 Panels 配置（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）的底部 Dock 与 `settings_gui` Panels 页 Dock 配置。承接 S3e-1（面板开关/系统组件）与 S3e-2（联网天气）；不合并 32/64 内核，不新建第二套桌面，`hpdesk.c` 保留为外观与能力基线。本切片只做图标 Dock/配置与验证中暴露的高缩放布局修正；面板毛玻璃/阴影精修与组件 Clock/Volume/Network/Custom 仍留 S3e 后续。

## 1. Dock 本体（`desk_shell.c`）

- 还原 hpdesk `hs_dock_render` 语义：
  - 隐藏态：底部中心 120×6 圆角把手，鼠标进入底部 60 逻辑像素悬停区后展开；默认尺寸 400×64、图标 44。
  - 展开态：7 个内置应用 `{Terminal, Files, Settings, Editor, Calculator, Notes, About}`（跳过 ring3 未内置 Browser）；图标在 accent 圆角方格内用 `tileglyph` 字形绘制；鼠标水平距离 110 逻辑像素内线性放大，最多到基准图标尺寸的 1.5 倍，所有图标底边对齐；容器圆角 + 半透明窗口色（alpha 232）+ 描边 + 顶部高光 + 阴影（alpha 56）。
  - 点击图标调用 `launch_app`（单实例逻辑不变），日志 `[DESK-SHELL] dock icon clicked app_idx=<app 索引> app=/bin/...`；在 Dock 上右键被吞掉，不弹桌面上下文菜单。
- 配置状态：`g_dock_cfg_idx[3]`（默认 `{2,1,2}` = 400/64/44）、`g_dock_w/h/icon`、选项表 `320/360/400/440/480`、`56/64/72/80`、`36/40/44/48`。
- 持久化与热更新：启动 `dock_prefs_load()` 读 `/data/k2_dock_width`、`/data/k2_dock_height`、`/data/k2_dock_icon`（单字节 ASCII 选项索引，非法值回退默认），日志 `[DESK-SHELL] dock prefs width=400 height=64 icon=44 idx=212 (persist=1)`；主循环每 16 tick 调 `dock_prefs_poll()`，Settings 写盘后打印 `... source=settings` 并即时重绘。

## 2. Settings Panels 扩展（`settings_gui.c`）

- Panels 改为统一 10 行紧凑几何 `y=70+i*40, h=34`：原 6 项面板开关 + `NOTIFICATIONS` 四角循环 + 新增 `DOCK WIDTH`、`DOCK HEIGHT`、`DOCK ICON SIZE`。
- 三行点击循环选项并写盘，日志 `[SETTINGS-GUI] dock=DOCK WIDTH idx=3 px=440 path=/data/k2_dock_width`（HEIGHT/ICON 同理）；README 启动日志追加 `dock=212`；`settings_content_bottom PG_PANELS=518` 支持 200% 紧凑滚动；100% 页脚补三行说明。
- 200% 中文下用上下方向键（0x90/0x91）滚到底查看 Dock 三行；PageDown/滚轮在 Panels 不滚动（代码只监听 0x90/0x91；滚轮为既有 `OPEN-DESK-WHEEL-01`，本次未改）。

## 3. 布局与交互修正（QEMU 验收中发现并已修）

- 工作区点恢复在屏幕底边上方 5px（`fh-11`），Dock 展开时不被容器遮挡；隐藏把手在 `fh - 12 - 6`，位于点上方细缝。
- 任务条抬升：仅当逻辑屏高 `g_fh >= 700`（如 1024×768@100%）时，任务条放到 Dock 最大放大高度之上（默认 `y=630..662`，Dock 最大顶 670）；800×600、125%–200% 等保持原 `fh-48`，避免 200% 下任务条浮到设置窗口中间遮挡内容。
- `dock_visible_now()`：需 `g_panel_taskbar` 开启、侧栏未打开且光标 `y > fh-60`；工作区点区、天气卡矩形（200% 下与 Dock 横向重叠）、任务条矩形内不展开，保证“更换”按钮和紧凑任务条可点；侧栏打开时全局抑制。
- `draw_dock()`：紧凑布局（未抬升）且有窗口任务条时不画隐藏把手（任务条已代表底部入口）；侧栏打开且横向盖住把手时不画，避免 200% 下把手从侧栏右侧露一截。
- 200% 下 Dock 展开会瞬态盖住天气卡左侧，但悬停天气卡/按钮时 Dock 不展开且点击正常；侧栏打开时 Dock 不展开，关闭侧栏后恢复。

## 4. QEMU 验证（1024×768，SMP 2，最终源码重建镜像）

最终源码 `make -C user -j4` rc=0、0 error/0 warning；`tools/make_single_img64.sh` rc=0。未改内核，未跑内核编译。测试镜像 `skip_oobe=1`；200% 中文预置 `/data/k2_uiscale=200` 与 `/lang.conf=zh`；冷启持久化预置 `/data/k2_dock_width=3`、`height=2`、`icon=3`。

| 场景 | 结果 | 证据 |
|---|---|---|
| 100% 英文默认 | 隐藏态底部把手 + 4 工作区点；悬停展开 7 图标并放大；点 Settings 启动应用，`READY ... panels=111111 dock=212` | `01-desktop-dock-hidden.png`、`02-desktop-dock-expanded.png`、`03-settings-panels.png`、`100-serial.txt` |
| Settings Panels Dock 三行 | 依次点击：WIDTH `400→440`、HEIGHT `64→72`、ICON `44→48`；`desk_shell` 三次 `source=settings` 即时热更新；关窗后悬停 Dock 为新 440×72/48，任务条抬到 Dock 上方 | `04-settings-panels-dock-changed.png`、`05-desktop-dock-resized.png`、`100-serial.txt` |
| 冷启持久化 | 预置 440/72/48 镜像冷启动即打印 `dock prefs width=440 height=72 icon=48 idx=323 (persist=1)` 并渲染；Dock 上右键 `right click` 日志 0 次（被吞） | `12-persist-cold-boot-dock.png`、`persist-serial.txt` |
| 200% 中文桌面 | 中文桌面/大时钟/系统卡/天气卡正常；悬停天气卡“更换”时 Dock 不展开；打开天气侧栏后 Dock 不展开且把手不露边（最终补拍）；关闭侧栏后 Dock 正常展开 | `06-200zh-desktop.png`、`07-200zh-weather-hover-no-dock.png`、`08-200zh-sidebar-dock-suppressed.png`、`09-200zh-dock-expanded.png`、`200zh-serial.txt`、`200zh-sidebar-final-serial.txt` |
| 200% 中文 Panels | 8 次下方向键滚到底，Dock 三行与页脚中英混排可读；点击 DOCK WIDTH `400→440` 热更新成功 | `10-200zh-panels-dock.png`、`11-200zh-panels-dock-changed.png`、`200zh-serial.txt` |
| 门禁（最终源码镜像） | `gate64.py --mode desktop --smp 2` PASS；`gate64.py --mode shell --smp 2` PASS | `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`gate64-desktop-serial.txt`、`gate64-shell-serial.txt` |
| 异常 | 4 组交互串口 + 2 份门禁串口逐份 grep `PANIC/EXCEPTION/STACK SMASH` 均为 0；构建无新增 warning | 全部 `*.txt` |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3e3-2026-12-27/`（12 张截图 + 11 份日志/脚本/说明，共 24 文件）。
- 展示图：`docs/assets/desktop-s3e3-dock-expanded-2026-12-27.png`、`desktop-s3e3-panels-dock-2026-12-27.png`、`desktop-s3e3-dock-resized-2026-12-27.png`、`desktop-s3e3-200zh-dock-2026-12-27.png`、`desktop-s3e3-200zh-panels-dock-2026-12-27.png`、`desktop-s3e3-persist-dock-2026-12-27.png`。

## 5. 边界与下一步

- **S3e 尚未完成部分（不写成已完成）**：Dock 当前为半透明 + 阴影，不是真正 backdrop blur；面板毛玻璃/阴影精修仍待做；桌面组件仍缺 Clock/Volume/Network/Custom；电池 VALID/ABSENT 分支待 ACPI 真机验证。
- Dock 仅列 ring3 已内置的 7 个应用（不含外部 HUG3），未做运行指示点/最小化到 Dock；200% 下窗口气泡为瞬态遮盖（悬停天气卡时抑制展开）；Panels 键控滚动仍限方向键，滚轮见 `OPEN-DESK-WHEEL-01`。
- 既有 P2 保持：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-I18N-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`；Services & Startup 仍 `PENDING BACKEND`；USB 真 U 盘挂载未验。
- 下一步：S3e 余项面板毛玻璃/阴影精修与组件 Clock/Volume/Network/Custom → S4 收口（命名与旧 `hpdesk.c` 处置需用户确认）。
