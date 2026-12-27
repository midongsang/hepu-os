---
title: 证据目录：终端黑色半透明配色与黑色标题栏（2026-12-28）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# 证据：终端黑色半透明配色与黑色标题栏（2026-12-28）

对应状态：[HPDESK_TERMINAL_DARK_SCHEME_2026-12-28.md](../HPDESK_TERMINAL_DARK_SCHEME_2026-12-28.md)。

> 本目录为**最终收敛版**证据（用户复查后要求只有终端内部文字为绿色，标题栏字体/图标不要绿色、去掉窗口绿色描边）：标题栏为黑色半透明 + 中性灰白文字/图标/按钮、中性深灰分隔线；内框中性深灰；窗口外沿无绿色描边；仅终端正文/提示文字与光标为绿色。
测试环境：QEMU 1024×768，SMP2（`-smp 2 -usb -device usb-tablet`），最终 clean 构建镜像 `/tmp/hepu64_single.img`（sha256 `42a27694...`）派生的 `skip_oobe=1` 夹具（200% 夹具额外 `/data/k2_uiscale` 写入 `200`）。

## 截图

| 文件 | 内容 |
|---|---|
| `01-terminal-floating-black-transparent-green.png` | 100% 缩放，Terminal 浮动窗；输入 `echo hi` 输出绿色 `hi`；黑底半透明可透出桌面时钟/日期，黑色标题栏中性灰白图标/标题/按钮，窗口无绿色描边。 |
| `02-terminal-tile-files.png` | 100% 缩放，TILE 布局 Files（674×630，奶油主题不变）+ Terminal（338×630，右列）；终端黑透绿字可透出系统卡/天气卡，黑色标题栏中性灰白、无绿色描边。 |
| `03-terminal-scale200.png` | 200% UI 缩放（逻辑 512×384），Terminal 488×258；黑透底绿字与黑标题栏可读，可透出桌面组件。 |

## 串口与交互日志

| 文件 | 内容 |
|---|---|
| `serial-100-echo.txt` | 100% 浮动终端串口：解锁后 F12 启动终端、`[TERM-GUI] READY pid=104 win=1`、`echo hi` 输出；0 `PANIC/EXCEPTION/STACK SMASH`，2 条既有 `[USER64] exec ERROR: Cannot read file`。 |
| `serial-tile.txt` | 100% TILE Files+Terminal 串口：`layout=TILE win=1 ... 674x630 / win=2 ... 338x630`、`[TERM-GUI] resize 338x630 reflow`；0 异常，2 条既有 exec ERROR。 |
| `serial-scale200.txt` | 200% 终端串口：`ui_scale=200% logical=512x384`、`[TERM-GUI] READY pid=104 win=1`；0 异常，2 条既有 exec ERROR。 |
| `run100.out` | 100% 交互脚本 stdout（QEMU 启动、解锁、F12、输入 `echo hi`、截图断言）。 |
| `tile.out` | TILE 交互脚本 stdout（F11→F12→F9×2、截图）。 |
| `scale200.out` | 200% 交互脚本 stdout（解锁、F12、截图）。 |

## 构建、门禁与哈希

| 文件 | 内容 |
|---|---|
| `image-sha256.txt` | 内核 bin/elf、`/tmp/hepu64_single.img`、`rootfs.ext2` 与 `udesk64/files_gui/terminal_gui/tasks_gui/settings_gui` ELF 的 sha256。 |
| `build-user-clean.log` | `make -C user clean && make -C user -j4` 日志：rc=0、0 error、3 条既有 warning。 |
| `build-kernel-final.log` | `make -C kernel/arch/x86_64 -j4` 日志：未改内核，无重编。 |
| `make-image-final.log` | `bash tools/make_single_img64.sh` 日志：rc=0。 |
| `gate-shell-smp2.log` | `tools/regress/gate64.py --mode shell --smp 2`：PASS。 |
| `gate-desktop-smp2.log` | `tools/regress/gate64.py --mode desktop --smp 2`：PASS。 |
| `gen-syscall-doc-check.log` | `tools/gen_syscall_doc.py --check`：PASS（registered=154 semantic=113 external=39 enotsup=2）。 |
| `check-docs.log` | `python3 tools/check_docs.py`：warns=0 errors=0（本证据目录与状态文档写入后运行）。 |

## 边界说明

- 终端透明为固定 alpha（正文 204、标题 232）表面合成，不是 backdrop blur；透出壁纸/下层窗口/桌面组件。
- 仅 TERMINAL 窗口使用黑透 + 绿色内部字体 + 黑色中性标题栏，标题栏文字/图标/按钮与内框均非绿色、窗口外沿无描边；Files/Tasks/Settings 等其他窗口外观不变。
- `02-terminal-tile-files.png` 中 338px 终端底部提示行右端截断为既有窄宽问题，已登记 `OPEN-DESK-TERM-COMPACT-01`（P3）。