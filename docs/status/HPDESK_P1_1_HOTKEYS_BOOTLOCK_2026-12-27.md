---
title: P1-1 全局快捷键与开机纸面锁屏（HOTKEYS-01 / BOOTLOCK-01）
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P1-1：全局快捷键与开机纸面锁屏

> 范围：`OPEN-DESK-HOTKEYS-01`（全局修饰键/裸键分发）+ `OPEN-DESK-BOOTLOCK-01`（冷启默认纸面锁屏与关闭配置）。
> 基线：旧内核态 `hpdesk`（`kernel/shared/desktop/hpdesk.c`、`kernel/arch/x86_64/hsinput.c`，已冻结为只读参考）。
> 结论：**主体已完成并可运行**。`OPEN-DESK-BOOTLOCK-01` 关闭；`OPEN-DESK-HOTKEYS-01` 保留一项明确残留——F9 Tile↔Columns 与 F10 Columns 下一列依赖尚未迁入的 Columns 布局（S2e-2），当前不假装已实现。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/proc64.c` | 新增第 8 个 `/proc` 伪文件 `/proc/cmdline`（`id=8`），读取 `bootopts_cmdline()` 追加换行，供 ring3 读取引导 cmdline；不新增 syscall、不改输入 ABI |
| `user/apps/desk_shell/desk_shell.c` | 全局修饰键/裸键分发；切换器反向；纸面开机锁屏与两条关闭配置；`g_panel_island` 持久化开关 |
| `user/apps/k2apps/notes_gui.c` | 接收宿主转发的 F5 键码 `0xA4` 调用 `save_notes()`，打印 `[NOTES-GUI] F5 save total=N` |

`/proc/cmdline` 读取路径：`proc64.c` 的 `/proc` 目录/查找表新增 `cmdline`；长度照 `bootopts_cmdline()` 结果截断并写 `\n`。产品 MBR `stage2` 的 direct long-mode 路径把 `multiboot_info` 指针置 0，因此 MBR 单镜像 `/proc/cmdline` 为空是预期；UEFI 引导器经 `build_multiboot_info()` 传入 cmdline 时可读到。QEMU 的 `hepu.lock=0` 分支用**仅测试用临时 stage2 变体**（`/tmp/p1_1/stage2_cmdline.S`，未改仓库产品源码）验证。

## 2. 全局快捷键（ring3 `desk_shell`）

修饰键组合在焦点窗口消费之前处理；若某应用需要原键则显式让给应用（下表备注）。

| 组合/按键 | 行为 | 备注 |
|---|---|---|
| `Alt+Tab` / `Alt+Shift+Tab` | 循环焦点窗口（按 `win_id` 稳定顺序，恢复最小化并 raise） | 直接轮转焦点；沿用 F1 卡片切换器作为可视化切换 |
| `Ctrl+Alt+Delete` | 锁屏 | 接受 ring3 实际 Delete 码 `0x7F`/`0x98`；**故意不含 `0x53`**，避免与 Ctrl+Alt+S 冲突 |
| `Ctrl+Alt+↑/↓` | 上一/下一工作区 | 兼容 `0x90/0x91` 与 `0xE3/0xE2` |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | 工作区循环 | |
| `Ctrl+W` | 关闭焦点窗口 | |
| `Ctrl+S` | 保存焦点应用 | 仅标题 `EDITOR`/`NOTES` 合成 F5=`0xA4` 转发；其它应用原样下传 |
| `Ctrl+L` | 锁屏 | |
| `Ctrl+T` | 主题 1→2→3→1 循环 | |
| `Ctrl+E` | 打开 Editor | 单实例聚焦已有窗口 |
| `Ctrl+1..9` | 直达工作区 | 仅 1..4 存在，>4 忽略并日志 |
| `Win+E` / `Win+T` / `Win+C` / `Win+M` | Files / Terminal / Editor / Tasks | 单实例聚焦已有窗口 |
| `Win+D` | Show desktop | 当前区可见窗全部最小化；关切换器/右键菜单 |
| `Win+L` | 锁屏 | |
| `Win+R` | 打开启动器 | 启动器内输入走 IME 优先 |
| `Win+←/→` | 焦点窗左/右贴靠，同侧再按还原 | 全屏时忽略 |
| `F1` | 卡片切换器 | 真实码 `0xA0`，兼容 `Tab`/`0x0F`；Shift 反向（`switcher_prev`） |
| `F2` | 顶栏 `FULL(0)` ↔ `HIDDEN(2)` | 切换后日志 `hotkey F2 panel=topbar enabled=...` |
| `F3` | 顶栏时钟岛开/关 | 写 `/data/k2_panel_island`；Settings Panels 独立开关仍归 `OPEN-DESK-SHELL-02` |
| `F4` | Dock 开/关 | 写 `/data/k2_panel_taskbar` |
| `F5` | 桌面时钟开/关 | 焦点为 Editor 时让给 Editor（保存） |
| `F6` | 天气卡开/关 | 焦点为 Editor 时让给 Editor（reload） |
| `F7` | 侧栏开/关 | |
| `F8` | 焦点窗全屏/还原 | hpdesk 语义；全屏时忽略 F8 重复触发 |
| `F9` | 焦点为 Files 时让给 Files；否则网格平铺工作区 | Tile↔Columns 待 Columns 布局（S2e-2），当前日志 `columns-pending` |
| `F10` | 仅日志 `ignored reason=columns-layout-pending` | hpdesk 为 Columns 下一列；待 S2e-2 |
| `F11` | 打开 Files | 单实例聚焦 |
| `F12` | 打开 Terminal | 单实例聚焦 |
| 空桌面裸键 `1..4` | 切工作区 | 有焦点窗时不抢键 |
| 空桌面裸键 `Space` | 打开启动器 | 有焦点窗时不抢键 |
| 空桌面裸键 `L` | 锁屏 | 同上 |
| 空桌面裸键 `T` | 浅/深切主题 | WARM AMBER → DEEP TEAL，否则 CREAM TEAL |
| 空桌面裸键 `C` | 循环主题 accent | 0..7 预设 → 8 AUTO → 9 THEME → 0 |
| 空桌面裸键 `W` | 循环壁纸 0..5 | |
| 空桌面裸键 `Tab` | 切侧栏标签 | |
| 空桌面 `↑/↓`、`Esc` | 滚动侧栏、关闭侧栏 | |

`Ctrl+Space` 仍在全局分发之前交给 IME；输入 ABI 未改。旧 `move_focused_to_next_ws()` / `snap_focused_toggle()` 保留并标 `__attribute__((unused))`，避免 `-Wall` 噪声。

## 3. 冷启纸面锁屏

`desk_shell.c` 启动流程在 OOBE 判定之后：

1. `oobe_ui_active()` 为真 → 日志 `[LOCK] boot lock deferred: OOBE active`，首设向导继续接管，不被锁屏抢占。
2. 否则检查关闭配置 `lock_boot_cfg_disabled()`：
   - `/proc/cmdline` 含 `hepu.lock=0` → 日志 `[LOCK] boot lock disabled by /proc/cmdline (hepu.lock=0)`；
   - 否则 `/system.conf` 含 `lock=0` → 日志 `[LOCK] boot lock disabled by /system.conf (lock=0)`；
   - 两者皆无 → `lock_enter()` 并日志 `[LOCK] booting to lock screen`（纸面 `#DADAD2` 锁屏，非快照暗玻璃）。
