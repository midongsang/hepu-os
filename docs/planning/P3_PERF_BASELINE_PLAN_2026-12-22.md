---
title: "P3 性能基线与系统小步优化计划（2026-12-22）"
status: active
updated: 2026-12-22
owner: planning
---
# P3 性能基线与系统小步优化计划（2026-12-22）

> 来源：`docs/planning/G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md` 的 **P3** 与 `docs/status/P2_MULTICORE_PERF_2026-12-22.md` 的 P2 实测结论。
> 状态：**P3-0 已完成（2 轮 SMP2 基线见 `docs/status/PERF_BASELINE_2026-12-22.md`）；F0 干净基线镜像已完成（见 `docs/status/F0_CLEAN_BASELINE_2026-12-22.md`）；P3-1 已完成（见 `docs/status/P3_1_NOISE_CLEANUP_2026-12-22.md`）；P3-2 LP 线程 A/B 已完成并采用 LP=2，`ShadowFB=false`/`640×480` 暂缓（见 `docs/status/P3_2_RENDER_AB_2026-12-22.md`）**。本文件只定范围、优先级、验收口径；开始实施后每项把前后数字、证据路径和结论补回本文件或新建状态文档。
> 边界：仍是 QEMU TCG + 3.1 GB 含版权资源测试镜像的 xash3d/CS 1.6 桌面门禁；不等同于 Steam 客户端 GUI / M5 完成，不把 TCG 数字当真机性能。

## 0. 已确认的起点事实（P2 结束）

| 事实 | 数据/证据 |
|---|---|
| 门禁端到端耗时（SMP2 2048 MB） | 基线 465.6 s；LP=1 单轮 438.1 s；最终配置两轮 455.5 s / 406.8 s（均值 431.2 s）；波动 406.8–455.5 s |
| 阶段耗时（SMP2 最终两轮） | `map_load` 316.1 s / 276.1 s；`gameplay` 94.0 s / 80.0 s；`xorg_xash_launched` 29.2 s / 33.2 s |
| vCPU 分布 | SMP2 vCPU0 88.3–90.3%，vCPU1 2.3–2.9%；Xorg/llvmpipe 与 Xash 固定在 CPU0 |
| TLB/IPI | 私有 PML4 快速路径使同步 shootdown 259,475→386、IPI ACK 259,478→389（-99.85%）；内核根页表仍走原路径 |
| 缺页/切换 | 最终两轮 `pf_demand` 92,762 / 92,969，`pf_cow` 0，`ctx_sw` 4,926 / 4,837（400 s 量级下不是首要瓶颈） |
| 尚未直接测量 | **游戏帧间隔/FPS、输入到画面延迟、Xorg 每次 SwapBuffers 耗时、VMA 查表耗时、页缓存命中率**；现有只有门禁检查点墙钟与宿主 vCPU 占用 |
| SMP1/SMP2 | 均完整 PASS；SMP1 457.4 s，SMP2 最终 455.5 / 406.8 s，功能一致 |

结论：当前最大耗时仍是 CPU0 上的软件渲染（Xorg `swrast`/llvmpipe + Xash），但没有帧级仪表；P3 先补仪表，再做小步 A/B，防止拿门禁墙钟噪声当收益。

## 1. 优先级与任务

| 顺序 | 编号 | 优先级 | 任务 | 具体做法 | 验收（DoD） | 粗估 |
|---|---|---|---|---|---|---|
| 1 | P3-0 | **P0** | 帧级与阶段仪表 | 在客机记录游戏帧提交/呈现时间戳（优先 Xorg GLX/SwapBuffers 或 Xash 可见的帧计数探针，尽量不改游戏源码），输出 FPS、帧间隔 p50/p95；门禁汇总已有阶段检查点，形成 `PERF_BASELINE_2026-12-22.md` | 同一配置连跑 2 次可产出帧间隔分布 + 每阶段耗时 + 宿主 vCPU；能区分渲染慢、等待输入/轮询、加载慢 | 0.5–1 天 |
| 2 | P3-1 | **P0** | 可观测噪声清理 | 处理 Xorg 周期性 dbus `Connection refused` 噪声、`residentd tick` 串口刷屏（仅保留必要心跳或限频）、logd 重复执行日志；不改功能语义 | 串口日志量明显下降且门禁 `serial_hygiene` 仍 0；无功能回归；日志仍保留关键检查点 | 0.5 天 |
| 3 | P3-2 | **P1** | 渲染路径 A/B（小步） | 在 P3-0 帧计时基础上依次 A/B：`LP_NUM_THREADS`（1 vs 2 vs 默认）；`ShadowFB=false` 与 640×480 已构建变体但按安全路线暂缓（P2 可选）；只保留帧间隔可重复改善且门禁 PASS 的组合 | 每项有前后帧间隔/阶段耗时/门禁结果；无收益或负收益也记录并回退；不凭单轮墙钟宣布胜利 | 1 天 |
| 4 | P3-3 | **P1** | 内存/VMA/页缓存热路径 | 先采样热点：VMA 查表（`MM_VMA_MAX=1024` 线性查找）、缺页路径、`mmap/munmap`、CS 资源读取与页缓存/预读；只有数据证明是热点才优化（如 VMA 有序/二分、页缓存预读、减少重复拷贝） | 有 syscall/热点计数与前后对比；`pf_demand`/加载阶段耗时或帧间隔改善；host aspace 等回归通过 | 1–2 天 |
| 5 | P3-4 | **P2** | 调度与多核利用（视仪表结果） | 若帧间隔主要卡在调度/同步：评估前台任务优先、Xorg/Xash 与 residentd 的亲和性、是否值得做跨核用户 uthread；若仍是纯 CPU0 软件渲染，则不先大改调度器，转入 P4 GPU 路线 | 仅在 P3-0 数据表明调度是瓶颈时开工；改动前后帧间隔/输入延迟有数字，SMP1/SMP2 门禁均 PASS | 1–2 天 |
| 6 | P3-5 | **P2** | KVM/真机基线 | 检测宿主 `/dev/kvm`；有则做 TCG vs KVM 对照（只作环境加速对比）；没有则记录“当前宿主不可用”，不阻塞 P3 小步优化 | 有 KVM 时给出同镜像同门禁的对照表；无 KVM 时明确写不可测原因 | 0.5 天 |

