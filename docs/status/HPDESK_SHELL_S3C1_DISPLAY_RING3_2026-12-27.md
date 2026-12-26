---
title: "hpdesk 能力迁入 S3c 切片 1：Display 页真实显示信息与基础外观开关（SYS_DISPLAY 只读 ABI / 屏保 / 窗口阴影 / 光标主题）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3c 切片 1：Display 页真实后端与基础外观开关（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）、内置 GUI 应用与 64 位内核。承接 S3b 切片 5（[S3b5 状态](HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)，已推送 `65da881f`）；`hpdesk.c` 仍为基线/参考，32/64 内核不合并。本切片把 Settings **Display** 页从占位改为真实后端：新增只读 `SYS_DISPLAY` 显示信息 ABI、`/data/k2_display.conf` 持久化、屏保（关/1/5/10 分钟）、窗口阴影开关、Classic/Modern 光标主题，并在 `desk_shell` 实时生效。**S3c 仅完成切片 1**；运行时分辨率切换、UI 缩放、壁纸淡入/取色、自定义强调色/背景色板留给 S3c-2，Display 页底部已如实标注 `RUNTIME MODE SWITCH / UI SCALE / ADVANCED COLORS: S3C-2`。

## 1. 内核只读显示信息 ABI：`SYS_DISPLAY(266)`

- `kernel/include/syscall.h`：新增 `SYS_DISPLAY 266`，`SYS_MAX 266→267`；`kernel/arch/x86_64/syscall_num_check.h` 注册唯一号表项。
- 新增 `kernel/include/hepu_display.h`（`HEPU_DISPLAY_ABI=1`、`HEPU_DISPLAY_CMD_INFO=0`、`HEPU_DISPLAY_MAX_MODES=16`）与 `hepu_display_info_t`：`width/height/bpp/pitch`、`switch_supported`、`mode_count` + 模式表 `mode_w/mode_h[16]`、`edid_present`、`edid_wmm/hmm`、`edid_pref_w/h`、`dpi`。
- `kernel/arch/x86_64/syscall64_full.c` 新增 `wrap_display()`：仅处理 `CMD_INFO`，`a2` 为用户输出缓冲（校验 ring3 地址范围后 `copy_to_user`）；数据全部来自 64 位真后端——`gfx64_get_info`、`gfx64_fb_desc`、`gfx64_runtime_mode_count/at`、`hs_edid_summary`、`hs_edid_dpi`。无 EDID 时 `edid_present=0`、`dpi=0`；`switch_supported` 仅表示 dispi 运行时模式表是否可用（`n>0`），**没有 `SET_MODE`，也没有伪造刷新率**。任意 ring3 可只读查询，不改显示状态（设置类写权限边界仍由后续切片定义）。

## 2. 显示外观配置：`/data/k2_display.conf`

- 新增 `user/libhepuui/src/ui_display_cfg.c`，声明在 `user/libhepuui/include/hepu/desk.h`：
  - `HUI_DISPLAY_CFG_PATH "/data/k2_display.conf"`；`hui_display_cfg_t { shadow, cursor_theme, screensaver_min }`，默认 `{1, 0, 0}`。
  - 文本三行定长 33 字节：`shadow=0|1`、`cursor=0|1`、`screensaver=00|01|05|10`（两位分钟值）。保存用固定长度覆盖写、不先 `unlink`，避免 `desk_shell` 轮询撞到空文件或读到旧值；解析仅接受合法枚举，非法/缺失回落默认值。
  - `hui_display_cfg_load/save/equal` 供 `desk_shell` 与 Settings 共用。

## 3. Modern 光标主题

- 新增 `user/libhepuui/src/ui_cursor_modern.c`，使用与内核 hpdesk 同一组 128px Modern 线稿源图、按 **24px 名义尺寸** 重新生成的 `user/libhepuui/src/ui_cursor_modern_data.c`（17 个变体，id 0 箭头 14×24；内核仍用 48px `cursor_modern_data.c` 供高缩放档）。24px 与 Classic Xcursor（24×24、alpha bbox 18×24）名义尺寸一致。生成脚本 `tools/gen_modern_cursor.py` 支持 `MODERN_CURSOR_TARGET/SRC/OUT` 环境变量：`MODERN_CURSOR_TARGET=24 MODERN_CURSOR_SRC=<源图目录> MODERN_CURSOR_OUT=user/libhepuui/src/ui_cursor_modern_data.c python3 tools/gen_modern_cursor.py`。
- 位图解析按内核参考实现逐行连续位流（行首 bit = `sj * b->w`），支持 100–200%（原设计上限 250%，已按用户决定收口 200%） 最近邻缩放（当前桌面固定 100%，UI 缩放归 S3c-2）；alpha 混合 fill/stroke，热点 `(hx,hy)` 缩放对齐。
- `desk_shell` 在 `cursor_theme=1` 时改画 Modern 箭头；`cursor=0` 仍走 `/usr/share/cursors/default.xcur` Classic（24×24）。实测同为 1024×768、指针 (500,500)：Classic 可见包围盒 18×24 px，Modern 14×24 px，高度一致。
- `user/Makefile`：`libhepuui.a` 加入 `ui_display_cfg.o`、`ui_cursor_modern.o`、`ui_cursor_modern_data.o`，Modern 源改为 ring3 24px 数据（不再链接内核 48px 数据），为 Modern 头文件编译加内核 `arch/x86_64` 头路径；K2 GUI 规则依赖 `hepu_display.h`。

