---
title: P3 Settings 占位文案清理、Battery 固定电源计划行与窄窗页脚可读性
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/k2apps/settings_gui.c, user/apps/k2apps/terminal_gui.c, user/apps/k2apps/files_gui.c, user/libhepuui/src/ui_lang_catalog.h
---

# P3 Settings 文案清理 / Battery 固定电源计划行 / 窄窗页脚（2026-12-28）

> 起因：P2-3 与系统托盘完成后用户要求“继续推进”；按 `OPEN-DESK-SHELL-02` P3 起点先清理 Settings 自造占位文案，并顺手收口 `OPEN-DESK-TERM-COMPACT-01`、`OPEN-DESK-FILES-COMPACT-01` 两个窄窗页脚可读性项。
> 结论：**上述三组 P3 工作已完成并留证**：`OPEN-DESK-TERM-COMPACT-01` 与 `OPEN-DESK-FILES-COMPACT-01` 关闭；`OPEN-DESK-SHELL-02` 的“自造占位文案清理”子项完成，其余 P3 项（灵动岛展开态产品拍板、配置驱动面板几何/字号、每应用布局规格、触摸手势、联网驱动仓库检查通知等）仍开放，不把整条关闭。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/k2apps/settings_gui.c` | System 页删除第 8 行 `SERVICES & STARTUP / PENDING BACKEND`（只读行循环 `4..7`→`4..6`），副标题改 `LANGUAGE, STORAGE, TOOLS AND CLOCK`；Input 页副标题改 `INPUT METHOD (IME) SETTINGS`，删除 `OTHER INPUT ITEMS HAVE NO RING3 BACKEND YET.`；Battery 页副标题改 `BATTERY AND ACPI POWER DATA`，删除 `POWER MODES AND CHARGE LIMIT HAVE NO RING3 BACKEND YET.` 占位页脚，并补 hpdesk 基线只读固定行 `POWER PLAN  BALANCED (FIXED)`（7 行，页脚 `ny=86+7*48+10`）；删除不可达的 `g_battery_items[]`/`g_input_items[]` 与泛用 `items` 点击分支（仅保留 About 只读分支），同步文件头注释。 |
| `user/libhepuui/src/ui_lang_catalog.h` | 删除 15 条死占位/旧副标题 key（`SERVICES & STARTUP`、`PENDING BACKEND`、`BATTERY AND POWER MODES`、`KEYBOARD, MOUSE AND INPUT METHODS`、Input 占位数组 4 项、Battery 占位数组 4 项、两条无后端页脚、`LANGUAGE, DATE/TIME AND SERVICES`）；新增 `BATTERY AND ACPI POWER DATA`/`INPUT METHOD (IME) SETTINGS`/`LANGUAGE, STORAGE, TOOLS AND CLOCK`/`POWER PLAN`/`BALANCED (FIXED)` 5 条中英文案并保持英文 UTF-8 排序（607 条）。 |
| `user/apps/k2apps/terminal_gui.c` | 新增 `draw_term_footer()`：按 `surf.w - 32` 可用宽度，用 `hui_text_width_raw(hui_tr(c), 12)` 从 full→short→short2→tiny 选第一条完整可显示的提示；覆盖启动中、空闲、回滚态、命令运行中、shell 退出态，并携带颜色参数（退出态保持 `TERM_ERR_COLOR`，其余 `TERM_MUTED_COLOR`）。 |
| `user/apps/k2apps/files_gui.c` | `g_win_w < 640` 时页脚拆成两行：第 1 行 `g_win_h-23` 显示完整状态信息，第 2 行 `g_win_h-11` 按 `hui_text_width_raw(..., 11)` 在 4 个候选提示中选最长可完整显示的；`>=640` 保持单行状态+长提示。 |

## 2. 关键行为与口径修正

### 2.1 Settings 三页清理（`OPEN-DESK-SHELL-02` P3 子项）
- **System**：7 行全部为真实/只读项（LANGUAGE、STORAGE、REGISTRY、FILE ASSOCIATIONS、DRIVERS、DATE & TIME、SYSTEM UPDATE）；删除自造的第 8 行 `SERVICES & STARTUP` 与 `PENDING BACKEND`。`SYSTEM UPDATE / NO ONLINE UPDATE SOURCE` 是既有诚实静态项，保留；联网驱动仓库检查缺口仍归 `OPEN-DESK-SHELL-02` P3。
- **Input**：只展示真实 IME 三行（MODE / CANDIDATES / REMEMBER FREQUENCY）和既有说明；副标题由自造 `KEYBOARD, MOUSE AND INPUT METHODS` 改为 `INPUT METHOD (IME) SETTINGS`，删除误导性的 `OTHER INPUT ITEMS HAVE NO RING3 BACKEND YET.`。不可达的 `KEYBOARD LAYOUT / MOUSE & TOUCHPAD / INPUT METHODS / IME / KEYBOARD SHORTCUTS` 数组一并删除。
- **Battery**：只读 7 行 = ACPI BATTERY、CHARGE LEVEL、POWER STATE、BATTERY HEALTH、TIME REMAINING、AC ADAPTER、**POWER PLAN**；页脚只保留 `LIVE READ-ONLY DATA FROM SYS_SYSTEM_STATUS + ACPI _BIF/_BST.`，删除自造的 `POWER MODES AND CHARGE LIMIT HAVE NO RING3 BACKEND YET.`。
- **Battery 基线口径修正**：旧记录称“Battery 固定‘均衡’电源计划提示行非 hpdesk 基线”与源码不符——复核 `kernel/shared/desktop/hpdesk.c:5709-5862`（第 5842 行）确有固定 `power plan / Balanced (fixed)` 显示行。本轮按 hpdesk 基线补上该只读固定行并标注 `FIXED`，明确它只是只读提示，不代表存在电源计划/充电上限后端；真正电源计划/充电上限仍不存在。中文目录同步为 `电源计划 / 均衡（固定）`。hpdesk 的 `Chassis hint` 依赖 ACPI 外形信息，ring3 `SYS_SYSTEM_STATUS` 未暴露，不在本轮伪造，未实机 VALID 边界仍见 `OPEN-DESK-S3A-BACKEND-01`。

### 2.2 Terminal 自适应页脚（`OPEN-DESK-TERM-COMPACT-01`）
- 原固定长串在 TILE 窄列（100% 338×630、200% 167×254）越界裁剪；现按窗口宽度选最长可完整显示的候选：
  - 空闲：`TAB=COMPLETE  UP/DN=HISTORY  PGUP/PGDN=SCROLL  ESC=NO EXIT` → 短 `TAB COMPL  PGUP/PGDN  ESC NO EXIT` → 极窄 `TAB  PGUP/PGDN  ESC`；
  - 回滚态：`SCROLLBACK ACTIVE - ...` → `SCROLLBACK - PGDN TO BOTTOM ...` → `SCROLLBACK - PGDN TO BOTTOM` → `SCROLLBACK  PGDN`；
  - 运行中：`RUNNING - ESC DOES NOT EXIT ...` → ... → `RUNNING  PGUP/PGDN`；
  - shell 退出：`SHELL EXITED - CLOSE TITLE BAR TO LEAVE` → `SHELL EXITED - CLOSE WINDOW` → `SHELL EXITED` → `EXITED`（保持错误色）；
  - 启动中：`STARTING SHELL SESSION` → `STARTING SESSION` → `STARTING SHELL` → `STARTING`。
- 实测：100% TILE 终端 338×630 显示 `TAB COMPL  PGUP/PGDN  ESC NO EXIT` 完整；200% TILE 终端 167×254 空闲显示 `TAB  PGUP/PGDN  ESC`、回滚显示 `SCROLLBACK  PGDN`、执行 `exit` 后显示 `SHELL EXITED`，均在窗内。

### 2.3 Files compact 两行页脚（`OPEN-DESK-FILES-COMPACT-01`）
- 窄窗把状态与快捷键提示拆成两行：状态行保持完整（含 `ENTRIES / SEARCH / DIRS / TABS / ITEMS` 等实际字段）；提示行按可用宽度在 `T NEW  X CLOSE  / SEARCH  DRAG MOVE  ESC EXIT` → `T NEW X CLOSE /SEARCH ESC EXIT` → `/ SEARCH  ESC EXIT` → `/ SEARCH` 中选最长可完整显示的。
- 实测 200% TILE Files 逻辑 333×254（截图物理 667×508）：状态行 `ENTRIES 18  TABS 1/4  ITEMS 1-3/18` 与提示行 `T NEW X CLOSE /SEARCH ESC EXIT` 均完整无裁切；100% TILE Files 674×630 保持单行完整提示 + 状态。

## 3. 验证（最终 clean 构建与镜像，2026-12-28）

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- 内核源码未改：`make -C kernel/arch/x86_64 -j4` 输出 `Nothing to be done for 'all'`；`build_x86_64/hepu-kernel64.bin` sha256 `ca4a9cd3...` 与 P2-3 相同。
- `bash tools/make_single_img64.sh`：rc=0；`/tmp/hepu64_single.img` sha256 `3be3ff66...`，`/tmp/hepu64_build/rootfs.ext2` sha256 `a9ced06e...`（全表在证据 `image-sha256.txt`）。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` 最终 `warns=0 errors=0`（见证据 `check-docs.log`）。

