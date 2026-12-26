---
title: "hpdesk 能力迁入 S3c 切片 2c：全局 UI 缩放 100–200%（逻辑表面、矢量重渲染与小屏断点）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3c 切片 2c：全局 UI 缩放 100–200%（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）、`libhepuui` 绘制/客户端与内置应用。承接 [S3c-2b 状态](HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)。本切片做 **UI 缩放 100/125/150/200% + 小分辨率/高缩放断点与滚动**；不改内核，不做窗口位图拉伸。
>
> 上限收口（2026-12-27）：用户明确“**最高缩放就做到 200%**”，已移除原 250% 档位——Settings 只提供 100/125/150/200 四档，`ui_scale_clamp`、desk_shell 读取/几何钳制、Modern 光标与语言目录均以 200 为上限；若旧盘残留 `/data/k2_uiscale=250`，冷启与运行期一律钳为 200%。此前 250% 设计期验证截图已移入证据目录 `legacy-250/` 仅作历史参考。

## 1. 设计：逻辑表面 + 矢量重渲染

- `user/libhepuui/include/hepu/desk.h` / `ui_draw.c`：`hui_surf_t` 的 `w/h` 为**逻辑尺寸**；新增 `ui_scale_pct`（>0 固定，0 跟随进程全局 `g_hui_ui_scale_pct`）。所有 `hui_*` 绘制按逻辑坐标输入，换算物理像素并**重新渲染矢量字形/圆角/描边**，不是把整窗位图放大；物理 stride 仍受 ceiling 1600×1200 约束（S3c-2b）。
- `user/libhepuui/src/desk_client.c`：`hui_theme_poll()` 内轮询 `/data/k2_uiscale`（`hui_ui_scale_poll()`），值变化即返回 1 触发应用整窗重绘。
- `user/apps/desk_shell/desk_shell.c`：维护物理 `g_pw/g_ph` 与逻辑 `g_fw/g_fh`；窗口几何、命中测试、拖拽/贴靠/最大化/全屏全部用逻辑坐标；鼠标物理输入换算逻辑；壁纸、窗口合成与光标画在物理 `g_fb_surf`；缩放变化时重排所有窗口并给 `HDESK_CAP_RESIZE` 应用发 `HDESK_EV_RESIZE`（原生 reflow）。
- `/data/k2_uiscale`：文本 `"%d\n"`，合法 **100/125/150/200**，`ui_scale_clamp()`/`k2_ui_scale_read()`/`k2_apply_scale_geometry()` 统一钳 100..200（旧值 250 读作 200）；Settings Display 页 `UI SCALE` 行 4 个按钮（100/125/150/200）写该文件，冷启持久化。
- **OOBE 字号与 UI 缩放解耦（`oobe_ui.c` `oobe_sf`）**：OOBE 卡片与坐标按物理屏等比铺开；字号先按物理屏高 `g_fh * 当前 UI 缩放% / 100` 换算为物理像素（小物理屏保底 10px），再折算回逻辑像素。125/150/200% 缩放下 OOBE 物理字号与 100% 一致，不再因逻辑屏变小触发 10px 下限而撑出卡片；200% 四步向导、欢迎页与创建账户进桌面全流程实测通过。
- 首绘初始尺寸修复：`about/editor/files/notes/settings/tasks` 连接后先同步 `g_win_w = d.surf.w; g_win_h = d.surf.h;`，避免高倍率下桌面已将初始表面钳小但应用仍按 800×540 首绘导致首帧布局溢出（250% 设计验证时发现，200% 同样受益）。

## 2. 高倍率布局适配与修复

### 2.1 桌面外壳（`desk_shell.c`）

