# OPEN-08：内核内 mkfs（非启动分区，2026-12-05）

## 结论

`mkfs` 不再是空壳拒绝命令。64 位 shell 现在可以格式化 **非启动的 P4**：

```text
mkfs hd0p4
 mkfs: 'hd0p4' formatted ext2 HEPU_P4 (5000 sectors, lba=519000)
mount hd0p4 /mnt4
 mount: 'hd0p4' -> '/mnt4' OK
write /mnt4/p4.txt P4_MKFS_OK
Wrote 10 bytes to /mnt4/p4.txt
cat /mnt4/p4.txt
P4_MKFS_OK
mkfs partition4
 mkfs: refused - 'partition4' is mounted
umount /mnt4
 umount: '/mnt4' OK
```

安全边界：

- P1/启动分区、P2 `/cfg`、P3 `/data` 一律拒绝；
- 已挂载的槽位（运行时别名存在）拒绝；
- 只接受 MBR 中 `type=0x83`、至少 4096 扇区的 P4；
- 格式化后立即 `ext2_64_mount_slot(3, lba)` 重新读超级块，读失败会报错；
- 失败路径沿用 `ext2_64_mkfs` 的“清超级块魔数”，避免下次启动误判。

host `e2fsck -fn` 对 P4 切片：

```text
HEPU_P4: 11/8192 files (0.0% non-contiguous), 262/625 blocks
```

## 复跑入口

```bash
bash tools/gate_p15.sh
```

P1-5 镜像现在带四个分区：

```text
P1 LBA13000 size458752  (系统根)
P2 LBA472000 size16384  (/cfg)
P3 LBA488500 size30000  (/data)
P4 LBA519000 size5000   (/p4, mkfs 测试)
```

`tools/regress/p15_cfg_data.py <img> <workdir> mount` 的 mkfs 段落：

```text
mkdir /mnt4
mkfs hd0p4
mount hd0p4 /mnt4
write /mnt4/p4.txt P4_MKFS_OK
cat /mnt4/p4.txt
mkfs partition4          # 已挂载 -> 拒绝
umount /mnt4
mkfs hd0p2               # 系统 /cfg -> 拒绝
```

## 实现

`kernel/arch/x86_64/shell_cmd_admin64.c` 的 `cmd_admin_mkfs()`：

1. `admin_dev_slot()` 把 `hd0p4`/`partition4`/`p4`/`4` 解析为槽 3；
2. 拒绝槽 0（P1）和槽 1/2（P2/P3 系统分区）；
3. `ext2_64_slot_alias_exists()` 检查运行时挂载别名，已挂载拒绝；
4. `partition64_scan()` 校验分区存在、`type=0x83`、扇区数；
5. `ext2_64_mkfs(lba, sectors, "HEPU_P4")` 格式化；
6. `ext2_64_mount_slot(3, lba)` 读回超级块并登记槽位，供后续
   `mount hd0p4 /mnt4` 使用。

`ext2_64.c` 新增两个只读辅助：

- `ext2_64_slot_valid(slot)`；
- `ext2_64_slot_alias_exists(slot)`（持 `fs_lock` 扫描 alias 表）。

## 边界

- 只有 P4 可格式化；P2/P3 是系统 `/cfg` `/data`，本轮不做在线重格式化；
- 没有交互确认提示，命令参数本身就是显式设备选择；
- 失败注入（写盘中途掉电/部分写）未做；
- `admin_fsck --fix` 仍是只读，未在本轮接入；
- 多用户/组模型仍未做。

## 证据文件

- `raw/mount.txt`：挂载阶段驱动 stdout，含三处 mkfs 输出和 `P15 PHASE mount PASS`
- `raw/serial-mount.txt`：挂载阶段完整串口
- `raw/e2fsck-p4.txt`：host `e2fsck -fn` 对 P4 切片的输出
- `raw/sha256.txt`：整盘与切片哈希（复用 P1-5 证据）
- `gate64.txt`：mkfs 改动后的完整 64 位门禁日志
