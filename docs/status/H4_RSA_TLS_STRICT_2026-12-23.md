---
title: "H4 状态：RSA/TLS 严格化（2026-12-23）"
status: active
updated: 2026-12-23
owner: security
---

# H4 状态：RSA/TLS 严格化（2026-12-23）

> 依据：[SECURITY_HARDENING_ROADMAP_2026-12-22.md](../planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md) 的 **H4**。
> 目标：`rsa_verify_signature` 拒绝 DigestInfo 尾随字节与不足 8 字节的 `0xFF` 填充；`rsa_encrypt` 改用内核 CSPRNG 生成非零随机填充；正常 X509/模块验签、TLS 1.2 RSA-GCM 握手与 HTTPS 测试服务不回归。

## 结论

**H4 完成。** 独立 H4 安全门禁为 `H0-GATE: PASS (h4)`，`gate64.sh` + H4 钩子为 `GATE64: PASS`，TLS 1.2 RSA-GCM 真实握手 + HTTPS GET 端到端 `TLS-E2E: PASS`，kmod 正常 2048-bit 签名模块加载与篡改/未签名拒绝全部通过：

- 主机 RSA 探针 7 项全部符合预期：`rsa_verify_valid=OK`、`rsa_verify_tail_bytes=SECURE`、`rsa_verify_short_ff=SECURE`、`rsa_encrypt_valid=OK`、`rsa_encrypt_randomized=OK`、`rsa_encrypt_too_long=SECURE`、`rsa_encrypt_csprng_fail=SECURE`，`VULN count=0`、`rc=0`。
- Ring3 安全基线继续成立：`ring3 pass=True`、`nx_stack/nx_data=True`、`write_text=True`（`.text` 写 `#PF error=0x7`）、`seq_exec=True`。
- TLS 1.2 端到端：真实 QEMU e1000 + slirp 连接宿主 `openssl s_server :4433`，`cipher=0x9c`（`TLS_RSA_WITH_AES_128_GCM_SHA256`，RSA 密钥交换使用内核 `rsa_encrypt` 的 CSPRNG 填充），X509 证书链/主机名校验通过，HTTPS GET `status=200 bytes=1682`。
- kmod 正常验签：新生成的 RSA-2048 公钥（PKCS#1 `RSAPublicKey` DER）与合法签名模块在 QEMU 中加载成功并执行 `module_init`；篡改 1 字节与未签名模块均输出 `kmod: signature rejected`；正常卸载执行 `module_exit`。
- 最终默认内核：`1,388,416 B`，sha256 `7223f1b97d80f829009869d27f18e58640b501398ffcc29a283f525e3b020ce3`；`check_boot_layout.py` 为 `1388416/1441792 bytes (96.30%), margin=53376`；独立 H4 门禁与 `gate64.sh` 使用的 `/tmp/hepu_h4.img` 在 LBA1800 处的内核切片与最终内核逐字节一致。

## 1. 实现落点

| 文件 | 改动 |
|---|---|
| `kernel/crypto/rsa.c` | 新增 `#include "csprng.h"`。`rsa_verify_signature()`：校验 `key->bits`（非 0/不超过 `RSA_MAX_KEY_BITS`/8 的倍数）、`n_len`/`e_len` 范围、`key_bytes >= 11`；PKCS#1 v1.5 填充要求 `0x00 0x01` 后至少 8 个 `0xFF`（`idx < 10` 拒绝）；分隔 `0x00` 后校验 DigestInfo 前缀，并要求 `digest_len == key_bytes - idx`，拒绝尾部多余字节。`rsa_encrypt()`：校验 key 与 `key_bytes >= 11`，用新增 `rsa_fill_nonzero()` 从 `csprng_get_bytes()` 拒绝采样生成全非零随机 PS；CSPRNG 失败返回 `-1`，绝不回退固定填充；清零临时 `padded/plain_big/cipher_big`。 |
| `tools/probes/h0_rsa_probe.c` | 主机侧新增可切换 CSPRNG 桩（xorshift 序列包含少量 `0x00` 以覆盖拒绝采样；`g_csprng_fail=1` 模拟熵源失败）；追加 4 项检查：`rsa_encrypt_valid`、`rsa_encrypt_randomized`（两次密文不同）、`rsa_encrypt_too_long`、`rsa_encrypt_csprng_fail`。 |
| `tools/probes/h0_security_gate.py` | 新增 `--expect h4`：要求 7 项 RSA verdict 全部符合预期且 `VULN count=0 rc=0`；`h4` 同时继承 H3 的 `.text` 写探针与 NX/ring3 校验；`choices` 加入 `h4`，文档串补充 h4 语义。 |
| `tools/h0_security_gate.sh` | 注释补充 `HEPU_H0_EXPECT=h4` 用法。 |
| `tools/tls12_e2e.sh` | **顺手修复测试构建清理缺陷**（见第 2 节）：`cleanup()` 除 `tls12_e2e_selftest.o`、`kernel_main_64.o` 外，还删除受 `HEPU_TLS_E2E_SELFTEST` 影响的 `bootopts64.o`、`tls12_client.o`。 |

