---
title: P2-3 系统托盘、控制中心三页、Panels 双开关与 EDID 自动缩放
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c, user/apps/k2apps/settings_gui.c
---

# P2-3 系统托盘 / 控制中心三页 / Panels 双开关 / EDID 自动缩放（2026-12-28）

> 起因：终端黑透绿字定稿后用户问“现在还剩什么？”，随后要求“继续，顺便做一个系统托盘，如果软件要求系统托盘，我们还得要这个。这样我能知道挂了什么软件。”
> 结论：**本轮 P2-3 计划三项（`OPEN-DESK-SHELL-02` 的 P2 部分）已完成并留证**，另新增**系统托盘**。最终 clean 构建、QEMU SMP2 交互（100% / 150% / 200%）、shell/desktop 双门禁通过。`OPEN-DESK-SHELL-02` 的 P3 项与未实机覆盖的边界仍开放，不把整条关闭。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | 顶栏系统托盘：`TB_ICON_TRAY`、`tray_pill_geometry()`/`draw_tray_pill()`/`draw_tray_panel()`/`tray_focus_win()`；控制中心三页 `g_cc_page`（QUICK CONTROLS / DEVICES / AUDIO）+ 左侧 3 页签与各页几何/绘制；`g_panel_cc` 与 `/data/k2_panel_control_center` 轮询；Display 自动缩放 `k2_ui_auto_enabled()`/`k2_display_auto_target_pct()`/`k2_ui_auto_apply()` 启动应用。 |
| `user/apps/k2apps/settings_gui.c` | Panels 扩为 8 个 ON/OFF 开关（新增 `DYNAMIC ISLAND`、`CONTROL CENTER` 两条 `/data/k2_panel_island`、`/data/k2_panel_control_center`），12 行布局（8 开关 + NOTIFICATIONS + Dock 三行）；Display UI SCALE 改 5 档 `AUTO / 100% / 125% / 150% / 200%`，新增 `/data/k2_uiscale_auto` 与自动目标逻辑。 |

## 2. 关键行为

### 2.1 系统托盘（用户新增）
- **胶囊**：FULL/COMPACT 顶栏都绘制；空闲显示 `TRAY 0`；有运行窗口时按窗口表自顶向下取最多 3 个应用首字母片 + `+N`（宽模式）或窄模式显示小方块 + 数量；点击打开/关闭浮层。
- **面板**：标题 `SYSTEM TRAY`，右上 `N RUNNING APP(S)`，每行显示应用首字母片 / 标题 / `WS n  PID x  STATE`。状态覆盖 `ACTIVE`、`BACKGROUND`、`MINIMIZED`、`FULLSCREEN`、`OTHER WORKSPACE`、`DESKTOP HIDDEN`、`TAB HIDDEN`。最多 12 行，超出支持滚轮与 Up/Down 滚动，footer 显示 `a-b OF n`；无窗口显示 `NO RUNNING APPLICATIONS`。
- **点击聚焦**：点行调用 `tray_focus_win()`，跨工作区先切工作区、清最小化/隐藏标记、置焦点并置顶、非浮窗再应用布局，随后关闭面板。日志 `[DESK-SHELL] tray focus win=... title=... ws=... layout=...`。100% 实测点 FILES 行后 Files 置顶聚焦、任务条高亮切到 FILES。
- **200% 回退**：逻辑宽 512 时右侧时钟岛与图标之间只剩约 12px，胶囊回退到 APPS 与时钟岛之间的小口袋（约 x=152..190 逻辑，物理 304..380），显示小方块 + 数量，点击仍可打开面板。测试中发现该位置落在宽泛的 APPS 启动器热区（x 10..210）内，第一次点击误开启动器；已把 `desk_shell` 鼠标按下的判断顺序改为 `topbar_handle_down()` 优先于 `hit_launcher_button()`，复测 200% 点击打开托盘面板正常。
- **边界**：这是 ring3 桌面内的**运行窗口/应用列表**（能直观看到挂了哪些软件并切换），不接收外部第三方应用注册的托盘图标协议；hpdesk 原 `hs_tray_*` 只是 API 壳，本轮未新增外部托盘 ABI。

