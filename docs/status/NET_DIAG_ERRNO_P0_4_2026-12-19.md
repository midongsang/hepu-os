---
title: "P0-4 网络配置/诊断一致性与 socket errno 映射（2026-12-19）"
status: frozen
updated: 2026-12-19
owner: status
---
# P0-4 网络配置/诊断一致性与 socket errno 映射（2026-12-19）

基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-4）
证据目录：`docs/status/evidence-net-diag-2026-12-19/`

## 结论

P0-4 已完成：`ifconfig`/`netstat` 不再按小端内存字节打印主机序 IP（旧输出 `15.2.0.10` 实际应为 `10.0.2.15`）；`ifconfig` 现在显示 flags/MTU、IPv4/掩码/广播/网关、MAC、RX/TX 包数与字节数，并支持 `ifconfig eth0`、`ifconfig -a` 查询；新增 `route` / `route -n` 路由表查询；socket 失败路径统一到 Linux errno（EAFNOSUPPORT/EPROTONOSUPPORT/EFAULT/EOPNOTSUPP/ENOTCONN/EPIPE/ENETUNREACH/ECONNRESET 等）。

真实 QEMU `-nic user,model=e1000` 门禁 `NETDIAG-GATE: PASS`：DHCP 租约与 `ifconfig`/`netstat`/`route` 输出一致（10.0.2.15 / 255.255.255.0 / 10.0.2.2 / 10.0.2.0），35 项 errno 断言 `[ERRNO] RESULT: PASS`。`nbconn_qemu.py`、`tcp_robust_qemu.py`、`bash tools/gate64.sh`（UP/SMP2/desktop SMP2）全部回归 PASS；errno 探针已接入 `gate64.py` 的 shell UP/SMP2 步骤。

## 改动

1. **IP 显示字节序修复 + `ifconfig` 诊断字段**（`kernel/arch/x86_64/shell64.c`、`kernel/arch/x86_64/net64_eth.c`）
   - 根因：`eth64_get_ip()/dhcp64_get_ip()` 返回主机序 `0x0A00020F`（10.0.2.15），旧 `shell_cmd_ifconfig()`/`shell_cmd_netstat()` 把 `&ip` 当小端字节数组逐字节打印，得到 `15.2.0.10`。
   - 新增 `shell_fmt_ipv4()` 按高字节优先格式化；`ifconfig` 与 `netstat` 统一复用。
   - `ifconfig [eth0|-a]` 输出：`flags=4163<UP,BROADCAST,RUNNING,MULTICAST>`/`mtu 1500`、`inet 10.0.2.15 netmask 255.255.255.0 broadcast 10.0.2.255`、`gateway 10.0.2.2`、`ether 52:54:00:12:34:56`、`RX/TX packets + bytes`；未知接口报 `Device not found`。
   - `net64_eth.c` 新增 `eth64_get_packet_stats()`（与既有 `eth64_get_bytes()` 配合输出包数/字节数）；未改发包/收包路径。
   - 注意：串口 shell 下必须走 `vga_puts()`，直接 `vga_putchar()` 只写 VGA 文本缓冲，会在串口日志里表现为字段空白/路由列粘连；本轮 helper 全部改为 `vga_puts()`。
2. **新增 `route` shell 查询命令**（`kernel/arch/x86_64/shell64.c`）
   - `route` / `route -n` 输出 Linux 风格路由表：`destination/gateway/genmask/flags/metric/ref/use/iface`。
   - 由当前 DHCP/eth64 配置生成：存在网关时输出 `0.0.0.0 via 10.0.2.2 UG ... eth0`；本接口子网输出 `(ip & netmask) 0.0.0.0 netmask U ... eth0`。未绑定 IP 时提示 `(no route: DHCP pending)`。
   - 已接入 `shell_commands[]`、help Network 段、Tab 补全与 `which` 列表。
