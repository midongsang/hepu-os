# P1-5 `/cfg` / `/data` 目标盘自动 mkfs、挂载与读写（2026-12-05）

## 结论

四分区目标盘首次启动时，P2（`HEPU_CFG`）与 P3（`HEPU_DATA`）自动 mkfs，
挂载为 `/cfg`、`/data`；目录创建、直接 `write` 新建文件、`cat`、`stat` 均通过。
同一镜像重启后：

- `/cfg/p15/keep.txt` 内容仍为 `CFG_KEEP_2026`，说明 `/cfg` 跨重启保留；
- `/data/p15/free.txt` 内容仍为 `DATA_FREE_2026`，说明 `/data` 重启后仍可读；
- 重启后向 `/data` 新建 `after_reboot.txt` 并写 17 字节成功；
- 重启后向 `/cfg` 新建 `cfg2.txt` 并写 13 字节成功。

host `e2fsck -fn` 对 create 后与重启后的 P2/P3 切片均返回 0，无输出告警。
P1-5 后完整 `gate64` 连续三轮结果见文末。OPEN-08 的 VFS 多实例挂载另见
`docs/status/evidence-open08-multi-ext2-2026-12-05/`。

## 复跑入口

```bash
bash tools/gate_p15.sh
```

脚本会重新构建 64 位内核与用户程序、从 `tools/make_single_img64.sh` 生成
单分区基准镜像，再复制并写入 P2/P3 的 MBR 项；P2/P3 保持全零以触发首次
自动 mkfs。随后依次执行：

```bash
python3 tools/regress/p15_cfg_data.py <img> <workdir> create
e2fsck -fn <P2 切片>
e2fsck -fn <P3 切片>
python3 tools/regress/p15_cfg_data.py <img> <workdir> check
e2fsck -fn <P2 切片>
e2fsck -fn <P3 切片>
```

`gate_p15.sh` 使用 `set -euo pipefail`，任一阶段失败即退出；`e2fsck` 输出
同时写入 `raw/e2fsck-*.txt`。

## 关键串口输出

首次启动：

```text
[MKFS] P0x2 (HEPU_CFG) rc=0x0 -> /cfg,/data ready
[MKFS] P0x3 (HEPU_DATA) rc=0x0 -> /cfg,/data ready
[MOUNT-OK] P0x2 rc=0x0 mounted
[MOUNT-OK] P0x3 rc=0x0 mounted
```

create 阶段：

```text
mkdir /cfg/p15
Created directory: /cfg/p15
mkdir /cfg/mntprobe
Created directory: /cfg/mntprobe
write /cfg/mntprobe/only.txt MNT_ONLY_2026
Wrote 13 bytes to /cfg/mntprobe/only.txt
write /cfg/p15/keep.txt CFG_KEEP_2026
Wrote 13 bytes to /cfg/p15/keep.txt
cat /cfg/p15/keep.txt
CFG_KEEP_2026
stat /cfg/p15/keep.txt
Size: 13 bytes
mkdir /data/p15
Created directory: /data/p15
write /data/p15/free.txt DATA_FREE_2026
Wrote 14 bytes to /data/p15/free.txt
cat /data/p15/free.txt
DATA_FREE_2026
stat /data/p15/free.txt
Size: 14 bytes
```

check 阶段：

```text
cat /cfg/p15/keep.txt
CFG_KEEP_2026
cat /data/p15/free.txt
DATA_FREE_2026
write /data/p15/after_reboot.txt DATA_AFTER_REBOOT
Wrote 17 bytes to /data/p15/after_reboot.txt
cat /data/p15/after_reboot.txt
DATA_AFTER_REBOOT
stat /data/p15/after_reboot.txt
Size: 17 bytes
write /cfg/p15/cfg2.txt CFG_REBOOT_OK
Wrote 13 bytes to /cfg/p15/cfg2.txt
cat /cfg/p15/cfg2.txt
CFG_REBOOT_OK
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

完整输出见 `raw/e2fsck-create-cfg.txt`、`raw/e2fsck-create-data.txt`、
`raw/e2fsck-check-cfg.txt`、`raw/e2fsck-check-data.txt`。

OPEN-08 追加的 P4 内核 mkfs 测试分区（LBA519000，5000 扇区）由
`mkfs hd0p4` 格式化、挂载并写入 `P4_MKFS_OK`，host e2fsck：

```text
HEPU_P4: 11/8192 files (0.0% non-contiguous), 262/625 blocks
```

详见 `raw/e2fsck-p4.txt` 与 `docs/status/evidence-open08-mkfs-2026-12-05/`。

## 64 位 `fsck --fix`（安全子集）

在 check 阶段之后，驱动把 P1 根 ext2 的 `s_free_blocks_count` 故意改大 13，
启动客户机执行 `fsck --fix`。内核按块位图/inode 位图重算空闲计数并写回
超级块，只修计数漂移，不移动或删除任何数据块/inode：

```text
[FSCK64] free blocks count 0xC704 -> 0xC6F7
 [FSCK-FIX] corrected superblock free counts (synced)
 [FSCK] RESULT: CLEAN
