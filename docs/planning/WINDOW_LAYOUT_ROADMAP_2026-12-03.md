---
title: 窗口布局开发路线与优先级（2026-12-03）
status: active
sys_version: 0.69.1
updated: 2026-12-04
owner: planning
source_of_truth: docs/architecture/WINDOW_LAYOUT_SYSTEM.md, docs/status/OPEN_BUGS.md
supersedes: null
---

# 窗口布局开发路线与优先级

> 本文是 [`WINDOW_LAYOUT_SYSTEM.md`](../architecture/WINDOW_LAYOUT_SYSTEM.md) 的执行路线，不改变 `ROADMAP.md` 的全局编号。
> 这里的 **P0/P1/P2** 是“窗口布局子路线”的优先级；全局 P0 仍是发布阻塞项。
> 原则：先建统一管理层，再用两个参考窗口验证，再批量迁移；全屏放在布局稳定之后，不先做大而全。

---

## 0. 结论先行

**顺序不能反：布局基础层 → 应用策略表 → Settings/Files 参考迁移 → 其余应用 → 全屏 → 静态门禁 + 矩阵验收。**

理由：

1. 先迁应用、后建布局层，每个应用都会再写一套私有缩放，最后还是“没有统一管理”。
2. 先做全屏、后做布局，全屏只是把同样的布局 bug 放大到整屏。
3. 先上静态门禁、后迁应用，现有 18 处 `hs_win_k` 会立刻把门禁打红；门禁应先在 warning 模式运行，迁移完成后再转 error。
4. Settings/Files 已经局部改对，是最合适的“参考实现”；先让它们在新布局层上稳定，再复制到其他窗口。

**当前不做**：图标字体、壁纸 Crossfade、主题取色、Dock 新应用。它们不解决当前窗口布局问题，等布局子路线收口后再回 P1-6。

---

## 1. 当前基线（2026-12-04）

| 项 | 状态 | 证据 / 位置 |
|---|---|---|
| 窗口布局与全屏规范 | 已落地 | `docs/architecture/WINDOW_LAYOUT_SYSTEM.md`，提交 `abfc967` |
| Settings 左栏固定、内容铺开 | 已完成 | `ff3a0d9`，32 位截图 `settings-dpi-fixed.png` |
| Files 固定字号/行高 | 已完成 | `694dd1a` |
| Terminal 固定 16px | 已完成 | `694dd1a` 前序提交 |
| `hs_ui_box_t` | L1 已扩展：min/max、纵向 flex、滚动、折叠、尺寸分级 | `hs_ui.h` / `hs_ui.c`；主机测试 38 项通过 |
| `hs_win_k` 应用调用 | L7 已清零：函数定义与 Terminal caret 比例公式删除 | `hpdesk.c` / `hs_apps.c` 均无引用 |
| 应用默认/最小尺寸策略表 | L2 已实现，覆盖 Generic + 10 类窗口 | `g_app_layout_specs[]`；`hs_window_create_app()` 运行日志 `[WM] layout` |
| Settings 布局/色板 | L3 部分：内容几何、色板绘制与命中已同源 | `hs_settings_geom()` / `hs_settings_swatch_*`；串口自检 PASS |
| Settings COMPACT + 屏幕页 | L8 P0/P1/P2 完成：抽屉导航、图标导航、分组骨架与滚动、下拉/折叠/真实开关、Bochs VBE 真实分辨率切换 | `9e09d5f` + `5085f7c` + `b97e2a6` + P2；100/200/COMPACT 截图与串口日志 |
| Files 分栏 | L3 部分：树/列表分栏由 `hs_ui` 计算 | `f_split_layout()`；渲染、列表命中、树行命中同源 |
| Task Manager 布局 | L4 完成：表格列策略、COMPACT 折叠、`MC` 已删除 | `m_table_geom()` / `m_u()`；560 宽折叠三列，最大化解锁全部列 |
| Editor 布局 | L4 完成：字号/行高只跟 UI DPI，`e_sc` 已删除 | `ed_u()` / `ed_line_h()`；600/820/1102 宽字号不变 |
| Device/Disk/Log 布局 | L5 完成：删除 `ST_BASE_*`、`st_*_sc` 与 `SD/SK/SL`，几何统一走 `st_u()/st_content()/st_dev_tab_rect()` | `hs_systools64.c`；默认/最小/最大化截图与点击命中已取证 |
| Image/Viewer 布局 | L5 完成：删除 `v_base_w`，字号/边距/行高改走 `hs_ui_sx`；FIT 等比与 PgDn 滚动已验证 | `hs_apps.c`；680×520、400×300、600×480、420×320 截图 |
| 窗口 surface 位图 | L5 通用修复：RGBA blit 写 surface 缓冲并改为 `0xXXBBGGRR` 字节序 | `gfx64.c`；修复 PNG 空白与红蓝互换 |
| 尺寸分级/滚动/折叠 | L1 具备能力；Task Manager 已接入 COMPACT 折叠 | `hs_ui_classify_width/height`、`hs_ui_set_scroll` |
| 全屏状态/恢复 | L6 完成：IMMERSIVE/CONTENT、普通/最大化恢复、系统栏隐藏、F8/Esc 与标题栏按钮 | `hpdesk.c` / `hs_apps.c`；证据 `docs/status/evidence-window-layout-l6-2026-12-04/` |
| 布局矩阵门禁 | L7 完成：`audit_ui_layout.py` + 612 单元格矩阵；证据 `docs/status/evidence-window-layout-l7-2026-12-04/` | 本文 C2 |
| 统一门禁 | L7 新增 `[7/8]` 布局审计；完整运行 `[8/8] GATE` 结果见 L7 证据 | `docs/status/evidence-window-layout-l7-2026-12-04/gate.log` |
| 远端推送 | L4/L5 已推送；L6/L7 提交仍只在本地，GitHub 凭据失效未推送 | `main` 领先 `origin/main` |

