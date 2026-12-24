---
title: "C2 多核用户线程架构梳理与 OPEN-C2-06 边界（2026-12-24）"
status: active
updated: 2026-12-24
owner: kernel
---

# C2 多核用户线程架构梳理与 `OPEN-C2-06` 边界（2026-12-24）

> 目的：在继续修 `OPEN-C2-06` 前，先固定 C2 多核用户线程的层次、每核资源、切换路径和必须成立的不变量；后续补丁按这些约束审查，不再只修单个表面症状。
> 本文只记录架构与证据，不代表 `OPEN-C2-06` 已修复；本轮 `uthread64.c` / `smp.c` / `lib64.c` 诊断与部分修复改动随本轮 wip 诊断提交入库，但仍未收口。

## 1. 两层调度模型

| 层 | 调度对象 | 切换机制 | 职责 |
|---|---|---|---|
| 进程层 | `process_t processes[]` | `process64_schedule()` / `context_switch_64` | 地址空间与页表、PCB、内核线程、跨进程 CPU 放置 |
| 线程层 | `uthread_t g_ut[MAX_UTHREADS]` | 时钟中断改写用户中断帧，或 AP `uthread_runner` 远程进入用户态 | 同一进程内主线程与 clone 线程的 GPR/RIP/RSP/RFLAGS、内核栈、TLS、FPU/SSE 与阻塞状态 |

`owner` 是用户态共享边界：一个 `uthread_t` 属于某个 `user_process` 槽位，同 owner 的线程共享同一份页表/地址空间。Xorg 作为顶层用户程序运行在 CPU0 的 idle 上下文中，其主线程和 clone 线程（例如输入线程 `0x3EA`，owner=4）都挂在该 owner 下。

## 2. 每核入口状态

一个核从用户态进入内核有三条入口，依赖不同的每核状态：

| 入口 | 使用的栈 / 状态 |
|---|---|
| 64 位 `syscall` | `swapgs` 后从 `%gs:0x00` 取内核栈顶；返回时从 `%gs:0x08` 取用户栈并使用 `sysretq` |
| 中断/异常（CPL3） | 硬件按 **`TSS.RSP0`** 切到内核栈并压入中断帧 |
| 32 位 `int 0x80` | 先按 `TSS.RSP0` 压帧，再由入口搬到 `%gs:0x00` |

因此，每个 CPU 上存在一组必须彼此一致的“当前用户执行体资源”：

1. `g_ut_cur[cpu]`：当前安装在该核上的 `uthread` 槽位；
2. `g_ut[slot].kstack_top`：该线程私有内核栈顶；
3. 该核的 `TSS.RSP0`；
4. 该核 `%gs:0x00` 内核栈槽；
5. 该核 syscall 返回上下文（`syscall_ret_rip` / `syscall_ret_rflags` / `user_stack` / `syscall_kernel_rsp`）；
6. 该核 `CR3`；
7. 该核 `FS_BASE` / `GS_BASE`；
8. 该核 FPU/SSE 现场（`fx_area`）。

**这 8 项必须作为一个整体切换；任何一项落后，都会让线程在错误栈上收中断，或恢复出别人的寄存器/返回地址。**

## 3. 两条用户线程执行路径

### 3.1 本地时钟轮转（BSP 或 AP 本核）

```
用户态运行
  └─ PIT/APIC 定时中断（CPL3）
       └─ uthread_timer_tick(frame)
            ├─ ut_save：保存 GPR/RIP/RSP/RFLAGS/FS/FPU 到 g_ut[]
            ├─ 清理同核陈旧 run_cpu
            ├─ ut_try_offer_remote_locked()：尝试给 AP runner offer
            ├─ 同 owner 选下一条 READY 线程
            └─ ut_restore(t, frame)
                  ├─ 写该核 syscall 内核栈槽 / 用户栈槽 / 返回上下文
                  ├─ 写 TSS.RSP0 = t->kstack_top
                  ├─ 写 FS_BASE
                  └─ 把线程 GPR/RIP/RSP/RFLAGS 写回中断 frame
                       └─ iretq 返回用户态
```

