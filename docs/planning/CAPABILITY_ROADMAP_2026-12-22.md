---
title: 外部能力提案核验与能力补齐路线（2026-12-22）
status: active
updated: 2026-12-25
owner: planning
---

# 外部能力提案核验与能力补齐路线（2026-12-22）

> 对象：另一 AI 提交的《赫普OS-能力补齐提案》（其自述基线 `5ba4f99`）。本轮按当前 HEAD `a071fe9` 的源码、状态文档和实测产物逐项核验，再给出赫普OS 自己的路线与优先级。
> 原则：不照搬提案的 A/B/C 顺序；只把“源码存在 + 编入构建 + 调用链可达 + 运行证据”四层都成立的条目算已有能力。不把静态重编等个案绕行算作平台能力，也不把 QEMU TCG 相对数据当真实硬件性能。

## 1. 先给结论

提案的大方向——“先让未经修改的发行版二进制跑起来”——值得保留；但它的大部分基线判断已经过期或误判，**它建议最先做的三件事里有两件不该按原方案做**：

1. **“GLIBC 版本符号缺节点，补空节点半天”不成立。** 镜像内的 32 位 glibc 已定义 `GLIBC_2.0` 到 `GLIBC_2.35` 共 48 个版本；Debian 预编译 `sopwith` 与重编 `libSDL-1.2.so.0` 的需求是它的子集，差集为空。失败日志里 ld.so 把 `GLIBC_2.x` 的提供方记到了 `libSDL-1.2.so.0`，而二进制自身的 `.gnu.version_r` 写的是 `File: libc.so.6`。真正问题在动态加载/版本归属或映射环节（`OPEN-M2-05b-01` 仍未关闭），不是往 libc 里补空版本节点。
2. **“futex 和 clone/thread 未实现，是线程的门”不准确。** 32 位 `int 0x80` 的 futex 已有按线程阻塞、32 位 timespec 超时转换和 wake；i386 `clone(120)` 已区分 `CLONE_THREAD`、`CLONE_SETTLS`、`CLONE_CHILD_CLEARTID`；64 位 `uthread64.c` 已有多线程创建/切换/退出，64 位 `pthread_test` 已在 QEMU 跑过 `RESULT: PASS`。真缺口是 **64 位 futex 仍走进程级标志、超时被忽略、没有按线程阻塞**，以及 **同一进程的线程都在同一颗核上协作调度**，不是从零实现线程。
3. **“8bpp 是第三优先”应降级。** `/dev/fb0` 的运行时改模式 `gfx64_fb_mode_set()` 明确只接受 `bpp == 32`，`fbmodes` 对 8bpp 返回 `EINVAL(-22)`，不是“接收后画错”；同时 SDL 1.2 的 bpp 降级 + shadow surface 补丁已经落地，`sdl8bpp` 与 `sopwith`/`graywin` 已有出画证据。只有直接写 `/dev/fb0` 的 8bpp 程序仍会撞墙，不必进近期的前三项。
4. **其余多项被源码/证据直接推翻或收窄：**
   - 音频不是“从 0 到 1”：`ac9764.c` 已编入 64 位内核，有 AC97 检测/初始化、混音器和一次性的 `ac97_pcm_play()` BDL 启动代码，`audio` 服务在有设备时会转 healthy；缺的是 `/dev/dsp`/OSS 设备层、连续 PCM 流、播放验收和 SDL 音频接入。
   - evdev 不是“没有 `/dev/input/*`”：`event0`/`event1`/`mice`/`mouse0` 已存在，支持 i386 16 字节 / x86_64 24 字节 `input_event` 和 `EVIOCG*`，Xorg + libX11 真实客户端键鼠链路已通过；残留是 `EVIOCGRAB` 假成功、无真正独占（`OPEN-IN-01`），以及手柄/热插拔等扩展。
   - 文件 mmap 不是“零”：`sys_mmap` 已有文件 fd 映射分支，glibc `ld.so` 正是靠它加载 `.so`；`/dev/fb0` 的 `MAP_SHARED` 也有物理帧缓冲特判。缺的是文件页缓存与 `MAP_SHARED` 写回/跨进程一致性、`msync`，以及当前“整文件预分配 + 拷入私有页”导致的 1GB 游戏 OOM。
   - hpkg 不是“桩 + 6 处 TODO”：`tools/hug/hug.c` 已实现 HUG2 校验、install/list/info/remove/doctor、staging 原子替换和 registry，QEMU I1 日志有安装、运行、重装、删除和 doctor 通过；缺的是 I2 桌面注册、HUG3 多文件、`.deb` 导入、远端源/依赖/签名等扩展。
   - virtio-gpu 不是“没有源码”：旧 32 位树有 `kernel/gfx/gfx_virtio.c`，但 64 位 Makefile 明确把 `kernel/gfx/*` 列为禁止编入的 32 位图形实现，当前 64 位主线没有 virtio-gpu/DRM 后端。可参考旧实现，但适配与验证仍是实打实的大工程。
   - TSC 不是“还没做”：`apic64.c` 已标定 `g_tsc_per_ms` 并用 `rdtsc` 作为时间源兜底；缺的是**用户态时钟仍只有 1ms 粒度**（`clock_gettime(MONOTONIC)` 的 nsec 是 1ms 的整数倍、`clock_getres` 固定 1ms）以及**用户态大页/THP 仍缺**（2MB 大页只用于内核启动恒等映射和少数 BAR 映射）。
   - 多核不是“没有 IPI/TLB shootdown”：P2 已实测同步 shootdown 从 259,475 降到 386（-99.85%），IPI ACK 259,478→389；真正的问题是全局就绪队列/`sched_lock`、fork 子进程固定父核，以及同 owner 用户线程只在单核协作轮转——vCPU0 占 88–97%，vCPU1 仅 2–3%。这是后文 C2 的大项，不是提案里“加 per-CPU 队列 + IPI”的小改。

