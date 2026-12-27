---
title: 赫普OS 开发路线图（唯一优先级来源）
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: planning
source_of_truth: kernel/arch/x86_64/Makefile
supersedes: DEVELOPMENT_ROADMAP.md, PRIORITY_ROADMAP.md, X86_64_DEVELOPMENT_PLAN.md
---

# 赫普OS 开发路线图（ROADMAP）

> 本文件为 **唯一优先级来源**。每条一行，带源码落点，避免腐化。
> 状态定义：未开始 | 进行中 | 验证中 | ✅ 已完成（已完成项完整索引见 `status/VERSIONING.md`）。
> 事实源：`kernel/arch/x86_64/Makefile` 中实际编入的 C_SOURCES/ASM_SOURCES。
> 上次全面修订：2026-11-18（对齐 0.62.0 实况；逐条依据见 `docs/planning/ROADMAP_AUDIT_2026-11-18.md`）。
> 2026-11-25：版本号统一到 0.62.1，路线条目与优先级未变。
> 2026-12-13：按“主力系统优先”新增 `R0–R5` 与 `M0–M6`，旧 P 编号保留但不再直接代表执行顺序。

---

## 2026-12-22 当前执行入口

- **2026-12-27 P1-3 完成：Files 基础增强 + Notes + Calculator 对齐（`OPEN-DESK-APPS-02` P1 第三片；下一执行起点 P1-4 Tasks）**：`user/apps/k2apps/files_gui.c` 重写（2746 行）为列表/网格双视图、NAME/MODIFIED/SIZE 升降序、名称过滤、多选 marks、PNG 缩略图 12 槽缓存（首帧占位后异步解码、路径复用）、复制/删除进度 + CANCEL，保留右键/新建/复制粘贴/重命名/删除确认/属性 chmod/查看器；`notes_gui.c` 重写（550 行）对齐 4096 B、优先 `/data/notes.txt` 兼容读旧 `/notes.txt`（LEGACY 提示）、UTF-8 光标/Home/End/上下逻辑行、PgUp/PgDn 滚动、Ctrl+S/F5/SAVE、CLEAR/F2 清空、ESC 保存退出、满缓冲拒绝提示；`calculator_gui.c` 重写（502 行）为 5×4 20 键 + 分定点两位小数 + 除零/溢出 Error 与恢复 + 键盘；`desk_shell.c` 修复抬升任务条/Dock 遮挡层叠窗口底边（`work_bottom`）并让 NOTES 焦点下 F2 给便签清空（其余场景仍切顶栏）；`user/ulib.h` printf 增 `utoa64_ulib()` 与 `l/ll` 解析，修复 `%lld` 在 `%s` 前错位崩溃（`libhepu/stdio.c` 未改）。未改内核。验证（QEMU 1024×768 SMP2 最终源码重建镜像）：Files 排序/过滤/网格缩略图/贴靠 506 宽四列重排；3.5 MB big.bin 粘贴 `done=3500000 total=3500000`、CANCEL `canceled=1 rc=-5 done=475136` 后无部分文件、DELETE MARKED `n=1 ok=1`；Notes legacy 32 B 载入保存 37 B 且 Terminal `cat /data/notes.txt` 可读，4096 B 夹具拒绝输入显示 `BUFFER FULL`、PgUp 回滚、Ctrl+S 保存 4096 B、F2 让键清空且退出后 F2 恢复切顶栏；Calculator `1.5+2.25=3.75`、`+-` -3.75、`9/0` Error、`2+3=5` 恢复、大数溢出 Error、键盘 `12/4`=3；`make -C user -j4` 0 warning，`gate64.py --mode shell/desktop --smp 2` 双 PASS，交互串口 0 PANIC/EXCEPTION/STACK SMASH；证据见 [P1-3 状态](../status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)、`docs/status/evidence-hpdesk-p1-3-2026-12-27/`、`docs/assets/desktop-p1-3-*.png`。边界：Files 多标签/树/快捷目录/递归搜索/拖拽/JPEG 缩略图归 P2；`MAX_ENT=48`、单文件 4 MB、复制深度 4/128 项、删除深度 8 上限未扩；Notes 无鼠标点正文定位。**下一执行起点：P1-4 Tasks 数据补齐（内核任务快照补每进程 CPU/MEM 与系统采样，Tasks 列显示并按 CPU 降序）**。
- **2026-12-27 P1-2 完成：Terminal / `user/shell.c` 对齐（含 3 个内核 exec 修复）**：`terminal_gui` 重写为本地行编辑器（400 行滚动缓冲、UTF-8 宽折行、行内光标/插入/删除、50 条历史、命令与路径 Tab 补全、PgUp/PgDn、`clear`/`cls`、ESC 不再退出、`/etc/terminal.conf` 字体配置与 `face=UI-fallback`）；`shell.c` 补 `cd/cp/mv/rename/mkdir/rmdir/rm/run/edit/exec/ver/version/whoami/mem/net/disk/devmode/drv/usb/reg/lang` 等常用命令，UI 模式经 `0x1E`/`0x1D` 握手且串口 shell 保持原交互；`desk_shell` 对 TERMINAL 的标题栏 X/Ctrl+W/右键/退出通知发 `HDESK_KEY_CLOSE(0x9F)`。验证中定位并修复内核：嵌套同步 exec 目标被 `sys_fork_child_exit_now` 误判 fork 子进程退出（`nested_exec_target`）、`user_process_exec_slot_restore` 未恢复 process64 context CR3 致 #PF、静态 4 层 exec 私有栈在常驻 fork-child exec 占用后 clamp 碰撞（改按 user slot 动态 64KB 分层 + 每 CPU 位图，释放仅走直退/返回路径）；临时 `[EXEC-RESTORE]` 调试打印已清理。验证（QEMU 1024×768 SMP2 最终源码重建镜像）：命令/补全/历史/行内编辑/文件与系统信息/PgUp·PgDn 截图，`run /bin/hello.elf`+`echo back-ok`，`edit /data/tag2.txt` 跨越同核 logd exec 8–9 秒后保存 `bytes=12` 返回 `edit: Editor closed` 且 `cat` 输出 `persist-edit`，标题栏 X 关闭 shell 子进程后 F12 重开，字体回退 `face=UI-fallback`，`gate64 shell/desktop --smp 2` 双 PASS，串口 0 PANIC/EXCEPTION/STACK SMASH；证据见 [P1-2 状态](../status/HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md)、`docs/status/evidence-hpdesk-p1-2-2026-12-27/`、`docs/assets/desktop-p1-2-*.png`。边界：ring3 shell 高权限操作只读提示、`edit` 同步打开独立 Editor、`fontdemo` GUI-only、`reg set` 只读、`hepu_exec_env` rc 口径登记 `OPEN-EXEC-RC-01`。**下一执行起点：P1-3 Files 基础增强 + Notes/Calculator（已完成，见上条；主线转 P1-4 Tasks）**。
- **2026-12-27 P1-1 完成：全局快捷键 + 冷启纸面锁屏（`OPEN-DESK-HOTKEYS-01` 主体完成，`OPEN-DESK-BOOTLOCK-01` 关闭；残留 F9/F10 Columns 联动归 S2e-2）**：`desk_shell` 加修饰键分发（Alt+Tab/Alt+Shift+Tab、Ctrl+Alt+Delete、Ctrl+Alt+↑↓、Ctrl+Tab、Ctrl+W、Ctrl+S 对 Editor/Notes 合成 F5 保存、Ctrl+L/T/E/1..4、Win+E/T/C/M/D/L/R/←/→）、F 键与空桌面裸键对齐（F1 真实码 0xA0+反向、F2–F8/F11/F12、F9/F10 如实保留 Columns 待办、L/T/C/W/Tab/Space/侧栏滚动）、`Ctrl+Space` 先给 IME；内核新增 `/proc/cmdline`（第 8 个伪文件）不增 syscall；`notes_gui` 接 F5(0xA4) 保存。启动在 OOBE 判定后默认 `lock_enter()` 纸面锁屏，`hepu.lock=0`（cmdline 优先）或 `/system.conf lock=0` 禁用直进桌面，OOBE 未完成时 deferred 不抢占。验证（1024×768 SMP2）：冷启锁屏→解锁、两种关闭配置（cmdline 用仅测试 stage2 变体，产品 MBR 源码未改）、OOBE 不被抢占、完整按键交互串口/截图、最终重建镜像冒烟与 `gate64 desktop/shell --smp 2` 双 PASS；证据见 [P1-1 状态](../status/HPDESK_P1_1_HOTKEYS_BOOTLOCK_2026-12-27.md)、`docs/status/evidence-hpdesk-p1-1-2026-12-27/`、`docs/assets/desktop-p1-1-*.png`。边界：F9/F10 Columns 依赖 S2e-2；裸字母仅空桌面生效；Alt+Tab 直接轮转焦点；F3 Settings Panels UI 开关归 SHELL-02。**下一执行起点：P1-2 Terminal / `user/shell.c` 对齐**（已完成，见上条 P1-2；当前主线转 P1-3）。
- **2026-12-27 桌面迁移第二轮全量核查：剩余缺口登记与优先级（未改代码；P1 → P2 → P3）**：按 `hpdesk.c`/`hpdesk.h`/`hs_apps.c`/`hs_simple_apps.c`/`hsinput.c`/`hstouch.c`/`hs_systools64.c` 与 ring3 `desk_shell.c`/`k2apps/*`/`shell.c` 逐文件复核对齐，结论“仍未全部迁完”并纠偏旧清单（Input 其余键鼠项/System `SERVICES & STARTUP`/Dock 运行指示点/Battery 电源计划固定行均非 hpdesk 基线；Calculator 由 ✅ 改 🟡 缺小数/退格/正负号；About 完成；JPEG 壁纸与缩略图未迁；旧“工作区命名”源码未见）。新增开放项：`OPEN-DESK-HOTKEYS-01`（P1：修饰键快捷键整套 + F2–F7/L/T/C/W/Tab/show desktop/关闭焦点窗，输入 ABI 已有修饰位）、`OPEN-DESK-BOOTLOCK-01`（P1：冷启默认进纸面锁屏 + `hepu.lock=0`/`/system.conf lock=0`）、`OPEN-DESK-APPS-02`（P1+P2：Terminal 缺 cd/cp/mv/rm/run/edit 等 16+ 命令与历史/Tab 补全/回滚且 ESC 误退；Files 缺多标签/树/快捷目录/过滤/递归搜索/排序/网格缩略图/多选/拖拽/进度取消；Tasks 缺 CPU·MEM 列/四曲线/Devices/规格行；Notes 缺光标/滚动/Ctrl+S/清空/4096 B 与旧 `/notes.txt` 兼容；Calculator 缺小数/退格/正负号；JPEG 壁纸/缩略图未迁）、`OPEN-DESK-SHELL-02`（P2+P3：控制中心三页式、Panels 缺 `DYNAMIC ISLAND`/`CONTROL CENTER` 开关、灵动岛展开态（点击语义冲突待拍板）、EDID DPI>200 自动 150%、配置驱动几何/每应用规格/触摸捏合/驱动在线检查/自造占位文案清理）。**桌面执行顺序：P1-1 `HOTKEYS-01` + `BOOTLOCK-01` → P1-2 Terminal/shell → P1-3 Files 基础 + Notes + Calculator → P1-4 Tasks 数据；P2 收尾 Files 高级/Tasks 详情/JPEG、S2e-2（32 窗口/9 工作区/高级布局与窗口规则）与 `OPEN-DESK-WHEEL-01` 滚轮 ABI、`SHELL-02` 控制中心/Panels/EDID；P3 配置/触摸/文案清理/真机验证**。既有 P2（通知视觉、TINY-REFLOW、S3A-BACKEND、FILETIME、TZ、I18N、D2b X11、HUG3、FS-INODE-ATTR）保持并行。详见 [差距清单 §6](HPDESK_RING3_GAP_INVENTORY_2026-12-26.md) 与 [OPEN_BUGS](../status/OPEN_BUGS.md) 顶部四条。
- **2026-12-27 hpdesk 迁入 S3e-4 面板毛玻璃/软阴影外高光与组件 VOLUME/NETWORK（已完成，S3e 计划项收口；后续 S4 已收口，见下条，P2）**：`desk_shell.c` 接入纯壁纸采样毛玻璃（`glass_panel`/`glass_card`，Pass H/V 模糊 + tint alpha 206–216，12 槽缓存随 `g_bg_ver` 失效，`SYS_BRK` 扩堆）与 3 遍盒式软阴影（28 槽掩膜缓存，窗口移动不重建）+ 1px 外框与外高光（alpha 20），统一受 Display `WINDOW SHADOWS` 控制；覆盖 FULL/COMPACT 顶栏、内时钟岛（`shadow=0`）、展开侧栏、天气卡、系统卡、任务条、Dock、启动器、控制中心。源码盘点确认 hpdesk `hs_panel_render` 仅 CLOCK/CPU/MEMORY/WORKSPACES 有渲染器，ring3 系统卡扩高 124→168 补真实 VOLUME（N/A/MUTED/%，AC97 实测 75%）与 NETWORK（LINK UP/DOWN/N/A）。验收修掉内岛阴影压顶栏/顶部白线，并修既有 `draw_round_outline` 200% `r` 未缩放导致的尖角外凸。验证（QEMU 1024×768 SMP2 最终镜像、未改内核）：SANTORINI 换壁纸玻璃重算、阴影 OFF 窗下沿 `(181,179,179)`→`(237,234,235)` 再恢复、200% 中文圆角与 `音量 75%`/`网络已连接` 可读无重叠、`gate64 desktop/shell --smp 2` 双 PASS、串口 0 PANIC/EXCEPTION/STACK SMASH；11 图+8 日志+2 脚本与 6 展示图见 [S3e-4 状态](../status/HPDESK_SHELL_S3E4_GLASS_SHADOW_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3e4-2026-12-27/`、`docs/assets/desktop-s3e4-*.png`。边界：玻璃只模糊壁纸不模糊窗口（同 hpdesk 口径）；启动器/控制中心玻璃已接未单独截图；S3e-3 隐藏把手与工作区点相邻视觉小项未改；下一步 S4 由用户确认桌面命名与旧 `hpdesk.c` 处置。
- **2026-12-27 S4 收口：Hepu Desktop（hpdesk）命名落地与 64 位内核态 hpdesk 退役（已完成；P2）**：用户授权自行拍板。对外统一名 **Hepu Desktop（hpdesk）**：`desk_udesk.c` 后端展示名 `Hepu Desktop (hpdesk)`，`about_gui.c` 与 `settings_gui.c` About 的 DESKTOP 行改 `HPDESK RING3 - /BIN/UDESK64.ELF`；内部技术标识（`/bin/udesk64.elf`、`user/apps/desk_shell`、注册名 `udesk`、门禁 `[UDESK]` 标记）不改名。旧 `kernel/shared/desktop/hpdesk.c` 冻结为只读参考基线并停止编入 64 位内核（连同 `desk_hpdesk.c`/`hs_apps.c`/`hs_simple_apps.c`/`hs_ui.c`/`hsqml.c` 从 `kernel/arch/x86_64/Makefile` 移除；源码保留供 32 位兜底与参考；`hpdesk.c`/`desk_hpdesk.c` 文件头注明）。5 个 64 位可达 helper 收口：`hs_edid_summary`/`hs_edid_dpi` 迁到新共享 `kernel/shared/desktop/hs_edid.c`（32/64 共用；`hpdesk.h` 声明；`syscall64_full.c`/`desktop64.c` 不动），`desk_scale_hint` 由 `desk_runtime.c` 64 位分支返回 100，`process64_full.c` 删 `hpdesk_mark_dirty` 每秒调用，`net64_dhcp.c` 删旧桌面通知块（ring3 由 NETWORK 行/顶栏图标反映）。验证（QEMU 1024×768 SMP2 最终镜像）：ring3 默认桌面/DHCP/LINK UP/weatherd 正常；About 与 Settings About 新命名；Settings Display `edid=1 dpi=100` 与 `EDID / DPI 260 X 195 MM - PREF 1024 X 768`；新 64 位 ELF 无 hpdesk/hs_apps/hsqml/hs_ui/hs_ime/hs_simple 符号（text 1,051,348→1,050,330 B）；`gate64.py --mode desktop/shell --smp 2` 双 PASS；交互+门禁串口 0 PANIC/EXCEPTION/STACK SMASH；`make -C user` 0 warning、`make -j4`（32 位内核）rc=0、`tools/make_single_img64.sh` rc=0、`check_boot_layout` OK。证据 6 图 + 5 文本 + 4 日志 + `ui.py`：`docs/status/evidence-hpdesk-s4-2026-12-27/`；展示图 `docs/assets/desktop-s4-*.png`；详见 [S4 状态](../status/HPDESK_S4_CLOSURE_2026-12-27.md)。边界：同目录旧桌面周边（`hsinput.c`/`hs_ime.c`/`hs_oobe64.c`/`hs_systools64.c`/`term64.c` 等）仍在 64 位 `C_SOURCES` 且部分符号被 ELF 保留，未逐文件清理；32 位未跑 QEMU；内部标识未改名；既有 P2 保持开放。
- **2026-12-27 hpdesk 迁入 S3e-3 悬停展开式图标 Dock（Dock + Panels 宽高/图标配置 + 高缩放布局修正，已完成；S3e 余面板玻璃阴影精修与组件 Clock/Volume/Network/Custom，P2）**：`desk_shell.c` 还原 `hs_dir_dock`——隐藏态底部中心 120×6 把手，鼠标进底部 60 逻辑像素展开 7 个内置应用（Terminal/Files/Settings/Editor/Calculator/Notes/About，跳过未内置 Browser）；默认 400×64/图标 44，accent 圆角方格 + `tileglyph`，水平距离 110 内线性放大最多 base/2、底边对齐，圆角容器 + 半透明 alpha 232 + 描边/高光 + 阴影 alpha 56；点击 `launch_app`，Dock 上右键被吞。`/data/k2_dock_width`（320–480）、`height`（56–80）、`icon`（36–48）单字节选项索引默认 `{2,1,2}`，启动 `dock_prefs_load()` 日志 `dock prefs ... idx=212 (persist=1)`，每 16 tick `dock_prefs_poll()` 热更新 `source=settings`。`settings_gui.c` Panels 统一 10 行紧凑几何，新增 DOCK WIDTH/HEIGHT/ICON SIZE 三行点击循环写盘并日志 `[SETTINGS-GUI] dock=... idx=... px=... path=...`，`READY ... dock=212`，200% 中文方向键滚到底可读。验收中修：工作区点回屏底上方 5px；任务条仅 `g_fh>=700` 抬到 Dock 最大高度上方（默认 y=630..662），低分辨率/高缩放保持 `fh-48`；`dock_visible_now()` 在侧栏打开、工作区点/天气卡/任务条矩形上抑制展开；非抬升有窗口任务条或侧栏盖住时不画隐藏把手。验证（QEMU 1024×768 SMP2 最终源码重建镜像，`user` 0 warning、镜像脚本 rc=0、未改内核）：100% 隐藏/展开 7 图标、点 Settings→Panels 400/64/44→440/72/48 即时热更新且关窗悬停新尺寸、任务条抬升；冷启预置 440×72/48 `persist=1` 即渲染，Dock 右键 0 次；200% 中文悬停天气卡“更换”不展开、侧栏打开 Dock/把手隐藏（最终补拍）、关闭侧栏后正常展开、Panels 方向键滚底三行/页脚可读、点击 DOCK WIDTH 400→440；最终镜像 `gate64.py --mode desktop/shell --smp 2` 双 PASS；4 组交互串口 + 2 份门禁串口 0 PANIC/EXCEPTION/STACK SMASH。12 张截图 + 11 份日志/脚本/说明与 6 张展示图见 [S3e-3 状态](../status/HPDESK_SHELL_S3E3_DOCK_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3e3-2026-12-27/`、`docs/assets/desktop-s3e3-*.png`。边界：非真正 backdrop blur、无运行指示点/最小化到 Dock/外部 HUG3 图标，200% 展开为瞬态遮盖；S3e 余项（面板玻璃/阴影与 VOLUME/NETWORK）后续已由 S3e-4 完成（见上条）；原 Clock/Custom 项经源码核对 hpdesk 无 Custom 渲染器、Clock 已有桌面时钟。

- **2026-12-27 hpdesk 迁入 S3e-2 联网天气（受控内核天气 ABI + 非驻留 worker + 桌面卡/侧栏预报，已完成；S3e 余悬停图标 Dock/面板玻璃阴影精修，P2）**：新增 `kernel/include/hepu_weather.h`（ABI=1，`CMD_FETCH`，`BODY_MAX=8192`，固定源 `http://t.weather.itboy.net/api/weather/city/101250601`）、`SYS_WEATHER_FETCH=268`/`SYS_MAX=269` 与 `syscall_num_check.h` 登记；`wrap_weather_fetch` 仅 `/bin/weatherd.elf` 放行（非 weatherd 临时探针实测 `rc=-1`），不接受用户 Host、无 IPv4 lease 返回 `-2`、`http64_get_timeout` 超时 1..8s、非 2xx/-4、空 body/-5、成功返回正文长度。新增非驻留 `user/apps/weatherd/weatherd.c` 与构建/镜像接线：解析 status=200/city/wendu/shidu/type/high/low，成功原子写 `/data/k2_weather(.state)`；失败不覆盖旧数据只写 `state ok=0 reason=...` 并如实打印负 rc。`desk_shell` 启动/16 tick 轮询，tick≥200 且 link up 拉起 worker，新鲜 60000 tick（约 10 分钟）刷新、否则 6000 tick（约 60 秒）重试；天气卡与侧栏 compact/full 接真实温度/描述、`常德市 · 41%`、Today/Tomorrow（右对齐）、`Live forecast`，并覆盖 `No network / Offline - tap card`、`Weather N/A / Service unreachable`、`Stale - retrying / Stale data - retrying`，不伪造数据；语言目录 606→617 条。验证（QEMU 1024×768 SMP2 最终源码重建镜像）：在线英文/200% 中文真实返回 `8.3 / 晴 / 1~12 / 3~14`（`[WEATHER] fetch ok: 3989 body bytes`），断网无 worker 且卡/侧栏离线态，restrict 不可达 `fetch rc=-3` 明确 `Service unreachable`，预置旧数据保留 `6.5 多云` 标 stale，连续约 94s 确认 `tick=200` 失败后 `tick=6200` 60 秒重试，非 weatherd 权限 `rc=-1` 而 weatherd 仍成功，`gate64.py --mode shell/desktop --smp 2` 双 PASS，7 组串口 0 PANIC/EXCEPTION/STACK SMASH；11 张截图 + 16 份日志/脚本 + 6 张展示图见 [S3e-2 状态](../status/HPDESK_SHELL_S3E2_WEATHER_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3e2-2026-12-27/`、`docs/assets/desktop-s3e2-weather-*.png`。S3e 未完成项（后续更新：图标 Dock 已由 S3e-3 完成，见上条）：面板毛玻璃/阴影精修、桌面组件 Clock/Volume/Network/Custom；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3e-1 面板与桌面组件（Settings Panels 6 项真实开关 + desk_shell 桌面 CPU/内存/工作区/电池组件，已完成；S3e 余图标 Dock/玻璃阴影精修，P2；联网天气已由 S3e-2 完成）**：`settings_gui` Panels 页 7 行（`APPS SIDEBAR` / `WEATHER CARD` / `DESKTOP CLOCK` / `DESKTOP WIDGETS` / `TASKBAR / DOCK` / `WORKSPACE DOTS` 为 54×22 `ON/OFF` 真实开关，写 `/data/k2_panel_*` 单字节 0/1，默认全开；第 7 行保留 `NOTIFICATIONS` 四角循环），`READY panels=111111`、点击日志 `[SETTINGS-GUI] panel=… value=… path=…`，紧凑/200% 7 行滚动无裁切，`ui_lang_catalog.h` 扩到 606 条；`desk_shell` 启动 `load_panel_prefs()` + 每 16 tick `panel_prefs_poll()` 立即隐藏/恢复对应绘制与命中（侧栏把手、天气卡、时钟、组件卡、任务栏/Dock、底部工作区点）且持久化（关闭侧栏不回写 `k2_sidebar_open`，重开恢复原展开态）；新增右上 176×124 系统组件卡（`SYSTEM/LIVE`、CPU 核数、内存 used/total MB 每 300 tick 刷新、4 个工作区数字方块可点击切区并双向同步、电池按真实 `SYS_SYSTEM_STATUS` 显示 `N% [CHG]`/`NO BATTERY [AC]`/`N/A` 不伪造），动态值走 raw+`hui_tr` 片段中文化。验证（QEMU 1024×768 SMP2 最终源码重建镜像）：默认组件卡 `CPU 2 CORES / MEM 92 / 512 MB / WORKSPACE 1 2 3 4 / BATTERY N/A`；Panels 7 行 ON/OFF，前三项关闭后桌面分别隐藏天气/时钟/组件，六项全关仅剩顶栏，逐项恢复全部回显；组件方块点击 `slot=1/3/0` 切区并同步底部指示点；200% 中文（`/data/k2_uiscale=200` + `/lang.conf=zh`）桌面组件 `系统/实时/处理器 2 核/内存 82 / 512 MB/工作区/电池 N/A` 与 Panels 两屏滚动 7 行无重叠；`snapshot=off` 实盘关闭 WEATHER CARD + DESKTOP WIDGETS 重启冷启保持隐藏（`panels ... weather=0 ... widgets=0 (persist=1)`、Settings `panels=101011`）；`gate64.py --mode shell/desktop --smp 2` 双 PASS；归档串口 0 PANIC/EXCEPTION/STACK SMASH、构建 0 error/warning；19 张截图 + 11 份日志与 5 张展示图见 [S3e-1 状态](../status/HPDESK_SHELL_S3E1_PANELS_WIDGETS_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3e1-2026-12-27/`、`docs/assets/desktop-s3e1-*.png`。S3e 未完成项（后续更新：联网天气已由 S3e-2 完成、图标 Dock 已由 S3e-3 完成，见上条）：面板毛玻璃/阴影精修、组件其余 Clock/Volume/Network/Custom；电池 VALID/ABSENT 分支待 ACPI 环境补验；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3d-2 系统工具（System Tools 三页 + Settings System 真实后端，已完成；下一项 S3e 联网天气/桌面组件/系统工具套件，P2）**：新增 `SYS_SYSTOOLS(267)`（`kernel/include/hepu_systools.h` ABI=1，`SYS_MAX=268`）——任意 ring3 只读快照 `DEV_SNAPSHOT/DISK_SNAPSHOT/LOG_SNAPSHOT/REG_SNAPSHOT/ASSOC_SNAPSHOT/CLOCK_SNAPSHOT`，受控动作 `USB_MOUNT/USB_UMOUNT/FSCK` 仅 `systools_gui/settings_gui`、`LOG_CLEAR` 仅 `systools_gui`。新增 ring3 `systools_gui`（第 9 个内置应用 System Tools，760×500 可缩放，DEVICES[PCI/USB/DRIVERS]、DISK、LOG 三标签，REFRESH/MOUNT USB/UNMOUNT USB/RUN FSCK/CLEAR LOG，鼠标+键盘，200% 紧凑重排无裁切，单实例 `focus-existing`）；`settings_gui` System 页 8 行真实项：LANGUAGE、STORAGE（系统盘/USB 容量 + MOUNT/UNMOUNT USB）、REGISTRY（只读浮层/空态）、FILE ASSOCIATIONS（11 条只读浮层 + `* REGISTRY` 覆盖标记）、DRIVERS（8/8）、DATE & TIME 实时 RTC、SYSTEM UPDATE 明确 `NO ONLINE UPDATE SOURCE`、SERVICES & STARTUP `PENDING BACKEND`，底部动作成功金色/失败红色（MOUNT USB 无设备 rc=-1 红色 `MOUNT USB FAILED - NO USB STORAGE rc=-1`）；注册表/文件关联浮层滚动+CLOSE/Esc、compact 坐标补偿；`ui_lang_catalog.h` 593 条（新增标题/标签/按钮/空态词条并补全 `TAB SUBTAB` 提示）。验证（QEMU 1024×768 SMP2 最终源码重建镜像）：英文/中文 Settings System、注册表空态、文件关联 11 条、MOUNT USB 失败提示；System Tools PCI 6 项/USB/DRIVERS 8 项/DISK（471752×512=230MB、ext2 HEPU_ROOT 224MB 用 31MB 13%、MBR P1 0x83 LBA13000）/FSCK `Filesystem is CLEAN` rc=0 底部 `FSCK: PASS`/LOG 6 行 192B→清空 1 行 38B 底部 `KERNEL LOG CLEARED`；单实例 `focus-existing app=SYSTEM TOOLS win=1`；中文 200%（`/data/k2_uiscale=200` 逻辑 512×384）Settings System 与注册表浮层、System Tools 三页紧凑无裁切；`gate64.py --mode shell --smp 2` 与 `--mode desktop --smp 2` 双 PASS；归档串口 0 PANIC/EXCEPTION/STACK SMASH、构建 0 error/warning；28 张截图 + 5 份串口 + 构建/门禁日志与 6 张展示图见 [S3d-2 状态](../status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3d2-2026-12-27/`、`docs/assets/desktop-s3d2-*.png`。新登记 `OPEN-DESK-I18N-01`（P2：中文动态值/系统工具底层文本仍英文）；余项：Services & Startup 仍 `PENDING BACKEND`、USB 真实挂载/卸载无真 U 盘验证；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3c 切片 2c（全局 UI 缩放 100–200%：逻辑表面 + 矢量重渲染 + 高倍率/小屏紧凑断点，已完成；S3d-2 系统工具随后完成，见上；P2）**：`libhepuui` 的 `hui_surf_t` 改为逻辑 `w/h` + `ui_scale_pct`（固定或跟随进程全局 `g_hui_ui_scale_pct`），所有 `hui_*` 按倍率换算物理像素并重新渲染矢量字形/圆角/描边，非整窗位图拉伸；`desk_client.c` 在 `hui_theme_poll()` 轮询 `/data/k2_uiscale`（`"%d\n"`，合法 100/125/150/200，钳 100..200），变化触发应用整窗重绘；`desk_shell.c` 区分物理 `g_pw/g_ph` 与逻辑 `g_fw/g_fh`，窗口/命中/拖拽/最大化/全屏用逻辑坐标、鼠标物理输入换算逻辑、壁纸/合成/光标用物理 `g_fb_surf`，scale 变化重排全部窗口并发 `HDESK_EV_RESIZE` 原生 reflow；Settings Display 新增 `UI SCALE` 行 4 按钮（100/125/150/200，250 档已按用户决定移除）写 `/data/k2_uiscale`，冷启持久化实测（150%/200%），旧值 250 冷启被钳为 200%。高倍率适配：顶栏 compact dense 布局、锁屏日期/时钟与登录页统一 `lock_login_layout`（普通 fh≥480/紧凑 fh<480）、桌面时钟按 `g_fh` 缩放、侧栏紧凑 3 行全 8 应用 + 天气页重排、启动器 `launcher_geom` 紧凑 4×2 卡片并贴合高度；Settings `settings_compact()=w<640||h<480` 4×2 页签 + 右侧滚动（上下键 ±60/左右翻页）；修复高倍率新开 Settings 首绘仍按 800×540 溢出的初始尺寸同步（6 个 app 连接后 `g_win_w=d.surf.w; g_win_h=d.surf.h`）；`files_gui` 保留 MODIFIED 日期列（阈值 430→330、列距 150）；`about_gui`/`tasks_gui` 紧凑布局（About 9 行全显；Tasks 5 列 4 行全显），`editor_gui` 窄窗短提示。验证（QEMU SMP2，最终源码重建镜像）：1024×768 下 100% Display 仅 4 档、100/125/150% Settings、150% Files/Calculator/Terminal、200% 即时切换与冷启桌面/启动器/侧栏/Files（三列含修改时间）/Tasks（5 列）/Settings Display 矢量清晰无裁剪；旧 `k2_uiscale=250` 冷启钳为 200%；150% 纸面锁屏+登录页；冷启 150%/200% 持久化；800×600@100/150、640×480@100 Settings 紧凑滚动与 800×600@150 启动器；200% 首启 OOBE 四步+欢迎页+创建账户进桌面全流程通过（修复 `oobe_sf` 物理屏字号换算）；`gate64.py --mode shell --smp 2` 与 `--mode desktop --smp 2` 双 PASS，串口 0 PANIC/EXCEPTION/STACK SMASH，构建 0 error/warning；200% 终版截图 14 张 + 串口/门禁/构建证据（250 设计期截图归档 legacy-250）见 [S3c-2c 状态](../status/HPDESK_SHELL_S3C2C_UI_SCALE_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3c2c-2026-12-27/`、`docs/assets/desktop-s3c2c-*.png`。关闭 `OPEN-DESK-SMALLRES-01`；`OPEN-DESK-OOBE-SCALE-01` 登记后已修复关闭（200% 首启 OOBE 字号按物理屏高换算，四步完成进桌面）；验证缺口：F11 全屏 HMP 键未生效、屏保/控制中心/通知中心 200% 未逐一截图、1280×1024@150/200 与 640×480@150+ 未逐一交互。既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3c 切片 2b（运行时分辨率切换：SYS_DISPLAY SET_MODE + FB 重映射 + 窗口原生重排 + 冷启持久化，已完成；下一片 S3c-2c UI 缩放 100–200%，P2）**：`kernel/include/hepu_display.h` ABI=2 新增 `HEPU_DISPLAY_CMD_SET_MODE` 与 OK/ERR_MODE/ERR_PERM/ERR_SWITCH/ERR_REMAP；`fs_mm_sys.c` 新增 `mm64_map_phys_internal_at`；`syscall64_full.c` 的 FB acquire 按最大模式（1600×1200×4≈7.68 MB）一次性预留 VA，SET_MODE 校验桌面为 FB owner 与模式表后调用 `gfx64_switch_runtime_mode`、清屏并在同一 VA 重映射新后台缓冲（失败尝试回滚），释放/退出拆 PTE 还 VA；`shm64.c` 改 24 段×2048 页（单段 8 MiB）；`desk_shell.c` 所有窗口 SHM/锁屏缓冲按 ceiling 1600×1200 分配，Settings Display 新增 6 模式按钮写 `/data/k2_resolution`，启动与每 16 tick 轮询应用，窗口按全屏/最大化/贴靠/普通规则 clamp 重算并给 `HDESK_CAP_RESIZE` 应用发 resize 原生重排，跨分辨率不播壁纸淡入；修复验证中静态 `g_bg_cache` 使 `udesk64.elf` RW PT_LOAD 17.1 MB 超内核 `ELF64_MAX_LOADSZ` 16 MiB 启动回退文本的问题（改 SYS_BRK 按 ceiling 动态分配，RW 降至 9.4 MB），并修复 Display 页新增第 6 行后底部文案压字。验证（QEMU SMP2，最终源码重建镜像）：1024×768 Display 中文页无重叠；实时切 1280×1024 `display set_mode ok`+`reflow windows=1 screen=1280x1024` 并截 1280×1024；预置 `/data/k2_resolution=800X600` 冷启启动即切 800×600 桌面/Settings 在屏内；最大化 Settings 在 1280×1024 `resize 1268x894 reflow`，再切 800×600 `display set_mode ok`+`reflow windows=1 moved=1`+`resize 788x470 reflow`，非位图缩放；`check_boot_layout.py` OK（1,058,120/1,441,792 B，73.39%）；`gate64.py --mode shell/desktop --smp 2` 双 PASS；run2/3/4 串口 `PANIC/EXCEPTION/STACK SMASH` 均 0；6 张截图+过滤串口+构建/布局/门禁证据；见 [S3c-2b 状态](../status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3c2b-2026-12-27/`、`docs/assets/desktop-s3c2b-*.png`。边界：S3c-2c UI 缩放 100–200% 未做；800×600 固定尺寸页底部轻微挤压登记 `OPEN-DESK-SMALLRES-01`（P2）；锁屏缓冲在非 1024×768 模式未单独截图、640×480/1152×864/1600×1200 未逐个交互截图；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3c 切片 2a（高级配色与壁纸过渡：自定义强调色/背景色板 + AUTO 壁纸取色 + 16 帧壁纸淡入，已完成；S3c-2 拆为 2a→2b→2c，下一片 S3c-2b 运行时分辨率，P2）**：新增 `libhepuui/src/ui_color_cfg.c`（`/data/k2_colors.conf` 16B 定长 `accent=NN\nbg=NN\n`：8 强调色预设 0x7059C6/0xBB443C/0xAD6118/0x8A7100/0x207F7F/0x2F6FAE/0x8352B0/0xAD4380、`08=AUTO`、`09=THEME`；9 背景色板与 hpdesk `g_color_presets` 同值 + `09=THEME`；`/data/k2_colors.auto` 14B `accent=RRGGBB\n` 共享解析色）与 `desk.h` API；AUTO 取色 6×4 网格去 12.5% 边距取最饱和像素旋转主题色相（默认壁纸 `0xe3e50→0x4389a7`、WARM `0x493626→0xa76e43`、酒红 SOLID `0x3a1f2b→0xa7436c`，低饱和回落主题），`hui_color_on_accent` 自动深浅前景；`desk_shell.c` 新增 `color_reload` 每 16 tick 轮询主题/壁纸/布局/配色/auto、`load_pal` 叠加配色、`hp_accent` 适配、AUTO 采样写 auto、16 帧壁纸淡入（192×144 旧缓存降采样，`fade start/done frames=16`）、满屏 PNG 时改 bg 不重建缓存，以及检测到变化暂缓 3 tick 合并 Settings 多文件落盘（修复 SMP2 下点背景色块旧底色 SOLID 闪一帧）；`desk_client.c` `hui_theme_apply/poll` 纳入 accent/bg/auto 并同步全部内置应用；`settings_gui.c` Appearance 新增 8 强调色色块 + 自动/主题、9 背景色块 + 主题（点背景色块同时切 SOLID），全中文化（`ui_lang_catalog.h` 总 562 条）；`settings_gui` pill/选中导航、`editor_gui/files_gui/tasks_gui` 按钮、`calculator_gui` 运算符键前景改 `hui_color_on_accent`。验证中修复 `draw_frame` 末尾无条件清 `g_redraw` 导致淡入停帧（改为 `if (!wp_fade_active()) g_redraw = 0`）。QEMU 1024×768 SMP2：中文 Appearance 新控件无重叠；WARM 淡入 16 帧完成并停帧截到混合中间帧；点酒红背景色块仅 1 次 `colors cfg` + 1 次 `fade start/done`（断言 `fade_starts=1 colors_cfg=1`）；AUTO 三场景采样；snapshot=off 持久化离线 debugfs 读回 `accent=08 bg=08`、`wallpaper=5`、`k2_colors.auto=A7436C`，同一镜像冷启动读回并桌面直接呈酒红+玫红强调色、Appearance 高亮 AUTO 与第 9 背景色块；`gate64.py --mode shell/desktop --smp 2` 双 PASS、`check_boot_layout.py` OK（内核未改）、串口 0 PANIC/EXCEPTION/STACK SMASH；9 张截图+过滤串口+持久化/构建/镜像/门禁证据；见 [S3c-2a 状态](../status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3c2a-2026-12-27/`、`docs/assets/desktop-s3c2a-*.png`。边界：S3c-2b 已完成（见上）；S3c-2c UI 缩放 100–200% 未做，Display 页底部仍如实标注 S3C-2；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3c 切片 1（Display 页真实显示信息 + 屏保 + 窗口阴影 + Modern 光标 + SYS_DISPLAY 只读 ABI，已完成；S3c-1 完成，后续 S3c-2a 亦已完成（见上），下一片 S3c-2b 运行时分辨率，P2）**：`kernel/include/syscall.h` 新增 `SYS_DISPLAY 266`（`SYS_MAX 267`），新增 `kernel/include/hepu_display.h`（`HEPU_DISPLAY_CMD_INFO`、`hepu_display_info_t`），`syscall64_full.c` 的 `wrap_display` 真读 `gfx64_get_info`/`gfx64_fb_desc`/`gfx64_runtime_mode_count/at`/`hs_edid_summary`/`hs_edid_dpi` 并 `copy_to_user`；不提供 SET_MODE、不伪造刷新率，`switch_supported` 如实反映 dispi 模式表；新增 `libhepuui/src/ui_display_cfg.c`（`/data/k2_display.conf` 33 字节定长：shadow/cursor/screensaver=00|01|05|10）与 `ui_cursor_modern.c` + `ui_cursor_modern_data.c`（与内核同一组 128px 线稿源图按 24px 名义尺寸生成，id0 14×24、与 Classic 18×24 同高；逐行连续位流解析、alpha 混合；c4d72c3a 后修复初版误用内核 48px 数据导致光标偏大的问题）；`settings_gui.c` Display 页从占位改为真实显示信息（当前 1024×768/32bpp/100DPI/EDID 260×195mm/6 模式）与屏保 关/1/5/10 分钟、窗口阴影 关/开、光标 经典/现代三组控件，写配置并即时通知；`desk_shell.c` 启动读配置、每 32 tick poll 并实时应用阴影门控/Modern 光标/屏保纯黑帧+`SYS_FB_FLIP`、任意键鼠唤醒且唤醒输入不穿透（鼠标按下唤醒吞到主键释放）、锁屏/OOBE 不计入空闲；`ui_lang_catalog.h` 新增 17 条中文（总 554），副标题 `、` 缺字改 ` / `；修复初版屏保保存多写前导零（001/005→01/05）、Modern 光标位流跨度错误（锯齿折线→标准箭头）、锁屏 70s 解锁瞬间可能误黑屏三个验证中问题。QEMU 1024×768 SMP2 验证：1 分钟屏保约 60.3s 黑屏（nonblack=0）并键盘唤醒；鼠标按键唤醒不穿透下方设置按钮（`wake type=mouse ... buttons=1`，未改设置）；非 snapshot 写入 `shadow=0 cursor=1 screensaver=05` 离线 debugfs 读回、冷启动 `source=startup` 读回 5 且 Display 页高亮；`screensaver=10` 冷启解析；锁屏 70s 解锁后 5s 不误黑屏；`gate64.py --mode shell/desktop --smp 2` 双 PASS、`check_boot_layout.py` OK（kernel 1,055,112/1,441,792 B，73.18%）、串口 0 PANIC/EXCEPTION/STACK SMASH；10 张截图+4 份过滤串口+持久化/像素差/构建/门禁证据；见 [S3c-1 状态](../status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3c1-2026-12-27/`、`docs/assets/desktop-s3c1-*.png`。边界：S3c-2 的运行时分辨率已由 S3c-2b 完成（见上），UI 缩放 100–200%、壁纸淡入取色、自定义色板未做，Display 页底部已如实标注 S3C-2；既有 P2 保持。
- **2026-12-27 hpdesk 迁入 S3b 切片 5（ring3 拼音 IME + Settings Input 后端 + 锁屏揭示/解锁淡出 + CJK 3813 字 + ext2 SMP 并发修复，已完成；S3b 切片 1–5 主体完成；后续 S3c 切片 1 已完成（见上），下一批 S3c-2→S3d-2→S3e，P1）**：内核 `input_uapi.h`/`sys_input64.c` 在 KEY 事件高 8 位上报 Ctrl/Shift/Alt/Win 修饰键，`libhepuui` 新增 `ui_ime.c`/`ui_ime_cfg.c` 移植共享 IME 词库与 `/data/ime.conf`、`/data/ime/freq.txt` 持久化，`desk.h`/`desk_client.c` 新增 `HDESK_MSG_TEXT_CARET=9`/`HDESK_EV_TEXT=4`/`hdesk_poll_event_ex`/`hdesk_set_text_caret`；`desk_shell.c` 加全局 IME（候选条 560×62 跟随光标、`1–9`/鼠标点选、`0` 翻页、`Ctrl+Space` 切中英、无候选提交原始拼音、锁屏/OOBE/口令框不进入 IME）与锁屏 320ms 揭示/解锁淡出日志（`reveal done`/`fade mid`/`unlock fade done`）；Editor/Notes/Terminal/shell 接 UTF-8 提交、安全退格与光标上报；Settings Input 页三行真实控件（模式/候选 5·7·9/词频）写配置并同步 `Ctrl+Space`；`HepuCJK.ttf` 扩至 3813 字（678,624 B，DroidSansFallbackFull Apache-2.0 + DejaVu 标点，生成脚本 `tools/fonts/build_hepu_cjk.py`，`HUI_CJK_BUF_SIZE` 704 KB）；修复 64 位 ext2 SMP 并发元数据损坏（`ext2_read_inode/write_inode` + `ext2_64_lookup`/`list_dir`/`list_dir_entries_range`/`read_dir`/`read_contig` 加 `fs_lock_enter/exit` 事务锁，连续 4/4 `freq_probe` 通过、rootfs `e2fsck -fn` 0 错误，`/data/ime.conf` 与 `/data/ime/freq.txt` 正确落盘）；QEMU 1024×768 SMP2 新默认镜像 28 张截图 + 6 份串口过滤 + `gate64 --mode shell/desktop --smp 2` 双 PASS + `check_boot_layout.py` OK（kernel 73.10%）；残留 `OPEN-FS-INODE-ATTR-01`（P2，inode 属性跨调用 RMW 未单事务）与既有 P2；见 [S3b5 状态](../status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)、证据 `docs/status/evidence-hpdesk-shell-s3b5-2026-12-27/`。
- **2026-12-27 hpdesk 迁入 S3b 切片 4（CJK 字体回退 + English/中文界面切换 + SYS_AUTH ABI 4，已完成；S3b 下一片 IME/Settings Input 与解锁淡出动画，P1）**：新增 `kernel/fonts/HepuCJK.ttf`（初版 214,968 B / 829 字；S3b5 已扩至 3813 字，见上），4 个镜像脚本写入 `/fonts/HepuCJK.ttf`；`libhepuui` 的 `ui_draw.c` 增加 CJK 回退字体加载、UTF-8 解码、128 槽 48×48 字形缓存与 raw/translated 两套绘制 API（用户数据不翻译，等宽终端不翻译）。新增 `ui_lang.c`（`/lang.conf` 优先、回退 `/system.conf` 的 `lang=`，默认英文；`hui_lang_is_zh/poll/reload/preview` + `hui_tr`）与 `ui_lang_catalog.h` 530 条中英映射；`hui_theme_poll()` 同时轮询语言变化，内置应用自动重绘。`HEPU_AUTH_ABI` 3→**4**，新增 `CMD_SET_LANG(6)`（仅 `udesk64`/`settings_gui`），写 `/lang.conf` 并重写 `/system.conf` 保留既有 `utc_offset_min`（缺失回退 480，支持负值），串口 `[AUTH] desktop lang=... tz=... rc=...`；修复 `ext2_64_write_file` 返回写入字节数导致语言切换误报 `rc=-2` 的真 bug。`settings_gui` System 页新增 English/简体中文两按钮，调用后端并即时 `hui_lang_reload()` 重绘；桌面时钟日期中文（`12月27日 星期日`）、启动器搜索匹配中英文名、主题通知与 OOBE 步骤/欢迎/角色文案本地化；Files/About/Tasks/Editor/Notes 中文界面并对文件名、路径、正文、进程名走 raw 防误译。验证：QEMU 1024×768 SMP2 英文 OOBE 预览中文、中文 OOBE Developer 全流程 (`hepu/hepu1234` role=2)、中文桌面/启动器/Settings 外观页、Settings System 实时 en↔zh 且三条日志同步、提取 rootfs 验证 `/lang.conf=zh` 与 `/system.conf` tz=480、重启直接中文桌面、中文纸面锁屏/登录解锁、Files/About（最终副标题与 `总计` 修复）/Tasks/Calculator/Terminal/Notes/Editor 中文渲染、东京时区中文 OOBE+Normal 用户 + 切换 en↔zh 后 `/system.conf` 保留 `utc_offset_min=540`；30 张截图 + 7 份串口过滤 + 2 份配置提取 + `gate64 desktop/shell --smp 2` 双 PASS，boot-layout OK（kernel 1,053,256/1,441,792 B，73.05%），全程无 EXCEPTION/PANIC/STACK SMASH；详见 [S3b4 状态](../status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3b4-2026-12-27/`、`docs/assets/desktop-s3b4-*.png`。边界（S3b5 更新）：CJK 初版 829 字已扩至 3813 字（DroidSansFallbackFull + DejaVu 标点，`tools/fonts/build_hepu_cjk.py`），新增中文仍需检查 cmap 覆盖；Terminal shell 自身输出仍英文；IME 模式/候选/词频、Settings Input 页与锁屏揭示/解锁淡出动画已在 S3b5 完成仍未迁，不宣称 S3b 完成；既有 `OPEN-DESK-TZ-01` 等 P2 仍开放。下一片 P1：IME 后端与 Settings Input 页，随后解锁淡出动画。
- **2026-12-27 hpdesk 迁入 S3b 切片 3（Settings Accounts 真实后端 + 锁屏登录账户切换 + SYS_AUTH ABI 3，已完成；S3b 下一片 CJK/语言切换与 IME，P1）**：`HEPU_AUTH_ABI` 2→**3**，`SYS_AUTH` 保留 STATUS/VERIFY/CREATE 并新增 `CMD_LIST(3)`（任意 ring3 只读枚举 `/account.conf` 机主 + `/users.conf` 已激活本地账户，最多 9 项，跳过重名/非法角色）、`CMD_LOGIN(4)`（仅 `/bin/udesk64.elf`：机主 `auth64_verify_password`+`session_clear`，本地账户 `accounts64_authenticate`+`session_set`，返回 1/0，串口 `[AUTH] desktop login`）、`CMD_CHANGE_PW(5)`（`udesk64`/`settings_gui`：按当前 session 改密，机主写 `/account.conf` 保留 role/adminhash，本地写 `/users.conf`，新口令 6..55，落盘失败回滚，串口 `[AUTH] desktop chpw`）；`auth64.c`/`accounts64.c` 新增 `owner_role`/`role_at`/`change_password`。`desk_shell` 登录页默认选中当前用户，Tab/方向键/点击用户名在机主与本地账户间循环，头像首字母与多账户提示联动，提交改走 `CMD_LOGIN`，成功后 `[LOCK] auth ok user=... (owner|local)`；`settings_gui` Accounts 删除 `PENDING BACKEND`，显示 CURRENT USER/ROLE/SIGN-IN ACCOUNTS+名单，新增 CHANGE PASSWORD 三字段掩码表单（空旧口令/错旧口令/6-55 长度/两次不一致校验与 `PASSWORD UPDATED.`，失败回滚，100 tick 刷新）。验证：QEMU 1024×768 SMP2 双账户夹具（机主 hepu/hepu1234 role=2 adminhash=sha256(adminpass)，本地 guest/guest1234 role=1）完成 guest 切换/错误拒绝/解锁、Settings 显示 guest NORMAL 2 LOCAL ACCOUNTS、四类负向校验、guest 改密 guest5678 后旧口令拒/新口令解锁、hepu 改密 hepu5678 后旧口令拒/新口令解锁、提取 rootfs 验证 `/users.conf` 与 `/account.conf` hash 更新且 `role=2`/`adminhash` 保留、重启后 hepu5678 与 guest5678 均可用/旧 guest1234 被拒；30 张截图 + 3 份串口 + 4 份配置 + hash 对照 + `gate64 desktop/shell --smp 2` 双 PASS，boot-layout OK（kernel 1,052,552/1,441,792 B，73.00%），全程无 EXCEPTION/PANIC/STACK SMASH；详见 [S3b3 状态](../status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3b3-2026-12-27/`、`docs/assets/desktop-s3b3-*.png`。边界：S3b 仍余 CJK 字体子集与 English/中文切换、IME 模式/候选/词频与 Settings Input 页、锁屏揭示/解锁淡出动画；不宣称 S3b 完成；既有 `OPEN-DESK-TZ-01` 等 P2 仍开放。下一片 P1：CJK/语言切换与 IME。**后续（2026-12-27）**：S3b 切片 4（CJK 字体回退 + English/中文界面切换 + `HEPU_AUTH_ABI=4`）已完成，见顶部条目；当前仅余 IME/Settings Input 与解锁淡出动画。
- **2026-12-27 hpdesk 迁入 S3b 切片 2（图形 OOBE 首启向导 + SYS_AUTH ABI 2，已完成；下一片 S3b Accounts/账户切换，P1）**：新增 `user/apps/desk_shell/oobe_ui.c/.h`（约 770 行），在 `auth status=none` 且未配置 `skip_oobe: 1` 时由 `desk_shell` 启动纸面全屏 4 步向导：Language（简体中文/English）→ Timezone（北京/东京/柏林/伦敦/纽约/洛杉矶，`utc_offset_min` +480/+540/+60/0/-300/-420）→ Account type（Normal role=1 / Developer role=2 需管理员口令）→ Create account（用户名/密码/确认密码，Developer 多管理员口令；空用户名、密码 ≥4 位、两次一致、管理员口令必填等红字校验与聚焦）→ Setup complete 欢迎页（头像首字母/账户/语言/时区摘要/Enter desktop）。鼠标点击与键盘（数字 1..N、方向/Enter、Tab/Up/Down、Backspace、Esc 返回）均可完成全流程；OOBE 在 `handle_input`/`draw_frame` 最前独占拦截。`HEPU_AUTH_ABI` 1→2：`hepu_auth_create_t` 增加 `lang` 与 `utc_offset_min`，CMD_CREATE 校验后写 `/account.conf`、`/system.conf`（`oobe_done=1 lang=zh|en utc_offset_min=...`）、`/lang.conf`，并 `rtc64_set_utc_offset_min`；新增 `rtc64_load_system_conf()` 启动恢复偏移；`rootfs/etc/hepushell/config.hsqml` 默认 `skip_oobe: 0`（无账户首次启动走 OOBE），`skip_oobe: 1` 保留 `[OOBE] skipped` 兜底。验证：QEMU 1024×768 SMP2 键盘 Developer（adminpass/hepu/hepu1234→role=2）、鼠标 Normal（alice/pass1234→role=1、中文/东京）、空用户名与密码不一致校验、重启跳过 OOBE 并用新口令解锁、`[TZ] utc_offset_min=540` 恢复、`skip_oobe=1` 直进桌面，共 24 张截图 + 5 份串口 + 6 份配置 + `gate64 desktop/shell --smp 2` 双 PASS，boot-layout OK（kernel 1,050,184/1,441,792 B，72.84%），全程无 EXCEPTION/PANIC/STACK SMASH；详见 [S3b2 状态](../status/HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)、`docs/status/evidence-hpdesk-shell-s3b2-2026-12-27/`、`docs/assets/desktop-s3b2-*.png`。边界：OOBE 文案暂英文（CJK 字体未迁），所选语言只落盘 `/lang.conf`；时区已持久化并内核恢复，但顶栏/Files 统一显示仍属 `OPEN-DESK-TZ-01`。后续进度：S3b 切片 3（Settings Accounts 改密/角色后端 + 登录账户切换，见顶部 2026-12-27 S3b3 条目）已完成；仍待 CJK/语言切换、IME、解锁淡出动画。
- **2026-12-26 赫普服务与工具链协同方向**：新增 [HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md](HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)——一套格式（HUG3 延续 HUG 家族）、一套工具链（hepu-os `hug`/`hbuild` 唯一事实源）、两个运行端（HepuOS `hepkg` + 安卓「赫普服务」）；仓库边界不变，Android 端不再长期维护复制的 `hug.c`，应用源继续静态 HTTPS + 逐步补 Ed25519 验签。阶段：**S0 方向与契约（✅ 2026-12-26，`HUG_FORMAT.md` §10 已增 HUG3 规范草案与兼容矩阵；含 `runtime`/`session`/`requires` 等对齐）** → S1 工具链 HUG3（`hug`/`hbuild`/`hepkg`，并入 [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md) I3，P1）→ S2 赫普服务接入 HUG3（真机，P1/P2）→ S3 签名与发布标准化（P2）。不新建第二套格式、不建服务端、不把 `hepu-service` 并入 `hepu-os`、不改 32/64 内核与桌面口径；内核主线顺序仍为 `OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 → `OPEN-IOCTL-01` 等（S1 作为工具链主线并行插入，不降级内核 P1）。
- **2026-12-26 开发者接入与 HUG3 生态路线**：新增 [DEV_ENABLEMENT_ROUTE_2026-12-26.md](DEV_ENABLEMENT_ROUTE_2026-12-26.md)（D0–D4）——**D0** 契约/快速开始（✅ 2026-12-26，[DEVELOPER_QUICKSTART.md](../guides/DEVELOPER_QUICKSTART.md)）→ **D1** HUG3 工具链与“已有 Linux 目录零改代码打包”+ `hbuild release`（**进行中，2026-12-26 宿主链路与 HepuOS QEMU 系统内验证已完成并留证**：`hug` v0.3.0 HUG3 pack/verify/info/unpack/install/`info --json`、`hbuild` v0.2.0 native pack(HUG3/assets)/release 通过宿主烟雾+负向探针与 QEMU `p14_gate.sh`/`d1_hug3_gate.sh`（含 HUG0–HUG2 旧路径回归、`/cfg` 保留、release entry JSON；修复 Linux 兼容层 `fsync/fdatasync` 与 64 位 `sys_openat` 相对路径），见 [D1 状态](../status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)；待写入压缩、Ed25519 验签、HUG2 `info --json`、`p32_gate.sh`/`gate64.py` 回归与 D2/D3 接入；`OPEN-DEV-HUG3-01`、`OPEN-DESK-FIXTURE-01` 已登记，P1/P2，与 S1 合并）→ **D2** HepuOS `hepkg`/`session-x11` 启动/运行库收口（P1，与 D1 紧接，不单独做 D1 不做 D2）→ **D3** 安卓赫普服务接 HUG3 真机（P1/P2，与 S2 合并）→ **D4** SDK 分发、GUI/安卓模板、CI、`.deb` 实验导入、签名/静态源（P2）。首包顺序：Dillo → 原生 GUI 示例 → 安卓 arm64 画布示例 → CS 1.6（仅本地合法资源验证，不入库）；硬指标“已有 Linux 目录到 `hug verify` 的 HUG3 ≤2 条命令、≤10 分钟、无源码改动”。不要求开发者改源码、不建后端/账号、不做 apt/dpkg、不阻塞 `OPEN-UP-UTHREAD-01` 等内核 P1。
- **2026-12-26 HUG3 启动端 D2a 进度（✅ 已验证，D2b 待做）**：D2a 非 X11 启动链路已在全新 256MB 默认 64 位镜像上完成 QEMU SMP2 验证：manifest `requires` 解析与 `hug info --json`、`hug install` 注册表第 9 列、`/bin/hepu-runapp.elf` 启动 helper（缺运行库列出 token 并写 `/tmp/hepu-runapp.err`、`HOME=/cfg/<app_id>`、Linux `LD_LIBRARY_PATH`）、`desk_shell` 外部应用入口（D2a 为右侧 `INSTALLED APPS` 面板；2026-12-26 外观迁移后并入左侧栏 Apps 网格，功能保留：周期刷新/点击启动/缺库红色横幅）、`make_single_img64.sh` 注入 helper 并创建 `/tmp`；同时修复 64 位 `hepu_exec` 64 KiB 私有栈副本/嵌套槽识别，消除旧夹具 `UPROC-EXEC no owned stack range` 告警，全新镜像全程无 PANIC/EXCEPTION/STACK SMASH。证据见 [D2 状态](../status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)、`docs/status/evidence-dev-d2-2026-12-26/`（3 张截图、串口、宿主 smoke、产物哈希）。**未完成 D2b（P1 下一步）**：`OPEN-D2-X11-01`——通用 `session-x11` 桌面 FB/输入交接与 `/usr/bin/hepu-x11-session.sh`、单会话锁、CS 资源迁 `/data/apps/cs16`、manifest `args`/`env`/`min_memory_mb` 运行时检查、`/bin/hepu-runapp.elf` 与规格 `/usr/bin/hepu-runapp.sh` 路径契约统一；随后 D3 安卓赫普服务接 HUG3/schema 2，D1 残余（写入压缩/Ed25519/HUG2 `info --json`/`p32_gate.sh`/`gate64.py` 回归）穿插。旧夹具 STACK SMASH 仍开放 `OPEN-DESK-FIXTURE-01`。
- **2026-12-26 hpdesk 迁入 S3b 切片 1（锁屏/口令登录/SYS_AUTH，已完成；下一片 S3b 其余，P1）**：新增 `SYS_AUTH=265`（`hepu_auth.h`，`SYS_MAX=266`）——STATUS 任意 ring3 只读返回 configured/user/role，VERIFY/CREATE 仅 `/bin/udesk64.elf` 可调用，复用 `auth64_verify_password`/`auth64_create_account`，VERIFY 打 `[AUTH] desktop verify ok=0/1`，CREATE 写 `/system.conf`、`/lang.conf=en`、`UTC+480` 供 OOBE GUI 后续使用；不新造明文口令存储。`desk_shell` 电源菜单扩为 4 项（LOCK SCREEN / EXIT DESKTOP / REBOOT / SHUT DOWN）；视觉按 hpdesk 0.69.3 官方锁屏/登录实拍重做（用户否掉首版暗玻璃快照+深色登录卡片）：**锁屏**为全屏纸面 `#DADAD2`，仅居中 HEPU 字标/64px 大时钟/20px 日期/底部 `CLICK ANY ACTION TO UNLOCK`（未配置账户 `... ENTER DESKTOP`）/左下版本，无卡片、无输入框、无桌面快照；**登录页**为同一纸面、无外框，含 HEPU 小字标/96px 圆形 H 头像/用户名/240×36 圆角密码框（圆点）/100×32 `Unlock`/`ESC to lock`/错误 `Wrong password, please try again`；右下角 `VKB` 展开 640px 四行虚拟键盘（数字/qwerty/asdfghjkl/zxcvbnm+DEL，可点击输入，上限 55 字节）与 `PWR` 关机按钮；锁定期间键鼠在 `handle_input` 最前独占拦截；无账户镜像点击/Enter 直接解锁，有账户必须 `SYS_AUTH VERIFY` 通过。验证：QEMU 1024×768 SMP2 双镜像（注入 `hepu/hepu1234 role=2` 的 `account.conf` 与删除该文件的 none 镜像）13 张截图（含 VKB 点击键入 hepu1234 + 点击 Unlock 解锁）+ 串口（含错误 `ok=0`、正确 `ok=1`、none 直通）+ `gate64 desktop/shell --smp 2` 双 PASS，无 EXCEPTION/PANIC；详见 [S3b 状态](../status/HPDESK_SHELL_S3B_RING3_2026-12-26.md)、`docs/status/evidence-hpdesk-shell-s3b-2026-12-26/`、`docs/assets/desktop-s3b-*.png`。后续进度：S3b 切片 2 图形 OOBE 已完成（见顶部 2026-12-27 条目）；仍待 Settings Accounts/改密、账户切换、CJK/语言切换、IME、解锁淡出动画。
- **2026-12-26 hpdesk 迁入 S3d-1 内置应用基础（已完成，桌面迁移下一项 S3b，P1）**：新增 `SYS_TASK_SNAPSHOT(263)`/`SYS_TASK_KILL(264)`（`hepu_task.h`，`SYS_MAX=265`），快照任意 ring3 只读、结束任务仅 `/bin/tasks_gui.elf` 且保护 udesk64/自身；修复两个内核生命周期缺陷：`user_return_cleanup` kill 分支 double-free，以及 `user_process_kill` 对同核非当前进程直接 release 导致旧 PCB 恢复并串到新应用槽（实测 Tasks 后开 About 触发 PANIC-00/0E）→ 统一只登记 `kill_requested` 由目标用户态 IRQ 截获释放；PS/2 F1–F10 改 `0xA0..0xA9` 消除大写 A/B 与工作区 F7/F8 冲突。`desk_shell` 侧栏 8 应用（新增 Editor/About）、`prune_dead_windows` 清理被杀应用窗口；Files 补日期列/空白与行右键菜单/NEW FILE/COPY/PASTE/RENAME/DELETE 二次确认/VIEWER/打开到 Editor/属性+chmod；Editor/About 独立 GUI；Tasks 行选择/END TASK 二次确认/保护提示/结束 Calculator；Settings About 动态 7 行并修 `hui_text_width` 宽估；F7/F6 工作区切换。验证：QEMU 1024×768 SMP2 27 张截图 + 串口，`gate64 desktop/shell --smp 2` 双 PASS，boot-layout OK（kernel 1,048,456/1,441,792 B）；详见 [S3d-1 状态](../status/HPDESK_SHELL_S3D1_RING3_2026-12-26.md)、`docs/status/evidence-hpdesk-shell-s3d1-2026-12-26/`、`docs/assets/desktop-s3d1-*.png`。残留：`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`；下一项 P1：S3b 锁屏/登录/OOBE/语言与 IME（S3d-2 系统工具、S3c、S3e 随后）。
- **2026-12-26 hpdesk 外观迁入 ring3（S1 ✅，S2a ✅，S2b 第⑤项壁纸/布局持久化 ✅，S2b③a 字体/图标/光标/几何 ✅，S2b③a+ 顶栏显示模式 ✅，S2b③b PNG 壁纸/五布局 ✅，S2c 启动器/侧栏扩容滚动与持久化 ✅，S2d 8 页设置中心/Appearance 真实后端 ✅，S2e 窗口管理/工作区/右键菜单 ✅，S2f Files/交互修复 ✅，S2g 真实 resize/reflow ✅，S3a 控制中心/通知/实时状态/电源菜单 ✅，S2b④ 通知视觉、S3b 其余切片与 S3c–S3e 待做；完整差距清单见 [HPDESK_RING3_GAP_INVENTORY_2026-12-26.md](HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)）**：新增 [DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md) 与 [HPDESK_SKIN_RING3_2026-12-26.md](../status/HPDESK_SKIN_RING3_2026-12-26.md)。**纠偏**：用户确认 `hpdesk` 是正统桌面外观与能力基线，撤销“hpdesk 冻结/待源码退役”旧口径；ring3 `desk_shell` 是唯一实现载体，逐项迁入 hpdesk 外观/能力，`hpdesk.c` 保留为基线/参考，S4 再由用户确认命名与旧源码处置。S1 已完成：渐变壁纸、胶囊顶栏/居中时钟/状态图标/电源二次确认、大时钟日期、左侧可收起 Apps/Weather 侧栏（3 列图标网格，内置 6 应用 + 最多 8 个 HUG3 外部应用）、离线天气卡、浅暖圆角窗口、仅窗口存在时的底部任务条、底部指示条；内置 6 个 GUI 应用浅暖化；默认主题 hpdesk 浅暖色。验证：全新 256MB 默认镜像 QEMU SMP2 `gate64.py --mode desktop` PASS，空桌面/侧栏/终端/文件/设置/天气/外部应用截图与串口留证，D2a 外部应用三条链路经侧栏网格回归通过，全程无 PANIC/EXCEPTION/STACK SMASH；证据 `docs/status/evidence-hpdesk-skin-2026-12-26/`、展示页截图 `docs/assets/desktop-hpdesk-skin-2026-12-26.png` / `sidebar-apps-hpdesk-skin-2026-12-26.png`。**S2a 已完成（2026-12-26）**：6 个内置 GUI 应用移除内部 34 px 顶栏、内容上移，双标题栏消除；`libhepuui` 新增运行时调色板 `g_hui_pal` 与 `hui_theme_load/poll`，6 个内置应用随 `/data/k2_theme` 同步主题 1/2/3，QEMU SMP2 验证浅暖→深色→暖琥珀→浅暖恢复、6 窗口启动与 `gate64 --mode desktop` PASS，证据 `docs/status/evidence-hpdesk-skin-s2-2026-12-26/`，详见 [S2a 状态](../status/HPDESK_SKIN_S2_RING3_2026-12-26.md)。**S2b 第⑤项已完成（2026-12-26）**：`/data/k2_wallpaper` 0..5 程序化预设（DEFAULT/DUSK/OCEAN/SUNRISE/FOREST/SOLID）与 `/data/k2_wallpaper_layout` 0..4（FILL/FIT/TILE/CENTER，STRETCH 暂同 FILL）持久化，Settings 新增 6 壁纸 + 5 布局按钮并高亮选中项，`desk_shell` 读盘重绘与主题底色 `g_pal.bg` 联动；修复 `user/ulib.h open()` 未显式传 mode 与 Settings 写配置先 `unlink` 的一帧回退；QEMU SMP2 完整交互 + 持久化预置启动（OCEAN+FIT）+ `gate64 --mode desktop` PASS，证据 `docs/status/evidence-hpdesk-skin-s2b-2026-12-26/`，详见 [S2b 状态](../status/HPDESK_SKIN_S2B_RING3_2026-12-26.md)。**S2b③a 已完成（2026-12-26）**：迁入 hpdesk 同源图标位图（`hpdesk_icons_data.h`）、TTF 比例字体（`/fonts/DejaVuSans-Subset.ttf`，`glyphs=137 upm=2048`）与终端 ASCII 等宽子集（`/fonts/OpenMonoNerd-ASCII.ttf`，18,272 B，96 glyphs，14px/cell9，`COLS=78`）、Xcursor（`default.xcur` 24×24 hot=(1,0)），按 hpdesk 0.69.3 实拍修正全宽顶栏/居中时钟岛/4 枚 24px 状态图标/48px 时钟/20px 日期/124×6 底部金条/280×500 侧栏/80×88 网格与 10px 换行标签，6 个内置应用按真实像素宽度适配并实测终端 `echo hi`→`hi` 键盘回显；全新 256MB 默认镜像 QEMU SMP2 完成 11 张截图与 `gate64 --mode desktop`、`--mode shell` 双 PASS，串口无 PANIC/EXCEPTION/STACK SMASH，证据 `docs/status/evidence-hpdesk-skin-s2b3-2026-12-26/`，详见 [S2b③a 状态](../status/HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)。**S2b③a+ 已完成（2026-12-26）**：Settings 新增 `TOP BAR` 显示模式 `FULL`（默认全宽胶囊）/ `COMPACT`（三胶囊悬浮样式）/ `HIDDEN`（隐藏顶栏、窗口可上移、电源热区关闭，可经侧栏回 Settings 恢复），写 `/data/k2_topbar` 即时切换并冷启动持久化（预置 1 实测 `topbar=COMPACT(1)`），三模式均随主题 1/2/3 换色；全新默认镜像 QEMU SMP2 8 张截图 + `gate64 --mode desktop` PASS，串口无 PANIC/EXCEPTION/STACK SMASH，证据 `docs/status/evidence-hpdesk-topbar-display-2026-12-26/`，详见 [S2b③a+ 状态](../status/HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)。**S2b③b 已完成（2026-12-26）**：ring3 用户态 PNG 解码 `user/apps/desk_shell/wp_png.c/.h`（静态缓冲、zlib inflate、5 种行滤波，8-bit 非隔行灰度/RGB/索引/灰+A/RGBA，上限 1600×900，失败回退主题渐变），壁纸编号对齐 hpdesk：`0=DEFAULT(wallpaper.png)/1=WARM(wallpaper-1.png)/2=SANTORINI(wallpaper-2.png)/3=DUSK/4=OCEAN/5=SOLID`；旧 S2b 编号在缺 `/data/k2_wp_schema` 时一次迁移（1→3、2→4、3/4→0、5→5），全新镜像直接写 schema=2；`FILL/FIT/STRETCH/TILE/CENTER` 五布局真实实现（STRETCH 不再等同 FILL，DUSK/OCEAN 用 0..1024 连续坐标平滑渲染；FIT/CENTER 留 `g_pal.bg`；TILE 原尺寸平铺）；`make_single_img64.sh` 安装三张 PNG 并写 schema；QEMU 1024×768 SMP2 交互 12 张截图 + 持久化 SANTORINI+STRETCH + 损坏 PNG 回退 + 旧编号迁移共 15 张，desktop/shell 门禁双 PASS、串口无 PANIC/EXCEPTION/STACK SMASH，证据 `docs/status/evidence-hpdesk-png-wallpaper-2026-12-26/`，详见 [S2b③b 状态](../status/HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md)。**S2c 已完成（2026-12-26）**：ring3 `desk_shell` 迁入 hpdesk `hs_launcher_render` 同源独立程序启动器——500×350 圆角卡片、468×40 搜索框、大小写不敏感前缀过滤、6 列×3 可见行图标网格（内置 6 + 最多 16 外部 HUG3 应用）、方向键/回车/Esc/退格/鼠标点选/滚动条、`No matching apps`；入口为 FULL 顶栏左区（新增 `APPS` 提示）、COMPACT 左 `HEPU` 胶囊及空桌面空格，外部应用走 `hepu-runapp`，缺库/启动失败显示模态 `LAUNCH FAILED` 弹窗（OK / Enter / Esc 关闭，点击外部不穿透）；侧栏 `MAX_EXT_APPS` 8→16，可见 4 行×3 列=12 格（修正旧 5 行末行溢出侧栏），右侧滚动条点击定位 + 空桌面 Up/Down/PgUp/PgDn 滚动，收起状态持久化 `/data/k2_sidebar_open`；顺带修复初版把 ASCII `g/i/j/l`(103/105/106/108) 误当方向键别名的输入 bug（ring3 键盘扩展码为 `0x90..0x93`）。全新默认镜像（6 应用，点 Calculator 启动）与 16 外部夹具（22 应用：过滤 `set`/`app`/`term`/`d2`/`missing`/`zzz`、D2 Demo 与 D2 Linux 启动、App Nine 键盘下滚启动、Golf One 鼠标单元格启动、侧栏滚底启动 App Twelve、冷启动侧栏展开持久化）共 16 张截图；`gate64 --mode desktop --smp 2` / `--mode shell --smp 2` 双 PASS、`check_boot_layout` OK、5 组串口 0 PANIC/EXCEPTION/STACK SMASH；证据 `docs/status/evidence-hpdesk-launcher-s2c-2026-12-26/`，详见 [S2c 状态](../status/HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)。**S2d 已完成（2026-12-26）**：ring3 `settings_gui` 重写为 800×540 设置中心：左侧 8 页导航（Appearance/Panels/System/About/Display/Accounts/Battery/Input）+ 右侧内容页 + 底部真实状态栏；Appearance 接真实后端（3 主题/6 壁纸/5 布局/3 顶栏模式写 `/data/k2_*`，点击即时换肤/联动 `desk_shell`），About 为真实只读信息（HEPUOS 0.69.3 / `/bin/udesk64.elf` ring3 / x86_64 / IPC+SHM / 文本回退），其余 6 页禁用并标 `PENDING BACKEND`、点击只打日志不改状态；支持鼠标左栏点击、Up/Down 翻页、Esc 关闭。全新默认镜像 QEMU 1024×768 SMP2 14 张截图（8 页逐页、Input 禁用点击、主题 2 深色换肤、DUSK/STRETCH/COMPACT 生效、恢复默认、键盘翻页、Esc 关闭），`gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH；证据 `docs/status/evidence-hpdesk-settings-s2d-2026-12-26/`，详见 [S2d 状态](../status/HPDESK_SETTINGS_S2D_RING3_2026-12-26.md)。**残留（`OPEN-DESK-SKIN-01`，P1）**：当前 TTF 仅 ASCII 32..126 不含中文/CJK；④ 窗口布局/workspace 指示（工作区点固定高亮 0 号）/通知视觉；外部 HUG3 应用新网格已由 D2a 夹具镜像复测（[DEV_D2A_GRID_RETEST_2026-12-26.md](../status/DEV_D2A_GRID_RETEST_2026-12-26.md)）；独立程序启动器已迁入，仅鼠标滚轮滚动受 ring3 输入 ABI 无滚轮字段限制未迁（登记 `OPEN-DESK-WHEEL-01`，P2；当前用滚动条点击 + 方向键/PgUp/PgDn 替代）；S2d 完整设置中心未迁入（当前 ring3 `settings_gui` 仅 620×590 外观单页：三主题/六壁纸/五布局/顶栏模式四段；hpdesk 8 页 Settings 的 Panels/System/About/Display/Accounts/Battery/Input 未迁）；S2e 窗口管理未迁（无边缘缩放/贴靠/任务切换器/右键菜单/真实工作区，窗口上限 6 vs hpdesk 32）；S3a 控制中心/通知/实时状态未迁；S3b 锁屏/登录/账户/OOBE/IME/中文未迁；S3c 显示缩放/分辨率/屏保/阴影/光标主题/取色未迁；S3d 内置应用深度与系统工具未迁（Editor/About/Device/Disk/Log、Files 文件操作、Tasks 结束任务；Browser/App Store 在 hpdesk 中也是占位，不计基线）；S3e 桌面组件/联网天气/面板配置未迁；S4 与用户确认命名/旧 `hpdesk.c` 处置。另登记 `OPEN-DESK-PID-01`（P2：S2b 迭代中两次 `desk.pid not found` 连接失败，重建后暂未复现）。**下一项外观 P1 顺序（2026-12-26 差距清单定稿）：D2a 外部应用网格复测（✅）→ S2c 程序启动器页（✅，仅余滚轮 ABI）→ S2d 完整设置中心（✅，8 页壳 + Appearance 真实后端 + About 只读，其余禁用标待后端）→ S2e 窗口管理与工作区（含桌面/窗口右键菜单；菜单若含子菜单/飞出项，加入预测锥防误关，单层保留延迟关闭与容错热区）→ S3a 控制中心/通知/实时状态/电源（✅ 2026-12-26）→ **S3d-1 内置应用基础（Tasks/Files/Editor/About）** → S3b 锁屏/登录/OOBE/语言与 IME；P2 随后做 S3c 显示与高级外观、S3d-2 系统工具、S3e 组件与面板、S2e-2 高级布局、`OPEN-DESK-WHEEL-01` 滚轮输入 ABI。D2b/X11 与 Browser 走既有 `OPEN-D2-X11-01`，商店走独立路线，不混入桌面迁移。** 主线 P1 仍按既有 `OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 → `OPEN-IOCTL-01` 等穿插。**
- **2026-12-26 hpdesk 迁入 S2f 应用与交互修复（已完成；S3a 已接续完成，桌面迁移下一项 S3d-1，P1）**：承接 S2e 验收反馈，完成内置 6 应用单实例（重复点聚焦原窗）、Files `NAME/MODIFIED/SIZE` 日期列 + 行右键属性（文件类型/大小/MODIFIED/CHANGED/创建时间如实 `N/A`/OPENS WITH/权限 R/W/X + `SYS_CHMOD` APPLY）、应用内容区右键转发（标题栏/桌面保留合成器菜单）、平铺非原生尺寸盒式滤波可读性、内核 ext2 inode atime/ctime/mtime 与 `SYS_STAT` 时间填充（`rtc64_get_utc_timestamp`）、`user/ulib.h` printf `%03o` 与 `user/libhepu/stdio.c` `%o` 修复；全新默认镜像 QEMU 1024×768 SMP2 9 张截图 + 串口 + `gate64 desktop/shell --smp 2` 双 PASS、0 PANIC/EXCEPTION/STACK SMASH、boot-layout OK（kernel 1,018,120/1,441,792 B），详见 [S2f 状态](../status/HPDESK_FILES_S2F_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-files-s2f-2026-12-26/`。S2f 的平铺盒式滤波缩放已由 S2g 真实 resize/reflow 取代（`OPEN-DESK-TILE-RESIZE-01` 已关闭）；残留按优先级：`OPEN-DESK-TINY-REFLOW-01`（P2，极小车窗滚动/拖拽实时 reflow/外部旧应用缩放，S2g 登记）→ `OPEN-DESK-FILETIME-01`（ext2 无 birth time，创建时间缺；`vfs_stat.mtime` 内部仍 0）→ `OPEN-DESK-TZ-01`（RTC 墙钟/UTC/固定 +8h 时间契约未统一）。桌面迁移 P1 顺序：S2f 已完成 → S2g 已完成 → S3a 已完成（[S3a 状态](../status/HPDESK_SHELL_S3A_RING3_2026-12-26.md)）→ **S3d-1**（Files 文件动作/打开/查看器/Editor、Tasks 结束任务、About）→ S3b；P2 残留与 S3c/S3d-2/S3e/S2e-2 穿插。内核主线 P1（`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 → `OPEN-IOCTL-01`）仍不降级。
- **2026-12-26 hpdesk 迁入 S2g 真实 resize/reflow（已完成；S3a 已接续完成，桌面迁移下一项 S3d-1，P1）**：修复用户验收 S2f 指出的“F9 平铺两窗都拉伸了”。`desk.h` 新增向后兼容 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE` 与 `HDESK_EV_RESIZE`，`desk_client.c` 提供 `hdesk_set_resizable()` 并在事件前更新 `surf.w/h`；`desk_shell` 按整屏上限（1024×768×4=3 MiB）分配表面、固定 `surf_stride`，在平铺/贴靠/还原/全屏/拖拽还原/边缘 resize 结束发送 resize 事件；Files/Calculator/Terminal/Notes/Tasks/Settings 6 个内置应用原生重排（Files 日期列/属性/底栏动态，Calculator 4×4 网格与矮窗显示区压缩，Terminal 动态列行，Notes 换行/可见行，Tasks 行裁剪，Settings 外观三列换行与动态底栏；<420×340 显示明确小窗提示）。未声明能力的旧应用保留盒式滤波缩放回退；`shm64.c` 单段上限 512→1024 页（2→4 MiB）并修复段槽复用失败清理 double-free 风险。验证：全新 256MB 默认镜像 QEMU 1024×768 SMP2 6 张截图（两窗 506×638 原生重排且 Calculator 7+8=15、Files 1024×768 全屏/贴靠、Settings+Terminal、Notes+Tasks、六窗 506×191）、4 轮串口 0 PANIC/EXCEPTION/STACK SMASH、`gate64 desktop/shell --smp 2` 双 PASS、boot-layout OK（kernel 1,018,120/1,441,792 B，margin 423,672），详见 [S2g 状态](../status/HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-tile-reflow-s2g-2026-12-26/`。`OPEN-DESK-TILE-RESIZE-01` 关闭；新增 P2 `OPEN-DESK-TINY-REFLOW-01`（六窗矮槽位 Settings 滚动/紧凑布局、拖拽中实时 reflow、外部应用 resize 适配指南）。S3a 已完成（2026-12-26）→ 桌面迁移下一步 P1：**S3d-1 内置应用基础** → S3b；P2 残留穿插。
- **2026-12-26 hpdesk 迁入 S3a 实时状态/控制中心/通知/电源（已完成；桌面迁移下一项 S3d-1，P1）**：新增 `SYS_SYSTEM_STATUS(261)` / `SYS_POWER_ACTION(262)`（`hepu_status.h`，`SYS_MAX=263`）；GET 任意 ring3 只读，音量/静音写与关机/重启仅允许 exe 为 `/bin/udesk64.elf` 的进程；电池/AC 经 `acpi_battery_poll()` 区分 UNKNOWN/ABSENT/DECLARED/VALID、音频读 `hs_audio_*`、网络只对 e1000 查真实 link，其它网卡报未知、亮度无后端明确 N/A；ACPI 初始化失败结果缓存，避免轮询刷屏。`desk_shell` 完成 FULL/COMPACT 顶栏电池/网络/音量状态图标实时化与命中、400×520 控制中心（主题快捷/6 状态卡/可拖音量条/亮度 N/A/POWER/NOTIFICATIONS）、32 条通知队列/6 秒 toast/四角位置/勿扰/通知中心分页/逐条关闭/清空/键盘 UpDown 与 Esc、260×136 电池面板、电源菜单（EXIT DESKTOP 回文本模式 / REBOOT / SHUT DOWN 真实 flush+ACPI）。`settings_gui` Battery 页接真实只读 ACPI 行、Panels 通知位置可点击切四角；验收中修复通知中心方向键错误扫描码 `0x48/0x50`→兼容 `0x90/0x91`、link up 时天气卡误报 `No network` 改为诚实 `Weather N/A / Online - no feed`、AC 无命名空间措辞 `NOT DECLARED`。验证：全新 256MB 默认镜像 QEMU 1024×768 SMP2 16 张截图（默认/COMPACT、控制中心默认/实时 e1000+AC97、音量 59、电池面板、Settings Battery、通知 5 行分页/键盘翻页、DND 无 toast、电源菜单、退出文本回退、重启后桌面）+ 4 份串口（0 PANIC/EXCEPTION/STACK SMASH/FAIL，`aml: no acpi` 仅 1 次）+ `gate64 desktop/shell --smp 2` 双 PASS + boot-layout OK（kernel 1,047,432/1,441,792 B，72.65%）；关机 QEMU rc=0、重启第二次进桌面。详见 [S3a 状态](../status/HPDESK_SHELL_S3A_RING3_2026-12-26.md)、证据 `docs/status/evidence-hpdesk-shell-s3a-2026-12-26/`、展示图 `docs/assets/desktop-s3a-control-center-2026-12-26.png` 等 5 张。新增 P2 `OPEN-DESK-S3A-BACKEND-01`（QEMU 无 ACPI 表仅验证 DECLARED/NO READING，VALID 电池与 AC 分支、亮度/媒体/托盘/WiFi 软开关、AC97 可听 QA、非桌面越权负向探针待补）；S3a 子项从 `OPEN-DESK-SKIN-01`/`OPEN-DESK-PARITY-01` 收口，其余 S3b–S3e 保持开放。桌面迁移下一步 P1：**S3d-1 内置应用基础（Tasks/Files/Editor/About）** → S3b；P2 边界穿插。
- **2026-12-25 K2 默认桌面收口（已完成，`OPEN-DESK-K2-01` 关闭）**：默认 64 位桌面切到 ring3 `desk_shell`（`/bin/udesk64.elf`，`DESK_DEFAULT ?= udesk`，x86_64 不注册/不回退 `hpdesk`）；桌面失败/退出切 80×25 帧缓冲文本控制台 + 内核 shell。K2.1 后台泵（`sys_sleep` hlt 泵 `desktop64_service_poll`、`sys_input64_poll` 泵 USB、启动前同步拉起 `residentd`）与 K2.2 应用/窗口能力（7 项 Dock：TERM/FILES/TASKS/SET/NOTES/CALC/EXIT；拖拽/最小化/最大化/还原/任务栏恢复/关闭/三主题）完成。默认构建镜像 `gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS（修复 `OPEN-EXEC-STACK-01`：`hepu_exec` 私有栈副本 16KB→64KB），16 步交互截图全 PASS；64 位内核 1,016,968/1,441,792 B（70.54%，余量 424,824 B，`OPEN-BOOT-MARGIN-01` 关闭）。保留边界：文本回退仅 ASCII 无中文字形、`hs_oobe` 未接 `desk_shell`、默认桌面无锁屏/登录/控制中心/侧栏、`hpdesk.c` 仍链接但非默认/回退（**2026-12-26 纠偏：不再按待退役处理，保留为正统外观/能力基线，见桌面外观迁入路线**）。**下一项 P1：`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）→ P1 正确性尾项。** 详见 [K2 收口状态](../status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md)、证据 `docs/status/evidence-k2-default-desktop-2026-12-25/`；前置 K2.0 见 [K2.0 状态](../status/K2_USERSPACE_DESKTOP_2026-12-25.md)。

> 总优先级仍以本文件为唯一来源；下列是当前生效的专项计划。旧专项计划已在各自 frontmatter 标为 `historical` / `completed` / `frozen`，索引把它们排在“历史 / 参考 / 冻结”段，不再代表当前执行顺序。

- **2026-12-24 深夜最新进度**：`OPEN-C2-08/09` 已修复并完整 SMP2 G3 PASS 关闭；`OPEN-C2-10` 已定位 AP 定时器每 tick 无条件调度根因并修复（含 64 位/32 位 futex 等待循环 `stack_busy` 边界），最终内核 `4011d17f...` 的 SMP2 G3 `lp2_fix24`（422.5s）、`lp2_fix25`（410.2s）、`lp2_fix26`（413.5s）连续三轮完整 PASS：`ctx_sw 305065→65484/66510/62000`（降约 78%）、map_load 528.0→290.8/280.7/278.7s、总时长 683.3→422.5/410.2/413.5s，证据 `docs/status/evidence-c2-open-c2-10-2026-12-24/fix24-g3-pass/`、`fix25-g3-pass/`、`fix26-g3-pass/`，`OPEN-C2-10` 关闭；`OPEN-C2-07` 达成最终内核连续 3 轮完整 G3 PASS（无启动停滞/零帧/PANIC/输入丢失）并关闭。当前 C2 剩余其它 P2/兼容边界（`OPEN-UT-BLOCK-01`、`OPEN-EXEC-02`、`OPEN-SMP4-01`、`OPEN-INT80-02`、`OPEN-FUTEX-01/02` 等，不阻塞主线）；下一步按路线进入 C3 音频 OSS。

- **2026-12-24 C3 进度**：C3 音频 OSS 主线已完成内核与探针验收：64 位 `/dev/dsp`、AC97 连续 PCM 播放、32 位虚拟字符设备 stat 与 `/dev/dsp` 满环让出重试落地；`tone_probe`、32 位 SDL1.2 `dsp`（2 轮）与 32 位 SDL2 `dsp` 均 PASS，QEMU `-audiodev wav` 抓取 44.1kHz 立体声 440Hz 非静音且 SDL1.2 有效区段与期望波形 0 mismatch，无 AC97 负向返回 “No available audio device”/设备不存在。详情见 [C3 状态](../status/C3_AUDIO_OSS_2026-12-24.md)；根 fs 默认 `libSDL-1.2.so.0` 仍为 `--disable-audio` 构建，登记 `OPEN-C3-01` 后续替换，不阻塞进入 C4。

- **2026-12-24 C4 进度**：C4 文件 mmap 共享语义 + 页缓存 + P3-3 已完成主体验收：最终内核 `d84fd1d2...` 上 `c4_probe` T0–T8（私有隔离、共享页缓存、fork 跨进程一致、`msync`/`munmap` 写回、240MB 懒映射、5×240MB 累计 1.2GB map/unmap）全 PASS；T7 单次 1GB `mmap` 返回 ENOMEM 受用户高区 VA 窗口限制，登记 `OPEN-C4-01`（P1）；另登记 `OPEN-C4-02`~`06`（匿名 MAP_SHARED、文件 mremap、页缓存容量/脏位、write/ftruncate 与共享缓存一致性、VMA 线性查表热点）。排查中修复 Xorg `pipe2(O_NONBLOCK|O_CLOEXEC)` 标志被忽略导致启动 `read` 阻塞的问题；最终内核 SMP2 G3 `g3_c4` 完整 PASS 442.1s（xorg ready +23.1s、选队 335.2s、HUD 365.8s、键鼠/退出/桌面恢复全过，0 PANIC/#PF/#GP）。详情见 [C4 状态](../status/C4_MMAP_PAGECACHE_2026-12-24.md)、证据 `docs/status/evidence-c4-mmap-2026-12-24/`；`OPEN-C4-01/05` 为 P1，进入 C5 前不宣称单次 1GB mmap 已支持或 write/映射混用完全一致。
- **2026-12-25 C5 进度**：C5 原版 32 位动态 ELF 版本归属与 fbdev 模式恢复已完成。Debian 原版 `sopwith`（不重编，`NEEDED libSDL-1.2.so.0 + libc.so.6`）在 Debian glibc 2.36 与旧 Ubuntu glibc 2.35 rootfs 上均无 `GLIBC_2.x not found`，当前内核完成 640x400 彩色标题页、按 `c` 进入对局、键盘移动得分 100、退出 `code 0`；`readelf -V` 确认 executable verneed 仅含 libc、libSDL 独立带 `SDL_1.2` verdef 与 libc/libm verneed，未改 libc 版本表。排查中修复 `sys_ioctl` 把 `FBIOPUT_VSCREENINFO(0x4601)` 当 no-op 提前返回导致 SDL 按 8bpp 写 32bpp 帧缓冲的近黑画面回归；`glibchello` 与 Xorg/XTEST（1024x768）回归通过。详情见 [C5 状态](../status/C5_VERNEED_FBDEV_2026-12-25.md)、证据 `docs/status/evidence-c5-verneed-2026-12-25/`；`OPEN-M2-05b-01` 关闭并归档历史。保留边界：pre-desktop serial shell 退出全屏 SDL 后无桌面合成器重绘（模式/owner 已恢复）；本轮未重跑完整 SMP2 G3。
- **2026-12-25 C6 完成**：C6 桌面/系统接口小项已完成并收口：最终 64 位内核 `c254e4f0...`（1,427,424 字节，99.00%，余量 14,368）、32 位内核 `ba69e295...`；完整 `tools/gate.sh` 最终 **`GATE: PASS`**（32/64 构建、VFS 跨启动、带盘 `p3-security 2/2/0`、32 位 kunit 连续 3 次 ALL PASS + `ext2 sync OK`、64 位 `shell UP/SMP2` + `desktop SMP2`、布局审计 `cells=876`）。功能：真实 VMA `/proc/self/maps`、`/proc/meminfo`、`/proc/self/status`、`/sys/class/input/*` 只读属性、`EVIOCGRAB` 真独占、X11 RandR 1024x768↔640x480 与 XTEST 回归。阻塞修复：`OPEN-C2-11`（SMP2 runner/栈/调度）、`OPEN-FS32-SYNC-01`（kunit 结束 `vfs_sync()` 落盘）、`OPEN-IDE-FLUSH-BUSY-01`（PIO 写完等 BSY 再 FLUSH；冷盘 50/50）；`OPEN-C6-01/02` 保留边界。详情见 [C6 状态](../status/C6_SYSTEM_IFACES_2026-12-25.md)、证据 `docs/status/evidence-c6-system-2026-12-25/`。
- **2026-12-25 P4-A 完成**：`gfx64` 后台缓冲按模式精确分配 + 4 槽退休表 1 s 延迟回收，旧缓冲可释放回 pmm64（内核 `8b903330...`，1,427,872 字节）。定向 RandR 探针 `RESULT PASS fails=0`：1024×768 768 页/3 MB → 640×480 300 页/1.17 MB → 回收旧 768 页/3 MB → 恢复 1024×768 768 页；`gate64.sh` 第 1/2 轮 `shell-smp2`/`desktop-smp2` PASS、UP `shell-smp1` 在 `m1_smp_spin_multi` 偶发 `#PF` 失败（第 3 轮同镜像复跑 `GATE64: PASS`）；回退旧 `gfx64.c` 对照 5 次 UP 仍 1 次同签名失败，确认是既有 UP 门禁偶发（新内核 7 次 UP 3 PASS/4 FAIL，SMP1 独立复跑有 PASS），登记 `OPEN-UP-UTHREAD-01`（P1）。见 [P4-A 状态](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)，证据 `docs/status/evidence-p4a-backbuffer-2026-12-25/`；新增边界 `OPEN-P4A-01`（扩容分配失败不回滚模式）。P3-2 补测当日因宿主 CPU 争用（`run_delay_usec` 约 37%）未取得数据，已记录在 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) 第 4 节，待重跑。
- **2026-12-25 P4 评估**：P4 GPU/DRM/显存评估完成，结论为**暂不实现、条件触发**。环境 QEMU 6.2 TCG、无 KVM、无 `/dev/dri`、无 virglrenderer，`virtio-vga-gl`/`virtio-gpu-gl-pci` 对象缺失；基线 `swap_ms` 占 gameplay 帧间隔 96.5–96.9%、vCPU0 97.3%，2D virtio-gpu 只能卸载呈现/blit；旧 32 位 `gfx_virtio.c` 在 `virtio-gpu-pci`（`IO base=0`）与 `-vga virtio`（`invalid queue size`）均初始化失败回退 VBE，不能直接移植。64 位保持 `gfx64` LFB/dispi 为稳定回退，后台缓冲可回收列为 P4-A；有 KVM/真机 GPU 或带 virgl 的 QEMU 后再按 P4-A/B/C 分阶段启动，2D 与 3D 分开验收。见 [P4 评估](P4_GPU_DRM_EVAL_2026-12-25.md)、证据 `docs/status/evidence-p4-gpu-eval-2026-12-25/`。下一项回到 P3-2 未跑项。
- **2026-12-25 报告核验与路线**：对外部《赫普OS-报告总览》逐条核对（基准 `0a8bef7`），结论见 [报告核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md)：核心定性（自研非套壳、桌面仍在 ring0、默认发布镜像缺用户态图形栈、`FIOCLEX/FIONCLEX` 与未知 ioctl 缺口）成立；`73ab7b8` 后的状态、开放项清单、代码量、引导余量与“Stage2 超限静默截断”已过期或错误（打包脚本已有 `check_boot_layout.py` 硬拒绝，当前余量 13,920 B/0.97%）。新增 `OPEN-DIST-01`（P1，默认镜像无用户态图形栈 + G0b 镜像脚本未写）、`OPEN-IOCTL-01`（P2）、`OPEN-BOOT-MARGIN-01`（P2 余量风险）；启动耗时、twm、Ren'Py 挂死等外部数据未在本仓复核，不列入事实。按核验结果重排 [ROUTE_AND_PRIORITIES_2026-12-25.md](ROUTE_AND_PRIORITIES_2026-12-25.md)：`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b 独立桌面/游戏镜像 → P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）→ P1 正确性尾项与 `OPEN-BOOT-MARGIN-01` → P2 兼容边界 → P3 桌面迁出内核/发布收口。
- **问题处理原则**：开发和修 Bug 时发现的问题，能顺手定位的直接修并补回归证据；当前范围修不完、无法可靠定位或需要更大改动的，登记到 [`OPEN_BUGS.md`](../status/OPEN_BUGS.md)（现象、根因判断、影响范围、复现证据、下一步），影响主次顺序的同步排入本路线，不静默跳过、不把未完成写成已完成。

- **当前主线（先做）**：F0 干净基线镜像 ✅（见 [F0 状态](../status/F0_CLEAN_BASELINE_2026-12-22.md)）→ P3-1 日志降噪 ✅（见 [P3-1 状态](../status/P3_1_NOISE_CLEANUP_2026-12-22.md)）→ 安全整改 H0–H4 ✅（H0 见 [H0 状态](../status/H0_SECURITY_BASELINE_2026-12-22.md)，H1 见 [H1 状态](../status/H1_FILE_PERMISSIONS_2026-12-23.md)，H2 见 [H2 状态](../status/H2_MAP_PHYS_GATE_2026-12-23.md)，H3 见 [H3 状态](../status/H3_NX_WX_GATE_2026-12-23.md)，H4 见 [H4 状态](../status/H4_RSA_TLS_STRICT_2026-12-23.md)；H2b 32 位遗留 `MAP_PHYS` 为 P1 并行、H5 SysV IPC 属主后置，见 [SECURITY_HARDENING_ROADMAP_2026-12-22.md](SECURITY_HARDENING_ROADMAP_2026-12-22.md)）→ C1 64 位 futex 按线程阻塞 ✅（见 [C1 状态](../status/C1_FUTEX_BLOCK_2026-12-23.md)）→ C2 多核用户线程 spike ✅（2026-12-23 成立，见 [C2 spike 状态](../status/C2_MULTICORE_UTHREAD_SPIKE_2026-12-23.md)）→ C2 通用实现·并发安全 TLB shootdown/共享页表锁 ✅（2026-12-23，见 [C2 TLB 状态](../status/C2_TLB_SHOOTDOWN_2026-12-23.md)）→ **C2 通用多核用户线程 ✅（2026-12-24：spike、TLB shootdown、跨核 fork/wait4、compat32 远程执行与 BSP runner、`OPEN-C2-05/06/07/08/09/10` 修复收口；最终内核 `4011d17f...` 的 SMP2 G3 `lp2_fix24/25/26` 连续三轮完整 PASS，422.5/410.2/413.5s，0 PANIC/0 STACK SMASH，见 [C2 G3/A-B 状态](../status/C2_G3_SMP2_AB_2026-12-24.md) 与证据 `docs/status/evidence-c2-open-c2-10-2026-12-24/fix24-g3-pass/`、`fix25-g3-pass/`、`fix26-g3-pass/`；保留边界 `OPEN-EXEC-02`/`OPEN-SMP4-01`/`OPEN-UT-BLOCK-01`/`OPEN-FUTEX-01/02`）**→ C3 音频 OSS ✅（2026-12-24 内核+SDL1.2/SDL2 `dsp` 探针 PASS，见 [C3 状态](../status/C3_AUDIO_OSS_2026-12-24.md)；根 fs SDL1.2 库替换见 `OPEN-C3-01`）→ C4 文件 mmap 共享/页缓存 ✅（2026-12-24 探针 T0–T8 与最终内核 SMP2 G3 PASS，见 [C4 状态](../status/C4_MMAP_PAGECACHE_2026-12-24.md)；单次 1GB 映射/写一致等边界见 `OPEN-C4-01`~`06`）→ C5 原版 32 位动态 ELF 版本归属与 fbdev 模式恢复 ✅（2026-12-25，见 [C5 状态](../status/C5_VERNEED_FBDEV_2026-12-25.md)，`OPEN-M2-05b-01` 关闭）→ C6 桌面/系统接口小项 ✅（2026-12-25：`OPEN-C2-11`、`OPEN-FS32-SYNC-01`、`OPEN-IDE-FLUSH-BUSY-01` 关闭，完整 `tools/gate.sh` 最终 `GATE: PASS`，见 [C6 状态](../status/C6_SYSTEM_IFACES_2026-12-25.md)，边界 `OPEN-C6-01/02` 保留）→ P4 GPU/DRM 评估完成（2026-12-25：暂不实现，转条件触发，见 [P4 评估](P4_GPU_DRM_EVAL_2026-12-25.md)）→ P4-A 后台缓冲回收 ✅（2026-12-25，见 [P4-A 状态](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)）→ **下一项：`OPEN-UP-UTHREAD-01`（UP `m1_smp_spin_multi` 门禁偶发 `#PF`，P1，先定位/修并做 10 次 UP + 2 次 `gate64.sh` 收口）→ `OPEN-DIST-01`（P1：补 G0b `tools/make_xash_img64.sh` 独立桌面/游戏镜像，默认 256MB 最小镜像不膨胀；见 [2026-12-25 路线](ROUTE_AND_PRIORITIES_2026-12-25.md)）→ P3-2 未跑项（`ShadowFB=false`、`640×480` 各 2 轮 gameplay A/B；2026-12-25 因宿主 CPU 争用阻塞，核查时宿主已空闲，待重跑）→ `OPEN-IOCTL-01`（穿插小修：`FIOCLEX/FIONCLEX` + 未知 ioctl 返回 `-ENOTTY`）→ P1 正确性尾项（`OPEN-C4-05`、`OPEN-C4-01`、`OPEN-32-MAPPHYS-01`）与 `OPEN-BOOT-MARGIN-01`（大改内核前处理 0.97% 余量）→ P2 边界；期间可做不依赖 timing 的 `OPEN-C6-01` `/proc/self/maps` 补齐。核验结论与优先级依据见 [报告核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md)**；详见 [CAPABILITY_ROADMAP_2026-12-22.md](CAPABILITY_ROADMAP_2026-12-22.md)，P3 当前阶段见 [P3_PERF_BASELINE_PLAN_2026-12-22.md](P3_PERF_BASELINE_PLAN_2026-12-22.md)。P3-2 的 LP 线程 A/B 已完成并采用 `LP_NUM_THREADS=2`（见 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md)），`ShadowFB=false` 与 `640×480` 未跑项暂缓，不阻挡安全整改 H0–H4。
- **安全整改（P0 插队）**：[SECURITY_HARDENING_ROADMAP_2026-12-22.md](SECURITY_HARDENING_ROADMAP_2026-12-22.md)（H0 ✅ 负向探针基线 → H1 ✅ 64 位文件权限闸门 → H2 ✅ `MAP_PHYS` 用户闸门 → H3 ✅ 用户态 NX/W^X 与 ELF 段权限 → H4 ✅ RSA/TLS 严格化（见 [H4 状态](../status/H4_RSA_TLS_STRICT_2026-12-23.md)）；H5 SysV IPC 属主后置；H2b P1 32 位遗留内核 `MAP_PHYS` 闸门 `OPEN-32-MAPPHYS-01` 并行跟进）。
- **安装与桌面**：[LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)（I1 已实测；I2 非 X11 桌面入口与启动器 D2a 已做，I3 HUG3 工具链/安装已做，X11 会话/CS 迁移/`args`/`env` 等 D2b 待做；I4–I6 未做；I3 HUG3 与安卓赫普服务共用，方向见 [HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md](HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)）；[XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md](XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md) 主路径 G0–G3 已完成，仅余 G0b 独立 3GB 游戏镜像脚本（已登记 `OPEN-DIST-01`，P1，见 [2026-12-25 路线](ROUTE_AND_PRIORITIES_2026-12-25.md)）。
- **仍活跃的专项**：[IME_PLAN_2026-11-28.md](IME_PLAN_2026-11-28.md)（M4 输入法待做）、[NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md](NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md)（P2-1~P2-4 / Gate G4）、[EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md](EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md)（尾项）、[BROWSER_DILLO_PLAN_2026-12-18.md](BROWSER_DILLO_PLAN_2026-12-18.md)（未启动插入项）、[NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md](NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md)（P2/P3 边界）、[M70_DISPLAY_MODES_PLAN_2026-12-10.md](M70_DISPLAY_MODES_PLAN_2026-12-10.md)（M70-2 部分/M70-3 未开始）、[WINDOW_LAYOUT_ROADMAP_2026-12-03.md](WINDOW_LAYOUT_ROADMAP_2026-12-03.md)（P1-6 尾项）、[M5_SCOPE_DECISION.md](M5_SCOPE_DECISION.md)。
- **历史计划**：`G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md`、`NEXT_ROUTE_2026-12-20.md`、`NEXT_ROUTE_2026-12-17.md`、`EXEC_PLAN_2026-12-15.md`、`FULL_ROADMAP.md` 等只作决策记录，当前顺序以本节和上述活跃专项为准。

---

## 2026-12-13 重排：主力系统优先

> 目标从“功能条目逐个收口”改为“先把 HepuOS 做成能日常使用的主力系统”。旧 `P0/P1/P2/P3` 编号保留，但执行顺序以本节 `R0–R5` 为准。
>
> **硬约束**：`M1–M6` 的验收不得依赖宿主 Linux 代跑；宿主只允许做对照测试。任何临时桥接必须写明退出条件，不能进入发布验收。

| 顺序 | 轨道 | 内容 | 完成标志 |
|---|---|---|---|
| **R0** | 发布收尾 | `0.69.3` 已在 `96bb924` 通过 Legacy 10/10 + UEFI 3/3 正式门禁；待真机复测、左侧栏/鼠标/流畅度收口后 tag/Release | 可正式发布 |
| **R1** | 主力系统基座 | `M0` 门禁可靠性 + `M1` Linux 用户态 + `M2` 图形/输入 + `M3` 音频/网络 | 真实硬件上能跑 32 位 Linux 程序、SDL/GL、音频和网络 |
| **R2** | 主力系统日常化 | `M4` 硬件/电源 + `M5` 应用/Steam + `M6` 日常可用 | 连续 30 天不依赖宿主 Linux |
| **R3** | 可靠性尾项 | `OPEN_BUGS` P1 中未阻塞 R1/R2 的边界 | P1 表清零或明确降级 |
| **R4** | 桌面成熟度 | `P2-3/4/5/6/7` + `DOC-01/02` | 桌面尾项收口 |
| **R5** | 远期 | `P3` 其余项 | 按需启动 |

### 2026-12-15 执行计划：三条泳道（详见 `EXEC_PLAN_2026-12-15.md`）

- **A 主线**：`M2-07` Xorg → `M2-08` GLX → 32 位运行时硬化 → `M5-00` steamcmd 取证 → `xash3d` 跑 CS 1.6（约 4–5 周）。
- **B 体感**：桌面渲染余量（ratio 97%→≤70%）、磁盘多扇区 PIO、启动 `security`/`net` 慢路径；只在 A 卡住或等构建时插入，单项 ≤2 天。
- **C 日常化**：音频、用户态 TLS、电源/硬件、30 天长跑；A 到 `M5-01` 前不启动。
- 规则：A 优先；A 卡住 2 小时切 B；每项必须有 QEMU 证据；不绕过红线。

### 2026-12-18 插入项收口：64 位网络协议栈

用户把“补齐系统所需的网络协议”提为优先项，本轮主体已完成并归档证据 `docs/status/NET64_STACK_2026-12-18.md` / `docs/status/evidence-net64-stack-2026-12-18/`：

- IPv4 全套 + IPv6 基本栈（ICMPv6/NDP/SLAAC/UDPv6/TCPv6）+ 双栈 socket64 + DHCPv4 + DNS(A) + HTTP/1.1(GET/POST/HEAD/302/chunked)，并保持既有 TLS1.2 HTTPS GET。
- 真实 QEMU 验收：KUnit 48/48、socket64 loopback、IPv6 loopback、`ping6 ::1`、双 QEMU e1000 二层直连 UDPv6/TCPv6、RA(SLAAC 单播+all-nodes 组播)、HTTP/1.1 全套、DHCP+DNS+HTTP 天气 2041 字节。
- 边界（未实现/未验收，不计完成）：DHCPv6、DAD、MLDv2、ICMPv6 Redirect、IPsec ESP、IPv6 大于 1600B 重组、DNS 除 A 外的记录类型（含 AAAA）与 TCP fallback、TLS1.3/ECDHE/ECDSA、HTTPS POST/HEAD、DHCPv4 续租/重绑/RELEASE 实测；`g_tcp_lock` 理论重入风险与 `ifconfig` 显示地址不一致待查。详见状态文档第 4 节。
- **网络项收口，立即回 A 主线 `M5-00`。**

> 2026-12-18 追加规划（未启动）：轻量浏览器选定上游 Dillo（FLTK 1.3 + X11），路线与 P0/P1 门禁见 `docs/planning/BROWSER_DILLO_PLAN_2026-12-18.md`。作为 B 线插入项，优先级低于 A4/A5，不改变当前主线队列。

### 2026-12-20 执行队列（历史，已被 2026-12-22 当前入口取代，详见 `NEXT_ROUTE_2026-12-20.md`）

> 依据：2026-12-20 底层能力缺口复盘 + `steamcmd` app 90 已推进到 `downloading` 的实跑结果；`a0ea1df` 已提交 rename 覆盖、目录墓碑复用、mmap 空洞复用、32 位 fd/线程限制修复。**本队列取代 2026-12-17 队列的当前顺序。** 能力现状已按代码核查修订（VFS64 v1、shm64、seccomp64、64 位 clone3、eventfd2、TCP 重传/窗口缩放均已存在，缺口按 `NEXT_ROUTE_2026-12-20.md` 第 1 节为准）。

| 顺序 | 阶段 | 内容 | 验收 |
|---|---|---|---|
| **S0（暂估 1–2 周）** | 收口 M5-00 过渡取证 | 查清 `downloading` 新线程 `RIP=0`；修退出 `PANIC-0D`；`app 90` 下载完成并接 `xash3d`；加最小 32 位 clone/TLS、mmap、rename 门禁 | 同一流程重复 3 次完整通过，串口/pcap/脏盘证据归档；**不算 M5 完成** |
| **S1（粗估 4–6 周，P0）** | 内存与任务骨架 | VMA + 按需分页 + 页缓存 MVP；动态 task/thread-group、32 位 clone3 接线、TLS、robust futex、`set_tid_address/clear_tid`、退出清理；去固定 64 线程等上限 | `PROT_NONE` 预留几乎不占物理页；512 线程创建/回收压测通过；Xorg/`steamcmd` 回归 10 次无 panic |
| **S2（粗估 3–5 周，P0/P1）** | VFS 与 IPC 兼容面 | VFS64 v1 快照层升级（inode/dentry/file + 页缓存、原子 rename/fsync/文件锁）；复用 `shm64` 补 `shm_open/memfd/tmpfs//dev/shm`；补 `AF_UNIX/SCM_RIGHTS`、timerfd/signalfd；扩 `/proc` | `/dev/shm` 与 fd 传递可用；X11 MIT-SHM 通过；Steam 同步对象正常 |
| **S3（粗估 3–4 周，P1）** | 回 M5 应用主线 | 软件 GL/GLX 与 Xorg 收尾；32 位 GTK2/NSS 等依赖（M5-01）；基础音频；Steam 客户端登录尝试 + `xash3d` | CS 1.6 本地图稳定可玩；Steam 到登录界面；M5-02 仍按原口径 |
| **S4（粗估 4–8 周，P1/P2）** | 可靠性与日常化 | 块层/写回/日志或 CoW 文件系统/断电注入；TCP SACK/PMTU 与 IPv6 验证、DNS 加固；在现有 seccomp64 上补 namespace/capability/ASLR；设备/电源/HAL；更新回滚 | 断电注入 + fsck 通过；7 天 → 30 天长跑；再排 GPU 加速/浏览器/无线 |

**冻结项**：不在 VMA/任务模型前继续堆新网络协议；不把 TLS 下沉内核；不上 CEF/Chromium、不做全量微内核重写、不重写自有 libc、不追真机全驱动。改道判据见 `NEXT_ROUTE_2026-12-20.md` 第 5 节。

### 2026-12-17 执行队列（历史，已被 2026-12-20 队列取代）

M2-07/M2-08 已完成，当前从“图形前置”转到“可靠性 + 32 位运行时 + 真实游戏资源”：

1. **P0 可靠性 ✅**：`OPEN-M2-08-02` 已关闭（ATA PIO 错误锁存 + SRST 重试，20/20 冷启动 PASS）；`OPEN-M2-08-01` 已关闭（GLX 退出内核链路修复，两轮 QEMU 共 10/10 正常退出，证据 `docs/status/evidence-p0-2-glx-exit/`）。
2. **P0 32 位运行时 ✅**：`OPEN-M2-07-01` 已关闭；单次 QEMU 启动内 `forkprobe`/`forkexecprobe` 10/10 轮 PASS（无 PANIC/vector），真实 i386 动态程序 `udevadm`/`systemd-hwdb` rc=0 无 ENOSYS；证据 `docs/status/evidence-p0-3-32bit-runtime/`。
2b. **P0 LP=1 线程清理 ✅**：`OPEN-M2-08-03` 已关闭（P0-4）：内核切换线程前校验保存 RIP 页映射，失效线程摘除；QEMU 4/4 轮 `LP_NUM_THREADS=1 glxprobe_lp1` rc=0 无异常；证据 `docs/status/evidence-p04-uthread-unmapped/`。
3. **A4 `M5-00`（下一主线）**：可复现 rootfs + 32 位 glibc/libstdc++/OpenSSL/CA；`steamcmd +login` + `app_update 10` 拉取 CS 1.6 资源（不算 M5）。
4. **A5 `xash3d`**：在 Xorg/GLX 下跑通 CS 1.6 主菜单→开局→键鼠→正常退出（首个可玩里程碑）。
5. **A6 `M5-01`**：Steam 客户端 GUI 依赖专项（GTK2/NSS/CEF 等），排在 A5 后。
6. **插入项**：A 卡住 >2 小时才做 `M2-09` 桌面脏区/`hlt` 或 `M2-10` 启动慢路径，单项 ≤2 天。
7. **冻结**：ARM64、蓝牙、NVMe、Secure Boot、Rust、完整浏览器，直到 A5 完成。

### 2026-12-13 二次决定：R0 打磨冻结，转 R1

- 关机（`SHTDWN-01`）与光标闪烁/残影（`CURSOR-01`）已修并进门禁（`33ee7c8`），
  剩余桌面打磨项（拖动帧时间、脏区边带、壁纸逐像素缩放）**转入 R0 尾项 backlog，
  不阻塞发布**，排到 R4 与性能专项一起做。
- 下一阶段主线切到 **R1 / M1（Linux 用户态）**：先建"兼容层验收套件"（pthread /
  dlopen / TLS / socket / `/proc` 五个真实 ELF 探针），把 M1 从"能跑 hello"推进到
  "能跑带线程和动态库的程序"，这是 M2（SDL/GL）与 M5（Steam/CS）的前置。
- `M0` 的 KVM/真机 10 次基线仍受本机限制（无 `/dev/kvm`、CPU 无 `vmx/svm`），
  需要真机或支持嵌套虚拟化的机器，不占当前开发带宽。

### 2026-12-14 M1 第一轮：动态 glibc + 线程 + 动态库已过

验收套件落地：`user/apps/linux_m1/` 五个真实动态 ELF 探针 + 共享库，
`tools/build_m1_suite.sh` 用宿主 gcc 交叉编进镜像（`/bin/m1_*.elf`、`/lib/libm1probe.so`），
真实 QEMU 串口取证，宿主只做编译不做运行。

| 探针 | 结果 | 关键证据 |
|---|---|---|
| `pthread` | ✅ PASS | `counter=8000 tls=ok threads=4` ×4 线程 join 后 TLS 干净 |
| `tls` | ✅ PASS | `main=99 threads=3`，`__thread` 4KB 数组线程间不串 |
| `dlopen` | ✅ PASS | `so=/lib/libm1probe.so calls=2`，`dlsym` 函数/全局 + `dlclose` 后不再引用 |
| `socket` | ✅ PASS | AF_UNIX `socketpair` + TCP 127.0.0.1 `bind(0)/listen/connect/accept/echo` 全过 |
| `/proc` | ✅ PASS | `cpuinfo`/`self/maps`/`self/stat`/`uptime` 四项可读（最小只读 procfs） |
| `fork` | ✅ PASS | 子进程 `child alive`、父进程 `wait status=0x700`；UP/SMP2 双过（M1-02 收口） |

本轮内核修复（均可复现验证）：

- **clone3（Linux 435）**：glibc 2.35 `pthread_create` 首选 clone3；旧兼容层对未知号静默返回 0，
  glibc 误以为成功后在父线程栈上跑 `start_thread`，触发 `advise_stack_range` 断言。
  已映射 `[435]=SYS_LNX64_CLONE3`、解析 `struct clone_args` 后转调 `sys_clone`。
- **子线程初始帧**：clone3 汇编把 `func` 放 `%rdx`、`arg` 放 `%r8` 跨 syscall 传递，
  子线程帧原来全清零导致 `rip=0`。改为从本核 syscall 帧复制父线程 15 个 GPR。
- **线程退出语义**：glibc 线程退出也走 `exit(60)`，旧实现按整进程退。
  已按 `CLONE_CHILD_CLEARTID` 登记 clear_tid，clone 线程退出只清 tid + futex 唤醒 +
  切到兄弟线程，不杀进程；切换时保存/恢复 `FS_BASE`，修主线程 TLS 被覆盖。
- **futex 私有标志**：glibc 用 `FUTEX_PRIVATE_FLAG(128)` / `WAIT_BITSET(9)`，
  旧实现只认裸 0/1，join 直接 `-EPERM`，glibc 报 "The futex facility returned an
  unexpected error code."。已剥标志位按基础命令分流。
- **fstatat 空路径**：`AT_EMPTY_PATH` 原来先拷路径再判空串，ld.so 拿 `EFAULT` 报
  "cannot stat shared object"；已提前分流到 `sys_fstat`。
- **socket syscall 面**：`getsockname/getpeername/getsockopt` 未映射，`write/read/close`
  对 socket fd 不合法，`bind(port=0)` 记录 0 端口；均已补齐。

第二轮补齐：

- **socket echo**：根因在探针——服务线程读完 `ping` 后没有回写（诊断打印删改时把 echo `write` 丢掉），
  内核收发链路本身正常。补回 echo 后 TCP `unix=PASS tcp=PASS`。
- **内核态 tick**：`uthread_timer_tick` 现在检测 IRQ 帧 `cs` 的 CPL，内核态（syscall/hlt 中）
  一律不换线程——内核态的 RIP/RSP 存进线程槽后再 `ut_restore` 会 sysret 到内核地址，
  且按内核栈 RSP 做"最近距离"匹配必然认错线程。
- **最小 procfs**：新增 `proc64.c`（`proc64_id`/`proc64_read`），`fs_do_open` 对四个伪文件
  直接分配 fd，`sys_read` 按 offset 生成内容；不改 ext2，不做 `/proc/<pid>/` 和目录枚举。
  `/proc/self/stat` 需要进程名，`user_process_current_pid` 改为走按核槽位并新增
  `user_process_current_name()`（旧实现读全局 `current_user_proc`，多核下会指到别的进程）。

已知未过：fork 出的子进程 `vector=0xD`（#GP）、阻塞 `accept` 未做、`/proc` 只有四个只读文件。


### 2026-12-14 M1-02 fork 收口：COW 后必须刷 TLB

`fork_test` 在 UP（1 核）与 SMP2 均为 `RESULT: PASS`：子进程 `[M1:fork] child alive`，
父进程 `wait status=0x700`，`WIFEXITED/WEXITSTATUS` 正确。

根因链：

- 子进程确实从 `sys_fork()` 快照正确 sysret 回用户态，并在 glibc `_Fork` 子分支执行了
  `set_robust_list(273)`；随后 `_Fork` 的 `ret` 弹出随机非规范地址触发 `vector=0xD`。
- `uaspace_fork_copy()` 把父子 PTE 都清 `W` 并打 COW 标记，但**父进程 TLB 仍缓存旧的可写
  映射**。fork 返回后父进程写栈不触发缺页，直接改写共享物理页，覆盖了子进程的 fork 快照。
  `cow_handle_fault()` 更新 PTE 后同样没有 `invlpg`，CPU 会拿旧只读映射重放指令。
- 修复：fork 复制完成后重载 CR3 刷整表；COW 处理完 `invlpg` 单页。
- 配套：`sys_waitpid` 按 Linux `wait(2)` 回填 status（`code<<8`，`>=128` 保持 shell 信号码），
  32 位 `forktest`/`wait4_test` 断言同步到新语义。
### M0–M6 门槛

| 编号 | 门槛 | 必须交付 | 验收 |
|---|---|---|---|
| **M0** | 门禁可靠性 | `GATE-FLAKE-01` 修复（2026-12-13 QEMU 10/10 已过）；KVM/真机基线；发布门禁可重复 | 同一镜像连续 10 次门禁无同点抖动（QEMU 已达成；KVM/真机待跑） |
| **M1** | Linux 用户态 | IA32 兼容层（64 位主线）、32 位 Linux ABI、`ld.so`、glibc、pthread、dlopen、TLS、Linux syscall、`/proc` | 32 位动态 hello、pthread、dlopen、socket 全过 |
| **M2** | 图形/输入 | DRM/KMS、framebuffer、SDL 1.2/libGL 兼容层，随后补 X11/Wayland/GTK；鼠标键盘/全屏 | SDL/GL 三角形 30fps；浏览器窗口可开 |
| **M3** | 音频/网络 | PulseAudio/ALSA、TCP/UDP/TLS、DNS/CA | 有声音；能连局域网服务器 |
| **M4** | 硬件/电源 | GPU、Wi-Fi、音频 codec、触摸板、suspend/resume、散热 | 一台真实笔记本可连续使用 |
| **M5** | 应用/Steam | 浏览器、Steam Runtime/客户端、CS 1.6 | Steam 登录、库、CS 1.6 局域网可玩 |
| **M6** | 日常可用 | 包管理、更新/回滚、权限、安全、恢复 | 30 天 dogfood，不依赖宿主 |

> `M5` 的 Steam 客户端必须跑在 HepuOS 的 Linux 兼容层里；`Steam 跑宿主 + HepuOS 当客户端` 只能作为对照，不算 M5 完成。

---

### 2026-12-14 R1 细化：从 SDL 首帧到 CS 1.6 的依赖顺序

> 排序原则只有一条：**按“解锁下一个真实程序”排，不按子系统清单排**。同一子系统内不可交换；
> 不同子系统（图形 / 音频）可以穿插。每项的验收都必须是真实 QEMU 或真机证据，不接受宿主代跑、
> 不接受桩库冒充能力。

| 顺序 | 任务 | 为什么必须在这一位 | 完成标志 | 量级 |
|---|---|---|---|---|
| ~~1~~ ✅ | ~~`M2-03`~~ **已完成（2026-12-14）**：`FBIOPUT_VSCREENINFO` 走 bochs dispi 真切换；`FB_ACTIVATE_TEST` 只校验不切；切完补 LFB 页表；退出恢复原模式 | — | 640×480 全屏橙、退出回 1024×768，证据 `docs/status/evidence-m2-03-mode/` | — |
| **1** | `M2-03` 运行时改模式：`FBIOPUT_VSCREENINFO` 接 `gfx64_dispi_try_mode()`，成功后更新 `gfx_width/height/pitch` 与 `gfx64_fb_desc()`；进程退出切回桌面原模式；无 dispi 时退“居中 + 黑边” | 全屏是后面每个程序的默认形态。现在 SDL 只能把 640×480 贴在 1024×768 左上角，任何验收都得先绕过这个缺陷 | 探针 640×480 占满全屏、无黑边；退出后桌面自动恢复 1024×768 且无残影 | S/M |
| **2a** | `M2-04a` 内核输入节点（**已完成 2026-12-14**）：`/dev/input/event0/1` + `mice` + `EVIOCG*`，读设备时自泵键鼠硬件 | 让 Linux 程序能看见键鼠，先证明设备层协议对 | 探针 PASS：`EV_KEY code=30`、`EV_REL value=40`、`mice 0x28 0x28 0xE2` | M |
| **2b** | ✅ `M2-04b` SDL 输入接线（2026-12-14 完成，见 `docs/status/evidence-m2-04b-sdlinput/`）：`/dev/tty0` 输出**原始扫描码**（含 0x80 断码位）、`select()` 对 tty/输入 fd 的就绪判定、去掉 `rawlibc` 里 `NOMO` 让 fbcon 跳过鼠标的旧绕法 | SDL 1.2 fbcon 的键盘不是 evdev 而是 tty 扫描码 + `select()` 门控；不接这段，游戏窗口收不到任何输入 | SDL 探针打出 `KEYDOWN` 与 `MOUSEMOTION`；鼠标位置随注入位移变化 | M |
| ~~2c~~ | ~~`M2-04` 原条目~~ 拆成 2a/2b 两段，理由：内核设备层与 SDL 事件层是两套独立协议（evdev vs tty 扫描码） | — | — | — |
| **2** | `M2-04` 输入设备节点：`/dev/input/event0/1`（键盘/鼠标，复用 `kernel/drivers/input.c` 已有队列）+ 兼容 `/dev/input/mice` 三字节包 + `EVIOCG*` 最小 ioctl + tty 键盘 `read` | 没有输入，窗口和游戏只能看不能玩；SDL 的 fbcon 鼠标路径已在，只差设备节点这一层 | SDL 探针打出 `KEYDOWN`/`MOUSEMOTION`；mice 包与 evdev 事件同源、坐标一致 | M |
| **3** | ✅ `M2-05` SDL 1.2 完整后端（timers/stdio/argv/8bpp 影射面/输入全通；`test/graywin.c` 全屏出画 + 按键退出）（重开 timers；threads 保持关；音频先占位）+ 跑一个**现成**的 SDL 1.2 游戏 | 首帧是自绘探针，只有跑别人写的程序才算兼容层可用；这一步会暴露事件循环、定时器、退出路径的问题 | 现成 SDL 1.2 游戏全屏可玩 5 分钟不崩、能正常退出回桌面 | S/M |
| **3b** | `M2-05b` 跑一个**真正的现成游戏**（SDL 1.2、不用 GL；已选 `sopwith 1.8.4`）✅ | M2-05 只证明了「SDL 自带的测试程序能出画」，游戏还要跑主循环、读数据文件、分配大块内存、用音频占位——它会暴露拷贝/定时/文件 IO 的组合问题。**已收口（2026-12-15）**：sopwith 1.8.4 全屏对局、键盘可控、连跑 5 分钟不崩、`Ctrl-C`×3 正常退出回桌面。五个根因：中断入口未 swapgs、`AT_FDCWD` 相对路径 EFAULT、初始栈无 `envp`、看门狗 10 秒误杀、**i386 `select()` 走的是 308 `pselect6`**（我们错当 `set_robust_list` 空实现，导致事件泵恒空）。证据：`docs/status/evidence-m2-05b-sopwith/` | 已达成：全屏可玩 + 正常退出回桌面 | M |
| **4** | `M2-06` 软件 OpenGL 1.x：Mesa 老版本 swrast/softpipe 静态化，先 OSMesa 后 GLX（**OSMesa 段已收口 2026-12-15**） | CS 1.6 只走 OpenGL，GL 是 M5 的硬前置；它同时压测 pthread/futex/dlopen/TLS，等于把 M1 再验一遍 | 三角形 30fps + 一个 GL demo 全屏；`glxinfo` 在 X 下通过（已达成前半：OSMesa 三角形 1024×768 **142 fps**、逐帧旋转；顺带修好用户态计时链；`glxinfo` 还等 M2-07/M2-08） | L/XL |
| **5** | `M2-07` VT/tty 语义 + **真 Xorg**（`xf86-video-fbdev` + `evdev`） | Steam 是 X11 客户端，自研窗口系统接不进去；跑真 Xorg 比自己写一个 X server 便宜一个量级，且不是“绕过” | 真 Xorg 起在 fbdev 上，`xeyes`/`xclock` 可交互，键鼠可用 | XL · **完成**（2026-12-16：amd64 Xorg 在 fbdev 上跑通；X11 客户端窗口动画抓屏、键鼠事件交互实测通过；uthread 多线程轮转恢复，见 `docs/status/evidence-m2-07-xorg/`；xeyes/xclock 未铺，用 libX11 探针验证同一链路） |
| **5b** | `M2-09` 桌面性能 P0（**核心机制完成 2026-12-17**）：present 改脏区（`present_region` 已有）+ 无脏区 `hlt` 等中断 | 外部评估（2026-12-15）实测：present 占单帧 38%、空转 105% CPU；仓库基线 ratio 66%，机器一慢就顶到 96%。两项都在桌面层，不碰内核。**已修**：锁屏前 Settings 窗口 `anim_dur` 锁死 `hs_anim_active()` 导致每帧全量（97%），以及 desktop64 无条件数据心跳；静态 ratio 97%→1%（299/300 跳帧），拖动 partial 29/29，光标快路径命中。证据 `docs/status/PERF_M2_09_2026-12-17.md` / `docs/status/evidence-m2-09-desktop-idle/` | 1080p 静止 <5% CPU（**未测，待真机/KVM**）；ratio 已到 1%（1024×768 TCG） | S |
| **6** | `M2-08` GLX 接 Xorg（Mesa GLX，关 DRI，纯软件） | 把第 4 步的 GL 从 OSMesa 提升到 X 客户端能用的形态；CS 的 GL 初始化走这里 | `glxgears` 在 Xorg 里 30fps+ | L · **完成**（2026-12-16：真实 Xorg + Mesa 10.3.2 classic swrast/llvmpipe 下 `glxgears` 稳定 **34.6–37.8 FPS**，截图确认齿轮，见 `docs/status/evidence-m2-08-glx/`；`glXSwapBuffers` 断连根因已修） |
| **7** | `M3-01` 音频：ALSA lib 静态链 + QEMU AC97/HDA 后端 | 没声音不影响“能玩”，所以排在图形后；与图形无依赖，可随时穿插 | SDL 播放 wav 出声 | M |
| **8** | `M3-02` 网络收尾：DNS/时间/证书补齐，用户态 `libssl` 路径打通 | Steam 登录要 HTTPS + DNS + 正确墙钟；内核 TLS1.2 已有，但 Steam 用的是用户态 OpenSSL | 32 位 `curl` 拉到 https 页面 | M |
| **8b** | `M2-10` 启动慢路径（**完成 2026-12-17**）：M2-10 压 fs 段 2.49G→1.11G、累计 4.57G→3.10G；同日 **M2-10b** 拆点定位早期 fb 文本镜像逐字符画 LFB + 每 25 行整屏 3MB 像素拷贝（一次滚屏 ~28M cycles），改里程碑白名单上屏 + 去掉整屏滚屏后累计 3.10G→**0.66G（-79%）**；**M2-10c** 启动日志分级（默认 quiet，`hepu.verbose=1` 全量）+ `fs_s4_selftest()` 门控到 `S4_SELFTEST=1`，累计 0.66G→**0.47G**；**M2-10d** 拆点后低风险优化（APIC 校准窗口 10/30ms→5/10ms、两行标题改位图、字体读取批量连续读并修分区偏移、quiet 白名单补 `[APIC]`），累计 0.47G→**0.31G 中位**（三次 324.3/310.9/274.0M，比 M2-09 基线 -93%）；证据 `docs/status/PERF_M2_10_2026-12-17.md` / `PERF_M2_10B_2026-12-17.md` / `PERF_M2_10C_2026-12-17.md` / `PERF_M2_10D_2026-12-17.md` | 去掉根目录 dump、重复图形初始化、逐页 TLB shootdown、PCI 逐设备打印；再拆 hw_driver 1.33G 发现 85%+ 是早期 fb 镜像刷日志/滚屏；静默启动噪声日志并移出 S4 自检；按临时探针拆 fs/hw/sys_service 后压 APIC 校准、标题 TTF 与字体逐块读 | 无网卡 `net` 段 ~2M（≤100M 达标）；启动累计 4.57G→0.31G（**-93%**）；regress64 PASS；1080p/KVM/真机未测；性能债本轮收口 | S/M |
| **8c** | `M5-00` `steamcmd` 过渡取证：登录 + 拉 CS 1.6 资源（**不算 M5**） | Steam 客户端 GUI（CEF/GTK2/NSS）可以后置；库与游戏资源可达性与它解耦。注意：steamcmd 只是 32 位 CLI，仍要 32 位 glibc/libstdc++/自带 OpenSSL，且**不减少 X11+GL 依赖** | `steamcmd` 登录成功、`app_update 10` 完成；证据归档，口径见 `docs/planning/M5_SCOPE_DECISION.md` | M |
| **9** | `M5-01` Steam 运行时依赖清单：32 位 glibc 2.17+、`libstdc++`、GTK2、NSS、`libGL`、X11 扩展 | 到这一步才谈得上 Steam。提前做只会在缺 X/GL 的环境里空转 | `steam.sh` 能起到登录界面 | XL |
| **10** | `M5-02` Steam 登录 + CS 1.6 进服务器 | 最终验收 | 联机打完一局 | L |

**不占当前带宽的项**

- `M0` 真机/KVM 10 次基线：本机无 `/dev/kvm`、CPU 无 `vmx/svm`，等真机，不阻塞 R1。
- `R0` 的 `0.69.3` tag/Release：等真机复测，不阻塞 R1。
- 桌面打磨（拖动帧时间、脏区边带、壁纸逐像素缩放）：R4，明确不插队。

**风险与改道判据**

- 最大风险在 **M2-07 真 Xorg**：VT ioctl、输入注入、`/dev/tty` 语义任一处卡住都可能拖两周以上。
  若超过两周没有可用 X 会话，改道路线必须重新跟用户确认（例如先做 X 客户端最小子集），
  **不允许**悄悄退回“用宿主 X 显示”。
- `M2-06` 刻意选老版本 Mesa：新版本拖 llvmpipe/LLVM/多线程，成本翻倍；这是按需降级，不是绕过内核 ABI。

**量级口径**：单人、每天有效 4–6 小时，`M` ≈ 3–5 天，`L` ≈ 1–2 周，`XL` ≈ 2–4 周。到 CS 1.6 联机的总预估落在 **8–12 周**，其中 `M2-06` + `M2-07` 占一半以上，也是唯一可能推翻预估的两项。

---

## P0 阻塞（不做就无法交付）

> 2026-12-13 重排：P0 编号保留；当前短期发布收尾见 R0。



| # | 事项 | 源码落点 | 依据 | 状态 | 验收 |
|---|------|---------|------|------|------|
| 2026-12-21 | **Linux 游戏/软件安装规范与路线**：统一安装到 `/data/apps/<app_id>`、配置 `/cfg/<app_id>`、`manifest.json` v1 + `registry.tsv`；明确现有 `hpkg` 为假桩、`.hug` v2 仅单 ELF64；排 I0 规范 → I1 真 `hepkg` → I2 桌面注册/CS 迁为 cs16 → I3 HUG3 Linux 包 → I4 软件窗口 → I5 `.deb` 导入。见 `docs/planning/LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md`。 |
| 2026-12-21 | **CS 1.6 桌面启动路线**：决定走“桌面会话切换”（hpdesk 停渲染/输入 → `hepu_exec` 跑 `/usr/bin/xash-session.sh` 启 Xorg+xash3d → 退出恢复桌面），不做 Xorg-in-window；排 G0 脚本/镜像 → G1 桌面入口/切换 → G2 输入与退出 → G3 门禁文档；依据与验收见 `docs/planning/XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md`。 |
| **P0-DOC** | **文档事实层收口（对应 `NEXT_PLAN_2026-12-01.md` 的 P0-1）** | `README.md` / `docs/architecture/OVERVIEW.md` / `KERNEL.md` / `docs/planning/ROADMAP.md` / `docs/specs/SYSCALL_ABI.md` / `docs/status/` | `FULL_AUDIT_2026-12-01.md` 第 5 节 16 条对照 | ⚠️ **主体完成（2026-12-02）**：16 条逐条落 `DOC_FACT_CORRECTION_2026-12-02.md`；`SYSCALL_ABI.md` 当前 117 项已注册 = 78 语义 + 36 外部 + 3 ENOSYS；`OPEN_BUGS` 拆当前/历史；新增 [`EVIDENCE_INDEX_2026-12-02.md`](../status/EVIDENCE_INDEX_2026-12-02.md) 按能力域挂运行证据；`gen_syscall_doc.py --check` PASS，`check_docs.py` 0 error。`DOC-03` 已完成 `OVERVIEW` 逐条 ✅ 证据挂接/降级，矩阵见 [`DOC03_OVERVIEW_EVIDENCE_2026-12-02.md`](../status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md) | 每个 ✅ 能点到 64 位运行证据或已降 ⚠️；旧 `hepushell.c/window64.c` 不再作为当前实现 |
| P0-1 | 安装器闭环：MBR+mkfs+引导区+内核拷贝 | `user/apps/install64/install64.c` | STORAGE_MEMORY_PLAN；VERSIONING 0.60.7 批次 OPEN-04 | ✅ **QEMU 端到端已闭环 (0.60.7)**：装好的盘可单独 UEFI 启动进桌面（`NONBLACK=2073597`，fsck clean 74/30720 files，含 `/bin` 27 个 ELF）；**2026-12-02 HEAD 复跑**：OVMF 双盘五步安装 29.0s，目标 P1 启动前与源盘 `cmp` 0、ESP 四文件相同，独立启动 1920×1080 桌面，证据 `docs/status/evidence-p1-open04-install-2026-12-02/`；**真机双盘验证仍待做** | 空盘装完可重启进桌面（QEMU 已验，真机待验） |
| P0-2 | 安全地基：地址空间隔离 / SMEP / SMAP / W^X / fork COW | `user_aspace64.c` / `vmm64.c` / `irq64_simple.c` / `user_access64.c` / `swap64.c` | AUDIT_64BIT + OPEN_BUGS SEC-01/02/04/05/07/18 | ⚠️ **隔离主路径已完成；fork COW 与 QEMU 双核 fork/waitpid 已闭环，clone 已启用（单核内用户线程调度），部分安全项未闭环**。已完成（SEC-01 主路径）：每进程私有 PML4/PDPT 默认开（`Makefile:205` `USER_ISOLATION ?= 1`）、SMEP/SMAP 按 CR4 真实状态门控、brk 分页 + EFER.NXE + PT_NX（用户堆 W^X）、ELF 边界检查 + 用户指针逐页校验、ring3 异常只终止自身。边界：物理内存 >1GB 时内核恒等映射覆盖用户窗口，自动退回旧模式（`user_aspace64.c:76-77`）。未闭环（SEC-02 部分）：COW 缺页框架 `vmm64_try_cow`（`vmm64.c:432-457`，PAGE_COW bit9）在单进程/缺页路径可用；fork 已接入该框架（`uaspace_fork_copy` 深拷贝 PDPT/PD/PT + 物理页共享 + 清 W + `UA_COW`，`user_aspace64.c:165`，由 `sys_fork` 调用 `syscall64_full.c:1875`）；**clone 已启用**——`g_clone_threads_enabled=1`，V0.57.6 单核内用户线程调度闭环（SEC-20）；跨核调度与收尾边界仍见 SEC-20/SB-25。后续复核（2026-11-30）：**SEC-04 进程凭据与能力句柄已统一**：能力侧 `kernel/security/capability.c`（32/共享）+ `kernel/arch/x86_64/capability64.c` 已有 mint/derive/revoke/check + 代际失效（`generation` 递增使旧句柄失效，`capability64.c:117-123/201-202`），`capability64.c` 编入 64 位 Makefile:66；拒绝即审计环 `cap_audit_rec_t`（256 条，只记拒绝）+ `SYS_CAP_AUDIT`（commit `bb5565b`、`95eed32`；环实现 `capability64.c:159-167`）。已闭环：① 凭据改为每进程 `proc_cred_t`（`kernel/include/user_cred.h`），uid/gid/euid/egid/umask 按进程隔离；② fork 子进程经 `g_fork_creds[]` 快照继承，子进程 setuid 不污染父进程，exec 继承调用者；③ 裸盘读写/mkfs/reboot 改走 `syscall_priv_allowed()` 的 RAW_DISK/MKFS/REBOOT 能力位，安装器白名单授予能力位并保留旧白名单兜底（`syscall64_full.c`、`user_process.c`）。已闭环（2026-11-30）：新增进程主体 capability 句柄表（`cap64_proc_derive/check/release`），位图授权必须派生带 uid 的句柄，setuid/fork/exit 全生命周期释放或重绑；`syscall_priv_allowed()` 先查句柄，安装器白名单降为兜底。边界：capability 对象 owner 仍为 domain，不是 uid 主体；`sys_kill` 已允许自身或子进程（旧“仅限自身”表述作废）。真实 ring3 负向测试已补：`/bin/credtest.elf` 以 uid=1000 调 `disk_read` 返回 -1，`[CREDTEST] PASS`。**SEC-05 readdir 已闭环**：0.60.7 撤 `names[64][256]`/`types[64]` 16KB 常驻 BSS，改调用期 `kmalloc/kfree`；2026-11-25 移除全局 `g_readdir_lock` 与 2048B 内部打包上限，改为按用户缓冲真实长度校验。SEC-07 路径超长已拒绝（`copy_user_path` 在 `n >= dstsz-1` 时清空并返回 -1）；SEC-18 ext2 偶发挂死根因未复现。2026-11-30：64 位 QEMU `-smp 2` 的 `forktest` 子进程在 AP 执行、父进程 `waitpid status=7`，COW 隔离 `g_shared=1111`（`docs/status/sec02-crosscore-fork-2026-11-30/`）。同日后续：**并发 fork + 阻塞 waitpid** 收口——`sys_fork` 填完快照立即返回，父进程先打印 fork 返回，子进程在 AP 延迟后写 COW 并 `exit(7)`，父进程阻塞 `waitpid` 解除后拿到 `status=7`（`docs/status/sec02-async-fork-2026-11-30/`）。边界：父核以 `pause` 轮询实现阻塞（非睡眠等待队列），单核 `-smp 1`、`pid=-1/0` 任意子进程等待、AP 长期负载与真机均未验。 | 用户程序直接访问内核地址触发 #PF 且只终止该进程；fork/clone 私有副本与能力模型为后续项 |
| P0-3 | 高 LBA 读回 / USB 大容量存储写路径 / sendkey 验证 | `ext2_64.c` / `usb64.c` / `keyboard64.c` | VERSIONING 已知限制；0.60.7 驱动四域实测批次 | ⚠️ **sendkey QEMU 端到端已验证；0.60.7 驱动四域（xHCI/AHCI/E1000/HPET）实测闭环**（修 xHCI BAR0 64 位取值、AHCI 四处 FIS 缺陷、E1000 注册误判、HPET 校准基准）；**USB 写盘与高 LBA 真机读回仍待验证**。sendkey：PS/2 链路每次按键 `g_kbd_irq_count` +2（`keyboard64.c:144/148`），环形缓冲 head/tail 前移并被消费（`keyboard64.c:33-34/277-282`）；HMP `sendkey 2` 使 OOBE 从 1/4 推进到 2/4（像素差 73616 px），账户页输入 h/e/p/u 回显 "hepu"（`tools/gui_test.py:173/221-222`）；挂 `-device piix3-usb-uhci -device usb-kbd` 后走 USB HID 队列同样可用；OOBE 语言页只绑定数字键 1/2（Tab/方向键/回车在该页未绑定属应用设计），真机仍待验证。控制器口径：64 位 `usb64.c` 先探 UHCI（PIIX3 0x7020/0x7112，`usb64.c:342-343`），无则回退 EHCI（`ehci64.c`）/XHCI（`xhci64.c`，`usb64.c:347/357-358`）；Makefile:102-104 编 usb64/ehci64/xhci64。USB BOT 写路径 `usb_storage_write_sectors`（`usb64.c:560`，挂 `storage_hal64.c:97-98`）代码已在，真机写盘待验证；高 LBA 读回待真机。**2026-11-30 QEMU 生产挂载写读闭环**：`usb mount` 干净挂载不写用户盘、`ls/cat` 读回、`mkdir/write/cat` 写读、`usb umount` 回切 GPT 根分区；证据 `docs/status/p03-usb-mount-2026-11-30/`。**真机 USB 写盘与高 LBA 仍待验证**。 | sendkey 真机通过；USB 写盘与高 LBA 实机通过 |
| P0-4 | 消除硬编码 PROJECT_ROOT | `kernel/arch/x86_64/Makefile` | 实测 | ✅ **已完成 (v0.18.5)** | 换路径直接 make |
| P0-6 | 驱动在线下载前的签名校验 | `kernel/arch/x86_64/kmod64.c` + crypto 模块 | P0-2 已编入 crypto.c（XTEA），需扩到公钥验证 | ✅ **QEMU 64 位闭环 (2026-11-30)**：`kmod64.c` 增加 300B 签名 trailer（SHA-256 body + RSA-2048 PKCS#1 v1.5），信任锚 `/etc/hepu/module_pubkey.der`（PKCS#1 RSAPublicKey DER）；未签名/篡改模块在 `kmalloc` 前拒绝，shell 输出 `signature rejected`；签名模块 `module_init` 实测加载。工具 `tools/sign_kmod.py`。**边界**：信任锚在可写 ext2、无安全启动/只读根；P3-3 在线下载未开始；QEMU 非真机。证据 `status/p06-kmod-sign-2026-11-30/` | 未签名驱动被拒绝加载（QEMU 已验） |

> **依赖说明**：
> - P0-6 驱动签名涉及不可信输入，须带 fuzz 与签名校验；蓝牙栈已转 P3-11，仍按同样要求
> - P0-2 安全地基 2026-12-02 复核：隔离主路径已关闭（SEC-01）；COW 缺页框架已就位（`vmm64.c:432-457` + `swap64` 缺页路径），fork 私有副本已接入 COW（`uaspace_fork_copy`）；**clone 已启用**（`g_clone_threads_enabled=1`，单核内用户线程闭环；跨核边界见 SEC-02/SB-25）；进程级 swap 换出已由 P1-4 接入内存压力主循环（2026-12-05）；SEC-04 已关闭（每进程凭据/fork 快照/高危能力位 + 带 uid 的进程 capability 句柄；对象 owner 仍域名）；readdir 16KB 静态表已撤且去全局锁/2048B 上限（SEC-05 闭环）；路径长度策略已拒绝超长，SEC-18 根因未复现

---

> `P0-5` 已于 2026-12-13 按用户决定降为 `P3-11`；当前无开放 P0。

## P1 应用生态门槛

> 2026-12-13 重排：与 M1–M3 重叠的 `P1-1/P1-3/P1-7` 并入 M 线优先做；其余作为 R3 可靠性尾项。



> 2026-12-02 重排：P0 已出口，剩余项执行顺序见 [`P1_ROUTE_2026-12-02.md`](P1_ROUTE_2026-12-02.md)；本表保留状态与原始边界。

| # | 事项 | 源码落点 | 状态 |
|---|------|---------|------|
| P1-1 | syscall 集完善（fork/execve/waitpid/pv/sigaction/kill/mmap/munmap/mprotect/pipe/ioctl/stat/readdir/lseek/chdir/dup/umask/gettimeofday/socket 全套/epoll/futex/clock_gettime/...） | `syscall64_full.c`（dispatch 表 100+ 项，号表见 `specs/SYSCALL_ABI.md` 源码生成） | ⚠️ **主体完成，非全部**（2026-12-13 复核，117 项已注册 = 78 语义 + 36 外部 + 3 ENOSYS）：pipe/waitpid/ioctl/sigaction/kill/futex/clock_gettime 已有实现；**`epoll_create`/`epoll_ctl`/`epoll_wait`/`eventfd2`/`pselect6` 已由静默桩改为 v1 最小 LT 真实现**（`kernel/arch/x86_64/epoll64.c`/`epoll64.h`；探针 `user/apps/epolltest.c`，真实 QEMU 串口 23 项断言 `[EPOLL] RESULT: PASS`）；P0-4 已补 `dup/dup2/dup3/fcntl/select/creat/ioctl/wait4/readv/clock_nanosleep`；**SYS-01 已把 socket 组接到 `socket64.c` 本机 loopback，`socket_test64` UP/SMP2 `SYS-01: PASS`**；**SYS-04a 已接 `chdir/getcwd`、相对路径、`fcntl` 的 `FD_CLOEXEC/O_NONBLOCK` 与 `dup` 共享 offset，`dup_test` UP/SMP2 `[DUP] RESULT: PASS`**；`SYS-04b 已接 link/readlink、mlock/madvise、sigprocmask、prlimit64 只读快照、mremap（原地收缩 + MAYMOVE 复制）；vfork/set_robust_list/rseq 仍明确 ENOSYS`。`rt_sigreturn` 已于 P0-4b 接通用户 sigframe；SMP2 同核 `wait4` 已于 P0-4b 收口（BSP 直切 + AP 迁移/轮询，`SYS-03` 关闭），v24 单次全量 `GATE64: PASS`。限制见 `specs/SYSCALL_ABI.md`；`sys_sleep` 为忙等（`syscall64_full.c`，计数空转非 hlt 让出） |
| P1-2 | ELF64 装载 + Linux 兼容层 | `elf64.c` + `syscall64_full.c linux_map[350]` | ✅ **基本完成**：PIE/ET_DYN 装载已跑通（装载偏置 + RELATIVE + SysV 初始栈 + auxv AT_PHDR/AT_ENTRY/AT_PHENT）；**PT_INTERP 交由 P1-7 处理**（内核加载解释器、ET_DYN 的 RELATIVE 交给用户态 ld.so）；IRELATIVE 由内核调用 resolver 写回 GOT；**glibc static-PIE 已端到端跑通并正常 exit_group 退出**（入口 GPR 按 Linux ABI 清零，SEC-10/SEC-13）；ABI 判定按进程 `env_type`（ENV_NATIVE / ENV_LINUX_COMPAT），`.note.ABI-tag` 通道已修复 |
| P1-3 | TLS/HTTPS 网络加密 | `kernel/net/tls12_client.c` + `kernel/arch/x86_64/net64_http.c` + `kernel/crypto/` | ✅ **TLS1.2 客户端 + HTTPS GET 路由已入库**：`tls12_client.c` 支持真实 ClientHello/ServerHello、证书链/SAN/信任锚校验、RSA PKCS#1 v1.5 密钥交换、双向 Finished、AES-128-GCM 记录层，仅支持 `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`；`net64_http.c` 已解析 `https://`（默认 443）并调用 TLS 客户端。2026-12-02 在 QEMU e1000 + slirp 中对 `openssl s_server` 完成完整握手，再经 HTTP 路由解出 `[HTTP-E2E] status=200 bytes=1690`；shell `https` 返回 `HTTP 200, 1644 bytes`；全量 `GATE64: PASS`。证据 `docs/status/evidence-p1-https-2026-12-02/`。边界：默认空编译期锚（可用 `/cfg/tls-ca.der` 单张 DER CA 运行期补齐，2026-12-08 已验证）、TLS1.2 RSA-GCM-only、HTTPS POST 未支持，TLS1.3/ECDSA/ChaCha20/会话恢复/ALPN 未做 |
| P1-4 | swap / 内存压力闭环（进程级换出） | `swap64.c` + `memory_pressure.c` + `vmm64.c` | ✅ **闭环（2026-12-05，`b062f28`）**：压力等级 1/2 在缓存回收后按 16/64 页上限换出当前用户页；`MADV_PAGEOUT` 与压力 tick 共用带 `swapped/failed/slot_full/skipped/next` 的 stats 扫描；扫描窗口收在 `0x64000000..0x70000000`，槽满锁存并早返回；`sysinfo`/`meminfo` 暴露 fail/slotfull/skipped/level/cursor。`swap_test` 43 项覆盖 512 槽满；30 分钟自然压力（父子各 460MB）free 27–29MB、level2、512 页换出/换入、117744 页完整 PASS。证据 `docs/status/evidence-p1-4-swap-tail-2026-12-05/`，首轮 `evidence-p1-4-swap-2026-12-05/`。✅ `gate64` shell SMP2 `fork_sig_test` 回归已由 SEC-02 修复（2026-12-05）：标准 `0x40000000` 链接下完整 `GATE64: PASS`，证据 `docs/status/evidence-sec02-gate64-2026-12-05/` |
| P1-5 | /cfg /data 挂载策略与文件级读写实机验证 | `ext2_64.c`（mount slot 1/2） | ✅ 2026-12-05 三分区目标盘首次自动 mkfs + 挂载 + 文件读写 + 重启保留 + host e2fsck clean；`bash tools/gate_p15.sh`，证据 `docs/status/evidence-p15-cfg-data-2026-12-05/`；安装器路径与 OPEN-08 余项另记 |
| P1-6 | 桌面 P1 增强（窗口布局规范化、令牌化、图标字体、壁纸 Crossfade、主题取色） | `desktop64.c` + `kernel/shared/desktop/hpdesk.c` + `gfx64.c` | ⚠️ **部分（2026-12-04）**：窗口布局/全屏规范已落地，执行路线见 [`WINDOW_LAYOUT_ROADMAP_2026-12-03.md`](WINDOW_LAYOUT_ROADMAP_2026-12-03.md)；L1–L7 已完成，Settings/Files/Task Manager/Editor/Device/Disk/Log/Image/Viewer 已完成窗口布局迁移，Terminal/Image/Viewer 已完成全屏取证；`hs_win_k` 全库 0 处，612 单元格布局矩阵与 `[7/8]` 门禁已接入。壁纸 Crossfade 已完成（`9e847f5`）；图标字体已在 Files 使用 Nerd Font 码点，剩余全桌面图标覆盖与主题令牌收口。`hepushell.c` 不存在，旧路径作废 |
| P1-7 | 动态链接器 ld-linux.so.2 + DT_NEEDED 共享库 | `elf64.c` + `user_process.c` + `syscall64_full.c` | ✅ **DYN-04 已关闭（2026-12-02）**：根因 `sys_openat` 误调用户侧 `sys_open` 导致嵌套 syscall 二次 `swapgs`；改走 `fs_do_open` 后 `/bin/glibchello.elf` 在 64 位 QEMU 连续 3 次输出 `Hello, World!` 且退出码 0，`gui_test.py --scenario dyn` PASS，`GATE64: PASS`；证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`。边界：只覆盖 glibc 基础路径，TLS/复杂 DT_NEEDED/多库依赖未逐项验收 |

> **依赖说明**：
> - P1-2 动态链接器复用 `elf64_load`（已加固，边界检查见 AUDIT_64BIT 漏洞 D）
> - P1-3 已完成 TLS1.2 RSA-GCM 与 `net64_http` HTTPS GET 接线；公共 CA 信任、TLS1.3/ECDHE 仍是后续边界，不再回退到“HTTPS 路由未接”
> - P1-4 swap 闭环在 ext2 文件后端（`/rootfs/swap.hepu`）已验证槽读写一致；内存压力触发路径已于 2026-12-05 接通，确定性证据见 `docs/status/evidence-p1-4-swap-2026-12-05/`
> - P1-7 共享库支持是 glibc 动态程序的前置条件；DYN-04 已恢复 glibc 基础端到端 `Hello, World!`，TLS/复杂 DT_NEEDED/多库依赖仍需逐个补齐；Qt6/FFmpeg 等更多 `.so` 场景未验

---

## P2 成熟度

> 2026-12-13 重排：本段排到 R4；与 M5 重叠的 Browser/应用项先做，其余不抢主力系统资源。



| # | 事项 | 源码落点 | 状态 |
|---|------|---------|------|
| P2-1 | 三区制：重装保留 /cfg、默认装 /data 的软件安装器 | `install64.c` | ✅ **基础闭环（M67 `85c1384`）**：重装同布局且目标 P2 仍是 ext2 时跳过格式化，保留 `/cfg`；安装器默认创建 P2/P3，启动挂载 `/cfg` `/data`。边界：布局变化时不能安全保留，会重新格式化 P2 |
| P2-2 | 大文件 IO 性能（统一块缓存落地全部驱动） | `blk_cache64.c` | ✅ **已完成（基础）**：块缓存已挂 storage_hal 层，全部存储驱动经统一缓存；写穿路径 `blk_cache_invalidate` 已提供 |
| P2-3 | 任务管理器完善 | `taskmgr64.c`（352 行） | ⚠️ **部分**：真实进程列表/CPU/MEM/KHEAP/块缓存/网络速率曲线已接线；结束任务已完成（`afb650b`，行选择 + End Task 二次确认 + 用户进程合入）；仍缺进程中断、完整网络速率面板 |
| P2-4 | 文件管理器完善 | `filemgr64.c`（278 行） | ⚠️ **部分**：列表/网格两视图 + 右键菜单 + 搜索过滤 + USB 挂载/卸载已接线；F9 粘贴已完成（`2ad0538`）；仍缺共享、图标预览、完整右键菜单 |
| P2-5 | 系统设置完善 | `syssettings64.c` | ⚠️ **部分**：语言切换 + 驱动管理 + 通知位置 + 注册表/文件关联管理行已接线；Settings 单实例与显示页已收口（M68/M70）；仍缺权限控制、软件管理面板、文件关联完整编辑器 |
| P2-6 | 多语言与系统语言切换 | `l10n64.c`（103 行） | ⚠️ **部分**：中英字符串表 + 语言切换接线；接入面窄（只有 hepushell 部分组件用） |
| P2-7 | Dock 占位应用落地（Calculator → Notes → About） | `hs_apps.c` / `notes64.c` / `desktop64.c` Dock 启动请求（`desktop64.c:353`） | ⚠️ **部分**：Calculator、Notes、About 已从占位改为真实应用（`2ad0538`），Notes 支持 Save/Clear 并落盘 `/notes.txt`；Editor 有窗口实现；Browser 仍占位/待核实。Dock 到 GUI 的完整接线只按这三个应用现有证据覆盖 |

---

## P3 远期

> 2026-12-13 重排：本段排到 R5，默认冻结；与 M1/M5 重叠的兼容层子项并入 M 线。



| # | 事项 | 源码落点 | 状态 |
|---|------|---------|------|
| P3-1 | 兼容层：Linux/Windows/Android/Apple 软件与驱动 | `kernel/shared/compat/` | ❌ **规划中**：Linux 兼容层按进程 env_type 判定已做；Windows 兼容层只有 `gen_winhello.py` 生成器（无加载器）；Mach-O 有 `gen_macho.py` 生成器（无加载器） |
| P3-2 | GPS 定位 + 天气联网显示 | `gps64.c`（已编入 Makefile）；天气取数路径在 `hpdesk.c` | ⚠️ **部分**：gps64.c 存在但无任何网络调用（源码 grep 无 tcp/http/recv/send）；**天气取数已打通**（BUG-59，commit `308e72b`，换国内源 + 解析适配 + 失败重试），但仍走明文 HTTP、无 TLS（P1-3） |
| P3-3 | 驱动在线下载（联网后自动匹配安装） | `kmod64.c`（已编入 Makefile） | ❌ **规划中**：kmod64.c 存在但无 HTTP 下载路径；依赖 P1-3 TLS 签名校验 |
| P3-4 | Rust 用户态服务 | `user/rust/` 目录 | ❌ **未接入构建**：15+ crate 存在但 `user/Makefile` 无 cargo 目标、`make_single_img64.sh` 不打包 Rust 产物；`hello-rust.elf` 是历史产物 |
| P3-5 | 安全审计闭环（crypto/security 模块扩到 AES/SHA/RSA/TLS） | `kernel/crypto/` + `kernel/net/tls12_client.c` | ⚠️ **部分**：AES-GCM/SHA-256/RSA/X.509 已编入；TLS1.2 握手 + `net64_http` HTTPS GET 已有仓库内证据（`docs/status/evidence-p1-https-2026-12-02/`）；TLS 仅单一 RSA-GCM 套件、编译期空锚（可运行期 `/cfg/tls-ca.der` 补一张 CA），安全审计仍需覆盖新 TLS/HTTP 路径 |
| P3-6 | VFS 抽象层 | 64 位：`kernel/arch/x86_64/vfs64.*`；32 位遗留 `kernel/fs/vfs.c` | 🚧 **进行中（常规文件/目录路径已走 VFS，ioctl/mmap 与多 FS 后端待续）**：vfs64 node/ops/mount/路径解析 + ext2 后端 + 只读伪设备后端已落地；read/write/pread/stat/open/readdir/getdents/unlink/mkdir/rmdir 经 VFS 路由（未命中回退 ext2 直调）；ioctl/mmap/页缓存、getdents fd→路径映射、ext4/exFAT/NTFS 后端为 deferred；详见 `docs/design/VFS64.md` |
| P3-7 | NVMe / virtio-gpu 驱动 | NVMe：`kernel/drivers/nvme.c`（32 位遗留）；virtio-gpu 无源码 | ❌ **不在 64 位 Makefile**：64 位树无 `nvme64.c`/virtio-gpu 驱动 |
| P3-8 | Secure Boot 签名验证 | 引导器待建 | ❌ **源码不存在** |
| P3-9 | IPC 原语（信号量/共享内存/消息队列/互斥锁） | `kernel/ipc/ipc_sem.c`/`ipc_mutex.c`/`ipc_fifo.c`（32 位遗留） | ❌ **64 位未实现**：64 位 syscall 表无 shmget/semget/msgget；V0.54 阶段不走微内核路线 |
| P3-10 | IPv6 网络栈 | `net64_ipv6.c` / `net64_udp6.c` / `net64_tcp.c` / `socket64.c` | ✅ **基本栈（2026-12-18）**：0x86DD、ICMPv6/NDP(NS/NA/RS/RA/Echo)、SLAAC、UDPv6、TCPv6、双栈 socket；双 QEMU e1000 与 RA 注入实测 PASS；DHCPv6/DAD/MLDv2/Redirect/完整分片为明确边界，见 `docs/status/NET64_STACK_2026-12-18.md` |
| P3-11 | 蓝牙输入栈（原 P0-5；USB BT 适配器 HCI/L2CAP/HID-over-GATT） | `kernel/arch/x86_64/usb64_bt.c`（待建） | ❌ **未开始（2026-12-13 从 P0-5 降为 P3 远期）**：2.4G HID 已支持；蓝牙鼠标/键盘需要 HCI/L2CAP/HID-over-GATT，当前 0.69.x 发布门禁不包含。需要 USB BT 适配器、fuzz 与签名校验，等硬件/需求明确后再排期 |

---

## 已完成（里程碑索引，完整记录见 VERSIONING.md）

以下事项在 `kernel/arch/x86_64/Makefile` 中确认为已编入的源码：

### 内核基础
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| x86_64 长模式启动 | v0.10.6 | `multiboot_entry.S` + `entry_64.S` |
| 用户态 syscall 链路打通（栈布局三 offset 修复） | v0.13.43 | `entry_64.S` + `syscall64_full.c` |
| ELF64 加载器 + 边界检查 | v0.13.43~v0.13.68 | `elf64.c` |
| 每进程私有 PML4 地址空间隔离（默认开启） | v0.14 | `user_aspace64.c` |
| 高半区直接映射 / RAM>1GB 支持 | v0.15 | `vmm64.c` |
| COW 缺页框架（fork 已接入；clone 改为 ENOSYS，SEC-02 部分） | v0.15~v0.18 | `vmm64.c:432-457` + `swap64.c`；clone 共享父页表 `syscall64_full.c:931` |
| SMEP + SMAP + brk 分页 NX/W^X | v0.16~v0.18 | `irq64_simple.c` + `vmm64.c` |
| 用户指针逐页校验 + ring3 异常只终止自身 | v0.13.68 | `user_access64.c` + `lib64.c` |

### 文件系统与存储
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| ext2 文件系统完整实现 | v0.13+ | `ext2_64.c` + `ext2_algo.c` |
| 统一块缓存层（LRU 256 槽 × 512B） | v0.13.58 | `blk_cache64.c` |
| swap 页换出/换入原语 | v0.13.59 | `swap64.c` |
| MBR 分区解析 + 三区制挂载 | v0.13.51 | `partition64.c` + `ext2_64_mount_slot` |
| 根分区自动扩展到全分区 | v0.13.54 | `ext2_64_expand_to_partition` |
| 内核版 mkfs + 开机自动格式化 P2/P3 | v0.13.56 | `ext2_64_mkfs` |
| AHCI SATA 驱动接入存储 HAL | v0.13.63 | `ahci64.c` |
| ext2 fsck | v0.13+ | `ext2_fsck64.c` |

### 网络协议栈
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| RTL8139 + e1000 双网卡驱动 | v0.13+ | `rtl8139_64.c` + `e1000_64.c` |
| ARP / IPv4 / ICMP / UDP / TCP | v0.13+ | `net64_*.c` |
| DHCP 自动联网（桌面主循环 poll） | v0.13.65 | `net64_dhcp.c` |
| DNS 解析 | v0.13.65 | `net64_dns.c` |
| HTTP/1.1 客户端（GET/POST/HEAD/302/chunked） | 2026-12-18 | `net64_http.c`；证据 `evidence-net64-stack-2026-12-18/` |
| IPv6 / ICMPv6 / NDP / SLAAC / UDPv6 / TCPv6 | 2026-12-18 | `net64_ipv6.c` / `net64_udp6.c` / `net64_tcp.c`；双 QEMU e1000 线路 UDPv6/TCPv6 + RA SLAAC 实测 PASS；边界见 `NET64_STACK_2026-12-18.md` |
| TCP 重传定时器接线 | v0.54.6 | `net64_tcp.c`，v4/v6 共享表，由 PIT 统一驱动 |
| Socket API（BSD 兼容） | 2026-12-18 | `socket64.c`；64 位 syscall 接 AF_INET/AF_INET6 UDP/TCP，loopback 与双机 e1000 线路均实测 PASS；边界见状态文档 |

### 输入 / USB
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| PS/2 键盘 + IRQ1 + 0xF4 开扫描 | v0.54.6 | `keyboard64.c` |
| PS/2 鼠标 | v0.13+ | `ps2mouse64.c` |
| EHCI（USB 2.0）驱动 | v0.13.64 | `ehci64.c` |
| XHCI（USB 3.0）驱动 + 复合 HID + 多端点 | v0.13.66~v0.13.67 | `xhci64.c` |
| USB BOT Mass Storage + SCSI READ10/WRITE10 | v0.13.35~v0.13.41 | `usb64.c` |
| USB 挂载 + U 盘 ext2 读写 | v0.13.36~v0.13.41 | `usb64.c` + `storage_hal64.c` |

### 图形桌面
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| VBE framebuffer 渲染 | v0.13+ | `gfx64.c` + `vg64.c` |
| TrueType 字体解析 | v0.13+ | `ttf64.c` + `font64.c` |
| CJK 中文字体（GB2312 全汉字集） | v0.13+ | `cjk_font_data.c` |
| Hepu Desktop（hpdesk/desktop64，Quickshell 风格） | v0.13+ | `desktop64.c` + `kernel/shared/desktop/hpdesk.c` |
| 窗口管理 / 托盘 / Dock / 控制中心 / 锁屏 | v0.13+ | `hs_ui.c` + `hpdesk.c`；`window64.c` 仅 init，不是当前窗口实现 |
| 终端（F12 打开，Tab 补全，命令历史） | v0.13+ | `term64.c` |
| 通知系统 | v0.13.33~v0.13.34 | `hpdesk.c` 内嵌 |
| AC'97 音频驱动 | v0.13+ | `ac9764.c` |

### 系统调用
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| fork / execve / exit / waitpid / wait4 | ⚠️ | `syscall64_full.c`：fork/waitpid/wait4 已接；execve 为 **spawn 语义**（新进程，不保持 PID/fd）；SMP2 同核 wait4 已收口（BSP 直切 + AP 迁移/轮询） |
| mmap / munmap / mprotect / stat / readdir / select / creat / dup / fcntl / readv | ✅ | `syscall64_full.c` + `epoll64.c`；select 复用 pselect 核心，creat/ioctl 接 VFS/终端，探针 `user/apps/{dup,select}_test.c` |
| pipe / ioctl / kill / sigaction | ✅ | `syscall64_full.c`：ioctl 支持 TIOCGWINSZ/FIONREAD，其余 ENOSYS |
| socketpair / socket / connect / accept / bind / listen / sendto / recvfrom | ✅ loopback + e1000 线路已验收 | `socket64.c` 接 64 位 syscall（AF_INET/AF_INET6，UDP/TCP）；`socket_test64` `SYS-01: PASS`，`net6_test64` UDPv6/TCPv6 loopback PASS，双 QEMU e1000 UDPv6/TCPv6 线路 PASS（`docs/status/evidence-net64-stack-2026-12-18/`）；`shutdown/setsockopt/getsockopt` 未独立验收 |
| futex / clock_gettime / clock_nanosleep / epoll/eventfd2/pselect6 v1 LT 真实现 | ✅ | `epoll64.c`、`syscall64_full.c`；探针 `epolltest.c`、`time_test.c`；time 为 Unix epoch，nanosleep 真睡 |
| Linux 兼容翻译表（350 项，按进程 env_type 判定） | v0.33.0 | `syscall64_full.c linux_map[350]` |
| PIE/ET_DYN 装载 + glibc static-PIE 端到端 | v0.33.0 | `elf64.c` + `syscall64_full.c` |
| PT_INTERP 解释器加载（DYN-04 已恢复端到端） | v0.54.x | `user_process.c:1938-2128` + `elf64.c`；DT_NEEDED 交用户态 ld.so；`/bin/glibchello.elf` 3 次 `Hello, World!`，证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/` |

### 构建与工具
| 里程碑 | 版本 | 源码落点 |
|--------|------|---------|
| 消除硬编码 PROJECT_ROOT | v0.18.5 | Makefile / make_single_img64.sh |
| UEFI 引导链（build_esp.py + make_gpt.py） | v0.13.62 | `tools/` |
| 稀疏镜像（256MB→1.5MB 物理占用） | v0.13.55 | `make_single_img64.sh` |
| 安装向导闭环（MBR+mkfs+引导区+内核拷贝） | v0.19.2 | `install64.c` |
| crypto.c（XTEA + XTS）编入 64 位 | v0.19.6 | `kernel/crypto/crypto.c` |

### 多架构移植（arch_port + ARM64 M0–M1d）

> 第二架构线，2026-11-18 按 `kernel/arch/aarch64/` 源码与 HEAD 提交核对。

| 里程碑 | 状态 | 源码落点 / 依据 |
|--------|------|----------------|
| arch_port 抽象层（`arch_ticks` / `arch_console_puts` / `arch_poweroff` 三移植点，刻意避开已被 H-HAL 占用的 `hal_*` 前缀） | ✅ 已落地（commit `3afe24d` 引入移植点、`889b8cb` 第二架构实现） | 声明 `kernel/include/arch_port.h`；实现 `arch/x86_64/arch_port_x86_64.c`（64 位 Makefile:159）、`arch/x86/arch_port_x86_32.c`、`arch/aarch64/arch_port_aarch64.c`（41 行：CNTVCT_EL0 / PL011 @0x09000000 / PSCI SYSTEM_OFF）。注：`arch_port.h:19` 注释仍写 arm64「待建」，与实况不符，待同步 |
| ARM64 M0：UEFI 引导 + GOP 800×600 帧缓冲填色 + PSCI 关机 | ✅ 已通（`b0e1809`） | `arch/aarch64/m0/hepu_m0_a64.c`；PE 包装 `tools/pe_flatten_aarch64.py`；串口证据见 `arch/aarch64/README.md` |
| M1a：自建页表并切 TTBR0_EL1（48 位布局） | ✅（`2b64fd0`） | `arch/aarch64/m1/m1.c` |
| M1b：排除 WXN 假设，锁定 tlbi 后崩溃为真崩溃（非串口静音/非 2MB block 属性错） | 实验结论（`f79826a`） | `m1.c`；结论记录 `arch/aarch64/README.md` M1b 段 |
| M1c：4KB 页（L3）白名单映射 + VBAR 异常向量，tlbi 后存活、QEMU exit=0 | ✅（`54c7bb6`） | `m1.c` |
| M1d-1：GetMemoryMap 驱动全 RAM 混合映射（整 2MB 对齐 L2 block，首尾不齐 L3 4KB 页）+ 远端 RAM 写读回 | ✅（`391e1db`） | `m1.c` |
| M1d-2：GIC 版本判定 + 虚拟定时器 PPI27 中断计数（EOIR 后重 arm） | ✅（`a60ffdb`） | `m1.c` GICD/GICC @0x08000000/0x08010000 |
| M1d-3：ExitBootServices + 描述符静态副本 + 自有 bss 栈切换 | ✅ **已完成**（M1d 三步，2026-11-18 前收口）：ExitBootServices 返回 Status=0；切换 16KB 自有 bss 栈后继续运行；退出 Boot Services 后 GOP `0x58430000` 仍可写（写 `0x00ff00ff` 读回一致）。QEMU `exit=0` | 代码在 `kernel/arch/aarch64/m1/m1.c`；M1d 自检三次全 exit=0（全 RAM 混合映射 244 block+5376 页、GICv2+虚拟定时器 20 次 PPI27、EBS 换栈后 GOP 可写） |
| 复用层接入：`shared/desktop`、`gfx64` 绘制基元接到 GOP 帧缓冲出界面 | ❌ 未开始 | — |

> 边界说明（2026-11-18 更新）：M1d-3 已完成，ARM64 已退出 Boot Services 并切自有 bss 栈；随后 M2/M2D/M2S 已出界面并完成脏区量化（详见 `kernel/arch/aarch64/README.md` 与 `docs/status/PERF_BASELINE_2026-11-18.md`）。32 位根 Makefile 已排除 `arch/aarch64/%` 源文件（0.62.0 批次第 6 项）。

---

## 变更日志

| 日期 | 变更 |
|------|------|
| 2026-12-21 | **S1-1 匿名 VMA + 按需分页第一阶段**：64 位匿名 `mmap`/`brk`/8MB TLS 预留区改为每进程 VMA 登记 + #PF/uaccess 按需分配清零页；`mprotect/mremap/munmap/mlock/fork/swap` 适配；顺带修复 fork 子进程退出前 `child_pml4` 被快照清理清零导致页表/swap 槽泄漏。验证：64 位清洁构建、32 位 KUnit 629 通过、UP/SMP2/desktop 门禁、P1-5 与 QEMU 冒烟全绿。边界：文件映射页缓存、空洞表/VMA 动态化未做。见 `docs/status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md`。 |
| 2026-12-21 | **M5-01 xash3d de_dust 首帧**：修复 getdents64 目录分页（原 64 项截断导致 `models/` 后段模型被 Xash 判为磁盘不存在），`map de_dust` 模型/精灵加载 0 失败并抓到场景首帧；2048MB 通过，1GB 仍 OOM（mmap 逐页预分配）。证据 `docs/status/M5_01_XASH_DE_DUST_2026-12-21.md`。 |
| 2026-12-14 | **M2-02 SDL 1.2 起步（未过）**：i386 SDL 1.2 动态库因 X11/音频依赖版本记录在本内核 ld.so 上失败；静态链 `libSDL.a` 可加载，但 `SDL_VideoInit("fbcon")` 在驱动初始化前 `rip=0` 崩溃。探针 `user/apps/linux_m1/sdlfb.c` 与打包脚本保留，下一步裁后端或补桩库。 |
| 2026-12-14 | **R1/M2 依赖顺序细化**：按“解锁下一个真实程序”排出 10 步（改模式 → 输入 → SDL 完整后端 → 软件 GL → 真 Xorg → GLX → 音频 → 网络 → Steam 依赖 → CS 1.6），标注不可交换顺序、可并行项、改道判据（真 Xorg 两周未通必须重新确认），总预估 8–12 周。 |
| 2026-12-14 | **M2-04a 内核输入节点打通**：`/dev/input/event0`(键盘)/`event1`(鼠标)/`mice` 三节点可用，`EVIOCGNAME`/`EVIOCGBIT(0)` 正确；探针实测 `EV_KEY code=30 (KEY_A)`、`EV_REL code=0 value=40`、`mice 包 0x28 0x28 0xE2`（X+40、Y-30），`[IN] RESULT: PASS`。修两处：鼠标纯轮询导致预桌面 shell 没事件（读设备时自泵）、raw 路径缺 `fcntl`（补 `c_fcntl` + 包装）。取证坑：headless 下 HMP `mouse_move` 无效，必须 QMP `input-send-event`；开机残留 `0x41` 会变幽灵 `KEY_F7`。证据 `docs/status/evidence-m2-04-input/`。 |
| 2026-12-14 | **M2-03 fbdev 运行时改模式打通**：`FBIOPUT_VSCREENINFO` 接 bochs dispi 真切 640×480，screendump 整屏橙、无黑边；退出 `gfx64_fb_mode_restore()` 回 1024×768。顺带修三处：bpp 取错偏移（`want[2]`=`xres_virtual`）、`FB_ACTIVATE_TEST(2)` 被当真切换（SDL 探模式连切到 1600×1200 → 越 3MB LFB 映射 PANIC-0E）、切大模式没补 LFB 页表。证据 `docs/status/evidence-m2-03-mode/`。 |
| 2026-12-14 | **M2-02 SDL 1.2 fbcon 首帧打通**：源码重编 fbcon-only 静态 `libSDL.a`，探针改用 `rawlibc.c` + `fb32_sys.S` 裸 `int 0x80`（不依赖 glibc）；`SDL_VideoInit("fbcon")` / `SDL_SetVideoMode(640,480,32)` / `SDL_FillRect` + `SDL_Flip` 在真实 QEMU 出 640×480 橙色帧。根因是 `fb_fix_screeninfo.line_length` 的 i386 偏移 44 / x86_64 偏移 48 被内核写成 52，SDL 读到 `pitch=0` 只写左上角一像素；同时写 44/48 后整帧落屏。证据 `docs/status/evidence-m2-02-sdlfb/`。 |
| 2026-12-14 | **M2-01 Linux fbdev `/dev/fb0` 打通**：32 位 raw 程序直接走 Linux ABI——`open("/dev/fb0")` → `FBIOGET_VSCREENINFO(0x4600)`/`FBIOGET_FSCREENINFO(0x4602)` → `mmap2(MAP_SHARED)` 映射 LFB → 写像素。QEMU 实测返回 `1024x768 bpp=32 pitch=0x1000 smem=0xfd000000`，`mmap=0x64000000`；screendump 采样上半屏 `(255,0,0)`、下半屏 `(0,255,0)`。mmap 时取前台所有权，内核合成器停止提交。证据 `docs/status/evidence-m2-01-fbdev/`。 |
| 2026-12-14 | **M1-05 阻塞 accept + 32 位号表补齐**：`accept` 改为协作式阻塞（无连接时让出线程，不 `sti;hlt`），socket 探针 SMP2 `unix=PASS tcp=PASS`；i386 `ugetrlimit/clock_gettime/clock_gettime64/getrandom` 映射，`hello32` 复测仍 PASS，仅剩 `statx` 走 ENOSYS 回退。M1 门槛（32 位动态 hello + pthread + dlopen + socket）全部达成。 |
| 2026-12-14 | **M1-06 IA32 兼容层打通**：32 位 i386 glibc 动态 ELF 真实 QEMU 跑通，`hello32` 输出 `Hello, 32-bit Linux! sizeof(long)=4` 并退出 0；`raw32`（无解释器）此前已 PASS。新增 ELF32 加载/兼容 GDT/`user_enter32`/`int 0x80` 门/i386 号表/32 位初始栈。关键坑：加载器预应用 `R_386_RELATIVE` 会被 ld.so 二次加基址（0x60000000→0xC0000000），带解释器的 ELF32 必须只由 ld.so 重定位；`set_thread_area` 写 `KERNEL_GS_BASE` + TLS 描述符补高位 base。 |
| 2026-12-14 | **M1-32 探针落地（未过）**：装 i686 工具链，`hello32.elf` + i386 glibc 运行时进镜像；实测卡在加载器 `class=0x1 → Invalid ELF64`，需整套 IA32 兼容层（ELF32/compat 段/iret/int 0x80/32 位结构体）。 |
| 2026-12-14 | **M1-04 未知 syscall 收口**：未知/未实现统一返 `ENOSYS` + 去重日志，不再假成功；glibc hello、六探针、`GATE64` 全过。 |
| 2026-12-14 | **M1-02 fork 收口**：根因是 COW 后父进程 TLB 仍缓存可写映射，fork 返回后写穿共享页覆盖子进程快照；`_Fork` 的 `ret` 弹出非规范地址 → #GP。修 fork 复制后重载 CR3 + COW `invlpg`，`sys_waitpid` 改 Linux `wait(2)` 状态编码。`fork_test` UP/SMP2 PASS，六探针与 `GATE64` 全过。 |
| 2026-12-14 | **M1 完成五个探针**：pthread/TLS/dlopen/socket/proc 全部真实 QEMU `RESULT: PASS`；socket TCP echo 的根因在探针缺回写、内核侧补内核态 tick 防护；新增最小只读 procfs（`proc64.c`）。内核补 clone3、子线程帧继承、线程退出/FS_BASE、futex 私有标志、`AT_EMPTY_PATH`、socket syscall 面。证据与限制见「2026-12-14 M1 第一轮」小节。 |
| 2026-11-18 | **对齐 0.62.0 实况（A 段事实修正）**：front matter sys_version 0.58.0→0.62.0、updated→2026-11-18；P0-1 安装器标 QEMU 端到端闭环（0.60.7 OPEN-04，`NONBLACK=2073597`），真机双盘仍待验；P0-2 SEC-04 拆分——能力对象模型 + 拒绝审计环已建（`capability.c`/`capability64.c`，`bb5565b`/`95eed32`），uid/凭据主体绑定、per-process 凭据继承、高危闸改走 capability check 仍待解决；SEC-05 readdir 16KB 静态表已撤（0.60.7），残留全局锁串行；P0-3 补 0.60.7 驱动四域（xHCI/AHCI/E1000/HPET）实测闭环；P1-1 桩行号更新到 `syscall64_full.c:1255-1263` 并补 pselect6；P3-2 天气取数打通（BUG-59 `308e72b`）仍无 TLS；P2-7 Notes/Editor 部分落地；里程碑索引新增「多架构移植」小节（arch_port + ARM64 M0–M1d）。逐条依据见 `ROADMAP_AUDIT_2026-11-18.md`。 |
| 2026-11-18 | **B 段：epoll/eventfd2/pselect6 桩改 v1 真实现**：`epoll_create/ctl/wait`、`eventfd2`、`pselect6` 由静默 `return 0` 改为最小 LT 实现（`epoll64.c`/`epoll64.h`，薄壳 `syscall64_full.c:1280-1296`，注册表在 `wrap_close` 回收）；探针 `user/apps/epolltest.c` 真实 QEMU 串口 23 项断言 `[EPOLL] RESULT: PASS`（create fd、pipe ADD/DEL、超时 0、就绪 1、EPOLLIN、eventfd 读写计数/读空 EAGAIN、pselect 位图）。v1 限制：仅 LT，EPOLLET→EINVAL，EFD_SEMAPHORE→EINVAL，EPOLLOUT 未分类，eventfd 读空 EAGAIN 不阻塞，pselect 仅读位图，注册表未按进程隔离；语义与接入点见 `specs/SYSCALL_ABI.md` 末尾手写小节。动态 glibchello 在 HEAD 基线与本内核上均复现 vector=0x8 PANIC（rip=0x1001C5），属既有 dyn 兼容问题、非本次改动引入；32 位 `regress32.sh` 在当前 HEAD 基线即链接失败（`hpdesk.c` 引用 `auth64_user_name/auth64_current_role/rtc64_get_timestamp`，定义方 `arch/x86_64/auth64.c`/`rtc64.c` 被 32 位 filter-out，引入提交 `3f0edb1`）；已 stash 本次改动复测基线同样失败，非 epoll 改动引入，属 32 位/桌面负责人待修。 |
| 2026-11-11 | **跨文档对齐 OPEN_BUGS 台账**：P0-2 去掉"阶段 1+2 全部完成"口径，隔离主路径（SEC-01）标已完成并附 `Makefile:205`/`user_aspace64.c:76-77` 证据；fork/clone 地址空间复制/COW 降级为 SEC-02 部分（`vmm64.c:432-457`、`syscall64_full.c:931`）；补列 SEC-04/05/07/18 待解决项。P0-3：sendkey 标 QEMU 端到端已验证（PS/2 + USB HID 两链路），真机待验；控制器口径更正为先探 UHCI、无则 EHCI/XHCI 回退；USB 写路径待真机。里程碑索引：fork COW 改部分、epoll/eventfd2 标桩、PT_INTERP 改"解释器已落地"。 |
| 2026-11-01 | **全面修订至 0.54.6 实况**：sys_version 从 0.33.1 → 0.54.6；P1-1 状态从 "⏳ pipe/signal/waitpid/ioctl（卡 SEC-03 fork）" 改为 "✅ 已完成"（dispatch 表逐行核对）；P0-2 安全地基明确阶段 1+2 全部完成；新增 P1-3 TLS/HTTPS 明确标注 crypto.c 只有 XTEA；新增 P1-4 swap 闭环状态从"进行中"细化为"框架已有但未闭环"；修正 over 10 处版本描述与 Makefile 实况对齐；新增"已完成"里程碑索引（6 大类） |
| 原版本 | 初始版本（v0.33.1 口径，update 字段错误写 2026-11-05） |

---

*文档结束 · 事实源：kernel/arch/x86_64/Makefile · syscall64_full.c dispatch 表*

## 2026-12-24 深夜 C2 开放项同步
- `OPEN-C2-09`（P1，开放）：`OPEN-BOOT-IF-01` 已闭环；AP 启动 double fault（GS 上下文）已修；`lp2_fix5/6/7/8/9` 表明 32 位 uthread 私有 kstack 仍存在跨核覆盖，长跑 G3 尚不能 PASS。先继续定位并修 kstack 双跑/切换窗口，再做完整 SMP2 G3 回归，不提前关闭。

## 2026-12-24 深夜 C2-09 根因修复同步
- `OPEN-C2-09`（P1，根因已修、待完整 G3 关闭）：定位为 timer IRQ 尾部仍在本地非主 uthread kstack 上调用 `process64_schedule()`，进程上下文被保存进 worker kstack 后遭复用覆盖；`uthread_local_worker_active()` 改为按真实 RSP 是否位于非主 uthread 64KB kstack 判定，新内核 `1804ff1f...` 两轮 SMP2 G3（fix14/fix15）0 PANIC/0 STACK SMASH 并稳定到达 `de_dust` 选队界面。
- 当前阻断：两轮均停在选队键盘 2/5 输入，命中既有 `OPEN-C2-08` 输入丢失；下一步优先查 SMP2 下 Xorg 输入线程/事件派发饿死，修通后跑完整 G3（选队→生成 HUD→鼠标→键盘槽3→F10 回桌面）再关闭 `OPEN-C2-09/08`。

## 2026-12-24 深夜 C2-08 修复与 C2-09 关闭
- 取消 `uthread_mark_epoll_user()` 的 `no_remote=1` 止血标记，让 Xorg 64 位事件线程 `0x3EA` 恢复远程调度（修复 SMP2 下 xash worker 占满 AP 时 Xorg 输入事件线程饿死、选队 2/5 按键丢失）。
- 新内核 `ee6fce26...` 的 SMP2 G3 `lp2_fix16` 全链路 **PASS**（683.1s）：选队→生成 HUD→鼠标→键盘槽3→F10 回桌面→桌面输入恢复，0 PANIC/0 STACK SMASH，`0x3EA` 远程 dispatch 154 次、40 帧。`OPEN-C2-08`、`OPEN-C2-09` 关闭；证据 `docs/status/evidence-c2-open-c2-08-2026-12-24/fix16-g3-pass/`。

## 2026-12-24 深夜 OPEN-C2-10 性能债关闭同步
- `OPEN-C2-10`（P2）关闭：根因是 `smp_timer_tick()` 在 AP 上每个 1kHz LAPIC tick 都无条件调 `process64_schedule()`，没有消费 `process64_tick()` 的时间片，导致 `ctx_sw` 与 AP tick 1:1。修复为 `process64_ap_tick_charge(cpu)` 在 uthread guard 之前每 tick 扣时间片并用 sticky 到期标志，guard 放行后才调度；迭代中进一步修复了 64 位和 32 位 futex/sleep/sem 阻塞等待循环未归还 deferred `stack_busy` 导致兄弟线程被跳过/整核饿死（在暂停/等待点补 `ut_flush_unbusy_locked(c)`），`[UTDUMP]` 增补 `sb=`。
- 最终内核 `4011d17f5d078c5c3866b518388969aa303f0d7f50f1e7ce32d1c4ae76fcd56e` / Stage2 `30e3ea55...`，SMP2 G3 `lp2_fix24` 完整 **PASS** 422.5s：`ctx_sw=65484`（fix16 为 305065，-78.5%）、AP ticks 302590→200642、map_load 528.0→290.8s（-44.9%）、总时长 683.3→422.5s（-38.2%）、gameplay 82.3s、50 帧、`0x3EA` dispatch 124 次，全链路 0 PANIC/0 STACK SMASH/rc=0；连续第二轮 `lp2_fix25` 同内核完整 PASS 410.2s（`ctx_sw=66510`、map_load 280.7s、gameplay 82.3s、vCPU0/1=35.5/84.9）。证据 `docs/status/evidence-c2-open-c2-10-2026-12-24/fix24-g3-pass/`、`fix25-g3-pass/`（中间 `fix22-g3-pass/` 与失败现场 `fix21-futex-stack-busy-deadlock/`、`fix23-compat32-futex-stack-busy-deadlock/`）。
- `lp2_fix26` 第三轮完整 PASS 413.5s（`ctx_sw=62000`、`ticks0=416984`、`ticks1=189053`、map_load 278.7s、gameplay 82.2s、vCPU0/1=38.9/84.0，0 PANIC/STACK SMASH、全项输入与退出恢复通过），证据 `docs/status/evidence-c2-open-c2-10-2026-12-24/fix26-g3-pass/`。
- 优先级同步：最终内核 `4011d17f...` 连续 3 轮完整 SMP2 G3 PASS，`OPEN-C2-07`、`OPEN-C2-08/09`、`OPEN-C2-10` 均关闭；C2 性能与启动稳定性主线收口，下一优先级进入 C3 音频 OSS（`/dev/dsp`、AC97 流式播放、SDL `dsp` 后端、非静音 QEMU 验收）。

## 2026-12-24 C3 音频 OSS 收口同步
- C3 内核与探针验收完成：最终内核 `6564ca65...` / Stage2 `30e3ea55...` 上，64 位 `tone_probe` PASS；32 位 SDL1.2 `dsp` 两轮 PASS（有效区段 440Hz 三角波逐样本 0 mismatch）；32 位 SDL2 `dsp` PASS；QEMU WAV 抓取 `L==R` 非静音；无 AC97 负向返回 `No available audio device`/rc=3。最终内核 SMP2 G3 `g3_c3` 完整 PASS 426.4s（0 PANIC/0 STACK SMASH，选队/HUD/鼠标/键盘槽3/F10 回桌面/桌面输入恢复全过）。证据 `docs/status/evidence-c3-audio-2026-12-24/`，状态 `docs/status/C3_AUDIO_OSS_2026-12-24.md`。
- 遗留：系统默认根 fs 的 SDL1.2 库仍为 `--disable-audio` 构建，后续按 `OPEN-C3-01`（P2）做 OSS-enabled 共享库发布与回归；不阻塞进入下一优先级 C4（文件 mmap 共享/页缓存）。

## 2026-12-24 C4 文件 mmap 共享/页缓存收口同步
- C4 主体验收完成：最终内核 `d84fd1d2425e4b11f0ff3644cb6a273594cd00c73a7b9c8684a8673f76fefa9f` / Stage2 `30e3ea55...`，`c4_probe` T0–T8 PASS（`MAP_PRIVATE` 隔离、`MAP_SHARED` 页缓存、fork 跨进程一致、`msync`/`munmap` 写回、240MB 懒映射、5×240MB 累计 1.2GB map/unmap）；`mmstat` 采样 `vma avg_x10=2245`、`pcache full=0`。证据 `docs/status/evidence-c4-mmap-2026-12-24/serial_c4_probe.log`、`serial_probe_mmstat.log`。
- 排查修复 Xorg `pipe2(O_NONBLOCK|O_CLOEXEC)` 标志未生效导致 `read` 空管道卡在 `hlt`：`sys_pipe_ex` 落 `O_NONBLOCK`/`O_CLOEXEC`，`sys_read` 空管道非阻塞返回 `-EAGAIN`；G3 `xorg ready +23.1s`，xkbcomp 正常 exec。
- 最终内核 SMP2 G3 `g3_c4` 完整 PASS 442.1s（桌面 6.6s、launcher 15.1s、选队 335.2s、HUD 365.8s luma=128.9、鼠标 diff=657351、键盘槽3 diff=27584、F10 回桌面 433.7s、桌面恢复/输入 diff=141932，0 PANIC/#PF/#GP，xash rc=0）；证据 `docs/status/evidence-c4-mmap-2026-12-24/g3_c4/`，状态 `docs/status/C4_MMAP_PAGECACHE_2026-12-24.md`。
- 边界同步：`OPEN-C4-01`（P1 单次 1GB mmap ENOMEM/VA 窗口）、`OPEN-C4-02`（P2 匿名 MAP_SHARED）、`OPEN-C4-03`（P2 文件 mremap 退化）、`OPEN-C4-04`（P2 页缓存固定 32MB 无淘汰/脏位）、`OPEN-C4-05`（P1 write/ftruncate 与共享页缓存缺双向一致性）、`OPEN-C4-06`（P2 VMA 线性查表热点）已登记 `OPEN_BUGS.md`；不阻塞进入 C5 32 位版本归属定位，但 `OPEN-C4-01/05` 需在后续能力收口中优先处理。
