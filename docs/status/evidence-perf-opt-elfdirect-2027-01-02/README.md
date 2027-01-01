# 证据：P1-2 ELF 装载双缓冲消除（2027-01-02）

对应报告：`docs/status/PERF_OPT_ELFDIRECT_2027-01-02.md`

- 基线：干净 worktree HEAD `4454f026`（`/tmp/hepu-elfdir-base`），完整构建后先跑 5 轮 QEMU 6.2 TCG SMP2 `perf_baseline.py`。
- 优化后：干净 worktree HEAD `4454f026` + `fixed.diff`（`/tmp/hepu-elfdir-after`），完整构建后同脚本同参数跑 5 轮。
- `before-summary.json` / `after-summary.json`：`perf_baseline.py` 汇总；原始串口与 qemu 日志在 `before-runs/run1..5`、`after-runs/run1..5`。
- `elf-load-subphase.txt`：从 10 轮 `serial-desk.ts.log` 提取的 `Total memory needed`→`Mapped code` 串口时间戳（5 轮值与中位）。
- `verify_big.c` / `verify-big-result.txt`：带盘无 snapshot 数据校验探针（1MB 分块 4K/8K/12K/64K、10MB、11 个只读文件哈希）；`e2fsck-root-after-verify.txt`：校验后根分区 `e2fsck -fn`。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `build-kernel.log`、`build-user.log`、`build-img.log`：clean worktree 完整构建日志（告警 26/3，与基线一致）。
- `hashes.txt`：内核/镜像/udesk64 哈希与告警计数。
- `fixed.diff`：本改动完整 diff。
