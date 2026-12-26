---
title: "hpdesk 能力迁入 S3c 切片 2a：高级配色与壁纸过渡（自定义强调色/背景色板、AUTO 壁纸取色、16 帧壁纸淡入）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3c 切片 2a：高级配色与壁纸过渡（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）、内置 GUI 应用与 `libhepuui`。承接 [S3c-1 状态](HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)（Display 页真实信息/屏保/阴影/Modern 光标，已推送 `8f0351c3`）；`hpdesk.c` 仍为基线/参考，32/64 内核不合并，内核本轮零改动。S3c-2 拆为 **2a 高级配色与壁纸过渡（本切片）→ 2b 运行时分辨率 → 2c UI 缩放 100–200%（原设计上限 250%，已按用户决定收口 200%）**；Display 页底部仍如实标注 `RUNTIME MODE SWITCH / UI SCALE: S3C-2`。

## 1. 共享配色后端 `/data/k2_colors.conf`

- 新增 `user/libhepuui/src/ui_color_cfg.c`（并加入 `user/Makefile` 的 `libhepuui.a`），API 声明于 `user/libhepuui/include/hepu/desk.h`：`hui_color_cfg_t { accent, bg }`、`hui_color_cfg_load/save/equal/defaults`、`hui_color_resolve_accent/bg`、`hui_color_read/write_auto`、`hui_color_sample_wallpaper`、`hui_color_auto_from_sample`、`hui_color_on_accent`、`hui_color_apply_palette`、`hui_color_theme_accent/bg`。
- `/data/k2_colors.conf` 定长 16 字节，覆盖写、不先 `unlink`，避免轮询撞到空文件：`accent=NN\nbg=NN\n`。`accent`：`00..07` 8 组预设、`08=AUTO`（壁纸取色）、`09=THEME`（主题默认）；`bg`：`00..08` 9 组背景色板、`09=THEME`。非法/缺失回落默认（`accent=9 bg=9`）。
- 强调色预设沿用 hpdesk 8 色相族（Lavender/Red/Orange/Yellow/Teal/Blue/Purple/Pink），按浅暖与深青文字对比度调校：`0x7059C6, 0xBB443C, 0xAD6118, 0x8A7100, 0x207F7F, 0x2F6FAE, 0x8352B0, 0xAD4380`。背景色板与 hpdesk `g_color_presets` 同值：`0xF7F3EA, 0xFAF6EE, 0xE8DFD0, 0x1C1B1F, 0x243447, 0x2E3440, 0x0B3B4F, 0x1B3A2F, 0x3A1F2B`。
- 壁纸取色 AUTO：`hui_color_sample_wallpaper` 对壁纸缓存 6×4 网格（去掉四周 12.5% 边距）取最饱和像素（`sat>40/256` 才有效，纯色/低饱和回落主题强调色）；`hui_color_auto_from_sample` 按采样色相旋转主题强调色、保留主题强调色 S/L，避免直接拿壁纸色当按钮色导致文字对比度失控；解析结果写 `/data/k2_colors.auto`（定长 14 字节 `accent=RRGGBB\n`）供各内置应用同步。`hui_color_on_accent` 按底色亮度自动选深/浅前景。

## 2. `desk_shell` 实时应用

- `load_pal` 在主题默认色板后调用 `hui_color_apply_palette` 叠加自定义强调色/背景色/AUTO；`hp_accent()` 在 accent 非 THEME 时返回 `g_pal.accent`（默认保持原金色）；侧栏选中标签用 `hui_color_on_accent`。
- 新增 `color_reload()`：每 16 tick 读主题/壁纸/布局/`k2_colors.conf`/`k2_colors.auto`，变化时打印 `[DESK-SHELL] colors cfg accent=.. bg=.. source=settings`、`colors auto=0x.. source=desk`、`theme=.. source=settings` 并重绘；`draw_frame` 在 `draw_wallpaper` 后再次 `load_pal`，让 AUTO 取色与新强调色同帧生效；`build_bg_cache` 缓存键新增背景色，但仅当背景可见（`SOLID` 或 `FIT/CENTER` 留边）时才因 bg 变化重建，PNG 满屏时改背景色不重建壁纸缓存。
- AUTO 取色 `auto_accent_refresh()`：每次壁纸重建后采样缓存，成功/变化时打印 `[DESK-SHELL] accent auto sampled=0x.. resolved=0x.. theme=..`，写 `k2_colors.auto`。
- **壁纸 16 帧淡入**：`WP_FADE_W=192, WP_FADE_H=144, WP_FADE_FRAMES=16`。重建缓存前把旧缓存降采样进 `g_wp_fade_buf` 并打印 `wallpaper fade start frames=16 old=192x144`；新壁纸写入 `g_surf` 后 `wp_fade_apply` 按 `a_old=left*255/16` 混合壁纸层 16 帧（其余窗口/顶栏/文字仍全量不透明重画），结束打印 `wallpaper fade done frames=16`。
- `ui_color` / `desk_client.c`：`hui_theme_apply` 在主题默认色板后叠加配色；`hui_theme_poll` 把 theme/accent/bg/auto 全纳入变化检测并打印 `[HEPUUI] theme changed=t accent=a bg=b auto=0x...`，Editor/Files/Tasks/Calculator/Settings 等内置应用自动重绘同步。

