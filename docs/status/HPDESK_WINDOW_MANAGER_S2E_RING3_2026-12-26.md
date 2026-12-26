---
title: "hpdesk 窗口管理与工作区 S2e：ring3 桌面 16 窗口/贴靠平铺/切换器/全屏/4 工作区/右键菜单（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 窗口管理与工作区 S2e（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell/desk_shell.c`）+ 为支撑 16 窗口/右键输入所需的内核容量与 HID 修复；不涉及 32 位桌面，不合并 32/64 内核，不改变 hpdesk 正统外观基线。

## 1. 完成内容

- **窗口表 6→16**：`MAX_WINS 16`；当前工作区 16 窗口任务条自动压缩 chip 宽度并单行排列（`27-windows-16-full.png`）；第 17 个窗口被桌面拒绝并记录 `reject CONNECT pid=... (window table full)`，应用进程不再悬挂。
- **边缘缩放**：窗口左右/下/角 6px 内侧 + 3px 外侧热区，`resize start/end` 日志；仅命中最上层窗口，底层窗口不再隔空缩放；缩放限制在最小尺寸与工作区内。
- **拖拽贴靠 / 最大化 / 还原**：标题栏拖动出现左半屏 `LEFT`、右半屏 `RIGHT`、顶边 `MAX` 贴靠预览；松开生效并记录 `snap preview=`、`snap win= mode= x= y= w= h=`；拖起已最大化/贴靠窗口按光标比例还原并落到标题栏中段；标题栏最大化按钮与还原保持可用。
- **平铺与全屏**：`F9` 把当前工作区窗口网格平铺（1/2/3+ 槽位，`tile win= slot=i/n x= y= w= h=`）；`F10` 焦点窗口左右贴靠切换；`F11` 基础全屏（隐藏顶栏/任务栏/指示条，表面缩放到 1024×768，`fullscreen win= on=1`；再按还原 `on=0` 回到原几何）。
- **任务切换器**：`F1` 打开 4 列卡片切换器（当前工作区窗口），F1/Tab 循环选择、Enter/点击提交、Esc 取消；日志 `switcher open/select/commit/cancel`；暗化遮罩 + 卡片与焦点标题。
- **4 个真实工作区**：`NUM_WS 4`，底部始终绘制 4 个工作区胶囊（当前宽 22×6 强调色，其余 8×3）；点击胶囊或空桌面数字键 `1..4` 切换，`F6` 上一工作区、`F7` 下一工作区、`F8` 把焦点窗口移到下一工作区并跟随（`workspace switch from= to=`、`workspace move win= from= to= follow=1`）。任务条只列当前工作区窗口；新窗口连接归当前工作区并按本区窗口数层叠；空工作区不显示任务条。
- **桌面与窗口右键菜单**：桌面菜单 4 项 `REFRESH / OPEN FILES / DISPLAY / TASKS`（DISPLAY 经统一启动通道拉起 Settings）；窗口菜单 2 项 `CLOSE / CANCEL`；贴边翻转（右下角 `flip=1/1`，右侧中段水平翻转 `flip=1/0`），菜单位于屏幕内；`/` 动作后关闭并记录 `ctx action kind=desktop action=...` / `kind=window action=close win= found=`；
  - **交互容错**：24px 菜单外热区（`CTX_HALO 24`）+ 180ms 悬停延迟关闭（`CTX_CLOSE_TICKS 18`），移出热区开始计时、回到热区清零（`ctx out-zone halo=24 ticks=18` → `ctx hover-close after=18 ticks=24`）；移出 12px 的 0.6s 保持打开；键盘 Up/Down/Enter/Esc 可操作；点菜单项外关闭；菜单打开时点击不穿透到桌面/窗口。
  - **预测锥口径**：hpdesk 原版右键为单层菜单，本阶段未引入多级子菜单，因此无子菜单走廊可测；按规划单层只做延迟关闭与 ≥24px 容错热区，预测锥留待未来出现子菜单/飞出项时与该多级菜单一起实现（本阶段不宣称已实现预测锥）。
- **绘制与层序**：全屏时跳过桌面时钟/天气/任务栏/顶栏/工作区指示条/侧栏；侧栏收起时先于窗口绘制，收起把手点击需未命中窗口，贴左/最大化窗口边缘点击不再误开侧栏；工作区 `work_bottom()=g_fh-TASKBAR_H-20` 保证贴靠/平铺窗口不压任务条。

## 2. 本轮顺手修复的内核问题（真缺陷，已复测）

