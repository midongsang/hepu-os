# P2 用户态窗口层证据（2026-12-12）

## 结论

32/64 位用户桌面已经共用同一套窗口层 `udesk_wm.c`，窗口列表、z-order、焦点、标题栏拖拽、关闭按钮、dock 恢复、顶栏/阴影/边框/合成绘制都从内核 `hpdesk` 搬到了 ring3。

提交：`880dbcb feat(p2): move window layer into 32/64-bit user desktop`

- 32 位：`build_v250/user/udesk.elf`，18,448 字节。
- 64 位：`user/build/udesk64.elf`，12,200 字节。
- 32/64 位都实测启动到双窗口，串口有 `fb_acquire`、`scene submitted`、`main loop alive`。

## 32 位交互

启动镜像：`/tmp/hepu_wm32_final.img`，autostart `run /bin/udesk.elf`，1920×1080。

| 截图 | 结果 |
| --- | --- |
| `32-initial.jpg` | `HEPU WINDOW MANAGER` + `SYSTEM` 双窗口，顶栏、dock、阴影、关闭按钮都可见 |
| `32-drag.jpg` | 标题栏拖拽后窗口从 `(530,310)` 移到 `(630,390)`，窗口整体移动 |
| `32-close.jpg` | 点被拖拽窗口的关闭按钮后该窗口消失，`SYSTEM` 保留，dock `SYS` 高亮 |
| `32-restore.jpg` | 点 dock `WM` 后窗口恢复并置顶，`WM` 高亮 |

串口：`32-serial.log`，无 `user page-fault`、无 `[UEXC]`，只有正常的启动、持屏和主循环日志。

## 64 位交互

启动镜像：`/tmp/hepu_udesk64b.img`，autostart `run /bin/udesk64.elf`，1920×1080。

| 截图 | 结果 |
| --- | --- |
| `64-initial.jpg` | 同一份窗口层源码链接出的 64 位桌面，双窗口、顶栏、dock、阴影一致 |
| `64-drag.jpg` | 标题栏拖拽后窗口从 `(530,310)` 移到 `(630,390)`，64 位输入链路可用 |

串口：`64-serial.log`，`[UDESK] start: 64-bit user desktop`，无用户态崩溃。

64 位本轮取到启动和拖拽；关闭/恢复与 32 位共用 `udesk_wm.c` 同一分支，32 位已完整实测。64 位 QEMU 的 PS/2 相对鼠标在连续点击时坐标漂移较大，单独补 64 位关闭截图前需要先固定输入坐标。

## 拖拽后关闭异常的处理

之前 32 位“先拖拽再关闭”出现画面只剩背景和 dock。复现后确认不是窗口状态丢失：关闭后 `wm->count=2`，`SYSTEM.visible=1`，只是用户进程在重绘时卡住，桌面停在半帧。

根因在绘制基础设施：

- `fill_rect()` 没有对 `x/y/w/h` 做屏幕裁剪，异常几何会变成超大逐像素循环。
- `draw_text()` 没有长度上限，异常字符串会无限读。

修复：

- `fill_rect()` 先做负坐标、越界、零/负宽高裁剪，再进入循环。
- `draw_text()` 最多绘制 128 个字符。
- 这两处保护对 32/64 共用，不影响正常窗口布局。

修复后同一套 QMP 相对鼠标序列可以稳定完成：拖拽 → 关闭 → dock 恢复，截图见上表。

## 构建与运行

32 位：

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -j4
bash tools/make_hybrid_img.sh
# 根分区 /tmp/hepu64_hybrid_build/rootfs.ext2，混合镜像 ext2 起始 LBA122880
```

64 位：

```bash
make -C user -B user/build/udesk64.elf
# rootfs /tmp/hepu64_build/rootfs.ext2，4KB block，ext2 起始 LBA13000
```

构建日志：`build-32.log`、`build-64.log`。

## 未覆盖

- 64 位关闭/dock 恢复的独立截图（输入坐标未固定）。
- 32 位磁盘完整引导：当前仍是 `-kernel` + 挂载镜像验证。
- 物理机三台（UEFI x86_64、legacy BIOS 32 位、8GB 以上 SMP2）仍未开始。
