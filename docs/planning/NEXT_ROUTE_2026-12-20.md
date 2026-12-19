# 赫普OS 底层能力缺口与执行路线（2026-12-20）

> 输入：`docs/planning/ROADMAP.md`、`docs/planning/NEXT_ROUTE_2026-12-17.md`、`docs/status/M5_00_STEAMCMD_ABI_2026-12-18.md`、2026-12-20 的 `steamcmd` app 90 实跑证据与工作树提交 `a0ea1df`。
> 目标顺序不变：**先拿到 CS 1.6 资源的真实证据（M5-00 过渡取证）→ xash3d 可玩（A5）→ Steam 客户端 GUI（M5-01）→ 日常主力系统**。
> 原则：真实 QEMU 串口/抓包/脏盘证据；不把 `steamcmd` 取证算作 M5 完成；结构性重构不得脱离 M5 主线空转。

## 0. 一句话判断

当前不是缺几个系统调用，而是缺三张骨架：**地址空间（VMA/按需分页/页缓存）、任务与对象生命周期、VFS/文件语义**。这轮 app 90 排障反复出现“修好一个又冒下一个”，根因是早期用固定数组、单线程假设和直接函数调用搭出的隐式契约：

- `FS_MAX_FILES` 16 → 256、`MAX_UTHREADS=64`、mmap 空洞表 64 项、线程栈依赖启动脚本 `ulimit -s 2048`；
- 无 VMA：`PROT_NONE` 也逐页分配并清零物理页；匿名 mmap 靠单调游标 + 空洞表复用；
- ext2 语义靠逐项补：rename 覆盖目标、间接块扫描清目录项、复用 `inode==0` 墓碑槽；
- 32 位运行时：`clone3` 未实现、TLS/GS 手工保存，最新 run76 在 `downloading` 阶段新建线程后跳到 `RIP=0`，退出仍触发既有 `PANIC-0D`。

## 1. 底层能力缺口与优先级

| 优先级 | 能力 | 现状证据 | 不补的后果 |
|---|---|---|---|
| **P0** | VMA 与按需分页 | mmap 无 VMA；`PROT_NONE` 也分配物理页；文件映射整段复制 | 线程栈/glibc arena 吃光地址与物理内存；guard page、栈增长、`MAP_FIXED`/`mprotect` 语义不完整 |
| **P0** | 任务与线程模型 | 固定 uthread 槽；`clone3` 未实现；TLS/futex/robust list/信号/退出路径只覆盖已走过的路径 | 新线程启动跳 0、线程数上限、退出 `PANIC-0D`、同步与取消不可靠 |
| **P0** | VFS/页缓存/文件语义 | syscall 大量直调 ext2；rename/目录/截断逐项补丁；无统一 inode/dentry/file/page cache | 更新器、浏览器缓存、多进程共享文件持续撞同类问题；断电一致性无保障 |
| **P0/P1** | 动态对象与生命周期 | fd/线程/socket/空洞等多处固定上限；全局表多、引用计数与锁规则分散 | 每接一个真实程序扩一次表；并发退出、fork、异常终止易泄漏或踩内存 |
| **P1** | POSIX 共享内存与 IPC | Steam 出现 `shm_open /u0-ValveIPCSharedObj-Steam` 失败；`/proc` 仅少量只读文件 | Steam、X11 MIT-SHM、Chromium 沙箱等多进程程序跑不起来 |
| **P1** | Linux ABI 完整性 | 32/64 位 syscall 手写 case；未实现号靠日志发现；errno/重启/EINTR 逐项对齐 | 大型 glibc 程序不断踩边角；只能靠 QEMU 串口慢定位 |
| **P1** | IPC/桌面基础设施 | `AF_UNIX`（含 `SCM_RIGHTS`）、eventfd、timerfd、signalfd、memfd、文件锁、netlink 未成体系 | Xorg、Steam、桌面服务间通信同步不完整 |
| **P1/P2** | 网络健壮性与安全边界 | 已能完成 HTTPS；TCP 重传/窗口/非阻塞连接/套接字选项/IPv6 完整性待验证 | 弱网、大文件、多连接下难查失败；TLS 不应继续下沉内核 |
| **P2** | 隔离与安全 | 权限/capability、seccomp、namespace、ASLR、W^X/JIT、`copy_from_user` 全量校验 | 浏览器和第三方程序无法安全运行；32 位兼容层成为最大攻击面 |
| **P0（效率）** | 可观测性与测试基座 | 缺帧指针栈回溯；每轮 QEMU 数分钟；缺 ABI 符合性/压力/fuzz 门禁 | 修 bug 成本高于写代码，回归靠人工看串口 |

## 2. 执行路线（S0–S4）

### S0：收口 M5-00 过渡取证（1–2 周）

目标：把本轮 `steamcmd` 证据边界钉死，同时固化回归门禁。

| 顺序 | 任务 | 验收（DoD） |
|---|---|---|
| **S0-1** | 查清 `downloading` 阶段新线程 `RIP=0`：核对 `start_thread` 的入口/TLS 字段、线程描述符是否被后续 mmap/mprotect 破坏；修掉 | 下载阶段不再跳 0；重复 3 次完整通过 |
| **S0-2** | 修退出路径 `PANIC-0D / 0xDEADBEEFCAFEBABE` | 进程正常/异常退出只杀进程，不带停内核 |
| **S0-3** | `app 90` 下载完成，`cstrike` 落盘；接 `xash3d` 尝试进入 CS 1.6 | 串口 + 抓包 + 脏盘证据归档；结论写入状态文档并标注边界（**不算 M5 完成**） |
| **S0-4** | 最小 ABI 回归门禁：32 位 clone/TLS、线程创建退出、`mmap/munmap`、rename 覆盖、间接块目录项 | 同一启动内重复 10 次通过；纳入后续回归 |

