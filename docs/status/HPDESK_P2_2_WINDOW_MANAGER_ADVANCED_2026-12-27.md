---
title: P2-2 窗口管理高级版（32 窗口/9 工作区/六布局与规则）与滚轮输入 ABI
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P2-2：窗口管理高级版（S2e-2）与鼠标滚轮 ABI（`OPEN-DESK-WHEEL-01`）

> 范围：对照 hpdesk 窗口管理与滚轮交互，完成 ring3 `desk_shell` 的 32 窗口上限、9 工作区、TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS 六布局与窗口规则、F9 切 Columns↔Tile、F10 Columns 焦点列循环、Columns 横向滚动、`Win+D` 显示桌面/恢复、`Ctrl+W` 关闭焦点窗；同时扩展 64 位 `SYS_INPUT_POLL` 鼠标事件携带 signed 滚轮增量（20 字节结构不变），并把滚轮接入桌面侧栏/启动器/Columns 顶栏滚动与 Files/Terminal/Tasks/Settings 应用。
> 结论：**P2-2 与 `OPEN-DESK-WHEEL-01` 已实现、最终 clean 构建、双门禁与 QEMU SMP2 实测完成**；`OPEN-DESK-WHEEL-01` 关闭。32 窗口/9 工作区/六布局/规则/F10/Win+D/Ctrl+W 与侧栏/启动器/Settings/Files 树·列表·查看器/Terminal/Tasks 滚轮均有串口与截图证据。容量与验证边界见 §6，不阻塞下一执行起点 **P2-3 `OPEN-DESK-SHELL-02`**。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `kernel/include/input_uapi.h` | 20 字节 `input_uapi_event_t` 布局不变；明确 64 位 `SYS_INPUT_POLL` 鼠标事件 `code` 为 signed 滚轮增量（正=上滚、负=下滚），32 位遗留接口恒 0；`buttons` 语义不变。 |
| `user/libhepu/include/hepu/input.h` | 用户态同步滚轮注释/口径，不增字段。 |
| `kernel/arch/x86_64/sys_input64.c` | 鼠标事件读取 `usb64_tablet_get_wheel()` → `usb64_mouse_get_wheel()` → 非 xHCI 时 `mouse64_get_wheel()`；即使 x/y/buttons 未变但 wheel≠0 也上报；先键盘后鼠标，避免按键时吞滚轮。 |
| `kernel/include/hepu_task.h` | `HEPU_TASK_MAX` 24→48，覆盖 `MAX_USER_PROCS=44` + 服务/启动余量；修复 `desk_shell` 用 `SYS_TASK_SNAPSHOT` 判活时第 25+ 窗口被误剪。 |
| `kernel/arch/x86_64/user_process.c` | `MAX_USER_PROCS` 24→44（32 窗口应用进程 + 桌面/服务/启动器 12 槽）。 |
| `kernel/arch/x86_64/syscall64_full.c` | `MAX_FD_TABLES` 25→45（44 进程 + 无槽回退）；`FORK_SNAP_SLOTS` 32→64（覆盖 `PROCESS64_MAX_SLOTS=64`），修复第 33 个用户进程 fork `bad child slot`。 |
| `kernel/arch/x86_64/fs_mm_sys.c` | `MM_VMA_PROC_SLOTS` 24→44，与 `MAX_USER_PROCS` 对齐。 |
| `kernel/arch/x86_64/seccomp64.c` | `SECCOMP_SLOTS` 25→45（44 进程 + 内核上下文）。 |
| `kernel/arch/x86_64/shm64.c` | `SHM64_MAX_SEGS` 24→44（32 窗口 + 桌面/服务/余量；44×2048×8=704 KiB 页表仍在内核 BSS 预算内）。 |
| `kernel/arch/x86_64/ipc64.c` | `IPC64_MAX_QUEUES` 24→44（每窗应用邮箱 + 服务余量）。 |
| `user/apps/desk_shell/desk_shell.c` | 9465 行（+788/-98 量级）：`MAX_WINS 32`、`NUM_WS 9`、`MAX_WIN_RULES 8`；六布局与默认 `FLOATING`、窗口规则、F9/F10、Columns 顶栏滚轮、`Win+D`、`Ctrl+W`、顶栏 9 工作区点可点击、启动器滚轮同步选中、侧栏/Columns/应用滚轮路由。 |
| `user/apps/k2apps/files_gui.c` | 列表、目录树、缩略图/查看器滚轮滚动。 |
| `user/apps/k2apps/settings_gui.c` | 200% compact/System 浮层内容滚轮滚动。 |
| `user/apps/k2apps/terminal_gui.c` | 终端回滚区滚轮滚动。 |
| `user/apps/k2apps/tasks_gui.c` | Processes/Devices 列表滚轮滚动与夹紧。 |

