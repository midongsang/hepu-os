---
title: "P0 性能基线：开机、桌面应用冷启动与文件 I/O（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: 2620ae56
---
# P0 性能基线（2027-01-01）

> 范围：[PERF_SPRINT_PLAN_2027-01-01.md](../planning/PERF_SPRINT_PLAN_2027-01-01.md) 的 P0-1 初版基线。
> 环境：QEMU 6.2.0 TCG（无 `/dev/kvm`）、宿主 Linux、客机 SMP2 / 1024MB / 1024×768、`-nic none`；内核与用户态由干净 `git archive 2620ae56` 副本构建（`hepu-kernel64.bin` sha256 `b4230eb62709fa59d035d7316640e3084e6d2f5edbcb279ead032858ef79ea33`，1,067,128 B）。测试镜像副本 sha256 `fe2ff0d94606491e84394470a64705fdd85b38966415292099a494ad10668ba3`，仅在副本中注入 `/bin/perf_probe.elf` 与测试账户配置（`/account.conf`、`/system.conf lock=0`、`/lang.conf`）以跳过 OOBE/锁屏；生产镜像未改。
> 原始数据：`docs/status/evidence-perf-baseline-2027-01-01/`（5 轮 `raw_runs.json`、`summary.json`、每轮 `serial-desk.ts.log` / `serial-io.ts.log`）。

## 1. 口径与工具

- `tools/perf_baseline.py` 每轮启动两次 QEMU（`snapshot=on`，不改镜像）：一次桌面启动（测开机与 F12 Terminal / F11 Files / Ctrl+E Editor 冷启动），一次串口 shell 跑 `exec /bin/perf_probe.elf`（测文件 I/O、syscall、fork/wait、exec）。
- 桌面/应用时间是串口行到达的宿主单调时钟相对 QEMU 启动时间；`launch -> COMMIT first frame` 以 `[DESK-SHELL] launch pid=` 到 `[DESK-SHELL] COMMIT first frame` 计。探针内部使用客机 `CLOCK_MONOTONIC` 微秒，输出 `[PERFIO]` 行。
- 命令：`python3 tools/perf_baseline.py --img /tmp/hepu-perf.img --out docs/status/evidence-perf-baseline-2027-01-01 --runs 5`。构建探针/镜像：`bash tools/build_perf_probe.sh /tmp/hepu-perf-probe.elf`、`bash tools/build_perf_image.sh <base.img> /tmp/hepu-perf.img /tmp/hepu-perf-probe.elf`。
- 所有数字为 TCG 相对值，不代表 KVM/真机性能。串口行可能被 `[RESIDENT]` 等内核行插断，解析器只取完整的 `key=数字` 对；一次 1MB 迭代的 `open_us` 受插行影响已丢弃该字段。

## 2. 结果（5 轮中位）

### 2.1 开机

| 指标 | 中位 | 5 轮范围 | 极差/最小 |
|---|---:|---:|---:|
| QEMU 启动 → `[UDESK] main loop alive, input active` | **2527.8 ms** | 2331.2–2620.6 ms | 12.4% |
| `[BOOT]` 分阶段周期增量合计（7 项） | 545.6M cycles | — | — |

| 阶段（marker 间增量） | 中位 cycles |
|---|---:|
| `cores` | 69.95M |
| `hw_driver` | 20.38M |
| `security` | 102.22M |
| `fs` | 37.26M |
| `net`（marker 位置包含 graphics/fonts 初始化 + 网络初始化） | **239.33M** |
| `sys_service` | 8.35M |
| `app_framework` | 68.16M |

- 最大阶段是 `net` marker 区间（239M，约 44%），串口可见其中包含 ext2/early save、GFX 初始化、DejaVu/CJK 字体加载和网络初始化；下一轮需在该区间内补细分拆点，当前不能把 239M 全算给网络。

### 2.2 桌面应用冷启动（launch → 第一帧 COMMIT）

| 应用（启动键） | 中位 | 5 轮范围 | 极差/最小 |
|---|---:|---:|---:|
| Terminal（F12） | **1061.8 ms** | 1004.7–1182.4 ms | 17.7% |
| Files（F11） | **1202.5 ms** | 1186.0–1344.2 ms | 13.3% |
| Editor（Ctrl+E） | **1039.0 ms** | 935.3–1207.2 ms | 29.1% |

Terminal 冷启动分段（5 轮中位，相对 `launch pid`）：

