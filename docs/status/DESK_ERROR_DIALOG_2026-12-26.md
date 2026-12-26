---
title: "桌面应用启动失败提示改为模态弹窗（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: user/apps/desk_shell/desk_shell.c
---
# 桌面应用启动失败提示改为模态弹窗（2026-12-26）

> 背景：S2c 首版把 `hepu-runapp` 的缺库错误画在屏幕底部 32 px 红色横幅（450 tick 自动消失）。用户反馈改为弹窗；本改动替换为模态错误对话框，无内核改动。

## 1. 改动

- **底部红色横幅 → 居中模态弹窗**：500×210 圆角卡片（`LAUNCH FAILED` 红色标题 + 错误图标 + 自动换行正文 + `OK` 按钮 + `ENTER / ESC` 提示），背景叠加暗色遮罩；不再自动超时消失。
- **模态输入拦截**：弹窗打开时独占键盘与鼠标——`OK` 按钮点击、`Enter`、`Esc` 或空格关闭；点击弹窗外部不会穿透到桌面或关闭弹窗。
- **再次失败仍提示**：关闭弹窗时清空 `g_ext_err_seen` 去重缓存；同一缺库应用再次启动会重新弹出（修复首版同错误二次静默不显示的问题）。
- 仅改 `user/apps/desk_shell/desk_shell.c`（`draw_runapp_dialog`、`runapp_dialog_geom`、`runapp_wrap_lines`、`runapp_dialog_ok_hit`、`runapp_dialog_dismiss`、`handle_input` 顶层拦截）。

## 2. QEMU 验证（1024×768，SMP2，全新镜像 + `com.hepu.errmissing` 夹具）

| 场景 | 结果 | 证据 |
|---|---|---|
| 启动缺 `runtime-x11,runtime-32` 的外部应用 | 居中弹窗 `LAUNCH FAILED` + 缺库原因/应用 ID + `OK`，背景暗色遮罩 | `01-launch-error-dialog.png` |
| 弹窗打开时点击外部 (900,650) | 弹窗保留，不穿透；仅光标移动导致像素差 | `02-outside-click-keeps-dialog.png` |
| 点击 `OK` | 弹窗关闭回桌面 | `03-ok-dismissed.png` |
| 再次启动同一应用 | 弹窗再次出现（去重缓存已清），截图与首弹窗逐像素一致 | `04-relaunch-error-shown-again.png` |
| 弹窗打开时按 `Enter` | 关闭弹窗 | `05-enter-dismissed.png` |
| 弹窗打开时按 `Esc` | 关闭弹窗 | `06-esc-dismissed.png` |
| 串口统计与稳定性 | 3 次 runapp 错误 / 3 次 dialog dismissed；0 `PANIC` / 0 `EXCEPTION` / 0 `STACK SMASH` | `serial.txt` |
| 回归门禁 | `gate64 --mode desktop --smp 2` PASS、`gate64 --mode shell --smp 2` PASS、`check_boot_layout` OK | `gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt` |

## 3. 证据与展示图

- 证据目录：`docs/status/evidence-desk-error-dialog-2026-12-26/`（6 张截图、串口、门禁日志、`summary.txt`、`artifact_sha256.txt`）
- 展示图：`docs/assets/desk-launch-error-dialog-2026-12-26.png`

## 4. 边界

- 错误正文按 12 px 字体最多显示 4 行，宽度随屏宽自适应（上限 500 px），超长消息会截断；当前 `hepu-runapp` 错误消息远短于上限。
- 该弹窗只覆盖 `hepu-runapp` 启动失败（缺运行库/未知应用等 `/tmp/hepu-runapp.err` 消息）；其他应用内错误仍由各应用自行处理。
