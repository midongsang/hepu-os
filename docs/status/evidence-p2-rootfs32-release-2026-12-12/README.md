# 32 位默认 ext2 rootfs 发布验收（2026-12-12）

本目录记录 32 位发布形态从「桌面在 initrd 里」切到「标准磁盘 + ext2
rootfs」后的验收结果。rootfs 是发布根，initrd 只保留一份桌面作为恢复路径。

## 结论

默认构建已经切到 ext2 rootfs：

```bash
tools/make_32bit_disk.sh build/hepu-os-32-rootfs.img
```

产物布局：

| 区域 | LBA | 内容 |
| --- | ---: | --- |
| MBR | 0 | 读 stage2 |
| stage2 | 34 | 32 位引导 |
| 32 位内核 | 100 | `build_v250/hepu-kernel.bin` |
| ext2 rootfs | 4096 | `0x83` 分区，16MB，`/bin/udesk.elf`、字体、壁纸、`/etc` |

需要旧的「仅 MBR + 内核 + initrd」形态时显式设置：

```bash
HEPU_32_INITRD_ONLY=1 tools/make_32bit_disk.sh build/hepu-os-32.img
```

## 三条验收路径

| 路径 | 构造 | 串口判据 | 结果 |
| --- | --- | --- | --- |
| 正常 rootfs | 默认镜像 | `src=vfs`，`[UDESK] main loop alive` | PASS |
| rootfs 缺失 | `HEPU_32_INITRD_ONLY=1` | `src=initrd`，`[UDESK] main loop alive` | PASS |
| rootfs 损坏 | 默认镜像清零分区前 4KB | `src=initrd`，`[UDESK] main loop alive` | PASS |

正常路径串口关键行：

```text
[FS] ext2 filesystem found on IDE drive 0x00000000 partition LBA=0x00001000
[FS] page cache initialized (4096 pages, LRU)
[UPROC] exec path=/bin/udesk.elf src=vfs size=18448
[UDESK] start: 32-bit user desktop
[UDESK] main loop alive, input active
```

截图 `32-rootfs-src-vfs.png` 是同一轮启动抓的桌面。

## 启动修复（为什么之前过不去）

默认镜像第一次在 QEMU 标准 BIOS 盘启动时停在
`[GFX] fb after-desktop-init`，随后 32 位内核在 ACPI 表扫描里反复 `#PF`，
没有 `[FBOWN]` / `[EDESKTOP]` / `src=`。根因有两处：

1. `kernel/boot/acpi.c` 从 `0x400` 读 EBDA 段指针，但 BIOS 的 EBDA 指针在
   `0x40E`。`0x400` 是 BIOS 内存大小字，取出来会被当成 EBDA 段，扫描到
   RAM 顶端，撞上未映射地址。
2. `kernel/mm/paging.c` 只把前 256MB 建成恒等映射；512MB/1GB 机器的
   ACPI RSDT 位于 RAM 顶端（例如 512MB 的 `0x1FFE18FE`），分页开启后
   读表就是 `#PF`。

修复后 ACPI 用 `0x40E` 并校验 EBDA 落在 640KB 以下；32 位直接映射按
`mem_size_kb` 扩到实际 RAM（上限 1GB，避开 3GB 起的 PCI 空洞）。这同时
让 512MB/1GB 机器上的 ACPI 表和高端物理内存可用，而不是只修一个镜像。

## 构建与验收环境

- QEMU 32 位：`.toolchain/pkg/root2/usr/bin/qemu-system-i386`
- 内存：`-m 512` 与 `-m 1024` 各跑一次正常路径
- 显示：`-vga std`，1920×1080，`-display none`
- 串口：`-serial file:...`
- rootfs 构建：`tools/make_rootfs32.sh`，`mke2fs -d`；在支持用户命名空间的
  构建机上用 `unshare -r` 写盘，`/`、`/bin`、`/etc` 属主为 `root:root`
- rootfs 内容清单见 `rootfs32-tree.txt`

## 产物校验

```text
89a261a67c822fe3c67d20c681481716b0202bf1d6c431dd194a1e49e31bbee9  hepu32_rootfs_release_final2.img
1c8fdda750bd1542b201021355c26cb7127362d4ec8d833e38e8e16a845ee208  hepu-os-32-rootfs.ext2
cc0750d611e7112d5f1e0dadcea006fbf23111d4d0949d4b33f304e934c47c20  hepu32_initrd_only_final2.img
```

## 回归

- `tools/regress32.sh`：`serial=1 initrd=1 net=1 desk=1 fault=0 bound=1`，
  32 位内核冒烟 PASS。
- `tools/gate64.sh`：shell UP、shell SMP2、desktop SMP2 全部 PASS；
  64 位路径未改。
- 全量 `tools/gate.sh` 在本轮出现过一次 64 位 desktop 标记缺失（同一镜像
  单独重跑 `tools/gate64.sh` 通过），该现象与 32 位 rootfs 改动无调用关系；
  发布前仍需把全量门禁跑到稳定 PASS。

## 文件

| 文件 | 说明 |
| --- | --- |
| `32-rootfs-src-vfs-serial.txt` | 512MB 正常 rootfs 串口 |
| `32-rootfs-src-vfs-1g-serial.txt` | 1GB 正常 rootfs 串口 |
| `32-rootfs-src-vfs.png` | 正常 rootfs 桌面截图 |
| `32-rootfs-missing-initrd-serial.txt` | 无 rootfs 分区，回退 initrd |
| `32-rootfs-corrupt-initrd-serial.txt` | rootfs 损坏，回退 initrd |
| `rootfs32-tree.txt` | rootfs 根目录与 `/bin/udesk.elf` 的 debugfs 信息 |
| `build-32rootfs.log` | rootfs + 磁盘构建输出 |
| `SHA256SUMS` | 本轮镜像与 rootfs 哈希 |
