---
title: 性能优化：ext2/blk 缓存槽批量池化（net 启动阶段 -25.3%）
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/ext2_64.c, kernel/arch/x86_64/blk_cache64.c
---

# P1-4/P1-2：ext2/blk 块缓存槽批量池化（2027-01-02）

## 结论

在干净基线 `0ad75a7d` 上，用临时 `[BOOTSUB]` 串口标记细分 `[BOOT] fs`→`[BOOT] net` 后，`net` 阶段约 111M cycles 里有两段与缓存初始化直接相关的固定开销：

- `ext2_cache_init()`：`e2_cache_init` 增量约 0x00B64AF4（11.94M cycles）。旧实现对 512 个 4KB 槽逐个 `kmalloc(4096)`；`kernel/arch/x86_64/kheap64.c` 的 `alloc_locked()` 是从 `heap_start` 起线性遍历的 first-fit，启动时前面已有大量已分配块，连续 512 次小分配呈 O(N²) 扫描。
- `blk_cache_alloc_slots()`：首次 `ext2_read_block()` 读 GDT 时懒初始化 `blk_cache`（`e2_gdt` 增量约 0x00D764C6，14.13M cycles），同样对 256 个 512B 槽逐个 `kmalloc(512)`，并额外分配 `g_slots` 数组；这部分扫描开销被计入 GDT 读取。

修复：`kernel/arch/x86_64/ext2_64.c` 的 `ext2_cache_init()` 先一次申请 `512 × 4KB = 2MB` 连续池并按 4KB 切片（`ext2_cache_pool` 静态指针只分配一次；`kmalloc` 失败时保留逐槽 `kmalloc(4096)` 后备）；`kernel/arch/x86_64/blk_cache64.c` 的 `blk_cache_alloc_slots()` 改为一次 `kmalloc(256 × 512B = 128KB)` 连续池并按 512B 切片，池分配失败则释放 `g_slots` 返回 `-1`（与原分配失败语义一致）。缓存槽的命中/淘汰/读写逻辑、ext2 元数据/数据落盘格式、块大小与文件系统契约均未改。

同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）QEMU 6.2 TCG SMP2 对照（基线 `0ad75a7d` 干净镜像 vs 干净 worktree 完整 clean 构建）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `net` 阶段 TSC 周期增量中位 | 111.23M cycles | 83.13M cycles | -28.10M（-25.3%） |
| 串口 `[BOOT] fs`→`[BOOT] net` 墙钟中位 | 42.0ms | 32.0ms | -10.0ms（-23.8%） |
| 启动全部阶段周期合计中位（逐轮求和后取中位） | 328.61M cycles | 302.46M cycles | -26.15M（-8.0%） |
| 开机到桌面（交替 5 轮中位） | 1593.0ms | 1473.7ms | 同向 -119.3ms，TCG 宿主波动大，不单独归因 |
| Terminal 冷启动首帧 | 260.6ms | 263.1ms | TCG 噪声内 |
| Files 冷启动首帧 | 316.5ms | 314.0ms | TCG 噪声内 |
| Editor 冷启动首帧 | 294.5ms | 290.4ms | TCG 噪声内 |
| `openreadclose` / `forkwait` / `exec_hello` | 287 / 485 / 444ms | 220 / 493 / 408ms | 噪声内（`forkwait` 作稳定对照） |
| 100 文件创建+写+关 / 删除 | 362 / 96ms | 344 / 76ms | TCG 噪声内 |
| 1MB 写 / 读 | 42 / 14ms | 42 / 12ms | 读差 2ms 属 1ms 采样粒度噪声；写不变 |

`net` 阶段周期下降（-28.1M）与两处逐槽分配诊断值之和（约 11.9M + 14.1M = 26.1M）量级吻合，且 5 对中 4 对明显同向下降；第 5 对优化侧出现一次宿主噪声异常（`net` 172.9M cycles、`fs→net` 66ms），中位数未受影响。整机 `boot_to_desktop` 墙钟与三应用冷启动仍在 TCG 波动内，不宣称固定整机倍率。

## 根因取证

