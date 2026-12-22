---
title: "P2 状态：多核基线、Xorg/llvmpipe 单核瓶颈与 TLB shootdown 收敛（2026-12-22）"
status: active
updated: 2026-12-22
owner: status
---
# P2 状态：多核基线、Xorg/llvmpipe 单核瓶颈与 TLB shootdown 收敛（2026-12-22）

> 范围：`docs/planning/G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md` 的 **P2 多核利用专项**。
> 边界：QEMU 6.2.0 **TCG**、宿主 `nproc=2`、无 `/dev/kvm`、客机 2048 MB、3.1 GB 含版权资源测试镜像；耗时只用于同一环境内相对比较，不是 KVM/真机性能结论。门禁仍是 `tools/gate_xash_desktop.py` 的 xash3d + 本地 CS 1.6 桌面会话，不等同于 Steam 客户端 GUI / M5 完成。

## 结论

1. **vCPU0 忙、vCPU1 闲的原因已定位**：Xorg（swrast/llvmpipe 软件渲染）与 Xash 都在 CPU0 的同一个用户进程上下文里运行；CPU1 只跑 `residentd` 和 idle。宿主采样 SMP2 全程 vCPU0 88.3–90.3%、vCPU1 2.3–2.9%；`map_load`（Xash 启动到 `Scoring will not start`）阶段 vCPU0 91.7–93.2%，`gameplay` 阶段 vCPU0 97.4–97.5%。`forkdbg_cpu` 全部为 CPU0，串口 `[UTHREAD] created` 随 `LP_NUM_THREADS` 变化，但线程都在同一 CPU0 上协作调度，**增加第二颗核不会自动加速 Xorg/Xash**。
2. **LP_NUM_THREADS 配置缺陷已修**：原 `rootfs/usr/bin/xash-session.sh` 把 `export LP_NUM_THREADS=0` 放在启动 Xorg **之后**，对 Xorg 内已初始化的 llvmpipe 无效；Xorg 按在线 CPU 数自动开多线程。P2 时仓库脚本改为在 Xorg 启动前 `export LP_NUM_THREADS="${LP_NUM_THREADS:-1}"`，并把 `LIBGL_ALWAYS_SOFTWARE=1` / `GALLIUM_DRIVER=llvmpipe` 一并前置（P3-2 两轮 A/B 后默认值已改为 2，见 [P3-2 状态](P3_2_RENDER_AB_2026-12-22.md)）；串口 `[UTHREAD] created` 由基线 3 条（tid `0x3E8/0x3E9/0x3EA`）降为 2 条（`0x3E8/0x3E9`）。**注意：这三个环境变量一起前置，收益不能单独归因于 `LP_NUM_THREADS`。**
3. **同步跨核 TLB shootdown 是明确的串行点，已收敛**：SMP2 下每个用户私有页表映射/unmap/protect 都发 `IPI_MSG_TLB_FLUSH` 并自旋等 CPU1 ACK。诊断轮实测 `tlb_sd=259475`、`ipi_ack1=259478`（约 592 次/秒）；内核新增“本核当前 CR3 的私有用户 PML4 跳过跨核 shootdown”快速路径后，两轮最终配置均为 `tlb_sd=386`、`ipi_ack1=389`，分别跳过 259,723 / 258,311 次，**shootdown/IPI 数量下降 99.85%**。内核根页表、非当前 CR3 页表仍走原路径；未启用 PCID，切 CR3 全刷 TLB，用户页非全局项。
4. **墙钟耗时的诚实口径**：`LP_NUM_THREADS=1` 单轮 438.1 s（较基线 465.6 s，-27.5 s / -5.9%）；最终配置（LP=1 + TLB skip + 诊断内核）两轮 455.5 s / 406.8 s，均值 431.2 s（较基线单轮均值 -34.5 s / -7.4%），波动范围 406.8–455.5 s。宿主是共享 2 vCPU 云主机、无 KVM，且基线只有一轮，**这是方向性证据，不是统计显著结论，也不能证明 TLB skip 单独带来墙钟提速**；TLB skip 的确定性收益是 IPI/shootdown 计数下降 99.85%。
5. **SMP1/SMP2 功能一致**：SMP1 完整门禁 PASS（457.4 s，全部 13 项检查通过）；最终 SMP2 两轮完整门禁均 PASS（455.5 s / 406.8 s，全部检查通过），串口禁用关键字均为 0。
6. **验收对照**：CPU 时间分布已解释；“帧间隔下降”未直接仪表化，只有门禁端到端耗时与 `map_load` 阶段耗时的方向性下降；vCPU1 利用率未明显上升（本专项选择修复单核内软件渲染线程竞争，没有改调度器把 Xorg 用户线程迁到 CPU1）。**按路线文档原验收字面，P2 的“帧间隔/CPU1”一项仅部分满足，不冒充完全达标**；下一阶段需直接测帧间隔，或做真正的多核用户线程调度/GPU 卸载。