特点：目标线程的现场直接写回当前中断 frame，返回用户态靠 `iretq`。

### 3.2 AP 远程 `uthread_runner`

CPU1 上常驻一个内核线程 `uthread_runner`（`process64_create_suspended` 创建，affinity 绑定到 AP）：

```
BSP tick: ut_try_offer_remote_locked()
       │ 写 g_remote_offer_ut / g_remote_offer_owner
       ▼
AP runner 循环：ut_remote_claim() → ut_remote_run_slot()
       ├─ 保存 runner 的 per-CPU syscall 上下文 / TSS / FS / CR3 / FPU
       ├─ 切 CR3 与共享页表到目标 owner
       ├─ 写目标线程的 kstack / ustack / ret_rip / ret_rflags
       ├─ 写 TSS.RSP0 = t->kstack_top
       ├─ 写 FS_BASE / GS_BASE
       └─ uthread_remote_enter64() → iretq 进入用户态
             │
             ├─ 普通 syscall：保留原 sysretq 路径
             ├─ futex 阻塞：ut_save_syscall64() → ut_remote_yield_slot()
             ├─ epoll 无事件：uthread_remote_yield_ready64()（当前返回假 -EINTR）
             └─ 线程退出：ut_remote_resume_runner()
             │
       └─ 切回 runner 栈（IF=0）
             ├─ ut_remote_restore_runner_env()：恢复 runner 的 CR3/FPU/percpu 槽/TSS/FS/GS
             ├─ ut_remote_finish_return()：清 remote_cpu / run_cpu / active 占位
             └─ runner 循环继续 claim 或 hlt
```

远程路径与本地路径的关键区别：远程线程让出或退出时**不返回原 syscall 路径**，而是直接切回 runner 保存的内核栈，再由 runner 恢复环境并释放占位。

## 4. 必须成立的不变量

- **I1 单核单用户执行体**：同一 CPU 同一时刻只能安装一个 `uthread`；`g_ut_cur[cpu]`、`TSS.RSP0`、`%gs:0x00`、syscall 返回上下文、CR3、TLS、FPU 必须在同一个关中断临界区内一起安装。
- **I2 TSS 与线程内核栈一致**：只要一条非主 uthread 在 CPL3 运行，该核 `TSS.RSP0` 必须等于它的 `kstack_top`；在该线程真正切回内核/runner 栈前不能被其他路径改写。
- **I3 调度器互斥**：`process64_schedule()` 不得在 uthread 用户态执行期间运行；AP 上只有在 `g_remote_active[c]==0` 且不存在本地轮转非主 uthread 时，进程调度器才能接管该核。
- **I4 内核栈独占**：线程的 `kstack_top` 是独占资源。线程未切回 runner/本地调度前，`remote_cpu` / `run_cpu` 占位不能释放，避免 BSP 本地轮转与 AP 同时使用同一 `kstack_top`。
- **I5 让出必须是可恢复的阻塞语义**：远程线程在内核等待中让出时，必须保存“等待什么、返回什么、事件就绪后如何唤醒”的完整语义；不能靠伪造错误码让用户态空转重试。
- **I6 runner 环境恢复边界**：`ut_remote_restore_runner_env()` 只能恢复 runner 自己的 per-CPU 状态；在线程尚未离开用户态或尚未切回 runner 栈的窗口内，不得把 runner 的 `TSS.RSP0`/syscall 槽装回该核。

## 5. 已有证据与当前违反点

