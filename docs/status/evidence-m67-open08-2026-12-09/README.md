# M67 OPEN-08 证据（2026-12-09）

范围：64 位 fsck 目录/inode 修复、图形多账户登录、安装器保留 `/cfg`。
运行环境：QEMU，legacy BIOS 直启；1 CPU（登录）/1 CPU（安装与 fsck）。

## 1. fsck 注入修复

镜像：`work/m67_fsck_repair.img`（由 `work/m67_fsck_src.img` 复制后注入 P1 损坏）。
注入内容：

- `/dirfix/keep.txt` 目录项 `rec_len` 从 4072 改为 4；
- 空 FIFO `/empty` 对应 inode 101 设置 `links_count=0`，根目录项 inode 字段清 0，制造零块孤儿 inode。

客户机串口（`work/fsck_m67_repair_serial.txt`）：

```
[FSCK-FIX] free counts already consistent
[FSCK64] repair: dirs=18 fixed_entries=1 orphan_inodes=1 skipped_orphans=0
[FSCK-FIX] repaired directory/inode entries=2
...
[FSCK64] Errors found: 0
[FSCK64] Filesystem is CLEAN
[FSCK] RESULT: CLEAN
cat /dirfix/keep.txt -> DIRFIX_KEEP_2026
```

修复后 P1 切片 host `e2fsck -fn`：

```
HEPU_ROOT: 105/57344 files (0.0% non-contiguous), 6419/57344 blocks
rc=0
```

命令：

```bash
# 提取 P1、debugfs 注入、写回后启动
python3 /tmp/m67_install_probe.py check work/m67_fsck_repair.img
```

## 2. 图形多账户登录

镜像：`work/m67_login.img`，预置：

- `/account.conf`：机主 `owner`，role=2；
- `/users.conf`：`alice` uid=1001 gid=1000 role=1；
- `/groups.conf`：`users` gid=1000。

QEMU 桌面 + PS/2 键盘，串口（`work/login_m67_serial.txt`）：

```
LOGIN_PAGE_OK
ACCOUNT_SWITCH_OK
ALICE_LOGIN_OK
UNLOCK_FADE_OK
```

对应串口行：

```
[LOCK] state: lock -> login (key)
[LOCK] login account -> alice
[LOCK] auth ok user=alice role=1, starting unlock fade
[AUTH] session user=alice role=1
[LOCK] state: login -> unlocking
```

## 3. 安装器保留 `/cfg`

源盘：`work/m67_install_src2.img`（含修复后 install64）。
目标盘：`work/install_cfg_target3.img`，预置旧 P2 ext2，内含 `/keepdir/keep.txt = CFG_PRESERVE_2026`。
安装串口：`work/install_cfg_m67_serial_install2.txt`。

关键输出：

```
P2(配置) LBA=471752 扇区=26252
[保留] 目标 P2 已有 ext2 /cfg，不格式化
MBR 已补 P2/P3 分区项
rootfs 拷贝完成, 扇区=458752
P2 保留现有 ext2 (/cfg 不格式化)
P3 格式化完成
```

安装后目标 MBR：

```
槽 0: 0x83 LBA=13000  扇区=458752
槽 1: 0x83 LBA=471752 扇区=26252
槽 2: 0x83 LBA=498004 扇区=26252
```

目标 P2 `debugfs cat /keepdir/keep.txt` -> `CFG_PRESERVE_2026`；host `e2fsck -fn` clean。
补 BIOS 启动区后启动目标盘，串口（`work/install_cfg_m67_serial_boot.txt`）：

```
[PARTS] P0x2 type=0x83 lba=0x732C8 sz=0x668C ext2=0x1
[MOUNT] P0x2 = /cfg (用户配置分区)
[MOUNT-OK] P0x2 rc=0x0 mounted
cat /cfg/keepdir/keep.txt -> CFG_PRESERVE_2026
```

## 4. 全量门禁

`work/full_gate_m67_open08.log`：提交前最终 `tools/gate.sh` 结果：

```
[1/8] 构建 32 位 0 error
[2/8] 构建 64 位 0 error
[3/8] VFS 跨启动 写阶段 + 读阶段 PASS
[4/8] 带盘冒烟 p3-security: passed=2 failed=0 skipped=0
[5/8] kunit 连续 3 次 ALL PASS（每次 p3-security 2 passed / 0 failed）
[6/8] 64 位运行时 GATE64-SHELL smp=1/2 PASS、GATE64-DESKTOP smp=2 PASS
[7/8] 布局审计 AUDIT PASS 0 error/0 warning、MATRIX PASS cells=612
GATE: PASS
```

代码提交 `85c1384`。
