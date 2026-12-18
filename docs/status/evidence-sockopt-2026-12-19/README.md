# P0-2 BSD socket API 补全证据（2026-12-19）

对应状态文档：`docs/status/SOCKOPT_API_FIX_2026-12-19.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-2）

## 文件

| 文件 | 说明 |
|---|---|
| `sockopt-smp1.txt` | gate64 shell UP 下 `sockopt_test64.elf` 输出（80 项检查全 ok，`[SOCKOPT] RESULT: PASS`）。 |
| `sockopt-smp2.txt` | gate64 shell SMP2 下同一探针输出（`[SOCKOPT] RESULT: PASS`）。 |
| `nbconn-qemu.log` | `tools/regress/nbconn_qemu.py` 跑真实 e1000 + QEMU slirp 的汇总输出：先 `https http://10.0.2.2:18082/` 触发 DHCP 并 HTTP 200，再跑 `nbconn_test64.elf`，`NBCONN-GATE: PASS`。 |
| `nbconn-serial.txt` | 上述非阻塞 connect 测试的完整串口日志（`[NBCONN] RESULT: PASS`）。 |
| `gate64-full-run.txt` | 本次改动后 `bash tools/gate64.sh` 全量输出：shell UP / shell SMP2 / desktop SMP2 全部 PASS（`GATE64: PASS`）。 |
| `sha256.txt` | 以上文件校验和。 |

## 复跑方式

```bash
# 1) 构建 + 镜像
make -C kernel/arch/x86_64 -j4 && make -C user -j4
HEPU_IMG=/tmp/hepu64_gate.img HEPU_BUILD_DIR=/tmp/hepu64_gate_build \
  bash tools/make_single_img64.sh

# 2) 全量 64 位门禁（含 sockopt_test64）
HEPU_GATE_SKIP_BUILD=1 bash tools/gate64.sh

# 3) 非阻塞 connect（需要宿主机 127.0.0.1:18082 空闲；脚本自己起临时服务）
python3 tools/regress/nbconn_qemu.py /tmp/hepu64_gate.img /tmp/nbgate
```
