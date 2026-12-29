---
title: 修复 OPEN-EXT2-META64-01 证据（64 位 ext2 元数据块保护）
status: active
updated: 2026-12-29
owner: quality
---

# OPEN-EXT2-META64-01 修复证据（2026-12-29）

## 根因

32 位 ext2 分配器已有元数据块守卫，但 64 位分配链 `kernel/arch/x86_64/ext2_64.c:ext2_alloc_block()` → `kernel/shared/fs/ext2_algo.c:algo_alloc_one_cached()` 以及 `ext2_64.c` fallback 分配器在挑选空闲块时完全不识别元数据块，也没有组 0 bitmap bit0 防线。位图位被外部工具/掉电/DMA 踩页清零后，数据文件会被分到超级块/GDT/预留 GDT/块位图/inode 位图/inode 表块并清零覆盖，扩大为整盘结构损坏。

## 修复

- `kernel/shared/fs/ext2_shared.h`：新增共享 `ext2_metadata_block_p()` / `ext2_block_is_metadata()`，判定每组组首超级块/GDT/预留 GDT（含 `s_reserved_gdt_blocks`）、块位图、inode 位图与 inode 表范围；非法/越界块返回元数据（拒绝分配）。
- `kernel/shared/fs/ext2_algo.h` / `ext2_algo.c`：组缓存记录 inode bitmap/inode table 与 inode table 块数；`algo_alloc_one_cached()` 候选块先过 `ext2_metadata_block_p()`，组 0 位图首字节为 0 时清缓存并返回失败。
- `kernel/arch/x86_64/ext2_64.c`：fallback 分配器在读取位图后检查组 0 `bitmap[0]==0` 并失败返回，置位位图前用 `ext2_block_is_metadata()` 跳过元数据块。

## 验证

测试镜像为 `dist/v0.69.1/hepu64_single.img` 的 224MB ext2 根分区（LBA13000），先注入 `/c32.txt`，再清零 13 个元数据块位图位（超级块/GDT/预留 GDT/位图/inode 表对应位），启动 64 位内核触发 `CONFORM64` 写 `/c64.txt`，最后用宿主 `e2fsck -fn` 与 `debugfs stat /c64.txt` 检查。脚本：`run_meta64.sh`。

| 检查 | 结果 | 证据 |
|---|---|---|
| 干净 `git archive HEAD` 副本 + 本轮 4 个源码文件构建 64 位内核 | rc=0，`hepu-kernel64.bin` 1,067,064 B，sha256 `44ec7b06114e1fd41e96475c95186d29896abf27398348cb14239b102bb1f5a2` | `clean-build.log`、`kernel-sha256.txt` |
| 修复前旧 64 位内核对照 | `META64-GUARD: FAIL`，`/c64.txt` 分到 block 3；e2fsck 报 `/s4dir` 目录损坏、inode 103 refcount 错误、大范围 Block bitmap differences、`Free blocks count wrong` | `before-result.txt` |
| 修复后干净构建内核 | `META64-GUARD: PASS`，`/c64.txt` 分到普通块 4604；e2fsck 仅报故意清零的 `Block bitmap differences: +(2--4) +(15--17) +(32769--32772) +(32783--32785)` 与 `Free blocks count wrong`，无 multiply-claimed/illegal block/目录或 inode 结构损坏 | `after-result.txt` |

## 边界

- 测试覆盖 64 位默认分配路径（`ext2_algo.c`）；`ext2_64.c` fallback 分配器同样接入共享判定与组 0 bit0 防线，但该对抗在默认盘上先命中 `ext2_algo` 路径，fallback 分支未单独构造触发。
- 测试只清掉 13 个元数据块位图位，未模拟任意元数据块位被清，也未覆盖掉电时序；分配器按块区段保守判定，不依赖位图内容。
- 旧 `dist/v0.69.1/hepu64_single.img` 自带 stage2 不能加载当前 >1MB 内核；脚本按现有约定把当前 `tools/hepboot/x86_64/stage2_64.bin` 覆盖到镜像 LBA34 后再测试。