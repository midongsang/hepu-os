---
title: "hpdesk 能力迁入 S3c 切片 2c：全局 UI 缩放 100–250%（逻辑表面、矢量重渲染与小屏断点）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3c 切片 2c：全局 UI 缩放 100–250%（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）、`libhepuui` 绘制/客户端与内置应用。承接 [S3c-2b 状态](HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)。本切片只做 **UI 缩放 100/125/150/200/250% + 小分辨率/高缩放断点与滚动**；不改内核，不做窗口位图拉伸。

## 1. 设计：逻辑表面 + 矢量重渲染

- `user/libhepuui/include/hepu/desk.h` / `ui_draw.c`：`hui_surf_t` 的 `w/h` 为**逻辑尺寸**；新增 `ui_scale_pct`（>0 固定，0 跟随进程全局 `g_hui_ui_scale_pct`）。所有 `hui_*` 绘制按逻辑坐标输入，换算物理像素并**重新渲染矢量字形/圆角/描边**，不是把整窗位图放大；物理 stride 仍受 ceiling 1600×1200 约束（S3c-2b）。
- `user/libhepuui/src/desk_client.c`：`hui_theme_poll()` 内轮询 `/data/k2_uiscale`（`hui_ui_scale_poll()`），值变化即返回 1 触发应用整窗重绘。
- `user/apps/desk_shell/desk_shell.c`：维护物理 `g_pw/g_ph` 与逻辑 `g_fw/g_fh`；窗口几何、命中测试、拖拽/贴靠/最大化/全屏全部用逻辑坐标；鼠标物理输入换算逻辑；壁纸、窗口合成与光标画在物理 `g_fb_surf`；缩放变化时重排所有窗口并给 `HDESK_CAP_RESIZE` 应用发 `HDESK_EV_RESIZE`（原生 reflow）。
- `/data/k2_uiscale`：文本 `"%d\n"`，合法 100/125/150/200/250，范围钳 100..250；Settings Display 页新增 `UI SCALE` 行，冷启持久化（150%、250% 实测）。
- 首绘初始尺寸修复：`about/editor/files/notes/settings/tasks` 连接后先同步 `g_win_w = d.surf.w; g_win_h = d.surf.h;`，避免高倍率下桌面已将初始表面钳小但应用仍按 800×540 首绘导致首帧布局溢出（250% 全新打开 Settings 时实际发现并修复）。

## 2. 高倍率布局适配与修复

### 2.1 桌面外壳（`desk_shell.c`）

- **顶栏**：`topbar_compact_dense(fw<480)` / `topbar_compact_rw(fw,has_bat)`（dense 144/130，普通 190/154）/ `topbar_compact_sp`（26/30，普通 36）；mode1/mode0 在 dense 下时钟岛收窄为 100、电源按钮按 `fw-…` 计算；`draw_topbar_compact` 动态 logo 宽（dense 60 只画三点）、时钟按 `clock_w/x` 居中、右岛按 helper 宽贴右；FULL 顶栏 `APPS` 仅 `fw>=400` 绘制。250% 全宽/紧凑顶栏均不重叠，电源菜单四项完整。
- **锁屏/登录**：纸面锁屏日期改为 `lock_sy(200)+86`（100% 等价旧 286），消除 150% 日期与大时钟重叠；新增 `lock_login_layout_t/lock_login_layout/ lock_unlock_rect` 统一普通（fh≥480）与紧凑（fh<480）登录页布局，头像/用户名/输入框/解锁/ESC/错误/VKB/PWR 依次排列，VKB 字号按 `vh-8/kh-6` 钳 9..16；150%/250% 登录页完整可用。
- **桌面时钟**：`cy=200; if (scale>100) cy=200*g_fh/768; date=cy+86`，250% 日期回到屏内不被任务条压住。
- **侧栏**：新增 `sidebar_compact()=g_fh<420`、`sidebar_h()=min(500,g_fh-48-4)`、`sidebar_vis_rows()`（普通 4 行、紧凑 3 行全 8 应用）、动态 `cell_w/cell_h/icon_sz`（紧凑 34/42 图标）、滚动条几何 helper；`draw_sidebar` 紧凑标题 11px/y+34、图标 34、标签 8px/行距 +12；天气页紧凑重排（图标/离线说明/今日明日/Change 按钮/底部说明全在面板内）。250% 侧栏/天气页完整，无溢出裁剪。
- **启动器**：新增 `launcher_geom_t/launcher_geom()`：紧凑条件 `fw<560 || fh<430`；紧凑 `w=min(fw-14,460)`、`h=min(60+2*92+16, fh-64, 350)`（贴合 2×4 卡片避免 800×600@150 底部空白）、搜索框/列表/4 列×2 行卡片/滚动条全部按 struct 重写，`launcher_mouse_down`/`launcher_handle_key` 使用 `LG.cols` 与 struct。250% 与 800×600@150 启动器 8 个内置应用全部可见可点。