设计边界：`rsa_verify_signature()` 仍要求调用者传入与公钥模数等长的签名 `sig_len == key_bytes`；`rsa_encrypt()` 仍只接受 `plaintext_len <= key_bytes - 11` 的 PKCS#1 v1.5 加密输入。TLS 1.2 现用 RSA 密钥交换套件与 X509 验签继续工作；未新增 TLS 1.3/ECDHE/ECDSA，不作为 H4 完成条件。

## 2. 额外发现并修复的真实缺陷

跑完 `tools/tls12_e2e.sh` 后核对最终内核哈希发现：默认 `make` 重建产物变为 `1,390,208 B`、sha256 偏离 H4 门禁镜像。根因是 `tls12_e2e.sh` 用 `make -B TLS_E2E_SELFTEST=1` 给**全部对象**加 `-DHEPU_TLS_E2E_SELFTEST`，但 `cleanup()` 只删除 `tls12_e2e_selftest.o` 与 `kernel_main_64.o`；源码中还有 `kernel/arch/x86_64/bootopts64.c`（测试构建强制 `verbose=1`）与 `kernel/net/tls12_client.c`（包含临时测试 CA 头）受该宏控制，残留对象会被默认链接带入，导致默认内核可能信任测试 CA 并带测试日志行为。

已修改 `tools/tls12_e2e.sh` 的 `cleanup()` 同时删除 `bootopts64.o`、`tls12_client.o`（连同原两个对象）；手动删除这 4 个对象后默认 `make` 重建，内核恢复为 `1,388,416 B`、sha256 `7223f1b94...20ce3`，与 H4 门禁/`gate64` 使用镜像完全一致。该修复已纳入本次提交，不新增未关闭问题。

## 3. 诊断与门禁证据

证据目录：[evidence-h4-2026-12-23](evidence-h4-2026-12-23/)。

- `summary-h4.json`、`h0_rsa.txt`、`serial-h4.txt`、`h4_gate_stdout.log`：`HEPU_H0_EXPECT=h4 HEPU_H0_IMG=/tmp/hepu_h4.img HEPU_H0_BUILD=/tmp/hepu_h4_build HEPU_H0_RUNDIR=/tmp/hepu_h4_run bash tools/h0_security_gate.sh` 的 PASS 摘要、RSA 探针输出、完整串口与门禁输出；含 `H0-GATE: PASS (h4)`、7 项 RSA verdict、`VULN count=0`。
- `gate64_h4.log`、`summary-h4-gate64.json`：`HEPU_GATE_SKIP_BUILD=1 HEPU_GATE_IMG=/tmp/hepu_h4.img HEPU_GATE_RUNDIR=/tmp/hepu_h4_gate64 HEPU_GATE_H0=1 HEPU_GATE_H0_EXPECT=h4 bash tools/gate64.sh` 输出，`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)` 且 `H0-GATE: PASS (h4)`。
- `tls12_e2e.log`、`tls-e2e-summary.txt`、`serial-tls12.log`、`tls12-image.sha256`：`bash tools/tls12_e2e.sh /tmp/hepu_h4_tls12` 的输出，`TLS-E2E: PASS`；串口含 `[TLS12] 证书链信任锚校验通过`、`cipher=0x9c`、`[TLS-E2E] TLS1.2 端到端通过`、`[HTTP-E2E] HTTPS GET 通过 status=200 bytes=1682`。测试镜像带临时测试 CA 与开机自检，仅用于联调。
- `kmod-signing.txt`、`serial-kmod.txt`、`kmod-output.txt`：注入临时 2048-bit 信任锚与签名夹具后的 QEMU serial shell 结果：合法签名模块 `[RSA] DER pubkey parse ok: 2048 bits`、`[RSA] sig verify ok`、`[KMODTEST] signed module init`、`kmod: loaded, init rc=0`；篡改与未签名均 `[KMOD] signature rejected`；卸载 `[KMODTEST] signed module exit`、`kmod: unloaded`。测试私钥只留在 `/tmp`，不进入仓库。
- `build_info.txt`：最终内核大小/哈希、boot-layout、H4 镜像内核切片一致性、TLS 测试镜像说明与清理修复核对。

