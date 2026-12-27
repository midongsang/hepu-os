# P2-2 后续修复证据（2026-12-28）

对应状态文档：[HPDESK_TASKBAR_DOCK_FOOTER_FIX_2026-12-28.md](../HPDESK_TASKBAR_DOCK_FOOTER_FIX_2026-12-28.md)

基线镜像：`make -C user clean && make -C user -j4`（rc=0，0 error、3 条既有 warning）后由 `tools/make_single_img64.sh` 重建的 `/tmp/hepu64_single.img`（sha256 `cbd4f731...`，见 `image-sha256.txt`）。内核源码未改，内核 bin/elf 哈希与 P2-2 相同；`make -C kernel/arch/x86_64 -j4` 输出 Nothing to be done。交互夹具 `/tmp/p2_2/test.img`（100% 默认）与 `scale.img`（200% + 16 外部 Demo App）由最终 rootfs 经 `prep2.sh` 重新派生，QEMU 1024×768 SMP2，`-usb -device usb-tablet`。

## 截图

- `01-floating-bottom-taskbar.png`：100% 三浮窗（Files/Terminal/Tasks）收起态；任务栏贴底 y=712..744，窗口底边到 706，底部为隐藏 Dock 把手（748..754）与 9 枚工作区点（757..763），两者留 3px 间隙。
- `02-dock-open-taskbar-lifted.png`：鼠标进入底部悬停带（800,760）后 Dock 展开，任务栏临时上移到 y=630..662，与展开 Dock（670..756）不重叠。
- `03-dock-stays-open-icon-hover.png`：光标移入 Dock 图标区（512,720，与收起态任务栏矩形重叠）后 Dock 锁存保持展开，第 5 个图标放大可见。
- `03b-lifted-taskbar-hold.png`：光标从 Dock 移到抬起的任务栏上（512,646）：Dock 收起，任务栏保持上移原位可点（不跳回底部）。
- `04-dock-closed-taskbar-bottom.png`：光标移回桌面后 Dock 收起，任务栏回到底部 y=712..744。
- `05-tile-footer-full.png`：F9 两次进入 TILE（Files 674×630，Terminal/Tasks 338×299）；Tasks compact 页脚 `TASKS 7` 完整显示，`END PID / REFRESH / END TASK` 三按钮按文字宽度右对齐收窄。
- `06-tile-pid-input.png`：点击 Tasks 新 `END PID` 按钮（850,692）后进入 PID 输入态，串口 `[TASKS-GUI] pid-input start`，页脚 `PID _ ENTER=END ESC` 可见。
- `07-tile-row-selected.png`：TILE 窄窗点选首行 `udesk64`。
- `08-tile-protected-status.png`：点 `END TASK`（980,692）命中受保护进程，页脚显示红色 `PROTECTED TASK`。
- `09-tile-confirm-dialog.png`：另一次运行选 `files_gui` 后点 `END TASK`，在 338 宽 Tasks 窄窗内弹出完整 `END TASK?` 确认框（PID 104 / files_gui / CANCEL / END TASK）。
- `10-scale200-dock-open.png`：200% UI 缩放（逻辑 512×384）三窗下悬停底部，任务栏上移，Dock 展开。
- `11-scale200-dock-stays-open.png`：200% 下光标移入 Dock 图标区保持展开。
- `12-scale200-tile-tiny-buttons.png`：200% TILE 三窗 Tasks 为 167×111 逻辑 px；`tasks_narrow_tiny()`（7px 字/6px 内边距）使 `END PID / REFRESH / END TASK` 三按钮全部落在窗口内，无文字空间时隐藏页脚文本。内容区 5 列过窄问题登记 `OPEN-DESK-TASKS-TINY-01`（P3）。

## 串口

- `serial-fix-final.txt`：100% 三浮窗底栏/Dock 展开保持/收起、F9 COLUMNS→TILE（`layout=TILE win=1 674x630 / win=2 338x299 / win=3 338x299`、`[TASKS-GUI] resize 338x299 reflow`）、点 `END PID` → `[TASKS-GUI] pid-input start`；0 `PANIC/EXCEPTION/STACK SMASH`（含 2 条 P2-2 既有 `[USER64] exec ERROR: Cannot read file`）。
- `serial-fix-confirm.txt`：100% TILE 下选行并点 `END TASK`（确认框截图）；0 `PANIC/EXCEPTION/STACK SMASH`（2 条既有 exec ERROR）。
- `serial-fix-scale200.txt`：200% Dock 悬停/移入保持、F9 两次 TILE（`[TASKS-GUI] resize 167x111 reflow`）；0 `PANIC/EXCEPTION/STACK SMASH`（2 条既有 exec ERROR）。

## 构建 / 门禁 / 文档

- `build-user-clean.log`：`make -C user clean && make -C user -j4` rc=0，0 error，3 条既有 warning。
- `build-kernel-final.log`：`make -C kernel/arch/x86_64 -j4` → Nothing to be done（内核源码未改）。
- `make-image-final.log`：`bash tools/make_single_img64.sh` rc=0。
- `gate-shell-smp2.log`：`GATE64-SHELL smp=2: PASS`。
- `gate-desktop-smp2.log`：`GATE64-DESKTOP smp=2: PASS`。
- `gen-syscall-doc-check.log`：`SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `check-docs.log`：`warns=0 errors=0`。
- `fix_final.out` / `fix_confirm.out` / `fix_scale.out`：三次 QEMU 交互脚本 stdout。
- `image-sha256.txt`：内核 bin/elf、最终镜像、rootfs、关键用户 ELF sha256（`udesk64.elf` 与 `tasks_gui.elf` 相对 P2-2 更新）。

## 脚本（/tmp/p2_2，未入库）

- `fix_final.py`：100% 三浮窗底部栏、Dock 展开/保持/收起、F9→TILE、Tasks 窄宽页脚与 END PID/END TASK 命中。
- `fix_confirm.py`：100% TILE 窄窗 `END TASK?` 确认框截图。
- `fix_scale.py`：200% Dock 展开/保持与 TILE 167×111 Tasks tiny 按钮。
- 复用 `/tmp/p2_2/driver.py`、`gui.py`、`prep2.sh`。