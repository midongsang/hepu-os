# 证据：ext2/blk 缓存槽批量池化（2027-01-02）

对应报告：`docs/status/PERF_OPT_CACHEPOOL_2027-01-02.md`

- 基线：提交 `0ad75a7d`（主仓库 HEAD，内核二进制与镜像哈希见 `hashes.txt`）。
- 优化后：干净 worktree `/tmp/hepu-pool`（`0ad75a7d` + `fixed.diff`），完整 clean 构建（内核告警 26/0 error、用户态 3/0 error）。
- `before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`：同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）`perf_baseline.py --runs 1 --smp 2` 汇总与每轮串口/QEMU 日志；每对使用同一套 perf 探针镜像（`/tmp/ide-perf.img`、`/tmp/pool-perf.img`）。
- `net-phase-compare.txt`：10 轮串口时间戳提取的 `[BOOT] fs`→`[BOOT] net` 墙钟、`net` 阶段周期增量与全启动阶段周期合计。
- `bootsub-net.txt`：基线 `0ad75a7d` 上临时 `[BOOTSUB]` 诊断标记的 `net` 子区间输出（诊断 worktree `/tmp/hepu-diag`，未提交），用于定位 `e2_cache_init`（0x00B64AF4）与 `e2_gdt`（0x00D764C6，含 `blk_cache` 懒初始化）两处热点。
- `verify_big.c` / `verify-big-result.txt` / `e2fsck-root-after-verify.txt`：带盘无 snapshot 数据完整性探针与根分区 `e2fsck -fn`。
- `fs-conform.txt` / `fs-conform64.log`：`tools/fs_conform.sh` 跨架构 ext2 契约 PASS 记录（已先删除 `build_v250` 做 clean 构建，验证脚本修复不再误报源文件名 `kunit_error_boundary.c`）。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `hashes.txt`：内核/镜像哈希、告警计数与布局；`fixed.diff`：本改动完整 diff（含 `tools/fs_conform.sh` 误判修复）。
