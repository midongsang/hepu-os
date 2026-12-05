# OPEN-06 用户态返回现场按核拆分（2026-12-06）

## 结论

64 位内核的用户态返回现场已从全局单例拆成每 CPU 槽。SMP2 下 AP 常驻用户进程（`/bin/resident.elf`）与 BSP 桌面拉起的用户态 `logd` 可以同时处于用户态：`logd` 以 PID 101 在 BSP 执行、写完 16 条事件后正常退出，AP 的 `resident` 继续输出 `tick 6..14`。这是第一次在同一内核里同时验证两个用户态上下文，而不是“先退出一个再进另一个”。

## 改动

- `kernel/arch/x86_64/user_process.c`
  - `g_current_user_proc[16]`、`g_user_saved_rsp[16]`、`g_user_saved_cr3[16]`、`g_user_in_user_mode[16]`。
  - 新增 `user_cpu_index()`、`user_process_in_user_mode()`、`user_process_current_saved_rsp()`、`user_process_current_saved_cr3()`、`user_process_restore_return_ctx()`。
  - `uproc_exec_stack[16][16384]`、`s_uproc_last_pid[16]`；`uproc_exec_impl()` 用本核槽与私有栈。
  - `user_process_switch_impl(pid, saved_rsp)` 不再自己保存 `%rsp`，由固定栈帧 wrapper 传入。
- `kernel/arch/x86_64/user_switch.S`
  - 新增 `user_process_switch` 汇编 wrapper：固定 `push r12/rbp/rbx` + `sub $0x30`，把 `%rsp` 作为第二参数传给 C impl。
  - `user_return_trampoline` 先调 `user_process_current_saved_rsp()` 取本核返回栈，再恢复并调用 `user_return_cleanup()`；epilogue 与 wrapper 严格对应。
- `kernel/arch/x86_64/lib64.c`、`syscall64_full.c`、`process64_full.c`
  - IRQ kill、APIC force-exit、用户态异常、`sys_execve`、process64 调度前检查全部改用本核 helper。

## 踩到的真实回归

第一次按核拆分后，启动 autorun 的 `hello.elf` 退出时 invalid opcode：

```text
[USER64] Returned to kernel from user mode
[EXCEPTION] vector=0x6 error=0x0 rip=0x1C94DB
```

`0x1C94DB` 落在 `.rodata`（`argv_probe.0=0x1c9520`），即 `ret` 跳进了数据。根因不是 CPU 槽取错，而是 `user_process_switch` 的 C 编译器 prologue 已经变成 5 个 push（`r14/r13/r12/rbp/rbx`）+ `sub $0x30`，而旧 trampoline 只按 3 个 push 弹栈，返回地址错位。改成汇编固定栈帧 wrapper 后，hello 退出正常，后续 SMP2 并发验证才成立。

## 实测

SMP2，`/tmp/dualuser1/resident-desktop.txt`：

```text
[DESKTOP64] Desktop running with mouse support
[LOGD] spawn /bin/logd.elf
[USER64] exec: /bin/logd.elf
[USER64] Created ELF user process /bin/logd.elf (PID=101, entry=0x0000000040000350)
[USER64] Switching to user process /bin/logd.elf (CR3=0x0000000003ACF000)
[LOGD] consumed=16 wrote=/var/log/hepu/2026-12-06.log bytes=1322 last_seq=16
[USER64] Returned to kernel from user mode
[UPROC] exec path=/bin/logd.elf rc=101
[RESIDENT] tick 6
[RESIDENT] tick 8
[RESIDENT] tick 10
[RESIDENT] tick 12
[RESIDENT] tick 14
```

`resident` 启动段见 `raw/resident-start-smp2.txt`；SMP1 仍明确拒绝 `[RESIDENT] refused: single CPU (no AP)`，shell 存活，见 `raw/resident-refused-smp1.txt`。

## 回归

- `bash tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`，KUnit 48/48。
- `bash tools/gate_p15.sh`：`P15: PASS (cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck)`。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 证据 raw：`gate64.txt`、`gate-p15.txt`、`build32.txt`、`check-docs.txt`、`percpu-build.txt`。

镜像构建后 64 位内核 bin 为 1,344,088 字节，仍小于 64 位内核分区上限 1,376,256 字节（42×32KB），但余量只有约 32KB；继续加内核静态数据前需要复核该上限。

## 边界

- 只验证了 2 个 CPU；数组上限 16，未做 >2 CPU 压力。
- `g_user_saved_rip` 仍是全局单值，始终指向同一个 trampoline，未按核拆分。
- `uproc_exec_stack` 为 16×16KB（256KB BSS），未按在线 CPU 动态分配。
- 跨核 kill 仍按当前 CPU 的 `current_user_proc` 判断，没有 owner CPU 字段和安全跨核终止模型。
- 未验证 fork/clone/信号；`resident` 仍是调试命令，不是服务；`logd` 是一次性 worker，不是常驻 daemon。
- 这次证明的是“两个用户态返回现场互不覆盖”，不是“服务监督能拉起/恢复真实 daemon”。