## 2. 逐项核验矩阵

| 提案项 | 提案说法 | 本轮核实（源码 / 证据） | 判定与处置 |
|---|---|---|---|
| 1. libc 版本符号 | 缺版本节点，补空节点，半天 | `i386root/lib/i386-linux-gnu/libc.so.6` 定义 48 个 `GLIBC_2.x`（含 2.34/2.35）；Debian `sopwith` 的 `.gnu.version_r` 只列 `libc.so.6` 的 2.0–2.28，重编 `libSDL` 也均能在 libc 找到；两者需求差集为空。失败日志第 620 行起报 `/lib/i386-linux-gnu/libSDL-1.2.so.0: version GLIBC_2.1 not found (required by /bin/m1_sdlinput.elf)`（[Sopwith 证据](../status/evidence-m2-05b-sopwith/README.md)） | **驳回“补空版本节点”**。保留为限时根因调查 C5；不改 libc 版本表，不在应用侧绕过 |
| 2. futex | 未实现，是线程的门，一周 | 64 位 `syscall64_full.c` 的 `sys_futex` 已剥 private/realtime 标志并支持 WAIT/WAIT_BITSET/WAKE/WAKE_BITSET，但 `cur timeout` 被忽略，调用 `hepu_futex_wait()` 只置整个 `user_procs[idx].blocked=1`，全仓未发现调度路径消费该标志；32 位 `int80_32.c` case 240 走 `uthread_futex_wait_current32`，有按线程等待和超时；现有 64 位 `pthread_test`（4 线程×2000 次）曾 PASS，但靠小规模/重试掩盖了阻塞语义 | **部分成立/大部分过期**：不重写 futex；列 C1 做 64 位按线程等待、超时、WAKE_BITSET/clear_tid 对齐；REQUEUE/robust 按应用需求再加 |
| 3. clone / 线程 | 未实现 clone/thread | `int80_32.c` case 120 已处理 `CLONE_THREAD`/`CLONE_SETTLS`/`CLONE_CHILD_CLEARTID` 及 fork 类 clone；`uthread64.c` 有 64 位线程创建/绑定/退出，Xorg 64 位 main/input 线程及 X11 键鼠已通过（[Xorg 证据](../status/evidence-m2-07-xorg/README.md)）。上限 `MAX_UTHREADS=64`、`MAX_USER_PROCS=8`，同 owner 线程只在单核轮转 | **已有基础**；剩余是 64 位 futex 语义与跨核并行（C1/C2），不是“从零写 clone” |
| 4. 文件 mmap / MAP_SHARED | 零实现 | `fs_mm_sys.c:sys_mmap` 对非匿名 fd 逐页从 ext2 读入并建 PTE（`ld.so` 依赖该路径），`/dev/fb0` 有 LFB 特判；`sysv_shm.c` 另有 SysV SHM。未发现文件页缓存、共享写回、`msync`；每个文件映射预分配并 charge 全部页，文件页是私有副本 | **读映射已有，共享写语义真缺**；并入 P3-3 后的 C4，同时处理 1GB OOM |
| 5. 8bpp / 调色板 | 不确定是拒绝还是错误；建议前三项补 8bpp | `gfx64_fb_mode_set()` 第一行 `if (bpp != 32 || gfx_bpp != 32) return -1`，`fbmodes` 记录 8bpp/16bpp 请求 `EINVAL(-22)`；`FBIOPUTCMAP` 直接返回 0（无调色板 LUT）。SDL 1.2 已有 bpp 降级 + shadow surface，[M2-05 证据](../status/evidence-m2-05-gameprobe/README.md) 有 8bpp 影射面出画 | **明确拒绝，非画错**；现有 SDL 1.2 游戏已绕开。内核 8bpp 降为条件项，非近期 |
| 6. 音频 | kernel 零驱动，从 0 到 1 | `ac9764.c` 已编译：PCI AC97 检测、混音器、`ac97_pcm_play` 单次 BDL DMA 启动、`ac97_pcm_wait`；`hsservices.c` 有 `hs_audio_play_tone()`；有设备时 service 转 healthy（[音频证据](../status/evidence-open06-audio-2026-12-05/README.md) 明确“无流/无 DMA 验收/无输出验收”）。全仓未发现 `/dev/dsp`、`SNDCTL_DSP_*` 或 OSS 设备节点 | **控制器骨架已有、用户态 OSS 真缺**；列 C3 做 `/dev/dsp`、PCM 流、IRQ/环形缓冲、tone 与 SDL 验收；不先做 ALSA |
| 7. evdev | 未见到 `/dev/input/*` | `input_dev64.c` 已编译，提供 `event0`(键盘)/`event1`(鼠标)/`mice`/`mouse0`，按进程位数打包 16/24 字节 `input_event`，支持 `EVIOCGNAME/PHYS/UNIQ/ID/VERSION/BIT/KEY/PROP/LED/REP/SW`、`O_NONBLOCK` 返回 `EAGAIN`；[M2-04 证据](../status/evidence-m2-04-input/README.md) PASS，Xorg+libX11 键鼠 PASS。`EVIOCGRAB` 分支只 `return 0`，无独占（`OPEN-IN-01`） | **节点/基本语义已有**；只做独占与可选手柄/热插拔，列 C6 |
| 8. 全屏 / RandR | 没有 randr 与模式切换 | fbdev 侧 `FBIOPUT_VSCREENINFO` 已接 `gfx64_fb_mode_set()`，640×480 全屏与退出恢复有 [M2-03 证据](../status/evidence-m2-03-mode/README.md)；Xorg 日志已初始化 RANDR 扩展，但仓库未见 X11 RandR 客户端切换模式/多显示器的真实验收；`OPEN-FB-01` 真机无 dispi 时仍无黑边兜底 | **拆开看**：fbdev 全屏已有，X11 RandR 未验收；列 C6 做客户端级验收与缺口修复 |
| 9. `/proc` `/sys` | 最小、字段不清 | `proc64.c` 仅 5 个只读文件：`cpuinfo`（固定单 CPU）、`self/maps`（固定 3 行合成文本，不是真实 VMA 枚举）、`self/stat`、`uptime`、`self/cmdline`；`self/exe` 走 readlink；无 `meminfo`、`self/status`、`/proc/<pid>/`、无 sysfs 树（仅 `/sys/class/graphics/fb0` readlink 特判） | **方向成立**；列 C6 做最小真实实现，优先级中等，按目标程序需求推进 |
| 10. virtio-gpu | 0 源码、未实现 | 旧 32 位树有 `kernel/gfx/gfx_virtio.c`；64 位 `Makefile` 用 `GFX32_IN_64` 明确禁止把 `kernel/gfx/*` 编入 64 位构建，64 位图形只有 `gfx64.c`/`desktop64.c`/共享算法；无 64 位 DRM/KMS/GEM | **源码存在但未接线**；放原路线 P4，先做 C2 多核与 P3 基线再评估，别把 2D 显示当 3D 加速 |
| 11. 大页 / TSC / ns 计时 | 零，需要补 | `apic64.c` 有 `g_tsc_per_ms` 标定和 `rdtsc64()`，`pit64_get_ticks()` 已用它兜底；`clock_gettime(MONOTONIC)` 仍按 1ms tick 输出、`clock_getres` 固定 1ms、`clock_nanosleep` 向上取整到 ms；2MB 大页只用于内核低端恒等映射/BAR 映射，用户态仍是 4KB 页，无 THP/hugetlb | **半真**：TSC 已有；**用户可见 ns 时钟与用户大页真缺**，作为 P3/C2 后的性能项，不再新建 TSC 校准 |
| 12. SMP / 调度 | 全局队列+大锁概率高，无 IPI/未做 shootdown | 全局 `ready_queue` + `sched_lock` 存在；IPI 与同步 TLB shootdown 已存在，P2 私有 PML4 快速路径把 shootdown/ACK 降 99.85%；但 fork 子进程 `parent_pid>0` 固定父核，同 owner `uthread` 在同一核协作，Xorg/Xash 都在 CPU0；P2 数据 vCPU0 88–97%、vCPU1 2–3%（[P2 状态](../status/P2_MULTICORE_PERF_2026-12-22.md)） | **提案的 IPI/TLB 判断过期，单核瓶颈判断准确**；列 C2 做跨核用户线程/进程并行与大锁审计，列为高杠杆 P1 |
| 13. hpkg | 桩 + 6 处 TODO | `tools/hug/hug.c`（1450 行）实现 HUG2 校验/打包/install/list/info/remove/doctor、staging 原子改目录、registry，remove 默认保留 `/cfg`；QEMU I1 日志有实际安装/运行/重装/删除/doctor（[G0/I1 状态](../status/G0_I1_XASH_SESSION_HEPKG_2026-12-21.md)）；I2 桌面注册、HUG3、`.deb`、远端源/签名未做 | **已非桩**；仅扩展项（I2/I3 等）放低优先，按实际软件安装需求推进 |
| 14. 工程障碍 | watchdog 10s、ai.c 桩、ktest 少、argv 等 | watchdog 已是 `run > 300000`（约 300s，`user_process.c`）；`kernel/sched/ai.c` 不在 64 位 Makefile（只编 `sched/services.c`）；64 位 `ktest` 确实只注册 syscall/fs/time/net64 4 套；`HEPU_EXEC_MAX_ARGC=16` 仍真实（Xorg 启动曾触发）；getdents 游标已在 `fs_dir_sys.c` 走 `vfs64_iterate_from`，提案“5 处未改”过期；`fork_child/kbeat` 残留和 host tests 3 项失败仍在；另有新发现测试盘 `hepu-g2.img` 根分区 ext2 元数据既有损坏（[P3-0 证据](../status/evidence-p3-2026-12-22/rootfs_e2fsck_summary.txt)，已由 F0 修复，见 [F0 状态](../status/F0_CLEAN_BASELINE_2026-12-22.md)） | 只保留真实项：干净测试盘、argv、槽残留、64 位单测覆盖；watchdog/ai.c/5 处 getdents 不再当阻塞项 |

