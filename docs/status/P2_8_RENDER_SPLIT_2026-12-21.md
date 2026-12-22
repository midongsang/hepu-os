---
title: "P2-8 执行结果：桌面渲染入口拆分（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# P2-8 执行结果：桌面渲染入口拆分（2026-12-21）

对应整改项：`docs/planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md` 第 8 条（P2-8）。

本轮是**纯代码搬移**：把 `hpdesk_render()` / `hpdesk_render_inner()` / `hs_window_render_all()`
按帧阶段与窗口视觉区拆成子函数，主入口只负责调用编排。未改绘制顺序、判定条件、脏区规则、
计时口径或输出格式；作为后续桌面迁出 ring0 的前置。

## 改动（仅 `kernel/shared/desktop/hpdesk.c`）

### 1. `hpdesk_render_inner()`：388 行 → 38 行

抽出以下阶段 helper（定义在 `hpdesk_render_inner()` 之前）：

- 启动/节拍：`hs_render_bg_clear_once()`（32 位首帧清底）、`hs_render_first_frame_geom()`（首帧日志）、
  `hs_render_ui_tick()`（welcome 帧、灵动岛/菜单/配色弹出、锁屏、COLUMNS 布局 tick）。
- 帧前判定：`hs_render_lock_minute_dirty()`、`hs_render_fullscreen_overlay_dirty()`、
  `hs_render_skip_frame()`。
- 局部刷新：`hs_cursor_draw_for()`、`hs_render_cursor_only()`、`hs_render_partial_frame()`。
- 全量内容帧：`hs_render_locked_frame()`（锁屏/登录早退）、`hs_render_wallpaper_phase()`、
  `hs_render_panels_phase()`、`hs_render_windows_phase()`、`hs_render_control_center_phase()`、
  `hs_poll_usb_storage()`、`hs_poll_status_500ms()`、`hs_check_driver_update_once()`、
  `hs_render_desktop_overlays_phase()`（launcher/配色/切换器/OOBE/电池面板/解锁淡出，保持原顺序）、
  `hs_render_full_content_frame()`。
- 帧末：`hs_render_present_frame()`（IME、trace、`hs_present_with_cursor()`、清脏与耗时统计）。

主函数只保留：清底 → 帧计数/关机早退 → 几何与 UI tick → 鼠标/锁屏分钟/动画/全屏 overlay/300 帧兜底 →
跳帧 → 重绘计数 → 光标局部 → 脏区局部 → 全量内容（必要时早退）→ present。

### 2. `hpdesk_render()`：152 行 → 18 行

抽出：

- `hs_render_32bit_prepare()`：原 `#ifndef __x86_64__` 的 gfx 全局校准、`s1_terminal_poll()`、
  `hpdesk_deskstate_drain()`。
- `hs_render_screensaver_frame()`：屏保空闲检测与黑屏早退（返回 1）。
- `hs_render_perf_t` + `g_render_perf` + `hs_render_profile_record_interval()`：A-2 256 项帧间隔环。
- `hs_render_trace_enter()` / `hs_render_trace_exit()`：`g_hpdesk_trace_frames` 与 `[GAME] render` 日志。
- `hs_render_profile_accumulate()`：`g_cyc_panel` / `g_prof_frames` 累计、`[PERF]` / `[PERF2]` 输出与
  统计重置；保留原阈值（32 位 `pf_n >= 2000 && pf_lines32 < 20`，64 位 `pf_n >= 300`）和输出格式。
  原来的函数内静态计数变量改为文件内静态 `g_render_perf` 结构体，初值与生命周期语义不变。

主函数只做：32 位准备 → 屏保早退 → 记录帧间隔 → 取 `t0/p0` → trace enter → `hpdesk_render_inner()` →
trace exit → 取 `t1/p1` → `hs_render_profile_accumulate()`。

### 3. `hs_window_render_all()`：310 行 → 94 行

抽出窗口区 helper：

- `hs_window_render_reuse_surface()`：`surface` 未脏时的复用/拖动带/上层交叠补画/`g_surf_reuse++`，返回 1；
  与原实现一致，复用分支直接 `continue`，不恢复动画临时偏移。
- `hs_window_begin_surface()`：清 surface/圆角底/`hs_target_begin()`，或直绘主缓冲时清裁剪并填背景。
- `hs_window_draw_titlebar()`：标题栏底色、圆角、悬停底色、全屏/最小化/最大化/关闭按钮。
- `hs_window_draw_border()`：聚焦边框或窗口边框。
- `hs_window_draw_title()`：应用图标、标题截断与 `font64_draw_string()`。
- `hs_window_draw_content()`：自定义渲染回调裁剪、surface blend、记录 `g_wn_*`、清 `content_dirty` 与
  `g_surf_repaint++`。