| 问题 | 根因 | 修复 | 证据 |
|---|---|---|---|
| QEMU `usb-tablet` 右键点击桌面完全无事件（S2e 右键菜单阻塞） | `kernel/arch/x86_64/usb64.c` 的 tablet 报告解析把 `report[0]==2` 一律当作 Report ID 2 并右移 1 字节；QEMU 无 Report ID 的 6 字节报告在仅按右键时 b0=0x02，被误切后按钮位图/坐标全错（左键 b0=0x01 恰好正常） | 新增 `no_report_id` 设备级判定：一旦见到 `b0!=2` 即确认无 Report ID，b0 直接作按钮位图；真带 Report ID 2 的设备每包 b0 恒为 2 仍按旧路径解析（EHCI/UHCI 两分支同步） | `serial-stage-b-wm-workspaces-ctx.txt` 出现 `ctx open kind=window/desktop` |
| XHCI 非 boot HID 绝对指针多按钮宽度被截断 | `xhci64.c` 原将首个按钮 usage 的 `report_size`（1 bit）当作总按钮宽度，仅能读左键 bit0 | 改为累计按钮 usage 位宽（上限 32 bit）；属同路径审计发现的相邻缺陷，QEMU 本次走 USB64/UHCI 未直接覆盖 XHCI | 代码审查；`usb64` 路径实测见上 |
| 第 9 个窗口 `FAIL shm_create bytes=576000` | `shm64.c` `SHM64_MAX_SEGS 8`，每窗口一块共享表面 | 提到 32 段（含余量），`shm64_seg_t` 静态表约 +98KB | `serial-stage-c-16windows.txt` 16 窗口全部 `shm=1..16` |
| 第 13 个窗口 `No free process slot` / 后续 IPC 队列满 | `MAX_USER_PROCS 16`（16 窗 + 桌面/日志/常驻超出）；`IPC64_MAX_QUEUES 16`；对齐表 `MM_VMA_PROC_SLOTS`/`SECCOMP_SLOTS`/`MAX_FD_TABLES` | 用户进程槽 16→24，IPC 队列 16→24，三张对齐表同步到 24/25；16 窗口 + 8 槽余量 | 16 窗口 `CONNECT count=1..16`、第 17 个 `window table full`，0 PANIC |
| 用户槽扩容后内核 BSS 越过 Stage2 页表/48MB 映射导致启动复位循环 | BSS 从约 46.9MB 增到 `__bss_end=0x3016880`，覆盖 `PT_BASE=0x2F00000` 并越界 48MB | Stage2 低/高地址映射 24×2MB→25×2MB（50MB），`PT_BASE` 移到 `0x3100000`，`tools/boot_layout.env` 与 `pmm64.c` 保留区同步；`check_boot_layout.py` 通过（kernel 1,017,224/1,441,792 B，余量 424,568 B） | `boot-layout.txt`、`gate64-*.txt` |

## 3. QEMU 验证（1024×768，SMP2，全新默认镜像）

