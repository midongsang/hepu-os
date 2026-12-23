---
title: "C1 状态：64 位 futex 按线程阻塞（2026-12-23）"
status: active
updated: 2026-12-23
owner: kernel
---

# C1 状态：64 位 futex 按线程阻塞（2026-12-23）

> 依据：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **C1**。
> 目标：把 64 位 `sys_futex` 从进程级 `blocked` 伪唤醒改为按 `uthread` 真正阻塞/让出，支持 `FUTEX_WAIT`/`FUTEX_WAIT_BITSET` 超时、`FUTEX_WAKE`/`FUTEX_WAKE_BITSET`、clear_tid 唤醒，并新增可复现的 64 位 `futex_stress` 探针。

## 结论

**C1 完成。** 64 位 futex 已按线程阻塞；`m1_futex_stress.elf` 在主机、QEMU SMP1、QEMU SMP2 均为 `RESULT: PASS`（`counter=400000 cond=2 rel=100ms abs=120ms cv=200ms gate=104ms`），`gate64.sh`（shell UP/SMP2 + desktop SMP2 + H0-GATE h4）与 G3 桌面/Xash 回归（12/12，417.6s）均 PASS：

- **验收探针**：4 线程 × 100000 次 `pthread_mutex` 累计精确等于 400000；pthread 条件变量 wait/signal/broadcast、`pthread_cond_timedwait`（CLOCK_REALTIME 200ms）通过；直接 `FUTEX_WAIT` 相对 100ms 与 `FUTEX_WAIT_BITSET` 绝对 120ms 均返回 `ETIMEDOUT`；wait 线程阻塞 2s 不挡主线程 100ms 推进且 `FUTEX_WAKE` 真正唤醒（waiter 返回 0）；`WAIT_BITSET/WAKE_BITSET` 按掩码只唤醒匹配 waiter。
- **门禁**：`GATE64: PASS`（`GATE64-SHELL smp=1/smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`）、`H0-GATE: PASS (h4)`、`GATE_XASH: PASS`（12/12，`serial_hygiene` 0，`xash/session rc=0`）。
- **最终内核**：`1,389,888 B`，sha256 `08dad846ba899dac1e5ebcf63a0e207c30a327ae5fe326698bee6d241c0a9c71`；`check_boot_layout.py` 为 `1389888/1441792 bytes (96.40%), margin=51904`。`gate64` 的 `/tmp/hepu_c1.img` 与 G3 的 `hepu-g2-c1.img` 在 LBA1800 的内核切片均与最终内核逐字节一致。
- **顺带修复的真实缺陷**：`CLONE-CHILD-CLEARTID-01`（见第 2 节）——`sys_clone` 在只有 `CLONE_CHILD_CLEARTID` 时把 `child_tid` 写 0，抹掉 glibc `pthread_create` 刚写入的 `pd->tid`，导致 `pthread_join` 直接返回并复用仍在运行线程的栈。该缺陷在 C1 的 glibc pthread 压测中暴露，已修复并由同一探针与全量门禁验证。

