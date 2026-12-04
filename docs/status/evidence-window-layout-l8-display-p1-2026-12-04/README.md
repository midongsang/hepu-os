# L8 Settings 屏幕页 P1 控件取证（2026-12-04）

在 P0 `5085f7c` 的屏幕页骨架上补齐控件层：UI Scale 下拉、高级缩放折叠、分辨率当前/推荐限制说明、窗口阴影/光标主题真实开关，以及下拉键盘模态。本次不包含真实分辨率切换，不伪造 EDID/CRTC 能力。

## 交付范围

- **UI Scale 下拉**：右对齐字段宽 132 DIP、高 28 DIP；字段、弹层、条目命中共用 `hs_disp_scale_geom()`。弹层 4 项，优先向下展开，底部放不下向上翻，并夹在窗口内；最后画在恢复整窗裁剪之后，覆盖内容与滚动条，不被内容视口裁切。
- **高级缩放折叠**：`Advanced scaling v/^` 真实切换 `g_disp_adv_open`；展开显示两行说明，内容总高和滚动上限一起变化，不是只换箭头。
- **分辨率区**：保留 2×2 重启预设并写 `HEPBOOT.CFG`；选中项标 `Current`。无 EDID 时显示 `Recommended: needs EDID (none detected)`，不硬写 2560×1440 推荐。
- **真实开关**：窗口阴影、光标主题由纯文本改成 38×18 DIP 轨道 + 12 DIP 圆钮；点击整行或开关都切换，分别写 `display.conf` 和调用 `cursor64_set_theme()`。
- **键盘模态**：下拉打开且 Settings 仍有焦点时，`Up/Down/Enter/Esc` 由 `hpdesk_settings_display_key()` 在 IME、快捷键和 `shell64_run()` 之前消费；其他键也先吞掉，Esc 不会穿透进 shell。点 Settings 窗口外先收起，本次点击继续交给目标窗口。
- **点击几何收口**：`disp_hit` 视口守卫继续覆盖滚动后的所有行；下拉打开时点外部先关闭并消费，不触发行操作。

## 统一门禁

`bash tools/gate.sh`：`[1/8]` 到 `[8/8]` 全部 PASS，结尾 `GATE: PASS`。

- `[1/8]` 32 位构建 0 error
- `[2/8]` 64 位构建 0 error
- `[3/8]` VFS 跨启动 PASS
- `[4/8]` p3-security 2 passed / 0 failed / 0 skipped
- `[5/8]` kunit 连续 3 次 ALL PASS
- `[6/8]` 64 位运行时 shell SMP1/SMP2 + desktop SMP2 PASS
- `[7/8]` 布局审计 PASS，矩阵 612 单元格 0 失败
- `[8/8]` 结论 PASS

`python3 tools/check_docs.py`：`warns=0 errors=0`。完整日志见 `gate.log`、`matrix.log`、`audit.log`、`check_docs.log`、`build32.log`、`build64.log`。

## 运行时证据

100% 使用启动 `display.conf` 的 `scale=100`，Settings 600×560；200% 使用启动 `scale=200` 的镜像，Settings 1200×920。运行中 100→150/200 不重排窗口，是 P0 已知限制，因此 200% 证据必须用启动 200% 镜像，不能拿运行时切换冒充。