### 1.1 本轮实施进度（2026-12-04）

- **L1 布局基础层**：`hs_ui_box_t` 增加 `min_w/min_h/max_w/max_h`、`flex_h`、`collapse_below`、`scroll_x/scroll_y`、`content_w/content_h`、`size_class`、`hidden/visible`；新增 `hs_ui_classify_width/height`、`hs_ui_set_scroll`。布局分配覆盖竖向 fixed/measure/flex、横向 fixed/flex/auto 权重、min/max 夹取、折叠、滚动偏移和隐藏过滤；flex 采用累计取整，余数落到最后一个弹性项，避免右/下边界留 1px 缝。主机测试 `tools/host-tests/hs_ui_layout_test.c` 38 项断言通过，已注册进 `run_host_tests.sh`。
- **L2 应用策略表**：`hs_app_layout_spec_t` 落地 Generic + Settings/Files/Terminal/Editor/Task Manager/Image/Viewer/Device/Disk/Log 共 11 条；`hs_window_create_app()`、`hs_window_set_app_layout()` 和每窗口最小尺寸已接入，缩放与拖拽夹取改用窗口自身下限。
- **L3 Settings**：`hs_settings_geom()` 统一内容几何；`hs_settings_swatch_paint/build` 与 `hs_settings_swatch_hit_at` 共用同一棵 `hs_ui` 色板树；32/64 位 Appearance 点击都接到同一命中函数。串口自检 `[HSUI] swatch hit selftest PASS items=0x8`。
- **L3 Files**：`f_split_layout()` 用 `hs_ui` ROW 计算左树 140 + 右列表吃剩余宽度；渲染、列表命中、网格列数、树行命中统一取 `f_tree_box` / `f_list_box`。64 位 Files 打开截图与树/列表布局正常。
- **L4 Task Manager**：删除 `MC()` 固定 520 基准，改用 `m_u()`（`hs_ui_sx`）；标签页几何 `m_tabs_geom()`、表格几何 `m_table_geom()` 与点击命中共用。列最小宽 PID 34 / NAME 84 / CPU 44 / MEM 44 / PRIO 38 / CORE 36 / TIME 46 / STATE 56，NAME 权重 4；`<600 DIP` 折叠 PRIO/CORE/TIME。Devices 页 STATE 列改为靠右。
- **L4 Editor**：删除 `e_sc()`，字号、边距、gutter、行高全部改走 `ed_u()`；窗口宽度只影响 `maxc` 可见字符列数。600/820/1102 宽截图字号一致，gutter 与行号未错位。
- **L5 系统工具**：`hs_systools64.c` 删除 `ST_BASE_DEV_W/H`、`ST_BASE_DISK_W/H`、`ST_BASE_LOG_W/H`、`st_dev_sc/st_disk_sc/st_log_sc` 与 `SD/SK/SL`；新增 `st_u(v)=hs_ui_sx(v)`、`st_content()`、`st_dev_tab_rect()`。Device 三标签绘制与命中共用 `st_dev_tab_rect()`，文字按实际宽度居中；Disk 按钮圆角/文字偏移/字号全部 DPI 化；点击入口先判断 `st_content()`。运行时验证 Device 720×520/最大化/还原/600×400、Disk 720×540/600×400 与 Mount 点击、Log 780×540。
- **L5 Image/Viewer**：`hs_apps.c` 删除 `v_base_w` 与旧比例公式，改为 `v_u(v)=hs_ui_sx(v)` 与 `#define VC(v) v_u(v)`。Image 默认 680×520、最小 400×300 下 `wallpaper-1.png` 等比居中（384×216），无拉伸；Viewer 默认 600×480 显示 60 行文本第 1–26 行，`PgDn` 翻到第 27 行，最小 420×320 字号不变、可见行数减少。
- **L5 通用渲染修复**：`gfx64_blit_rgba()` 在窗口 surface 渲染时改用 `g_rt_buf/g_rt_w/g_rt_h` 并减去 `g_rt_ox/g_rt_oy`，修复 PNG 解码成功但窗口空白；RGBA 与 opaque 两条路径的像素写入改为 `0xFF000000 | R | G<<8 | B<<16`，匹配帧缓冲 `0xXXBBGGRR` 内存布局，修复红蓝互换。
- **L6 全屏**：新增 `hs_fullscreen_mode_t`（NONE/IMMERSIVE/CONTENT）、窗口 `fullscreen_mode` 与 `fs_restore_*`；`hs_window_set_fullscreen()` 保存普通/最大化状态、释放窗口 surface 并整屏直绘，`hs_window_exit_fullscreen()` 精确恢复；`hs_window_toggle_fullscreen()` 内容型优先，`hs_window_get_fullscreen()` 按 z 序取顶层。同一时刻只允许一个全屏窗口，进入时收起控制中心/电源菜单/电池面板/右键菜单。全屏时跳过投影/圆角/标题栏/边框/标题，隐藏顶栏、灵动岛、Dock、时钟、天气、侧栏；鼠标按下降级为内容层，滚轮不进入侧栏缩放。
- **L6 输入与入口**：`hpdesk_handle_key()` 全屏优先消费 `Esc`，`F8` 切换焦点窗口全屏；标题栏新增第 4 个全屏按钮（`right-92`，仅策略表有全屏位时绘制/可点）。`kernel/arch/x86_64/hsinput.c` 在全屏时不再把 `Esc` 截给 `shell64_run()`，否则永远退不出全屏。
- **L6 应用层**：`hs_viewer_render()` 识别 FULLSCREEN/CONTENT：内容全屏按**可见屏幕** 1920×1080 FIT 并居中，不拉伸、不裁底，画布底色为黑；鼠标到屏幕上缘显示文件名与 `F8 / Esc: exit full screen`，3 秒无移动自动隐藏。光标快速路径会绕过应用重绘，`hpdesk_render()` 在内容全屏上缘/OVERLAY 计时内强制标脏，保证显示与自动隐藏。Viewer 文本沉浸全屏跳过文件名、正文从屏幕 y=0 起排，状态栏仍在底部。
- **L6 取证**：`docs/status/evidence-window-layout-l6-2026-12-04/` 收录 Terminal 普通/全屏/恢复、标题栏按钮、最大化→全屏→最大化，Image 内容全屏/OVERLAY/自动隐藏/恢复，Viewer 沉浸全屏/恢复，以及门禁、主机测试、32/64 构建日志。
- **取证**：`docs/status/evidence-window-layout-2026-12-03/` 收录 L1–L3 Settings/Files 截图；`docs/status/evidence-window-layout-l4-2026-12-03/` 收录 Task Manager 默认/最小/最大化与 Editor 默认/宽/最小截图；`docs/status/evidence-window-layout-l5-2026-12-04/` 收录 Device/Disk/Log、Image/Viewer、32 位启动截图与门禁、主机测试、构建日志。
- **视觉检查**：Task Manager 560 宽时 PRIO/CORE/TIME 折叠且五列铺满；最大化后八列展开、字号不变。Editor 从 600 到 1102 宽字号和行高不变，只增加右侧空白。Device 从 720×520 最大化再还原字号不变；Disk 最小 600×400 下三按钮仍完整且可点击；Image 400×300 下保持 16:9；Viewer 420×320 下字号不变、只减少行数。
- **L7 门禁**：`tools/audit_ui_layout.py` 解析 11 条策略表、10 个实际 `hs_window_create_app()` 应用；检查 `hs_win_k` 零调用、策略表覆盖、最小尺寸、旧式比例字号、内容全屏按可见屏幕计算、Terminal caret 不使用窗口高度比例。`tools/window_layout_matrix.py` 覆盖 3 分辨率 × 4 缩放 × 5 模式 × 11 应用；无全屏位的 4 个应用跳过全屏格，每分辨率/缩放 51 格，共 612 单元格全部 PASS；`tools/regress/window_layout_matrix.sh` 一次跑完审计、CSV/JSON/Markdown；`tools/gate.sh` 新增 `[7/8]` 布局审计。
- **L7 运行时**：1080p 手动 200% 档，Settings 创建 1200×920、最小 960×880；Files 创建 1560×920、最小 1120×720；Settings 的 Appearance 卡铺满、`UI scale 200% / 1920x1080`；Files 列表/树/工具栏按 200% 字号渲染。L8 先修路径栏的几何与溢出；工具栏 WRAP/更多菜单仍待做。1440p/4K 当前没有运行时模式，矩阵为 DIP 几何模型，证据 README 已标注。
- **L8 Files 路径栏（完成 2026-12-04，`042f495`）**：`f_pathbar_geom()` 让渲染与点击共用路径栏/Search/USB 矩形，按钮宽度改用 `gfx64_measure_text()` 实测，点击高度取 `bar.h=FS(20)`，新增 `f_ellipsize()` 按可用宽度省略长路径并预留字宽呼吸位。200% 下点击 Search 下半区可打开输入条；86 字符路径 `Goto OK` 后显示 `...`。`audit_ui_layout.py` 新增 `files-pathbar` 断言。证据见 [evidence-window-layout-l8-2026-12-04](../status/evidence-window-layout-l8-2026-12-04/README.md)。
- **L8 Settings COMPACT 导航（完成 2026-12-04）**：`<600 DIP` 时固定左栏收为左上菜单按钮 + 覆盖式抽屉，内容从 `cx+36 DIP` 起铺满；菜单/抽屉几何渲染与命中共用，64/32 位点击同源；顺带修复 System 页 200% 下 `SETK(6)*SETK(24)` 的双倍缩放。100% 480×440 与 200% 960×920 运行时取证完成；`audit_ui_layout.py` 新增 `settings-compact` / `scale-product` 断言。证据见 [evidence-window-layout-l8-settings-2026-12-04](../status/evidence-window-layout-l8-settings-2026-12-04/README.md)。
- **L8 Settings 屏幕页骨架 + 滚动（P0 完成 2026-12-04）**：Display 页改为 Windows 设置式分组：左侧 8 项图标导航、右侧“屏幕”标题/说明/分隔线/分组小标题/只读状态；内容进入 `SCROLL` 视口，视口外裁切、渲染后恢复整窗裁剪。滚轮在 `hpdesk_update_wheel()` 最前消费，指针只在内容视口内才接管；`disp_hit` 统一守卫滚动后的点击，避免旧的无上界 `y >= g_disp_res_btn_y` 命中空白。`g_disp_scroll` 在切页时归零。100% 600×560、100% 480×440 COMPACT、200% 1200×920、200% 960×920 COMPACT 均取证；滚动 3 格后点击 100% 档仍命中并打印 `[SETTINGS] ui scale = 100%`。`audit_ui_layout.py` 新增 `settings-display-scroll`。P0 不含下拉、手风琴、真实分辨率切换与“推荐”硬编码。
- **L8 Settings 屏幕页控件（P1 完成 2026-12-04）**：UI Scale 改为右对齐下拉字段 + 4 项浮层，字段/弹层/条目共用 `hs_disp_scale_geom()`；高级缩放为真实折叠并改变内容总高；分辨率保留四个重启预设并标 `Current`，无 EDID 时显示“推荐需要 EDID”，不伪造 2560×1440；窗口阴影/光标主题改为真实开关并写回 `display.conf`。下拉打开时 `Up/Down/Enter/Esc` 在 IME/快捷键/`shell64_run()` 之前消费，外部点击先关闭且不触发行操作。100% 下拉/外部关闭/Esc/键盘 150/折叠/双开关与 200% 下拉/折叠/滚动均取证；运行时 100→150 仍不重排窗口，200% 证据用启动 `scale=200` 镜像。`audit_ui_layout.py` 新增 `settings-display-controls`。
- **L8 Settings 屏幕页真实分辨率（P2 完成 2026-12-04）**：64 位 Bochs VBE/dispi 下新增 `gfx64_runtime_mode_count/at`、`gfx64_dispi_apply`、`gfx64_switch_runtime_mode`、`gfx64_clear_all`；模式表为 1024×768 / 1280×720 / 1600×900 / 1920×1080，写 XRES/YRES/BPP/VIRT 后回读校验，失败恢复旧模式；后台缓冲按最大模式 `1920×1080×4` 一次分配，避免小模式启动切大越界。切换成功后清旧 pitch 前后台缓冲、同步 `hpdesk_apply_screen_size()`、`hs_input_set_screen()` 与 `desk_surface_get()`；普通窗口只夹到新屏幕内，不按比例缩字号。壁纸缓存重建前释放旧缓存并把上限降到 1280，避免切回 1920 时黑屏/残影。设置页按钮统一走 `hs_display_apply_res()`；无运行时模式时仍只写启动配置并提示重启。1920→1280→1024→1600→1920 与 200% 下 1920→1280→1920 均运行时取证；单 BIOS 镜像无 FAT32 ESP，持久化写失败路径也已验证。`audit_ui_layout.py` 新增 `settings-display-live-mode`。证据见 [evidence-window-layout-l8-display-p2-2026-12-04](../status/evidence-window-layout-l8-display-p2-2026-12-04/README.md)。
- **剩余**：Settings 其余页签尚未全部走 box；Display 搜索框、分组折叠样式推广到其他页签仍待做；1440p/4K 运行时模式、EDID 推荐分辨率与窗口切回大屏后的原位置恢复仍未做；Files 的列表行/滚动仍由 `f_scroll` 管理；Files WRAP/更多菜单、125%/150% 运行时抽查未做；Log Viewer 因当前 klog 仅 7 行，长日志滚动未做运行时验收。L6/L7/L8 运行时取证为 64 位；32 位完成构建与门禁，但当前 QEMU 的 USB tablet 事件未在 32 位桌面命中窗口，32 位抽屉点击未运行时验收。

