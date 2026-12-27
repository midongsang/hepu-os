---
title: P3 desk_shell 每应用布局规格与能力闸门（规格表 / 默认最小尺寸 / 全屏能力位 / 启动器与 Dock rank）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P3 desk_shell 每应用布局规格（2026-12-28）

> 起因：`OPEN-DESK-SHELL-02` P3 剩余项“每应用 default/min 尺寸、全屏能力位、maximizable、launcher/dock rank”长期未迁；ring3 各 app 自带 `WIN_W/H`，桌面只钳屏幕上限，没有 per-app 最小尺寸/能力位矩阵，Dock 7 项为手选数组。
> 结论：**每应用布局规格表已完成并留证**。`desk_shell.c` 新增单一规格表 `g_app_specs[N_BUILTIN_APPS]` 与 `app_spec_init()`，内置应用连接时按规格表强制默认尺寸并按逻辑屏/工作区钳制、重算每窗有效最小尺寸；全屏能力位进入 `toggle_fullscreen_win` / `hktop_fullscreen` / `snap_apply` / `toggle_maximize` 闸门；侧栏、启动器与 Dock 顺序由规格表 `launcher_rank`/`dock_rank` 派生；`tools/audit_ui_layout.py` 增加 ring3 规格表静态审计。`OPEN-DESK-SHELL-02` 整体仍开放（触摸/捏合、联网驱动仓库检查通知、EDID DPI>200 实机、托盘 >12 行滚动与跨区聚焦自动化等未做）。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | 新增 `desk_app_spec_t g_app_specs[N_BUILTIN_APPS]`（`app_idx/title/default_w/default_h/min_w/min_h/fullscreen_modes/maximizable/launcher_rank/dock_rank`）；`app_spec_by_idx/by_title`、`app_ordinal_at`、`app_spec_init`（按 rank 生成 `g_launch_order`/`g_dock_order`）；`builtin_title_for_path`/`title_is_builtin` 改从规格表取标题，删掉两份重复标题数组；`shell_win_t` 增加 `app_spec`/`min_w`/`min_h` 与 `win_connect_max`/`win_screen_max`/`win_effective_min`/`win_fullscreen_allowed`/`win_maximize_allowed`/`win_app_name`；`handle_connect` 内置标题按规格表强制默认尺寸（移除旧 800×600 人为上限）并打印 `layout app=… scope=builtin default=… min=… actual=… fs_modes=… maximizable=… launcher_rank=… dock_rank=… req=…`；`apply_screen_size_to_windows` 重算有效 min；边缘缩放改用 `w->min_w/min_h`（不再硬编码 180×120）；全屏/最大化/贴靠增加能力闸门并打印拒绝日志；Dock 去掉手选 `g_dock_apps` 改由 `g_dock_order/g_dock_count` 驱动；侧栏网格与启动器过滤使用 `app_ordinal_at` 排序映射（外部 app 追加尾部）。 |
| `user/apps/k2apps/{terminal,files,tasks,settings,notes,editor,about}_gui.c`、`user/apps/calculator_gui/calculator_gui.c` | 初始尺寸/布局常量对齐规格表默认值（Terminal 720×460、Files 780×500、Tasks 680×480、Settings 600×560、Notes 560×460、Editor 820×560、About 620×440、Calculator 340×440）；`systools_gui.c` 原尺寸即 760×500 未改。Settings：`settings_compact()` 阈值改 `<600 || <480` 使 600×560 默认走全量布局；`appearance_layout` 针对 cw=400 收紧色点/按钮（24/gap7/AUTO 58/THEME 66）与背景色板（9 列 gap8）、页脚 8px，修复全量布局底部溢出与状态串裁切。Calculator：最小 300 宽时页脚改用短文案 `N +/-  ESC EXIT`。 |
| `tools/audit_ui_layout.py` | 新增 `parse_ring3_specs()`/`check_ring3_specs()`，静态审计 ring3 规格表 9 条解析、`app_idx`/标签/标题一致、尺寸合法、fullscreen 表达式合法、`maximizable` 0/1、`launcher_rank` 正且唯一、`dock_rank>=0` 非零唯一。 |
| `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md`、`docs/planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md`、`docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md` | 状态/规划同步。 |
| `docs/status/evidence-hpdesk-p3-app-specs-2026-12-28/` | 100% 18 图 + 200% 14 图共 32 张截图、2 份串口、2 份 stdout、脚本、构建/镜像/门禁/审计/系统调用/文档日志、哈希、README。 |