## 2. 优先级理由

1. **先 P3-0 仪表**：P2 已显示同一最终配置墙钟 406.8–455.5 s（±约 6%），没有帧计时就无法判断后续优化是否真实；帧间隔是路线文档原验收缺少的直接指标。
2. **P3-1 几乎零风险**：Xorg dbus 噪声和 `residentd tick` 刷屏会增加串口/宿主开销、淹没证据；先清理能让后续日志对比更干净。
3. **P3-2 是当前最大头的直接杠杆**：CPU0 软件渲染占主导；llvmpipe 线程数与 ShadowFB/分辨率都是配置级 A/B，不需要重写图形栈，失败可回退。
4. **P3-3 需要先测再改**：P2 的缺页计数约 9.3 万/400 s、上下文切换约 5 千，目前不是首要瓶颈；不能凭猜测重写 VMA/页缓存。
5. **P3-4/P3-5 条件触发**：跨核用户线程与 GPU/显存是大工程，必须由帧级数据或硬件可用性驱动；否则按原路线转 P4。

## 3. 本轮不做 / 明确不在 P3 范围

- 不把 P2 的 `LP_NUM_THREADS` / TLB skip 墙钟数字当统计显著结论；不为了“多核利用”虚报 vCPU1 上升。
- 不在没有帧计时数据前重写文件系统、VMA 或调度器；不先造脱离 DRM/GEM 的“显存”层。
- 不把 3 GB 含版权资源的游戏镜像接入默认 CI；不改变 M5 完成口径（Steam 客户端 GUI 仍未做）。
- 既有 P0 工程债另行排期：`HEPU_EXEC_MAX_ARGC=16` 静默丢参、`process64` 的 `fork_child/kbeat` 残留槽、1 GB 内存 OOM、G0b 独立游戏镜像脚本；主机测试 3 项既有失败（`uaccess`/`fsck`/`utf8`）仍记录待修。

## 4. 执行与记录规则

- 每项改动前先落一行基线数据，改动后至少 2 轮同镜像门禁；保留 `perf_probe.json`、`summary.json`、`report.txt`、`serial.log` 到 `docs/status/evidence-p3-2026-12-22/`（或对应日期目录）。
- 每完成一项：更新本文件状态列/结果行 → 写/更新状态文档 → `python3 tools/gen_docs_index.py && python3 tools/check_docs.py` → 64/32 位构建与相关 host tests（按改动范围）→ commit + push。
- 结果口径：区分“确定性计数收益”（如 TLB/IPI、日志行数）与“墙钟/帧间隔方向性收益”（受 TCG 噪声影响）；没有直接测量的指标不写“已提升”。

## 5. 执行记录

