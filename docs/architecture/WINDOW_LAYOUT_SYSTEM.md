---
title: WINDOW_LAYOUT_SYSTEM
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: architecture
source_of_truth: 本文（布局策略）+ VISUAL_SPEC.md（视觉数值）+ user/apps/desk_shell/desk_shell.c 的 g_app_specs（64 位 ring3 现状）
supersedes: null
---

# Hepu OS 窗口布局与全屏规范

> **现状落地（2026-12-28 按源码校对）**
>
> - S4（2026-12-27）起 64 位桌面与窗口管理在 ring3 `desk_shell`（`user/apps/desk_shell/desk_shell.c`），应用内容在 `user/apps/k2apps/*_gui.c`（`libhepuui` 提供窗口内控件）；内核态 `kernel/shared/desktop/hs_ui.h` / `hpdesk.c` 的 box/约束引擎**已不在 64 位构建**（仅 32 位兜底），本文 §7/§8 的 `hs_ui_*` API 名与 §9 的 612 格门禁是那套旧实现的接口，ring3 尚未按同一 API 重写。
> - ring3 已把**策略表**落到 `desk_shell.c` 的 `g_app_specs`（9 个内置应用，实测串口 `[DESK-SHELL] app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7`，About 窗口 `layout app=ABOUT ... default=620x440 min=440x320 fs_modes=0x0 maximizable=1`）。§6 矩阵改为按 ring3 现状（9 个内置应用，字段与 `desk_app_spec_t` 一致）。
> - ring3 窗口规格含 `maximizable` 位（9 个内置应用均为 1）与 `fs_modes` 全屏位（只有 `DESK_FS_BIT_IMMERSIVE=0x1` 被 5 个内置应用使用，其余为 0）。`COMPACT` 尺寸分级在 k2apps 里只落了少量窄窗分支（如 `files_gui.c` 状态栏 `<640`、`terminal_gui.c` 页脚按宽度截断 `OPEN-DESK-TERM-COMPACT-01`），**不是本文 §4 的完整三档矩阵**；这属于未完成项，见 `OPEN_BUGS.md`。
> - 数值核对以 `docs/status/evidence-verify-head-2026-12-28/` 的实跑为准；策略数值以 `desk_shell.c` 的 `g_app_specs` 为准（若与本文不一致，本文需改）。

> 本文回答三个问题：**窗口变大时什么该变、什么不该变；不同窗口尺寸怎么分级；全屏和最大化到底是不是一回事。**
>
> 分工：`VISUAL_SPEC.md` 管“一个 DIP 值是多少”（字号、间距、圆角、控件高）；本文管“这些值在窗口缩放、最大化、全屏时如何参与布局”。两边的数值不得各写一份。

---

## 0. 一句话规则

**字体和控件尺寸只跟 UI DPI 走；窗口大小只改变可用空间；全屏是独立的布局状态，不是把窗口按比例放大。**

由此得到五条强制不变量：

1. 字号、行高、图标尺寸、圆角、控件高度**不得**是窗口宽度的函数。
2. 窗口变大只允许：增加可见列、增加留白、扩展弹性区域、换行、出现滚动条。
3. 窗口变小到区域下限时，必须切换紧凑布局或滚动，不允许把整页同比缩小。
4. 全屏必须进入明确的模式（沉浸/内容），不允许只把窗口拉到屏幕大小就算完成；工作区最大化是另一种状态，不冒充全屏。
5. 绘制矩形和命中矩形必须来自同一次布局结果，不允许 render 和 click 各算一套坐标。

任何新窗口、新面板、新弹层如果违反以上五条，视为未完成，不进入视觉基线。

---

## 1. 为什么需要这一层

### 1.1 现状问题

当前桌面不是没有缩放函数，而是只有一个**乘法器**，没有**布局管理层**：

| 现状 | 代码证据 | 后果 |
|---|---|---|
| 只有一个按窗口宽度缩放的公式 | `hs_win_k(w, base_w, v)`，应用代码 18 处调用，集中在 `hs_apps.c` 与 `hs_systools64.c` | 所有尺寸一起随窗口放大，字体也会变 |
| 每个应用有自己的私有缩放入口 | `SETK`、`f_sc`、`e_sc`、`MC`、`VC`、`SD`、`SK`、`SL`、`st_dev_sc/st_disk_sc/st_log_sc` | 同一种“内容区宽度”在不同 app 里含义不同，无法统一改规则 |
| 布局半成品只覆盖一个界面 | `hs_ui_box_t` 已支持 `fixed_w/flex/measure/hit`，但目前只用于 Settings 左侧导航 | 其余窗口仍手写 `x/y/w/h`，命中测试再写一遍 |
| 最小尺寸只有全局值 | resize 逻辑里 `minw=hs_sx(320)`、`minh=hs_sy(200)` | Settings、Editor、Log Viewer 没有各自的最小可用尺寸，缩到 320 宽会破坏内容 |
| 最大化有实现，全屏只有枚举 | `hs_window_maximize()` 拉满工作区；`HS_WINDOW_STATE_FULLSCREEN` 无几何、无切换入口 | “全屏”目前不是一个可验收的状态 |
| 没有尺寸分级 | 所有窗口只有“默认大小”，没有 compact/regular/wide 规则 | 同一套布局从小窗口硬撑到大窗口，只能靠比例缩放遮丑 |

### 1.2 已有基础

`hs_ui.h` 的 box 模型方向是对的，应作为统一入口扩展，而不是再建一套平行系统：

- 已有：容器矩形、内边距、子项间距、横/竖排列、`fixed_w`、`flex` 权重、`measure`、绘制回调、深度优先命中共用一棵树。
- 缺少：`min_w/min_h/max_w/max_h`、纵向 flex、滚动视口、换行、尺寸分级、全屏策略、区域折叠（compact 时导航变抽屉）、每应用策略表。
- 现状边界：`hs_ui_arrange()` 对横向 `flex` 只按剩余宽度分权重；没有“空间不足时切换布局”的判定。