## 2. 实现口径（对齐 hpdesk 规格矩阵）

### 2.1 单一规格表（ring3 9 个内置应用）

| app_idx | 应用 | default | min | fs_modes | maximizable | launcher_rank | dock_rank |
|---|---|---|---|---|---|---|---|
| 0 | TERMINAL | 720×460 | 480×300 | `IMMERSIVE` (0x1) | 1 | 1 | 1 |
| 1 | FILES | 780×500 | 560×360 | `IMMERSIVE` (0x1) | 1 | 2 | 2 |
| 2 | TASKS | 680×480 | 560×360 | 0 | 1 | 8 | 0（不入 Dock） |
| 3 | SETTINGS | 600×560 | 480×440 | 0 | 1 | 4 | 4 |
| 4 | NOTES | 560×460 | 400×320 | `IMMERSIVE` (0x1) | 1 | 7 | 7 |
| 5 | CALCULATOR | 340×440 | 300×380 | 0 | 1 | 6 | 6 |
| 6 | EDITOR | 820×560 | 600×400 | `IMMERSIVE` (0x1) | 1 | 5 | 5 |
| 7 | ABOUT | 620×440 | 440×320 | 0 | 1 | 10 | 8 |
| 8 | SYSTEM TOOLS | 760×500 | 600×400 | `IMMERSIVE` (0x1) | 1 | 11 | 0（不入 Dock） |

- `app_spec_init()` 在 `load_ui_cfg()` 后按 rank 排序生成 `g_launch_order=0,1,3,6,5,4,2,7,8`、`g_dock_order=0,1,3,6,5,4,7`（`dock_count=7`），启动打印 `[DESK-SHELL] app specs n=9 launcher_order=… dock_order=… dock_count=7`。侧栏顺序同 `g_launch_order` 映射（由旧 Tasks 在首行、Settings 在次行变为 Terminal/Files/Settings/Editor/Calculator/Notes/Tasks/About/System Tools）。
- 尺寸权威在桌面规格表：`handle_connect` 命中内置标题时忽略请求尺寸强制 default，再按 `win_connect_max`（逻辑屏与工作区）钳制 `actual`；`win_effective_min` 用规格 min 与当前逻辑屏上限取小，确保 200% 小逻辑屏（512×384）仍可打开窗口；`apply_screen_size_to_windows` 在分辨率/缩放变化后重算有效 min。
- 外部/未知应用保留请求尺寸，走 `Generic` 兜底：`min 320×200`、默认允许全屏与最大化，保证未登记应用不被误拦。

### 2.2 能力闸门

- **全屏**：`toggle_fullscreen_win` 与 `hktop_fullscreen` 对 `fullscreen_modes==0` 的内置应用拒绝进入并打印 `[DESK-SHELL] fullscreen denied win=… app=… reason=no-fullscreen-cap`（F8 带 `src=F8`）；退出全屏始终允许。实测 100% Settings/Calculator F8 拒绝、Terminal F8 允许进入并退出；200% Settings 拒绝、Terminal 允许。
- **最大化/贴靠**：`snap_apply(mode==3)` 与 `toggle_maximize` 增加 `maximizable` 闸门与拒绝日志；但 hpdesk 全表与 ring3 9 项 `maximizable` 均为 1，**当前没有真实内置应用能触发拒绝路径**，仅保留代码闸门，待未来有 `maximizable=0` 应用再实测。

### 2.3 窄/小布局适配（本轮实测修复）

- 100% Settings 600×560 首次全量页壳：外观页 8 色点 + AUTO/THEME 两按钮在 cw=400 溢出到下一行并压到背景色板，页脚状态串裁切；调整色点/按钮尺寸与背景色板列数、页脚字宽后 8 色点与两按钮同行、底部完整可读（`04-100-settings-600x560.png`）。
- 100% Calculator 拖到最小 300×380 时长页脚被裁；`ww < 320` 改短提示后完整显示（`09-100-calculator-min-300x380.png`）。
- 200% 小逻辑屏所有内置窗口钳到 ≤488×258，compact/tiny 布局与既有窄窗策略兼容。

## 3. 验证（最终 clean 构建与镜像，2026-12-28）

