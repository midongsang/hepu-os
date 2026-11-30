# SEC-02 并发 fork + 阻塞 waitpid（QEMU 双核）

- 日期：2026-11-30
- 基线：`9aa5f3f docs(sec02): 补提交号与 CI 链接`
- 提交：`9e820ae fix(sec02): 并发 fork 与阻塞 waitpid`
- CI：`https://github.com/midongsang/hepu-os/actions/runs/46451515670`（Build success）
- 范围：64 位内核，QEMU `-smp 2`，`/bin/forktest.elf`
- 结论：**QEMU 双核并发 fork + 阻塞 waitpid PASS；不是真机结论，单核阻塞等待与完整 POSIX 进程模型仍未闭环**

## 1. 验收现象

两次独立启动（`serial-run1.log`、`serial-run2.log`）均满足同一顺序：

```text
[APSCHED] cpu=1 pid=4
PARENT: fork returned pid=4 while child is still running
CHILD: my pid=1, g_shared before=1111
CHILD: delaying 500ms before exit (parent should resume first)
CHILD: wrote g_shared=2222, exiting
[SYSCALL64] Process exited with code 7
PARENT: waitpid unblocked
PARENT: waitpid returned pid=4, status=7
PARENT: child pid=4, g_shared=1111 (expect 1111, isolated)
FORK: OK - parent data untouched by child
WAITPID: OK - child exit code 7 received
```

关键点：

1. `[APSCHED] cpu=1 pid=4` 在子进程第一次输出之前，证明 fork 子进程被 **AP（CPU1）** 选中。
2. 父进程的 `PARENT: fork returned ...` 出现在子进程 `CHILD: my pid=...` **之前**；子进程随后才延迟、写 COW 页、退出。父进程不是在 `sys_fork` 里同步等子进程，而是先返回用户态。
3. 子进程退出打印之后才出现 `PARENT: waitpid unblocked`，说明父进程的 `waitpid` 是阻塞的：子进程未退出时不返回 `EAGAIN`，退出后才被唤醒并回收。
4. `g_shared` 在父进程仍是 `1111`，子进程写 `2222` 只改自己的 COW 副本；`FORK`/`WAITPID` 均 OK。
5. 两次日志 `grep -c "STOP:"` 均为 `0`，没有 STOP/异常终止。

## 2. 本轮语义改造

| 层 | 旧行为（上一轮） | 本轮行为 |
|----|------------------|----------|
| `sys_fork` | 父进程在返回前 `sti; hlt; cli` 等子进程进入 ZOMBIE | 填完快照/入队后立即 `return child_pid`，父子真正并发 |
| fork 子进程退出 | 走 `user_exit_to_kernel()` 或 `fork_return_to_parent()`，会释放父进程用户槽/跨核恢复父上下文 | `sys_exit` 最前面的 fork 专用分支：打印退出码、按当前 pid 置 ZOMBIE、销毁子进程用户地址空间、切内核 CR3、让出 CPU；不碰父进程用户槽 |
| ZOMBIE 标记 | 按名字前缀 `"fo"` 找第一个匹配，多个 fork 子进程时会标错 | 按 per-CPU current pid 精确匹配；`process64_set_zombie` 只标当前核正在退出的进程 |
| `waitpid` 回收 | 父进程通常已同步等到 ZOMBIE，`waitpid` 立即回收 | `pid > 0` 且非 `WNOHANG` 时循环阻塞；只有 `state==ZOMBIE && running_on<0` 才回收槽位 |
| 子进程地址空间 | 退出路径不清理自己的 PML4/私有页 | 新增 `uaspace_fork_destroy()`：释放子进程页表页与 COW 破页后的私有帧，带 `UA_COW` 的父进程共享帧跳过不释放 |
| 父/子 CR3 | 依赖运行时全局 `current_user_proc` | 在进程槽的 `context.cr3` 与 `page_table` 记录 fork 父子各自 PML4，调度器切回时恢复正确地址空间 |

## 3. 卡点定位与修复

第一版把 `sys_fork` 的同步等待删掉后，父进程在 `waitpid` 循环里卡死。串口停在：

```text
PARENT: fork returned pid=4 w...
CHILD: ... exit(7)
[SYSCALL64] Process exited with code 7
[APSCHED] cpu=1 pid=1 sw=0
```

QEMU monitor 采样 BSP：

```text
RIP=0x15d910 (apic_hw_id 返回点)  RFL=...Z-P-  CPL=0  HLT=0
RSP=0x2946cb8  CR3=0x2951000（父进程用户地址空间）
```

`addr2line` 落在 `apic_hw_id`，不是 `hlt`；说明 BSP 仍在执行代码而非睡眠。临时探针确认：

- `process64_get_current_pid()` 在 AP 上返回 `4`，`process64_set_zombie` 标的是 fork 子进程，不是 idle。
- 父进程第一次 `waitpid` 扫描看到 `pid=4 state=2 running_on=1`，属于子进程仍在 AP 上运行，返回 `-11` 正确。
- 问题出在等待循环里的 `process64_schedule()`：BSP 把父进程切走后，父进程没有再被选回来，`WAITPID` 永远不会返回。
- 改为父核保持当前上下文、只用 `pause` 轮询；AP 上的子进程独立退出并把 `running_on` 清成 `-1`，父核下一轮扫描即可回收。

