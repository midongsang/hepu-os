---
title: "C2 进展：共享 PML4 并发映射压测与 TLB 超时兜底（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：共享 PML4 并发映射压测与 TLB 超时兜底（2026-12-23）

> 依据：[C2_TLB_SHOOTDOWN_2026-12-23.md](C2_TLB_SHOOTDOWN_2026-12-23.md)、[C2_REMOTE_LIFECYCLE_2026-12-23.md](C2_REMOTE_LIFECYCLE_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮收口 `OPEN-C2-01`：BSP/AP 并发 map/unmap/fault 压测、shootdown 超时重试与降级、剩余 C2 多段内核打印整行锁，并记录 PCID 不启用理由。

## 结论

- **并发映射压测落地**：新增 `m1_smp_spin_tlb`，BSP 主线程与 AP 远程 uthread 在同一共享 PML4 上并发做 80 轮「匿名 mmap → 逐页缺页写读 → `mprotect` 只读/恢复 → `munmap`」，双向触发跨核 shootdown；SMP1、SMP2 均 `[M1:smptlb] RESULT: PASS`，SMP2 串口有 `[UTREMOTE] dispatch` 实证 worker 在 AP 上运行。
- **shootdown 超时重试/降级**：`smp_tlb_shootdown()` 等待改为 3 轮有限重试，每轮前后对未 ACK 目标重发 0x50；仍有目标超时则把该 VA 记入目标核的 lock-free stale 位图（64 槽，满则置整表刷新标志），返回 -1，不再持锁无限自旋。目标核下一次进入 0x50 IPI 时先补做 stale `invlpg`（或重载 CR3 整表刷新）再 ACK，保证延迟失效的映射/释放仍被正确冲刷。
- **剩余 C2 多段打印整行锁**：`[UTHREAD] created`、`[UTHREAD] thread exit`、`[UT] exit`、`drop unmapped tid`、`[TLB] WARN` 均改整行 `print_lock` + nolock 输出，避免与另一核日志交错。
- **构建期启动布局回归修复**：新增 TLB stale 缓冲区使内核 BSS 越过了 Stage2 固定页表区 `0x2E00000`，内核 BSS 清零覆盖页表导致启动复位循环；`check_stage2_bss.py` 规则 2 报错暴露该问题。已将 Stage2 `PT_BASE` 移至 `0x2F00000`（仍在 48MB 引导映射内），同步 `pmm64_init` 保留区、`tools/boot_layout.env` 与检查脚本；最终内核 `__bss_end=0x2e001e0`，布局检查通过。
- **PCID 决策（记录理由）**：当前 `CR4=0x620` 未置 PCIDE。C2 当前每进程地址空间切换仍靠重载 CR3 全刷，远程 shootdown 按虚拟地址 `invlpg` 已满足正确性；启用 PCID 需同时引入 per-process PCID 分配、地址空间复用前的 PCID 回收全刷、切换路径与远程 shootdown 按 PCID 目标化，否则会留下跨进程陈旧 TLB 项。该优化不阻塞 C2 通用线程迁移，保留为后续性能项。
- **门禁**：最终内核 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`（重复两轮）、`GATE64-DESKTOP smp=2 PASS`；0 PANIC、0 `[TLB] WARN`、0 `cancel timeout`。
- **最终内核**：`1,400,032 B`，sha256 `39cbb50f00c43efda93dd736e846d4c0e877fa78015f0f72c1d57b5bcdba49b0`；镜像 `/tmp/hepu_c2_multi.img` sha256 `3b1f01e5db1d4e02cada02968ed461e5680ff50b70323f43e18c440bc2b92d54`；`check_boot_layout.py` 为 `1400032/1441792 bytes (97.10%), margin=41760`；`check_stage2_bss.py` 6 条规则全 PASS。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/smp.c` | `smp_tlb_shootdown()` 3 轮重试 + 每轮重发；超时 VA 记入目标核 stale 位图/整表刷新标志；`smp_ipi_handler()` 先 drain stale 再处理当前请求；`g_tlb_timeouts` 计数；`[TLB] WARN` 整行锁。 |
| `kernel/arch/x86_64/uthread64.c` | `[UTHREAD] created/thread exit/drop unmapped`、`[UT] exit` 整行打印锁。 |
| `user/apps/linux_m1/smp_spin_tlb.c` | 新增 BSP/AP 共享 PML4 并发 mmap/mprotect/munmap/fault 压测探针。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入 `smp_spin_tlb`，SMP2 断言 dispatch 且无 `[TLB] WARN`。 |
| `tools/hepboot/x86_64/stage2_64.S`、`tools/boot_layout.env`、`tools/check_stage2_bss.py` | Stage2 `PT_BASE` 从 `0x2E00000` 移到 `0x2F00000` 并同步检查脚本。 |
| `kernel/arch/x86_64/pmm64.c`、`kernel/arch/x86_64/kheap64.c` | PMM 保留区改为 `0x2F00000..0x2F07FFF`，同步注释。 |
| `docs/status/evidence-c2-tlb-stress-2026-12-23/` | 构建信息、四条门禁日志/串口、`smp_spin_tlb` 摘录与 JSON 摘要。 |

## 2. 实验暴露的问题与处理

1. **Stage2 页表被 BSS 清零覆盖**：首轮加完 stale 数组后镜像构建报 `pmm64_init 未保留 Stage2 页表物理区 0x2F00000..0x2F08000`（`check_boot_layout.py`），进一步核对 `check_stage2_bss.py` 发现 `__bss_end=0x2e001e0` 已越过旧 `PT_BASE=0x2E00000`，启动即刻复位循环。将 `PT_BASE` 上移到 `0x2F00000` 并更新 PMM 保留后恢复。
2. **超时后旧请求被新 generation 覆盖**：原实现超时返回 -1 后调用方继续映射/释放，目标核若稍后才处理新 IPI，只会 invlpg 新 VA，旧 VA 的 TLB 项残留。现在超时先把旧 VA 放入目标核 stale 位图；接收端在任何 0x50 IPI 入口先冲刷 stale 再 ACK 当前请求，位图满则整表刷新。

## 3. 验证结果

证据目录：[evidence-c2-tlb-stress-2026-12-23](evidence-c2-tlb-stress-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1400032/1441792 bytes (97.10%), margin=41760`）；Stage2 BSS 6 规则 PASS | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`smp_spin_tlb` PASS；0 PANIC/0 TLB WARN | `gate64-shell-smp1.log`、`serial-shell-smp1.txt`、`smp-spin-tlb-smp1.txt` |
| `gate64.py --mode shell --smp 2`（两轮） | PASS；`smp_spin_tlb` PASS 且有 AP `[UTREMOTE] dispatch`；0 PANIC/0 TLB WARN | `gate64-shell-smp2.log`、`serial-shell-smp2.txt`、`smp-spin-tlb-smp2.txt`、`gate64-shell-smp2-repeat.log`、`smp-spin-tlb-smp2-repeat.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 TLB WARN | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 摘要 | JSON 汇总 | `summary-c2-tlb-stress.json` |

## 4. 边界与下一步

- **`OPEN-C2-01` 已闭环**（PCID 不启用理由已记录，保留为后续性能优化）；C2 继续收口 `OPEN-C2-02`：去掉 `smp_spin` opt-in、拆细 `g_ut_lock`、fork 放置均衡与父在 AP 定向验证、长内核 syscall 中 owner 退出取消边界。
- **`OPEN-EXEC-02`**：仍观察中，本轮门禁无偶发复位。
- 下一步完成 `OPEN-C2-02` 边界后，进入通用用户线程迁移与 `LP_NUM_THREADS=2` A/B、G3 验收。
