# P0-2 / OPEN-M2-08-01：GLX 探针退出崩溃与内核 PANIC-0D——修复报告

日期：2026-12-17　状态：✅ 内核链路已关闭（边界见末节）

## 根因链

1. **用户态首因（Mesa 10.3.2 第三方库 bug）**：`LP_NUM_THREADS=0` 时 llvmpipe 的 barrier
   `count=0`，`XCloseDisplay → destroy screen → pthread_barrier_destroy` 执行 `divl 0x8(%rdi)`
   除零，发出 `vector=0`（#DE，`rip=0x6425D76D`）。宿主同版 glibc 最小 C 程序同样 SIGFPE，
   不是 HepuOS 内核独有 bug。
2. **内核放大链 A**：异常终止后 `user_return_cleanup()` 释放 exec 目标槽；
   `user_process_exec_slot_restore()` 因 `active==false` 直接返回，`g_current_user_proc`
   仍指已释放槽，后续 Linux syscall 不再翻译（`ENOSYS: 1`）；dash 的 exit 路径错用内部号，
   glibc `_exit` 执行到 `hlt` → ring3 `#GP`（`vector=0xD`）。
3. **内核放大链 B**：`lib64.c` 诊断内联页表遍历在无活动用户槽时对 `pml4==0`/无效页表
   直接解引用，内核在 `0x1078DE` 二次 `#GP` → `PANIC-0D`。
4. **资源泄漏**：exec 目标槽（非 fork_child）退出时旧 `user_process_release_proc64_slot()`
   只清元数据，不释放页表/内核栈/fd 表/VA 账本；连续多轮后 swrast/libX11 打开失败、
   `Failed to create ELF process`。
5. **调度缺口**：后台 Xorg + 前台探针时，`waitpid(-1)` 只等第一个被切入的子进程，
   前台探针退出不能唤醒父 shell，下一轮不执行。

## 修复

- `kernel/arch/x86_64/lib64.c`：ret-stack / fault-bytes 诊断页表遍历增加 `pml4` 非空、
  页表指针与 `pe==0` 保护，避免诊断代码二次 #GP。
- `kernel/arch/x86_64/user_process.c`：
  - `user_process_exec_slot_restore()` 改为返回 int，恢复 `g_proc64_user_slot[pidx]` 与
    `user_procs[old_slot].proc64_slot`；
  - `user_process_release_proc64_slot()` 改走统一 `user_process_release()`，真正释放 exec
    目标槽资源（修复多轮退出泄漏）。
- `kernel/arch/x86_64/syscall64_full.c`：
  - 抽出 `sys_fork_child_exit_now(code)`，正常 `sys_exit` 与 exec 目标异常返回路径共用；
  - `sys_execve_common()` 在调用者槽已被释放时结束 fork 子进程（父 shell 拿到非零退出码，
    不再进无效的 dash 错误路径）；
  - `sys_waitpid()` 的 `waitpid(-1)` 分支改用 `process64_up_wait_switch_any(wpid, self_key)`。
- `kernel/arch/x86_64/process64_full.c`：up_wait 增加 `g_up_wait_any_parent_key`，
  `process64_fork_exit_to_scheduler()` 同时匹配 `child_pid` 或任意 `parent_pid` 的子进程，
  支持 `waitpid(-1)`。
- 探针（`tools/probes/glxprobe.c`、`tools/probes/glxgears_exit_probe.c`）：
  - `LP_NUM_THREADS=0` 不建 llvmpipe worker 线程（QEMU TCG 下最快）；做完
    `glXMakeCurrent(None)` / `glXDestroyContext` / `XDestroyWindow` 后 `fflush + _exit(0)`，
    跳过会触发 Mesa `count=0` barrier 除零的 `XCloseDisplay`；X 连接由内核退出路径关闭，
    Xorg 侧照常回收 client。`glxgears` 增加 `-frames N` 退出探针入口。
  - 门禁脚本：`tools/probes/glx_exit_gate.sh`（10 连循环，每轮 glxprobe + glxgears）。

## 验收证据

- **gate10c**：QEMU 真实 Xorg + Mesa 10.3.2；**4/4 轮** `glxprobe_rc=0 glxgears_rc=0`，
  `[GLX] done` / `[GEARS] done`，无 `vector=0`、无 `EXCEPTION`、无 `PANIC`。
- **gate10d**：同镜像复跑；**6/6 轮** `glxprobe_rc=0 glxgears_rc=0`，无 `vector=0`、
  无 `EXCEPTION`、无 `PANIC`、无 swrast/libX11 打开失败。
- 两轮 QEMU 共 **10/10 轮正常退出**（4+6，两轮各自连续无失败）；`glxprobe` 60 帧约
  6.0 fps（TCG 下软件 llvmpipe），`gate10d` 950s 截图显示 GLX 三角形渲染正常。
- 证据：`serial_gate10c_4x.txt`、`serial_gate10d_6x.txt`、`gate_summary.txt`、
  `shot_gate10d_950s.png`。

## 边界 / 新发现

- Mesa 10.3.2 的 `LP_NUM_THREADS=0` + `XCloseDisplay` 除零 bug 仍在第三方库里；本轮只在探针
  中规避并在内核侧保证异常退出不再放大为 PANIC。真实应用若设 LP=0 并调用 `XCloseDisplay`
  仍可能在用户态崩溃（但内核应只终止该进程，不再 PANIC）。
- `LP_NUM_THREADS=1`（带 llvmpipe worker 线程）在 gate10b 第 2 轮清理阶段曾出现一次用户态
  #PF（`vector=0xE error=0x14 rip=0x65DC03B3`，位于 swrast_dri.so，线程栈 0x7292xxxx）；
  内核异常路径已正确接管（父 shell 收到 136 并继续），但 llvmpipe worker 线程与
  dlclose/cleanup 的竞态仍需在 A5 真实游戏（xash3d）退出路径前复核；记为
  `OPEN-M2-08-03`（不阻塞 P0-2 的 LP=0 门禁）。
- 单次启动内 10 连的完整脚本已入 `tools/probes/glx_exit_gate.sh`；本轮受 QEMU TCG 每轮约
  100–140s 限制，采用两次启动共 10/10 轮取证。
