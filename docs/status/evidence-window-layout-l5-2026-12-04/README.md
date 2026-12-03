# L5 窗口布局迁移证据（2026-12-04）

本目录记录窗口布局子路线 **L5：Image/Viewer + Device/Disk/Log 系统工具迁移** 的代码改动、运行时截图和门禁结果。

规范：[`docs/architecture/WINDOW_LAYOUT_SYSTEM.md`](../../../architecture/WINDOW_LAYOUT_SYSTEM.md)  
路线：[`docs/planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md`](../../../planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md)

## 结论

**L5 通过。** 四个系统工具与 Image/Viewer 的字号、边距、行高、按钮尺寸只跟随 UI DPI；窗口变大或变小只改变可见内容空间，不再按窗口比例整体缩放。Device/Disk/Log 的绘制和命中使用同一套几何函数，Disk 按钮点击已在运行时验证生效。顺带修复了窗口 surface 下 PNG 位图不显示与红蓝互换的通用绘制缺陷。

## 代码改动

### 1. `kernel/arch/x86_64/hs_systools64.c`

- 删除 `ST_BASE_DEV_W/H`、`ST_BASE_DISK_W/H`、`ST_BASE_LOG_W/H`、`st_dev_sc/st_disk_sc/st_log_sc` 和 `SD/SK/SL` 宏。
- 新增 `st_u(v) = hs_ui_sx(v)`：所有字号、间距、圆角、控件尺寸从 UI DPI 取值。
- 新增 `st_content(w,&cx,&cy,&cw,&ch)`：客户区内容矩形的唯一来源。
- 新增 `st_dev_tab_rect(w,i,&x,&y,&bw,&bh)`：Device 三个标签页的位置与尺寸唯一来源；标签文字按实际字符串宽度居中。
- `st_disk_button()` 的圆角、文字偏移、字号全部改为 `st_u()`。
- `hs_systools_click()`：
  - Device/Disk/Log 先判断 `st_content()`；
  - Device 三个标签逐个用 `st_dev_tab_rect()` 命中，与渲染同源；
  - Disk 三个按钮继续使用 `st_disk_btn[]`，但按钮矩形由 `st_u()` 生成；
  - Log 内容区吞掉点击，不穿透到标题栏。

### 2. `kernel/shared/desktop/hs_apps.c`

- 删除 `v_base_w` 及打开 Image/Viewer 时的赋值。
- 新增 `v_u(v) = hs_ui_sx(v)` 与 `#define VC(v) v_u(v)`，替换旧的比例公式。
- Image/Viewer 的标题、边距、可用图像区、行高、字符宽、状态栏位置只跟 UI DPI。
- 图像仍按可用区域等比缩放并居中：窗口变大只增加留白，不拉伸；窗口缩小到最小尺寸仍保持原始宽高比。

### 3. `kernel/arch/x86_64/gfx64.c`（通用修复）

- `gfx64_blit_rgba()` 在窗口 surface 渲染时改用 `g_rt_buf / g_rt_w / g_rt_h`，并减去 `g_rt_ox / g_rt_oy`；修复“PNG 解码成功但窗口全空白”。
- `gfx64_blit_rgba()` 与 `gfx64_blit_rgba_opaque()` 的像素写入改为帧缓冲实际字节序 `0xFF000000 | R | G<<8 | B<<16`（内存布局 `0xXXBBGGRR`），修复红蓝互换。

> 该修复不限于 Image/Viewer：所有经窗口 surface 绘制的 RGBA 位图都会受益，属于通用渲染路径修正。

## 运行时验收

| 应用 | 默认 | 窗口变大 | 窗口变小/最小 | 结果 |
|---|---|---|---|---|
| Device Manager | 720×520 | 最大化铺满工作区；还原回 720×520 | 600×400 | 字号、标签、行高不变；点击 USB/Drivers 标签均正确切换，绘制/命中共源 |
| Disk Manager | 720×540 | — | 600×400 | 三按钮完整可用；点击 `Mount USB` 后状态变为 `Mount failed (no USB storage)`，证明命中生效 |
| Log Viewer | 780×540 | — | — | 打开正常；当前 klog 仅 7 行/777 字节，无法做真实滚动验收 |
| Image | 680×520 | — | 400×300 | `wallpaper-1.png` 显示为正确棕色渐变；图像 384×216 等比居中，无拉伸、无红蓝互换 |
| Viewer | 600×480 | — | 420×320 | 60 行文本样本正常显示；`PgDn` 从第 1 行翻到第 27 行；最小尺寸字号不变，只减少可见行数并按窗口宽换行 |
| 32 位桌面 | — | — | — | 启动与 Settings 首屏正常，共享布局代码未回归 |

截图清单：

- `01-device-default.png`：Device 默认 720×520。
- `02-device-maximized.png`：Device 最大化铺满工作区，顶栏与 Dock 保留。
- `03-device-restored.png`：最大化后还原到 720×520。
- `04-device-minimum.png`：Device 最小 600×400。
- `05-disk-default.png`：Disk 默认 720×540。
- `06-disk-mount-failed.png`：点击 `Mount USB` 后的失败状态。
- `07-disk-minimum.png`：Disk 最小 600×400，三按钮仍完整。
- `08-log-default.png`：Log 默认 780×540。
- `09-image-default.png`：Image 默认 680×520，棕色渐变。
- `10-image-minimum.png`：Image 最小 400×300，16:9 居中。
- `11-viewer-default.png`：Viewer 默认 600×480，第 1–26 行。
- `12-viewer-scrolled.png`：`PgDn` 后第 27–52 行，状态栏显示 `line 27`。
- `13-viewer-minimum.png`：Viewer 最小 420×320，字号不变、可见行数减少。
- `14-desktop-32bit.png`：32 位启动到 Settings。
- `15-device-usb-tab.png`：点击 Device 的 USB 标签后正确切换，标签文字居中。
- `16-device-drivers-tab.png`：继续点击 Drivers 标签后正确切换，驱动列表按 UI DPI 行高渲染。

## 构建与门禁

| 项 | 结果 | 日志 |
|---|---|---|
| 32 位构建 | PASS，0 error | `build32.log` |
| 64 位构建 | PASS，0 error | `build64.log` |
| 主机测试 | 通过 20 / 失败 3；3 项为既有失败（`uaccess` 缺 `vmm64_cow_break`、`fsck` 的 `check_inode` 参数过少、`utf8` 源文件不存在），与 L4 基线一致 | `host-tests.log` |
| 统一门禁 | `[7/7] GATE: PASS`；含 32/64 构建、VFS 跨启动、带盘冒烟、kunit 连续 3 次、64 位 shell UP/SMP2 与 desktop SMP2 | `gate.log` |

复现命令：

```bash
bash tools/host-tests/run_host_tests.sh
bash tools/gate.sh
```

## 边界与未完成

- Log Viewer 当前 klog 只有 7 行，本轮只验证打开布局，未验证长日志滚动到底。
- Viewer 的 60 行 `viewer-demo` 是测试写入镜像的 ASCII 样本，不是产品自带文档。
- 32 位只做启动与 Settings 首屏回归；交互取证在 64 位完成。
- L6 全屏（沉浸/内容、系统栏隐藏与恢复）尚未实现；`HS_WINDOW_STATE_FULLSCREEN` 仍只有枚举。
- Terminal caret 仍保留 1 处 `hs_win_k`，按路线归 L7 清零。
