# P3c 常驻 logd 落地判定（2026-12-08）

## 结论

P3c **不以“再起一个常驻 logd 用户进程”实现**。当前 64 位每个 CPU 只有一个用户态返回现场，AP 上唯一的用户进程槽已被 `residentd` 的 `hepu_exec("/bin/resident.elf")` 独占；同一 AP 再 `hepu_exec` 第二个 ELF 会覆盖该核用户上下文，不是并列 daemon。BSP 上则没有可抢占用户调度，常驻 `while(1)` 会冻结 shell/桌面主循环。

因此 P3c 只保留两条可行路线：

1. **合并式**：把 logd 的“拉取-落盘-远程发送”单轮逻辑抽成可复用函数，由 `residentd` 在自身 tick 中调用（或通过 `/data/resident.in` 的 `logd:tick` 请求触发）。`residentd` 已是真实 AP 用户态 daemon，具备 late boot、崩溃恢复、文件 IPC，不需要第二套进程。
2. **通用调度式**：等 OPEN-06 做出同核多用户上下文/通用 daemon 调度后，再让 `logd` 作为独立服务运行。

在此之前，桌面/ shell 的 6 秒短命 worker 继续保留，作为生产路径；它是“监督式周期 worker”，不是常驻 daemon，文档和状态不得写成已常驻。

## 为什么不选“service 表再注册一个 daemon”

`services_register_resident()` 的启动路径是 `resident64_spawn()`：在 AP 建内核线程并 `hepu_exec` 一个 ELF。AP 只有一个 `g_current_user_proc`/用户 CR3 现场；`residentd` 自 late boot 起长期占用。再注册 `logd` 服务并 spawn，二者会争同一 AP 用户槽，表现为后启动者覆盖前者、`residentd` 的 ping/日志链路失联；这不是服务表能修的竞态。

若把 `logd` 改到 BSP，`hepu_exec` 是同步切态，worker 运行期间桌面主循环不推进；这与现有 6 秒 worker 的短暂停顿同源，但常驻循环会把“短暂”变成“持续”，违反 OPEN-05 既有结论。

## 合并式的前置条件

- 先抽 `logd_run_once()`，保持现有 64 位“一次拉 16 条后退出”的语义，不改 32 位流式 append。
- `residentd` 只增加一个低频 tick（例如 1s）调用该函数，不内联复制落盘/队列代码。
- logd 的游标、日期文件、syslog 队列仍由同一套函数读写；不允许 residentd 另写一套。
- 需要证明：residentd 在 AP 上跑 logd 落盘时，BSP 桌面仍响应；`residentd` stop 后 logd tick 停止；崩溃恢复后不会重复消费。
- 未完成上述抽取与并发取证前，不把 P3c 标为完成。

## 对剩余优先级的影响

P3c 的阻塞不阻塞以下独立项，按收益排序：

1. 32/64 位 syslog 队列写入改为两阶段原子提交（64 复用 `write_log_atomic`，32 新增 `write_queue_atomic`），消掉 `O_TRUNC`/unlink 掉电丢队列。**2026-12-08 已完成**，证据 `docs/status/evidence-open05-queue-atomic-2026-12-08/`。
2. 远程发送超时/失败快速返回，避免无网时长时间占住 worker。
3. 队列损坏时保留残余而不是静默丢弃；补一条明确的 `queue=bad` 状态。
4. TLS/TCP 与跨启动历史恢复留到远程链路稳定后。

32 位 `SYS_RENAME` 已可用，队列原子写同样用“current→.old、tmp→current”两步替换；不扩展 `rename` 覆盖已存在目标。
