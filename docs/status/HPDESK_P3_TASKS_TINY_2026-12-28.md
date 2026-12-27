---
title: P3 Tasks 200% TILE 极小窗布局与 Devices/PID 可用性
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/k2apps/tasks_gui.c
---

# P3 Tasks 极小窗（167×111）布局与可用性收口（2026-12-28）

> 起因：用户要求继续推进；`OPEN-DESK-TASKS-TINY-01`（P3）登记在 200% UI 缩放 + TILE 三窗时 Tasks 逻辑窗仅 167×111，Processes 5 列挤压叠字。复测又发现同窗 Devices 硬编码列跑出窗外、确认框最小 240×150 溢出、tiny 下 PID 输入态无可视反馈、状态提示被挤成 `END CANCEL`。
> 结论：**`OPEN-DESK-TASKS-TINY-01` 已完成并关闭**：200% 三窗 TILE 的 Processes/Devices/行确认/PID 输入确认/取消状态均可用可读；200% 两窗 tall（167×254）同样验证；100% TILE 338×299 五列与确认框回归通过。未改内核/ABI。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/k2apps/tasks_gui.c` | 新增 `tasks_tiny_cols()`（compact 且 `g_win_w<300`）与 `tasks_short_tiny()`（tiny 且 `g_win_h<150`）。Processes 短 tiny 几何 `hdr_y=26,hdr_h=18,rows_y=44,row_h=15`（2 行），tiny 用 8px 字、三列 `PID/NAME/STATE`（隐藏 CPU/MEM 及其余列），`x_pid=8,x_name=30,x_state=g_win_w-36,x_name_end=x_state-6`；行绘制仅在非 tiny 写 CPU/MEM/PPID/PAGES/CORE。Devices 短 tiny 几何 `sum_y=26,hdr_y=37,rows_y=55,row_h=14`（2 行），tiny 表头/行 7px、汇总 8px，汇总缩写 `DRV a/b  PCI x  USB y  PROC n`（PROC 仅宽度够时追加）；列几何 `state_x=g_win_w-40; colgap=tiny?2:6; cat_x=state_x-49-2`（167 下 DRIVER 66 / CATEGORY 49 / STATE 32 逻辑宽），非 tiny compact 用 `state_x=g_win_w-47; cat_x=state_x-154`，宽窗保持原 `cat_x=220,state_x=420`。确认框新增 `confirm_tiny()`（`w<240||h<150`）与共享绘制/点击命中的 `confirm_geom()`/`confirm_btn_geom()`；tiny 框 `w=w-8,h=h-8`、标题 11px、PID 行 8px、进程名 9px、警示 7px、按钮 8px 等宽高 20；非 tiny 保持 420×176（最小 240×150），长警示放不下时降级为 `Process stops. Unsaved data may be lost.`，修复 100% TILE 338 宽警示被截断。页脚在 `tiny && g_pid_mode` 整行显示 `PID <digits>_  ENTER=END  ESC`（8px，按宽度降级 tail），tiny 状态消息改画在表格与按钮之间空带 `sy=footer_y()-15,h=14` 全宽 8px；tiny PID 态跳过隐藏按钮的鼠标命中区，Tab 仍生效。 |

## 2. 关键行为与口径

### 2.1 Processes（200% 三窗 167×111）
- 隐藏 CPU/MEM 等超宽列，保留 `PID / NAME / STATE` 三列；表头、行、选中高亮均在窗内，不再出现 `PIDMEMAME` 叠字。
- 短窗显示 2 行，键盘 `s` 选行、`k` 触发结束确认、`p` 进入 PID 输入均实测可达。

### 2.2 Devices（200% 三窗 167×111 与两窗 167×254）
- 表头 `DRIVER / CATEGORY / STATE`、行 `PS/2 Keyboard`、`PS/2 Mouse`、`IDE/storage`、`RTC/rtc`、`ACTIVE` 均完整；汇总行 `DRV 8/8 PCI 6 USB 1 PROC 7` 在 167 宽内完整（8px 仅放不下 PROC 时省略）。
- 短窗 2 行、tall 窗 8 行可见/滚动；列宽最终为 `state_x=w-40`、`cat_x=state_x-49-2`、`colgap=2`（DRIVER 66 / CATEGORY 49 / STATE 32），实测 `CATEGORY` 末字不再裁剪且 `PS/2 Keyboard` 完整。

### 2.3 确认框与 PID 输入（tiny 与 100% 窄窗）
- tiny 确认框贴合窗内（`w-8 × h-8`）：`END TASK?`/`END PID?`、PID、进程名、`UNSAVED DATA MAY BE LOST`、`CANCEL`/`END TASK` 全部可见；按钮绘制与点击命中用同一几何。
- tiny PID 输入态页脚整行显示 `PID _  ENTER=END  ESC`；输入 `105` 后显示 `PID 105_  ENTER=END  ESC` 并弹出 `END PID?`；取消后状态横幅全宽显示 `END CANCELLED`。
- 100% TILE 338×299：5 列 `PID NAME CPU MEM STATE`、Devices 8 行、`END PID` 点击进入输入、确认框短警示完整显示。

## 3. 验证（最终 clean 构建与镜像，2026-12-28）

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c`、`legacy/libtest.c`）；`make -C kernel/arch/x86_64 -j4` rc=0（内核源码未改）。
- 最终镜像：`/tmp/hepu64_single.img` sha256 `0dbccef58b79de5cc3a4e4259504e204d5f09b39020475d4b4ade6caea407ee7`；`/tmp/hepu64_build/rootfs.ext2` sha256 `f8cc9edcf54046e614fd7d423021fcd26701eb174d2828bd1bda8c896e26806d`；内核 `build_x86_64/hepu-kernel64.bin` sha256 `ca4a9cd35a63c72486060e130cfd3373773ec26c49f14679b0261d16c5f5c8fa`（未改）；`tasks_gui.elf` sha256 `d686e1ff3f9db13599e00fc5ce6cf7e640865f1217a207622c435572f8469cd5`（全表见证据 `image-sha256.txt`）。
- QEMU 1024×768 SMP2 最终夹具 17 图 + 3 串口（`serial-200-tile3.txt`、`serial-100-tile3.txt`、`serial-200-tall.txt`），`PANIC/EXCEPTION/STACK SMASH` 计数均为 0：
  - 200% 三窗 TILE：串口 `layout=TILE win=1 333x254, win=2 167x111, win=3 167x111`、`[TASKS-GUI] resize 167x111 reflow`（3 窗）、`confirm end pid=104 name=files_gui mode=row`、`pid-input start`、`confirm end pid=105 name=terminal_gui mode=pid`；10 张截图覆盖 Processes、Devices 顶/滚动、选行、行确认、取消状态、PID 输入/已输入确认/取消状态。
  - 100% 三窗 TILE：串口 `win=2 338x299`、`win=3 338x299`、`pid-input start`、`confirm end pid=105 name=terminal_gui mode=pid`；5 张截图覆盖 5 列、Devices 顶/滚动、确认框。
  - 200% 两窗 tall（167×254）：串口 `layout=TILE` 对应槽位；2 张截图覆盖 Processes 多行与 Devices 表头/行完整。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`。
- 证据：`docs/status/evidence-hpdesk-p3-tasks-tiny-2026-12-28/`（17 截图 + 3 串口 + 3 stdout + 构建/镜像/门禁/文档/系统调用日志 + 哈希 + README）。

## 4. 边界与后续

- 125%/150% 缩放与高度介于 111–150 的 tiny 高度档未单独重拍；宽度 <167 逻辑 px 的极端槽位未逐一验证。
- 100% 非 tiny 窄宽（240–338）确认框长警示已做宽度降级逻辑，但未全宽度枚举回归。
- 内核未改，无新增 syscall/ABI；既有开放项（`OPEN-DESK-SHELL-02` P3 余项、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-SKIN-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-I18N-01`、`OPEN-FS-INODE-ATTR-01`、`OPEN-EXEC-RC-01` 等）保持开放。
