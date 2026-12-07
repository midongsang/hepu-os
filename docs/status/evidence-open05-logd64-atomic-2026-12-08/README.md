# OPEN-05 64 位 logd：失败重试触发 + 两阶段日志提交（2026-12-08）

## 范围

本轮只补 OPEN-05 的两个外围缺口，不重写 64 位 `logd` 为 32 位流式 append，也不改 `rename` 的“目标必须不存在”语义：

- P0：64 位桌面原来只在事件环出现新序号时拉起 `logd`，且无论 logd 成败都推进 `logd_last_seq`，失败后要等新事件才重试。改为每 6 秒无条件 `hepu_exec("/bin/logd.elf")`，与 32 位 `logd32_tick` 对齐；`hepu_exec` 只返回 PID，不在这里判断落盘结果，失败由下一周期自然重试。
- P1：日志写回由“`O_TRUNC` 当前文件 + 整文件重写”改为同目录两阶段：`tmp` 写完 `fsync` → `current -> .old` → `tmp -> current` → 删 `.old`。启动先 `atomic_log_recover()`：current 缺失且 `.old` 在，恢复 `.old`；只有 `.tmp` 在，提升 `.tmp`；current 在则清残留。游标仍单独写，日志提交后才推进；崩溃最多重放最后一批，由既有尾部游标恢复兜底。

边界：不是完整 journal，不保证“恰好一次”；不扩 `SYS_RENAME` 覆盖已存在目标；不把 64 位 logd 改成 append；跨午夜日期 ABI、常驻 daemon、缺口后的历史恢复仍延后。

## 代码

- `kernel/arch/x86_64/desktop64.c`：删除 `logd_last_seq`/`event_log_newest_seq` 条件，6 秒周期无条件执行；正常不再打印 spawn，只在 `hepu_exec < 0` 打印 not found。
- `user/apps/logd/logd.c`：新增 `make_sibling`、`path_exists`、`atomic_log_recover`、`write_log_atomic`；`main()` 在读旧日志前恢复现场，日志改走 `write_log_atomic`；空轮静默，写日志或写游标失败返回 1。
- `kernel/arch/x86_64/ext2_64.c`：非共享 `ext2_find_in_dir` 跳过 `inode==0` 的已删除目录项，避免 rename 留下的空槽被误命中（共享算法本来已跳过）。
- `kernel/arch/x86_64/shell64.c`：新增 `logd-atomic`（current 缺失 + `.old`）与 `logd-atomic-tmp`（current 缺失 + `.tmp`）探针，仅 `HEPU_LOGD64_PROBE` 构建编入。

## 验收

### P0 周期触发

临时在桌面触发点加 `[LOGD] tick` 串口计数（取证后已删除），桌面运行 32 秒：

- `TICKS 6`、`DESKTOP True`（`raw/p0-tick.out`、`raw/p0-tick-serial.log`）。
- 说明 6 秒周期无条件执行；logd 失败不会阻止下一周期再次拉起。

### P1 崩溃恢复

探针构建：`make -C kernel/arch/x86_64 -B -j4 LOGD64_PROBE=1`，rc=0。

`logd-atomic`：预置 current 缺失、`.old` 有 98 B 伪造日志、`.cursor=1`，执行 `logd`：

- 串口：`consumed=0 ... read=1 recover=600 remote=0/0`，`[LOGD-ATOMIC] logd rc=100`。
- 盘上：current 98 B，内容为 `00000600 ... old survives`；`.old` 已清；`.cursor=1`（`raw/atomic-old-disk.txt`）。

`logd-atomic-tmp`：预置 current 缺失、`.tmp` 有 98 B 伪造日志、`.cursor=1：

- 串口：`consumed=0 ... read=1 recover=600 remote=0/0`，`[LOGD-ATOMIC-TMP] logd rc=100`。
- 盘上：current 98 B，内容为 `00000600 ... tmp survives`；`.tmp` 已清；`.cursor=1`（`raw/atomic-tmp-disk.txt`）。

正常提交：`logd` 消费 16 条，`bytes=1352`，`.cursor=16`，无 `.old`（`raw/normal.out`；盘上 debugfs 只显示 `2026-12-08.log`、`.cursor` 和零 inode 的已删除 `.tmp` 槽）。

远程 syslog 回归：`logd-syslog` 造 1 条探针事件，`remote=1/0`；采集端收到 `<14>00000023 ... remote syslog probe`；盘上 `.cursor=23`、日志 105 B（`raw/remote.out`、`raw/remote-receive.txt`、`raw/remote-disk.txt`）。

### 回归

- 64 位 release 构建 rc=0（`raw/build64.log`）；用户态 rc=0（`raw/builduser.log`）；镜像 rc=0。
- `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`（`raw/gate64.log`）。
- 32 位 `make -B -j4` rc=0（`raw/build32.log`）。
- `python3 tools/check_docs.py`：`warns=0 errors=0`（`raw/check-docs.log`）。
- `python3 tools/gen_syscall_doc.py --check`：`SYSCALL_ABI: PASS registered=112 semantic=73 external=36 enotsup=3`（`raw/syscallabi.log`）。

## 已知边界

- 跨启动 `.cursor` 读取仍出现 `read=0 consumed=16`（与 2026-12-07 基线一致），导致二次启动重复写一个 `# boot` 段；本轮 P1 只保证不丢旧文件，不修这个既有游标持久化问题。尾部游标恢复仍可把重复窗口压到最后一批。
- ext2 rename 删除旧项时保留 `inode=0` 目录槽，debugfs 会显示同名零 inode 项；共享查找已跳过，非共享查找本轮补齐跳过。不是完整目录压缩。
- `logd` 失败只在串口/返回码可见；桌面不读取退出码，靠周期重跑兜底。
