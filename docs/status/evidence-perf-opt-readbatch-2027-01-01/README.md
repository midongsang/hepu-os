# P1 实验：顺序文件物理连续块批量读（2027-01-01）

对应状态报告：`docs/status/PERF_OPT_READBATCH_2027-01-01.md`。

## 改动（相对 `23a4df90`，在 ext2 块缓存 512 槽之上）

- `kernel/shared/fs/ext2_algo.h` / `ext2_algo.c`：
  - `ext2_context_t` 增加可选回调 `read_blocks(block, count, buffer)`；`ext2_algo_init()` 置空，32 位/宿主测试不设置即走旧逐块路径。
  - `ext2_algo_read_file_offset()` 对块对齐的顺序段先收集物理块号（直接块；单级间接段整段只读一次间接块；其余用 `algo_map_block`），确认物理块连续且无洞后一次调用 `read_blocks`，最多 31 块（4KB 块=124KB，受 255 扇区计数限制）；稀疏/跨洞/非连续/尾段仍逐块 `ext2_algo_read_data_block`。
  - `ext2_algo_read_file()` 统一委托给 offset 路径（offset=0），使 exec 整文件读也走批量读。
- `kernel/arch/x86_64/ext2_64.c`：实现 `ext2_read_blocks()`（逐块查/填 512 槽 ext2 LRU 缓存；未命中段直接 `storage_hal_raw_read` 一次读连续扇区，绕过 blk_cache 的 512B 逐扇区查找/拷贝；失败重试 3 次），挂到挂载上下文的 `read_blocks`。读仍遵守 `s_blocks_count` 越界检查，缓存写后失效逻辑复用原 `ext2_cache_invalidate()`。
- `kernel/arch/x86_64/blk_cache64.c`：`blk_cache_read()` 把连续缺失扇区合并成一次底层读（>8 扇区时 IDE/AHCI 走多扇区路径；<=8 仍由驱动拆单扇区，行为等价）。只改读路径，写路径未动。

## 文件

- `fixed.diff`：相对 `23a4df90` 的源码改动。
- `before-summary.json`：ext2 512 槽缓存版 5 轮汇总（`23a4df90`）。
- `after-summary.json`：批量读版同脚本 5 轮汇总。
- `runs/`：改动后 5 轮完整 `raw_runs.json`、`summary.json` 与每轮串口/qemu 日志。
- `verify_read.c` / `verify-read-result.txt`：数据完整性探针（1MB 自写 pattern 读回按 64K/4K/8K/12345 分块计算 FNV-64；并读 `/bin/udesk64.elf`、`/fonts/HepuCJK.ttf`、`files_gui/terminal_gui/editor_gui/hello.elf`、`wallpaper.png`）。全部 11 项哈希与宿主计算的 FNV-64 一致（含 1MB 文件 OK），证明批量读/多扇区路径无字节损坏。
- `gate64-shell-smp2.txt` / `gate64-desktop-smp2.txt`：改动内核门禁 PASS。
- `clean-build.log`：干净副本重编内核日志；`kernel-sha256.txt`：内核 sha256/字节数。

## 前后对比（5 轮中位，TCG SMP2，无 KVM）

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
| fork+wait ×20 | 546 ms | 571 ms | +4.6%（噪声） |
| 打开/读/关 hello.elf ×200 | 832 ms | 835 ms | 持平 |
| 串口 `exec /bin/udesk64.elf → read 421584` 中位 | 280 ms | **192 ms** | **-31.4%** |

完整性：`verify-read-result.txt` 11/11 哈希匹配；门禁：`gate64 shell/desktop smp=2: PASS`。

## 结论与边界

- 物理连续块批量读 + 绕过 blk_cache 512B 逐扇区循环，实测把 1MB 顺序读降 13.9%，启动时 `udesk64.elf` 421KB 冷读降 31.4%；开机总墙钟与三应用冷启动中位变化仍在 TCG 波动内（-5.3%~+4.2%），不宣称整体启动/应用提速。
- 未改任何用户态代码或用户 WIP；单级间接映射只读一次间接块，双/三级仍逐块 `algo_map_block` 回退。
- 写入仍为大头（1MB 写 411–455ms、100 文件约 2s），下一步 P1-3 看写路径/目录操作；开机和应用首帧进一步提速需要 P1-1 阴影（用户 WIP 阻塞）与 IDE DMA（当前 PIO 逐字搬 256 word/扇区，是顺序读剩余耗时主因，改动大需单独立项）。