- **顶栏**：`topbar_compact_dense(fw<480)` / `topbar_compact_rw(fw,has_bat)`（dense 144/130，普通 190/154）/ `topbar_compact_sp`（26/30，普通 36）；mode1/mode0 在 dense 下时钟岛收窄为 100、电源按钮按 `fw-…` 计算；`draw_topbar_compact` 动态 logo 宽（dense 60 只画三点）、时钟按 `clock_w/x` 居中、右岛按 helper 宽贴右；FULL 顶栏 `APPS` 仅 `fw>=400` 绘制。200% 顶栏不重叠，电源菜单四项完整。
- **锁屏/登录**：纸面锁屏日期改为 `lock_sy(200)+86`（100% 等价旧 286），消除 150% 日期与大时钟重叠；新增 `lock_login_layout_t/lock_login_layout/ lock_unlock_rect` 统一普通（fh≥480）与紧凑（fh<480）登录页布局，头像/用户名/输入框/解锁/ESC/错误/VKB/PWR 依次排列，VKB 字号按 `vh-8/kh-6` 钳 9..16；150% 实测登录页完整可用（200% 登录页未单独截图）。
- **桌面时钟**：`cy=200; if (scale>100) cy=200*g_fh/768; date=cy+86`，200% 日期回到屏内不被任务条压住。
- **侧栏**：新增 `sidebar_compact()=g_fh<420`、`sidebar_h()=min(500,g_fh-48-4)`、`sidebar_vis_rows()`（普通 4 行、紧凑 3 行全 8 应用）、动态 `cell_w/cell_h/icon_sz`（紧凑 34/42 图标）、滚动条几何 helper；`draw_sidebar` 紧凑标题 11px/y+34、图标 34、标签 8px/行距 +12；天气页紧凑重排（图标/离线说明/今日明日/Change 按钮/底部说明全在面板内）。200% 侧栏完整无溢出裁剪。
- **启动器**：新增 `launcher_geom_t/launcher_geom()`：紧凑条件 `fw<560 || fh<430`；紧凑 `w=min(fw-14,460)`、`h=min(60+2*92+16, fh-64, 350)`（贴合 2×4 卡片避免 800×600@150 底部空白）、搜索框/列表/4 列×2 行卡片/滚动条全部按 struct 重写，`launcher_mouse_down`/`launcher_handle_key` 使用 `LG.cols` 与 struct。200% 与 800×600@150 启动器 8 个内置应用全部可见可点。

### 2.2 Settings（`settings_gui.c`）

- `settings_compact() = g_win_w<640 || g_win_h<480`：1024×768@100%（800×540）保持原双栏；125%/150%/200% 与 800×600@100（实际 776×474）、640×480@100（616×354）切紧凑：顶部 4×2 页签、`view_y=54`、视口高 `g_win_h-68`、右侧滚动条、`g_scroll_y`，上下键滚 ±60、左右键翻页；Display 行距紧凑 30/按钮高 18，7 行完整可读；UI SCALE 紧凑 4 按钮宽 `(content_w()-12-66-3*4)/4`。200% 下实测 4 档并排、200% 高亮、可滚动到全部行；800×600@100 与 640×480@100 紧凑页签/滚动正常。
- `ui_lang_catalog.h` 删除 250% 词条；`ui_cursor_modern.c` 缩放钳上限同步为 200。

### 2.3 内置应用（高倍率 + 小窗口）

- `files_gui.c`：修改日期列阈值 430→330、列距 `date_x=size_x-150`，200% 窗口 488×258 逻辑仍显示 `名称 / 修改时间 / 大小` 三列（`2026-12-27 06:59` 完整不压大小列）。
- `about_gui.c`：`about_compact()=h<380 || w<520`，紧凑标题 15px/副标题 9px、9 行信息 `y=34+idx*15`/高 13/字 9、Refresh 按钮 74×20、隐藏大 footer，高倍率下 9 行可见。
- `tasks_gui.c`：`tasks_compact()=w<560 || h<300`：紧凑 5 列（进程号/父进程/状态/页数/名称）+ header 22 高、行高 18/字 9、7 行以上可见、刷新/结束任务按钮与底部状态重排，200% 一次显示 4 个任务全部列，表头不再被刷新按钮遮住。
- `editor_gui.c`：窄窗（w<540）底部提示改用短版 `F5 SAVE ESC CLOSE ARROWS HOME/END DEL`，200% 不再右侧裁出半个 “F…”。
- `notes/calculator/terminal` 高倍率复核无裁剪（计算器 7+8=15 可读）；`ui_lang_catalog.h` 增补 S3c-2c 中文条目（UI 缩放/百分比提示等）。

