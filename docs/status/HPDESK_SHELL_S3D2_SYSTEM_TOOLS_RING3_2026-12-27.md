---
title: "hpdesk 能力迁入 S3d-2：系统工具（System Tools 三页 + Settings System 真实后端）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3d-2：系统工具（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）第 9 个内置应用 `System Tools`（`/bin/systools_gui.elf`）、`settings_gui` 的 System 页真实后端与 64 位内核 `SYS_SYSTOOLS(267)`。承接 S3c-2c；不合并 32/64 内核，`hpdesk.c` 保留为基线。设备、磁盘、日志、注册表、文件关联、时钟只读真实后端；USB 挂载/卸载与 fsck 为受控动作，无后端/无设备时返回失败并在界面明确显示，不伪造成功。

## 1. 内核 ABI：`SYS_SYSTOOLS(267)`

- 新增 `kernel/include/hepu_systools.h`（`HEPU_SYSTOOLS_ABI=1`）为唯一事实源；`kernel/include/syscall.h` 新增 `SYS_SYSTOOLS 267`、`SYS_MAX 268`；`kernel/arch/x86_64/syscall_num_check.h` 同步；`syscall64_full.c` 新增 `wrap_systools`。
- **只读快照**（任意 ring3 可调用）：`DEV_SNAPSHOT(1)` → `hepu_sys_devices_t`（PCI 最多 40、驱动 32、USB 数量/存储/键鼠、存储后端与初始化状态）、`DISK_SNAPSHOT(2)` → 总扇区/扇区大小/MBR 分区表/ext2 挂载/块与 inode 统计/卷名、`LOG_SNAPSHOT(6)` → 4096 字节内核环形日志、`REG_SNAPSHOT(8)` → 最多 64 条键值注册表、`ASSOC_SNAPSHOT(9)` → 最多 16 条扩展名→应用关联（带 `overridden` 注册表覆盖标记）、`CLOCK_SNAPSHOT(10)` → RTC 年月日/星期/时分秒/UTC 偏移。
- **受控动作**：`USB_MOUNT(3)` / `USB_UMOUNT(4)` / `FSCK(5)` 仅 `/bin/systools_gui.elf` 与 `/bin/settings_gui.elf` 可调用；`LOG_CLEAR(7)` 仅 `/bin/systools_gui.elf`。其余进程调用返回拒绝；`USB_MOUNT` 在无 USB 存储时由后端返回 `-1`，`FSCK` 通过真实 `fsck64` 扫描返回 `0`（`[FSCK64] Filesystem is CLEAN`），`LOG_CLEAR` 清空后内核重新写入一条 `[SYSTOOLS] Kernel log cleared by user`。
- 后端直接读取驱动框架/存储 HAL/分区扫描/ext2 超级块/`reg64_count`/`klog64`/`rtc64`，不新增假设备或假更新源。

## 2. System Tools 应用（`user/apps/k2apps/systools_gui.c`）

- 单窗口 `SYSTEM TOOLS`（默认 760×500，可缩放），`desk_shell` 第 9 个内置应用（`N_BUILTIN_APPS=9`，图标 `hs_ico_slider`，启动器/侧栏/任务栏单实例映射；重复请求走 `focus_existing_builtin`）。串口前缀 `[SYSTOOLS-GUI]`、`[SYSCALL] systools ...`。
- 顶部三标签：`DEVICES`（子标签 `PCI` / `USB` / `DRIVERS`，PCI 表 `BUS:DEV.FN / VENDOR:DEVICE / CLASS`，驱动显示名称/类别/状态与 `active/total`）、`DISK`（存储初始化/后端、容量扇区换算、根卷 ext2 挂载/卷名、块与 inode 用量、MBR 分区表、`MOUNT USB` / `UNMOUNT USB` / `RUN FSCK` 按钮）、`LOG`（内核日志行数/字节数、滚动、`CLEAR LOG`）。右上 `REFRESH`，R 刷新；鼠标点标签/子标签/按钮/行选择；键盘 `Tab`/子标签切换、上下/翻页/Home/End 滚动、`M/U/F/C` 对应磁盘动作与清日志、`Esc` 退出。
- 操作反馈：底部状态行 600 tick 内显示金色成功或红色失败消息（`FSCK: PASS`、`KERNEL LOG CLEARED`、`MOUNT FAILED (NO USB STORAGE)` 等）；空闲时显示按键提示。
- 紧凑重排：窗口窄/矮时（200% 下逻辑 488×258）缩窄边距、标签/子标签/表头字号与行高、按钮与底部提示缩短；200% 中文实测 DEVICES/DISK/LOG 三页与按钮均无重叠/裁切；底部提示 `TAB SUBTAB` 已补全（原误写 `TAB SUB`）。

