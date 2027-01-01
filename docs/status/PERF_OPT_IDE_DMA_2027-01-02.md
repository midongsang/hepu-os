---
title: 性能优化：IDE PCI Bus-Master DMA 块传输
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/ide64.c
---

# P1-4：IDE PCI Bus-Master DMA 块传输（2027-01-02）

## 结论

`kernel/arch/x86_64/ide64.c` 为 ≥2 扇区的磁盘读写启用 PIIX3/PIIX4 兼容 IDE 控制器的 PCI Bus-Master DMA（BMDMA），不再把 4KB ext2 块拆成 8 条单扇区 PIO 命令。同宿主同会话 5 轮 TCG SMP2 对照（先测基线后改代码）：

| 指标（中位） | 修复前 | 修复后 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 2533.2ms | 1941.8ms | -23.3% |
| Terminal 冷启动首帧 | 445.0ms | 304.9ms | -31.5% |
| Files 冷启动首帧 | 645.9ms | 470.8ms | -27.1% |
| Editor 冷启动首帧 | 439.0ms | 362.4ms | -17.4% |
| 1MB 顺序写 | 377ms | 100ms | -73.5% |
| 1MB 顺序读 | 268ms | 43ms | -84.0% |
| 100 文件创建+写+关 | 2539ms | 1356ms | -46.6% |
| 100 文件删除 | 933ms | 207ms | -77.8% |
| open-read-close（22 个只读文件） | 1026ms | 766ms | -25.3% |
| `getpid`（未触盘对照） | 12ms | 12ms | 0% |
| `forkwait`（未触盘对照） | 570ms | 569ms | -0.2% |

开机分段中 `net`（包含 ext2 初始化、gfx/字体加载等从 fs 标记到 net 标记之间的阶段）周期中位 349.44M→155.73M（-55.4%）；`exec_hello` 520→506ms（-2.7%，主要 CPU 开销，不作为 I/O 收益宣称）。TCG 绝对值受宿主速率影响，只能同会话前后对照，不把本表换算为跨轮固定倍率或“100x”。

## 源码改动（仅 `kernel/arch/x86_64/ide64.c`）

- `ide64_bm_probe()`：在 `ide64_init()` 中扫描 PCI bus0，仅接受 Intel PIIX3/PIIX4 兼容 IDE（`8086:7010` / `8086:7111`，class/subclass `0x01/0x01`）且 BAR4 为 I/O；置 PCI Command 的 I/O + Bus Master 位（只改低 16 位 Command，不回写 Status 粘滞位）；否则保持原 PIO 路径并打印不可用。
- `ide64_bm_build_prdt()`：PRDT（64 项，16 字节对齐静态表）按虚拟页逐段翻译 `vmm64_virt_to_phys(current_cr3, va)` 建立物理地址条目，不假设内核栈/kmalloc 缓冲区物理连续；长度奇数、缓冲区奇数地址、翻译失败、物理地址 ≥4GB、LBA28 越界或 PRDT 超限均回退 PIO（返回 -2）。
- `ide64_bm_transfer_locked()`：`count>=2` 时使用 `READ DMA(0xC8)/WRITE DMA(0xCA)`：发命令前保持原有 select/400ns/`ide_wait_idle()` 排空，写 BM 方向位（bit3=1 设备写系统内存=磁盘读，0=磁盘写）、清 BM 状态、写 PRDT 物理地址、发 ATA DMA 命令、置 Start；轮询 BM active 清 0，检查 BM error、等待 `ide_wait_data_complete()`（BSY=0、DRQ=0、ERR/DF 检查）。任何 DMA 失败清 Start/状态、置 `g_bm_ok=0` 并返回 -1，公共读写入口软复位后以 PIO 重试，不在未知状态下继续 DMA。
- 单扇区路径（`count==1`）保持原 PIO 不变；`ide64_read/write_sectors_locked()` 在多扇区分支先尝试 DMA，不适用则继续原有多扇区/单扇区分段 PIO 逻辑。
- 写方向沿用原有“每 256 块 FLUSH CACHE 一次”策略（DMA 路径独立计数 `g_bm_flush_blocks`），显式 `ide64_flush_cache()`/`SYS_FSYNC` 与 ext2 元数据写后读校验均保留未改。

## 验证

- 干净 worktree（HEAD `19a736ec` + 本改动）完整构建：64 位内核 rc=0、26 warnings/0 errors（与基线 26/3 告警一致，无新增）、用户态 rc=0、3 warnings；内核 `19a736ec` `38e0840c…6ee57`（1,069,560 B）→ 修复后 `8d8be6f1…c6c13`（1,070,712 B）。
- 5 轮 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；未触盘控制项 `getpid`/`forkwait` 稳定，排除宿主整体变快。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4KB/8KB/12KB/64KB）哈希一致、10MB 跨二级间接表哈希一致、11 个只读文件哈希一致；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景）。
- 证据：`docs/status/evidence-perf-opt-ide-dma-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` 默认 PIIX3 IDE（无 `/dev/kvm`，TCG）；PIIX4 识别路径、真实 PATA/ICH 硬件、非 QEMU 控制器未实机验证；未识别控制器原样走 PIO。
- 未对 DMA 故障路径做人工注入（例如强制 BM error/超时）实跑；代码路径为清状态 + 软复位 + PIO 重试，保留待后续故障注入覆盖。
- AHCI 路径未改动；`count==1` 的单扇区 PIO 未改 DMA；DMA 写仍沿用既有周期性 FLUSH 语义，不额外宣称掉电一致性。
- 下一步（按实测）：P1-4 `net`/启动子区间细分（`net` 标记实际覆盖 ext2 init、gfx 字体加载等混合阶段）、P1-2 剩余（Settings/Tasks 冷启动自动化、exec/ELF 私有栈拷贝）、P1-3 剩余（批量写/flush 频率、ext2 缓存哈希）、P1-1 其它渲染子项；继续每项 5 轮同脚本对照并过 `gate64`/fsck。