## 3. QEMU 验证（SMP2，最终源码重建镜像）

最终镜像 `/tmp/s3c2c/s3c.img`（`make -C user -j4` + `make_single_img64.sh` 成功无 error/warning），fixture 见 `/tmp/s3c2c/mkfixture.sh`（`/system.conf=oobe_done=1&lang=zh`、`/account.conf`、`/lang.conf=zh`、`/data/k2_display.conf`；另写 `/data/k2_uiscale`、`/data/k2_topbar`、`/data/k2_resolution`）。注：`probe.py` 在非 1024×768 模式下 click 坐标归一化按 1024×768 固定值，800×600 交互用例需乘 1.28 或改用 640×480/键盘验证。

| 场景 | 结果 | 证据 |
|---|---|---|
| 100% Display 页 | 1024×768：7 行 + 底部说明完整无重叠；UI SCALE 行**仅 100/125/150/200 四档**（250 已移除） | `05-display-100-four-options.png` |
| 125% / 150% | 125% `logical=819x614` 双栏完整；150% `logical=682x512` Settings 紧凑 + Files/Calculator 同切 150% 各发 resize 重绘，Maximize `resize 670x382 reflow compact=1` | `02-display-125.png`、`03-settings-150.png`、`04-files-calc-150.png` |
| 100% 点 200% 即时生效 | 点 200% 日志 `ui scale request 200 rc=0`、`ui_scale changed=200%`、`ui_scale=200% applied logical=512x384`、`reflow windows=1 moved=1`；Settings 当帧重排紧凑 200% 清晰可读 | `06-after-select-200-zh.png`、`17-serial-200-display.txt` |
| 200% 冷启桌面/启动器/侧栏/Files/Tasks | 预置 `/data/k2_uiscale=200` 冷启日志 `ui_scale=200% (default/active)`、`geometry 1024x768 logical=512x384`；桌面、紧凑启动器 4×2、侧栏、Files 三列含修改时间、Tasks 5 列全部可读无裁剪 | `07-desktop-200.png`、`08-launcher-200.png`、`09-sidebar-200.png`、`10-files-200.png`、`11-tasks-200.png`、`18-serial-200-apps.txt`、`19-serial-200-coldboot.txt` |
| 200% Display 滚到底 | HMP `sendkey down` 4 次，UI SCALE 四档并排且 200% 高亮，分辨率/UI SCALE 行清晰无压字 | `12-display-scrolled-200.png` |
| 旧值 250 兼容 | 预置 `/data/k2_uiscale=250` 冷启日志 `ui_scale=200% (default/active)`、`geometry 1024x768 logical=512x384`，桌面为 200% 布局 | `13-clamp-250-to-200.png`、`20-serial-clamp-250.txt` |
| 200% 首启 OOBE 全流程 | 预置 `/data/k2_uiscale=200` 且无系统配置：step1 语言两卡、step2 时区 6 卡、step3 账户类型两卡说明（No admin password required./Requires an admin password. 均在卡内）、step4 账户表单（用户名/密码/确认）与欢迎页完整可读；HMP 键盘 `2→1→1→hepu/Tab/1234/Tab/1234/Enter` 创建账户 `rc=0`，再 Enter 进入 200% 桌面 | `14-oobe-200-step1.png`、`15-oobe-200-step2.png`、`16-oobe-200-step3-fixed.png`、`16b-oobe-200-step4-form.png`、`16c-oobe-200-welcome.png`、`16d-oobe-200-desktop-after.png`、`24-serial-oobe200-complete.txt` |
| 800×600@100 / 640×480@100 | `resolution applied 800x600`；Settings 776×474 与 616×354 触发紧凑+滚动，Appearance/显示页可滚动 | `23-800x600-100-settings.png`、`24-640x480-settings.png` |
| 800×600@150 | 桌面顶栏 FULL 自适应不重叠；启动器紧凑 4×2 卡片高度贴合；Settings 紧凑 4×2 页签+滚动清晰 | `25-800x600-150-launcher.png`、`25b-800x600-150-settings.png` |
| 锁屏/登录 150% | 纸面锁屏日期/大时钟不重叠；登录页头像/输入框/解锁/ESC/键盘/PWR 全排开，可登录 | `18-lock-150.png`、`19-login-150.png` |
| 门禁（上限 200% 终版源码） | `gate64.py --mode shell --smp 2` PASS；`--mode desktop --smp 2` PASS | `27-gate64-shell-smp2-200.txt`、`28-gate64-desktop-smp2-200.txt` |
| 异常 | 200% 验证 run 串口无 `PANIC/EXCEPTION/STACK SMASH`（grep 计数 0，含 OOBE 完成 run）；构建 0 error/warning | `17`–`20`、`24-serial-*.txt`、`build-user.txt`、`build-image.txt` |