## 1. 实现落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/uthread64.c` | `uthread_t` 新增 `futex_bitset`。新增 `ut_find_ready64()`、`ut_save_syscall64()`、`ut_restore_syscall64()`、`uthread_futex_wait_current64()`（设 `UT_BLOCKED`、保存 64 位 syscall 帧 GPR/RIP/RSP/FS_BASE/FX、选 READY 兄弟线程切换；无兄弟时 `sti;hlt;cli` 等唤醒/超时；返回 0=未跟踪、1=已切换、2=原地醒来）、`uthread_futex_wake_bitset()`（按 `futex_addr` + `futex_bitset` 匹配唤醒，清标志并令 waiter `rax=0`）。`uthread_futex_wake()` 改为 bitset 全 1 包装；`uthread_wake_expired()` 对 32/64 位统一写 `-110`（ETIMEDOUT）；32 位/信号量路径补 `futex_bitset` 初始化/清理。 |
| `kernel/arch/x86_64/syscall64_full.c` | 重写 `sys_futex()`：低 7 位命令 + `FUTEX_PRIVATE_FLAG`/`FUTEX_CLOCK_REALTIME` 标志校验，未知高位返回 `-ENOSYS`；对齐/`verify_user_read`/当前值检查（不匹配 `-EAGAIN`）；`FUTEX_WAIT` 相对超时、`FUTEX_WAIT_BITSET` 绝对超时（MONOTONIC 或带 `FUTEX_CLOCK_REALTIME` 时按 RTC 墙钟换算为 monotonic deadline），`val3==0` 返回 `-EINVAL`，已过期返回 `-ETIMEDOUT`；`FUTEX_WAKE`/`FUTEX_WAKE_BITSET` 调 `uthread_futex_wake_bitset()`；其余命令返回 `-ENOSYS`。新增饱和时间换算 `futex_parse_timeout()`。同时修复 `sys_clone` 的 `CLONE_CHILD_CLEARTID` 语义（第 2 节）。 |
| `user/apps/linux_m1/futex_stress.c` | 新增 C1 验收探针（见结论）；补 `pthread_join` 返回值检查；主机 `gcc -O2 -pthread -Wall -Wextra` 编译运行 PASS。 |
| `tools/build_m1_suite.sh` | 增加 `build_one futex_stress`。 |
| `tools/make_single_img64.sh` | 两处 M1 打包列表加入 `futex_stress`，镜像内路径 `/bin/m1_futex_stress.elf`。 |
| `tools/regress/gate64.py` | 在 `clone_stress` 后执行 `/bin/m1_futex_stress.elf`，要求 `[M1:futex] RESULT: PASS`，保存 `futex-stress-smpN.txt`。 |

## 2. 额外发现并修复的真实缺陷：`CLONE-CHILD-CLEARTID-01`

**现象**：C1 初版实现下，`m1_futex_stress.elf` 在 UP 实测崩溃或计数不相等（曾出现 `FAIL counter=0 expect=400000`，随后最终输出又打印 `counter=200000`）。串口 `[CLONE]` 显示 6 个线程全部创建后，后续 cond 线程 `0x3F8/0x3F9` 的栈地址与仍在运行的 `0x3F7/0x3F6` 完全相同（`0x6462DF00`/`0x6452CF00`）；主线程从未在 `pthread_join` 上 futex 等待，直接进入 `pthread_cond_wait`。

**根因**：`sys_clone()` 在 `(flags & CLONE_CHILD_CLEARTID) && child_tid` 且未置 `CLONE_CHILD_SETTID` 时，会往 `child_tid` 写 0。glibc 2.35 `pthread_create` 通过 clone3 传入的 `parent_tid` 与 `child_tid` 同指线程描述符的 `pd->tid`：内核先按 `CLONE_PARENT_SETTID` 写入 child tid，随后这段 `else if` 又把它清零。父线程 `pthread_join` 看到 `pd->tid == 0` 立即返回并回收线程栈到 glibc 栈缓存，紧接着创建的新线程复用该栈，覆盖仍在运行的旧线程栈。

**修复**：删除 `sys_clone()` 中 `CLONE_CHILD_CLEARTID` 的 clone 时清零分支；只在 `CLONE_CHILD_SETTID` 时写入 tid，`CLEARTID` 仍由 `uthread_set_clear_tid()` 在线程退出时清零并 futex 唤醒（Linux 语义）。修复后 `futex_stress` 的 `join` 全部返回 0、线程栈不再重叠；同探针补 `pthread_join` 返回值断言，防止该缺陷回归。该修复不改变 32 位 legacy 内核代码路径。

## 3. 诊断与门禁证据

证据目录：[evidence-c1-2026-12-23](evidence-c1-2026-12-23/)。

- `summary-c1.json`：C1 汇总（内核哈希、探针结果、额外修复、门禁结果）。
- `futex-stress-smp1.txt`、`futex-stress-smp2.txt`：`gate64.py --mode shell --smp 1/2` 中 `m1_futex_stress.elf` 完整输出，均含 `[M1:futex] counter=400000 cond=2 rel=100ms abs=120ms cv=200ms gate=104ms` 与 `[M1:futex] RESULT: PASS`。
- `gate64_c1.log`、`summary-h0-gate64.json`、`h0_rsa.txt`：`HEPU_GATE_SKIP_BUILD=1 HEPU_GATE_IMG=/tmp/hepu_c1.img HEPU_GATE_RUNDIR=/tmp/hepu_c1_gate64 HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h4 bash tools/gate64.sh` 输出（shell UP/SMP2、desktop SMP2、`H0-GATE: PASS (h4)`）。
- `serial-shell-up.txt`、`serial-shell-smp2.txt`：两次 shell 门禁完整串口。
- `summary-g3.json`、`report-g3.txt`、`serial-g3.log`、`g3_de_dust_select_team.png`、`g3_spawned_hud_viewmodel.png`、`g3_keyboard_slot3.png`、`g3_desktop_restored.png`：最终内核注入 G3 测试镜像 `hepu-g2-c1.img` 后的桌面 → CS 1.6 de_dust 选队/生成/HUD/键鼠/退出/桌面恢复回归，`GATE_XASH: PASS (total 417.6s)`，`serial_hygiene` 零禁词，`xash_clean_exit rc=0`。
- `build_info.txt`：最终内核大小/sha256、boot-layout、两套测试镜像 LBA1800 内核切片哈希一致性。

