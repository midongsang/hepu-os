---
title: "C2 进展：并发安全 TLB shootdown 与共享页表锁（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：并发安全 TLB shootdown 与共享页表锁（2026-12-23）

> 依据：[C2_MULTICORE_UTHREAD_SPIKE_2026-12-23.md](C2_MULTICORE_UTHREAD_SPIKE_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮只收口 `OPEN-C2-01` 的并发/中断安全与 PTE 竞态部分；`OPEN-C2-02/03` 与 PCID 仍未完成，不宣称通用多核用户线程已经完成。

## 结论

- **专用 TLB shootdown 通道已落地**：不再借用通用 `g_ipi_slot` / `smp_ipi_wait_ack()`，改为 `g_tlb_lock` 串行化发起者、全局 `seq` + 每目标核 `req_gen/req_addr/done_gen`，目标核在 IPI handler 中先 `invlpg`（va=0 则整表 flush）并 `mfence` 后写 `done_gen`。等待期间用 LAPIC `TPR=0x40` 屏蔽低优先级中断并开中断，只放行 0x50 IPI，避免发起者 IF=0 等 ACK、或双方同时在等锁/等 ACK 的对称死锁；超时前每 0x100000 次重发目标 IPI。
- **共享 PML4 登记改为带锁引用计数**：`g_shared_pml4` 从 4 个无锁槽扩为 16 个带引用计数槽，`enter/leave` 由 `g_shared_pml4_lock` 串行化；查询侧无锁扫描，未命中时仍按“非私有”保守走 shootdown。
- **叶子 PTE 修改串行化**：`vmm64_map_page/unmap/protect` 用 `g_vmm_pte_lock` 保护页表修改和本核 `invlpg`；跨核 shootdown 在解锁后执行，避免“持锁等 IPI、目标核关中断自旋等锁”。新增 `vmm64_map_page_if_absent()`，缺页竞态时只有一个核写入 PTE，失败的一方释放自己刚分配的物理页并冲销配额。
- **远程首次按需分页去 hack**：移除 `ut_try_offer_remote()` 中 BSP 预触摸远程线程栈顶页的权宜逻辑；SMP2 探针仍 PASS，证明 AP 首次 `#PF` 可走完新 shootdown 通路。
- **门禁**：`GATE64-SHELL smp=1/2 PASS`、`GATE64-DESKTOP smp=2 PASS`；三次串口均无 `[TLB] WARN`、无 `PANIC`；SMP2 探针仍有 `[UTREMOTE] dispatch/exit`。
- **最终内核**：`1,394,592 B`，sha256 `30ebdc239620cf394467d5e91044ca23ec86620c327ad98383556d486ae130bc`；`check_boot_layout.py` 为 `1394592/1441792 bytes (96.73%), margin=47200`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/apic64.c` | 新增 `apic64_get_tpr()` / `apic64_set_tpr()`，读写 LAPIC TPR MMIO。 |
| `kernel/arch/x86_64/smp.c`、`smp.h` | 新增 `smp_tlb_shootdown(uint64_t virt)`、专用 generation 通道与 `g_tlb_ipi_window`；`smp_ipi_handler()` 先处理专用 TLB 请求（invlpg+`mfence` 后 ack）；旧 `IPI_MSG_TLB_FLUSH` 在 ack 前 invlpg；`IPI_MSG_RESCHEDULE` 在 TLB 等待窗口内跳过调度；`smp_ipi_send_others()` 排除当前核、`smp_ipi_send()` 允许发往 BSP。 |
| `kernel/arch/x86_64/vmm64.c` | `vmm64_flush_tlb_others()` 改调 `smp_tlb_shootdown()` 并累计 `g_tlb_shootdowns`；共享 PML4 表扩容/引用计数/加锁；`g_vmm_pte_lock` 串行化 `map/unmap/protect` 的叶子页表修改；新增 `vmm64_map_page_if_absent()`。 |
| `kernel/arch/x86_64/fs_mm_sys.c` | `mm64_lazy_alloc_page()` 改用 `vmm64_map_page_if_absent()`；返回“已被并发缺页者映射”时释放本核物理页并冲销 1 页配额。 |
| `kernel/arch/x86_64/uthread64.c` | 移除 `ut_try_offer_remote()` 中 BSP 预触摸远程线程栈顶页的 `mm64_ensure_user_page` 逻辑。 |

## 2. 并发语义说明

1. `smp_tlb_shootdown()` 先在 TPR 窗口内抢 `g_tlb_lock`；若另一核正持锁等本核 ACK，本核在等锁期间仍能收 0x50 IPI 并回写 `done_gen`，因此不会互锁。拿到锁后结束第一次窗口、写 generation、投递 IPI，再开第二次窗口等待全部 `done_gen >= seq`。
2. `g_vmm_pte_lock` 持锁期间只做页表内存读写、页表页分配和本核 `invlpg`，不等待其它核；`VMM_FLUSH_OTHERS()` 在解锁后执行。`vmm64_shared_pml4_enter/leave` 使用独立锁，不与 PTE 锁嵌套。
3. `vmm64_shared_pml4_enter/leave` 在 runner 切/退共享 PML4 时调用；进入前加引用，退出时减引用，同一个 PML4 多核共享不会因一方退出而提前取消共享标记。
4. 缺页并发路径：两核同时看到未 present → 各自分配清零页 → 都调用 `vmm64_map_page_if_absent()`；锁内第二个核看到 PTE 已存在返回 1，释放自己的页并冲销配额，避免旧实现“后写覆盖前写、物理页泄漏/配额重复计数”。

## 3. 验证结果

证据目录：[evidence-c2-tlb-2026-12-23](evidence-c2-tlb-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`，仅既有 `smp.c` sign-compare warning） | `build_info.txt` |
| 布局检查 | PASS（`1394592/1441792 bytes (96.73%), margin=47200`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`c0=242155520 c1=245497856 total0=244482959 total1=248196333 ms=1003 join=0,0` | `serial-shell-smp1.txt`、`smp-spin-smp1.txt`、`gate64-shell-smp1.log` |
| `gate64.py --mode shell --smp 2` | PASS；`c0=737607680 c1=354811904 total0=742312303 total1=357194073 ms=1002 join=0,0`；`[UTREMOTE] dispatch tid=0x3FD owner=0x1 cpu=0x1`、`[UTREMOTE] exit tid=0x3FD cpu=0x1`（与 BSP 日志局部交错） | `serial-shell-smp2.txt`、`smp-spin-smp2.txt`、`gate64-shell-smp2.log` |
| `gate64.py --mode desktop --smp 2` | PASS；`[SB22] tlb shootdowns=0x1` | `serial-desktop-smp2.txt`、`gate64-desktop-smp2.log` |
| WARN/PANIC 检查 | 0 次 `[TLB] WARN`，0 次 `PANIC` | `summary-c2-tlb.json` |

## 4. 未闭环（仍登记 `OPEN-C2-01/02/03`）

- **`OPEN-C2-01` 剩余**：PCID 仍未启用（`CR4=0x620`）；缺少专门的 BSP/AP 同时 `mmap/munmap` 与缺页压力探针（本轮仅由 `smp_spin` 远程首次栈 `#PF` 覆盖到真实 shootdown 路径）；`smp_tlb_shootdown()` 超时后只打印 `[TLB] WARN` 并返回 -1，调用方仍继续映射，极端调度下需重试/降级策略；跨核串口输出仍无锁，`[UTREMOTE] exit` 日志会与 BSP 日志交错。
- **`OPEN-C2-02`**：`g_ut[]`、`g_ut_cur[]`、远程 offer/active/owner、`clear_tid`、futex 等跨核状态仍无锁；远程线程阻塞/唤醒/多线程并发尚未通用化。
- **`OPEN-C2-03`**：fork 子进程仍固定父核，跨核 fork 返回与 `wait4` 未验证。

## 5. 下一步

1. 给 `uthread64.c` 落每 owner/线程状态锁与生命周期引用计数，明确远程阻塞/唤醒/exit/clear_tid/futex 的加锁顺序（`OPEN-C2-02`）。
2. 解除 fork 子进程父核固定，补 SMP2 跨核 fork/wait4 探针（`OPEN-C2-03`）。
3. 补 BSP/AP 并发 map/unmap/fault 压力探针并评估是否启用 PCID；之后再谈去掉 `smp_spin` opt-in 和 `LP_NUM_THREADS=2` A/B。
