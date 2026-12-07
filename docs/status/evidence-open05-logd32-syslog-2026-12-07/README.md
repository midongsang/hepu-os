# OPEN-05：32 位远程 syslog（2026-12-07）

## 结论

`logd32` 现在可以从 `/var/log/hepu/syslog.conf` 读取一个可选远程端点，把每条事件发成一条 UDP syslog 报文。没有配置文件时不发，行为与之前一致；首条发送失败就关闭本轮剩余发送，本地日志和游标不受影响。

实测在 QEMU socket 网卡 + `tools/net_sim.py` 接收端下：

```text
[LOGD32-SYSLOG] config=192.168.1.1:514 newest=0x00000258
[LOGD32] consumed=1 batches=1 path=/var/log/hepu/2026-12-07.log bytes=78 from=599 after=600 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=1/0
[LOGD32-SYSLOG] logd rc=0x00000007
```

接收端收到：

```text
[net_sim] UDP dport=514 dip=0xC0A80101 len=124
[net_sim] SYSLOG 5514->514 <14>00000600 00000003806bb320 INFO  syslog       pid=0 code=1 remote syslog probe
```

盘上读回：`.cursor=600`，`syslog.conf=192.168.1.1 514`，日志 259 行 19,014 字节，`remote syslog probe` 只出现 1 次。

## 机制

- 配置文件：`/var/log/hepu/syslog.conf`，内容格式 `a.b.c.d port`，例如 `192.168.1.1 514`；不存在或格式不合法时远端关闭。
- 用户态：`user/apps/logd/logd32.c` 的 `load_syslog_conf()` 解析端点；`syslog_send_event()` 按日志级别生成 `<PRI>`（user facility，INFO=14、WARN=12、ERROR=11、FATAL=10、DEBUG=15），后接原始日志行；每条事件发一条 UDP。
- 内核态：新增 `SYS_SYSLOG_SEND(240)`（Hepu 自定义号，不是 Linux 兼容号），参数 `buf, len, dest_ip, dest_port`。`kernel/arch/x86/sys_net.c` 校验用户指针后创建短命 `udp_socket(5514)`（冲突时退回端口 0），调用 `udp_sendto()` 经 `ip_send()`/e1000 发出，再 `udp_close()`。
- 失败策略：`logd32` 首条发送失败就将本轮 `remote_enabled` 置 0，后续事件不再尝试；不会因为网络 ARP 超时逐条卡住。

## 验收

构建：`make -B -j4 LOGD32_PROBE=1`，rc=0；测试盘 `bash tools/regress/make_smoke32_disk.sh`。

QEMU 侧（完整命令见 `raw/qemu-syslog.txt`）：

```text
qemu-system-i386 ... -nic none \
  -netdev socket,id=n1,connect=127.0.0.1:4000 \
  -device e1000,netdev=n1 \
  -drive file=/tmp/hepu-smoke32-test.img,format=raw,if=ide \
  -serial file:/tmp/ser32-syslog.log
```

接收端 `python3 tools/net_sim.py 4000` 同时充当 ARP 应答方和 UDP 514 接收端；`tools/net_sim.py` 对 514 只记录、不回包，并写入 `/tmp/net_sim_syslog.log`。

启动 50s 后的串口关键行：

```text
[LOGD32-SYSLOG] config=192.168.1.1:514 newest=0x00000258
[LOGD32] consumed=1 batches=1 path=/var/log/hepu/2026-12-07.log bytes=78 from=599 after=600 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=1/0
[LOGD32-SYSLOG] logd rc=0x00000007
```

发送端源端口是 5514，目的 192.168.1.1:514；`net_sim` 的 `SYSLOG 5514->514` 行和 `syslog-payload.txt` 证明载荷完整到达采集端。

## 发布回归

远程配置默认不存在，发布构建不会发 UDP：

- 发布构建 `make -B -j4`，rc=0。
- 无盘 60s：rc=0、`ext2_mounted=1`、`ktest_result=PASS`。
- 带盘 60s：rc=0、`ext2_mounted=1`、`ktest_result=PASS`；`[LOGD32]` 行 `remote=0/0`。
- 带盘 180s：rc=0、`ext2_mounted=1`、`ktest_result=PASS`；`.cursor=298`、日志 257 行 19,095 字节、1 个 `# boot`、`syslog.conf` 不存在。

## 边界

- 这是“简化 syslog”：只有 `<PRI>` + 本地日志行，没有 RFC5424 的版本/时间戳/host/app/procid/msgid 头。
- 每条事件一个 UDP 报文；没有重试、落盘队列、ack、TLS/TCP、限速；网络失败会丢弃远端副本，本地日志仍完整。
- 端点只从固定路径 `/var/log/hepu/syslog.conf` 读取；未做 `/cfg` 挂载、动态重载、DNS、IPv6。
- 64 位 `user/apps/logd/logd.c` 仍未接远程发送；32 位 socket 的 `send()` 仍是 loopback 桩，本次没有改通用 socket API，而是走了独立的内核发送 syscall。
- `SYS_SYSLOG_SEND=240` 是 Hepu 自定义号（最初以 209 落地，后因 64 位 `SYSCALL_UMASK` 已占用 209，统一改为 240）；Linux 兼容进程调用 240 不映射到此入口。`raw/code-diff.txt` 保留 209 时快照；240 的 32 位复测见 `docs/status/evidence-open05-syslog64-2026-12-07/`。
- QEMU 验收用 socket 后端 + `net_sim`，不是 host TAP/真实网卡；`net_sim` 只证明以太帧/UDP 载荷可达，不证明真实网络路由。
- 32 位 `ip.c` 默认源地址仍是 `192.168.1.100/24`，所以测试端点选同网段 `192.168.1.1`；若真实环境使用 QEMU 用户网 10.0.2.0/24，需要先把 32 位 IP/DHCP 口径统一。

## 原始文件

- `raw/build32-probe.txt`：探针构建。
- `raw/build32-release.txt`：发布构建。
- `raw/serial-syslog-probe.txt`：socket 网络 + syslog 探针串口全文。
- `raw/net-sim-syslog.txt`：net_sim 完整输出（DHCP/ARP/UDP 514）。
- `raw/syslog-payload.txt`：接收端拿到的 UDP 载荷。
- `raw/cursor-syslog.txt`：探针盘 debugfs 摘要（`.cursor=600`、配置、日志统计）。
- `raw/log-syslog.txt`：探针盘当日日志全文。
- `raw/qemu-syslog.txt`：QEMU/net_sim 启动命令。
- `raw/smoke32-release-60.txt`、`raw/serial-release-60.txt`：发布 60s 带盘。
- `raw/smoke32-release-180.txt`、`raw/serial-release-180.txt`：发布 180s 带盘。
- `raw/smoke32-nodisk-60.txt`：发布无盘 60s。
- `raw/cursor-release.txt`：发布盘读回。
- `raw/code-diff.txt`：本次相对 `59444e9` 的源码差异。
- `raw/gate64.txt`：本轮改动后的 64 位完整门禁（`GATE64-SHELL smp=1/smp=2`、`GATE64-DESKTOP smp=2` 均 PASS，最终 `GATE64: PASS`）。
- `raw/checkdocs.txt`：`python3 tools/check_docs.py`，warns=0 errors=0。
- `raw/artifacts.txt`：产物尺寸。
