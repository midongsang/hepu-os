---
title: "赫普OS 底层能力缺口与执行路线（2026-12-20）"
status: historical
updated: 2026-12-20
owner: planning
superseded_by: ["ROADMAP.md", "CAPABILITY_ROADMAP_2026-12-22.md"]
---
# 赫普OS 底层能力缺口与执行路线（2026-12-20）

> 输入：`docs/planning/ROADMAP.md`、`docs/planning/NEXT_ROUTE_2026-12-17.md`、`docs/status/M5_00_STEAMCMD_ABI_2026-12-18.md`、`a0ea1df` 及 2026-12-20 的 `steamcmd` app 90 实跑证据。
> **2026-12-20 修订说明**：本版对上一版逐条做了代码核查。上一版把“从故障推出来的猜测”写成了现状事实（如“缺 VFS/缺 seccomp/缺 clone3/缺 AF_UNIX”），本版改为只写有文件行号或实测日志支撑的内容，其余标“未核实/待验证”。
> 目标顺序不变：**M5-00 过渡取证 → xash3d 可玩（A5）→ Steam 客户端 GUI（M5-01）→ 日常主力系统**；`steamcmd` 取证不算 M5 完成。
> **2026-12-21 进展**：S1 第 1 项第一阶段（64 位匿名 VMA 表 + 按需零页分页，覆盖匿名 `mmap`/`brk`/glibc TLS 预留区）已完成并验证，结果与边界见 `docs/status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md`。下文第 0/1 节关于“无 VMA/匿名 mmap 逐页预分配”的描述保留为 2026-12-20 基线；文件映射页缓存、VA 空洞表/VMA 固定上限、任务模型仍按 S1 后续子项推进。
> 原则：真实 QEMU 串口/抓包/脏盘证据；结构性重构不得脱离 M5 主线空转。

## 0. 一句话判断（已核查部分）

当前结构性风险主要不在“有没有某个 API”，而在三处底层模型缺失或只做到 v1 快照：

1. **地址空间仍是页表 + 单调游标 + 64 项空洞表**，没有 VMA/缺页分发/页缓存：`fs_mm_sys.c:427` 明写“没有 VMA 表，只有页表”，`fs_mm_sys.c:494` 因无 VMA 拒绝无 `MREMAP_MAYMOVE` 的增长；`user_process.c:157` 的 `mmap_holes[64]`；`sys_mmap` 对所有页（含 `PROT_NONE`）逐页分配物理页并清零。
2. **任务/线程模型只覆盖已走过的路径且上限固定**：`uthread64.c:21` `MAX_UTHREADS 64`；64 位 `clone3` 已有实现（`syscall64_full.c:1942`），但 32 位 int80 在 run76 日志里仍报 `unhandled i386 syscall 0x1B3`（随后走回退 clone）；`set_robust_list` 在 64 位直接返回 `ENOSYS`（`syscall64_full.c:2479`），在 32 位 `case 311` 直接返回 0 却没有登记（`int80_32.c:524`）；`set_tid_address` 64 位忽略 tidptr（`syscall64_full.c:2474`）。
3. **VFS64 已有，但现在只是 v1 快照层**：`vfs64.h/.c` 有挂载表、路径前缀和 ops 表；但其头注写明“fd 表仍存路径字符串 + 偏移，VFS 句柄是每次 open 的临时快照；未命中路径由 syscall 层回退 ext2 直调；ioctl/mmap/写回时序/并发锁粒度为 deferred 项”（`vfs64.c:12-16`）。x86_64 目录仍有 565 处 `ext2_64_` 引用；没有活跃的页缓存（`kernel/mm/page_cache.c` 是 32 位遗留文件，不在 x86_64 Makefile 中）。

## 1. 已核查：能力现状与真正缺口

