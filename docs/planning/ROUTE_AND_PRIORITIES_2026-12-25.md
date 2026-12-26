---
title: "赫普OS 路线与优先级（2026-12-25，K2 桌面迁移优先）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: planning
based_on: a95ea9f
supersedes: NEXT_ROUTE_2026-12-20.md（仅作为当日记录保留）
---
# 赫普OS 路线与优先级（2026-12-25，K2 桌面迁移优先）

> **2026-12-26 纠偏**：用户确认 `hpdesk` 是正统桌面外观与能力基线；本文原“`hpdesk` 冻结/待源码退役”决策已被取代，当前口径见 [桌面外观迁入与 hpdesk 正统基线路线](DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 与 [外观首版状态](../status/HPDESK_SKIN_RING3_2026-12-26.md)。`desk_shell` 仍是 ring3 唯一实现载体，但不再把 `hpdesk` 当待删除旧实现；历史记录保留在下方。
>
> 依据：[《赫普OS-报告总览》核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md)、[K2 默认桌面收口状态](../status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md)（2026-12-25）。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源；K2 桌面迁移已完成并切默认（默认 64 位桌面 = ring3 `desk_shell`，失败/退出回退文本控制台 + shell），`OPEN-DESK-K2-01`/`OPEN-EXEC-STACK-01`/`OPEN-BOOT-MARGIN-01` 已关闭；当前最高优先回到 `OPEN-UP-UTHREAD-01`。本文不替代 ROADMAP 的条目与状态。
> 原则不变：不把赫普OS 做成任何一个已知操作系统的复刻；自研内核、驱动、桌面与 ABI 兼容层的边界不混淆；对外材料只写有本仓证据的事实。

## 优先级总览

| 级别 | 顺序 | 项目 | 类型 | 为什么先做 | 完成标志 |
|---|---|---|---|---|---|
| **已完成** | — | **K2 桌面从 ring0 迁出（✅ 2026-12-25，`OPEN-DESK-K2-01` 关闭）** | 架构 | 默认 64 位桌面已切到 ring3 `desk_shell`（`/bin/udesk64.elf`，`DESK_DEFAULT ?= udesk`）；`hpdesk` 不再默认/回退；桌面失败/退出回退 80×25 帧缓冲文本控制台 + 内核 shell。K2.1 后台泵与 K2.2 7 项 Dock 应用（TERM/FILES/TASKS/SET/NOTES/CALC/EXIT）、拖拽/最小化/最大化/还原/任务栏恢复/关闭/三主题完成；修复 `OPEN-EXEC-STACK-01`（shell 门禁 `service status gui` PANIC-06）；余量恢复 70.54%（424,824 B，`OPEN-BOOT-MARGIN-01` 关闭） | 已达成：默认构建镜像 desktop/shell SMP2 均 PASS、16 步交互 PASS、0 异常关键字；证据 `docs/status/evidence-k2-default-desktop-2026-12-25/`；保留边界见 K2 状态（文本回退仅 ASCII、`hs_oobe` 未接入、无锁屏/登录/控制中心/侧栏）；2026-12-26 纠偏：`hpdesk` 保留为正统外观/能力基线，不再按待退役处理，外观首版见 [HPDESK_SKIN_RING3_2026-12-26.md](../status/HPDESK_SKIN_RING3_2026-12-26.md) |
| **P1** | 1 | `OPEN-UP-UTHREAD-01` | 门禁可信度 | UP `shell-smp1` 在 `m1_smp_spin_multi` 偶发 `#PF`（新内核 7 次 UP 3 PASS/4 FAIL；旧内核对照也 1/5 同签名失败），不解决就无法用 UP 门禁证明后续改动；K2 之后回到本项 | `shell-smp1` 连续 10/10 PASS（或明确隔离并给出等价替代门禁），`gate64.sh` 连续 2 轮全 PASS，证据归档 |
| **P1** | 3 | `OPEN-DIST-01`（G0b） | 交付可用性 | `v0.69.3` 默认镜像无 Xorg/Mesa/32 位运行库与游戏资源，README 宣称的图形/游戏能力从下载镜像跑不起来；G0b 脚本 `tools/make_xash_img64.sh` 至今未写；默认 224MB 分区空闲仅 198MB，不能靠塞包解决 | 新增 `tools/make_xash_img64.sh`：从仓库可复现构建独立桌面/游戏镜像（默认最小镜像不膨胀），含 Xorg、Mesa/llvmpipe、32 位 glibc+SDL、Dillo（若已具备）、`hepkg`、游戏运行脚本；版权游戏资源只从本地缓存注入并校验；QEMU 验收 Xorg/`glxgears`/桌面启动；README/下载页明确“最小试用镜像”与“完整桌面/游戏镜像” |
| **P1** | 4 | P3-2 未跑 A/B | 性能 | 只剩 `ShadowFB=false`、`640×480` 各 2 轮 gameplay A/B；2026-12-25 因宿主 CPU 争用未取得数据，核查时宿主已空闲（2s 内 `run_delay_usec` 仅增约 8ms） | 同镜像、LP=2 各 2 轮数据齐全；给出采用或回退结论，写入 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) |
| **P1/P2** | 5 | `OPEN-IOCTL-01` | Linux 兼容小修 | 源码确认无 `FIOCLEX/FIONCLEX`、未知 ioctl 统一 `ENOSYS`；第三方运行时在 `FIOCLEX` 上拿到 `-38` 会误判；改动小、可穿插做 | `sys_ioctl` 支持 `FIOCLEX/FIONCLEX`（复用 `FD_CLOEXEC`），未知 ioctl 返回 `-ENOTTY`；64/32 位探针通过；Xorg/SDL 回归通过；外部 Ren'Py 若环境可用补验 |
| **P2** | 6 | `OPEN-C4-05`、`OPEN-C4-01`、`OPEN-32-MAPPHYS-01` | 正确性 P1 尾项 | 写/截断与 `MAP_SHARED` 一致性、单次 1GB `mmap` 的 VA 窗口、32 位遗留 `MAP_PHYS` 内核闸门，是文件/内存语义的真实边界 | 修复并补探针或门禁；不把未支持项写成已支持 |
| **P2** | 7 | `OPEN-BOOT-MARGIN-01` | 结构余量 | 64 位内核 1,428,832 / 1,441,792 B（99.10%，余 12,960 B，K2.0 后）；打包已有 `check_boot_layout.py` 硬拒绝，不是静默截断，但下一次较大内核改动就可能撞上限 | 在 K2.1 或下一项大改前处理：减小体积或扩 Stage2 加载块数并同步 `boot_layout.env`/Stage2/审计；保持“<5% 提示、超限拒绝”硬规则 |
| **P2** | 8 | 其余正确性/兼容边界 | 稳态 | `OPEN-C6-01` `/proc/self/maps` 主程序+ld.so；`OPEN-P4A-01` 模式扩容失败回滚；`OPEN-C3-01` 根 fs 替换带音频 SDL1.2；`OPEN-FS-STAT-TRAVERSE`；`OPEN-FUTEX-01/02`；`OPEN-INT80-02`；`OPEN-C6-02`；`OPEN-C4-02/03/04/06`；`OPEN-EXEC-02`；`OPEN-SMP4-01`；`OPEN-UT-BLOCK-01`；`OPEN-FB-01/02/03`；`OPEN-IN-03` | 逐项按 `OPEN_BUGS.md` 的验收与优先级推进，不与 P1 抢窗口 |
| **P2** | 9 | 网络栈已知边界 | 兼容/安全 | IPv6、DHCPv6、AAAA、TLS 1.3 等未实现项在 `OPEN_BUGS.md` 以“已知边界”列出，未逐条编号 | 按实际需求拉项，先补网络门禁再实现，不一次性铺开 |
| **P3** | 10 | R0 发布收口 + M0 真机/KVM 门禁 | 发布/长期 | `v0.69.3` 无 tag，`dist/v0.69.3` 存在；ROADMAP 仍要求真机复测、左侧栏/鼠标/流畅度收口；KVM 本机不可用，真机基线未跑 | 条件满足后打 `v0.69.3` tag/Release；M0 KVM/真机 10 次门禁有真实记录，不用 TCG 数字冒充真机性能 |
| **条件触发** | 11 | P4-B/C GPU/DRM | 远期 | 当前 QEMU TCG 无 KVM、无 `/dev/dri`、无 virglrenderer；P4 评估已结论“暂不实现”，P4-A 后台缓冲回收已完成 | 有 KVM/真机 GPU 或带 virgl 的 QEMU 时，按 P4-B/C 分 2D/3D 重启 |

