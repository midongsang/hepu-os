---
title: "C2 状态：多核用户线程设计 spike（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 状态：多核用户线程设计 spike（2026-12-23）

> 依据：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2**。
> 目标：先用最小 opt-in 实现验证同进程两个自旋用户线程能否真正分跑两 vCPU，同时审计同 PML4 多核并发的 TLB shootdown/PCID 与锁前提，用实测决定是否投入 5–10 天做通用跨核实现。

## 结论

**C2 spike 成立，进入 C2 通用实现。**

- **双线程真实分跑两核**：`/bin/m1_smp_spin.elf` 在 `gate64.py --mode shell` 中：
  - SMP1：`c0=245301248 c1=250347520 total0=247438915 total1=252821873 ms=1004 join=0,0`，`[M1:smp] RESULT: PASS`；宿主 QEMU 线程 CPU ticks `7508:142 7504:12 7506:4`。
  - SMP2：`c0=757923840 c1=365166592 total0=762755826 total1=367318290 ms=1002 join=0,0`，`[M1:smp] RESULT: PASS`；串口出现 `[UTREMOTE] offer tid=0x3FD owner=0x1 cpu=0x1`、`[UTREMOTE] dispatch tid=0x3FD owner=0x1 cpu=0x1 rip=0x6412670D`、`[UTREMOTE] exit tid=0x3FD cpu=0x1`；宿主 QEMU 线程 CPU ticks `7314:140 7315:100 7310:18 7312:5`。
  - 两线程合计计数速率 SMP1 约 `4.98e8/s`、SMP2 约 `1.13e9/s`（约 **2.26x**）；SMP2 第二条宿主 QEMU vCPU 线程 ticks 明显上升（12→100），可确认不是单核轮转。
- **门禁**：最终内核下 `GATE64-SHELL smp=1: PASS`、`GATE64-SHELL smp=2: PASS`（全量前序 M1 探针均 PASS）、`GATE64-DESKTOP smp=2: PASS`。
- **最终内核**：`1,393,120 B`，sha256 `412f71e67237be90ab08b0fbdf490fc45e92019025af05792c1b89be14056efd`；`check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` 为 `1393120/1441792 bytes (96.62%), margin=48672`；`/tmp/hepu_c2.img` LBA1800 内核切片哈希与最终内核一致。
- **判定边界**：本提交是 **spike**，只对可执行文件路径含 `smp_spin` 的测试进程 opt-in；不是通用跨核 `uthread` 实现，不宣称 Xorg/Xash/桌面已经多核并行，也不宣称 `LP_NUM_THREADS=2` 已收益。发现的通用前置缺口已登记 `OPEN-C2-01/02/03`。