| 优先级 | 能力 | 已验证事实（代码/日志） | 真正缺口 | 性质 |
|---|---|---|---|---|
| **P0** | VMA、按需分页、页缓存 | 无 VMA：`fs_mm_sys.c:427,494`；匿名分配：`fs_mm_sys.c:246-390` 逐页 `pmm64_alloc_page` + 清零；空洞表 64 项：`user_process.c:157`；x86_64 Makefile 未编入 `kernel/mm/page_cache.c` | 建 VMA 区间与缺页处理；`PROT_NONE`/guard page 不分配物理页；文件映射接入页缓存；替换空洞表 | 确认缺失，P0 |
| **P0** | 线程/任务模型 | `MAX_UTHREADS 64`（`uthread64.c:21`）；64 位 clone3 已实现（`syscall64_full.c:1942`）；32 位 clone3 在 run76 日志为 unhandled 0x1B3；`set_robust_list` 64 位 ENOSYS、32 位假成功（`syscall64_full.c:2479`、`int80_32.c:524`）；rseq 两边均 ENOSYS 回退；`set_tid_address` 忽略 tidptr；run76 新线程 `RIP=0`、退出 `PANIC-0D` | 动态线程对象与线程组；32 位 clone3 接线；robust futex/clear_tid 真实语义；信号/退出清理；去固定上限；修 `RIP=0` 与 `PANIC-0D` | 部分存在，关键语义缺失，P0 |
| **P0** | VFS/文件语义/页缓存 | VFS64 v1 快照存在（`vfs64.c:1-18`、`vfs64.h`）；fd 表存路径+偏移；ext2 直调仍有 565 处；`a0ea1df` 修了 rename 覆盖目标、间接块扫描清旧目录项、复用墓碑槽、`FS_MAX_FILES 256`（`fs_open_sys.c:36`） | 统一 inode/dentry/file + 页缓存；文件锁；`fsync` 写回/原子 rename 的完整语义；目录/rename 边界测试；崩溃一致性 | 有抽象但未收口，P0 |
| **P0/P1** | 动态对象与资源生命周期 | `FS_MAX_FILES 256`（`fs_open_sys.c:36`）、`MAX_UTHREADS 64`、`mmap_holes[64]`（`user_process.c:157`）；多处静态全局表 | 动态扩容/回收到实测上限；统一引用计数、退出清理与锁规则；去掉固定表 | 确认存在固定上限，P0/P1 |
| **P1** | POSIX shm 与 IPC | 已有自定义 `shm64_create/attach`（`shm64.h`，syscall 254/255，`syscall64_full.c:3585-3597`）；但未找到 `shm_open/memfd/tmpfs//dev/shm` 实现（x86_64 搜索无匹配）；Steam 日志出现 `shm_open /u0-ValveIPCSharedObj-Steam` 失败 | 实现 POSIX `shm_open`/`memfd_create`/`tmpfs`、`/dev/shm`；把自定义 shm64 接入标准 ABI；补齐 fd 传递 | 自定义存在，POSIX 缺，P1 |
| **P1** | 串口/桌面 IPC | `AF_UNIX` 仅找到 `socket64.c:888` 的 loopback 端口模型分支；无 `SCM_RIGHTS` 搜索命中；`eventfd2` 已实现但 epoll64 仅 LT，`EFD_SEMAPHORE` 不支持（`epoll64.h` 注释）；`timerfd/signalfd/memfd/netlink` x86_64 无匹配；文件锁无 `F_SETLK/F_GETLK`；32 位 `flock` case 143 直接成功（`int80_32.c:1128`） | 真正 AF_UNIX 路径/抽象命名空间与 `SCM_RIGHTS`；timerfd/signalfd/memfd/netlink；fcntl/flock 文件锁；epoll ET/ONESHOT | 多为点状或空实现，P1 |
| **P1** | 32/64 位 Linux ABI | 32 位 `int80_32.c` 大量手写 case；run76 日志 `unhandled 0x1B3/0x9F/0xA0/0x9C`；64/32 对 robust list、tid 地址语义不一致 | 统一 syscall 表与 errno/重启/EINTR 语义；补齐 i386 未接线号；ABI 符合性回归 | 确认不完整，P1 |
| **P1** | `/proc` 伪文件系统 | 现支持 5 项：`cpuinfo`、`self/maps`、`self/stat`、`uptime`、`self/cmdline`（`proc64.c:55-56`）；`readlink /proc/self/exe` 特判（`syscall64_full.c:2976`） | `/proc/self/status`、`/proc/self/fd`、`meminfo`、`mounts`、目录枚举等；目前不是完整 procfs | 最小集合，P1 |
| **P1/P2** | 网络健壮性 | `net64_tcp.c` 已有重传、窗口缩放、`cwnd/ssthresh/dup_acks` 快速恢复；未找到 SACK/PMTU 实现 | SACK/PMTU/套接字选项/弱网与并发验证；IPv6 完整性；DNS 防污染加固（已存在基础）；TLS 保持用户态 | 基础已有，健壮性待补，P1/P2 |
| **P2** | 隔离与安全 | 64 位 `seccomp64.c` 已实现 strict + cBPF 过滤器（`syscall64_full.c:2014+`，仅 flags=0、无 TSYNC 等完整语义）；x86_64 未找到 `unshare/setns/CLONE_NEW`；未找到 ASLR 随机化逻辑（ELF loader 只有固定/传入 `map_base` 的 `*_load_biased`）；`copy_from_user` 有校验但日志仍见 `[SECURITY]` 失败 | 完整 seccomp 语义、capability/用户隔离、namespace、ASLR、W^X/JIT 权限；系统化用户指针审计 | seccomp 已有，隔离面不完整，P2 |
| **P0（效率）** | 可观测性与测试基座 | 内核注释明确“以 -fomit-frame-pointer 编译，绝大多数函数没有 rbp 链”（`lib64.c:1047-1050`）；当前 `a0ea1df` 仍含 `[120DBG]/[120CL]`、`[OPEN-FAIL]` 等临时诊断；每轮 QEMU 数分钟 | 帧指针/符号栈回溯；崩溃转储；ABI 符合性+压力+fuzz 门禁；诊断开关与提交清理规则 | 确认缺失，P0（效率） |

