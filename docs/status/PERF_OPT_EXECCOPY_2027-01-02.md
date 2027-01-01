---
title: 性能优化：ELF 页映射、fork 地址空间复制与内核拷贝原语
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/lib64.c
---

# P1-2：ELF 页映射 / fork 地址空间复制 / 内核拷贝原语（2027-01-02）

## 结论

`kernel/arch/x86_64/lib64.c` 的 `memcpy`/`memset` 从 `rep movsb`/`rep stosb` 改为 64 位字循环（每次 64 字节 + 尾部 8 字节/字节处理），并让 ELF 装载、exec 页映射、模块映射和 fork 地址空间深拷贝从逐字节 C 循环改调这两个原语。QEMU 6.2 TCG 下 `rep movsb/stosb` 仍会落到逐字节 helper，内联 64 位存取显著更快。同宿主同会话 5 轮 TCG SMP2 对照（先测 `c335e281` 基线后改代码）：

| 指标（中位） | 修复前 | 修复后 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 1342.5ms | 1110.3ms | -17.3% |
| Terminal 冷启动首帧 | 241.7ms | 191.6ms | -20.7% |
| Files 冷启动首帧 | 374.2ms | 230.3ms | -38.5% |
| Editor 冷启动首帧 | 295.2ms | 232.1ms | -21.4% |
| 1MB 顺序写 | 60ms | 32ms | -46.7% |
| 1MB 顺序读 | 31ms | 10ms | -67.7% |
| 100 文件创建+写+关 | 1010ms | 268ms | -73.5% |
| 100 文件删除 | 112ms | 61ms | -45.5% |
| open-read-close（200 次） | 528ms | 181ms | -65.7% |
| `forkwait`（20 次 fork/wait 对照） | 473ms | 408ms | -13.7% |
| `exec_hello`（8 次） | 388ms | 374ms | -3.6% |
| `getpid`（未触盘对照） | 3ms | 3ms | 0% |

TCG 绝对值受宿主速率影响，只能同会话前后对照；不把本表换算为跨轮固定倍率或“100x”。`openreadclose`/ext2 写入等 I/O 项同步受益，因为内核 VFS/ext2/块缓存路径也调用 `memcpy`/`memset` 做数据拷贝与块清零；`getpid` 稳定，排除宿主整体变快。

## 源码改动

- `kernel/arch/x86_64/lib64.c`：`memset` 改为 64 位字值乘 `0x0101010101010101ULL`，每轮写 8 个 `uint64_t`（64B），再处理余下 8B/字节；`memcpy` 每轮读/写 8 个 `uint64_t`（64B），再处理余下 8B/字节。x86_64 允许非对齐访问；函数语义、签名与重叠边界之外的约定不变（与原先前向 `rep movsb` 行为一致）。原来 `rep stosb`/`rep movsb` 在 TCG 下仍是逐字节 helper：12.7MB 清零约 26ms→约 7ms，13MB 页映射拷贝约 50ms→约 27ms（后者含物理页分配与页表映射）。
- `kernel/arch/x86_64/elf64.c`：`elf64_memcpy` / `elf64_memset` 不再自带逐字节循环，改为调用内核 `memcpy` / `memset`。
- `kernel/arch/x86_64/user_process.c`：exec 的 ELF 主映射循环（每页 4KB 逐字节复制，含 3258 页 UDESK 与 2820 页 Files 的 BSS 页）、PIE 头段映射、`user_process_map_extra`、`module_map_pages`、模块 PT_LOAD 映射、vDSO 页清零全部改为 `memcpy` / `memset`；物理页分配、W^X 页权限、映射失败回滚逻辑未改。
- `kernel/arch/x86_64/user_aspace64.c`：`uaspace_fork_copy` 的 4KB 页深拷贝（普通页和 2MB 大页拆分路径）由逐字节循环改为 `memcpy(sdst, ssrc, 4096)`；页表项/COW/SHM/BORROWED 语义与释放路径未改。

## 验证

- 干净 worktree（HEAD `c335e281` + 本改动）完整构建：64 位内核 rc=0、26 warnings/0 errors（与基线 26/3 告警一致，无新增）、用户态 rc=0、3 warnings；内核 `1266496`→`1266816` B，sha256 见 `hashes.txt`。
- 5 轮 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；串口时间戳显示 UDESK ELF `Total memory needed`→`ELF loaded` 约 64→5ms，`Mapped code: 3258 pages` 约 94→35ms，Files ELF 装载约 56→3ms、`Mapped code: 2820 pages` 约 83→25ms；桌面 `launch request`→fork 复制完成约 77→33ms。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希与上一轮一致；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景）。
- 证据：`docs/status/evidence-perf-opt-execcopy-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`）；真实硬件/其它虚拟化下 `rep movsb` 与内联 64 位循环的相对速度可能不同，未宣称固定倍率。
- 改动仅优化拷贝/清零原语与其调用点，不改 ELF 装载格式、页权限、COW/SHM 语义、物理页分配策略或磁盘数据布局。
- 剩余热点（按本轮串口时间戳）：ELF 装载仍先把整个内存镜像（含 12.7MB BSS）清零进 kmalloc 缓冲区，再逐页分配物理页复制一遍；后续可评估直接从 ELF 段/零页映射、避免双缓冲；fork 仍是深拷贝（未改 COW），页表映射与 `vmm64_swap_in_all` 也有固定开销；Settings/Tasks 冷启动自动化、P1-3 剩余目录/位图与批量写/flush、P1-1 其它渲染子项继续按计划排队。
