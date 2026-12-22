---
title: "性能基线：Xash3D 帧间隔、Swap 耗时与阶段耗时（2026-12-22，P3-0）"
status: active
updated: 2026-12-22
owner: status
---
# 性能基线：Xash3D 帧间隔、Swap 耗时与阶段耗时（2026-12-22，P3-0）

> 范围：`docs/planning/P3_PERF_BASELINE_PLAN_2026-12-22.md` 的 **P3-0 帧级与阶段仪表**。
> 环境：QEMU 6.2.0 TCG、宿主 `nproc=2`、无 `/dev/kvm`、客机 SMP2 / 2048 MB；测试镜像 `/tmp/hepu-perf.img`（3,227,881,472 bytes）；内核为 P2 最终构建 `build_x86_64/hepu-kernel64.bin`（1,382,912 bytes，sha256 `24935d34a2fd33b5…`）；rootfs 脚本为 LP=1 版并加载 32 位帧探针 `/usr/lib/xash-frame-probe.so`（13,744 bytes，sha256 `c43cb272b67e3073…`）。
> 边界：xash3d + 本地 CS 1.6 桌面门禁，不等同 Steam 客户端 GUI / M5 完成；TCG 的绝对 FPS 不代表真机/KVM 性能。
> 复核（2026-12-22）：第 5 节待查问题已定位为测试根分区 ext2 元数据损坏 + 旧副本分配冲突；fresh extract 重新注入后同镜像连续两轮 `fixcheck1_*` / `fixcheck2_*` 均 PASS，未改写原两轮基线数据。

## 结论

- **两轮 SMP2 完整门禁均 PASS**（13 项检查全部通过，串口禁用关键字全 0）；两轮 `gameplay` 阶段帧分布高度一致：21 帧 / 96.1–96.8 s，帧间隔 p50 **4663 / 4670 ms**、p95 **5792 / 5449 ms**，`SDL_GL_SwapWindow` 耗时 p50 **4518 / 4508 ms**、p95 **4860 / 4945 ms**，稳态约 **0.21 FPS（约 4.6–4.7 s/帧）**。
- **Swap 是帧间隔的绝对大头**：`gameplay` 中 swap p50 占帧间隔 p50 的 **96.5–96.9%**，帧间空档中位数仅约 **150–162 ms**。后续优化应盯 `SDL_GL_SwapWindow` 内部（llvmpipe 光栅化 + GLX/Xorg 呈现），而不是先改游戏主循环或调度空档。
- **`map_load` 是混合阶段，不能只看阶段均值**：前 8 帧是加载/启动画面，swap 仅 28–406 ms；进入地图菜单/加载后 swap 跳到约 5.8–7.6 s；中间还有两次约 60–66 s 的大停顿（run1：66.1 s、59.9 s；run2：63.3 s、60.5 s）。两轮 `map_load` 266.1 s vs 304.1 s 的差异主要来自这一段，而 `gameplay` 阶段固定为 102.0 s（含门禁脚本的固定等待）。
- **宿主 vCPU 分布与 P2 一致**：两轮 overall vCPU0 88.8% / 89.2%，vCPU1 2.3% / 2.3%；`gameplay` 阶段 vCPU0 97.3%，vCPU1 1.9%。软件渲染仍在 CPU0 单核内。
- **探针开销未见异常**：每帧只多一行串口 `[FRAMESTAT]`（36 / 41 行），未单独做无探针 A/B；帧数、swap 分布与阶段耗时量级与 P2 最终轮一致。

## 1. 帧探针实现与口径

- `tools/frame_probe.c`：32 位 `LD_PRELOAD` 共享库（`gcc -m32 -nostdlib -shared`，不依赖宿主 32 位 libc 开发包），拦截 `libxash.so` 通过 PLT 调用的 `SDL_GL_SwapWindow`；用客机 32 位 glibc 的 `clock_gettime(CLOCK_MONOTONIC)` 取时间，通过 `dlsym(RTLD_NEXT, "SDL_GL_SwapWindow")` 找回真实函数（失败时回退 `dlopen("libSDL2-2.0.so.0")`）；每次调用向 stderr（继承到串口）输出一行：
  `[FRAMESTAT] n=<序号> t_ms=<距首帧入口> period_ms=<距上一次 swap 入口> swap_ms=<本次真实 swap 耗时>`。
- 口径：`period_ms` 是本次 `SDL_GL_SwapWindow` 入口到上一次入口的时间（包含上一帧 swap、日志与游戏逻辑）；`swap_ms` 是本次进入真实 `SDL_GL_SwapWindow` 到返回的耗时（不含本行串口输出）；`t_ms` 相对第一帧入口。第一帧 `period_ms=0` 不计入统计。
- 构建：`bash tools/build_frame_probe.sh /tmp/xash-frame-probe.so`；`tools/build_frame_probe.sh` 输出会校验 ELF32/Intel 80386。
- 启动接线：`rootfs/usr/bin/xash-session.sh` 在启动 Xorg 前设置 `LP_NUM_THREADS=1` 等 P2 变量；启动 `xash3d` 时若存在 `${XASH_FRAME_PROBE:-/usr/lib/xash-frame-probe.so}` 则仅对 xash3d 进程设置 `LD_PRELOAD`，缺失时走原启动路径。
- 解析：`tools/perf_smp_probe.py` 从门禁 `serial.log` 解析 `[FRAMESTAT]` 写入 `perf_probe.json.framestat`；分位数用 nearest-rank：排序后取第 `ceil(p*n)-1` 项（1 起算）；按串口 `Scoring will not start` 与 `xash exited rc=0` 把帧切成 `map_load` 与 `gameplay`，各阶段首帧的 `period_ms` 跨阶段故不计入阶段帧间隔、其 `swap_ms` 仍计入。

