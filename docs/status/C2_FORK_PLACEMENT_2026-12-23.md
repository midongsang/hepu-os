---
title: "C2 进展：fork 子进程负载均衡放置与 AP 父进程→BSP 子进程定向验证（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：fork 子进程负载均衡放置与 AP 父进程→BSP 子进程定向验证（2026-12-23）

> 依据：[C2_TLB_STRESS_2026-12-23.md](C2_TLB_STRESS_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**，推进 `OPEN-C2-02` 的「fork 子进程放置均衡/父在 AP 定向验证」边界。

## 结论

- **fork 子进程改为按负载放置**：`process64_enqueue_pid()` 在 `g_sched_lock` 内完成目标核选择与入队，普通 fork 从父核下一颗开始环形扫描在线核，排除父核、远程 uthread 独占核与 wait4 direct-wait 核，选 `READY+RUNNING` 非 idle 进程最少的核；平手按扫描顺序，空载立即选中。父在 AP 时 BSP(cpu0) 是合法候选，子进程可落到 BSP。
- **AP 父进程→BSP 子进程定向探针落地**：新增 `smp_spin_fork_ap`：BSP 主进程 fork AP 子进程，AP 子进程 fork 孙进程，孙进程打印 `running`/自旋 120ms/`done` 后退出，child/parent 依次 `waitpid` 校验状态。SMP2 串口实证 `[FORKPLACE] parent_cpu=0x1 target_cpu=0x0 pid=0x12`、`[FORKTRAMP] cpu=0x0 idx=0x8 pid=0x12`、`grandchild done`、两级 wait 均 `ok=1`、`RESULT: PASS`。
- **BSP 调度只接纳显式放置的 fork 子进程**：新增 `process_t.bsp_fork_placed`；cpu0 顶层 idle 上下文调度时只考虑该标记的 READY 进程。修复了直接开放 BSP 调度后启动期停在 `[INIT] phase: system service`，以及子进程退出后 BSP 被 `kbeat` 内核线程永久占住的两个回归。
- **BSP wait 路径显式补调度检查**：SMP `sys_waitpid()` 轮询循环在 `sti; pause; cli` 之前检查 `process64_cpu_has_ready(cur_cpu)`，有归属本核的 fork 子进程时直接 `process64_schedule()`，不再只依赖 STI shadow 窗口内是否送达定时器中断。
- **migrate 修复**：`process64_migrate_same_core_child()` 允许目标核为 BSP(cpu0)，不会把父在 AP 时放到 BSP 的 READY 子进程抢回 AP。
- **门禁**：最终内核 `gate64.py --mode shell --smp 1 PASS`、`--smp 2 PASS`（重复一轮）、`--mode desktop --smp 2 PASS`；0 PANIC、0 `[TLB] WARN`、0 `cancel timeout`。
- **额外观察**：探索性 `--smp 4` 能启动 4 颗 CPU 但随后在 fork 测试后触发 `PANIC-0D`（`__stack_chk_fail` 栈损坏 + 多条 `[SPINLOCK] ERR addr=0x65`，来自 `sched_lock_release`）；不属于 SMP2 目标范围，已登记 `OPEN-SMP4-01`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/process64_full.c` | 负载均衡放置（同锁选择+入队、BSP 可作候选）；`bsp_fork_placed` 标记与 `process64_cpu_has_ready()`；cpu0 `bsp_limited` 候选过滤；`process64_migrate_same_core_child()` 允许 cpu0；`[FORKPLACE]` 整行锁日志。 |
| `kernel/arch/x86_64/smp.c` | `smp_timer_tick()` 在 BSP 仅当 `process64_cpu_has_ready(cpu_id)` 时调度；AP 路径不变。 |
| `kernel/arch/x86_64/syscall64_full.c` | SMP `waitpid` 轮询在 `sti; pause; cli` 前检查本核 BSP 放置子进程并直接调度。 |
| `user/apps/linux_m1/smp_spin_fork_ap.c` | 新增 BSP→AP→BSP 三级 fork 定向探针。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入探针；SMP2 断言 `FORKPLACE AP→BSP`、`grandchild done`、`RESULT PASS`。 |
| `docs/status/evidence-c2-fork-placement-2026-12-23/` | 构建信息、三条门禁日志/串口、forkap 摘录、SMP4 失败样例与 JSON 摘要。 |

## 2. 实验暴露的问题与处理

1. **仅把父在 AP 的子进程放到 BSP 后孙进程永不运行**：先修 `migrate_same_core_child()` 不再把 BSP READY 子进程拉回 AP，仍卡在 `[WAIT] pid=18 opt=0`；根因是 BSP 顶层用户程序跑在 idle 上下文，等待循环里没有调度入口，且 BSP 定时 tick 未在 `sti; pause; cli` 窗口稳定送达。处理：`sys_waitpid` SMP 轮询显式检查 `process64_cpu_has_ready()` 并直接调度；BSP tick 也加入条件调度。
2. **BSP 直接参与通用调度导致启动停在 `system service`**：`process64_schedule()` 一开始会把 boot 期 cpu0 的普通 READY 内核进程也切进来；后续子进程退出时又会选中 `kbeat`（优先级 0）并永久 `yield` 在 BSP 上，主等待进程再也回不来。处理：用 `bsp_fork_placed` 标记区分「父在 AP、显式放到 BSP 的 fork 子进程」，cpu0 顶层 idle/该子进程上下文只允许选择带此标记的进程；其他 cpu0 就绪线程不参与。
3. **探针/门禁接入**：`gate64.py` 在 `smptlb` 之后执行 `exec /bin/m1_smp_spin_fork_ap.elf`，等待 45s，校验 SMP2 的 `[FORKPLACE] parent_cpu=0x1 target_cpu=0x0`、`grandchild done` 与 `[M1:forkap] RESULT: PASS`；SMP1 只校验探针 PASS。

## 3. 验证结果

证据目录：[evidence-c2-fork-placement-2026-12-23](evidence-c2-fork-placement-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1400736/1441792 bytes (97.15%), margin=41056`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`forkap` PASS | `gate64-shell-smp1.log`、`forkap-smp1.txt` |
| `gate64.py --mode shell --smp 2`（重复） | PASS；`FORKPLACE parent_cpu=0x1 target_cpu=0x0`、`[FORKTRAMP] cpu=0x0`、`forkap` PASS；0 PANIC/0 TLB WARN/0 cancel timeout | `gate64-shell-smp2-repeat.log`、`forkap-smp2-repeat.txt`、`serial-shell-smp2-repeat.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 TLB WARN/0 cancel timeout | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 探索性 `gate64.py --mode shell --smp 4` | FAIL（`OPEN-SMP4-01`：PANIC-0D 栈损坏/`[SPINLOCK] ERR addr=0x65`，fork 测试后） | `gate64-shell-smp4-observation.log`、`forkap-smp4-observation.txt` |

- 最终内核 `1,400,736 B`，sha256 `406137db8d5d8e48836dcc88399b33b19687584316d1b8142eab411efb3f3433`；镜像 `/tmp/hepu_c2_multi.img` sha256 `b5d9e36e71a1b5773afa5a56bb3bc2b1b544ece61dba8bcb404fe19670801a87`。

## 4. 边界与下一步

- `OPEN-C2-02` 已关闭其中「fork 放置均衡 + 父在 AP 时子进程落到 BSP 的定向验证」边界；仍剩余：去掉 `smp_spin` exe 名 opt-in、`g_ut_lock` 拆细、长内核 syscall 中 owner 退出的远程取消安全边界。
- 新增 `OPEN-SMP4-01`（探索性 4 核）：SMP4 启动后 fork 测试结束即报 `STACK SMASHING DETECTED` / `PANIC-0D`（`rip=0x195C17 __stack_chk_fail`，多条 `[SPINLOCK] ERR addr=0x65` 来自 `sched_lock_release`）；根因未定位，疑及 >2 核的每核内核栈/调度路径或 spinlock 栈帧被踩；不阻塞当前 SMP2 主线，排入 ROADMAP 后续，需用 `-d int,cpu_reset,guest_errors` + 各核栈边界核查定位。证据留存于本目录 observation 文件。
- `OPEN-EXEC-02` 偶发复位继续观察；本轮三条 SMP1/SMP2 门禁未复现。
- 下一步按 ROADMAP 继续 `OPEN-C2-02` 剩余边界，随后放开通用远程 uthread 迁移与 `LP_NUM_THREADS=2` A/B。