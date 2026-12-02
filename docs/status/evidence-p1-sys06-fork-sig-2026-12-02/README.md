# SYS-06：fork 子进程独立用户信号身份（2026-12-02）

## 结论

`SYS-06` 在 64 位 UP 与 SMP2 文本 shell 均通过：

- 子进程拿到独立 `user_process` 槽与真实 PID：`child pid=5 parent=100`；
- 父进程向子进程发 `SIGUSR1` 后形成 pending，子进程 handler 真实执行；
- `waitpid` 回收子进程，退出码 0；
- 单次全量门禁 `GATE64: PASS`：UP shell、SMP2 shell、SMP2 desktop。

## 门禁命令

```bash
HEPU_GATE_SKIP_BUILD=1 \
HEPU_GATE_IMG=/tmp/hepu64_sys06_v14.img \
HEPU_GATE_RUNDIR=/tmp/sys06_v14_gate \
bash tools/gate64.sh
```

结果：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

镜像：`/tmp/hepu64_sys06_v14.img`，SHA-256 见 `image.sha256`。

## 关键证据

`fork-sig-smp1.txt` / `fork-sig-smp2.txt`：

```text
[FSIG] parent pid=100 child=5
[FSIG] child pid=5 parent=100
[SIG] delivered to handler
[FSIG] child handler ran, pid distinct
[FSIG] RESULT: PASS
[FSIG] parent waitpid=5 status=0
[FSIG] RESULT: PASS
```

`serial-shell-smp1.txt` / `serial-shell-smp2.txt` 还包含 `forktest` 的
`=== fork test done ===` 与 `wait4_test` 的 `[WAIT4] ok`。

## 实现要点

1. `user_process_t` 增加 `fork_child`、`parent_user_slot`、`proc64_slot`；
   `g_proc64_user_slot[64]` 把 process64 槽映射到 user_process 槽。
2. `user_process_fork_clone` 为子进程分配独立槽，复制父进程 handler/restorer/
   fsbase/brk/env/caps/cred，`pending_signals=0`。
3. `sys_fork` 在 enqueue 前完成克隆；子进程 `getpid()` 返回自己的 PID。
4. 子进程退出：`process64_set_zombie_current` 延迟释放 fork 子进程的
   `running_on` 与用户槽，等 `process64_fork_exit_to_scheduler` 切到内核 CR3、
   `uaspace_fork_destroy`、`page_table=0` 后再回收，避免父核提前释放页表导致
   triple fault。

## SMP2 并发修复

SMP2 下暴露的不是信号语义，而是 fork 子进程调度/栈/页表竞态：

- `process64_schedule` 的 CPU 归属过滤仍把 `cpu_id==0` 当“任意核可偷”，
  AP 会和 BSP 的 direct-wait 同时执行同一个上下文，踩坏子进程内核栈；
  已改为 `cpu_id` 精确等于本核。
- fork 子进程 `enqueue` 时固定到发起 fork 的核，普通进程保持原分配。
- `process64_up_wait_switch` 先完成 64KB 内核栈快照与 `rsp` 合法性校验，再改
  `child RUNNING/per_cpu_current_idx`；校验失败不会留下“RUNNING 但从未切过去”
  的幽灵进程。
- 进程内核栈统一 64KB，覆盖 syscall + 异常 + 串口打印嵌套。
