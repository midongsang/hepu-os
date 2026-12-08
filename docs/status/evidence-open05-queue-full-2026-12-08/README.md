# OPEN-05：syslog 队列满时不静默丢日志（2026-12-08）

## 范围

32/64 位 `logd` 的 `/var/log/hepu/syslog.queue` 在 8 KB 上限内写不下新报文时，不再把新报文静默丢弃：

- 队列满时按“淘汰最旧、保留最新”处理：从队首逐条取出完整记录，`memmove` 剩余队列，再腾出空间给新报文。
- 被淘汰的原始记录按原 framing（`<9 位长度>\n` + payload）追加到 `/var/log/hepu/syslog.queue.drop`，上限 16 KB；超出上限时只保留本次淘汰内容。
- 被淘汰字节是取证旁路，不参与 `syslog_queue_drain()` 重放，不改变主队列的至少一次语义。
- 若队列清空后仍放不下单条新报文，则把新报文本身写 `.drop`，状态计 `queue_drop`，同样不静默丢。
- `.drop` 与既有 `.bad` 共用 `syslog_queue_side_append()`，写前执行 `atomic_log_recover`/`queue_atomic_recover`，写时复用 `write_log_atomic()`/`write_queue_atomic()`，保持两阶段提交。
- 状态行在 `queue=sent/kept/added/drop` 后新增 `evict=<n>`；`n` 为本次淘汰的旧记录条数，仅 `n>0` 时打印，空轮静默条件同步纳入 `queue_evict>0`。

实现文件：`user/apps/logd/logd.c`、`user/apps/logd/logd32.c`。完整 diff 见 `raw/code-diff.patch`。

## 64 位验收

测试盘 `/tmp/hepu64-qfull7.img`（由基础盘替换 `user/build/logd.elf` 生成）：根 ext2 LBA 13000，预置 54 条、8154 B 满队列，`/var/log/hepu/syslog.conf` 为不可达的 `10.0.2.2 514`，`-nic none` 启动；自动 `logd` 先 drain 失败保留 54 条，再拉取 16 条启动事件入队并触发淘汰。

| 场景 | 结果 | 证据 |
|---|---|---|
| 满队列入队 | 串口 `queue=0/54/16/0 evict=15`；主队列 8174 B，首记录 payload `OLD15`；`.drop` 2265 B，首记录 payload `OLD00`，即 15 条 × 151 B 旧记录 | `raw/ser64-queue-full.log`、`raw/queue64-after.bin`、`raw/drop64.bin` |
| 64 位用户态构建 | `make -C user -B -j4` rc=0 | `raw/build64-user.log` |

## 32 位验收

测试盘 `/tmp/hepu32-qfull3.img`：`LOGD32_PROBE=1` 构建，根分区预置同一份 54 条、8154 B 满队列；探针启动写 `192.168.1.1 514`，`-nic none` 下先 drain 失败保留 54 条，再压一条 `remote syslog probe` 触发淘汰。

| 场景 | 结果 | 证据 |
|---|---|---|
| 满队列入队 | 串口 `queue=0/54/1/0 evict=1`；主队列 8143 B，首记录 payload `OLD01`；`.drop` 151 B，首记录 payload `OLD00` | `raw/ser32-queue-full.log`、`raw/queue32-after.bin`、`raw/drop32.bin` |
| 32 位探针构建 | `make -B -j4 LOGD32_PROBE=1` rc=0 | `raw/build32-probe.log` |
| 32 位发布构建 | `make -B -j4` rc=0 | `raw/build32-release.log` |
| 32 位带盘冒烟 | `smoke32.sh` 通过：`ktest_result=PASS`、`fail_suites=0`、`skip_cases=0`、`p3-security 2 passed` | `raw/smoke32-release.log` |

## 口径与边界

- 淘汰单位是“队首完整记录”，只解析队首长度头；长度头非法或越界时返回 0，不做坏帧后的重新扫描，坏帧仍走既有 `.bad` 隔离路径。
- 主队列仍是至少一次语义：发送成功但重写队列前掉电，重试可能重复；本轮没有把 `.drop` 变成第二重试队列。
- `.drop` 只保留最近一次淘汰内容，上限 16 KB；不做轮转，也不提供重放入口。
- `.drop` 先于主队列提交写入；若在两者之间掉电，`.drop` 里可能留有仍在主队列中的旧记录，即旁路会出现重复/假淘汰记录。主队列不会因此少数据，`.drop` 只是取证旁路，不据此判定重放。
- `queue_added` 统计成功进入队列的新报文；被淘汰旧记录计入 `queue_evict`，不冲减 `queue_added`。新报文因空队列仍放不下而写 `.drop` 时计 `queue_drop`。
- 64 位运行时取证走的是 BIOS 图形启动下的自动 `logd`，不是串口 shell 手动 `logd-syslog`；被验证的用户态 `logd.elf` 与生产构建同源。64 位 `MB info addr=0x0` 导致 `hepu.graphics=0` 不生效的启动链问题仍未修，不影响本用例。
- 32 位此前用 54×149=8046 B 夹具未触发淘汰：新报文 140 B 仍能放进 8192 B。本证据改用 8154 B 夹具。

## 门禁

- `python3 tools/check_docs.py`：`warns=0 errors=0`
- `python3 tools/gen_syscall_doc.py --check`：`SYSCALL_ABI: PASS registered=112 semantic=73 external=36 enotsup=3`
