---
title: "hpdesk 能力迁入 S2f：单实例、Files 日期/属性/权限、应用右键路由与平铺可读性（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 能力迁入 S2f（2026-12-26）

> 后续状态（2026-12-26 S2g）：本文件第 4 节登记的 `OPEN-DESK-TILE-RESIZE-01` 已由 [S2g 真实 resize/reflow](HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md) 关闭（内置 6 应用原生重排，极小车窗/拖拽实时/外部旧应用边界转 `OPEN-DESK-TINY-REFLOW-01`）；第 1.4 节盒式滤波保留为未声明 resize 能力应用的缩放回退。

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell/desk_shell.c`）与内置 Files GUI（`user/apps/k2apps/files_gui.c`）对 S2e 验收反馈的修复；不涉及 32 位桌面，不合并 32/64 内核，不改变 hpdesk 正统外观基线。S2e 已是 16 窗口/工作区/右键菜单基线，本阶段只补应用层与交互缺口。

## 1. 本阶段完成内容

### 1.1 内置系统应用单实例

- `desk_shell.c` 的 `launch_app()` 新增 `focus_existing_builtin()`：启动前按内置路径映射标题（`TERMINAL` / `FILES` / `TASKS` / `SETTINGS` / `NOTES` / `CALCULATOR`），若已有同标题窗口则取消最小化、切到其工作区、置顶并打印 `focus-existing app=<TITLE> win=<id> (single-instance)`，不再创建新进程/窗口。
- `handle_connect()` 增加并发兜底：若内置应用标题已有窗口而仍收到重复连接，拒绝并打印 `reject duplicate builtin ...`，防止连点竞态开出第二份。
- QEMU 实测：Files 已打开后再次从启动器点击 Files，串口只出现 `focus-existing app=FILES win=1 (single-instance)`，`CONNECT app_pid=104 win=1` 仍仅一次，窗口任务条仍只有一个 `FILES`（`07-single-instance.png`）。6 个内置应用共用该映射；本轮端到端实测 Files。
- 说明：S2e 的“16 个 Calculator 窗口压测”是在单实例规则之前用连续开 Calculator 构造的；现在重复点内置应用只会聚焦原窗口。后续窗口上限/容量压测应改用外部 HUG3 应用或专用测试入口，不把“开 16 个 Calculator”当作现行用户路径。

### 1.2 Files 文件管理器（对齐 hpdesk 文件能力的基础部分）

`user/apps/k2apps/files_gui.c` 整体重写（窗口 720×460，仍保留 ROOT / DATA / BIN / REFRESH / 进入目录；最多 14 项）：

- **日期列**：列表三列为 `NAME / MODIFIED / SIZE`，`MODIFIED` 格式 `YYYY-MM-DD HH:MM`（UTC+8 本地墙钟，见 1.5），目录显示 `<DIR>`，文件显示字节/KB。`stat_raw()` 通过 `SYS_STAT` 读取 Linux x86_64 144B `struct stat` 的 mode/size/atime/mtime/ctime（偏移 24/48/72/88/104），失败不再显示 `N/A` 之外伪造值。
- **行右键菜单**：在文件/目录行右键（由 `desk_shell` 转发到应用内容区）弹出应用自己的 `PROPERTIES / CANCEL` 菜单（单层，起点跟随光标，屏幕边缘裁剪到窗口内），不再被合成器窗口级 `CLOSE / CANCEL` 菜单吞掉。
- **属性浮层**：540×340 居中浮层，显示 `NAME / TYPE / SIZE / MODIFIED / CHANGED / CREATED / OPENS WITH / PERMISSIONS`：
  - `TYPE`：文件夹 `FOLDER`，文件按扩展名转大写 `TXT FILE`、`HUG FILE` 等，无扩展名 `FILE (NO EXT)`；
  - `MODIFIED / CHANGED`：来自 ext2 inode 时间；`CREATED` 如实显示 `N/A (EXT2 NO BIRTH TIME)`（ext2 无 birth time，不伪造创建时间）；
  - `OPENS WITH`：按类型/扩展名映射 `FILES (FOLDER)` / `NOTES`（txt/md/log/cfg/...）/ `HEPU-RUNAP`（hug）/ `TERMINAL`（elf/sh）/ `UNASSIGNED`（当前只显示建议，尚未实现双击/从属性直接启动或打开文件）；
  - `PERMISSIONS`：三位八进制（如 `755`）+ `OWNER / GROUP / OTHER` × `R / W / X` 可点击方框；点击切换待应用的 0777 位并即时重绘。
  - `APPLY` 调用现有 `SYS_CHMOD(path, (mode & 07000) | perm)`；成功后重读 `stat` 刷新 OCTAL/MODIFIED/CHANGED/列表并显示 `PERMISSIONS UPDATED`，失败显示 `CHMOD FAILED`；`CLOSE`、Esc（关闭属性优先于关闭窗口）可关闭浮层。
- 实测（`/fonts`，root 桌面）：755 → 点击 OTHER W → 757 → APPLY `chmod path=/fonts old=757 new=757 rc=0`、`chmod ok mode=757`，浮层显示 `PERMISSIONS UPDATED`、OCTAL 757（`03`–`06` 截图与 `serial_ui.txt`）。
- 文本/语法细节：`user/ulib.h` 的 GUI 用 `printf` 此前只支持单字符 `%d/%u/%x/%s/%c`，遇到 `%03o` 会把 `0` 当未识别格式跳过且不消费参数，后续 `%s` 把权限整数 493(0x1ED) 当指针解引用 → Files 打开属性时用户态 `#PF`、进程被终止。根因修复为在 `user/ulib.h` 增补 `%o` 与 `%0<width>` 零填充解析（含负数 d/u/x/o 边界），并在 `user/libhepu/stdio.c` 同步补 `%o`（原已支持宽度/零填充但缺八进制）；Files 日志直接使用 `%03o` 作为回归用例（`props open name=fonts mode=755`）。这是真实共享库缺陷，不是测试绕过。

