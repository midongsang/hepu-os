# P0-4 首屏素材（2026-12-11）

镜像：`dist/v0.69.1/hepu64_uefi.img`（UEFI，310395904 B）
环境：QEMU 6.2.0 / TCG / OVMF 4M / 1920×1080

## 产物

| 文件 | 规格 |
| --- | --- |
| `docs/assets/hepu-demo-0.69.1.gif` | 900×506，31 帧，delay=26，8.06 秒，4018059 B |
| `docs/assets/desktop-0.69.1.jpg` | 1920×1080 |
| `docs/assets/task-manager-0.69.1.jpg` | 1920×1080 |
| `docs/assets/lock-screen-0.69.1.jpg` | 1920×1080 |
| `docs/assets/text-mode-0.69.1.png` | 1920×1080，80×25 文本输出 |

GIF 内容顺序：桌面 → F12 开终端 → `help` → Ctrl+Space 切中文 → 输入 `nihao`，候选 `1.你好 2.你好吗` → 空格提交 → Ctrl+W 关终端 → 空格开启动器 → Down/Right/Enter 开任务管理器。

## 复现命令

```bash
# 实机帧：QEMU monitor screendump + QMP input-send-event
# 输入法：Ctrl+Space 切 ZH；候选条出现后空格提交
# 任务管理器：桌面空格开启动器，Down/Right/Enter 选中 Task Manager

# GIF 合成
convert -delay 26 -loop 0 .run/final-clip/f*.ppm \
  -resize 900x506 -colors 256 -layers Optimize \
  docs/assets/hepu-demo-0.69.1.gif

# 文本模式截图
bash tools/demo.sh --text --shot 60
```

## 口径

- 任务管理器当前 UI 为英文；README 已删掉“中文任务管理器”的旧文案。
- `demo.sh --shot` 默认会在 GUI healthy 后 2 秒截图，实际拍到锁屏；README 第三条已改成“启动自检”，不再写成“启动并截图”。
- 文本模式截图是“保护模式”启动日志，不是图形初始化失败后的自动提示页；P0-4 交付时 `boot_degrade_show_text_error()` 没有调用点。P1 已把它接到 `boot_degrade_force_text()` 的图形失败诊断路径，证据见 `docs/status/evidence-p1-boot-evidence-2026-12-11/`。README 只写“关闭图形栈后仍能启动到文本输出 / 连续失败 3 次自动落到保护模式”，没有声称所有机器都会自动弹出降级提示。