---

## 2. 优先级口径

按四个维度排序，不按“看起来是否热闹”排序：

1. **是否会继续制造误判**：布局层没有统一，修一个窗口就宣称“已解决”会反复回归。
2. **是否卡住最多用户路径**：Settings/Files/Terminal/Editor 是高频窗口，优先于工具窗口。
3. **是否影响稳定性**：滚动、命中、全屏恢复错位比视觉留白更严重。
4. **是否只是体验增强**：图标、Crossfade、取色放到最后。

### 优先级定义

| 级别 | 含义 | 本文范围 |
|---|---|---|
| **P0** | 不做就会继续产生一次性补丁、无法批量收口 | L1 布局基础层、L2 应用策略表、L3 参考迁移 |
| **P1** | 用户高频窗口和核心交互，P0 后立即做 | L4 Task Manager/Editor、L5 Image/Viewer/系统工具、L6 全屏、L7 门禁 |
| **P2** | 体验与边缘场景，不阻塞主线 | L8 紧凑布局、4K/DPI 打磨、图标/Crossfade |

**注意**：P0 不等于“全部一次做完”。L1/L2 可以并行，L3 必须等前两项；L4/L5 可以并行，L6 必须等至少一个 L4/L5 应用稳定。

---

## 3. 工作包总表