## 2. 窗口管理高级版（S2e-2）

- **32 窗口上限（`MAX_WINS=32`）**：`desk_shell` 窗口表扩到 32，配合内核 44 用户进程/44 VMA/44 SHM/44 IPC/45 seccomp/45 fd 表/64 fork 快照/48 task 快照。实测 `multi.img`（`winmulti` 夹具 fork 33 个子进程）32 个窗口全部 `CONNECT` 成功；第 33 个日志 `reject CONNECT pid=39 reason=window-table-full max=32 n=32`，无 `window owner gone ... (pruned)` 误剪，截图 `19-32windows.png` 可见 32 层叠窗与 32 个任务条 chip。修复前曾在第 25 窗因 `HEPU_TASK_MAX=24` 被误剪、第 33 进程 fork 因 `FORK_SNAP_SLOTS=32` 报 `bad child slot`，见 §5。
- **9 工作区（`NUM_WS=9`）**：每工作区独立保存布局、Columns 横向 scroll、show-desktop 标志、焦点窗口与窗口集合；任务条按当前区过滤，空区无任务条。入口全部实测：`Ctrl+1..9`、`Ctrl+Tab`/`Ctrl+Shift+Tab`、`Ctrl+Alt+↑↓`、顶栏左侧 9 个工作区点（新增 `hit_topbar_ws()`，点击日志 `topbar workspace dot clicked slot=3` → `workspace switch from=0 to=3`）、底部 9 胶囊（`hit_ws_dot()`）、右上系统卡 `WS 1..9`（`hit_widget_ws()`）。`ws.py` 实测：ws0 Files → `Ctrl+2` ws1 空区 → `F12` 开 Terminal → `Ctrl+9` ws8 空区 → `Ctrl+E` 开 Editor → `Ctrl+Tab` 回 ws0 显示 Files → `Ctrl+Shift+Tab` 回 ws8 显示 Editor → 点顶栏 dot slot3 到 ws3 空区 → 点底部胶囊 slot1 回 ws1 显示 Terminal → 侧栏打开后点右上 `WS 5` 切 ws4。
- **六布局与窗口规则**：枚举 `LAYOUT_TILE=0 / LAYOUT_FLOATING=1 / LAYOUT_TAB=2 / LAYOUT_SINGLE=3 / LAYOUT_BSP=4 / LAYOUT_COLUMNS=5`；启动默认每区 `FLOATING`（保持此前自由浮窗几何）。`init_window_rules()` 默认 3 条规则：`TERMINAL=tile`、`FILES=tile`、`SETTINGS=floating`（`ws=-1` 通配全部工作区；`floating=1` 的窗口不参与 TILE/BSP/COLUMNS 排布，保留原几何浮在上层）。实测日志 `window rules=3 defaults: ...`、`rule match app=SETTINGS win=3 ws=0 floating=1 layout=FLOATING`、`rule match app=FILES/TERMINAL ... floating=0 layout=TILE`；`rules.py` 截图显示 COLUMNS/TILE 下 Settings 仍 800×540@(162,56) 浮在上层。
  - **TILE**：首窗主区域（Files 宽窗）+ 其余窗口右侧纵向堆叠；`16-tile.png` 三窗 Files + Terminal/Tasks。
  - **TAB**：全窗标签条（顶部 26 px `TAB_STRIP_H`，每窗一标签，点击切换焦点），`09-tab.png` 三标签 Tasks 激活、点第 2 标签切 Terminal。注：hpdesk 原版 TAB 为 no-op，本实现提供可用的全窗标签页语义。
  - **SINGLE**：仅显示焦点窗口全窗，`10-single.png`。
  - **BSP**：二分空间布局，`11-bsp.png` Files 左半 + Terminal 右上 + Tasks 右下。
  - **COLUMNS**：每窗一列 614×548 横向排列，进入时自动按焦点滚到可见列；`F10` 调 `columns_cycle_focus(1)` 循环焦点并 `layout_apply_ws()` 重排/滚动，日志 `hotkey F10 columns focus win=3 col=3/3 scroll=842`、`win=1 col=1/3 scroll=8`；顶栏滚轮调 `columns scroll=.../850`（`212/850 → 424/850`），`12`–`15` 截图。
  - **F9**：固定切换 `COLUMNS ↔ TILE`（`hotkey F9` 日志 `layout toggle mode=COLUMNS/TILE`；从 FLOATING 首次 F9 进 COLUMNS，第二次回 TILE）。
  - **右键桌面菜单第 5 项**：`LAYOUT: <mode>` 按枚举循环 `FLOATING→TAB→SINGLE→BSP→COLUMNS→TILE→FLOATING`，日志 `ctx action kind=desktop action=layout-cycle item=4`；回 FLOATING 恢复原窗口几何（`18-restored.png` 前后几何一致）。
