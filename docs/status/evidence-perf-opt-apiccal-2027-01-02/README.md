# 证据：APIC 定时器 HPET 标定窗口缩短（2027-01-02）

对应报告：`docs/status/PERF_OPT_APICCAL_2027-01-02.md`

- 基线：提交 `9d5b7915`（主仓库 HEAD，内核二进制与镜像哈希见 `hashes.txt`）。
- 优化后：干净 worktree `/tmp/hepu-cal-opt`（`9d5b7915` + `fixed.diff`），完整 clean 构建（内核告警 26/0 error、用户态 3/0 error）。
- `before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`：同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）`perf_baseline.py --runs 1 --smp 2` 汇总与每轮串口/QEMU 日志；每对分别使用干净构建的 perf 探针镜像（`/tmp/cal-base-perf.img`、`/tmp/cal-opt-perf.img`）。`base-2`/`base-4` 首跑在 IO 阶段启动停在 `[OK] TSS loaded` 后串口 socket 超时失败，按原镜像重跑成功；目录中为有效的 5 轮记录，每轮 `runs_ok=1`。
- `security-phase-compare.txt`：10 轮串口时间戳提取的 `[BOOT] hw_driver`→`[BOOT] security` 墙钟、`security` 阶段周期增量、全启动阶段周期合计与 `[APIC] timer calibrated` 的 `tick_hz`/`ICR`。
- `bootsub-security-app.txt`：基线 `9d5b7915` 上临时 `[BOOTSUB]` 诊断标记的 `hw_driver`→`security` 与 `app_framework` 子区间输出（诊断 worktree `/tmp/hepu-diag2`，未提交），其中 `smp_timer` 0x02AF14EA（45.04M cycles）定位 APIC 标定热点；同文件保留 `mouse_cfg` 等 `app_framework` 下一步线索。
- `verify_big.c` / `verify-big-result.txt` / `e2fsck-root-after-verify.txt`：带盘无 snapshot 数据完整性探针与根分区 `e2fsck -fn`。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `hashes.txt`：内核/镜像哈希、告警计数与布局；`fixed.diff`：本改动完整 diff。
