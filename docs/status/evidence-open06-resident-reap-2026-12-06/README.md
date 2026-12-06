---
title: OPEN-06 residentd 孤儿 ZOMBIE 回收证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 孤儿 ZOMBIE 回收

## 结论

`residentd` 反复 start/stop 不再逐次消耗 process64 槽。`parent_pid=0` 的孤儿 ZOMBIE 由拥有该 PCB 的 CPU 在自己的调度/空闲路径回收，释放内核栈与残留 page_table；连续 40 轮 start/stop ×2 次均 PASS，最终还能正常再启动一次并停下，没有出现 `No free process slot`。

## 机制

- `process64_set_zombie_current()` 对 `parent_pid==0` 的孤儿先置 `running_on=-2`，表示仍在退出/切走路径上；调度器真正切走后改成 `-1`，避免另一条路径提前释放仍在使用的内核栈。
- 新增 `proc_reap_orphans_locked()`：只回收 `state=ZOMBIE`、`parent_pid=0`、`running_on=-1`、`cpu_id==当前核` 且不是本核 current/idle 的槽；释放 `page_table` 和 `stack`（16 页/64KB）后置 `UNUSED`。
- `process64_schedule()` 入口和 BSP 的 `services_monitor_poll()` 空闲路径调用回收；`process64_reap_orphans()` 是 64 位公开入口。AP 定时器每个 tick 会进 `process64_schedule()`，所以 AP 上的 residentd 僵尸在切回 idle 后下一 tick 回收。
- 跨核安全边界：回收函数只处理 `cpu_id` 等于当前 CPU 的槽；BSP 不会释放 AP 正在使用的栈。
- 32 位没有 process64，`services_monitor_poll()` 里的调用用 `HEPU_KERNEL_64` 守卫。

## 实测

`stress` 探针先停掉 late boot 自动拉起的 residentd，再做 40 轮：

```text
stress: 10/40 cycles
stress: 20/40 cycles
stress: 30/40 cycles
stress: 40/40 cycles
RESIDENT-SERVICE: PASS (40 start/stop cycles, no slot exhaustion)
```

两轮 `stress-run1`、`stress-run2` 都 PASS；每轮 40 次 start + 最后一次补启动，residentd 内核线程 pid 从 5 递增到 45，超过 32 个 process64 槽仍未耗尽。`No free process slot` 出现次数为 0。结束后 `ps` 只剩 `idle1/kbeat/khouse/kstat`，没有残留 `residentd`。

回归：

- `--mode autostart --smp 2`：PASS。
- `--mode lifecycle --smp 2`：PASS。
- `--mode recover --smp 2`：PASS。
- `--mode desktop --smp 2`：PASS。
- `--mode refuse --smp 1`：PASS（`code=-3`，shell 存活）。
- `bash tools/gate64.sh`：UP/SMP2 shell + SMP2 desktop 全 PASS。
- `bash tools/gate_p15.sh`：PASS。
- 32 位 `make -j4`：exit 0。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,346,968 字节 / 分区上限 1,376,256 字节，余量 29,288 字节。

说明：第一次 `gate64` 复跑时 `/tmp/hepu64_gate_run` 还留着上一轮 serial socket，desktop 阶段停在 `[DESKTOP64] Desktop running...` 标记前；清掉该目录后同一代码完整 PASS。失败日志保留在 `raw/gate64-first-stale.log`，最终通过日志是 `raw/gate64.txt`。

## 明确边界

- 只回收 `parent_pid=0` 的孤儿；fork 子进程僵尸仍由父进程 `waitpid` 回收，未改其语义。
- 回收要求 `running_on=-1` 且同核，仍保留“线程退出路径不能提前释放栈”的约束；没有覆盖进程在用户态崩溃且 page_table 仍被 CR3 使用的极端情况。
- 只验证 2 CPU；>2 CPU、跨核迁移后的孤儿回收未压测。
- `residentd` 仍是 ticker，不是业务数据链路。
- 40 轮 start/stop 不覆盖真实 OOM、swap 压力或用户态 fork/clone/信号。

## 证据文件

`raw/`：

- `stress-run1/`、`stress-run2/`：`serial.txt`、`stress-ps.txt`、`service-list*.txt`、`qemu.log`
- `autostart/`、`lifecycle/`、`recover/`、`desktop/`、`refuse/`
- `gate64.txt`（最终 PASS）、`gate64-first-stale.log`（残留目录导致的首次失败）
- `gate-p15.txt`、`build32.txt`、`build64-size.txt`、`check-docs.txt`、`summary.txt`

## 代码位置

- `kernel/arch/x86_64/process64_full.c`：`proc_reap_orphans_locked()`、`process64_reap_orphans()`、`process64_schedule()` 入口调用、`process64_set_zombie_current()` 的 `-2` 退出标记。
- `kernel/arch/x86_64/process64.h`：`process64_reap_orphans()` 声明。
- `kernel/sched/services.c`：BSP `services_monitor_poll()` 空闲路径调用（64 位守卫）。
- `tools/regress/resident_service_probe.py`：`stress` 模式，默认 40 轮，`RESIDENT_STRESS_CYCLES` 可覆盖。