## 3. Settings System 页真实项（`settings_gui.c`）

- System 页 8 行（`SYS_ROW_Y0=86`、步长 50、高 42）：`LANGUAGE`（保留 English/简体中文实时切换）、`STORAGE`（系统盘/ USB 真实容量或 `SYSTEM DISK EXT2 224 MB`，按钮 `MOUNT USB` / `UNMOUNT USB`）、`REGISTRY`（`N ENTRIES` + `VIEW` 只读浮层，空态 `NO REGISTRY ENTRIES`）、`FILE ASSOCIATIONS`（`N RULES` + `VIEW` 浮层列出扩展名→应用，注册表覆盖标 `* REGISTRY`）、`DRIVERS`（`N ACTIVE / N TOTAL`）、`DATE & TIME`（实时 RTC，每 100 tick 刷新，含星期与 UTC+8）、`SYSTEM UPDATE`（`NO ONLINE UPDATE SOURCE` 明确不可用，无假更新）、`SERVICES & STARTUP`（`PENDING BACKEND`，仍待后端）。
- 底部状态行显示受控动作结果（成功金色/失败红色，失败例 `MOUNT USB FAILED - NO USB STORAGE rc=-1`），空闲显示 `LIVE VIA SYS_SYSTOOLS 267: STORAGE / REGISTRY / ASSOCIATIONS / DRIVERS / CLOCK.`。
- 注册表/文件关联浮层：标题+只读副标题+列表滚动（UP/DOWN/PGUP/PGDN/Home/End）+ `CLOSE` 按钮/Esc；紧凑模式滚动坐标补偿 `g_scroll_y`，浮层打开时屏蔽页面滚轮/滚动；`R` 刷新。
- `select_page(PG_SYSTEM)` 重置浮层/消息并同步刷新快照；进入 System 页串口 `[SETTINGS-GUI] system tools rc dev=0 disk=0 reg=0 assoc=0 clock=0 backend=0 drivers=8/8 reg_n=0 assoc_n=11`。
- 中文化：`ui_lang_catalog.h` 重新按 UTF-8 排序并新增 `SYSTEM TOOLS/Language/Storage/Registry/File Associations/Drivers/View/Mount USB/Unmount USB/System Update/No online update source/Live via SYS_SYSTOOLS 267/Key=value/Ext -> app/Up-down scroll/Esc close/No registry entries/No file associations/Devices/Disk/Log/Run FSCK/Clear/Clear log` 等词条（总 593 条）；System Tools 标题/标签/按钮/启动器标签在中文模式下均中文。

## 4. QEMU 验证（1024×768，SMP2，最终源码重建镜像）

最终源码 `make -C user -j4`、`make -C kernel/arch/x86_64 -j4`、`tools/make_single_img64.sh` 均 rc=0、0 error/warning（`build-user.txt`、`build-kernel64.txt`、`build-image.txt`）。测试镜像 `skip_oobe=1`；中文用例经 Settings 实时切 `简体中文`（`/lang.conf`），200% 用例预置 `/data/k2_uiscale=200`。