QEMU 1024×768 SMP2（最终 clean 镜像夹具：`skip_oobe=1`；200% 夹具另写 `/data/k2_uiscale=200`、`/data/k2_uiscale_auto=0`）：

| 场景 | 观察/日志 | 证据 |
|---|---|---|
| Settings System | 最大化 1012×630，7 行真实项，无 `SERVICES & STARTUP / PENDING BACKEND`；副标题 `LANGUAGE, STORAGE, TOOLS AND CLOCK` | `01-settings-system.png`、`serial-settings.txt` |
| Settings Battery | 7 行含 `POWER PLAN  BALANCED (FIXED)`，副标题 `BATTERY AND ACPI POWER DATA`，无自造无后端页脚 | `02-settings-battery.png`、`serial-settings.txt` |
| Settings Input | 三行真实 IME 控件，副标题 `INPUT METHOD (IME) SETTINGS`，无 `OTHER INPUT ITEMS...` | `03-settings-input.png`、`serial-settings.txt` |
| 100% TILE Files+Terminal | 串口 `layout=TILE win=1 ... w=674 h=630`、`win=2 ... w=338 h=630`；Files 单行完整；终端窄列页脚完整 | `04-tile-100-files-terminal.png`、`serial-tile-100.txt` |
| 200% TILE Files+Terminal | 串口 `layout=TILE win=1 ... w=333 h=254`、`win=2 ... w=167 h=254`；Files 两行完整；终端 `TAB  PGUP/PGDN  ESC` | `05-tile-200-files-terminal.png`、`serial-tile-200.txt` |
| 200% 终端回滚态 | 执行 `help` 后 PgUp，终端页脚 `SCROLLBACK  PGDN` 完整在窗内 | `07-tile-200-scrollback.png`、`serial-tile-200-scroll.txt` |
| 200% 终端退出态 | 输入 `exit` 回车，终端页脚 `SHELL EXITED` 红色完整在窗内 | `06-tile-200-terminal-exited.png`、`serial-tile-200-exit.txt` |

