---
title: "C2 进展：移除 smp_spin 文件名 opt-in，任意进程按需启用远程 uthread（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C2 进展：移除 smp_spin 文件名 opt-in，任意进程按需启用远程 uthread（2026-12-23）

> 依据：[C2_FORK_PLACEMENT_2026-12-23.md](C2_FORK_PLACEMENT_2026-12-23.md)、[C2_TLB_STRESS_2026-12-23.md](C2_TLB_STRESS_2026-12-23.md)、[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C2 通用实现**，继续推进 `OPEN-C2-02` 剩余边界。

## 结论

- **去掉 exe 文件名 opt-in**：删除 `ut_try_offer_remote_locked()` 中 `user_process_slot_exe_contains(ow, "smp_spin")` 过滤；任何 owner 只要页表有效、拥有映射在自身地址空间的 READY 非 main 64 位线程，都可被 offer 给 AP uthread runner，仍保留当前 owner 优先、跨 owner 共享 runner、同一 owner 多远程线程由 `run_cpu/remote_cpu` 状态去重。
- **runner 按需初始化**：删除 `user_process_create_elf()` 中按 `smp_spin` 路径触发 `uthread_remote_init()` 的代码；改为 `sys_clone()` 成功 `uthread_create()` 后调用 `uthread_remote_init()`。首次任意程序 clone 用户线程时创建 AP runner；单核返回 `-3`，纯单核/无线程程序不创建额外 runner。
- **不再依赖文件名的新探针**：新增 `user/apps/linux_m1/generic_spin.c`（镜像内 `/bin/m1_generic_spin.elf`，文件名不含 `smp_spin`）。SMP2 下串口实证 `[UTREMOTE] offer tid=0x3FF owner=0x1 cpu=0x1`、`[UTREMOTE] dispatch tid=0x3FF owner=0x1 cpu=0x1`、`[UTREMOTE] exit tid=0x3FF cpu=0x1`，两条 worker 计数均推进、`pthread_join` 成功、`[M1:any] RESULT: PASS`。
- **门禁**：最终内核 `gate64.py --mode shell --smp 1 PASS`、`--mode shell --smp 2 PASS`（重复一轮，含 `m1_generic_spin` 远程 dispatch/exit 断言）、`--mode desktop --smp 2 PASS`；0 PANIC、0 `[TLB] WARN`、0 `cancel timeout`。已有 `smp_spin`/`smp_spin_wait`/`smp_spin_multi`/`smp_spin_orphan`/`smp_spin_tlb`/`smp_spin_fork_ap` 全过。

## 1. 改动落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | 移除 `user_process_slot_exe_contains` 声明与 `smp_spin` 过滤；更新 offer/init 注释为任意进程按需启用。 |
| `kernel/arch/x86_64/user_process.c` | 移除 `create_elf()` 中仅 `smp_spin` 路径触发 `uthread_remote_init()` 的 opt-in 块。 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_clone()` 线程创建成功后调用 `uthread_remote_init()`，首次 clone 按需启动远程 runner。 |
| `user/apps/linux_m1/generic_spin.c` | 新增非 `smp_spin` 文件名探针，验证通用远程 offer/dispatch/exit/join。 |
| `tools/build_m1_suite.sh`、`tools/make_single_img64.sh`、`tools/regress/gate64.py` | 接入 `m1_generic_spin`；SMP2 断言 `[UTREMOTE] dispatch` 与 `exit`。 |
| `docs/status/evidence-c2-generic-uthread-2026-12-23/` | 构建信息、三条门禁日志/串口、generic spin 摘录、summary JSON。 |

## 2. 实验暴露与处理

- **runner 初始化时机**：若对所有 ELF 都无条件初始化，启动早期首个用户进程就会创建 runner；改为在首次 `clone(CLONE_VM)` 用户线程成功后调用 `uthread_remote_init()`，无用户线程的程序不引入 AP runner，同时任意文件名进程第一次建线程即可用远程调度。
- **单核兼容**：`uthread_remote_init()` 在 `smp_get_cpu_count() < 2` 时返回 `-3` 并清除 `g_remote_initing`，`sys_clone()` 忽略失败，SMP1 继续原有本地时间片轮转；SMP1 门禁下 `m1_generic_spin` PASS 且无 `[UTREMOTE]` 行。

## 3. 验证结果

证据目录：[evidence-c2-generic-uthread-2026-12-23](evidence-c2-generic-uthread-2026-12-23/)。

| 项目 | 结果 | 证据 |
|---|---|---|
| 内核构建 | PASS（`make -C kernel/arch/x86_64 -j4`） | `build_info.txt` |
| 布局检查 | PASS（`1400544/1441792 bytes (97.14%), margin=41248`） | `build_info.txt` |
| `gate64.py --mode shell --smp 1` | PASS；`m1_generic_spin` PASS（无远程 runner，本地轮转） | `gate64-shell-smp1.log`、`generic-spin-smp1.txt` |
| `gate64.py --mode shell --smp 2`（重复） | PASS；`m1_generic_spin` 有 `[UTREMOTE] dispatch/exit`、0 PANIC/0 TLB WARN/0 cancel timeout | `gate64-shell-smp2-repeat.log`、`generic-spin-smp2-repeat.txt`、`serial-shell-smp2-repeat.txt` |
| `gate64.py --mode desktop --smp 2` | PASS；0 PANIC/0 TLB WARN/0 cancel timeout | `gate64-desktop-smp2.log`、`serial-desktop-smp2.txt` |

- 最终内核 `1,400,544 B`，sha256 `c2df22dc49f1e8d560034eab3241bbfea1ae07218d2091e8d2d901cb13b10ea9`；镜像 `/tmp/hepu_c2_generic.img` sha256 `99d9b3cdff433885b9ea361f0eaee3981c120644933b648ded9fd32e251a4a18`。

## 4. 边界与下一步

- `OPEN-C2-02` 已关闭 exe 名 opt-in 边界；仍剩余：`g_ut_lock` 全局粗锁拆细、长内核 syscall 中 owner 退出的远程取消安全边界。
- `OPEN-SMP4-01`（4 核探索 PANIC-0D）与 `OPEN-EXEC-02`（偶发复位观察）保留在 `OPEN_BUGS.md` / `ROADMAP.md` 后续项，不阻塞 SMP2 主线。
- 下一步：分析并拆分 `g_ut_lock` 的远程线程注册/claim/cancel 与本地轮转锁粒度，或补长内核 syscall 中 owner 退出的定向探针。