### 1.3 设计目标与非目标

**目标**

- 所有浮动窗口的内容布局走同一套 box/constraint 规则。
- 每个应用有明确的默认尺寸、最小尺寸、可缩放能力、最大化/全屏资格。
- 同一份布局结果同时驱动绘制、命中、滚动条和焦点。
- 1080p/1440p/4K、100%/125%/150%/200% UI 缩放、窗口/最大化/全屏三种状态都能验收。

**非目标（本轮不做）**

- 不改合成器、Z 序、窗口阴影、圆角、壁纸管线。
- 不做多显示器 DPI 混合缩放；先保证单屏逻辑正确。
- 不做任意拖拽分栏的约束求解器；布局仍是单遍、可预测的盒模型。
- 不把每个应用都做成可全屏；全屏是资格，不是默认权利。

---

## 2. 坐标系与不变量

### 2.1 三套坐标

| 坐标 | 单位 | 用途 | 存储位置 |
|---|---|---|---|
| 物理像素 | px | 帧缓冲、窗口外框、鼠标、裁剪、合成 | `hs_window_t.x/y/width/height`、`gfx64_*` |
| DIP（逻辑像素） | dip | 字号、间距、控件高、区域最小宽、尺寸分级 | `VISUAL_SPEC.md`、布局约束、应用策略表 |
| 区域矩形 | px | 某次布局算出的绝对屏幕矩形 | `hs_ui_box_t.x/y/w/h`，只在一次布局生命周期内有效 |

换算：

```
physical = dip * g_ui_scale_pct / 100
dip      = physical * 100 / g_ui_scale_pct
```

DIP 只跟 UI 缩放档位走，**与窗口宽度、屏幕分辨率无关**。`1920×1080 @150%` 的逻辑画布是 `1280×720`，不是把 1920 再乘一次窗口比例。

### 2.2 强制不变量

**I1 字体独立**

```c
font_px = hs_ui_sx(HS_TEXT_BODY);      // 只依赖 UI scale
// 禁止：font_px = hs_win_k(w, 520, 12);
```

**I2 布局共用**

```
layout_result = hs_ui_arrange(root, client_rect)
render(layout_result)
hit_test(layout_result, mouse)
```

命中测试不得重新推导 `x = w->x + 156` 一类坐标。Settings 旧版 70px 点击偏移就是违反本条的实例。

**I3 窗口只给空间**

窗口变宽时允许变化的是：弹性区域宽度、可见列数、换行位置、留白、滚动范围。字号、行高、图标、圆角不允许变化。

**I4 全屏是状态**

全屏必须记录进入前的窗口矩形与状态，退出时精确恢复；不得把 `width=screen_width` 当作全屏的全部实现。

**I5 最小尺寸显式声明**

每个应用必须声明 `min_w_dip/min_h_dip`；窗口管理器在拖拽缩放、最大化恢复、DPI 切换时都要夹到这个下限，而不是只用一个全局 320×200。

---

## 3. 窗口分类与尺寸分级

### 3.1 窗口语义角色

现有 `hs_window_type_t` 只有 `PANEL/FLOATING/POPUP`，不足以表达“这个浮动窗口该不该全屏、该不该有最小尺寸”。目标模型增加窗口角色（不改变现有三种类型的合成语义）：

| 角色 | 例子 | 默认可缩放 | 默认最大化 | 默认全屏资格 |
|---|---|---|---|---|
| `DOCUMENT` | Files、Editor、Viewer | 是 | 是 | 沉浸/内容（按应用） |
| `UTILITY` | Settings、Task Manager、Device/Disk Manager | 是 | 是 | 默认无；Log 可选沉浸 |
| `MEDIA` | Image、未来的视频/演示 | 是 | 是 | 内容全屏 |
| `TERMINAL` | Terminal | 是 | 是 | 沉浸 |
| `DIALOG` | 确认框、输入框、错误框 | 否 | 否 | 否 |
| `POPUP` | 菜单、通知、候选条、取色面板 | 否 | 否 | 否 |
| `PANEL` | 顶栏、Dock、侧栏 | 由面板注册表决定 | 否 | 否 |

角色只决定默认策略；单个应用可以在策略表里显式覆盖，但必须在本文登记。

### 3.2 尺寸分级（按 DIP 客户区）

客户区 = 窗口外框去掉标题栏后的可用区域。分级用 DIP，不用物理像素，避免 150% 时同一窗口被误判成另一档。

**宽度级**

| 级别 | DIP 宽度 | 布局含义 |
|---|---|---|
| `COMPACT` | `< 600` | 单栏；导航折叠为顶部/抽屉；卡片单列；工具栏可换行 |
| `REGULAR` | `600–899` | 左栏 + 主内容；卡片单列或双列 |
| `WIDE` | `900–1279` | 左栏 + 主内容 + 辅助栏；列表多列 |
| `EXPANDED` | `>= 1280` | 多区域布局；允许常驻辅助面板、更多列 |

**高度级**

| 级别 | DIP 高度 | 布局含义 |
|---|---|---|
| `SHORT` | `< 480` | 隐藏非必要页脚；列表优先滚动；工具栏压缩 |
| `REGULAR` | `480–719` | 标准纵向布局 |
| `TALL` | `>= 720` | 可显示更多行、常驻状态区 |

**判定规则**

- 宽度、高度分别判定，不合成一个笼统的“大小”。
- 窗口进入全屏时仍按客户区 DIP 计算分级；全屏不是单独一套尺寸，只是客户区变大。
- 分级只决定布局分支，不决定字体大小。
- 最小尺寸必须保证至少一个 `COMPACT` 布局可用；低于最小尺寸时由 WM 拒绝，不由应用硬画。

