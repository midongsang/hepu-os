# P3-1 可观测噪声清理证据（2026-12-22）

状态文档：[P3_1_NOISE_CLEANUP_2026-12-22.md](../P3_1_NOISE_CLEANUP_2026-12-22.md)

| 文件 | 内容 |
|---|---|
| `build_info.txt` | 构建命令、注入方式、内核布局与各产物大小/sha256 |
| `image_sha256.txt` | P3-1 pristine 镜像 / rootfs / 内核 / resident / logd / 会话脚本 sha256 |
| `inject.log` | debugfs 替换会话脚本与用户程序日志 |
| `e2fsck_before.log` | 注入后、运行前 rootfs `e2fsck -fn` 0 错误 |
| `noise_compare.txt` | F0 与 P3-1 两轮串口行数、字节数与各类噪声计数对比 |
| `run1_*` / `run2_*` | 两轮 SMP2 G3 门禁：report、summary、perf_probe.json/csv、gate_stdout、perf_stdout、serial |
| `e2fsck_post_run1.log` / `e2fsck_post_run2.log` | 两轮后 rootfs 检查（仅 `/tmp/xorg.log` guest 侧失效目录项） |
| `postrun_checks.txt` | 注入文件哈希复核、两轮门禁/串口检查与 legacy 探针对照结论 |
| `legacy_resident_sched_probe_f0_stdout.log` / `legacy_resident_sched_probe_p31_stdout.log` | F0 基线 vs P3-1 的旧 resident_sched 探针（1 GB 手工启动路径）同样 #GP 的对照输出 |