## 1. 运行矩阵（同一宿主机、同一测试镜像、同一门禁脚本）

测试镜像 `/tmp/hepu-perf.img`：由原始 `hepu-g2.img` 写入诊断/优化内核（`build_x86_64/hepu-kernel64.bin`，1,382,912 bytes，sha256 前缀 `24935d34a2fd33b5`）和 LP=1 版 `/usr/bin/xash-session.sh` 得到；原始镜像未修改。

| 轮次 | 配置 | 结果 | 总耗时 | 较基线 | 证据前缀（`evidence-p2-2026-12-22/`） |
|---|---|---|---:|---:|---|
| SMP2 基线 | 旧内核（无 `[SMPSTAT]`） | PASS | 465.6 s | — | `smp2_baseline_*` |
| SMP2 LP1 | 诊断内核、无 TLB skip；LP=1 脚本 | PASS | 438.1 s | -27.5 s (-5.9%) | `smp2_lp1_*` |
| SMP2 最终 run1 | LP=1 + TLB skip + 诊断内核 | PASS | 455.5 s | -10.1 s (-2.2%) | `smp2_final_run1_*` |
| SMP2 最终 run2 | 同上 | PASS | 406.8 s | -58.8 s (-12.6%) | `smp2_final_run2_*` |
| SMP1 最终 | `-smp 1`，LP=1 + TLB skip + 诊断内核 | PASS | 457.4 s | -8.2 s (-1.8%) | `smp1_final_*` |

每轮证据包含 `report.txt`、`summary.json`、`perf_probe.json`、`perf_probe.csv`、`gate_stdout.log`、`serial.log`。基线 `perf_probe.json` 由加入客机字段解析前的探针生成，`guest_smpstat`/`thread_summary` 为空；基线的 3 条 `[UTHREAD] created` 取自 `smp2_baseline_serial.log`。

## 2. 宿主 vCPU 采样（`perf_probe.json`，百分比以单宿主逻辑核为 100%）

| 指标 | SMP2 基线 | SMP2 LP1 | SMP2 final run1 | SMP2 final run2 | SMP1 final |
|---|---:|---:|---:|---:|---:|
| 总耗时 / s | 465.6 | 438.1 | 455.5 | 406.8 | 457.4 |
| overall vCPU0 | 90.3% | 89.1% | 90.2% | 88.3% | 90.1% |
| overall vCPU1 | 2.9% | 2.8% | 2.3% | 2.3% | — |
| `desktop_to_xorg` 时长 (cpu0/cpu1) | 26.0 s (61.9/3.3) | 22.0 s (56.3/2.9) | 26.0 s (58.1/2.6) | 30.0 s (58.6/3.0) | 24.0 s (55.4/—) |
| `map_load` 时长 (cpu0/cpu1) | 334.1 s (91.9/3.0) | 306.1 s (91.7/2.9) | 316.1 s (93.2/2.4) | 276.1 s (92.1/2.4) | 310.1 s (93.0/—) |
| `gameplay` 时长 (cpu0/cpu1) | 90.0 s (97.5/2.4) | 90.0 s (97.4/2.3) | 94.0 s (97.5/2.0) | 80.0 s (97.4/1.9) | 104.0 s (97.6/—) |
| `xorg_xash_launched` / s | 30.2 | 26.2 | 29.2 | 33.2 | 28.2 |
| `de_dust_select_team` / s | 324.0 | 294.6 | 311.9 | 302.6 | 296.8 |
| `spawned_with_hud` / s | 388.2 | 358.9 | 376.2 | 332.9 | 361.1 |
| `quit_direct_via_f10` / s | 459.3 | 429.9 | 447.2 | 394.6 | 449.2 |

