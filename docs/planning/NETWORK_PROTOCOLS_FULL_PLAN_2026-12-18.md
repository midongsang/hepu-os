---
title: "HepuOS 网络协议补全路线与优先级（2026-12-18）"
status: active
updated: 2026-12-18
owner: planning
---
# HepuOS 网络协议补全路线与优先级（2026-12-18）

> 目标：把 2026-12-18 网络栈收口文档里列为“明确边界”的项目补齐，让 64 位内核网络栈达到“系统自用 + 真实 Linux 程序联网”完整度。
> 基线文档：`docs/status/NET64_STACK_2026-12-18.md`；当前提交 `b5105d7`。
> 规则：先修基础语义与阻塞真实程序的缺陷，再补协议种类；每一项必须有 QEMU 串口/抓包/日志证据，不把“编译通过”当完成。

## 0. 范围界定

**纳入内核网络栈/系统自带客户端**：L2–L4 协议、ICMP/ICMPv6、ARP/NDP、DHCPv4/DHCPv6、DNS、NTP/SNTP、TLS、HTTP/HTTPS、BSD socket 语义。

**不纳入内核重复实现**：SSH、SMTP/IMAP/POP3、FTP、WebSocket、HTTP/2、QUIC/HTTP3 等由用户态程序或移植库提供；前提是 socket API/TCP/TLS 稳定后它们可以直接跑。只有真实程序被阻塞时才升级为插入项。

## 1. 优先级原则

1. **P0 解锁型**：socket/poll/TCP 语义与现有阻塞 bug（Dillo X11 poll、steamcmd/curl 依赖）必须最先做。
2. **P1 协议完整型**：IPv6 补齐、DHCPv4 生命周期、DNS 全记录类型、NTP——直接决定“系统自己能不能长期稳定联网”。
3. **P2 安全/应用型**：TLS 现代化（ECDHE/ECDSA/TLS1.3）、HTTPS 全方法、HTTP/1.1 完善——决定真实 HTTPS 站点和 Steam 登录。
4. **P3 扩展型**：按需补 HTTP/2、QUIC、DNSSEC 等，不阻塞当前主线。

## 2. 路线与优先级

### P0 — 基础语义与阻塞修复（预计 3–4 天）

| ID | 项目 | 内容 | 验收 |
|---|---|---|---|
| P0-1 ✅ | `poll/select/epoll` 可写事件修复 | 定位并修复 Dillo X11 连接 `poll(POLLIN\|POLLOUT)` 永不返回可写；核对 TCP loopback 与真实 e1000 的 `socket64_poll_events()` | Dillo 进入 `Fl::wait()` 并出首帧；独立 socket poll 探针 PASS（2026-12-19 完成：Dillo 渲染 + gate64 三段全 PASS，见 `docs/status/NET_POLL_FIX_2026-12-18.md`） |
| P0-2 ✅ | BSD socket API 补全 | `shutdown`、`setsockopt/getsockopt`（SO_REUSEADDR、SO_ERROR、SO_RCVTIMEO/SNDTIMEO、TCP_NODELAY、SO_KEEPALIVE、SO_LINGER）、非阻塞 `connect` EINPROGRESS、`accept4`、`getsockname/getpeername` | 64 位探针逐项 PASS，errno 与 Linux 一致（2026-12-19 完成：sockopt_test64 UP/SMP2 + nbconn 真实 e1000 PASS，见 `docs/status/SOCKOPT_API_FIX_2026-12-19.md`） |
| P0-3 ✅ | TCP/UDP 健壮性 | 重传 RTO/RTT 估算、快速重传、TIME_WAIT、RST/半关闭、ICMP 错误回传、Nagle/延迟 ACK、校验和与窗口边界；去掉 `g_tcp_lock` 内重入网络发送风险 | 丢包/乱序/对端 RST 注入测试 PASS；连续回归无锁死（2026-12-19 完成：tcp_robust 11 场景连续 3 次 PASS + nbconn 回归 + gate64 全量 PASS，见 `docs/status/TCP_UDP_ROBUSTNESS_P0_3_2026-12-19.md`） |
| P0-4 ✅ | 配置与诊断一致性 | 修 `ifconfig` 显示地址与 DHCP 不一致；补 `route`/`ifconfig` 查询；把 socket 失败错误码映射到 Linux errno | QEMU shell 显示与 DHCP 租约一致；错误码探针 PASS（2026-12-19 完成：netdiag 门禁 `ifconfig`/`route`/`netstat` 与 DHCP 租约一致 + errno 探针 35 项 PASS + nbconn/tcp_robust/gate64 回归 PASS，见 `docs/status/NET_DIAG_ERRNO_P0_4_2026-12-19.md`） |
| P0-5 ✅ | DNS 抗投毒基线 | `dns64_init` 接线修复；CSPRNG 随机事务 ID + 每次查询随机 UDP 源端口；源 IP/端口/ID/QR/opcode/问题区严格校验；answer owner/CNAME 链归属校验与环拒绝；清洗后缓存（TTL=0 不缓存、去 additional）；仅使用 DHCP DNS；DHCP DNS 变化清缓存；`dns` shell 诊断 | QEMU e1000 二层 DHCP/ARP/DNS 注入门禁 `dns_poison_qemu.py` 38 条断言 PASS（投毒/畸形响应全部拒绝，合法响应/CNAME 链/缓存/flush/随机化通过；2026-12-19 完成：netdiag/nbconn/tcp_robust/ipv6_full/gate64 回归 PASS，见 `docs/status/DNS_ANTI_POISON_P0_5_2026-12-19.md`） |

### P1 — 网络层与基础服务补全（预计 5–7 天）

