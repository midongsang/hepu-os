---
title: "赫普OS 系统评估与复盘（2026-12-17）"
status: frozen
updated: 2026-12-17
owner: status
---
# 赫普OS 系统评估与复盘（2026-12-17）

> **2026-12-17 更新**：`OPEN-M2-08-02` 已关闭（ATA PIO 错误锁存修复，自检 pass=1，20/20 冷启动通过，证据 `docs/status/evidence-p0-1-ide-recovery/`）。下文相关条目保留为当日评估历史。


> 评估基线：`main` @ `1674364`；最近一条完整 CI 为 Actions `49865471056`（success）。
> 依据：仓库源码与构建产物、`docs/planning/ROADMAP.md`、`NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md`、`docs/status/OPEN_BUGS.md`、`PERF_BASELINE_2026-12-15.md`、M1/M2/M5 与 native-toolchain 取证目录。
> 口径：不把“源码存在”当“可用”；不把宿主代跑/桩库/静态重编当验收。

## 1. 一句话结论

**这是一个工程含量很高的自研 OS 原型，主线突破速度很快；但它还不是“主力系统”，当前短板已经从“能不能跑到桌面”变成了“稳不稳、快不快、能不能在真机和真实软件上长期活下来”。**

- 工程潜力：**高**。已经具备从引导、内核、文件系统、网络协议栈到 Linux 兼容层、Xorg、Mesa GLX、系统内 TCC 工具链的完整自证链路。
- 产品/日常可用成熟度：**低到中**。仍缺真机验证、包管理/更新回滚、电源/硬件、音频、浏览器、长期稳定性与性能余量。
- 路线判断：**方向正确，没有跑偏**；真正的主线应该回到 A 线（32 位运行时 → steamcmd/xash3d → Steam），桌面打磨和性能优化只做插入项。

## 2. 系统成熟度评估

| 领域 | 评级 | 已经做到（有证据） | 主要差距 |
|---|---|---|---|
| 引导/固件 | B+ | 32/64 位双内核、UEFI/Legacy、连续失败降级保护模式/图形降级屏、CI headless QEMU 启动冒烟 | 真机 UEFI/主板差异、Secure Boot、KVM/真机 10 次基线未跑 |
| 内核/内存/进程 | B | 私有 PML4、SMEP/SMAP、COW fork、swap 压力闭环、SMP2、64 位 clone 线程、per-CPU 返回现场 | 跨核 clone/迁移/负载均衡未闭环；调度器仍偏协作式；AP/BSP 不对称 |
| Linux ABI | B- | 64 位 glibc 动态 ELF、pthread/TLS/dlopen/socket/fork、最小 procfs；32 位 glibc 动态 hello；A3 已补 32 位 fork/exec/pipe2 路径 | i386 fork/exec 长尾与正式收口仍要看 `OPEN-M2-07-01`；`vfork/set_robust_list/rseq` 等仍 ENOSYS；`/proc` 仅 4 个只读文件 |
| 图形/桌面 | B- | 自研桌面/窗口/锁屏/终端/Files/Settings/Task Manager；SDL 1.2 跑通真实游戏 sopwith；真 Xorg on fbdev；Mesa swrast GLX `glxgears` 35–37 FPS | 桌面基线 ratio 97%、present 占 39%、空闲缺 `hlt`；Xorg/GLX 退出仍有 `PANIC-0D` 风险；无 GPU 加速/DRI |
| 存储/文件系统 | B | ext2 读写、VFS、统一块缓存、多分区挂载、mkfs、fsck 安全子集、安装器 QEMU 闭环 | 偶发 ext2 块读失败导致 `/bin/dash` 加载 libc 失败（`OPEN-M2-08-02`）；无日志/崩溃一致性；USB 写盘与高 LBA 真机未验；fsck 不是 e2fsck 等价物 |
| 网络 | B- | e1000 上 DHCP/ARP/ICMP/TCP/UDP/DNS/HTTP/HTTPS GET，TLS 1.2 RSA-GCM 完整握手，远程 syslog UDP/TCP/TLS | 用户态 OpenSSL/libssl 路径未打通（Steam/steamcmd 需要）；仅单一 TLS 套件；无 WiFi/IPv6；浏览器仍占位 |
| 音频 | D | AC'97 驱动代码与占位服务存在 | 无“SDL 播放 wav 出声”的正式验收；M3-01 未做；HDA 未覆盖 |
| 安全 | C+ | 地址空间隔离、SMEP/SMAP/NX、能力句柄、驱动模块签名、用户指针校验、异常只杀当前进程 | 可写 ext2 根/信任锚、无 Secure Boot、密码 hash 无 salt、无包签名/更新回滚、TLS/HTTP 新路径未完整安全审计 |
| 原生工具链 | B+ | TCC bootstrap → Gate G1；hbuild/hug；Gate G2/G3；TCC stage2 自举 Gate G5；P3-3 `addr2line` 调试映射；系统内 hello 编译运行 | GUI SDK/Gate G4 未做；rootfs 里 `hepu-cc`/TCC/musl sysroot 仍依赖本地缓存，CI 尚不能从零复现全工具链门禁 |
| 工程/CI/文档 | B- | 证据链极细、每项有串口/截图/报告；CI 已从 SKIP 升级为真实 QEMU 启动冒烟；提交历史清晰 | CI 只覆盖构建+启动冒烟，不跑 G1/G4/GATE64；大量验证资产在 `~/hepu-cache` 而不在仓库；文档总量大且有版本/状态漂移 |
| 真机/日常可用 | D | QEMU 上桌面、游戏、Xorg、GLX、工具链均有闭环 | 真机只做过有限验证；无 30 天不依赖宿主的 dogfood；无包管理/更新回滚/恢复；换机器 VBE/PCI/AHCI 兼容风险仍在 |

