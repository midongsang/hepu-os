---
title: evidence-v0690-release-2026-12-11
status: active
sys_version: 0.69.0
updated: 2026-12-11
owner: status
source_of_truth: null
supersedes: null
---

# v0.69.0 发布证据（多分辨率与 EDID）

## 资产

| 资产 | 大小 (B) | SHA256 |
|---|---|---|
| `hepu64_single.img` | 268435456 | `b25510a9b0bca4749cba3db0896c4fed101d7aa52ebdbf7130837e341e525a8a` |
| `hepu64_uefi.img` | 310395904 | `deef792894dacf2a1e774b5976d7768ddfa89eb7f2ba2e5c478622ade31e0fc9` |
| `manifest.json` | 491 | 见 `raw/manifest.json` |
| `SHA256SUMS` | 166 | 见 `raw/SHA256SUMS` |

提交 `ccda9a2b1f4b5ee207052c6a788fed158aa45133`，tag `v0.69.0`，
Release <https://github.com/midongsang/hepu-os/releases/tag/v0.69.0>。

构建：`JOBS=8 bash tools/release_build.sh`，产物固定落在 `dist/v0.69.0/`；
门禁直接验证该目录字节（`raw/release-gate.log`）。

## 门禁

| 对象 | 结果 |
|---|---|
| Legacy 发布镜像 | 10/10 `GATE64: PASS`（shell UP、shell SMP2、desktop SMP2） |
| UEFI 发布镜像 | 3/3 干净变量冷启动，`graphical=True`、`panic=False` |
| `check_docs` | 0 error |
| `RELEASE-BUILD` / `RELEASE-GATE` | PASS |

本轮 10 次 legacy 一次通过，没有触发 `GATE-FLAKE-01`。

## 上传与回读

- 首次 `gh release create` 上传后，GitHub API 返回的两个大镜像 digest 与本地不一致
  （`single` 为 `1d1a…`、`uefi` 为 `028b…`），小文件一致；判定仍是大文件上传损坏。
- 用 `gh release upload --clobber` 逐个重传后，API digest 全部等于本地 SHA-256：
  `single` `b25510…`、`uefi` `deef79…`、`manifest.json` `ce7054…`、`SHA256SUMS` `98866a…`。
- 公开链接下载 `hepu64_single.img` 整份复算为 `b25510…`，与 `SHA256SUMS` 一致；
  `hepu64_uefi.img` 由 API digest 校验（GitHub 存储侧计算），未再整份下载。

## 内容

- 引导期模式探测：legacy `4F01` 枚举 + 偏好表试设 + `0x6100`；UEFI GOP 枚举 + 评分；内核读表去重、面积降序、当前模式必入。
- EDID：legacy `4F15` 读 128B DTD 写 `0x6200`；UEFI ACTIVE/DISCOVERED 协议写同一块；桌面显示 `Monitor preferred` 与 DPI。
- 即时切：有 dispi 时 Settings 直接切；无 dispi 时写 LBA32 请求扇区，重启由 stage2 优先试设并提示 `Reboot to apply`。
- 缩放：默认 100%，仅 EDID 物理尺寸且 DPI>200 才 150%。
- 32 位：接受 16/24/32bpp 引导模式，绘制 32bpp、扫描输出逐行转换；修 dispi 与引导记录不一致的重复条纹。
- 模式表：UEFI 与 legacy fallback 都按面积保留/排序，当前模式必入，修 1920×1080 被挤出列表。

## 边界

- 真机 legacy 的 VBE PMI 运行时切换未实现；本版真机按“写请求扇区 + 重启生效”交付，QEMU dispi 路径可即时切。
- UEFI EDID 解析已实现，但 QEMU OVMF 不暴露 `EFI_EDID_ACTIVE/DISCOVERED`，仅真机可验。
- 候选模式上限 2560×1440；4K EDID 首选会回落到 1920×1080。
- `HEPBOOT.CFG` 的 `resolution=` 解析未做，legacy 走 LBA32。
- 32 位桌面鼠标驱动未生效，32 位 Settings 显示页无法用点击取证。
- LBA32 请求会持续压过 EDID 首选与自动挑最佳，直到用户再次修改；UI 暂不展示“已保存的请求”。