**当前起点（2026-12-20）**：`a0ea1df` 已提交 rename 覆盖、目录墓碑复用、mmap 空洞复用、32 位 fd/线程限制修复与 `[120CL]` 诊断；最新串口证据到 `Update state (0x61) downloading, progress: 0.00` 后新线程 `vector=0xE error=0x15 rip=0x0`。诊断轮尚未跑。

### S1：内存与任务骨架（4–6 周，P0）

顺序不能反：**先 VMA，后任务模型**。

1. **VMA + 按需分页 + 页缓存 MVP**
   - 每进程 VMA 区间：`start/end/prot/flags/file/offset`；统一 `mmap/munmap/mprotect/mremap/brk`。
   - `mmap` 只登记，物理页缺页时分配；零页、COW、guard page、栈增长、按 VMA 计配额。
   - 文件映射接入页缓存，支持 `MAP_PRIVATE` COW；共享写回列 P1 子项。
   - 去掉“64 个空洞”等临时约束。
2. **任务/线程模型**
   - 动态 task/thread-group 对象、引用计数与退出清理；`clone`/`clone3`/fork/vfork 语义；TLS、robust futex、`clear_tid`、基本信号、`exit_group`。
   - 去掉 64 线程固定上限；理顺唤醒、调度、SMP TLB 刷新；修 `PANIC-0D` 根因。
3. **工程护栏**
   - 帧指针/符号栈回溯、用户异常上下文、panic 隔离；同步补压力用例。

**验收**：64MB `PROT_NONE` 预留几乎不占物理页；512 线程反复创建/回收通过；`mmap/munmap` 十万级压测；Xorg、`steamcmd` 回归 10 次无内核 panic。

### S2：VFS 与 IPC 兼容面（3–5 周，P0/P1）

1. **VFS MVP**：inode/dentry/file 统一对象；原子 rename 覆盖、目录增长、`fsync/fdatasync`、`truncate`、POSIX/flock 文件锁；接入页缓存。
2. **共享内存**：`tmpfs`、`/dev/shm`、`shm_open`、`memfd_create`，让 Steam 共享对象创建成功。
3. **IPC**：`AF_UNIX`（stream/dgram/seqpacket、抽象命名空间、`SCM_RIGHTS` 传 fd/credentials）、pipe/FIFO、eventfd、timerfd、signalfd；验证 epoll ET/ONESHOT 语义。
4. **伪文件系统**：`/proc/self/{maps,stat,status,fd}`、`meminfo/cpuinfo/uptime` 最小集合。

**验收**：`/dev/shm` 与 fd 传递可用；X11 MIT-SHM 通过；Steam 同步对象正常；下载流程稳定重复通过。

### S3：回 M5 应用主线（3–4 周，P1）

1. 软件 GL/GLX + Xorg 收尾；确认 32 位 `libGL` 与窗口路径。
2. 盘点并补齐 Steam 运行时依赖：GTK2/NSS/libstdc++/OpenSSL 等（M5-01 清单）。
3. 基础音频后端可用；输入/全屏/帧率达到 CS 可玩。
4. 推 Steam 客户端到登录界面；`xash3d` 作为过渡验证。

**验收**：CS 1.6 本地地图稳定进入并操作；Steam 客户端到登录界面；M5-02 仍按原口径（登录后进服打完一局）。

### S4：可靠性与日常化（4–8 周，P1/P2）

1. 块层、页写回、日志或写时复制文件系统、断电注入与 fsck。
2. TCP 重传/窗口/套接字选项、IPv6 完整性、ICMP/PMTU；DNS 防污染加固；保持 CA/TLS 在用户态。
3. 安全隔离：权限/能力、ASLR、W^X、seccomp、namespace（浏览器前置）。
4. 设备模型/HAL：ACPI、PCI、中断、DMA、电源管理、休眠唤醒、电池；更新签名与回滚。
5. 最后再排 GPU 加速、无线/蓝牙、现代浏览器、原生工具链与多架构。

## 3. 依赖与时间预估

- **顺序依赖**：VMA → 任务模型（线程栈/退出依赖地址空间）→ VFS/页缓存 + IPC → M5 应用。
- **S0 1–2 周** + **S1 4–6 周** + **S2 3–5 周** + **S3 3–4 周**：约 **11–17 周**到 M5 完整验收（CS 资源 + xash3d + Steam 登录链路的可复现证据）；真实联机仍受 CEF/Steam 运行时依赖影响。
- **日常主力系统**：S4 之后再加 7 天 / 30 天长跑，按当前单人 + AI 节奏约 6–12 个月；不含真机驱动全覆盖。

## 4. 冻结项（现在不做）

- 不继续把 TLS/密码学往内核堆，保持用户态 OpenSSL/CA 路径。
- 不在 VMA/任务模型前继续猛补新网络协议。
- 不上 CEF/Chromium、不做全量微内核重写、不重写自有 libc。
- 不追真机全驱动；先把 Linux ABI / 内存 / 文件语义在 QEMU 里写对。
- 不新建与 `ROADMAP.md` 并行的“第二事实源”：本文件只展开 2026-12-20 这轮缺口分析，队列以 `ROADMAP.md` 为准。

## 5. 改道判据

1. S0 新线程 `RIP=0` 若 2 天内无法定位，先加最小复现探针转入 S1 任务模型；不得用“绕过线程”假装修好。
2. 任一阶段若 1 周内无法产出可验证增量，回 `ROADMAP.md` 重排，不硬耗。
3. 若某项修复导致 Xorg/GLX/现有 linux 探针回归，优先回滚保主线，再拆小重做。
4. 所有“完成”必须附证据路径（串口日志、pcap、脏盘、截图）与边界说明；没有证据不算完成。