---
title: P2-1b Files 高级能力（多标签/目录树/快捷目录/递归搜索/拖拽）与 JPEG 解码/壁纸
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/k2apps/files_gui.c
---

# P2-1b：Files 高级能力与 JPEG 解码/壁纸（`OPEN-DESK-APPS-02` 收口）

> 范围：对照 hpdesk `hs_apps.c` 1140–4065 的 Files 高级能力，补齐 ring3 `files_gui.c` 的多标签、左侧目录树、快捷目录钉选、递归搜索、拖拽移动（文件/目录）、JPEG 缩略图与 JPEG 查看器；新增 ring3 共用 JPEG 解码器 `wp_jpeg.*`，接入 `desk_shell` JPEG 壁纸与镜像资源 `wallpaper-2.jpg`。
> 结论：**P2-1b 已实现、构建、双门禁与 QEMU 宽窗/持久化/200% 紧凑验证完成**；`OPEN-DESK-APPS-02`（内置应用 P1+P2 深度对齐）随之收口。200% compact 页脚截断登记为 `OPEN-DESK-FILES-COMPACT-01`（P3），目录树/列表无鼠标滚轮仍受 `OPEN-DESK-WHEEL-01`（P2）限制。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/apps/desk_shell/wp_jpeg.h` | 新增共用 JPEG 解码接口：`wp_jpeg_image_t{width,height,pixels(RGBA8888)}`、`wp_jpeg_decode_file()`（0 成功 / -1 读失败 / -2 非 JPEG 或解码失败 / -3 尺寸超限）、`wp_jpeg_rgb_at()`。 |
| `user/apps/desk_shell/wp_jpeg.c` | 新增 126 行 ring3 JPEG 解码器：魔数 `FF D8 FF` 检查、输入上限 2 MB、输出上限 1600×900、`SYS_BRK` 按需 16 MB 解码 arena（每次 `wp_jpeg_decode_file` 重置，`wpj_alloc/free/realloc_sized` 供 stb 使用），成功串口 `[WP-JPEG] decoded file=... WxH arena=...KB`。 |
| `user/apps/desk_shell/wp_jpeg_stb.c` | 新增 60 行 stb_image JPEG-only 编译单元：`STBI_ONLY_JPEG`、`STBI_NO_*`、`STBI_MAX_DIMENSIONS=1600`、`STBI_NO_SIMD`、无 stdio；不引入 `ulib.h`，内存走 `wpj_*` arena；输出 4 通道。 |
| `user/apps/k2apps/files_gui.c` | 3772 行（+1186 行）：接入 P2-1b 高级 Files 功能（见 §3）并保留 P1-3 列表/网格、排序、过滤、多选、复制/删除进度、右键、属性 chmod、查看器与 Editor 交接。 |
| `user/apps/desk_shell/desk_shell.c` | 新增 `g_wp_jpg_paths[3]` / `g_wp_jpeg_img` / `g_wp_img_kind`（0 无 / 1 PNG / 2 JPEG）；`ensure_png_source()` 先按编号试 `.jpg`，再试 `.png`，PNG 打开/解码失败再按魔数试一次 JPEG；`wp_source_dims`/`wp_rgb_at_source`/`build_bg_cache` 按 kind 走 JPEG 像素；日志 `wallpaper JPEG style=... path=... ok WxH`，失败回退渐变。 |
| `user/Makefile` | 新增 `wp_jpeg.o` / `wp_jpeg_stb.o` 规则与头依赖；`udesk64.elf` 与 `files_gui.elf`（`K2_EXTRA_files_gui`）均链接 `wp_png + wp_jpeg + wp_jpeg_stb`。 |
| `tools/make_single_img64.sh` | 有循环与 debugfs 两条构建分支都把 `assets/samples/wallpaper-2.jpg` 写入镜像 `/usr/share/wallpapers/wallpaper-2.jpg`。 |
| `assets/samples/wallpaper-2.jpg` | 189,609 B，SANTORINI（style=2）JPEG 壁纸资源，随镜像发布。 |

## 2. JPEG 解码与壁纸

- **共用解码器**：`wp_jpeg.c` 对壁纸与 Files 缩略图/查看器同源；只接受 JPEG 流（魔数检查），单文件 ≤ 2 MB，解码尺寸 ≤ 1600×900，RGBA8888。arena 固定 16 MB，首次调用用 `SYS_BRK` 申请；每次 `wp_jpeg_decode_file` 从 0 重置，调用方在 arena 被下一次解码覆盖前把像素拷入自己的缓存（缩略图 48×36 RGBA 槽；查看器保留到关闭）。
- **壁纸优先级**：`desk_shell` 对 style 0/1/2 先查找 `/usr/share/wallpapers/wallpaper[-1|-2].jpg`，成功即 JPEG；否则走原 PNG；若 `.png` 实际是 JPEG 内容，则再按魔数尝试 JPEG。`wallpaper-2.jpg` 覆盖默认的 style=2（SANTORINI），其他 style 无 `.jpg` 时仍使用 PNG；解码失败仍回退主题渐变并打印 `png_rc/jpg_rc`。
- **实测**：最终镜像启动日志 `[WP-JPEG] decoded file=/usr/share/wallpapers/wallpaper-2.jpg 1600x900 arena=7803KB` → `[DESK-SHELL] wallpaper JPEG style=SANTORINI path=/usr/share/wallpapers/wallpaper-2.jpg ok 1600x900`；解锁后桌面背景为真实 JPEG 悬崖城景（截图 01）。

## 3. Files P2-1b 功能

- **多标签（`TAB_MAX=4`）**：每标签保存 path、scroll、grid_view、sort_mode/sort_desc、filter/filter_len；顶部标签条鼠标点击切换/关闭/新建，键盘 `T` 新建、`X` 关闭当前、`1..4` 切换；第 5 个新建被拒并打印 `tab new rejected max=4`、toast `MAX 4 TABS`；关闭/新建后当前标签计数与内容正确。实测 4 标签并存、关闭回 3、切换恢复各自路径。
- **左侧目录树（`TREE_MAX=64`，`TREE_W=136`，`TREE_ROW_H=19`）**：`tree_sync()` 保留已展开路径并恢复；`tree_reveal_current()` 展开当前路径并在末尾再展开最终节点、按子树末尾调整 `g_tree_scroll`（`/usr`、`/usr/share` 深路径子目录可见）；点击行箭头展开/收起、点击标签导航（日志 `tree toggle row=... exp=...`、`tree click row=... path=...`）。宽窗（TREE 可见）显示；200% compact 隐藏树给列表让宽。
- **目录树手动滚动**：因 ring3 输入 ABI 无滚轮字段（`OPEN-DESK-WHEEL-01`），当最后指针位置在树矩形内时，`Up/Down/PgUp/PgDn/Home/End` 滚动树并打印 `[FILES-GUI] tree scroll=... n=... vis=...`；指针不在树上时同键仍滚动文件列表。200% compact 下树隐藏，使用列表键盘滚动。
- **快捷目录**：默认 `/`、`/usr`、`/fonts`、`/usr/share`；`/hs-quick.txt` 文本逐行持久化，上限 `QUICK_MAX=6`；路径栏 `+` 钉选当前目录/已钉选时为移除，点击 pill 导航；日志 `quick pin path=... n=...`。实测钉选 `/data/work` 后写盘（dump 5 行路径），非快照 QEMU 退出冷启后快捷条仍出现 `work` pill（截图 24），点击可回到 `/data/work`。
- **递归搜索**：`/` 打开 `SEARCH (RECURSIVE)` 输入（Esc 取消）；Enter 后 `run_search(q)` 以当前目录为根 BFS（`SEARCH_MAX_DIRS=64` 目录、每目录至多 64 项、结果上限 `MAX_ENT=96`，相对路径名最长 63 B，超限 `trunc=1`），支持对结果打开/属性/复制/移动/删除；路径栏 `SEARCH: q IN root`，页脚 `SEARCH(n) DIRS d`，Esc 退出搜索回原目录。实测 `/data/work` 搜 `deep`：`search base=/data/work q=deep dirs=3 raw=1 hits=1 trunc=0`，命中 `sub/deep.txt`（页脚 `ENTRIES 1 SEARCH(1) DIRS 3`）；200% compact 从 `/` 搜 `a`：`dirs=30 raw=75 hits=75 trunc=1` 正常显示（`SEARCH MATCHES FOUND`）。
- **拖拽移动**：列表/网格左键按下先进入 pending drag（阈值 `DRAG_THRESH=8`，未过阈释放才执行打开，避免误触）；按住拖动显示目标高亮（列表行/目录树/网格），松开调用 `move_item_to(src,dst,via)`，以 `copy+delete` 递归（拒绝自身/后代/同路径/目标已存在；单文件 ≤ 4 MB、目录深度 4/128 项、删除深度 8 沿用），带 `MOVE` 进度浮层与取消，成功后 toast `MOVED name`；修复 `move_item_to` 中 `base` 指针在 `load_dir()` 后指向新列表同行导致 toast 错名的问题（改用局部 `basebuf`），并修复移动前 `tree_count` 未清零影响删除计数。实测 `alpha.txt` → `target/`：`drag drop src=/data/work/alpha.txt dst=/data/work/target/alpha.txt kind=file via=list copy_rc=0 del_rc=0 ok=1`、toast `MOVED alpha.txt`；`sub` 目录 → `target/`：`kind=dir ... ok=1`、toast `MOVED sub`；进入 `target` 可见两者。
- **JPEG 缩略图/查看器**：`g_view_png` 变为 0 无 / 1 PNG / 2 JPEG（`g_view_jpeg_img`）；`is_image_name()` 覆盖 `.png/.jpg/.jpeg`；网格缩略图按文件魔数分派 PNG/JPEG（12 槽缓存、首帧占位、路径复用；拖拽/浮层期间节流），JPEG 每解码一次 arena 重置；实测 `/usr/share/wallpapers` 网格解码 `wallpaper-1.png`、`wallpaper-2.jpg`（`thumb decode ... fmt=jpeg src=1600x900`）、`wallpaper-2.png` 等并显示 5 格（含 JPEG 悬崖城景缩略图）。点击 `wallpaper-2.jpg` 打开查看器：标题 `WALLPAPER-2.JPG (JPEG 1600x900)`，页脚 `JPEG IMAGE - ESC CLOSE`，日志 `viewer jpeg ... size=1600x900` + `viewer open ... img=2`，Esc 关闭回网格；PNG 查看器保留。
- **右键菜单与既有动作**：右键行/空白沿用；实测 `/data/work` 行右键 `ctx open row=0 name=alpha.txt items=9`（9 项菜单）；`RCLICK` 与列表/网格坐标适配 `content_x0()`/`g_grid_top`。
- **200% compact（逻辑 512×384，Files 窗口约 488×258）**：隐藏目录树、工具栏两行、保留快捷条/搜索框/列表 3 行；4 个标签横向可显示，达到 4 后 `+` 按设计隐藏（`T` 仍给 `tab new rejected max=4` 提示）；搜索与结果列表可显示；页脚因宽度不足截断为 `... RCLICK M`（登记 `OPEN-DESK-FILES-COMPACT-01`）。

## 4. 构建、门禁与 QEMU 验证

- **构建**：`make -C user clean && make -C user -j4` rc=0，0 error、3 条既有 warning（`statprobe.c` 的 `shex`/`scat` 未使用、`legacy/libtest.c` `write` 返回值），日志 `build-user-clean.log`；`bash tools/make_single_img64.sh` rc=0，日志 `make-image-final.log`。内核源码本片未改：`build_x86_64/hepu-kernel64.bin` 1,064,632 B，sha256 `eb2a50de0bae365c9dff3ec4e2f760b0eecfea88f302457efc43ec16c14033f4`（与 P2-1a 一致）；最终 `/tmp/hepu64_build/rootfs.ext2` sha256 `7232d135dedc446f3dc05720a2ae1dfa8cd97e2693ba6f1d4af26f3bc326c48b`，`/tmp/hepu64_single.img` sha256 `73df5205cfa34422485e96fc1c1c4f9b3cc8dc337646ea71a8c122e5bc17e4aa`（268,435,456 B）。`files_gui.elf` text=185,173 / data=332 / bss=11,355,904（<16 MiB）；`udesk64.elf` text=341,873 / bss=12,276,625。
- **门禁（最终 `/tmp/hepu64_single.img`）**：`gate64.py --mode shell --smp 2` → `GATE64-SHELL smp=2: PASS`；`--mode desktop --smp 2` → `GATE64-DESKTOP smp=2: PASS`；日志 `gate-shell-smp2.log`、`gate-desktop-smp2.log`。`python3 tools/gen_syscall_doc.py --check` PASS（本片未改 syscall ABI）；`python3 tools/check_docs.py` `warns=0 errors=0`；日志在证据目录。
- **QEMU 宽窗 1024×768 SMP2（最终 clean 构建镜像派生的跳过 OOBE 夹具 `/tmp/p2_1b/test.img`，`-usb -device usb-tablet` 绝对指针）**：
  - 解锁桌面：锁屏 `ret` 后为 JPEG SANTORINI 壁纸（`serial-final-wide.txt` 启动日志）。
  - Files：启动 `READY ... total=17`；树点 `/data` → 展开显示 `apps/Packages/work`，点 `/data/work` 列表 5 项；钉选 work 后快捷条 5 个 pill。
  - 标签：连按 `T` 3 次到 4 标签，再按 `T` 日志 `tab new rejected max=4`；`1` 回 work 标签；`4` 切末标签后 `X` 关闭 → `tab close cur=3/3`。
  - 搜索：`/` 输入 `deep` → `search base=/data/work q=deep dirs=3 raw=1 hits=1 trunc=0`，结果列表 `sub/deep.txt` 与页脚；Esc → `search exit base=/data/work`。
  - 快捷 `/usr` → 树展开 `bin/share`，点 `/usr/share` 后点 `wallpapers` 行进入；`G` 网格 → JPEG/PNG 缩略图 5 格；点击 `wallpaper-2.jpg` 格打开 JPEG 查看器 1600×900；Esc 关闭。
  - 回 work（快捷 pill）→ `G` 列表；拖 `alpha.txt` 到 `target` 行（`drag drop ... kind=file ... ok=1`、toast `MOVED alpha.txt`）；拖 `sub` 到 `target` 行（`kind=dir ... ok=1`、toast `MOVED sub`）；点 `target` 显示 `alpha.txt` 与 `sub`。
  - 全程串口无 `PANIC/EXCEPTION/STACK SMASH`（0 次）。
- **快捷目录持久化**：`/tmp/p2_1b/persist.img` 非快照运行在 `/data/work` 点 `+` → `quick pin path=/data/work n=5`，HMP `quit`；ext2 读出 `/hs-quick.txt` 为 `/`、`/usr`、`/fonts`、`/usr/share`、`/data/work` 五行；冷启重启后 Files 快捷条显示 `work` pill（截图 24、`serial-persist1.txt`/`serial-persist2.txt`）。
- **200% compact**：`/data/k2_uiscale=200` 夹具（`scale.img`）下逻辑 512×384；`31-compact-initial`、`32-compact-tabs4`、`33-compact-search` 与 `serial-scale.txt`：树隐藏、工具栏换行、4 标签与搜索 `a`（`dirs=30 raw=75 hits=75 trunc=1`）正常；页脚截断如上。
- **证据**：`docs/status/evidence-hpdesk-p2-1b-files-2026-12-27/`（24 张截图 + 4 份交互串口 + 双门禁 + 构建/镜像/文档检查日志 + 夹具摘要 + README）；展示图 `docs/assets/desktop-p2-1b-*.png`（7 张）。

## 5. 本轮定位并修复的问题

1. **`files_gui.c` 编译阻塞**：补 `delete_tree_prog()` 前向声明；`move_item_to()` 删除源前重置 `tree_count=0`，避免 `copy_tree()` 留下计数影响删除。
2. **目录树不展开当前目录**：`tree_reveal_current()` 末尾补 `tree_expand_node(cur)` 并按子树末尾调整 `g_tree_scroll`；展开/收起后按子树 `end` 修正 `tree_scroll`；移除 `tree_row_at()` 每行顶部 2 px 死区；修复前 `/usr/share` 以下子目录被裁在可视区外。
3. **目录树无法手动滚动**：在 `normal_key` 增加“最后指针在树矩形内”时 Up/Down/PgUp/PgDn/Home/End 滚动树（替代无滚轮 ABI），否则滚列表。
4. **拖拽完成 toast 名称错误**：`move_item_to()` 的 `base` 原指向 `g_names[src_row]`，`load_dir()` 刷新后变成新列表同行名字（实测把 `alpha.txt` 显示为 `photo.jpg`）；改局部 `basebuf[64]` 拷贝，最终两份移动 toast 与日志一致。
5. **验证夹具指针**：`-display none` + 默认 PS/2 下 QMP 相对鼠标不能稳定移动桌面光标；测试夹具改用 `-usb -device usb-tablet` 后 QMP 绝对坐标 `abs` 可定位/点击/按住拖拽，内核日志 `USB tablet/abs-HID ready`。属测试方法修正，非产品问题。

## 6. 边界与下一步

- **已登记开放项（不静默跳过）**：
  - `OPEN-DESK-FILES-COMPACT-01`（P3）：200% compact Files 页脚文字截断（仅见 `... RCLICK M`，完整快捷键提示不可读）；4 标签达到上限后 `+` 按设计隐藏（`T` 仍可新建并提示 `MAX 4 TABS`）。根因：compact 宽 488 逻辑像素时页脚单行串放不下全部 `TABS n/m T NEW X CLOSE / SEARCH DRAG MOVE ESC EXIT` 提示，未做缩写分支。
  - `OPEN-DESK-WHEEL-01`（P2，既有）：ring3 输入 ABI 无滚轮增量，目录树/文件列表/侧栏等仍不能用鼠标滚轮；本片目录树用“指针悬停树 + Up/Down/PgUp/PgDn/Home/End”替代，滚轮输入扩展完成后应把 `REL_WHEEL` 接到树/列表/侧栏/启动器。
- **能力/容量边界（已写入状态，不计缺陷）**：
  - 递归搜索上限：最多 64 个目录、每目录至多 64 项、最多 96 条结果、相对路径名 63 B 截断；界面页脚 `trunc=1` 提示结果被截断。
  - JPEG 限制：输入 ≤ 2 MB、输出 ≤ 1600×900、16 MB arena 每次解码重置，不能同时持有两份完整解码图像（缩略图缓存为 48×36 小槽；查看器为单图）。
  - 沿用 P1-3 限制：目录条目 `MAX_ENT=96`、缩略图 12 槽、单文件复制/移动 4 MB、目录复制深度 4/128 项、删除深度 8；快捷目录 `QUICK_MAX=6`；多标签 `TAB_MAX=4`。
  - 拖拽移动为 `copy+delete`（非 `SYS_RENAME`）：跨目录/同目录均可用，但大文件受 4 MB 限制且不是原子 rename；中断时可能留下已复制副本（进度/取消有提示）。
- **下一步**：`OPEN-DESK-APPS-02` 已收口（Terminal 既有高权限/`edit`/`fontdemo`/`reg set` 只读等边界保留在 P1-2 状态文档与 `OPEN-EXEC-RC-01`）。按 [ROADMAP](../planning/ROADMAP.md) 下一执行起点转 **P2-2 窗口管理高级版（S2e-2：32 窗口上限、9 工作区、TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS 布局与 F10 横向滚动）**，优先把 `OPEN-DESK-WHEEL-01` 的滚轮输入 ABI 扩展与桌面/应用滚轮接入纳入该片；随后 **P2-3 `OPEN-DESK-SHELL-02`**（控制中心三页式、Panels 补 `DYNAMIC ISLAND`/`CONTROL CENTER`、EDID 自动 150% 档与说明）；200% compact Files 页脚截断 P3 可顺手修。