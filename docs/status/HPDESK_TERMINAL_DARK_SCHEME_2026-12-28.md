---
title: 终端黑色半透明配色与标题栏修复（hpdesk / ring3）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/k2apps/terminal_gui.c
---

# 终端黑色半透明配色与黑色标题栏（2026-12-28）

> 起因：用户上传 P2-2 TILE 三窗截图并圈出终端标题栏/窗口，要求：终端窗口背景改成**黑色透明**、字体颜色改成**绿色**，圈出的标题栏（拖动栏）改成**黑色配色**。
> 结论：**已完成**。终端正文纯黑底 + 绿色正文/绿色提示/暗绿细框，`desk_shell` 对 TERMINAL 窗口以 alpha 合成实现半透明黑（可透出壁纸/下层窗口/桌面组件）；TERMINAL 标题栏改为黑色半透明、绿色图标/标题/细线与暗色控制按钮，其他应用窗口保持原主题。最终 clean 构建、QEMU SMP2 交互截图（100% 浮动/TILE 与 200% 缩放）及双门禁通过。TILE 338px/高缩放极窄终端底部提示文案截断为既有问题，登记 `OPEN-DESK-TERM-COMPACT-01`（P3）。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/k2apps/terminal_gui.c` | 新增终端专用常量 `TERM_BG_COLOR=0x000000`（纯黑底，由 compositor 做半透明合成）、`TERM_FG_COLOR=0x47E27A`（绿色正文/输入/光标）、`TERM_MUTED_COLOR=0x5FC98F`（暗绿页脚/启动提示）、`TERM_FRAME_COLOR=0x207046`（暗绿 1px 内框）、`TERM_ERR_COLOR=0xFF9070`（仅 SHELL EXITED 错误提示）。`draw_ui()` 全部改用终端常量，不再跟随浅色/深色主题的奶油色 `HUI_COLOR_*` 窗口/输入底色。 |
| `user/apps/desk_shell/desk_shell.c` | 新增 `win_is_terminal()`（标题 `TERMINAL`）、`TERM_BODY_ALPHA=204`、`TERM_TITLE_ALPHA=232`。`blit_window()` 对终端表面按 alpha 叠到当前 `g_surf`（壁纸/下层窗口/组件）上而非整块覆盖，并保留透明窗底部圆角裁切；其他窗口仍走原样直拷。新增 `fill_top_round_rect_blend()`（仅顶部两角圆角一次 alpha 合成）绘制终端黑色半透明标题栏（焦点 `0x0A0E0C/alpha 232`、非焦点 `0x0D1210/alpha 214`），下缘绿色分隔线；终端图标/标题用浅绿，控制按钮改为暗色底 + 浅绿前景（close 悬停仍红底白字），blit 后补绿色圆角描边。`draw_title_button()` 增补前景/悬停底色参数，非终端调用保持旧配色。 |

## 2. 关键行为

- **终端正文**：纯黑底半透明（约 80% 不透明度）叠加在后方内容上，桌面时钟/日期、系统卡/天气卡或下层窗口在终端面板后可见；绿色正文/提示符/光标/页脚在浅色与深色主题下一致；内框为暗绿 1px；输入 `echo hi` 输出绿色 `hi`。
- **终端标题栏**：黑色半透明背景（顶角圆角，底部 1px 绿色分隔线），左侧图标 + `TERMINAL` 标题浅绿，右侧 `X / □ / —` 保持暗色圆形按钮与浅绿字形；焦点/非焦点亮度略有区分。
- **其他窗口/主题**：Files/Tasks/Settings 等仍使用原主题色与标题栏（截图 TILE 中 Files 仍为奶油色），不受终端配色影响。
- **200% 缩放**：逻辑 512×384 下终端 488×258 仍为黑透绿字与黑标题栏，透明后可透出系统卡/天气卡且绿色文字可读。

## 3. 验证

最终 clean 构建与镜像（2026-12-28）：

- `make -C user clean && make -C user -j4`：rc=0，0 error，仅 3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- 内核源码未改（`hepu-kernel64.bin` sha256 `ca4a9cd3...` 与 P2-2 相同）；`make -C kernel/arch/x86_64 -j4` 无重编。
- `bash tools/make_single_img64.sh`：rc=0；`/tmp/hepu64_single.img` sha256 `cedce5ea...`；`udesk64.elf` sha256 `49e44f2c...`，`terminal_gui.elf` sha256 `8520dfad...`（全表见证据 `image-sha256.txt`）。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`。

QEMU 1024×768 SMP2（`-smp 2 -usb -device usb-tablet`，最终 clean 镜像派生夹具：`skip_oobe=1`，200% 夹具另写 `/data/k2_uiscale=200`）：

| 场景 | 观察/日志 | 证据 |
|---|---|---|
| 100% 浮动终端 + `echo hi` | F12 启动终端，点击内容区输入 `echo hi` 输出 `hi`；浮窗黑透绿字，透过终端可见桌面时钟/日期；标题栏黑色、绿色标题与按钮 | `01-terminal-floating-black-transparent-green.png`、`serial-100-echo.txt` |
| 100% TILE Files+Terminal | F11/F12 后 F9 两次进入 TILE（Files 674×630 左、Terminal 338×630 右）；终端右列黑透绿字，可透出系统卡/天气卡，标题栏黑色；Files 保持奶油主题 | `02-terminal-tile-files.png`、`serial-tile.txt` |
| 200% 缩放终端 | 日志 `ui_scale=200% ... logical=512x384`，终端 488×258；黑透绿字与黑色标题栏正常，绿色文字可读 | `03-terminal-scale200.png`、`serial-scale200.txt` |

三份交互串口均 0 `PANIC/EXCEPTION/STACK SMASH`，各有 2 条 P2-2 既有 `[USER64] exec ERROR: Cannot read file`。证据目录：`docs/status/evidence-hpdesk-terminal-dark-2026-12-28/`（3 截图 + 3 串口 + 3 脚本 stdout + 构建/门禁/文档/哈希 + README）。

## 4. 边界

- 终端“透明”是窗口表面整体按固定 alpha（正文 204、标题 232）与当前桌面缓冲做 alpha 混合，**不是**磨砂 backdrop blur；壁纸/下层窗口文字会直接透出（未模糊）。
- 仅终端窗口启用黑色半透明与黑色标题栏；其他应用/主题未改。
- TILE 338px 与高缩放极窄终端底部提示文案越过窗口右缘被截断（既有行为，非本次颜色改动引入；证据 `02-terminal-tile-files.png`），已登记 `OPEN-DESK-TERM-COMPACT-01`（P3），下一步按窗口宽度选用短提示/缩小字号后关闭。
- 本轮交互仅覆盖 100% 浮动/TILE、200% 浮动终端与 `echo hi`，未重跑 P2-2 全量布局/工作区测试。