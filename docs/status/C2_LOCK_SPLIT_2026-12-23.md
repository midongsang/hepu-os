---
title: "C2 进展：uthread 锁按职责拆细与统计无锁化（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：uthread 锁按职责拆细与统计无锁化（2026-12-23）

> 依据：[C2_BLOCK_CANCEL_2026-12-23.md](C2_BLOCK_CANCEL_2026-12-23.md)、[C2_UTHREAD_LOCKS_2026-12-23.md](C2_UTHREAD_LOCKS_2026-12-23.md)、[OPEN_BUGS.md](OPEN_BUGS.md) 的 `OPEN-C2-02` 剩余边界，继续拆分 `g_ut_lock` 全局粗锁。

## 结论

- **`g_ut_lock` 按职责拆为两把锁**：`kernel/arch/x86_64/uthread64.c` 现在用
  - `g_ut_lock`：线程槽表 `g_ut[]`、当前线程索引 `g_ut_cur[]`、owner 时间片、futex/sleep/ready 状态与本地轮转；
  - `g_remote_lock`：AP runner 状态机、`g_remote_offer_ut/offer_owner`、`g_remote_active/owner/cancel`、`g_remote_return_kind`、`g_remote_ready/initing/runner_cpu/runner_idx` 与远程计数 `dispatches/exits/yields`。
- **统计计数无锁化**：`g_ut_total_created`、`g_ut_last_parent_tid`、`g_ut_last_child_tid`、`g_ut_n2_ticks`、`g_ut_switches`、`g_ut_last_exit_from/to` 改为 `__atomic_*` 读写，不再占用调度锁；任务管理器统计读取不再和调度争锁。
- **锁序固定为 `g_ut_lock -> g_remote_lock`**：同时需要两把锁的路径（offer、claim、abort、cancel、finish_return、exit、clear_owner、timer tick）统一先表锁后远程锁；`ut_remote_yield_slot`、`ut_remote_resume_runner`、远程 dispatch 计数与 `uthread_remote_init` 只持 `g_remote_lock`，不再进入线程表锁。
- **远程热路径减锁**：runner 退出/让出（`ut_remote_resume_runner`/`ut_remote_yield_slot`）只持 `g_remote_lock`；`uthread_remote_init` 只持 `g_remote_lock`；`ut_remote_claim`/cancel/finish 仍按锁序短暂持两把锁，保证槽位与 offer 状态原子性。
- **未改动的锁读取边界**：`uthread_remote_active_cpu()`、`uthread_remote_active_self()`、`uthread_remote_cancel_pending()` 保持无锁 volatile 读，供中断/等待循环快速判断；per-CPU runner 现场数组 `g_remote_saved_*`/`g_remote_shared_pt`/`g_remote_runner_fx` 只由所属 AP runner 访问，不需要锁。
- **保留边界**：`g_ut_lock` 仍保护全局线程槽表（64 槽）与跨 owner offer/claim 的槽位状态原子性，本轮没有改成 per-owner 分片；这是有意的正确性边界，后续只有 profiling 证明槽表锁成为瓶颈时才评估分片，不影响 C2 收口。
- **验证**：最终内核 `1,402,400 B`，sha256 `3527416eecf893ef64c88bbb1a6b19363e8af0c656d4b05581c0b2bf2b26abfc`；镜像 `/tmp/hepu_c2_split.img` sha256 `cd88ddb0e3b6041d40436a250943813b1c7da1d084b530f0a29c033c789a34dc`。`gate64.py --mode shell --smp 1` PASS、`--mode shell --smp 2` 连续两轮 PASS、`--mode desktop --smp 2` PASS；通过样本 0 PANIC / 0 `[TLB] WARN` / 0 `cancel timeout`；`check_boot_layout.py` `1402400/1441792`（97.27%，margin=39392）PASS，`check_stage2_bss.py` 6 条 PASS。
- **`OPEN-C2-02` 收口**：`g_ut_lock` 拆细与非 sleep 阻塞 syscall 远程取消安全点审计均已完成；C2 多核用户线程通用实现的剩余独立边界为 `OPEN-UT-BLOCK-01`（SMP1 本地阻塞让出）与 `OPEN-C2-04/OPEN-EXEC-02/OPEN-SMP4-01` 观察项；下一步转 `LP_NUM_THREADS=2` A/B 与 G3 验收。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 新增 `g_remote_lock`/`ut_remote_lock()/ut_remote_unlock()`；远程状态机与计数迁入远程锁；统计计数器改为 `__atomic_*`；所有双锁路径统一 `g_ut_lock -> g_remote_lock`；保留无锁 active/cancel 快读与 AP 私有现场数组边界。 |
| `docs/status/evidence-c2-lock-split-2026-12-23/` | 构建信息、四条门禁日志/串口、block-cancel/wait/futex 摘录、summary JSON。 |

## 2. 锁边界与路径

