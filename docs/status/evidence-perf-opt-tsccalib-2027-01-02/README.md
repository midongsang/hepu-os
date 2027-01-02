# 证据：启动早期事件日志/时间源解除 20ms 惰性 TSC 标定（2027-01-02）

对应报告：`docs/status/PERF_OPT_TSCCALIB_2027-01-02.md`

- 基线：提交 `92e6eede` 的干净 worktree（`/tmp/hepu-base3`），构建日志 `build-kernel.log` / `build-user.log` / `build-img.log`（告警 26/3 与既有基线一致）。
- 优化后：干净 worktree `/tmp/hepu-opt4`（`92e6eede` + `fixed.diff`），完整 clean 构建（内核告警 26/0 error、用户态 3/0 error）。
- `before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`：同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）`perf_baseline.py --runs 1 --smp 2` 汇总与每轮串口/QEMU 日志；每对使用同一套 perf 探针镜像（`/tmp/base3-perf.img`、`/tmp/opt4-perf.img`）。
- `boot-early-compare.txt`：10 轮串口时间戳提取的 `entry->cores` 墙钟、`[BOOT] cores` 周期与 `cores->hw_driver` 对照。
- `verify_big.c` / `verify-big-result.txt` / `e2fsck-root-after-verify.txt`：带盘无 snapshot 数据完整性探针与根分区 `e2fsck -fn`。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `hashes.txt`：内核/镜像哈希与告警计数；`fixed.diff`：本改动完整 diff。
