---
title: "hpdesk 外观迁入 S2b③a：字体/图标/光标与桌面几何收口（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观迁入 S2b③a：字体/图标/光标与桌面几何收口（2026-12-26）

> 范围：S2b 第③项的第一步——迁入 hpdesk 同源 TTF 字体、32/64 位图标位图、Xcursor 光标，并按 hpdesk 0.69.3 实拍修正 S1 阶段顶栏/侧栏/时钟/底部指示条的几何偏差，完成 6 个内置 GUI 应用的比例字体与等宽终端适配。**不写成 S2b③ 全部完成**：PNG 图片壁纸与真实缩放/STRETCH、S2b④ 窗口布局/workspace/通知视觉仍开放。
> 口径：`hpdesk` 仍是正统外观基线；64 位 ring3 `/bin/udesk64.elf`（`user/apps/desk_shell`）是唯一实现载体；本轮不改内核、不删除旧 `hpdesk.c`、不改变文本回退。

## 1. 完成内容

### 1.1 字体（TTF 比例字体 + 等宽终端字体）

- `libhepuui` 新增 TTF 解析与位图渲染：`hui_font_init_path()` 可加载指定路径字体，提供 `hui_text_width()`、`hui_draw_text_px/center_px/mono_px`；旧的 `hui_draw_text()` 档位映射为 12/16/24 px 比例字体。UI 字体默认加载 `/fonts/DejaVuSans-Subset.ttf`（ASCII 32..126，实机日志 `glyphs=137 upm=2048`），`hdesk_connect()`（`user/libhepuui/src/desk_client.c`）自动初始化。
- 终端独用等宽字体 `/fonts/OpenMonoNerd-ASCII.ttf`：由 `kernel/fonts/OpenMonoNerd-Regular.ttf` 用 fontTools 裁出 ASCII 32..126 子集（96 glyphs、upm=1000、advance=600、全简单字形无 composite，18,272 B，随仓库保存，原字体 OFL 许可适用）。`hui_font_init_path()` 为它使用独立 64 KiB alt buffer，不覆盖 UI 字体；`terminal_gui.c` 采用 14 px 字高、9 px 步进的等宽绘制，`COLS=78`（78×9=702 px < 736 px 内框），解决直接使用比例字体时字符宽窄不一、列对齐错乱的问题。
- 6 个内置应用按真实像素宽度适配：Settings 按钮文字 `hui_draw_text_center_px` 12 px 垂直居中；Notes SAVE 16 px、光标 x 用 `hui_text_width(line,16)`、换行加入 16 px 真实像素宽度检查；Calculator 显示区按像素宽右对齐并在 24 px 放不下时降 16 px；Files/Terminal 源码中的 em dash `—` 改为 ASCII `-`（当前子集不含 em dash，缺字会消失）。
- 构建脚本同步写入新字体：`tools/make_single_img64.sh`、`tools/make_hybrid_img.sh`、`tools/make_uefi_dual_img.sh`、`tools/make_rootfs32.sh`、`tools/build_uefi_dual.py`；同时修复 `build_uefi_dual.py` 中未定义变量 `img_path` → `ext2_tmp` 的镜像路径问题（`py_compile`/实机镜像构建已验）。

### 1.2 图标、光标与桌面几何（对齐 hpdesk 0.69.3 实拍）