## 4. Settings Display 页真实后端

- `user/apps/k2apps/settings_gui.c` 删除 `g_display_items` 占位与 `draw_pending_list`，新增 `draw_display_page`：只读显示信息区、屏保 `关 / 1 分钟 / 5 分钟 / 10 分钟`、窗口阴影 `关 / 开`、光标主题 `经典 / 现代`，底部标明配置路径与 S3C-2 边界。
- 选页时和每 100 tick 通过 `SYS_DISPLAY CMD_INFO` 刷新显示信息，日志仅在值变化时打印 `[SETTINGS-GUI] display info 1024x768 bpp=32 edid=1 dpi=100 switch=1 modes=6`；点击每个控件写 `/data/k2_display.conf` 并打印 `display set-shadow|set-cursor|set-screensaver ... save=ok|FAIL`。
- `user/libhepuui/src/ui_lang_catalog.h` 新增 17 条中文条目（总 **554** 条）；Display 页副标题中文最终为 `屏幕信息 / 屏保 / 窗口阴影与光标`（原含 `、` 不在 `HepuCJK.ttf` 覆盖内，出现缺字方框，已改用字体覆盖的 ` / ` 并复验无 tofu）。

## 5. `desk_shell` 实时应用

- 启动 `display_cfg_init()` 读 `/data/k2_display.conf` 并打印 `[DESK-SHELL] display cfg shadow=.. cursor=.. screensaver=.. source=startup`；主循环每 32 tick `display_cfg_poll()`，检测到变化打印 `source=settings` 并重绘。
- **窗口阴影**：`g_disp_cfg.shadow=0` 时屏蔽 `draw_card`、IME 候选条阴影、顶栏中央时钟岛阴影与 `draw_one_window` 窗口投影；`=1` 时保持 hpdesk 浅暖投影。实测阴影 ON 时窗口右边框外约 3 列像素被压暗（如 y=150 x=824：ON `(30,60,66)` vs OFF `(39,77,85)`），边框外区域差异像素 1454，底边外区域 3900（`shadow-pixel-diff.txt`）。
- **光标主题**：`cursor_theme=1` 时 `draw_cursor()` 调 `hui_cursor_modern_draw()`；`=0` 保持 Xcursor Classic。截图中 Modern 为白色填充+深色描边的标准箭头，与内核同源数据逐 bit 一致。
- **屏保**：`screensaver_tick()` 在未锁屏、未 OOBE、未处于屏保且 `screensaver_min>0` 时按桌面空闲秒数判断；到达阈值置 `g_saver_active=1` 并打印 `[SCREENSAVER] entered idle=60s timeout=1min`。`draw_frame()` 在屏保态只填充纯黑帧并 `SYS_FB_FLIP`，不重绘桌面/窗口/光标。任意键/鼠标输入唤醒并打印 `[SCREENSAVER] wake type=key|mouse ...`；唤醒的该次输入被吞掉，若由鼠标按键按下唤醒则持续吞掉移动与抬起直到主键全部释放，避免穿透点击下方应用；唤醒后 `g_redraw=1` 全量重绘。
- **锁屏/OOBE 不计入桌面空闲**：`screensaver_tick()` 在 `g_locked || oobe_ui_active()` 时把 `g_last_activity_sec` 重置为当前秒，避免锁屏/首启停留超过阈值后解锁瞬间立刻黑屏。

## 6. 本轮验证中定位并修复的问题