- **`Win+D` 显示桌面/恢复**：每工作区 `g_ws_show_desktop[ws]`，隐藏当前区所有窗口（日志 `show-desktop action=hide hidden=3 ws=0`），再按恢复（`action=restore restored=3`）；TAB/SINGLE 下因隐藏导致 `minimized=1` 时 `layout_focus_index()` 仍保留原 `g_focus_id[ws]`，恢复后不丢焦点（`layouts3.py` 三布局 hide/restore 均验证）。
- **`Ctrl+W` 关闭焦点窗**：`desk_shell` 的 `Ctrl+W` 分发关闭焦点窗并向应用发关闭事件（`hotkey Ctrl+W close win=N title=...`）；实测 Files+Terminal 下连按两次依次关闭 Terminal（`[TERM-GUI] EXIT`）与 Files（`[FILES-GUI] EXIT`），截图 `28-close-ctrl-w.png`。

## 3. 鼠标滚轮输入 ABI（`OPEN-DESK-WHEEL-01`）

- **ABI 口径**：`input_uapi_event_t` 仍为 20 字节（type/code/x/y/buttons）；64 位 `SYS_INPUT_POLL` 鼠标事件用 `code` 承载 signed 滚轮增量（正=上滚、负=下滚，每格通常 ±1），`buttons` 不变；仅坐标/按键未变但 `wheel != 0` 也上报。32 位 `kernel/arch/x86/sys_input.c` 不改，`code` 恒 0。QMP 注入 `input-send-event` 的 `wheel-up`/`wheel-down` 实测生效。
- **输入优先级**：`sys_input64_poll()` 先键盘后鼠标；滚轮按 tablet → USB mouse → 非 xHCI 时 PS/2 获取，与坐标/按键同源，避免在键盘分支消费后丢失。
- **`desk_shell` 路由**：侧栏打开且指针在侧栏区 → `sidebar wheel delta=... scroll=N/M changed=1`；启动器打开 → `launcher_wheel_scroll()` 同时移动视口与选中行（`scroll=1..3`）；COLUMNS 布局下顶栏/空白区滚轮 → 横向 `columns scroll=.../850`；指针在应用窗口内 → `[DESK-SHELL] wheel forwarded win=N delta=... at=x,y` 转发给应用（Files/Terminal/Tasks/Settings 各自消费）；其他区域忽略并打印 `ignored layout=...`。
- **应用接入与实测**：
  - **侧栏**（200%）：`wheel2.py` `scroll=1→2`，截图 `20-sidebar-wheel200.png` 已滚到 Editor/About/System Tools + Demo App 01..06。
  - **启动器**（200%）：`wheel3.py` `scroll=1→2`；`wheel5.py` 连续下滚 `1→2→3`、上滚回 2，截图 `21-launcher-wheel200.png` 显示 Demo App 04..11 且首格高亮随视口移动（修复前只记 scroll 不移动选中/画面）。
  - **Settings compact**（200%）：`[SETTINGS-GUI] wheel compact delta=-1 scroll=36/296 → 72/296`，截图 `22`。
  - **Files**：200% 列表 `top=1→2`（`23`）；100% `/data/work` 列表与目录树 `tree wheel ... scroll=1/2→2/2`（`24`，列表 `top=0` 已顶）；查看器 `viewer delta=-1 scroll=3→6`（`27`，先点 `small.png` 打开 512×288 PNG 查看器）。
  - **Terminal**（100%）：`help` 两次填满回滚后滚轮 `scroll=3/63→6/63`（`25`）。
  - **Tasks**（100%）：`tab=processes delta=-1 scroll=0`，路径已通；夹具仅 7 进程未超行数，夹紧在 0（`26`，边界见 §6）。
  - **Settings System 浮层**：代码路径已接（`wheel overlay`），未单独在 200% 浮层场景截图验证（见 §6）。

