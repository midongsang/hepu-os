# P0-5 DNS 抗投毒基线证据（2026-12-19）

对应状态文档：`docs/status/DNS_ANTI_POISON_P0_5_2026-12-19.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-5）

## 文件

| 文件 | 说明 |
|---|---|
| `dns-poison-run.txt` | `tools/regress/dns_poison_qemu.py` 完整断言输出：38 条 `PASS`，末行 `DNS-POISON-GATE: PASS`。 |
| `dns-poison-serial.txt` | QEMU 串口全量日志：DHCP 获取 `10.0.2.15`、`dns flush/stats`、投毒注入后的合法解析、CNAME 链、TTL=0 重查、随机化查询。 |
| `summary.txt` | 门禁写出的摘要结论：`DNS-POISON-GATE: PASS`。 |
| `dns-poison-qemu.log` | QEMU stderr，确认启动无报错。 |
| `netdiag-regression.txt` | `tools/regress/netdiag_qemu.py` 回归：`NETDIAG-GATE: PASS`。 |
| `nbconn-regression.txt` | `tools/regress/nbconn_qemu.py` 回归：`NBCONN-GATE: PASS`。 |
| `tcp-robust-regression.txt` | `tools/regress/tcp_robust_qemu.py` 回归：`TCPROBUST-GATE: PASS`。 |
| `ipv6-full-regression.txt` | `tools/regress/ipv6_full_qemu.py` 三模式回归：`IPV6-FULL-GATE: PASS (success,dup-ll,dup-global)`。 |
| `gate64-full.txt` | 全量 `bash tools/gate64.sh`（含重建 kernel/user/image）输出：shell UP / shell SMP2 / desktop SMP2 全 PASS，`GATE64: PASS`；其中 KUnit `passed=48 total=48 skipped=0`。 |
| `sha256.txt` | 以上文件校验和。 |

## 门禁关键断言

- **投毒拒绝**：同一轮 `poison.test` 查询中注入 14 个恶意/畸形响应（错误源 IP、错误源端口、错事务 ID、错误 QNAME/QTYPE/QCLASS、QR=0、opcode=1、域外 owner、仅 additional 带答案、截断头、压缩指针指回头部、qdcount=2、answer rdata 截断），全部计入 `rejected`，客户端继续等待并接受随后的合法响应 `10.9.9.9`。
- **CNAME 链**：压缩指针 `CNAME www.cdn.test -> edge.cdn.test` + A 记录可解压并返回 `10.9.9.11`；CNAME 链外 owner 的 A 记录使整包被拒；`loop.test -> a.loop.test -> loop.test` CNAME 环被拒，随后合法 A 记录被接受。
- **缓存语义**：合法响应写入清洗后的缓存；第二次查询无上游报文且 `hits` 递增；`additional` 中夹带 `victim.test=6.6.6.6` 不污染缓存，`victim.test` 仍向上游查询得到 `10.9.9.30`；TTL=0 响应不缓存（第二次查询返回新地址 `10.9.9.21`）；`dns flush` 清空缓存后重新查询，事务 ID 与 UDP 源端口变化。
- **随机化与服务器约束**：首个查询及 flush 后查询的事务 ID 非零、源端口位于 `49152..65535`；连续 6 个新域名 `rand0..rand5.test` 的 ID/源端口均随机且不呈 `+1` 序列；所有查询目的 IP 均为 DHCP 下发的 `10.0.2.3`、目的 MAC 为 ARP 学到的服务器 MAC `52:54:00:aa:bb:53`，无硬编码公共 DNS。
- **统计**：用例结束 `dns stats` 为 `queries=14 answers=14 rejected=16 hits=1 entries=11 strict=1`（16 次拒绝 = 14 个综合投毒 + 1 个 CNAME 域外 owner + 1 个 CNAME 环）。

## 复跑方式

```bash
make -C kernel/arch/x86_64 -j2
HEPU_IMG=/tmp/hepu64_gate.img HEPU_BUILD_DIR=/tmp/hepu64_gate_build \
  bash tools/make_single_img64.sh

R=/home/user/Doubao/chats/38452875115179010
export QEMU64=$R/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
export QEMU_DATADIR=$R/.toolchain/pkg/datadir
export QEMU_MODULE_DIR=$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu
export LD_LIBRARY_PATH=$R/.toolchain/pkg/root2/lib/x86_64-linux-gnu:$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu
export PATH=$R/.toolchain/pkg/root2/usr/bin:$PATH

# 1) P0-5 DNS 抗投毒门禁
python3 tools/regress/dns_poison_qemu.py /tmp/hepu64_gate.img /tmp/dns_gate

# 2) 既有网络门禁回归
python3 tools/regress/netdiag_qemu.py /tmp/hepu64_gate.img /tmp/dns_reg_netdiag
python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/dns_reg_nbconn
python3 tools/regress/tcp_robust_qemu.py /tmp/hepu64_gate.img /tmp/dns_reg_tcp
python3 tools/regress/ipv6_full_qemu.py /tmp/hepu64_gate.img /tmp/dns_reg_ipv6

# 3) 全量 64 位门禁
bash tools/gate64.sh
```