- **同源图标位图**：把 `kernel/shared/desktop/hs_icons_data.h` 复制到 `user/libhepuui/include/hepu/hpdesk_icons_data.h`；`libhepuui` 支持 32×32 应用图标与 64×64 顶栏状态图标位图缩放绘制。内置 6 应用映射：Terminal→`hs_ico_menu_bar`、Files→`hs_ico_home_v2`、Tasks→`hs_ico_clock`、Settings→`hs_ico_settings`、Notes→`hs_ico_doc_list`、Calculator→`hs_ico_add`；外部 HUG3 应用回退 `hs_ico_grid_all`。侧栏格子 80×88、图标块 48×48（圆角 10、32×32 图标居中）、标签 10 px 且空格换行、应用名 Title Case。
- **顶栏/时钟/底部条**：由旧三分离胶囊改为 hpdesk 合成顺序——整条全宽 1004×32 圆角胶囊（x=10,y=8,r=18，alpha 224/255 压壁纸）+ 居中 120×28 时钟岛（再 alpha 224 叠在顶栏上，呈现更亮一档）；左侧 1 个金色长胶囊 + 3 个圆点，右侧 4 枚 24 px 状态图标（wifi/speaker/gear/power）；大时钟 48 px、位置 `(min(380, fw/8), 200)`，日期 20 px 在时钟下方 `+10,+85`，格式 `December 26, Saturday`，移除旧版第三行 `HEPUOS RING3 DESKTOP`；底部指示条为居中 124×6 金色胶囊。实拍关键色与参考截图一致：顶栏 (205,202,191)、金胶囊 (178,155,104)、时钟岛 (225,217,202)、底部金条 (201,169,110)。
- **侧栏**：高度 566→500（对齐参考 y=60..560）；tab 110×28、折叠按钮 20×20、标题 18 px；`theme1` 侧栏前景 `#5C4A32`、边框 `#D4C8B0`，theme2 选中 tab 文字改深青 `0x003544`（theme3 仍白）。
- **窗口与光标**：标题栏增加 18×18 应用图标 + 12 px 标题（6 个内置应用与任务条/缺库横幅文字统一随 TTF 渲染）；光标从旧十字准星改为 hpdesk 同源 Xcursor（解析 `/usr/share/cursors/default.xcur`，24×24，hot=(1,0)，失败回退旧准星），串口日志 `[DESK-SHELL] cursor=xcur 24x24 hot=(1,0)`。

### 1.3 未改动

- 窗口 IPC/SHM 协议、最多 6 窗口/最小化/最大化/任务条/关闭、外部 HUG3 启动器与缺库横幅、壁纸/布局持久化（S2b⑤）、主题文件轮询机制均保持；未改 32 位桌面与内核源码。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG，1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 全量镜像构建 | `tools/make_single_img64.sh` 成功；rootfs 中 `/fonts/OpenMonoNerd-ASCII.ttf` 18,272 B 存在 | `artifact_sha256.txt` |
| `gate64.py --mode desktop --smp 2` | `GATE64-DESKTOP smp=2: PASS` | `gate64_desktop_smp2.txt`、`gate64_desktop_smp2.serial.txt` |
| `gate64.py --mode shell --smp 2` | `GATE64-SHELL smp=2: PASS` | `gate64_shell_smp2.txt`、`gate64_shell_smp2.serial.txt` |
| `check_boot_layout.py` | `[BOOT-LAYOUT] OK: constants consistent` | 同轮本地输出 |
| 字体/光标启动日志 | `[HEPUUI] font TTF /fonts/DejaVuSans-Subset.ttf glyphs=137 upm=2048`；`[DESK-SHELL] font=TTF`；`[DESK-SHELL] cursor=xcur 24x24 hot=(1,0)`；Terminal 加载 `OpenMonoNerd-ASCII.ttf glyphs=96 upm=1000` | `serial_s2b3_ui.txt` |
| 空桌面 | 全宽半透明顶栏 + 居中时钟岛 + 金色长胶囊/圆点 + 4 枚位图状态图标 + 48 px TTF 时钟/20 px 日期 + 侧栏把手 + 124×6 底部金条 + 离线天气卡 | `01-desktop.png` |
| 侧栏 Apps 网格 | 280×500 奶油面板；Apps/Weather tab、`Applications` 标题、6 个 hpdesk 图标位图与 10 px 标签（3 列×2 行）与参考截图布局一致 | `02-sidebar-apps.png`、`03-sidebar-weather.png` |
| 终端等宽与键盘输入 | 实拍显示 `ush$ echo hi` → `hi` → `ush$` 正常回显与换行，标题栏/正文/底部提示等宽对齐；6 个内置应用均 READY | `04-terminal.png`、`05-terminal-typed.png`、`serial_s2b3_ui.txt` |
| Settings 与主题切换 | TTF 下 Settings 窗口 620×540 排版无重叠，pill 按钮垂直居中；切深色 `theme=2` → 切回浅暖 `theme=1`，窗口与侧栏同步换肤 | `06-settings.png`、`07-settings-dark.png`、`08-sidebar-dark.png`、`09-settings-light.png` |
| 6 窗口并存 | Terminal/Settings/Files/Calculator/Tasks/Notes 连续启动全部 `CONNECTED`/`READY`（6 窗口、6 SHM、6 任务条 chip），任务条文字切 TTF 后不溢出 | `10-six-windows.png`、`11-six-windows-sidebar.png`、`serial_s2b3_ui.txt` |
| 稳定性 | 全流程串口 `PANIC`/`EXCEPTION`/`STACK SMASH` 计数 0；桌面主循环存活 | `serial_s2b3_ui.txt` |