## 4. 构建、门禁与 QEMU 验证

- **最终 clean 构建**：`make -C user clean && make -C user -j4` rc=0，0 error、3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）；`make -C kernel/arch/x86_64 -j4` rc=0，0 error、0 warning；`bash tools/make_single_img64.sh` rc=0。`hepu-kernel64.bin` 1,065,016 B，`hepu-kernel64.elf` 1,260,024 B，rootfs `224 MiB`（234,881,024 B），`/tmp/hepu64_single.img` 256 MiB（268,435,456 B）；`sha256` 见证据 `image-sha256.txt`（kernel bin `ca4a9cd3...`，img `0a17a548...`，rootfs `2c2fe34b...`）。关键用户 ELF：`udesk64.elf` 387,248 B、`files_gui.elf` 210,240 B、`terminal_gui.elf` 104,920 B、`tasks_gui.elf` 118,960 B、`settings_gui.elf` 157,264 B。
- **门禁**：最终 `/tmp/hepu64_single.img` 上 `gate64.py --mode shell --smp 2` → `GATE64-SHELL smp=2: PASS`；`--mode desktop --smp 2` → `GATE64-DESKTOP smp=2: PASS`。`python3 tools/gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`；本片未新增 syscall 号，仅扩展既有 `SYS_INPUT_POLL` 鼠标 `code` 语义）；`python3 tools/check_docs.py` `warns=0 errors=0`。日志在证据目录。
- **QEMU 1024×768 SMP2（`usb-tablet` 绝对指针，最终 clean 镜像夹具）**：9 工作区（`ws.py`，10 张截图）、窗口规则（`rules.py`，3 张）、六布局/F9/F10/Columns 滚轮/菜单循环/Win+D（`layouts3.py`，21 张）、32 窗口（`multi32.py`）、200% 侧栏/启动器/Settings/Files 滚轮（`wheel2.py`/`wheel3.py`/`wheel5.py`）、100% Files 树/列表/查看器/Terminal/Tasks 滚轮（`wheel4.py`/`wheelview.py`）、Ctrl+W 关闭（`closew.py`）全部通过；10 份交互串口与 2 份门禁日志 0 次 `PANIC/EXCEPTION/STACK SMASH`。
- **证据**：`docs/status/evidence-hpdesk-p2-2-2026-12-27/`（28 张截图 + 10 份交互串口 + 双门禁 + 构建/镜像/文档检查日志 + 哈希 + README）；展示图 `docs/assets/desktop-p2-2-*.png`（8 张）。

## 5. 本轮定位并修复的问题

