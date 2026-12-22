---
title: "赫普OS G2 收尾、多核与性能优先级路线（2026-12-22）"
status: historical
updated: 2026-12-22
owner: planning
superseded_by: ["P3_PERF_BASELINE_PLAN_2026-12-22.md", "CAPABILITY_ROADMAP_2026-12-22.md"]
---
# 赫普OS G2 收尾、多核与性能优先级路线（2026-12-22）

> 输入：`docs/planning/XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 G2/G3 验收口径、`docs/status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md`、2026-12-21/22 的 QEMU G2 实测日志与截图。
> 原则：先让 CS 1.6 桌面会话完整跑通并可回归；再用数据定位性能瓶颈；多核排在 GPU/显存大工程之前。只写有日志或代码支撑的事实，推测项明确标注。

## 0. 当前事实基线（2026-12-22）

| 项目 | 已确认事实 |
|---|---|
| 内核内存 | 每进程 VMA 表上限 `MM_VMA_MAX` 已从 128 提到 1024；VMA 表碎片耗尽导致的 `LLVM ERROR: Unable to allocate section memory!` 在干净内核复测中未再出现；临时 `[MMDBG]` 日志已清理 |
| 驱动管理器 | 定位到 `drv_mgr_update()` 把 HTTP 404 完整响应当仓库索引、未初始化字段触发 GPF（`RIP=0x169F17`）；已增加 2xx 状态检查、正文起点定位和残缺行丢弃；已编译进干净内核，长时间复测与回归待补 |
| Xash 会话 | 全屏 1024×768 主菜单首帧 107.22 s；`map de_dust` 加载 71.69 s；`client connected at 24.15 s`；干净内核实测无 LLVM ERROR/panic |
| 输入 | 鼠标右转后画面变化 78.5%；按 W 前进后画面变化 51.6% |
| 未完成 | HUD 与第一人称武器模型缺失；日志有 `unexpected end of sprites/hud.txt (215 should be 190)`；攻击键无可靠视觉证据（按住左键 38 s 像素变化为 0）；修复 `drv_mgr` 后的正常退出/桌面恢复/键鼠隔离未重跑 |
| 多核现状 | QEMU 2 vCPU 下曾观察到 vCPU0 ≈ 90%、vCPU1 ≈ 3%；当前测试未启用 KVM，图形为 llvmpipe（LLVM 15.0.6, 128 bits）软件渲染；`xash-session.sh` 设置了 `LP_NUM_THREADS=0`，其实际线程效果待实测 |

## 0.1 2026-12-22 更新（P0 收尾进展）

- **P0-1 已确认并解决**：`hud.txt` 与 stock sha256 一致；根因是本地监听服务器默认 `maxplayers=1` 导致 team full、未选职业生成。改用 `+maxplayers 8 +map de_dust`，已见 HUD/手枪 viewmodel/准星。
- **P0-2**：前序会话已见开火枪口闪光与弹药 `12→11`、画面变化；本轮干净复跑未重复采集该独立证据，纳入 G3 门禁。
- **P0-3 已修复并复测**：提交 `987c0d8` 增加 BSP pin，修复桌面主循环被定时 tick 切到 `kbeat`；本轮实测 `F10 → Quit → OK → [XASH-SESSION] xash exited rc=0 → [GAME] desktop restored → desk_tick/PERF 持续 → 桌面键鼠可用`，日志 0 PANIC/#PF/#GP/Host_Error/Could not load model；证据 `docs/status/evidence-g2-2026-12-22/`，状态文档 `docs/status/G2_XASH_PLAYABLE_QUIT_2026-12-22.md`。
- **P0-4**：本轮完整会话串口无 `LLVM ERROR`/GPF/panic，驱动管理器 404 回归未复现；长时间浸泡仍属 G3/后续。
- **剩余**：`HEPU_EXEC_MAX_ARGC=16` 静默丢参未改（仓库/测试盘脚本已收敛为 16 argv 以内）；残留 fork_child/kbeat 进程表项未清理；G3 门禁脚本未写。

## 0.2 2026-12-22 更新（P1 G3 门禁完成）

- **G3 门禁已落地**：新增 `tools/gate_xash_desktop.sh` / `tools/gate_xash_desktop.py`，自动执行「桌面→启动器输入 cs→Xorg/Xash→de_dust 选队→CT/AUTO-SELECT 生成→鼠标视角→键盘槽位 3 响应→F10 退出→desktop restored/PERF/desk_tick→恢复后空格启动器→串口卫生」，最终脚本口径**连续 3 次 PASS**（run5 437.6 s / run6 426.2 s / run7 451.8 s），禁用关键字全 0；状态文档 `docs/status/G3_XASH_DESKTOP_GATE_2026-12-22.md`，证据 `docs/status/evidence-g3-2026-12-22/`。
- **诚实边界**：W 移动在单队 warmup 可能冻结，仅记录；键盘硬判定是按 3 后武器槽 HUD 响应（不声称刀模已切出）；攻击像素变化仅记录，不冒充自动开火证明；门禁依赖 3.1 GB 含版权资源测试镜像，默认 CI 不跑。
- **P1 剩余/下一项**：G0b 独立 3 GB 游戏镜像构建脚本仍未写；P0 遗留 `HEPU_EXEC_MAX_ARGC=16`、`fork_child/kbeat` 槽清理、1 GB OOM、Xorg dbus 噪声仍在。按原优先级，**下一步进入 P2 多核利用专项**（采集每 vCPU/线程/上下文切换/缺页、SMP1 vs SMP2、LP_NUM_THREADS 实测）。

## 0.3 2026-12-22 更新（P2 多核专项完成，含边界）

- **已定位**：SMP2 下宿主采样 vCPU0 88.3–90.3%、vCPU1 2.3–2.9%；Xorg（swrast/llvmpipe）与 Xash 都在 CPU0 的单进程上下文内，CPU1 只跑 `residentd`+idle。`map_load` 阶段 vCPU0 91.7–93.2%，`gameplay` 阶段 97.4–97.5%。
- **优化 1（LP=1）**：原脚本 `LP_NUM_THREADS=0` 在 Xorg 启动之后导出而无效；现于 Xorg 前导出 `LP_NUM_THREADS=1`（连同 `LIBGL_ALWAYS_SOFTWARE=1`/`GALLIUM_DRIVER=llvmpipe`），串口 `[UTHREAD] created` 3→2。单轮 438.1 s（-27.5 s / -5.9%）。
- **优化 2（私有 PML4 TLB skip）**：对“本核当前 CR3 的私有用户 PML4”跳过跨核 `VMM_FLUSH_OTHERS`，内核根页表/非当前 CR3 保持原路径；同步 shootdown 259,475→386、IPI ACK 259,478→389（-99.85%）。最终配置 SMP2 两轮 PASS：455.5 s / 406.8 s（均值 431.2 s，较基线单轮 -7.4%，受共享 TCG 宿主噪声限制，仅作方向性证据）。
- **SMP1/SMP2 一致**：SMP1 457.4 s PASS；最终 SMP2 两轮 PASS，全部 13 项检查通过、禁用关键字 0。主机测试 20 通过 / 3 项既有失败（uaccess/fsck/utf8，均在本轮未触碰文件）；相关 `aspace` PASS。
- **诚实边界**：未直接测帧间隔，vCPU1 利用率未上升（未改调度器/未卸载到 GPU），按原验收字面“帧间隔或 CPU1”仅部分满足；TLB skip 的确定性收益是 IPI 计数，未证明单独墙钟收益。状态文档 `docs/status/P2_MULTICORE_PERF_2026-12-22.md`，证据 `docs/status/evidence-p2-2026-12-22/`。
- **下一步**：进入 P3 性能基线细化（直接帧计时、VMA/页缓存/渲染路径、可观测噪声清理），详细任务与验收已记录在 `docs/planning/P3_PERF_BASELINE_PLAN_2026-12-22.md`；或在 P2 余项做多核用户线程调度实验；P0 遗留 `HEPU_EXEC_MAX_ARGC=16`、`fork_child/kbeat` 槽、1 GB OOM、Xorg dbus 噪声、G0b 脚本仍在。

## 0.4 2026-12-22 更新（P3-0 帧级基线完成）

- **帧探针落地**：`tools/frame_probe.c` + `tools/build_frame_probe.sh`（32 位 `LD_PRELOAD` 拦截 `SDL_GL_SwapWindow`），`rootfs/usr/bin/xash-session.sh` 仅对 xash3d 条件预加载，`tools/perf_smp_probe.py` 解析串口 `[FRAMESTAT]` 输出 `framestat`。
- **两轮 SMP2 基线 PASS**：总耗时 413.5 s / 453.8 s；`gameplay` 各 21 帧（96.1 / 96.8 s），帧间隔 p50 4663 / 4670 ms、p95 5792 / 5449 ms，swap p50 4518 / 4508 ms、p95 4860 / 4945 ms——**swap 占帧间隔 p50 约 96.5–96.9%**，稳态约 0.21 FPS。`map_load` 是加载画面/菜单/IP 长停顿混合阶段，不单独当稳态指标。
- **下一步**：按 `docs/planning/P3_PERF_BASELINE_PLAN_2026-12-22.md` 进入 P3-1（日志噪声清理），再用 `gameplay` p50/p95 做 P3-2 渲染 A/B。基线见 `docs/status/PERF_BASELINE_2026-12-22.md`，证据 `docs/status/evidence-p3-2026-12-22/`。P3-0 测试镜像探针覆盖问题已定位为原始根分区 ext2 元数据损坏 + 旧副本分配冲突，fresh extract 重注入后同镜像两连跑 PASS（基线第 5 节、`rootfs_e2fsck_summary.txt`）；后续需重建干净基线镜像或单独立项修复。

## 1. 修订后的优先级

| 优先级 | 路线 | 任务 | 验收标准 |
|---|---|---|---|
| **P0** | G2 收尾 | 1. 定位 `sprites/hud.txt` 条目数/格式不匹配，核对 `client.so`/`menu.so` 加载与 HUD 初始化；恢复 HUD 和第一人称武器模型<br>2. 在模型恢复后验证左键攻击：按住跨至少 2 帧（当前约 10–20 s/帧）并辅以控制台 `+attack`<br>3. 用当前干净内核重跑 `quit`：`rc=0` → `desktop restored` → `desk_tick` 重绘 → 退出后桌面键鼠输入正常、不串回游戏<br>4. 确认 `drv_mgr_update()` 遇到 HTTP 404 后长时间不 panic | HUD/枪模出现、攻击有视觉证据、退出后桌面不冻结不串键、串口无 `LLVM ERROR`/GPF |
| **P1** | G3 门禁与基线 | 1. 编写 `tools/gate_xash_desktop.sh`（桌面→启动器→CS→主菜单→`de_dust`→视角/移动→退出→桌面恢复）<br>2. 固定检查项和超时，不依赖人工目测<br>3. 跑 64/32 位构建、KUnit、gate64 shell/desktop、QEMU 冒烟<br>4. 归档证据、同步状态文档、提交推送 | 一条命令可复现 G2 验收；回归通过；仓库无本轮未提交改动 |
| **P2** | 多核利用专项 | 1. 采集每 vCPU 占用、Xash/Xorg/llvmpipe 线程数、上下文切换、缺页、TLB shootdown<br>2. 对比 `-smp 1` 与 `-smp 2`，解释 vCPU0 高、vCPU1 空闲的原因<br>3. 实测 `LP_NUM_THREADS` 取值，确认 llvmpipe 工作线程是否启动<br>4. 检查调度器负载均衡、迁移与优先级；必要时做 Xash/Xorg 亲和性实验<br>5. 定位 mmap/VMA、页分配、TLB shootdown、串口/日志中的全局锁与串行点 | 能解释 CPU 时间分布；至少一项改动使帧间隔下降或 vCPU1 利用率明显上升；SMP1/SMP2 功能一致 |
| **P3** | 性能基线与系统小步优化 | 1. 建 `PERF_BASELINE`：启动到桌面、菜单首帧、地图加载、单帧耗时、缺页/syscall 数据<br>2. 清理可观测噪声：Xorg 周期性 dbus 报错、logd 反复执行、串口刷屏<br>3. 评估 llvmpipe 线程数、Xorg ShadowFB、分辨率/合成路径<br>4. 检查宿主是否支持 `/dev/kvm`；可用则做 TCG/KVM 对比测试（仅测试加速，不冒充真机性能）<br>5. 按 profiling 结果优化：VMA 查表（有序/二分/哈希）、前台调度优先、页缓存/顺序预读 | 每项优化有前后数字；帧间隔或输入延迟可量化改善；无功能回归 |
| **P4** | GPU 硬件加速与显存管理 | 1. DRM/KMS 基础框架 + virtio-gpu 2D 显示<br>2. 再评估 virgl/3D 加速<br>3. 显存管理按 GEM/TTM 思路设计分配、回收、映射和同步<br>4. 最后评估真实 Intel/AMD GPU 驱动与多队列 | 虚拟 GPU 可显示并显著降低 CPU 渲染占用；显存分配/回收稳定；Xorg/GLX 路径可切换 |
| **P5** | 长期系统能力 | 更完整文件系统缓存/异步 I/O、调度器公平性与实时性、内存回收压力、更多硬件驱动 | 以实际负载指标驱动，不做无数据支撑的大改 |

## 2. 与旧路线的关系

- `XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 G2/G3 验收口径继续有效；本文件不改变 M5 完成口径（CS 资源仍为过渡取证，不等同 Steam 客户端 GUI）。
- 本版新增并提前了 **多核利用专项（P2）**，排在性能基线细化（P3）和 GPU/显存（P4）之前。
- 文件系统、内存管理、CPU 调度不再笼统打包：多核/调度在 P2，VMA/页缓存/渲染路径优化在 P3，显存管理随 P4 的 DRM/GEM 路线推进。

## 3. 眼下第一步与暂不做项

1. **立刻做 P0-1**：核对 `sprites/hud.txt` 的条目数与 Xash 期望，确认 `client.so`/`menu.so` 加载和 HUD 初始化；恢复 HUD/第一人称武器模型。
2. **暂不做**：在 HUD/攻击/退出验证完成前，不先重写文件系统、不做完整真实 GPU 驱动、不先造脱离 DRM/GEM 的“显存”抽象层。