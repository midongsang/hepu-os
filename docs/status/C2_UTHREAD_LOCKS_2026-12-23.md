---
title: "C2 进展：uthread 跨核状态锁与远程 futex 阻塞/唤醒探针（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：uthread 跨核状态锁与远程 futex 阻塞/唤醒探针（2026-12-23）

> 依据：[C2_TLB_SHOOTDOWN_2026-12-23.md](C2_TLB_SHOOTDOWN_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮完成 `OPEN-C2-02` 的“跨核状态加锁 + 远程线程 futex 阻塞/唤醒/exit/clear_tid 路径验证”部分；通用迁移仍未放开（仍限 `smp_spin` opt-in），多 owner/多远程线程并发与 fork 跨核仍登记在 `OPEN-C2-02/03`。

## 结论

- **uthread 全局状态统一加锁**：`kernel/arch/x86_64/uthread64.c` 新增全局 `g_ut_lock`（`spinlock_lock_irqsave`），统一保护 `g_ut[]`、`g_ut_cur[]`、`g_remote_offer_ut/active/owner`、`run_cpu/remote_cpu`、futex 等待/位掩码、sleep/sem 状态与统计计数；锁内不 `hlt`、不等待 IPI/shootdown、不执行用户内存 `copy_to_user`，`clear_tid`/futex wake/进程 clone 引用计数都在释放锁后调用。
- **远程执行状态机加锁**：`ut_try_offer_remote_locked()` 要求调用方持锁；`ut_remote_claim()` 在锁内校验 offer 并把 AP 标成 `active/owner/cur/run_cpu/remote_cpu`，防止 claim 到真正进入用户态之间被 BSP 重复 offer；进入失败走 `ut_remote_abort_slot()` 归还槽位与状态；`ut_remote_resume_runner()` 清远程活动状态时加锁。
- **生命周期路径重写**：`uthread_exit_current()`、`uthread_futex_wait_current64/32`、`uthread_sleep_current32`、`uthread_sem_*32`、`uthread_timer_tick()`、`uthread_apply_redirect()` 均改为“持锁检查/切换状态 → 解锁 → 等待或恢复”的临界区模式；远端线程退出经 `ut_remote_resume_runner()` 切回 runner 内核栈，本地线程退出在锁外做 `clear_tid` 清零与 futex 唤醒。
- **新增远程阻塞探针**：`user/apps/linux_m1/smp_spin_wait.c` 让 worker 在 AP 上进入 `FUTEX_WAIT`（远程阻塞），主线程在 BSP 写值并 `FUTEX_WAKE`，重复 3 轮后 `pthread_join`（`CLONE_CHILD_CLEARTID`）；SMP1/SMP2 均 `ret=0,0,0 done=1,1,1 join=0 bad=0 PASS`，SMP2 串口见 `[UTREMOTE] offer/dispatch/exit tid=0x3FF cpu=0x1`。已接入 `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py`。
- **门禁**：同镜像 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`（第二次重跑；首次在 ush 外部 `hello` 处整机复位，登记 `OPEN-EXEC-02`，见下）、`GATE64-DESKTOP smp=2 PASS`；0 `PANIC`、0 `[TLB] WARN`。
- **最终内核**：`1,396,832 B`，sha256 `c65b3492defa071adf15d4e01906a5104f03f77066c6748d5d148e23211bb5fd`；`check_boot_layout.py` 为 `1396832/1441792 bytes (96.88%), margin=44960`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 新增 `g_ut_lock`/`ut_lock()/ut_unlock()` 与内部 `*_locked` 约定；`uthread_bind_main_ctx`、`uthread_create/create32`、`uthread_remote_init`、`uthread_clear_owner`、`uthread_set_clear_tid`、`uthread_current_tid`、`uthread_has_siblings`、`uthread_has_runnable_sibling`、统计/快照/退出记录查询加锁；远程 offer/claim/abort/resume、64/32 位 futex/sleep/sem 阻塞切换、exit、timer tick、apply_redirect 全部按临界区重写；删除 `ut_try_offer_remote_locked` 的未加锁调用。 |
| `user/apps/linux_m1/smp_spin_wait.c` | 新增 C2 探针：远程线程 `FUTEX_WAIT` 阻塞、BSP `FUTEX_WAKE`、3 轮往返、`pthread_join` 验证 `clear_tid` 与远程 exit。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 构建并打包 `m1_smp_spin_wait.elf`，shell 门禁在 `smp_spin` 之后运行；SMP2 要求串口出现 `[UTREMOTE] dispatch/exit`。 |
| `docs/status/evidence-c2-uthread-locks-2026-12-23/` | 本轮构建信息、三条门禁串口与日志、两项 C2 探针输出、首次复位样本与 `summary-c2-uthread-locks.json`。 |

## 2. 锁顺序与远程阻塞路径

1. **加锁顺序**：既有 fork 路径在 `g_proc_table_lock` 内调用 `uthread_bind_main_ctx()`，因此全局顺序固定为 `g_proc_table_lock → g_ut_lock`；`g_ut_lock` 内只做状态读写、`ut_fx_init/ut_save/ut_restore`、必要时 `pmm64_alloc_pages`，不调用进程表/futex/用户拷贝，也不等 IPI；`clear_tid` 清零与 `hepu_futex_wake()/uthread_futex_wake()` 一律在释放锁后执行，避免 `g_ut_lock → 用户内存/进程锁` 反向嵌套。
2. **远程 offer/claim**：BSP tick 持锁检查 `g_remote_ready/active/offer_ut`，给候选线程写 `remote_cpu` 后写 offer；AP runner 在关中断下 `ut_remote_claim()` 持锁取走 offer，并在同一临界区内写 `g_remote_active/owner/cur/run_cpu/remote_cpu`。进入用户态失败调用 `ut_remote_abort_slot()` 持锁恢复为 READY 并清远程占用；远端线程退出经 `ut_remote_resume_runner()` 持锁清 active/owner/cur。
3. **远程 futex 阻塞与唤醒**：AP 上远程线程进入 `uthread_futex_wait_current64()` 时跳过 BSP 的 `ut_sync_current`（`g_remote_active[c]` 为真），持锁保存 syscall 现场、置 `UT_BLOCKED`、写 `futex_addr/until/bitset`；没有同 owner 可运行兄弟时解锁并在 AP 上 `sti; hlt; cli` 循环检查；BSP `uthread_futex_wake_bitset()` 持锁把匹配槽改回 `UT_READY`，AP 下一轮持锁看到 READY 后恢复现场返回用户态。`pthread_join` 的 `clear_tid` 清零/唤醒在本地/远端 exit 的锁外路径完成。
4. **未改动的边界**：`uthread_remote_active_cpu()` 保持无锁读（被 `smp.c` 中断路径调用）；远程迁移仍只对可执行文件名含 `smp_spin` 的进程 opt-in，每次每 owner 只 offer 一条远程线程；全局 `g_ut_lock` 是粗粒度锁，尚未拆 per-owner/per-thread 锁。

## 3. 验证结果

证据目录：[evidence-c2-uthread-locks-2026-12-23](evidence-c2-uthread-locks-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1396832/1441792 bytes (96.88%), margin=44960`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`smp_spin` 与新增 `smp_spin_wait` 均 PASS | `serial-shell-smp1.txt`、`smp-spin-smp1.txt`、`smp-spin-wait-smp1.txt` |
| `gate64.py --mode shell --smp 2` | 重跑 PASS；`[M1:smpwait] ret=0,0,0 done=1,1,1 join=0 bad=0`；`[UTREMOTE] offer/dispatch/exit tid=0x3FF cpu=0x1` | `serial-shell-smp2.txt`、`smp-spin-smp2.txt`、`smp-spin-wait-smp2.txt`、`gate64-shell-smp2.log` |
| `gate64.py --mode desktop --smp 2` | PASS；`[SB22] tlb shootdowns=0x1` | `serial-desktop-smp2.txt`、`gate64-desktop-smp2.log` |
| WARN/PANIC 检查 | 0 次 `[TLB] WARN`，0 次 `PANIC` | `summary-c2-uthread-locks.json` |
| 首次 shell SMP2 重跑样本 | 失败：前置探针与 `ktest` 全过，`ush$` 输入外部 `hello` 处无 PANIC 复位到 Stage2；同一镜像第二次重跑与桌面门禁均 PASS；转 `OPEN-EXEC-02` 跟踪 | `first-attempt-gate-shell-smp2.log`、`first-attempt-serial-shell-smp2.txt` |

## 4. 未闭环

- **`OPEN-C2-02` 剩余**：通用迁移仍被 `smp_spin` exe 名 opt-in 限制；尚未覆盖多 owner/多远程线程并发 futex/clone/exit 压测；`g_ut_lock` 为全局粗粒度锁，owner 退出时对活跃远程线程的引用/回收生命周期未做完整引用计数模型；远程线程阻塞时占用 AP runner 等待自身唤醒，尚不支持 runner 在多个 owner/线程间切换。
- **`OPEN-C2-01` 剩余**：PCID 未启用（`CR4=0x620`）；缺 BSP/AP 并发 map/unmap/fault 压力探针；shootdown 超时仅 WARN 后继续映射；跨核串口无锁。
- **`OPEN-C2-03`**：fork 子进程仍固定父核，跨核 fork 返回与 `wait4` 未验证。
- **`OPEN-EXEC-02`（新登记，观察中）**：SMP2 用户 shell 外部 `hello` 的 fork+exec 偶发无 PANIC 整机复位，首次失败样本与本轮通过样本已归档，根因未定位。

## 5. 下一步

1. 先做 `OPEN-C2-03`：解除 fork 子进程父核固定，补 SMP2 跨核 fork 返回/父进程跨核 `wait4`、退出/信号唤醒探针。
2. 补多 owner/多远程线程并发 futex/clone/exit 压测与 owner 退出活跃远程线程回收，随后按 `OPEN-C2-01` 压测/超时策略评估是否去掉 `smp_spin` opt-in；放开后再做 `LP_NUM_THREADS=2` A/B 与 G3 验收。
3. 连续多轮 SMP2 shell 门禁并用 QEMU `-d int,cpu_reset,guest_errors` 抓 `OPEN-EXEC-02` 复位异常链。