## 4. 回归结果

| 门禁 | 结果 | 证据 |
|---|---|---|
| H4 独立安全门禁 | PASS `H0-GATE: PASS (h4)`（7 项 RSA 全部符合预期，`VULN count=0 rc=0`；ring3/`nx_stack`/`nx_data`/`write_text`/`seq_exec` 全 True） | `evidence-h4-2026-12-23/summary-h4.json`、`h0_rsa.txt`、`serial-h4.txt`、`h4_gate_stdout.log` |
| `gate64.sh` + H4 钩子 | PASS `GATE64: PASS`（shell SMP1/SMP2、desktop SMP2、`H0-GATE: PASS (h4)`） | `evidence-h4-2026-12-23/gate64_h4.log`、`summary-h4-gate64.json` |
| TLS 1.2 RSA-GCM + HTTPS | PASS `TLS-E2E: PASS`（X509 链/SAN 通过，`cipher=0x9c`，`[TLS-E2E] TLS1.2 端到端通过`，`HTTPS GET status=200 bytes=1682`） | `evidence-h4-2026-12-23/tls-e2e-summary.txt`、`tls12_e2e.log`、`serial-tls12.log` |
| kmod 正常/负向验签 | PASS（合法 2048-bit 模块加载并执行 `module_init`；篡改/未签名均 `signature rejected`；正常卸载） | `evidence-h4-2026-12-23/kmod-signing.txt`、`serial-kmod.txt`、`kmod-output.txt` |

## 5. 边界与下一步

1. **H4 覆盖 64 位主线**：`kernel/crypto/rsa.c` 由 64 位内核与主机探针共用；32 位遗留内核（`kernel/arch/x86`）未引用该 RSA/TLS 实现，H4 不宣称 32 位新增 TLS 能力。32 位遗留 `MAP_PHYS` 闸门仍为 `OPEN-32-MAPPHYS-01`，按安全路线 **H2b（P1）** 并行跟进。
2. **G3 桌面/Xash 未在本轮重跑**：H4 仅修改 RSA 校验/加密、探针与 TLS 联调脚本，不改图形、调度、ELF 加载或文件系统；最终内核的 shell UP/SMP2 与 desktop SMP2 由 `gate64.sh` 覆盖。最近一次完整 G3 为 H3 最终内核结果（12/12），不把本轮写成又跑了一次 G3。
3. **HTTPS 服务范围为本地联调服务**：`tls12_e2e.sh` 验证真实 TLS 1.2 RSA-GCM 握手 + X509 验签 + HTTPS GET（宿主 `openssl s_server`），未依赖公网天气服务；外部天气可用性不作为 H4 门禁条件。
4. **后续顺序**：H4 收口后安全轨道剩 H2b（P1，32 位遗留 `MAP_PHYS`）与后置的 H5（SysV SHM/SEM 属主权限，P1/P2）；主线回到 **C1 64 位 futex 按线程阻塞**，详见 [ROADMAP](../planning/ROADMAP.md)。