五份交互串口（设置、100% TILE、200% TILE、200% 回滚、200% 退出）均 0 `PANIC/EXCEPTION/STACK SMASH`。证据目录：`docs/status/evidence-hpdesk-p3-cleanup-compact-2026-12-28/`（7 截图 + 5 串口 + 5 脚本 stdout + 4 自动化脚本 + clean 构建/镜像/双门禁/syscall/哈希 + README）。

## 4. 边界与未覆盖项（不写成已完成）

- **验证宽度**：100% 与 200% 的 TILE 窄窗已实拍；125%/150% 缩放未单独截图，使用同一按可用宽度选择候选的逻辑。
- **Terminal 运行中态**：`g_waiting` 的短文案分支仅编译/代码路径检查，未在命令执行瞬间抓到截图；启动中态一瞬而过也未抓图；空闲、回滚、退出三态已实测。
- **Files 中文界面**：提示候选文本未新增中文目录条目（沿用既有英文快捷键提示）；Battery/System/Input 新副标题与 `POWER PLAN / BALANCED (FIXED)` 已加入中文目录但本轮截图均为英文界面，中文界面未单独重拍。
- **Battery Chassis hint**：hpdesk 另有 ACPI 外形提示行，ring3 `SYS_SYSTEM_STATUS` 未暴露外形字段，未伪造；如后续内核状态 ABI 补该字段再迁。
- **`OPEN-DESK-SHELL-02` 仍开放**：灵动岛展开态产品拍板、配置驱动面板几何/字号、`HEPU_APP_LIST` 每应用 default/min 尺寸与全屏能力位/rank、触摸手势/捏合（硬件依赖）、联网驱动仓库检查通知、S3a 既有后端边界（亮度/媒体/外部托盘图标/WiFi 软开关/AC97 可听等）；P2-3 遗留验证边界（EDID DPI>200 真机、托盘 >12 行滚动与跨区点击、200% 控制中心三页可读性）仍保留在 `OPEN-DESK-SHELL-02`。
- **`OPEN-DESK-TASKS-TINY-01`（P3）** 等其它既有项未在本轮改动范围。