### 1.3 应用内容区右键路由

- 修复点：`desk_shell.c` `handle_input()` 的 `right_down` 分支此前对所有命中窗口都打开合成器窗口菜单 `CLOSE / CANCEL` 并 `continue`，应用永远收不到右键。现规则：
  - 右键落点在最上层窗口**内容区**（`y >= 窗口内容顶边` 到内容底边）：先 `raise_win`，把 `HDESK_EV_MOUSE`（含 local x/y 与 buttons=2）转发给该应用，并记录 `right click forwarded win=<id> at=<lx>,<ly>`；合成器不再抢先开菜单。
  - 右键落在**标题栏**、窗口边缘/阴影或**桌面空白**：仍打开合成器菜单（窗口 `CLOSE / CANCEL`，桌面 `REFRESH / OPEN FILES / DISPLAY / TASKS`），保留 S2e 的贴边翻转/24px 热区/悬停延迟行为。
- 实测：行右键 → `[DESK-SHELL] right click forwarded win=1 at=98,128` → `[FILES-GUI] ctx open row=1 name=fonts at=98,128`（`02-row-context-menu.png`）；标题栏右键 → 合成器 `CLOSE / CANCEL`（`08-titlebar-compositor-menu.png`）。
- 约束：当前只解决了“内容区右键不再被合成器吞掉”；应用未处理的右键（例如桌面图标区域）会没有反应，由应用自行决定。带子菜单的预测锥仍按 S2e 口径留待多级菜单出现时实现。

### 1.4 平铺窗口文字可读性

- 根因：`tile_workspace()` 把窗口几何改成网格槽位（如 506×638），但应用 SHM 表面 `surf_w/surf_h` 仍是原生尺寸（Files 720×460 / Calculator 360×400）。`blit_window()` 原实现最近邻采样：1px 字形的笔画被丢弃，平铺截图中文字发糊。
- 修复：`blit_window()` 对非原生尺寸路径改为**面积平均（盒式滤波）**——对每个目标像素覆盖的源矩形按面积加权平均 RGB，再写入目标缓冲；原生尺寸仍走逐像素直拷不降质。两窗平铺截图 `09-tiled-readable.png` 中 Files 的 NAME/MODIFIED/SIZE 与 Calculator 按键/标签均清晰可读。
- 边界：这是合成器侧高质量缩放，**不是**应用真实 resize/reflow；应用表面仍按原生尺寸渲染，缩放大时信息密度与字号比例不变。真实 resize 协议（desktop 发 resize 事件、应用重建表面并重排布局）登记 `OPEN-DESK-TILE-RESIZE-01`（P2）。

### 1.5 内核时间戳与权限支持（顺手修复的真实缺陷）

