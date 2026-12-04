# L8 Settings 屏幕页骨架与滚动（P0）

日期：2026-12-04
范围：`hpdesk.c` Settings → Display（第 4 页）
原则：窗口变大只增加可用空间，不放大字号/控件；本轮不碰显示驱动。

## 本次做了什么

- Display 页改为 Windows 设置式分组骨架：页标题、说明、分隔线、四个分组小标题（缩放与布局 / 显示器分辨率 / 显示方向 / 显示选项）。
- 左侧 8 项导航加矢量图标：外观、面板、系统、关于、显示、账户、电池、输入；选中态直接换前景色，不依赖主题底色。
- 内容进入 `SCROLL` 视口：`rx`、`geom.ry`、`cw`、`view_h` 固定，内容按 `view_top - g_disp_scroll` 绘制；渲染前裁到视口，渲染后恢复整窗裁剪。
- 滚轮在 `hpdesk_update_wheel()` 最前消费，指针只在内容视口内接管，避免终端/系统工具先吃滚轮，也避免误触全局 UI 缩放。
- 设置页点击新增 `disp_hit` 视口守卫；旧的 `y >= g_disp_res_btn_y` 无上界命中被收口。
- 切换 Settings 页签时 `g_disp_scroll = 0`，不保留旧页滚动。
- 保留现有分辨率档位（写 `HEPBOOT.CFG`，重启生效）、UI Scale 四档、屏保 Off/1/5/10、窗口阴影、光标主题的真实交互。
- 固件模式表为空时显示 `Available: (firmware list unavailable)`，不再留空行。

## 明确未做（留给后续）

- 通用 dropdown / toggle / accordion 控件层；缩放下拉、分组展开/收纳。
- 分辨率只读列表的“推荐”标记、不可用灰显；当前只有硬编码四档 + 固件模式表只读展示。
- 真实运行时分辨率切换（VBE/EDID、framebuffer 重设、全窗口重排），单独立项。
- Settings 搜索框。

## 运行取证

- 100%：1920×1080，`/display.conf scale=100`，Settings 600×560；缩窗到 480×440 进入 COMPACT。
- 200%：1920×1080，`/display.conf scale=200`，Settings 启动即 1200×920；只拖右边缘缩到 960×920。
- 滚动 3 格后点击 100% 档，串口打印 `[SETTINGS] ui scale = 100%`，证明滚动后的命中坐标已同步。
- 200% 启动日志仍有既有 `KHEAP OOM`（`used=31764KB`），上次 200% 证据同样存在；页面渲染/滚动/点击不受影响，不属本次回归。

## 截图

| 文件 | 条件 |
|---|---|
| `01_100_display_600x560.png` | 100%，600×560，屏幕页首屏 |
| `02_100_display_scrolled.png` | 100%，滚轮下滚 3 格 |
| `03_100_click_after_scroll.png` | 100%，滚动后点 100% 档 |
| `04_100_compact_480x440.png` | 100%，480×440 COMPACT |
| `05_100_compact_drawer.png` | 100%，COMPACT 抽屉打开 |
| `06_200_display_1200x920.png` | 200%，1200×920 |
| `07_200_compact_960x920.png` | 200%，960×920 COMPACT |
| `08_200_scrolled.png` | 200%，滚轮下滚 3 格 |

## 验证

- `build32.log` / `build64.log`：32/64 位构建 0 error。
- `audit.log`：`AUDIT: PASS (0 error, 0 warning)`，新增 `settings-display-scroll`。
- `matrix.log`：612 单元格 PASS。
- `check_docs.log`：0 warns 0 errors。
- `gate.log`：统一门禁 `[8/8] GATE: PASS`。
- `l8-display.diff`：本次代码与文档差异。
- `SHA256SUMS`：全部证据 SHA256。
