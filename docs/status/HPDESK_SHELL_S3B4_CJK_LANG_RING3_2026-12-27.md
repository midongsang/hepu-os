---
title: "hpdesk 能力迁入 S3b（切片 4）：CJK 字体回退 + English/中文界面切换 + SYS_AUTH ABI 4"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3b 切片 4：CJK 字体回退与中英文界面切换（2026-12-27）

> **后续更新（S3b5，2026-12-27）**：本切片初版 `HepuCJK.ttf`（829 字）已在 S3b5 扩充为 **3813 字 / 678,624 B**（DroidSansFallbackFull Apache-2.0 + DejaVu 标点，生成脚本 `tools/fonts/build_hepu_cjk.py`）；本页列出的“未完成”IME 模式/候选/词频、Settings Input 页后端与锁屏揭示/解锁淡出动画均已在 S3b5 完成，见 [S3b5 状态](HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)。以下 S3b4 内容保留为当时切片记录。

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`、内置 GUI 应用与 64 位内核 `SYS_AUTH`。承接 S3b 切片 3（Accounts/账户切换、`HEPU_AUTH_ABI=3`）；`hpdesk.c` 仍为基线/参考，32/64 内核不合并。本切片交付 **CJK 字体回退、`/lang.conf` 语言状态与 Settings System 实时切换、桌面/OOBE/内置应用中文界面**。IME 模式/候选/词频与 Settings Input 页后端、锁屏揭示/解锁淡出动画仍未迁，S3b 不宣称整体完成。

## 1. CJK 字体与 `libhepuui` 文字绘制

- 新增 `kernel/fonts/HepuCJK.ttf`（214,968 B）：wqy-zenhei 子集，829 个常用字，覆盖本轮全部界面中文；4 个镜像脚本（`make_single_img64.sh`、`make_hybrid_img.sh`、`build_uefi_dual.py`、`make_uefi_dual_img.sh`）均把它写入 `/fonts/HepuCJK.ttf`。
- `user/libhepuui/src/ui_draw.c`：保留主字体 `/fonts/DejaVuSans-Subset.ttf`（ASCII），新增 256 KiB 静态缓冲加载 CJK 字体并按字符选择回退；新增 UTF-8 解码、128 槽 `48×48` 字形缓存（LRU 式覆盖）；中文逐字走 CJK 字体，ASCII/标点走主字体，不依赖 locale。
- 两套绘制 API：公开 `hui_draw_text_px` / `hui_draw_text_center_px` / `hui_text_width` 先经 `hui_tr()` 翻译再绘制；新增 `*_raw` 版本不翻译，供文件名、路径、编辑器正文、便签正文、进程名、文件查看内容等用户数据使用；等宽终端输出不参与翻译。
- `hui_theme_poll()` 同时轮询语言变化，内置应用检测到语言变化后自动重绘；文本截断按 UTF-8 字符边界处理，避免截出半个汉字。

## 2. 语言状态与目录

- 新增 `user/libhepuui/src/ui_lang.c`：启动读取 `/lang.conf`（首字母 `z` 为中文、其余英文），缺失时回退 `/system.conf` 的 `lang=`，再回退英文；提供 `hui_lang_is_zh/poll/reload/preview` 与 `hui_tr()`。
- 新增 `user/libhepuui/src/ui_lang_catalog.h`：530 条 `{英文原文, 简体中文}` 映射，按英文 UTF-8 字节序排序，当前界面统一使用这套键；`hui_lang_preview(-1/0/1)` 供 OOBE 在选择语言时即时预览中文/英文/恢复当前配置。
- OOBE 内语言选择不再只落盘，选中即调用预览切换界面；欢迎页/向导文字与按钮跟随所选语言。

## 3. 内核后端：`SYS_AUTH ABI=4`

`kernel/include/hepu_auth.h` 将 `HEPU_AUTH_ABI` 3 → **4**，保留原有 STATUS/VERIFY/CREATE/LIST/LOGIN/CHANGE_PW，新增：

| 命令 | 调用者门禁 | 结构/参数 | 行为 |
|---|---|---|---|
| `HEPU_AUTH_CMD_SET_LANG(6)` | 仅 `/bin/udesk64.elf` 与 `/bin/settings_gui.elf` | `hepu_auth_setlang_t*`（`lang`：1=zh、2=en；`abi=4`） | 校验后写当前配置：写 `/lang.conf`（`zh`/`en`）与 `/system.conf`（保留既有 `utc_offset_min`，缺失回退 480，支持负值；`oobe_done=1`、`lang=<zh|en>`），写成功返回 0，失败返回 -2/-3；串口 `[AUTH] desktop lang=<zh|en> tz=<分钟> rc=<结果>` |

- `syscall64_full.c` 在 `wrap_auth` 中接入 `SET_LANG`，沿用 `s3b_current_is_exe()` 精确 exe 门禁与用户地址/ABI 校验。
- 修复一处真实后端 bug：`ext2_64_write_file()` 成功返回写入字节数而非 0，原写盘判定 `r1 == 0 && r2 == 0` 导致每次切换语言报 `rc=-2 FAIL` 实际已写入；改为 `r1 == p && r2 == 3` 后切换返回 0。
- `SET_LANG` 只改语言，不覆盖 OOBE 设定的时区；与既有 `OPEN-DESK-TZ-01`（顶栏/Files 显示未统一）无新增耦合。

## 4. Settings System 语言切换

- `user/apps/k2apps/settings_gui.c` 的 System 页新增 Language 行：显示当前语言，右侧 `English` / `简体中文` 两枚按钮，点击调用 `SYS_AUTH CMD_SET_LANG`；成功后即时 `hui_lang_reload()` 并整页重绘，无需重启。
- 切换成功/失败分别写串口 `[SETTINGS-GUI] language=<zh|en>`；System 页其余三项（日期与时间、服务与启动、存储与更新）仍如实标注 `PENDING BACKEND`，未伪造后端。
- 同步本地化设置中心动态文案：`THEME n CURRENT`、底栏 `THEME/WALLPAPER/LAYOUT/TOPBAR` 前缀、`SIGN-IN:`/改密表单前缀、账户数量 `N LOCAL ACCOUNTS` / `N 个本地账户`。

## 5. 桌面、OOBE 与内置应用中文化

- `desk_shell.c`：大时钟日期中文格式 `12月27日 星期日`；主循环每 32 tick 调 `hui_lang_poll()` 并在变化时重绘；启动器搜索同时匹配英文原名与 `hui_tr(name)`，中文搜索可用；主题通知前缀本地化；每次语言生效打印 `[DESK-SHELL] language=<zh|en> source=settings`。
- `oobe_ui.c`：语言步选择即预览中文，时区/账户类型/创建账户/欢迎页的步骤条、标题、说明、输入提示、校验错误、按钮与角色括号文案全部走目录；OOBE 完成后保留所选语言。
- 内置应用本地化与防误译：
  - `files_gui.c`：按钮/列名/类型/底栏/属性标签与提示本地化；文件名与路径走 raw API 不翻译；日期列保留。
  - `about_gui.c`：副标题中文为 `赫普 OS 0.69.3 - X86_64 - RING3 桌面`，系统版本值 `赫普 OS 0.69.3`，内存行 `1023 MB 总计 / 925 MB 可用`（目录补 `" TOTAL  /  "` → `" 总计 / "` 后重生成 530 条目录）。
  - `tasks_gui.c` / `editor_gui.c` / `notes_gui.c`：标题、列名、按钮、底栏与确认提示本地化；进程名、文件路径、编辑器正文、便签正文走 raw API 不翻译。

## 6. QEMU 验证（1024×768，SMP2）

测试镜像：`/tmp/s3b4/s3b4.img`（全新默认镜像）；中文/时区流程镜像由同一 clean 镜像首次启动生成。

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认英文 OOBE 与选择中文即时预览 | 首启英文语言步；按 `1` 后切中文预览，进入时区步，无 tofu/乱码 | `01-oobe-en.png`、`02-oobe-zh-preview.png`、`serial-oobe-preview.txt` |
| 中文 OOBE 全流程（Developer） | 中文语言步 → 北京 UTC+8 → Developer → 表单四字段 `adminpass`/`hepu`/`hepu1234`/`hepu1234` → 欢迎页 → Enter 进入中文桌面；串口 `[OOBE] language=zh/tz=480/role=2/create user=hepu role=2 lang=zh tz=480`、`[AUTH] desktop create ... rc=0`、`[OOBE] setup finished` | `03..07-*.png`、`serial-oobe-zh-desktop.txt` |
| 中文桌面、启动器与 Settings 外观页 | 顶栏“应用”、大时钟 `01:44`、`12月27日 星期日`、天气中文；启动器可搜 `set` 打开设置；Appearance 三主题/壁纸/布局/顶栏模式中文项完整 | `07-desktop-zh.png`、`08..10-*.png` |
| Settings System 实时切换 | System 页点击 `English`：`[AUTH] desktop lang=en tz=480 rc=0`、`[SETTINGS-GUI] language=en`、`[DESK-SHELL] language=en source=settings`，Settings/顶栏/天气/通知即时英文；再点 `简体中文`：三条日志回到 zh，界面即时恢复中文 | `11..13-*.png`、`serial-settings-switch.txt` |
| 语言持久化与时区保留 | 从 `zh_flow.img` 提取 rootfs：`/lang.conf=zh`，`/system.conf` 为 `oobe_done=1 / lang=zh / utc_offset_min=480`；重启同一镜像直接进中文桌面，串口 `[TZ] utc_offset_min=480 source=/system.conf` | `14-reboot-desktop-zh.png`、`config-zh-switch.txt`、`serial-reboot-zh.txt` |
| 纸面锁屏/登录中文 | 电源菜单 `LOCK SCREEN` → 中文纸面锁屏（“点击任意操作以解锁”）→ 中文登录页（“解锁”“ESC 锁屏”“键盘”）→ 输入 `hepu1234` 解锁回桌面 | `15..18-*.png`、`serial-lock-zh.txt` |
| 内置应用中文与防误译 | Files（“文件/根目录/数据/程序/刷新/名称/修改时间/大小/共 21 项”）、About 最终版、Tasks、Calculator、Terminal、Notes、Editor 均中文渲染正常；文件名/编辑正文/便签正文未被翻译；Escape 均关闭应用 | `19..27-*.png`、`serial-apps-zh.txt` |
| 东京时区保留 | 中文 OOBE 选东京 UTC+9 → Normal 用户 `tester/test1234` → Settings 切 en→zh；提取 rootfs：`/lang.conf=zh`、`/system.conf` 的 `utc_offset_min=540`、`/account.conf` 为 tester role=1；串口切换日志均为 `tz=540` | `28..30-*.png`、`config-tz-tokyo.txt`、`serial-tz-zh.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 启动布局 | `check_boot_layout.py` OK：kernel=1,053,256/1,441,792 B（73.05%，margin=388,536） | `build-and-image.txt` |

