# P1-1 实验：桌面首帧软阴影热路径（2027-01-01）

对应状态报告：`docs/status/PERF_OPT_SHADOW_2027-01-01.md`。

- `fixed.diff`：相对 `75b768c7` 的 `user/apps/desk_shell/desk_shell.c` 改动。
- `before-summary.json` / `after-summary.json`：修复前/后各 5 轮 `perf_baseline.py --runs 5 --smp 2` 汇总（同宿主同会话、同 perf 镜像参数）。
- `before-runs/run1..5`、`after-runs/run1..5`：每轮串口时间戳日志与 qemu 日志。
- `screenshot-diff.txt`：1024×768 QEMU screendump 前后逐像素比较（diff_pixels=0）。
- `gate64-desktop-smp2.txt` / `gate64-shell-smp2.txt`：门禁输出。
- `build-user.log`：干净 worktree 用户态构建日志。
- `hashes.txt`：修复前/后镜像与 `udesk64.elf`/内核 sha256。

## 结论

Editor 冷启动中位 574.4→294.3ms（-48.8%），其中 READY→首帧 COMMIT 435→153ms，阴影掩膜计算 372→98ms（-73.7%）；Terminal/Files 冷启动分别 -39.1%/-36.4%；视觉逐像素一致；desktop/shell gate64 双 PASS。
