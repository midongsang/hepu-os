---
title: v0.64.0 版本收口门禁证据（2026-12-08）
status: active
sys_version: 0.64.0
updated: 2026-12-08
owner: status
source_of_truth: null
supersedes: null
---

# v0.64.0 版本收口门禁证据

## 范围

本目录记录 `v0.63.0` → `v0.64.0` 收口提交的发布前验证。代码内容基线为
`20d4eea`（`tls: 会话化 TLS1.2 客户端并从 /cfg 装载信任锚`），本提交只改版本元数据、
发布说明与文档生成器，不改变内核功能代码。

- 版本号：`kernel/include/version.h` → `0.64.0`；`docs/status/VERSIONING.md`
  frontmatter 与“当前版本”同步为 `0.64.0`。
- 文档：活跃文档 `sys_version` 统一；`docs/specs/SYSCALL_ABI.md` 与
  `docs/README.md` 重新生成。
- 未创建 tag / GitHub Release；tag 由后续发布步骤执行，本目录只记录代码侧门禁。

## 验证结果

| 项目 | 结果 | 证据 |
|---|---|---|
| 64 位干净构建 + 运行时门禁 | `GATE64: PASS`（serial shell UP、shell SMP2、desktop SMP2） | `raw/gate64.log`、`raw/gate64-summary.txt` |
| 32 位干净构建 | `rc=0`，`0 error`，`117 warnings` | `raw/build32.log`、`raw/build32-summary.txt` |
| TLS 1.2 端到端 | `TLS-E2E: PASS`，cipher `0x9c`，正文 1694 字节，`[HTTP-E2E] status=200` | `raw/tls12-e2e.log`、`raw/tls12-e2e-summary.txt` |
| 文档一致性 | 当前版本 `0.64.0`，`warns=0 errors=0` | `raw/checkdocs.log` |
| 系统调用 ABI | `PASS registered=113 semantic=74 external=36 enotsup=3` | `raw/syscall-abi.log` |

## 构建与门禁命令

```bash
rm -rf build_x86_64 build_v250
HEPU_GATE_JOBS=4 bash tools/gate64.sh
make -j4
JOBS=4 bash tools/tls12_e2e.sh /tmp/hepu_tls12_e2e_v064
python3 tools/check_docs.py
python3 tools/gen_syscall_doc.py --check
```

## 边界

- 远程 syslog 仍是明文 UDP/TCP；`logd` 不能直接走 TLS，仍无
  `SYS_TLS_*` / `SYS_SYSLOG_TLS_SEND`。
- TLS 1.2 仅客户端、单会话、`TLS_RSA_WITH_AES_128_GCM_SHA256`；32 位无 TLS 客户端。
- 32 位构建有 117 条 warning、0 error；本批次未做 warning 清零。
- README 展示图沿用 `v0.63.0` 视觉基线；`0.64.0` 未单独重拍桌面截图。
