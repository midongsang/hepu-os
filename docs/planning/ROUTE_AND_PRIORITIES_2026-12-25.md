---
title: "赫普OS 路线与优先级（2026-12-25，K2 桌面迁移优先）"
status: active
sys_version: 0.69.1
updated: 2026-12-25
owner: planning
based_on: a95ea9f
supersedes: NEXT_ROUTE_2026-12-20.md（仅作为当日记录保留）
---
# 赫普OS 路线与优先级（2026-12-25，K2 桌面迁移优先）

> 依据：[《赫普OS-报告总览》核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md)（基准 `0a8bef7`）与 [K2.0 用户态桌面状态](../status/K2_USERSPACE_DESKTOP_2026-12-25.md)（基准 `a95ea9f` + 本轮改动）。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源；用户已明确“先迁移桌面”，K2.0 用户态桌面 shell 已实测通过，当前最高优先是 K2.1/K2.2 收口并切换默认桌面；报告核验后的其余队列顺延。本文不替代 ROADMAP 的条目与状态。
> 原则不变：不把赫普OS 做成任何一个已知操作系统的复刻；自研内核、驱动、桌面与 ABI 兼容层的边界不混淆；对外材料只写有本仓证据的事实。

## 优先级总览

| 级别 | 顺序 | 项目 | 类型 | 为什么先做 | 完成标志 |
|---|---|---|---|---|---|
| **P1** | 1 | **K2 桌面从 ring0 迁出（K2.0 ✅，K2.1/K2.2 进行中，`OPEN-DESK-K2-01`）** | 架构 | 用户明确“先迁移桌面”。K2.0 ring3 `/bin/udesk64.elf` 已在 `DESK_DEFAULT=udesk` 测试构建跑通（桌面门禁 PASS、双窗口/拖拽/CLICK/关闭/键盘/连续开关 10 次），但默认仍 `hpdesk`：`desk_udesk.c` 同步 `hepu_exec` 会停掉 `net64_poll`/`dhcp64_poll`/`services_monitor_poll`/`logd`/heartbeat 泵，且 Dock 只有计算器/hello-gui | K2.1 后台服务泵/非阻塞会话完成并补 udesk 下网络/日志回归；K2.2 接入 hpdesk 文件管理器/任务管理器/设置/浏览器/终端等应用并补窗口基础操作；切默认 `DESK_DEFAULT=udesk`，完整 `gate64` + 默认桌面回归通过，关闭 `OPEN-DESK-K2-01`；未切换前不写成“桌面已完全迁出” |
| **P1** | 2 | `OPEN-UP-UTHREAD-01` | 门禁可信度 | UP `shell-smp1` 在 `m1_smp_spin_multi` 偶发 `#PF`（新内核 7 次 UP 3 PASS/4 FAIL；旧内核对照也 1/5 同签名失败），不解决就无法用 UP 门禁证明后续改动；K2 之后回到本项 | `shell-smp1` 连续 10/10 PASS（或明确隔离并给出等价替代门禁），`gate64.sh` 连续 2 轮全 PASS，证据归档 |
| **P1** | 3 | `OPEN-DIST-01`（G0b） | 交付可用性 | `v0.69.3` 默认镜像无 Xorg/Mesa/32 位运行库与游戏资源，README 宣称的图形/游戏能力从下载镜像跑不起来；G0b 脚本 `tools/make_xash_img64.sh` 至今未写；默认 224MB 分区空闲仅 198MB，不能靠塞包解决 | 新增 `tools/make_xash_img64.sh`：从仓库可复现构建独立桌面/游戏镜像（默认最小镜像不膨胀），含 Xorg、Mesa/llvmpipe、32 位 glibc+SDL、Dillo（若已具备）、`hepkg`、游戏运行脚本；版权游戏资源只从本地缓存注入并校验；QEMU 验收 Xorg/`glxgears`/桌面启动；README/下载页明确“最小试用镜像”与“完整桌面/游戏镜像” |
| **P1** | 4 | P3-2 未跑 A/B | 性能 | 只剩 `ShadowFB=false`、`640×480` 各 2 轮 gameplay A/B；2026-12-25 因宿主 CPU 争用未取得数据，核查时宿主已空闲（2s 内 `run_delay_usec` 仅增约 8ms） | 同镜像、LP=2 各 2 轮数据齐全；给出采用或回退结论，写入 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) |
| **P1/P2** | 5 | `OPEN-IOCTL-01` | Linux 兼容小修 | 源码确认无 `FIOCLEX/FIONCLEX`、未知 ioctl 统一 `ENOSYS`；第三方运行时在 `FIOCLEX` 上拿到 `-38` 会误判；改动小、可穿插做 | `sys_ioctl` 支持 `FIOCLEX/FIONCLEX`（复用 `FD_CLOEXEC`），未知 ioctl 返回 `-ENOTTY`；64/32 位探针通过；Xorg/SDL 回归通过；外部 Ren'Py 若环境可用补验 |
| **P2** | 6 | `OPEN-C4-05`、`OPEN-C4-01`、`OPEN-32-MAPPHYS-01` | 正确性 P1 尾项 | 写/截断与 `MAP_SHARED` 一致性、单次 1GB `mmap` 的 VA 窗口、32 位遗留 `MAP_PHYS` 内核闸门，是文件/内存语义的真实边界 | 修复并补探针或门禁；不把未支持项写成已支持 |
| **P2** | 7 | `OPEN-BOOT-MARGIN-01` | 结构余量 | 64 位内核 1,428,832 / 1,441,792 B（99.10%，余 12,960 B，K2.0 后）；打包已有 `check_boot_layout.py` 硬拒绝，不是静默截断，但下一次较大内核改动就可能撞上限 | 在 K2.1 或下一项大改前处理：减小体积或扩 Stage2 加载块数并同步 `boot_layout.env`/Stage2/审计；保持“<5% 提示、超限拒绝”硬规则 |
| **P2** | 8 | 其余正确性/兼容边界 | 稳态 | `OPEN-C6-01` `/proc/self/maps` 主程序+ld.so；`OPEN-P4A-01` 模式扩容失败回滚；`OPEN-C3-01` 根 fs 替换带音频 SDL1.2；`OPEN-FS-STAT-TRAVERSE`；`OPEN-FUTEX-01/02`；`OPEN-INT80-02`；`OPEN-C6-02`；`OPEN-C4-02/03/04/06`；`OPEN-EXEC-02`；`OPEN-SMP4-01`；`OPEN-UT-BLOCK-01`；`OPEN-FB-01/02/03`；`OPEN-IN-03` | 逐项按 `OPEN_BUGS.md` 的验收与优先级推进，不与 P1 抢窗口 |
| **P2** | 9 | 网络栈已知边界 | 兼容/安全 | IPv6、DHCPv6、AAAA、TLS 1.3 等未实现项在 `OPEN_BUGS.md` 以“已知边界”列出，未逐条编号 | 按实际需求拉项，先补网络门禁再实现，不一次性铺开 |
| **P3** | 10 | R0 发布收口 + M0 真机/KVM 门禁 | 发布/长期 | `v0.69.3` 无 tag，`dist/v0.69.3` 存在；ROADMAP 仍要求真机复测、左侧栏/鼠标/流畅度收口；KVM 本机不可用，真机基线未跑 | 条件满足后打 `v0.69.3` tag/Release；M0 KVM/真机 10 次门禁有真实记录，不用 TCG 数字冒充真机性能 |
| **条件触发** | 11 | P4-B/C GPU/DRM | 远期 | 当前 QEMU TCG 无 KVM、无 `/dev/dri`、无 virglrenderer；P4 评估已结论“暂不实现”，P4-A 后台缓冲回收已完成 | 有 KVM/真机 GPU 或带 virgl 的 QEMU 时，按 P4-B/C 分 2D/3D 重启 |

