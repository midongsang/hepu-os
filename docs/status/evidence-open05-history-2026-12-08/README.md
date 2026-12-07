# OPEN-05 P3b 增量历史环证据（2026-12-08）

## 范围

在共享事件日志中新增第二层增量历史环：

- 热环 `EVENT_LOG_CAP=256` 不变，`journal`/`snapshot` 仍只读热环。
- 历史环 `EVENT_HISTORY_CAP=1024`，`event_log_write()` 在同一个锁内同时写热环和历史环。
- `event_log_pull_after()` 改从历史环按 seq 补齐；`event_log_oldest_seq()` 返回历史环最旧序号。
- 历史环溢出后仍会丢最旧条目，`logd32` 继续按 `oldest` 写 `# lost`；不是无限保留。
- 启动时 `event_log_clear()` 同时清空热环和历史环。

实现：`kernel/include/event_log.h`、`kernel/shared/log/event_log.c`。32/64 两个 gap 探针分别在 `kernel/arch/x86/logd32_tick.c`、`kernel/arch/x86_64/shell64.c`。完整 diff 见 `raw/code-diff.patch`。

## 32 位验收

`logd-gap` 探针先清环、灌 300 条 `gap flood`，把盘上 `.cursor` 写到 `oldest-1`，再跑 `logd32`。

- 探针行：`[LOGD32-GAP] cursor=0x0000012A events=300 oldest=0x0000012B newest=0x00000256`。
- `logd32`：`consumed=300 batches=19 ... bytes=21980 from=298 after=598 ... lost=0`。
- 盘上 `20261208.log` 22,052 B，seq 299..598 共 300 条连续 `gap flood`，`# lost` 计数 0；`.cursor=599`。
- 对照：若只有 256 条热环，`oldest` 会是 343，`after=298` 会触发 `# lost 44`；本次 `oldest=299`，说明历史环保留了被热环淘汰的 44 条。

证据：`raw/ser32-gap.log`、`raw/disk32-gap.txt`。

## 64 位验收

`logd-gap` 探针同样清环、灌 300 条、游标写 `oldest-1`；64 位 `logd` 单次只拉 16 条，探针连续跑 20 轮模拟桌面 120s tick。

- 探针行：`[LOGD-GAP] cursor=22 events=300 oldest=23 newest=322`。
- 19 轮有效拉取：前 18 轮各 `consumed=16`，最后一轮 `consumed=12`，合计 300；第 20 轮空轮。
- 盘上 `20261208.log` 4,985 B，seq 23..322 共 300 条连续 `gap flood`，`# lost` 计数 0；`.cursor=322`。
- 对照：只有 256 条热环时，`after=22` 会丢 seq 23..66（44 条）；本次全部落盘。

证据：`raw/ser64-gap.log`、`raw/disk64-gap.txt`、`raw/run64-gap.out`。

## 构建与回归

- 32 位 release：`make -B -j4` rc=0；`ktest_result=PASS ... fail_cases=0 skip_cases=0`；`[regress] ✓ 冒烟通过（mode=disk）`。
- 64 位 release：`make -C user -B -j4` rc=0；`make -C kernel/arch/x86_64 -B -j4` rc=0；`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- 64 位正常远程 syslog 回归：`remote=1/0 queue=0/0/0/0`，net_sim 收到 `2026-12-08T02:05:47`。
- 文档/ABI 检查后续按仓库命令复跑。

## 已知边界

- 历史环是内存环，掉电/重启后不保留；跨启动历史恢复仍未做。
- 1024 条是固定上限，约 200 KB BSS（64 位 200 B/条、32 位 192 B/条）；超出后仍写 `# lost`。
- 热环与历史环双写增加每次 `event_log_write()` 的拷贝成本；仍在同一自旋锁内，未做无锁双缓冲。
- `journal`/`snapshot` 仍只显示热环 256 条，历史环只服务增量拉取。
