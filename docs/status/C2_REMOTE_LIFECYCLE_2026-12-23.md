---
title: "C2 进展：同 owner 多远程线程与 owner 退出远程回收（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：同 owner 多远程线程与 owner 退出远程回收（2026-12-23）

> 依据：[C2_REMOTE_SHARE_2026-12-23.md](C2_REMOTE_SHARE_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**。
> 本轮继续推进 `OPEN-C2-02`：同 owner 多条远程线程、owner 退出时回收 AP 活跃远程线程、跨核 fork 主线程槽绑定修正与远程日志整行锁。

## 结论

- **同 owner 多条远程线程**：`m1_smp_spin_multi` 扩展为每个子进程 2 个 pthread worker（齐 4 条），SMP2 两轮门禁中 owner `0x2`/`0x3` 各至少 2 条不同 tid 被 AP runner dispatch，全部 yield/re-offer/join/退出，`[M1:smpmulti] RESULT: PASS`。
- **owner 退出回收活跃远程线程**：`uthread_clear_owner()` 发现 owner 在 AP 上仍有 active 远程线程时，撤销未 claim offer、保留 active 槽、置 `g_remote_cancel[c]=1`，在释放页表前等待 AP 取消完成。AP 在下一次用户态定时中断 **EOI 之后** 调 `uthread_remote_cancel_check()` 丢弃远程线程并恢复到 runner 保存栈，串口打印整行 `[UTREMOTE] cancel tid=... owner=... cpu=...`。
- **新增探针 `m1_smp_spin_orphan`**：主线程创建用户态自旋 pthread worker，BSP 用户态 tick 把它 offer 到 AP runner 并 dispatch；主线程不 join 直接 `SYS_exit(0)` 退出进程。SMP2 串口出现 `[UTREMOTE] dispatch` → `[UTREMOTE] cancel` 且返回 shell；SMP1 同样正常退出。
- **跨核 fork 主线程绑定修正**：`uthread_bind_main_ctx()` 不再用父 CPU 的 `ut_cpu()` 把 fork 子进程主线程绑到父核或覆盖父核 `g_ut_cur`；仅当 owner 已在当前 CPU 运行时绑定本核，否则 `run_cpu=-1` 留给子进程首次用户态 tick 按 owner+RSP 认领。同时 `ut_try_offer_remote_locked()` 排除 `is_main`，防止主线程被当作远程 worker 与进程上下文双跑。
- **日志整行锁**：所有 `[UTREMOTE]` 多段打印改用 `print_lock` + `vga_puts_nolock/vga_put_hex_nolock`，修复 `cancel tid=... cpu=` 被另一核截断。
- **门禁**：最终内核 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`（重复两轮）、`GATE64-DESKTOP smp=2 PASS`；0 PANIC、0 `[TLB] WARN`、0 `cancel timeout`。
- **最终内核**：`1,399,584 B`，sha256 `c775f1731f988f97cace1aaa545062035babf11be4316721aa850c2ad714d404`；镜像 `/tmp/hepu_c2_multi.img` sha256 `89b092cbb55f416bac5f6732483119c5e2a4ca6efdf217b4490003845b2b6985`；`check_boot_layout.py` 为 `1399584/1441792 bytes (97.07%), margin=42208`。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | `g_remote_cancel[]`；`uthread_remote_cancel_check()`；`uthread_clear_owner()` 撤销 offer/标记取消/等待 active 远程清空后再清槽；`uthread_bind_main_ctx()` 跨核绑定修正；offer 排除主线程；所有 `[UTREMOTE]` 行整行打印锁。 |
| `kernel/arch/x86_64/lib64.c` | 0x40/0x42 定时中断在发送 EOI 后、`smp_timer_tick` 前调用 `uthread_remote_cancel_check(stack_frame)`；仅用户态帧触发。 |
| `user/apps/linux_m1/smp_spin_multi.c` | 每子进程 2 个 futex worker（共 4 条），验证同 owner 多远程线程。 |
| `user/apps/linux_m1/smp_spin_orphan.c` | 新增 owner 主线程退出、回收活跃 AP 远程线程探针。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入 `smp_spin_orphan`；`smp_spin_multi` SMP2 断言每个 owner 至少 2 条不同 dispatch tid；orphan SMP2 断言 dispatch+cancel。 |
| `docs/status/evidence-c2-remote-lifecycle-2026-12-23/` | 构建信息、三条门禁日志/串口、重复 SMP2 日志、远程生命周期摘录与 JSON 摘要。 |

## 2. 实验暴露的问题与处理

1. **跨核 fork 主线程误 offer**：`uthread_bind_main_ctx()` 改为 `run_cpu=-1` 后，fork 子进程主线程由于 `state=UT_READY` 被 BSP tick 当作远程 worker offer，出现 owner `0x3` 主线程（tid=`0x10`）被 dispatch 到 AP runner，随后 owner 退出卡在 cancel timeout。修复：offer 候选显式排除 `is_main`；跨核绑定只清本核误占，不覆盖父进程槽。随后 SMP2 两轮全部通过。
2. **owner 退出与 AP 远程线程释放页表竞态**：旧 `uthread_clear_owner()` 直接 `used=0` 后 `user_process_release()` 立即 `user_free_aspace()`；若 AP 上仍有该 owner 的 active 远程线程，会带着已释放 CR3 继续执行。现在先标记 `g_remote_cancel` 并等待 AP 取消；取消路径在 EOI 后恢复到 runner 保存栈，再把 active 清零，退出路径才继续释放页表。
3. **`[UTREMOTE] cancel` 行被截断**：跨核 `vga_puts` 逐段加锁仍会交错，改为整行持 `print_lock` 后用 nolock 输出。

## 3. 验证结果

证据目录：[evidence-c2-remote-lifecycle-2026-12-23](evidence-c2-remote-lifecycle-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1399584/1441792 bytes (97.07%), margin=42208`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`smp_spin_multi`、`smp_spin_orphan` PASS；0 PANIC/0 TLB WARN | `gate64-shell-smp1.log`、`serial-shell-smp1.txt` |
| `gate64.py --mode shell --smp 2`（两轮） | PASS；4 条 worker 全 dispatch（每 owner 2 条不同 tid）；orphan 出现 dispatch+cancel；0 PANIC/0 TLB WARN/0 cancel timeout | `gate64-shell-smp2.log`、`serial-shell-smp2.txt`、`remote-lifecycle-smp2.txt`、`gate64-shell-smp2-repeat.log` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 TLB WARN | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 摘要 | JSON 汇总 | `summary-c2-remote-lifecycle.json` |

## 4. 未闭环与边界

- **`OPEN-C2-02` 未关闭**：通用迁移仍限 exe 名含 `smp_spin` 的 opt-in；`g_ut_lock` 仍是全局粗锁；fork 子进程放置仍为首个可用其他在线核，未做负载均衡/父在 AP 的定向验证；远程取消当前只在 AP 用户态中断帧触发，若远程线程长时间停在持锁内核 syscall，owner 退出等待 3s 后会打印 `cancel timeout` 并继续（该路径未覆盖，保留风险登记）。
- **`OPEN-C2-01` 剩余**：PCID 未启用；缺 BSP/AP 并发 map/unmap/fault 压力探针；shootdown 超时仍只 WARN 继续；跨核串口已覆盖 `FORKTRAMP`/用户 stdout/`UTREMOTE` 整行锁，其他多段内核打印仍未全部整行加锁。
- **`OPEN-EXEC-02`**：仍观察中，本轮门禁无偶发复位。

## 5. 下一步

1. 评估去掉 `smp_spin` opt-in 的通用迁移条件，并先补 `OPEN-C2-01` 并发 map/unmap/fault 压测与超时策略。
2. 评估 `g_ut_lock` 拆细（per-owner/per-thread）与 fork 子进程放置均衡。
3. 补远程线程在长内核 syscall 中 owner 退出的定向探针/取消方案，消除 3s timeout 兜底风险。
4. 边界收口后做通用用户线程迁移与 `LP_NUM_THREADS=2` A/B、G3 验收。