## 1. 实现落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | `uthread_t` 新增 `run_cpu`/`remote_cpu`/`remote_saved_rsp`；新增每 AP 一个 `uthread_runner` 内核进程、`ut_try_offer_remote()`、`ut_remote_claim()`、`ut_remote_run_slot()`、`ut_remote_resume_runner()`；远程线程退出路径清 clear_tid/futex/状态后切回 runner 内核栈；`ut_find_ready64/32` 与调度/退出路径过滤 `run_cpu>=0 || remote_cpu>=0` 的线程；`uthread_timer_tick` 的 AP 远程分支只保存现场不轮转；BSP tick 在 owner 有 READY 64 位兄弟线程时 offer 一条并预触摸其栈顶页。 |
| `kernel/arch/x86_64/entry_64.S` | 新增 `uthread_remote_enter64`（保存 runner callee-saved/内核 RSP，构造 iretq 帧进入用户态）与 `uthread_remote_resume`（切回 runner 栈恢复返回）。 |
| `kernel/arch/x86_64/vmm64.c` | 新增 `g_shared_pml4[4]` 与 `vmm64_shared_pml4_enter/leave`；`vmm64_pml4_is_private_user()` 对已登记共享 PML4 返回 0，强制走跨核 shootdown。 |
| `kernel/arch/x86_64/smp.c` | `smp_timer_tick` 与 `IPI_MSG_RESCHEDULE` 在 `uthread_remote_active_cpu(cpu)` 时跳过进程调度；`smp_ipi_send()` 允许向 BSP 发 IPI；`smp_ipi_send_others()` 改为排除当前核（含 AP→BSP）。 |
| `kernel/arch/x86_64/syscall64_simple.c` | 新增 `syscall64_percpu_addr(cpu)` 供 runner 设置 `KERNEL_GS_BASE`。 |
| `kernel/arch/x86_64/user_process.c` | 新增 `user_process_set_proc64_slot`、`user_process_slot_page_table`、`user_process_slot_exe_contains`；`user_process_create_elf` 对 exe 路径含 `smp_spin` 的进程调用 `uthread_remote_init()`。 |
| `user/apps/linux_m1/smp_spin.c` | 新增 C2 探针：两条 pthread 自旋线程各自推进本地计数并写 `g_ctr[id]`，主线程 3s 内确认两条都推进，再测 1s 窗口增量，要求 `join=0,0` 且两线程增量都 >0。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh` | 构建并打包 `/bin/m1_smp_spin.elf`。 |
| `tools/regress/gate64.py` | 在 `ipc_client` 后、`wait4_test` 前执行 SMP1/SMP2 探针；采样宿主 `/proc/<pid>/task/<tid>/stat` 得每 vCPU 线程 ticks 写入 `smp-spin-smpN.txt`；SMP2 额外要求出现 `[UTREMOTE] dispatch` 与 `[UTREMOTE] exit`。 |

## 2. 暴露并修复的前置缺陷（spike 内已闭环）

### 2.1 共享 PML4 的私有页表快速路径前提失效（`C2-TLB-SHARE-01`）

**现象**：`vmm64_pml4_is_private_user()` 原本假设“非内核用户 PML4 只被单核使用”，对私有用户页表修改只做本核 `invlpg`，不发 shootdown。两核同时装入同一 owner PML4 后该前提失效；若 AP 映射/解除映射，BSP TLB 会残留旧项。spike 先加入 `g_shared_pml4` 登记，使共享期间所有映射修改走跨核 shootdown。

**随之暴露的 IPI 缺陷**：加入共享 PML4 保护后 SMP2 探针卡死（`c0=0`、无 `[UTREMOTE]`，HMP 显示 CPU1 CPL=0、IF=0、CR3=0x3A67000、RIP=`smp_ipi_wait_ack`；现场见 `diagnosis-smp2-ipi-selfwait-hmp.txt`）。根因是 AP 首次进用户栈触发 `#PF` 按需分页，路径调用 `vmm64_flush_tlb_others()` → `smp_ipi_send_others()`；旧的 `smp_ipi_send_others()` 只跳过 BSP、不跳过当前 AP，于是 AP 给自身 IPI 槽置 pending 并发自 IPI，而 AP 当时 IF=0 无法接收自身 IPI，`smp_ipi_wait_ack()` 里死等；同时 `smp_ipi_send()` 硬拒 `target==bsp_cpu_id`，AP 也无法真正通知 BSP。

**修复**：
1. `smp_ipi_send_others()` 跳过 `smp_get_current_cpu()` 而不是固定跳过 BSP，并允许 `smp_ipi_send()` 向 BSP 发送。
2. spike 在 `ut_try_offer_remote()` offer 前由 BSP 预触摸远程线程栈顶一页（`mm64_ensure_user_page(pt, rsp-8, 1)`），确保探针远程线程进入用户态后不因首次栈访问在 AP 触发按需分页；更多新栈页的远程按需分页需等通用 shootdown 完成后放开。
3. 共享 PML4 保护保留并进入最终验证；SMP2 修复后探针与完整 `gate64 shell` PASS。

**未闭环部分**：若 BSP 与 AP 同时发起同步 shootdown 且都在 IF=0 下忙等对方 ACK，仍可能互锁；`smp_ipi_send_others()` 在目标槽忙时会丢 IPI；`vmm64_flush_tlb_others()` 在 `sent<=0` 直接返回；当前 `CR4=0x620` 未启用 PCID（CR3 切换整体刷 TLB），未来启用 PCID 需按代/目标重新设计 shootdown。登记为 `OPEN-C2-01`。

## 3. 审计结论（通用 C2 实现的前置条件）

