---
title: "H2 状态：MAP_PHYS 用户闸门（2026-12-23）"
status: active
updated: 2026-12-23
owner: security
---

# H2 状态：MAP_PHYS 用户闸门（2026-12-23）

> 依据：[SECURITY_HARDENING_ROADMAP_2026-12-22.md](../planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md) 的 **H2**。
> 目标：堵住用户态通过自定义 `MAP_PHYS`（`0x1000`）把任意物理页映射进进程的隔离缺口；同时把 `/dev/fb0` mmap 与 `SYS_FB_ACQUIRE` 改走内核内部映射 helper，保住 Xorg / CS 桌面 / Xash 显示路径；拒绝事件进入能力审计环。

## 结论

**H2 完成。** 用户态 `SYS_MMAP` 传入自定义 `MAP_PHYS` 一律返回 `HEPU_EPERM(-7)`，并在能力审计环记录 `CAP_DENY_RAW_MEM=5` 拒绝事件；`/dev/fb0` 与 `SYS_FB_ACQUIRE` 不再复用用户可见 flag，改走导出 helper `mm64_map_phys_internal()`；同时额外收紧 `/dev/fb0` mmap 范围校验，防止借帧缓冲设备越界映射相邻物理页。独立 H2 安全门禁结果为 `H0-GATE: PASS (h2)`：

- H0 六项基线中五项文件越权与 `MAP_PHYS` 全部为 `SECURE`：`VULN count=0 errors=0 total=6`；`file_open_trunc_after exists=1`。
- H2 两项新检查全 PASS：`[H0] map_phys child_rc=-7`、`[H2] check=map_phys_eperm verdict=PASS`、`[H2] check=map_phys_audit verdict=PASS records=1 hits=1`（扫描 `reason==5 && required_rights==3 && handle_idx==-1`）。
- H1 五项正向/属性检查保持全 PASS（`own_rw`、`rootfile_denied`、`create_denied`、`traverse_denied`、`sticky`）。
- RSA 畸形签名（`VULN count=2`）与栈/`.data` 可执行（`rc=42 verdict=VULN`）按路线保持待修（H3/H4），未被 H2 误改。
- 全套回归：`HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h2 bash tools/gate64.sh` 得 `GATE64: PASS`（含 shell SMP1/SMP2、desktop SMP2、`H0-GATE: PASS (h2)`）；最终内核重跑 G3 得 `GATE_XASH: PASS`（13 项检查全过，412.4 秒，`xash/session rc=0`，`serial_hygiene` 零禁词）。

## 1. 实现落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/fs_mm_sys.c` | ① 原 `sys_mmap` 内 `MAP_PHYS` 逻辑抽成导出 helper `int64_t mm64_map_phys_internal(uint64_t phys_addr, uint64_t length, int prot)`，保留原 VA 窗口/保留区/物理回绕检查、PTE NX 恒置、`0x800` PTE_BORROWED、不 charge 配额等语义；② `sys_mmap` 对 `flags & MAP_PHYS` 调 `cap_audit_record(pid>0?pid:0, -1, CAP_RIGHT_READ\|CAP_RIGHT_WRITE, CAP_DENY_RAW_MEM)` 后返回 `-7`；③ `/dev/fb0` mmap 分支改调 helper，并收紧范围校验：`off >= 0`、`length != 0`、`length <= total`、`off` 页对齐、`off < total`、`off <= total - length` |
| `kernel/arch/x86_64/syscall64_full.c` | `wrap_fb_acquire` 改为调用 `mm64_map_phys_internal(...)`，不再经用户 flag 入口；原有 RAW_DISK/MKFS/REBOOT 能力闸门未改动 |
| `kernel/shared/capability/hepu_cap.h` | 新增审计原因码 `CAP_DENY_RAW_MEM = 5`（拒绝原始物理内存映射） |
| `user/apps/diag/diag.c` | 审计原因码 5 显示文案 `原始物理内存映射被拒(H2)` |
| `user/apps/sec_h0_probe.c` | `op_map_phys` 打印 `[H0] map_phys child_rc=%d`，`r==-7` 时输出 `[H2] check=map_phys_eperm verdict=PASS`；新增 `h2_check_map_phys_audit()` 经 `SYS_CAP_AUDIT` 扫描 `reason==5 && required_rights==3 && handle_idx==-1`，输出 `[H2] check=map_phys_audit verdict=PASS records=N hits=N` |
| `tools/probes/h0_security_gate.py` / `tools/h0_security_gate.sh` | 新增 `--expect h2` / `HEPU_H0_EXPECT=h2` 验收：期望六项 `SECURE`、`VULN count=0 errors=0 total=6`、`file_open_trunc_after exists=1`、H1 五项全 PASS、`map_phys child_rc=-7`、H2 两项 check PASS；`secure` 分支也纳入 H2 检查 |

