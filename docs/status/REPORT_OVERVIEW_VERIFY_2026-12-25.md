---
title: "《赫普OS-报告总览》核验（2026-12-25）"
status: completed
updated: 2026-12-25
owner: status
---
# 《赫普OS-报告总览》核验（2026-12-25）

> 核验基准：仓库 `main` HEAD `0a8bef7`（2026-12-25 16:00 +0800，P4-A 已提交推送）。
> 被核验文档：外部快照《赫普OS-报告总览》，自称基于 `73ab7b8b`（2026-12-25 09:38）。
> 方法：逐条对照源码、`docs/` 状态文档、`dist/v0.69.3/` 产物镜像与 `git` 历史；外部实测且本仓无对应证据的条目单列为“未复核”，不写入当前事实。

## 结论

报告的核心定性判断大多成立：赫普OS 不是套壳 Linux（引导、内核、ext2、TCP/TLS、调度与桌面主体自研，Linux ELF 走 ABI 兼容层直接执行）；桌面主体仍在 ring0；默认发布镜像确实没有打包用户态图形栈；`sys_ioctl` 对 `FIOCLEX/FIONCLEX` 的缺失和未知 ioctl 统一 `ENOSYS` 是真实源码缺口。

但报告的状态快照已经过期，且至少一处技术判断错误：它把 Stage2 超限说成“静默不读、伪装成分页崩溃”，实际打包脚本已用 `check_boot_layout.py` 硬拒绝；它列的“当前开放问题 16 条、C5 刚开工、C6 被 `OPEN-C2-11` 挡着”已被后续提交推翻。报告里的启动毫秒数、twm 多窗口、Ren'Py 静默挂死、告警/横切/共享编译占比等属外部实验数据，本仓未复核，不能当作仓库现状引用。

本次把三件真实且尚未登记的事补进 `OPEN_BUGS.md` 与路线：`OPEN-DIST-01`（默认发布镜像缺用户态图形栈 + G0b 镜像脚本未写）、`OPEN-IOCTL-01`（`FIOCLEX/FIONCLEX` 缺失、未知 ioctl 默认 `ENOSYS`）、`OPEN-BOOT-MARGIN-01`（内核镜像余量 0.97% 的结构风险；硬护栏已存在）。新路线见 [ROUTE_AND_PRIORITIES_2026-12-25.md](../planning/ROUTE_AND_PRIORITIES_2026-12-25.md)。

## 逐项核验

