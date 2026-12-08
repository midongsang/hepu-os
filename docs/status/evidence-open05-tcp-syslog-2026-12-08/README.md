# OPEN-05：远程 syslog TCP 传输证据（2026-12-08）

对象：`SYS_SYSLOG_TCP_SEND(241)`、`syslog.conf` 第三段 `tcp/udp`、net_sim TCP 514。
基线：`HEAD=f77b73a`（跨日游标补扫），全部改动在同一工作区未提交。

## 口径

- 线上 RFC 6587 octet-counting：`<十进制字节数> <空格> <RFC5424 报文>`。
- 每条事件一条短 TCP 连接，发一帧后 FIN 并立即回收连接槽，不保留 TIME_WAIT。
- 源端口 `5514..5545` 轮转，避免上一条短连接的迟到 FIN-ACK 命中同四元组的新连接。
- `syslog.conf` 兼容旧格式 `a.b.c.d port`，第三段可选 `tcp`/`udp`，缺省 udp。
- 队列只存 RFC5424 报文，不存协议；重试按当前配置选 240/241。

## 结果

| 场景 | 构建 | 串口 | 采集端 | 盘上 |
|---|---|---|---|---|
| 32 位 TCP 终版 | `LOGD32_PROBE=1 LOGD32_TCP=1` | `remote=1/0 queue=0/0/0/0` | `5514->514 len=131` + FIN | `.cursor=600`，配置 `192.168.1.1 514 tcp` |
| 32 位 UDP 回归 | `LOGD32_PROBE=1`（无 TCP 宏） | `remote=1/0 queue=0/0/0/0` | UDP `5514->514` | 旧两段配置仍工作 |
| 64 位 TCP 终版 | 发布内核 + `logd` | `remote=16/0` + `remote=7/0`，`queue=0/0/0/0` | 23 帧 TCP，源端口 `5514..5536` | `.cursor=23`，配置 `10.0.2.2 514 tcp` |
| 64 位 TCP 首轮 | 固定 5514 旧代码 | `remote=16/0` + `7/0` | 23 帧 TCP，全部 5514 | `.cursor=23`；仅作对照 |

32 位终版串口关键行：

```text
[LOGD32-SYSLOG] config=192.168.1.1:514 tcp newest=0x00000258
[LOGD32] consumed=1 ... failed=0 ... lost=0 remote=1/0 queue=0/0/0/0
[LOGD32-SYSLOG] logd rc=0x00000007
```

32 位采集端关键行：

```text
[net_sim] SYSLOG-TCP SYN from 10.0.2.15:5514 -> SYN-ACK
[net_sim] SYSLOG-TCP 5514->514 len=131 <14>1 2026-12-08T07:23:23+08:00 hepu-os logd32 ... remote syslog probe
[net_sim] SYSLOG-TCP FIN 5514->514
```

64 位终版串口关键行：

```text
[LOGD] consumed=16 ... remote=16/0 queue=0/0/0/0
[LOGD] consumed=7 ... remote=7/0 queue=0/0/0/0
```

64 位终版源端口分布：

```text
[net_sim] SYSLOG-TCP SYN from 10.0.2.15:5514 -> SYN-ACK
[net_sim] SYSLOG-TCP SYN from 10.0.2.15:5536 -> SYN-ACK
```

## 构建与门禁

- 32 位发布 `make -B -j4`：rc=0。
- 32 位带盘冒烟 `bash tools/regress/smoke32.sh`：PASS，`ktest_result=PASS`、`fail_suites=0`、`fail_cases=0`、`skip_cases=0`。
- 64 位内核 `make -C kernel/arch/x86_64 -B -j4`：rc=0；`make -C user -B -j4`：rc=0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- `python3 tools/gen_syscall_doc.py --check`：`PASS registered=113 semantic=74 external=36 enotsup=3`。

## 文件

以下原始文件均在 `raw/`。

- `ser32-tcp3.log`、`net_sim_tcp32c.out`、`payload32.txt`、`readback32.txt`：32 位 TCP 终版。
- `ser32-udp2.log`、`net_sim_udp32d.out`、`udp_payload32.log`：32 位旧两段配置 UDP 回归。
- `ser64-tcp2.log`、`net_sim_tcp64b.out`、`net_sim_syslog_tcp.log`、`payload64-last.txt`、`readback64.txt`：64 位 TCP 终版（轮转源端口）。
- `ser64-tcp.log`、`net_sim_tcp64.out`：64 位首轮（固定 5514）对照。
- `build32-release-tcp.log`、`smoke32-tcp-final.log`、`build64-final.log`、`build64-user-final.log`、`mk64-tcp2.log`：构建与冒烟日志。
- `checkdocs.log`、`syscallabi.log`、`code-diff.patch`、`git-status.txt`：门禁输出、改动差异与工作区状态。

## 边界

- TCP 没有应用层确认/去重键，成功/失败依赖 TCP 语义与本地 `syslog.queue`，语义仍是至少一次。
- 64 位 `ls` 输出中 `inode=0` 的行是已删除目录项残槽；按名查找 `20261208.log` 解析到 inode 108、大小 1995 B。
- TLS 未做，仍按 `P3E_TLS_TCP_TRANSPORT_DECISION.md` 第三节列为 P1 立项；P3c 常驻 logd 仍为 P2。
