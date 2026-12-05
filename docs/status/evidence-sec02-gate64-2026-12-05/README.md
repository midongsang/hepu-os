# SEC-02 gate64 shell SMP2 回归证据（2026-12-05）

## 结论

`gate64` 完整三段门禁恢复通过：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

`fork_sig_test` 使用标准 `0x40000000` 链接，`user/Makefile` 无改动；SMP2 串口显示父子两段 `[FSIG] RESULT: PASS`。

## 症状与根因

症状：`gate64` 的 shell SMP2 在 `fork_sig_test`（偶发 `wait4_test`）超时；失败时子进程停在 fork 返回点 `0x40000115`，快照 `RIP/RSP/RFLAGS/CR3`、COW 代码页 PTE 与物理内容均正确。单步实验在目标 RIP 收到 `#DB`，`int3/ud2` 和强制改 RIP 也不产生用户异常。

收敛后的根因有三处：

1. **QEMU 6.2 TCG 的 sysret/iret 窗口**：子进程 `sysret` 到 fork 返回点后，第一条用户指令立即被定时器中断；该环境下中断返回的 `iret` 没有稳定回到用户态继续执行。把 `fork_sig` 临时链接到 `0x41000000` 可避开同 VA 的旧 TB 并执行到 `ud2`，证明代码页/COW/页表正确；最终标准 `0x40000000` 链接也能通过，说明修复不依赖改链接地址。
2. **SMP2 全局 syscall 返回快照竞争**：`g_syscall_ret_rip/rflags/kernel_rsp` 是单份全局值，另一个核的系统调用会覆盖它，`sys_fork` 可能拿错返回地址/内核栈构造子进程快照。
3. **direct wait 的 `gs:0x00` 残留**：上一次 direct wait 可能留下子进程栈顶，后续等待把合法父内核栈判成非法并返回 -1。

## 修复

- `entry_64.S`
  - syscall 入口把本核返回 RIP/RFLAGS/内核栈保存到 `%gs:0x18/0x20/0x28`。
  - syscall 返回前把保存的 RFLAGS.IF 置回，保证 fork 子进程首个 syscall 后恢复中断。
  - `fork_trampoline_64` 只在 hypervisor 下清除子进程初始 `R11.IF`；裸机保持 IF=1。
- `syscall64_simple.c`
  - `percpu_data_t` 新增 `syscall_ret_rip/syscall_ret_rflags/syscall_kernel_rsp` 三槽及 getter。
  - 新增 `g_fork_if0` 与 `fork_if0_required()`，用 CPUID.1:ECX[31] hypervisor 位（辅以 CPUID.0x40000000 vendor）检测 QEMU/KVM。
- `syscall64_full.c`
  - `sys_fork` 改用本核 per-CPU 返回值/内核栈构造子/父快照和 `parent_gprs`。
- `process64_full.c`
  - `process64_up_wait_switch` 在 kstack 校验失败时用当前 RSP 反推 64KB 对齐栈顶，修回 `%gs:0x00`。

## 边界

- IF=0 是 QEMU 6.2 TCG 的规避，只在检测到 hypervisor 时启用；裸机 fork 子进程仍以 IF=1 起步。
- 本项只关闭 gate64 shell SMP2 的 fork_sig/wait4 回归；SEC-02 的 clone 跨核共享页表、每核运行队列、迁移/负载均衡仍未闭环，仍按 `SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md` 推进。
- 证据来自 `tools/gate64.sh` 单次全量串行门禁；镜像 `/tmp/hepu64_gate.img`，运行目录 `/tmp/hepu64_gate_run_sec02_final/`。

## 文件

- `gate64.log`：gate64 三段门禁 stdout。
- `serial-shell-up.txt`：shell UP 全量串口。
- `serial-shell-smp2.txt`：shell SMP2 全量串口（含 `fork_sig`/`wait4`）。
- `serial-desktop-smp2.txt`：desktop SMP2 串口。
- `fork-sig-smp2.txt`：SMP2 `fork_sig_test` 单独段。
- `sha256.txt`：上述文件校验和。
