---
title: "hpdesk 外观 S2c：ring3 独立程序启动器与侧栏扩容/滚动/持久化（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观 S2c：ring3 独立程序启动器与侧栏扩容/滚动/持久化（2026-12-26）

> 范围：在 64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell`）迁入 hpdesk `hs_launcher_render` 独立程序启动器，并补齐侧栏滚动/收起持久化、外部 HUG3 槽位 8→16。只改 `desk_shell.c`，不改内核、32 位桌面与文本回退；不并行维护两套桌面。

## 1. 完成内容

- **独立程序启动器（`hs_launcher_render` 同源）**：
  - 500×350 圆角卡片居中（`y=(屏高-350)/2-50`，1024×768 下 x=262,y=159），顶部 468×40 搜索框（放大镜 + 输入/占位提示 + 光标）；
  - 搜索按应用名称大小写不敏感**前缀匹配**（与 hpdesk `hs_app_match` 一致），支持退格/继续输入/无匹配提示 `No matching apps`；
  - 6 列 × 3 可见行图标网格（77×92 单元、44×44 圆角图标块、32×32 hpdesk 同源位图、TTF 标签），内置 6 应用 + 最多 16 个外部 HUG3 应用统一列出（当前上限 22 项；后续 S3d 增加内置应用后自动进入同一网格）；
  - 方向键选择（左右 ±1、上下 ±6，选中项驱动滚动）、回车启动、Esc 关闭、点击外部关闭；鼠标可直接点击网格单元启动，右侧滚动条轨道可点击定位；
  - 内置应用走既有 `launch_app(g_app_paths[])` 启动 GUI 窗口；外部应用走既有 `launch_ext_app()` → `/bin/hepu-runapp.elf <app_id>`，缺 `requires` 时显示错误提示（首版为底部红色横幅，同日已按用户反馈改为模态弹窗，见 §5 与 [DESK_ERROR_DIALOG_2026-12-26.md](DESK_ERROR_DIALOG_2026-12-26.md)）；
  - 入口：`FULL` 顶栏左区（工作区点 + 新增 `APPS` 提示，点击区 x10..210,y8..40）、`COMPACT` 顶栏左 `HEPU` 胶囊（x10..142,y8..40）；`HIDDEN` 无顶栏，空桌面按空格打开。打开时独占键盘/鼠标，点击顶栏外或空桌面空格关闭；与侧栏互斥（打开启动器会收起侧栏并持久化）。
- **侧栏 Apps 扩容与滚动**：
  - `MAX_EXT_APPS` 8→16，总项数 6 内置 + 16 外部 = 22；可见槽位固定 4 行 × 3 列 = 12 格（修正旧 5 行布局最后一行超出 500px 侧栏底部的问题）；
  - 总行数 > 4 时右侧显示滚动条，点击轨道按比例定位可见行起点；空桌面且侧栏展开时也可用 Up/Down/PgUp/PgDn 逐行/翻页滚动；切页/关闭重置滚动；
  - 侧栏收起状态持久化到 `/data/k2_sidebar_open`（0=收起默认、1=展开），冷启动读取并恢复；打开/收起/启动应用时写盘并打印 `[DESK-SHELL] sidebar ... (persist=n)`；S1 的左侧把手/280×500 面板几何保持不变。
- **实现中自检修复**：初版启动器/侧栏把 ASCII 数字码 103/105/106/108 当作方向键别名，导致输入 `g/i/j/l` 被误判为方向键丢弃；核对 ring3 键盘事件 ABI 后确认 `keyboard64` 与 USB 键盘均使用 `0x90..0x99` 扩展码，已移除 ASCII 数字别名，回归输入正常。
- **ABI 边界（已登记）**：`input_uapi_event_t` 固定 20 字节，无滚轮字段，`SYS_INPUT_POLL` 不产生滚轮事件，因此本轮侧栏/启动器滚动用滚动条点击 + 方向键/PgUp/PgDn 实现；hpdesk 鼠标滚轮滚动待输入 ABI 扩展，登记为 `OPEN-DESK-WHEEL-01`（P2）。

## 2. QEMU 验证（1024×768，SMP2）

| 场景 | 结果 | 截图证据 |
|---|---|---|
| 全新默认镜像（6 内置应用）顶栏左区打开启动器 | `launcher open apps=6`，卡片/搜索框/6 图标正常 | `01-default-launcher-open.png` |
| 默认镜像点击网格 `Calculator` 单元 | 鼠标点击启动，`launch request /bin/calculator_gui.elf`，窗口正常 | `02-default-calculator-from-launcher.png` |
| 夹具镜像（16 外部 + 6 内置 = 22 应用）打开启动器 | 3 行 18 格 + 滚动条，完整列出 D2 Demo/Missing X11/D2 Linux/Alpha/App 系列 | `03-launcher-open-22apps.png` |
| 输入过滤 `set` | 仅剩 Settings 并自动选中 | `04-launcher-filter-set.png` |
| 输入不存在 `zzz` | 显示 `No matching apps`；退格 3 次清空后可继续输入 `d2` | `05-launcher-no-match.png`、`06-launcher-filter-d2.png` |
| 过滤 `app` + 回车 | 匹配 4 个 App 系列；回车启动 App Nine（native64，`D2-NATIVE-APP-OK`） | `07-launcher-filter-app.png`、`serial_full_fixture.txt` |
| 过滤 `term` + 回车 | 启动 Terminal，桌面出现终端窗口 | `08-terminal-from-launcher.png` |
| 过滤 `d2` + 右方向键 + 回车 | 选中第 2 项 D2 Linux（linux64）并启动，`D2-LINUX-APP-OK` | `13-launcher-select-d2-linux.png`、`serial_select_cell_missing.txt` |
| 过滤 `missing` + 回车 | 外部应用缺运行库，显示 `missing required runtime: runtime-x11,runtime-32`，不启动应用（首版截图仍为底部横幅；同日改为模态弹窗，见 §5） | `12-launcher-missing-banner.png` |
| 空查询按 Down×3 | 选中第 4 行 App Nine，网格自动下滚一行并显示滚动条滑块到底 | `16-launcher-scrolled-down3-appnine.png`、`serial_launcher_scroll.txt` |
| 空查询鼠标点击 row2 col4 | 选中并启动 Golf One（native64），`D2-NATIVE-APP-OK` | `14-after-cell-click-native.png` |
| 启动器打开时点击卡片外 | 关闭启动器回桌面，`launcher close (outside click)` | `15-after-outside-click-closed.png` |
| 侧栏冷启动展开持久化（预置 `/data/k2_sidebar_open=1`） | `sidebar restored open`，4 行 12 格 + 右侧滚动条 | `09-sidebar-persist-open-top.png`、`serial_persist_sidebar.txt` |
| 点击侧栏收起按钮（274,74） | 侧栏收起，`sidebar close (persist=0)` | `10-sidebar-collapsed-persist0.png` |
| 侧栏点击滚动条底部 | `sidebar scroll=4`，显示末尾 10 个外部应用；点击 `App Twelve` 启动成功 `D2-NATIVE-APP-OK` | `11-sidebar-scrolled-bottom.png`、`serial_full_fixture.txt` |
| 门禁与启动布局 | `gate64 --mode desktop --smp 2` PASS、`gate64 --mode shell --smp 2` PASS、`check_boot_layout.py` OK | `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`check_boot_layout.txt` |
| 稳定性 | 5 组 QEMU 串口 0 `PANIC` / 0 `EXCEPTION` / 0 `STACK SMASH` | 各 `serial_*.txt` |