## 3. 这一阶段做成了什么

### 3.1 R1/M1：Linux 用户态从“hello”到“真实运行时”

- 64 位动态 glibc、pthread、TLS、dlopen、socket、fork、最小 `/proc` 均有真实 QEMU 证据，并修复了 clone3、COW 后 TLB、线程退出/FS_BASE、futex 私有标志等根因。
- 32 位 IA32 兼容层打通动态 ELF；A3 已提交 i386 fork/exec/pipe2 兼容路径（commit `b55e66e`），为 Steam 32 位运行时铺路。
- 工具链闭环已完成 P0→P1→P3：系统内 `hepu-cc` 编译 hello、`hbuild`、`hug` 安装启动、TCC stage2 自举、崩溃地址映射。Gate G0–G3/G5 有证据。

### 3.2 R1/M2：从“桌面能看”到“真实图形程序能跑”

- `/dev/fb0`、运行时改模式、输入设备节点、SDL 1.2 fbcon、输入接线全部接通。
- 真实第三方 SDL 游戏 **sopwith 1.8.4** 全屏可玩 5 分钟、键鼠可控、正常退出回桌面。
- 真 Xorg on fbdev 起得来，X11 客户端窗口动画与键鼠交互实测通过；GLX 接 Xorg，`glxgears` 34.6–37.8 FPS，截图确认渲染。
- M2 的关键硬前置（fbdev → 输入 → SDL → GL → Xorg → GLX）已经全部打通，这是当前最有价值的进展。

### 3.3 OPS-1：CI 第一次真正“会失败”

- `tools/ci/qemu_smoke.py` 接进 Actions，headless QEMU 启动到桌面并归档串口日志；PANIC/boot loop 会阻断。
- 顺手暴露并修掉 CI 新 GCC 生成 BMI2 `shlx` 的两处隐患（内核 PMM 与 Lua64），说明“本地老 GCC 能编”不等于“CI/新工具链能跑”。

## 4. 复盘：哪些做对了，哪些在拖后腿

### 4.1 做对的

1. **用真实程序倒逼能力，而不是按子系统清单刷功能。** sopwith、Xorg、glxgears、tcc stage2 每一步都暴露了堆栈、ioctl、重定位、调度、工具链的真实问题，比自写探针更有价值。
2. **红线守住了。** 没有把宿主代跑、桩库、静态重编冒充原版算成 M5；没有把“Steam 跑宿主”写成通过。这保证路线图不会自欺。
3. **失败先留证据、再改代码。** 大量 `PANIC-xx`、串口日志、RIP/CR2/寄存器转储让根因可追溯，修复不是碰运气。
4. **A 主线优先级在关键节点上拉回来了。** M2-07 卡住时切 amd64 Plan A，避免了在 i386 fork 一个点上无限空转；但 i386 线仍是 Steam 后期必须补的债。