1. **Columns F10 日志/索引 bug**：`columns_cycle_focus()` 原先在 `bring_to_top_raw(ids[next])` 后仍用失效 `ids` 计算滚动；改为 `bring_to_top_raw` 后直接 `layout_apply_ws(g_ws)`（重收 ids 并确保焦点列可见），再打印最终 scroll。修复后日志 `focus win=3 col=3/3 scroll=842`、`win=1 col=1/3 scroll=8`，Columns 滚轮 `212/850→424/850` 正常。
2. **`Win+D` 在 TAB/SINGLE 丢焦点**：`layout_focus_index()` 改为窗口因 show-desktop 隐藏（`g_ws_show_desktop[ws] && sd_hidden`）时即使 `minimized=1` 仍保留 `g_focus_id[ws]`，避免 hide→菜单→restore 后 SINGLE/TAB 焦点漂移。
3. **顶栏 9 个工作区点不能点击**：新增 `hit_topbar_ws()` 并放在 `hit_launcher_button()` 之前（启动器热区 x10..210 过宽会吞掉点击）；实测点 slot3 输出 `topbar workspace dot clicked slot=3` → `workspace switch from=0 to=3`。
4. **32 窗口上限被内核旧容量阻断（两个关键缺陷）**：① `FORK_SNAP_SLOTS` 32→64（覆盖 `PROCESS64_MAX_SLOTS=64`），否则第 33 个用户进程 fork 报 `fork() failed: bad child slot`；② `HEPU_TASK_MAX` 24→48，否则 `desk_shell` 的 `prune_dead_windows()` 在窗口 >24 时看不到对应 pid，把第 25+ 窗口误判 `window owner gone ... (pruned)`。修复后 `multi32.py` 32 窗全通、33rd 按表满拒绝。
5. **启动器滚轮视觉不动**：`draw_launcher` 为保持选中行可见会把 `g_launcher_scroll` 钳回选中行 0；`launcher_wheel_scroll()` 在 scroll 变化后按相对行同步 `g_launcher_sel` 到新视口。修复后 200% 连续下滚 `scroll=1,2,3` 画面显示 Demo App 04..11，上滚回 2。
6. **默认布局口径**：S2e-2 第一轮曾把启动默认改为平铺，导致自由浮窗初始几何变化；`init_window_rules()` 改为每工作区默认 `FLOATING`，高级布局由菜单/F9/F10 显式进入（`02-floating-files.png` 验证 Files 720×460 浮窗）。

## 6. 边界与下一步

- **容量/实现边界（不阻塞 P2-2 收口，已如实记录）**：
  - 32 个窗口时底部任务条在 1024 宽下 32 个 chip 被极度压缩（每格仅约 32 px，文字截为 `MU` 零星字母）；这是固定底部条 + 32 任务条的直接结果，窗口操作仍可用，未做 overflow/折叠菜单。
  - TAB 布局为可用的全窗标签条语义（hpdesk 原版 TAB 是 no-op）；`MAX_WIN_RULES=8`、默认 3 条规则，尚无 Settings UI 编辑窗口规则。
  - 用户进程上限从 24 提到 44（窗口 32 + 服务/启动余量 12），仍低于 `process64` 64 槽位；内核数组/页表占用相应增加（SHM 44 段表 704 KiB）。
  - 滚轮验证边界：Tasks 夹具仅 7 进程/8 驱动，列表未超行数，只验证了滚轮路由与 `scroll=0` 夹紧，未做超行视觉滚动；Settings System 浮层 `wheel overlay` 未单独截图；滚轮采用 `code` 带符号增量而非新 syscall，旧应用忽略 `code` 即不受影响，32 位接口恒 0。
  - `OPEN-DESK-FILES-COMPACT-01`（P3）：200% compact Files 页脚提示截断仍开放，不影响 P2-2 功能；P2 其余既有项（`OPEN-DESK-SHELL-02`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01` 等）保持原优先级。
- **下一步**：P2-2 与 `OPEN-DESK-WHEEL-01` 收口；按 ROADMAP/差距清单下一执行起点转 **P2-3 `OPEN-DESK-SHELL-02`**（控制中心三页式、Panels 补 `DYNAMIC ISLAND`/`CONTROL CENTER` 开关、EDID 自动 150% 档与说明、配置驱动几何/每应用规格/触摸捏合/驱动在线检查/自造占位文案清理）；桌面 P3 含 `OPEN-DESK-FILES-COMPACT-01`。主线内核 P1 仍按既有 `OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 → `OPEN-IOCTL-01` 穿插，不因桌面迁移降级。