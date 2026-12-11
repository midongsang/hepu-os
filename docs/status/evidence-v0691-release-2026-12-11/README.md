---
title: evidence-v0691-release-2026-12-11
status: active
sys_version: 0.69.1
updated: 2026-12-11
owner: status
source_of_truth: null
supersedes: null
---

# v0.69.1 发布证据（M70 收口：4K 缓冲与显示请求）

## 资产

| 资产 | 大小 (B) | SHA256 |
|---|---|---|
| `hepu64_single.img` | 268435456 | `d9be978a3566c889ef95f777291af6c4f0ee32048a5116ae526f2cf4cb5461b0` |
| `hepu64_uefi.img` | 310395904 | `1e2a56298331d2d60e2c318b9a1733dbeb1c5519c874c2904ccc29af1073f654` |
| `manifest.json` | 491 | `f5d765cd9d752b2c5cbc1eeb142c4a0e702dbaf38303556ed9bcc106fb14f917` |
| `SHA256SUMS` | 166 | `20d50cf6f36cc8d27a3317fe7452e557ce27ca970bb7875349cfce89549a79e5` |

提交 `b081bc1c04653baa0ede4a6adb7f847d8a9fbd4d`，tag `v0.69.1`，
Release <https://github.com/midongsang/hepu-os/releases/tag/v0.69.1>。

构建：`JOBS=8 bash tools/release_build.sh`，产物固定落在 `dist/v0.69.1/`。
首次门禁在 legacy run 9 触发 `GATE-FLAKE-01`（shell SMP2 `fork_sig_test` 超时，
串口随后实际 PASS）；同字节重跑完整 `release_gate.sh` 后 Legacy 10/10、UEFI 3/3 全过。
发布资产未重建，哈希以上表为准。

## 上传与回读

- tag push 触发 `.github/workflows/release.yml`；该工作流在 Release 创建后重建镜像并用
  `softprops/action-gh-release` 覆盖了四个资产和 Release 说明。首次 API digest
  （`single` `445dc1…`、`uefi` `a16efd…`）对应 CI 重建字节，不是传输损坏。
- 工作流结束后用 `gh release upload --clobber` 逐个恢复本地验证字节；API digest 全部回到
  本地 SHA-256：`single` `d9be978a…`、`uefi` `1e2a5629…`、`manifest.json` `f5d765cd…`、
  `SHA256SUMS` `20d50cf6…`。
- Release 说明被 action 覆盖为自动文案，工作流结束后用 GitHub API `PATCH` 恢复。
- 公开链接整份下载两个镜像后复算 SHA-256，与 `SHA256SUMS` 一致。

## 门禁

| 对象 | 结果 |
|---|---|
| Legacy 发布镜像 | 10/10 `GATE64: PASS`（shell UP、shell SMP2、desktop SMP2） |
| UEFI 发布镜像 | 3/3 干净变量冷启动，`graphical=True`、`panic=False` |
| `check_docs` | 0 error |
| `RELEASE-GATE` | PASS（重跑，见 `raw/release-gate-retry.log`） |

## 内容

- 64 位后台缓冲按需增长：1080p 8.3MB、1440p 14.7MB、4K 33MB；旧缓冲不释放，只向上增长。
- 运行中 1080p → 4K：切模式前扩容，切后只补新增 LFB 页表映射；实测 `lfb map pages=0x17BB fail=0`、`rc=0`。
- stage2 VBE 候选上限放宽到 3840×2160；UEFI GOP 评分不再对 4K 扣分。
- 32 位候选封顶 1920×1080，避免 33MB 分配失败回退 8.3MB 越界。
- Display 页同时读取 LBA32 `HPDM` 与 ESP `HEPBOOT.CFG` 的 `resolution=`，显示 `Saved request` + `Clear`；ESP 清除只删该行，保留其他引导配置。

## 边界

- 4K 需要 QEMU `vgamem_mb=64`；默认 16MB vgamem 下 dispi 拒绝 4K。
- UEFI GOP 的 4K 选择无法在 OVMF 构造，未做启动实测；UEFI 评分仍优先 1080p，4K 由 EDID 首选/请求/`resolution=` 进入。
- 32 位按设计不做 4K；如以后要支持，需先补运行期 VBE 设模式或可靠降级。
- 真机 legacy 的 VBE PMI 运行时切换仍未实现；本版真机按“保存请求 + 重启生效”交付。
- UEFI EDID 解析已实现，但 QEMU OVMF 不暴露 EDID 协议，仅真机可验。

## 证据

- `docs/status/evidence-m70-7-4k-2026-12-11/`
- `docs/status/evidence-m70-7c-hepboot-cfg-2026-12-11/`
- 本目录 `raw/`：构建日志、门禁重跑日志、UEFI 日志、`SHA256SUMS`、`manifest.json`、
  `upload-digest.txt`、`public-download.txt`
