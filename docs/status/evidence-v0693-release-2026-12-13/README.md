# 0.69.3 正式发布门禁证据（2026-12-13）

## 结论

`0.69.3` 正式资产在提交 `96bb924` 上**一次构建、同一份字节验收**通过：

- Legacy 镜像 `gate64` 连续 **10/10 PASS**：每轮包含 shell UP、shell SMP2、desktop SMP2。
- UEFI 镜像用干净 OVMF 变量启动 **3/3 PASS**，均进入 64 位 `hpdesk` 图形桌面。
- `check_docs` **0 error / 0 warn**，当前正式版本仍为 `0.69.1`。
- `tools/release_build.sh` 返回 `RELEASE-BUILD: PASS`，证据目录 `dist/v0.69.3/gate/`。

本次验收字节包含 `96bb924` 的 M0 门禁稳定性修复，因此**取代** `dist/candidate-2026-12-13-desktop3/` 的旧候选。旧候选构建于 `98a263d`，虽然也通过 10/3 门禁，但不包含 M0 修复，不作为发布资产。

## 资产

| 文件 | 大小 | SHA-256 |
|---|---:|---|
| `hepu64_single.img` | 268435456 | `dbd1616f904a519f0be6883fdbf431572293399f872a843e2e6e23d1858772ba` |
| `hepu64_uefi.img` | 310395904 | `af2b6bab324bf56266007840aece5ae3b7091ee3e8da67329d8845486a94b2b0` |
| `hepu32_rootfs.img` | 18874368 | `2ec231c0479b3f0caffb246f499e5d5d49c7fc73e9204454acf4e117495fc5fd` |

`manifest.json`：version `0.69.3`，commit `96bb924bd93c693cdae81fab70107f58055a7f56`，build_time `2026-12-13T18:11:36+0800`，dirty `false`。

## 证据文件

- `legacy-run-1.log` … `legacy-run-10.log`：每轮 `gate64` 汇总，全部 `GATE64: PASS`。
- `uefi.log`：3 轮干净变量启动，全部 `PASS`，串口识别为 `hpdesk`。
- `check_docs.log`：`warns=0 errors=0`。
- `legacy-run10-shell-smp2-serial.txt`：第 10 轮完整串口，含 `[CSTRESS] RESULT: PASS` 与 48/48 KUnit。
- `legacy-run10-desktop-smp2-serial.txt`：第 10 轮桌面串口，含 `[DESKTOP64] Desktop running with mouse support`。
- `uefi-run1-serial.txt`：UEFI 第 1 轮完整串口。
- `SHA256SUMS`、`manifest.json`：发布资产哈希与构建元数据。

## 边界

- 门禁环境为 QEMU TCG，无 KVM（当前云主机无 `/dev/kvm`、CPU 无 `vmx/svm`），KVM/真机 10 次基线仍属 `M0` 未完成项。
- `0.69.3` 尚未打 tag / 发 GitHub Release；按 `R0` 还需 Android Limbo 真机复测（Dock 点击、横向拖动、外接鼠标）与 `hepu.desk=udesk` 端到端启动验证。
- 本次只验证 Legacy 10 轮与 UEFI 3 轮，不替代真机硬件、电源与长稳测试。