### 3.3 默认与最小尺寸

下列为 DIP；创建窗口时通过 `hs_ui_sx/hs_ui_sy` 转物理像素。`min` 是客户区可用下限，不是外框。

| 应用 | 默认 | 最小 | 说明 |
|---|---:|---:|---|
| Settings | 600×560 | 480×440 | 左栏 120 + 内容最小 300 + 边距，纵向留出页脚 |
| Files | 780×500 | 560×360 | 树 140 + 列表至少两列 |
| Terminal | 720×460 | 480×300 | 至少 40×15 字符格 |
| Editor | 820×560 | 600×400 | gutter + 正文最小宽度 |
| Task Manager | 680×480 | 560×360 | 表头 + 至少四列 |
| Image | 680×520 | 400×300 | 画布可 FIT，工具栏固定 |
| Viewer（文本） | 600×480 | 420×320 | 正文可换行/滚动 |
| Device Manager | 720×520 | 600×400 | 三页签 + 列表 |
| Disk Manager | 720×540 | 600×400 | 表头 + 至少四列 |
| Log Viewer | 780×540 | 600×400 | 行号 + 消息列 |
| Dialog | 按内容 | 同默认 | 不缩放；最大 480 宽 |
| Popup | 按锚点 | 按内容 | 不参与窗口尺寸分级 |

> 以上数值是布局下限，不是新的裸像素常量。实现时进入应用策略表，由 `hs_ui_sx` 换算；`VISUAL_SPEC.md` 只登记视觉值，不重复登记窗口尺寸。
>
> **现状说明**：当前代码只落了各应用的默认窗口尺寸；`min_w/min_h`、策略表、尺寸分级和全屏均尚未接入。本表是目标契约，不能当作已有行为引用；迁移进度见第 10 节。

---

## 4. 区域布局策略

### 4.1 区域策略类型

一个窗口的内容由若干区域组成。每个区域必须声明一种策略，而不是直接写坐标。

| 策略 | 含义 | 典型区域 |
|---|---|---|
| `FIXED` | 固定 DIP 宽/高，不随窗口伸缩 | 左导航、工具栏、gutter、行号列、标题区、按钮区 |
| `FLEX` | 吃掉剩余空间，可设置最小/最大 | 主内容、列表、正文、画布容器 |
| `FIT` | 在 FLEX 区域内保持内容宽高比，居中或指定锚点 | 图片、视频、预览画布 |
| `SCROLL` | 视口固定，内容超出时滚动，不压缩内容 | 设置页、日志、长列表、编辑器正文 |
| `COLUMNS` | 按可用宽度决定列数，列宽有下限 | 文件列表、任务表、磁盘表 |
| `WRAP` | 子项按行换行 | 工具栏、色板、标签组 |
| `OVERLAY` | 浮在内容之上，不占布局流 | 全屏控件、浮动提示、视频控制条 |
| `COLLAPSE` | 空间不足时折叠成抽屉/按钮/隐藏 | 紧凑模式左导航、次要工具栏 |

### 4.2 组合规则

1. 一个窗口只能有一个根容器；根容器必须是 `ROW` 或 `COL`。
2. 固定区先分配，弹性区再分剩余；固定区之和超过可用宽度时，按 `COLLAPSE` 顺序折叠，不允许负宽度。
3. 每个 `FLEX` 区必须有 `min_w/min_h`；所有弹性区最小宽之和大于可用宽时，根布局切换到 `COMPACT` 分支。
4. `SCROLL` 只作用于自己的视口，滚动偏移不参与父布局；父布局变化时保留滚动锚点。
5. `FIT` 不改变控件尺寸，只改变内容绘制矩形；工具栏、按钮仍按 DIP。
6. `OVERLAY` 不参与命中优先级以外的布局；其命中区域必须显式登记，且在内容层之上。

### 4.3 空间不足时的优先级

从先到后折叠：

1. 次要说明文字、页脚、状态副行
2. 可选工具栏按钮（收进“更多”菜单）
3. 左导航（变抽屉/顶部下拉）
4. 辅助栏（变可切换页签）
5. 表格列（先隐藏低优先级列，再水平滚动）
6. 正文（换行或滚动，不缩小字号）

**绝不允许的兜底**：把整个内容树按比例缩小来塞进窗口。

### 4.4 滚动与裁切

- 列表、日志、设置页高度不足时必须出现滚动，不允许裁掉最后一行还不给滚动。
- 滚动条本身是 `FIXED` 宽度的覆盖层或独立列，命中区与视觉同源。
- Settings 屏幕页是首个 `SCROLL` 参考实现：视口为 `rx = content left`、`top = geom.ry`、`height = window bottom - 16 DIP`；内容按 `view_top - g_disp_scroll` 绘制，渲染前 `hs_clip_set(rx, view_top, cw, view_h)`，渲染后必须恢复 `hs_clip_set(w->x, w->y, w->width, w->height)`，不能直接 `hs_clip_disable()`。
- 滚轮必须在 `hs_systools_handle_wheel` / `hs_apps_handle_wheel` 之前消费；指针只在内容视口内才接管，否则会把滚轮漏给全局 UI 缩放。滚动后的点击统一用视口矩形守卫，不允许只判 `y >= button_y`。
- Settings 屏幕页控件（P1）：
  - 下拉字段、弹层和条目共用同一套 `hs_disp_scale_geom()` 几何；不允许绘制与命中各写一份坐标。弹层最后画在恢复整窗裁剪之后，覆盖内容与滚动条，不被内容视口裁切；底部放不下时向上翻，并夹在窗口内。
  - “高级缩放设置”是真实折叠，展开/收起改变内容总高，滚动上限必须随内容高度重算；不允许只换箭头字符。
  - 窗口阴影、光标主题使用真实开关控件并写回持久化配置。
  - 分辨率按钮只允许有一个应用入口 `hs_display_apply_res()`：有真实运行时模式表时立即切模式，同时写启动配置；没有 EDID/CRTC 或运行时模式表时只写配置并明确“重启后生效”，不得把重启生效伪装成已经切换。推荐行在没有 EDID 时必须显示“需要 EDID”，不得硬写 2560×1440。
  - 下拉打开时是键盘模态：仅当 Settings 窗口仍获得焦点才接管；`Up/Down/Enter/Esc` 由 `hpdesk_settings_display_key()` 在 IME、快捷键和 `shell64_run()` 之前消费，其他键也先吞掉，避免穿透到 shell。点 Settings 窗口外先收起下拉，本次点击继续交给目标窗口，不能留下一个不可见的全局键盘模态。