### 2.2 Settings（`settings_gui.c`）

- `settings_compact() = g_win_w<640 || g_win_h<480`：1024×768@100%（800×540）保持原双栏；150%/200%/250% 与 800×600@100（实际 776×474）、640×480@100（616×354）切紧凑：顶部 4×2 页签、`view_y=54`、视口高 `g_win_h-68`、右侧滚动条、`g_scroll_y`，上下键滚 ±60、左右键翻页；Display 行距紧凑 30/按钮高 18，7 行完整可读；Appearance 紧凑底 540、About 452 等按滚动暴露。250% 下实测点选显示页、滚动到 UI SCALE 250% 高亮、切“关于”页；800×600@100 与 640×480@100 紧凑页签/滚动正常。

### 2.3 内置应用（高倍率 + 小窗口）

- `files_gui.c`：修改日期列阈值 430→330、列距 `date_x=size_x-150`，250% 窗口 385 逻辑宽仍显示 `NAME / MODIFIED / SIZE` 三列（`2026-12-27 …` 完整不压 SIZE）。
- `about_gui.c`：`about_compact()=h<380 || w<520`，紧凑标题 15px/副标题 9px、9 行信息 `y=34+idx*15`/高 13/字 9、Refresh 按钮 74×20、隐藏大 footer，250% 全部 9 行可见无压字。
- `tasks_gui.c`：`tasks_compact()=w<560 || h<300`：紧凑 5 列（PID/PPID/STATE/PAGES/NAME）+ header 22 高、行高 18/字 9、7 行以上可见、刷新/结束任务按钮与底部状态重排，250% 一次显示 4 个任务全部列，不再出现旧版表头被刷新按钮遮住/名称裁断。
- `editor_gui.c`：窄窗（w<540）底部提示改用短版 `F5 SAVE ESC CLOSE ARROWS HOME/END DEL`，250% 不再右侧裁出半个 “F…”。
- `notes/calculator/terminal` 250% 复核无裁剪（计算器 7+8=15 可读）；`ui_lang_catalog.h` 增补 S3c-2c 中文条目（UI 缩放/百分比提示等）。

## 3. QEMU 验证（SMP2，最终源码重建镜像）

最终镜像 `/tmp/s3c2c/s3c.img`（`make -C user -j4` + `make_single_img64.sh` 成功无 error/warning），fixture 见 `/tmp/s3c2c/mkfixture.sh`（`/system.conf=oobe_done=1&lang=zh`、`/account.conf`、`/lang.conf=zh`、`/data/k2_display.conf`；另写 `/data/k2_uiscale`、`/data/k2_topbar`、`/data/k2_resolution`）。注：`probe.py` 在非 1024×768 模式下 click 坐标归一化按 1024×768 固定值，800×600 交互用例需乘 1.28 或改用 640×480/键盘验证。

