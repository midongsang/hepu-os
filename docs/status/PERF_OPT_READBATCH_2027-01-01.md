---
title: "性能优化记录：顺序文件物理连续块批量读（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: 23a4df90
---
# 性能优化记录：顺序文件连续块批量读（2027-01-01）

> 对应规划：[PERF_SPRINT_PLAN_2027-01-01.md](../planning/PERF_SPRINT_PLAN_2027-01-01.md)；上一项：[PERF_OPT_EXT2CACHE_2027-01-01.md](PERF_OPT_EXT2CACHE_2027-01-01.md)。
> 证据：`docs/status/evidence-perf-opt-readbatch-2027-01-01/`。

## 1. 改动（源码）

- `kernel/shared/fs/ext2_algo.h` / `ext2_algo.c`：增加可选 `read_blocks` 回调；`ext2_algo_read_file_offset()` 对块对齐的顺序段收集物理块号（直接块直接取；单级间接段整段只读一次间接块；双/三级用 `algo_map_block`），确认物理连续且无洞时一次批量读最多 31 块（4KB=124KB，受 255 扇区限制）；稀疏/跨洞/非连续/尾段退回逐块 `ext2_algo_read_data_block`。`ext2_algo_read_file()` 委托 offset 路径（offset=0），exec 整文件读同样受益。
- `kernel/arch/x86_64/ext2_64.c`：实现 `ext2_read_blocks()`，逐块查/填 512 槽 ext2 LRU 缓存；未命中段直接 `storage_hal_raw_read()` 多扇区读（绕过 blk_cache 512B 分槽逐扇区循环），失败重试 3 次；挂到挂载上下文 `read_blocks`。32 位与宿主测试不设置回调，保持原路径。
- `kernel/arch/x86_64/blk_cache64.c`：`blk_cache_read()` 合并连续缺失扇区为一次底层读（>8 扇区走多扇区路径，<=8 由驱动拆单扇区）；写路径未改。
- 未触碰用户态源码与未提交 WIP。

## 2. 验收结果（5 轮中位，TCG SMP2，无 KVM；干净副本重编内核，同镜像/探针/参数）

| 指标 | 512 槽缓存版 | 批量读版 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 2383.0 ms | 2388.3 ms | +0.2%（无变化） |
| Terminal 冷启动 | 641.2 ms | 626.0 ms | -2.4% |
| Files 冷启动 | 873.4 ms | 909.9 ms | +4.2%（噪声内） |
| Editor 冷启动 | 862.4 ms | 816.6 ms | -5.3% |
| 1MB 顺序读（探针） | 208 ms | **179 ms** | **-13.9%** |
| 1MB 顺序写 | 411 ms | 455 ms | +10.7%（写路径未改，噪声） |
| 100 文件创建写关闭 / 删除 | 1989 / 606 ms | 1981 / 561 ms | -0.4% / -7.4% |
| fork+exec hello ×8 | 537 ms | 509 ms | -5.2% |
| 串口 `exec udesk64.elf → read 421584` 中位 | 280.0 ms | **192.0 ms** | **-31.4%** |

- 数据完整性：`verify_read.c` 注入测试镜像运行，自写 1MB pattern 按 64K/4K/8K/12345 分块读回 FNV-64 全部一致；`udesk64.elf`、`HepuCJK.ttf`、`files_gui/terminal_gui/editor_gui/hello.elf`、`wallpaper.png` 共 11 项哈希与宿主一致（`verify-read-result.txt`）。
- 门禁：`gate64.py --mode shell --smp 2` PASS，`gate64.py --mode desktop --smp 2` PASS。
- 5 轮墙钟波动仍 10–25% 量级：总开机/应用冷启动中位变化在噪声内，本项只宣称顺序读与 ELF 冷读收益，不宣称整体启动/应用提速。

## 3. 风险与边界

- 批量读只用于 `bmap` 确认物理连续且非空的数据块；越界检查保持 `s_blocks_count`；块读取失败按原语义返回错误，不返回部分成功。写后失效仍通过 `ext2_cache_invalidate()` 逐块失效。
- 直接 `storage_hal_raw_read` 绕过 blk_cache，读后已填入 ext2 块缓存；写路径仍经 `blk_cache_write` 同步更新 blk_cache，设备切换由 `storage_hal_set_device()` 清空 blk_cache，未改变缓存一致性模型。该模式与既有 `ext2_64_read_contig()` 大块读路径一致。
- 剩余瓶颈：PIO 逐字搬 256 word/扇区（TCG 下 TCG 端口 I/O 为主）；若要进一步提速需 IDE/AHCI DMA 单独立项。写路径 1MB 写约 411–455ms、100 文件创建约 2s 仍是 P1-3 大头。
- 应用首帧阴影 300–540ms 位于用户未提交 WIP `user/apps/desk_shell/desk_shell.c`，按红线未触碰；待 WIP 提交后 P1-1 处理（目标把 Editor 冷启动再压 ≥25%）。