- `kernel/arch/x86_64/ext2_64.c`：新增 `ext2_now()`（调用 `rtc64_get_utc_timestamp()`）；创建 inode 时写 atime/ctime/mtime；`ext2_64_write_file_inner`、offset 写、truncate、chmod 更新相应 mtime/ctime；新增 `ext2_64_stat_attrs_time()` 复用 `ext2_64_stat_attrs_inner` 已读 inode 返回 atime/mtime/ctime（`ext2_64_stat_attrs` 签名不变）。
- `kernel/arch/x86_64/vfs64.h`：`struct vfs_stat` 尾部追加 `atime` / `ctime`；`vfs64_ext2.c ext2_stat()` 仍不读 inode 时间（`mtime=0`），避免给 ELF 装载调用链增加栈帧；`fs_stat_sys.c` 的 `sys_stat/sys_fstat` 路径（含 ext2 fallback）改调 `ext2_64_stat_attrs_time` 填充 Linux stat 偏移 72/88/104；proc/sysfs/dev 虚拟文件时间为 0。
- `kernel/arch/x86_64/syscall64_full.c`：`do_chmod_path()` 更新 `inode.i_ctime` 为 UTC 时间戳。
- `kernel/arch/x86_64/rtc64.c`：新增 `rtc64_get_utc_timestamp()` = `rtc64_get_timestamp() - g_utc_offset_min*60`（默认 480 分钟），得到 Unix UTC epoch，供 ext2 inode 时间与 chmod ctime 使用。
- **踩坑记录（真实内核缺陷）**：早期直接让 `vfs64_ext2.c ext2_stat()` 调新增 `ext2_64_stat_times()` 后，启动出现两次 `!!! STACK SMASHING DETECTED !!!`（`__stack_chk_fail`，gate64 desktop 卡死）；比较 `vfs64_stat` 调用链发现 ELF 装载路径栈帧接近上限，增加一个 wrapper/局部 inode 就踩坏 canary。最终撤销该 wrapper，`vfs64_stat` 不读时间，只在 `sys_stat` 路径调用 `ext2_64_stat_attrs_time`；修复后全新镜像启动/桌面/gate64 全 PASS、0 `STACK SMASHING`。
- 时区说明：QEMU `-rtc base=localtime` 下 `rtc64_get_timestamp()` 把本地墙钟字段当 UTC 做历法；rootfs 镜像由宿主 mke2fs 写入真 UTC epoch。为让 Files 与顶栏一致：ext2 inode 时间/ chmod ctime 统一写 `rtc64_get_utc_timestamp()`（真 UTC），Files `fmt_time()` 显示时 +8h 转本地墙钟；实测镜像目录与顶栏同为 20:25（修复前曾出现镜像 12:16 vs 顶栏 20:16 的 8 小时差）。顶栏与内核其他 `time()` 调用仍沿用原始 RTC 本地墙钟约定（未全系统统一），登记 `OPEN-DESK-TZ-01`（P2）。

## 2. QEMU 验证（1024×768，SMP2，全新默认 256MB 镜像 `/tmp/s2f_final.img`）