| 场景 | 结果 | 证据 |
|---|---|---|
| 100% Display 页 | 1024×768：7 行（含 UI SCALE 100/125/150/200/250 按钮）+ 底部说明完整无重叠 | `01-display-100.png` |
| 125% | 点 125%：`logical=819x614`，Settings 1000×605 物理可读，普通双栏布局仍完整 | `02-display-125.png` |
| 150% | `logical=682x512`，Settings 紧凑 4×2 页签+7 行完整；三窗（Files/Calculator/Settings）同切 150% 各发 resize 重绘，Files/Calculator 矢量缩放正常；Maximize 触发 `resize 670x382 reflow compact=1` | `03-settings-150.png`、`04-files-calc-150.png` |
| 200% | `logical=512x384`，Settings 紧凑内容超视口出现右侧滚动条；HMP `sendkey down` 滚到底 UI SCALE 200% 高亮完整 | `05-display-200-scrolled.png` |
| 250% Settings | `logical=409x307`；新打开 Settings 首帧即紧凑（4×2 页签，矢量字清晰），Appearance 完整，Display 滚到底 250% 高亮，About 页可切换 | `11-settings-250.png`、`06-display-250-scrolled.png` |
| 250% 桌面/时钟/顶栏/电源菜单 | 紧凑三胶囊顶栏不重叠；大时钟/日期在屏内不被任务条压住；电源菜单四选项完整 | `07-desktop-250.png`、`22-powermenu-250.png` |
| 250% 启动器/侧栏/天气 | 紧凑启动器 4×2 全 8 应用；侧栏 3 行全可见 + 天气页完整（含 Change/离线说明）；`sendkey space` 路径本次未生效（HMP PS/2 映射），用顶栏左区点击/侧栏点击验证 | `08-launcher-250.png`、`09-sidebar-250.png`、`10-weather-250.png` |
| 250% 内置应用 | Settings/Files（含 MODIFIED 日期）/Tasks（4 行 5 列）/Notes/Calculator/Editor（短提示）/About（9 行）逐窗打开截图，无裁剪压字；Terminal 150%（run8）及 250%（run12/run15）矢量正常 | `11`–`17-*-250.png` |
| 锁屏/登录 150% 与 250% | 纸面锁屏日期/大时钟不重叠；登录页头像/输入框/解锁/ESC/键盘/PWR 全排开，可登录 | `18-lock-150.png`、`19-login-150.png`、`20-lock-250.png`、`21-login-250.png` |
| 冷启持久化 | 预置 `/data/k2_uiscale=150` 冷启直接 150%；另构造 250% + `k2_topbar=1` 冷启成功紧凑 250%（run22） | run8/run22 截图见 `/tmp/s3c2c/`（未全量归档） |
| 800×600@100 | `resolution applied 800x600`；Settings 776×474 触发紧凑+滚动（阈值 480），Appearance/显示页可滚动；640×480@100 Settings 616×354 紧凑滚动亦可读 | `23-800x600-100-settings.png`、`24-640x480-settings.png` |
| 800×600@150 | 桌面顶栏 FULL 自适应不重叠；启动器紧凑 4×2 卡片高度贴合；Settings 紧凑 2×4 页签+滚动清晰 | `25-800x600-150-launcher.png`、`25b-800x600-150-settings.png` |
| 门禁 | `gate64.py --mode shell --smp 2` PASS；`--mode desktop --smp 2` PASS | `27-gate64-shell-smp2.txt`、`28-gate64-desktop-smp2.txt` |
| 异常 | 验证 run 串口无 `PANIC/EXCEPTION/STACK SMASH`（过滤扫描）；构建 0 error/warning | `serial-*.txt`、`build-user.txt`、`build-image.txt` |

- 展示图：`docs/assets/desktop-s3c2c-display-scale-zh-2026-12-27.png`（Display 250% 滚动到分辨率+UI SCALE）、`desktop-s3c2c-files-250-zh-2026-12-27.png`（Files 250% 三列含日期）、`desktop-s3c2c-launcher-250-zh-2026-12-27.png`（250% 启动器）、`desktop-s3c2c-tasks-250-zh-2026-12-27.png`（Tasks 250% 紧凑 5 列）、`desktop-s3c2c-800x600-150-zh-2026-12-27.png`（800×600@150 启动器）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3c2c-2026-12-27/`（27 张截图 + 7 份串口 + 2 份门禁 + 构建日志）。

## 4. 边界与开放项

- **关闭 `OPEN-DESK-SMALLRES-01`**：S3c-2c 通过全局逻辑缩放 + Settings 紧凑阈值 480 + 侧栏/启动器/About/Tasks 紧凑重排解决 800×600@100、640×480@100、800×600@150、1024×768@250 下的固定尺寸挤压；证据见上表。
- **新登记 `OPEN-DESK-OOBE-SCALE-01`（P2）**：若 `/data/k2_uiscale` 已为 250% 且系统配置缺失进入首启 OOBE，OOBE 仍用固定像素卡片/行距，导致语言选项卡标题与说明重叠、右侧选项被裁；根因为 OOBE 绘制未接入紧凑断点/滚动。触发条件仅“重置系统配置但保留 k2_uiscale”（全新盘默认 100% 不受影响），复现证据 `26-oobe-250-open-bug.png`。下一步：OOBE 在 `g_win_w<560 || g_win_h<430` 改单列/2×2 自适应卡片高度，或在 OOBE 激活时临时钳制 UI 缩放≤150%。
- **验证缺口（未写成已完成）**：F11 全屏键经 HMP `sendkey f11` 未产生 fullscreen 日志（PS/2 路径可能未映射，全屏行为未在本轮实测）；屏保/控制中心/通知中心在 250% 高倍率未逐一截图（顶栏/电源菜单已验证）；1280×1024@150/200、640×480@125/150+ 分辨率×缩放组合未逐一交互；锁屏/登录 200% 未单独截图；PNG 查看器浮层高倍率未测；`gate64 --mode shell/desktop --smp 2` 已 PASS 但仅覆盖默认配置启动。以上均保持为后续 S3c-2c 收尾/回归项，不阻塞 S3d-2 主线。
- 后续主线：S3d-2（Device Manager/Disk Manager/Log Viewer/系统工具）→ S3e（联网天气/组件/面板）→ S4 收口。既有开放 P2 不变：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。