| 报告条目 | 结论 | 当前仓库事实与证据 |
|---|---|---|
| 基线 `73ab7b8b`，C5 刚开工，C6 被 `OPEN-C2-11` 挡着 | **已过期** | `73ab7b8` 后已有 `65ba6cd`（C6 收口、修 SMP2 门禁与 kunit 落盘）、`ae0c4c1`（P4 评估）、`0a8bef7`（P4-A）。C3/C4/C5/C6 均已完成；`OPEN-C2-11` 已在 `65ba6cd` 关闭，完整 `tools/gate.sh` 为 `GATE: PASS`（见 [C6 状态](C6_SYSTEM_IFACES_2026-12-25.md)）。 |
| 开放问题 16 条（C2 收尾 2、C3/C4 6、C6 2 等） | **数量与清单均已过期** | 现有 23 项，本次新增 3 项后共 26 项（另有网络栈 5 条已知边界未编号）：`OPEN-C6-01/02`、`OPEN-UP-UTHREAD-01`、`OPEN-P4A-01`、`OPEN-C3-01`、`OPEN-C4-01`~`06`、`OPEN-INT80-02`、`OPEN-UT-BLOCK-01`、`OPEN-SMP4-01`、`OPEN-EXEC-02`、`OPEN-FUTEX-01/02`、`OPEN-32-MAPPHYS-01`、`OPEN-FS-STAT-TRAVERSE`、`OPEN-FB-01/02/03`、`OPEN-IN-03`，加 `OPEN-DIST-01`、`OPEN-IOCTL-01`、`OPEN-BOOT-MARGIN-01`。报告列的 `OPEN-C2-07/08/09/10/11`、`OPEN-M2-04`、`OPEN-M2-08-02` 均已关闭，不再计入。 |
| 引导布局 97.28% / 余 39,200 B；超限时 Stage2 静默不读、伪装成分页崩溃；建议加 <5% 告警 | **数字过期，机制判断错误** | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin`：`kernel=1427872/1441792 bytes (99.03%), margin=13920`；`tools/boot_layout.env` 仍为 `KERNEL64_LOAD_BLOCKS=44`、`KERNEL64_MAX_BYTES=1441792`。`tools/make_single_img64.sh:129` 与 `tools/make_hybrid_img.sh:102` 均在打包前调用 `check_boot_layout.py`，失败即 `exit 1`，不是静默截断；报告建议的余量告警已被更硬的打包护栏覆盖。**但余量 <1% 是真实结构风险**，登记 `OPEN-BOOT-MARGIN-01`。 |
| 代码量：kernel `.c` 662/321,971；`.h` 415/168,807；全仓 C 975/403,686；汇编 12,974；Rust 4,210；`copy_from_user` 112；64 位 syscall 142 | **口径相同但数字已漂移** | 当前：kernel `.c` 665/327,578；kernel `.h` 418/168,904；全仓 C（排除 build/dist/.git）994/409,810；汇编 13,059 行；Rust 15 文件/4,195 行；`copy_from_user(` 在 `kernel/arch/x86_64` + `kernel/shared` 为 127；64 位 `syscall_table` 初始项 143。 |
| 告警 36 条全是 unused、横切 5.0 处、85% 静默、编译期保护 0、32/64 共编 48 个 `.c`（7.2%） | **未复核** | 属外部静态实验快照，本轮未重跑其口径；其中行数与共享编译数会随提交变化，不能作为当前事实。 |
| 桌面设计六层、代码只有两层；桌面主体跑在 ring0；`hpdesk` 13,750 行 | **成立（行数略旧）** | `kernel/arch/x86_64/desktop64.c` 614 行；`kernel/shared/desktop/hpdesk.c` 当前 14,262 行；`kernel/kernel_main_64.c:1744` 调用 `desktop64_run()`，默认内核桌面路径确实仍在 ring0。用户态 `udesk64` 与 K0/K1 骨架存在，但尚未替换默认桌面会话。桌面迁出内核保留为 P3 架构项。 |
| “微内核只是定位，对外仍写 microkernel” | **部分成立** | 当前 `README.md` 与顶层文档未检出 microkernel/微内核宣传；但 32 位内核旧注释/字符串仍有“微内核/microkernel”残留，历史串口日志也保留该词。当前对外定位应以 README 的“自研内核/图形桌面/兼容层”表述为准。 |
| 架构：引导→内核→ext2→TCP/TLS→桌面自研；Linux ELF 原生执行，不是套壳 Linux | **成立** | 与源码及既有状态文档一致；Linux 用户态通过 ABI 兼容层直接执行 x86-64 指令，不依赖宿主 Linux 或指令翻译器。 |
| 公开 Release 镜像零图形栈，下载者跑不了 CS 1.6；Ren'Py+软 GL+Xorg 约 231MB，大于分区空闲 | **基本成立（需限定措辞）** | 对 `dist/v0.69.3/hepu64_single.img` 的 ext2 分区（起始 LBA13000，224MB）实查：`/usr` 只有 `share`，`/usr/bin` 无 `Xorg`，`/lib` 无 Mesa/GLVND，`/bin` 无 `xash3d`/`dillo`；可用块 50,699×4KB = 198MB。**限定**：缺的是用户态 Xorg/Mesa/llvmpipe/32 位运行库与游戏资源，不是内核没有图形/桌面能力；默认 256MB 镜像是试用/安装介质，完整图形栈原由 G0b 独立 3GB 镜像承担，但 `tools/make_xash_img64.sh` 至今不存在，`hepkg` 也还不能装运行时依赖包。登记 `OPEN-DIST-01`。报告给的“发行形态三选一”与既有 G0b 独立镜像方向一致，采用独立镜像，不把 231MB 硬塞进默认 224MB 分区。 |
| `sys_ioctl` 对 `FIOCLEX` 返回 ENOSYS，未知 ioctl 兜底不是 ENOTTY | **成立（源码确认）** | `kernel/arch/x86_64/syscall64_full.c:2566` 在 `sys_ioctl()` 末尾直接 `return HEPU_ENOSYS`；全仓无 `FIOCLEX(0x5451)`/`FIONCLEX(0x5450)` 处理；`FIONBIO(0x5421)` 在 `:2527` 已实现；`F_GETFD/F_SETFD` 与 `FD_CLOEXEC` 在 `:3273` 起已支持。报告引用的 Ren'Py 探针 `ret=-38`（`a=3 b=21585=0x5451`）与该缺口吻合，但 Ren'Py 实跑本仓未复现。登记 `OPEN-IOCTL-01`；未改动源码。 |
| `v0.69.3` 已出 dist 但未打 tag，发布卡在真机复测约 11 天 | **部分成立** | `git tag` 只有 `v0.69.0`、`v0.69.1`，确无 `v0.69.3`；`dist/v0.69.3/manifest.json` 存在（version `0.69.3`，commit `96bb924b`，构建于 2026-12-13 18:11，legacy gate 10/10、UEFI 3/3）。`ROADMAP.md:53` 列的发布条件是“真机复测、左侧栏/鼠标/流畅度收口后 tag/Release”，不只“卡真机 11 天”。 |
| 启动 1,217ms / 2,432ms、Alpine 45,293ms；twm 多窗口；Ren'Py 6 行 patch 后挂死 240s；dbus 相关数字；`hepu-service` 第二仓库 | **未复核** | 属外部实测或本仓不存在的对象：仓内无 twm/Ren'Py 实现或日志，`hepu-service` 本地未核查，启动耗时未在本轮同条件复测。不得把这些数字写进本仓现状或发布材料。 |
| 缺失项：`inotify_init`、`timerfd_create`、`signalfd4`、`memfd_create`、`F_SETLK/F_SETLKW`、`drmMode` | **源码搜索成立** | 在 `kernel/arch/x86_64`、`kernel/include`、`user/apps` 搜索仍为 0；`flock` 仅 `int80_32.c` 弱实现。属于 Linux 桌面地基的能力边界，按需求排期，不在本轮新登记为单项 bug。 |

## 对路线的影响（摘要）

1. **先做**：`OPEN-UP-UTHREAD-01`（门禁可信度）→ `OPEN-DIST-01` 的 G0b 可复现桌面/游戏镜像（交付可用性，默认最小镜像不膨胀）→ P3-2 未跑的两组 A/B（宿主已空闲，趁窗口收掉）。`OPEN-IOCTL-01` 很小，可与前两项穿插做。
2. **再做**：P1 正确性项 `OPEN-C4-05`、`OPEN-C4-01`、`OPEN-32-MAPPHYS-01`，以及 `OPEN-BOOT-MARGIN-01`（大改内核前先处理余量）；随后 P2 兼容边界（`OPEN-C6-01`、`OPEN-P4A-01`、`OPEN-C3-01`、`OPEN-FS-STAT-TRAVERSE`、futex/INT80/SMP4/FB/IN 等）。
3. **长期结构**：桌面从 ring0 迁出（继续 K0/K1 用户态桌面）；KVM/真机门禁与发布收口；GPU/DRM 继续条件触发，不在 TCG 环境硬上。

## 证据与复现

- 引导布局：`python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` → 1,427,872 / 1,441,792 字节，99.03%，余量 13,920 B。
- 发布镜像：`dist/v0.69.3/manifest.json`；从 `dist/v0.69.3/hepu64_single.img` 偏移 6,656,000（LBA13000）抽出 ext2 分区后用 `dumpe2fs -h`、`debugfs -R 'ls -l /usr'` 等核对：224MB 分区、空闲 50,699 块（4KB/块，约 198MB），`/usr` 仅 `share`，无 Xorg 与图形库。
- ioctl：`kernel/arch/x86_64/syscall64_full.c:2344` 起 `sys_ioctl()`，`:2527` 为 `FIONBIO`，`:2566` 为兜底 `return HEPU_ENOSYS`；`:3273` 起为 `F_GETFD/F_SETFD`。
- 桌面：`kernel/kernel_main_64.c:1744`；`kernel/shared/desktop/hpdesk.c` 行数 14,262；`kernel/arch/x86_64/desktop64.c` 614 行。
- git：`git log --oneline 73ab7b8b..HEAD` 为 `65ba6cd`、`ae0c4c1`、`0a8bef7`；`git tag -l` 无 `v0.69.3`。

## 不纳入本仓事实的外部说法

- 启动毫秒数、twm 多窗口、Ren'Py 静默挂死及补丁行数、dbus 缺项数量、`hepu-service` 仓库状态、告警/横切/共享编译占比。以上如需引用，应重新在本仓/相同环境复测并另附证据。