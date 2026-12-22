---
title: "P3-1 状态：可观测噪声清理（2026-12-22）"
status: active
updated: 2026-12-22
owner: status
---
# P3-1 状态：可观测噪声清理（2026-12-22）

> 范围：[P3_PERF_BASELINE_PLAN_2026-12-22.md](../planning/P3_PERF_BASELINE_PLAN_2026-12-22.md) 的 **P3-1**；基座为 [F0 干净镜像](F0_CLEAN_BASELINE_2026-12-22.md) 的复制件。目标：清 Xorg dbus `Connection refused` 噪声、`residentd tick` 刷屏、logd 周期 exec 重复日志；不改功能语义，验收为串口量下降、`serial_hygiene=0`、无回归且关键检查点保留。

## 结论

**P3-1 完成。** 从 F0 干净镜像复制出 P3-1 测试镜像（原 F0 镜像未改写），注入新 64 位内核、`resident.elf`、`logd.elf` 与更新后的 `xash-session.sh` 后，两轮 SMP2（2048 MB）G3 门禁均 PASS：

- 串口行数 **1515 / 1481 → 932 / 929（-38.5% / -37.3%）**；原始字节 **66558 / 65020 → 43122 / 42943（-35.2% / -33.9%）**（对比 F0 run1/run2）。
- `[RESIDENT] tick` **300 / 276 → 21 / 20（约 -93%）**；Xorg `dbus-core: error connecting...` **24 / 20 → 0**，Xorg `(II)/(EE)` 串口行 **74/30、74/26 → 0**（日志从串口移到 `/tmp/xorg.log`）；logd 周期 exec 日志（`[USER64] exec: /bin/logd.elf` 与 `[UPROC] exec path=/bin/logd.elf`）**4 / 4 → 0**。
- 关键检查点保留：`[XASH-SESSION]` 两轮各 9 行，`[LOGD] consumed=` 两轮各 2 行，`[FRAMESTAT]` 两轮各 29 帧；两轮 `serial_hygiene` 均为 0，所有功能检查 PASS，帧探针加载正常、0 次 `invalid ELF header` / `cannot be preloaded`。
- 墙钟 600.7 s / 582.0 s 落在 F0 613.1 s / 566.4 s 的 TCG 波动范围内；**P3-1 是可观测性清理，不宣称性能收益**。

## 1. 三项改动

### 1.1 Xorg 周期性 dbus 报错

- **根因**：Xorg 21.1 的 `config/dbus-core.c` 在没有 system bus 时启动即尝试连接 `/run/dbus/system_bus_socket`；失败后每 10 s 重试一次并写一条 `(EE) dbus-core: error connecting to system bus... Connection refused`。HepuOS 没有 dbus daemon，旧会话脚本又把 `-logfile /dev/ttyS0` 和 `-verbose 3` 直接打到串口，于是 10 分钟门禁积累 20–24 条报错（连同 74 条 `(II)` 和 26–30 条 `(EE)`）。
- **改法**：[`rootfs/usr/bin/xash-session.sh`](../../rootfs/usr/bin/xash-session.sh) 默认 `XORG_LOG=/tmp/xorg.log`（仍受 `XORG_LOG` 环境变量覆盖），Xorg 启动参数从 `-logfile /dev/ttyS0` 改为 `-logfile "$XORG_LOG"`，并把 Xorg 的 stdout/stderr 重定向到 `/dev/null`；启动前清理旧日志，`xwait` 失败时在串口错误行打印 `log=$XORG_LOG` 供现场排查。会话脚本自身的 `[XASH-SESSION]` 检查点仍走串口不变，参数个数仍满足 `HEPU_EXEC_MAX_ARGC=16`。
- **未做**：没有修补/重编 Xorg 二进制，dbus-core 仍在后台尝试连接并只写入文件日志；若要彻底消除重试本身，需要后续 Xorg 构建或二进制补丁另立任务。注：`/tmp/xorg.log` 的运行后目录项边界见第 3 节。

