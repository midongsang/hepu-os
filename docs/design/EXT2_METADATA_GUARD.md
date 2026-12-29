# ext2 元数据区保护与对抗验证（P1-1）

日期：2026-11-23
状态：核心防线通过；目录一致性修复通过；`/data/clock/alarms.txt` 种子残留未清

## 1. 要解决的问题

原分配器只守住组 0 块位图的 `bit0`，其余元数据只靠“位图位不会被踩”的假设。
一旦位图被外部工具或掉电写坏，`ext2_alloc_block()` 会把超级块、GDT、块位图、
inode 位图或 inode 表当成空闲数据块分出去，随后整块清零，损坏面会从单个文件
扩大到整个文件系统。

## 2. 防线

`kernel/fs/ext2_alloc.c` 增加 `ext2_is_metadata_block(block)`，在
`ext2_alloc_block()` 选中候选块之后、置位/清零之前判断，命中则 `continue`：

- block 0 与 `s_first_data_block` 之前的引导区；
- 每组组首的超级块（含 backup）、紧随其后的 GDT（含 backup，
  `gdt_blocks = ceil(groups*32/block_size)`）以及 `s_reserved_gdt_blocks` 个预留 GDT 块；
- 当前组的 `bg_block_bitmap`、`bg_inode_bitmap`；
- 当前组 `bg_inode_table` 起 `ceil(s_inodes_per_group * inode_size / block_size)` 个块。

组 0 原有的 `bitmap[0]==0` 整页清零防线保留，作为第二道保险。

## 3. 对抗测试

`tools/ext2_meta_guard.sh`：

1. `rm -f` 旧镜像后新建干净 64 MB ext2 盘，避免历史文件残留；
2. 先 `debugfs write /vfs_selftest='w'` 注入写阶段标记（必须在 freeb 之前：否则 debugfs 会把已清空的 GDT/位图块当数据块分给标记文件，直接写坏元数据）；
3. 解析 GDT，用 `debugfs freeb` 故意清零组 0/1 共 32 个元数据块位
   （保留 block 1 的 bit0，避免触发旧防线）；
4. 启动一次 VFS 写阶段，分配器眼里的“空闲块”已包含 GDT、预留 GDT、块位图、
   inode 位图、inode 表；
5. `e2fsck -fn` 检查结构，并确认根 inode 仍是目录。

实测输出：

```text
[VFS-TEST] RESULT: PASS
e2fsck: 只报故意制造的位图差异
META-GUARD: PASS
```

日志与镜像：每次运行用 `mktemp -d` 建独立目录（失败/`HEPU_KEEP_RUN=1` 时输出末行“保留运行目录”），不再写固定 `/tmp/meta_guard*`。

2026-12-29 复跑（修正 freeb/注入顺序/预留 GDT 保护/IDE FLUSH 超时后）：

```text
[VFS-TEST] RESULT: PASS
e2fsck: 只报故意制造的 Block bitmap differences / Free blocks count wrong（无 multiply-claimed）
✓ VFS 写阶段 PASS，元数据块未被数据分配覆盖，根目录完整
META-GUARD: PASS
```


> **2026-12-29 收口注记**：本机 e2fsprogs 1.46.5 没有 `debugfs clrb`，已改 `debugfs freeb`；同时修正了脚本“先 freeb 后注入”导致 debugfs 把 GDT 块 2 分给 `/vfs_selftest` 的顺序错误、`s_reserved_gdt_blocks` 字段误名/32 位元数据保护漏掉预留 GDT 块、以及 32 位 IDE FLUSH 等待次数在已分配盘上不足的问题。现 `tools/ext2_meta_guard.sh` 输出 `META-GUARD: PASS`，证据 `docs/status/evidence-fix-metaguard-2026-12-29/README.md`；`OPEN-TOOL-METAGUARD-01` 关闭。64 位 `/ shared ext2_algo` 分配路径尚无元数据保护，另登记 `OPEN-EXT2-META64-01`（P1，未修）。

> **2026-12-29 64 位补齐**：64 位 `kernel/arch/x86_64/ext2_64.c` 与共享 `kernel/shared/fs/ext2_algo.c` 分配路径已接入同一套元数据块守卫：`ext2_shared.h` 提供 `ext2_metadata_block_p()`/`ext2_block_is_metadata()`（每组组首超级块/GDT/`s_reserved_gdt_blocks`/块位图/inode 位图/inode 表），组缓存记录 inode bitmap/inode table，`algo_alloc_one_cached()` 与 64 位 fallback 分配器在分配前跳过元数据块；组 0 位图首字节为 0 时直接失败（32 位 `ext2_alloc.c` 与 64 位两条路径均有 bit0 防线）。64 位 QEMU 对抗：清零 13 个元数据位图位后旧内核 `/c64.txt` 落到 block 3 并触发目录/inode 损坏，修复版落到普通块 4604、e2fsck 无结构损坏，`META64-GUARD: PASS`；证据 `docs/status/evidence-fix-meta64-2026-12-29/README.md`，`OPEN-EXT2-META64-01` 关闭。

## 4. 同轮修掉的目录一致性问题

对抗测试把 `e2fsck` 的结构检查跑了出来，顺带修了四类真实缺陷：

- 目录首块分配后没记 `i_blocks`：`ext2_path_mkdir_v2` 补
  `i_blocks = block_size/512`；目录扩块在 `ext2_dir.c` 补 `+= block_size/512`。
- 新建目录后父目录链接数没加：`mkdir_v2` 成功后 `parent.i_links_count++`；
  删除目录时父目录 `i_links_count--`（最低 1）。
- `bg_used_dirs_count` 没维护：mkdir `++`，删除目录 `--`。
- `ext2_path_rename` 目标已存在时只释放目标 inode/块、不删目标目录项：
  改为先 `ext2_path_unlink_v2(new_path)`，重读 `new_dir` 后再添加新项。

修复后 `i_blocks`、目录 ref count、`Directories count` 三类警告消失。

## 5. 仍未解决

`e2fsck` 仍报：

```text
Entry 'alarms.txt' in /data/clock (31) has deleted/unused inode 32.
Entry 'alarms.txt' ... incorrect filetype (was 1, should be 0)
Inode bitmap differences: -32
Block bitmap differences: -1233
```

`/data/clock/alarms.txt` 由 `kernel/arch/x86/permission_manager.c` 的幂等 seed
通过 `ide_ext2_writefile()` 创建。inode 32 的目录项存在，但磁盘上的 inode
record 全 0（mode 0、i_blocks 0），说明 inode 表块 239 的那次写入没有落盘。
临时排查已排除“数据块分配覆盖 inode 表”：分配器在 232..260 范围没有分配记录。
根因仍在 `ide_ext2_writefile` / inode 表脏页落盘路径，未证实。

本轮还加了“目录项指向零 inode 时先 unlink 再重建”的修复，但该测试盘结果未变化，
说明问题发生在写入丢页而非“已存在文件被误判”，不能据此宣称已修复。

## 6. 边界

- 元数据保护现覆盖 32 位（`kernel/fs/ext2_alloc.c`）与 64 位（`kernel/arch/x86_64/ext2_64.c` + 共享 `kernel/shared/fs/ext2_algo.c`）：每组超级块/GDT（含 backup 按组首保护）、`s_reserved_gdt_blocks` 预留 GDT、当前组位图和 inode 表；64 位镜像级对抗已留证（`docs/status/evidence-fix-meta64-2026-12-29/`），默认盘命中 `ext2_algo` 路径，fallback 分支未单独构造触发。
- 掉电 5 次 `fsck` 用例尚未在本轮执行。
