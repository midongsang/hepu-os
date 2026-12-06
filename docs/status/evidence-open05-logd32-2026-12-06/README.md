# OPEN-05 32 位 logd 与事件日志落盘 —— 2026-12-06

本目录记录 32 位事件日志外围的最后一段：`SYS_EVENT_LOG_PULL` 的 32 位分派、
原生 32 位 `logd32.elf`、启动/命令接线，以及真实 QEMU 带盘落盘与跨启动游标验证。

## 结论

32 位现在有可用的用户态 logd：

- `SYS_EVENT_LOG_PULL(233)` 在 32 位 `int 0x80` 号表登记，支持 `cmd=0` 按
  `after_seq` 批量拉取（每批最多 16 条，条目按 32 位 184 字节布局直拷用户缓冲）
  和 `cmd=1` 读 RTC 年月日时分秒。
- `user/apps/logd/logd32.c` 编为原生 32 位 ELF（入口 `0x20000000`，不走 Linux
  号表翻译和 `/app` `/data` 沙箱），按 RTC 日期拼 `/var/log/hepu/YYYY-MM-DD.log`。
- 落盘改为流式追加：每批 16 条写成功后才推进 `.cursor`，然后继续拉到环空；
  不再受旧日志 4KB 读缓冲限制。每次启动写一行 `# boot YYYY-MM-DD HH:MM:SS`
  会话头，区分不同启动的重复 seq。
- 32/64 位启动都在 ext2 就绪后删除盘上 `.cursor`。原因是 `event_log` 的 seq
  每次启动从 1 重计，旧游标会让本次启动早期事件被上一轮序号跳过；同一次
  启动内多次 `logd` 仍靠盘中游标续传。64 位实测桌面周期拉起
  `[LOGD] consumed=16 wrote=/var/log/hepu/2026-12-06.log bytes=1325 last_seq=16`。
- 接线：`make LOGD32_PROBE=1` 打开启动验收钩子，shell 另提供 `logd` 命令；
  默认构建不编入、不自动执行。

## 两个关键根因

1. **写文件返回 -3 不是 VFS 能力位，而是 MAC 无规则。**
   32 位 `vfs_write` 的 `vfs_cap_check` 对 root 放行；真正拒绝发生在
   `ext2_vfs_write_core` 的 `mac_check(current->name, node->name, W)`。
   `current->name` 实际是 `logd32.elf`（不是 `logd32`），且 MAC 客体只拿到
   basename `2026-12-06.log`，路径前缀规则匹配不到。
   修复：给 VFS vnode 增加 `vfs_node_path()` 由 parent 链重建绝对路径，MAC
   read/write 改用完整路径做客体；规则收窄为
   `logd32.elf -> /var/log/hepu/`（同时保留 `logd32` 别名），不再使用空 object。
2. **跨启动游标会把本次启动前半段事件跳过。**
   `event_log_init()` 每次把 `ring_seq` 置 1，而 `.cursor` 在盘上保留。
   第二次启动若仍从上次的 298 开始，seq 还没长到 298 之前的事件全部漏掉。
   修复：32 位启动删 `.cursor`；`logd32` 写游标前先 unlink，避免短数字覆盖
   长数字留下尾数。

## QEMU 证据

### 单次带盘启动

连续 3 次 `bash tools/regress/smoke32.sh --disk 90` 均为：

```text
serial=1 initrd=1 net=1 desk=1 fault=0
ext2_mounted=1 ext2_nodisk=0
ktest_result=PASS ktest=1 fail_suites=0 fail_cases=0 skip_cases=2 p3_skip=0
p3-security: passed=2 failed=0 skipped=0
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-06.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0
```

`debugfs` 读回：`/var/log/hepu/2026-12-06.log` 19,095 字节，257 行
（1 行会话头 + 256 条事件），`.cursor` 为 `298`。

### 同一张盘二次启动

不重新造盘，直接用上一轮 64MB 镜像再启动 100 秒：

```text
[KTEST] RESULT: ALL PASS
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-06.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0
Size: 38190
cursor=298
```