阶段口径：`desktop_to_xorg` = `[BOOT] desktop_frame1` → 串口 `xorg ready`；`map_load` = `launching xash3d` → 串口 `Scoring will not start`（含 Xash 初始化、de_dust 加载、选队/选职业/生成）；`gameplay` = `Scoring will not start` → `xash exited rc=0`。总耗时取门禁 `GATE_XASH` 行。

## 3. 客机侧诊断（`[SMPSTAT]` 与串口线程统计）

诊断插桩（仅累计计数，不改调度/映射语义）：
- `kernel/arch/x86_64/lib64.c`：用户合法按需缺页（换入/匿名 VMA）与 COW 成功路径计数 `g_perf_user_demand_pf` / `g_perf_cow_pf`（非原子累加，仅画像）。
- `kernel/arch/x86_64/process64_full.c`：`process64_total_context_switches()` 汇总所有非 UNUSED 槽的 `context_switches`。
- `kernel/arch/x86_64/desktop64.c`：外部会话结束（`[GAME] desktop restored` 后）打印一行 `[SMPSTAT] ticks0=... ticks1=... ipi_ack0=... ipi_ack1=... ipi_drop=... tlb_sd=... tlb_skip=... ctx_sw=... ut_created=... ut_active=... pf_demand=... pf_cow=...`。`ticks*` 是 1000 Hz 定时器中断在各核的计数，**不是 CPU 忙碌百分比**。

| 字段（十六进制已转十进制） | SMP2 LP1 | SMP2 final run1 | SMP2 final run2 | SMP1 final |
|---|---:|---:|---:|---:|
| `ticks0` | 269122 | 294706 | 236155 | 272193 |
| `ticks1` | 420798 | 438691 | 389267 | 0 |
| `ipi_ack1` | 259478 | 389 | 389 | 0 |
| `ipi_drop` | 0 | 0 | 0 | 0 |
| `tlb_sd`（同步 shootdown 次数） | 259475 | 386 | 386 | 0 |
| `tlb_skip`（私有 PML4 跳过次数） | — | 259723 | 258311 | 259929 |
| `ctx_sw` | 5193 | 4837 | 4926 | 5068 |
| `ut_created` / `ut_active` | 5 / 1 | 5 / 1 | 5 / 1 | 5 / 0 |
| `pf_demand` | 92889 | 92969 | 92762 | 93046 |
| `pf_cow` | 0 | 0 | 0 | 0 |
| 串口 `[UTHREAD] created` 条数 | 2 | 2 | 2 | 2 |
| `forkdbg_cpu` | `{0: 8}` | `{0: 8}` | `{0: 8}` | `{0: 8}` |

解读：
- 约 9.3 万次按需缺页、约 5,000 次上下文切换分摊到 400+ 秒并不高；主要 CPU 时间消耗在 CPU0 上的软件渲染循环。
- 修前每次私有页表映射/保护/换出都同步等 CPU1 ACK，259,475 次 shootdown 与 259,478 次 ACK 几乎一一对应；修后剩余 386 次来自内核根页表或非当前 CR3 的保守路径。
- SMP1 下 `tlb_sd=0`、`ipi_ack1=0`，`tlb_skip=259929`（同样命中本核当前私有 PML4 判定，但没有其他核需要通知）。

