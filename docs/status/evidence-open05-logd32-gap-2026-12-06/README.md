# OPEN-05：32 位事件环容量淘汰缺口标记（证据）

日期：2026-12-06。基线 HEAD：`438f296 feat(open05): drive 32-bit logd from idle tick and repair torn tail`。

## 结论

**32 位 `logd32` 不再静默跳过已淘汰事件。** 拉取前先查事件环 `oldest/newest`；若盘上 `.cursor` 落后到 `oldest-1` 之前，先追加一行

```text
# lost <n> seq <after+1>-<oldest-1> newest <newest>
```

再把游标抬到 `oldest-1`，从环里仍可读的最旧条目继续拉。缺口本身不可恢复，这一行只负责把“丢了哪一段”落在日志里。

QEMU 探针实测：`lost=341`，日志首行 `# lost 341 seq 2-342 newest 598`，随后 256 条 `343..598`，`.cursor=598`。

## 代码改动

| 文件 | 改动 |
|---|---|
| `kernel/include/event_log.h` | 声明 `event_log_oldest_seq()` |
| `kernel/shared/log/event_log.c` | 按 `ring_head/ring_count` 实现最旧序号（空环 0） |
| `kernel/arch/x86/sys_event_log.c` | `SYS_EVENT_LOG_PULL cmd=2`：`a2=uint32_t[2]`，回写 `[oldest,newest]`，成功 0 / 失败 -1 |
| `user/apps/logd/logd32.c` | 拉取前查 `cmd=2`；`after != 0 && after < oldest-1` 时写 `# lost` 并把游标抬到 `oldest-1`；输出追加 `lost=<n>`；有缺口写入时仍打印摘要 |
| `kernel/arch/x86/logd32_tick.c` | 仅 `HEPU_LOGD32_PROBE`：`logd32_gap_probe()` 把 `.cursor` 写成 1、清空本轮日志、灌 300 条 `gap flood`，再执行一次 `logd32.elf` |
| `kernel/sched/shell_execute.c` | 仅 `HEPU_LOGD32_PROBE`：shell 命令 `logd-gap` |
| `kernel/sched/shell.c` | 仅 `HEPU_LOGD32_PROBE`：启动自检里先跑一次 `logd32`，再跑一次 `logd-gap` 探针 |

`logd32` 的缺口判断只依赖 syscall 返回值：`cmd=2` 不支持（老内核）时 `oldest=0`，走原来的拉取路径，不会误报 `# lost`。

## QEMU 验收

构建：

```text
make -B -j4 LOGD32_PROBE=1     # rc=0，logd32.elf 13792 B
```

探针启动（60s 带盘，`smoke32.sh --disk 60`）关键串口：

```text
[AUTO] logd32 start
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-06.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 lost=0
[AUTO] logd32 done
[AUTO] logd-gap start
[LOGD32-GAP] cursor=1 events=300 oldest=0x00000157 newest=0x00000256
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/2026-12-06.log bytes=18864 from=1 after=598 failed=0 date_rc=1 repair=0 lost=341
[LOGD32-GAP] logd rc=0x00000004
[AUTO] logd-gap done
```

`oldest=0x157=343`，`newest=0x256=598`，`lost = 343-1-1 = 341`。

debugfs 读回 `/var/log/hepu/2026-12-06.log`：

```text
# lost 341 seq 2-342 newest 598
00000343 ... INFO gap pid=0 code=44 gap flood 44
...
00000598 ... INFO gap pid=0 code=299 gap flood 299
```

- 257 行、18,864 字节（1 行 `# lost` + 256 条事件）。
- `.cursor = 598`。
- 本轮探针先把 `.cursor` 伪造成 1 并清掉初始 `logd32` 已写的日志，所以文件从 `# lost` 开头、没有 `# boot` 头；这是测试夹具口径，不是正常启动的头部形态。

探针冒烟摘要：

```text
serial=1 initrd=1 net=1 desk=1 fault=0 lines=972
ext2_mounted=1 ext2_nodisk=0
ktest_result=PASS ktest=1 fail_suites=0 fail_cases=0 skip_cases=2 p3_skip=0
p3-security: passed=2 failed=0 skipped=0
```

发布构建（不带 `LOGD32_PROBE`，探针与 `logd-gap` 命令均不编译）复验：

```text
make -B -j4                                  # rc=0
bash tools/regress/smoke32.sh --disk 60      # PASS
bash tools/regress/smoke32.sh --no-disk 60   # PASS
```

带盘：`serial=1 initrd=1 net=1 desk=1 fault=0`、`ext2_mounted=1`、`ktest_result=PASS`、p3-security `passed=2 failed=0 skipped=0`。
无盘：`ext2_mounted=0 ext2_nodisk=1`、`ktest_result=PASS`、p3-security 两项预期 SKIP。
最终产物：`kernel.elf` 4,311,104 B、`hepu-kernel.bin` 4,116,705 B、`logd32.elf` 13,792 B。
64 位共享 `event_log.c` 同步复验：`make -C kernel/arch/x86_64 -B -j4` rc=0，`hepu-kernel64.bin` 1,350,552 B；`bash tools/gate64.sh` PASS（shell UP/SMP2 + desktop SMP2）。

## 边界

- `# lost` 只是缺口标记，**不能恢复已覆盖事件**；`oldest..newest` 只有 256 条。
- 探针 `logd-gap` 与启动自动探针只在 `HEPU_LOGD32_PROBE=1` 构建存在；发布构建不包含。
- 探针用 `ide_ext2_write_raw` 直接改 `.cursor` 并清日志，绕过 MAC；仅测试用。
- 缺口判断与随后拉取是两次 syscall，极端并发下 `oldest` 可能又前进几条，最多再漏一小段；当前未做单次原子查询。
- `# lost` 是 `#` 注释行，现有轮转/解析不依赖它。
- 批次 append 与 `.cursor` 落盘仍是两次独立 ext2 操作，掉电最多重放最后一批；无 fsync/事务。

## 原始文件

- `raw/build32-probe.txt`：探针构建日志。
- `raw/build32-release.txt`：发布构建日志。
- `raw/gap-serial.txt`：探针 QEMU 串口关键行。
- `raw/gap-log.txt`：debugfs 读回的 257 行日志全文。
- `raw/cursor.txt`：`.cursor` 内容。
- `raw/smoke32-disk-60-probe.txt`：探针构建带盘 60s 冒烟摘要。
- `raw/smoke32-disk-60-release.txt`：发布构建带盘 60s 冒烟摘要。
- `raw/smoke32-nodisk-60-release.txt`：发布构建无盘 60s 冒烟摘要。
- `raw/checkdocs.txt`：`python3 tools/check_docs.py`，warns=0 errors=0。
- `raw/build64.txt`：64 位构建日志。
- `raw/gate64.txt`：64 位完整门禁 PASS。
- `raw/artifacts.txt`：本次产物尺寸。
- `raw/code-diff.txt`：本次代码 diff（提交前采集）。