## K2 双轨约束（过渡态，不是两个桌面产品）

K2.0 之后代码里存在 ring0 `hpdesk` 与 ring3 `desk_shell` 两套桌面实现，这是迁移期的双轨过渡，不是长期架构，也不允许演变成维护两个桌面。注意：**启动故障回退是 80×25 保护模式文本屏/降级屏，与桌面迁移无关；`hpdesk` 不是故障回退。**

- **唯一目标桌面是 ring3 `desk_shell`**：`/bin/udesk64.elf` 是最终桌面；`hpdesk` 是切换前保留的过渡期旧默认桌面，不新增功能、不扩 UI 与设置项，只允许修复会阻塞默认启动或正常使用的严重缺陷。
- **不复制功能**：K2.2 只把 `hpdesk` 已有应用与能力迁到 `desk_shell`，不在两边各做一套平行实现；出现新需求直接落在 `desk_shell`（或先延后），不回填 `hpdesk`。
- **切换条件**：K2.1 后台服务泵/非阻塞会话完成并有 udesk 下网络/日志回归证据；K2.2 应用对齐完成；`DESK_DEFAULT=udesk` 下完整 `gate64` 与默认桌面回归通过。满足后才切默认并关闭 `OPEN-DESK-K2-01`。
- **退役条件**：切换默认后完成一轮稳定回归且确认没有依赖 `hpdesk` 旧默认桌面的场景，即把 `hpdesk` 从默认路径退役（移除或只保留显式历史构建开关），并同步删除双轨口径；不得让两套桌面长期并行维护。
- **文档口径**：未切换前写“ring3 shell 已跑通、默认仍为过渡期旧桌面 hpdesk”；切换后写“默认桌面为用户态 desk_shell”；退役前不把“双桌面”说成目标架构。