设计选择：**不新增用户可用的 RAW_MEM capability**，当前没有合法用户需要任意物理映射；未来若确需，必须走显式 capability 句柄 + 审计，不恢复用户 flag。

## 2. 诊断与门禁证据

证据目录：[evidence-h2-2026-12-23](evidence-h2-2026-12-23/)。

- `summary-h2.json`、`serial-h2.txt`、`h2_gate_stdout.log`：`HEPU_H0_EXPECT=h2 HEPU_H0_SKIP_BUILD=1 HEPU_H0_SKIP_RSA_BUILD=1 HEPU_H0_IMG=/tmp/hepu_h2_gate64c.img HEPU_H0_RUNDIR=/tmp/hepu_h2_gate_final bash tools/h0_security_gate.sh` 的 PASS 摘要与完整串口；`serial-h2.txt` 含 `[H0] map_phys child_rc=-7`、`[H2] check=map_phys_eperm verdict=PASS`、`[H2] check=map_phys_audit verdict=PASS records=1 hits=1`、`[H0] RESULT: VULN count=0 errors=0 total=6`。
- `build_info.txt`：最终内核大小/哈希、`sec_h0_probe.elf` 与 `h0_rsa_probe` 哈希、`check_boot_layout.py --kernel` 输出（1386624/1441792 bytes，96.17%，余量 55168）与 G3 结果摘要。
- `gate64_h2.log`、`summary-h2-gate64.json`：`HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h2 bash tools/gate64.sh` 输出，`GATE64: PASS` 且 `H0-GATE: PASS (h2)`。
- `summary-g3.json`、`report-g3.txt`、`serial-g3.log`、`g3_de_dust_select_team.png`、`g3_spawned_hud_viewmodel.png`、`g3_keyboard_slot3.png`、`g3_desktop_restored.png`：最终内核的 G3 桌面/Xash 回归证据，`GATE_XASH: PASS`（13/13，412.4s，`xash_clean_exit rc=0`，`serial_hygiene` 零禁词）。

## 3. 回归结果

| 门禁 | 结果 | 证据 |
|---|---|---|
| H2 独立安全门禁 | PASS `H0-GATE: PASS (h2)`（`VULN count=0 errors=0 total=6`，`map_phys child_rc=-7`，审计环 `records=1 hits=1`） | `evidence-h2-2026-12-23/summary-h2.json`、`serial-h2.txt` |
| `gate64.sh` + H2 钩子 | PASS `GATE64: PASS`（shell SMP1/SMP2、desktop SMP2、`H0-GATE: PASS (h2)`） | `evidence-h2-2026-12-23/gate64_h2.log`、`summary-h2-gate64.json` |
| G3 桌面 / Xash | PASS `GATE_XASH: PASS`（13/13，412.4s，`xash/session rc=0`） | `evidence-h2-2026-12-23/summary-g3.json`、`report-g3.txt`、`serial-g3.log`、`g3_de_dust_select_team.png` |

## 4. 边界与下一步

1. **本项只收口 64 位主线**：用户态 `MAP_PHYS` 已封死；用户态 NX（H3）、RSA 严格化（H4）、SysV IPC 属主（H5）仍按安全路线继续，不把 H2 PASS 写成全内核安全。
2. **32 位遗留内核同类缺口已登记**：`kernel/arch/x86/sys_mem.c` 的 `sys_mmap` 仍允许用户传 `MAP_PHYS` 直接 `paging_map` 任意物理地址，`sys_fb.c` 的 `sys_fb_acquire` 与 `sys_mmap_selftest` 复用该 flag；已登记 `OPEN-32-MAPPHYS-01`（[OPEN_BUGS](OPEN_BUGS.md)），并在安全路线排为 **H2b（P1）** 跟进，本次未修改 32 位代码，也未构建 32 位 runtime 负向探针。
3. **`/dev/fb0` 范围校验收紧**是 H2 期间额外发现并修复的边界：原实现只检查 `off < 0`、`length == 0`、`length > total`、`off >= total`，未校验 `off` 页对齐，也未校验 `off + length <= total`（如 `off=1MB, length=2MB` 且 `total=2MB` 时越出帧缓冲尾端，而 helper 会把物理地址向下对齐到页），可能借帧缓冲映射到帧缓冲之外的物理页。现要求 `off >= 0`、页对齐、`length != 0`、`length <= total`、`off < total`、`off <= total - length`。
4. **元数据路径检查缺口** `OPEN-FS-STAT-TRAVERSE` 仍留 H6；后续进入 **H3 用户态 NX/W^X**（H2b 作为 P1 并行排期）。