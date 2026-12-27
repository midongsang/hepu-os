# S3e-3 Dock 证据清单（2026-12-27）

镜像：QEMU 1024×768，SMP 2，最终源码重建（`user` 0 error/0 warning、`make_single_img64.sh` rc=0，未改内核）。
夹具：`skip_oobe=1`；`200zh` 镜像预置 `/data/k2_uiscale=200` 与 `/lang.conf=zh`；`persist` 镜像预置 `/data/k2_dock_width=3`、`height=2`、`icon=3`。夹具脚本记录在 `fixtures-all.sh.txt`，UI 交互脚本记录在 `qemu-ui-helper.py.txt`。

| 截图 | 场景 | 对应串口/日志 |
|---|---|---|
| 01-desktop-dock-hidden.png | 100% 英文默认：底部隐藏把手 + 4 个工作区点，无窗口任务条 | `100-serial.txt`：`dock prefs width=400 height=64 icon=44 idx=212 (persist=1)` |
| 02-desktop-dock-expanded.png | 鼠标进入底部悬停区：7 图标 Dock 展开，中心图标放大 | `100-serial.txt` |
| 03-settings-panels.png | Dock 点开 Settings → Panels，10 行含 DOCK WIDTH/HEIGHT/ICON SIZE 默认 400/64/44 | `100-serial.txt`：`[DESK-SHELL] dock icon clicked app_idx=3 app=/bin/settings_gui.elf`、`READY ... dock=212` |
| 04-settings-panels-dock-changed.png | 依次点三行：440 / 72 / 48 | `100-serial.txt`：`dock=DOCK WIDTH idx=3 px=440`、`DOCK HEIGHT idx=2 px=72`、`DOCK ICON SIZE idx=3 px=48`；`desk_shell` 三次 `source=settings` |
| 05-desktop-dock-resized.png | 关闭 Settings 后悬停：Dock 热更新为 440×72 / 图标 48，任务条抬到 Dock 上方 | `100-serial.txt` |
| 06-200zh-desktop.png | 200% 中文桌面：时钟/组件/天气卡可读 | `200zh-serial.txt` |
| 07-200zh-weather-hover-no-dock.png | 200% 鼠标悬停天气卡“更换”时 Dock 不展开，避免遮挡点击 | `200zh-serial.txt` |
| 08-200zh-sidebar-dock-suppressed.png | 200% 打开天气侧栏：Dock 不展开，隐藏把手不露出侧栏右边（最终补拍） | `200zh-sidebar-final-serial.txt` |
| 09-200zh-dock-expanded.png | 200% 关闭侧栏后悬停：Dock 展开 7 图标 | `200zh-serial.txt` |
| 10-200zh-panels-dock.png | 200% 中文 Settings Panels 用方向键滚到底，Dock 三行 + 中文页脚可读 | `200zh-serial.txt` |
| 11-200zh-panels-dock-changed.png | 200% 中文点击 DOCK WIDTH：400→440 并即时保存 | `200zh-serial.txt`：`dock prefs width=440 ... idx=312 source=settings` |
| 12-persist-cold-boot-dock.png | 冷启预置 440×72/48：启动即读配置并渲染展开后的 Dock | `persist-serial.txt`：`dock prefs width=440 height=72 icon=48 idx=323 (persist=1)`；`right click` 0 次（Dock 上右键被吞） |

补充说明：
- `ev100`/`ev200` 截图取自最终修布局与 Dock 交互后的同一份源码镜像；之后仅补了“侧栏打开时隐藏把手且抑制 Dock”的小补丁，故 `08` 由最终源码补拍（`200zh-sidebar-final-serial.txt`），`gate64-*` 与 `gate64-*-serial.txt` 也由最终源码重建镜像重跑。
- 门禁：`gate64.py --mode desktop --smp 2` PASS（`gate64-desktop-smp2.txt`，串口 338 行）；`--mode shell --smp 2` PASS（`gate64-shell-smp2.txt`，串口 2168 行）。
- 4 组交互串口 + 2 份门禁串口逐份 grep `PANIC|EXCEPTION|STACK SMASH` 均为 0。
- `200zh-serial.txt` 中无 Dock 右键日志；`persist-serial.txt` 额外确认 Dock 展开态右键不弹桌面菜单。
