# 证据：启动子区间细分与 ext2 块缓存重复初始化修复（2027-01-02）

对应报告：`docs/status/PERF_OPT_EXT2DUP_2027-01-02.md`

- 基线：提交 `5cc58195`（ELF 直映优化后）的干净 worktree `/tmp/hepu-elfdir-after`，已跑 5 轮 TCG SMP2（即 `before-summary.json` / `before-runs/`）。
- 优化后：干净 worktree `/tmp/hepu-ext2dup-after`（`5cc58195` + `fixed.diff`），完整构建后同脚本同参数跑 5 轮（`after-summary.json` / `after-runs/`）。
- `bootsub-net.txt`：在 `5cc58195` 的 scratch worktree（`/tmp/hepu-bootsub`）临时加仅串口 `[BOOTSUB]` 标记跑单轮得到的 `net` 子区间（诊断构建，诊断标记未进入产品源码）。
- `net-phase-compare.txt`：从 10 轮 `serial-desk.ts.log` 提取的 `[BOOT] fs`→`[BOOT] net` 墙钟与 TSC 周期增量。
- `verify_big.c` / `verify-big-result.txt` / `e2fsck-root-after-verify.txt`：带盘无 snapshot 数据校验与根分区 `e2fsck -fn`。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `build-kernel.log`、`build-user.log`、`build-img.log`：clean worktree 完整构建日志（告警 26/3，与基线一致）。
- `hashes.txt`：内核/镜像哈希与告警计数。
- `fixed.diff`：本改动完整 diff。