- 运行时分辨率切换（P2，仅 64 位 Bochs VBE/dispi）：
  - 模式表只接受 dispi ID `0xB0C0..0xB0C5`，当前固定四项 `1024×768 / 1280×720 / 1600×900 / 1920×1080`；没有 dispi 时 `g_disp_res_live=0`，按钮保持“写配置、重启生效”，不显示“立即切换”。
  - `gfx64_switch_runtime_mode()` 必须写 XRES/YRES/BPP=32/VIRT_W/VIRT_H、回读校验、确认 LFB BAR 未变；任一步失败恢复旧模式并返回非 0，由 UI 回退写配置并提示重启。
  - 切换成功后必须按新 pitch 同时清前台 LFB 与后台缓冲（`gfx64_clear_all()`），更新 `gfx_fb_info` 和桌面 `screen_width/height`，并重新取 `desk_surface_get()`；否则旧 pitch 数据会形成斜纹/残影，桌面表面宽度停留在旧分辨率。
  - 后台缓冲必须按支持的最大模式（`1920×1080×4`）一次分配；如果按启动的小模式分配，运行中切回大分辨率会越界写。
  - 屏幕尺寸变化不按比例重排窗口：最大化/全屏窗口铺满新屏幕，普通窗口超屏才缩到 `screen - 8 DIP` 并夹紧位置；字号仍只由 UI Scale 决定。窗口被夹紧后的位置不会在切回大分辨率时自动恢复，这是当前明确的取舍。
  - 壁纸缓存按新屏幕重建前必须先释放旧缓存；缓存上限取 `WP_CACHE_MAX_W=1280`（源图仅 512×288，放大到 1920 无明显损失），分配失败时铺主题底色，不能黑屏。
- 窗口尺寸变化时：
  - 列表保留第一个可见项的锚点；
  - 编辑器保证光标仍在视口内；
  - 图片保持缩放中心，不因窗口变化重置；
  - 设置页保留当前页签与滚动位置。

---

## 5. 全屏规范

### 5.1 窗口状态与全屏模式

现有 `hs_window_state_t` 已有 `NORMAL/MINIMIZED/MAXIMIZED/FULLSCREEN` 四态；本文再增加一个独立的 `fullscreen_mode`，避免把“工作区最大化”和两种全屏混为一谈：

```c
typedef enum {
    HS_FS_NONE = 0,
    HS_FS_IMMERSIVE,      /* 整屏；保留应用工具栏 */
    HS_FS_CONTENT         /* 整屏；隐藏应用工具栏，只留 OVERLAY 控件 */
} hs_fullscreen_mode_t;
```

关系：

- `state = HS_WINDOW_STATE_MAXIMIZED`：工作区最大化，顶栏/Dock 仍在，`fullscreen_mode = HS_FS_NONE`。
- `state = HS_WINDOW_STATE_FULLSCREEN`：必须同时带 `HS_FS_IMMERSIVE` 或 `HS_FS_CONTENT`。
- 不允许 `state = FULLSCREEN` 且 `fullscreen_mode = HS_FS_NONE` 的“裸全屏”。

| 状态 | 客户区 | 系统顶栏/Dock | 窗口标题栏 | 应用工具栏 | 用途 |
|---|---|---|---|---|---|
| `NORMAL` | 用户矩形 | 显示 | 显示 | 显示 | 默认 |
| `MAXIMIZED`（工作区最大化） | 屏幕减去顶/底栏 | 显示 | 显示 | 显示 | 日常放大，不是全屏 |
| `FULLSCREEN` + `HS_FS_IMMERSIVE`（沉浸全屏） | 整个屏幕 | 隐藏 | 隐藏 | 保留，可自动隐藏 | 编辑、终端、文件、日志 |
| `FULLSCREEN` + `HS_FS_CONTENT`（内容全屏） | 整个屏幕 | 隐藏 | 隐藏 | 隐藏，只留临时 OVERLAY | 图片、视频、演示 |

`MAXIMIZED` 继续沿用现有 `hs_window_maximize()`：`x=0, y=HS_PANEL_HEIGHT, w=screen_w, h=screen_h-2*HS_PANEL_HEIGHT`。它不隐藏系统栏，不得被称为全屏。

### 5.2 全屏资格

不是所有窗口都能全屏。资格由应用策略表声明：