- 展示图（200% 终版）：`docs/assets/desktop-s3c2c-oobe-200-2026-12-27.png`（200% OOBE 账户类型页）、`desktop-s3c2c-desktop-200-zh-2026-12-27.png`（200% 桌面）、`desktop-s3c2c-display-scale-200-zh-2026-12-27.png`（Display 滚动到 UI SCALE 四档 200% 高亮）、`desktop-s3c2c-files-200-zh-2026-12-27.png`（Files 三列含日期）、`desktop-s3c2c-launcher-200-zh-2026-12-27.png`（启动器）、`desktop-s3c2c-tasks-200-zh-2026-12-27.png`（Tasks 5 列）、`desktop-s3c2c-800x600-150-zh-2026-12-27.png`（800×600@150 启动器）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3c2c-2026-12-27/`（200% 终版截图 19 张 + 200/clamp/OOBE 完整流程串口 + 门禁 2 份 + 构建日志；另 `legacy-250/` 保留 250% 设计期与 OOBE 修复前历史截图，已被 200 上限与本次修复取代，不作当前交付口径）。

## 4. 边界与开放项

- **关闭 `OPEN-DESK-SMALLRES-01`**：S3c-2c 通过全局逻辑缩放 + Settings 紧凑阈值 480 + 侧栏/启动器/About/Tasks 紧凑重排解决 800×600@100、640×480@100、800×600@150、1024×768@200 下的固定尺寸挤压；证据见上表。
- **关闭 `OPEN-DESK-OOBE-SCALE-01`（2026-12-27 修复并关闭）**：首启 OOBE 原在 200% 缩放下因 `oobe_sf` 的 10px 逻辑字号下限被放大到 20px 物理像素，step3 账户类型说明溢出卡片；改为按物理屏高求字号后 200% 四步向导/欢迎页/创建账户进桌面全流程通过，证据 `14`–`16d-oobe-200-*.png`、`24-serial-oobe200-complete.txt`；修复前对照归档 `legacy-250/before-fix-200-*` 与 `legacy-250/26-oobe-250-open-bug.png`。下一步无需再改 OOBE。
- **验证缺口（未写成已完成）**：F11 全屏键经 HMP `sendkey f11` 未产生 fullscreen 日志（PS/2 路径可能未映射，全屏行为本轮未实测）；屏保/控制中心/通知中心在 200% 未逐一截图（顶栏/电源菜单在 250 设计期验证，200 布局同源）；1280×1024@150/200、640×480@125/150+ 分辨率×缩放组合未逐一交互；锁屏/登录 200% 与 250 历史版未单独截图；PNG 查看器浮层高倍率未测；`gate64 --mode shell/desktop --smp 2` 已 PASS 但仅覆盖默认配置启动。以上保持为后续 S3c-2c 收尾/回归项，不阻塞 S3d-2 主线。
- 后续主线：S3d-2（Device Manager/Disk Manager/Log Viewer/系统工具）→ S3e（联网天气/组件/面板）→ S4 收口。既有开放 P2 不变：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。