| ID | 优先级 | 工作包 | 主要产出 | 依赖 | 出口判据 |
|---|---|---|---|---|---|
| **L0** | 完成 | 规范冻结 | 布局规范、应用尺寸/全屏矩阵、文档交叉引用 | — | 文档已提交 `abfc967` |
| **L1** | **部分完成** | 布局基础层 | `hs_ui_metrics` 语义令牌；`hs_ui_box_t` 扩展 min/max、纵向 flex、scroll、collapse、尺寸分级；布局上下文 | L0 | 基础 flex/折叠/滚动/分级已完成并有 38 项测试；`COLUMNS/WRAP/OVERLAY` 仍未实现 |
| **L2** | **部分完成** | 应用策略表与窗口元数据 | `hs_app_layout_spec_t`；默认/最小尺寸；resizable/maximizable/fullscreen 资格；WM 夹最小尺寸 | L0 | 11 条策略已接入创建和缩放；“新窗口缺条目构建失败”静态检查未做 |
| **L3** | **参考路径完成** | Settings/Files 参考迁移 | Settings 全部页签走 box；Files 树+列表+滚动走 box；`SETK/f_sc` 退居兼容 | L1+L2 | Appearance 几何/色板与 Files 分栏已同源；其余页签与列表滚动待迁 |
| **L4** | **完成（2026-12-03）** | Task Manager + Editor 迁移 | 表格列策略、滚动、Editor gutter/正文/工具栏换行；删除 `MC/e_sc` | L3 | Task 默认/560 最小/最大化与 Editor 600/820/1102 宽截图已完成；`MC/e_sc` 已删除；证据见 [evidence-window-layout-l4-2026-12-03](../status/evidence-window-layout-l4-2026-12-03/README.md) |
| **L5** | **完成（2026-12-04）** | Image/Viewer + 系统工具迁移 | 图片 FIT、文本滚动、Device/Disk/Log 表格列；删除 `VC/SD/SK/SL` | L3 | FIT 不变形；日志滚动到底；系统工具无横向裁切；证据见 [evidence-window-layout-l5-2026-12-04](../status/evidence-window-layout-l5-2026-12-04/README.md) |
| **L6** | **完成（2026-12-04）** | 全屏模式 | `hs_window_set_fullscreen` / `exit_fullscreen`；IMMERSIVE/CONTENT；系统栏隐藏/恢复；Terminal+Image 代表 | L4 或 L5 至少一个稳定 | 普通→全屏→普通、最大化→全屏→最大化；系统栏恢复；Esc 退出；证据见 [evidence-window-layout-l6-2026-12-04](../status/evidence-window-layout-l6-2026-12-04/README.md) |
| **L7** | **完成（2026-12-04）** | 静态门禁与矩阵 | `audit_ui_layout.py`；`window_layout_matrix.py`；`window_layout_matrix.sh`；`hs_win_k` 清零；证据目录 | L3–L6 | 应用代码 `hs_win_k`=0；612 单元格矩阵全绿；统一门禁 `[7/8]` 接入；证据见 [evidence-window-layout-l7-2026-12-04](../status/evidence-window-layout-l7-2026-12-04/README.md) |
| **L8** | **P2** | 紧凑布局与打磨 | COMPACT 导航折叠、工具栏换行、4K/200% 压测、OVERLAY 控制条细节 | L7 | 最小尺寸/最大窗口/4K 无溢出；不出现字号缩放回归 |

