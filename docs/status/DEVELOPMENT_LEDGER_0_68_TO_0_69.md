---
title: 0.68.1 → 0.69.0 开发台账
status: active
sys_version: 0.69.1
updated: 2026-12-11
owner: status
source_of_truth: docs/status/OPEN_BUGS.md, docs/status/VERSIONING.md
supersedes: null
---

# 0.68.1 → 0.69.0 开发台账

## 用途与边界

本台账记录 `0.68.1` 之后、`0.69.0` 正式发布之前的开发期变更。`M69` 已作为 `0.68.1`
hotfix 发布；`M70` 是内部里程碑，不绑定 `v0.70.0`，批次出口按“含新功能 → minor”收口到
`0.69.0`。

- `OPEN_BUGS.md` 仍是 bug 状态与证据的事实源；本台账只引用编号。
- `VERSIONING.md` 只记录正式版本；`0.69.0` 收口时新增历史条目。
- 每个 `feat` / `fix` / `hardening` 提交至少登记一行；里程碑出口要有门禁或截图证据。

## 记录字段

| 字段 | 写法 |
|---|---|
| 日期 | `YYYY-MM-DD` |
| 里程碑 | `M70` / `hotfix` |
| 类型 | `feat` / `fix` / `hardening` / `docs` / `release` |
| 编号 | `M70-1` … `M70-5b`；无编号写主要范围 |
| 提交 | 7–12 位 commit SHA |
| 影响 | 一句话说明改了什么、影响谁 |
| 验证 | 门禁、探针、E2E、截图或证据目录 |
| 归属 | `0.69.0` |

## 基线

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| 2026-12-10 | 基线 | release | — | `3b87f69` | 0.68.1 正式发布（16bpp 扫描输出） | Legacy 10/10、UEFI 3/3 | 已发布 |

## M70：多分辨率与 EDID

范围：三条启动路径共用引导期模式探测、统一模式表与 EDID；Settings 显示页收口；
能即时切就不重启；32 位图形补齐 16/24bpp。

| 日期 | 里程碑 | 类型 | 编号 | 提交 | 影响 | 验证 | 归属 |
|---|---|---|---|---|---|---|---|
| 2026-12-10 | M70 | feat | M70-1 | `e9f5308` | legacy stage2 `4F01` 枚举候选、按偏好表试设、写 `0x6100`；内核读表并校验运行时模式 | std `candidates=0033`、cirrus `0007`，1920×1080 / 1024×768×16 进桌面 | 0.69.0 |
| 2026-12-10 | M70 | docs | M70-1 | `aafa518` | 模式探测证据与 README | `shots/` 锁屏截图 | 0.69.0 |
| 2026-12-10 | M70 | feat | M70-3 | `e709c7b`、`7e3ac1f` | Settings 显示页改为 Current/Firmware/Runtime，按钮从模式表填充，操作结果显示 | 1920→1280×1024 不重启生效 | 0.69.0 |
| 2026-12-10 | M70 | feat | M70-2b | `a238f67`、`6503c71` | 无 dispi 时写 LBA32 请求扇区，stage2 重启优先试设，UI 提示 `Reboot to apply` | cirrus 1280×1024 重启后 `req picked=0500x0400x0010` | 0.69.0 |
| 2026-12-10 | M70 | fix | M70-4 | `1061be2`、`e9f3eb0` | 32 位接受 16/24bpp 引导模式，绘制 32bpp + 逐行扫描转换；修 dispi 与引导记录不一致的条纹 | std 1920×1080×32、cirrus 1024×768×24 / 800×600×24 / 1280×1024×16 | 0.69.0 |
| 2026-12-11 | M70 | feat | M70-5 | `9ed5884` | legacy stage2 读 EDID 写 `0x6200`，桌面 `Monitor preferred`、DPI 自动缩放；32 位引导模式与 dispi 一致性修复 | std EDID 1024×768/100 DPI、无 EDID 回退 1920×1080 | 0.69.0 |
| 2026-12-11 | M70 | feat | M70-5 | `cd1846f` | UEFI 先 ACTIVE 再 DISCOVERED 读 EDID，`UINT32` 解析 DTD，写同一 `0x6200` | OVMF 无 EDID 不误报，桌面正常 | 0.69.0 |
| 2026-12-11 | M70 | fix | M70-5b | `953689e` | UEFI/legacy 模式表按面积保留前 16、排序、当前模式必入，修 1920×1080 被挤出列表 | UEFI `Runtime: 1920x1080, 1280x1024, 1280x960, 1360x768` | 0.69.0 |
| 2026-12-11 | M70 | docs | — | `9235259` | 记录 `GATE-FLAKE-01` 又一次同点抖动 | 同镜像复跑 PASS/FAIL 记录 | 0.69.0 |

## 出口

- 32/64 全量门禁与布局审计；发布资产走 `tools/release_build.sh` + `tools/release_gate.sh`。
- 真机 VBE PMI 运行时切换不在本版范围；legacy 真机按“写 LBA32 + 重启生效”交付。