### 2.2 控制中心三页
- 面板顶部显示 `CONTROL CENTER` + `PAGE n/3 NAME`，左侧 3 页签导航（QUICK / DEVICES / AUDIO），三页共用底部 POWER / NOTIFICATIONS。
- **QUICK CONTROLS**：6 块状态砖 THEME / NETWORK / AUDIO / BRIGHTNESS / BATTERY / DO NOT DISTURB（主题砖可点击切换；其余无后端项如实显示 `NO ADAPTER` / `NO AC97` / `NO BACKLIGHT AVAILABLE` / `NO READING` / `OFF`），下方 VOLUME 小滑条与 BRIGHTNESS `NO BACKLIGHT DRIVER` 说明。
- **DEVICES**：4 行真实数据 NETWORK / AUDIO / POWER / DISPLAY（来自 `SYS_SYSTEM_STATUS` 与当前显示状态，DISPLAY 显示 `1024 X 768 LOGICAL - UI 100%` 等）；长值用 `draw_text_right()` 完整右对齐不再截断。两个按钮 `OPEN SETTINGS`（启动 `/bin/settings_gui.elf`）和 `TASK MANAGER`（启动 `/bin/tasks_gui.elf`）；说明 `READ-ONLY SUMMARY - NO FAKE DEVICES LISTED`。
- **AUDIO**：`OUTPUT VOLUME`、大号值、大音量滑条、`MUTE/UNMUTE` 按钮、`OUTPUT DEVICE` 状态卡（AC97 READY/MUTED 或 `NO AUDIO OUTPUT` 如实提示）。修复初版标签与大号值重叠：大号值移到 y+80、滑条 y+118。
- 非 DEVICES 页滚轮/方向键可调音量 ±5；无 AC97 时音量/静音逻辑按无设备保持禁用提示，不伪造可用设备。

### 2.3 Panels 双开关
- `PANEL_TOGGLE_COUNT=8`、`PANEL_ROW_COUNT=12`；新增 `DYNAMIC ISLAND`（`/data/k2_panel_island`）与 `CONTROL CENTER`（`/data/k2_panel_control_center`）两个独立 ON/OFF 开关。12 行 = 8 开关 + NOTIFICATIONS 位置 + Dock 三行，100% 逻辑窗口完整可见。
- 关 `DYNAMIC ISLAND` 只隐藏顶栏居中时钟岛；关 `CONTROL CENTER` 隐藏顶栏齿轮，并禁止齿轮/WiFi 点击打开控制中心与无音频喇叭回退（直接日志 `control_center=disabled`）；托盘胶囊不受两者影响。Settings 点开关后 `desk_shell` 约 1 秒内轮询生效，日志 `panels ... island=0 control_center=0 source=settings`；重新打开两开关后恢复时钟岛与齿轮。

### 2.4 EDID 自动缩放与 Settings 档位
- Display UI SCALE 行改为 `AUTO, 100%, 125%, 150%, 200%` 五档，上限仍 200%。
- AUTO 判定：`/data/k2_uiscale_auto` 存在则按其值（1 自动 / 0 手动）；不存在但 `/data/k2_uiscale` 存在视为手动档（兼容旧配置）；两者都不存在默认 AUTO。自动目标：`di->edid_present && di->dpi > 200` → 150%，否则 100%。
- Settings 点 AUTO 写 auto=1 并立即应用，日志 `ui scale auto target=... rc=... edid_ok=... edid=... dpi=...`；点固定档写 auto=0 并请求该档，日志 `ui scale request ... auto=0`。`desk_shell` 启动时在读取当前缩放前调用 `k2_ui_auto_apply("boot")`，AUTO 且目标与当前不同则写 `/data/k2_uiscale` 并打印 `ui_scale auto boot target=... prev=...` / `active`。
- QEMU 默认 EDID 为 260×195mm、100 DPI，实测 AUTO 保持 100%；切 150% 成功原生重排（逻辑 682×512），150% 高亮，顶栏托盘胶囊在 682 宽下仍可见；200% 手动夹具按旧配置语义启动为 200%。

## 3. 验证