## 3. 未完成与保留边界

1. **S2b③ 未完部分**：PNG 图片壁纸解码与 `/usr/share/wallpapers/wallpaper*.png` 资产迁入、真实逐像素缩放/`STRETCH` 与 `FILL` 差异仍待做（沿用 S2b⑤ 的程序化壁纸边界）。
2. **S2b④ 未开始**：窗口布局/workspace 指示（顶栏工作区点目前固定高亮 0 号）/通知视觉对齐。
3. **字体字符集边界**：当前 DejaVuSans 子集与 OpenMonoNerd 子集均只含 ASCII 32..126（外加子集内已有符号），不含中文/CJK；内置 UI 仍为英文，中文界面需后续接入 CJK 字体（或中文点阵/回退），本轮未宣称支持中文渲染。`hui_font_init_path()` 的 alt buffer 属于进程内全局状态，当前仅 Terminal 使用；若未来同进程需并存多种 alt 字体需扩展接口。
4. **外部 HUG3 应用网格回归未在本轮重截**：全新默认镜像无已安装外部 HUG3 应用；`hs_ico_grid_all` 映射仅代码生效。S1 的 D2a 三链路（native64/缺 requires/linux64）证据仍有效，但后续须在 D2a 夹具镜像上补一次外部应用第 3 行图标/标签截图，确认新 80×88 网格与 10 px 标签换行对长应用名正常。
5. **主题 3（暖琥珀）** 本轮未重新截屏（S2a 已验证切换；本轮截图覆盖主题 1/2 往返）；后续 S2b③ 补测可顺带覆盖。
6. **既有开放项**：`OPEN-DESK-SKIN-01` 仍保留（PNG 壁纸/S2b④/S3 能力等）；`OPEN-DESK-PID-01` 仍按原条件（连续 10 次冷启动点击 Settings）待关闭；S2b⑤ 曾出现的 `desk.pid not found` 本轮 6 应用启动与两轮门禁均未复现。
7. **门禁边界**：32 位门禁与全量 `tools/gate.sh` 本轮未重跑；本轮覆盖 64 位全新默认镜像的 desktop/shell SMP2 门禁、构建布局检查与 6 应用实机交互。

## 4. 代码落点与证据

- 代码：`user/libhepuui/src/ui_draw.c`、`user/libhepuui/src/desk_client.c`、`user/libhepuui/include/hepu/desk.h`、`user/libhepuui/include/hepu/hpdesk_icons_data.h`、`user/apps/desk_shell/desk_shell.c`、`user/apps/k2apps/{settings_gui,notes_gui,files_gui,terminal_gui}.c`、`user/apps/calculator_gui/calculator_gui.c`、`user/Makefile`、`kernel/fonts/OpenMonoNerd-ASCII.ttf`、`tools/{make_single_img64.sh,make_hybrid_img.sh,make_uefi_dual_img.sh,make_rootfs32.sh,build_uefi_dual.py}`。
- 证据目录：`docs/status/evidence-hpdesk-skin-s2b3-2026-12-26/`（11 张 1024×768 QEMU 截图 `01-desktop.png`..`11-six-windows-sidebar.png`；`serial_s2b3_ui.txt`、`gate64_desktop_smp2.txt/.serial.txt`、`gate64_shell_smp2.txt/.serial.txt`、`qemu.log`、`artifact_sha256.txt`）。
- 展示资产：`docs/assets/desktop-hpdesk-fonts-s2b3-2026-12-26.png`、`docs/assets/sidebar-apps-hpdesk-icons-s2b3-2026-12-26.png`、`docs/assets/terminal-mono-s2b3-2026-12-26.png`、`docs/assets/settings-fonts-s2b3-2026-12-26.png`、`docs/assets/six-windows-hpdesk-fonts-s2b3-2026-12-26.png`。
- 前置：[HPDESK_SKIN_RING3_2026-12-26.md](HPDESK_SKIN_RING3_2026-12-26.md)（S1）、[HPDESK_SKIN_S2_RING3_2026-12-26.md](HPDESK_SKIN_S2_RING3_2026-12-26.md)（S2a）、[HPDESK_SKIN_S2B_RING3_2026-12-26.md](HPDESK_SKIN_S2B_RING3_2026-12-26.md)（S2b⑤）；路线：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。