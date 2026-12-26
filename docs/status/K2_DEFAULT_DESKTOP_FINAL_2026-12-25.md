---
title: "K2 默认桌面收口：ring3 desk_shell、文本回退与门禁（2026-12-25）"
status: completed
sys_version: 0.69.1
updated: 2026-12-26
owner: status
---
# K2 默认桌面收口：ring3 desk_shell、文本回退与门禁（2026-12-25）

> **2026-12-26 纠偏**：本文中“`hpdesk` 待源码退役/退役清理”的表述已被撤销。用户确认 `hpdesk` 是正统桌面外观与能力基线；`desk_shell` 仍是 ring3 唯一实现载体，后续按 [桌面外观迁入路线](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 逐项迁入 hpdesk 外观与能力，`hpdesk.c` 保留为基线/参考，不再按待退役处理。外观首版已见 [HPDESK_SKIN_RING3_2026-12-26.md](HPDESK_SKIN_RING3_2026-12-26.md)。
>
> 范围：64 位默认桌面从过渡态 `hpdesk` 切到 ring3 `desk_shell`（`/bin/udesk64.elf`）；`hpdesk` 不再作为默认或故障回退；桌面失败/退出回退 80×25 帧缓冲文本控制台 + 内核 shell。完成 K2.1 后台服务泵/文本回退与 K2.2 Dock 应用、窗口操作对齐。
> 结论口径：默认构建（`DESK_DEFAULT ?= udesk`）的 64 位桌面已是用户态 `desk_shell`；`gate64.py --mode desktop --smp 2` 与 `--mode shell --smp 2` 均 PASS，16 步交互实测全部 PASS。默认 64 位内核 1,016,968 / 1,441,792 B（70.54%，余量 424,824 B）。

## 实现内容

- **默认桌面切换**：`kernel/arch/x86_64/Makefile` 的 `DESK_DEFAULT ?= udesk`；`kernel/shared/desktop/desk_runtime.c` 的 `HEPU_DESK_DEFAULT="udesk"`，x86_64 只注册/选择 udesk，udesk init 失败或退出直接返回失败，不切回 `hpdesk`（32 位保留旧路径）。
- **桌面与文本回退**：`desktop64_run()` 在启动 `desk_shell` 前同步调用 `services_start_boot_late()` 拉起 `residentd`；桌面返回时打印 `[DESKTOP64] userspace desktop ended rc=... -> falling back to text mode`；`desktop64_text_fallback_begin()` 把当前帧缓冲切成 80×25 文本控制台，`kernel_main_64.c` 随后打印 `[INIT] Final desktop ended, falling back to text mode` 并进入文本 shell。
- **K2.1 后台泵与并发**：`sys_sleep` 的 `hlt` 醒来调用 `desktop64_service_poll()`；`sys_waitpid` 非 `WNOHANG` 才打印；`sys_input64_poll()` 开头 `usb64_poll()`；`process64_create_ex(..., no_enqueue)` 用 `g_proc_create_lock` 替代全局 `g_create_no_enqueue`；`svc_resident_start()` 发现旧 residentd 仍存活直接返回 `-5`；容量提升 `MAX_USER_PROCS 16`、`MAX_FD_TABLES 17`、`SECCOMP_SLOTS 17`、`MM_VMA_PROC_SLOTS 16`。
- **K2.2 桌面与应用**：`user/apps/desk_shell/desk_shell.c` Dock 7 项 `TERM/FILES/TASKS/SET/NOTES/CALC/EXIT`（EXIT 3 秒二次确认 `SURE?`）；窗口最多 6，支持标题栏拖拽、最小化、最大化/还原、任务栏 chip 恢复、关闭、主题读取，每 600 tick 请求一次 `logd`。新增 `/bin/terminal_gui.elf`（fork+双 pipe shell，14×86 字符）、`/bin/files_gui.elf`（`SYS_READDIR` 最多 14 项，ROOT/DATA/BIN/REFRESH）、`/bin/tasks_gui.elf`（`SYS_HEPU_PS` 8 项，1 秒刷新）、`/bin/settings_gui.elf`（写 `/data/k2_theme` 1/2/3 主题）、`/bin/notes_gui.elf`（读写 `/data/notes.txt`，SAVE/ESC 保存）；`ui_draw.c` 补 `[`/`]` 字形。
- **串口背压加固**：`serial_putchar()` 与 `smp.c:sb18_serial_putc()` 改有界等待 THRE（200000 次自旋后丢弃本字符），避免 QEMU 串口缓冲背压时持 `print_lock` 关中断无限轮询冻结双核。
- **hepu_exec 私有栈修复（shell 门禁回归根因）**：`uproc_exec_stack` 每层从 16KB 扩到 64KB，仍只把原栈顶 16KB 活动窗口放到副本顶部。`hepu_exec` 返回后内核调用链继续留在该私有副本上；旧 16KB 副本在 `service status gui`（`service_t list[32]` 约 15KB 栈帧）时溢出到相邻 BSS（RSP=0x8DAA28 落在 `history` 数组，返回地址被踩成 0x10B → `PANIC-06 Invalid Opcode`）。修复后 `gate64 --mode shell --smp 2` 完整 PASS。

## 验证结果

| 验证项 | 结果 | 证据 |
|---|---|---|
| 默认构建 64 位内核布局 | `kernel=1016968/1441792 bytes (70.54%), margin=424824` | `evidence-k2-default-desktop-2026-12-25/boot_layout.txt` |
| `gate64.py --mode desktop --smp 2`（默认构建镜像） | `GATE64-DESKTOP smp=2: PASS`，串口 0 PANIC/EXCEPTION/STACK SMASHING | `gate64_desktop_smp2.txt`、`serial_gate64_desktop_smp2.log` |
| `gate64.py --mode shell --smp 2`（默认构建镜像） | `GATE64-SHELL smp=2: PASS`，`service status gui` 正常输出，`[KTEST64] RESULT: PASS ... total=49` | `gate64_shell_smp2.txt`、`serial_gate64_shell_smp2.log` |
| 16 步桌面交互（`/tmp/k2_scenario.py`，后台持续读串口） | 全项 PASS；串口 0 异常关键字 | `summary.txt`、`serial.log`、`01..16-*.png` |
| 镜像/内核 sha256 | kernel `c243fe17a7688ee168c6f7c0278fe01eeb64719043241ae40f0d322c4c3d4bb6`；img `a60680c4ee0b11a84a579a1562771a4589ba7b1cd97f1d45a94772ea28e4de76` | `sha256.txt` |

16 张交互截图（均已逐张核对）：`01_desktop_empty` 空桌面 7 Dock；`02_terminal` 终端横幅/USH 提示符；`03_terminal_help` `help` 完整命令列表；`04_files` 16 项目录；`05_tasks` 进程表快照；`06_settings` 三主题按钮；`07_notes_typed` 5 窗口与 `HELLO K2`；`08_notes_maximized` Notes 最大化；`09_notes_restored` 还原；`10_notes_minimized` 最小化与任务栏 NOTES chip；`11_notes_restored_bar` 任务栏恢复置顶；`12_notes_closed` 关闭后 remaining=4；`13_settings_dragged` Settings 拖到 (212,136)；`14_settings_theme3` WARM AMBER 主题生效；`15_exit_armed` EXIT 显示 `SURE?`；`16_text_fallback` 二次确认后帧缓冲文本控制台（`[DESKTOP64] text-mode console active on framebuffer`、`[INIT] Falling back to text shell`、语言选择文本可见）。

## 关闭与保留边界

- 关闭 `OPEN-DESK-K2-01`（默认桌面已切到 ring3 `desk_shell`；K2.1/K2.2 本轮范围完成，desktop/shell SMP2 与 16 步交互 PASS）。
- 关闭 `OPEN-BOOT-MARGIN-01`：默认 64 位内核 1,016,968 B（70.54%，余量 424,824 B），不再处于 <1% 的危险区；打包脚本的布局硬拒绝规则不变。
- 关闭 `OPEN-EXEC-STACK-01`（本轮新登记并修复）：`hepu_exec` 私有内核栈副本过小导致内核 shell 大栈帧命令 PANIC-06。
- 保留边界（不写成已完成）：① `hpdesk.c` 仍在源码树并参与链接，但 x86_64 默认/回退均不选用，链接器 `--gc-sections` 可回收；32 位内核保留旧桌面/旧回退逻辑。② 文本回退控制台仅覆盖 ASCII 32..126，中文字符无字形显示为空白，首行顶部略有裁剪；文本回退后无图形桌面合成器。③ `hs_oobe` 图形首启向导尚未接入 `desk_shell`（默认镜像 `skip_oobe=1`，`skip_oobe=0` 路径未验证）。④ 默认桌面无锁屏/登录/控制中心/侧栏，这些旧 `hpdesk` 能力不沿用；后续按实际需求另立条目。⑤ K2 回归未重跑完整 `tools/gate.sh`（32 位与全盘门禁），本轮证据为默认构建 64 位 desktop/shell SMP2 与 16 步交互。
- 双轨退出（~~2026-12-25 原记录已被 2026-12-26 纠偏取代~~）：`desk_shell` 已是唯一默认桌面与 ring3 唯一实现载体；不再按“从源码树退役 hpdesk”处理，`hpdesk` 保留为正统外观/能力基线，待 S4 功能对齐并确认后再决定旧源码处置。

## 证据与复现

- 证据目录：`docs/status/evidence-k2-default-desktop-2026-12-25/`（16 张 PNG、`summary.txt`、`serial.log`、desktop/shell 门禁输出与串口、`boot_layout.txt`、`sha256.txt`）。
- 构建：`make -C user -j4`；`touch kernel/shared/desktop/desk_runtime.c && make -C kernel/arch/x86_64 -j4`；`HEPU_IMG=/tmp/k2_final.img bash tools/make_single_img64.sh`；`python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin`。
- 交互复现：`python3 /tmp/k2_scenario.py /tmp/k2_final.img /tmp/k2shots_final`（脚本带后台串口 reader 线程，必须保留，否则长 sleep 会因 QEMU 串口背压假死；已把 help/notes 等待改为 1.2s）。
- 门禁：`python3 tools/regress/gate64.py --mode desktop --smp 2 --img /tmp/k2_final.img --workdir /tmp/k2gate_final2`；`--mode shell --smp 2 --img /tmp/k2_final.img --workdir /tmp/k2gate_shell3`（需导出 QEMU 工具链 PATH/LD_LIBRARY_PATH/QEMU_DATADIR/QEMU_MODULE_DIR）。
- 前置状态：`docs/status/K2_USERSPACE_DESKTOP_2026-12-25.md`、证据 `docs/status/evidence-k2-userspace-desktop-2026-12-25/`。

## 后续优先级

1. 回主路线：`OPEN-UP-UTHREAD-01`（UP `m1_smp_spin_multi` 偶发 `#PF`，P1）→ `OPEN-DIST-01`（G0b 独立桌面/游戏镜像）→ P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）→ P1 正确性尾项。
2. 桌面后续：按 [桌面外观迁入路线](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 推进 S2 外观收口（统一标题栏/主题同步/图标资源）与 S3 能力迁入（OOBE/锁屏/登录/控制中心/天气等），文本回退中文点阵字形单列；旧 `hpdesk` 源码退役清理已撤销。