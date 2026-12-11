---
title: v0.65.0 发布资产复核与门禁证据（2026-12-09）
status: active
sys_version: 0.69.0
updated: 2026-12-09
owner: status
source_of_truth: null
supersedes: null
---

# v0.65.0 发布资产复核与门禁证据

## 结论

`v0.65.0` 的最终线上双镜像已通过发布门禁：

- Legacy 镜像 `hepu64_single.img`：连续 3 次 `gate64` PASS，覆盖 shell UP、shell SMP2、desktop SMP2。
- UEFI 镜像 `hepu64_uefi.img`：连续 3 次从全零 OVMF 变量存储冷启动，进入 64 位图形桌面，
  无 `PANIC` / `EXCEPTION`。
- `tools/check_docs.py`：`warns=0 errors=0`。

最终资产（GitHub Release `v0.65.0`，tag 指向 `0e5b92a`）：

| 资产 | 大小 | SHA-256 |
|---|---|---|
| `hepu64_single.img` | 268435456 B | `b9f95aeb0051f311eb0e6e461fb5cafe0e24f3b1f9ae8a0ddca979a8b667b47d` |
| `hepu64_uefi.img` | 310395904 B | `c1c6c385f921bf9c457e5d535e8a4ff91733ed8a2d8818b85607277b21beaace` |

## 发现并纠正的问题

初次上传的线上资产与发布记录不一致，且 Legacy 镜像无法通过门禁：

- 初次 `hepu64_single.img`：`sha256:8c2a43d5...`，`gate64` 在 `shell-up` 段失败，
  `GATE64: FAIL: serial shell bypass not entered`。
- 初次 `hepu64_uefi.img`：`sha256:4e01bb0d...`。
- 两个资产已于 2026-12-09T02:13Z 用本地已测试的构建替换，替换后 GitHub digest 与
  `docs/status/evidence-v065-release-2026-12-09/raw/images.txt` 的记录一致。

初次摘要与失败日志保留在 `raw/initial-assets.md` 和 `raw/initial-upload-failure.log`，
用于审计，不作为最终资产。

## 复现命令

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
git checkout v0.65.0   # 或使用已构建的同版本资产

HEPU_RELEASE_IMG=/tmp/release_065_fixed/hepu64_single.img \
HEPU_RELEASE_UEFI_IMG=/tmp/release_065_fixed/hepu64_uefi.img \
HEPU_RELEASE_GATE_RUNS=3 \
HEPU_RELEASE_UEFI_RUNS=3 \
bash tools/release_gate.sh
```

输出最后一行应为 `RELEASE-GATE: PASS`。UEFI 段使用全零 OVMF 变量存储；若复用旧变量，
`HepuBootFailCount >= 3` 会按设计强制进入保护模式（文本终端），这不属于发布失败。

## 证据文件

| 文件 | 内容 |
|---|---|
| `raw/SHA256SUMS` / `raw/final-sha256.txt` | 最终双镜像 SHA-256 |
| `raw/final-assets.tsv` | GitHub API 回读的最终资产大小、状态、digest、更新时间 |
| `raw/legacy-run-1.log` ~ `legacy-run-3.log` | 3 轮 Legacy 发布镜像门禁 |
| `raw/uefi.log` | 3 轮 UEFI 干净变量冷启动 |
| `raw/check_docs.log` | 文档一致性检查 |
| `raw/initial-assets.md` / `raw/initial-upload-failure.log` | 初次上传失败与替换审计 |

## 边界

- UEFI 使用 OVMF 4M CODE/VARS、Secure Boot 关闭、`-vga std`、`-smp 2`；未覆盖真机固件、
  Secure Boot、不同 GPU 与 USB 输入设备。
- Legacy 门禁使用 QEMU `-smp 1/2`、`-nic none`；未覆盖真实磁盘控制器与网络设备组合。
- 本复核只验证 `v0.65.0` 发布资产，不替代后续 `M66` 的跨核 clone、日志原子性等源码级回归。