| 场景 | 结果 | 证据 |
|---|---|---|
| Settings System 英文页 | 8 行完整无重叠；`SYSTEM DISK EXT2 224 MB`、`0 ENTRIES`、`11 RULES`、`8 ACTIVE / 8 TOTAL`、实时时钟与 `NO ONLINE UPDATE SOURCE` 均正确 | `01-system-en.png` |
| Registry 空态浮层 | `0 ENTRIES`；标题+`KEY = VALUE` 副标题+`NO REGISTRY ENTRIES` 居中+`CLOSE`；Esc 关闭 `overlay=1 closed esc` | `02-registry-empty-en.png`、`settings_en.txt` |
| File Associations 浮层 | `11 RULES` 列表 `txt/md/log -> notes`、`c/h/sh/py/json -> editor`、`bin -> hexview`、`png/ico -> imageviewer`，无 `* REGISTRY`；Esc 关闭 | `03-assoc-en.png`、`settings_en.txt` |
| Settings MOUNT USB 失败 | 点击后 `[SYSCALL] systools usb_mount rc=-1`、`[SETTINGS-GUI] systools usb mount rc=-1 backend=0 init=1`，红色 `MOUNT USB FAILED - NO USB STORAGE rc=-1` | `04-mount-usb-fail-en.png`、`settings_en.txt` |
| System Tools DEVICES | 启动器搜索 `system` 启动第 9 应用；PCI 6 项（桥/存储/显示 0x1234:0x1111）、USB 子页、DRIVERS 子页 `8/8` 行；串口 `dev rc=0 pci=6 drv=8/8 ret=8 usb=1 storage=0 kbd=0 mouse=0 backend=0 init=1` | `10-tools-pci.png`、`11-tools-usb.png`、`12-tools-drivers.png`、`tools.txt` |
| System Tools DISK | `sectors=471752 ssize=512` → 230 MB、ext2 卷 `HEPU_ROOT` 224 MB 已用 31 MB（13%）、inodes 57166/57344、MBR P1 type=0x83 LBA=13000 224 MB ext2=yes；MOUNT/USB 按钮与 RUN FSCK 可见 | `13-tools-disk.png`、`tools.txt` |
| System Tools RUN FSCK | 点击后内核 `[FSCK64] Filesystem is CLEAN`、`[SYSCALL] systools fsck rc=0`、`[SYSTOOLS-GUI] fsck rc=0`，底部金色 `FSCK: PASS`（注：fsck 扫描阻塞 vCPU，截图需等完成） | `19-tools-fsck-msg.png`、`fsck.txt` |
| System Tools LOG + 清空 | 初始 6 行 192 字节；点击 `CLEAR LOG` → `log clear rc=0`、内核重新写入 1 行 38 字节 `[SYSTOOLS] Kernel log cleared by user`，底部金色 `KERNEL LOG CLEARED` | `15-tools-log.png`、`16-tools-log-cleared.png`、`tools.txt` |
| System Tools 单实例 | 窗口已开时从顶栏 APPS 再启动 System Tools：`[DESK-SHELL] focus-existing app=SYSTEM TOOLS win=1 (single-instance)`，仍只有一个 `[SYSTOOLS-GUI] start pid=104`；Esc 后 `[SYSTOOLS-GUI] EXIT` 回桌面 | `20-tools-open-first.png`、`21-launcher-over-tool.png`、`23-desktop-after-single.png`、`tools_single.txt` |
| 中文 System 页 / 浮层 | `language=zh` 后 System 行标签/按钮/底部说明/更新/待后端等中文，布局正常；空态 `无注册表项`、关联浮层 11 行清晰；动态值（`0 ENTRIES`、日期 `SUN` 等）仍英文 | `30-system-zh.png`、`31-assoc-zh.png`、`zh.txt` |
| 中文 System Tools | 标题/启动器标签 `系统工具`，标签 `设备/磁盘/日志`、子标签 `PCI/USB/驱动`、`刷新/挂载 USB/卸载 USB/运行 FSCK/CLEAR LOG` 中文；DEVICES/DISK/LOG 三页布局正常 | `32-launcher-system-zh.png`、`33-tools-devices-zh.png`、`34-tools-usb-zh.png`、`35-tools-drivers-zh.png`、`36-tools-disk-zh.png`、`37-tools-log-zh.png`、`zh.txt` |
| 200% 中文 Settings System | 逻辑 512×384 冷启；紧凑 4×2 页签 + 滚动；System 顶部/存储/注册表行无重叠；滚到底 Date & Time / Update / Services / 底部说明完整；Registry 浮层盒完整、关闭按钮可见 | `41-system-zh-200.png`、`42-registry-zh-200.png`、`zh_200.txt` |
| 200% 中文 System Tools | 逻辑 488×258 紧凑；DEVICES PCI 6 行、DISK 容量/分区/三按钮、LOG 6 行与 CLEAR 均无裁切；底部提示 `R REFRESH TAB SUBTAB V VIEW ESC EXIT` 完整 | `43-tools-devices-zh-200.png`、`44-tools-disk-zh-200.png`、`45-tools-log-zh-200.png`、`zh_200.txt` |
| 门禁（最终源码镜像） | `gate64.py --mode shell --smp 2` PASS；`gate64.py --mode desktop --smp 2` PASS | `gate64-shell-smp2.txt`、`gate64-desktop-smp2.txt` |
| 异常 | 归档串口无 `PANIC/EXCEPTION/STACK SMASH`；构建 0 error/warning | 全部 `*.txt` 检查 0 命中 |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3d2-2026-12-27/`（28 张截图 + 5 份串口 + 构建 3 份 + 门禁 2 份）。
- 展示图：`docs/assets/desktop-s3d2-system-en-2026-12-27.png`、`desktop-s3d2-system-zh-2026-12-27.png`、`desktop-s3d2-tools-devices-2026-12-27.png`、`desktop-s3d2-tools-disk-2026-12-27.png`、`desktop-s3d2-tools-log-2026-12-27.png`、`desktop-s3d2-tools-zh-200-2026-12-27.png`。

## 5. 边界与开放项

- **新登记 `OPEN-DESK-I18N-01`（P2）**：中文模式下动态值与底层文本仍英文——Settings System 的 `SYSTEM DISK EXT2 224 MB`、`0 ENTRIES`、`11 RULES`、`8 ACTIVE / 8 TOTAL`、星期 `SUN`、`UTC+8`；System Tools 的 PCI 表头 `BUS:DEV.FN/VENDOR:DEVICE/CLASS` 与类名 `bridge/storage/display`、`Storage: initialized backend=ATA`、`Disk capacity: ...`、`FS: total ... free ... used ...`、`KERNEL LOG N LINES N BYTES` 与部分 footer。根因：动态拼接格式串未走 `hui_tr` 语言目录（技术标识/卷名/后端名保留原文合理，静态标签需模板化）。影响：中文界面混排英文，不影响功能；下一步拆分静态模板与动态值后补词条，重测中文 100%/200%。
- **Services & Startup 仍 `PENDING BACKEND`**：无服务/启动项后端，界面如实标注，不伪造启停。
- **USB 真实挂载/卸载未在真 U 盘验证**：默认 QEMU 无 USB 存储，Settings/System Tools 的 `MOUNT USB` 实测返回 `rc=-1` 并显示失败提示；`UNMOUNT USB` 按钮与 syscall 路径已实现但无设备可触发成功分支，待接 USB 存储设备/镜像后补验证。
- 滚轮仍受 `OPEN-DESK-WHEEL-01` 限制，System Tools/Settings 浮层用方向键/翻页/滚动条替代。
- 既有 P2 保持：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。下一主线：S3e（联网天气/桌面组件/系统工具套件配置）→ S4 收口。