### 1.2 residentd tick 串口刷屏

- **改法**：[`user/apps/resident/resident.c`](../../user/apps/resident/resident.c) 内部 `tick` 仍每 1 s 递增、`/data/residentd.log` 的 heartbeat 语义不变；串口仅在 `tick == 2 || tick == 4 || (tick % 30) == 0` 时打印 `[RESIDENT] tick N`——保留启动/重启判活所需的前两次（2 s / 4 s），之后降为约 30 s 一次的串口心跳。
- **回归口径同步**：[`tools/regress/resident_sched_probe.py`](../../tools/regress/resident_sched_probe.py) 与 [`tools/regress/resident_service_probe.py`](../../tools/regress/resident_service_probe.py) 的桌面共存等待改为 35 s 窗口内至少看到 1 次新低频心跳；`resident_service_probe.py` 不再依赖已被 quiet exec 取消的 kernel spawn/Returned 行，改用 logd 自身 `[LOGD] consumed=` 与 resident 心跳判活。其余 `resident_data_probe.py` 不依赖 2 s 频率（前两次 tick 保留）。
- **既有边界**：legacy `resident_sched_probe.py`（`gate64.py` 固定 1024 MB，手工 `resident` 启动）在 F0 原镜像上就于 `[RESIDENT] start` 后触发 `#GP(0xD) rip=0xA / PANIC-0D`；P3-1 镜像在同一位置复现完全相同的故障，说明这是基线既有的 1 GB 手工启动路径问题，不是本轮日志限频引入（对照记录见证据目录 `legacy_resident_sched_probe_*_stdout.log` 与 `postrun_checks.txt`）。

### 1.3 logd 周期执行日志

- **改法**：在 [`kernel/include/uproc.h`](../../kernel/include/uproc.h) 增加 `hepu_exec_quiet()` / `uproc_exec_log_quiet()`；[`kernel/arch/x86_64/user_process.c`](../../kernel/arch/x86_64/user_process.c) 用嵌套计数 `g_uproc_exec_log_quiet` 实现安静 exec，[`kernel/arch/x86_64/desktop64.c`](../../kernel/arch/x86_64/desktop64.c) 的周期 logd 改为 `hepu_exec_quiet("/bin/logd.elf", 1, logd_argv)`；`uproc_loader64.c`、`elf64.c`、`syscall64_full.c` 的成功路径逐行加载/退出诊断在 quiet 模式下跳过。
- **保留语义**：logd 仍按原 6 s 周期与既有消费游标运行；加载错误、非零退出码仍打印；logd 用户态自身输出（`[LOGD] consumed=...` 等）不受内核 quiet 标记影响。两轮 `[LOGD] consumed=` 仍为各 2 行，周期 exec 的 20 余行 ELF/进程诊断降为 0。
- **门禁提示**：`report.txt` 中“restore 后未见 logd rc=101（可能延迟）”为非阻断记录，原因是成功路径不再打印 `[UPROC] exec path=/bin/logd.elf rc=...`；门禁 PASS 与 `serial_hygiene=0` 不受影响。

## 2. 两轮门禁与噪声对比

镜像：`.m5work/p3_1/hepu-p31.img`（pristine，3,227,881,472 B，sha256 `a92e3c3551626885fd1c8bca09d83838d61021d155840ca3042f3ba4ad2b6887`）；两轮分别使用独立复制件，跑完即保留输出日志。详细计数见 [noise_compare.txt](evidence-p3-1-2026-12-22/noise_compare.txt)。

