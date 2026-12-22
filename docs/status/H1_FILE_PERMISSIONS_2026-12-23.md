---
title: "H1 状态：64 位文件权限统一闸门（2026-12-23）"
status: active
updated: 2026-12-23
owner: security
---

# H1 状态：64 位文件权限统一闸门（2026-12-23）

> 依据：[SECURITY_HARDENING_ROADMAP_2026-12-22.md](../planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md) 的 **H1**。
> 目标：在 VFS/ext2 前收口统一的 `fs_perm*` 判定层，让 uid=1000 不能越权截断、删除、建目录、重命名、写 root 文件或穿越无权限目录，同时保留 root、系统服务、安装器与用户可写目录的正常路径。

## 结论

**H1 完成。** 64 位文件权限统一闸门已接入 `open/creat`、`unlink/rmdir/mkdir`、`rename/link`、`access`、`chdir`、`execve`、`stat` 属主/模式读取与创建路径的属主写入；独立 H1 安全门禁结果为 `H0-GATE: PASS (h1)`：

- H0 六项基线中五项文件越权全部翻为 `SECURE`：`file_open_trunc`、`file_unlink`、`file_mkdir`、`file_rename`、`file_access_w`；`MAP_PHYS` 按路线仍为 `VULN`（留给 H2）。`VULN count=1 errors=0 total=6`，`file_open_trunc_after exists=1`。
- H1 正向/属性五项全 PASS：`own_rw`、`rootfile_denied`、`create_denied`、`traverse_denied`、`sticky`，输出 `[H1] RESULT: fails=0 total=5`。
- RSA 畸形签名（`VULN count=2`）与栈/`.data` 可执行（`rc=42 verdict=VULN`）仍按路线保持待修，未被 H1 误改。
- 修复 H1 期间暴露的 64 位启动隐患：`pmm64_init` 错误保留了旧地址 `0x200000..0x206FFF` 而没保留 Stage2 实际页表 `0x2E00000..0x2E07FFF`，内核 BSS 增长一页后 `vmm64_init` 分配页表覆盖正在使用的 Stage2 PML4，触发复位。现按真实布局保留并在 `check_boot_layout.py` 加护栏。
- 全套回归：`HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h1 bash tools/gate64.sh` 得 `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`（含 `H0-GATE: PASS (h1)`）；最终内核重跑 G3 得 `GATE_XASH: PASS`（13 项检查全过，451.6 秒）。Gate64 期间发现并修复 `/dev/vfsdemo` 被统一闸门误拒：`vfs64_dev` 未实现 `stat`，闸门拿不到属性返回 `ENOENT`；已为该只读伪设备补最小 `stat`（`S_IFCHR|0444`、uid/gid=0）。

## 1. 实现落点

