---
title: "C2 进展：解除 fork 子进程父核固定与跨核 fork 返回/等待（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：解除 fork 子进程父核固定与跨核 fork 返回/等待（2026-12-23）

> 依据：[C2_UTHREAD_LOCKS_2026-12-23.md](C2_UTHREAD_LOCKS_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮闭环 `OPEN-C2-03` 的核心目标：fork 子进程不再固定父核，真实在 AP 上运行，并验证父进程跨核 `wait4` 收尸、信号/退出唤醒与外部 `exec`。

## 结论

- **解除 fork 子进程父核固定**：`process64_enqueue_pid()` 在 `parent_pid>0` 时保留 udesk 桌面 idle 特例（仍强绑第一在线 AP），一般 fork 子进程选择首个在线、未被远程 uthread 占用、未处于 direct-wait 的其他 CPU；没有可用其他核才留在当前核。`parent_pid==0` 普通进程保持原分配逻辑。
- **父核不再抢回已跨核就绪的子进程**：`process64_migrate_same_core_child()` 若发现子进程 `cpu_id` 指向另一在线核且 AP 调度就绪，直接返回 0；父进程 `waitpid` 改为轮询等待 `ZOMBIE`，不把子进程迁回父核。
- **AP 上 fork 子进程真实运行**：最终 SMP2 shell 门禁中 10 次 `[FORKTRAMP]` 全部为 `cpu=0x1`（含 `idx=0x6`、`idx=0x7`）；SMP1 全部为 `cpu=0x0`。`forktest`、`fork_sig_test`、`dup_test`、`clone_stress`、`wait4_test`、`smp_spin`、`smp_spin_wait` 与外部 `hello` 全部 PASS。
- **修复跨核 fork/调度暴露的三个内核根因**（详见第 2 节）：每进程/每远程线程中断栈 `TSS.RSP0` 同步；AP 定时器嵌套调度踩栈；fork 退出后 `running_on` 过早清理导致 PCB 提前复用。
- **门禁**：最终内核 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`；0 `PANIC`、0 `[TLB] WARN`。
- **最终内核**：`1,397,344 B`，sha256 `b9d4dc9dc363d050e8da0cdac4ccc8951b0e6b08cdd7d3e9f3856f2bf27d227d`；镜像 `/tmp/hepu_c2_fork_final.img` sha256 `aaede73334d2073614a4436acda1c980a24dfe07b9041c6cc3b66ca22df90cfd`；`check_boot_layout.py` 为 `1397344/1441792 bytes (96.92%), margin=44448`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/process64_full.c` | `process64_enqueue_pid()` 解除一般 fork 子进程父核固定（保留 udesk 特例，跳过远程 uthread/direct-wait 占用核）；`process64_migrate_same_core_child()` 不抢回跨核 READY 子进程；`process64_set_syscall_stack()` 同步 `gdt64_set_kernel_stack(top)` 更新本核 `TSS.RSP0`；新增 `g_switch_old_idx[16]` 与 `process64_retire_switched_old()` 延迟清旧进程 `running_on`；`process64_fork_exit_to_scheduler()` 不再在切换前清 `running_on`（direct-wait 分支保留原语义）；删除临时 `[XFRK]`/`[XSCH]` 调试打印。 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_sleep`、pipe 非阻塞让出、SMP1 waitpid 让出三处在调用 `process64_schedule()` 前不再 `sti`，保持 IF=0 完成上下文切换，之后再 `sti; hlt; cli` 等 tick。 |
| `kernel/arch/x86_64/syscall64_simple.c` | `syscall64_fork_user_prepare()` 开头调用 `process64_retire_switched_old(cpu)`，承接新 fork 子进程作为切换后第一段 C 代码的延迟清理点。 |
| `kernel/arch/x86_64/uthread64.c` | `ut_remote_run_slot()` 在 AP runner 进入远程线程前把 `TSS.RSP0` 设为该线程自己的 `t->kstack_top`，避免远程线程中断踩 runner 恢复点或共享全核栈。 |
| `tools/regress/gate64.py` | SMP2 门禁新增断言：`forktest` 与 `fork_sig_test` 输出必须含 `[FORKTRAMP] cpu=0x1`，否则 gate 失败并保留证据。 |
| `docs/status/evidence-c2-fork-cross-core-2026-12-23/` | 最终构建信息、三条门禁日志/串口、跨核 `FORKTRAMP` 摘录、`smp_spin_wait` 输出与 `summary-c2-fork-cross-core.json`。 |

## 2. 三个根因与修复

1. **跨核用户中断栈共享**：旧 `process64_set_syscall_stack()` 只切 `%gs:0x00` 的 syscall 栈，不更新本核 `TSS.RSP0`。AP 轮转用户进程时，从用户态进入中断仍按旧共享 TSS 栈切栈，两个核互踩内核栈，逐步出现 `PANIC-0D rip=canary`、`PANIC-06 rip=0x4B`。现在每次切换同步 `gdt64_set_kernel_stack(top)`；无 PCB 栈的 idle 回落到 `gdt64_kstack_top_for_cpu(cpu)`；远程 uthread 在 `ut_remote_run_slot()` 中设到线程私有 `kstack_top`，否则曾出现 `m1_smp_spin` 后 `PANIC-0E rip=0x50004020 cr3=0x2E53000`。
2. **AP 定时中断嵌套调度踩内核栈**：三处让出路径原来先 `sti` 再调 `process64_schedule()`；`sched_lock_release` 会恢复 IF=1，释放调度锁到 `context_switch_64` 之间被 AP 定时器嵌套调度，把同一栈上的调度帧踩坏。现在保持 IF=0 完成 `process64_schedule()`，需要等 tick 的地方再显式 `sti; hlt; cli`。
3. **fork 子进程退出后 PCB 过早回收与 AP 复用竞态**：`process64_fork_exit_to_scheduler()` 原在调用调度器前就置 `running_on=-1`；父核 `waitpid` 忙轮询立即回收槽位，父进程随后 fork 复用同一 PCB/栈，而 AP 仍在旧退出路径/`context_switch` 上，导致第二个子进程不再被 AP 调度。现在调度切换前只记录旧槽索引 `g_switch_old_idx[cpu]`，由新上下文恢复后第一段 C 代码（`process64_schedule()` 返回后的 `process64_retire_switched_old()`，或新 fork 子进程的 `syscall64_fork_user_prepare()` 开头）再把旧进程 `running_on=-1`；direct-wait 路径仍保持切换前清理语义。

## 3. 验证结果

证据目录：[evidence-c2-fork-cross-core-2026-12-23](evidence-c2-fork-cross-core-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1397344/1441792 bytes (96.92%), margin=44448`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`[FORKTRAMP] cpu=0x0`；`forktest`/`fork_sig_test`/`dup_test`/`clone_stress`/`wait4_test`/`smp_spin`/`smp_spin_wait`/外部 `hello` 全过 | `gate64-shell-smp1.log`、`serial-shell-smp1.txt`、`smp-spin-wait-smp1.txt` |
| `gate64.py --mode shell --smp 2` | PASS；10 次 `[FORKTRAMP] cpu=0x1`（`idx=0x6/0x7`）；`wait4_test`、`fork_sig_test`、`smp_spin_wait`、外部 `hello` 全过 | `gate64-shell-smp2.log`、`serial-shell-smp2.txt`、`forktramp-smp2.txt`、`smp-spin-wait-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 `PANIC`、0 `[TLB] WARN` | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| WARN/PANIC 检查 | shell SMP2 与 desktop SMP2 均 0 `PANIC`、0 `[TLB] WARN` | `summary-c2-fork-cross-core.json` |

## 4. 未闭环与边界

- **`OPEN-C2-03` 已关闭**：fork 子进程不再固定父核、AP 上 fork 返回/退出等待/信号/外部 `exec` 已有最终门禁证据。残余边界：父进程本身运行在 AP 时 fork 子进程到 BSP 没有独立定向探针；当前放置策略是“首个可用其他在线核”，不是通用负载均衡；AP 被远程 uthread/direct-wait 占用时子进程仍留在父核；这些属于后续通用调度/迁移策略，记入 `OPEN-C2-02` 边界，不影响本轮关闭。
- **`OPEN-C2-02` 剩余**：通用迁移仍被 `smp_spin` exe 名 opt-in 限制；每 owner 一次只 offer 一条远程线程；`g_ut_lock` 仍为全局粗粒度锁；缺多 owner/多远程线程并发 futex/clone/exit 压测与 owner 退出活跃远程线程回收/引用计数模型；远程线程阻塞占用 AP runner，未支持 runner 跨 owner/线程切换；fork 子进程放置未做负载均衡/父在 AP 的独立定向验证。
- **`OPEN-C2-01` 剩余**：PCID 未启用（`CR4=0x620`）；缺 BSP/AP 并发 map/unmap/fault 压力探针；shootdown 超时仅 WARN 后继续映射；跨核串口无锁。
- **`OPEN-EXEC-02`（观察中）**：本轮 shell SMP1/SMP2 与 desktop SMP2 三条门禁一次通过（含 SMP2 外部 `hello`），0 PANIC；上轮偶发复位与本轮修复的 AP 中断栈/嵌套调度/PCB 提前复用竞态可能存在关联，但未用失败样本复现验证，继续保留观察，不宣称根治。

## 5. 下一步

1. 按 `OPEN-C2-02` 补多 owner/多远程线程并发 futex/clone/exit 压测与 owner 退出活跃远程线程回收/引用计数模型，评估 `g_ut_lock` 拆细与 AP runner 多路复用。
2. 按 `OPEN-C2-01` 补 BSP/AP 并发 map/unmap/fault 压力探针、shootdown 超时重试/失败回退与串口日志锁；评估 PCID 或明确不启用理由。
3. 上述边界收口后去掉 `smp_spin` opt-in，做通用用户线程迁移与 `LP_NUM_THREADS=2` A/B、G3 验收；继续连续多轮 SMP2 shell 门禁观察 `OPEN-EXEC-02`。