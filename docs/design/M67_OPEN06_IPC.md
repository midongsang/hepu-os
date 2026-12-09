# M67 OPEN-06：64 位用户态邮箱 IPC

状态：已实现，QEMU/SMP2 门禁通过；M67 尚未整体签退（OPEN-08 与安装器 `/cfg` 保留项未做）。
日期：2026-12-09
代码提交：`da86a41`

## 1. 为什么不用 legacy `kernel/ipc/ipc.c`

64 位内核的 Makefile 不编译 legacy 32 位 IPC 模块。最初直接给 legacy `ipc.c` 加锁并把
64 位 syscall 接到 `ipc_send/ipc_try_recv`，链接阶段就报 `undefined reference`。
这不是“补几个符号”能解决的：legacy 模块的队列布局、锁和进程身份都按 32 位路径设计，
硬接会把两套生命周期绑在一起。

因此新增独立的 `kernel/arch/x86_64/ipc64.[ch]`，只做 64 位邮箱最小语义：

- 16 个队列，每队列 32 条消息；
- 每条消息 `sender_pid`、`type`、`length`、`data[256]`，ABI 共 268 字节；
- 一把全局自旋锁保护 create/send/recv/destroy；
- 队列按 owner PID 绑定；必须先 `create`，`send` 不自动建目标队列；
- `recv` 只按当前用户 PID 查询，用户态不能指定别人的队列；
- 进程退出（正常退出、fork 子进程退出）销毁自己的队列，避免 PID 复用串消息和槽位泄漏。

## 2. ABI

```c
typedef struct {
    uint32_t sender_pid;
    uint32_t type;
    uint32_t length;
    uint8_t  data[256];
} ipc64_message_t;   /* sizeof = 268 */
```

| 号 | 名称 | 参数 | 返回 |
|---|---|---|---|
| 243 | `SYS_IPC_QUEUE_CREATE` | 无 | `0` 成功；`-1` 失败（PID 0 或 16 个队列已满） |
| 12 | `SYS_IPC_SEND` | `target_pid, type, data_ptr, length` | `0` 成功；`-1` 参数错/目标队列不存在/拷贝失败/队列满（内部 `-2` 统一映射为 `-1`） |
| 13 | `SYS_IPC_RECV` | `msg_ptr` | `1` 有消息；`0` 空；`-1` 参数错或 `copy_to_user` 失败 |

`SYS_MAX` 从 243 改为 244；`kernel/include/syscall.h` 与
`kernel/include/constants.h` 同步。`docs/specs/SYSCALL_ABI.md` 重新生成，243 登记为
语义实现，生成器 `--check` PASS。

### 语义边界

- **非阻塞**：64 位 `recv` 不在内核里睡眠；daemon 在自己的 tick 循环里轮询。
  32 位 legacy IPC 的 blocking 语义没有搬过来。
- **不持久化**：消息只在内存队列里，重启即丢；没有 fsync/落盘队列。
- **不认证**：任何知道目标 PID 的用户进程都能发消息；当前只验证 owner 才能收，
  没有 capability/ACL。PID 是公开信息，不能把“知道 PID”当授权。
- **队列满即失败**：不阻塞发送端，不静默丢最旧消息；调用方自己决定重试或降级。
- **at-least-once 接收**：`recv` 先 `peek`，`copy_to_user` 成功后才 `drop`；
  拷贝失败时消息留在队列，下次还能取。单消费者下不会丢；多线程并发
  `recv` 同一邮箱可能重复投递同一条，但不会静默丢消息。

## 3. residentd 改造

- 启动即 `SYS_IPC_QUEUE_CREATE`，不再依赖 `/data` 是否挂载；
- PID 发布到 `/resident.pid`；`/data` 可用时额外写 `/data/resident.pid`；
- 每个 tick 非阻塞取最多 8 条 IPC 请求，按 `sender_pid` 回包；
- 旧 `/data/resident.in` / `resident.out` 文件链路保留为回退和诊断路径；
- 回包走 `SYS_IPC_SEND`，文件请求仍写 `resident.out`，两条路径不混。

## 4. 双客户端并发探针

`user/apps/ipc_client.c`：

1. 父进程读 `/resident.pid`（失败回退 `/data/resident.pid`）；
2. fork 两个客户端，各自 `create` 自己的邮箱；
3. 每个客户端连续 20 次 `ping`，只接受 `sender_pid == resident` 且数据以 `pong` 开头的回复；
4. 发送失败最多 200 次、每次 10 ms 重试；
5. 父进程 `waitpid` 两个子进程，二者 `status 0` 才 PASS。

探针接入 `user/Makefile`、`tools/make_single_img64.sh`、`tools/regress/gate64.py`；
`gate64` 只在 `smp>=2` 执行，先 `service start residentd`（已 active 时幂等返回 0），
再 `exec /bin/ipc_client.elf`，超时 45 s。