```

紧接着第二次 `fsck --fix` 幂等，不再写盘：

```text
 [FSCK-FIX] free counts already consistent
```

修复后 `/cfg`、`/data` 文件仍可读（`CFG_KEEP_2026`、`DATA_FREE_2026`），
host `e2fsck -fn` 对 P1 切片输出：

```text
HEPU_ROOT: 102/57344 files (0.0% non-contiguous), 6409/57344 blocks
```

完整输出见 `raw/fsck-fix.txt`、`raw/serial-fsck-fix.txt`、
`raw/e2fsck-fsckfix-p1.txt`。边界：只修 free 计数；inode/目录损坏仍报
`ISSUES` 并提示需手工修复，不自动删除或改写 inode。

## 多用户 / 组账户库

同一镜像追加 boot 验证 `useradd/userdel/groupadd/groupdel/users/groups/usercheck`：

```text
groupadd staff              -> 'staff' added
useradd alice alicepw staff -> 'alice' added (group=staff)
useradd bob bobpw           -> 'bob' added (group=users)
usercheck alice alicepw     -> OK role=1
usercheck alice wrong       -> authentication FAILED
users                       -> alice(1001/1001) bob(1002/1000)
groups                      -> users(1000,bob) staff(1001,alice)
```

同一镜像重启后账户/组仍在；然后 `userdel bob`、`groupdel staff`（有成员被拒）、
`userdel alice`、再次 `groupdel staff` 成功，`users` 为空，组只剩 `users`。
host `e2fsck -fn` 对账户测试后的 P1 切片：

```text
HEPU_ROOT: 104/57344 files (1.0% non-contiguous), 6411/57344 blocks
```

完整输出见 `raw/accounts.txt`、`raw/accounts-reboot.txt`、
`raw/serial-accounts*.txt`、`raw/e2fsck-accounts-p1.txt`。边界：仍是账户/组
注册表与认证原语，未接图形登录/多会话切换；密码 hash 无 salt，shell 参数会
出现在串口历史；整文件 rewrite 无 rename 原子替换。

## 根因与修复

### 1. `mkdir` 双重路径解析

`ext2_64_mkdir_inner` 原来先 `ext2_64_resolve_path("/cfg/p15")` 得到 `/p15`，
再调用公开 `ext2_64_create_dir("/p15")`；后者再次解析，匹配不到 `/cfg` 前缀
就切回槽 0，把目录建到 P1 根分区。修复为只调用一次
`ext2_64_create_dir_inner(path)`。

### 2. mkfs 布局与根 inode

`ext2_64_mkfs` 使用 4K 块，原实现有多处布局错误：

- 元数据块数少算块 0/1，根目录块落到 inode 表末块；
- 根 inode 写到 inode 3 槽位（偏移 256），应为 inode 2 的偏移 128；
- inode 位图只标记 inode 3，inode 1/2 可被分配器覆盖；
- 根 inode 的 `i_size=1024` 小于 4K 块，目录项写到 EOF 外；
- `i_links_count`/`i_blocks` 用 `memcpy` 写到偏移 12/16，实际写成了时间字段；
- 缺少 `FILETYPE` 特性、位图 padding 未置 1、目录数统计未更新。

修复后的布局：

```text
块 0      引导 + 超级块
块 1      GDT
块 2      块位图
块 3      inode 位图
块 4..259 inode 表（256 块）
块 260    根目录
used_meta0 = 261
root_block = 260
```

根 inode 改用 `ext2_inode_t` 字段写入：`i_size=block_size`、
`i_links_count=2`、`i_blocks=block_size/512`、`i_block[0]=root_block`；
根目录 `..` 的 `rec_len=block_size-12`。位图先 `memset(0xFF)` 再清有效位，
使 padding 位为 1；`s_feature_incompat` 标记 `FILETYPE`；新增
`ext2_update_used_dirs()` 同步 GDT 目录计数。

### 3. 串口 shell 把大写 `H`/`P` 当方向键

`shell_read_line` 原来对 `0x48`/`0x50` 无条件走上/下箭头，UART 注入的命令里
`H`（如 `HELLO`）和 `P`（如 `CFG_KEEP` 的 `P`）会被替换成历史命令，导致
内容变成 `CFG_KEE_2026` 或命令不执行。修复为记录 `from_uart`，UART 字符一律
按字面处理，PS/2/USB 方向键仍走原路径。

### 4. 测试驱动的假阳性

早期驱动用“整段串口是否包含 `CFG_KEEP_2026`”判断，而命令回显本身包含该串，
因此 create 阶段出现过假阳性。新驱动 `tools/regress/p15_cfg_data.py` 会剥掉
命令回显和 prompt，再对 `cat` 输出、`Wrote N bytes`、`Size: N bytes` 精确断言；
串口按 10ms/字符发送，避免整行一次性 `send` 丢字符。

### 5. mkfs 写失败恢复

`ext2_64_mkfs` 的每个 `ide64_write_sectors` 调用改为最多重试 3 次。若最终
仍失败，清掉 P2/P3 的超级块（LBA +2 扇区）再返回错误，避免下次启动把半成品
误判为已格式化而跳过 mkfs。该路径未做故障注入测试，只做了代码审查与正常路径
回归。

## 全量门禁回归

P1-5 代码（含 mkfs 写重试与失败清超级块）之后，用 `tools/gate64.sh` 连续跑
三次完整门禁；三次均为：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

三次 `shell-up` 的 64 位 KUnit 均为：

```text
[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0
```

完整日志见 `gate1.txt`、`gate2.txt`、`gate3.txt`。

## 证据文件

- `raw/create.txt`：create 阶段驱动 stdout，末尾 `P15 PHASE create PASS`
- `raw/mount.txt`：OPEN-08 追加的 VFS 多实例挂载阶段，末尾 `P15 PHASE mount PASS`
- `raw/check.txt`：check 阶段驱动 stdout，末尾 `P15 PHASE check PASS`
- `raw/fsck-fix.txt`：fsck 阶段驱动 stdout，含故意损坏与修复输出
- `raw/accounts.txt` / `raw/accounts-reboot.txt`：账户库阶段与重启后删除/组守卫
- `raw/serial-create.txt` / `raw/serial-check.txt` / `raw/serial-fsck-fix.txt` /
  `raw/serial-accounts*.txt`：完整串口，含 `[MKFS]`、`[MOUNT-OK]`、`[FSCK-FIX]`
  和所有命令输出
- `raw/serial-mount.txt`：OPEN-08 挂载阶段完整串口，含 `[VFS] RESULT: PASS`
- `raw/e2fsck-*.txt`：host e2fsck 完整输出（含 P4 与 P1 fsck 修复切片）
- `raw/sha256.txt`：整盘与 P1/P2/P3/P4 切片哈希
- `gate1.txt` / `gate2.txt` / `gate3.txt`：三次完整 `gate64` 日志
- `gate-ktest.txt`：三次 `shell-up` 的 KUnit 结果摘录

镜像与切片位于 `build_x86_64/p15/`，不进入仓库；哈希对应的文件是：

```text
build_x86_64/p15/p15-3part.img
build_x86_64/p15/cfg-check.part
build_x86_64/p15/data-check.part
build_x86_64/p15/p4-mkfs.part
build_x86_64/p15/p1-fsckfix.part
build_x86_64/p15/p1-accounts.part
```

## 边界

- 本项验证的是**手工 MBR 写入 P2/P3/P4 的目标盘**，不是 installer（OPEN-04）
  生成的分区路径；二者尚未对齐验证。
- 默认 `gate64` 使用单分区镜像，没有 P2/P3，不能替代本项；P1-5 用独立
  `tools/gate_p15.sh` 与三分区镜像取证。
- 本项不等价于完整 OPEN-08：第二 ext2 实例、内核内 mkfs、64 位 busy 判定、
  64 位 `fsck --fix` 的 free 计数子集与多用户/组账户库已闭环；`fsck --fix`
  的 inode/目录自动修复、图形登录/多会话切换仍未闭环。
- `ext2_update_used_dirs()` 当前只在建目录时递增；删除目录是否递减未验证。