### 4.2 主要教训 / 风险

1. **“验证资产在本地缓存”是当前最大的工程风险。** `hepu-cache/rootsrc`、老 Mesa/TCC 树、Xorg 根文件系统等没有成为仓库内可复现构建的一部分，导致 CI 只能跑启动冒烟，G1/G4/GATE64 仍靠本地脚本；换机器/换人很容易复现失败。
2. **兼容层还有“静默成功/假成功”的历史惯性。** 未知 syscall 返回 0 曾把 glibc 带进错误分支；现在已改 ENOSYS，但长尾 syscall、ioctl、32 位路径仍可能触发新的“看起来成功、实际上没做”。后续必须以真实程序退出/清理路径为验收，不只看首帧。
3. **调度与性能债开始直接顶到体验。** 桌面 ratio 97%、present 39%、空闲无 `hlt`，启动 `security`/`net` 存在非确定慢路径；在 TCG 下尚可忍，真机上会放大成“卡顿/掉帧/启动慢”。M2-09/M2-10 应在 A 主线卡住时优先插队。
4. **可靠性问题会被功能推进掩盖。** `OPEN-M2-08-01`（glxprobe 退出 vector=0 → Xorg 退出 PANIC-0D）和 `OPEN-M2-08-02`（偶发 ext2 块读失败导致 libc 映射失败）都不是“小瑕疵”，它们直接影响“程序正常退出”和“冷启动可重复”，在接 Steam 前必须处理或至少稳定复现。
5. **文档很多，但事实源分散。** README 仍写 v0.69.1、0.69.3 候选待真机；ROADMAP/EXEC_PLAN 的执行状态、OPEN_BUGS 的旧条目、NATIVE_TOOLCHAIN_ROADMAP 的完成项并存。工程上需要一条规则：每次收口只改一个“当前状态”入口，历史计划只做链接，不再复制状态。
6. **范围仍偏宽。** 32/64 双内核、ARM64 第二阶段、桌面自研、日志系统、原生工具链同时存在。主线没有跑偏，但资源被多条线切薄；在 CS 1.6/Steam 达成前，ARM64、蓝牙、NVMe、Secure Boot 应继续冻结。

## 5. 当前未闭环项（按阻塞程度排序）

| 优先级 | 项 | 为什么挡路 | 建议 |
|---|---|---|---|
| **P0** | `OPEN-M2-08-01`：X 客户端/GLX 退出 vector=0，Xorg 退出 PANIC-0D | 程序不能干净退出，Steam/xash3d 退出或崩溃恢复会踩 | 先定位 uthread/退出栈帧/GLX 资源清理；用 `glxprobe` 最少复现并入门禁 |
| **P0** | `OPEN-M2-08-02`：偶发 ext2 块读失败导致 `/bin/dash` 加载 libc 失败 | 冷启动不可重复，真机/CI 会随机红 | 抓失败时的 ATA/storage_hal 返回码与重试路径；若为驱动竞态先做错误上报和重试上限 |
| **P0** | 32 位运行时硬化（A3 长尾）与 `OPEN-M2-07-01` 正式收口 | Steam/steamcmd/CS 都是 32 位；i386 fork/exec/pipe2 不稳无法跑真实安装器/脚本 | 用 `forkprobe`/`forkexecprobe` 做连续门禁；确认嵌套 exec 退出无 PANIC；只补真实程序需要的 syscall |
| **P1** | `M5-00` steamcmd + 用户态 TLS/OpenSSL | 没有 Steam 库/游戏资源就无法验证 xash3d 真实数据路径 | A3 后立刻做；`steamcmd` 只作过渡取证，不计 M5；同时验证 32 位 `libstdc++`/glibc 版本 |
| **P1** | `M2-09`/`M2-10` 桌面与启动性能 | 体感差、启动慢，且 perf 数字已有基线可直接验收 | A 卡住 2 小时时插入，单项 ≤2 天；验收看静止 CPU% 和阶段周期，不看 TCG 帧率 |
| **P1** | Xorg/GLX 后 `xash3d` 实跑 | 这是“能玩 CS 1.6”的直接验收，不要等 Steam GUI | 资源可由 steamcmd 获取后先用 xash3d 跑通主菜单/开局/键鼠 |
| **P2** | M3-01 音频 / M3-02 网络收尾 | 不挡“能玩”，但挡“日常主力”和 Steam 语音/页面加载 | A5 后做；用户态 TLS 与证书先于 Steam 登录补 |
| **P2** | M5-01 Steam 客户端 GUI 依赖（GTK2/NSS/CEF 等） | 不在 CS 可玩关键路径，工作量不可控 | 单独立项评估，不提前空转；继续用 xash3d 验证游戏链路 |
| **P2** | 真机/KVM 基线与可复现 rootfs | 所有结论目前基于 QEMU TCG；换机器/换 CI 会暴露兼容问题 | 把 rootsrc/关键库纳入可复现构建或制品仓库，CI 逐步接 G1/GATE64 |
| **P3 冻结** | ARM64、蓝牙、NVMe、Secure Boot、Rust、浏览器完整实现 | 不服务当前主线 | 保持冻结，仅在主线被硬件真实阻塞时重新评估 |