- `make -C user clean && make -C user -j4`：rc=0，0 error，3 条既有 warning（`statprobe.c`×2、`legacy/libtest.c`×1）；`make -C kernel/arch/x86_64 -j4` rc=0（内核源码未改）；`bash tools/make_single_img64.sh` rc=0。
- 最终镜像 `/tmp/hepu64_single.img` sha256 `2697fcf3cba05b33375ad0b5aee63ec14483a44abebbbed8be10a98644d6a982`；`/tmp/hepu64_build/rootfs.ext2` sha256 `2bc7adcea6154627b61d9593f1056d7835a0afb61cba15fb505cf52750c2d5f4`；内核 `hepu-kernel64.bin` sha256 `ca4a9cd35a63c72486060e130cfd3373773ec26c49f14679b0261d16c5f5c8fa`（未改）；`user/build/udesk64.elf` sha256 `97c0c82ef67e7740c62cf981b3ec3b3ed84e8ef831b4470628ff8d5d299ee8b8`；`desk_shell.c` sha256 `ef8c1123bbd4b6938e7afdfe5ee590bfb45c5b9052f29af3abb2f91351685287`（全表见证据 `image-sha256.txt`）。`udesk64.elf` PT_LOAD RW MemSiz `0xc59611`（约 12.35 MiB）低于 16 MiB。
- QEMU 1024×768 SMP2 最终 fixture 两组：`/tmp/p26/run_specs.py` 100% 18 图 + 200% 14 图共 32 图；两组 `PANIC/EXCEPTION/STACK SMASH/General protection/Page Fault` 计数 0，stdout 末行 `OK 100`/`OK 200`。
  - **100% 默认**：侧栏/启动器 rank 顺序；逐个打开 9 应用并核对日志 `default/min/actual`（Settings 600×560、Tasks 680×480、Calculator 340×440、Terminal 720×460、Editor 820×560、Files 780×500、Notes 560×460、About 620×440、System Tools 760×500）；Tasks 最大化 1012×630 后还原；QMP 拖角验证 Calculator 最小 300×380、Terminal 最小 480×300；Settings/Calculator F8 拒绝，Terminal F8 全屏/退出；Dock 悬停显示 7 图标。
  - **200% 默认**：逻辑屏 512×384，9 个内置应用全部 `actual ≤ 488×258`、min 按屏幕重算（Settings 480×254、Terminal 480×254、Tasks 488×254、Notes 400×254、Calculator 300×254 等）；Settings F8 拒绝，Terminal F8 全屏 512×384 允许并退出；侧栏/启动器紧凑排序同 rank。
- 门禁与静态检查：`audit_ui_layout.py` `AUDIT: PASS (0 error, 0 warning)`（策略表 16 条/实际创建应用 10 个）；`gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）；`gate64.py --mode shell --smp 2` PASS、`--mode desktop --smp 2` PASS；`check_docs.py` `warns=0 errors=0`。
- 证据：`docs/status/evidence-hpdesk-p3-app-specs-2026-12-28/`。

## 4. 边界与后续

- 规格表与 app `INIT_W/H`/`WIN_W/H` 常量本轮已同步为相同默认值，但 app 独立运行兼容 hdesk 协议仍发请求 hint；**桌面启动内置应用时以规格表为权威**，并非删除了 app 内的尺寸常量。外部/未知应用保留 Generic 兜底（min 320×200、允许全屏与最大化），未纳入 ring3 审计表。
- `maximizable=0` 与 hpdesk 一样当前无内置应用命中，拒绝路径只有代码闸门，无 QEMU 实测样本。
- ring3 System Tools 是合并应用（hpdesk 基线拆为 DevMgr/DiskMgr/LogViewer 等多个），规格表按自定义合并项 760×500 / min 600×400 登记，与 hpdesk 原表条目数不同；`tools/audit_ui_layout.py` 仍按 hpdesk 策略表 16 条打印，同时新增 ring3 9 条审计。
- 仅在 1024×768、SMP2、100%/200% 验证；125%/150%、其它分辨率、真实硬件未重拍；拖角验证覆盖 Calculator 与 Terminal 两个代表应用，其余应用由 `win_effective_min` 同一路径保证、未逐个拖角。
- 200% 截图继承了既有小屏紧凑外观（如半透明背景、窄页紧凑排版），本轮未改动视觉系统；若后续认定可读性缺陷另立外观项跟进。
- `OPEN-DESK-SHELL-02` 余下 P3：触摸手势/捏合缩放（`hstouch.c` + touch ABI 硬件依赖）、联网驱动仓库检查通知、EDID DPI>200 真机/定制 EDID、图标托盘 >12 行滚动与跨区聚焦自动化；本轮未改内核，无新增 syscall/ABI。