1. **TLB / PCID**：共享 PML4 已有登记门禁，但 `g_shared_pml4[4]` 的 enter/leave 无锁、容量固定 4；仅验证了单 owner 场景。远程线程栈预触摸是 spike 权宜，不是通用按需分页方案；通用实现需可重试、可并发、可被中断打断的 shootdown，以及在共享 PML4 下安全处理远端 `#PF` 映射/解除映射。PCID 当前未启用，启用前必须重做 shootdown 策略。已登记 `OPEN-C2-01`。
2. **uthread 锁与状态机**：`g_ut[]`、`g_ut_cur[]`、`g_remote_offer/active/owner`、`run_cpu`/`remote_cpu`、`clear_tid`、`futex_bitset`、`uthread_futex_wake*`、`user_process_clone_untrack`、`ut_restore_syscall64` 等跨核读写尚无自旋锁保护。spike 依赖“同一 owner 一次只 offer 一条、远程线程不阻塞不做 futex 只退出、探针 exe opt-in、单 owner 顺序创建”等限制才成立；通用实现需先设计每 owner/每线程状态锁与 clear_tid/futex/exit 顺序，再放开远程阻塞/唤醒/多线程同时迁移。已登记 `OPEN-C2-02`。
3. **fork 子进程与 wait4**：`process64_enqueue_pid()` 仍把 `parent_pid>0` 的 fork 子进程固定到发起核（仅 udesk idle 特例改绑在线 AP），AP 上的 fork 返回路径和跨核 `wait4` 尚未验证；本轮 spike 未解除该固定，也不把 SMP2 现有 `wait4_test` 当作跨核 fork 证据。已登记 `OPEN-C2-03`。
4. **调度/日志**：AP 远程线程窗口内 `smp_timer_tick` 与 `IPI_MSG_RESCHEDULE` 跳过 `process64_schedule`，runner 独占 AP，尚未支持 AP 同时跑普通进程；跨核串口输出无锁，偶有日志行拼在一起（如 `[UTREMOTE] exit` 与 `[UTHREAD] thread exit`），属观测输出问题，不影响探针结果。

## 4. 证据

证据目录：[evidence-c2-2026-12-23](evidence-c2-2026-12-23/)。

- `summary-c2.json`：C2 spike 汇总（内核哈希、SMP1/SMP2 探针计数与速率、宿主 vCPU ticks、远程 dispatch/exit 标记、未闭环项）。
- `smp-spin-smp1.txt`、`smp-spin-smp2.txt`：`gate64.py --mode shell` 中 `m1_smp_spin.elf` 完整输出与 `[HOST-VCPU-TICKS]`。
- `serial-shell-smp1.txt`、`serial-shell-smp2.txt`、`serial-desktop-smp2.txt`：三次门禁完整串口。
- `gate64-shell-smp1.log`、`gate64-shell-smp2.log`、`gate64-desktop-smp2.log`：shell UP/SMP2 与 desktop SMP2 门禁结果。
- `diagnosis-smp2-ipi-selfwait-hmp.txt`：加入共享 PML4 保护后、IPI 修复前的 QEMU HMP dump（CPU1 停在 `smp_ipi_wait_ack`，IF=0，CR3=owner PML4）。
- `build_info.txt`：最终内核大小/sha256/boot-layout 与测试镜像内核切片一致性。

## 5. 回归结果

| 门禁 | 结果 | 证据 |
|---|---|---|
| 主机编译探针 | PASS（`tools/build_m1_suite.sh` 生成 `smp_spin.elf`） | `smp-spin-smp1.txt`/`smp-spin-smp2.txt` 装载记录 |
| `gate64.py --mode shell --smp 1` | PASS（`GATE64-SHELL smp=1: PASS`） | `serial-shell-smp1.txt`、`gate64-shell-smp1.log` |
| `gate64.py --mode shell --smp 2` | PASS（`GATE64-SHELL smp=2: PASS`） | `serial-shell-smp2.txt`、`gate64-shell-smp2.log` |
| `gate64.py --mode desktop --smp 2` | PASS（`GATE64-DESKTOP smp=2: PASS`） | `serial-desktop-smp2.txt`、`gate64-desktop-smp2.log` |
| 布局检查 | PASS（`1393120/1441792 bytes (96.62%), margin=48672`） | `build_info.txt` |

## 6. 下一步

1. **C2 通用实现**（按 `OPEN-C2-01/02/03` 顺序先修前置）：并发安全 shootdown（含 AP→BSP/对称互锁、槽忙重试、PCID 评估）→ uthread 状态锁与远程阻塞/唤醒/退出/clear_tid/futex 语义 → 解除 fork 子进程父核固定并验证跨核 fork 返回与 `wait4` → 去 opt-in，将 `LP_NUM_THREADS=2` 纳入 A/B 并用 G3 桌面/Xash 回归验证收益。
2. **不改变路线主次**：C2 通用实现完成后按 [CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 顺序进入 C3 音频 OSS；P4 GPU 仍后置。

## 7. 关联文档

- [CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)
- [ROADMAP.md](../planning/ROADMAP.md)
- [OPEN_BUGS.md](OPEN_BUGS.md)
- [C1_FUTEX_BLOCK_2026-12-23.md](C1_FUTEX_BLOCK_2026-12-23.md)