## 3. 证据与展示图

- 证据目录：`docs/status/evidence-hpdesk-launcher-s2c-2026-12-26/`（16 张截图、5 份串口、门禁/启动布局日志、`summary.txt`、`artifact_sha256.txt`）
- 展示图：`docs/assets/launcher-hpdesk-s2c-2026-12-26.png`、`docs/assets/sidebar-16apps-scroll-s2c-2026-12-26.png`、`docs/assets/launcher-filter-s2c-2026-12-26.png`

## 4. 边界与后续

- 启动器与侧栏的布局/交互已按 hpdesk 基线迁入并有截图/串口/门禁证据；**鼠标滚轮滚动**受 ring3 输入 ABI 限制未完成，见 `docs/status/OPEN_BUGS.md` 的 `OPEN-DESK-WHEEL-01`（P2，已排入 ROADMAP）。
- 16 个外部槽位已生效；总项数 22 而非 hpdesk 的 32，是因为内置应用清单目前仍为 6 项（缺 About/Task/Device/Disk/Log/Image/Viewer/Game/Store 等），按差距清单在 S3d 分批迁入，不在 S2c 伪造入口。
- 下一步按 P1 顺序进入 **S2d 完整设置中心**（8 页壳 + 有真实后端项，无后端项禁用标注“待后端”）。

## 5. 同日追加（2026-12-26）：缺库错误改为模态弹窗

用户查看 S2c 截图后要求把底部红色错误横幅改成弹窗。已实现 `LAUNCH FAILED` 500×210 居中模态对话框（遮罩、错误正文自动换行、`OK` 按钮、`ENTER/ESC` 提示、点击外部不穿透、关闭后清空去重缓存使同应用再次失败仍弹窗），QEMU 1024×768 SMP2 验证 6 张截图 + 3 次错误 3 次关闭、0 PANIC/EXCEPTION/STACK SMASH，`gate64 desktop/shell --smp 2` 双 PASS。详见 [DESK_ERROR_DIALOG_2026-12-26.md](DESK_ERROR_DIALOG_2026-12-26.md)、`docs/status/evidence-desk-error-dialog-2026-12-26/`、展示图 `docs/assets/desk-launch-error-dialog-2026-12-26.png`。
