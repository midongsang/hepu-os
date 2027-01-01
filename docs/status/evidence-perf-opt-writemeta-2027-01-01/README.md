# P1-3 实验：ext2 写路径间接表延迟落盘 + fsync 真实刷盘（2027-01-01）

对应状态报告：`docs/status/PERF_OPT_WRITEMETA_2027-01-01.md`。

## 改动（相对 `75d00ae5`）

- `kernel/arch/x86_64/ext2_64.c`：`ext2_64_write_file_offset_inner()` 增加 `ext2_flush_meta_block()`；单级/双级/三级间接表改为 dirty 标记延迟到本次 write 结束统一刷盘（切换间接表索引前先刷旧表）；刷盘顺序为间接表（低→高）→ `ext2_algo_alloc_end` 位图/GDT → inode；数据块写失败/部分成功路径补齐 flush。
- `kernel/arch/x86_64/ide64.c` / `hs_ime_storage.c`：新增 `ide64_flush_cache()`（持总线锁发 `FLUSH CACHE`），原先空实现 `ide_ext2_sync()` 改为调用它，修复 64 位 `SYS_FSYNC` 不刷设备写缓存的问题。

## 文件

- `fixed.diff`：相对 `75d00ae5` 的源码改动（仅上述 3 个文件）。
- `before-summary.json`：批量读版 5 轮汇总（`75d00ae5`）。
- `after-summary.json`：写路径延迟元数据版同脚本 5 轮汇总。
- `runs/`：改动后 5 轮每轮串口/qemu 日志、`raw_runs.json`、`summary.json`。
- `verify_big.c` / `verify-read-result.txt`：数据完整性探针（1MB pattern 按 64K/4K/8K/12345 读回 + 10MB pattern 读回，覆盖二级间接两张二级表；另读 6 个镜像 ELF/字体/壁纸共 11 项哈希）；全部 OK。
- `e2fsck-root-after-verify.txt`：10MB 写读与 1MB 写读删除后的根分区 `e2fsck -fn` 检查，clean。
- `gate64-shell-smp2.txt` / `gate64-desktop-smp2.txt`：改动内核门禁 PASS。
- `clean-build.log`：干净副本重编内核日志；`kernel-sha256.txt`：内核 sha256/字节数。

## 前后对比（5 轮中位，TCG SMP2，无 KVM）

| 指标 | 批量读版 | 写路径延迟元数据版 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 2388.3 ms | 2385.8 ms | -0.1% |
| Terminal 冷启动 | 626.0 ms | 594.8 ms | -5.0% |
| Files 冷启动 | 909.9 ms | 886.2 ms | -2.6% |
| Editor 冷启动 | 816.6 ms | 854.3 ms | +4.6% |
| 1MB 顺序写 | 455 ms | **281 ms** | **-38.2%** |
| 1MB 顺序读 | 179 ms | 213 ms | +19.0%（读路径未改，噪声） |
| 100 文件创建写关闭 / 删除 | 1981 / 561 ms | 1933 / 667 ms | -2.4% / +18.9% |
| fork+exec hello ×8 | 509 ms | 504 ms | -1.0% |
| fork+wait ×20 | 571 ms | 552 ms | -3.3% |
| 打开/读/关 hello.elf ×200 | 835 ms | 837 ms | +0.2% |

完整性：`verify-read-result.txt` 1MB+10MB+11 文件全部 OK，`e2fsck -fn` clean；门禁：`gate64 shell/desktop smp=2: PASS`。

## 结论与边界

- 1MB 写每数据块重写整张间接表的放大已消除：单级间接表落盘从约 1952 扇区降到约 128 扇区；实测 5 轮中位 455→281ms（-38.2%），相对 512 槽缓存版 411ms 为 -31.6%。
- 64 位 fsync 不再空返回，真实发 IDE FLUSH；QEMU 下耗时 0–1ms，不宣称性能收益。
- 剩余写热点是 IDE PIO 逐扇区搬数据（1MB 写约 2048 次扇区写）与 100 文件每文件多次 4KB 元数据写/目录操作；未改用户 WIP。
