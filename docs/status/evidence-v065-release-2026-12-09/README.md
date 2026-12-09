---
title: v0.65.0 版本收口与发布证据（2026-12-09）
status: active
sys_version: 0.65.0
updated: 2026-12-09
owner: status
source_of_truth: null
supersedes: null
---

# v0.65.0 版本收口与发布证据

## 范围

本目录记录 `v0.64.0` → `v0.65.0` 的版本收口验证。代码基线为
`a124b3d`（`docs(open05): 修正 TLS E2E 输出中的 PASS 位置`），在其之前是
`46ac713`（`feat(open05): 64 位 logd 接入 TLS1.2 远程 syslog`）。本次收口提交只改
版本元数据、发布说明、镜像脚本版本字符串与证据，不改变 TLS syslog 功能代码。

- 版本号：`kernel/include/version.h` → `0.65.0`；`docs/status/VERSIONING.md`
  frontmatter 与“当前版本”同步为 `0.65.0`。
- 文档：活跃文档 `sys_version` 统一为 `0.65.0`；`docs/specs/SYSCALL_ABI.md` 与
  `docs/README.md` 重新生成。
- 发布镜像：`hepu64_single.img` 与 `hepu64_uefi.img` 由同一份 64/32 位干净构建产出。

## 验证结果

| 项目 | 结果 | 证据 |
|---|---|---|
| 64 位干净构建 + 运行时门禁 | `GATE64: PASS`（serial shell UP、shell SMP2、desktop SMP2） | `raw/gate64.log`、`raw/gate64-summary.txt` |
| 32 位干净构建 | `rc=0`，`0 error`，`118 warnings` | `raw/build32.log`、`raw/build32-summary.txt` |
| TLS syslog 端到端 | `LOGD-TLS-E2E: PASS`，cipher `0x9c`，CA 801 B，16 条 RFC5424，`remote=16/0 queue=0/0/0/0` | `raw/tls-e2e.log`、`raw/tls-e2e-summary.txt` |
| 文档一致性 | 当前版本 `0.65.0`，`warns=0 errors=0` | `raw/checkdocs.log` |
| 系统调用 ABI | `PASS registered=114 semantic=75 external=36 enotsup=3` | `raw/syscall-abi.log` |
| 发布镜像 | single 268435456 B；uefi 310395904 B；SHA-256 见 `raw/images.txt` | `raw/single-img.log`、`raw/uefi-img.log`、`raw/images.txt` |

## 发布资产复核（2026-12-09 补做）

初次上传的线上 Legacy 镜像与本地发布记录不是同一份构建，`gate64` 在 `shell-up` 段
报 `serial shell bypass not entered`；两个资产已替换为本地已通过门禁的版本。最终线上
SHA-256 为 `b9f95aeb...`（single）和 `c1c6c385...`（uefi），与 `raw/images.txt` 一致。
替换后的 Legacy 3/3、UEFI 干净变量 3/3 复核见
[`evidence-release-gate-v065-2026-12-09/`](../evidence-release-gate-v065-2026-12-09/)。


## 构建与门禁命令

```bash
rm -rf build_x86_64 build_v250
HEPU_GATE_JOBS=4 bash tools/gate64.sh
make -j4
JOBS=4 bash tools/logd_tls_e2e.sh /tmp/hepu_logd_tls_e2e_v065
python3 tools/gen_syscall_doc.py --check
python3 tools/check_docs.py
bash tools/make_single_img64.sh
HEPU_BASE_IMG=/tmp/hepu64_single.img \
HEPU_UEFI_IMG=/tmp/hepu64_uefi.img python3 tools/make_uefi_img.py
```

## 边界

- 32 位 `logd32` 仍只支持 UDP/TCP，遇到 `tls` 配置会关闭远端；32 位号表不登记 242。
- TLS 1.2 仅客户端、单静态会话槽、`TLS_RSA_WITH_AES_128_GCM_SHA256`；每条事件一次完整握手。
- 目标主机名固定为 `dest_ip` 的点分十进制，服务端证书必须带对应 IP SAN/CN。
- `/cfg/tls-ca.der` 仍是单张 DER、首次握手懒加载；轮换、过期检查与失败告警未做。
- 32 位构建仍有 118 条 warning、0 error；本批次未做 warning 清零。
- UEFI 镜像沿用既有 `tools/make_uefi_img.py` 转换链。发布后已补做 OVMF 干净变量冷启动
  3/3 复核，见 [`evidence-release-gate-v065-2026-12-09/`](../evidence-release-gate-v065-2026-12-09/)。
