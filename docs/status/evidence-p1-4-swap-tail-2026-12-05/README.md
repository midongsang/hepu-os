# P1-4 收尾证据：槽满可观测性、扫描游标与 30 分钟自然压力

日期：2026-12-05
基线：`d49f20c`（P1-4 首轮已推送）
本目录对应 P1-4 收尾改动，未包含新提交哈希。

## 1. 本段改了什么

1. **换出统计与游标**
   - 新增 `vmm64_swap_stats_t` 轻量头 `kernel/arch/x86_64/include/vmm64_swap.h`，避免 `vmm64.c` 直接 include `vmm64.h` 时和 static inline/真实函数冲突。
   - `vmm64_swap_out_range_stats()` 返回 `swapped/failed/slot_full/skipped/next`；槽满时只计一次失败并保留停止页作为下一轮游标。
   - `memory_pressure` 新增 `g_swapout_fail_count`、`g_swapout_slot_full_count`、`g_swapout_skipped_count`、`g_slot_full_latched`、`g_pressure_cursor`。
   - 压力扫描范围收在 `0x64000000..0x70000000`（匿名 mmap + brk 堆），不再每轮扫 1GB 用户窗口。
   - `MADV_PAGEOUT` 与压力 tick 共用 stats 扫描，槽满/失败计数对两条路径一致。

2. **可观测性**
   - `sysinfo` 8 字段：`totalram/freeram/swapout_fail/slot_full/skipped/pressure_level/totalswap/freeswap`。
   - `meminfo` 的 `Swap` 行增加 `fail/slotfull/skipped/level/cursor`。
   - 压力等级变化打 `[MEMPRESS] level=<n> free=<hex>`；换出成功打 `[MEMPRESS] swapout=<n> fail=<n> slotfull=<n>`。

3. **扫出的两个真实 bug**
   - `ext2_64_write_file_offset_inner` 写死每块 256 个指针；镜像 4K 块实际 `ppb=1024`，block 268 起写入走双间接、读取走单间接，600 页槽满回归读回全零。已改为按 `bs/4` 动态计算单/双/三级间接边界。
   - `sys_brk` 的 TLS 预留掩码写成 `tlo &= ~BRK_PAGE_MASK`，双重取反把 `tlo` 截成低 12 位，配额按绝对 brk 地址计算：112MB 扩堆被误判成 1.7GB。已改为 `tlo &= BRK_PAGE_MASK`（两处）。

4. **自然压力可达性**
   - `sys_sleep` 的 hlt 循环每约 1 秒调用 `mem_pressure_tick()`，并在 tick 前后刷新用户 watchdog 心跳。
   - 新增 `user/apps/memstress.c`：父/子各 460MB（348MB 固定 mmap + 112MB brk），父进程先分配后阻塞 `waitpid`，子进程分配后在 `SYS_SLEEP` 中睡 30 分钟；子进程醒来校验 117744 页，自证 PASS 后保活。
   - 该探针绕开了“兄弟用户进程在父进程忙等时不被调度”的现状：父进程在 `waitpid` 阻塞点让出，子进程成为当前进程，tick 才作用在真正持有 460MB 的进程上。

## 2. 30 分钟自然压力结果

证据：`serial-memstress30.txt`（2606 行串口全文）。

关键行：

```text
[MEMSTRESS] baseline free=965MB level=0 swapused=0 fail=0 slotfull=0 skipped=0
[MEMSTRESS] parent pages=117744
[MEMSTRESS] child-pre-sleep free=27MB level=2 swapused=0 fail=0 slotfull=0 skipped=0
[MEMPRESS] level=0x2 free=0x1B9C000
[MEMPRESS] swapout=0x40 fail=0x0 slotfull=0x0   （共 8 轮）
[MEMSTRESS] child woke sr=0
[MEMSTRESS] child-post-sleep free=29MB level=2 swapused=512 fail=0 slotfull=1 skipped=0
[MEMSTRESS] child data intact=1 pages=117744
[MEMSTRESS] child-post-verify free=27MB level=2 swapused=0 fail=0 slotfull=1 skipped=0
[MEMSTRESS] RESULT: PASS
```

- 压力等级：`level=2`（free 27–29MB，低于 32MB 紧急阈值）。
- 换出：8 轮 × 64 页 = 512 页，正好填满 2MB swap；`slotfull=1` 锁存；`fail=0`（槽满后的下一轮走“used>=total”早返回，不再尝试单页分配）。
- 换入：串口共 512 条 `[SWAP] swap-in page at ...`；117744 页逐页数据完整。
- 扫描游标：`skipped=0` 出现在子进程自己的 sysinfo 快照里，说明统计只累计本轮真正扫描到的页；全量 meminfo 的 cursor 由 `meminfo` 行输出。
- 计时说明：`PRESSURE_MS=1800000` 是 guest PIT 的 30 分钟；QEMU TCG 下宿主墙钟约 15 分 22 秒（13:24:37 → 13:39:59），压力在填满 512 槽后持续保持 level 2 到唤醒。

## 3. 回归状态

- `tools/gate64.sh` shell UP：PASS。
- `tools/gate64.sh` desktop SMP2：PASS。
- `tools/gate64.sh` shell SMP2：本轮出现 `fork_sig_test/wait4_test` 超时；串口是 fork 子进程在父进程 `waitpid` 阻塞点未被切上核，watchdog 8 秒后强杀。后续 SEC-02 已定位为 QEMU 6.2 TCG sysret/iret 窗口 + SMP2 全局 syscall 快照竞争 + direct wait `gs:0x00` 残留，并在 2026-12-05 修复：标准 `0x40000000` 链接下完整 `GATE64: PASS`。本目录保留当时 FAIL 原始日志，修复后的三段 PASS 见 `docs/status/evidence-sec02-gate64-2026-12-05/`。
- `tools/gate.sh`（双架构）：32 位构建、VFS 写读、p3-security、KUnit 连续 3 次、布局审计全部 PASS；当时最后一步 64 位运行时门禁被上面的 SMP2 shell `fork_sig_test` 超时拖成 FAIL，SEC-02 修复后已恢复 PASS。
- 详细门禁日志见本目录 `gate64.log`、`gate32.log`（保留原始 FAIL 行，不做修饰）。

## 4. 已知边界

- `mem_pressure_tick` 只换出 `user_process_current_pml4()`，不遍历所有 active 用户进程；因此自然压力探针必须让持有大内存的进程成为当前进程。
- swap 仍为 2MB/512 槽；槽满后压力 tick 走早返回，不继续空扫。
- `mlock` 仍无 `munlock`、无每页锁计数；`mremap` 不保留锁定位。
- `MADV_PAGEOUT` 对已换出范围重复调用仍返回 `ENOMEM`。
- `memstress` 子进程验证后保活，父进程不会回收；测试由外部 QEMU 驱动在 `RESULT` 后终止。

## 5. 哈希

见 `sha256.txt`。
