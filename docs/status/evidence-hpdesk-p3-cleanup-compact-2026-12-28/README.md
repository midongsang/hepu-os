# P3 Settings 占位文案清理、Battery 固定电源计划行与窄窗页脚证据（2026-12-28）

对应状态文档：[HPDESK_P3_CLEANUP_COMPACT_2026-12-28.md](../HPDESK_P3_CLEANUP_COMPACT_2026-12-28.md)

镜像：`/tmp/hepu64_single.img` sha256 `3be3ff66f3708b6fade3e6c270a9d81654cd4826f4fa3f7018db359f4a5b66fa`（最终 clean 构建，见 `image-sha256.txt`）。
测试夹具：由该镜像注入 `skip_oobe: 1`；200% 夹具另写 `/data/k2_uiscale=200` 与 `/data/k2_uiscale_auto=0`。QEMU 1024×768 SMP2，`-usb -device usb-tablet`。五份串口 `PANIC/EXCEPTION/STACK SMASH` 计数均为 0。

## 截图

| 文件 | 场景 |
|---|---|
| `01-settings-system.png` | Settings System 页（100% 最大化）：7 行真实项，已无 `SERVICES & STARTUP / PENDING BACKEND`，副标题 `LANGUAGE, STORAGE, TOOLS AND CLOCK` |
| `02-settings-battery.png` | Settings Battery 页：7 行含 `POWER PLAN  BALANCED (FIXED)`，副标题 `BATTERY AND ACPI POWER DATA`，无自造无后端页脚 |
| `03-settings-input.png` | Settings Input 页：IME 三行真实控件，副标题 `INPUT METHOD (IME) SETTINGS`，无 `OTHER INPUT ITEMS...` |
| `04-tile-100-files-terminal.png` | 100% TILE Files 674×630 + Terminal 338×630：Files 单行状态+提示完整；终端窄列页脚 `TAB COMPL  PGUP/PGDN  ESC NO EXIT` 完整 |
| `05-tile-200-files-terminal.png` | 200% TILE Files 333×254 + Terminal 167×254：Files 两行完整（`ENTRIES 18  TABS 1/4  ITEMS 1-3/18` + `T NEW X CLOSE /SEARCH ESC EXIT`）；终端 `TAB  PGUP/PGDN  ESC` 完整 |
| `06-tile-200-terminal-exited.png` | 200% TILE 终端执行 `exit` 后：`SHELL EXITED` 红色完整在 167 逻辑宽窗内 |
| `07-tile-200-scrollback.png` | 200% TILE 终端执行 `help` 后 PgUp：`SCROLLBACK  PGDN` 完整在窗内 |

## 日志/脚本

- `serial-settings.txt`、`stdout-settings.out`：`run_settings.py`，打开 Settings 最大化并切 System/Battery/Input 三页；串口有 `page=2 name=SYSTEM`、`page=6 name=BATTERY`、`page=7 name=INPUT`。
- `serial-tile-100.txt`、`stdout-tile-100.out`：`run_tile.py`（100%），F11/F12 后点终端聚焦，F9 两次切到 TILE；串口 `layout=TILE win=1 ... w=674 h=630`、`win=2 ... w=338 h=630`。
- `serial-tile-200.txt`、`stdout-tile-200.out`：`run_tile.py`（200%），同路径；串口 `layout=TILE win=1 ... w=333 h=254`、`win=2 ... w=167 h=254`。
- `serial-tile-200-exit.txt`、`stdout-tile-200-exit.out`：`run_tile_200_exit.py`，200% TILE 终端输入 `exit` 后截 `SHELL EXITED` 页脚。
- `serial-tile-200-scroll.txt`、`stdout-tile-200-scroll.out`：`run_tile_200_scroll.py`，200% TILE 终端执行 `help` 后 PgUp 截回滚态页脚。
- `run_settings.py`、`run_tile.py`、`run_tile_200_exit.py`、`run_tile_200_scroll.py`：本轮 QEMU 交互脚本（`gui_test.py` + `-smp 2` 包装）。
- `build-user-clean.log`：最终 clean 构建（0 error，3 条既有 warning）；`build-kernel.log`：内核 `Nothing to be done for 'all'`（未改）；`make-image.log`：镜像构建 rc=0。
- `gate-shell-smp2.log`、`gate-desktop-smp2.log`：双门禁 PASS。
- `gen-syscall-doc-check.log`：`SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `check-docs.log`：文档门禁输出（最终 `warns=0 errors=0`）。
- `image-sha256.txt`：镜像 / rootfs / 四个修改源码 / 内核 bin 哈希。
