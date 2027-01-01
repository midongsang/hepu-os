---
title: "性能优化记录：ext2 写路径间接表延迟落盘与 fsync 真实刷盘（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: 75d00ae5
---
# 性能优化记录：ext2 写路径间接表延迟落盘与 fsync 真实刷盘（2027-01-01）

> 对应规划：[PERF_SPRINT_PLAN_2027-01-01.md](../planning/PERF_SPRINT_PLAN_2027-01-01.md)；上一项：[PERF_OPT_READBATCH_2027-01-01.md](PERF_OPT_READBATCH_2027-01-01.md)。
> 证据：`docs/status/evidence-perf-opt-writemeta-2027-01-01/`。

## 1. 改动（源码）

- `kernel/arch/x86_64/ext2_64.c`：`ext2_64_write_file_offset_inner()` 的间接块写回改为 **dirty 延迟刷新**。
  - 新增 `ext2_flush_meta_block(block, buf, &dirty)`：仅 dirty 时写一次并清零标记。
  - 单级/双级/三级间接表（含顶层与中间层）在分配新块或新条目时只置 `indirect_dirty / dbl_dirty / tri_dirty`，切换间接表索引（`dbl_idx`/`tri_idx`）前先刷旧表；循环结束后按「低层间接表 → 高层间接表 → `ext2_algo_alloc_end` 位图/GDT → inode」顺序统一刷盘。
  - 根因：旧代码每分配一个数据块就重写整张 4KB 间接表；1MB 文件在单级间接区有 244 个数据块，旧实现额外写约 `244×8=1952` 个扇区。新实现 16 次 64KB 写各刷一次，约 `16×8=128` 扇区（间接表落盘扇区减少约 93%）。
  - 数据块写失败/部分成功/元数据刷盘失败路径都先尽力刷 dirty 表并结束 alloc 批次，保持不把未落盘元数据当成功；不改变稀疏/跨洞退回语义。
- `kernel/arch/x86_64/ide64.c` / `kernel/arch/x86_64/hs_ime_storage.c`：核实 `fsync_us=0` 时发现 64 位 `ide_ext2_sync()` 是直接 `return 0` 的空实现，而 `<=8` 扇区写路径每 256 块才 FLUSH 一次，SYS_FSYNC 不会强制落盘。新增 `ide64_flush_cache()`（持总线锁发 `FLUSH CACHE` 并等待），`ide_ext2_sync()` 改为调用它；现在 fsync 会真实刷出设备写缓存（QEMU 下耗时 0–1ms，未据此宣称提速）。
- 未触碰用户态源码与未提交 WIP（`desk_shell.c`、`syscall64_full.c`、drvupd 等）。

## 2. 验收结果（5 轮中位，TCG SMP2，无 KVM；干净副本重编内核，同镜像/探针/参数）

| 指标 | 批量读版（`75d00ae5`） | 写路径延迟元数据版 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 2388.3 ms | 2385.8 ms | -0.1%（无变化） |
| Terminal 冷启动 | 626.0 ms | 594.8 ms | -5.0% |
| Files 冷启动 | 909.9 ms | 886.2 ms | -2.6% |
| Editor 冷启动 | 816.6 ms | 854.3 ms | +4.6%（噪声） |
| 1MB 顺序写（探针） | 455 ms | **281 ms** | **-38.2%** |
| 1MB 顺序读（探针） | 179 ms | 213 ms | +19.0%（读路径未改，噪声） |
| 100 文件创建写关闭 / 删除 | 1981 / 561 ms | 1933 / 667 ms | -2.4% / +18.9%（噪声） |
| fork+exec hello ×8 | 509 ms | 504 ms | -1.0% |
| fork+wait ×20 | 571 ms | 552 ms | -3.3% |
| 打开/读/关 hello.elf ×200 | 835 ms | 837 ms | +0.2% |
| 1MB 写后 fsync | 0 ms（空实现） | 0–1 ms（真实 FLUSH） | 语义修正，不宣称提速 |

- 1MB 写 5 轮每轮中位：改动前 455/524/459/430/408 ms（中位 455），改动后 243/430/310/244/281 ms（中位 281）；后 5 组中有 4 组落在 243–310 ms，430 ms 一组与同轮读 218 ms/解锁 667 ms 同属宿主负载波动。相对最初 512 槽缓存版 411 ms 也下降 31.6%。
- 数据完整性：`verify_big.c` 注入测试镜像运行，自写 1MB pattern 按 64K/4K/8K/12345 分块读回 FNV-64 全一致；另自写 **10MB**（160×64KB=2560 块，覆盖二级间接与 2 张二级表切换）读回哈希 `7430fc996dcd0383` 一致；11 个镜像文件哈希与宿主一致（`verify-read-result.txt`）。测试后根分区 `e2fsck -fn` clean（166 files, 7821 blocks；`e2fsck-root-after-verify.txt`）。
- 门禁：`gate64.py --mode shell --smp 2` PASS，`gate64.py --mode desktop --smp 2` PASS。

## 3. 范围与边界

- 5 轮墙钟波动仍 10–25% 量级：开机/三应用冷启动/读/删中位变化在噪声内，本项只宣称 1MB 顺序写稳定下降与 fsync 语义修正；不宣称整体快 100x，不做未实测的能力宣称。
- 每次 `write()` 结束仍是该次写入元数据的落盘点，未跨 syscall 延迟持久化；写入顺序为数据块 → 最低层间接表 → 高层间接表 → 位图/GDT → inode。失败时已写数据对应的 dirty 表尽量落盘并结束分配批次，极端 I/O 故障下可能留下已分配但未被 inode 引用的块（与既有部分写失败路径同类），不静默返回成功。
- 剩余大头：1MB 写 281ms 主要是 256 个数据块经 IDE PIO 逐扇区搬 8 扇区/块（约 2048 次扇区写），进一步需评估批量数据写/多扇区写与 flush 频率（注意 >8 扇区命令每条都 FLUSH 的代价）或 IDE/AHCI DMA 立项；100 文件创建写关闭 1.93s 主要是每文件多次 4KB 元数据写与目录操作，下一步看目录/位图批量化。
- 应用首帧阴影 285–540ms 仍在用户未提交 WIP `desk_shell.c`，按红线未触碰；P1-1 待 WIP 提交后处理。低内存与 KVM/真机第二基线仍未补。
