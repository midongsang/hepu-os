---
title: "P0-5 DNS 抗投毒基线（2026-12-19）"
status: frozen
updated: 2026-12-19
owner: status
---
# P0-5 DNS 抗投毒基线（2026-12-19）

基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-5）
证据目录：`docs/status/evidence-dns-anti-poison-2026-12-19/`

## 结论

P0 DNS 抗投毒基线已完成并落地到 64 位内核：DNS 查询改为 **CSPRNG 随机事务 ID + 每次查询随机 UDP 源端口**，响应必须通过 **源 IP/源端口/ID/QR/opcode/问题区回显（QNAME/QTYPE/QCLASS）** 校验，并通过 **answer owner / CNAME 链归属校验** 后才接受；只缓存清洗后的无压缩响应（TTL=0 不缓存、authority/additional 丢弃），解析器只使用 DHCP 下发的 DNS 服务器（无写死公共后备），DHCP DNS 变化时自动清缓存。

本轮同时发现并修复了一个真实基线问题：`dns64_init()` 原本在仓库中**没有任何调用点**，`dns_initialized` 恒为 0，DNS 解析路径实际失效；已在 `net64_init()` 中调用（位于 `tcp64_init()` 之后）。

新增真实 QEMU e1000 二层注入门禁 `tools/regress/dns_poison_qemu.py`：自建 DHCP/ARP/DNS 二层响应器，38 条断言全部 PASS，末行 `DNS-POISON-GATE: PASS`。既有网络门禁 `netdiag_qemu.py`、`nbconn_qemu.py`、`tcp_robust_qemu.py`、`ipv6_full_qemu.py`（三模式）与全量 `bash tools/gate64.sh`（shell UP / shell SMP2 / desktop SMP2，含 KUnit 48/48）全部回归 PASS。

## 改动

1. **初始化与随机源**（`kernel/arch/x86_64/net64.c` / `net64_dns.c`）
   - `net64_init()` 在 `tcp64_init()` 后调用 `dns64_init()`，修复 DNS 路径未初始化的问题。
   - 新增 DNS 侧 CSPRNG：混合 TSC、`pit64_get_ms()`、网卡 MAC 与 CPU `RDRAND`（检查 `x86_64_cpu_features()` 的 RDRAND 位后再执行）播种 splitmix64；生成非零 16 位事务 ID 和 `49152..65535` 临时源端口。
   - 删除写死的公共 DNS 后备（10.0.2.3/8.8.8.8/1.1.1.1/9.9.9.9），`dns_collect_servers()` 只返回 `dhcp64_get_dns()`；发送前检测 DHCP DNS 变化并清空缓存。
2. **响应与问题区严格校验**（`net64_dns.c`）
   - 先校验响应源 IP/源端口必须匹配当前查询服务器；再比较事务 ID、QR=1、opcode=QUERY、qdcount=1、QNAME 逐字符回显、QTYPE/QCLASS=IN。
   - `dns_parse_name()` 加固：offset 必须 ≥12 且在报文内；压缩指针必须指向当前偏移之前（`ptr >= 12 && ptr < pos`）且跳转次数 ≤32；拒绝保留标签类型/超长标签/无终止 0/总长溢出（>253）。
   - 不匹配/畸形报文计入 `dns_stat_rejected` 并继续等待同一次查询的合法响应；NXDOMAIN 立即失败，其余非零 rcode 尝试下一服务器；TC=1 走 TCP 53 fallback 后仍执行同一套严格校验。
3. **答案 owner / CNAME 链归属校验与清洗**（`net64_dns.c`）
   - 新增 `dns_sanitize_response()`：以 QNAME 为根不动点展开 CNAME 链（允许记录乱序，限制最大链深 `DNS_MAX_CHAIN=8`，拒绝自环/重复 CNAME/回到已可达节点的环）；answer owner 不在允许链中时**整包拒绝**。
   - 只保留 class IN 的 CNAME 与最终 qtype 记录；owner 以及 CNAME/NS/PTR/MX/SRV 中的域名**解压后重新无压缩编码**；A 必须 4 字节、AAAA 必须 16 字节、TXT 逐段长度校验；清空 authority/additional，按 `qdcount=1 / ancount=kept / nscount=arcount=0` 重写头部。
   - 新增 `kept` 输出参数，`dns_exchange()` 要求清洗后至少保留 1 条答案才接受。
4. **清洗后缓存与统计**（`net64_dns.c`）
   - 缓存条目长度上限提升到 1024 字节（`DNS_CACHE_PKT`），只保存清洗后的响应；TTL=0 不缓存，TTL 上限 7 天（`DNS_MAX_TTL=604800`）。
   - 缓存命中直接返回清洗包且不发送上游查询；新增 `dns64_flush_cache()`、`dns64_get_stats()`（queries/answers/rejected/cache_hits/cache_entries）。
   - TCP fallback 本地端口同样改为随机端口重试（最多 8 次）。
5. **shell 诊断命令**（`kernel/arch/x86_64/shell64.c`）
   - 新增 `dns <host>`（等待 DHCP 后解析 A 记录并输出 `dns: A <host> -> <ip>`）、`dns stats`（包含 `strict=1`）、`dns flush`；加入 `shell_commands[]` 与 `help` 网络段。
