# P2 用户程序加载路径统一（2026-12-12）

## 结论

32 位 `hepu_exec()` 从“只查 initrd”改为“initrd 优先，VFS 兜底”；64 位原本就走 ext2/VFS，本轮不改。现在 32 位也能直接运行只存在于文件系统中的 `/bin/*.elf`，不再要求同名程序必须先烧进 initrd。

## 实测

### 1. initrd 路径不回归

`/etc/hepushell/autostart.cmd`：

```text
run /bin/udesk.elf
```

串口：

```text
[UPROC] exec path=/bin/udesk.elf src=initrd size=13908
[UPROC] argv[0x00000000] vp=0x4000FE00 src=/bin/udesk.elf
[UDESK] start: 32-bit user desktop
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
[UDESK] ESC received, release owner
[FB] owner released, kernel present resumed
[UDESK] release done, kernel present resumed
```

截图：无（沿用基线截图，重点是 `src=initrd`）。

### 2. VFS 路径

把同一个 `udesk.elf` 只写入 ext2 的 `/bin/udesk_vfs.elf`，不放入 initrd；autostart：

```text
run /bin/udesk_vfs.elf
```

串口：

```text
[UPROC] exec path=/bin/udesk_vfs.elf src=vfs size=13908
[UPROC] argv[0x00000000] vp=0x4000FE00 src=/bin/udesk_vfs.elf
[UDESK] start: 32-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
```

截图：`screen-vfs.jpg`。

完整串口见 `raw/serial-initrd.txt`、`raw/serial-vfs.txt`；构建日志见 `raw/build32.txt`。

## 代码边界

- 只改 `services/compat/uproc32.c`，64 位 `hepu_exec()` 未动。
- initrd 仍优先；VFS 只在 initrd 找不到同名程序时启用。
- VFS 读取先走 16KB 静态缓冲；超过 16KB 才 `kmalloc`，读完释放。本轮只实测 13,908 字节的 `udesk.elf`，更大的用户程序尚未压测。
- 相对路径按 `/bin/<name>` 解析；绝对路径原样使用。
- 32 位 ext2 仍是 1KB block 的混合镜像根分区；4K block 的 64 位根分区不用于这条 32 位路径。

## 复现

```bash
make -j4
bash tools/make_hybrid_img.sh
# 在 /tmp/hepu64_hybrid_build/rootfs.ext2 写 /bin/udesk_vfs.elf 和 autostart.cmd
# 再把 rootfs.ext2 写回镜像 LBA122880
```
