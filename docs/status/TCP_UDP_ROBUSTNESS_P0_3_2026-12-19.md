---
title: "P0-3 TCP/UDP 健壮性状态（2026-12-19）"
status: frozen
updated: 2026-12-19
owner: status
---
# P0-3 TCP/UDP 健壮性状态（2026-12-19）

基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-3）
证据目录：`docs/status/evidence-tcp-robust-2026-12-19/`

## 结论

P0-3 已完成并通过真实 QEMU/e1000 可注入网络门禁：RTO/RTT 估算与退避、NewReno 快速重传、接收乱序/坏校验和重组、RFC5961 RST、半关闭、ICMP 错误回传（TCP/UDP）、Nagle/延迟 ACK、`TCP_NODELAY`、窗口更新保护均有探针与对端时间线证据；`g_tcp_lock` 内网络发送重入风险通过出站 TXQ + 进程上下文排空消除。连续 3 次 TCP 健壮性门禁 PASS，`nbconn_qemu.py` 回归 PASS，`gate64.sh` 全量 PASS。

## 改动

1. **出站 TXQ 解耦锁内发送重入**（`kernel/arch/x86_64/net64_tcp.c`）：
   - 新增 32 槽 `g_tcp_txq`（独立 `g_tcp_txq_lock`），`tcp_xmit()`/`tcp_send_seg_conn()` 只构包、算校验和并入队；所有 `g_tcp_lock` 临界区解锁后调用 `tcp64_tx_drain()` 真正走 `ip64_send()/ipv6_send_ex()`。
   - `tcp64_tx_drain()` 用 `g_tcp_txq_draining` 原子标志防嵌套重入（例如 `ip64_send` 的 ARP 等待里嵌套 `net64_poll`），外层循环继续排空新入队段。
   - 去掉 SYN 发送路径中在锁内循环 `net64_poll()` 的重入。
2. **RFC 6298 RTT/RTO + Karn + 指数退避**：
   - `tcp_connection_t` 新增 `rttvar_ms/rtt_active/rtt_seq/rtt_start_ms/in_fast_recovery/recover_seq/cwnd_acc/snd_wl1/snd_wl2/ack_pending/ack_deadline_ms/syn_retransmitted/nodelay` 等字段。
   - `tcp_rtt_update()`：首采样 `SRTT=sample, RTTVAR=sample/2`，后续 `SRTT=7/8*SRTT+1/8*sample`、`RTTVAR=3/4*RTTVAR+1/4*|SRTT-sample|`，`RTO=SRTT+4*RTTVAR` clamp 到 `[200ms, 30000ms]`。
   - 超时重传清除 `rtt_active`（Karn）、`dup_acks/in_fast_recovery`、`cwnd=1`、`rto_ms*=2`（cap 30s）；ACK 新数据不再把 RTO 重置成 1s。
3. **NewReno 快速重传/快速恢复**：
   - 3 个重复 ACK 且未在恢复中：立即重发队首 `min(tx_sent, MSS)`（不等 RTO），记录 `recover_seq=snd_una+tx_len`，`ssthresh=max(cwnd/2,2)`、`cwnd=ssthresh+3`、`in_fast_recovery=1`。
   - 恢复期间后续 dup ACK 线性增 `cwnd`；新 ACK 覆盖 `recover_seq` 退出恢复并回落 `cwnd=ssthresh`，部分 ACK 则立刻重传新队首；拥塞避免用 `cwnd_acc` 按 ACK 字节增长。
4. **窗口更新防护**：`tcp_process_ack()` 用 `snd_wl1/snd_wl2` 只接受不旧于上次段（或 ACK 更新）的窗口，避免乱序旧 ACK 误缩发送窗口。
5. **RFC 5961 RST 校验**：
   - 默认分支只有 `seq == rcv_nxt` 的 RST 才置 `ECONNRESET` 并释放连接；`0 < seq-rcv_nxt < TCP_RX_BUF_SIZE` 的错序 RST 只回 challenge ACK 并忽略；SYN_SENT 的 RST|ACK → `ECONNREFUSED` 保留。
6. **延迟 ACK + Nagle + TCP_NODELAY**：
   - 数据到达推迟 ACK 40ms；完全重复/乱序补洞/每两段立即 ACK；发送数据或 FIN 时清除 pending 做捎带确认；定时器到期发 ACK。
   - `tcp_flush()` 在未设 `nodelay` 且已有在途数据时暂缓小于 MSS 的尾段；新增 `tcp64_set_nodelay()`，`socket64.c` 的 IPv4/IPv6 TCP 建连和 `setsockopt(TCP_NODELAY)` 立即接线。
