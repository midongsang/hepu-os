# P0-4 网络诊断与 socket errno 证据（2026-12-19）

对应状态文档：`docs/status/NET_DIAG_ERRNO_P0_4_2026-12-19.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-4）

## 文件

| 文件 | 说明 |
|---|---|
| `netdiag-run.txt` | `tools/regress/netdiag_qemu.py` 完整输出：QEMU user-net+e1000，启动态/运行态 `ifconfig`、`ifconfig eth0/-a/wlan9`、`route`、`route -n`、`netstat` 逐项 ok；errno 探针 35 项 ok，`NETDIAG-GATE: PASS`。 |
| `netdiag-serial-full.txt` | 同一轮 QEMU 串口全量日志（DHCP 租约、HTTP 200、shell 输出、探针输出）。 |
| `netdiag-qemu-stderr.txt` | QEMU stderr（确认 e1000 + user-net 启动无报错）。 |
| `errno-probe-smp1.txt` | `gate64.sh` shell UP 中 `/bin/errno_test64.elf` 输出：35 ok + `[ERRNO] RESULT: PASS`。 |
| `errno-probe-smp2.txt` | `gate64.sh` shell SMP2 中同一探针输出：35 ok + `[ERRNO] RESULT: PASS`。 |
| `nbconn-regression.txt` | P0-2 非阻塞 connect 门禁回归：`NBCONN-GATE: PASS`。 |
| `tcp-robust-regression.txt` | P0-3 TCP 健壮性门禁回归：`TCPROBUST-GATE: PASS`，14 个模拟器 token 齐全。 |
| `gate64-full.txt` | 本轮最终 `bash tools/gate64.sh` 全量输出：shell UP / shell SMP2 / desktop SMP2 全部 PASS，`GATE64: PASS`。 |
| `sha256.txt` | 以上文件校验和。 |

## 关键断言

- `ifconfig`: `inet 10.0.2.15  netmask 255.255.255.0  broadcast 10.0.2.255`、`gateway 10.0.2.2`、`ether 52:54:00:12:34:56`、`RX packets 8  bytes 1081`、`TX packets 9  bytes 1062`；不再出现旧字节序 bug 的 `15.2.0.10`。
- `route -n`: `0.0.0.0  10.0.2.2  0.0.0.0  UG  0  0  0 eth0` + `10.0.2.0  0.0.0.0  255.255.255.0  U  0  0  0 eth0`。
- `netstat`: `IP: 10.0.2.15` / `Netmask: 255.255.255.0` / `Gateway: 10.0.2.2`。
- errno 探针：socket 坏 domain `-97`、坏 protocol/类型协议不匹配 `-93`、空指针 connect/bind/getsockname/getpeername/recv `-14`、家族不匹配 `-97`、UDP listen `-95`、未连接 shutdown/recv/send `-107`、UDP send 无目的 `-89`、重复 bind `-98`、坏 fd `-9`、坏 how `-22`、向 SHUT_RD 对端发送 `-32`。

## 复跑方式

```bash
make -C kernel/arch/x86_64 -j2 && make -C user -j2
HEPU_IMG=/tmp/hepu64_gate.img HEPU_BUILD_DIR=/tmp/hepu64_gate_build \
  bash tools/make_single_img64.sh

R=/home/user/Doubao/chats/38452875115179010
export QEMU64=$R/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
export QEMU_DATADIR=$R/.toolchain/pkg/datadir
export QEMU_MODULE_DIR=$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu
export LD_LIBRARY_PATH=$R/.toolchain/pkg/root2/lib/x86_64-linux-gnu:$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu
export PATH=$R/.toolchain/pkg/root2/usr/bin:$PATH

# 1) P0-4 网络诊断 + errno 门禁
python3 tools/regress/netdiag_qemu.py /tmp/hepu64_gate.img /tmp/p04_netdiag

# 2) 既有网络门禁回归
python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/p04_nb
python3 tools/regress/tcp_robust_qemu.py /tmp/hepu64_gate.img /tmp/p04_robust

# 3) 全量 64 位门禁（shell 两段自动跑 errno_test64）
bash tools/gate64.sh
```
