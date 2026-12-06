# OPEN-05：32 位 logd 周期节拍与掉电尾部修复（2026-12-06）

本目录记录 32 位事件日志的最后一小段外围：把 `logd32` 从“启动/SHELL 手动拉起”
补成空闲路径每 6 秒自动拉起一次，并在追加前修复掉电/截断留下的无换行尾部。

## 改动

- 新增 `kernel/arch/x86/logd32_tick.c`：
  - `logd32_poll()` 用 `pit_get_seconds()` 做 6s 节流；只当 `ext2_mounted != 0`
    且 initrd 就绪时执行。
  - 到点后同步 `hepu_exec("logd32.elf", ...)`，worker 退出即返回；`busy` 防重入。
  - 不是常驻进程，不改变 32 位“无可抢占用户调度”的边界。
- 接线：
  - `kernel/arch/x86/keyboard.c` 的 `keyboard_getchar()` 空闲循环；
  - `kernel/sched/shell.c` 的 shell 主循环。两处都只是每圈调用一次 poll，
    真正 6s 节流在 `logd32_tick.c` 内。
- `user/apps/logd/logd32.c`：
  - 追加前用 `SYS_LSEEK(SEEK_END,-1)` 读日志最后 1 字节；不是 `\n` 就先补
    `\n`，避免新条目粘在半行上。
  - 无新事件且无失败/修复时不打印，避免 6s 周期刷屏；输出增加 `repair=0|1`。
  - 头部注释改为流式追加 + 周期拉起，去掉旧的“整文件写回”。

## 验证

- 32 位探针构建 `make -B -j4 LOGD32_PROBE=1` rc=0；
  `build_v250/kernel.elf` 4,306,964 字节、`hepu-kernel.bin` 4,112,641 字节、
  `logd32.elf` 9,664 字节（ELF32 i386）。
- `bash tools/regress/smoke32.sh --disk 60` PASS：`serial=1 initrd=1 net=1
  desk=1 fault=0`、`ext2_mounted=1`、`ktest_result=PASS`、`p3-security: passed=2
  failed=0 skipped=0`；串口 8 次 `[LOGD32] periodic done rc=0x...`。
- `bash tools/regress/smoke32.sh --disk 180` PASS：同样五项标记、KUnit/p3
  全 PASS；串口 28 次 `[LOGD32] periodic done`，无 `No free process slot`/
  `Failed to allocate stack`，说明短命 worker 反复执行没有耗尽进程槽。
- `bash tools/regress/smoke32.sh --no-disk 90` PASS：`ext2_mounted=0`、
  `ext2_nodisk=1`、KUnit PASS、p3 两项按预期 SKIP；串口无周期 worker 执行。
- 尾部修复夹具：在干净测试盘的 `/var/log/hepu/2026-12-06.log` 预置
  `# boot ...\n1 OLD-EVENT\nPARTIAL-TAIL-NO-NL`（最后无换行），启动后首次
  `logd32` 输出 `repair=1`；debugfs 读回为
  `PARTIAL-TAIL-NO-NL\n# boot ...`，旧尾与新会话头分行，随后 256 条事件
  正常追加，文件 19,153 字节。

## 边界

- 周期节拍是“空闲路径驱动”，不是硬实时；shell 卡在长命令里会暂停，和
  64 位桌面主循环的口径一致。
- 每 6s 都会创建一次短命进程，即使没有新事件（worker 自己 no-op）；没有
  做 64 位 `newest_seq` 变化才拉起的优化。
- 掉电修复只保证“半行不粘连”：batch append 与 `.cursor` 仍是两次独立
  ext2 操作，掉电最多重放最后一批（at-least-once），没有 fsync/事务日志。
- 容量淘汰、单轮长批次跨午夜切文件、远程 syslog 仍未做；跨午夜由下一轮
  重新读 RTC 日期自然切到新文件。
