---
title: "赫普OS 下一步路线与优先级（2026-12-17）"
status: historical
updated: 2026-12-17
owner: planning
superseded_by: ["ROADMAP.md"]
---
# 赫普OS 下一步路线与优先级（2026-12-17）

> 输入：`docs/status/SYSTEM_ASSESSMENT_2026-12-17.md`、`docs/planning/ROADMAP.md`、`docs/planning/EXEC_PLAN_2026-12-15.md`、`docs/status/OPEN_BUGS.md`。
> 目标不变：**先在 HepuOS 里跑通可玩的 CS 1.6（xash3d），再评估 Steam 客户端 GUI，最后才谈日常主力系统**。
> 原则：A 主线（真实游戏链路）永远优先；不绕过红线；每项必须有真实 QEMU 串口/截图证据。

> **2026-12-18 更新**：用户插单要求的“64 位内核网络协议栈补齐”已主体收口，见 `docs/status/NET64_STACK_2026-12-18.md` 与证据 `docs/status/evidence-net64-stack-2026-12-18/`。已完成 IPv4 全套 + IPv6 基本栈（ICMPv6/NDP/SLAAC/UDPv6/TCPv6）、双栈 socket64、DHCPv4、DNS(A)、HTTP/1.1（GET/POST/HEAD/302/chunked），真实 QEMU 回归 PASS；未收口项（DHCPv6/DAD/MLDv2/Redirect/TLS1.3/HTTPS POST 等）明确列为边界。**当前主线回 A4 `M5-00` steamcmd。**

## 1. 当前起点

已完成：
- P0-1 / OPEN-M2-08-02：ATA PIO 错误锁存修复，20/20 冷启动通过。
- M2-07 真 Xorg on fbdev（X11 客户端窗口动画/键鼠交互通过）。
- M2-08 GLX on Xorg（Mesa swrast，`glxgears` 34.6–37.8 FPS）。
- 64 位 glibc 运行时、32 位 IA32 动态 ELF、A3 的 i386 fork/exec/pipe2 兼容路径已提交。
- 原生工具链 P0–P3（TCC 自举、hbuild/hug、Gate G1–G3/G5）完成。
- OPS-1 CI headless QEMU 启动冒烟通过。
- M2-09 桌面性能核心机制（2026-12-17）：修掉锁屏/窗口动画锁存与无条件数据心跳，静态 ratio 97%→1%（299/300 帧跳帧）；拖动脏区路径 partial 29/29；光标快路径命中 22 帧。证据 `docs/status/evidence-m2-09-desktop-idle/`。边界：1080p/真机 CPU 基线待测，拖动帧面板全量重绘仍是大头。
- M2-10 启动慢路径核心收口（2026-12-17）：更正 `boot_mark` 阶段归因（net 段实际 24–27M，fs 段才占大头）；压 fs 段 2.49G→1.11G（-55%）、累计到 `app_framework` 4.57G→3.10G（-32%）；`regress64.sh` PASS。证据 `docs/status/evidence-m2-10-boot-phases/`。边界：残余最大热点是 hw_driver 段 1.33G（未拆）；1080p/KVM/真机未测。
- M2-10b 早期 fb 镜像降噪（2026-12-17）：拆 hw_driver 1.33G 发现大头是早期 fb 文本镜像逐字符画 LFB + 每 25 行整屏 3MB 像素拷贝；改里程碑白名单上屏 + 去掉整屏滚屏后累计 3.10G→0.66G（-79%，相比 M2-09 基线 -86%）；`regress64.sh` PASS。证据 `docs/status/evidence-m2-10b-earlyfb-mirror/`。边界：真机 UEFI 早期屏幕只显示里程碑行；1080p/KVM/真机未测。
- M2-10c 启动日志分级 + S4 自检门控（2026-12-17）：默认 quiet 只输出 `[BOOT]`/`[INIT] phase:`/`[OK]`/错误/回归标记，`hepu.verbose=1` 保留全量；`fs_s4_selftest()` 只在 `S4_SELFTEST=1` 回归构建运行；默认启动累计 657M→472.5M（-28%，另一次 quiet 实测 444.7M），`[S4]` 0 条，`regress64.sh` PASS。证据 `docs/status/evidence-m2-10c-quiet-boot/`。边界：残余 fs 222M/hw_driver 145M 未再拆；1080p/KVM/真机未测。
- M2-10d 启动拆点后低风险优化（2026-12-17）：APIC 校准窗口 10/30ms→5/10ms、启动两行标题改位图路径、字体读取改批量连续读（修 `ext2_64_read_contig` 分区偏移 + 支持多段连续块）、quiet 白名单补 `[APIC]`；默认启动累计 472.5M→三次 324.3/310.9/274.0M（中位 310.9M，-34.2%；比 M2-09 基线 -93%），`[S4]` 0 条，字体正常加载，`regress64.sh` PASS。证据 `docs/status/evidence-m2-10d-boot-deep/`。边界：残余 ext2_init ~60M/sys_service ~43M；5/10ms 校准真机未测；1080p/KVM 未测。性能债本轮收口，回主线。