## 本轮直接决定

1. **先收 K2 桌面迁移**：K2.0 已完成并留证据（`GATE64-DESKTOP smp=2: PASS`、完整交互与连续开关 10 次；默认 `hpdesk` 回归通过）。下一步按 `OPEN-DESK-K2-01` 做 K2.1 后台服务泵/非阻塞会话与 K2.2 应用接入，再切默认 `DESK_DEFAULT=udesk`；未切换前绝不把“桌面已完全迁出内核”写成已完成。
2. **K2 之后修 `OPEN-UP-UTHREAD-01`**：它是 P1 中唯一影响门禁可信度的偶发失败；先定位（UP `m1_smp_spin_multi` 调度/用户栈/共享页表竞态），修完用 10 次 UP + 2 次 `gate64.sh` 收口；修不动就明确隔离并记录替代门禁，不能静默跳过。
3. **紧接着补交付缺口 `OPEN-DIST-01`**：核验确认下载镜像跑不了 README 宣称的 Xorg/GLX/游戏不是内核缺图形能力，而是默认镜像只带试用/安装所需文件、G0b 独立镜像脚本没落地。走独立镜像，不把默认 224MB 分区塞满；同时把 `hepkg` 运行时依赖包（HUG3/I3）留在安装路线里逐步补齐。默认最小镜像与完整桌面/游戏镜像在 README/下载页必须一眼分清。
4. **窗口期收掉 P3-2**：宿主当前已空闲，跑完 `ShadowFB=false` 与 `640×480` 各 2 轮；如数据不支持就保持现配置，不为了“有结论”改默认。
5. **`OPEN-IOCTL-01` 穿插修**：它是源码已确认的小缺口，优先做 `FIOCLEX/FIONCLEX` 与未知 ioctl 返回 `-ENOTTY`，同时检查旧探针是否依赖 `ENOSYS`，避免修一处坏一处。
6. **大改内核前处理 `OPEN-BOOT-MARGIN-01`**：当前余量 12,960 B（99.10%），虽然打包会硬拒绝超限、不存在报告所说的静默截断，但余量不足 1% 会卡住下一项内核改动；K2.1 涉及内核侧服务泵改造前先评估减体积或扩 Stage2 块数。
7. **发布与真机/GPU 保持条件触发**：`v0.69.3` 的 tag 等真机复测和桌面收口，不用 dist 存在代替发布；GPU/DRM 继续等 KVM/真机 GPU 或 virgl，不在 TCG 上硬做。

## 明确不做

- 不把 Xorg/Mesa/32 位运行库/3GB 游戏资源硬塞进默认 256MB 试用镜像（分区仅 224MB，空闲 198MB，实际装不下）。
- 不按报告中已过期的 C2 开放项和新数字排期；不把外部未复核的启动耗时、twm、Ren'Py 挂死、告警/共享编译占比当作本仓事实。
- 不把“内核有自研桌面/fbdev/图形能力”和“发布镜像带用户态 Xorg/Mesa 图形栈”混为一谈；前者已有，后者在 G0b 镜像/`hepkg` 运行时补齐前没有。
- 不动 32/64 位内核合并（未授权）。
- 不把未完成项写成已完成；每个修复都要有探针/门禁/截图证据并同步 `OPEN_BUGS.md`、`ROADMAP.md` 与状态文档后再提交。

## 关联文档

- [ROADMAP.md](ROADMAP.md)（唯一优先级来源）
- [CAPABILITY_ROADMAP_2026-12-22.md](CAPABILITY_ROADMAP_2026-12-22.md)（P1–P4 能力与性能）
- [OPEN_BUGS.md](../status/OPEN_BUGS.md)（全部开放项）
- [K2.0 用户态桌面状态](../status/K2_USERSPACE_DESKTOP_2026-12-25.md)
- [报告核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md)
- [XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md](XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md)（G0b）
- [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)（hepkg）
- [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md)
- [P4 评估](P4_GPU_DRM_EVAL_2026-12-25.md)