| 指标 | F0 run1 | F0 run2 | P3-1 run1 | P3-1 run2 |
|---|---:|---:|---:|---:|
| 门禁结果 / 耗时 | PASS 613.1 s | PASS 566.4 s | **PASS 600.7 s** | **PASS 582.0 s** |
| `[FRAMESTAT]` 帧数 | 35 | 29 | 29 | 29 |
| 串口行数 | 1515 | 1481 | **932** | **929** |
| 串口原始字节 | 66558 | 65020 | **43122** | **42943** |
| `[RESIDENT] tick` | 300 | 276 | **21** | **20** |
| Xorg `dbus-core: error connecting` | 24 | 20 | **0** | **0** |
| Xorg `(II)` / `(EE)` 串口行 | 74 / 30 | 74 / 26 | **0 / 0** | **0 / 0** |
| logd exec 串口行（`[USER64]` + `[UPROC]`） | 4 + 4 | 4 + 4 | **0 + 0** | **0 + 0** |
| `[LOGD] consumed=` | 2 | 2 | **2** | **2** |
| `[XASH-SESSION]` / `serial_hygiene` | 9 / 0 | 9 / 0 | **9 / 0** | **9 / 0** |

两轮 `summary.json` 全部检查 PASS（桌面、启动 CS、Xorg/Xash、选队、HUD、鼠标、键盘切槽、F10 退出、桌面恢复与恢复后输入、xash rc=0、帧探针加载），`forbidden_counts` 全为 0。门禁报告和性能采样见证据目录 `run1_*` / `run2_*`。

## 3. 构建、注入与边界

- 构建：`make -C kernel/arch/x86_64 -j$(nproc)`；`make -C user -j$(nproc) .../build/resident.elf .../build/logd.elf`；根 `make -j$(nproc)` 32 位内核兼容构建通过；`dash -n` 与探针 `py_compile` 通过。64 位内核 1,383,232 B（95.94% / 上限 1,441,792 B，余 58,560 B）。
- 注入：从 F0 `rootfs-final.ext2` 复制后仅用 `debugfs` 替换 `/usr/bin/xash-session.sh`、`/bin/resident.elf`、`/bin/logd.elf`；烧回镜像根分区（偏移 6656000 B）与内核区（LBA 1800 / 921600 B）。注入前 `e2fsck -fn` 0 错误；两轮后 dump 的四个注入文件（含 F0 帧探针）哈希均与 fresh 构建一致。哈希与日志见 [build_info.txt](evidence-p3-1-2026-12-22/build_info.txt)、[image_sha256.txt](evidence-p3-1-2026-12-22/image_sha256.txt)、[postrun_checks.txt](evidence-p3-1-2026-12-22/postrun_checks.txt)。
- **post-run ext2 边界**：两轮运行后提取根分区做 `e2fsck -fn` 均只剩 1 条 `/tmp/xorg.log` 指向已释放 inode 8354 的失效目录项（`rc=4`）；这是 guest 侧新建/关闭日志文件后留下的文件系统目录项边界（与 F0 记录的 `/root/hlds2/engine.log` 同类），不是注入文件被覆盖，也不影响门禁；后续若要根分区运行后 0 警告，可把默认 `XORG_LOG` 改为 `/dev/null` 或另行修 ext2 guest 文件生命周期。
- **不把 P3-1 当性能优化**：本项只改诊断输出/日志目的地；两轮门禁墙钟属 TCG 噪声范围，P3-2 继续用 `gameplay` 帧间隔与 `swap_ms` p50/p95 做渲染配置 A/B。

## 4. 证据与下一步

证据目录：[evidence-p3-1-2026-12-22](evidence-p3-1-2026-12-22/README.md)（构建/注入日志、镜像哈希、两轮 report/summary/perf_probe/gate_stdout/serial、噪声对比、post-run 校验与 legacy 探针对照）。

下一步 **P3-2 渲染路径 A/B**：以 P3-1 pristine 镜像或 F0 镜像复制件为起点，依次比较 `LP_NUM_THREADS=1/2/default`、`ShadowFB=true/false`、1024×768 vs 640×480；每项至少 2 轮同镜像，记录 `gameplay` 帧间隔/`swap_ms` p50/p95、阶段耗时和门禁结果，无收益也记录并回退。