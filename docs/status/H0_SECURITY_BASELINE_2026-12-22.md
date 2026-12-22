---
title: "H0 状态：安全负向探针与门禁基线（2026-12-22）"
status: active
updated: 2026-12-22
owner: security
---

# H0 状态：安全负向探针与门禁基线（2026-12-22）

> 依据：[SECURITY_HARDENING_ROADMAP_2026-12-22.md](../planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md) 的 **H0**。
> 目标：在未修复的 `HEAD` `9ecc186` 上建立可独立运行的安全负向探针与 64 位门禁钩子，先得到“按预期失败”的基线证据；不提前修改 H1–H4 的产品代码。

## 结论

**H0 完成。** 四项负向探针全部在当前 `HEAD` 复现已知缺口，独立门禁与 `gate64` 可选钩子均通过：

- 文件权限 / `MAP_PHYS`（uid=1000 子进程）：`file_open_trunc`、`file_unlink`、`file_mkdir`、`file_rename`、`file_access_w`、`map_phys` 六项 `VULN`，`VULN count=6 errors=0 total=6`，`file_open_trunc_after exists=0`。
- 执行权限负向探针：栈执行 `nx_stack_exec rc=42 verdict=VULN`；`.data` 执行 `nx_data_exec rc=42 verdict=VULN`。
- RSA 主机探针：1024 位、SHA-256，正常签名 `rsa_verify_valid=OK`；尾部多余 1 字节 `rsa_verify_tail_bytes=VULN`；FF 填充仅 4 字节 `rsa_verify_short_ff=VULN`；`VULN count=2`，退出码 1。
- `bash tools/h0_security_gate.sh`：`H0-GATE: PASS (baseline)`。
- `HEPU_GATE_H0=1 bash tools/gate64.sh`：`GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`、`H0-GATE: PASS (baseline)`。不设 `HEPU_GATE_H0` 时默认流程不变。

## 1. 探针与门禁落点

| 文件 | 作用 |
|---|---|
| `user/apps/sec_h0_probe.c` | 64 位无 libc ring3 探针；默认模式以 root 建夹具、每个操作 fork + `setuid(1000)` 后执行并报 `VULN/SECURE`；`-DH0_MODE_STACK` 执行栈上机器码，`-DH0_MODE_DATA` 执行 `.data` 中的机器码 |
| `user/Makefile` | 新增 `sec_h0_probe.elf`、`sec_h0_stack.elf`、`sec_h0_data.elf`，三份产物分别链接 |
| `tools/make_single_img64.sh` | loop 与 debugfs 两个镜像分支都把三份探针复制到 `/bin` |
| `tools/probes/h0_rsa_probe.c` + `h0_rsa_stubs/` | 主机侧直接链接 `kernel/crypto/rsa.c`，固定测试密钥/签名向量验证正常签名与两个畸形签名；退出码 1 表示发现 VULN |
| `tools/probes/h0_security_gate.py` | 运行主机 RSA 探针与 QEMU serial shell 探针，解析输出并写 `summary.json`；`--expect baseline` 要求复现缺口，`--expect secure` 要求 H1–H4 修复后全部被拒 |
| `tools/h0_security_gate.sh` | 独立门禁：构建 64 位内核/user/单镜像 + RSA 探针，再调用 Python 门禁；`HEPU_H0_EXPECT=secure` 供修复后复用 |
| `tools/gate64.sh` | 增加 `HEPU_GATE_H0=1` 可选钩子，默认关闭，不阻塞现有 G3 默认流程 |

说明：路线 1.2 已确认匿名 `mmap`/`mprotect`、shm 路径自带 NX；H0 的可执行页负向探针取缺口所在的“用户栈”和“ELF 可写数据段（`.data`）”，不把已有 NX 的堆/匿名映射误报成新缺口。

## 2. 基线证据

证据目录：[evidence-h0-2026-12-22](evidence-h0-2026-12-22/README.md)。

- 独立门禁摘要 `summary-standalone.json`：`result=PASS`，RSA、ring3、两个 NX 探针子项全为 `pass=true`。
- `gate64` 钩子摘要 `summary-gate64-hook.json`：同一镜像下 `result=PASS`。
- 基线串口原始输出保留在 `serial-ring3.txt`、`serial-nx_stack_exec.txt`、`serial-nx_data_exec.txt`；RSA 原始输出保留在 `h0_rsa.txt`。
- 连续 `exec` 修复复验证据在 [evidence-h0-2026-12-22/fix-exec01](evidence-h0-2026-12-22/fix-exec01/README.md)：同一 boot 内顺序执行三个探针，`seq_exec_no_reset=true`。

## 3. 执行边界与观察

1. **同 boot 连续 `exec` 复位已修复（OPEN-EXEC-01 关闭）。** 根因是 `MAP_PHYS` 借用物理页 `0x100000` 被 `munmap`/进程退出等路径当普通用户页归还 PMM，污染位图后下一次 `exec` 分配页表得到 `CR3=0x100000` 并复位。已用 PTE 软件位 `PAGE_BORROWED/UA_BORROWED (0x800)` 标记借用页，释放、fork、换出路径均不归还这些页。门禁现在同一次 QEMU 启动内顺序执行三个探针，`seq_exec_no_reset=true`；`MAP_PHYS` 本身仍按基线为 `VULN`，能力闸门留待 H2。复验见 [fix-exec01 证据](evidence-h0-2026-12-22/fix-exec01/README.md)。
2. **当前仍是基线，不是修复。** 预期中的 `VULN` 是 H0 的成功条件；H1 文件权限、H2 `MAP_PHYS`、H3 NX、H4 RSA 落地后，应改用 `HEPU_H0_EXPECT=secure`（或 `HEPU_GATE_H0_EXPECT=secure`）并让同一批探针全部翻绿。
3. **未改动项。** 除 `OPEN-EXEC-01` 借用页修复外，未修改 `fs_*`、`fs_mm_sys.c`、`user_process.c` 或 `rsa.c` 的产品语义；未提交既有未跟踪目录 `docs/status/evidence-p3-2-2026-12-22/`；未把 H0 钩子设为 `gate64` 默认步骤。

## 4. 下一步

按安全路线进入 **H1：64 位文件权限统一闸门**：先在 VFS/ext2 收口中央权限判定，接入 `open(O_TRUNC)`、`unlink/mkdir/rmdir/rename/access` 与新建文件的属主/模式写入；完成后用 `HEPU_H0_EXPECT=secure` 做对照，预期 ring3 六项中的文件越权项翻绿，`MAP_PHYS` 仍需等 H2 处理。