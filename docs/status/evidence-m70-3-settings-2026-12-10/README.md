---
title: M70-3 Settings 显示页收口证据（2026-12-10）
status: active
sys_version: 0.68.1+（未发版）
updated: 2026-12-10
owner: status
source_of_truth: docs/planning/M70_DISPLAY_MODES_PLAN_2026-12-10.md
supersedes: null
---

# M70-3 Settings 显示页收口

## 变更

- 分辨率按钮不再写死 4 档：无运行时后端时从引导器写的 `0x6100` 固件模式表填充；
  去重后取前 4 条（此前末位恒为 `2048x1536`，多数固件根本没有）。
- 删除过时文案"推荐：需要 EDID（当前未检测到）"，改为实时的
  `Current: <w>x<h> <bpp>bpp`（新增 `gfx64_present_bpp()`）。
- "Firmware:" 行按 (w,h) 去重（cirrus 上原会印成
  `640x480, 640x480, 800x600, 800x600`，同分辨率不同 bpp 各占一条）。
- 前缀 `固件模式` → `固件支持`，避免与"可选模式"混淆。

## 结果

| 场景 | 画面 | 截图 |
|---|---|---|
| QEMU `-vga std` 1920×1080 | 运行时列表 `1920x1080, 1600x1200, 1280x1024, 1152x864`，按钮同列表，`Current: 1920x1080 32bpp`，提示 `Applies now (Bochs VBE).` | `shots/settings_display_1920x1080.png` |
| 同上点 `1280x1024` | **不重启**切到 1280×1024：串口 `[DISPLAY] live mode 1920x1080 -> 1280x1024 rc=0`，窗口与 Dock 重新布局，`Current: 1280x1024 32bpp` | `shots/settings_live_switch_1280x1024.png` |
| QEMU `-vga cirrus` 1024×768×16 | `Firmware: 640x480, 800x600, 1024x768, 1280x1024`（已去重），`Current: 1024x768 16bpp`，提示 `Reboot to apply; no runtime switch.` | `shots/settings_display_cirrus_1024x768.png` |

## 未覆盖

- 无 dispi 环境点击分辨率按钮只写配置、需重启；未做重启后的回读验证（属于 M70-1 的 legacy 解析 `HEPBOOT.CFG`）。
- 真机 VBE PMI 仍未实现。

## 追加（同日）

- UI Scale 下方新增口径说明 `默认 100%；无 EDID 时不自动放大。`
  （对应 D3：不再用"低分辨率强制 150%"补偿），截图 `shots/settings_display_100pct_note.png`。
- `tools/audit_ui_layout.py` 的 `settings-display-controls` 规则随之更新：
  原来要求代码里存在"推荐：需要 EDID"这句话（防止空头推荐），现在改为要求写明
  "无 EDID 时不自动放大"的默认口径。