| ID | 项目 | 内容 | 验收 |
|---|---|---|---|
| P1-1 ✅ | IPv6 协议完整性 | DAD（链路本地/全局地址冲突检测，失败标记 tentative/duplicate）、MLDv2 report/query 响应、ICMPv6 Redirect 处理、IPv6 分片重组提升到 64KB、RA 前缀有效期/首选期与 RDNSS | QEMU e1000 二层注入门禁 `ipv6_full_qemu.py` 三模式 PASS（2026-12-19 完成：DAD/MLDv2/Redirect/64KB 重组/RA 寿命+RDNSS 共 58 条断言；同时修复纯 APIC 下业务毫秒时钟冻结；netdiag/nbconn/tcp_robust/gate64 回归 PASS，见 `docs/status/IPV6_FULL_P1_1_2026-12-19.md`） |
| P1-2 | DHCPv6 | 有状态 SARR（Solicit/Advertise/Request/Reply）+ Renew/Rebind/Release + 无状态信息请求（DNS/域）；与 SLAAC 并存策略 | 本地 DHCPv6 测试服务端或双 QEMU 线路拿到地址/DNS，续租成功 |
| P1-3 | DHCPv4 生命周期 | 实测 T1 续租、T2 重绑、NAK 回退、RELEASE 接入关机；租约保存/重启恢复 | QEMU 中完成获取→续租→重绑→释放全流程日志 |
| P1-4 | DNS 客户端补全（抗投毒基线已由 P0-5 完成，其余待做） | A/AAAA/CNAME/PTR/TXT/MX/NS/SRV 全类型验收、CNAME 链追踪、EDNS0、TCP fallback、TTL 正/负缓存、多服务器超时切换、按 `resolv.conf` 搜索域；DNSSEC/DoT/DoH 按 P3-3 分级另行推进 | 本地测试 DNS 服务逐记录类型 PASS；外网 AAAA/CNAME 实测（P0-5 仅验收 A/CNAME 链/抗投毒/清洗缓存） |
| P1-5 | NTP/SNTP 客户端 | SNTP v4 查询、偏移/延迟计算、步进/平滑校时接口、与 RTC 墙钟同步；供 TLS 证书有效期校验和 Steam 登录使用 | 对本地/QEMU 上游 NTP 校时后 `date`/证书校验 PASS |

### P2 — TLS 现代化与 HTTPS 完整化（预计 6–10 天）

| ID | 项目 | 内容 | 验收 |
|---|---|---|---|
| P2-1 | 密码学原语补齐 | X25519、P-256/P-384 ECDHE、ECDSA P-256/P-384、RSA-PSS、SHA-384、ChaCha20-Poly1305、常量时间比较 | 每个原语 RFC 测试向量 + 自签握手探针 PASS |
| P2-2 | TLS 1.2 ECDHE 套件 | ECDHE-RSA/ECDSA + AES-GCM/ChaCha20；SNI；ALPN(http/1.1)；完整证书链验证（SAN/主机名/EKU/有效期/CA）；会话恢复 | 对 OpenSSL s_server 与真实外网 HTTPS 握手 PASS |
| P2-3 | TLS 1.3 | ClientHello/X25519 或 P-256 key_share、HKDF 密钥调度、EncryptedExtensions/Certificate/CertificateVerify/Finished、NewSessionTicket/PSK 恢复 | 对 OpenSSL TLS1.3 服务端握手 + HTTPS GET 200 |
| P2-4 | HTTPS/HTTP 方法完整化 | HTTPS POST/HEAD、chunked 请求体、持久连接/keep-alive、重定向跨 scheme、超时错误语义、gzip/deflate 解压（HTTP 层） | 本地测试服务端逐项 PASS；真实站点 HTTPS 测通 |

### P3 — 扩展协议（按需，不阻塞主线）

| ID | 项目 | 触发条件 |
|---|---|---|
| P3-1 | HTTP/2 客户端（framing/HPACK/流控） | Dillo/真实站点或工具明确需要；否则由用户态 libcurl 承担 |
| P3-2 | QUIC / HTTP/3 | 仅在真实必需服务强制 HTTP/3 时启动 |
| P3-3 | DoT/DoH、DNSSEC 验证 | 系统 DNS 隐私/防篡改需求明确时 |
| P3-4 | mDNS/LLMNR、TFTP、FTP 客户端 | 局域网发现或具体工具依赖出现时 |

## 3. 执行顺序（不可打乱）

1. **P0-1 → P0-2 → P0-3 → P0-4**：先把 socket/TCP 基础打牢，否则补上层协议会在错误地基上返工。
2. **P1-4 DNS 与 P1-3 DHCPv4 可并行**；**P1-1 IPv6 与 P1-2 DHCPv6** 在 DNS 之后做。
3. **P2-1 → P2-2 → P2-3 → P2-4**：原语先行，再 TLS1.2，再 TLS1.3，最后 HTTPS 方法。
4. P3 仅在 P0–P2 完成或真实程序被阻塞时插入。

## 4. 门禁与证据

每项完成必须同时满足：
- `make -C kernel/arch/x86_64 -j$(nproc)` 通过，KUnit 48/48 不回退；
- 新增独立探针或 QEMU 场景脚本，串口日志含明确 PASS 标记；
- 证据归档到 `docs/status/evidence-net-<item>-2026-12-18/`（原始日志 + sha256 + 复跑命令）；
- 更新 `docs/status/NET64_STACK_2026-12-18.md` 边界表：完成项移出“未完成”，未做项保留；
- 提交只含该项源码/测试/文档，不混入 Dillo 调试改动。

## 5. 总预估

- P0：3–4 天
- P1：5–7 天
- P2：6–10 天
- 合计：约 2–3 周（不含 P3 扩展项；每项以 QEMU 验证通过为准，不以写完代码为准）。