## 2. 两轮基线结果

| 指标 | 第 1 轮 | 第 2 轮 |
|---|---:|---:|
| 门禁结果 | PASS | PASS |
| 总耗时 / s | 413.5 | 453.8 |
| `desktop_to_xorg` / s（cpu0/cpu1） | 26.0 (56.4% / 2.5%) | 28.0 (57.8% / 2.8%) |
| `map_load` / s（cpu0/cpu1） | 266.1 (91.6% / 2.4%) | 304.1 (92.0% / 2.4%) |
| `gameplay` / s（cpu0/cpu1） | 102.0 (97.3% / 1.9%) | 102.0 (97.3% / 1.9%) |
| overall vCPU0 / vCPU1 | 88.8% / 2.3% | 89.2% / 2.3% |
| 总帧数（`[FRAMESTAT]` 行） | 36 | 41 |
| 首帧到末帧 span / s | 286.4 | 321.0 |
| 全程 mean FPS（含加载停顿） | 0.122 | 0.125 |
| 全程帧间隔 p50 / p95 / max | 4705 / 59877 / 66131 ms | 5086 / 10580 / 63255 ms |
| 全程 swap p50 / p95 / max | 4510 / 6726 / 7627 ms | 4538 / 6378 / 8170 ms |
| `map_load` 帧数 / span | 15 / 183.9 s | 20 / 217.7 s |
| `map_load` 帧间隔 p50 / p95 | 6056 / 66131 ms | 6075 / 63255 ms |
| `map_load` swap p50 / p95 | 406 / 7627 ms | 5868 / 6588 ms |
| `gameplay` 帧数 / span | 21 / 96.1 s | 21 / 96.8 s |
| `gameplay` mean FPS | 0.208 | 0.207 |
| `gameplay` 帧间隔 p50 / p95 / max | **4663 / 5792 / 6435 ms** | **4670 / 5449 / 6521 ms** |
| `gameplay` swap p50 / p95 / max | **4518 / 4860 / 5251 ms** | **4508 / 4945 / 5306 ms** |
| 门禁检查点：select_team / spawned / quit / total | 285.6 / 320.0 / 403.2 / 413.5 s | 300.4 / 364.7 / 443.5 / 453.8 s |

补充：两轮客机 `[SMPSTAT]` 均正常输出（`tlb_sd=386`、`ipi_ack1=389`、`pf_demand` 92,768 / 92,864、`pf_cow=0`、`ctx_sw` 5,128 / 5,796），与 P2 最终配置一致；`thread_summary.uthread_created=2`、`forkdbg_cpu={'0': 8}`。

## 3. 帧序列观察

- 两轮都是 **第 1–8 帧** 处于启动/加载画面：`swap_ms` 仅 28–406 ms，但帧间隔夹杂 63–66 s 与 60–61 s 的两次长停顿（首帧加载资源/切场景）。
- **第 9 帧起** 进入菜单/地图加载：swap 跃升到约 5.8–7.6 s，帧间隔约 6.0–7.4 s，持续到生成前。
- **`gameplay` 阶段**（`Scoring will not start` 之后）连续 21 帧稳定：帧间隔约 4.54–4.67 s，swap 约 4.38–4.57 s；两轮 p50 差异仅 7 ms（帧间隔）/ 10 ms（swap），是本轮最稳定的可比指标。
- 全程 p50/p95 被 `map_load` 的长停顿和两种帧类型混合拉扯（run1 p95 59.9 s vs run2 10.6 s），**后续验收只看 `gameplay` 阶段 p50/p95 及 swap p50/p95**，全程指标仅作门禁总时间参考。

## 4. 复现

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
bash tools/build_frame_probe.sh /tmp/xash-frame-probe.so

# 测试镜像（一次性准备）：从原始镜像重新提取根分区（不要复用旧 /tmp/hepu_rootfs.ext2）
#   dd if=<原始 hepu-g2.img> of=/tmp/hepu_rootfs.ext2 bs=512 skip=13000
# 用 debugfs -w 写入 /usr/bin/xash-session.sh（0755）与
# /usr/lib/xash-frame-probe.so（0644），并用 debugfs blocks/icheck 核对探针块
# 不与脚本、/var/log/hepu/20261222.log 重叠；然后覆盖到 /tmp/hepu-perf.img
# 的根分区（bs=512 seek=13000）。
# 注意：原始 hepu-g2.img 的 ext2 元数据已有损坏（见第 5 节），fresh extract +
# 重注入仅保证探针块不与现有日志/脚本重叠；不能把该镜像当作干净 rootfs 基线。