## 5. 调试中定位的四个真问题

### 5.1 `/data` 不存在导致 PID 从未发布

单分区门禁镜像没有 `/data`，residentd 输出 `data unavailable`。旧逻辑把
`ipc_setup` 绑在 `data_ready` 上，邮箱和 PID 文件都没建立，客户端报
`no resident.pid`。修复为 `/resident.pid` 根路径 + IPC 独立于 `/data`，
每 10 tick 重试。

### 5.2 全局 `g_syscall64_handled` 在 SMP2 被另一核覆盖

现象：同一个镜像有时 `[SYSCALL] Unknown syscall: D`（13=`SYS_IPC_RECV`）或
`A`（10=`SYS_WRITE`），客户端随机 `recv rc=-1` / 超时；换一次启动又全过。

根因：`syscall64_dispatch` 用全局单值 `g_syscall64_handled` 表达“本次是否命中表”。
两个核并发 dispatch 时：

1. A 核置 0、命中表、置 1；
2. B 核在 A 返回前又置 0；
3. A 的 `syscall_handler_64` 读到 0，误判为“没人处理”，落到 simple fallback，
   打印 Unknown 并返回 -1。

这不是 IPC 专属问题，所有 64 位 syscall 在 SMP2 都可能被误判。修复为
`static int g_syscall64_handled[16]`，按 `smp_get_current_cpu()` 取本核槽位；
`syscall64_last_handled()` 也只读本核。修复后 10/10 门禁不再出现 Unknown syscall。

### 5.3 256/268 字节内核栈缓冲踩 stack canary

`sys_ipc_send` 原先把 `uint8_t buf[256]` 放内核栈，`sys_ipc_recv` 把
`ipc64_message_t msg`（268 B）放内核栈。64 位 syscall 栈只有几 KB，深调用链下
会触发 `STACK SMASHING DETECTED`，residentd 被异常终止。

修复：发送/接收缓冲改为按 CPU 的固定 scratch：

```c
static uint8_t g_ipc_tx_scratch[16][IPC64_DATA_MAX];
static ipc64_message_t g_ipc_rx_scratch[16];
```

每核独立，不互相覆盖；不再占 syscall 栈。

### 5.4 `try_recv` 先出队再拷贝，拷贝失败会吞消息

旧 `sys_ipc_recv` 调 `ipc64_try_recv`，函数先把消息 `*out = q->messages[q->head]`
并推进 `head/count`，再 `copy_to_user`。如果用户缓冲区跨页/未 fault-in，
`copy_to_user` 返回 -1，但消息已经出队，客户端下次也取不到。

修复为 `ipc64_peek` + `copy_to_user` + `ipc64_drop`：只有拷贝成功才出队。
同时用户态接收缓冲改为页对齐的 BSS 对象，避免 268 字节跨到未映射页：
`static ipc64_message_t g_recv_msg __attribute__((aligned(4096)));`。

## 6. 验收

- 最终提交 `da86a41` 重建 `hepu64_m67_ipc_final.img`，连续 10 次
  `HEPU_GATE_SKIP_BUILD=1 HEPU_GATE_IMG=... bash tools/gate64.sh --smp 2` 全部
  `GATE64: PASS`，每次串口都有 `[IPC] RESULT: PASS`；
- 同一提交全量 `bash tools/gate.sh`：32/64 构建 0 error、VFS 跨启动 PASS、
  p3-security 2/2/0、KUnit 3/3 ALL PASS、64 位 shell UP/SMP2 + desktop SMP2 PASS、
  布局审计 PASS，最终 `GATE: PASS`；
- 32 位 `make -j4` 成功，`SYS_MAX=244` 未破坏 32 位表；
- `python3 tools/gen_syscall_doc.py --check`：
  `SYSCALL_ABI: PASS registered=117 semantic=78 external=36 enotsup=3`。

证据与复跑命令见 `docs/status/evidence-m67-ipc-2026-12-09/README.md`。

## 7. 未完成 / 不宣称

- 没有把 IPC 做成认证总线；没有 per-process capability、ACL、审计。
- 没有持久化队列、没有跨重启消息恢复、没有阻塞发送/超时语义。
- 没有验证 16 队列/32 消息上限的极端压力；没有做队列耗尽的专门探针。
- 没有跨核 clone 线程并发消费同一邮箱的语义验证；当前按单消费者设计。
- M67 的 OPEN-08（fsck inode/目录自动修复、图形登录/多会话）与安装器保留 `/cfg`
  仍未做，M67 不能整体签退。
- 裸机 UEFI 真机仍未验证；本文件只覆盖 QEMU SMP2（gate64 走 legacy BIOS 直启）。