| 轮次 / 内核 | 现场 | 说明 |
|---|---|---|
| `lp2_diag5`（环形记录器前身） | `seq=0x9B1 k=1 fl=3 rip=0x64F2D98F tss=0x430E000 kst=0xE342000 f=0x430DF40` 等 3 条 | 本地轮转后 `ut_restore` 只改 per-CPU syscall 槽，没写 `TSS.RSP0`；0x3EA 的 IRQ 帧落在别人的 `0x430E000` 栈上，随后 `#GP`（`0x64E41898` glibc abort `hlt`）→ `PANIC-0D` |
| `lp2_diag6`（补 64 位 TSS 同步） | 无 `EXCEPTION`，跑满 272.5s 仍 `FAIL map timeout`；`[UTDUMP]` 显示 `UTRING anom=0x39`，最后 512 条窗口仍见 `fl=3 tss=0x430E000` | 局部修复压住了崩溃，但 AP `smp_timer_tick` 仍会调用 `process64_schedule()` 把 TSS/syscall 槽改回 process 栈；`poll_map_15.png` 全黑 |
| `lp2_diag7`（加 `uthread_local_worker_active` 守卫 + 32 位 TSS 同步） | 仍在 xash 启动阶段崩溃：`[EXCEPTION] vector=0xE error=0x5 rip=0x64BF4D02 cs=0x23 CR2=0x1A0 cr3=0x46BF000`，`fs_base=0x7282A640`（Xorg 0x3EA）；环形记录 `seq=0x9F6 k=1 fl=3 tss=0x430E000 kst=0xE342000` | ① 守卫没有完全消除 `TSS=0x430E000` 的写回窗口；② `epoll_wait` 假唤醒返回 `-EINTR` 后，Xorg 输入线程走进空指针解引用（`rbx=0`，`CR2=0x1A0`），属于让出语义错误而非单纯栈损坏 |

本轮诊断现场保存在本地 `.m5work/c2/dbg25/lp2_diag{5,6,7}/`（`serial.log`、`gate_stdout.log`、`poll_map_*.png`），尚未复制进仓库证据目录。

## 6. 架构结论与下一步

1. **架构根因**：旧 uthread 模型隐含“每核只有一个用户执行流、TSS/syscall 槽是每核唯一值”的前提；C2 引入跨核后，本地轮转、`process64_schedule()` 和 AP runner 环境恢复三路都会写同一组每核入口资源，缺少单一的“当前核用户执行体 ownership”事务。
2. **先定所有权再修**：下一步先盘点所有写 `TSS.RSP0` / `%gs:0x00` / syscall 槽的调用点，确认它们只在 I1–I6 约束下执行，再决定补丁落点；不能继续只靠零散补写 TSS。
3. **`epoll_wait` 远程语义重做**：移除假 `-EINTR` 轮询，改为真实等待/阻塞状态（记录等待事件、让出 runner、事件就绪或超时后恢复保存的 syscall 返回点）；在此之前不把 `OPEN-C2-06` 标为修复。
4. **验证顺序**：修复后用同一压力门禁（`lp2_diag` 对应脚本）验证 `anom=0`、无 `EXCEPTION`；再跑 LP1/LP2 G3 各两轮与常规回归，更新 `OPEN_BUGS.md`、`C2_G3_SMP2_AB_2026-12-24.md` 与 `ROADMAP.md` 并归档证据后再提交。

## 7. 2026-12-24 收口：主线程栈统一 + iret 全寄存器返回（OPEN-C2-06 修复）

在现场记录和 `lp2_stop1..stop10` 迭代后，最终确认 `OPEN-C2-06` 由两处叠加导致：