6. **门禁中发现并修正的问题**
   - **清洗后响应头部偏移写错**：初版把 `clean[6..7]` 写成 qdcount=1、`clean[8..9]` 写成 ancount=kept，实际头部布局是 qdcount=4-5、ancount=6-7、nscount=8-9、arcount=10-11；结果多答案 CNAME 响应的 ancount 恒为 1、nscount=kept，`dns_walk_answers()` 只看到第一条记录。已按 RFC 1035 头部布局修正为 qdcount=4-5、ancount=6-7、nscount=8-9、arcount=10-11。
   - **CNAME 不动点展开误报环**：初版重扫已展开的 CNAME 时把“目标已在允许链中”误判为环；加入 `expanded` 位图记录已展开的 answer 下标后，真实域外 owner 与真实 CNAME 环仍被拒绝，合法压缩 CNAME 链正常解析。
7. **新门禁**（`tools/regress/dns_poison_qemu.py`）
   - 宿主 UDP socket + QEMU `-netdev socket,udp=...` 自建二层网络：响应 guest 的 DHCP Discover/Request（分配 `10.0.2.15/24`，网关 `10.0.2.2`，DNS `10.0.2.3`）、答复 ARP（DNS/网关 MAC），解析 guest 发出的 DNS 查询并注入原始 DNS 响应。
   - 覆盖：随机 ID/源端口与分布、仅 DHCP DNS/服务器 MAC、14 类投毒/畸形响应拒绝并继续接受合法响应、缓存命中不重发、`dns flush` 后重查且 ID/端口变化、压缩 CNAME 链、CNAME 域外 owner 整包拒绝、CNAME 环拒绝、TTL=0 不缓存、`additional` 投毒不污染缓存、连续 6 个新域名随机化样本、最终统计断言。

## 验收结果（证据见目录）

- `python3 tools/regress/dns_poison_qemu.py /tmp/hepu64_dns.img /tmp/dns_gate`（另用全量门禁新镜像 `/tmp/hepu64_gate.img` 复跑一次）→ 38 条 `PASS`，`DNS-POISON-GATE: PASS`。
  - 综合用例最终 stats：`queries=14 answers=14 rejected=16 hits=1 entries=11 strict=1`（16 次拒绝 = 14 个综合投毒/畸形 + 1 个 CNAME 域外 owner + 1 个 CNAME 环）。
  - 断言记录：`10.9.9.9`（投毒中合法）、`10.9.9.10`（flush 后新查询）、`10.9.9.11`（压缩 CNAME）、`10.9.9.12`（域外 owner 拒绝后合法）、`10.9.9.13`（CNAME 环拒绝后合法）、`10.9.9.20/21`（TTL=0 两次均重查）、`10.9.9.30`（additional 投毒不污染）、`rand0..rand5.test -> 10.9.10.1..6`。
- 既有网络门禁回归：`netdiag_qemu.py` → `NETDIAG-GATE: PASS`；`nbconn_qemu.py` → `NBCONN-GATE: PASS`；`tcp_robust_qemu.py` → `TCPROBUST-GATE: PASS`；`ipv6_full_qemu.py` → `IPV6-FULL-GATE: PASS (success,dup-ll,dup-global)`。
- `bash tools/gate64.sh`（完整重建 kernel/user/image 后运行）→ `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`；KUnit `passed=48 total=48 skipped=0`。
- 内核 `build_x86_64/hepu-kernel64.bin` 1,348,216 字节；镜像 `/tmp/hepu64_gate.img` 268,435,456 字节。

## 边界（未做，不写成完成）

- **无密码学来源验证**：本轮做的是抗投毒/抗缓存污染基线（随机化、严格匹配、答案归属、清洗缓存、仅 DHCP DNS），**未实现 DNSSEC（RRSIG/DNSKEY/DS 验证链）**；无法抵御“合法 DNS 服务器本身被攻陷/返回签名错误数据”的攻击。下一步按既定分级做 P1 DNSSEC。
- **无 DoT/DoH**：DNS 仍走明文 IPv4 UDP（TC 时 TCP 53 fallback），无 TLS 加密、无上游证书校验；下一步 P2 再做 DoT/DoH。
- **仅 IPv4 DHCP DNS**：RDNSS（IPv6 RA 下发 DNS）仍只展示/过期，未接入解析器；无 DHCPv6 DNS；无多服务器优先级/轮询配置（目前按 DHCP 给的单服务器查询，多服务器列表逻辑保留但只收 DHCP 下发的 IPv4 DNS）。
- **未做完整 P1-4 其余项**：解析入口虽已包含 A/AAAA/CNAME/PTR/TXT/MX/NS/SRV 函数，但本轮门禁只实测 A 与 CNAME 链（外加清洗/缓存/随机化），未逐记录类型全部验收；未实现 EDNS0、负缓存（NXDOMAIN/SOA）、`resolv.conf` 搜索域、DNS over IPv6。
- **零 TTL 与缓存细节**：TTL=0 直接不缓存；缓存固定 16 槽按过期时间淘汰，无 LRU/最大条目压力测试；缓存键沿用 63 字符名字段，超长域名缓存键可能截断（查询本身仍按 ≤253 字符校验）。
- **响应校验严格性边界**：QNAME 要求与查询逐字符一致（含大小写），未实现 0x20 大小写随机化；只接受 qdcount=1；对未知 qtype 的 rdata 仅做长度边界检查，不做语义解析。
- **门禁环境**：二层 DNS 响应器为宿主机 Python 测试桩（QEMU e1000 socket netdev），不是外网权威 DNS；未在本轮重测真实外网 DNS/HTTPS 端到端（既有 DNS/HTTP 外网证据见 `NET64_STACK_2026-12-18.md` 历史记录）。