| 节点 | 相对 launch 时间 | 说明 |
|---|---:|---|
| `[TERM-GUI] start` | 71 ms | fork/exec + ELF 加载到用户入口 |
| DejaVu 字体加载完成 | 92 ms | 小字体约 21 ms |
| `HepuCJK.ttf` 加载完成 | **511 ms** | **CJK 字体解析中位 439 ms（286–515 ms），占冷启动约 41%** |
| `[TERM-GUI] READY` | 708 ms | 连接桌面/SHM/OpenMono 字体/启动 shell |
| `[DESK-SHELL] COMMIT first frame` | 1062 ms | READY 后到首帧还有约 354 ms（桌面合成/阴影/毛玻璃/首帧提交） |

### 2.3 文件 I/O、syscall 与进程创建（`/bin/perf_probe.elf`，5 轮中位）

| 用例 | 中位 | 说明 |
|---|---:|---|
| 4KB 创建/打开 | 8 ms | 探针 `open_us` |
| 4KB 写 | 6 ms | 单次 `write` |
| 4KB `SYS_FSYNC` | 0 ms | 多数迭代 0–1 ms（探针毫秒分辨率） |
| 4KB 重开 + 读 | 2 ms + 3 ms | — |
| 1MB 写（16×64KB） | **463 ms** | 顺序写 + fsync 0 ms |
| 1MB 读（16×64KB） | **233 ms** | — |
| 100 文件各自创建+写 4KB+关闭 | **2179 ms** | 约 21.8 ms/文件 |
| 100 文件删除 | **660 ms** | 约 6.6 ms/文件 |
| `getpid` ×1000 | 8 ms | 约 8 µs/次 |
| `open+read16+close /bin/hello.elf` ×200 | 888 ms | 约 4.44 ms/次 |
| `fork+waitpid` ×20 | 565 ms | 约 28.3 ms/次 |
| `fork+exec /bin/hello.elf+waitpid` ×8 | 493 ms | 约 61.6 ms/次 |

## 3. 稳定性门禁与边界

- 5 轮极差/最小：开机 12.4%，Terminal 17.7%，Files 13.3%，Editor 29.1%，files100 25.1%；仅 `forkwait`（9.3%）与 `exec_hello`（9.9%）在 10% 内。**未满足计划里“≤10% 才作为有效基线”的全项门禁**，本报告定位为**初版基线（TCG 噪声偏大）**：小于约 25% 的墙钟差异不应直接判定优化有效，优化验收需 5 轮同环境复测并看中位与范围。
- `fsync_us=0` 可能是探针毫秒分辨率下的极快返回，也可能是当前写路径已同步或缓存行为；本轮不据此推断 fsync 语义，后续 I/O 优化前需先核实 `SYS_FSYNC` 与 ext2 写回/刷盘路径。
- 桌面应用只覆盖 Terminal/Files/Editor 三个有快捷键的入口，未覆盖 Settings/Tasks 冷启动；默认桌面含周期性 `logd` worker（每 600 tick 拉起一次 `logd.elf`，串口可见），可能贡献部分波动，本轮未隔离。
- 测试镜像为跳过 OOBE/锁屏的基线配置，不代表首次开机向导与锁屏场景耗时。

## 4. 瓶颈排名与下一步 P1 选择

按“体感收益 × 当前证据”排序：

1. **应用冷启动（P1-2 提前到 P1 首位）**：1.0–1.2 s，其中 `HepuCJK.ttf` 解析中位 439 ms，直接压掉它可望把 Terminal 冷启动打到约 700 ms 以内；需检查 `user/libhepuui` 字体解析/缓存路径（每个应用进程重复解析同一 TTF），并复测 `gate64 desktop` 截图/交互。次热点是 READY→COMMIT 约 354 ms 的桌面合成/阴影/毛玻璃路径，归 P1-1 一起拆。
2. **桌面首帧/交互渲染（P1-1）**：`READY` 到 `COMMIT` 约 354 ms，加上桌面初始 `soft shadow/glass` 槽位生成（串口每槽调用可见），与壁纸/毛玻璃缓存、脏区边带一起按基线优化；保持静止跳帧不回退。
3. **开机 `net` 区间（P1-4）**：239M cycles（44%），先在 ext2/early save、GFX 字体、GFX 初始化、网络之间补细分拆点，再决定压字体缓存还是延迟初始化；目标开机中位下降 ≥15%。
4. **文件 I/O（P1-3）**：100 文件 2.18 s、1MB 写 463 ms；后续看多扇区 PIO/写回批量/目录缓存，验收看 files100 与 1MB 写读中位，并保持 fsck/元数据守卫通过。

下一步：先做 P1-2 `HepuCJK.ttf` 单次解析/进程间共享或内置预解析缓存的最小验证，再跑同脚本 5 轮对照；若 2 天内无稳定收益则回退并登记 `OPEN_BUGS.md`。