| 应用 | 最大化 | 全屏模式 | 备注 |
|---|---|---|---|
| Settings | 是 | 无 | 设置不需要占满屏幕；保持可切回其他窗口 |
| Files | 是 | 沉浸 | 大屏浏览多列；退出后恢复原矩形 |
| Terminal | 是 | 沉浸 | 字符网格随客户区变大，字号不变 |
| Editor | 是 | 沉浸 | 工具栏保留；正文扩展 |
| Task Manager | 是 | 沉浸（可选） | 表格多列；不是默认入口 |
| Image | 是 | 内容 | 画布 FIT；工具栏 OVERLAY 自动隐藏 |
| Viewer（文本） | 是 | 沉浸 | 保留查找/翻页工具 |
| Device Manager | 是 | 无 | 工具窗口，保持窗口化 |
| Disk Manager | 是 | 无 | 工具窗口，保持窗口化 |
| Log Viewer | 是 | 沉浸 | 长日志阅读 |
| Dialog | 否 | 无 | 永远在宿主之上，窗口化 |
| Popup | 否 | 无 | 跟随锚点，不参与全屏 |

未登记的应用默认：可最大化、不可全屏。新增全屏资格必须改本文和应用策略表，不能由应用自己调用私有 API 绕过。

### 5.3 进入与退出

- 进入入口：标题栏按钮/窗口菜单；组合键在输入层支持修饰键后统一分配。
- **不要复用 F11**：当前 F11 已被 Files 占用，全屏快捷键必须另选，避免再次出现“按键语义冲突”。
- 退出：`Esc` 优先退出全屏；应用若需要 `Esc` 做别的操作，必须在策略表声明并提供一个可见退出按钮。
- 进入前保存：`restore_rect`（normal 矩形）、`restore_state`（NORMAL/MAXIMIZED）。
- 退出后恢复：先恢复矩形，再恢复状态；如果进入前是 `MAXIMIZED`，退出全屏应回到最大化，而不是普通窗口。
- 关闭全屏窗口：直接销毁，不恢复；不得留下黑屏或系统栏不回来。

### 5.4 全屏时的系统行为

- `HS_FS_IMMERSIVE`：隐藏顶栏、Dock、桌面时钟、天气、侧栏；通知以 OVERLAY 形式短暂显示，紧急通知仍可见。
- `HS_FS_CONTENT`：在沉浸隐藏基础上再隐藏应用工具栏；鼠标移动到屏幕边缘或按下约定键时临时显示控制条，3 秒无操作自动隐藏。
- 模态对话框：仍以窗口化形式浮在全屏窗口之上；关闭后回到全屏，不强制退出。
- 多窗口：P2 最小实现只保证“一个全屏窗口 + 模态层”；任务切换、分屏、多个全屏窗口的完整策略另行设计，不在本轮宣称完成。
- 输入法候选条、通知、右键菜单：属于 OVERLAY 层，坐标相对屏幕，但必须被全屏窗口的裁剪/层级正确覆盖。
- 锁屏/解锁：全屏状态保留；解锁后恢复全屏，不自动降级为普通窗口。

### 5.5 全屏布局规则

- 客户区变为整屏后重新计算尺寸分级，不沿用普通窗口的缓存矩形。
- 字号、图标、行高不变；只增加列数、行数、画布尺寸、留白。
- `HS_FS_CONTENT` 的画布使用 `FIT`，不得拉伸变形；FIT 的可用区是**可见屏幕**（如 1920×1080），不是全屏窗口为了移出标题栏而扩展到的 1106 高。画布留白用黑色底色，不露出浅色窗口底；工具栏 OVERLAY 不占画布布局。
- 退出全屏时重新布局一次，不把全屏布局的列数/滚动偏移直接带回普通窗口。

---

## 6. 应用策略矩阵

这张表是应用窗口的**唯一策略登记处**。新增应用或改变行为，先改这里，再改代码。

| 应用（ring3 二进制） | 默认(DIP) | 最小(DIP) | fs_modes 全屏位 | maximizable | launcher_rank / dock_rank | 备注 |
|---|---|---:|---:|---|---|---|---|
| Terminal（terminal_gui.elf） | 720×460 | 480×300 | 0x1 沉浸 | 1 | 1 / 1 | 字符网格；页脚按宽度截断（OPEN-DESK-TERM-COMPACT-01） |
| Files（files_gui.elf） | 780×500 | 560×360 | 0x1 沉浸 | 1 | 2 / 2 | 状态栏 <640 走窄窗单行（OPEN-DESK-FILES-COMPACT-01） |
| Tasks（tasks_gui.elf） | 680×480 | 560×360 | 0 无 | 1 | 8 / 0 | 表格滚动；不进 Dock |
| Settings（settings_gui.elf） | 600×560 | 480×440 | 0 无 | 1 | 4 / 4 | 左导航内容；顶栏名 FULL/COMPACT/HIDDEN 是布局选项，与窗口宽度分级无关 |
| Notes（notes_gui.elf） | 560×460 | 400×320 | 0x1 沉浸 | 1 | 7 / 7 | 旧矩阵没有的笔记应用 |
| Calculator（calculator_gui.elf） | 340×440 | 300×380 | 0 无 | 1 | 6 / 6 | 固定小窗 |
| Editor（editor_gui.elf） | 820×560 | 600×400 | 0x1 沉浸 | 1 | 5 / 5 | 正文滚动/换行 |
| About（about_gui.elf） | 620×440 | 440×320 | 0 无 | 1 | 10 / 8 | 版本/系统信息 |
| System Tools（systools_gui.elf） | 760×500 | 600×400 | 0x1 沉浸 | 1 | 11 / 0 | 合并旧 Device Manager/Disk Manager/Log Viewer，保留 LogViewer 沉浸全屏位；不进 Dock |

> 与旧矩阵的对应：旧 10 个应用（另 Dialog/Popup 两类非独立应用）中，Image / Viewer 未作为独立 ring3 内置应用存在；Device Manager / Disk Manager / Log Viewer 收进 System Tools；新增 Notes。全屏位只剩 `DESK_FS_BIT_IMMERSIVE`（1）；`DESK_FS_BIT_CONTENT`（2）仍保留语义但当前内置项没有仅 CONTENT 的应用。`dock_rank=0` 表示不进 Dock（Tasks、System Tools）；`launcher_rank` 是启动器排序；`N_BUILTIN_APPS=9`。路径 `g_app_paths` 对应 `/bin/<name>_gui.elf`。默认/最小尺寸与原 §6 一致；「尺寸分级行为」在 ring3 只落了少量窄窗分支，COMPACT/REGULAR/WIDE 完整细则仍是设计目标（见顶部说明与 OPEN_BUGS）。