## 4. 代码改动

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/vmm64.c` | 新增 `vmm64_pml4_is_private_user()`：仅在内核态、`pml4 != kernel_pml4` 且 `pml4 == (cr3 & ~0xFFF)` 时跳过 `VMM_FLUSH_OTHERS()` 并递增 `g_tlb_shootdown_skipped`；应用于 `vmm64_map_page_impl()` 大页/普通路径、`vmm64_unmap_page()`、`vmm64_protect_page()` 大页/普通路径、`vmm64_swap_out()`。`HEPU_HOST_TEST` 下恒返回 0；新增 `vmm64_tlb_skipped_count()`。 |
| `kernel/arch/x86_64/lib64.c` | 用户按需缺页/COW 成功路径计数。 |
| `kernel/arch/x86_64/process64_full.c` | `process64_total_context_switches()`。 |
| `kernel/arch/x86_64/desktop64.c` | 会话结束打印 `[SMPSTAT]` 汇总。 |
| `rootfs/usr/bin/xash-session.sh` | 启动 Xorg 前 `export LP_NUM_THREADS="${LP_NUM_THREADS:-1}"`、`LIBGL_ALWAYS_SOFTWARE=1`、`GALLIUM_DRIVER=llvmpipe`；移除脚本末尾无效的 `export LP_NUM_THREADS=0`。 |
| `tools/perf_smp_probe.py` | 新增 P2 采样探针：QMP 取每 vCPU 宿主 TID，读 `/proc/<qemu>/task/<tid>/stat`，按串口阶段归档 vCPU 占用；解析 `[SMPSTAT]`、`[UTHREAD] created`、`[FORKDBG] cpu=`。 |

固定进程/线程假设（TLB 快速路径成立前提）：64 位进程私有隔离 PML4 由单核按 `cpu_id` 调度，进程内 uthread 同核运行；未启用 PCID，写 CR3 刷新该核全部非全局 TLB 项；用户页不设全局位。若以后启用 PCID、跨核共享用户地址空间或给用户页设 G 位，必须重新审视 `vmm64_pml4_is_private_user()`。

## 5. 复现命令

```bash
# 64 位构建
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -C kernel/arch/x86_64 -j2
python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin

# SMP2 采样（模板；每个工作目录对应上表一轮）
python3 tools/perf_smp_probe.py --img /tmp/hepu-perf.img --smp 2 \
  --workdir /tmp/hepu_perf_lp1_nosd_runN --interval 2 --timeout 900

# SMP1 对照
python3 tools/perf_smp_probe.py --img /tmp/hepu-perf.img --smp 1 \
  --workdir /tmp/hepu_perf_smp1_final --interval 2 --timeout 900

# 文档检查
python3 tools/gen_docs_index.py && python3 tools/check_docs.py
```

## 6. 回归与遗留

- **64 位内核构建**：`make -C kernel/arch/x86_64 -j2` 成功；`check_boot_layout.py` 通过（输出 95.92%，margin 58880）。
- **门禁回归**：SMP1 1 轮 + 最终配置 SMP2 2 轮全部 PASS，13 项检查全部通过，`forbidden_counts` 全 0。
- **主机端测试（`tools/host-tests/run_host_tests.sh`）**：20 项通过、3 项失败。新增相关的 `aspace`（含 `vmm64_pml4_is_private_user` 的 `HEPU_HOST_TEST` 分支）**PASS**。3 项失败均为未触碰文件的既有问题：
  - `uaccess` 链接失败：`user_access64.c:180 undefined reference to vmm64_cow_break`（本轮未改 `user_access64.c`，该测试未链接 `vmm64.c`）。
  - `fsck` 编译失败：`tools/host-tests/fsck_test.c` 调用 `check_inode(&in, 5)` 参数个数与 `ext2_fsck64.c` 新签名不符。
  - `utf8` 编译失败：`kernel/arch/x86_64/hs_text_utf8.c` 不存在。
- **未解决/风险**：
  - 宿主无 KVM、仅 2 vCPU；墙钟波动大（最终配置两轮相差 48.7 s），基线仅 1 轮；TLB skip 与 LP=1 的墙钟收益均未单独隔离。
  - 未直接采集帧间隔（需要游戏/渲染侧帧计时插桩）；vCPU1 仍只跑 `residentd`+idle；让 Xorg/Xash 的 uthread 真正并行需要多核用户线程调度，属后续 P3/P4。
  - SMP1 第一轮启动在 Stage2 `Page tables built, enabling paging...` 后约 1.5 s QEMU 以 rc=0 退出、门禁 FAIL；随后同镜像/同内核的短测与完整重跑（457.4 s）均 PASS，原因未复现，记录为待观察启动瞬态。
  - 既有工程债仍在：`HEPU_EXEC_MAX_ARGC=16`、`fork_child/kbeat` 槽残留、1 GB OOM、Xorg dbus 噪声、G0b 独立游戏镜像脚本、32 位全量回归本轮未重跑（改动均在 `kernel/arch/x86_64/` 与 64 位 rootfs 脚本）。