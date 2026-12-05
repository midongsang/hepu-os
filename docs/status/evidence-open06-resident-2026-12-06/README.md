# OPEN-06 64 位常驻用户态调度可行性 spike（2026-12-06）

## 结论

最小路径成立：**AP 专属内核线程 + `hepu_exec` 一个永不退出的用户 ELF**，可以与 BSP 上的桌面主循环同时运行。

- SMP2：pre-desktop serial shell 执行 `resident` 后，`residentd` 内核线程（pid=4）落到 CPU1，`hepu_exec("/bin/resident.elf")` 创建用户进程 PID=100；shell 立即回到提示符。
- 用户 ELF 在 AP 上每秒打印 tick；随后 BSP 执行 `hepu gui`，桌面输出 `[DESKTOP64] Desktop running with mouse support`，`gui` 服务升级为 `healthy`，同时 AP 上 `[RESIDENT] tick 6/8/10/12/14` 持续输出。说明桌面事件循环与 AP 用户态常驻没有互相冻结。
- SMP1：`resident` 明确输出 `refused: single CPU (no AP)`，shell 仍可继续执行 `echo`。

这不是通用用户态调度器，只是证明“常驻 daemon 不必冻结桌面”的最小可行性。

## 实测关键输出

### SMP2 启动（`raw/resident-start-smp2.txt`）

```text
[PROC64] Created process: residentd (pid=4, prio=2)
[RESIDENT] spawn pid=0x4 cpu=0x1
[RESIDENT] launching user ELF on AP
[USER64] exec: /bin/resident.elf
[USER64] Created ELF user process /bin/resident.elf (PID=100, entry=0x40000000)
[UPROC] pid=100 slot=0 active=1
[RESIDENT] start
```

### SMP2 桌面共存（`raw/resident-desktop-smp2.txt`）

```text
[DESKTOP64] Desktop running with mouse support
[SERVICES] gui active healthy
...
[RESIDENT] tick 6
[RESIDENT] tick 8
[RESIDENT] tick 10
[RESIDENT] tick 12
[RESIDENT] tick 14
```

### SMP1 边界（`raw/resident-refused-smp1.txt`）

```text
[RESIDENT] refused: single CPU (no AP)
```

## 实现

- `kernel/arch/x86_64/process64_full.c`
  - `residentd_entry()`：AP 线程入口，调用 `hepu_exec("/bin/resident.elf", 1, argv)`。
  - `resident64_spawn()`：要求 `process64_ap_sched_ready()`、`smp_get_cpu_count() >= 2`、存在在线 AP；用 `process64_create_suspended("residentd", ...)` 建线程，`process64_set_parent_pid(pid, 0)` 防止 `process64_enqueue_pid` 把亲和性改回发起核，`process64_set_affinity(pid, ap)` 后显式入队。
- `kernel/arch/x86_64/shell64.c`：`resident` 调试命令，单核/AP 未就绪明确拒绝。
- `user/apps/resident/resident.c`：64 位裸 syscall 探针，启动打印 `[RESIDENT] start`，之后每 1 秒 sleep、每 2 秒打印 tick，不退出。
- `tools/regress/resident_sched_probe.py`：SMP2 启动/常驻/桌面共存断言；`--expect-refused` 覆盖 SMP1 拒绝路径。
- `tools/make_single_img64.sh`、`user/Makefile`：把 `resident.elf` 写入 `/bin`。

## 回归

- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`，见 `raw/gate64.txt`。
- `bash tools/gate_p15.sh`：`P15: PASS`，见 `raw/gate-p15.txt`。
- 32 位 `make -j4`：exit=0，见 `raw/build32.txt`。
- `python3 tools/check_docs.py`：`warns=0 errors=0`，见 `raw/check-docs.txt`。

## 边界（不能据此宣称 OPEN-06 关闭）

1. **只允许一个用户态上下文**：`g_current_user_proc`、`g_user_in_user_mode`、`g_user_saved_rip/rsp/cr3` 仍是全局单例；`uproc_exec_stack` 仍是单个 16KB 静态缓冲区。AP daemon 运行期间，BSP 不能再 `exec` 第二个用户程序，否则会踩同一份状态。桌面是内核循环，所以本次能共存。
2. **不是服务**：`resident` 是调试命令，没有服务注册、没有自动启动、没有 `restart_on_failure`、没有优雅停止；QEMU 结束时由外部终止。
3. **AP 线程被 `hepu_exec` 独占**：daemon 不退出，`residentd_entry` 不会返回；这不是通用的“每核运行队列 + 多用户进程”调度。
4. **未验证 fork/clone/信号/多进程**：只验证单 ELF 主线程循环；用户态 fork 子进程仍固定父核，跨核用户进程尚未设计。
5. **未验证真实 daemon 数据链路**：探针只打印 tick，没有 socket/file/service 职责。

## 下一步

先把单例用户态状态拆成每核/每进程（至少让 AP daemon 与 BSP 用户程序不共享 `g_current_user_proc` / exec 栈），再把 `resident` 收敛成真实 daemon（网络或日志），最后接服务注册、启动/停止与崩溃恢复。
