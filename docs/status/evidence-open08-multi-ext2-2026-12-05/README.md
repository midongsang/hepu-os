# OPEN-08：第二 ext2 实例挂载与 64 位 busy 判定（2026-12-05）

## 结论

本轮把 64 位 VFS 的 ext2 挂载从“单实例别名”扩展为“多槽位实例”：

- P1/root 仍使用槽 0；
- P2、P3、P4 使用槽 1、2、3；
- `vfs64_mount_ext2_slot(prefix, slot)` 以 `translate=0` 挂载同一份
  `vfs64_be_ext2` 后端，由 `ext2_64_bind_mount()` 维护“路径前缀 -> 槽位”表，
  `ext2_64_resolve_path()` 先匹配运行时别名，再匹配 `/cfg`、`/data` 内置前缀；
- `vfs64_umount()` 在移除挂载表项前解绑 ext2 别名，避免卸载后旧路径仍命中旧槽；
- 新增 `syscall64_fd_path_busy(path)`：扫描全部进程槽位的 fd 表，路径相等或位于
  `path/` 下即 busy；`sys_umount(2)` 与 shell `umount` 都先做 busy 判定。

实测结果：

- 用户态 `vfs_test64.elf` 全部 25 项通过，包括：
  - 打开 `/mnt/bin/hello.elf` 后 `umount /mnt` 返回 `-16`（`EBUSY`）；
  - 关闭 fd 后 `umount /mnt` 返回 `0`；
  - 卸载后 `/mnt/...` 立即 `ENOENT`。
- 用户态 `p15_mount_test.elf` 通过 `mount(2)` 把 `hd0p2` 挂到 `/mnt2`：读
  `mntprobe/only.txt` 13 字节 `MNT_ONLY_2026`；持 fd 时 `umount` 返回 `-16`，
  关闭后返回 `0`，卸载后路径 `ENOENT`。
- shell `mount hd0p2 /mnt`、`mount hd0p3 /mnt` 均成功；`ls /mnt` 能看到 P2 上的
  `mntprobe/`，`cat /mnt/mntprobe/only.txt` 为 `MNT_ONLY_2026`，
  `cat /mnt/p15/keep.txt` 为 `CFG_KEEP_2026`；`ls /` 不包含 `mntprobe`。
- `umount /mnt` 后 `mount` 列表只剩 `hd0p1 / boot`；再挂 P3 可读
  `DATA_FREE_2026`，再次 `umount` 成功。
- P1-5 的 create/mount/check 全链路和 host `e2fsck -fn` 仍 PASS。

全量 `tools/gate64.sh` 一次通过：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

两条 shell 路径的 64 位 KUnit 均为：

```text
[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0
```

## 复跑入口

```bash
bash tools/gate_p15.sh
```

`gate_p15.sh` 现在依次执行：

```text
create  -> VFS mount（含 vfs_test64 busy 探针） -> e2fsck -> check -> e2fsck
```

挂载阶段直接使用 `tools/regress/p15_cfg_data.py <img> <workdir> mount`，
断言 `mount`/`umount` 文本、`ls /mnt` 的 `mntprobe/`、`cat` 内容、
以及 `mount` 列表不再含 `/mnt`。

## 关键串口输出

用户态 busy 探针：

```text
[VFS] ok   umount busy while fd open = -16 (want -16)
[VFS] ok   umount after fd close = 0 (want 0)
[VFS] ok   umount already done = -2 (want -2)
[VFS] RESULT: PASS
```

用户态 `mount(2)` 第二实例：

```text
[P15M] ok   mount hd0p2 -> /mnt2 = 0 (want 0)
[P15M] ok   read P2 mntprobe = 13 (want 13)
[P15M] ok   umount P2 busy = -16 (want -16)
[P15M] ok   umount P2 after close = 0 (want 0)
[P15M] RESULT: PASS
```

shell 多实例挂载：

```text
mount hd0p2 /mnt
 mount: 'hd0p2' -> '/mnt' OK
ls /mnt
p15/
mntprobe/
cat /mnt/mntprobe/only.txt
MNT_ONLY_2026
umount /mnt
 umount: '/mnt' OK
mount
 DEVICE       MOUNTPOINT  SOURCE
  hd0p1  /  boot
mount hd0p3 /mnt
 mount: 'hd0p3' -> '/mnt' OK
cat /mnt/p15/free.txt
DATA_FREE_2026
umount /mnt
 umount: '/mnt' OK
```

## e2fsck

create 后：

```text
HEPU_CFG: 14/8192 files (0.0% non-contiguous), 265/2048 blocks
HEPU_DATA: 12/8192 files (0.0% non-contiguous), 263/3750 blocks
```

重启后：

```text
HEPU_CFG: 15/8192 files (0.0% non-contiguous), 266/2048 blocks
HEPU_DATA: 13/8192 files (0.0% non-contiguous), 264/3750 blocks
```

## 设计要点与边界

1. **为什么 `translate=0`**：旧 `vfs64_mount_ext2()` 用 `translate=1`，VFS 会把
   `/mnt/file` 剥成 `/file`，ext2 匹配不到 `/mnt` 前缀就切回槽 0，第二实例
   不可用。改为完整路径交给 ext2，由 ext2 的别名表切槽并剥前缀。
2. **槽位映射**：`partition64_scan()` 的 `parts[0..3]` 对应 P1..P4，分别映射
   槽 0..3；`admin_dev_slot()` 和 `mount_dev_slot()` 都接受 `hd0pN`/`partitionN`/
   `pN`/`N`。
3. **busy 语义**：与 32 位 `vfs_path_busy()` 对齐，只读扫描 fd 表，持
   `g_fd_lock`，不做 IO；路径相等或 `path/` 前缀即 busy。
4. **未完成**：
   - alias 表读取未加锁，SMP2 下 mount/umount 与路径解析的并发压力未做；
   - `admin_fsck --fix` 仍是只读；`admin_mkfs` 仍拒绝；`useradd/userdel` 仍拒绝；
   - `sys_mount(2)` 的 P2 槽 1 已由 `p15_mount_test.elf` 覆盖，P3/P4 槽位
     解析只有代码路径，未逐槽跑用户程序；
   - shell `umount` 的 busy 分支使用同一 `syscall64_fd_path_busy`，但尚未构造
     “shell 执行期间另一个进程持 fd”的并发场景，只验证了用户态 `sys_umount`。

## 证据文件

- `raw/mount.txt`：挂载阶段驱动 stdout，末尾 `P15 PHASE mount PASS`
- `raw/serial-mount.txt`：挂载阶段完整串口
- `raw/vfs-busy.txt`：`[VFS]` 25 行与 `[P15M]` 7 行探针摘录
- `raw/e2fsck-create-cfg.txt`、`raw/e2fsck-create-data.txt`：
  create 后 P2/P3 校验（复用 P1-5 证据目录同一份内容）
- `raw/e2fsck-check-cfg.txt`、`raw/e2fsck-check-data.txt`：
  重启后 P2/P3 校验
- `raw/sha256.txt`：整盘与 P2/P3 切片哈希（复用 P1-5 证据）
- `gate64.txt`：OPEN-08 后的完整 64 位门禁日志
- `gate-ktest.txt`：shell-up / shell-smp2 的 KUnit 结果摘录
