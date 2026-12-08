# OPEN-05 P3e：远程 syslog 的 TCP / TLS 传输判定

日期：2026-12-08
状态：TCP 已实现并取证；TLS 客户端已会话化并支持运行期信任锚，但尚未接 `logd`。

## 一、现状

`logd` / `logd32` 的远程 syslog 只走 UDP：

- 64 位 `syslog_send_raw()` 调用 `SYS_SYSLOG_SEND`（240），内核 `wrap_syslog_send()` 再调 `udp64_send()`，固定源端口 5514，单条报文上限 1024 B。
- 32 位同一 syscall 调 `sys_syslog_send()`，内部 `udp_socket(5514)` + `udp_sendto()` + `udp_close()`。
- 发送失败进入 `syslog.queue` 持久队列；重试仍是 UDP，队列重放没有传输层差异。

因此“远程 syslog 支持 TCP/TLS”目前不是配置问题，而是**缺少用户态可调用的 TCP/TLS 发送原语**。

## 二、TCP 可行性

两端都有真实 TCP 栈的基础，但成熟度不同：

- 64 位 `kernel/arch/x86_64/net64_tcp.c` + `net64.c` 已有 `tcp64_connect()` / `tcp64_send()` / `tcp64_close()`，被 `net64_http` 使用；`tcp64_connect()` 等待真实 SYN-ACK，带超时。可直接加一个 `SYS_SYSLOG_TCP_SEND` 包装。
- 32 位 `kernel/net/tcp.c` 已有 `tcp_connect()` / `tcp_send()` / `tcp_close()`，`tcp_connect()` 先发真实 SYN，再等 100 tick 收 SYN-ACK；`tcp_send()` 构造真实 PSH+ACK 并走 `ip_send()`。栈内还保留了 `tcp_simulate_peer()` 兼容路径，但外部对端可正常完成握手。

结论：**TCP 传输在 32/64 都能落地**，工作量中等。需要新增：

1. 统一 syscall 编号（建议 241）`SYS_SYSLOG_TCP_SEND`，参数与 UDP 版一致：buf、len、dest_ip、dest_port。
2. 32 位实现直接 `tcp_connect(dest_ip, dest_port, 5514)` → `tcp_send()` → `tcp_close()`；64 位同理包装 `tcp64_*`。
3. `syslog.conf` 增加可选传输字段，例如 `10.0.2.2 514 tcp`；缺省仍为 `udp`，不破坏现有配置。
4. TCP 必须使用 RFC 6587 octet-counting（`<len> <SP> <msg>`）还是单连接裸报文，需要先定；建议 octet-counting，避免多报文粘包。
5. `tools/net_sim.py` 目前只监听 TCP 80，需要增加 TCP 514 的 accept/read/记录，测试才可复现。

风险：32 位 `tcp_connect()` 仍以 PIT tick 计 100 tick 超时；启动早期 PIT 未起跳时会退化为忙等（`net_poll()` 循环仍会执行）。这一点与本次 ARP 修复不同，需要单独验证，不能假设已经修好。

## 三、TLS 可行性

TLS 比 TCP 代价高一个层级：

- 64 位有 `kernel/net/tls12_client.c` 的真实 TLS 1.2 状态机，但它只被 `net64_http` 和 shell `tls12` 调用，**没有暴露成用户态 syscall**；`logd` 无法直接使用。
- 32 位只有 `kernel/net/tls.c`，文件头注释明确说明该路径不能作为加密通道使用；32 位没有编入 `tls12_client.c`。
- 要把 TLS 交给 `logd`，需要新增“打开 TLS 会话 / 写 / 读 / 关闭”的 syscall 或内核侧 syslog TLS 服务，涉及证书校验、会话状态、超时和内存所有权；这不是给 `SYS_SYSLOG_SEND` 加一个 flag 能完成的。

结论：**TLS 暂不直接接 `logd`**。如果威胁模型要求加密，优先让远程 syslog 落在受信网络内，或在宿主机侧做 TLS 终结；系统内实现应单独立项。2026-12-08 已先把 64 位 TLS 客户端改成可复用会话 API，并支持从 `/cfg/tls-ca.der` 装载运行期信任锚（见第八节），为后续 syslog TLS 或 syscall 化留出接口，但还没有用户态入口。

## 四、优先级

1. **P0：TCP 传输（32/64）**。先定 framing，再实现 241 syscall、配置字段、net_sim TCP 514，最后做“失败入队 → TCP 重放成功”的端到端取证。它直接补上“TLS/TCP 未做”的一半。
2. **P1：TLS 立项**。只在明确需要加密链路时启动；先评估 64 位 syscall 化，32 位跟随 OPEN-06 的网络能力，不单独造第二套 TLS。
3. **P2：P3c 常驻 logd**。仍按 `P3C_RESIDENT_LOGD_DECISION.md` 的两条路线，不因 TCP 工作插队。

