---
title: P2-2 后续修复：任务栏贴底/Dock 让位、Tasks 窄宽页脚与 200% 三窗按钮
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P2-2 后续修复：任务栏/Dock/底部指示与 Tasks 窄宽页脚（2026-12-28）

> 起因：用户回到 P2-2 TILE 三窗截图 [`desktop-p2-2-tile-layout-2026-12-27.png`](../assets/desktop-p2-2-tile-layout-2026-12-27.png) 圈出底部区域问“这是什么问题？”，确认后要求修复：① 100% 缩放（1024×768）任务栏被 `dock_taskbar_lifted()` 常驻抬高、下方留下约 106px 空带且 TILE 工作区下界上移；② TILE 右列 338px 时 Tasks 页脚 `TASKS 7` 被压缩裁剪成 `TASK`；③ 屏幕最底部隐藏 Dock 白色把手与 9 枚工作区点紧贴。
> 结论：**三项已修复，并顺手修复 200% 缩放 TILE 三窗（Tasks 167×111 逻辑 px）页脚三按钮挤出左边界**；最终 clean 构建、QEMU SMP2 交互截图与 `gate64 shell/desktop --smp 2` 双 PASS。200% 极窄 Tasks 内容区列宽拥挤未在本轮改，登记 `OPEN-DESK-TASKS-TINY-01`（P3）。下一执行起点仍为 **P2-3 `OPEN-DESK-SHELL-02`**。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | 新增 `taskbar_base_metrics()`：收起态任务栏 100%（`fh>=700`）`sy=fh-56`（768 下 y=712..744），紧凑（`fh<700`）保持 `sy=fh-48`；`work_bottom()` 改按收起态任务栏 `sy-6` 计算（768 下 706，原 624；紧凑保持 330）。删除常驻 `dock_taskbar_lifted()`；`taskbar_metrics()` 在 `dock_visible_now()` 为真或光标落在抬起任务栏矩形内（Dock 刚从展开收起，chip 仍可点、不在光标下跳走）时把任务栏临时上移到 Dock 之上（默认 `fh-12-64-22-40=630..662`）；离开后回落贴底。`dock_visible_now()` 增加 `g_dock_open_state` 锁存：收起态排除底部任务栏矩形；底部 60px 悬停带（排除工作区点/天气卡/侧栏）展开后，光标移入 Dock 图标区（与原收起任务栏矩形重叠）不闪退；离开悬停带/移到工作区点或天气卡/开侧栏即收起、任务栏回到底部。隐藏 Dock 把手 `handle_y` 由 `fh-18` 上移到 `fh-20`（y=748..754），与 `fh-11` 起的工作区点留 3px 间隙；紧凑（`fh<700`）有窗口时仍抑制把手避免与任务条重叠。 |
| `user/apps/k2apps/tasks_gui.c` | 新增 `tasks_narrow()`（compact 且 `w<420`）：按 `hui_text_width_raw()` 实测按钮文字宽度重算三按钮几何（9px 字/内边距 16/间距 4/右边距 6）；338px 宽时页脚可用约 130px，`TASKS 7` 完整显示，按钮右对齐且命中区同步。新增 `tasks_narrow_tiny()`（`w<200`）：7px 字/内边距 6/间距 2/右边距 4，200% TILE 三窗 167px 宽时三按钮全显。页脚文案按实际宽度守卫：非 compact 放不下时省略 `CPU DESC P=END PID` 后缀；Devices 放不下时省略 `UP/DOWN SCROLL`/`UP/DOWN`；文字区不足时跳过页脚文本，不再中途截断或与按钮重叠。 |

## 2. 关键行为