7. **UDP/TCP ICMP 错误回传验证**：ICMP type3 code3 经 `icmp64_handle_error()` 分发到 `udp64_icmp_error()`（UDP socket 错误队列 → `recvfrom` 返回 `ECONNREFUSED`）与 `tcp64_icmp_error()`（SYN 失败 → `connect` 返回 `ECONNREFUSED`）。本轮新增 UDP 探针覆盖，未改 UDP 重传语义（UDP 本身无重传）。
8. **修复满 MSS 以太网帧被网卡驱动静默丢弃**（`e1000_64.c` / `rtl8139_64.c`）：
   - `e1000_send()`/`rtl8139_send()` 的长度上限原为 1500，但传入的是含 14 字节以太网头的整帧（1460B TCP 负载 + 40B TCP/IP + 14B = 1514B），导致满 MSS 段被直接拒绝返回 -1（快速重传 1460B 探针复现；普通大流量上传也会卡死/吞吐异常）。上限改为 1514（发送缓冲 2048B/1600B 足够）。
9. **TCP 定时器进程上下文兜底**（`net64.c`）：
   - `net64_poll()` 开头主动调用 `net64_tcp_timer()` 再 `tcp64_tx_drain()`；`net64_tcp_timer()` 改用 `spinlock_lock_irqsave/unlock_irqrestore`，可在进程上下文安全调用。原因：QEMU TCG 下 PIT IRQ0 会丢/延迟，只靠中断推进 RTO 会出现阻塞 `read` 期间不重传；现在由 socket 等待循环的 `net64_poll` 每轮兜底。
10. **探针与门禁**：
    - `user/apps/tcp_robust_test64.c`：11 个场景（7001–7011），原生 syscall 实现，接入 `user/Makefile` 与 `tools/make_single_img64.sh` 的 `/bin/tcp_robust_test64.elf`。
    - `tools/regress/tcp_robust_sim.py`：宿主机可注入以太网模拟器（DHCP/ARP + 7001–7011 TCP/UDP 对端），通过 QEMU `-netdev socket` 注入丢包、乱序、坏校验和、错序 RST、ICMP port unreachable，并记录时间线 token。
    - `tools/regress/tcp_robust_qemu.py`：启动 e1000 + `-netdev socket`，等待 DHCP，运行探针并要求串口 `[TCPROBUST] RESULT: PASS` + 14 个模拟器 token 全部命中。

## 验收结果

- `python3 tools/regress/tcp_robust_qemu.py /tmp/hepu64_gate.img /tmp/p03_robust`：连续 3 次 `TCPROBUST-GATE: PASS`，探针 `fails = 0` / `RESULT: PASS`。
  - 7001 重传间隔约 100.2ms → 199.8ms（`RTO_BACKOFF_OK`）；
  - 7002 `FAST_RETX_DT_MS=41.3 FAST_RETX_OK`、`7002 PAYLOAD_OK`；
  - 7011 `UDP_ICMP_SENT`，探针 `recv -> -111`。
- `python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/p03_nb3`：`NBCONN-GATE: PASS`。
- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`，无锁死/超时。
- 详细日志与校验和见 `docs/status/evidence-tcp-robust-2026-12-19/`。

## 仍未做 / 边界

- TIME_WAIT 沿用既有 2MSL 槽回收逻辑，本轮只由 7006 半关闭路径间接覆盖，未加独立计时断言。
- 未实现 TCP 窗口缩放探测、PMTU 发现、SACK；快速重传仅 NewReno（无 SACK 选择性重传），重传段按当前 MSS（1460）而非原分段边界发送，接收端需支持重叠段（本机重组已支持，7002 探针已覆盖 1200/1460 重叠）。
- UDP 侧验证的是 ICMP 错误回传；UDP 本无重传/排序，拥塞控制与丢包策略不在协议栈范围。
- `SO_SNDBUF/SO_RCVBUF/SO_KEEPALIVE/SO_LINGER` 仍仅保存，未改变内核行为（沿用 P0-2 边界）。
- `net64_tcp_timer()` 从 `net64_poll()` 每轮调用会遍历 64 个槽位；当前开销可接受，后续若连接数增大可加最小调用间隔节流。
