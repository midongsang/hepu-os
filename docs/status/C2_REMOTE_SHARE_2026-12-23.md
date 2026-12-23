---
title: "C2 进展：远程线程 futex 阻塞让出 runner 与跨 owner 共享（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：远程线程 futex 阻塞让出 runner 与跨 owner 共享（2026-12-23）

> 依据：[C2_FORK_CROSS_CORE_2026-12-23.md](C2_FORK_CROSS_CORE_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮推进 `OPEN-C2-02`：远程线程在 AP 上进入 futex 阻塞时让出 AP runner；runner 可跨 owner 共享；新增双 owner 探针并修掉实验暴露的三处内核缺陷。

## 结论

- **远程 futex 阻塞让出 AP runner**：`ut_remote_yield_slot()` 在远程线程进入 `FUTEX_WAIT` 时保存线程现场、清 run/remote 占用并恢复 runner 内核环境返回；唤醒后重新 offer/claim，从原 syscall 返回点继续。AP 不再被阻塞线程用 `sti; hlt` 独占。
- **跨 owner 共享 AP runner**：`ut_try_offer_remote_locked()` 优先当前 owner，再扫描所有 opt-in owner，并用目标 owner 自己的页表检查 RIP；不再限制“每 owner 一次只 offer 一条”。
- **新增探针 `m1_smp_spin_multi`**：fork 两个子进程（owner `0x2`/`0x3`），各创建一个 pthread worker 进入 `FUTEX_WAIT`，主线程用户态自旋后 wake。SMP2 连续两轮门禁中 AP runner 均收到两个 owner 的 offer/dispatch，`yield` 后重新 offer 并完成 `join`/退出，`[M1:smpmulti] RESULT: PASS`。
- **门禁**：最终内核 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`（重复两轮）、`GATE64-DESKTOP smp=2 PASS`；0 `PANIC`、0 `[TLB] WARN`。
- **最终内核**：`1,398,304 B`，sha256 `94b55014430eaec67ac08d0993f002dbd018ae3767a14858adbe7fae503f2c99`；镜像 `/tmp/hepu_c2_multi.img` sha256 `71ef7fd630bfc711eca7c4101f75338779bbbbd62183f99309332011b6101a2f`；`check_boot_layout.py` 为 `1398304/1441792 bytes (96.98%), margin=43488`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 抽出 `ut_remote_restore_runner_env()`；新增 `ut_remote_yield_slot()`；`uthread_futex_wait_current64()` 远程阻塞时让出 runner；offer 支持跨 owner 与同一 owner 多候选；进入远程线程前保存 per-CPU syscall 槽与 FS_BASE，恢复时一并还原。 |
| `kernel/arch/x86_64/syscall64_simple.c` | 新增 `syscall64_save_pcpu_ctx()`/`syscall64_restore_pcpu_ctx()`；`FORKTRAMP` 整行持有打印锁（配套 `vga_puts_nolock`/`vga_put_hex_nolock`）。 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_waitpid` 三处忙等自旋改为 `sti; pause; cli`，给本核开放中断应答窗口。 |
| `kernel/arch/x86_64/lib64.c` | 新增 `vga_put_hex_nolock()` 与加锁版 `vga_put_hex()`，供整行打印使用。 |
| `user/apps/linux_m1/smp_spin_multi.c` | 新增双 owner 远程线程 futex 探针；父进程用户态自旋给 BSP 用户态 tick 机会 offer 两个 owner。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入 `smp_spin_multi` 构建/镜像/门禁；SMP2 要求 `[M1:smpmulti] RESULT: PASS`、`[UTREMOTE] yield` 且至少两个不同 owner。 |
| `docs/status/evidence-c2-remote-share-2026-12-23/` | 构建信息、三条门禁日志/串口、重复 SMP2 日志、跨 owner 摘录与 JSON 摘要。 |

## 2. 实验暴露并修复的三处根因

1. **`sys_waitpid` 轮询期间 IF=0 导致 AP TLB shootdown 超时**：父进程卡在 `waitpid` 纯 `pause` 自旋时 CPU0 不响应 AP 的 `0x50` TLB IPI（日志 `[TLB] WARN ... self=0x1 tgt=0x0`，CPU0 tick 不前进）。改为 `sti; pause; cli` 后 CPU0 可应答 IPI 并让时钟调度推进；随后跨核 `forktest` 10 次 `FORKTRAMP` 仍全部 `cpu=0x1`。
2. **AP 远程线程覆盖 per-CPU syscall 上下文/FS_BASE/TSS/GS**：远程线程 syscall 改写本核 `kernel_stack/user_stack/syscall_ret_rip/syscall_ret_rflags/syscall_kernel_rsp` 与 FS_BASE，yield/exit 回 runner 未还原，被抢占进程（如 fork 子进程执行 clone）继续用远程线程的返回 RIP/内核栈，实测造出 `rip=0` 的新线程并 `#PF`。现在进入远程线程前保存 5 槽 + FS_BASE，恢复时还原 5 槽、`TSS.RSP0`、FS_BASE，并显式写规范 `GS_BASE=percpu`/`KERNEL_GS_BASE=0`（移除旧 `swapgs`）。
3. **跨核串口逐段打印交错**：父/子同时返回用户态打印 `[FORKTRAMP]` 时，逐段 `vga_puts` 被另一核插入字中间，门禁 grep `[FORKTRAMP] cpu=0x1` 偶发失败。现在整行持 `print_lock` 并使用 nolock 版本输出；用户 stdout 写路径原本已整行持锁。

## 3. 验证结果

证据目录：[evidence-c2-remote-share-2026-12-23](evidence-c2-remote-share-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1398304/1441792 bytes (96.98%), margin=43488`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`smp_spin_multi` PASS；0 PANIC/0 TLB WARN | `gate64-shell-smp1.log`、`serial-shell-smp1.txt`、`smp-spin-multi-smp1.txt` |
| `gate64.py --mode shell --smp 2`（两轮） | PASS；两轮 `smp_spin_multi` 均 PASS；offer/dispatch 覆盖 owner `0x2`、`0x3`，4 次 `[UTREMOTE] yield`；0 PANIC/0 TLB WARN | `gate64-shell-smp2.log`、`serial-shell-smp2.txt`、`remote-cross-owner-smp2.txt`、`gate64-shell-smp2-repeat.log` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 TLB WARN | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 摘要 | JSON 汇总 | `summary-c2-remote-share.json` |

## 4. 未闭环与边界

- **`OPEN-C2-02` 未关闭**：剩余 opt-in 仍限 exe 名含 `smp_spin`；同 owner 多条远程线程并发压测与 owner 退出时活跃远程线程回收/引用计数模型未补；`g_ut_lock` 仍是全局粗锁；fork 子进程放置仍为首个可用其他在线核，未做负载均衡/父在 AP 的定向探针。另有疑点待核：`uthread_bind_main_ctx()` 在 fork 时用父 CPU `ut_cpu()` 绑定主线程槽，理论上子进程被调度到 AP 时可能绑定错 CPU；本轮双 owner 与 10 次跨核 `FORKTRAMP` 未复现，继续记录观察。
- **`OPEN-C2-01` 剩余**：PCID 未启用；缺 BSP/AP 并发 map/unmap/fault 压力探针；shootdown 超时仍只 WARN 继续；跨核串口已有 `FORKTRAMP` 与用户 stdout 整行锁，其他多段内核打印仍未全部整行加锁。
- **`OPEN-EXEC-02`**：仍观察中，本轮三条门禁均无偶发复位。

## 5. 下一步

1. 继续 `OPEN-C2-02`：补同 owner 多远程线程并发与 owner 退出活跃远程回收探针/引用计数；核对 `uthread_bind_main_ctx()` 绑定 CPU 疑点；评估 `g_ut_lock` 拆细。
2. 继续 `OPEN-C2-01`：并发 map/unmap/fault 压测、shootdown 超时重试/失败回退、剩余多段跨核打印锁；评估 PCID。
3. 上述边界收口后去掉 `smp_spin` opt-in，做通用用户线程迁移与 `LP_NUM_THREADS=2` A/B、G3 验收。
