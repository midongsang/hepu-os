# P0-3 USB 大容量存储：生产挂载写路径与文件读回（QEMU 64 位）

日期：2026-11-30
范围：64 位保护模式、`piix3-usb-uhci + usb-storage`、64MB ext2 U 盘夹具
结论：**QEMU 生产挂载写读闭环**；真机 USB 写盘 / 高 LBA 读回边界保留，不宣称已通过。

## 1. 本轮目标

把 P0-3 从“探针能读写扇区”推进到**生产挂载路径**：

1. `usb mount` 干净挂载，不在用户盘上创建任何测试目录；
2. 挂载后 `ls`、`cat` 能读回 U 盘既有文件；
3. 挂载后 `mkdir`、`write` 能落盘，并能 `cat` 读回；
4. `usb umount` 能切回真实根分区（GPT 根分区起始 LBA 264192），并读回根盘文件。

## 2. 夹具

```bash
truncate -s 64M /tmp/p03-usb.img
mkfs.ext2 -F -b 4096 -L HEPU_USB /tmp/p03-usb.img
debugfs -w -R "write /tmp/p03-hello.txt /hello.txt" /tmp/p03-usb.img
```

- `/hello.txt`：34 字节，内容 `hepu usb production mount fixture\n`
- 夹具哈希见 `fixture-sha256.txt`
- 挂载前宿主目录见 `host-before.txt`

## 3. QEMU 启动参数（关键）

```text
-drive if=none,id=usbdrv,file=/tmp/p03-usb.img,format=raw,cache=none
-device piix3-usb-uhci,id=uhci0
-device usb-storage,drive=usbdrv,id=msc0
-m 1024 -smp 2
```

UEFI pflash 启动 `/tmp/p03-ev/build/hepu.img`，菜单选 `3` 进 64 位保护模式。
完整自动复现见 `repro.sh`。

## 4. 串口关键结果

原始串口见 `serial-usb-mount.txt`：

```text
[USB64] INQUIRY: QEMU / QEMU
[USB64] Capacity: 64 MB (131072 blocks)
usb mount
[EXT2_64] Mounted (blksz=0x1000 groups=0x1)
usb mount: OK (ext2 on usb)
hepu@os:~$ ls
lost+found/
hello.txt
hepu@os:~$ cat /hello.txt
hepu usb production mount fixture
hepu@os:~$ mkdir /p03dir
Created directory: /p03dir
hepu@os:~$ write /p03dir/note.txt p03-usb-write-readback
Wrote 22 bytes to /p03dir/note.txt
hepu@os:~$ cat /p03dir/note.txt
p03-usb-write-readback
hepu@os:~$ usb umount
[EXT2_64] Mounted (blksz=0x1000 groups=0x1)
usb umount: OK (back to system disk)
hepu@os:~$ cat /ime.conf
sys.lang=zh
sys.ime_mode=zh
sys.ime_candidates=9
sys.ime_freq=on
```

## 5. 宿主侧独立核对

`host-after.txt` 显示 U 盘根目录：

```text
12  100644 hello.txt 34
13  40755  p03dir
```

`host-note.txt` 从镜像内读回 `p03-usb-write-readback`，与客串口一致。
挂载前后均无 `/ndir`/`/ndir2`：`usb mount` 已不再做写自检。

## 6. 本轮修复

1. **`shell_cmd_cat` 假失败**：原来只在读满 4KB 时才清 `first`，小文件成功读出后仍会打印
   `No such file or empty`。改为首次成功读取即清 `first`。
2. **`cat` 尾换行只写 VGA**：改用 `vga_puts("\n")`，串口证据不再和下一行提示符粘连。
3. **`usb mount` 写自检污染用户盘**：删除固定名 `/ndir`→`/ndir2` 自检。mount 操作本身不再写盘；
   写路径由显式 `mkdir`/`write`/`cat` 验证。
4. **`usb umount` 硬编码根分区偏移 13000**：改为使用启动时 GPT 扫描登记的
   `ext2_64_root_partition_offset()`（当前镜像为 264192）。
5. **块缓存跨设备污染**：`storage_hal_set_device()` 切换 IDE/USB 时调用 `blk_cache_flush()`。
   缓存只按 LBA 索引，不含设备代号；不清理会在同 LBA 命中上一块盘的数据。

## 7. 仓库门禁

`bash tools/gate.sh` → `GATE: PASS`：32/64 位构建 0 error、VFS 跨启动 PASS、带盘 `p3-security` 2/2/0、kunit 连续 3 次 ALL PASS。完整日志见 `repo-gate.txt`。

## 8. 不宣称的边界

- 本轮是 **QEMU + usb-storage 夹具**，不是真实 UHCI/USB 主控 + 真 U 盘；
- 未验证真机 USB 写盘、掉电中断写、多扇区写原子性、STALL/NAK 错误恢复；
- 未验证真机高 LBA 读回；既有 OPEN-02 探针证据仍是 QEMU 边界；
- `usb mount` 操作已不写盘，但生产挂载仍无只读挂载标志/写保护开关，后续可加。
