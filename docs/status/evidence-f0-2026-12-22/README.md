# F0 干净基线镜像证据（2026-12-22）

状态文档：[F0_CLEAN_BASELINE_2026-12-22.md](../F0_CLEAN_BASELINE_2026-12-22.md)

| 文件 | 内容 |
|---|---|
| `build_info.txt` | 修复步骤、异常硬链接清单、注入哈希、镜像/rootfs sha256 |
| `e2fsck_repair.log` | 原始根分区副本修复日志（清 inode 13 busybox、元数据修复） |
| `e2fsck_after_repair.log` | 修复后 `e2fsck -fn` 0 错误 |
| `e2fsck_after_inject.log` | 注入脚本+探针后 `e2fsck -fn` 0 错误 |
| `cleanup_hardlinks.log` | debugfs 清除异常硬链接日志 |
| `e2fsck_final_before_runs.log` | 最终镜像烧回后、两轮门禁前 `e2fsck -fn` 0 错误 |
| `inject.log` | debugfs 注入脚本与帧探针日志 |
| `image_sha256.txt` | 最终镜像与 `rootfs-final.ext2` sha256 |
| `run1_*` / `run2_*` | 同一镜像连续两轮 SMP2 门禁：report、summary、gate_stdout、serial、perf_probe.json/csv |
| `e2fsck_post_run1.log` / `e2fsck_post_run2.log` | 两轮后 rootfs 检查（仅 guest 生成的 `engine.log` 失效目录项） |
| `postrun_checks.txt` | 两轮后探针/脚本 inode、哈希与串口检查汇总 |