---

## 4. 分波次执行

### 波次 A：布局管理层（P0，先做）

**目标**：让 `hs_ui` 从“Settings 左导航的半成品”变成所有窗口可用的布局入口。

**A1. L1 布局基础层**

- 在 `hs_ui.h` 扩展，不另建平行系统：
  - `min_w/min_h/max_w/max_h`
  - 纵向 `flex`（当前只有横向）
  - `SCROLL` 视口与 `scroll_x/scroll_y`
  - `COLUMNS` 列数计算
  - `COLLAPSE` 折叠顺序
  - `hs_layout_ctx_t`（client DIP、宽高分级、窗口状态、全屏模式）
- 增加 `hs_ui_metrics` 语义令牌：字体角色、行高、控件高、导航宽、gutter、卡片下限、滚动条宽。
- 给 `hs_ui` 自身加一个不依赖具体应用的布局自检：根容器在 600/780/1200 宽下分配结果可打印、可断言。

**出口**

- `hs_ui` 单独自检通过；现有 Settings/Files/Terminal 行为不变。
- 32/64 构建 0 error；不要求全量门禁，但至少 `make` + `gate.sh` 构建段通过。

**A2. L2 应用策略表**

- 新增 `hs_app_layout_spec_t` 表，先覆盖现有窗口：
  Settings、Files、Terminal、Editor、Task Manager、Image、Viewer、Device、Disk、Log。
