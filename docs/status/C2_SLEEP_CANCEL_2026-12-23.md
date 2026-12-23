---
title: "C2 进展：长内核 syscall（nanosleep）中 owner 退出的远程线程安全取消（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：长内核 syscall（nanosleep）中 owner 退出的远程线程安全取消（2026-12-23）

> 依据：[C2_GENERIC_UTHREAD_2026-12-23.md](C2_GENERIC_UTHREAD_2026-12-23.md)、[OPEN_BUGS.md](OPEN_BUGS.md) 的 `OPEN-C2-02` 剩余边界，继续处理长内核 syscall 中 owner 退出的远程取消。

## 结论

- **新增内核安全取消点**：`uthread64.c` 新增 `uthread_remote_active_self()`、`uthread_remote_cancel_pending()`、`uthread_remote_cancel_self()`。当 AP 远程线程停在 `sys_sleep()`（`clock_nanosleep`/`nanosleep`/`usleep` 路径）的内核 `sti; hlt; cli` 等待循环中，owner 退出置 `g_remote_cancel[]` 后，下一次 tick 醒来即在安全点丢弃线程、恢复 runner 保存栈并打印 `[UTREMOTE] cancel-kernel`，不再等满 3 秒后超时继续并释放仍在使用的页表。
- **远程睡眠等待循环不切普通进程**：`sys_sleep()` 检测当前核存在活跃远程线程时跳过 `uthread_has_runnable_sibling()` 提前返回与 `process64_schedule()`，改为 `sti; hlt; cli` 等 tick，避免 AP runner 在远程线程的内核睡眠中被普通调度切走。
- **定向探针**：新增 `user/apps/linux_m1/smp_spin_sleep_cancel.c`（镜像内 `/bin/m1_smp_spin_sleep_cancel.elf`）。worker 进入 `usleep(10s)`，主线程约 0.8 秒后不 join 直接 `SYS_exit`；SMP2 串口依次出现 `[UTREMOTE] dispatch`、`[M1:sleepcancel] owner-exit`、`[UTREMOTE] cancel-kernel`，0 `cancel timeout`，正常返回 shell。
- **门禁**：最终内核 `gate64.py --mode shell --smp 1 PASS`、`--mode shell --smp 2 PASS`（连续两轮 PASS）、`--mode desktop --smp 2 PASS`；通过样本 0 PANIC / 0 `[TLB] WARN` / 0 `cancel timeout`。
- **观察项**：同一镜像的首次 SMP2 shell 门禁在 `m1_futex_stress` 多线程远程响应阶段出现一次偶发 `PANIC-0D`（`rip=0xDEADBEEFCAFEBABE`，栈/返回地址损坏，发生在 sleep-cancel 探针之前）；同镜像两次重跑均 PASS。已保留失败日志并登记为 `OPEN-C2-04`，未定位前不宣称 SMP2 多线程压力零偶发故障。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 新增远程线程自身活跃/取消请求查询与内核安全点自取消路径；取消时清槽、`g_remote_active/owner/cancel`、恢复 runner CR3/FPU/percpu/syscall 槽并打印 `[UTREMOTE] cancel-kernel tid=... owner=... cpu=...`。 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_sleep()` 远程线程分支跳过兄弟线程提前返回/普通调度，等待循环顶部检查取消请求；非远程线程保持原睡眠逻辑。 |
| `user/apps/linux_m1/smp_spin_sleep_cancel.c` | 新增 10s 内核睡眠 + owner 不 join 退出的定向探针。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入并打包探针；SMP2 断言 `[UTREMOTE] dispatch` 与 `[UTREMOTE] cancel-kernel`，禁止 `cancel timeout`。 |
| `docs/status/evidence-c2-sleep-cancel-2026-12-23/` | 构建信息、三条门禁日志/串口、sleep-cancel 摘录、首次失败样本、summary JSON。 |

## 2. 安全边界

- `uthread_remote_cancel_self()` 只允许在**不持锁、无不可回滚资源副作用**的内核等待循环安全点调用；当前接入点是 `sys_sleep()` 的每轮 `hlt` 等待循环。
- 用户态中断帧取消仍走 `uthread_remote_cancel_check()`，两条路径都以 runner 保存的 `remote_saved_rsp` 恢复 AP；若 `remote_saved_rsp` 无效则不自取消，避免跳回坏栈。
- 本次只覆盖 `sys_sleep` 长睡眠等待；其他可能长时间停在 CPL0 的阻塞 syscall（如阻塞 `accept`/`read` 等）仍需逐个确认取消点，`OPEN-C2-02` 继续保持开放。

## 3. 验证结果

证据目录：[evidence-c2-sleep-cancel-2026-12-23](evidence-c2-sleep-cancel-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1401120/1441792 bytes (97.18%), margin=40672`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；sleep-cancel 探针 PASS（无远程 runner，正常睡眠后 owner 退出） | `gate64-shell-smp1.log`、`serial-shell-smp1.txt` |
| `gate64.py --mode shell --smp 2`（两轮通过） | PASS；`[UTREMOTE] dispatch` → `[M1:sleepcancel] owner-exit` → `[UTREMOTE] cancel-kernel`，0 `cancel timeout`/0 PANIC/0 `[TLB] WARN` | `gate64-shell-smp2.log`、`sleep-cancel-smp2.txt`、`gate64-shell-smp2-repeat.log`、`sleep-cancel-smp2-repeat.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 `[TLB] WARN` | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 首次 SMP2 shell 观察 | FAIL：`m1_futex_stress` 阶段 `PANIC-0D rip=0xDEADBEEFCAFEBABE`（同镜像后续两次 PASS） | `gate64-shell-smp2-first-attempt-fail.log`、`serial-shell-smp2-first-attempt-fail.txt` |

- 最终内核 `1,401,120 B`，sha256 `b4884ab2655d3d303db8b59fe3f8144b83ce05ff1763611b7b0e4537678f3e38`；镜像 `/tmp/hepu_c2_sleep.img` sha256 `7ad4cdb5fbae4d42b5890ee5dde456c5a8447f424bb9c574eba42c52a281aef4`。
- 探针 ELF sha256 见 `build_info.txt`。

## 4. 边界与下一步

- `OPEN-C2-02` 已关闭长内核睡眠 syscall 的远程取消边界；仍剩余：`g_ut_lock` 全局粗锁拆细，以及非 sleep 阻塞 syscall 的取消安全点审计。
- 新增 `OPEN-C2-04`（观察）：SMP2 `m1_futex_stress` 多线程远程路径偶发栈/返回地址损坏 `PANIC-0D`，已保留失败样本，需进一步定位。
- 下一步：先评估/拆分 `g_ut_lock`（并复核 `OPEN-C2-04` 样本中的 futex 远程 yield/唤醒栈状态），再收敛 C2 并转入 A/B 与 G3 验收。