- **P3-0 完成（2026-12-22）**：新增 `tools/frame_probe.c` / `build_frame_probe.sh`（32 位 `LD_PRELOAD` 拦截 `SDL_GL_SwapWindow`，输出 `[FRAMESTAT] n t_ms period_ms swap_ms` 到串口）；`xash-session.sh` 仅对 xash3d 条件预加载；`perf_smp_probe.py` 新增 `framestat` 解析。两轮 SMP2 门禁均 PASS：总耗时 413.5 s / 453.8 s，`gameplay` 21 帧、帧间隔 p50 4663 / 4670 ms、swap p50 4518 / 4508 ms（swap 占帧间隔约 96.5–96.9%）。基线详见 `docs/status/PERF_BASELINE_2026-12-22.md`，证据 `docs/status/evidence-p3-2026-12-22/`。
- **F0 完成（2026-12-22）**：原始 `hepu-g2.img` 未改写；对副本先 `unlink` 坏日志 `/var/log/hepu/20261220.log` 保住 `/usr/lib/i386-linux-gnu/dri/swrast_dri.so`，再 `e2fsck -fy` 清除损坏的 inode 13（busybox）与元数据；另扫描修复 4 组 `e2fsck` 不报的异常普通文件硬链接（保留合法 perl 硬链接），注入当前 `xash-session.sh` 与重建的 32 位帧探针。最终 rootfs `e2fsck -fn` 0 错误；同一镜像不重新烧根分区连续两轮 SMP2 门禁 PASS（613.1 s / 566.4 s，35 / 29 帧，探针 inode 12165 / sha256 两轮后不变，0 次 `invalid ELF header` / `cannot be preloaded`）。干净镜像在 `.m5work/f0/hepu-g2-clean.img`（sha256 `4dc973ce…`），详见 `docs/status/F0_CLEAN_BASELINE_2026-12-22.md` 与 `docs/status/evidence-f0-2026-12-22/`。
- **P3-1 完成（2026-12-22）**：三项噪声清理落地——`xash-session.sh` 将 Xorg 日志/stdio 从 `/dev/ttyS0` 移到 `/tmp/xorg.log`+`/dev/null`（消除无 dbus daemon 时每 10s 重连的 `(EE) dbus-core`）；`resident.c` 保留启动前两次 tick 后降为 30 tick（约 30s）串口心跳；新增 `hepu_exec_quiet()` 让 `desktop64.c` 周期 logd 成功路径不再打印逐行 ELF 加载/退出日志，同时保留加载错误、非零退出与 `[LOGD] consumed=`。从 F0 镜像复制件注入后两轮 SMP2 门禁 PASS（600.7 s / 582.0 s，29 / 29 帧，`serial_hygiene` 0）；串口行数 1515/1481→932/929、原始字节 66558/65020→43122/42943，`[RESIDENT] tick` 300/276→21/20，Xorg dbus 报错 24/20→0，logd exec 日志 4+4→0，关键检查点 `[XASH-SESSION]` 9/9、`[FRAMESTAT]` 29/29、`[LOGD] consumed=` 2/2 保留。详见 [P3-1 状态](../status/P3_1_NOISE_CLEANUP_2026-12-22.md) 与 `docs/status/evidence-p3-1-2026-12-22/`；墙钟落在 TCG 波动范围内，不作性能收益宣称。
- **P3-2 LP 线程 A/B 完成（2026-12-22）**：以 P3-1 pristine 镜像复制件为基座，三组各 2 轮 SMP2 门禁全 PASS（6/6）：LP=1 对照两轮 `gameplay` period p50 6392/6368 ms、p95 9088/8880 ms；LP=2 两轮 p50 4714/6067 ms、p95 6472/8641 ms；auto 两轮 p50 6462/6020 ms、p95 9400/8759 ms。两轮均值 LP=2 相对 LP=1：period p50 **6380.0→5390.5 ms（-15.5%）**、p95 **8984.0→7556.5 ms（-15.9%）**、swap p50 **6115.0→5211.0 ms（-14.8%）**、swap p95 **7118.0→5961.0 ms（-16.3%）**，两轮均更低且门禁 PASS，因此 `rootfs/usr/bin/xash-session.sh` 默认改为 `LP_NUM_THREADS=2`（可环境变量覆盖）；auto 无一致收益且 `map_load` 均值更慢（+6.0%），不采用。样本只有 2 轮、`lp2` 轮间波动较大且 vCPU1 未上升，只作 TCG 方向性证据。`ShadowFB=false`/`640×480` 已构建注入但未运行，按 [安全路线](SECURITY_HARDENING_ROADMAP_2026-12-22.md) 暂缓为 P2 可选，不阻塞 H0–H3。详见 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) 与 `docs/status/evidence-p3-2-2026-12-22/`。
- **下一步**：进入安全整改 H1（64 位文件权限统一闸门）；P3-2 未跑的 `ShadowFB=false`/`640×480` 不阻塞当前主线。
- **路线衔接（2026-12-22）**：外部能力提案核验与排序见 [CAPABILITY_ROADMAP_2026-12-22](CAPABILITY_ROADMAP_2026-12-22.md)。其中 P3-4 展开为 C2（先做 1 天跨核用户线程 spike 再决定是否投入 5–10 天，不再按“纯 CPU0 软件渲染就只转 GPU”直接跳 P4）；P3-3 并入 C4（文件映射共享语义 + 页缓存 + VMA/页缓存采样），排在 C2 之后，若 P3-2 显示加载/缺页成为相对主项则提前。P3-1/P3-2 顺序不变，另加 F0 干净基线镜像前置。