**通用规则**

- 所有固定区宽度按 DIP 计算；所有弹性区必须有最小宽度。
- `COMPACT` 不是“缩小版”，是另一套布局分支；不得用 `hs_win_k` 把普通布局压小。
- 表格类应用在 `COMPACT` 下优先隐藏低优先级列，再允许水平滚动；不允许把单元格字号缩小。
- 工具类应用（Settings、Device/Disk）默认不提供全屏，避免用户误以为工具窗口必须占满屏幕。

---

## 7. 设计令牌与布局 API

### 7.1 语义令牌

`VISUAL_SPEC.md` 已登记一套间距/圆角/图标/控件高；本文补充**窗口布局必须使用的语义令牌**。所有值单位 DIP，统一由 `hs_ui_sx/hs_ui_sy` 换算。

| 类别 | 令牌 | 用途 |
|---|---|---|
| 字体 | `HS_TEXT_TITLE` / `HS_TEXT_BODY` / `HS_TEXT_CAPTION` / `HS_TEXT_MONO` | 标题、正文、辅助说明、等宽 |
| 行高 | `HS_LINE_TIGHT` / `HS_LINE_BODY` / `HS_LINE_RELAXED` | 列表行、正文、表单 |
| 控件 | `HS_CONTROL_S/M/L` | 按钮、输入框、页签 |
| 间距 | `HS_SP_XS/S/M/L/XL/2XL` | 内边距、区块间距 |
| 窗口 | `HS_TITLE_H` / `HS_NAV_W` / `HS_GUTTER_W` / `HS_CARD_MIN_W` | 标题栏、左导航、编辑器 gutter、卡片下限 |
| 滚动 | `HS_SCROLLBAR_W` | 滚动条 |
| 全屏 | `HS_FS_OVERLAY_H` | 内容全屏临时控制条高度 |

**禁止**：在应用渲染代码里写 `hs_s(28)`、`hs_ui_sx(300)` 这类裸值；必须引用语义令牌或应用策略字段。

### 7.2 目标类型（P1 落地）

在 `hs_ui.h` 现有 box 基础上扩展，不新建平行布局系统：

```c
typedef enum {
    HS_REGION_FIXED = 0,
    HS_REGION_FLEX,
    HS_REGION_FIT,
    HS_REGION_SCROLL,
    HS_REGION_COLUMNS,
    HS_REGION_OVERLAY,
    HS_REGION_COLLAPSE
} hs_region_policy_t;

typedef struct {
    int min_w, min_h;          /* DIP；0 表示无约束 */
    int max_w, max_h;          /* DIP；0 表示无约束 */
    int basis_w, basis_h;      /* DIP；FIXED 的基准尺寸 */
    hs_region_policy_t policy;
    int flex;                  /* FLEX 权重 */
    int wrap;                  /* WRAP 子项间距 */
} hs_region_constraint_t;

typedef struct {
    int client_w, client_h;    /* 物理像素 */
    int scale_pct;             /* UI DPI */
    int client_w_dip, client_h_dip;
    int width_class;           /* COMPACT..EXPANDED */
    int height_class;          /* SHORT..TALL */
    hs_window_state_t state;   /* NORMAL/MAXIMIZED/FULLSCREEN */
    int fullscreen_mode;       /* NONE/IMMERSIVE/CONTENT */
} hs_layout_ctx_t;
```

`hs_ui_box_t` 增加：`constraint`、`policy`、`scroll_x/scroll_y`、`visible`、`role`。`hs_ui_arrange()` 的职责从“按 fixed/flex 排一排”扩展为“先按策略分固定/弹性，再处理最小/最大、折叠、滚动视口”。

### 7.3 应用策略表

每个应用不再自己声明 `base_w`，而是登记一条：

```c
typedef struct {
    const char *app_name;
    hs_window_role_t role;
    int default_w_dip, default_h_dip;
    int min_w_dip, min_h_dip;
    int resizable;
    int maximizable;
    int fullscreen_modes;      /* bitmask: IMMERSIVE/CONTENT */
} hs_app_layout_spec_t;
```

窗口创建、WM 夹最小尺寸、标题栏按钮可用性、全屏菜单项都由这张表驱动。

### 7.4 绘制与命中同源

```c
hs_ui_layout_result_t layout;
hs_ui_arrange(root, client_x, client_y, client_w, client_h, &layout);
hs_ui_paint(root, &layout);
hs_ui_hit_result_t hit = hs_ui_hit(root, &layout, mouse_x, mouse_y);
```

要求：

- 任何可点击元素必须是一个有 `tag` 的 box；禁止在 `handle_click` 里重新手算矩形。
- 滚动后命中坐标先减去 `scroll_x/scroll_y`，再进入子项树。
- 全屏 OVERLAY 控件也是 box，层级高于内容层，命中先查 OVERLAY。
- 现有 `hs_ui_hit()` 的深度优先逻辑保留，但命中结果要携带 `local_x/local_y`，供滑块、列表行使用。
- 文本宽度必须用字体实测（`gfx64_measure_text()`），禁止 `font_size * strlen()` 估宽；按钮宽度、文本省略和相邻控件让位都基于实测宽度。
- 单行工具栏文本必须按可用宽度省略；长路径/长文件名不得压到相邻按钮。Files 路径栏由 `f_pathbar_geom()` 统一计算路径、Search、USB 矩形，`f_ellipsize()` 负责省略；禁止在渲染和点击里各算一套。