- **100% 收起态**：任务栏贴底 y=712..744，窗口/TILE 工作区下界 706（6px 间隙）；下方 24px（744..768）容纳隐藏 Dock 把手（748..754）与 9 枚工作区点（757..763），无空带、无叠压。
- **100% Dock 悬停态**：鼠标进入底部悬停带且不在收起任务栏/工作区点/天气卡上时 Dock 展开；任务栏临时上移到 630..662 让位，Dock 绘制在 670..756；光标移入图标区后锁存保持展开，可点击图标；离开底部带后 Dock 收起、任务栏回到底部 712..744。
- **Tasks 338×299 compact（100% TILE 右列）**：三按钮按文字宽度右对齐收窄，页脚 `TASKS 7` 完整；`END PID` 点击进入 `pid-input start`；`END TASK` 对受保护进程显示 `PROTECTED TASK`，对普通进程弹出 `END TASK?` 确认框且完整落在 338 宽窗口内。
- **Tasks 167×111 tiny（200% TILE 右列）**：三按钮 `END PID / REFRESH / END TASK` 全部落在窗口内（7px 逻辑字，200% 下 14px 物理字），无文字空间时隐藏页脚文本；串口 0 异常。内容区列宽拥挤登记 `OPEN-DESK-TASKS-TINY-01`。

## 3. 验证

最终 clean 构建与镜像（2026-12-28）：

- `make -C user clean && make -C user -j4`：rc=0，0 error，仅 3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- 内核源码未改，沿用 P2-2 内核二进制（`hepu-kernel64.bin` sha256 `ca4a9cd3...` 与 P2-2 相同）；`make -C kernel/arch/x86_64 -j4` Nothing to be done。
- `bash tools/make_single_img64.sh`：rc=0；最终 `/tmp/hepu64_single.img` sha256 `cbd4f731e2cbbc0e2bdeb9f574cdf31f95cf79bc9ccc74c9678df74ffca80389`；`tasks_gui.elf` sha256 `e031ef5c...`，`udesk64.elf` sha256 `7245432b...`（哈希全表见 `evidence-hpdesk-p2-2-fix-2026-12-28/image-sha256.txt`）。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS。
- `gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`。

QEMU 1024×768 SMP2（`-usb -device usb-tablet`，最终 clean 镜像派生夹具）：

- `serial-fix-final.txt` + 截图 01–08：100% 三浮窗底部任务栏贴底；悬停底部 Dock 展开、任务栏上移；移入图标区 Dock 保持展开；移回桌面 Dock 收起任务栏回落；F9 两次进入 TILE（`layout=TILE win=1 674x630 / win=2 338x299 / win=3 338x299`）；Tasks 页脚 `TASKS 7` 完整、三按钮可见；点 `END PID` 日志 `[TASKS-GUI] pid-input start` 并截图；点受保护进程 `END TASK` 显示 `PROTECTED TASK`；串口 0 `PANIC/EXCEPTION/STACK SMASH`（仅 P2-2 既有的 2 条 `[USER64] exec ERROR: Cannot read file`）。
- `serial-fix-confirm.txt` + 截图 09：TILE 窄窗选 `files_gui` 点 `END TASK` 弹出完整 `END TASK?` 确认框（`PID 104 / files_gui`，CANCEL/END TASK 均在 338 宽内）；串口 0 异常。
- `serial-fix-scale200.txt` + 截图 10–12：200% 逻辑 512×384 下 Dock 悬停展开/移入图标区保持；TILE 三窗 Tasks 167×111 逻辑 px，三按钮全部可见且无溢出；串口 0 异常（2 条既有 exec ERROR）。

证据目录：[`evidence-hpdesk-p2-2-fix-2026-12-28/`](evidence-hpdesk-p2-2-fix-2026-12-28/README.md)。

## 4. 边界与开放项

- **`OPEN-DESK-TASKS-TINY-01`（P3，本轮登记）**：200% + TILE 三窗时 Tasks 内容区仅 167×111 逻辑 px，compact 5 列表（`PID/NAME/CPU/MEM/STATE`）列宽不足，文本/表头互相挤压；页脚按钮已修复可点，但列表需要按宽度降级列/压缩行高，本轮未改。
- **`OPEN-DESK-FILES-COMPACT-01`（P3）** 保持开放，与本次无关。
- Dock 悬停触发区仍为底部 60 逻辑 px（排除工作区点/天气卡/收起任务栏）；紧凑态（`<700`）有窗口时隐藏把手保持旧行为，底部区域通过角落/空白处悬停展开。
- 本轮只改用户态 `desk_shell` 与 `tasks_gui`，未改内核 ABI；未重新跑 P2-2 全量 10 组交互，只回归本次相关交互与双门禁。