- 构建：`make -C kernel/arch/x86_64 -j4`、`make -C user -j4`（本轮改动文件无 warning）、`make_single_img64.sh` 均成功；镜像 `/tmp/s3b4/s3b4.img` SHA-256 见 `build-and-image.txt`。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3b4-2026-12-27/`（30 张截图 + 7 份串口过滤 + 2 份配置提取 + 2 份门禁日志 + build/image 记录）。
- 展示图：`docs/assets/desktop-s3b4-oobe-zh-2026-12-27.png`、`desktop-s3b4-desktop-zh-2026-12-27.png`、`desktop-s3b4-settings-system-zh-2026-12-27.png`、`desktop-s3b4-files-zh-2026-12-27.png`、`desktop-s3b4-about-zh-2026-12-27.png`、`desktop-s3b4-lock-zh-2026-12-27.png`。
- 中文界面截图经人工核对无 tofu/乱码；扫描目录与源码涉及 UI 的中文字符全部在 `HepuCJK.ttf` cmap 内（唯一漏项在源码注释“排”，不是界面文案）。

## 7. 边界与遗留

- 已完成：`/fonts/HepuCJK.ttf` 子集与回退绘制、530 条中英目录、`/lang.conf` 语言状态与 OOBE 预览、`SYS_AUTH ABI=4` 的 `CMD_SET_LANG`、Settings System 语言实时切换、桌面/启动器/锁屏/内置应用/OOBE 中文界面与用户数据防误译、语言与时区配置持久化及重启恢复。
- 未完成（仍属 S3b，不宣称 S3b 完成）：
  1. IME 模式/候选/词频与 Settings `Input` 页后端（**已由 S3b5 完成**）。
  2. 锁屏揭示/解锁淡出动画（**已由 S3b5 完成**）。
- 已知边界：
  - CJK 字体为 829 字子集，后续新增界面中文若未包含在子集内会回退缺字，需要扩充子集；不支持字体/字号自定义 UI。
  - 翻译目录按完全匹配的英文原文查表；未登记的新文案默认显示英文，不视为已本地化；`terminal` 中 shell 自身欢迎语/命令输出属程序输出，保持英文。
  - `lang.conf` 默认英文；旧镜像若只有 `/system.conf` 的 `lang=` 可回退识别。
  - 既有 P2 仍开放：`OPEN-DESK-TZ-01`（顶栏/Files 时间显示仍固定 +8 未随系统时区统一）、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-PID-01`；Settings System 的日期时间/服务与启动/存储与更新仍为 `PENDING BACKEND`。