## 3. Settings Appearance 页真实控件与中文化

- `user/apps/k2apps/settings_gui.c` Appearance 页在原有主题/壁纸/布局/顶栏控件下新增两行真实控件：`强调色 - 点击色块、自动或主题`（8 个 26×26 色块 + `自动` + `主题`）与 `背景色 - 用于纯色壁纸`（9 个 26×26 色块 + `主题` 复位）；底部两行说明 `自动取壁纸主色  主题使用默认强调色` / `点背景色块同时切换到纯色壁纸`；footer 显示 `强调色 AUTO|THEME|序号 背景 THEME|序号`。窄宽度时色板/按钮自动换行（延续 S2g 原生 reflow）。
- 点击强调色块/AUTO/THEME 写 `k2_colors.conf`、调 `hui_theme_apply`、立即重绘，日志 `[SETTINGS-GUI] colors accent=.. bg=.. action=accent-preset|accent-auto|accent-theme`；点背景色块同时把壁纸切到 `SOLID(5)`（对齐 hpdesk 行为）并打 `[SETTINGS-GUI] wallpaper=5` + `action=bg-preset`。
- 对比度：选中导航项/主按钮/运算符按钮等强调色填充上的前景改用 `hui_color_on_accent`（`settings_gui.c` pill、`editor_gui/files_gui/tasks_gui` draw_button、`calculator_gui` 运算符键）。
- `ui_lang_catalog.h` 新增 6 条 Appearance 新控件中文与 `AUTO`/页脚 `ACCENT`/`BG` 共 8 条（总 **562** 条，仍按英文 UTF-8 字节序）；Appearance 页标题、说明与 footer 全中文，CJK 字体下无 tofu。

## 4. 本轮验证中定位并修复的问题

| 问题 | 根因 | 修复与验证 |
|---|---|---|
| 壁纸切换停在旧图，只有 `wallpaper fade start` 没有 `done` | `draw_frame` 末尾无条件 `g_redraw=0`，把 `wp_fade_apply` 为下一淡入帧设置的 `g_redraw=1` 清掉 | 改为 `if (!wp_fade_active()) g_redraw = 0;`；run3a 观察 16 帧完成 `wallpaper fade done frames=16`，并停帧截到中间混合帧 |
| 点背景色块 SOLID 闪一帧旧底色并重放淡入 | Settings 依次写 `k2_colors.conf` 与 `k2_wallpaper`，SMP2 下 `desk_shell` 的 `color_reload` 可能恰好在两次写入之间读取（前读旧配色、后读新壁纸）；且满屏 PNG 时 bg 变化也无谓重建缓存 | Settings 先写配色再写壁纸；`desk_shell` 检测到配色/壁纸变化后暂缓 3 tick 合并多文件落盘（`g_color_settle`）；背景色仅在可见时参与缓存键。复测一次 bg 点击仅 1 次 `colors cfg` + 1 次 `fade start/done`，采样为酒红 `0x3a1f2b→0xa7436c` |
| QEMU 停帧取证脚本恢复失败（工具侧） | 探针脚本用 QMP `execute:"continue"`，正确命令为 `cont`，VM 保持暂停导致等待超时 | 修正探针命令后恢复；非产品代码问题，记录避免复踩 |

## 5. QEMU 验证（1024×768，SMP2）

测试镜像 `/tmp/s3c2a/s3c.img`（由最终源码重建），复制为 `test.img` 注入 fixture（`/system.conf`、`/account.conf`、`/lang.conf=zh`、`/data/k2_display.conf`）；交互使用 `-usb -device usb-tablet` 绝对指针 + PS/2 键盘；持久化用 `HEPU_NO_SNAPSHOT=1`（`snapshot=off`）。