## 6. 路线与时间预估（更新）

原先从 2026-12-15 起算的“CS 1.6 可玩约 4–5 周”，前提是 M2-07/M2-08 占一半以上时间。现在这两项已经提前打通，关键路径变为：

```text
A3 32 位运行时收口（含 OPEN-M2-07-01）与小门禁
  → M5-00 steamcmd 登录/拉 CS 1.6 资源（含 32 位 libstdc++/用户态 TLS）
    → xash3d 接 SDL/GL/Xorg 实跑 CS 1.6
      → 再评估 Steam 客户端 GUI（M5-01/M5-02）
```

- **QEMU 上跑通 CS 1.6（xash3d）**：乐观 2 周，现实 **3–4 周**；主要不确定性是 32 位运行时长尾、steamcmd 的 TLS/证书/动态库依赖，以及 xash3d 对 SDL/GLX 的边角需求。
- **Steam 客户端 GUI 登录并进 CS**：在 xash3d 通过后再加 **1.5–3 个月**，不确定性远高于游戏本身（CEF/GTK2/NSS/32 位运行库）。
- **可作为日常主力系统**：仍至少 **4–8 个月**，且必须先解决真机兼容、音频、包管理/更新回滚、电源和长期稳定性；没有真机 30 天长跑，不应对外称“主力系统”。

## 7. 接下来两周的执行建议

1. **第 1 周：把可靠性缺口钉死。** 复现并修 `OPEN-M2-08-01`、`OPEN-M2-08-02`；同时用 `forkprobe`/`forkexecprobe` 把 i386 fork/exec/pipe2 跑成连续门禁，正式更新 `OPEN-M2-07-01` 状态。
2. **第 1 周并行：准备 steamcmd 取证环境。** 在可复现 rootfs 里放齐 32 位 glibc、libstdc++、OpenSSL/CA、DNS/墙钟；先证明 `steamcmd +login` 能走通，不把它算成 M5。
3. **第 2 周：xash3d 真实游戏循环。** 用已拉取的 CS 1.6 资源在 Xorg/GLX 上跑主菜单、开局、键鼠、退出回桌面；任何退出崩溃都按 P0 处理。
4. **插入项：** 只有主线等构建/卡住超过 2 小时才做 M2-09（脏区/hlt）或 M2-10（启动慢路径），且单项 ≤2 天。
5. **工程护栏：** 把本次已跑通的 Xorg/GLX/steamcmd/xash3d 启动脚本和 rootfs 依赖做成仓库内可复现脚本；CI 先加“镜像可构建 + 启动冒烟 + 一个 Linux 探针”，再逐步扩到 G1/GATE64。

## 8. 最终评价

- **不是玩具**：引导、文件系统、网络、Linux 兼容、Xorg/GLX、自举编译器均有真实闭环，工程量远超普通“自制 OS demo”。
- **还不是产品**：稳定性、性能、硬件覆盖、打包更新和长期验证都还没到主力系统门槛。
- **最值得坚持的做法**：真实程序验收、失败留证据、拒绝绕过红线、按“解锁下一个真实程序”排优先级。
- **最需要改的做法**：把可复现构建/CI 门禁补齐，别让关键验证继续散落在本地缓存；同时收敛文档状态入口，避免路线图互相打架。

> 评估结束。建议下一次复盘节点：CS 1.6 在 xash3d 上首次完整开局并正常退出，或 steamcmd 首次拉取资源成功——以先到者为准。