- 表内字段用 DIP；窗口创建时换算物理像素。
- WM resize 把全局 320×200 改为 `max(全局下限, app min)`。
- 标题栏最大化按钮/全屏菜单项读取 `maximizable/fullscreen_modes`。

**出口**

- 每个窗口都有默认/最小尺寸；缩到最小时不出现负宽。
- 新窗口没有策略条目时，构建期脚本报错。

**A3. L3 参考迁移**

- Settings：所有页签改成“左栏 FIXED + 内容 FLEX/SCROLL”，不再有 `SETK(460)` 居中块。
- Files：`tree FIXED 140 + list FLEX/COLUMNS + 滚动`；`f_sc` 只作兼容壳。
- 统一命中：Settings 色板、Files 行/树节点必须从布局结果取矩形。

**出口**

- 600/780/1200 宽 × 100/125/150%：Settings 正文字号像素值一致；Files 行高一致。
- 点击每个可交互项中心，命中 tag 与绘制 tag 一致。
- `bash tools/gate.sh` `[7/7] GATE: PASS`；证据入 `docs/status/evidence-ui-layout-l3-2026-12-*`。

---

### 波次 B：高频应用迁移（P1）

**目标**：把“参考实现”复制到高频窗口，不再有私有缩放函数。

**B1. L4 Task Manager + Editor**

- Task Manager：表头 FIXED、表格 FLEX/COLUMNS、纵向滚动；低优先级列在 COMPACT 隐藏，不缩字号。
- Editor：gutter/行号/工具栏 FIXED，正文 FLEX/SCROLL/WRAP；窗口变宽只增加正文宽度。
- 删除 `MC`、`e_sc`，保留 `hs_win_k` 兼容壳但本文件不再调用。**2026-12-03 已完成**：`m_table_geom()` 列策略、COMPACT 折叠、`ed_u()` 字号/行高解耦，证据见 `docs/status/evidence-window-layout-l4-2026-12-03/`。

**B2. L5 Image/Viewer + 系统工具**

- Image：画布 FIT，工具栏 FIXED；窗口变大只放大画布，不变按钮。
- Viewer：正文 SCROLL/WRAP；窗口变宽只增加列宽，不放大字体。
- Device/Disk/Log：页签/表头 FIXED，列表 FLEX/COLUMNS/SCROLL；删除 `VC/SD/SK/SL`。

**出口**

- 每个应用：默认、最小、宽窗口三张整屏 + 串口 `[LAYOUT]` 摘要。
- 无横向裁切、无按钮压字、无“窗口越大字越大”。

---

### 波次 C：全屏与收口（P1）

**C1. L6 全屏（2026-12-04 已完成）**