最终 clean 构建与镜像（2026-12-28）：

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- 内核源码未改：`make -C kernel/arch/x86_64 -j4` 输出 `Nothing to be done for 'all'`；`hepu-kernel64.bin` sha256 `ca4a9cd3...` 与上轮相同。
- `bash tools/make_single_img64.sh`：rc=0；`/tmp/hepu64_single.img` sha256 `42ff0c7e...`，`rootfs.ext2` sha256 `79ead811...`（全表见证据 `image-sha256.txt`）。
- `gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`check_docs.py` `warns=0 errors=0`（本文件与 README/ROADMAP/OPEN_BUGS/差距清单/外观迁移文档更新后复跑，见证据 `check-docs.log`）。

QEMU 1024×768 SMP2（最终 clean 镜像派生夹具：`skip_oobe=1`；200% 夹具另写 `/data/k2_uiscale=200`、`/data/k2_uiscale_auto=0`，按旧配置语义为手动 200%）：

| 场景 | 观察/日志 | 证据 |
|---|---|---|
| 100% 空闲 | 解锁后顶栏右侧显示 `TRAY 0` | `01-desktop-tray-idle.png` |
| 100% Files+Terminal 运行 | F11/F12 后胶囊显示 `T` `F` 首字母片 + `APPS`；点开面板 `2 RUNNING APPS`，两行 TERMINAL ACTIVE / FILES BACKGROUND；点 FILES 行后日志 `tray focus win=1 title=FILES ws=0 layout=FLOATING`，Files 置顶、任务条高亮 FILES | `02`–`04`、`serial-100-tray-cc.txt` |
| 100% 控制中心 | 点齿轮 `topbar click=gear control_center=1 page=0`；QUICK 三页导航+6 砖+音量条；DEVICES 四行完整、按钮可点；AUDIO 标题/大号值/滑条/MUTE/设备卡无重叠 | `05`–`08`、`serial-100-tray-cc.txt` |
| Settings Panels | 最大化后 12 行完整；点 CONTROL CENTER → `panel=7 ... value=0`、`panels ... island=1 control_center=0`，顶栏齿轮消失；再点 DYNAMIC ISLAND → `panel=6 ... value=0`、`island=0 control_center=0`，时钟岛也消失、托盘胶囊仍在；恢复两开关日志 `1`，顶栏恢复 | `09`–`11`、`serial-settings-display.txt` |
| Settings Display | `CURRENT MODE 1024 X 768 - 32 BPP - 100 DPI`、`EDID / DPI 260 X 195 MM`、5 档 UI SCALE 且 AUTO 高亮；点 AUTO 日志 `ui scale auto target=100 rc=0 edid_ok=1 edid=1 dpi=100`；点 150% 日志 `ui scale request 150 rc=0 auto=0`、`ui_scale=150% applied logical=682x512`，原生重排且胶囊可见 | `12`–`13`、`serial-settings-display.txt` |
| 200% 手动夹具 | 日志 `ui_scale=200% (default/active)`、`logical=512x384`；Files+Terminal 下托盘回退显示小方块+`2`；点击日志 `topbar click=tray open=1 running=2`，`SYSTEM TRAY` 两行完整 | `14`–`15`、`serial-scale200-tray.txt` |

三组交互串口均 0 `PANIC/EXCEPTION/STACK SMASH`，各有 2 条既有 `[USER64] exec ERROR: Cannot read file`。证据目录：`docs/status/evidence-hpdesk-p2-3-tray-2026-12-28/`（15 截图 + 3 串口 + 3 脚本 stdout + 3 自动化脚本 + 构建/镜像/门禁/文档/哈希 + README）。

## 4. 边界与未覆盖项（不写成已完成）

- **EDID DPI>200 → 150% 的运行态分支**：仅在代码与日志路径层验证；QEMU 默认 EDID 只有 100 DPI，未在真实 >200 DPI 屏或可控定制 EDID 下实跑，待有硬件/EDID 注入条件补证。
- **托盘滚动与跨工作区聚焦**：面板超过 12 行时的滚轮/上下键滚动、`OTHER WORKSPACE` 行点击跨工作区切换仅代码实现，未做自动化交互覆盖。
- **控制中心 200% 可读性**：本轮验证了 200% 托盘、100% 控制中心三页；200% 下三页控制中心未单独重拍。
- **`OPEN-DESK-SHELL-02` 仍开放的 P3 项**：灵动岛展开态（日期/天气/CPU/MEM）需产品拍板；配置驱动面板几何/字号；`HEPU_APP_LIST` 每应用 default/min 尺寸/fullscreen 能力；触摸手势/捏合缩放（硬件依赖）；联网驱动更新检查通知；自造占位文案清理（Input 页副标题与 KEYBOARD LAYOUT/MOUSE & TOUCHPAD/KEYBOARD SHORTCUTS、System `SERVICES & STARTUP`、Battery 固定“均衡”提示行）；S3a 既有后端边界（亮度/媒体/外部托盘图标/WiFi 软开关等）仍开放。
- 托盘是桌面内运行窗口列表，不是外部应用可注册的系统托盘协议；未新增内核 ABI/syscall。