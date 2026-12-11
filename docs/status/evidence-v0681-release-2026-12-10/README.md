---
title: evidence-v0681-release-2026-12-10
status: active
sys_version: 0.69.1
updated: 2026-12-10
owner: status
source_of_truth: null
supersedes: null
---

# v0.68.1 发布证据（16bpp 扫描输出兼容）

## 资产

| 资产 | 大小 (B) | SHA256 |
|---|---|---|
| `hepu64_single.img` | 268435456 | `08337887c8c04e354b3f4ccbf6f96c79935c50e4845acd1c8aac96363b4ee911` |
| `hepu64_uefi.img` | 310395904 | `51a631c370a8a33640460476f323d3f792634cfa86625a0ba354f93d651fc8d0` |
| `manifest.json` | 491 | `fdea604ae55654e87693031ddfedda2411dfc8e50b095c036dd5c864b72a9765` |
| `SHA256SUMS` | 166 | `59ec8804d1b815478477bca3844cf2dd1d09132f71a066905ab4ddc3cb20c1e8` |

提交 `3b87f69ac69aa639af07799fb5fdb5cde10247db`，tag `v0.68.1`，
Release <https://github.com/midongsang/hepu-os/releases/tag/v0.68.1>。

## 上传与回读

- 首次 `gh release create` 上传的两个镜像在 GitHub 侧 digest 与本地 manifest **不一致**
  （`hepu64_single.img` 线上 digest `3871…`，本地 `0833…`），小文件一致；判定为大文件上传损坏。
- 用 `gh release upload --clobber` 逐个重传后 API digest 全部与本地一致。
- 再用公开下载链接整份重新下载两个镜像，`sha256sum` 与 `SHA256SUMS` 逐字节一致。

## 门禁

| 对象 | 结果 |
|---|---|
| `dist/v0.68.1` 本地字节（首轮） | Legacy 第 10 轮 `fork_sig_test timeout`，其余 9 轮通过 |
| `dist/v0.68.1` 本地字节（同字节重跑） | Legacy 10/10、UEFI 3/3、`check_docs` 0 error → PASS |
| 线上回读字节（`/tmp/v0681_published_gate`） | Legacy 10/10、UEFI 3/3、`check_docs` 0 error → PASS |

首轮那次抖动属既有门禁问题，不是本版引入：用例已在串口打印 `[FSIG] RESULT: PASS`，
`[RESIDENT] tick` 与提示符交织成 `hepu@os:[R~$ ESIDENT]`，导致 harness 重复投递命令后等不到输出。
用已发布的 `v0.68.0` 镜像做 4 次 `gate64 --mode shell --smp 2` 对照，同样 1 次失败
（`sig_test timeout`，同一交织形态）。登记为 `GATE-FLAKE-01`。

## 边界

- 24bpp 转换路径已落地，QEMU 6.2 无 24bpp 扫描模式可实测；
- `font64_draw_char()` 点阵兜底仍按 32bpp；
- Limbo 真机未实测，`CPU n270`（32 位 Atom、无 long mode）无法执行 64 位镜像；
- 多分辨率 / EDID 归 M70。