主循环仍负责 z-order 遍历、可见性/工作区/面板过滤、脏区外扩跳过、动画临时偏移、阴影/高光、`wrc`、
hover_rel 更新、surface ensure 与计时、依次调用 helper、恢复 `x/y`，并保留 `g_cyc_render_all` 计时。

### 4. 未改动的既有视觉区

顶栏 `hs_top_bar_render()`、Dock `hs_dock_render()`、通知 `hs_notification_render()`、启动器
`hs_launcher_render()`、壁纸 `hs_wallpaper_render()`、光标 `hs_present_with_cursor()`、面板注册表
`hs_panel_render_all()` 等原有独立 renderer 本轮不动。既有 `hs_sidebar_render()` 约 204 行，
属于本轮范围外的边界项。

## 验证

| 项目 | 命令/方法 | 结果 |
|---|---|---|
| 64 位全量构建 | `make -C kernel/arch/x86_64 -B -j4` | RC=0，0 error，0 个 `implicit declaration`；见 `build64.log` |
| 64 位链接符号 | `nm build_x86_64/hepu-kernel64.elf \| grep ' U '` | 空（无未定义符号） |
| 启动布局护栏 | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` | OK：1,377,280 / 1,441,792 字节（95.53%），余量 64,512 字节 |
| 32 位全量构建 | `make -B -j2` | RC=0，0 error，生成 `build_v250/hepu-kernel.bin` |
| 32 位 KUnit 回归 | `python3 tools/ci/kunit32.py build_v250/kernel.elf /tmp/kunit32_p28_final.log --timeout 90` | `KUNIT32: PASS`，`[KTEST] RESULT: ALL PASS`（56 套件 / 629 通过 / 0 失败 / 6 跳过） |
| 函数行数审计 | 对 `HEAD` 与工作树跑括号匹配统计（见 `func_lines.txt`） | `hpdesk_render_inner` 388→38；`hpdesk_render` 152→18；`hs_window_render_all` 310→94；新增阶段 helper 均 ≤ 64 行，窗口 helper 最长 90 行 |
| 64 位镜像打包 | `HEPU_IMG=/tmp/p28_single.img HEPU_BUILD_DIR=/tmp/p28_build bash tools/make_single_img64.sh` | RC=0，生成 256M 镜像 |
| 64 位 QEMU 冒烟 | `python3 tools/ci/qemu_smoke.py /tmp/p28_single.img /tmp/p28_smoke64_final.log --timeout 90` | `SMOKE PASS`，见到 `[DESKTOP64] Hepu Desktop started via desk_registry` |
| 64 位锁屏/桌面交互冒烟 | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/p28_single.img` | `P1-5 TIMEZONE SMOKE: PASS`（无密码直达桌面 / 有账户进入登录页两场景） |
| 桌面视觉抽查 | 从最终镜像启动、单击锁屏进入桌面后经 QMP `screendump` 抓取 `desktop_1024x768.png` | 1024×768 截图中顶栏、时间/天气胶囊、Settings 窗口（标题栏/按钮/边框/投影/侧栏/内容）、左下侧天气卡与底部 Dock 均正常绘制；未出现黑屏或窗口缺失 |
| 在线 GitHub Actions | run `50785146411`（head `15c814f`） | `completed/success`；14 个功能步骤 + 收尾步骤全部 success（含 64 位构建、布局检查、32 位构建与 KUnit、打包、QEMU 冒烟、P1-5 两项）；见 `ci_success.txt` / `ci_run_summary.json` |

证据目录：`docs/status/evidence-p2-8-2026-12-21/`。

## 限制与未覆盖

- 本轮做的是源码级搬移 + 形式验证，**未在拆分前旧二进制与拆分后新二进制上做逐像素截图 diff**；
  行为保持的证据是调用顺序/条件逐项对照、编译与链接检查、32 位 KUnit、64 位 QEMU 冒烟、
  锁屏/桌面交互冒烟及一张最终桌面截图。
- 未运行 64 位 KUnit 全量套件（同 P2-7 限制：64 位 `shell_cmd_ktest` 仅注册 4 套件）。
- 32 位侧只做了全量构建与 KUnit 回归，未做 32 位图形界面截图回归。
- 既有 `hs_sidebar_render()` 约 204 行未在本项拆分；后续桌面出核（第 9 条）另立计划时再处理。