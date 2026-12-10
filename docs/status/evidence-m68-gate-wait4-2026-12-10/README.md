# M68 发布门禁 wait4 误杀修复（2026-12-10）

## 现象

`tools/release_gate.sh` 第 10 轮 Legacy 失败：

- `GATE64: FAIL: ipc_client timeout`
- 串口先出现两个 IPC 客户端 `ok=20`
- 随后 `[USER64] WATCHDOG: PID 0x65 unresponsive`
- `[WATCHDOG] stuck at RIP=0x40000607`（`ipc_client` 父进程 waitpid 系统调用之后）
- 强杀后 `logd` exec 返回时出现 `STACK SMASHING DETECTED`

0.68.0 基线内核在同一 `gate64.py --mode shell --smp 2` 下 10 次可复现 2 次，不是偶发。

## 根因

`ipc_client` 父进程 `fork` 两个客户端后阻塞在 `waitpid`。fork 子进程借用父进程的
`user_process` 槽运行，但 `user_process_timeout_triggered()` 仍拿父进程槽的
`start_tick` 判断是否 10 秒未响应；子进程运行期间父进程上下文被切走，
`start_tick` 不会刷新，于是合法的 `wait4` 等待被看门狗误判为死循环，父进程被
强杀。强杀路径随后在 `logd` exec 返回时暴露栈破坏。

同核 direct-wait 的 `process64_up_wait_switch()` 还有一处过严条件：把同核上
已被调度器标记 RUNNING、但尚未真正切过去的子进程也拒绝，父进程关中断自旋
等不到子进程。两处一起修。

## 修复

- `kernel/arch/x86_64/user_process.c`：`user_process_t` 增加 `child_waiting`；
  `user_process_child_wait_begin/end()` 在 `wait4` 阻塞期间置位/清除；
  `user_process_timeout_triggered()` 对 `stdin_waiting || child_waiting` 放行。
- `kernel/arch/x86_64/syscall64_full.c`：`sys_waitpid` 阻塞分支进入前 begin、
  退出后 end；轮询循环内刷新 `user_process_heartbeat()`。
- `kernel/arch/x86_64/process64_full.c`：`process64_up_wait_switch()` 只拒绝
  `running_on` 明确在另一颗核上的子进程；同核且父进程正在运行的子进程允许
  直接切换。

## 验证

修复后同一构建镜像连续 40 次：

```text
python3 tools/regress/gate64.py --mode shell --smp 2 \
  --img work/cw.img --workdir /tmp/cw_$i
TOTAL_OK=40
```

40/40 PASS。该修复不改变 0.68.0 版本号与 M68 功能范围；正式发布仍需
`release_build.sh` 后从第 1 轮全量跑 Legacy 10/10、UEFI 3/3、`check_docs` 0 error。