## 3. 自己的路线与优先级

不推翻正在执行的 P3：**P3-1/P3-2 先做完，用 P3-0 的帧计时把“CSS/Xash 单核软件渲染”的收益量出来**；之后才进入能力补齐主线。与旧 P3 的衔接有两处明确调整：

- **P3-4 展开为 C2**：原 P3-4 写“若仍是纯 CPU0 软件渲染，则不先大改调度器，转 P4 GPU”。这一判断在 P3-0 后需要修正：CPU0 占 88–97%，而 vCPU1 闲置；GPU 路线在 QEMU TCG 下收益也受限。先花 1 天做 C2 spike（两个自旋用户线程能否真正分跑两核），用实测决定是否投入 5–10 天做跨核并行；spike 失败或收益不足则回原 P3-4 的 P4 GPU 路线。
- **P3-3 并入 C4**：P3-0 显示当前 `gameplay` 帧间隔 p50 约 4.66 s、其中 `swap_ms` 占 96.5–96.9%，缺页（约 9.3 万/400 s）和上下文切换（约 5 千）不是帧间隔首要瓶颈。P3-3 的 VMA/页缓存采样和优化与 C4 的文件映射共享语义一起做，排在 C2 之后；它主要改善加载阶段（`map_load` 316 s 量级）和 1GB OOM，而不是直接缩短 swap。若 P3-2 发现加载/缺页成为相对主项，则把 C4 提前。

