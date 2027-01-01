# P1-4 实验：IDE Bus-Master DMA 块传输（2027-01-02）

对应状态报告：`docs/status/PERF_OPT_IDE_DMA_2027-01-02.md`。

- `fixed.diff`：相对 `19a736ec` 的 `kernel/arch/x86_64/ide64.c` 改动。
- `before-summary.json` / `after-summary.json`：修复前/后各 5 轮 `perf_baseline.py --runs 5 --smp 2` 汇总（同宿主同会话、同 perf 镜像参数；修复前先跑完基线，再修改源码）。
- `before-runs/run1..5`、`after-runs/run1..5`：每轮串口时间戳日志与 qemu 日志。
- `verify_big.c` / `verify-big-result.txt`：写/读数据完整性探针源码与实跑结果（1MB 分块 4K/8K/12K/64K 哈希 + 10MB 跨二级间接表哈希 + 11 个只读文件哈希）。
- `e2fsck-root-after-verify.txt`：带盘（无 snapshot）跑完 verify_big 后抽出根分区 `e2fsck -fn` 输出。
- `gate64-desktop-smp2.txt` / `gate64-shell-smp2.txt`：SMP2 门禁输出。
- `ci-qemu-smoke.txt` / `ci-qemu-smoke-serial.log`：`tools/ci/qemu_smoke.py` 输出与串口。
- `p1-5-timezone-smoke.txt`：`tools/ci/p1_5_timezone_smoke.py` 输出（无密码/有账户两场景）。
- `build-kernel.log` / `build-user.log`：干净 worktree 内核/用户态构建日志（告警 26/3，与既有基线一致）。
- `hashes.txt`：修复前/后内核、单镜像、perf 探针镜像 sha256 与告警计数。

## 结论

同会话 5 轮 TCG SMP2 中位：1MB 顺序写 377→100ms（-73.5%）、1MB 顺序读 268→43ms（-84.0%）、100 文件创建+写+关 2539→1356ms（-46.6%）、100 文件删除 933→207ms（-77.8%）；开机 2533.2→1941.8ms（-23.3%），Terminal/Files/Editor 冷启动 -31.5%/-27.1%/-17.4%；未触盘控制项 `getpid`/`forkwait` 基本不变（0%/-0.2%）。数据哈希一致、`e2fsck -fn` clean、desktop/shell gate64 双 PASS、CI smoke 与 P1-5 时区 smoke PASS。