## 五、不做

- 不把 TCP 做成常驻连接池；当前 `logd` 是短命 worker，每次启动一条连接，先保证正确性和可重试。
- 不在 32 位重复实现 TLS 1.2；32 位 TLS 依赖现有 `tls.c` 的替代方案，不把半成品接进 syslog。
- 不改 UDP 队列语义；TCP 成功/失败仍复用 `syslog.queue`，保持至少一次。

## 六、TCP 落地结果（2026-12-08）

P0 的 TCP 传输已按本文第二节的推荐口径实现，TLS 未动。

- **协议**：RFC 6587 octet-counting，线上为 `<十进制字节数> <空格> <RFC5424 报文>`；长度只计报文本身，不含长度头和空格。
- **连接形态**：每条事件一条短 TCP 连接，发一帧后发 FIN 并立即回收连接槽，不做连接复用、不保留 TIME_WAIT。
- **源端口**：为避免短连接立即释放后，上一条连接的迟到 FIN-ACK 命中同四元组的新连接，源端口在 `5514..5545` 轮转；首条仍是 5514。
- **syscall**：新增 `SYS_SYSLOG_TCP_SEND(241)`，参数与 240 完全一致（buf、len、dest_ip、dest_port）；`SYS_MAX=242`。32 位 `sys_syslog_tcp_send()` 走 `tcp_connect/tcp_send/tcp_release`，64 位 `wrap_syslog_tcp_send()` 直接走 `tcp64_connect/tcp64_send/tcp64_release`。
- **配置**：`syslog.conf` 兼容旧格式 `a.b.c.d port`，第三段可选 `tcp`/`udp`，缺省 udp；非法第三段整体判配置无效。
- **队列**：队列记录仍只存 RFC5424 报文，不存协议；重试时按当前配置选 240/241，语义仍是至少一次。
- **测试端**：`tools/net_sim.py` 在 514 端口增加 TCP SYN/SYN-ACK/ACK、octet-count 分帧、数据 ACK、FIN/FIN-ACK，载荷写 `/tmp/net_sim_syslog_tcp.log`。

同时修复了 32 位 `tcp_send()` 的两个既有缺陷：窗口判断改用 `send_buffer_len`（原 `seq_num - ack_num` 在握手后跨序号空间，首包必被误判超窗）；`tcp_send_packet()` 失败时回滚 `send_buffer_len` 并返回 -1，不再把本地入缓冲当成远端已收。

验证结果：

- 32 位终版（`5514`）：`remote=1/0 queue=0/0/0/0`，采集端收到 `5514->514 len=131` 与 FIN；盘上 `.cursor=600`，配置为 `192.168.1.1 514 tcp`。
- 32 位旧两段配置回归：不带 TCP 宏构建，`remote=1/0`，采集端收到 UDP `5514->514`，说明缺省 udp 未回归。
- 64 位终版（轮转源端口）：23 条事件全部 TCP 到达，首条 `5514`、末条 `5536`；串口 `remote=16/0` + `remote=7/0`、`queue=0/0/0/0`，盘上 `.cursor=23`。
- 32 位发布构建 rc=0、`smoke32.sh` PASS（`ktest_result=PASS`、`fail_suites=0`、`fail_cases=0`、`skip_cases=0`）；`check_docs.py` 0/0、`gen_syscall_doc.py --check` PASS。

仍未关闭：TCP 没有应用层确认/去重键，依赖 TCP 与本地队列；TLS 仍按第三节保持 P1 立项；P3c 常驻 logd 仍按 P2 延后。

## 七、64 位 `lib64.c` TCP 兼容层（2026-12-08）

原先 `kernel/arch/x86_64/lib64.c` 里的 `tcp_connect/tcp_send/tcp_receive/tcp_close/tcp_get_state` 是“未集成”假桩，同时 `net_poll()` 为空。它们只用于让旧 TLS 客户端等共享源码保留链接符号，任何运行时调用都会直接失败。

本次把这组接口接到真实 64 位栈：

- `net_poll()` → `net64_poll()`。
- `tcp_get_state(fd, &state)` → `tcp64_get_state(fd)`，把状态写回 32 位兼容的 `int`。
- `tcp_send()` → `tcp64_send()`；64 位栈返回线上发送字节数，兼容层统一回填请求长度，和 32 位语义一致。
- `tcp_receive()` → `tcp64_recv()`，返回实际收到的字节数。
- `tcp_close()` → `tcp64_close()`，保持 FIN 状态机语义。
- `tcp_connect()` → `tcp64_connect()`，同步分配连接槽并发 SYN，建立状态由调用方轮询。

验证用临时探针把 `net64_postup_probe()` 的五处调用切到兼容层，连宿主 `10.0.2.2:18091` 的受控 Python 服务：