| 场景 | 结果 | 证据 |
|---|---|---|
| 启动进入 ring3 桌面 | `[UDESK] main loop alive, input active`；0 PANIC/EXCEPTION/STACK SMASH | `serial_ui.txt` |
| Files 打开与日期列 | `[FILES-GUI] READY pid=104 count=14`，列表 NAME/MODIFIED/SIZE，MODIFIED 与顶栏均为本地墙钟 | `01-files-date-column.png` |
| Files 行右键 | 转发成功，应用菜单 `PROPERTIES / CANCEL`（不再是合成器 CLOSE/CANCEL） | `02-row-context-menu.png`、串口 |
| 属性浮层 | FOLDER / 755 / MODIFIED / CHANGED / `CREATED N/A (EXT2 NO BIRTH TIME)` / OPENS WITH / 权限方框 | `03-properties-overlay.png`、串口 `props open ... mode=755` |
| 切换 OTHER W | 755→757，方框与 OCTAL 刷新 | `04-permission-toggled.png`、串口 `perm toggle fonts 757` |
| APPLY 权限 | `SYS_CHMOD` rc=0，`PERMISSIONS UPDATED`，OCTAL 757 | `05-permissions-applied.png`、串口 `chmod ... old=757 new=757 rc=0` / `chmod ok mode=757` |
| 关闭属性 | CLOSE 后回到列表 | `06-properties-closed.png` |
| 单实例 | 再点 Files：`focus-existing app=FILES win=1 (single-instance)`，CONNECT 仅一次 | `07-single-instance.png`、串口 |
| 标题栏右键 | 合成器窗口菜单 `CLOSE / CANCEL` 仍可用 | `08-titlebar-compositor-menu.png`、串口 |
| F9 平铺两窗 | Files 506×638 + Calculator 506×638，盒式滤波后文字清晰可读 | `09-tiled-readable.png`、串口 `tile win=1/2` |
| 共享 printf `%03o` | `props open name=fonts mode=755`，属性打开不再 `#PF` | 串口、`03-properties-overlay.png` |
| `gate64 --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64 --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 引导布局审计 | OK：kernel 1,018,120/1,441,792 B（70.61%），margin 423,672 | `boot-layout.txt` |

## 3. 证据与展示图

- 证据目录：`docs/status/evidence-hpdesk-files-s2f-2026-12-26/`（9 张 PNG 截图、`serial_ui.txt`、`gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`、`boot-layout.txt`、`summary.txt`、`artifact_sha256.txt`）。
- 展示图：`docs/assets/desktop-s2f-files-date-2026-12-26.png`、`desktop-s2f-files-row-menu-2026-12-26.png`、`desktop-s2f-files-properties-2026-12-26.png`、`desktop-s2f-tiled-readable-2026-12-26.png`。
- 镜像：`/tmp/s2f_final.img` sha256 `730f38531537377dc88afdba629dfff99bc6994d6cde65c2ae7d93809aae880d`。

## 4. 边界与后续（同步 OPEN_BUGS / ROADMAP）

- **`OPEN-DESK-TILE-RESIZE-01`（P2）**：平铺/贴靠/最大化/全屏目前是合成器对应用原生 SHM 表面缩放；S2f 的盒式滤波只提升缩放观感，未实现 resize 事件与客户端 reflow。下一步设计 `HDESK_EV_RESIZE` 协议（应用重建 SHM 并重排）或先为内置 6 应用做适配；验收要求平铺时各应用文字/控件为原生像素级清晰。
- **`OPEN-DESK-FILETIME-01`（P2）**：EXT2 没有 birth time（创建时间），Files 属性如实显示 `N/A (EXT2 NO BIRTH TIME)`；`CHANGED` 是 inode ctime。要提供创建时间需要 ext2 扩展/xattr 或 sidecar 元数据（如首次见时间），不能把 ctime 伪装成创建时间。另 `vfs_stat.mtime` 对 ext2 仍置 0（仅 `sys_stat` 路径取真实时间），内核内部若需 mtime 需先评估 ELF 栈深度再统一。
- **`OPEN-DESK-TZ-01`（P2）**：系统时间约定未统一——RTC 墙钟 `rtc64_get_timestamp()`/顶栏 `time()` 用本地墙钟，ext2 时间戳与 `rtc64_get_utc_timestamp()` 用 UTC，Files 显示固定 +8h；无时区设置/夏令时。下一步统一内核时间源契约（明确 UTC 与本地偏移 API）、Settings 时区后端并回归文件时间/顶栏/日志时间。
- **Files 剩余能力（并入 `OPEN-DESK-PARITY-01` / S3d-1）**：已有日期列、行右键属性、权限 R/W/X 与 chmod、Open-With 建议；仍缺多选、复制/删除/重命名/新建、双击打开文件、查看器浮层、独立 Editor/用 Editor 打开、属性里的“打开方式”可点击执行。`OPENS WITH` 目前是只读建议标签。
- **右键菜单边界**：内容区右键已转发；无应用处理的区域右键无响应；预测锥仍只在未来出现多级子菜单时实现（单层保持 S2e 的热区/延迟关闭）。
- **单实例边界**：只约束 6 个内置系统应用；外部 HUG3 应用仍可多开（由应用自身决定）。后续窗口容量压测需改用外部应用或测试入口。
- **`OPEN-DESK-WHEEL-01`（P2）**、`OPEN-DESK-PID-01`（P2）等既有未关闭项不变；第三张 S2e 截图（暗化遮罩 + 窗口卡片）是 `F1` 任务切换器界面，不是异常窗口或额外桌面。