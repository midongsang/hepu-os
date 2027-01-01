---
title: 性能优化：启动子区间细分与 ext2 块缓存重复初始化修复
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/ext2_64.c
---

# P1-4/P1-2：启动子区间细分 + ext2 块缓存重复初始化修复（2027-01-02）

## 结论

对启动 `net` 阶段（原计时覆盖 ext2 init、事件保存、分区扫描/挂载、内存压力、RTL8139、图形/字体、CSPRNG 的混合区间）用临时串口 `[BOOTSUB]` 标记细分后，发现 `ext2_64_init()` 约占该阶段 2/3（29ms/42ms 墙钟）。根因是 `ext2_64_init()` 先手写循环 `kmalloc(4096)` 512 次初始化块缓存槽，随后又调用 `ext2_cache_init()` 再次 `kmalloc(4096)` 512 次并覆盖 `ext2_cache[ci].data` 指针：每次启动白做 512 次分配，并泄漏 2MB 堆。

修复：删除 `ext2_64_init()` 开头的重复手写分配循环，保留校验超级块后的单次 `ext2_cache_init()`；`ext2_cache_init()` 改为只对 `data == NULL` 的槽位分配，重置槽位块号/LRU 与统计。因此 init/mount 先后各调用一次时不再重复分配 2MB，也不再覆盖旧指针。

同宿主同会话 5 轮 QEMU 6.2 TCG `-M pc` SMP2 对照（HEAD `5cc58195` 干净基线先测，再改代码并与干净 worktree 完整构建后测）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `net` 阶段 TSC 周期增量中位 | 107.6M cycles | 73.9M cycles | -31.3% |
| 串口 `[BOOT] fs`→`[BOOT] net` 墙钟中位 | 42ms | 28ms | -33.3% |
| `net` 内 `ext2_64_init` 子区间（诊断构建单轮） | 29ms | — | 占 `net` 约 2/3 |
| 开机到桌面（5 轮中位） | 1055.1ms | 1062.3ms | +0.7%（TCG 噪声内） |
| Terminal 冷启动首帧 | 191.5ms | 193.8ms | +1.2%（TCG 噪声内） |
| Files 冷启动首帧 | 224.7ms | 226.0ms | +0.6%（TCG 噪声内） |
| Editor 冷启动首帧 | 232.5ms | 232.6ms | 0.0% |
| `openreadclose` | 169ms | 160ms | -5.3% |
| 100 文件创建+写+关 / 删除 | 259 / 51ms | 256 / 50ms | 噪声内 |
| `forkwait` / `exec_hello` / `getpid` | 420 / 371 / 4ms | 432 / 376 / 3ms | TCG 噪声内 |

`net` 阶段和 `ext2_64_init` 的下降是明确的；开机/三应用冷启动整机墙钟受宿主波动影响落在噪声内，不宣称整机收益百分比。

## 启动子区间细分（诊断）

在 `5cc58195` 的 scratch worktree（`/tmp/hepu-bootsub`）临时加入仅串口输出的 `[BOOTSUB]` 标记（不进入产品提交），单轮启动测得 `net` 阶段内：

| 子区间 | 墙钟 |
|---|---:|
| `net_begin`→`ext2_init`（`ext2_64_init`） | 29ms |
| `ext2_init`→`event_save` | 2ms |
| `event_save`→`expand` | 0ms |
| `expand`→`part_mount` | 1ms |
| `part_mount`→`mempress` | 0ms |
| `mempress`→`rtl8139` | 1ms |
| `rtl8139`→`gfx_ttf` | 9ms |
| `gfx_ttf`→`csprng` | 0ms |

## 源码改动

- `kernel/arch/x86_64/ext2_64.c`：
  - 删除 `ext2_64_init()` 中 `found` 检查前的手写 512 次 `kmalloc` 缓存槽循环（以及其 `extern kmalloc` 局部声明）；缓存分配统一由校验超级块后的 `ext2_cache_init()` 完成。
  - `ext2_cache_init()` 中 `ext2_cache[ci].data = kmalloc(...)` 改为 `if (!ext2_cache[ci].data) ext2_cache[ci].data = kmalloc(...)`；仍重置 `block=0xFFFFFFFF`、`lru=0` 与命中/缺失/序号统计。`ext2_64_mount()` 再次调用时复用已分配槽位，不再泄漏 2MB。

## 验证

- 干净 worktree（HEAD `5cc58195` + 本改动）完整构建：64 位内核 rc=0、26 warnings/0 errors、用户态 rc=0、3 warnings；内核 `1,072,248`→`1,072,184` B，哈希见 `hashes.txt`。
- 5 轮 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；`net-phase-compare.txt` 给出每轮 `fs`→`net` 墙钟与周期增量，`bootsub-net.txt` 给出诊断构建的 `net` 子区间。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希与上一轮证据一致；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景）。
- 证据：`docs/status/evidence-perf-opt-ext2dup-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、net 子区间对照、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`）；TCG 绝对值受宿主速率影响，不换算跨轮固定倍率。
- `net` 阶段现在约 28ms 墙钟，剩余可继续细分/优化的子项是图形/字体初始化约 9ms；`fs`→`net` 外其它启动阶段（`cores`/`security`/`app_framework`）尚未细分；后续按路线评估 `gfx64_init_from_bootloader()` 字体/壁纸加载缓存与 fork 页表/COW、Settings/Tasks 冷启动自动化。