| 问题 | 根因 | 修复与验证 |
|---|---|---|
| 屏保选 1/5 分钟后保存成功但桌面不生效 | `hui_display_cfg_save` 在 `screensaver_min<10` 时多写一位前导 `0`，实际写成 `001/005`；`load` 只取两位得到 `00`，与原值相同，不触发 reload | 去掉多余前导零，始终写十位+个位（`00/01/05/10`），保持 33 字节；修复后 1 分钟模式 60.3 s 进入黑屏，`05` 持久化并可冷启动读回 5 |
| Modern 光标截图呈锯齿折线，不是箭头 | `ui_cursor_modern.c` 初版按字节对齐行跨度 `(w+7)/8` 解析 bits；内核数据与 `cur_modern_draw` 实际是逐行连续位流（行 bit 偏移 `sj*w`），28 像素宽行非整字节 | 改为 `bit_base = sj * b->w` 的连续位流解析，与内核公式一致；复测显示标准白色箭头+深色描边 |
| Display 页中国副标题出现两个缺字方框 | 中文译文用了 `、`（U+3001），不在 `HepuCJK.ttf` cmap 覆盖内 | catalog 改为 `屏幕信息 / 屏保 / 窗口阴影与光标`，复验截图无 tofu |
| 跟进修复（c4d72c3a 后暴露）：Modern 光标约为 Classic 的 2 倍大 | ring3 初版直接链接内核 `cursor_modern_data.c`，该数据按 48px 生成（28×48）；Classic `default.xcur` 首图为 24×24（可见 18×24），同一 100% UI 缩放下大小不一致 | 用同一组 128px 源图以 `TARGET=24` 生成 ring3 专用 `ui_cursor_modern_data.c`（id0 14×24），`user/Makefile` 改链接该文件；复测 Classic 18×24、Modern 14×24，高度相同、现代箭头线稿清晰；内核 hpdesk 参考数据不改 |
| 锁屏超过屏保阈值后解锁可能立刻黑屏 | `screensaver_tick` 在锁屏/OOBE 时直接 return，未刷新空闲起点；解锁后锁屏时长被算作桌面空闲 | 锁屏/OOBE 期间重置 `g_last_activity_sec`；实测锁定 70 s 后输入口令解锁，解锁后 5 s 内无 `[SCREENSAVER] entered` |

## 7. QEMU 验证（1024×768，SMP2）

测试镜像由最终 `s3c.img` 复制并注入 fixture（`/system.conf`、`/account.conf`、`/lang.conf`、`/data/k2_display.conf`；详见 `test-image.txt`）。交互使用 `-usb -device usb-tablet` 绝对指针 + PS/2 键盘；`gate64.py` 默认 `snapshot=on`，持久化测试改用 `snapshot=off` 的 `persist.img`。

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认启动与 Display 页真实信息 | 直接进入中文桌面；Settings→显示显示 `当前模式 1024 X 768 - 32 BPP - 100 DPI`、`EDID / DPI 信息 260 X 195 MM - PREF 1024 X 768`、`switch=1 modes=6`（6 个运行时模式） | `01-display-default.png`、`serial-display-final.txt` |
| 窗口阴影 OFF/ON 实时生效与可恢复 | 点关：`[SETTINGS-GUI] display set-shadow shadow=0 ... save=ok` → `[DESK-SHELL] display cfg shadow=0 cursor=0 screensaver=0 source=settings`；点开恢复 `shadow=1`；像素差证明边框外投影被移除/恢复 | `02-display-shadow-off-modern.png`、`05-display-restored-shadow-on-classic.png`、`shadow-pixel-diff.txt` |
| 光标主题 Classic ↔ Modern 实时切换与尺寸一致 | 点现代：`set-cursor ... cursor=1 save=ok` → desk_shell `cursor=1`，截图显示 14×24 箭头；点经典恢复 `cursor=0` 显示 18×24 Xcursor；两者高度均 24 px | `02-display-shadow-off-modern.png`、`11-cursor-classic-500-500.png`、`12-cursor-modern-24-500-500.png`、`13-cursor-classic-restored.png`、`14-cursor-size-compare.png`、`serial-display-final.txt`、`serial-cursor-size-fix.txt`、`cursor-size-fix.txt` |
| 屏保 1 分钟进入与键盘唤醒 | 点 1 分钟：`set-screensaver ... screensaver=1 save=ok` → desk_shell reload；约 60.3 s 后 `[SCREENSAVER] entered idle=60s timeout=1min`；黑屏截图 `nonblack=0`；按 `a` 后 `[SCREENSAVER] wake type=key code=0x61`，桌面/Settings 完整重绘 | `03-screensaver-black.png`、`04-screensaver-wake.png`、`serial-display-final.txt` |
| 鼠标唤醒不穿透到下方应用 | 先把指针移到「10 分钟」按钮并等待进入屏保；不移动指针直接按下/抬起（`btn down/up`）唤醒：日志 `[SCREENSAVER] wake type=mouse x=751 y=316 buttons=1`，`set-screensaver` 计数仍为 1，未触发设置更改（唤醒后仍高亮 1 分钟） | `08-persistence-wake-click.png`、`serial-persistence.txt` |
| 配置持久化与冷启动恢复 | 非 snapshot 运行点击阴影关/Modern/1 分钟后改选 5 分钟并终止；离线 debugfs 读回 `/data/k2_display.conf`：`shadow=0 / cursor=1 / screensaver=05`；同一镜像冷启动日志 `display cfg shadow=0 cursor=1 screensaver=5 source=startup`，Display 页高亮 5 分钟/关/现代 | `persistence-file.txt`、`06-persisted-display-page.png`、`serial-persistence.txt` |
| 两位数分钟值 10 解析 | 预置 `screensaver=10` 的 `cfg10.img` 冷启动：`display cfg shadow=1 cursor=0 screensaver=10 source=startup` | `serial-cfg10.txt` |
| 锁屏时长不计入桌面空闲 | 预置 1 分钟屏保；电源菜单锁屏，等待 70 s → 点击揭示 → 输入口令解锁（`auth ok user=dev (owner)`、`unlock fade done`）；解锁后 5 s 内无 `[SCREENSAVER] entered`，桌面保持唤醒 | `09-lock-wait70s-after-unlock.png`、`10-awake-5s-after-unlock.png`、`serial-lock-idle-reset.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| 启动布局 | `[BOOT-LAYOUT] OK: constants consistent`；kernel=1,055,112/1,441,792 B（73.18%，margin=386,680） | `check_boot_layout.txt`、`build-and-image.txt` |
| 异常检查 | 最终 run9/run10 及 run7 fixture 运行串口 `PANIC/EXCEPTION/STACK SMASH` 匹配均为 0 | 各 `serial-*.txt` 的 `[CHECK]` 行 |

- 构建：`make -C user -j4`（kernel 未再改，沿用本次已构建的 `hepu64` 内核）、`HEPU_IMG=/tmp/s3c/s3c.img HEPU_BUILD_DIR=/tmp/s3c/build bash tools/make_single_img64.sh`、`python3 tools/check_boot_layout.py` 均成功；最终镜像 `/tmp/s3c/s3c.img`（256MB，ext2 @ LBA13000）。
- 展示图（已更新为 24px Modern 版）：`docs/assets/desktop-s3c1-display-zh-2026-12-27.png`（默认状态：阴影开/经典/屏保关）、`docs/assets/desktop-s3c1-display-modern-noshadow-zh-2026-12-27.png`（阴影关 + 24px 现代光标）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3c1-2026-12-27/`（14 张截图 + 5 份过滤串口 + `persistence-file.txt`、`shadow-pixel-diff.txt`、`cursor-size-fix.txt`、`cursor-size-fix-build.txt`、`test-image.txt`、`build-and-image.txt`、`check_boot_layout.txt`、2 份门禁日志）。