3. 禁用时日志 `[LOCK] boot lock disabled; entering desktop directly` 并直进桌面；无账户时 Enter 走既有“无密码解锁淡出”路径。
4. 启动通知改为 `!oobe_ui_active() && !g_locked` 才推，避免开机锁屏前多通知点。

配置优先级：cmdline `hepu.lock=0` 先于 `/system.conf lock=0`，任一为真即禁用开机锁。

## 4. 验证与证据

构建：`make -C kernel/arch/x86_64 -j4`、`make -C user -j4`、`bash tools/make_single_img64.sh` 全部成功。

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认夹具（`skip_oobe=1`、无 `/system.conf`）冷启 | 纸面锁屏 → Enter 无账户淡出进桌面 | [01](evidence-hpdesk-p1-1-2026-12-27/01-boot-paper-lock.png)、[02](evidence-hpdesk-p1-1-2026-12-27/02-default-desktop-unlocked.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-bootlock-variants.txt) |
| `/system.conf lock=0` | 日志禁用、直接桌面 | [09](evidence-hpdesk-p1-1-2026-12-27/09-sysconf-direct-desktop.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-bootlock-variants.txt) |
| `/proc/cmdline hepu.lock=0` | 测试 stage2 变体传入 cmdline；日志禁用、直接桌面 | [10](evidence-hpdesk-p1-1-2026-12-27/10-cmdline-direct-desktop.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-bootlock-variants.txt) |
| 默认镜像（`skip_oobe=0`、无账户）首启 | OOBE 首屏，日志 `boot lock deferred: OOBE active` | [11](evidence-hpdesk-p1-1-2026-12-27/11-oobe-not-preempted.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-bootlock-variants.txt) |
| 裸键 T/C/W、F2–F7、F11/F12、单实例聚焦 | 主题/壁纸/accent 变更；六项面板关闭；双窗打开且已有实例不重复 | [03](evidence-hpdesk-p1-1-2026-12-27/03-f2-f7-panels-off.png)、[04](evidence-hpdesk-p1-1-2026-12-27/04-files-terminal-f11-f12.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| Alt+Tab / Alt+Shift+Tab、Win+E/D/R/←/→、Ctrl+T/W/E/S、F1 切换器、F8 全屏、F9 Files 让键与平铺、F10 忽略 | 串口逐项日志；F8 全屏/还原；Win+← 贴靠；Ctrl+S 保存 | [05](evidence-hpdesk-p1-1-2026-12-27/05-win-r-launcher.png)、[06](evidence-hpdesk-p1-1-2026-12-27/06-win-left-snap.png)、[07](evidence-hpdesk-p1-1-2026-12-27/07-f8-fullscreen.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| Editor Ctrl+S / Notes Ctrl+S | Editor 写 `/data/untitled.txt` `bytes=2`；Notes 日志 `[NOTES-GUI] F5 save total=2` | [串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| Ctrl+Alt+Delete、Ctrl+L 锁屏 | 进入纸面锁屏 | [08](evidence-hpdesk-p1-1-2026-12-27/08-ctrl-alt-del-lock.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| 工作区 Ctrl+2 / Ctrl+Tab / Shift+Tab / Alt+↑↓ / 裸键 4 | 工作区切换与任务条过滤日志 | [串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| 最终重建镜像冒烟 | 冷启纸面锁屏、Enter 解锁、F3 关时钟岛、F11 开 Files、Win+← 贴靠 | [12](evidence-hpdesk-p1-1-2026-12-27/12-final-smoke-f3-island-off-left-snap.png)、[串口](evidence-hpdesk-p1-1-2026-12-27/serial-hotkeys.txt) |
| `gate64.py --mode desktop --smp 2 --img /tmp/hepu64_single.img` | PASS | [gate64-desktop-smp2.txt](evidence-hpdesk-p1-1-2026-12-27/gate64-desktop-smp2.txt)、[串口](evidence-hpdesk-p1-1-2026-12-27/gate64-desktop-serial.txt) |
| `gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img` | PASS | [gate64-shell-smp2.txt](evidence-hpdesk-p1-1-2026-12-27/gate64-shell-smp2.txt)、[串口](evidence-hpdesk-p1-1-2026-12-27/gate64-shell-serial.txt) |

展示图（`docs/assets/`）：[冷启纸面锁屏](../assets/desktop-p1-1-boot-lock-2026-12-27.png)、[F2–F7 关闭面板](../assets/desktop-p1-1-panels-off-2026-12-27.png)、[Win+← 左贴靠](../assets/desktop-p1-1-win-snap-2026-12-27.png)。

**构建时序说明（如实）**：上表完整交互序列与截图 03–08 来自最终清 warning 之前的构建；随后只给两个未用 helper 加 `__attribute__((unused))` 并重建 user/镜像，最终 `/tmp/hepu64_single.img` 复跑冷启锁屏/F3/F11/Win+← 冒烟（截图 01、12、`run_final` 串口）与 `gate64 desktop/shell --smp 2` 双 PASS。未单独按键实测：Win+L、F1 后 Esc 取消、Ctrl+T 完整 3→1→2 循环、F6 在 Editor 内让键。

## 5. 边界与残留（不写成已全部完成）

- **F9 Tile↔Columns / F10 Columns 下一列**：依赖 S2e-2 的 Columns 布局，当前 F9 在 Files 焦点时让给应用、否则平铺工作区；F10 仅记 `columns-layout-pending`。`OPEN-DESK-HOTKEYS-01` 保留该残留，不关闭。
- **裸字母快捷键仅空桌面生效**：ring3 应用为独立进程，宿主没有“应用未消费回执”，为避免抢输入只在无焦点窗时消费 1..4/Space/L/T/C/W/Tab。
- **Alt+Tab 直接轮转焦点**：未复用 hpdesk 的卡片式 Alt+Tab 选择器；F1 仍提供卡片切换器。
- **F3 时钟岛开关**：先落 `/data/k2_panel_island` 并即时生效；Settings Panels 里的独立 UI 开关仍属 `OPEN-DESK-SHELL-02`。
- **F2 顶栏三模式**：在 FULL(0)↔HIDDEN(2) 间切换；从 COMPACT 按 F2 回到 FULL。
- **`/proc/cmdline` 实测边界**：产品 MBR stage2 不传 cmdline；`hepu.lock=0` 用测试专用 stage2 变体验证，UEFI/OVMF 路径未在本次构建真测。
- 既有 P2（应用深度、控制中心三页、JPEG、EDID 自动缩放等）保持开放。

## 6. 下一步

按 [差距清单 §6.5](../planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md) 与 [ROADMAP](../planning/ROADMAP.md)：**P1-2 Terminal / `user/shell.c` 对齐**（内置命令、历史、Tab 补全、PgUp/PgDn 回滚、ESC 不误退、终端字体配置）。F9/F10 待 S2e-2 Columns 布局一并补齐。