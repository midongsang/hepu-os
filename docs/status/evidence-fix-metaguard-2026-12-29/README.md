---
title: 修复 OPEN-TOOL-METAGUARD-01 证据（32 位 ext2 元数据保护对抗）
status: active
updated: 2026-12-29
owner: quality
---

# OPEN-TOOL-METAGUARD-01 修复证据（2026-12-29）

## 根因（三层）

1. **测试脚本注入顺序错误**：`tools/ext2_meta_guard.sh` 先 `debugfs freeb` 清零元数据块位图位，再 `debugfs write /vfs_selftest`；此时 debugfs 把已清成“空闲”的 GDT 块（block 2）当数据块分给标记文件，直接覆盖文件系统元数据，导致后续启动找不到 `/vfs_selftest`。修复为先注入标记文件（校验为 regular file）再 `freeb`。
2. **32 位分配器漏保护预留 GDT 块**：`ext2_shared.h` 中偏移 0xCE 的 `s_reserved_gdt_blocks` 被误命名为 `s_padding1`，`kernel/fs/ext2_alloc.c:ext2_is_metadata_block()` 只保护超级块+GDT 一到两块，未保护 mke2fs 默认的 3 个预留 GDT 块（block 3–5）。清零位图位后 VFS 写阶段把 `/test_hepu.txt`、`/docs` 等目录/文件分配到 block 3–5，覆盖 inode 7（group descriptor inode）的预留 GDT 块，e2fsck 报 multiply-claimed/directory corrupted。修复：字段正名并保护 `s_reserved_gdt_blocks`。
3. **32 位 IDE FLUSH 等待次数不足**：非稀疏（已分配块）盘触发 QEMU 宿主 fsync 较慢，`ide_write_sectors()` FLUSH 后的 `ide_wait_not_busy(io_base, 100000)` 超时，`[IDE] write: flush FAIL st=0x000000C0`、`[IDE] selftest: write last-sector FAIL`、`[EXT2] selftest: mount FAIL`。修复：FLUSH 等待余量提高到 5,000,000 次（仅失败路径多等，正常盘不受影响）；`allocated-disk-check.txt` 记录非稀疏 64MB 零盘 `write+readback last-sector PASS`（ext2 selftest mount FAIL 是因该盘未格式化 ext2，符合预期）。

## 修改文件

- `tools/ext2_meta_guard.sh`（注入顺序 + 校验）
- `kernel/shared/fs/ext2_shared.h`（`s_padding1` → `s_reserved_gdt_blocks`）
- `kernel/fs/ext2_alloc.c`（`ext2_is_metadata_block()` 覆盖预留 GDT 块）
- `kernel/drivers/ide.c`（FLUSH 等待 5,000,000 次）
- 状态/设计文档同步。

## 验证

| 检查 | 结果 | 证据 |
|---|---|---|
| `make -j4`（32 位内核） | rc=0 | `kernel-sha256.txt` |
| `tools/ext2_meta_guard.sh` | `META-GUARD: PASS`，`[VFS-TEST] RESULT: PASS`，e2fsck 仅报故意制造的 Block bitmap differences/Free blocks count wrong，无 multiply-claimed/结构损坏 | `meta-guard-result.txt`、`meta-guard-serial.txt` |
| 非稀疏 64MB 盘 IDE 自测 | `[IDE] selftest: write+readback last-sector PASS`（修复前同路径 `flush FAIL st=0xC0`） | `allocated-disk-check.txt`、`before-serial.txt` |
| `bash tools/mount_full_test.sh` | `MOUNT-FULL: PASS` | `mount-full-regression.txt` |
| 修复前失败对照 | `META-GUARD: FAIL`（flush FAIL → mount FAIL） | `before-result.txt`、`before-serial.txt` |

## 边界

- 本轮验证仅覆盖 32 位 `build_v250/kernel.elf` 的 `ext2_meta_guard` 对抗与 `mount_full_test` 回归；64 位 ext2 分配路径（`ext2_64.c` / 共享 `ext2_algo.c`）当前未见元数据块保护，另登记 `OPEN-EXT2-META64-01`（P1，未修）。
- 5,000,000 次为计数超时，极端慢盘仍可能超过；但正常 QEMU/分配盘已实测通过，失败路径不会再被 100000 次过早判死。