1. **主线程内核栈归属不一致**：`ut_restore` / `ut_restore_syscall64` / `ut_restore32_frame` 把主线程 `TSS.RSP0` 设为独立 uthread kstack，而 `process64` 进程调度器对主线程使用共享 process64 内核栈。修复为 `ut_effective_kstack()`：`is_main` 取 `process64_stack_top_for_user_slot()`，非主线程取自身 `kstack_top`；`uthread_apply_redirect` 保持原 `t->kstack_top`（此前尝试改 process64 栈会在 dash fork 后触发 `#GP rip=0xF`→`PANIC-0D`）。
2. **`sysretq` 返回破坏被 IRQ 保存的主线程 `RCX/R11`**：`uthread_pause_current64` 从 `epoll_wait` syscall 上下文切回被时钟中断保存的主线程时，原路径 `ut_restore_syscall64` 用 `sysretq`（RCX=RIP、R11=RFLAGS）返回，覆盖主线程现场中的原始 `RCX/R11`，导致 `lp2_stop10` Xorg 主线程 `#PF rip=0x644F5B2D CR2=0x99DC8C48`。修复为新增 `uthread_enter_user_iret()`（`entry_64.S`）+ `ut_enter_slot_user_iret()`：从内核态按目标线程 `raw[15]/rip/rsp/rflags` 直接 `cli; push iret frame; 恢复 15 GPR; swapgs; iretq`，先写入 `TSS.RSP0`/syscall 栈/FX/FS 再进入 CPL3；`ut_restore_syscall64` 仍保留给 futex 等同为 syscall 边界的切换。`uthread_local_worker_active()` 只保护本地非主 uthread，避免整核饿死；`epoll64` 无 READY 兄弟时 `sti; hlt` 等下一 tick。

**验证（最终内核 `e69c8a36...`，SMP2 LP2，1055.1s）**：`xorg ready +65.2s` → `xash3d exec` → `de_dust_select_team`（932.3s）→ `spawned_with_hud` → `mouse_look diff=227396` → `keyboard_input 按3 diff=657148` → F10 正常退出 → 桌面恢复（luma 140.9 + 输入 diff 141932）→ `xash/session rc=0`；串口 0 PANIC/#PF/#GP；`[FRAMESTAT]` 32 帧（gameplay 14 帧，swap p50 4.8s）。证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/iter3-lp2-stop12/`。

**保留边界**：本轮为 SMP2 LP2 单轮功能 PASS；`OPEN-C2-05`（性能退化 / LP2 相对 LP1 无一致收益）与 `OPEN-C2-07`（LP1/LP2 各两轮与观察项）仍开放；`[UTDBG]`/`[UTRING]` 环形诊断和 TSS 标签仍保留，后续清理。


## 8. OPEN-C2-05 第一阶段修复：runner 不再每 tick 抢占 AP

- 修复：`uthread_is_remote_runner_pid()` / `uthread_remote_runner_needed()`；`process64_schedule()` 两个候选循环在 AP 无远程工作（`g_remote_active`/`g_remote_offer_ut`/`g_remote_cancel`）时跳过 `uthread_runner`，只有 pending offer/远程线程时 runner 才以 RT 优先级切入；远程线程让出回 runner hlt 后，下一 tick 把 AP 还给本地用户进程。内核 `65f519cf...`。
- 结果（SMP2 G3 两轮 A/B，全 PASS，0 PANIC/#PF/#GP）：LP2 540.1s/504.9s（map 405.0/352.9s，gameplay swap p50 4332/4296ms），LP1 497.7s/514.1s（map 358.8/360.8s，swap p50 4337/4301ms）。总时长较修复前 816~852s 降约 35~40%，`xorg ready` 20.1s（原 58~65s），ctx_sw 360k→139k，BSP/AP 占用更合理（vCPU1 85~98%）。证据 `evidence-c2-g3-smp2-2026-12-24/perf-c205-stop13-14/`。
- 未完成：LP2 相对 LP1 仍没有一致的 swap p50/p95 下降；32 位 compat32 worker 线程跳过远程，只在 AP 本地竞争，是主要候选原因；另 LP1 出现 1 次职业选择输入丢失（`OPEN-C2-08`），未定位前不把 C2 性能/稳定性写成收口。


## 9. OPEN-C2-05 收口：compat32 远程 uthread + BSP runner（2026-12-24）