```text
[NET64] Probe: TCP connect sock=0x0
[NET64] Probe: TCP state=0x4
[NET64] Probe: TCP send rc=0x4
[NET64] Probe: TCP recv=0x4
```

宿主服务侧对应 `ACCEPT -> RECV b'PING' -> SENT PONG`。探针改动已还原，最终树只保留 `lib64.c` 兼容层；还原后 64 位内核重建 rc=0，`gate64.sh` 完整复跑 PASS（serial shell UP/SMP2 + desktop SMP2）。证据 `docs/status/evidence-tls64-lib64-tcp-2026-12-08/`。

边界：这只修好“旧 32 位风格 TCP API 在 64 位内核里是假桩”的问题，不等于 TLS 已对用户态开放。`tls_client.c` 仍没有用户 syscall；`logd` 的 TLS 仍需单独立项，真实现代 TLS 路径 `tls12_client.c` 本来就直接调用 `tcp64_*`，不受本兼容层影响。

## 八、TLS 客户端会话化与运行期信任锚（2026-12-08）

`tls12_client.c` 原来只有 `tls12_client_run()`：握手、加密 GET、读响应、关闭绑在一个函数里，静态单会话，生产编译期信任锚为空。这个形态不能给 `logd` 或未来的 syscall 复用。本次做两步前置改造，不改变“TLS 尚未接 logd”的结论。

### 8.1 可复用会话 API

新增于 `kernel/include/tls12_client.h`：

- `tls12_client_open(hostname, port, result)`：TCP + TLS1.2 握手，返回不透明 `tls12_conn_t *`；失败时内部关闭 TCP，返回 `NULL`。
- `tls12_client_write(conn, data, len)`：写一条应用数据记录，`len <= 1500`（记录缓冲 1600），成功返回 `len`。
- `tls12_client_read(conn, buf, max, out_len, timeout_s)`：读一条应用数据记录并解密；`>0` 为字节数，`0` 为对端 close_notify，`-1` 为错误。握手内层记录自动跳过。
- `tls12_client_close(conn)`：尽力发送 close_notify，再关闭 TCP，释放单槽。

当前只保留一个静态会话槽，同一时间只允许一个 TLS 连接；并发 `open` 返回 `Session` 失败。对 `logd` 的串行短连接足够；未来要并发再扩槽或改成动态分配。

`tls12_client_run()` 改成这组 API 的兼容包装：`open` → 可选加密 HTTP GET → `read` → `close`。HTTP/TLS 现有调用方和 shell `https` 不变。

### 8.2 运行期信任锚

新增 `x509_clear_trusted_cas()`，每次装载前清空信任表，避免像旧实现那样每握手追加同一张 CA、16 次后耗尽槽位。

`tls12_prepare_trust_anchors()` 的顺序：

1. 编译期 `tls12_trusted_ca_der_len > 0`：解析并装载，测试构建仍走这条；
2. 否则从 `/cfg/tls-ca.der` 读一张 DER CA（上限 4095 字节），解析后装载；
3. 两者都没有：返回失败，握手失败关闭，不跳过验签、不信任自签证书。

只支持单张 DER CA，不支持 PEM 包或多级中间 CA 捆绑；公共站点若链到该根即可通过，否则仍需补证书包。

### 8.3 验证

- TLS 会话 API / HTTP 包装：`bash tools/tls12_e2e.sh` 连续 PASS，握手 `cipher=0x9c`、证书链 1 张、解密正文 1686 字节，随后 `[HTTP-E2E] status=200`。
- 运行期 CA：用 `TLS_E2E_SELFTEST=1` 但临时头里 `tls12_trusted_ca_der_len=0` 构建，镜像 ext2 的 `/cfg/tls-ca.der` 放 793 字节测试 CA。串口出现 `[TLS12] 已从 /cfg/tls-ca.der 装载信任锚 (793 字节)`，随后握手完成、解密正文 1694 字节、`[TLS-E2E] TLS1.2 端到端通过`。
- 默认 64 位内核重建 rc=0，`tools/gate64.sh` PASS（shell UP/SMP2 + desktop SMP2）。
- 顺带修复 `tools/tls12_e2e.sh` 清理遗漏：测试构建会在 `kernel_main_64.o` 里留下 `HEPU_TLS_E2E_SELFTEST` 引用，只删 `tls12_e2e_selftest.o` 会让下一次默认 `gate64` 链接失败；现在两个对象一起删。

### 8.4 边界

- 仍没有 `SYS_TLS_*` 或 `SYS_SYSLOG_TLS_SEND`，`logd` 不能直接调用。
- 32 位没有 TLS1.2 客户端，不承诺 TLS syslog。
- 单会话、无并发、无会话恢复、无 ALPN、仅 `TLS_RSA_WITH_AES_128_GCM_SHA256`。
- `/cfg/tls-ca.der` 的更新/轮换策略未定；当前是启动后首次握手时懒加载。
