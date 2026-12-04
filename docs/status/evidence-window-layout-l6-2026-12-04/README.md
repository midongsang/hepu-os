# L6 全屏模式与恢复证据（2026-12-04）

对应路线：[`WINDOW_LAYOUT_ROADMAP_2026-12-03.md`](../../planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md) L6；规范：[`WINDOW_LAYOUT_SYSTEM.md`](../../architecture/WINDOW_LAYOUT_SYSTEM.md)。

## 结论（64 位运行时）

L6 的 64 位出口判据全部通过：

- 普通 → 沉浸全屏 → 普通：`720x460 -> 1920x1106 -> 720x460`，矩形误差 0。
- 最大化 → 沉浸全屏 → 最大化：`1920x1024 -> 1920x1106 -> 1920x1024`，退出后仍是 `MAXIMIZED`。
- 系统栏隐藏/恢复：全屏截图中顶栏、灵动岛、Dock、时钟、天气、侧栏全部消失；退出后原样恢复。
- 内容全屏：`gradient.png` 等比放大到 `1620x1080` 并居中，不拉伸、不裁底；画布底色为黑，左右各留 150px 黑边；工具栏不常驻；鼠标移到屏幕上缘临时显示文件名与 `F8 / Esc: exit full screen`，鼠标停留不动 3 秒后自动隐藏，移开立即消失。
- 键盘与标题栏入口：`F8` 进入/退出，`Esc` 退出；标题栏第 4 个按钮可进入全屏。
- 退出全屏后的输入链路：`hsinput.c` 在全屏时不再把 `Esc` 截给 `shell64_run()`，桌面先消费退出。

## 运行时环境

- QEMU `qemu-system-x86_64`，`-vga std`，1920×1080，512MB，无 KVM（TCG）。
- `-usb -device usb-tablet` 注入绝对坐标；串口写 `serial.log`。
- 64 位内核：`build_x86_64/hepu-kernel64.bin`；镜像 `/tmp/hepu_l6.img`（256MB，ext2 内含 `/usr/share/samples/gradient.png` 与 `viewer-demo`）。
- UI scale 100%，全屏几何 `x=0, y=-26, w=1920, h=1106`，客户区从屏幕 y=0 开始。

## 截图

### Terminal（沉浸全屏）

| 文件 | 内容 |
|---|---|
| `01_terminal_default.png` | 普通窗口 720×460，四个标题栏按钮（全屏/最小/最大/关闭） |
| `02_terminal_immersive_fullscreen.png` | F8 进入，1920×1106；系统栏全部隐藏，终端内容铺满 |
| `03_terminal_restored.png` | Esc 退出，720×460，顶栏/Dock/侧栏/时钟/天气恢复 |
| `04_terminal_titlebar_button_fullscreen.png` | 点标题栏第 4 个按钮进入全屏，验证鼠标入口 |
| `05_terminal_titlebar_button_restored.png` | Esc 退出，恢复普通窗口 |
| `06_terminal_maximized.png` | 工作区最大化 1920×1024（顶栏与 Dock 仍显示） |
| `07_terminal_maximized_fullscreen.png` | 最大化状态下 F8 进入全屏 |
| `08_terminal_maximized_restored.png` | Esc 退出后回到 1920×1024 最大化状态 |

### Image（内容全屏）

`gradient.png` 为 96×64 彩色渐变，避免用壁纸图时“全屏像壁纸”的误判。

| 文件 | 内容 |
|---|---|
| `09_image_default.png` | 普通 Image 680×520，渐变图等比显示 |
| `10_image_content_fullscreen.png` | 内容全屏：渐变图 1620×1080 居中铺满高度，左右各 150px 黑边；无标题栏/边框/常驻工具栏 |
| `11_image_content_overlay.png` | 鼠标在屏幕上缘时临时显示 `gradient.png` 与 `F8 / Esc: exit full screen` |
| `11b_image_content_overlay_autohidden.png` | 鼠标停在上缘不动 3 秒后 OVERLAY 自动隐藏 |
| `12_image_content_restored.png` | Esc 退出，680×520，标题栏与文件列表恢复 |

### Viewer（沉浸文本全屏）

| 文件 | 内容 |
|---|---|
| `13_viewer_default.png` | Viewer 600×480，60 行样本显示第 1–26 行 |
| `14_viewer_immersive_fullscreen.png` | 沉浸全屏 1920×1106，显示第 1–60 行；字号不变，只是可用行数增加 |
| `15_viewer_immersive_restored.png` | Esc 退出，600×480，恢复第 1–26 行视图 |

> 全屏下 60 行全部可见，`PgDn` 无可滚动余量，因此未单独放大滚动前后的截图。

## 日志

| 文件 | 内容 |
|---|---|
| `serial-terminal.log` | `[WM] fullscreen enter/exit`，普通窗口往返 |
| `serial-titlebar-max.log` | 标题栏按钮、最大化→全屏→最大化串口状态 |
| `serial-image-content.log` | `mode=content` 进入/退出，`restore=normal` |
| `serial-viewer-immersive.log` | `mode=immersive` 进入/退出，`restore=normal` |
| `gate.log` | `bash tools/gate.sh`：`[7/7] GATE: PASS` |
| `host-tests.log` | 主机测试 20 通过 / 3 既有失败（`uaccess`、`fsck`、`utf8`，与 L5 相同） |
| `build32.log` / `build64.log` | 32/64 位构建日志 |
| `docs-check.log` | `python3 tools/check_docs.py`：0 警告 0 错误 |

## 边界

- L6 的**运行时**取证在 64 位内核完成；32 位内核完成构建与统一门禁，但当前 QEMU 的 USB tablet 绝对坐标事件没有在 32 位桌面命中窗口（键盘可解锁并启动到桌面）。32 位全屏交互未做运行时验收，代码路径与 64 位共用，风险保留到 L7 矩阵阶段处理。
- 同一时刻只允许一个全屏窗口；进入另一个窗口全屏时会先退出旧全屏，并收起控制中心/电源菜单/电池面板/右键菜单。
- 内容全屏临时 OVERLAY 只响应“鼠标在屏幕上缘”，不是常驻工具栏；P1 不提供多窗口全屏并列。
- L6 不改变通知气泡策略：系统通知仍按原有 OVERLAY 规则绘制。
