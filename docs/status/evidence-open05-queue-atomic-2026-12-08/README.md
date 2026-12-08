# OPEN-05 P3d/P3e：syslog 队列原子写、发送超时与损坏隔离（2026-12-08）

## 范围

32/64 位 `logd` 的 `/var/log/hepu/syslog.queue` 从“先 unlink/O_TRUNC 再 create”改为两阶段提交；64 位复用日志的 `write_log_atomic()`，32 位新增同语义的 `write_queue_atomic()`：

- 入队与 drain 重写前先 `atomic_log_recover(queue)`，current 缺失时从 `.old`/`.tmp` 恢复。
- 新队列先写 `syslog.queue.tmp` 并 `fsync`，再把 current 改名 `.old`、tmp 改名 current、删 `.old`。
- 中断在任一步后，下次启动可从 `.old` 或 `.tmp` 得到完整队列，不再整段清空。
- 32 位 `logd32` 新增 `queue_atomic_recover()`/`write_queue_atomic()`：先写 `.tmp`，current 改名 `.old`，tmp 改名 current，再用 `SYS_UNLINK` 清 `.old`；不扩展 `rename` 覆盖已存在目标。

实现文件：`user/apps/logd/logd.c`、`user/apps/logd/logd32.c`。完整 diff 见 `raw/code-diff.patch`。

同一证据目录再补队列损坏隔离：`logd`/`logd32` 在长度头非法或尾部不足 9 字节时，把剩余原始字节追加到 `/var/log/hepu/syslog.queue.bad`（上限 16 KB），主队列继续处理已解析的完整记录，状态行输出 `bad=<bytes>`；不再在首个坏记录处静默丢弃残余。

同一证据目录补 32 位 ARP 等待上限：`kernel/net/ip.c` 原来按 PIT ticks 等 100 tick，启动早期 PIT 未起跳或 `-nic none` 时会永久停在 `[IP] ARP miss, sending request`。改为固定 300 轮收包泵 + 忙等，不依赖 PIT；无后端约 1-2 秒返回 `[IP] ARP timeout`，让 `logd32` 能走到失败入队路径。

## 64 位验收

| 场景 | 结果 | 证据 |
|---|---|---|
| 无网入队 | `queue=0/1/1/0`；盘上 `syslog.queue` 276 B，内容为两条 RFC5424 记录；`.tmp/.old` 无残留 | `raw/ser64-enqueue.log`、`raw/disk64-enqueue.txt` |
| 二次启动重试 | `queue=18/0/0/0`；18 条队列记录全部返回成功，盘上 `syslog.queue` 删除；`syslog.queue.old/.tmp` 不存在 | `raw/ser64-drain.log`、`raw/net64-drain.log`、`raw/disk64-drain.txt` |
| `.old` 恢复 | 删除 current、只留 276 B `syslog.queue.old` 启动；`atomic_log_recover` 恢复出 2561 B current，`.old` 清除；`queue=0/2/16/0`（旧 2 条保留，本轮 16 条新失败入队） | `raw/ser64-recover.log`、`raw/disk64-recover.txt` |
| 64 位发布构建/门禁 | `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)` | `raw/gate64.log` |
| 32 位 `.old` 恢复并 drain | 预置 276 B `syslog.queue.old`、current 缺失；`logd32` 首轮 `queue=2/0/0/0`，旧 2 条发送成功、队列删除，`.old/.tmp` 无残留 | `raw/ser32-recover-drain.log`、`raw/net32-recover-drain.log`、`raw/disk32-queue.txt` |
| 32 位探针构建 | `make -B -j4 LOGD32_PROBE=1` rc=0 | `raw/build32-probe.log` |
| 32 位无网发送失败入队 | `-nic none`，`[IP] ARP timeout` 后 `logd32` 完成；`queue=0/0/1/0`，盘上 140 B，头 `00000131`（131 B payload），内容为一条 RFC5424 `remote syslog probe` | `raw/ser32-arp-timeout-enqueue.log`、`raw/disk32-enqueue-fail.txt` |
| 32 位发布构建/冒烟 | `make -B -j4` rc=0；启动 KTEST `ALL PASS` | `raw/build32-arp-timeout.log`、`raw/smoke32-arp-timeout.log` |
| 64 位损坏队列隔离 | 预置 140 B 合法记录 + 6 B `BADBAD` 尾；首轮 `queue=0/1/16/0 bad=6`，`.bad` 6 B，内容 `BADBAD`；后续重放 `queue=0/23/0/0` | `raw/ser64-corrupt.log`、`raw/disk64-corrupt.txt` |
| 32 位损坏队列隔离 | 同夹具；`queue=0/1/1/0 bad=6`，`.bad` 6 B；主队列保留旧 140 B + 本轮新 140 B | `raw/ser32-corrupt.log`、`raw/disk32-corrupt.txt` |
| 文档/ABI | `warns=0 errors=0`；`SYSCALL_ABI PASS registered=112 semantic=73 external=36 enotsup=3` | `raw/checkdocs.log`、`raw/syscallabi.log` |

## 测试口径

运行用例使用 `LOGD64_PROBE=1` 探针内核，并在测试镜像中临时置 `hepu_nographics=1` 以便串口 shell 驱动 `logd-syslog`/`logd`；被验证的 `logd.elf` 是同一份生产用户态代码，提交前已把 `hepu_nographics` 恢复为 0。队列在 ext2 分区上的状态由 `dd` 提取分区后 `debugfs stat/cat` 读取。

## 已知边界

- 仍为至少一次语义：发送成功但重写队列前掉电，重试可能重复。
- 32 位队列恢复/写入路径、无网发送失败入队均已实测；ARP 等待已改为固定轮数，不依赖 PIT。
- 远程 syslog 仍是单条 UDP；TLS/TCP、应用层确认与去重键未做。
- `net_sim` 本次采集日志记录了 16 条 SYSLOG 行，`logd` 状态行为 `queue=18/0/0/0`；两者计数差异未单独归因，按至少一次语义保留，不宣称“无重复”。
- 队列损坏已隔离：坏记录之后的剩余字节写入 `.bad`，主队列不再丢残余；`.bad` 上限 16 KB，超出时只保留本次残余；不做坏帧后的重新同步。
