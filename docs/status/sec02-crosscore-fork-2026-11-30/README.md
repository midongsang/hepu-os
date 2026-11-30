# SEC-02 / SB-25 跨核 fork + waitpid 最小闭环

> **后续（2026-11-30）**：本目录记录的是同步 fork 最小闭环，父进程在 `sys_fork` 返回前等子进程 ZOMBIE。并发 fork + 阻塞 `waitpid` 已在 `../sec02-async-fork-2026-11-30/` 收口；本文 §4.1 的同步语义边界已作废，其余边界仍有效。

- 日期：2026-11-30
- 基线：`38b65b9 fix(p03): USB 生产挂载写读与卸载根盘回切`
- 提交：`80c94aa fix(sec02): 跨核 fork 子进程上 AP 并修复 waitpid 状态回写`
- CI：`https://github.com/midongsang/hepu-os/actions/runs/46444209626`（Build success）
- 范围：64 位内核，QEMU `-smp 2`，`/bin/forktest.elf`
- 结论：**QEMU 双核最小闭环 PASS；不是真机结论，也不是完整 POSIX 并发 fork**

## 1. 验收现象

两次独立启动（`serial-run1.log`、`serial-run2.log`）均出现：

```text
[APSCHED] cpu=1 pid=4
CHILD: my pid=1, g_shared before=1111
CHILD: wrote g_shared=2222, exiting
PARENT: waitpid returned pid=4, status=7
PARENT: child pid=4, g_shared=1111 (expect 1111, isolated)
FORK: OK - parent data untouched by child
WAITPID: OK - child exit code 7 received
```

`grep -c "STOP:" serial-run1.log serial-run2.log` 均为 `0`。

`[APSCHED] cpu=1 pid=4` 在切换到子进程之前打印，说明 pid=4 被 **AP（CPU1）** 选中并执行；串口紧随其后是子进程自己的 `CHILD` 输出与 COW `#PF` 恢复，不是父核代跑。

## 2. 本轮修复链

| 层 | 现象 | 修复 |
|----|------|------|
| AP 不调度 | 新 fork 子进程 READY，`running_count` 仍为 1，AP 门槛永不放开 | `smp_timer_tick()` 去掉 `running_count > 1`，只保留 `process64_ap_sched_ready()` |
| AP 不被唤醒 | AP 在 `hlt` 等下一个 tick | 就绪队列入队后 `kick_target_cpu()` 向目标核发 `IPI_MSG_RESCHEDULE` |
| 全 0 快照 | `process64_create()` 先入队/IPI，后填 `child_pml4/rip/rsp/rflags` | 改为 `process64_create_suspended()` → 填完整快照 → `parent_waiting=1` → `process64_enqueue_pid()` |
| BSP 偷子进程 | 兜底“工作窃取”只看 `running_on`，把 `cpu_id=1` 的子进程偷回 BSP | 兜底也加 `affinity_ok = cpu_id == cur_cpu || cpu_id == 0` |
| AP `sysretq` 双故障 | AP 的 `EFER.SCE=0`，且只有 BSP 写了 `STAR/LSTAR/SFMASK`；AP idle 的 `GS_BASE=0`，读 `%gs:0x10` 落空 | `syscall64_init_for_cpu()` 按核置 `EFER.SCE`、`STAR/LSTAR/CSTAR/SFMASK`；`fork_trampoline_64` / `fork_return_to_parent` 改调 `syscall64_fork_user_prepare()`，按核规范 `GS_BASE/KERNEL_GS_BASE` |
| AP tick 抢走刚 sysret 的子进程 | AP 每个 tick 无候选就回 idle，子进程还没输出就被切走 | 调度器在回 idle 前保护：当前进程 `RUNNING` 且非 idle 时直接返回 |
| 父进程过早返回 | `sys_fork` 中 `process64_yield()` 在用户态直接返回，父进程抢跑，`waitpid` 得 `EAGAIN` | 父进程在 `sys_fork` 返回前 `sti; hlt; cli` 等子进程进入 ZOMBIE；只查询不回收 |
| 跨核重复恢复父上下文 | 子进程在 AP 退出时把父上下文搬到 AP 恢复，BSP 上父进程也在跑 | `fork_snap_t.parent_waiting`（原 `busy`，仍在 `0xc8`，`sizeof==208`）标记父进程在等；子进程退出只置 ZOMBIE，不调用 `fork_return_to_parent` |
| `waitpid` status 丢失 | `copy_to_user` 预检发现 fork 后父栈页 COW 只读（PTE.W=0），拒绝写 status | 新增 `vmm64_cow_break()`；`copy_to_user` 写预检失败时按页破 COW 后重试，普通只读代码页仍拒绝 |