### 7.5 禁用规则

- 应用代码禁止新增 `hs_win_k` 调用；该函数已在 L7 连同定义从代码库删除，本文只保留历史说明。
- 应用代码禁止自己写字体像素值；字体只能来自语义令牌。
- 应用代码禁止在 `render` 里计算“窗口宽度 / 基准宽度”的比例；窗口比例只允许布局引擎使用。
- 新增窗口如果没有 `hs_app_layout_spec_t` 条目，构建门禁直接失败。

---

## 8. 生命周期

### 8.1 创建

1. 从应用策略表取默认 DIP 尺寸，换算为物理像素。
2. 由 WM 夹到屏幕工作区和最小尺寸。
3. 创建 surface，首次布局得到一个 `hs_ui_layout_result_t`。
4. 首次绘制和首次命中都使用这份结果。

### 8.2 拖拽缩放

1. WM 先按应用 `min_w/min_h` 夹住外框。
2. 内容区尺寸变化 → 重新计算 `hs_layout_ctx_t` 的尺寸分级。
3. 只重排，不重建字体、不改变 DPI。
4. 保留滚动锚点、选择、光标可见性。
5. 标记内容脏区；surface 尺寸变化时重建。

### 8.3 最大化/还原

- 最大化前保存 `prev_x/prev_y/prev_w/prev_h`（现有字段）。
- 最大化客户区 = 屏幕工作区；尺寸分级按新的 DIP 客户区重算。
- 还原使用保存矩形，不重新推导“默认尺寸”。
- 最大化状态下的拖拽边缘不改变窗口尺寸；标题栏双击/按钮负责切换。

### 8.4 DPI 变化

当前窗口几何以物理像素保存。DPI 变化时：

1. 记录旧 DPI 下的 DIP 尺寸 `old_w_dip = width*100/old_scale`。
2. 按新 DPI 换算新的物理默认/最小尺寸。
3. 保持窗口左上角在工作区内，宽度按 DIP 尺寸换算后夹到屏幕。
4. 重新加载字体度量与令牌，重新布局。
5. 不使用窗口比例补算字体。

> 长期目标是把窗口几何改为 DIP 存储；在迁移完成前，上述换算是唯一允许的兼容路径。

### 8.5 全屏

见第 5 节。实现时必须新增 `hs_window_set_fullscreen(win, mode)` 和 `hs_window_exit_fullscreen(win)`，不能由应用直接改 `w->width/height`。

### 8.6 弹层与模态

- `POPUP` 不参与窗口尺寸分级，位置由锚点矩形推导；超出屏幕时翻转。
- `DIALOG` 宽度由内容测量，最大 480 DIP；按钮区固定底部；正文超出时滚动。
- 模态层命中优先于全屏内容层；关闭后焦点回到原窗口。
- 通知、输入法候选条、右键菜单都按 OVERLAY 处理，不得改变主窗口布局。

---

## 9. 验收矩阵

### 9.1 环境矩阵

| 维度 | 档位 |
|---|---|
| 分辨率 | 1920×1080、2560×1440、3840×2160 |
| UI 缩放 | 100%、125%、150%、200% |
| 窗口状态 | 默认、最小、宽窗口、最大化、沉浸全屏、内容全屏 |
| 应用 | Settings、Files、Terminal、Editor、Task Manager、Image、Viewer、Device/Disk/Log |

### 9.2 必测断言

1. **字号稳定**：同一 UI 缩放下，600 宽与 1200 宽的 Settings 正文字号像素值一致。
2. **无溢出**：最小尺寸下不出现负宽、内容越界、按钮被裁。
3. **命中一致**：随机点击每个可交互 box 的中心，命中 tag 与绘制 tag 一致；Settings 色板、Files 行、表格列至少各测一处。
4. **滚动正确**：缩小高度后出现滚动，滚到底最后一项完整可见；扩大后滚动范围收敛。
5. **全屏恢复**：普通 → 全屏 → 普通，矩形误差 0；最大化 → 全屏 → 最大化，状态正确。
6. **系统栏**：沉浸全屏隐藏顶栏/Dock；退出后全部恢复；内容全屏退出后工具栏恢复。
7. **无静态违规**：应用代码中 `hs_win_k` 调用数为 0；新增窗口都有策略表条目。

### 9.3 自动化建议

- `tools/regress/window_layout_matrix.sh`：一次跑静态审计 + 612 单元格 DIP 矩阵，输出 CSV/JSON/Markdown；1080p 关键档位另用 QEMU 截图验证（L7 已做 200%）。
- `tools/window_layout_matrix.py`：3 分辨率 × 4 缩放 × 默认/最小/加宽/最大化/全屏；无全屏位应用跳过，共 612 格。
- `tools/audit_ui_layout.py`：静态检查
  - 应用代码出现 `hs_win_k` → ERROR（已清零）
  - 新窗口创建没有 `hs_app_layout_spec_t` 条目 → ERROR
  - 最小尺寸大于默认、全屏位非法、策略表超过窗口槽位 → ERROR
  - 旧式“字号/行高 = 窗口宽高比例” → WARN
  - 内容全屏 FIT 不使用可见屏幕 W/H → ERROR
  - Terminal caret 仍用窗口高度 / 340 → ERROR
  - 裸字体像素值、可点击 box 无 tag 留作 L8 静态规则
- 视觉基线比较继续用 `desktop_visual.sh` / `compare_visual.py`；布局矩阵补充尺寸与命中，不替代像素基线。

### 9.4 证据要求

每个应用至少保留：

- 默认尺寸整屏
- 最小尺寸整屏
- 宽窗口/最大化整屏
- 全屏（有资格的应用）
- 布局摘要串口摘录
- 命中自检结果

