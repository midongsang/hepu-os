---
title: "hpdesk 能力迁入 S3a：ring3 顶栏实时状态、控制中心、通知中心与电源菜单"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 能力迁入 S3a：实时状态、控制中心、通知与电源（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell/desk_shell.c`）、`settings_gui`、64 位内核系统状态/电源 syscall。承接 S2g 后进入路线中的 P1 **S3a：控制中心 / 通知中心 / 顶栏实时状态 / 电源菜单 / ACPI 电池接入**。不合并 32/64 内核，不改变 hpdesk 正统外观基线，不把没有后端的项做成可点的假控件。

## 1. 内核 ABI 与后端（真实状态，不伪造）

- `kernel/include/hepu_status.h`（新增）：`HEPU_SYSTEM_STATUS_ABI=1`、`hepu_system_status_t`（电池状态/电量/充放/健康/剩余分钟、AC 声明与在线、音频就绪/音量/静音、网卡数/链路、亮度支持、uptime）。
- `kernel/include/syscall.h`：新增 `SYS_SYSTEM_STATUS=261`、`SYS_POWER_ACTION=262`，`SYS_MAX` 261→263；`syscall_num_check.h` 唯一号表同步。
- `kernel/arch/x86_64/syscall64_full.c`：
  - `SYS_SYSTEM_STATUS(HEPU_STATUS_CMD_GET, ptr)`：任意 ring3 只读；先做用户指针范围检查，再 `copy_to_user`。电池/AC 调 `acpi_battery_poll()`：`rc==0&&present`→`VALID`，`rc==1`→`ABSENT`，`rc==2`→`DECLARED`，否则 `UNKNOWN`；AC 区分 `ac_present`（命名空间有 ACPI0003）、`ac_known`（`_PSR` 求值成功）、`ac_online`（0/1/-1）。音频调 `hs_audio_*`；网络用 `net_hal_get_device_count()`，只有 `e1000_available()` 时用 `e1000_link_status()` 报 0/1，其它网卡如实 `-1`；亮度明确 `brightness_supported=0, brightness=-1`（当前无 ring3 背光后端）。
  - `SET_VOLUME`/`SET_MUTE` 仅允许 exe 路径等于 `/bin/udesk64.elf` 的进程（`user_process_current_exe()`）；音量写 0..100 并自动解除静音。
  - `SYS_POWER_ACTION` 同样仅 `/bin/udesk64.elf`：`SHUTDOWN` 先 `ahci64_sync_flush()` 再 `arch_poweroff_try()`，固件不支持返回 -1 让桌面通知而不让内核卡死；`REBOOT` flush 后 `arch_reboot()`。
- `kernel/arch/x86_64/acpi_battery.c`：缓存 ACPI 初始化失败结果（`g_bat_init_cached/g_bat_init_rc`），避免桌面每秒轮询状态时重复打印 `[BAT] aml: no acpi tables`；QEMU 默认现在整个会话只打印一次。

## 2. desk_shell 能力

- **顶栏实时状态**：FULL 与 COMPACT 两模式都按 `SYS_SYSTEM_STATUS` 实时绘制电池/网络/音量/设置/电源；电池存在（含 `DECLARED`）时显示电池轮廓，网络/音频无设备时置灰，网卡有设备时叠状态点（绿=link up/红=down/橙=未知），静音叠红点；时钟岛未读通知显示圆点；图标点击命中随 FULL/COMPACT 几何实时计算。
- **控制中心**（400×520，主题色联动）：6 状态卡（THEME / NETWORK / AUDIO / BRIGHTNESS / BATTERY / DO NOT DISTURB）；主题卡可点并即时换肤+推送 Appearance 通知；音量滑条真实可点/拖，写 syscall 后回读真实音量并刷新状态；亮度明确 `NO BACKLIGHT DRIVER / N/A`，不放假滑条；网络无设备显示 `NO DRIVER / NO ADAPTER`，有设备显示 `LINK UP/DOWN` 与适配器数；底部 `POWER...` 与 `NOTIFICATIONS(N)`；面板打开时独占鼠标/键盘，点击外部或 Esc 关闭。
- **通知系统**：最多 32 条队列，每条含 id/紧急度/标题/正文/系统标签/时间；6 秒 toast，未读圆点，单条 X、清空、通知中心滚动分页、逐条关闭、点 toast 打开中心；四角位置 `/data/k2_notif_pos`（TOP-RIGHT/TOP-LEFT/BOTTOM-RIGHT/BOTTOM-LEFT，desk_shell 每 100 tick 读盘实时更新）；勿扰 `/data/k2_dnd` 持久化，DND 时保留通知历史但抑制 toast。通知中心 5 行/页，`< >`、CLEAR ALL、CLOSE、Esc 关闭，Up/Down 键翻页（兼容 ring3 扩展码 `0x90/0x91` 与旧扫描码 `0x48/0x50`，本轮修正）。
- **电池面板与 Settings**：点顶栏电池打开 260×136 面板（状态、可信读数说明、SETTINGS 按钮直达 Settings）。Settings Battery 页从 `PENDING BACKEND` 改为真实只读行：ACPI BATTERY / CHARGE LEVEL / POWER STATE / BATTERY HEALTH / TIME REMAINING / AC ADAPTER，并明确“LIVE READ-ONLY DATA FROM SYS_SYSTEM_STATUS + ACPI _BIF/_BST；POWER MODES AND CHARGE LIMIT HAVE NO RING3 BACKEND YET”。窄窗用短值 `DECLARED / NO READING`，AC 无命名空间显示 `NOT DECLARED` 而非误写 `NOT PRESENT`。Settings Panels 第 4 项 `NOTIFICATIONS` 可点击循环通知位置并写盘，desk_shell 实时切 toast 位置；前 3 项（sidebar/weather/taskbar）仍保留 `PENDING BACKEND`（S3e）。
- **电源菜单**：点顶栏电源打开三项——`EXIT DESKTOP`（返回文本 shell/降级控制台，`g_quit=1`）、`REBOOT`、`SHUT DOWN`（红字）；取代旧的“点两次电源退出桌面”逻辑，明确区分退出桌面与关机/重启；外部点击/右键关闭。
- **天气卡诚实态**：网络 link up 时不再错误显示 `No network / Offline`，改为 `Weather N/A / Online - no feed`（侧栏同理）；联网天气服务仍归 S3e，不伪造天气数据。

## 3. QEMU 验证（1024×768，SMP2，全新默认 256MB 镜像 `/tmp/s3a/s3a.img`）

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认启动（`-nic none`） | `status battery=1 pct=-1 chg=0 ac=-1 audio=0 vol=0 mute=0 netdev=0 link=-1 bright=0`；顶栏电池/置灰网络音频/设置/电源，时钟圆点与欢迎 toast | `01-boot-full-topbar.png`、`serial_default.txt` |
| Settings Battery 页 | 真实只读行；`DECLARED / NO READING`、`AC ADAPTER NOT DECLARED`；无溢出/截断 | `02-settings-battery.png` |
| 控制中心默认态 | 6 状态卡；NETWORK `NO DRIVER/NO ADAPTER`、AUDIO `NO AC97`、BRIGHTNESS `NO BACKLIGHT DRIVER`、BATTERY `NO READING`；POWER/NOTIFICATIONS 可点 | `03-control-center-default.png` |
| 电池面板 | 260×136 面板 `NO CREDIBLE READING` + SETTINGS 按钮；外部点击关闭 | `04-battery-panel.png` |
| 电源菜单 | EXIT DESKTOP / REBOOT / SHUT DOWN 三项 | `05-power-menu.png` |
| COMPACT 顶栏与命中 | Settings Appearance 切 COMPACT 即时生效；齿轮/电池图标在胶囊坐标命中，打开控制中心/电池面板；Esc 关闭记录 `overlay close key=ESC` | `06-compact-topbar.png`、`07-compact-control-center.png`、`08-compact-battery-panel.png` |
| 退出桌面 | `power action=exit-desktop` → `[DESKTOP64] userspace desktop ended -> falling back to text mode`，进入文本降级控制台 | `09-exit-text-fallback.png`、`serial_default.txt` |
| 接真实设备启动（`-nic user,model=e1000 -audiodev none,id=snd0 -device AC97,audiodev=snd0`） | `audio=1 vol=75 mute=0 netdev=1 link=1`；控制中心 `LINK UP / 1 ADAPTER`、`AC97 READY / 75% VOLUME`；天气卡显示 `Weather N/A / Online - no feed` | `10-live-net-audio-boot.png`、`11-control-center-live.png`、`serial_live_net_audio.txt` |
| 音量滑条 | 点 60% 位置得到 `[SYSCALL] desktop volume=59`、`status ... vol=59`、`cc volume=59`，界面/滑条同步 | `12-control-center-volume.png`、`serial_live_net_audio.txt` |
| 通知中心分页与键盘 | 连点主题 6 次生成 7 条；通知中心 5 行/页 `2-6 / 7`；Down/Up 记录 `notif center key scroll=1/0`；Esc 关闭 | `13-notifications-page2.png`、`serial_live_net_audio.txt` |
| DND 与静音 | DND ON 后点喇叭 `muted=1`，通知 `Audio: Output muted dnd=1` 入库但无 toast；通知中心 9 条历史可见 | `14-dnd-no-toast-muted.png`、`15-notifications-dnd.png`、`serial_live_net_audio.txt` |
| 关机 | `power action=shutdown` → `[SYSCALL] Desktop requested poweroff` → QEMU 进程立即退出 rc=0 | `serial_shutdown.txt` |
| 重启 | `power action=reboot` → `[SYSCALL] Desktop requested reboot` → 第二次进入桌面（`scene submitted` 2 次） | `16-after-reboot.png`、`serial_reboot.txt` |
| `gate64 --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| `gate64 --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| 引导布局审计 | OK：kernel 1,047,432/1,441,792 B（72.65%），margin 394,360 | `boot-layout.txt` |

- 全部串口与门禁日志 `PANIC / EXCEPTION / STACK SMASH / FAIL` 命中 0；最终镜像 12s 浸泡 `aml: no acpi tables` 仅 1 次、状态日志 1 次。
- 产物哈希见 `artifact_sha256.txt`：镜像 `cfb87975c17924435aa054c6252f2c0f425c132d7d246084e383964fea511389`，内核 `846aa633fcbf5a9f2ecd74cb352dc5abeed8ff28e3cc48c41735e9c1fa61476d`，udesk64 `4dbc30901d1a05569595ef6082bd72683ef48195e76db2715c15a9ef37e3699f`，settings_gui `6de5b844e30558b05f3a0725b8168635ca9076e4061fa4753f1cec7c1e1c3a72`。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3a-2026-12-26/`（16 张截图、4 份串口、2 份门禁、boot-layout、summary、artifact_sha256）。展示图：`docs/assets/desktop-s3a-control-center-2026-12-26.png`、`desktop-s3a-notifications-2026-12-26.png`、`desktop-s3a-compact-topbar-2026-12-26.png`、`desktop-s3a-battery-settings-2026-12-26.png`、`desktop-s3a-power-menu-2026-12-26.png`。