| 文件 | 内容 |
| --- | --- |
| `01_100_display_top.png` | 100% 屏幕页首屏：下拉字段、高级链接、当前徽标、推荐限制说明 |
| `02_100_dropdown_open.png` | 100% 下拉展开，100 当前项高亮 + 圆点 |
| `03_100_dropdown_close_outside.png` | 点外部后下拉关闭，未触发下方行操作 |
| `04_100_advanced_open.png` | 高级缩放展开，两行说明把分辨率区下推 |
| `05_100_advanced_closed.png` | 高级缩放收起，内容高度回收 |
| `06_100_options_scrolled.png` | 滚轮 6 格后，屏保/窗口阴影/光标/刷新率完整可见 |
| `07_100_shadow_off.png` | 点窗口阴影开关后 `Off`、圆钮在左；串口 `[SETTINGS] window shadow = 0` |
| `08_100_cursor_modern.png` | 点光标开关后 `Modern`、圆钮在右；串口 `[SETTINGS] cursor theme = 1`，指针已换成现代手型 |
| `18_100_dropdown_close_desktop.png` | 点 Settings 窗口外桌面后下拉收起；本次点击继续落到桌面，不留下全局键盘模态 |
| `09_100_dropdown_esc_close.png` | 下拉打开时 Esc 关闭，桌面未进入 shell |
| `10_100_dropdown_keyboard_150.png` | 下拉打开，Down×2 后 150 高亮，字段仍显示 100 |
| `11_100_after_keyboard_150.png` | Enter 应用 150；窗口物理尺寸仍 600×560，自动进 COMPACT，串口 `[SETTINGS] ui scale = 150%` |
| `12_200_display_top.png` | 200% 首屏：UI Scale 200%、当前 1920×1080、推荐需要 EDID |
| `13_200_dropdown_open.png` | 200% 下拉展开，200 当前项高亮 |
| `14_200_dropdown_close_outside.png` | 200% 点外部关闭 |
| `15_200_advanced_open.png` | 200% 高级缩放展开，说明与分辨率区正常下推 |
| `16_200_advanced_closed.png` | 200% 高级缩放收起 |
| `17_200_options_scrolled.png` | 200% 滚轮 8 格到底，屏保/阴影/光标/刷新率可见 |

串口日志：

- `serial-100.log`：`scale dropdown = 1 click=1174,396`、`advanced scaling = 1/0`、`window shadow = 0`、`cursor theme = 1`、`[DISPLAY] save /display.conf rc=49`
- `serial-keyboard.log`：`scale dropdown = 1 click=1174,396`、`[SETTINGS] ui scale = 150%`
- `serial-200.log`：`[DISPLAY] loaded scale=200% (manual)`、`[SETTINGS] nav page=0x4`；启动仍有既有 `[KHEAP] OOM: req=4416000 used=31764KB`，页面渲染正常，不是本次引入。

## 诚实边界

- 没有 EDID/CRTC 驱动，不提供真实运行时分辨率切换；分辨率按钮只写 `HEPBOOT.CFG` 并提示重启生效。推荐行只说明“需要 EDID”，没有硬编码 2560×1440。
- 运行中 100→150/200 时窗口物理尺寸不变，自动进 COMPACT、内容压缩/裁切；这是 P0 已知限制，`11_100_after_keyboard_150.png` 如实记录了它。
- 200% 启动的 `KHEAP OOM` 是既有问题；本次没有改内存分配链。
- 32 位完成构建和统一门禁；32 位桌面键盘下拉模态未接运行时，32 位下拉/开关点击也未取证。64 位下拉/折叠/开关/键盘均已运行时取证。
- P1 不包含 Settings 搜索框，也不把分组折叠推广到其他页签。

## 复现

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -j8
make -C kernel/arch/x86_64 -j8
python3 tools/audit_ui_layout.py
bash tools/regress/window_layout_matrix.sh
python3 tools/check_docs.py
bash tools/gate.sh
```

测试镜像：64 位单镜像从 LBA 13000 起是 ext2；替换 `/display.conf` 必须先 `debugfs rm` 再 `write`，直接 `write` 已存在文件会报 `Ext2 file already exists` 且不覆盖。200% 运行用 `HEPU_GUEST_MEM=1024M`。

100% 关键坐标：Settings 起点 `(660,260)`，Display 导航 `(720,431)`，UI Scale 字段中心 `(1174,396)`，高级链接 `y=416..434`（有效点击 `(860,425)`），滚动 6 格后窗口阴影开关 `(1214,705)`、光标开关 `(1214,735)`。QMP 坐标按 `vx=x*32767//1919`、`vy=y*32767//1079` 折算；100% 内容左边界 `x=800` 会折回 798，边界点击必须留余量。

## 文件校验

`SHA256SUMS` 覆盖本目录内除自身外的全部文件；在目录内执行 `sha256sum -c SHA256SUMS`。