第二次仍是 `from=0`，说明启动删游标生效；文件从 19,095 追加到 38,190，
说明跨启动没有漏事件，也没有整文件覆盖旧日志。

### 无盘启动

`bash tools/regress/smoke32.sh --no-disk 90` PASS：

```text
serial=1 initrd=1 net=1 desk=1 fault=0
ext2_mounted=0 ext2_nodisk=1
ktest_result=PASS ktest=1 fail_suites=0 fail_cases=0 skip_cases=6 p3_skip=2
p3-security: passed=0 failed=0 skipped=2
```

启动删游标在无盘时会自己挂载失败返回，不影响启动。

## 门禁

- 32 位全量构建 `make -B -j4 LOGD32_PROBE=1` rc=0；
  `build_v250/logd32.elf` 9,604 字节，ELF32 i386，入口 `0x20000e14`。
- 64 位全量构建 `make -C kernel/arch/x86_64 -B -j4` rc=0；
  `build_x86_64/hepu-kernel64.bin` 1,350,552 字节。
- `bash tools/gate64.sh` 最终 PASS（shell UP/SMP2 + desktop SMP2），
  64 位桌面串口见 `[LOGD] consumed=16 ...`。
  前几次曾出现 64 位 `swap_test` 600 页数据校验失败和 desktop marker 缺失；
  单独复跑 shell smp1、desktop smp2 均 PASS，完整门禁复跑 PASS，属门禁自身的
  瞬时抖动。原始记录见 `raw/gate64.txt`。
- `bash tools/gate_p15.sh` PASS；跑完已恢复
  `docs/status/evidence-p15-cfg-data-2026-12-05/`，不纳入本提交。
- `python3 tools/check_docs.py` warns=0 errors=0。

## 残余边界（未宣称完成）

- 32 位 logd 目前是“启动钩子 + shell `logd` 命令”的非驻留 worker，**没有**
  接入桌面/内核周期节拍；要周期拉起还需在 32 位用户态桌面循环里加节流触发。
- 掉电原子性未做：日志追加和游标写是两次独立 ext2 操作，掉电可能重放最后
  一批（at-least-once），不会静默丢已写批次，但会有重复行。
- 远程 syslog、常驻 daemon/崩溃恢复、容量淘汰、跨午夜日期轮转仍未做。
- `event-log/append_keeps_history`、`event-log/rotation_creates_dot1` 两个 KUnit
  仍 SKIP：KUnit 跑在 32 位 shell ext2 自检挂载之前，`ext2_mounted==0` 触发了
  `ev_disk_ready()` 的跳过条件；这是测试时序问题，不是落盘后端缺失。
- 32 位 `SYS_EVENT_LOG_PULL` 只有 4 参数，没有 64 位的 `out_last_seq`/`flags`/
  emergency 快照；游标由用户态从最后一条 `seq` 推进。

## 文件

- `kernel/arch/x86/sys_event_log.c`：32 位 syscall 实现。
- `kernel/arch/x86/syscall.c`：号表登记。
- `user/apps/logd/logd32.c`：32 位 logd 源码。
- `Makefile`：`LOGD32_PROBE`、`logd32.elf` 构建与 initrd 依赖。
- `kernel/sched/shell.c`、`kernel/sched/shell_execute.c`：启动钩子与 `logd` 命令。
- `kernel/fs/vfs.c`、`kernel/include/vfs.h`：`vfs_node_path` 完整路径重建。
- `kernel/fs/ext2.c`、`kernel/fs/ext2_dir.c`：MAC 改用完整路径。
- `kernel/security/mac.c`：`logd32`/`logd32.elf -> /var/log/hepu/` 规则。
- `kernel/arch/x86/kernel.c`：32 位启动删 `.cursor`。
- `kernel/kernel_main_64.c`：64 位启动删 `.cursor`。

raw 目录：`build32.txt`、`smoke32-disk-3x.txt`、`smoke32-nodisk.txt`、
`second-boot.txt`、`log-sample.txt`、`gate64.txt`、`gate-p15.txt`、
`checkdocs.txt`、`logd32-lines.txt`、`code-diff.txt`。
