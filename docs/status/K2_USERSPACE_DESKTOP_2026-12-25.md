---
title: "K2.0 用户态桌面 shell 迁出与实测（2026-12-25）"
status: completed
sys_version: 0.69.1
updated: 2026-12-26
owner: status
---
# K2.0 用户态桌面 shell 迁出与实测（2026-12-25）

> 历史阶段记录：K2.0 测试构建阶段；后续默认切换、K2.1/K2.2 收口、文本回退与门禁结果见 [`K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md`](K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md)。
>
> **2026-12-26 纠偏**：本文“`hpdesk` 冻结为过渡期旧默认桌面、最终退役”的口径已被取代。`hpdesk` 是正统外观与能力基线；`desk_shell` 是 ring3 唯一实现载体，后续逐项迁入 hpdesk 外观/能力，不再按待退役处理。详见 [桌面外观迁入路线](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 与 [外观首版状态](HPDESK_SKIN_RING3_2026-12-26.md)。

> 本轮范围：把 64 位桌面 shell（compositor、窗口管理、Dock、应用启动器）从内核 `hpdesk` 迁到 ring3 用户态 `/bin/udesk64.elf`，在 QEMU SMP2 下实测交互并修复阻塞问题。
> **范围边界**：默认构建的 `DESK_DEFAULT` 仍为 `hpdesk`，默认发布桌面尚未切换；K2.1（后台服务泵）与 K2.2（hpdesk 应用对齐）完成前不把“桌面已完全迁出内核”写成已完成，阻塞登记为 `OPEN-DESK-K2-01`。

## 结论

K2.0 用户态桌面 shell 已在测试构建 `DESK_DEFAULT=udesk` 下跑通：空桌面、Dock 启动应用、双窗口、标题栏拖拽、按钮点击、标题栏关闭、键盘输入全部实测通过；`gate64.py --mode desktop --smp 2` 判定 `GATE64-DESKTOP smp=2: PASS`。同时修复了三个会阻塞桌面可用性的问题：桌面主循环被 fork 子进程抢占饿死、单线程应用 `SYS_SLEEP` 退化为忙等、关闭窗口泄漏 SHM 段（重复 8 次耗尽段表）。

## 实现内容

- `user/apps/desk_shell/desk_shell.c`（新增）：ring3 桌面 shell，作为唯一 framebuffer 前台 owner，通过 `SYS_FB_DESC`/`SYS_FB_ACQUIRE`/`SYS_FB_FLIP`/`SYS_FB_RELEASE` 合成画面；渐变桌面、顶栏、窗口标题栏、关闭按钮、Dock、光标。最多 6 个窗口，支持 z-order 抬升与标题栏拖拽；键鼠事件只发给最上层窗口；`HDESK_MSG_CONNECT/COMMIT/CLOSE` 管理应用共享帧缓冲；空桌面 ESC 退出；Dock 三按钮 `CALC`（`/bin/calculator_gui.elf`）、`HELLO`（`/bin/hello-gui.elf`）、`EXIT`。启动器在 `FB_ACQUIRE` 之前 `fork` 出来，不继承 LFB 映射；启动器用非阻塞读 + `waitpid(-1, ..., WNOHANG)` 周期回收子进程，避免反复开关窗口累积僵尸。
- `user/Makefile`：`udesk64.elf` 改由 `desk_shell.o` + `libhepuui.a` 链接；旧 32 位演示目标改名 `udesk-demo64.elf`，不再作为 `/bin/udesk64.elf`。
- `tools/make_single_img64.sh`：64 位镜像注入 `/bin/udesk64.elf` 时一并注入 `/bin/calculator_gui.elf`、`/bin/hello-gui.elf`（Dock 启动依赖）。
- `kernel/include/syscall.h`：新增 `SYS_SHM_RELEASE 260`，`SYS_MAX` 261；同步 `syscall64_full.c` 的 `SYSCALL_SHM_RELEASE` 别名与调用表项、`syscall_num_check.h` 唯一性清单。

## 本轮定位并修复的问题

1. **桌面主循环被饿死（BSP idle 上下文被 fork 子进程抢占）**：现象：点击 Dock 启动计算器后，桌面主循环约 8.5 秒停摆，直到应用等待 WELCOME 超时才恢复。根因：K2 桌面运行在 BSP(CPU0) idle 上下文，`desk_udesk_exec_active()` 为真；AP 上的启动器 `fork` 应用时，`process64_enqueue_pid()` 负载均衡把子进程放到 CPU0，抢占了不在 ready queue 的 idle 上下文，调度器不会在应用运行期间切回桌面。修复：`kernel/arch/x86_64/process64_full.c` 的 `process64_enqueue_pid()` 在桌面会话期间跳过 CPU0 候选。修复后点击启动约 2 秒（QEMU TCG）完成 CONNECT/SHM attach/WELCOME/首帧 commit。
2. **单线程应用 `SYS_SLEEP` 退化为忙等**：现象：hello-gui 退出统计 `ticks≈79361`（约 0.15ms/次，而非 10ms 睡眠），连接偶发超时。根因：`uthread_has_runnable_sibling()` 把当前进程自己的主线程槽误判为可运行兄弟，`sys_sleep` 直接返回 0。修复：`kernel/arch/x86_64/uthread64.c` 统计 owner 名下 `used` 线程数，`owned <= 1` 直接返回 0；修复后单线程应用睡眠按 tick 工作。
3. **SHM 段泄漏导致开关窗口 8 次后耗尽段表**：背景：`shm64` 只有 8 段、每段最多 512 页、最多 16 个 mapper；桌面是 owner，关闭窗口此前只移除窗口表，不解除桌面映射；`shm64_release_pid(app_pid)` 只摘应用 mapper，段永久残留。修复：`shm64_seg_t` 增加每 mapper 的 `vas[]` 记录；新增 `shm64_detach(id, pid)` 按当前页表解除映射、移除 mapper、清 owner，owner 为 0 且无 mapper 时销毁物理页并打印 `[SHM64] detach-destroy`；`shm64_release_pid()` 同步维护 `vas[]` 并保留 `[SHM64] release` 日志；`desk_shell.c` 的 `remove_win()` 与 attach 失败路径调用 `SYS_SHM_RELEASE`。验证：连续开关 HELLO 窗口 10 次，段编号 1..0xA 依次创建，每次都出现 `detach-destroy` 或 `release` 回收日志，无段表耗尽；内核段表仅 8 槽仍可重复使用。

## 验证结果

| 验证项 | 结果 | 证据 |
|---|---|---|
| `DESK_DEFAULT=udesk` SMP2 桌面门禁 | `GATE64-DESKTOP smp=2: PASS` | `evidence-k2-userspace-desktop-2026-12-25/gate64_desktop_smp2_udesk.txt`、`serial_gate64_udesk_smp2.log` |
| 完整交互流程（空桌面 → CALC → HELLO → 拖拽 → CLICK → 关闭 → 键盘 7） | 全部通过；`CLOSE app_pid=104 win=2 frames=2 remaining=1`；`[SHM64] detach-destroy id=0x2 pid=0x64 pages=0x73` | `k2_full_summary.txt`、`serial_k2_full.log`、`01..07-*.png` |
| 连续开关 HELLO 窗口 10 次（超过 8 段上限） | 10/10 ready + 回收；段号 `1..0xA` 全部释放 | `k2_cycle10_summary.txt`、`serial_k2_cycle10.log` |
| 默认构建恢复 `DESK_DEFAULT=hpdesk` 后引导布局 | `kernel=1428832/1441792 bytes (99.10%), margin=12960` | `python3 tools/check_boot_layout.py` |
| 默认构建 `hpdesk` 桌面 SMP2 门禁 | `GATE64-DESKTOP smp=2: PASS` | `gate64_desktop_smp2_default_hpdesk.txt`、`serial_gate64_default_hpdesk_smp2.log` |
| 默认构建 shell SMP2 门禁 | `GATE64-SHELL smp=2: PASS` | `gate64_shell_smp2_default_hpdesk.txt`、`serial_gate64_shell_smp2.log` |

## 未完成与边界

1. **默认桌面尚未切换（`OPEN-DESK-K2-01`，P1；`hpdesk` 冻结为过渡期旧默认桌面，不再加功能）**：`kernel/shared/desktop/desk_udesk.c` 通过 `hepu_exec("/bin/udesk64.elf")` 同步阻塞运行用户桌面；运行期间 `desktop64_run()` 的 `net64_poll()`、`dhcp64_poll()`、`services_monitor_poll()`、`logd` 与 `ggui64_running/heartbeat` 泵不执行。直接切默认会停掉后台服务，需先完成 K2.1 后台服务泵/非阻塞会话调度。
2. **应用对齐（K2.2）**：当前 Dock 只有计算器与 hello-gui 两个测试应用，尚未接入原 `hpdesk` 的文件管理器、任务管理器、设置、浏览器、终端等应用；窗口仅支持关闭/拖拽/z-order，尚无最小化、最大化、任务栏、多桌面。
3. **启动器模型**：每次启动在启动器下 `fork` 一个子进程并 `execve` 应用，已用非阻塞读 + WNOHANG 回收；尚未改为直接由桌面 `fork` 且不持有 LFB 的其他进程模型。
4. **内核体积**：本轮后 64 位内核 99.10%，余量 12,960 B；后续 K2.1 涉及内核侧服务泵改造前需同步评估 `OPEN-BOOT-MARGIN-01`。

## 双轨约束与退出条件（2026-12-25 历史记录，已被 2026-12-26 纠偏取代）

K2.0 后代码里同时存在 `hpdesk` 与 `desk_shell`，这是迁移期双轨过渡，不是目标形态，也不维护两个桌面产品。启动故障回退是 80×25 保护模式文本屏/降级屏，与桌面迁移无关，`hpdesk` 不是故障回退：

- ~~`desk_shell` 是唯一目标桌面；`hpdesk` 冻结为过渡期旧默认桌面，只修严重阻塞缺陷，不新增功能、不扩 UI/设置。~~（历史记录；2026-12-26 纠偏后改为：hpdesk 为正统外观/能力基线，保留参考实现，逐项迁入 ring3 统一桌面。）
- K2.2 只迁移 `hpdesk` 已有应用与能力，不在两边复制平行实现；新需求只落 `desk_shell` 或延后。
- 切换默认条件：K2.1 后台服务泵/非阻塞会话 + udesk 下网络/日志回归证据；K2.2 应用对齐；`DESK_DEFAULT=udesk` 完整 `gate64` 与默认桌面回归通过。
- 退役条件：切换默认后一轮稳定回归且无依赖旧默认桌面的场景，即从默认路径退役 `hpdesk`（移除或仅留显式历史构建开关），关闭 `OPEN-DESK-K2-01`，结束双轨维护。

## 证据与复现

- 证据目录：`docs/status/evidence-k2-userspace-desktop-2026-12-25/`（7 张 QEMU 截图、完整交互串口、10 次开关串口、门禁串口与输出）。
- 构建（测试态）：`touch kernel/shared/desktop/desk_runtime.c && make -C kernel/arch/x86_64 -j4 DESK_DEFAULT=udesk`；`make -C user -j4`；`HEPU_IMG=/tmp/k2.img bash tools/make_single_img64.sh`。
- 门禁：`python3 tools/regress/gate64.py --mode desktop --smp 2 --img /tmp/k2.img --workdir /tmp/k2gate`。
- 交互脚本：`/tmp/k2_full.py`（完整流程）、`/tmp/k2_cycle.py`（连续开关 10 次）。
- 恢复默认：`touch kernel/shared/desktop/desk_runtime.c && make -C kernel/arch/x86_64 -j4`（`make` 不追踪 `DESK_DEFAULT` 宏变化，切换默认值必须先 touch `desk_runtime.c`）。

## 后续优先级

1. **K2.1（P1）**：为非阻塞用户桌面会话补后台服务泵/调度，使 `net64_poll`、`dhcp64_poll`、`services_monitor_poll`、`logd`、`ggui64_running/heartbeat` 在用户桌面运行期间持续工作；补 `udesk` 模式下的网络/日志回归证据。
2. **K2.2（P1）**：把 `hpdesk` 应用逐个接到 `desk_shell`（文件管理器、任务管理器、设置、浏览器、终端等），补齐窗口最小化/最大化/任务栏等基础窗口操作。
3. K2.1/K2.2 都通过后，再切默认 `DESK_DEFAULT=udesk`，跑完整 `gate64` 与默认桌面回归后关闭 `OPEN-DESK-K2-01`；稳定回归后退役 `hpdesk` 默认路径，结束双轨；之后回到 `OPEN-UP-UTHREAD-01` / `OPEN-DIST-01` 等既有队列。
