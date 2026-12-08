# OPEN-05：跨午夜游标补扫（2026-12-08）

## 范围

`logd`/`logd32` 原来只从当天日志尾部恢复游标。跨午夜后，如果当天日志还没建立、或尾部最大值低于游标，恢复会返回 0，可能让已落盘的前一天事件再次进入当天日志，或让游标停在旧值。

本次补：

- 新增 `prev_date()`：从 `YYYYMMDD` 计算前一天，处理月末、年末和闰年；`prev_date` 非法时返回 0。
- 新增 `recover_cursor_from_prev(boot_date, after)`：按前一天日期拼 `/var/log/hepu/YYYYMMDD.log`，复用同一 `recover_cursor_from_log()` 扫描尾部。
- 主路径先扫当天，再扫前一天，取较大值。
- 只有游标 `after > 0` 时才可能从日志恢复；`after == 0` 是本次启动首批，保持原语义，不因前一天日志把新启动的事件全部跳过。
- 恢复值大于原游标时立即写回 `.cursor`，即使本轮没有新事件也落盘，避免每 6 秒 tick 重复补扫，或下一轮把已落盘事件重复追加。

实现文件：`user/apps/logd/logd.c`、`user/apps/logd/logd32.c`。32 位验收夹具与命令在 `kernel/arch/x86/logd32_tick.c`、`kernel/sched/shell.c`、`kernel/sched/shell_execute.c`，只编入 `LOGD32_PROBE + LOGD32_CROSSDAY` 构建。

## 32 位验收

夹具：前一天 `20261207.log` 一行 `00000900 crossday previous day probe`，游标 800，当天 `20261208.log` 不存在；启动早期跑 `logd32.elf`。

| 项 | 结果 | 证据 |
|---|---|---|
| 跨日恢复 | `from=900 after=900 recover=900`，`consumed=0`（当天无新事件，游标仍从 800 抬到 900） | `raw/ser32-crossday.log` |
| 游标落盘 | `.cursor` 内容 `900`，3 B | `raw/disk32-cursor.txt` |
| 前一天日志 | 37 B，`00000900 ...` | `raw/disk32-prev.txt` |
| 构建 | `make -B -j4 LOGD32_PROBE=1 LOGD32_CROSSDAY=1` rc=0 | `raw/build32-crossprobe.log` |

说明：`ser32-crossday.log` 截取的是 `[AUTO] logd32-crossday ...` 到 `done` 的首次执行块。后续自动探针（`logd-recover-boot` 等）会重设游标，不属于本用例。

## 64 位验收

夹具：探针版 `logd.elf`；前一天 `20261207.log` 一行 `00000900 ...`；盘上放 `.cross_cursor` 标记，`logd` 启动时用 VFS 写游标 800 再走正常恢复；当天日志不存在。

| 项 | 结果 | 证据 |
|---|---|---|
| 跨日恢复 | 自动 `logd`：`last_seq=22 read=800 recover=900` | `raw/ser64-crossday.log` |
| 游标落盘 | `.cursor` 内容 `900`，3 B | `raw/disk64-cursor.txt` |
| 构建 | `make -C user -B -j4 LOGD64_PROBE=1` rc=0 | `raw/build64-crossprobe.log` |

## 回归

- 32 位发布构建 `make -B -j4` rc=0；带盘 `smoke32.sh` PASS（`ktest_result=PASS`、`fail_suites=0`、`skip_cases=0`、`p3-security 2 passed`）：`raw/build32-release.log`、`raw/smoke32.log`。
- 64 位发布用户态构建 rc=0（探针验收后重建，不带 `LOGD64_PROBE`）。

## 边界

- 只补扫前一天一天，不遍历任意历史；历史环溢出仍走既有 `# lost`。
- 只在游标非 0 时恢复；内核启动会清 `.cursor`，避免把上一 boot 的日志序号套到本次启动。
- 前一天日志尾部若在最后一个 `# boot` 之后无事件，按既有 `scan_log_line` 语义返回 0。
- 没有实现“游标完全丢失后从多天日志推断”的通用恢复；跨日补扫只覆盖“游标存在但落后”的场景。
