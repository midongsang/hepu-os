# OPEN-05 P3a 远程 syslog 持久重试队列证据（2026-12-08）

## 范围

32/64 位 `logd` 的远程 syslog 发送失败路径增加磁盘队列：

- `/var/log/hepu/syslog.queue`，记录格式 `8 位十进制长度 + '\n' + 完整 RFC5424 报文`。
- 上限 8 KB，单条报文上限 512 B；队列满时拒绝新事件，`queue_drop` 计数。
- 启动先 `drain` 队列：成功发送的记录删除，遇到第一个失败保留该条及后续全部记录；队列清空后删除文件。
- 本轮新事件发送失败后，后续事件继续构造并入队，不再逐条等待网络。
- 串口状态行新增 `queue=sent/kept/added/drop`。
- 语义为至少一次：发送成功但重写队列前掉电，同一报文可能重复发送。

实现文件：`user/apps/logd/logd.c`、`user/apps/logd/logd32.c`。完整 diff 见 `raw/code-diff.patch`。

## 64 位验收

| 场景 | 结果 | 证据 |
|---|---|---|
| 正常远程发送 | `remote=1/0 queue=0/0/0/0`；net_sim 收到 `2026-12-08T01:46:43` 报文 | `raw/ser64-normal.log`、`raw/net64-normal.log` |
| 无后端发送失败入队 | `remote=0/1 queue=0/0/1/0`；盘上 `syslog.queue` 138 B，内容 `00000129\n<14>1 ... 01:52:16 ... remote syslog probe` | `raw/ser64-enqueue.log`、`raw/disk64-enqueue.txt` |
| 二次启动重试队列 | `remote=16/0 queue=1/0/0/0`；采集端先收到队列旧报文 `01:52:16`，再收到本轮 `01:52:23` 新事件（`consumed=16`）；盘上队列文件已删除 | `raw/ser64-drain.log`、`raw/net64-drain.log`、`raw/disk64-drain.txt` |
| 64 位构建/门禁 | `make -C user -B -j4` rc=0；`make -C kernel/arch/x86_64 -B -j4` rc=0；`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)` | `raw/build64-user.log`、`raw/build64-kernel.log`、`raw/gate64-final.log` |

64 位镜像：`/tmp/hepu64-p3a-final.img`（release）。`raw/disk64-enqueue.txt`/`disk64-drain.txt` 由 ext2 分区 `dd` 后 `debugfs` 读取，镜像本身不归档。

## 32 位验收

| 场景 | 结果 | 证据 |
|---|---|---|
| 预置队列重试（探针构建） | `remote=256/0 queue=1/0/0/0`；采集端首包为队列里的 `2026-12-08T01:20:00 ... queued probe` | `raw/ser32-probe-drain.log`、`raw/net32-probe-drain.log` |
| 预置队列重试（release） | 启动后 `remote=256/0 queue=1/0/0/0`，随后队列文件删除 | `raw/ser32-release-drain.log`、`raw/net32-release-drain.log`、`raw/disk32-release-drain.txt` |
| 32 位构建/冒烟 | `make -B -j4` rc=0；`ktest_result=PASS ... skip_cases=2`；`[regress] ✓ 冒烟通过（mode=disk）` | `raw/build32-release.log`、`raw/smoke32-final.log` |
| 发送失败入队 | **未取证**：无 net_sim 或 `-nic none` 时 `logd32` 首条发送卡在 `[IP] ARP miss, sending request`，QEMU 超时前没有 `[LOGD32]` 输出，队列路径未到达 | `raw/ser32-enqueue-blocked.log` |

32 位队列读取/删除、主流程 drain 已在 release 实测；`queue_put` 与 64 位共用同一格式和边界逻辑，但 32 位“发送失败后入队”的独立串口/盘上证据仍缺。根因是 32 位 `SYS_SYSLOG_SEND` 在无后端时等待 ARP 解析，没有发送超时，P3a 未改内核发送路径。

## 文档/ABI

`python3 tools/check_docs.py` → `warns=0 errors=0`；`python3 tools/gen_syscall_doc.py --check` → `SYSCALL_ABI PASS registered=112 semantic=73 external=36 enotsup=3`。见 `raw/checkdocs.log`、`raw/syscallabi.log`。

## 已知边界

- 队列写：64 位已在 2026-12-08 补两阶段提交（`syslog.queue.tmp` 写完 `fsync` → `syslog.queue` 改名 `.old` → tmp 改名 current → 删 `.old`，启动从 `.old/.tmp` 恢复），见 `docs/status/evidence-open05-queue-atomic-2026-12-08/`；32 位仍是先 `unlink` 再 create，写中掉电可能丢整个队列。
- at-least-once，可能重复；没有去重键。
- 队列满时拒绝新事件（`queue_drop`），不淘汰最旧记录。
- 32 位无网络时首条发送可能阻塞在 ARP 等待，入队发生在发送返回失败之后；P3a 未加发送超时。
- 远程仍为单条 UDP，无 TLS/TCP、无重试上限/退避。
- 常驻 daemon、缺口历史恢复仍属 P3b/P3c。