| 文件 | 改动 |
|---|---|
| `kernel/arch/x86_64/fs_perm64.c` / `.h`（新增） | 统一权限闸门：`fs_perm_check_path`（逐级目录 X + 目标 r/w/x）、`fs_perm_check_parent_write`、`fs_perm_check_delete`、`fs_perm_check_rename`、`fs_perm_check_link`、`fs_perm_file_mode` / `fs_perm_dir_mode`；root 保留完整能力，权限不足返回 `FS_EACCES(-13)` |
| `kernel/arch/x86_64/fs_open_sys.c` | 已有文件按 `O_RDONLY/O_WRONLY/O_RDWR/O_TRUNC` 检查读写权限；新建文件检查父目录 W+X；`O_TRUNC` 改为原地截断并保留属主/权限，不再删除后重建（无 `O_CREAT` 不再丢路径）；`O_CREAT` 按调用者 umask 落 mode |
| `kernel/arch/x86_64/fs_dir_sys.c` | `sys_unlink` / `sys_rmdir` 接入父目录 W+X 与 sticky 检查；`sys_mkdir` 接入父目录 W+X 并按 mode/umask 落权限 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_access` 按 mode 真实判定；`sys_rename` / `sys_link` 接入权限与 sticky；`sys_creat` 走 `O_CREAT|O_TRUNC|O_WRONLY`；`sys_chdir` 要求目录 X；`sys_execve_common` 要求可执行 X；`sys_newfstatat` 统一走 `sys_stat` 返回真实属性 |
| `kernel/arch/x86_64/ext2_64.c` | 创建文件/目录写入当前 euid/egid；缩容重建与 `truncate(0)` 重建保留原 inode 权限与属主；新增 `ext2_64_stat_attrs` 输出真实 mode/uid/gid |
| `kernel/arch/x86_64/vfs64_ext2.c` / `fs_stat_sys.c` | VFS 与 `stat/fstat` 返回真实 inode `st_mode/st_uid/st_gid/st_ino`，不再硬编码 0644/root |
| `kernel/arch/x86_64/vfs64_dev.c` | 为 `/dev/vfsdemo`、`/dev/nullread` 等只读 VFS 伪设备补最小 `stat`（`S_IFCHR|0444`、uid/gid=0），避免不落在 ext2 上的节点被 H1 闸门误判 `ENOENT` |
| `kernel/arch/x86_64/pmm64.c` | 保留 Stage2 真实 4 级页表区 `0x2E00000..0x2E07FFF`，替换失效的 `0x200000..0x206FFF` 保留段 |
| `tools/boot_layout.env` / `tools/check_boot_layout.py` | 增加 `STAGE2_PT_BASE/STAGE2_PT_BYTES` 单一真源并校验 Stage2 `.equ PT_BASE` 与 `pmm64_init` 保留区间一致 |
| `user/apps/sec_h0_probe.c` | 增加 H1 夹具与五项子进程检查（setgid/setuid 1000）并报告具体退出码便于诊断 |
| `tools/probes/h0_security_gate.py` / `tools/h0_security_gate.sh` | 新增 `--expect h1` / `HEPU_H0_EXPECT=h1` 验收模式，校验 H0 文件权限翻绿、MAP_PHYS 仍 VULN、H1 五项全 PASS |

## 2. 诊断与门禁证据

证据目录：[evidence-h1-2026-12-23](evidence-h1-2026-12-23/)。

- `summary-h1.json`、`serial-h1.txt`、`h1_gate_stdout.log`：`HEPU_H0_EXPECT=h1 bash tools/h0_security_gate.sh` 的 PASS 摘要与完整串口；`[H1] RESULT: fails=0 total=5`，`[H0] RESULT: VULN count=1 errors=0 total=6`，`seq_exec_no_reset=true`。
- `build_info.txt`：最终内核大小/哈希、`sec_h0_probe.elf` 哈希与 `check_boot_layout.py --kernel` 输出（1386432/1441792 bytes，余量 55360）。
- `gate64_h1.log`、`summary-h1-gate64.json`：`HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h1 bash tools/gate64.sh` 输出，`GATE64: PASS` 且 `H0-GATE: PASS (h1)`。
- `summary-g3.json`、`report-g3.txt`、`serial-g3.log`、`g3_de_dust_select_team.png`：最终内核的 G3 桌面/Xash 回归证据，`GATE_XASH: PASS`（13/13，`xash_clean_exit rc=0`，`serial_hygiene` 零禁词）。
- `pre_fix_reset_gate.log`、`qemu_boot_pt_debug.log`：启动复位诊断，QEMU `-d int,cpu_reset` 显示 `vmm64_init` 返回后取指 `#PF`（CR2=RIP=0x102199，CR3=0x2E00000）；旧内核同镜像正常启动，新增代码仅使 BSS 起点从 `0x252000` 增至 `0x253000`，使 `_end` 对齐后的空闲起点距 Stage2 页表只剩 7 页，`pmm64_alloc_page` 在切 CR3 前清零了 Stage2 PML4。修复后同一 H1 门禁一次性通过。

## 3. 回归结果

| 门禁 | 结果 | 证据 |
|---|---|---|
| H1 独立安全门禁 | PASS `H0-GATE: PASS (h1)` | `evidence-h1-2026-12-23/summary-h1.json` |
| `gate64.sh` + H1 钩子 | PASS `GATE64: PASS`（shell UP/SMP2、desktop SMP2、`H0-GATE: PASS (h1)`） | `evidence-h1-2026-12-23/gate64_h1.log`、`summary-h1-gate64.json` |
| G3 桌面 / Xash | PASS `GATE_XASH: PASS`（13/13，451.6s，`xash/session rc=0`） | `evidence-h1-2026-12-23/summary-g3.json`、`report-g3.txt`、`serial-g3.log`、`g3_de_dust_select_team.png` |

## 4. 边界与下一步

1. **本项只修 64 位文件权限主路径**；`MAP_PHYS`（H2）、用户态 NX（H3）、RSA 严格化（H4）、SysV IPC 属主（H5）仍按安全路线继续，不把 H1 PASS 写成全内核安全。
2. **未包含的元数据路径检查**：`sys_stat` / `sys_lstat` 的路径解析尚未对父目录做 search(X) 权限检查；无权限目录内文件名与属性仍可被 stat（内容读写已受 open/access 闸门拦截）。该低危缺口登记在 [OPEN_BUGS](OPEN_BUGS.md)，后续在 H6 审计中统一收口。
3. **`sys_mkdir` 的 chmod 在创建后执行**，存在极短窗口期间目录为后端默认 0755；当前为单用户启动路径且无并发对手，记录为已知实现取舍，后续可让 VFS 后端 `mkdir(path, mode)` 原生接 mode。
