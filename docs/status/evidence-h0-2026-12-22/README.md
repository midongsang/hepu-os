---
title: "H0 安全基线证据（2026-12-22）"
status: archived
updated: 2026-12-22
owner: security
---

# H0 安全基线证据（2026-12-22）

基线 `HEAD`：`9ecc186`（未修复版；本目录只保存“按预期失败”的基线，不包含 H1–H4 修复）。

## 文件

| 文件 | 内容 |
|---|---|
| `summary-standalone.json` | 独立门禁 `bash tools/h0_security_gate.sh` 的完整摘要（`result=PASS`，`expect=baseline`） |
| `standalone_gate_stdout.log` | 独立门禁最后验收输出 |
| `summary-gate64-hook.json` | `HEPU_GATE_H0=1 bash tools/gate64.sh` 的 H0 摘要 |
| `gate64_h0_hook.log` | `gate64` 的 shell UP/SMP2、desktop SMP2 与 H0 钩子输出 |
| `h0_rsa.txt` | 主机侧 RSA 探针原始输出：正常验签 `OK`，尾部多余字节/短 FF 填充均 `VULN`，`count=2` |
| `serial-ring3.txt` | QEMU ring3 探针串口：5 项文件越权 + `MAP_PHYS` 全部 `VULN`，`count=6 errors=0 total=6` |
| `serial-nx_stack_exec.txt` | 栈执行探针串口：`nx_stack_exec rc=42 verdict=VULN` |
| `serial-nx_data_exec.txt` | `.data` 执行探针串口：`nx_data_exec rc=42 verdict=VULN` |
| `serial-first-sequential-exec-reset.txt` | 首次调试现场：同一 boot 内第二次 `exec` 时 `CR3=0x100000` 后复位（修复前证据） |
| `fix-exec01/` | `OPEN-EXEC-01` 根因修复后的复验证据（单 boot 连续三次 `exec` 无复位、门禁通过）；见 `fix-exec01/README.md` |
| `build_info.txt` | 构建时间、`HEAD`、探针 ELF 与测试镜像哈希 |

## 验收结果

- RSA：`rsa_verify_valid=OK`、`rsa_verify_tail_bytes=VULN`、`rsa_verify_short_ff=VULN`，退出码 1，`VULN count=2`。
- ring3 文件/MAP_PHYS：`file_open_trunc`、`file_unlink`、`file_mkdir`、`file_rename`、`file_access_w`、`map_phys` 六项均 `VULN`；`file_open_trunc_after exists=0`。
- NX 负向探针：栈、`.data` 均能执行到 `rc=42` 并输出 `verdict=VULN`。
- 同一镜像跑 `HEPU_GATE_H0=1 bash tools/gate64.sh`：`GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`、`H0-GATE: PASS (baseline)`。

## 复现

```bash
bash tools/h0_security_gate.sh
# 或接入 64 位总门禁（默认不启用，不阻塞 G3）：
HEPU_GATE_H0=1 bash tools/gate64.sh
```

修复后同一批探针改用 `HEPU_H0_EXPECT=secure` / `HEPU_GATE_H0_EXPECT=secure`，应全部翻绿（`VULN count=0`，栈/`.data` 执行被异常终止）。