## 2. 执行路线（S0–S4）

### S0：收口 M5-00 过渡取证（暂估 1–2 周，待拆解校准）

目标：把本轮 `steamcmd` 证据边界钉死，同时固化回归门禁。

| 顺序 | 任务 | 验收（DoD） |
|---|---|---|
| **S0-1** | 查清 `downloading` 阶段新线程 `RIP=0`：用下一次 QEMU 运行读取 `[120CL]` 的 `pd+0x234/0x238` 与 TLS `0x10/0x14`，判断是入口为空、TLS sysinfo 为空，还是线程描述符被后续 mmap 破坏；修掉 | 下载阶段不再跳 0；同一流程重复 3 次完整通过 |
| **S0-2** | 修退出路径 `PANIC-0D / 0xDEADBEEFCAFEBABE` | 进程正常/异常退出只杀进程，不带停内核 |
| **S0-3** | `app 90` 下载完成，`cstrike` 落盘；接 `xash3d` 尝试进入 CS 1.6 | 串口 + 抓包 + 脏盘证据归档；结论写入状态文档并标注边界（**不算 M5 完成**） |
| **S0-4** | 最小 ABI 回归门禁：32 位 clone/TLS、线程创建退出、`mmap/munmap`、rename 覆盖、间接块目录项 | 同一启动内重复 10 次通过；纳入后续回归 |

**当前起点（2026-12-20）**：`a0ea1df` 已提交 rename 覆盖、目录墓碑复用、mmap 空洞复用、32 位 fd/线程限制修复与 `[120CL]` 诊断；run76 串口证据到 `Update state (0x61) downloading, progress: 0.00` 后新线程 `vector=0xE error=0x15 rip=0x0`。带 `pd+0x234/pd+0x238/TLS` 字段的诊断内核已重编，诊断轮尚未跑。

**调试日志决定（2026-12-20）**：
- S0-1 完成前保留 `[120CL]` 与失败路径日志（`[MMAP-FAIL]/[OPEN-FAIL]/[FSW-FAIL]` 等），它们就是本轮定位工具；不为“提交好看”提前删掉。
- 拿到诊断结果并修完 S0-1 后，统一移除或收进编译开关：`[120DBG]`、`[162DBG]`、`[SOCKDBG]`、`[OPEN-FAIL]`、`[FSW-FAIL]/[FST-FAIL]/[MKD-FAIL]` 及 `[120CL]`；清理单独提交，不混进功能提交。
- 之后规则：临时诊断默认不得进入 `main`；确需保留必须带开关并在状态文档列出清理项。

### S1：内存与任务骨架（粗估 4–6 周，P0；开工首周按代码拆解重估）

顺序不能反：**先 VMA，后任务模型**。

1. **VMA + 按需分页 + 页缓存 MVP**
   - [x] **匿名 VMA + 按需分页（第一阶段，2026-12-21）**：64 位匿名 `mmap`/`brk`/8MB TLS 预留区只登记 VMA（8 槽 × 128 项，含 `start/end/prot`），首次访问 #PF 或内核 uaccess 时按 4KB 分配清零页；`mprotect/mremap/munmap/mlock/fork/swap` 已适配。见 `docs/status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md`（证据 `docs/status/evidence-s1-1-vma-2026-12-21/`）。
   - [ ] **页缓存与文件映射**：文件映射接入页缓存，支持 `MAP_PRIVATE` COW；共享写回列 P1 子项；文件映射目前仍急切映射。
   - [ ] **VA/VMA 动态化**：去掉 `mmap_holes[64]` 与固定 8×128 VMA 槽，统一 `mmap/munmap/mprotect/mremap/brk`；补 guard page/栈增长/按 VMA 配额验收探针与 1GB Xash 复测。
   - [ ] COW/零页共享优化与压力验证（当前 fork 深拷贝路径未改）。
2. **任务/线程模型**
   - 动态 task/thread-group 对象、引用计数与退出清理；64/32 位 `clone`/`clone3`/fork/vfork 语义；TLS、robust futex、`clear_tid`、基本信号、`exit_group`。
   - 去掉 64 线程固定上限；理顺唤醒、调度、SMP TLB 刷新；修 `PANIC-0D` 根因。
