# M67 OPEN-08：fsck 目录/inode 修复与图形多账户登录

日期：2026-12-09
范围：64 位 HepuOS；QEMU 验收，不宣称裸机 UEFI 真机。
关联：`OPEN_BUGS.md` OPEN-08；任务 #199、#200。

## 1. fsck --fix 的安全修复子集

原有 64 位 `fsck --fix` 只重算超级块空闲块/空闲 inode 计数，inode 表与目录项损坏仍只报 `ISSUES`。本次新增
`ext2_64_repair_inode_dirs()`（`kernel/arch/x86_64/ext2_64.c`），在 free 计数修复之后、只读 `ext2_fsck_run()` 之前执行：

1. **目录项 `rec_len` 修复**：`rec_len < 8`、未 4 字节对齐或越过块尾时，收敛为当前块尾剩余长度；
2. **目录项 inode 清理**：指向越界 inode、指向位图未分配 inode、`name_len == 0` 或 `8 + name_len > rec_len` 时，把目录项 `inode` 清 0；
3. **零块孤儿 inode 回收**：位图已分配、`i_links_count == 0`，且 `i_size/i_blocks/i_block[0..14]` 全零时，调用共享 `ext2_algo_free_inode()` 清 inode 位图、inode 表项并更新组描述符/超级块计数。

边界：

- 带数据块或间接块的孤儿 inode **不自动释放**，只计入 `skipped_orphans`。否则会把可能仍被其它 inode 引用的块当空闲块释放，制造新的交叉链接。
- 不重建目录、不搬移目录项、不修复间接块指针、不做全盘块引用图；不是 e2fsck 等价物。
- 单次 `fsck --fix` 先修目录/inode 再跑只读检查；检查输出 CLEAN 表示本轮修复后自洽，不代表历史数据都能恢复。

输出示例：

```
[FSCK64] repair: dirs=18 fixed_entries=1 orphan_inodes=1 skipped_orphans=0
[FSCK-FIX] repaired directory/inode entries=2
[FSCK] RESULT: CLEAN
```

## 2. 图形登录与账户切换

### 2.1 账户来源

- 机主：`/account.conf`，继续由 `auth64` 管理，密码校验 `auth64_verify_password()`；
- 附加账户：`/users.conf`、`/groups.conf`，由 `accounts64` 管理，密码校验 `accounts64_authenticate()`；
- 登录页账户顺序：机主在前，附加账户按注册表顺序；没有机主时直接列附加账户；完全无账户时保留首次启动放行。

### 2.2 会话身份

`auth64` 增加只驻留内存的会话覆盖层：

- `auth64_session_set(name, role)`：附加账户认证成功后设置当前会话用户/角色；
- `auth64_session_clear()`：机主登录或注销时清空覆盖层，`auth64_current_user()` 回退 `/account.conf` 机主；
- `auth64_current_user()` / `auth64_current_role()` 供 shell 提示符、权限判断读取；`auth64_user_name()` 仍是机主，避免设置页把附加账户误写成机主。

因此：

- 注销后回锁屏，选择另一个账户登录，会启动**同一个桌面会话**，不保留前一个账户的窗口/进程状态；不是并发多会话。
- 32 位桌面保持单机主、无锁屏的旧行为；多账户登录只编进 64 位。

### 2.3 UI 交互

`kernel/shared/desktop/hpdesk.c` 登录页：

- 用户名从硬编码 `hepu` 改为当前选中账户；
- 账户数 > 1 时显示 `TAB 切换账户`，按 Tab（或点击用户名区域）循环切换；切换时清空已输入密码与错误提示；
- 登录按钮/回车提交：机主走 `auth64`，附加账户走 `accounts64_authenticate()`，失败留在登录页。

## 3. 安装器保留 `/cfg`

`user/apps/install64/install64.c`：

- 读目标 MBR 的第二个 `0x83` 项作为旧 P2，检查其超级块偏移 56 的 `0x53EF`；
- 克隆源 MBR 后，以根分区所在槽为基准，把 P2/P3 写到 `root_slot+1`、`root_slot+2`，保留槽 0 与根槽；
- 旧 P2 的 LBA/扇区与新布局一致且 ext2 魔数有效时，`preserve_cfg=1`，跳过 P2 的 `mkfs`，只格式化 P3；
- 空白盘判定复用同一次目标 MBR 读取结果，避免 IDE 目标盘首次读偶发失败导致“有 MBR 却判空白”。

`kernel/kernel_main_64.c`：

- 用 `ext2_64_root_partition_offset()` 找根分区槽，跳过根分区后，把其余 `0x83` 分区按 `aux=1/2/3` 映射为 `/cfg`、`/data`、`/part`；
- 兼容 UEFI 保护性 MBR（槽 0=0xEE、槽 1=根）与 BIOS 单分区盘（槽 0=根）。

`kernel/arch/x86_64/shell_cmd_admin64.c`：

- `hd0pN` 改为“第 N 个数据分区”，跳过 `0xEE`/`0xEF`/空项，避免 UEFI 布局下 `hd0p2` 落到根分区。

## 4. 验收边界

- fsck：QEMU 内注入 `rec_len=4` 与零块孤儿 inode，`fsck --fix` 修复后 `cat` 原文件仍可读，host `e2fsck -fn` clean；未测带数据块孤儿、间接块损坏、目录循环。
- 图形登录：QEMU 1 CPU 桌面，PS/2 键盘 Tab 切换 `owner -> alice`，`alicepw` 登录成功并进入解锁淡出；未测鼠标点击用户名、错误密码、注销后二次登录、32 位多账户。
- 安装器：QEMU BIOS 直启源盘，目标盘预置 ext2 P2（`/keepdir/keep.txt=CFG_PRESERVE_2026`）；安装后 P2 内容与 host `e2fsck` 保持 clean，目标盘启动 `[MOUNT-OK] P0x2`、`/cfg/keepdir/keep.txt` 可读。未测 UEFI/OVMF 安装路径与真机 U 盘。
