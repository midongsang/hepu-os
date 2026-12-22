---
title: "P0-1 socket select/poll 修复状态（2026-12-18，2026-12-19 收口）"
status: frozen
updated: 2026-12-18
owner: status
---
# P0-1 socket select/poll 修复状态（2026-12-18，2026-12-19 收口）

基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-1）
证据目录：`docs/status/evidence-net-poll-2026-12-18/`（原始串口日志 + sha256 + 复跑命令）

## 结论

P0-1 已完成：64 位内核 socket 的 `select/poll/epoll` 读写事件可用，Dillo 正常渲染页面，`tools/gate64.sh` 全量（shell UP / shell SMP2 / desktop SMP2）真实 QEMU 门禁 PASS。

## 改动

1. **socket fd 号段**：socket fd 从 `1024..2047` 调到 `256..1023`，与 Linux 习惯一致并让 1024-bit `fd_set` 可直接覆盖。
2. **事件判定**：`epoll64.c` / `socket64.c` 补齐读写可写事件、`pselect`、`poll` 写就绪；TCP loopback `bind` 与 `owner_pid` 修复。
3. **Dillo 渲染**：Dillo 3.2.0 在 HepuOS 64 位内核 + Xorg 下加载 `/www/browser_test.html` 正常渲染（`dillo-render-45s.png`、`serial-45s.log`）。
4. **回归修复（随 `8809f75`）**：fork 子进程经 `fork_trampoline_64` 直接 `sysret` 进用户态但漏设 `in_user_mode=1`，PIT tick 误判为内核态导致共享内核栈踩 canary（`STACK SMASHING`）；已在 `user_process_fork_clone` 设置该标志。
5. **回归修复（本轮）**：`gate64 shell-smp2` 的 `ipc_client` 超时不是内核栈问题：
   - `residentd` 每 1s 睡眠后每 tick 最多 poll 8 条 IPC 消息；
   - `ipc_client` 的 `sleep(10)`（`user/ulib.h`）是用户态忙等，单轮等待约 0.4s；完成 8 轮 ping-pong 后 `residentd` 回去睡 1s，第 9 轮就被客户端判超时；
   - 修改 `user/apps/resident/resident.c`：`poll_ipc` 上限 8→64（覆盖两个客户端共 40 条 ping，保留防饿死上限）；
   - 修改 `user/apps/ipc_client.c`：单轮 recv 等待 300→3000 轮（长于 residentd 1s 周期，有回复即 break）。

## 验收

- `[NETPOLL] RESULT: PASS`（UP/SMP2 均有）。
- `[IPC] RESULT: PASS`（SMP2）。
- `[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0`（UP/SMP2）。
- `bash tools/gate64.sh` 输出 `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。

## 边界（仍未做）

- `sys_dup2` 仍不接受 ≥256 的 socket fd（Dillo dpip 通过 `HEPU_DPI_FD` 绕过）。
- `find_sock` 纯 fd 匹配存在跨进程同号误伤风险；`owner_pid` 字段已埋但未用于匹配。
- UDP / AF_INET6 的 `bind` 端口查重未做。
