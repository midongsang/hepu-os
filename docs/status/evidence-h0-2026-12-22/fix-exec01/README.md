---
title: "H0 OPEN-EXEC-01 连续 exec 复位修复证据（2026-12-22）"
status: archived
updated: 2026-12-22
owner: security
---

# H0 OPEN-EXEC-01 连续 exec 复位修复证据（2026-12-22）

本目录记录 `OPEN-EXEC-01` 的根因修复与复验；H0 的 **VULN 基线结论不变**（`MAP_PHYS` 等仍按预期为 `VULN`）。

## 根因

`MAP_PHYS` 把物理页 `0x100000` 映射给用户态后，`munmap` / 进程退出 / `MAP_FIXED` 替换 / `mremap` 收缩 / fork 销毁 / swap-out 路径把这块“借用的物理页”当普通用户页调用 `pmm64_free_page(0x100000)`，污染 PMM 位图。下一次 `exec` 创建页表时分配到 `0x100000`，`Switching to user process ... (CR3=0x0000000000100000)` 后内核被覆盖复位。

## 修复

- `kernel/arch/x86_64/vmm64.c`：新增借用页软件位 `PAGE_BORROWED (1ULL << 11)`，`vmm64_swap_out()` 拒绝换出/释放借用页。
- `kernel/arch/x86_64/fs_mm_sys.c`：`MAP_PHYS`（含 `/dev/fb0` 复用路径）PTE 打 `0x800` 借用标记；`sys_munmap()`、`MAP_FIXED` 替换、`mm64_mremap()` 收缩在释放前检查标记，借用页只解映射、不调用 `pmm64_free_page()`，不计入 `freed`、不扣内存配额。
- `kernel/arch/x86_64/user_aspace64.c`：`UA_BORROWED` 标记页在 fork 时原样继承，退出/销毁路径不释放其物理页。
- `tools/probes/h0_security_gate.py`：ring3 / 栈 / `.data` 三个探针改为同一次 QEMU 启动内顺序 `exec`，并加入 `seq_exec_no_reset` 回归判定；不再为规避该缺陷分三次启动 QEMU。

## 验收

- 独立门禁：`ring3 pass=True nx_stack=True nx_data=True seq_exec=True`，`H0-GATE: PASS (baseline)`。
- 总门禁钩子：`GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`、`H0-GATE: PASS (baseline)`。
- 串口：同一 boot 内 `exec /bin/sec_h0_probe.elf` → `exec /bin/sec_h0_stack.elf` → `exec /bin/sec_h0_data.elf` 均正常回 shell，无 `[Stage2_64] Starting` 复位；修复前现场保留在上一级 `serial-first-sequential-exec-reset.txt`。

## 文件

| 文件 | 内容 |
|---|---|
| `summary-standalone.json` | 单 boot 顺序执行版独立门禁摘要 |
| `serial-session.txt` | 单 boot 内三次 `exec` 的完整串口 |
| `h0_rsa.txt` | 同轮 RSA 主机探针输出 |
| `standalone_gate_stdout.log` | 独立门禁输出 |
| `gate64_h0_hook.log` | `HEPU_GATE_H0=1 bash tools/gate64.sh` 输出 |