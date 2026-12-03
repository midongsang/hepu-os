# 窗口尺寸、标题栏图标与侧栏把手证据（2026-12-03）

## 范围

本轮是桌面视觉批次，不是改 UI 缩放档位：

- **默认窗口外框实际放大**：Terminal `520x340 → 720x460`，Settings `460x470 → 600x560`，Files `620x380 → 780x500`，Task Manager `520x380 → 680x480`，Editor `640x440 → 820x560`，Image `520x420 → 680x520`，Viewer `460x400 → 600x480`，Device Manager `560x400 → 720x520`，Disk Manager `560x420 → 720x540`，Log Viewer `620x420 → 780x540`，通用占位窗口 `560x400 → 640x480`。
- **终端字号与窗口解耦**：终端固定 16px（随 UI scale 缩放），窗口变高只增加可见行数；输入行、光标宽度按实际字体测宽，不随窗口外框同比放大。
- **标题栏图标统一**：所有浮动窗口的标题栏从自绘矢量图标切到用户提供的 32x32 线性图标位图集（`kernel/shared/desktop/hs_icons_data.h`），显示 18px；与左侧应用抽屉使用同一套映射。
- **左侧侧栏把手颜色**：收起态把手从固定浅紫 `#E7E3F6` 改为跟随主题表面色，边框和箭头使用主题前景色；纸面/深色主题下不再出现突兀色块。

## 验证

- 32 位镜像启动成功，串口确认 `[EDESKTOP] res=0x00000780x0x00000438 desk_start rc=0x00000000`（1920×1080），OpenMono Nerd 终端字体加载成功。
- `desktop32-windows-icons.png`：32 位整屏截图，Terminal 720×460、Settings 600×560；标题栏 Terminal 为三线命令图标、Settings 为齿轮，二者与侧栏图标同源；左侧收起把手为纸面主题色，不再是浅紫。
- `titlebar-icons.png`：32 位标题栏图标 2× 裁切，便于核对线条与 18px 尺寸。
- 32 位内核 `build_v250/hepu-kernel.bin` 为 4,080,769 字节，仍低于 stage2 32 位加载上限（约 4,214,272 字节）。
- **64 位运行时已补验**：最新 HEAD 跑 `bash tools/gate64.sh` 得到 `GATE64: PASS`（shell UP、shell SMP2、desktop SMP2）；64 位桌面串口确认 `[DESKTOP64] Desktop initialized: 1920x1080`、`[Hepu Desktop] Initialized (1920x1080)`、OpenMono Nerd 终端字体加载成功。
- `desktop64-windows-icons.png`：64 位整屏截图，Terminal 720×460、Settings 600×560，标题栏图标与侧栏把手和 32 位同源。为便于取证，测试镜像使用 `/system.conf lock=0` 直进桌面、`autostart.cmd` 执行 `fontdemo`；默认锁屏启动路径不在本次截图内。
- `titlebar-icons64.png`：64 位标题栏 2× 裁切，覆盖 Settings 齿轮与 Terminal 三线图标。
- 本次 64 位启动未复现此前 `[DRVMGR] Fetching repo index` 后的 HTTP 404 与 `drv_mgr_update` Page Fault；该旧崩溃仍缺复现条件，不能据此关闭。

## P0-2 统一门禁

`tools/gate.sh` 已把 `tools/gate64.sh` 接到第 6 步，结论步改为 `[7/7]`。最新全量运行结果：

```text
[1/7] 构建 32 位: PASS
[2/7] 构建 64 位: PASS
[3/7] VFS 跨启动: PASS
[4/7] 带盘冒烟: PASS (p3-security 2/2/0)
[5/7] kunit 连续 3 次启动: ALL PASS
[6/7] 64 位运行时: PASS (shell UP/SMP2 + desktop SMP2)
[7/7] GATE: PASS
```

事件日志两个用例在 32 位无 ext2 文件后端时明确 `[KUNIT-SKIP] ... (ext2 backend unavailable)`，不是伪造 PASS；32 位事件日志持久化后端仍是开放项。

另修复一个门禁盲点：32 位改动后重新链接会暴露 `hs_apps.c` 的 `jpeg64_decode` 未定义（旧增量构建没有重链，之前没发现）。已在 `kernel/arch/x86/hpdesk32_deps.c` 补明确的失败桩，32 位 JPEG 缩略图返回不支持，而不是让构建或运行悬空。