## 8. 边界与后续

- 已完成：`SYS_DISPLAY CMD_INFO` 只读显示信息 ABI、`/data/k2_display.conf` 共享配置、Settings Display 页真实显示信息与屏保/阴影/光标三组开关、`desk_shell` 实时生效与持久化、Modern 光标同源数据渲染、屏保黑屏与输入唤醒不穿透、锁屏/OOBE 空闲隔离。
- **尚未实现（S3c-2；其中 2a 高级配色/壁纸淡入/取色已由 [S3c-2a 状态](HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md) 完成，以下剩余项归 2b/2c）**：运行时显示模式切换（需要 `SYS_DISPLAY SET_MODE` 与 FB 重映射、SHM/`desk_shell` 层缓冲与背景/顶栏层上限扩容、`lock_buf_surf` 与窗口重排配套；当前 `switch_supported=1` 只表示 dispi 后端/模式表可用，**未暴露切换**）、UI 缩放 100–200%（原设计上限 250%，已按用户决定收口 200%）（文字/控件/光标整体缩放与布局重排）、壁纸切换淡入与取色、自定义强调色/背景色板（`hs_color_panel` 等）。Display 页底部已如实标注这些为 S3C-2。
- 其余边界：屏保为纯黑帧无动画（hpdesk 屏保无动效要求，仅空闲黑屏）；Modern 以 24px 名义尺寸随 API `scale_pct=100` 绘制，当前与 Classic 同高，随 S3c-2 UI 缩放再同步放大（内核 hpdesk 参考仍保留原 48px 数据，未改内核）；无 EDID 设备路径（`edid_present=0`、`dpi=0`）代码已按真实后端实现但 QEMU 默认 EDID 存在，未单独做无 EDID 固件夹具测试；SYS_DISPLAY 返回的 `switch=1 modes=6` 为 QEMU std 显卡结果，未在真机复测。
- 既有开放项保持不变：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。
- 后续主线：S3c 切片 2（运行时分辨率切换 + UI 缩放 + 自定义配色/壁纸淡入）→ S3d-2（USB/磁盘等系统工具）→ S3e（联网天气/桌面组件/系统工具套件）；既有 P2 按需穿插，不阻塞 P1。