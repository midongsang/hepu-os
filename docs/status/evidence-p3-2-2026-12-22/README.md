# P3-2 渲染路径 A/B 证据（2026-12-22）

状态文档：[P3_2_RENDER_AB_2026-12-22.md](../P3_2_RENDER_AB_2026-12-22.md)

## 目录

- `control_lp1_fresh/`：LP_NUM_THREADS=1 对照，SMP2 两轮 PASS。
- `lp2/`：LP_NUM_THREADS=2，SMP2 两轮 PASS（采用配置）。
- `auto/`：不设置 LP_NUM_THREADS（llvmpipe auto），SMP2 两轮 PASS。
- `noshadow/`、`res640/`：**无运行证据**（仅构建注入，按路线暂缓）。
- `control_lp1/`：P3-1 历史两轮对照（非本轮 fresh 对照，不计入均值）。
- `variant-build/`：4 个变体镜像的 e2fsck、debugfs 注入日志、sha256、xash-session/xorg.conf 变体文件。
- `summarize.py` / `summary_runs.json` / `summary_runs.csv` / `summary_means.json`：从本目录 JSON + serial 重新汇总；缺失变体会打印 `MISSING`。

每个已完成变体保留 `run1_*` / `run2_*` 的 `report.txt`、`summary.json`、`perf_probe.json`、`perf_probe.csv`、`serial.log`、`gate_stdout.log`、`perf_stdout.log`（不含 3 GB `run.img` 和大量轮询截图）。

## 关键结果

- 6/6 轮 G3 门禁 PASS，`serial_hygiene` 均为 0，无 `PANIC/#PF/#GP/Host_Error`。
- LP=2 相对 LP=1 对照，两轮 `gameplay` period p50/p95 与 swap p50/p95 均更低；均值 p50 6380.0→5390.5 ms（-15.5%），p95 8984.0→7556.5 ms（-15.9%），swap p50 6115.0→5211.0 ms（-14.8%）。
- `auto` 无一致收益且 `map_load` 均值更慢，不采用。
- 只有 2 轮且 `lp2` 轮间波动较大；vCPU1 未上升，不能据此宣称跨核并行收益。