| 路径 | 持有的锁 | 说明 |
|---|---|---|
| `uthread_timer_tick` → `ut_try_offer_remote_locked` | `g_ut_lock` → `g_remote_lock`（offer 检查/写入） | 释放远程锁后仍持表锁打印 offer 行，claim 不能提前写入 dispatch 行；表锁内不做等待/IPI。 |
| `ut_remote_claim` / `ut_remote_abort_slot` / `ut_remote_finish_return` | `g_ut_lock` → `g_remote_lock` | 同时更新槽位 `remote_cpu/run_cpu/state` 与 AP active/owner/return_kind。 |
| `uthread_remote_cancel_self` / `uthread_remote_cancel_check` | `g_ut_lock` → `g_remote_lock` | 成功路径直接 `spinlock_unlock` 两把锁，保持 IF=0 到恢复 runner 栈；无 saved 的即时清理同样保序解锁。 |
| `uthread_clear_owner` | 首段/收尾 `g_ut_lock` → `g_remote_lock`；等待循环只读 `g_remote_lock` | 等待期间释放两把锁并 `sti;hlt;cli`，不持锁等待 AP 取消。 |
| `ut_remote_yield_slot` / `ut_remote_resume_runner` | 仅 `g_remote_lock` | yield/exit 只改远程返回状态与计数，不碰线程表锁；直接解锁保持 IF=0 后恢复 runner 栈。 |
| `ut_remote_run_slot` dispatch 计数、`uthread_remote_init` | 仅 `g_remote_lock` | runner 初始化/分发计数不再阻塞本地 futex 唤醒与定时轮转。 |
| `uthread_exit_current` 设置 `UT_RET_CLEAR` | `g_ut_lock` 内再取 `g_remote_lock` 短临界区 | 槽位仍保持 used 到 runner 栈回收；锁序一致。 |
| `uthread_get_stats` / `uthread_note_exit_redirect` / `uthread_get_last_exit` | 无调度锁，原子读写 | `active` 计数仍由表锁保护，其余计数器无锁读取。 |

- 锁内仍不 `hlt`、不等 IPI/shootdown、不做用户内存 `copy_to_user`；`clear_tid` 清零与 futex 唤醒仍在锁外执行。
- `g_remote_lock` 不得在 `g_ut_lock` 之前获取；新增同时访问两侧状态的函数必须遵守该顺序并复核 `uthread64.c` 顶部注释。

## 3. 验证结果

证据目录：[evidence-c2-lock-split-2026-12-23](evidence-c2-lock-split-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1402400/1441792 bytes (97.27%), margin=39392`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；0 PANIC/0 `[TLB] WARN`/0 `cancel timeout` | `gate64-shell-smp1.log`、`serial-shell-smp1.txt` |
| `gate64.py --mode shell --smp 2` | PASS；45 次 dispatch / 23 次 yield / 19 次 exit / 2 次 cancel-kernel；0 PANIC/0 `[TLB] WARN`/0 `cancel timeout` | `gate64-shell-smp2.log`、`serial-shell-smp2.txt` |
| `gate64.py --mode shell --smp 2`（重复轮） | PASS；39 次 dispatch / 19 次 yield / 17 次 exit / 2 次 cancel-kernel；0 PANIC/0 `[TLB] WARN`/0 `cancel timeout` | `gate64-shell-smp2-repeat.log`、`serial-shell-smp2-repeat.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 `[TLB] WARN` | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| `m1_futex_stress` / `m1_smp_spin_wait` / `m1_smp_spin_block_cancel`（SMP2 门禁内） | PASS；`[M1:futex] RESULT: PASS`、`ret=0,0,0 done=1,1,1 join=0 bad=0`、block-cancel 有 `dispatch` + `cancel-kernel` | `futex-stress-smp2.txt`、`smp-spin-wait-smp2.txt`、`smp-spin-block-cancel-smp2.txt` |
| 标记/故障统计 | 四条通过样本均由 `summary.json` 汇总，0 PANIC / 0 `[TLB] WARN` / 0 `cancel timeout` | `summary.json` |

- 最终内核 `build_x86_64/hepu-kernel64.bin` 大小 `1,402,400 B`，sha256 `3527416eecf893ef64c88bbb1a6b19363e8af0c656d4b05581c0b2bf2b26abfc`；镜像 `/tmp/hepu_c2_split.img` sha256 `cd88ddb0e3b6041d40436a250943813b1c7da1d084b530f0a29c033c789a34dc`。

## 4. 边界与下一步

- `OPEN-C2-02` 已收口：`g_ut_lock` 已按职责拆细为非 sleep 阻塞 syscall 远程取消安全点实测通过；保留 `g_ut_lock` 作为线程槽表锁（不是 per-owner 分片），原因与后续条件见上。
- `OPEN-UT-BLOCK-01` 仍开放且不阻塞 SMP2 主线：SMP1 本地 uthread 阻塞在 pipe read 等内核等待循环时饿死同 owner 兄弟线程，后续单独实现本地阻塞让出/唤醒。
- 下一步（C2 验收）：做 `LP_NUM_THREADS=2` A/B 两轮与 G3 验收；`OPEN-C2-04/OPEN-EXEC-02/OPEN-SMP4-01` 继续作为独立观察项，不影响本轮通过样本。