python3 tools/perf_smp_probe.py --img /tmp/hepu-perf.img --smp 2 \
  --workdir /tmp/hepu_p3_base1 --interval 2 --timeout 900
```

输出：`workdir/perf_probe.json` 的 `framestat`、`phases`、`guest_smpstat`，以及 `serial.log` 中原始 `[FRAMESTAT]` 行。

## 5. 待查问题根因结论（2026-12-22 复核）与下一步

- **已定位：测试源镜像根分区 ext2 元数据既有损坏 + 旧 `/tmp/hepu_rootfs.ext2` 副本分配冲突。** 对原始 `hepu-g2.img` 新提取根分区做只读 `e2fsck -fn`，已报 3340 行错误：2358 行 `Illegal block`、44 个 inode 含 multiply-claimed blocks（`/bin/busybox` inode 13 的 97 个块与 45 个文件共享，从逻辑块 `#524` 起大量非法块号），以及目录 filetype/互链、块位图差异（含 `+3040111`）和空闲块计数错误。在干净提取副本上重新注入脚本+探针后 `e2fsck` 仍为同样 3340 行，仅块/文件计数按新增 8 块变化——**损坏先于注入存在，不是 `debugfs` 新引入**。详见 `docs/status/evidence-p3-2026-12-22/rootfs_e2fsck_summary.txt`。
- **旧故障链**：P3-0 原使用的 `/tmp/hepu_rootfs.ext2` 是 P2 遗留的已改写副本。旧记录显示注入后探针 inode 为 `12157`，数据块含 `648811、648815、648816、1494192、1494193、2699924`；对照原始根分区，`12157` 是 `/var/log/hepu/.cursor`，`648815/648816/1494192/1494193/2699924` 属于 `/var/log/hepu/20261222.log`，`648811` 是原 `xash-session.sh` 的旧块。在该不一致文件系统上执行 `rm/write`，`debugfs` 把探针分配到了仍然被引用的 inode/块；客机 `logd` 追加启动日志覆盖探针，第二轮 `ld.so` 报 `LD_PRELOAD ... invalid ELF header`。
- **新注入复验**：从原始镜像 fresh extract 根分区（不复用旧副本）后重新注入仓库脚本与探针；新探针 inode `12165`、块 `1696441–1696444、2700231–2700233`，与脚本/日志块无重叠（`icheck` 唯一归属）。同一镜像**启动前不重新 dd 根分区，连续两轮** SMP2 门禁均 PASS：562.8 s / 612.8 s，30 / 32 行 `[FRAMESTAT]`，串口均出现 `frame probe=/usr/lib/xash-frame-probe.so`，无 `cannot be preloaded` / `invalid ELF header`；两轮结束后探针 inode/ELF 头均保持。证据 `fixcheck1_*`、`fixcheck2_*`。该复验只验证注入与跨启动存活，不作为新性能基线。
- **未修复边界（已由 F0 收口，2026-12-22）**：原始 `hepu-g2.img` 的 ext2 元数据损坏仍在（未改写原镜像）；F0 已在副本上修复并验证：`unlink` 坏日志保 DRI、`e2fsck -fy` 清损坏 busybox、清除异常普通文件硬链接、注入当前脚本与重建探针，最终 rootfs `e2fsck -fn` 0 错误，同一镜像两轮 SMP2 门禁 PASS（35 / 29 帧），探针 inode/hash 两轮后不变。详见 `docs/status/F0_CLEAN_BASELINE_2026-12-22.md` 与 `docs/status/evidence-f0-2026-12-22/`。
- 本轮只做仪表与基线，尚未改任何渲染/调度配置；`P3-2` 渲染 A/B 用本基线 `gameplay` p50/p95 与 swap p50/p95 对比；`P3-1` 日志/串口噪声清理已完成，见 [P3-1 状态](P3_1_NOISE_CLEANUP_2026-12-22.md)（可观测性清理，不改变本基线性能结论）。
- TCG 单机两轮、每轮仅 21 个 gameplay 帧；分位数样本小，绝对 FPS 不代表 KVM/真机。

## 6. 证据清单（`docs/status/evidence-p3-2026-12-22/`）

| 文件前缀 | 内容 |
|---|---|
| `smp2_base1_*`、`smp2_base2_*` | `report.txt`、`summary.json`、`perf_probe.json`、`perf_probe.csv`、`gate_stdout.log`、`serial.log`（含 `[FRAMESTAT]` 原始 36 / 41 行） |
| `fixcheck1_*`、`fixcheck2_*` | fresh extract 重注入后同镜像连续两轮验证：`report.txt`、`summary.json`、`gate_stdout.log`、`serial.log`（无预加载错误，30 / 32 行 `[FRAMESTAT]`） |
| `rootfs_e2fsck_summary.txt` | 原始/注入根分区只读 `e2fsck` 摘要、块归属对照、两轮复验与旧故障链结论 |