- 基线 `0ad75a7d` 的临时 `[BOOTSUB]` 细分（`bootsub-net.txt`，来自 `/tmp/hepu-diag` 诊断 worktree，未提交）：`e2_cache_init cycles=0x00B64AF4`（11.94M）、`e2_gdt cycles=0x00D764C6`（14.13M）、`e2_conform_write64 cycles=0x0103BE68`（17.02M，属 D2 跨架构契约，本次未触碰）。
- `kernel/arch/x86_64/ext2_64.c` 的 `ext2_cache_init()` 旧实现在循环里对每个 `data == NULL` 的槽调用 `kmalloc(EXT2_MAX_BLOCK_SIZE)`，共 512 次；`kernel/arch/x86_64/kheap64.c` 的 `alloc_locked()` 每次从堆头线性查找首个足够空闲块，导致启动期连续小分配反复扫描增长中的块链。
- `kernel/arch/x86_64/blk_cache64.c` 的 `blk_cache_alloc_slots()` 旧实现先分配 256 个槽描述符，再对每个槽执行 `kmalloc(512)`；该路径在 `storage_hal_read()`→`blk_cache_read()` 首次调用时才触发，正落在 `ext2_64_mount()` 读 GDT 的阶段。
- `e2_conform_write64` 是 `docs/design/FS_CONTRACT.md` 规定的 32/64 位 ext2 跨架构契约（写 `/c64.txt` 并回读），本次未优化；修改 ext2 实现后按要求重跑 `tools/fs_conform.sh`。

## 源码改动

- `kernel/arch/x86_64/ext2_64.c`：新增静态 `ext2_cache_pool`；`ext2_cache_init()` 首次调用一次 `kmalloc(512 × 4096)` 建立 2MB 连续池并按槽切片；`ext2_cache_init()` 仍重置全部槽的 `block`/`lru`/统计，保留 `data == NULL` 时逐槽 `kmalloc(4096)` 的后备路径，mount 二次调用复用同一池与槽指针。
- `kernel/arch/x86_64/blk_cache64.c`：`blk_cache_alloc_slots()` 保留 `g_slots` 描述符一次分配，数据区改为一次 `kmalloc(256 × 512)` 连续池并按 512B 切片；池分配失败释放 `g_slots` 并返回 `-1`。
- `tools/fs_conform.sh`：修复 clean 构建时 `grep -Eqi "error"` 命中源文件名 `kernel/kunit/kunit_error_boundary.c` 导致误判失败的问题，改为匹配 `error:` / `error [0-9]` 的真实编译器/链接器错误；删除 `build_v250` 后完整 clean 重跑通过（`fs-conform.txt`）。
- 未改 ext2 盘上格式、块缓存淘汰策略、`storage_hal`/IDE DMA 路径、用户态或 `kheap64.c` 分配算法；未触碰任何用户 WIP。

## 验证

- 干净 worktree（`0ad75a7d` + 本改动）完整 clean 构建：64 位内核 rc=0、26 warnings/0 errors，`build_x86_64/hepu-kernel64.bin` `1,072,056` B（sha256 `97564e1a…ed7a2`）；用户态 rc=0、3 warnings/0 errors；内核字节数与基线 `1,072,056` B（sha256 `d906a75b…08fc`）相同；单镜像布局 `kernel=1072056/1441792 bytes (74.36%)`。
- 5 对交替顺序 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；`net` 阶段 111.23M→83.13M cycles（-25.3%），串口 `fs→net` 42.0→32.0ms（-10.0ms，-23.8%），启动全部阶段合计 328.61M→302.46M cycles（-8.0%）；逐轮明细见 `net-phase-compare.txt`。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希一致；根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 跨架构契约：`tools/fs_conform.sh` PASS（32 位写 `/c32.txt` → 64 位读出并写 `/c64.txt` → 32 位回读，`[CONFORM] RESULT: PASS`），输出见 `fs-conform.txt`、`fs-conform64.log`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景，本地时钟/时区字段正常）。
- 证据：`docs/status/evidence-perf-opt-cachepool-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、net 对照、bootsub-net 诊断、verify 探针结果与 e2fsck、fs_conform、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`）；TCG 墙钟受宿主负载影响，本轮只报 `net` 阶段周期与对应串口墙钟的确定下降，不换算固定倍率/100x。
- ext2 缓存池一次申请 2MB 连续堆块（原为 512 个 4KB 块）；分配失败时保留逐槽后备。已通过门禁与 10MB 写读/fsck/conform，但未单独做极端低内存/碎片化压力测试；`blk_cache` 池失败保持返回 `-1` 的原有失败语义。
- 下一步按实测：`security` 中 APIC 定时器 5ms+10ms 校准约 45.6M cycles 与 `smp_start_single_ap` 固定等待（规范要求，需谨慎评估）；`net` 中 `gfx_ttf` 约 36–39M cycles 待细分子项；`ext2_64_init` 的 CONFORM64 写读约 17M cycles 受 `FS_CONTRACT.md` 约束；`app_framework` 尚未细分子标记；Settings/Tasks 冷启动自动化与 P1-1 渲染子项。每项保持 5 轮同脚本对照并过 `gate64`/fsck，失败回退登记 `OPEN_BUGS.md`。