P4（GPU/显存）保持后置。

### 3.1 执行顺序（从当前 HEAD 起）

| 顺序 | 编号 | 优先级 | 任务 | 做法与范围 | 验收（DoD） | 粗估 |
|---|---|---|---|---|---|---|
| 0 | F0 ✅ | **P0（测试基座）** | 干净基线镜像 | 从干净 rootfs 重建测试盘或先修 `hepu-g2.img` 根分区 ext2；注入探针前做 fresh extract，不复用旧 `/tmp/hepu_rootfs.ext2` | `e2fsck -fn` 根分区无错误；同一镜像连续两轮 SMP2 门禁不出现探针覆盖/`invalid ELF header`；**2026-12-22 已完成，见 [F0 状态](../status/F0_CLEAN_BASELINE_2026-12-22.md)** | 0.5 天 |
| 1 | P3-1 ✅ | **P0** | 可观测噪声清理 | 按 [P3 计划](P3_PERF_BASELINE_PLAN_2026-12-22.md) 清 Xorg dbus 噪声、`residentd tick` 刷屏、logd 重复行 | 串口行数下降、门禁 `serial_hygiene` 0、关键检查点保留；**2026-12-22 已完成：两轮 SMP2 PASS，串口行数 1515/1481→932/929，tick 300/276→21/20，dbus 24/20→0，logd exec 行 4+4→0；见 [P3-1 状态](../status/P3_1_NOISE_CLEANUP_2026-12-22.md)** | 0.5 天 |
| 2 | P3-2 | **P0** | 渲染路径 A/B | 用 P3-0 的 `gameplay` 帧间隔/`swap_ms` p50/p95 做 `LP_NUM_THREADS=1/2/default`、`ShadowFB`、1024×768 vs 640×480；每项至少 2 轮、可回滚 | 有前后帧间隔/swap p50/p95/阶段耗时/门禁结果；无收益也记录并回退 | LP 线程 A/B 已完成（LP_NUM_THREADS=2 采用）；`ShadowFB=false`/`640×480` 补测 2026-12-25 因宿主 CPU 争用未取得数据，待重跑（见 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) 第 4 节） | 1 天 |
| 3 | C1 ✅ | **P0** | 64 位 futex 按线程阻塞 | 把 64 位 `sys_futex` 从进程级 `blocked` 改为 `uthread_futex_wait_current64`：按线程 UT_BLOCKED、真实让出、`FUTEX_WAIT_BITSET` 超时、`clear_tid`/`WAKE_BITSET` wake；保留 32 位实现；新增 64 位 `futex_stress`（4 线程×100k 互斥累计、condvar、timeout）；顺带修 `CLONE_CHILD_CLEARTID` 清零覆盖 `pd->tid` 导致 join 提前返回 | 64 位压测计数精确=400000；超时返回 `ETIMEDOUT`；等待线程不阻塞兄弟线程；SMP1/SMP2 及 G3 门禁 PASS；**2026-12-23 已完成，见 [C1 状态](../status/C1_FUTEX_BLOCK_2026-12-23.md)** | 0.5–1 天 |
| 4 | C2 ✅ | **P1（性能杠杆最高，分阶段）** | 多核用户态并行（展开并取代 P3-4） | spike 两自旋线程分跑两核 2.26x；随后完成 TLB shootdown、`g_ut_lock` 拆细、跨核 fork/wait4、compat32 远程执行、BSP runner，并修复 `OPEN-C2-05/06/07/08/09/10`；最终内核 `4011d17f...` 的 SMP2 G3 `lp2_fix24/25/26` 连续三轮完整 PASS（422.5/410.2/413.5s，ctx_sw≈6.2–6.6 万，map_load≈279–291s，0 PANIC/0 STACK SMASH），见 [C2 G3/A-B 状态](../status/C2_G3_SMP2_AB_2026-12-24.md)、证据 `evidence-c2-open-c2-10-2026-12-24/fix24-g3-pass/`、`fix25-g3-pass/`、`fix26-g3-pass/` | 验收：`LP_NUM_THREADS=2` 相对 1 的 gameplay swap p50/p95 在至少 2 轮下降（LP2 2275/2312ms vs LP1 4311/4978ms），SMP2 G3 连续 3 轮 PASS，SMP1 shell/desktop 无回归；保留边界 `OPEN-EXEC-02`/`OPEN-SMP4-01`/`OPEN-UT-BLOCK-01`/`OPEN-FUTEX-01/02` 不阻塞 C5。 | 完成（2026-12-24） |
| 5 | C3 ✅ | **P1** | `/dev/dsp` OSS 与 AC97 流式播放 | 在现有 AC97 初始化/DMA 基础上加 `/dev/dsp` 节点、环形缓冲与播放队列、必要 OSS ioctl（`SETFMTS`/`SETCHANNELS`/`SPEED`/`SETFRAGMENT`/`GETOSPACE`/`SYNC`/`RESET`）、完成中断/定时推进；接 SDL 1.2 音频 | `tone_probe`（440Hz 1s）通过；`SDL_AUDIODRIVER=dsp` 能打开并播放；QEMU 音频抓取非静音；无 AC97 时返回设备不存在而非假成功 | 1–2 天（2026-12-24 内核 `/dev/dsp`、AC97 流式播放、SDL1.2/SDL2 `dsp` 探针均通过，见 [C3 状态](../status/C3_AUDIO_OSS_2026-12-24.md)；系统镜像根 fs 的 SDL1.2 库切换为 OSS-enabled 构建登记 `OPEN-C3-01`） |
| 6 | C4 ✅ | **P1** | 文件 mmap 共享语义 + 页缓存 + P3-3 | 在文件映射中区分 `MAP_PRIVATE`/`MAP_SHARED`，共享文件页缓存，支持写回、`msync`、跨进程一致；按 fault 加载而非整文件预分配，同时做 VMA 查表/页缓存热点采样（P3-3） | 两进程 `MAP_SHARED` 写同文件互见，`munmap`/`msync` 后文件内容保留；1GB 游戏加载 OOM 明显缓解；`ld.so` 私有 `.so` 映射与 G3 门禁不回归 | 3–5 天（2026-12-24 T0–T8 懒映射/共享/写回/fork 一致均 PASS、240MB 懒映射与累计 1.2GB map/unmap PASS；单次 1GB mmap 受 VA 窗口限制登记 `OPEN-C4-01`，其余边界 `OPEN-C4-02`~`06`；最终内核 SMP2 G3 PASS 442.1s，见 [C4 状态](../status/C4_MMAP_PAGECACHE_2026-12-24.md)） |
| 7 | C5 ✅ | **P1/P2** | 32 位未修改动态 ELF 版本归属 | 原版 Debian `sopwith` 在 Debian glibc 2.36 与旧 Ubuntu glibc 2.35 rootfs 上无 `GLIBC_2.x not found`；`readelf -V` 核对 executable verneed 仅 libc、libSDL 独立带 `SDL_1.2` verdef 与 libc/libm verneed，未改 libc 版本表；修复 `FBIOPUT_VSCREENINFO` 被 no-op 拦截导致的 8bpp 写 32bpp 近黑画面 | 原版 `sopwith` 不重编完成 640x400 标题、对局、键盘移动得分 100、退出 `code 0`；`glibchello`、Xorg/XTEST 回归通过；`OPEN-M2-05b-01` 关闭 | 完成（2026-12-25，见 [C5 状态](../status/C5_VERNEED_FBDEV_2026-12-25.md)、`docs/status/evidence-c5-verneed-2026-12-25/`；保留边界：pre-desktop serial shell 退出后无合成器重绘、本轮未重跑完整 SMP2 G3） |
| 8 | C6 ✅ | **P2** | 桌面/系统接口小项 | 最小真实 `/proc/self/maps`（基于 VMA）、`/proc/meminfo`、`/proc/self/status`；最小 `/sys/class/input/*` 节点与只读属性；X11 RandR 客户端查询/切模式/恢复实测；`EVIOCGRAB` 真独占（第二个读者返回 `EBUSY`） | 各探针有 QEMU 证据；X11 客户端能查询当前模式并切 640×480 后恢复 1024×768；独占后第二打开失败；门禁 0 回归 | **完成（2026-12-25）**：定向探针全 PASS；最终 64 位内核 `c254e4f0...` 完整 `tools/gate.sh` 为 `GATE: PASS`（32 位 kunit 连续 3 次、64 位 shell UP/SMP2 + desktop SMP2、布局审计 `cells=876`）；`OPEN-C2-11`、`OPEN-FS32-SYNC-01`、`OPEN-IDE-FLUSH-BUSY-01` 关闭，边界 `OPEN-C6-01/02` 保留。见 [C6 状态](../status/C6_SYSTEM_IFACES_2026-12-25.md)、`docs/status/evidence-c6-system-2026-12-25/` |
| 9 | P4（P4-A ✅；P4-B/C 评估完成，暂不实现） | **P3（条件触发）** | GPU/DRM/显存 | 先用 C2/KVM 之后的数据判断 CPU0 软件渲染是否仍是主瓶颈；再评估把旧 `gfx_virtio.c` 参考移植为 64 位 gfx64 后端或走 DRM/KMS + GEM；2D 显示与 virgl/3D 分开验收 | 有帧间隔/CPU 占用/显存回收的前后证据；失败可回退；不把 2D 出画冒充 3D 加速 | **评估完成（2026-12-25），暂不实现**：当前 QEMU 6.2 TCG 无 KVM/宿主 GPU/virgl，`swap_ms` 占帧间隔 96.5–96.9%；旧 32 位 `gfx_virtio.c` 在 `virtio-gpu-pci`/`-vga virtio` 均队列初始化失败回退 VBE。**P4-A 已完成（2026-12-25）**：`gfx64` 后台缓冲按模式精确分配，旧缓冲 1 s 宽限期后由 present/reserve 释放；RandR 1024×768↔640×480 实测 768→300→768 页并回收旧 768 页（`RESULT PASS`），`gate64.sh` 第 3 轮 `GATE64: PASS`（前两轮 UP `m1_smp_spin_multi` 既有偶发失败，已登记 `OPEN-UP-UTHREAD-01`，旧内核对照同样复现，非 P4-A 回归），见 [P4-A 状态](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)、证据 `docs/status/evidence-p4a-backbuffer-2026-12-25/`；边界 `OPEN-P4A-01`。P4-B/C 仍条件触发（KVM/真机或带 virgl 环境）。见 [P4 评估](P4_GPU_DRM_EVAL_2026-12-25.md)、证据 `docs/status/evidence-p4-gpu-eval-2026-12-25/` |
| 10 | 扩展项 | **P3** | hepkg I2/I3、8bpp、ktest/host tests | 桌面注册/启动、HUG3、sha256、`.deb`、远端源与签名按实际安装需求排；内核 8bpp 等直接 fbdev 8bpp 目标出现再做；补 64 位 KUnit 覆盖、修 host tests 3 项、清理 `fork_child/kbeat` 槽、扩 argv 上限 | 按各自需求有明确探针；不空转 | 按需 |

