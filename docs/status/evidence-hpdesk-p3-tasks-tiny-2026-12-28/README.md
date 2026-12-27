# P3 Tasks 200% TILE 极小窗证据（2026-12-28）

对应状态文档：[HPDESK_P3_TASKS_TINY_2026-12-28.md](../HPDESK_P3_TASKS_TINY_2026-12-28.md)

镜像：`/tmp/hepu64_single.img` sha256 `0dbccef58b79de5cc3a4e4259504e204d5f09b39020475d4b4ade6caea407ee7`（最终 clean 构建，见 `image-sha256.txt`）。
测试夹具：`/tmp/p23/mkfix.sh` 由该镜像生成，注入 `skip_oobe: 1`；200% 夹具写 `/data/k2_uiscale=200` 与 `/data/k2_uiscale_auto=0`。QEMU 1024×768 SMP2。三份串口 `PANIC/EXCEPTION/STACK SMASH` 计数均为 0。

## 截图

| 文件 | 场景 |
|---|---|
| `01-200-tile3-processes.png` | 200% 三窗 TILE Tasks 167×111：三列 `PID NAME STATE`、2 行、无叠字 |
| `02-200-tile3-devices-top.png` | 200% 三窗 TILE Devices：汇总 `DRV 8/8 PCI 6 USB 1 PROC 7`、表头 `DRIVER CATEGORY STATE`、`IDE storage ACTIVE`/`RTC rtc ACTIVE` 完整 |
| `03-200-tile3-devices-scroll.png` | Devices 下滚：后续驱动行可读 |
| `04-200-tile3-row-selected.png` | 键盘选行高亮 |
| `05-200-tile3-confirm-row.png` | 行结束确认框贴合 167×111：`END TASK? PID 104 files_gui`、`UNSAVED DATA MAY BE LOST`、两按钮完整 |
| `06-200-tile3-cancelled-status.png` | 取消后全宽状态横幅 `END CANCELLED` |
| `07-200-tile3-pid-input.png` | PID 输入态整行 `PID _  ENTER=END  ESC` |
| `08-200-tile3-pid-typed.png` | 输入 `105` 后 `PID 105_  ENTER=END  ESC` |
| `09-200-tile3-confirm-pid.png` | PID 确认框 `END PID? PID 105 terminal_gui` |
| `10-200-tile3-pid-cancelled-status.png` | PID 取消后状态横幅 |
| `00-100-float.png` | 100% 测试夹具双浮窗（Files+Terminal） |
| `01-100-tile3-processes.png` | 100% 三窗 TILE Tasks 338×299：5 列 `PID NAME CPU MEM STATE` 正常 |
| `02-100-devices-top.png` | 100% TILE Devices：8 行完整 |
| `03-100-devices-scroll.png` | 100% TILE Devices 滚动 |
| `04-100-confirm-pid.png` | 100% TILE 确认框：短警示 `Process stops. Unsaved data may be lost.` 完整 |
| `01-200-2w-tasks-tall.png` | 200% 两窗 TILE Tasks 167×254：Processes 多行三列 |
| `02-200-2w-tasks-devices.png` | 200% 两窗 TILE Devices：表头/行完整，`PS/2 Keyboard`、`PS/2 Mouse`、`ACTIVE` 无截断 |

## 日志/脚本

- `serial-200-tile3.txt`、`stdout-200-tile3.out`：`run_tasks_200.py`（200% 三窗，200% 夹具）：F11 Files、F12 Terminal、APPS 开 Tasks、Tasks tile、F9×2 进 TILE；依次截 Processes、Devices 顶/滚动、选行、行确认、取消、PID 输入/输入确认/取消。串口含 `layout=TILE win=2 167x111`、`win=3 167x111`、`[TASKS-GUI] resize 167x111 reflow`、`confirm end pid=104 name=files_gui mode=row`、`pid-input start`、`confirm end pid=105 name=terminal_gui mode=pid`。
- `serial-100-tile3.txt`、`stdout-100-tile3.out`：`run_tasks_100.py`（100% 三窗）：F11/F12、Tasks、F9×2；截 Processes、Devices 顶/滚动、PID 输入确认。串口含 `layout=TILE win=2 338x299`、`pid-input start`、`confirm end pid=105 name=terminal_gui mode=pid`。
- `serial-200-tall.txt`、`stdout-200-tall.out`：`run_tasks_200_tall.py`（200% 两窗 TILE，Tasks 槽 2 167×254）：Processes/Devices 各一图。
- `run_tasks_200.py`、`run_tasks_100.py`、`run_tasks_200_tall.py`：本轮 QEMU 交互脚本（`gui_test.py` + `-smp 2` 包装）。
- `build-user-clean.log`：最终 clean 构建（0 error，3 条既有 warning）；`build-kernel.log`：内核 rc=0（未改）；`make-image.log`：镜像构建 rc=0。
- `gate-shell-smp2.log`、`gate-desktop-smp2.log`：双门禁 PASS。
- `gen-syscall-doc-check.log`：`SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `check-docs.log`：`warns=0 errors=0`。
- `image-sha256.txt`：镜像/rootfs/内核/tasks_gui.c/tasks_gui.elf 哈希。
