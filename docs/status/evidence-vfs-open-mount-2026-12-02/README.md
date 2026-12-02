# VFS open/mount 64 位运行证据（2026-12-02）

## 结论

`SYS_MOUNT/SYS_UMOUNT` 已进入 64 位 syscall dispatch；当前实现支持把 boot ext2
以别名挂到空目录，`vfs_test64` 在 `-smp 1` 与 `-smp 2` 均输出
`[VFS] RESULT: PASS`，全量 `tools/gate64.sh` 为 `GATE64: PASS`。

本批同时补上 `fsck` 的块指针范围检查：正常镜像 `CLEAN`，注入
`Inode 89 block[0]=999999` 的镜像报 `bad block pointer` 与 `RESULT: ISSUES`。

## 改动

- `kernel/arch/x86_64/vfs64.h/.c`
  - 挂载表项改为自有 `prefix[256]`，新增 `translate/fixed` 两个生命周期标记。
  - `vfs64_mount_alias`：把同一个后端挂到新前缀，后端收到剥掉前缀后的本地路径。
  - `vfs64_mount_ext2`：SYS_MOUNT 的 boot ext2 受支持子集。
  - `vfs64_umount`：只允许移除运行时别名；根 `/`、`/dev` 返回 `-EBUSY`。
  - 挂载表加自旋锁；`find_mount_copy` 锁内拷出一份，避免 umount 与 lookup 并发。
  - `lookup/create/iterate/stat/unlink/mkdir/rmdir` 统一走最长前缀翻译。
- `kernel/arch/x86_64/syscall64_full.c`
  - `sys_mount/sys_umount`：拷贝用户 `source/target/fstype`，`target` 走
    `copy_user_path`（支持 cwd 相对路径）；只接受 boot ext2；flag 只允许 0 或
    `MS_MGC_VAL`；错误码明确。
  - syscall 表新增 `[SYSCALL_MOUNT]`/`[SYSCALL_UMOUNT]`。
- `kernel/arch/x86_64/shell_cmd_admin64.c`
  - shell `mount/umount` 不再只记管理表：`mount` 同时注册 VFS 别名，`umount`
    同时移除；VFS 失败时不写管理表；成功打印 `mount: 'src' -> 'dst' OK`。
- `kernel/arch/x86_64/shell64.c`
  - shell `ls` 先 `vfs64_iterate`，未命中再回退 ext2；别名挂载在 shell 下可见。
- `kernel/arch/x86_64/ext2_fsck64.c`
  - 普通文件/目录的 15 个块指针必须落在 `[first_data_block, blocks_count)`；
    越界打印 inode、块指针下标和值；设备 inode/快速符号链接不误报。
- `user/apps/vfs_test64.c`、`user/Makefile`、`tools/make_single_img64.sh`
  - 新探针及 `/bin/vfs_test64.elf`；镜像创建 `/mnt`。
- `tools/regress/gate64.py`
  - shell 门禁新增 `exec /bin/vfs_test64.elf`，要求 `[VFS] RESULT: PASS`。

## 探针断言（UP/SMP2 同一组）

- `open missing ENOENT = -2`，紧接着 `open after ENOENT fd=3`：失败不占 fd。
- `open vfsdemo = 1`、`vfsdemo read = 1`、`vfsdemo payload = 1`：节点
  open/read/close 路径可达。
- `mount hd0 /mnt = 0`；重复挂载 `-16`；坏设备/坏类型 `-19`；挂载点不存在
  `-2`；挂载点是文件 `-20`。
- `open /mnt absolute = 1`；`chdir /mnt = 0`；`getcwd /mnt`；`open relative
  through mount = 1`：别名前缀翻译正确。
- `umount /mnt = 0`；`open after umount ENOENT`；`relative after umount
  ENOENT`；再次 umount `-2`；`umount root EBUSY = -16`。

shell 侧另跑 `mount hd0 /mnt` -> `mount: 'hd0' -> '/mnt' OK`，
`ls /mnt/bin` 列出 `hello.elf`/`vfs_test64.elf` 等条目，`umount /mnt` ->
`umount: '/mnt' OK`，再 `ls /mnt/bin` 回 `No such file or directory`。
这证明 shell `ls` 已优先走 VFS，不再只走 ext2 直调。