3. **socket 失败错误码映射到 Linux errno**（`kernel/arch/x86_64/socket64.c`）
   - `socket()`：非法 domain → `EAFNOSUPPORT(-97)`；未知 protocol 或 `SOCK_STREAM+UDP` / `SOCK_DGRAM+TCP` 组合 → `EPROTONOSUPPORT(-93)`。
   - `read_addr*()/write_addr*()/getsockname()/getpeername()`：空用户指针 → `EFAULT(-14)`；地址家族不匹配 → `EAFNOSUPPORT(-97)`。
   - `listen()` 非流式 socket（如 UDP）→ `EOPNOTSUPP(-95)`；`shutdown()` 未连接 socket（state != 4）→ `ENOTCONN(-107)`。
   - 未连接 TCP 的本地 loopback `recv()` → `ENOTCONN(-107)`（此前会误返回 0 EOF 或阻塞）；向已 `SHUT_RD` 对端发送 → `EPIPE(-32)`（此前 `EBADF`）。
   - `sock64_tcp_send_buf()/recv_buf()` 仅把协议栈内部 `-1` 映射为 `ECONNRESET(-104)`，其余已有 Linux errno（-111/-104/-110 等）原样透传；`send_kbuf()` 的 UDP/IPv6 发送失败从裸 `-5`/内部码归一到 `ENETUNREACH(-101)`（对端拒绝 -111 保留）。
   - `kernel/arch/x86_64/kunit_net64.c` 中 `socket bad args` 断言同步为 Linux EFAULT 语义（bind NULL / getsockname NULL → -14）。
4. **探针与门禁**
   - `user/apps/errno_test64.c`：35 项断言、原生 syscall 探针；覆盖 EAFNOSUPPORT/EPROTONOSUPPORT/EFAULT/EOPNOTSUPP/ENOTCONN/EDESTADDRREQ/EADDRINUSE/EBADF/EINVAL/EPIPE 以及 loopback 正常 shutdown 路径；成功输出 `[ERRNO] RESULT: PASS`。接入 `user/Makefile`、`tools/make_single_img64.sh`（`/bin/errno_test64.elf`）与 `tools/regress/gate64.py` shell UP/SMP2。
   - `tools/regress/netdiag_qemu.py`：启动宿主临时 HTTP 服务 → QEMU `-nic user,model=e1000` → `https` 触发/验证 DHCP+HTTP → 依次检查启动态/运行态 `ifconfig`、`ifconfig eth0`、`ifconfig -a`、`ifconfig wlan9`、`route`、`route -n`、`netstat` 与 `errno_test64.elf`，禁止旧 `15.2.0.10`，要求 `NETDIAG-GATE: PASS`。

## 验收结果（证据见目录）

- `NETDIAG-GATE: PASS`（`netdiag-run.txt` / `netdiag-serial-full.txt`）：
  - DHCP 租约 `10.0.2.15 / 255.255.255.0 / gateway 10.0.2.2`，HTTP 200；
  - `ifconfig`: `inet 10.0.2.15  netmask 255.255.255.0  broadcast 10.0.2.255`、`gateway 10.0.2.2`、`ether 52:54:00:12:34:56`、`RX packets 8  bytes 1081`、`TX packets 9  bytes 1062`；
  - `route` / `route -n`: `0.0.0.0  10.0.2.2  0.0.0.0  UG  0  0  0 eth0` 与 `10.0.2.0  0.0.0.0  255.255.255.0  U  0  0  0 eth0`；
  - `netstat`: `IP: 10.0.2.15`、`Netmask: 255.255.255.0`、`Gateway: 10.0.2.2`；
  - errno 探针 35 项 `ok`，`[ERRNO] RESULT: PASS`。
- 回归：`nbconn_qemu.py` → `NBCONN-GATE: PASS`；`tcp_robust_qemu.py` → `TCPROBUST-GATE: PASS`（14 个模拟器 token 齐全）；`gate64.sh` → `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`，两段 shell 的 `errno-smp*.txt` 均为 35 ok + RESULT: PASS。

## 边界（未做，不写成完成）

- `route` 只做查询（`route` / `route -n` 及 `show`/`list` 别名），没有 `route add/del`、多网卡、metric/策略路由；路由项由当前单接口 DHCP 配置动态推导，未引入独立 FIB。
- `ifconfig` 只支持 `eth0` / `-a`，无 IPv6 地址、别名/多地址、MTU 修改或 PHY 链路状态（UP/RUNNING 标志按已配置 IP 推导）。
- 与默认 `e1000` QEMU slirp 下内核启动即自动 DHCP 有关，本次门禁验证的是“运行态配置与租约一致”；`-nic none` 下 `ifconfig` 的 pending 输出未纳入自动断言（代码路径保留）。
- errno 只覆盖探针列出的路径；`accept4`/`setsockopt` 其余错误分支、原始 IPv6 连接失败细分、SIGPIPE 信号投递与 `SO_SNDBUF/RCVBUF` 强制生效仍沿用既有边界。
