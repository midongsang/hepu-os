# P1-1 IPv6 协议完整性证据（2026-12-19）

对应状态文档：`docs/status/IPV6_FULL_P1_1_2026-12-19.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P1-1）

## 文件

| 文件 | 说明 |
|---|---|
| `ipv6-full-run.txt` | `tools/regress/ipv6_full_qemu.py` 单次连跑三种模式的完整断言输出：`success`、`dup-ll`、`dup-global`，共 58 条 `PASS`，末行 `IPV6-FULL-GATE: PASS (success,dup-ll,dup-global)`。 |
| `summary.txt` | 同一轮门禁写出的摘要结论。 |
| `success-serial.txt` | `success` 模式 QEMU 串口全量日志：DAD valid、MLDv2 report、RA/SLAAC、RDNSS、Redirect 缓存、64KB 重组 `reasm complete len=65512 next=58`、重叠分片 `fail=1`、前缀 deprecated/expired、默认路由器过期。 |
| `dup-ll-serial.txt` | `dup-ll` 模式串口日志：收到冲突 NA 后 link-local `[duplicate]`，无 `DAD valid (link-local)`、无 MLDv2 报告。 |
| `dup-global-serial.txt` | `dup-global` 模式串口日志：全局地址 `[duplicate]`、链路本地仍 `[valid]`、无 `SLAAC address valid`，`ping6` 拒绝使用 duplicate 地址。 |
| `success-qemu.log` / `dup-ll-qemu.log` / `dup-global-qemu.log` | 三次 QEMU 的 stderr，确认启动无报错。 |
| `netdiag-run.txt` / `netdiag-serial-full.txt` | P0-4 网络诊断 + errno 回归：`NETDIAG-GATE: PASS`。 |
| `nbconn-regression.txt` | P0-2 非阻塞 connect 回归：`NBCONN-GATE: PASS`。 |
| `tcp-robust-regression.txt` | P0-3 TCP 健壮性回归：`TCPROBUST-GATE: PASS`。 |
| `gate64-full.txt` | 全量 `bash tools/gate64.sh` 输出：shell UP / shell SMP2 / desktop SMP2 全部 PASS，`GATE64: PASS`。 |
| `sha256.txt` | 以上文件校验和。 |

## 关键断言

- **DAD**：抓包确认启动时发出源 `::`、目标为链路本地 solicited-node 组播的 DAD NS；1s 后 `link-local [valid]`；RA 生成 `2001:db8:1:0:5054:ff:feaa:bb01/64` 后先 tentative，抓包确认源 `::` 的全局 DAD NS，2.2s 后 `global [valid]`；冲突 NA 场景分别得到 `[duplicate]` 且停止使用该地址。
- **MLDv2**：LL DAD valid 后主动发 `ff02::16` 报告（HBH Router Alert，组 `ff02::1` + LL solicited-node，`groups=2`）；General Query 返回全部已加入组、Group-Specific Query 返回单条、未加入组查询静默。
- **RA/前缀/RDNSS**：`valid=86400/pref=14400` 与 RDNSS `2001:db8:1:0:0:0:0:53 life=1200` 显示并递减；续发 RA `valid=6/pref=2/RDNSS life=0` 后 RDNSS 立即移除、2s 后 `[deprecated]`、6s 后 `(none / waiting RA)` 且路由器过期、Redirect 清空。
- **Redirect**：非默认路由器来源的 Redirect 被忽略；默认路由器来源的 Redirect 被缓存为 `2001:db8:dead:0:0:0:0:1 via fe80:0:0:0:5054:ff:feaa:bb02`，`ping6 2001:db8:dead::1` 抓包确认发往重定向目标 MAC `52:54:00:aa:bb:02`。
- **64KB 重组**：46 片（45×1440B + 末片 712B）总长 65512B 的 ICMPv6 Echo Request 重组成功，`ipv6 reasm: ok=1 fail=0 last=65512`、串口 `reasm complete len=65512 next=58`，并抓包看到 guest 发出 Echo Reply（校验和通过并触发上层）；重复 offset 重叠分片后 `ok=1 fail=1`。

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

# 1) P1-1 IPv6 完整性门禁（默认 success,dup-ll,dup-global 三种模式）
python3 tools/regress/ipv6_full_qemu.py /tmp/hepu64_gate.img /tmp/p11_all

# 2) 既有网络门禁回归
python3 tools/regress/netdiag_qemu.py /tmp/hepu64_gate.img /tmp/p11_netdiag
python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/p11_nb
python3 tools/regress/tcp_robust_qemu.py /tmp/hepu64_gate.img /tmp/p11_robust

# 3) 全量 64 位门禁
bash tools/gate64.sh
```