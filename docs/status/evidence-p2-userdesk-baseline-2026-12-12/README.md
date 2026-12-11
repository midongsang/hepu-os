# P2 用户态桌面基线（2026-12-12）

## 结论

32 位与 64 位都已验证同一套 ring3 桌面最小闭环：

- `SYS_FB_DESC -> SYS_FB_ACQUIRE -> 用户态写像素 -> SYS_INPUT_POLL -> SYS_FB_RELEASE`
- 前台 framebuffer owner 由用户进程持有；内核 `hpdesk` 的 present 暂停
- 按 ESC 后释放 owner，`[FB] owner released, kernel present resumed`，回到内核桌面
- 默认启动路径仍是内核 `hpdesk`；本证据用临时 `autostart.cmd` 拉起用户态桌面，未改仓库默认启动项

32 位此前镜像里没有 `/bin/udesk.elf`，只有 initrd 内的 `udesk.elf`。本轮在 `tools/make_hybrid_img.sh` 中补了打包规则，从 `build_v250/user/udesk.elf` 写入镜像 `/bin/udesk.elf`，使 32 位用户态桌面不依赖临时镜像也能复现。

## 32 位证据

启动命令：

```bash
qemu-system-i386 -kernel build_v250/kernel.elf \
  -drive file=/tmp/hepu_udesk32_final.img,format=raw -m 256
```

`/etc/hepushell/autostart.cmd`：

```text
run /bin/udesk.elf
```

串口关键行见 `raw/serial-32-udesk.txt`：

```text
[UPROC] argv[0x00000000] vp=0x4000FE00 src=/bin/udesk.elf
[UDESK] start: 32-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
[UDESK] ESC received, release owner
[FB] owner released, kernel present resumed
[UDESK] release done, kernel present resumed
```

截图：`screen-32-udesk.jpg`、`screen-32-udesk-exit.jpg`。

## 64 位证据

镜像为 `/tmp/hepu_udesk64.img`，同样通过临时 `autostart.cmd` 启动 `/bin/udesk64.elf`。串口关键行见 `raw/serial-64-udesk.txt`：

```text
[Autostart] run /bin/udesk64.elf
[UDESK] start: 64-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
[UDESK] ESC received, release owner
[UDESK] release done, kernel present resumed
```

截图：`screen-64-udesk.jpg`、`screen-64-udesk-exit.jpg`。

## 边界

- 这是最小闭环桌面，不是 `hpdesk` 的完整用户态版本；窗口管理、应用、设置等仍在核内 `hpdesk`。
- 32 位 `udesk.elf` 走 initrd；64 位 `udesk64.elf` 走 ext2 `/bin`，两条加载路径不同，后续迁移需要统一到文件系统路径。
- 32 位镜像仍缺 `/fonts/OpenMonoNerd-Regular.ttf`，终端回退 UI 字体，与本轮桌面基线无关。
- 本轮没有把 `udesk` 设为默认桌面，也没有新增启动菜单项。

## 复现脚本位置

- 32 位打包：`tools/make_hybrid_img.sh`
- 32 位产物：`build_v250/user/udesk.elf`
- 64 位产物：`user/build/udesk64.elf`
- 用户态源码：`user/apps/udesk32/udesk32.c`（32/64 同源，`HEPU_UDESK_64` 切适配层）