| 场景 | 结果 | 证据 |
|---|---|---|
| 终端初始窗口 760×460@42,76 | CONNECT 正确 | `01-desktop.png`、`02-terminal.png` |
| 右边缘拖拽缩放 760→840 | `resize start/end ... w=840 h=460`，截图窗口加宽 | `03-resize-840x460.png`、串口 A |
| 标题栏拖左缘贴靠 LEFT | `snap preview=LEFT` → `snap win=1 mode=LEFT x=4 y=48 w=506 h=638`，底部不压任务条/侧栏把手不叠窗口 | `04-snap-left.png`、串口 A |
| 标题栏拖顶缘最大化 MAX | `snap preview=MAX` → `x=6 y=48 w=1012 h=638` | `05-snap-max.png`、串口 A |
| 最大化按钮还原 | `maximize win=1 on=0 x=180 y=48 w=840 h=460` | `06-restored.png`、串口 A |
| 三窗口（Terminal/Settings/Files） | CONNECT win=1/2/3 几何与工作区计数正确 | `07-three-windows.png` |
| 窗口右键菜单（Files） | `ctx open kind=window n=2 target=3 ...`，菜单含 CLOSE/CANCEL | `08-window-ctx.png` |
| 悬停项 + 移出 24px 热区 | `ctx hover item=0` → `ctx out-zone halo=24 ticks=18` → `ctx hover-close after=18 ticks halo=24`，菜单关闭 | `09-ctx-hover-closed.png` |
| 热区外延 12px 保持 | 0.6s 无 out-zone/close 日志，菜单保持 | `10-ctx-halo-kept.png` |
| 桌面右下角右键翻转 | `kind=desktop n=4 at=844,645 origin=1016,757 flip=1/1`，4 项菜单完整在屏幕内 | `11-desktop-ctx-flip.png` |
| 桌面菜单 REFRESH | `ctx action kind=desktop action=refresh item=0` → `ctx close reason=action` | `13-ctx-action-refresh.png` |
| 桌面空白右键 + DISPLAY | `kind=desktop n=4 ... origin=960,300 flip=1/0`；`action=display item=2` 启动 Settings `win=4 800×540` | `12-desktop-ctx-menu.png`、`14-settings-from-ctx.png` |
| 窗口菜单 CLOSE（新 Settings） | `action=close win=4 found=1` → `CLOSE app_pid=108 win=4 remaining=3` | `15-ctx-close-settings.png` |
| F1 任务切换器 | `switcher open n=3 sel=0 win=3` → `select=1 win=2` → `commit win=2 sel=1`；Esc `switcher cancel` | `16-switcher.png`、`17-switcher-select.png`、`18-switcher-committed.png` |
| F9 平铺当前工作区 | 3 窗口 2 列网格：LEFT/RIGHT 上半 + 左下，`tile win=... slot=i/3`，几何不重叠不压任务条 | `19-tiled-workspace.png` |
| F11 全屏 / 退出 | `fullscreen win=2 on=1 x=0 y=0 w=1024 h=768` 无顶栏/任务栏/指示条；`on=0` 恢复原位置 4,383 506×303 | `20-fullscreen.png`、`21-fullscreen-exit.png` |
| 工作区点击/快捷键/移动窗口 | 点 slot1 → ws0→1；F6 回 0；F8 `workspace move win=2 from=0 to=1 follow=1` 并切换；点 slot2 → 0→2；数字键 1 → 2→0；空工作区无任务条 | `22-ws1-empty.png` … `26-ws0-digit-back.png`、串口 B |
| 16 窗口上限 | 连续打开 Calculator：`CONNECT count=1..16` 全成功（`shm=1..16`）；第 17 次 `reject CONNECT pid=120 (window table full)`；任务条 16 个 CALC chip 压缩一行 | `27-windows-16-full.png`、串口 C |
| 门禁与稳定性 | `gate64 --mode desktop/shell --smp 2` 双 PASS、`check_boot_layout.py` OK；三组 QEMU 全程 0 PANIC/0 EXCEPTION/0 STACK SMASH | `gate64-*.txt`、`boot-layout.txt`、三份串口 |

## 4. 证据与展示图

- 证据目录：`docs/status/evidence-hpdesk-wm-s2e-2026-12-26/`（27 张截图、3 份串口（缩放/菜单工作区/16 窗口）、2 份门禁日志、`boot-layout.txt`、`summary.txt`、`artifact_sha256.txt`）
- 展示图：`docs/assets/desktop-s2e-snap-left-2026-12-26.png`、`desktop-s2e-window-ctx-2026-12-26.png`、`desktop-s2e-desktop-ctx-2026-12-26.png`、`desktop-s2e-switcher-2026-12-26.png`、`desktop-s2e-tiled-2026-12-26.png`、`desktop-s2e-fullscreen-2026-12-26.png`、`desktop-s2e-16-windows-2026-12-26.png`

## 5. 边界与后续

- 右键菜单当前为单层（桌面 4 项 / 窗口 2 项），尚无二级子菜单/飞出项；**预测锥**按规划只在出现多级子菜单时启用，本阶段未实现多级菜单，不宣称已覆盖预测锥；若 S2e-2/后续增加子菜单，须同时实现并验证预测三角走廊、悬停延迟与 24px 热区联动。
- 工作区为 4 个（满足 S2e 验收）；hpdesk 的 9 工作区命名/重命名/更多快捷键、TILE/BSP/SINGLE/COLUMNS 高级布局与窗口规则仍归 S2e-2（P2）；任务切换器仅当前工作区窗口，无跨工作区缩略图。
- 缩放为窗口同步重绘（无实时橡皮筋预览）；全屏为表面整屏缩放，不改变应用内布局；关闭窗口仍走既有 `remove_win()+SHM release` 路径，16 窗口回收未做 32 次循环长压（已由既有 `OPEN-SHM64-LEAK-01` 10 次开关证据与本次 16 窗口基础验证覆盖）。
- 内核容量提高后 Stage2 页表迁到 0x3100000（50MB 映射），后续若继续扩大静态 BSS 需先评估 `boot_layout.env` 与 `check_boot_layout.py` 余量（当前 BSS 到 0x3016880，距 PT 约 956KB）。