当前真正挡路的三件事：
1. 退出/冷启动可靠性：`OPEN-M2-08-02`、`OPEN-M2-08-01`、`OPEN-M2-08-03` 已于 2026-12-17 关闭（P0-1 / P0-2 / P0-4 完成）。
2. 32 位运行时：`OPEN-M2-07-01` 已关闭（P0-3 完成：forkprobe/forkexecprobe 单启动 10 连 PASS，真实 i386 动态程序冒烟通过）；Steam/steamcmd/CS 都是 32 位。
3. 真实资源与游戏：还没有 `steamcmd` 拉取 CS 1.6 资源，也没有 xash3d 实跑证据——下一主线 **A4 `M5-00`**。

## 2. 执行路线（按顺序）

| 顺序 | 任务 | 产出 / 验收（DoD） | 预估 |
|---|---|---|---|
| **P0-1 ✅** | 修 `OPEN-M2-08-02` 偶发 ext2 块读失败 | 已关闭：ATA PIO 错误锁存修复（`ide_wait_idle` + SRST 重试）；自检 pass=1，20/20 冷启动 PASS（`docs/status/evidence-p0-1-ide-recovery/`） | 已完成 2026-12-17 |
| **P0-2 ✅** | 修 `OPEN-M2-08-01` Xorg/GLX 退出崩溃 | 已关闭（2026-12-17）：内核异常返回/诊断保护/exec 槽释放/waitpid(-1) 修复；QEMU 两轮共 10/10 轮 `glxprobe_rc=0 glxgears_rc=0`，无 vector=0/EXCEPTION/PANIC；探针 `LP_NUM_THREADS=0` + 跳过 Mesa `XCloseDisplay` bug（`_exit`）；证据 `docs/status/evidence-p0-2-glx-exit/`。边界：LP=1 worker 清理竞态记为 `OPEN-M2-08-03` | 已完成 2026-12-17 |
| **P0-3 ✅** | 32 位运行时正式收口（A3 长尾） | 已关闭（2026-12-17）：单次 QEMU 启动内 `forkprobe` / `forkexecprobe` 10/10 轮 rc=0（`FORKPROBE DONE` ×10、`FORKEXEC PASS` ×10），无 PANIC/vector；`udevadm --version/--help`、`systemd-hwdb --version` rc=0 无 ENOSYS；`OPEN-M2-07-01` 关闭；证据 `docs/status/evidence-p0-3-32bit-runtime/` | 已完成 2026-12-17 |
| **P0-4 ✅** | 修 `OPEN-M2-08-03` LP=1 worker 清理竞态 | 已关闭（2026-12-17）：内核恢复/切换线程前校验保存 RIP 页是否仍映射（`ut_rip_mapped`），失效线程摘除不再恢复；QEMU 4/4 轮 `LP_NUM_THREADS=1 glxprobe_lp1` rc=0，无异常终止/PANIC；证据 `docs/status/evidence-p04-uthread-unmapped/`。边界：FUTEX 真阻塞方案在 SMP2 Xorg 崩溃已回退；原 #PF 偶发、4 连未触发 | 已完成 2026-12-17 |
| **A4** | `M5-00` steamcmd 过渡取证 | 可复现 rootfs 放齐 32 位 glibc/libstdc++/OpenSSL/CA/DNS/墙钟；`steamcmd +login` 成功、`app_update 10` 完成，资源落盘并归档串口证据（**不算 M5**） | 3–5 天 |
| **A5** | `xash3d` 实跑 CS 1.6 | 32 位 xash3d 在 Xorg/GLX + fbdev 上进入主菜单、开局、键鼠可玩、正常退出回桌面；截图 + 串口日志归档 | 3–5 天 |
| **A6** | Steam 客户端 GUI 依赖专项 | `M5-01`：盘点并跑通 `steam.sh` 到登录界面所需的 32 位 GTK2/NSS/CEF/OpenSSL 等依赖；按缺口拆成独立子项，不一次性豪赌 | 1.5–3 个月 |
| **B1** | 主线卡住时的插入项 | `M2-09` 桌面脏区 + 空闲 `hlt`、`M2-10` 启动慢路径、`M2-10b` 早期 fb 镜像降噪、`M2-10c` 启动日志分级 + S4 门控与 `M2-10d` 拆点后低风险优化 **已完成（2026-12-17）**：静态 ratio 97%→1%；累计启动 4.57G→0.66G→0.47G→**0.31G**（-93%），证据 `PERF_M2_09_2026-12-17.md` / `PERF_M2_10B_2026-12-17.md` / `PERF_M2_10C_2026-12-17.md` / `PERF_M2_10D_2026-12-17.md`；1080p/真机待测。残余可选热点：ext2_init ~60M、sys_service ~43M | 性能债短线收益已收口，回主线 `M5-00`/`xash3d`；真机基线另排 |
| **C1** | 日常化（A5 后再启动） | M3-01 音频、M3-02 用户态 TLS/证书收尾、真机/KVM 基线、包管理/更新回滚、30 天 dogfood | A5 后 |