## 3. 取证方式与构建

QEMU：

```bash
source tools/regress/env.sh
HEPU_EV=/tmp/sec02-ev
HEPU_IMG="$HEPU_EV/build/hepu.img" python3 tools/build_uefi_dual.py
source tools/regress/lib_qemu.sh
IMG="$HEPU_EV/build/hepu.img" q_start /tmp/sec02-ev/ser34.log ps2
# 监控 socket 发送 sendkey 3 / ret，选择 UEFI 菜单第 3 项（64 位）
```

取证镜像为让串口自动跑 `/bin/forktest.elf`，构建时临时把 `shell64.c` 的 `autostart_selftest` 置 `1`；**提交版源码已恢复 `0`**，`build64-final.log` 是不带自启的最终构建。`build64-evidence.log` 是对应取证镜像的构建。两者代码差异只有该常量。

最终默认镜像另行启动验证：`serial-final-default-boot.log` 显示 64 位内核进入 `HepuOS 64-bit Shell v1.0`，日志中没有 `[AUTOSTART]`，`STOP` 计数为 0。

## 4. 验收边界（不得写成已全部完成）

1. **同步 fork 语义**：父进程在 `sys_fork` 返回前等子进程进入 ZOMBIE，不是完整 POSIX 并发 fork；阻塞 `waitpid`、父进程与子进程真正并行执行仍需后续设计。
2. **AP 用户态覆盖有限**：只验证 fork 子进程的 `getpid` / `write` / `exit` 与 COW `#PF`；AP 上普通用户程序长期运行、其它 syscall 批量回归未做。
3. **QEMU 非真机**：`-smp 2` QEMU 通过不等于真机 SMP、APIC 中断路由、长时间负载通过。
4. **未做压力/竞态长跑**：当前为两次独立启动的最小闭环，尚无 30 分钟级 AP 调度压力与反复 fork 回归。
5. **clone 跨核**未纳入本轮；clone 共享页表边界仍归 SEC-02/SB-25 后续。
6. 门禁 `gate.log`：`GATE: PASS`（32/64 构建、VFS 跨启动、带盘 p3-security 2/2/0、kunit 连续 3 次 ALL PASS）；门禁通过不等于上述边界已验证。

## 5. 代码落点

- `kernel/arch/x86_64/process64_full.c`：`kick_target_cpu`、归属过滤、AP 非 idle 调度证据、`process64_enqueue_pid`、`process64_pid_is_zombie`
- `kernel/arch/x86_64/smp.c`：AP 调度门槛移除
- `kernel/arch/x86_64/syscall64_simple.c`：`syscall64_fork_user_prepare`、每核 `EFER.SCE` / `STAR` / `LSTAR` / `CSTAR` / `SFMASK`
- `kernel/arch/x86_64/syscall64_full.c`：挂起创建 → 快照 → 入队、父等待、退出分流
- `kernel/arch/x86_64/entry_64.S`：fork trampoline / 父恢复路径的 GS、`cli`、栈对齐
- `kernel/arch/x86_64/vmm64.c`、`user_access64.c`：`vmm64_cow_break` 与 `copy_to_user` COW 写回