## 桌面迁移口径（2026-12-25 历史记录 + 2026-12-26 纠偏）

> **2026-12-26 纠偏（当前生效）**：用户明确“hpdesk 才是正统”，要求先迁外观；2026-12-25 写下的“`desk_shell` 唯一目标桌面、`hpdesk` 冻结待退役/源码退役清理”是执行过头，现予撤销。后续以 [DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 为准：
>
> - **唯一实现载体是 ring3 统一桌面**（当前 `/bin/udesk64.elf` / `desk_shell`），不把桌面塞回内核，也不维护两套桌面产品。
> - **hpdesk 是正统外观与能力基线**：逐项把 hpdesk 外观/能力迁入 ring3；`kernel/shared/desktop/hpdesk.c` 保留为基线/参考，不再按“待退役/源码退役清理”处理；最终命名与旧源码处置待功能对齐后由用户确认。
> - 桌面失败/退出仍是 80×25 文本控制台 + shell，`hpdesk` 从未作为故障回退。
> - 外观阶段：S1 首版已完成（2026-12-26，见 [HPDESK_SKIN_RING3_2026-12-26.md](../status/HPDESK_SKIN_RING3_2026-12-26.md)）；S2 统一标题栏/主题同步/图标资源为下一外观 P1。

### 历史记录（2026-12-25，已被上述纠偏取代）

K2.0 之后代码里存在 ring0 `hpdesk` 与 ring3 `desk_shell` 两套实现，当时按迁移期双轨处理并计划在稳定回归后让 `hpdesk` 退役；该“退役”结论不再生效，仅保留作为历史决策记录。以下旧条目原样留档：

- ~~唯一目标桌面是 ring3 `desk_shell`~~：`/bin/udesk64.elf` 是最终默认桌面；当时把 `hpdesk` 冻结为过渡期旧默认桌面，不新增功能。
- ~~不复制功能~~：K2.2 只把 `hpdesk` 已有应用与能力迁到 `desk_shell`，不在两边各做一套平行实现。
- ~~退役条件~~：切换默认后一轮稳定回归且无依赖旧默认桌面场景，即把 `hpdesk` 从默认路径退役——该条撤销，改为 S4 功能对齐后由用户确认。

## 本轮直接决定

1. **K2 桌面迁移已收口（2026-12-25）**：默认 64 位桌面已是 ring3 `desk_shell`（`/bin/udesk64.elf`），失败/退出回退 80×25 帧缓冲文本控制台 + 内核 shell；`OPEN-DESK-K2-01`、`OPEN-EXEC-STACK-01`、`OPEN-BOOT-MARGIN-01` 关闭。默认构建镜像 `gate64 --mode desktop --smp 2` 与 `--mode shell --smp 2` 均 PASS，16 步交互截图全 PASS；详见 [K2 收口状态](../status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md)。
2. **现在先修 `OPEN-UP-UTHREAD-01`**：它是 P1 中唯一影响门禁可信度的偶发失败；先定位（UP `m1_smp_spin_multi` 调度/用户栈/共享页表竞态），修完用 10 次 UP + 2 次 `gate64.sh` 收口；修不动就明确隔离并记录替代门禁，不能静默跳过。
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