### 3.2 为什么这样排

1. **F0 先修测试基座**：P3-0 已经证明原始 `hepu-g2.img` 的 ext2 元数据有既有损坏，旧副本又会让探针 inode/块与 `.cursor`/日志重叠；不先保证镜像干净，后面的性能 A/B 和功能取证都可能是假信号。
2. **P3-1/P3-2 继续占住 P0**：P3-0 已直接测到 `gameplay` 帧间隔 p50 约 4.66–4.67 s、其中 `swap_ms` p50 约 4.51–4.52 s（占 96.5–96.9%）。先在现有系统上做便宜的配置 A/B，不要跳过测量直接重写内核。
3. **C1 是最小且确定性的正确性缺口**：64 位 futex 目前只是“置进程 blocked 后返回成功”，超时和条件变量靠用户态重试；它挡所有 64 位多线程程序，而且只动 `uthread64`/`syscall64_full`，风险和时间都小于大改调度；同时它是 C2 的前置。
4. **C2 是不靠 GPU 的最高性能杠杆**：P2 已实证 Xorg/llvmpipe/Xash 全部压在 CPU0，vCPU1 只跑 residentd+idle；若真正让同进程线程跨核，`LP_NUM_THREADS=2` 才可能有意义。但 P2 的 TLB skip 快速路径以“私有 PML4 只在一颗核当前使用”为前提，跨核共享 PML4 前必须重新做 TLB/锁方案，不能直接打开。
5. **C3 音频**：投入小、用户可感知，且内核已有 AC97 初始化和 DMA 启动骨架；只需要补用户态 OSS 流闭环并做“非静音”验收，不必先上 ALSA/PulseAudio。
6. **C4 文件共享映射**：动态库加载已经能用文件映射，所以不是“从零”；但 `MAP_SHARED` 写回、页缓存、`msync` 和整文件预分配导致的 OOM 是实际影响发行版软件的点；与 P3-3 的页缓存/VMA 热点合并做，避免重复改两次。
7. **C5 版本归属 ✅**：2026-12-25 已关闭（原版 `sopwith` 在 glibc 2.36/2.35 加载通过，fbdev 模式切换回归修复，`glibchello` 与 Xorg/XTEST 不回归）；未改 libc 版本表，历史报错未逐 commit 二分到唯一消除提交，按当前双 rootfs 实测关闭；详见 [C5 状态](../status/C5_VERNEED_FBDEV_2026-12-25.md)。
8. **C6 桌面/系统接口 ✅**：2026-12-25 完成真实 VMA `/proc/self/maps`、`/proc/meminfo`、`/proc/self/status`、`/sys/class/input/*` 只读属性、`EVIOCGRAB` 真独占和 X11 RandR 640×480/1024×768 切换恢复；最终 64 位内核 `c254e4f0...` 上完整 `tools/gate.sh` 为 `GATE: PASS`（32/64 构建、VFS、带盘 `p3-security 2/2/0`、32 位 kunit 3/3 + `ext2 sync OK`、64 位 shell UP/SMP2 + desktop SMP2、布局审计 `cells=876`）；`OPEN-C2-11`、`OPEN-FS32-SYNC-01`、`OPEN-IDE-FLUSH-BUSY-01` 关闭，保留边界 `OPEN-C6-01/02`；详见 [C6 状态](../status/C6_SYSTEM_IFACES_2026-12-25.md)。P4 GPU/DRM、hepkg 扩展与 8bpp 后置：这些不阻塞当前游戏/性能主线；尤其 8bpp 已有 SDL shadow 绕行、hepkg CLI 已可用、virtio-gpu 在 TCG 下对 CPU0 软件渲染帮助有限，先把数据拿到再投入。
9. **P4 GPU/DRM 评估完成（暂不实现，条件触发）**：2026-12-25 实测 QEMU 6.2 TCG、无 KVM、无 `/dev/dri`、无 virglrenderer，`virtio-vga-gl`/`virtio-gpu-gl-pci` 对象缺失；现有基线 `swap_ms` 占 gameplay 帧间隔 96.5–96.9%、vCPU0 97.3%，2D virtio-gpu 只能卸载呈现/blit 而碰不到 llvmpipe 光栅化；旧 32 位 `gfx_virtio.c` 在 `virtio-gpu-pci` 与 `-vga virtio` 下分别因 `IO base=0`/`invalid queue size` 初始化失败并回退 VBE，不能直接移植。结论：64 位保持 `gfx64` LFB/dispi 为稳定回退，P4 转条件触发（有 KVM/真机 GPU 或带 virgl 的 QEMU 再启动）；无 GPU 依赖的 `gfx64` 后台缓冲可回收（P4-A）已于 2026-12-25 完成并验证（见上）。主线下一步先处理 `OPEN-UP-UTHREAD-01`（UP `m1_smp_spin_multi` 门禁偶发 `#PF`，P1），随后回到 P3-2 未跑项：`ShadowFB=false`、`640×480` 各 2 轮 A/B；2026-12-25 尝试时宿主 `run_delay_usec` 约 37%、同一旧镜像 `xorg ready` 从 23.1s 退化到 47.2s、control 轮 map_load 900s 超时，未取得有效数据，待宿主空闲后用 1800s 超时重跑（记录在 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) 第 4 节）；阻塞期间优先做不依赖计时的 `OPEN-C6-01`。
10. **P4-A 状态与门禁发现（2026-12-25）**：`gfx64` 后台缓冲按模式精确分配 + 1 s 延迟回收已完成，RandR 切换 `RESULT PASS`，`gate64.sh` 第 3 轮 `GATE64: PASS`；同时暴露既有 UP `m1_smp_spin_multi` 偶发 `#PF`（回退旧 `gfx64.c` 对照仍 1/5 失败，排除 P4-A 回归），登记 `OPEN-UP-UTHREAD-01`（P1）并列为下一项；扩容分配失败不回滚模式登记 `OPEN-P4A-01`（P2）。见 [P4-A 状态](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)。
11. **报告核验后的路线（2026-12-25）**：对外部《赫普OS-报告总览》核验（基准 `0a8bef7`）确认三项此前未登记的真实缺口：默认 256MB 发布镜像未打包用户态 Xorg/Mesa/32 位运行库/Dillo/游戏资源且 G0b `tools/make_xash_img64.sh` 未写（`OPEN-DIST-01`，P1，交付可用性优先于继续堆功能）；`sys_ioctl` 缺 `FIOCLEX/FIONCLEX` 且未知命令返回 `ENOSYS`（`OPEN-IOCTL-01`，P2 小修）；内核镜像余量仅 13,920 B/0.97%（`OPEN-BOOT-MARGIN-01`，P2；打包已有 `check_boot_layout.py` 硬拒绝，非报告所称静默截断，但大改前需处理）。报告中的状态/开放项/行数已漂移，启动耗时/twm/Ren'Py 挂死等外部数据未在本仓复核。执行顺序调整为：`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b 独立桌面/游戏镜像 → P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）→ P1 正确性尾项与 `OPEN-BOOT-MARGIN-01` → P2 边界 → P3 桌面迁出内核/发布收口。详见 [报告核验](../status/REPORT_OVERVIEW_VERIFY_2026-12-25.md) 与 [2026-12-25 路线](ROUTE_AND_PRIORITIES_2026-12-25.md)。