最终 `sys_waitpid` 跨核路径：

```c
while ((ret = process64_waitpid(pid, &kstatus)) == -11) {
    __asm__ volatile("pause" ::: "memory");
}
```

这不是睡眠阻塞，而是**父核保留轮询**；在 `-smp 2` 下父核与 AP 子进程真正并行，且不会像调度让出那样丢父进程。代价是子进程运行期间父核空转，睡眠等待队列仍是后续工作。

## 4. 取证方式与构建

```bash
make -C user -j8
# 取证镜像临时把 shell64.c 的 autostart_selftest 置 1，提交版已恢复 0
make -C kernel/arch/x86_64 -j8
source tools/regress/env.sh
HEPU_EV=/tmp/sec02-async-ev HEPU_IMG=/tmp/sec02-async-ev/hepu.img \
  python3 tools/build_uefi_dual.py
source tools/regress/lib_qemu.sh
IMG=/tmp/sec02-async-ev/hepu.img q_start /tmp/sec02-async-ev/final-run1.log ps2
# monitor socket: sendkey 3 → 等 1s → sendkey ret，选择 UEFI 菜单第 3 项（64 位）
```

`serial-run1.log`、`serial-run2.log` 是两次独立启动的完整串口。`build64-evidence.log` 是取证镜像构建，`build64-final.log` 是恢复 `autostart_selftest=0` 后的最终构建；两者仅差该常量。`image-build.log`、`image-build-final.log` 分别是对应镜像打包日志。

最终默认镜像另行启动一次：`serial-final-default-boot.log` 显示 64 位内核进入 `HepuOS 64-bit Shell v1.0`（第 445 行附近），日志中 `[AUTOSTART]` 计数为 0，说明提交版没有自动跑自测程序。

## 5. 门禁

`bash tools/gate.sh` 覆盖 32/64 位构建、VFS 跨启动、带盘 p3-security 2/2/0、kunit 连续 3 次。结果见 `gate.log`；本轮结论为 `GATE: PASS`。

## 6. 验收边界（不得写成已全部完成）

1. **跨核阻塞等待是轮询，不是睡眠**：父核在子进程运行期间空转，且保持 syscall 入口的关中断状态（BSP 定时 tick 暂停），没有进程阻塞队列、唤醒 IPI、优先级继承。
2. **单核阻塞路径未验证**：当前门禁与取证都是 `-smp 2`；`-smp 1` 下父进程若纯轮询，子进程没有机会运行，必须另做 yield/等待队列。
3. **只覆盖 `pid > 0` 且非 `WNOHANG` 的等待**：`pid == -1`/`pid == 0` 等待任意子进程未实现。
4. **fork 子进程仍无独立 `user_process_t` 槽**：它借用父进程的 `current_user_proc` 运行；本轮通过 fork 专用退出路径跳过父槽清理，这不是完整 POSIX 进程模型。
5. **COW 引用计数边界**：`uaspace_fork_destroy()` 跳过带 `UA_COW` 的共享帧，不做 `cow_unref`；父进程先退出、多个子进程共享页的引用计数场景未验证。
6. **AP 用户态覆盖有限**：只验证 fork 子进程的 `getpid` / `printf` / `sleep`（用户态忙等）/ `write` / `exit` 与 COW `#PF`；AP 上普通程序长期运行、其它 syscall 批量回归未做。
7. **QEMU 非真机**：`-smp 2` QEMU 通过不等于真机 SMP、APIC 中断路由、长时间负载通过。
8. **未做压力/竞态长跑**：两次独立启动的最小闭环，尚无反复 fork、长时间 AP 调度压力。
9. **clone 跨核**未纳入；clone 共享页表边界仍归 SEC-02/SB-25 后续。
10. **fork 子进程识别依赖快照槽**：`sys_exit` 以 `g_fork_snaps` 的 `child_pml4/parent_kstack` 判定；子进程被异常杀死（未走 `sys_exit`）后槽位复用时的快照清理未验证。

## 7. 代码落点

- `kernel/arch/x86_64/syscall64_full.c`：`sys_fork` 立即返回、fork 子进程专用 `sys_exit` 分支、阻塞 `sys_waitpid`、`fork_snap_t.parent_detached`
- `kernel/arch/x86_64/process64_full.c`：精确 pid ZOMBIE、`running_on` 回收保护、`process64_set_context_cr3`、`process64_set_page_table`、`process64_fork_exit_to_scheduler`
- `kernel/arch/x86_64/user_aspace64.c`：`uaspace_fork_destroy`
- `user/forktest.c`：父进程并发打印、子进程 500ms 延迟后写 COW 并 `exit(7)`、父进程 `waitpid` 解除阻塞打印
- `kernel/arch/x86_64/shell64.c`：取证时临时 `autostart_selftest=1`，提交版恢复 `0`

## 8. 与上一轮证据的关系

上一轮 `docs/status/sec02-crosscore-fork-2026-11-30/` 记录的是**同步 fork 最小闭环**：父进程在 `sys_fork` 返回前等子进程 ZOMBIE。本目录是其后续语义收口，旧 README §4.1 的“不是完整 POSIX 并发 fork、阻塞 waitpid 待后续”边界由本轮补齐为 **QEMU 双核并发 fork + 阻塞 waitpid**；其余边界仍按本文 §6 生效。
