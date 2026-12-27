---
title: P3 控制中心 100%/200% 三页复验与 Audio 卡片裁切修复
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P3 控制中心 200% 三页复验与 Audio 裁切修复（2026-12-28）

> 起因：`OPEN-DESK-SHELL-02` 剩余边界“200% 控制中心三页可读性未重拍/未自动化”。
> 结论：**200% 三页（QUICK CONTROLS / DEVICES / AUDIO）与 100% 对照已截图复验并留证，无重叠/裁切，子项关闭**。复验中顺带发现并修复 100% 默认宽度下 AUDIO 页无设备卡片两行文案被右边框裁切（`SYS_SYSTEM_STATUS REPORTS NO AC97.` 末字贴边）的问题，改用 `draw_text_shrink()`；重新 clean 构建、重建镜像并跑双门禁。

## 1. 改动

| 文件 | 内容 |
|---|---|
| `user/apps/desk_shell/desk_shell.c` | AUDIO 页无音频设备宽高分支（`h >= 388`）中 `NO AUDIO OUTPUT` 与两行说明改为 `draw_text_shrink(&g_surf, card.x + 14, ..., card.w - 28, ..., 10, 8, ...)`，避免 360 宽控制中心（100%）下 `SYS_SYSTEM_STATUS REPORTS NO AC97.` 末字越过卡片右边框；200% 紧凑分支原已使用 `draw_text_shrink`，行为不变。 |
| `docs/status/evidence-hpdesk-p3-cc-200-2026-12-28/` | 100%/200% 各 4 张截图、两套脚本、串口/stdout、构建/镜像/门禁/审计/系统调用/文档日志、镜像哈希、README。 |
| `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md`、`docs/planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md`、`docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md` | 关闭“200% 控制中心三页可读性复验”子项，更新剩余 P3 与状态。 |

## 2. 实现与问题修复

- 复验前先看 100% 默认配置（引擎 1024×768、控制中心 360×390）：AUDIO 页无 AC97 时，卡片 `OUTPUT DEVICE / NO AUDIO OUTPUT / SYS_SYSTEM_STATUS REPORTS NO AC97. / VOLUME AND MUTE ARE DISABLED.` 第二行文字宽度超过卡片可用宽，末尾句点被右边框裁掉（旧 100% 截图放大确认）。
- 将三行改走已有的 `draw_text_shrink`（可用宽 `card.w - 28`，最小字号 8），100% 下保持原字号可读并收进内边距；200% 下仍走 `h < 388` 紧凑卡片分支，三行完整（`NO AC97 - VOLUME/MUTE DISABLED`）。
- 未改控制中心几何、三页导航、点击命中与托盘逻辑。

## 3. 验证结果（最终 clean 构建，2026-12-28）

- 构建：`make -C user clean && make -C user -j4` rc=0（0 error，3 条既有 warning）；`bash tools/make_single_img64.sh` rc=0；内核未改 `ca4a9cd3…c8fa`。镜像 `hepu64_single.img` `e985e942…4c1`、`rootfs.ext2` `88f3ff6c…dc3`、`udesk64.elf` `c8676b03…f04c2`、`desk_shell.c` `427cb1f6…2cd67`（完整见证据 `image-sha256.txt`）。
- QEMU 1024×768 SMP2 100%：4 张截图；`ui_scale geometry 1024x768 logical=1024x768`；`topbar click=gear control_center=1 page=0` → `cc page=1 name=DEVICES` → `cc page=2 name=AUDIO`；AUDIO 修复后两行说明完整显示在卡片内；0 `PANIC/EXCEPTION/STACK SMASH/General protection/Page Fault`；stdout `OK CC100`。
- QEMU 1024×768 SMP2 200%：逻辑 `512×384`，控制中心面板 360×324（`h<370` 紧凑断点）：QUICK 6 状态砖 + VOLUME 行无重叠；DEVICES 四行（NETWORK/AUDIO/POWER/DISPLAY）+ 两按钮 + 页脚按钮无重叠；AUDIO 大号 `NO AC97 DEVICE`、不可用 MUTE、紧凑 `OUTPUT DEVICE` 卡片三行完整且底边在页脚上方；0 内核异常；stdout `OK CC200`。
- 门禁：`gate64 shell/desktop --smp 2` 双 PASS；`audit_ui_layout` PASS；`gen_syscall_doc --check` PASS；`check_docs.py` 0 错 0 警。

## 4. 边界

- 仅覆盖 100%/200% 默认配置三页；125%/150% 与自定义 UI 配置叠加未重拍。
- 无 AC97 时 AUDIO 页走 `NO AC97 DEVICE` 分支；真实音频设备/可拖动音量条分支未新增覆盖。
- 修复仅改 AUDIO 卡片无设备文案绘制，不影响 200% 几何与命中；`OPEN-DESK-SHELL-02` 仍余 P3：触摸手势/捏合缩放（硬件依赖）、联网驱动仓库检查通知（内核/ABI 或 worker 方案）、EDID DPI>200 真机/定制 EDID 实机验证。