12. **K2 用户态桌面默认收口（2026-12-25 完成）**：默认 64 位桌面已切到 ring3 `desk_shell`（`/bin/udesk64.elf`，`DESK_DEFAULT ?= udesk`），`hpdesk` 不再作为默认或故障回退；桌面失败/退出切 80×25 帧缓冲文本控制台 + 内核 shell。K2.1 后台服务泵与 K2.2 7 项 Dock 应用（TERM/FILES/TASKS/SET/NOTES/CALC/EXIT）、拖拽/最小化/最大化/还原/任务栏恢复/关闭/三主题完成；修复 `OPEN-EXEC-STACK-01`（`hepu_exec` 私有栈副本 16KB→64KB，内核 shell `service status gui` PANIC-06 根因）。默认镜像 desktop/shell SMP2 门禁 PASS、16 步交互 PASS；64 位内核余量恢复到 70.54%（424,824 B），`OPEN-DESK-K2-01` 与 `OPEN-BOOT-MARGIN-01` 关闭。保留边界：文本回退仅 ASCII、`hs_oobe` 未接入、无锁屏/登录/控制中心/侧栏、`hpdesk.c` 仍链接但非默认/回退。**当前执行顺序以 [ROUTE_AND_PRIORITIES_2026-12-25.md](ROUTE_AND_PRIORITIES_2026-12-25.md) 为准：`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）→ P1 正确性尾项 → P2 边界 → 发布收口。** 详见 [K2 收口状态](../status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md)、证据 `docs/status/evidence-k2-default-desktop-2026-12-25/`。

## 4. 明确不做 / 降级、风险边界

- **不做“给 libc 补空 GLIBC 版本节点”**：需求差集为空，补空节点只是掩盖版本归属错误，可能让真缺符号延后到运行期。
- **不把静态重编/静态 SDL 当长期方案**：C5 已通过原版 Debian `sopwith` 验证未修改 32 位动态二进制能力（`OPEN-M2-05b-01` 已关闭）；自编静态路线仅保留为历史取证，不算平台能力验收。
- **不在 C2 之前盲目放开 AP 或 per-CPU 队列**：P2 的 `vmm64_pml4_is_private_user()` 快速路径、用户 PML4 只单核当前使用的前提先重审；涉及跨核共享页表、TLB shootdown、锁顺序和 PCID 时另写设计/验收。
- **不把 QEMU TCG 的宿主 vCPU 采样和墙钟波动当统计显著结论**：沿用 P2/P3 口径，区分确定性计数收益与方向性帧间隔收益；有 KVM 才做 TCG/KVM 对照（P3-5）。
- **不把 3GB 含版权资源测试镜像接入默认 CI**；F0 后的干净测试盘也只在本地/专项门禁使用。
- **C1 后续边界不阻塞 C2**：64 位 futex 的 `REQUEUE/CMP_REQUEUE/PI/ROBUST_LIST`（`OPEN-FUTEX-01`）与 32 位 `int80` futex 的 realtime/位掩码对齐（`OPEN-FUTEX-02`）已登记 [OPEN_BUGS](../status/OPEN_BUGS.md)，按应用需求排在 C2 之后；C1 只承诺按线程阻塞/唤醒与已测命令集，不宣称 robust/PI 或跨核并行。
- 本文只定路线与验收，不改 M5 完成口径（Steam 客户端 GUI 仍未达成）；新增项开始实施后，把证据链写回 `docs/status/` 并在 P3/本文件更新进展。

## 5. 关联文档

- [P3 性能基线与系统小步优化计划](P3_PERF_BASELINE_PLAN_2026-12-22.md)
- [G2 收尾、多核与性能优先级路线](G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md)
- [P2 多核与 TLB shootdown 实测状态](../status/P2_MULTICORE_PERF_2026-12-22.md)
- [P3-0 帧级性能基线](../status/PERF_BASELINE_2026-12-22.md)
- [当前未关闭问题清单](../status/OPEN_BUGS.md)
- [Sopwith 与 `OPEN-M2-05b-01` 证据](../status/evidence-m2-05b-sopwith/README.md)
- [OPEN-06 AC97 音频证据与边界](../status/evidence-open06-audio-2026-12-05/README.md)
- [M2-05 8bpp/阴影面证据](../status/evidence-m2-05-gameprobe/README.md)
- [G0/I1 hepkg 状态](../status/G0_I1_XASH_SESSION_HEPKG_2026-12-21.md)
