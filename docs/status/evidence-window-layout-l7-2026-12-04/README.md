# L7 窗口布局门禁与矩阵证据（2026-12-04）

本目录记录 L7「静态门禁 + 分辨率/缩放/模式矩阵」的收口证据。

## 结论

- 应用代码与桌面 API 中 `hs_win_k` 为 **0 处**：`hpdesk.c` 的定义已删除，`hs_apps.c` 的 Terminal caret 比例公式改为 `hs_ui_sx(16)` + `t_measure_text()`。
- 策略表 **11 条**（Generic + 10 类真实窗口），实际 `hs_window_create_app()` 创建的应用 **10 个**，全部有默认/最小尺寸与全屏位。
- 布局矩阵 **612 单元格全部 PASS**：3 分辨率 × 4 缩放 × 51 格；51 = 5 模式 × 11 条策略减去 4 个无全屏位应用的 4 个全屏格。
- 1080p 手动 **200%** 运行时抽查通过：Settings 创建 `1200×920`、最小 `960×880`；Files 创建 `1560×920`、最小 `1120×720`；Settings 内容铺满并显示 `UI scale 200% / 1920x1080`。
- 统一门禁 `tools/gate.sh` 新增 `[7/8]` 布局审计：`AUDIT: PASS` + `MATRIX: PASS` + `LAYOUT-MATRIX: PASS` 才继续，失败阻断；最终 `[8/8] GATE: PASS`（见本目录 `gate.log`）。
- 已知边界：Files 顶部工具栏在 200% 下偏拥挤（Search/USB 标签贴近），归 L8 工具栏换行（WRAP）。

## 证据文件

| 文件 | 内容 |
|---|---|
| `ui_layout_audit.json` | 静态审计：策略表覆盖、最小尺寸、旧式比例、内容全屏、Terminal caret |
| `window_layout_matrix.csv` | 612 个单元格逐行结果（分辨率/缩放/模式/应用/物理尺寸/DIP/探针） |
| `window_layout_matrix.json` | 同上，含按分辨率/缩放的聚合 |
| `window_layout_matrix.md` | 人读摘要与失败清单（当前无失败） |
| `layout_matrix.log` | 包装脚本的 audit/matrix 退出码与单元格计数 |
| `01_lock_200.png` | 1080p、200% 锁屏首屏 |
| `02_login_200.png` | 200% 登录层（头像、输入框、Unlock、VKB/PWR 均按 2 倍渲染） |
| `03_settings_200.png` | 200% 桌面 + Settings `1200×920`，Appearance 卡铺满，状态行 `UI scale 200% / 1920x1080` |
| `04_files_200.png` | 200% Files `1560×920`，树/列表/工具栏按 UI DPI 渲染 |
| `serial_200.log` | 200% 启动串口：`[DISPLAY] loaded scale=200% (manual)`、`[WM] create Settings 1200x920`、`[WM] layout Settings min=960x880`、`[WM] create Files 1560x920`、`[WM] layout Files min=1120x720` |
| `build32.log` / `build64.log` | 32/64 构建日志 |
| `hosttests.log` | 主机测试：20 通过 / 3 既有编译失败（uaccess、fsck、utf8） |
| `docs_check.log` | `python3 tools/check_docs.py` 结果 |
| `gate.log` | 统一门禁完整输出，`[8/8] GATE: PASS` |
| `SHA256SUMS` | 本目录证据文件校验和 |

## 矩阵口径

- 分辨率：1920×1080、2560×1440、3840×2160。
- 缩放：100/125/150/200%。
- 模式：默认、最小、加宽、工作区最大化、全屏。
- 应用：Settings、Files、Terminal、Editor、Task Manager、Image、Viewer、Device Manager、Disk Manager、Log Viewer、Generic。
- 模型直接复用 `hs_window_create_inner()` 的屏幕夹取（宽 `-40 DIP`、高 `-80 DIP`）、`HS_PANEL_HEIGHT=28` 的上下栏最大化几何，以及各应用渲染函数的 DIP 常数。
- **运行时边界**：当前 64 位内核显示模式固定 `1920×1080`，1440p/4K 没有运行时模式，矩阵是 DIP 几何模型；1080p 的 100% 由 L6 证据覆盖，200% 由本目录 4 张截图覆盖。125%/150% 只做静态矩阵，未单独启动。若后续把分辨率做成启动参数，再补 1440p/4K 实机矩阵。

## 复现

```bash
cd hepu-os
bash tools/regress/window_layout_matrix.sh
bash tools/host-tests/run_host_tests.sh
python3 tools/check_docs.py
bash tools/gate.sh
```

200% 运行时：镜像内 `/display.conf` 写 `scale=200`，启动 64 位单盘镜像；Settings 与 Files 由桌面默认入口打开。截图脚本使用 QMP `screendump` 与 USB tablet 绝对坐标。