- 增加 `hs_fullscreen_mode_t`（NONE/IMMERSIVE/CONTENT）和 `fullscreen_mode` 字段。
- 实现：
  - `hs_window_set_fullscreen(win, mode)`
  - `hs_window_exit_fullscreen(win)`
  - 保存 `restore_rect/restore_state`
  - 隐藏/恢复顶栏、Dock、桌面时钟、天气、侧栏
  - Esc 退出；F11 不复用（当前 F11 打开 Files）
- 先做 Terminal（沉浸）和 Image（内容）；验证后再接 Files/Editor/Log。
- 模态/通知/输入法候选条按 OVERLAY 层处理；P1 只保证“一个全屏窗口 + 模态层”。

**出口**

- 普通→全屏→普通：矩形误差 0。
- 最大化→全屏→最大化：状态正确。
- 系统栏隐藏/恢复；内容全屏工具栏可临时显示并自动隐藏。
- 证据：普通/全屏/退出三张截图 + 串口状态。

**C2. L7 静态门禁与矩阵**

- `tools/audit_ui_layout.py` 已实现：
  - 应用代码出现 `hs_win_k` → ERROR（现在库内 0 处）
  - 新窗口无 `hs_app_layout_spec_t` → ERROR（策略表 11 条覆盖 Generic + 10 类窗口）
  - 最小尺寸大于默认、全屏位非法、策略表超过窗口槽位 → ERROR
  - 旧式“字号/行高 = 窗口宽高比例” → WARN
  - 内容全屏 FIT 不使用可见屏幕 W/H → ERROR
  - Terminal caret 仍用窗口高度 / 340 → ERROR
- `tools/window_layout_matrix.py` 已实现：
  - 分辨率 1920×1080 / 2560×1440 / 3840×2160
  - UI 100/125/150/200%
  - 默认/最小/加宽/最大化/全屏
  - 应用级探针：Settings 内容宽、Files 列表宽、Terminal 行数、Editor 行列、Task 折叠列、Viewer 行数、Device/Disk/Log 内容区
- `tools/regress/window_layout_matrix.sh` 输出 `ui_layout_audit.json`、`window_layout_matrix.csv/json/md`；统一门禁 `[7/8]` 失败阻断。

**出口**

- `hs_win_k` 代码库 0 处（`hpdesk.c` 定义、`hs_apps.c` caret 调用均已删除）。
- 612 单元格（3 × 4 × 51）矩阵全绿，证据入 `docs/status/evidence-window-layout-l7-2026-12-04/`。
- `bash tools/gate.sh` 新增 `[7/8]` 布局审计并通过；failure 能阻断。

---

### 波次 D：体验打磨（P2，不阻塞发布）

**L8**

- COMPACT 左导航变抽屉/顶部下拉。
- 工具栏 WRAP、更多菜单。
- 4K/200% 下的最小尺寸和滚动条细节。
- 全屏 OVERLAY 控制条自动隐藏、边缘呼出。
- 图标字体、壁纸 Crossfade、主题取色回到 P1-6，不在本子路线内插队。

---

## 5. 依赖图

```
L0 规范
 ├─ L1 布局基础层 ─┐
 └─ L2 策略表 ────┴─ L3 Settings/Files 参考迁移
                         ├─ L4 Task Manager/Editor
                         ├─ L5 Image/Viewer/系统工具
                         └─ L6 全屏（至少等 L4/L5 一个稳定）
                                  └─ L7 静态门禁 + 矩阵
                                           └─ L8 打磨
```

**可并行**

- L1 与 L2 可并行（都只依赖规范）。
- L4 与 L5 可并行（都依赖 L3 的布局 API 和命中方式）。
- L7 的脚本可以先写 warning 模式，和 L4/L5 并行；迁移完成后再切 error。

**不可并行**

- L3 不能跳过 L1/L2；否则 Settings/Files 还会写回私有坐标。
- L6 不能早于 L3；否则全屏验证的是旧布局 bug。
- L7 error 模式不能早于 L5；否则门禁被存量调用打红，失去信号。

---

## 6. 里程碑与发布门槛

| 里程碑 | 内容 | 可对外展示 | 发布门槛 |
|---|---|---|---|
| M1 布局管理层就绪 | L1+L2 | 内部 | 构建通过；策略表覆盖现有窗口 |
| M2 参考窗口稳定 | L3 | Settings/Files 可演示 | 字号不变、命中一致、全量门禁 PASS |
| M3 高频应用覆盖 | L4/L5 完成 | Task Manager / Editor / Device / Disk / Log / Image / Viewer 可演示 | 默认/最小/最大化/滚动截图；L4、L5 证据已入目录 |
| M4 全屏可用 | L6 | Terminal/Image 全屏演示 | 进入/退出/最大化恢复 + 系统栏恢复 |
| M5 布局 v1 收口 | L7 | 可发布 | `hs_win_k`=0；矩阵全绿；统一门禁接入 |
| M6 体验打磨 | L8 | 可选 | 不阻塞 M5 |

