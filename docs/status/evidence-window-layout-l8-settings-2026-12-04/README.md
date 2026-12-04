# L8 Settings COMPACT 导航抽屉取证

日期：2026-12-04
基线：`042f495`（L8 Files 路径栏）
范围：`kernel/shared/desktop/hpdesk.c`、`tools/audit_ui_layout.py`

## 问题

Settings 的默认窗口宽 600 DIP，最小宽 480 DIP。旧布局固定保留 140 DIP 左导航，最小窗口下内容只剩 `480 - 160 = 320 DIP`，卡片和色板被挤压；窗口继续缩小时只能缩字号或裁内容，违背“窗口尺寸只决定可用空间，字号只跟 UI DPI”。

## 方案

- 用 `hs_ui_classify_width_px(w->width, g_ui_scale_pct)` 判断 `HS_UI_SIZE_COMPACT`（严格 `< 600 DIP`）。默认 600 DIP 仍走 REGULAR，最小 480 DIP 进入 COMPACT。
- COMPACT 隐藏固定左栏，改为左上 28 DIP 菜单按钮 + 覆盖式 120 DIP 抽屉；抽屉展开时不压缩内容宽度，关闭时不占布局。
- 菜单/抽屉矩形只由 `hs_settings_menu_geom()` / `hs_settings_drawer_geom()` 产出，渲染和命中同源。
- 点击优先级：菜单按钮 → 抽屉项 → 点抽屉外先关闭并消费，不穿透到内容。
- COMPACT 内容区改为 `rx = cx + 36 DIP`、`content_w = 窗口宽 - 52 DIP`（下限 200 DIP），REGULAR 保持原 140/160 DIP 规则。
- 64 位 `hpdesk_handle_click()` 与 32 位 `hpdesk32_settings_click()` 共用同一个 `hs_settings_compact_nav_click()`。

顺带修复 System 页一个既有 200% 缺陷：`ry += SETK(6) * SETK(24) + SETK(10)` 在 200% 下把行距放大 4 倍，导致语言/存储/注册表区被推到窗口外。改为 `SETK(6 * 24 + 10)`，200% 下整页可见。

## 几何

| 项目 | 100%（480×440） | 200%（960×920） |
|---|---:|---:|
| 窗口 DIP | 480×440 | 480×460 |
| 菜单按钮 | `(676,296)` 28×28 | `(392,152)` 56×56 |
| 抽屉 | `(676,328)` 120×260 | `(392,216)` 240×520 |
| 抽屉项 | 高 28、间距 4 | 高 56、间距 8 |
| 内容起点/宽度 | `rx=712`，`428 DIP` | `rx=432`，`428 DIP` |

## 证据

100%：

- `01_100_default_settings600x560.png`：600 DIP 默认，仍是 REGULAR 左栏。
- `02_100_compact_480x440.png`：缩到最小 480×440，左栏消失，菜单按钮出现，内容铺满。
- `03_100_drawer_open.png`：点菜单按钮中心 `(690,310)`，抽屉展开 8 项。
- `04_100_system_after_drawer.png`：点 System 项进入 System 页，抽屉关闭。
- `05_100_outside_click_closed.png`：再开抽屉后点外部，抽屉关闭且不切页。

200%：

- `06_200_default_1200x920.png`：1200×920 默认。
- `07_200_compact_960x920.png`：右边缘拖到 960 宽，进入 COMPACT，字号与控件保持 200%。
- `08_200_drawer_open.png`：240 DIP 宽抽屉，项高 56。
- `09_200_system_after_drawer.png`：System 页完整可见，验证 `SETK(6*24+10)` 修复。

说明：100% 下 QMP 坐标按 1920×1080 整数折算，`(676,296)` 实际落成 `(675,295)`，正好差 1px 落在按钮外；取证统一点按钮中心。200% 只拖右边缘，避免右下角手势误开 About 窗口。

## 验证

- 32/64 构建：0 error。
- 统一门禁 `[8/8] GATE: PASS`：VFS 双阶段 PASS；带盘 p3-security 2/2/0；kunit 连续 3 次 ALL PASS；64 位 shell/desktop SMP2 PASS；布局审计 0 error / 0 warning。
- 612 单元格布局矩阵 PASS。
- 32 位只完成构建与共享点击路径接入；受既有 QEMU 32 位绝对坐标不可靠限制，未做运行时抽屉点击验收，风险与 L6/L7 记录一致。

## 文件

- `l8-settings.diff`：代码与审计改动。
- `serial_100.log` / `serial_200.log`：运行时串口日志，含 `[RESIZE]` 尺寸变化。
- `build32.log` / `build64.log`：构建日志。
- `audit.log` / `matrix.log` / `window_layout_matrix.*`：布局审计与矩阵。
- `gate.log` / `gate64.log` / `smoke32.log`：统一门禁与 64 位运行时日志。