3. **工程护栏**
   - 帧指针/符号栈回溯、用户异常上下文、panic 隔离；同步补压力用例。

**验收**：64MB `PROT_NONE` 预留几乎不占物理页；512 线程反复创建/回收压测通过（目标值，实施时按 QEMU 资源校准）；`mmap/munmap` 十万级压测；Xorg、`steamcmd` 回归 10 次无内核 panic。

### S2：VFS 与 IPC 兼容面（粗估 3–5 周，P0/P1）

1. **VFS 收口**：把 VFS64 从路径快照层升级为 inode/dentry/file 对象与页缓存接线；原子 rename 覆盖、目录增长、`fsync/fdatasync`、`truncate`、POSIX/flock 文件锁；减少 syscall 层 ext2 直调。
2. **共享内存**：`tmpfs`、`/dev/shm`、`shm_open`、`memfd_create`，让 Steam 共享对象创建成功；复用/扩展现有 `shm64` 物理段。
3. **IPC**：真正 `AF_UNIX` 路径/抽象命名空间、`SCM_RIGHTS` 传 fd、pipe/FIFO、eventfd（补齐 ET/ONESHOT 相关语义）、timerfd、signalfd；验证 epoll 语义。
4. **伪文件系统**：在现有 5 项基础上补 `/proc/self/{status,fd}`、`meminfo/mounts` 与目录枚举。

**验收**：`/dev/shm` 与 fd 传递可用；X11 MIT-SHM 通过；Steam 同步对象正常；下载流程稳定重复通过。

### S3：回 M5 应用主线（粗估 3–4 周，P1）

1. 软件 GL/GLX + Xorg 收尾；确认 32 位 `libGL` 与窗口路径。
2. 盘点并补齐 Steam 运行时依赖：GTK2/NSS/libstdc++/OpenSSL 等（M5-01 清单）。
3. 基础音频后端可用；输入/全屏/帧率达到 CS 可玩。
4. 推 Steam 客户端到登录界面；`xash3d` 作为过渡验证。

**验收**：CS 1.6 本地地图稳定进入并操作；Steam 客户端到登录界面；M5-02 仍按原口径（登录后进服打完一局）。

### S4：可靠性与日常化（粗估 4–8 周，P1/P2）

1. 块层、页写回、日志或写时复制文件系统、断电注入与 fsck。
2. TCP SACK/PMTU/套接字选项验证、IPv6 完整性；DNS 防污染加固；保持 CA/TLS 在用户态。
3. 安全隔离：在现有 seccomp64 基础上补完整语义、权限/能力、ASLR、W^X、namespace（浏览器前置）。
4. 设备模型/HAL：ACPI、PCI、中断、DMA、电源管理、休眠唤醒、电池；更新签名与回滚。
5. 最后再排 GPU 加速、无线/蓝牙、现代浏览器、原生工具链与多架构。

## 3. 依赖与时间预估

- **顺序依赖**：VMA → 任务模型（线程栈/退出依赖地址空间）→ VFS/页缓存 + IPC → M5 应用。
- 上表周数均为**粗粒度暂估**，未按人力/任务拆解校准；S0 完成后先更新一次，S1 开工首周再重估。阶段内容以验收 DoD 为准，不以周数为承诺。
- **日常主力系统**：S4 之后再加 7 天 / 30 天长跑；不含真机驱动全覆盖。

## 4. 冻结项（现在不做）

- 不继续把 TLS/密码学往内核堆，保持用户态 OpenSSL/CA 路径。
- 不在 VMA/任务模型前继续猛补新网络协议。
- 不上 CEF/Chromium、不做全量微内核重写、不重写自有 libc。
- 不追真机全驱动；先把 Linux ABI / 内存 / 文件语义在 QEMU 里写对。
- 不新建与 `ROADMAP.md` 并行的“第二事实源”：本文件只展开 2026-12-20 这轮缺口分析与路线，队列以 `ROADMAP.md` 为准。

## 5. 改道判据

1. S0 新线程 `RIP=0` 若 2 天内无法定位，先加最小复现探针转入 S1 任务模型；不得用“绕过线程”假装修好。
2. 任一阶段若 1 周内无法产出可验证增量，回 `ROADMAP.md` 重排，不硬耗。
3. 若某项修复导致 Xorg/GLX/现有 Linux 探针回归，优先回滚保主线，再拆小重做。
4. 所有“完成”必须附证据路径（串口日志、pcap、脏盘、截图）与边界说明；没有证据不算完成。
5. 新写进本文件或状态文档的“现状”必须带代码路径或实测证据；未核实只能标“待核实”。