**最小可发布集**：M2 + M3 的核心窗口 + M4 的 Terminal/Image 全屏 + M5 门禁。  
**不把 M6 当发布条件**：图标/Crossfade 可以后续补，不要拖住布局收口。

---

## 7. 粗估与资源

单人粗略工作量，按出口判据推进，不作为日历承诺：

| 工作包 | 粗估 | 说明 |
|---|---|---|
| L1 布局基础层 | 3–5 天 | 扩 `hs_ui`、令牌、自检；不迁应用 |
| L2 策略表 | 1–2 天 | 表结构 + WM 夹尺寸 + 构建检查 |
| L3 Settings/Files | 3–5 天 | 两窗口 + 三档截图 + 命中自检 |
| L4 Task Manager/Editor | 4–6 天 | 表格列/滚动、Editor 换行 |
| L5 Image/Viewer/系统工具 | 4–6 天 | FIT/滚动/表格列 |
| L6 全屏 | 5–7 天 | 状态机、系统栏、恢复、两个代表 |
| L7 门禁/矩阵 | 2–4 天 | 脚本 + 矩阵取证 |
| L8 打磨 | 3–5 天 | 非发布阻塞 |

**关键路径**：L1 → L3 → L4/L5 → L6 → L7。  
**可提前做的非关键路径**：L2、L7 脚本 warning 模式、证据目录模板。

---

## 8. 风险与对策

| ID | 风险 | 影响 | 对策 |
|---|---|---|---|
| R1 | `hs_ui` 扩展过度，变成约束求解器 | 开发慢、行为难预测 | 保持单遍盒模型；只做 min/max/scroll/columns/collapse，不做通用约束系统 |
| R2 | 滚动/裁剪与 surface 脏区冲突 | 画面残影、点击错位 | 滚动只改布局偏移；surface 尺寸变化单独重建；命中先减 scroll |
| R3 | 全屏状态恢复不全 | 顶栏/Dock 消失、窗口卡死 | 保存 `restore_rect/restore_state`；每次退出断言系统栏可见；Esc 兜底 |
| R4 | DPI 变化导致窗口跳变 | 用户设置缩放后窗口飞走 | 用 DIP 记录尺寸再换算；先做 100/125/150% 三档，不先做多屏混合 |
| R5 | 统一门禁带盘冒烟偶发失败 | 误判为布局回归 | 单次失败先看 `smoke32.log` 的 ext2/用例；重跑确认；不把偶发通过写成“已稳定” |
| R6 | 远端推送凭据失效 | 代码只在本地，无法交付 | 先恢复 GitHub 认证；不复用已暴露 PAT；推送前重跑门禁 |
| R7 | 一次迁太多应用 | 回归定位困难 | 按 L3→L4→L5 分批；每批独立证据和门禁 |

---

## 9. 度量指标

| 指标 | 当前 | 目标 |
|---|---|---:|
| 应用代码 `hs_win_k` 调用 | 18 | 0 |
| 使用 `hs_ui` 布局的应用 | 1（Settings 左导航） | 10 类窗口 |
| 有默认/最小尺寸策略的窗口 | 0（只有默认尺寸） | 10 类 |
| 尺寸分级覆盖 | 0 | COMPACT/REGULAR/WIDE/EXPANDED + SHORT/REGULAR/TALL |
| 全屏模式 | 0（仅枚举） | IMMERSIVE + CONTENT |
| 布局矩阵用例 | 0 | 3 分辨率 × 4 UI 缩放 × 4 窗口状态 × 核心应用 |
| 命中自检 | 1（Settings 导航） | 每个应用可点击区域 |

---

## 10. 立即可做的三件事

1. **L1-1**：把 `hs_ui_box_t` 扩到 min/max + 纵向 flex，先用一个不依赖应用的布局自检验证 600/780/1200 宽。
2. **L2-1**：把第 6 节应用策略表落成 C 结构体，先覆盖现有 10 类窗口；不要求立即改布局。
3. **L3-1**：Settings 的色板/卡片命中改为从布局结果取矩形，先消掉最后一处手算坐标；再迁 Files 列表。

完成这三件后再开 L4/L5；不要在策略表和布局层还没稳定时先迁 Task Manager。

---

## 11. 不要做

- 不要用“窗口外框放大”代替“内容布局自适应”。
- 不要给每个应用再写一个 `*_sc` 私有函数，绕过 `hs_ui`。
- 不要在 L3 未稳定前做全屏；全屏会放大同一批布局错误。
- 不要把图标字体、壁纸 Crossfade 塞进这条路线；它们属于 P1-6 的视觉增强。
- 不要在推送前只跑一次门禁；带盘冒烟有偶发失败，必须看日志并重跑。
- 不要因为 Settings 一张截图好看就宣布“窗口布局完成”；判据是矩阵和静态门禁。