**实现**：
1. **32 位 compat32 远程入口**：`entry_64.S` 新增 `uthread_remote_enter32()`，按 uthread 槽 `raw[8..14]`（rbp/rdi/rsi/rdx/rcx/rbx/rax）恢复 32 位可见 GPR，r8-r15 清零，压 5 槽 iret 帧后 `iretq` 到 CS=0x2B/SS=0x33；`uthread_remote_run_slot()` 按 `t->compat32` 设置 `GS_BASE=t->gsbase`（用户 TLS）、`KERNEL_GS_BASE=percpu`（int80 入口 `swapgs` 后交换），并按位宽选择 `uthread_remote_enter64/32`。`ut_try_offer_remote_locked()` 取消 `compat32` 过滤。
2. **compat32 阻塞/退出远程让出**：`uthread_futex_wait_current32()`、`uthread_sleep_current32()` 在 `g_remote_active[c]` 下跳过 `ut_sync_current`，保存 32 位帧、置 BLOCKED/SLEEPING 后释放 `g_ut_lock` 并保持 IF=0，走 `ut_remote_yield_slot()` 回 runner 内核循环；`uthread_exit_current32()` 的远程路径保留槽位占位至 `ut_remote_finish_return()`，并走 `ut_remote_resume_runner()`。本地非远程路径不变。
3. **runner 归属改到 BSP（cpu0）**：此前 runner 与 xash 主线程同在 AP，只是时间片互让，无法与主线程并行；现 `uthread_remote_init()` 将 runner 放 cpu0，并由 `process64_set_bsp_runner_placement()` 置 `bsp_fork_placed/bsp_tick_placed`（必须在 `process64_enqueue_pid()` 之后设置，因为 enqueue 会按 parent_pid 重算这两个标记）。runner 空闲时调用 `process64_bsp_runner_yield()`：`cli` 下把自身置 READY 入队，`sched_unlock_keep_cli()` 后以 IF=0 调 `process64_schedule()`（无远程工作时候选过滤跳过 runner，调度器回 idle 顶层桌面），返回后 `sti`；`process64_cpu_has_ready_flag(tick_only)` 对无远程工作的 runner 不触发 BSP tick 调度。`ut_remote_run_slot()` 中 `g_remote_runner_idx` 改为存当前 runner 的 PID，不再误写进程索引。

**A/B 结果**（SMP2 G3 完整门禁 PASS，0 PANIC/#PF/#GP；最终内核 `8d2deb30...`）：

| 轮次 | 总时长 | map_load | gameplay swap p50/p95 | vCPU0/vCPU1 | ctx_sw | 帧数(gameplay) |
|---|---|---|---|---|---|---|
| LP2 `lp2_bsp_4` | 442.3s | 304.8s | 2275 / 2542ms | 31.7% / 81.3% | 139018 | 34 |
| LP1 `lp1_bsp_1` | 475.6s | 342.8s | 4311 / 4978ms | 8.5% / 83.7% | 145473 | 18 |
| LP2 `lp2_bsp_2`（`ca52db3a`） | 450.1s | 316.8s | 2312 / 2535ms | 30.8% / 81.0% | 144288 | 33 |

LP2 两轮 swap p50/p95 均较 LP1 下降约 47%/49%，总时长降约 7%，vCPU0 由 8.5% 升到约 31%，BSP/AP 真正并行；`OPEN-C2-05` 原性能验收满足，移入已关闭。剩余观察项：`OPEN-C2-08` 输入丢失 3/3 PASS 但根因未证；`OPEN-C2-07` 启动观察继续；`OPEN-C2-09` 新发现启动期 dash fork 栈损坏 1 次；`OPEN-C2-10` ctx_sw 约 14 万待剖析（P2）。证据：`docs/status/evidence-c2-g3-smp2-2026-12-24/perf-c205-bsp-c32/`。
