# P0-3 TCP/UDP 健壮性证据（2026-12-19）

对应状态文档：`docs/status/TCP_UDP_ROBUSTNESS_P0_3_2026-12-19.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-3）

## 文件

| 文件 | 说明 |
|---|---|
| `tcp-robust-run1.txt` | `tools/regress/tcp_robust_qemu.py` 第 1 次完整输出：串口探针 `[TCPROBUST] RESULT: PASS`（11 个场景，含 7011 UDP ICMP）+ 可注入以太网模拟器关键 token 全部命中，`TCPROBUST-GATE: PASS`。 |
| `tcp-robust-run2.txt` | 同一镜像第 2 次连续回归输出，`TCPROBUST-GATE: PASS`。 |
| `tcp-robust-run3.txt` | 同一镜像第 3 次连续回归输出，`TCPROBUST-GATE: PASS`。 |
| `tcp-robust-sim-run1.txt` | 第 1 次测试的宿主机模拟器原始日志（丢包/重复 ACK/乱序/坏校验和/错误 seq RST/ICMP 注入时间线）。 |
| `tcp-robust-qemu-run1.txt` | 第 1 次测试的 QEMU stderr（确认 e1000 + `-netdev socket` 接线无报错）。 |
| `nbconn-qemu.txt` | P0-2 非阻塞 connect 门禁回归（真实 e1000 + QEMU slirp），仍为 `NBCONN-GATE: PASS`。 |
| `gate64-full-run.txt` | 本次改动后 `bash tools/gate64.sh` 全量输出：shell UP / shell SMP2 / desktop SMP2 全部 PASS，`GATE64: PASS`。 |
| `sha256.txt` | 以上文件校验和。 |

## 关键断言（run1 串口 + 模拟器）

- 7001 连续丢两次：重传间隔约 100ms → 200ms（2 倍退避），`RTO_BACKOFF_OK`，最终读到 `OK1`。
- 7002 上传 8760B 丢第 2 段：3 个重复 ACK 后快速重传（`FAST_RETX_DT_MS=41.3 FAST_RETX_OK`），收齐校验 `7002 PAYLOAD_OK`，回 `OK2`。
- 7003 服务端乱序发 1/3/4 + 坏校验和第 2 段 + 正确第 2 段：探针重组 1600B 顺序正确。
- 7004 窗口内错序 RST 被忽略（`WRONG_RST_SENT` / `ALIVE_AFTER_WRONG_RST`），连接继续完成 ping2/PONG2。
- 7005 正确 seq 的 RST：`read` 返回 `-104 (ECONNRESET)`。
- 7006 半关闭：读到 `BYE` → EOF，`shutdown(SHUT_WR)` 发 FIN（`HALF_CLOSE_FIN=1`）。
- 7007 TCP SYN 收到 ICMP port unreachable：`connect` 返回 `-111 (ECONNREFUSED)`，`ICMP_SENT`。
- 7008 Nagle：`NAGLE_HELD_MS≈121 NAGLE_OK`；7009 `TCP_NODELAY`：`NODELAY_GAP_MS≈1 NODELAY_OK`。
- 7010 延迟 ACK：`ACK_DELAY_MS≈36 DACK_DELAYED_OK`。
- 7011 UDP 收到 ICMP port unreachable：`recvfrom` 返回 `-111 (ECONNREFUSED)`，`UDP_ICMP_SENT`。

## 复跑方式

```bash
# 构建 + 镜像（gate64.sh 也会自动构建）
make -C kernel/arch/x86_64 -j2 && make -C user -j2
HEPU_IMG=/tmp/hepu64_gate.img HEPU_BUILD_DIR=/tmp/hepu64_gate_build \
  bash tools/make_single_img64.sh

# QEMU 环境（按本机工具链目录）
R=/home/user/Doubao/chats/38452875115179010
export QEMU64=$R/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
export QEMU_DATADIR=$R/.toolchain/pkg/datadir
export QEMU_MODULE_DIR=$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu
export LD_LIBRARY_PATH=$R/.toolchain/pkg/root2/lib/x86_64-linux-gnu:$R/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu
export PATH=$R/.toolchain/pkg/root2/usr/bin:$PATH

# 1) P0-3 可注入网络门禁（串口 + 宿主机模拟器）
python3 tools/regress/tcp_robust_qemu.py /tmp/hepu64_gate.img /tmp/p03_robust

# 2) P0-2 非阻塞 connect 回归
python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/p03_nb

# 3) 全量 64 位门禁
bash tools/gate64.sh
```
