# M67 OPEN-06 64 位 IPC 证据

日期：2026-12-09
代码提交：`da86a41`
状态：QEMU SMP2 通过；M67 未整体签退

## 结论

64 位用户态邮箱（`SYS_IPC_QUEUE_CREATE=243`、`SYS_IPC_SEND=12`、
`SYS_IPC_RECV=13`）已接通 residentd；两个 fork 客户端并发 20 轮 ping 均
`[IPC] RESULT: PASS`。最终提交重建的同一镜像连续 10 次 `gate64 --smp 2` 全部
`GATE64: PASS`，同提交全量 32/64 `tools/gate.sh` 为 `GATE: PASS`。

## 产物

| 文件 | 大小 | SHA-256 |
|---|---|---|
| `work/hepu64_m67_ipc_final.img` | 268435456 B | `727cf4ba1daf309502cf9a7929fc85667a5fbb8fc0be7abd7b95056ab5886d17` |

镜像由提交 `da86a41` 的源码用 `tools/make_single_img64.sh` 构建一次，后续 10 次
门禁全部用同一份字节，`HEPU_GATE_SKIP_BUILD=1`。

## 复跑命令

```bash
cd hepu-os
HEPU_IMG=/home/user/Doubao/chats/38452875115179010/work/hepu64_m67_ipc_final.img \
HEPU_BUILD_DIR=/home/user/Doubao/chats/38452875115179010/work/build64_m67_final \
bash tools/make_single_img64.sh

for i in $(seq 1 10); do
  HEPU_GATE_SKIP_BUILD=1 \
  HEPU_GATE_IMG=/home/user/Doubao/chats/38452875115179010/work/hepu64_m67_ipc_final.img \
  HEPU_GATE_RUNDIR=/home/user/Doubao/chats/38452875115179010/work/gate_m67_final_$i \
  bash tools/gate64.sh --smp 2
done

bash tools/gate.sh
python3 tools/gen_syscall_doc.py --check
```

## 10 次门禁结果

| 次数 | 日志 | gate64 结论 | 串口 IPC 结论 |
|---|---|---|---|
| 1 | `work/gate_m67_final_1.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 2 | `work/gate_m67_final_2.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 3 | `work/gate_m67_final_3.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 4 | `work/gate_m67_final_4.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 5 | `work/gate_m67_final_5.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 6 | `work/gate_m67_final_6.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 7 | `work/gate_m67_final_7.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 8 | `work/gate_m67_final_8.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 9 | `work/gate_m67_final_9.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |
| 10 | `work/gate_m67_final_10.log` | `GATE64: PASS` | `[IPC] RESULT: PASS` |

以上 10 次日志已逐次核对：每个 `serial-full.txt` 恰有 1 条
`[IPC] RESULT: PASS`，且无 `STACK SMASHING`、`Unknown syscall`、
`no resident.pid`、`[IPC] RESULT: FAIL`、`rc=-1` 残留。

## 全量门禁

- 日志：`work/full_gate_m67_ipc.log`，最终 `GATE: PASS`；
- 32/64 构建 0 error；
- `verify_p1p3.sh` 写阶段 + 读阶段 PASS；
- 带盘 p3-security `passed=2 failed=0 skipped=0`；
- KUnit 连续 3 次 `[KTEST] RESULT: ALL PASS`；
- 64 位 `gate64`：shell UP/SMP2 + desktop SMP2 PASS；
- 布局审计 `AUDIT: PASS (0 error, 0 warning)`、`MATRIX: PASS`；
- 32 位 `make -j4` 单独复跑成功（`work/build32_m67.log`）；
- `gen_syscall_doc.py --check`：
  `SYSCALL_ABI: PASS registered=117 semantic=78 external=36 enotsup=3`。

## 失败现场与修复

调试过程中出现过三类现象，均已定位：

1. `no resident.pid`：单分区门禁镜像没有 `/data`，residentd 旧逻辑把 IPC setup
   绑在 `data_ready` 上。改为启动即建邮箱，PID 发布到 `/resident.pid`，
   `/data` 可用时另写 `/data/resident.pid`。
2. `[SYSCALL] Unknown syscall: A/D` + 客户端随机 `recv rc=-1`/超时：
   `syscall64_dispatch` 的全局 `g_syscall64_handled` 在 SMP2 被另一核覆盖，
   合法 syscall 落到 simple fallback。改为每 CPU 标志
   `g_syscall64_handled[16]`，`syscall64_last_handled()` 只读本核。
3. `STACK SMASHING DETECTED` / residentd 异常退出：
   IPC 的 256 B / 268 B 缓冲放在 64 位 syscall 小内核栈上，深调用链踩 canary。
   改为每 CPU scratch，不再占 syscall 栈。
4. 接收偶发 `rc=-1`：旧 `ipc64_try_recv` 先出队再 `copy_to_user`，拷贝失败消息
   已丢。改为 peek → `copy_to_user` → drop；用户接收缓冲页对齐，避免跨页。

## 不宣称

- 只验证 QEMU SMP2，没有裸机 UEFI 真机结论；
- 只验证双客户端 20 轮 ping，没有 16 队列/32 消息上限压力、没有队列耗尽注入；
- 没有认证/ACL/审计、没有持久化、没有阻塞发送；
- 多线程并发消费同一邮箱只按 at-least-once 设计，未做专门压力；
- M67 的 OPEN-08 fsck inode/目录修复、图形登录/多会话、安装器保留 `/cfg`
  仍未完成，M67 不能整体签退。