负向验证：`HEPU_GATE64_CMD=/tmp/hepu_fail64.sh bash tools/gate.sh` 被注入一个固定 `exit 1` 的 64 位门禁桩，总门禁在第 6 步报 `GATE64-FAKE: intentional failure`，最终 `GATE: FAIL`，退出码 1；说明第 6 步不是只打印日志，而是真正参与总判定。

## P0-3 非 Terminal 内容缩放

- `Files` 的 `f_sc()` 从 `hs_win_k(f_win, 460, v)` 改为 `hs_ui_sx(v)`；窗口变宽只增加列表可见宽度/列数，行高与字号不再随外框同比放大。
- `Settings` 的 `hs_set_k()` 从窗口比例改为 `hs_sx(v)`；同时修掉“460 宽内容块整体居中”的旧布局（`content_w=SETK(460); xoff=(w->width-content_w)/2`）：左栏固定贴左，右侧内容宽度取 `w->width-160`、下限 300，四张 Appearance 卡片随内容宽度铺开，8 个预设色板按卡片宽度均分（点击命中同步用同一 `accent_step`）。600×560 窗口不再左右各空约 70–86px，也不再只显示 300 宽卡片。
- 32 位截图 `desktop32-settings-dpi.png` 与 `settings-dpi-fixed.png` 已替换为响应式修复版：取证镜像关闭 Terminal 自动启动，Settings 左栏从 `w->x+16` 起、右侧卡片铺到窗口右边；可见标题、侧栏、Appearance 控件与 `UI scale 100% / 1920x1080` 行。
- 64 位截取 `desktop64-files-dpi.png` 与 `files-dpi-fixed.png`：通过 USB 键盘注入 F11 打开 Files，窗口 780×500、根目录 14 项/10 目录；行高和 10–12px 字号保持固定，窗口变宽只展示更多列/空白，不随外框同比放大。
- 边界：Task Manager、Editor、Device/Disk/Log Manager 仍按窗口宽度比例缩放，尚未解耦。32 位最小终端路径只处理 F12 开终端，没有 F11 打开 Files 的入口；Files 打开态证据来自 64 位完整桌面。

## 产物

- `desktop32-windows-icons.png`：32 位整屏证据（1920×1080）。
- `titlebar-icons.png`：32 位标题栏裁切。
- `desktop64-windows-icons.png`：64 位整屏证据（1920×1080）。
- `titlebar-icons64.png`：64 位标题栏裁切。
- `serial32-ui.txt` / `serial64-ui.txt`：32/64 位串口关键行摘录。
- `gate64-summary.txt`：64 位运行时门禁结果摘要。
- `gate-summary.txt`：统一 `tools/gate.sh` 的 `[7/7] GATE: PASS` 摘要。
- `gate-negative-summary.txt`：替换 64 位门禁为失败桩后的 `GATE: FAIL`、退出码 1 摘要。
- `desktop32-settings-dpi.png` / `settings-dpi-fixed.png`：32 位 Settings 响应式修复版整屏与裁切（左栏贴左、右侧卡片铺满）。
- `desktop64-files-dpi.png` / `files-dpi-fixed.png`：64 位 Files 780×500 打开态与裁切。
- `sha256.txt`：截图、串口摘录、门禁摘要与两版内核哈希。

## 边界（不要过度解读）

1. 64 位已补桌面运行截图与 `gate64`，但截图使用 `lock=0 + autostart` 取证镜像；默认锁屏 → 解锁 → 桌面的完整交互链不在本轮证据内。
2. 标题栏图标使用位图集缩放，18px 下细节以截图为准；不保证和原始 32×32 像素逐点相同。
3. Terminal、Files、Settings 的字号/内容宽度已与窗口外框解耦；Settings 且已改为左栏固定、右侧铺满。Task Manager、Editor、Device/Disk/Log Manager 仍会随窗口尺寸同比缩放，不属于“完全不缩放”的最终状态。
4. 侧栏只验证收起态把手颜色；展开态面板沿用主题 `window_bg`，本轮没有单独截图。
5. 32 位旧 S1 终端尺寸也改为 720×460，但本轮截图走的是共享桌面终端路径，没有单独覆盖 S1 旧入口。
6. 此前一次 64 位启动的 `drv_mgr` Page Fault 本次未复现，不能据一次通过就关闭；按 `OPEN_BUGS` 的“未复现保持备查”口径处理。