## 4. 验收中顺手修复与边界

- **验收中修复**：① 通知中心方向键最初只认 `0x48/0x50`，而 ring3 键盘扩展码是 `0x90/0x91`，导致键盘翻页无效；现两者兼容并加日志，QEMU Down/Up 实测通过。② 接通 e1000 后天气卡仍显示 `No network` 与状态矛盾，现 link up 显示 `Weather N/A / Online - no feed`。③ Settings Battery 的 `AC ADAPTER` 在无 ACPI0003 时改显示 `NOT DECLARED`，避免误读为未插电；ACPI 初始化失败缓存避免每秒刷屏。④ 删除控制中心鼠标分支冗余 `if (lbtn) return 1; return 1;`。
- **新登记 `OPEN-DESK-S3A-BACKEND-01`（P2，2026-12-26）**：S3a 实时状态后端边界——QEMU 默认无 ACPI 表，只验证到 `battery_state=DECLARED` 与 `NO READING`，`VALID` 电量/充放电/健康/剩余时间分支与真实电池硬件未测；AC 适配器 `PRESENT/ONLINE/OFFLINE` 分支未测；亮度无 ring3 背光后端；媒体控制/托盘/WiFi 软开关未实现（无假控件）；AC97 只用 QEMU `-audiodev none` 验证寄存器/状态链路，未做人耳可听 QA；`SYS_SYSTEM_STATUS` 写控制与 `SYS_POWER_ACTION` 的“仅 `/bin/udesk64.elf`”权限门禁目前为代码审查，未做普通应用越权负向探针。下一步：真机/带表 QEMU 验证 VALID 与 AC 分支、补背光后端后解除亮度 N/A、补媒体/托盘真实后端、增加非桌面进程调用 261/262 写操作的负向门禁探针。
- `OPEN-DESK-SKIN-01` / `OPEN-DESK-PARITY-01` 中 S3a 子项已补，仍保持开放以跟踪 S3b–S3e 剩余能力；既有 `OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-PID-01` 不变。
- 下一步 P1：按路线进入 **S3d-1 内置应用基础**（Tasks 行选择+结束任务、Files 文件操作/查看器/打开、Editor、About），随后 **S3b 锁屏/登录/账户/OOBE/语言与 IME**；P2 边界穿插处理。