## 4. 回归结果

| 门禁 | 结果 | 证据 |
|---|---|---|
| 主机 `futex_stress` | PASS（`gcc -O2 -pthread -Wall -Wextra`） | `summary-c1.json`、`futex_stress.c` |
| `gate64.sh` shell UP | PASS（`m1_futex_stress` PASS，全部前序 M1 探针 PASS） | `futex-stress-smp1.txt`、`serial-shell-up.txt`、`gate64_c1.log` |
| `gate64.sh` shell SMP2 | PASS（`m1_futex_stress` PASS） | `futex-stress-smp2.txt`、`serial-shell-smp2.txt`、`gate64_c1.log` |
| `gate64.sh` desktop SMP2 | PASS | `gate64_c1.log` |
| H0/H4 安全钩子（最终内核） | PASS `H0-GATE: PASS (h4)`（7 项 RSA 符合预期，ring3/NX/W^X 成立） | `summary-h0-gate64.json`、`h0_rsa.txt`、`gate64_c1.log` |
| G3 桌面/Xash | PASS `GATE_XASH: PASS`（12/12，417.6s，`serial_hygiene` 0，`xash_clean_exit rc=0`） | `summary-g3.json`、`report-g3.txt`、`serial-g3.log`、4 张截图 |

## 5. 边界与下一步

1. **64 位 futex 命令范围**：本次实现并验证 `FUTEX_WAIT`、`FUTEX_WAIT_BITSET`（含 `FUTEX_CLOCK_REALTIME`）、`FUTEX_WAKE`、`FUTEX_WAKE_BITSET` 与 `clear_tid` 唤醒；`FUTEX_REQUEUE`/`FUTEX_CMP_REQUEUE`/`FUTEX_WAKE_OP`/PI/`set_robust_list` 仍未实现（返回 `ENOSYS`），已登记 `OPEN-FUTEX-01`。glibc 常规 mutex/condvar/join 路径不依赖这些命令，故 C1 验收不阻塞。
2. **32 位 compat futex 边界**：32 位 `int80` 路径继续使用原有 `uthread_futex_wait_current32` 阻塞实现；其 `WAIT_BITSET` 仍忽略 `FUTEX_CLOCK_REALTIME` 墙钟绝对时间、`WAKE_BITSET` 未按 `val3` 做位掩码过滤，已登记 `OPEN-FUTEX-02`，不混入本轮 64 位改动。
3. **调度核边界**：C1 只解决“按线程阻塞/唤醒”，同 owner 线程仍只在一颗核上协作轮转（C2 才做跨核并行）；本次 SMP2 门禁验证的是两核调度下 futex 阻塞/唤醒正确性，不宣称用户线程已经并行跑两核。
4. **后续顺序**：C1 收口后主线进入 **C2 多核用户线程 spike**（1 天，先验证两自旋用户线程能否分跑两 vCPU、跨核共享 PML4 的 TLB/锁前提，再决定是否投入跨核实现）；安全轨道 H2b（P1）并行，详见 [CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 与 [ROADMAP.md](../planning/ROADMAP.md)。

## 6. 关联文档

- [CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)
- [ROADMAP.md](../planning/ROADMAP.md)
- [OPEN_BUGS.md](OPEN_BUGS.md)
- [H4_RSA_TLS_STRICT_2026-12-23.md](H4_RSA_TLS_STRICT_2026-12-23.md)
- [H3_NX_WX_GATE_2026-12-23.md](H3_NX_WX_GATE_2026-12-23.md)