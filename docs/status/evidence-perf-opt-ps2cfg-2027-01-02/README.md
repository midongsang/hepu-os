# 证据：PS/2 配置字节读取避免键盘抢占（2027-01-02）

对应报告：`docs/status/PERF_OPT_PS2CFG_2027-01-02.md`

- 基线：提交 `c5c98569`（主仓库 HEAD，内核二进制与镜像哈希见 `hashes.txt`）。
- 优化后：干净 worktree `/tmp/hepu-ps2-opt`（`c5c98569` + `fixed.diff`），完整 clean 构建（内核告警 26/0 error、用户态 3/0 error）。
- `before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`：同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）`perf_baseline.py --runs 1 --smp 2` 汇总与每轮串口/QEMU 日志；每对分别使用干净构建的 perf 探针镜像（`/tmp/ps2-base-perf.img`、`/tmp/ps2-opt-perf.img`）。`opt-2` 首跑脚本返回 rc=1，删除输出目录后按同一镜像重跑成功；首跑日志未保留，目录中为成功的 5 轮记录，每轮 `runs_ok=1`。
- `app-framework-compare.txt`：10 轮串口时间戳与 `[BOOT]` 阶段周期增量提取的 `app_framework` 周期、全启动阶段周期合计、`sys_service→app_framework` 墙钟。
- `baseline-bootsub.txt`：上一轮基线诊断输出（`mouse_cfg` 0xC48360 / `m_cfg_waitout` 0xB91298），用于定位 PS/2 配置读取超时热点。
- `ps2-diag-baseline.txt`：基线 `c5c98569` 上临时 `[BOOT] PS2DIAG` 打印（未提交，仅在 `ps2_wait_output()` 超时分支输出 `g_kbd_irq_count` 增量与最终状态）确认配置响应被键盘 IRQ1 抢走：`irq_delta=0x1 status=0x0x1C`。
- `verify_big.c` / `verify-big-result.txt` / `e2fsck-root-after-verify.txt`：带盘无 snapshot 数据完整性探针与根分区 `e2fsck -fn`。
- `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`ci-qemu-smoke.txt`/`ci-qemu-smoke-serial.log`、`p1-5-timezone-smoke.txt`：门禁结果。
- `hashes.txt`：内核/镜像/根分区哈希、告警计数与布局；`fixed.diff`：本改动完整 diff。
