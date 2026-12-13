# M0 / GATE-FLAKE-01：SMP2 串口与线程抖动收口（2026-12-13）

## 结论

同一份最终源码构建的 `hepu64_gate_final3.img`（268435456 B，
`sha256:37549dc3535854dc63cdbfd3f7c30bec6867b26f47ef5accd9dee72e67e47571`）
连续 10 次 `tools/gate64.sh` 全 PASS。每一轮的串口都同时包含：

- `GATE64-SHELL smp=1: PASS`
- `GATE64-SHELL smp=2: PASS`
- `GATE64-DESKTOP smp=2: PASS`
- `PARENT: child pid=`（forktest 父进程行完整）
- `[CSTRESS] RESULT: PASS`（父子各 6 条 clone 线程，`sum=120000`）

汇总见 `runs.tsv`；第 10 轮完整串口见 `serial-run10.txt`。

## 失败形态与根因

### 1. shell 提示符被 residentd tick 逐字符插入

`hepu@os:[R~$ ESIDENT]` 让 `gate64.py` 的 `kcmd()` 认不出提示符，重复投递
命令并超时。根因是用户态 stdout 镜像走 `syscall_serial_out` 逐字符直写
COM1，不拿内核 `vga_puts` 的 `print_lock`；residentd 的 tick 可以在提示符
字符之间插入。

修复：`syscall64_full.c` 新增 `console_write_user_buf()`，用户态 `write(1/2)`
和 `writev` 的 VGA/COM1 镜像与内核共用 `print_lock`，按 256B 分段持锁。

### 2. `vga_printf` 与 `[MEMPRESS]` 行不是整条原子

`vga_printf` 原先每个 token 各调一次 `vga_puts`；`mem_pressure_tick()` 也用
多次 `vga_puts`/`vga_put_hex` 拼一行。另一颗核可以在 token 之间插入用户
输出，实测出现 `[MEMPRESS] level=P0x0` 和
`PARENT: child [MEMPRESS] ...\npid=5`，把 forktest 的断言行撕开。

修复：`vga_printf` 整条持 `print_lock`，内部改用 `vga_puts_nolock()`；
`[MEMPRESS]` 两行改为单次 `vga_printf`（新增 `%llx`）。

### 3. `thread_exit` 重定向标志是全局单值（SMP2 竞态）

`g_thr_redirect_flag` 原为全局 int。CPU A 的线程置位后，CPU B 的任意
syscall 返回会先看到并消费它，把 B 的返回帧改写成 A 的目标线程；
A 自己的 `thread_exit` 则普通返回，落进 `clone_stress` 的兜底路径。
这是 `[CSTRESS] thread_exit returned` 间歇复现的主因。

修复：标志改为 per-CPU `GS:0x30`（`percpu_data_t.thread_redirect`），
`entry_64.S` 读写本核槽，`uthread_exit_current()` 通过
`syscall64_thread_redirect_slot_ptr()` 置位。旧的全局符号已删除。

### 4. 主线程槽没有真实 `rip/rsp`，按 RSP 认线程会认错

fork 子进程/exec 主线程原先用 `uthread_bind_main()` 登记空上下文
（`rip=0, rsp=0`）。SMP2 下进程换核后的第一次 tick 按用户 RSP 找当前
线程时，会把主线程误认成某条 clone 线程，把 clone 的返回帧写进主线程槽，
最终落到 `sleep()` 的栈外写（`CR2=0x6D000008`）。

修复：新增 `uthread_bind_main_ctx()`；fork 用
`syscall64_pcpu_ret_rip()` + `parent->rsp`，exec 用 `entry_vaddr` +
`USER_INIT_RSP`；`uthread_timer_tick()` / `uthread_exit_current()` 先用
`ut_sync_current()` 按用户 RSP 对齐当前线程槽。

### 5. 用户 `printf` 逐 token write，门禁断言仍可能被拆开

内核调试行即使整行原子，也能插进用户 `printf` 的两次 write 之间。
`ulib.h` 的 `printf()` 改为先拼进 256B 本地缓冲、再一次 `write`；
同时给 `forktest/clone_stress/shell/resident` 补上 `ulib.h` 依赖，
避免改共享头后门禁仍跑旧 ELF。

## 验证

```bash
HEPU_GATE_IMG=/tmp/hepu64_gate_final3.img \
HEPU_GATE_BUILD=/tmp/hepu64_gate_final3_build \
HEPU_GATE_RUNDIR=/tmp/hepu64_gate_final3_runs/1 \
bash tools/gate64.sh
# 之后 9 轮 HEPU_GATE_SKIP_BUILD=1，RUNDIR 换 2..10
```

| 轮次 | `GATE64` | `PARENT: child pid=` | `[CSTRESS] RESULT: PASS` |
|---|---|---|---|
| 1–10 | PASS | 10/10 | 10/10 |

同一提交另跑 `tools/gate.sh` 全量：32 位构建、64 位构建、VFS 跨启动、
p3-security 2/2/0、KUnit 3/3、gate64、布局审计与 612 单元格矩阵全部 PASS。

## 边界

- 本轮是 QEMU/TCG 的 64 位 `gate64.sh` 基线，**不是 KVM/裸机真机基线**；
  M0 的“KVM/真机”仍未跑。
- `0.69.3` 正式发布门禁（Legacy 10 轮 + UEFI 3 轮）仍未跑，属于 R0。
- `ut_sync_current()` 仍按用户 RSP 近邻（64KB 阈值）识别线程；clone 栈
  间隔 128KB 的测试形态下 10/10 通过，但更深的用户栈或自定义栈布局仍需
  改为更硬的线程标识（内核栈/owner 游标）。
- 10 轮覆盖的是同一镜像的 `gate64.sh`（UP shell + SMP2 shell + SMP2 desktop），
  不含 32 位 `tools/gate.sh` 全量回归。
