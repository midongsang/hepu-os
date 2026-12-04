# L8 Files 工具栏几何与溢出收口（2026-12-04）

## 范围

本轮只处理 Files 顶部路径栏的确定性缺陷，不包含 COMPACT 导航、工具栏 WRAP/更多菜单、1440p/4K 运行时模式。L8 仍为进行中的体验打磨批次。

修复前三个问题：

1. `hs_files_click()` 中 Search/USB 的点击高度写死 `cy0 + 20`。200% 下路径栏实际高 `FS(20)=40px`，按钮下半区点不到。
2. 按钮宽度按字符数估：`FS(12) * hs_strlen(txt)`。比例字体下估算宽度与绘制宽度不一致，按钮矩形、文字和命中区错位。
3. 路径文本只做固定字符截断（`shown[80]`，取 70 字符），没有按可用像素宽度省略；长路径会压到 Search/USB 按钮。

## 实现

`kernel/shared/desktop/hs_apps.c`：

- 新增 `f_pathbar_geom_t` 与 `f_pathbar_geom()`，一次算出路径栏、Search、USB 的矩形；`f_render()` 和 `hs_files_click()` 共用。
- 新增 `f_text_w()`，优先 `gfx64_measure_text()`，仅在测量失败时回退字符数宽度。
- Search、USB、快捷目录按钮宽度全部改为实测字宽；USB 文案抽成 `f_usb_label()`，渲染和命中共用。
- Search/USB 点击高度改为 `bar.h = FS(20)`，不再出现裸 `20`。
- 新增 `f_ellipsize()`：按 `pathbar.path_w` 逐字符回退并追加 `...`；`path_w` 额外预留 `FS(10)` 呼吸位，吸收字体 advance 与栅格宽度的几像素差。
- 快捷目录渲染与命中共用 `f_quick_btn_w()`。

`tools/audit_ui_layout.py` 新增 `check_files_pathbar()`，静态禁止回归：

- 必须有 `f_pathbar_geom()`，且点击使用 `f_pathbar_geom(f_win)`；
- 必须有 `f_ellipsize()`；
- 禁止 `y >= cy0 && y <= cy0 + 20` 这类裸 20px 点击高度；
- 禁止 `FS(12) * (hs_strlen` 这类字符数估宽。

## 200% 运行时取证

环境：64 位、1920×1080、`/display.conf` 写 `scale=200`。Files 创建尺寸 1560×920。

- Search 按钮物理矩形约 `x=1427..1510`、`y=211..245`。点击 `(1470, 236)`（按钮下半区）后打开底部 `Search:` 输入条，见 `02_search_click_bottom_half.png`。
- Goto 输入 86 字符路径
  `/very/long/nested/path/that/overflows/the/files/pathbar/at/two/hundred/percent/wwwwwww`，
  `Goto OK` 后路径栏在 Search 左侧显示省略号，见 `04_long_path_ellipsized.png`。该目录为空，列表显示 `This folder is empty`，证明导航成功。

## 验证

- 32 位与 64 位构建 0 error。
- `python3 tools/audit_ui_layout.py`：`AUDIT: PASS (0 error, 0 warning)`。
- 200% 运行时（最终内核）：Search 下半区命中、长路径省略均通过；截图取自最终构建。
- `bash tools/gate.sh` 最终结果 `[8/8] GATE: PASS`；64 位 shell UP/SMP2 与 desktop SMP2 全 PASS；布局审计 612 单元格 PASS。完整输出见 `gate.log`，64 位细节见 `gate64.log`。

> 本目录文件哈希见 `SHA256SUMS`；`sha256sum -c SHA256SUMS` 已通过。

## 边界

- 本次不是“工具栏换行/更多菜单”实现；窗口极窄时仍可能隐藏 Search（`search_x < cx + FS(48)` 时 `search_w=0`），USB 保留。
- Files 的 Goto 输入缓冲上限约 96 字符；本轮长路径取证使用 86 字符，未覆盖超长输入被截断的行为。
- 200% 下串口仍有既有 `[KHEAP] OOM` 输出，桌面交互正常；不是本轮引入。