| 场景 | 结果 | 证据 |
|---|---|---|
| Appearance 新布局与中文化 | Settings→外观：中文页签/标题，8 强调色+AUTO+主题、9 背景色+主题全部可见无重叠，footer `主题 1 壁纸 0 布局 0 顶栏 0 强调色 THEME 背景 THEME` | `01-appearance-zh.png` |
| 壁纸 WARM 淡入 16 帧 | 点「暖色」：`wallpaper=WARM(1)` → `fade start frames=16 old=192x144` → `wallpaper PNG style=WARM ... 512x288` → `fade done frames=16`；停帧截图可见旧默认壁纸→暖棕的中间混合帧 | `02-wallpaper-warm-fade-start.png`、`03-wallpaper-warm-fade-mid.png`、`04-wallpaper-warm-auto-theme-zh.png`、`serial-s3c2a-filtered.txt` |
| 背景色块 → SOLID 酒红（合并单次重绘） | 点第 9 个背景色块：`[SETTINGS-GUI] wallpaper=5` + `colors accent=9 bg=8 action=bg-preset` → 合成器 `colors cfg accent=9 bg=8` → `wallpaper=SOLID(5)` → 1 次 `fade start/done`；`[HEPUUI] theme changed=1 accent=9 bg=8`；断言 `fade_starts=1 colors_cfg=1`；底部指示条/侧栏/选中按钮同步酒红 | `05-solid-wine-theme-zh.png`、`serial-s3c2a-filtered.txt` |
| AUTO 强调色（壁纸取色） | 默认壁纸 `sampled=0xe3e50 resolved=0x4389a7`（run2 蓝）；酒红 SOLID `sampled=0x3a1f2b resolved=0xa7436c`（run3a 玫红）；WARM `sampled=0x493626 resolved=0xa76e43`（run4 暖橙）；`[HEPUUI] theme changed ... auto=0x..` 各内置应用同步；底部指示条/侧栏/选中按钮/顶栏圆点同步 | `06-solid-wine-auto-zh.png`、`09-warm-auto-zh.png`、`serial-s3c2a-filtered.txt` |
| 持久化与冷启动恢复 | snapshot=off 点击 AUTO + 酒红 SOLID 后退出；离线 debugfs 读回 `/data/k2_colors.conf = accent=08 bg=08`、`/data/k2_wallpaper = 5`、`/data/k2_colors.auto = accent=A7436C`；同一 `test.img` 冷启动：`wallpaper=SOLID(5)`、`accent auto sampled=0x3a1f2b resolved=0xa7436c`、Settings READY `wallpaper=5`，桌面直接呈酒红底+玫红强调色，Appearance 高亮 AUTO+第 9 个背景色块且 footer `强调色 AUTO 背景 9` | `persist-files.txt`、`07-persisted-desktop-auto-wine.png`、`08-persisted-appearance-auto-wine.png`、`serial-s3c2a-filtered.txt` |
| 手动强调色/主题复位 | run2：手动蓝（accent=5）→ AUTO → 背景 THEME（保留 SOLID）→ 强调色 THEME 全部恢复，日志 `colors cfg`/`theme changed` 同步 | 见 run2 日志记录（`/tmp/s3c2a/run2/console.txt`） |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| 启动布局 | `[BOOT-LAYOUT] OK: constants consistent`（内核未改，沿用 S3c-1 内核） | `check_boot_layout.txt` |
| 异常检查 | run3a/run3b/run4 串口 `PANIC/EXCEPTION/STACK SMASH` 匹配均为 0 | `anomaly-check.txt` |

- 构建：`make -C user -j4` 无 warning/error（`udesk64.elf` 277,376 B、`settings_gui.elf` 114,176 B）；`HEPU_IMG=/tmp/s3c2a/s3c.img HEPU_BUILD_DIR=/tmp/s3c2a/build bash tools/make_single_img64.sh` 成功。
- 展示图：`docs/assets/desktop-s3c2a-colors-appearance-zh-2026-12-27.png`（AUTO + 酒红 SOLID，冷启动恢复）、`docs/assets/desktop-s3c2a-warm-auto-zh-2026-12-27.png`（WARM 壁纸 + AUTO 暖橙强调色）、`docs/assets/desktop-s3c2a-fade-mid-2026-12-27.png`（16 帧淡入中间帧）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3c2a-2026-12-27/`（9 张截图 + 过滤串口 + 持久化文件 + 构建/镜像/检查/门禁日志）。

## 6. 边界与后续

- 已完成 S3c-2a：`/data/k2_colors.conf` + `k2_colors.auto` 共享后端、8 强调色预设 + 9 背景色板 + AUTO 壁纸取色 + 主题复位、Settings Appearance 真实控件与中文化、`desk_shell` 与内置应用实时同步、16 帧壁纸淡入、冷启动持久化。
- **尚未实现（S3c-2b）**：运行时显示模式切换（`SYS_DISPLAY SET_MODE`、FB 重映射、SHM/层缓冲与 `lock_buf_surf` 配套、窗口重排）。
- **尚未实现（S3c-2c）**：UI 缩放 100–200%（原设计上限 250%，已按用户决定收口 200%）（文字/控件/光标整体缩放与布局重排）。
- 其他边界：AUTO 取色为 6×4 网格单点最高饱和度启发式，无主色聚类，极端多色壁纸取色可能不具代表性；壁纸淡入仅混合壁纸层（16 帧按主循环 tick 推进，非固定 60Hz 定时）；主题 2 深青/主题 3 暖琥珀下配色预设沿用同一组预设色，未做逐主题单独调色；`OPEN-DESK-TINY-REFLOW-01` 的 Appearance 极小窗口滚动仍按既有开放项保留。
- 既有开放 P2 保持不变：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。
- 后续主线：S3c-2b（运行时分辨率）→ S3c-2c（UI 缩放）→ S3d-2（USB/磁盘等系统工具）→ S3e（联网天气/桌面组件/系统工具套件）。