fsck 故障注入：把正常镜像 ext2 分区里的 `/bad/x` inode 89 的
`block[0]` 改成 `999999`，启动后 `fsck` 输出
`ERROR: Inode 89 bad block pointer[0] = 999999`、`Errors found: 1`、
`[FSCK] RESULT: ISSUES`；同一构建的正常镜像输出 `[FSCK] RESULT: CLEAN`。
坏镜像哈希 `d1e531352478707e7d63a0eff5a82e8cc85eb555e7716031b5b546c7169065c9`，
只用于验证，不入库。

## 复跑

```bash
make -C kernel/arch/x86_64 -j4
make -C user -j4
HEPU_IMG=/tmp/hepu64_vfs.img HEPU_BUILD_DIR=/tmp/hepu64_vfs_build \
  bash tools/make_single_img64.sh
# 用 tools/regress/gate64.py 的 boot_common 进 pre-desktop shell，然后：
#   exec /bin/vfs_test64.elf
HEPU_GATE_RUNDIR=/tmp/hepu64_gate_vfs \
HEPU_GATE_IMG=/tmp/hepu64_gate_vfs.img \
HEPU_GATE_BUILD=/tmp/hepu64_gate_vfs_build \
  bash tools/gate64.sh
```

工具链 QEMU 需要 `LD_LIBRARY_PATH`、`QEMU_DATADIR`、`QEMU_MODULE_DIR`；`tools/gate64.sh` 已设置。

## 产物哈希

见 `sha256.txt`：

- `build_x86_64/hepu-kernel64.bin` `25eaa6a1fa13b19d036ad5b4dfb7e5442ca277a4fcaa400e21165e24db51fd91`
- `user/build/vfs_test64.elf` `0a793f6601295e50bdd86051d9a587e9f9c3abe744684238eaf2eeb773106129`
- `/tmp/hepu64_vfs.img` `77b213c867c65ba28af034f38a6ab36b457467156d929a5f22d4a9a51cc71fea`
- `/tmp/hepu64_gate_vfs.img` `93549b4b9a8b076dab6f246127031573dc8e745f47d5dd04fd34955039e30c87`

## 边界（如实标注）

- 只有 boot ext2 一个块文件系统实例；`mount` 是同一后端的别名，不是第二块设备。
- 不支持 `MS_RDONLY/MS_REMOUNT`、非 ext2 类型、`MNT_DETACH/MNT_FORCE`。
- 挂载点由 syscall 层允许非空目录（POSIX 允许覆盖）；shell `mount` 仍先检查空目录。
- `umount` 不检查“有打开 fd 的忙挂载”；当前没有挂载引用计数。
- `fs_do_open` 只做 VFS lookup + 建文件，不长期持有 `vfs_file`；读/写路径每次
  经 `vfs64_read_path/vfs64_write_path` 调节点 ops 的 open/read/close，属于 v1
  临时快照边界。后续要做持久句柄需改 fd 表。
- shell `ls` 已改为先 `vfs64_iterate`、未命中再回退 ext2；`/dev` 后端没有
  `iterate`，所以 `ls /dev` 仍走 ext2 回退，这是伪设备目录的边界。
- `fsck` 只做只读检查，不自动修复；本次只补“报坏块指针”，不做
  `--fix` 写回。

## 证据文件

- `serial-smp1.txt`、`serial-smp2.txt`：单独跑 `vfs_test64` 的完整串口。
- `gate64.log`：全量门禁输出，三段均 PASS。
- `gate-shell-up-serial.txt`、`gate-shell-smp2-serial.txt`、`gate-desktop-smp2-serial.txt`：门禁原始串口。
- `shell-mount-ls.txt`：shell `mount`/`ls`/`umount` 实测。
- `fsck-clean.txt`、`fsck-bad-block.txt`：正常/坏块指针镜像的 fsck 串口。
- `vfs_test64.c`：测试源码副本。
- `sha256.txt`：产物哈希。
