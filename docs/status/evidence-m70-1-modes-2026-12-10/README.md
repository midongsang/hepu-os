---
title: M70-1 引导期模式探测证据（2026-12-10）
status: active
sys_version: 0.69.1
updated: 2026-12-10
owner: status
source_of_truth: docs/planning/M70_DISPLAY_MODES_PLAN_2026-12-10.md
supersedes: null
---

# M70-1 模式探测证据

## 变更

- `tools/hepboot/x86_64/stage2_64.S`：`4F01` 枚举 `0x100..0x1FF` 建候选表（上限 64），按
  `vbe_pref_tab` 逐档试设，候选写 `0x6100`；修 `serial_puthex16` 末位恒 3 的 bug。
- `kernel/arch/x86_64/gfx64.c`：读 `0x6100`，去重排序，运行时模式表由它提供。

## 结果

| 场景 | 串口 | 桌面 | 截图 |
|---|---|---|---|
| QEMU `-vga std` (SMP2) | `[M70] vbe candidates=0033`、`[M70] picked=0780x0438x0020` | 1920×1080，模式表 6 条 | `shots/std_1920x1080_lock.png` |
| QEMU `-vga cirrus` (SMP2) | `[M70] vbe candidates=0007`、`[M70] picked=0400x0300x0010` | 1024×768×16，模式表 4 条（去重后） | `shots/cirrus_1024x768x16_lock.png` |

std 的模式列表：`1920x1080 1600x1200 1280x1024 1152x864`（前 4 项，UI 上限）。
cirrus 无 dispi，运行时列表为空 → Settings 走"固件模式（只读）+ 写 HEPBOOT.CFG 重启生效"。

## 门禁

- `tools/gate64.sh`：3 次 2 次 PASS（shell UP / shell SMP2 / desktop SMP2）。
- 另 1 次停在早期初始化（APIC/NXE 附近）；用已发布 `v0.68.1` 镜像同命令 4 次里 2 次同样卡住
  → 既有 `GATE-FLAKE-01` 的早期启动变体，与本次改动无关（详见 `docs/status/OPEN_BUGS.md`）。
- `tools/gate.sh`：32 位步骤与布局审计 PASS；`tools/check_docs.py` 0 warn 0 error。

## 未覆盖

- 真机 legacy 的运行时切模式（VBE PMI）未实现，也没有实机验证。
- Legacy 仍不解析 `HEPBOOT.CFG`；EDID 未读取。
