# SEC-02 / SB-25：SMP2 下 fork 子进程 clone 生命周期收口（2026-12-09）

## 结论

同一个干净内核提交 `8a83e22` 构建的 `hepu64_clone15.img`（268435456 B，
`sha256:0ecfc3a42aec46a07dd58ac4d583235a9849c39bfe2cd46811d6837f6bfcb77c`）
连续 4 次 `gate64` 全 PASS；随后 `tools/gate.sh` 32/64 全量门禁也 PASS。

本轮关闭的是 **SMP2 父子进程并发创建/回收 clone 线程**：父进程 fork 子进程，
两个进程各创建 6 条 `CLONE_VM | CLONE_PARENT_SETTID` 线程，在共享地址空间里
各做 20000 次原子计数并 `thread_exit()`。最终父子都 `started=6 done=6
sum=120000`，`waitpid(status=0)`。

## 失败现场

修复前，父进程 6 条线程正常；fork 子进程的 6 条线程全部打印
`[CLONE] thread registered`，但没有一条退出，子进程主线程在
`0x40000158` 的等待循环里被 watchdog 杀掉：

```
[CSTRESS] parent started=6 done=6 sum=120000
[CLONE] thread tid=0x3EE ... / 0x3EF / 0x3F0 / 0x3F1 / 0x3F2 / 0x3F3
[USER64] WATCHDOG: PID 0x9 unresponsive, force terminating...
[WATCHDOG] stuck at RIP=0x40000158
!!! STACK SMASHING DETECTED !!!
```

修复到中段时，子进程已经能跑线程，但只 `started=5 done=5`，仍有一条
clone 线程的入口帧被覆盖，永远不执行。这个中间现场用于证明第三个根因。

## 三个根因

1. **direct wait 按核屏蔽，而不是按等待进程屏蔽**
   `process64_direct_wait_active(cpu)` 只要本核有父进程阻塞在 `waitpid` 就返回真，
   同核上的 fork 子进程也失去 `uthread_timer_tick()`，它创建的 clone 线程一条也
   轮不到。改为只在该核当前 PID 等于 `g_up_wait_parent_pid` 时返回真。

2. **线程时间片按 CPU 记账，进程来回切换时被清零**
   父/子进程在同一核上交替调度时，`owner` 每次变化都把 `g_ut_slice` 清零，子进程
   永远攒不满 10 个 tick。改为按 owner（用户进程槽）记账
   `g_ut_owner_slice[owner]`，进程切换不再清零。

3. **fork 子进程没有登记主线程槽**
   只有在 exec 路径调用 `uthread_bind_main()`；fork 子进程的第一条 clone 线程被
   时钟 tick 误当成“当前主线程”，`ut_save` 把主线程上下文写进该线程槽，覆盖它的
   入口帧。补上 fork 子进程的 `uthread_bind_main(idx, child_pid)` 后，6 条线程全部
   执行。

## 改动

- `kernel/arch/x86_64/process64_full.c`：`process64_direct_wait_active()` 收窄到
  等待中的父进程。
- `kernel/arch/x86_64/uthread64.c`：per-CPU 当前线程索引保留；时间片改为按
  owner 记账；线程退出时 `user_process_clone_untrack()` 归还 `g_pt_ref`。
- `kernel/arch/x86_64/user_process.c`：fork 子进程登记主线程；父进程/fork 子进程
  退出时清 owner 线程并释放地址空间；clone track/untrack 加 `g_proc_table_lock`。
- `user/apps/clone_stress.c`、`user/Makefile`、`tools/make_single_img64.sh`、
  `tools/regress/gate64.py`：新增并接入 clone 压力探针。

## 验证

同一镜像 `hepu64_clone15.img`：

| 轮次 | 结果 |
|---|---|
| `gate_clone15` | `GATE64: PASS` |
| `gate_clone16` | `GATE64: PASS` |
| `gate_clone17` | `GATE64: PASS` |
| `gate_clone18` | `GATE64: PASS` |

干净串口关键行：

```
[CSTRESS] parent started=6 done=6 sum=120000
[CSTRESS] child started=6 done=6 sum=120000
[CSTRESS] child rc=0
[CSTRESS] parent rc=0 waitpid=9 status=0
[CSTRESS] RESULT: PASS
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

全量 `tools/gate.sh`：

```
[1/8] 32 位构建 0 error
[2/8] 64 位构建 0 error
[3/8] VFS 写阶段 + 读阶段 PASS
[4/8] p3-security 带盘 2 passed, 0 failed, 0 skipped
[5/8] KUnit 连续 3 次 ALL PASS
[6/8] GATE64-SHELL smp=1 / smp=2 / GATE64-DESKTOP smp=2 PASS
[7/8] 布局审计 0 error, 0 warning；矩阵 612 单元格 PASS
[8/8] GATE: PASS
```

## 边界

- 本轮验证的是 **同核线程调度 + SMP2 父子进程并发**；clone 线程仍保持同核亲和，
  没有做跨核迁移、每核负载均衡或长时间分钟级压力。
- 只验证 QEMU/OVMF 环境，不代表裸机 UEFI 真机结论。
- `MAX_UTHREADS=16` 未扩容；本轮父子各 6 条，共 12 条，仍在容量内。
