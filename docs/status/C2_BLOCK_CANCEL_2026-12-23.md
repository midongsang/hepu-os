---
title: "C2 进展：非 sleep 阻塞 syscall 远程取消安全点审计与 pipe fd 路径残留修复（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：非 sleep 阻塞 syscall 远程取消安全点审计与 pipe fd 路径残留修复（2026-12-23）

> 依据：[C2_SLEEP_CANCEL_2026-12-23.md](C2_SLEEP_CANCEL_2026-12-23.md)、[OPEN_BUGS.md](OPEN_BUGS.md) 的 `OPEN-C2-02` 剩余边界，审计 `sys_sleep` 之外可能长时间停在 CPL0 的阻塞 syscall，并补远程取消安全点与定向探针。

## 结论

- **非 sleep 阻塞 syscall 取消安全点已覆盖并实测**：`uthread64.c` 新增无锁安全点 `uthread_remote_cancel_point()`，检测到 `uthread_remote_cancel_pending()` 后调用 `uthread_remote_cancel_self()` 丢弃远程线程；已接入 stdin 阻塞读、`/dev/tty` raw read、pipe read、`/dev/input` read、阻塞 `accept`/`accept4`、socket UDP/TCP connect/send/recv、本地流式 socket recv 与 `accept_ex`、`waitpid`、`epoll_wait`、`poll`、`pselect`、`sched_yield`。远程活跃线程在这些等待/让出路径不再调用进程级 `process64_schedule()`/`process64_yield()` 或跨核迁移，只开中断等待并轮询取消。
- **定向探针**：新增 `user/apps/linux_m1/smp_spin_block_cancel.c`（镜像内 `/bin/m1_smp_spin_block_cancel.elf`）。SMP2 下 worker 在无数据且写端保持打开的 pipe 上阻塞 `read`，主线程约 0.8 秒后不 join 直接 `SYS_exit`；串口依次出现 `[M1:blockcancel] start` → `[UTREMOTE] offer` → `[UTREMOTE] dispatch` → `[M1:blockcancel] owner-exit` → `[UTREMOTE] cancel-kernel tid=0x408 owner=0x1`，随后正常返回 shell，0 `cancel timeout`。
- **顺带修复 `OPEN-PIPE-PATH-01`**：探针在 `pipe()` 前读取 `/proc/cpuinfo` 后，worker 的 pipe read 异常返回 1 字节 `'p'`。根因是 `sys_pipe()` 复用旧 fd 槽位时未清空 `sys_files[fd].path`，而 `sys_read()` 在管道分支之前先按 `path` 分流 `/proc`、`/dev/tty`、`/dev/input` 等特殊文件；残留 `/proc/cpuinfo` 把 pipe read 劫持回伪文件。修复为 `sys_pipe()` 给读写端都置 `path[0]=0`，并补注释说明该不变量。修复后同一探针不再提前退出，稳定进入远程取消路径。
- **`/proc/cpuinfo` 多核输出修复**：`proc64.c` 的 `build_cpuinfo()` 原固定只输出 `processor: 0`，现按 `smp_get_cpu_count()`（上限 16）输出每个在线 CPU 的块，探针据此在单核跳过、SMP2 进入阻塞场景。
- **SMP1 边界登记 `OPEN-UT-BLOCK-01`**：初始探针在 SMP1 停在 `[UTHREAD] created` 后再无进展；单核没有远程 runner，本地 uthread 阻塞在 pipe read 的内核等待循环时不会让回同 owner 的用户线程，主线程无法执行 `owner-exit`。该问题不属于远程取消范畴，未在本轮扩大改动，已登记 `OPEN_UT-BLOCK-01` 并在探针中用 `/proc/cpuinfo` 在线 CPU 计数在 SMP1 跳过阻塞场景；SMP1 门禁仍通过但不宣称覆盖该边界。
- **验证**：最终内核 `1,402,080 B`，sha256 `23a3846caf0ac49927d0fa11b702806026b466604a8146a95a2a24b7dd78e0f7`；镜像 `/tmp/hepu_c2_final.img` sha256 `2f58760aab960426fe4b4700612cbf8560077f920673b634698ee21aa647b578`。`gate64.py --mode shell --smp 1` PASS、`--mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；三条通过样本 0 PANIC / 0 `[TLB] WARN` / 0 `cancel timeout`；`check_boot_layout.py` 1402080/1441792（97.25%，margin=39712）PASS，`check_stage2_bss.py` 6 条 PASS。
- **后续（已接续）**：`OPEN-C2-02` 的 `g_ut_lock` 拆细已由 [C2_LOCK_SPLIT_2026-12-23.md](C2_LOCK_SPLIT_2026-12-23.md) 完成并收口；下一步为 `LP_NUM_THREADS=2` A/B 与 G3 验收。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 新增 `uthread_remote_cancel_point()` 安全点入口（无锁、无不可回滚副作用时调用）。 |
| `kernel/arch/x86_64/syscall64_full.c` | stdin/tty/pipe/waitpid/accept/accept4/sched_yield 阻塞循环接入取消点；远程活跃线程等待分支跳过 `process64_schedule()`/`process64_yield()`；`sys_pipe()` 清空读写 fd 旧 `path`。 |
| `kernel/arch/x86_64/input_dev64.c` | `/dev/input` read 循环顶部接入取消点。 |
| `kernel/arch/x86_64/epoll64.c` | `epoll_wait`/`poll`/`pselect` 循环接入取消点；远程活跃或 idle 时等待调度改为 `sti; hlt; cli`，避免提前返回用户态。 |
| `kernel/arch/x86_64/socket64.c` | socket UDP/TCP connect/send/recv、本地流式 recv、`accept_ex` 循环接入取消点；远程活跃等待不切普通进程。 |
| `kernel/arch/x86_64/proc64.c` | `/proc/cpuinfo` 按在线 CPU 数输出 processor 块。 |
| `user/apps/linux_m1/smp_spin_block_cancel.c` | 新增远程阻塞 pipe read 取消探针；SMP1 明确输出 `skip-smp1 (no remote runner)`。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入并打包探针；SMP2 断言 `owner-exit` + `[UTREMOTE] dispatch` + `[UTREMOTE] cancel-kernel`，禁止 `cancel timeout`；SMP1 只要求不超时/无取消超时。 |
| `docs/status/evidence-c2-block-cancel-2026-12-23/` | 构建信息、三条门禁日志/串口、block-cancel 摘录、SMP1 挂死证据、pipe 旧路径劫持证据片段。 |

## 2. 安全边界

- `uthread_remote_cancel_point()` 只允许在**不持锁、无不可回滚资源副作用**的循环顶部调用；pipe read 取消前释放临时 `tmp`，stdin 取消前结束 `stdin_waiting` 标记，waitpid 取消前结束 child-wait 标记，TCP recv 取消前释放临时 `kb`。
- 远程线程仍使用 owner 的 CR3 与 runner 栈，不能走进程级调度、迁移或普通 `process64_yield()`；这些路径统一改为 `sti; hlt; cli` / `sti; pause; cli` 轮询，由 tick 驱动取消检查。
- `sys_sleep` 安全点保持上一轮实现不变；本轮新增的非 sleep 安全点与它共用同一取消请求/自取消出口。
- `sys_pipe()` 清 `path` 是路径分流正确性的必要不变量：后续新增按 `path` 分流的特殊文件都要确认不会命中 pipe/socket fd 的残留路径。

## 3. 验证结果

证据目录：[evidence-c2-block-cancel-2026-12-23](evidence-c2-block-cancel-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1402080/1441792 bytes (97.25%), margin=39712`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；探针打印 `skip-smp1 (no remote runner)`，正常返回 shell | `gate64-shell-smp1.log`、`smp-spin-block-cancel-smp1.txt` |
| `gate64.py --mode shell --smp 2` | PASS；`[UTREMOTE] dispatch` → `owner-exit` → `[UTREMOTE] cancel-kernel`，0 `cancel timeout`/0 PANIC/0 `[TLB] WARN` | `gate64-shell-smp2.log`、`smp-spin-block-cancel-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 `[TLB] WARN` | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |
| 初始探针 SMP1 挂死 | 复现：打印 `[M1:blockcancel] start` 与 `[UTHREAD] created` 后无后续输出；登记 `OPEN-UT-BLOCK-01` | `smp1-local-block-hang-serial.txt` |
| 旧 fd 路径劫持 | 修复前 `worker read ret=1 byte=112`（`'p'`，来自旧 `/proc/cpuinfo` 路径）；修复后进入 `cancel-kernel` | `pipe-stale-path-bug-serial-snippet.txt`、`smp-spin-block-cancel-smp2.txt` |

- 探针 ELF：`/bin/m1_smp_spin_block_cancel.elf`，sha256 见 `build_info.txt`。
- 内核构建输出 `build_x86_64/hepu-kernel64.bin` 大小 `1,402,080 B`，sha256 `23a3846caf0ac49927d0fa11b702806026b466604a8146a95a2a24b7dd78e0f7`；镜像 `/tmp/hepu_c2_final.img` sha256 `2f58760aab960426fe4b4700612cbf8560077f920673b634698ee21aa647b578`。

## 4. 边界与下一步

- `OPEN-C2-02` 的「非 sleep 阻塞 syscall 取消安全点审计」已完成并实测；`g_ut_lock` 拆细已由 [C2_LOCK_SPLIT_2026-12-23.md](C2_LOCK_SPLIT_2026-12-23.md) 完成并收口。
- 新增 `OPEN-UT-BLOCK-01`（开放，P2/C2 后续）：SMP1 本地多线程程序中，一个线程阻塞在 pipe read 等内核等待循环时不会让出给同 owner 的兄弟线程，可能饿死主线程；SMP2 远程 runner 路径不受影响。下一步需给本地阻塞等待提供可恢复到内核等待点的 uthread 让出/唤醒机制，再扩展探针覆盖 SMP1。
- 下一步主线：`g_ut_lock` 已拆细（见 [C2_LOCK_SPLIT_2026-12-23.md](C2_LOCK_SPLIT_2026-12-23.md)），继续 `LP_NUM_THREADS=2` A/B 与 G3 验收。
