# P0-1 socket poll/select 修复证据（2026-12-18）

对应状态文档：`docs/status/NET_POLL_FIX_2026-12-18.md`
基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-1）

## 文件

| 文件 | 说明 |
|---|---|
| `dillo-render-45s.png` | Dillo 3.2.0 在 HepuOS 64 位内核 + Xorg 下加载 `/www/browser_test.html` 的 45 秒 QEMU 截图（页面正常渲染）。 |
| `serial-45s.log` | 上图的完整串口日志，含 `[DILLO-GATE] xwait rc=0`。 |
| `dillo_gate.sh` | rootfs init 脚本：启动 Xorg :0 → `xwait` → `/usr/bin/dillo /www/browser_test.html`。 |
| `netpoll-smp1.txt` | gate64 UP 下 `netpoll_test64.elf` 输出（socketpair fd=257,258；TCP fd=259,260,261；select/poll 可写/可读全部 PASS）。 |
| `gate64-shell-up.txt` | 全量 `gate64.sh` 的 shell UP 原始串口日志（含 `[NETPOLL] RESULT: PASS`、`[SELECT] RESULT: PASS`、KUnit 48/48）。 |
| `gate64-shell-smp2.txt` | 全量 `gate64.sh` 的 shell SMP2 原始串口日志（含 `[IPC] RESULT: PASS`、`[NETPOLL] RESULT: PASS`、KUnit 48/48）。 |
| `gate64-desktop-smp2.txt` | 全量 `gate64.sh` 的 desktop SMP2 原始串口日志。 |
| `gate64-run.log` | `HEPU_GATE_*` 默认路径跑 `bash tools/gate64.sh` 的汇总输出（`GATE64: PASS`）。 |
| `sha256.txt` | 以上文件校验和。 |

## 最终状态（2026-12-19 补录）

- P0-1 的 socket select/poll 修复、Dillo 渲染和全部三段 64 位门禁均有真实 QEMU 证据。
- `gate64 shell-smp2` 预存回归已收口：除 fork 子进程 `in_user_mode` 漏设（`STACK SMASHING`）外，`ipc_client` 超时根因是 `residentd` 每 tick 最多 poll 8 条 IPC 而客户端单轮等待约 0.4s（用户态 `sleep(10)` 是忙等）。把 `poll_ipc` 上限 8→64、`ipc_client` 等待 300→3000 轮后，`[IPC] RESULT: PASS`。
- 全量结果：`GATE64: PASS`（shell UP / shell SMP2 / desktop SMP2 全部 PASS，日志已归档并计入 sha256）。

## 复跑方式

前提：仓库根为 `hepu-os`，QEMU 5.x 工具链位于 `../.toolchain/pkg/`（`tools/gate64.sh` 自动 export）。

```bash
# 1) 构建用户态探针 + 生成测试镜像
make -C user -j4
HEPU_IMG=/tmp/hepu64_gate.img HEPU_BUILD_DIR=/tmp/hepu64_gate_build \
  bash tools/make_single_img64.sh

# 2) 64 位运行时门禁（shell UP / shell SMP2 / desktop SMP2）
HEPU_GATE_SKIP_BUILD=1 bash tools/gate64.sh
```

期望：三个段全部 PASS，日志含 `[NETPOLL] RESULT: PASS` 与 `[SELECT] RESULT: PASS`，KUnit `cases_failed=0` / `all tests passed`。

Dillo 截图复跑（外部 rootfs `/home/user/hepu-cache`）：

```bash
# 先生成含 dillo_gate.sh 作为 init 的镜像（见 /home/user/hepu-cache/mkimg.sh）
cd hepu-os
timeout 200 python3 tools/regress/probe_shot.py /home/user/hepu-cache/m2f1.img \
  /tmp/dillo.log 45 55 '[DILLO-GATE] xwait rc=0'
# 产物：/tmp/probe_45.ppm；日志 /tmp/dillo.log.serial.txt
```