## 3. 并行工程护栏（不抢主线时间）

- **可复现 rootfs**：把 Xorg/Mesa/32 位运行库/`hepu-cc` 等镜像依赖从本地 `~/hepu-cache` 收敛为仓库内脚本或固定制品；至少让 `xash3d` 验收镜像可一键重建。
- **CI 第二阶段**：在现有启动冒烟基础上，先加“Linux 探针在 QEMU 内跑通”，再逐步接 `G1`/最小 Xorg 探针；不要求一次把 `GATE64` 全搬进 Actions。
- **文档单一状态入口**：ROADMAP 只保留当前队列；历史计划只链接，不再各自复制“最新状态”。

## 4. 里程碑与时间预估

按 2026-12-17 起算，单人有效开发：

- **12/20 前**：P0-1、P0-2 收口，冷启动与退出稳定。
- **12/24 前**：P0-3 32 位运行时收口，开始 `steamcmd` 取证。
- **12/31 前**：`steamcmd` 登录并拉下 CS 1.6 资源。
- **1/5 前**：`xash3d` 在 HepuOS 里跑通 CS 1.6（主菜单→开局→正常退出）。
- **之后 1.5–3 个月**：Steam 客户端 GUI 依赖（GTK2/NSS/CEF），再谈 M5-02 联机。
- **日常主力系统**：仍需 4–8 个月，必须先过真机、音频、包管理/更新、电源与 30 天长跑。

## 5. 改道判据

1. P0 可靠性项若 2 天无定位进展：保留证据，先切 A4 的 rootfs/依赖准备，不空转。
2. `steamcmd` 若卡在用户态 TLS/证书：先做最小 `curl`/OpenSSL 探针隔离，不改用宿主代跑。
3. `xash3d` 若卡在 GLX/SDL 边角：先最小化到 SDL/GL 测试程序定位，仍须在 HepuOS 内验收。
4. 任何“宿主跑 Steam、HepuOS 当客户端”的结果只作对照，不计入 M5。
5. ARM64、蓝牙、NVMe、Secure Boot、Rust、完整浏览器继续冻结，直到 A5 完成。