证据目录按 `docs/status/evidence-<topic>-<date>/` 归档，README 写清命令、版本、镜像和哈希。

---

## 10. 迁移路线

### Phase 0：冻结规则（本轮）

- 本文生效；新增 UI 代码不得使用 `hs_win_k` 做字体/控件缩放。
- `VISUAL_SPEC.md` 增加本文链接；应用策略表先作为设计基线，不要求立即改码。
- 退出条件：文档评审通过；现有窗口清单与默认尺寸无遗漏。

### Phase 1：布局引擎与令牌

- 扩展 `hs_ui_box_t`：min/max、纵向 flex、scroll、collapse、尺寸分级。
- 建立 `hs_ui_metrics` 语义令牌；Settings/Files 首批迁移。
- 退出条件：Settings、Files 在 600/780/1200 宽下字号不变、无溢出、命中自检通过。

### Phase 2：应用迁移

- 按 Task Manager → Editor → Image/Viewer → Device/Disk/Log 的顺序迁移。
- 每迁一个应用，删除其私有 `*_sc`/`MC`/`VC` 入口。
- 退出条件：应用代码 `hs_win_k` 调用为 0；所有默认/最小尺寸来自策略表。

### Phase 3：全屏

- 实现 `hs_window_set_fullscreen()`、退出恢复、系统栏隐藏/恢复、OVERLAY 控制条。
- 先做 Terminal/Image 两个代表：一个沉浸、一个内容。
- 退出条件：普通→全屏→普通、最大化→全屏→最大化均通过；系统栏恢复。

### Phase 4：门禁与基线

- 接入 `window_layout_matrix.sh` + `audit_ui_layout.py`。
- 统一门禁增加布局审计；新增窗口缺策略表直接失败。
- 退出条件：矩阵全绿；证据入 `docs/status/`；`VISUAL_SPEC` 与本文无重复数值。

### 当前状态（2026-12-04）

| 项 | 状态 |
|---|---|
| `hs_ui_box_t` 基础布局/命中 | L1 已扩展：min/max、纵向 flex、scroll、collapse、尺寸分级；38 项主机测试通过 |
| Settings 左栏固定 + 内容铺开 | 已完成（`ff3a0d9`）；L3 内容几何与色板绘制/命中共用 `hs_settings_geom()` |
| Files 固定字号/行高 | 已完成；L3 树/列表分栏由 `f_split_layout()` 统一计算 |
| Terminal 固定 16px | 已完成 |
| `hs_win_k` 从应用代码移除 | L7 已清零：函数定义与 Terminal caret 比例公式删除；caret 改走 `hs_ui_sx(16)` + `t_measure_text()` |
| 应用策略表/最小尺寸 | L2 已完成，Generic + 10 类窗口共 11 条；创建和缩放读取每窗口下限 |
| 尺寸分级/滚动/折叠 | L1 已具备；Task Manager 已接入 `<600 DIP` 折叠 PRIO/CORE/TIME |
| Task Manager / Editor 迁移 | L4 已完成；证据见 `docs/status/evidence-window-layout-l4-2026-12-03/` |
| Device/Disk/Log 迁移 | L5 已完成：`st_u()/st_content()/st_dev_tab_rect()` 统一几何，绘制与命中共源 |
| Image/Viewer 迁移 | L5 已完成：`VC(v)=hs_ui_sx(v)`，删除 `v_base_w`；FIT 等比、文本滚动和最小尺寸已取证 |
| 窗口 surface 位图绘制 | L5 通用修复：RGBA blit 写入 surface 缓冲并改为帧缓冲字节序，修复空白与红蓝互换 |
| 全屏模式与恢复 | L6 已完成：`IMMERSIVE/CONTENT` 两态、`restore_rect/state`、系统栏隐藏/恢复、`F8`/`Esc`、标题栏第 4 按钮、单全屏约束；Terminal/Image/Viewer 已运行时取证 |
| 内容全屏 OVERLAY | L6 已完成：内容全屏不常驻工具栏，鼠标到屏幕上缘临时显示文件名与退出提示，3 秒无移动自动隐藏 |
| 布局矩阵门禁 | L7 已完成：`tools/audit_ui_layout.py` + `tools/window_layout_matrix.py`；612 单元格全绿，统一门禁 `[7/8]` 接入 |
| L5 证据 | `docs/status/evidence-window-layout-l5-2026-12-04/` |
| L6 证据 | `docs/status/evidence-window-layout-l6-2026-12-04/` |
| L7 证据 | `docs/status/evidence-window-layout-l7-2026-12-04/` |

---

## 11. 文档边界

| 文档 | 负责 |
|---|---|
| `VISUAL_SPEC.md` | DIP 数值：间距、圆角、图标、控件高、字体层级 |
| 本文 | 尺寸分级、区域策略、最小尺寸、最大化/全屏、命中一致性、验收矩阵 |
| `DESKTOP_SHELL.md` | 桌面外壳整体架构、窗口管理器、面板、参考实现路线 |
| `ARCHITECTURE_LAYERS.md` | 图形/桌面/应用分层与调用链 |
| `hs_ui.h` / `hs_ui.c` | 布局盒模型的代码契约；实现必须服从本文 |
| 应用策略表（代码） | 每个应用的默认/最小/可缩放/全屏资格，本文第 6 节是其设计源 |

**维护规则**

1. 新增应用或改变窗口行为：先改本文第 3、6 节，再改代码。
2. 新增视觉数值：先改 `VISUAL_SPEC.md`，再改令牌。
3. 本文不复制具体像素值；所有数值引用 `VISUAL_SPEC` 或策略表。
4. 任何“临时按窗口比例缩放”的补丁必须在本节登记例外、负责人和移除日期，否则不允许合入。
