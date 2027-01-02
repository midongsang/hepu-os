---
title: 性能优化：APIC 定时器 HPET 标定窗口缩短（security 启动阶段 -27.4%）
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/apic64.c
---

# P1-4：APIC 定时器 HPET 标定窗口缩短（2027-01-02）

## 结论

在干净基线 `9d5b7915` 上，用临时 `[BOOTSUB]` 串口标记细分 `[BOOT] hw_driver`→`[BOOT] security` 阶段，定位到 `smp_init()` 内的 `apic64_init_timer()`：`[BOOTSUB] smp_timer cycles=0x0000000002AF14EA`（45.04M cycles，含单次标记串口开销），占该阶段约 98.8M cycles 的 45%。根因是 `kernel/arch/x86_64/apic64.c` 的 `apic64_calibrate_timer_inner()` 走 HPET 主路径时，先后用 5ms 与 10ms 两个窗口忙等 `hpet64_read_ns()`（共 15ms）测量 LAPIC 递减计数；在 QEMU TCG 下这 15ms 固定等待就是约 45M TSC cycles。

修复：仅把 HPET 双窗口从 `5ms + 10ms` 缩短为 `2ms + 4ms`（总忙等 6ms，理论节省约 9ms ≈ 27M cycles），保留双窗口交叉校验、20% 一致性门限、`g_tsc_per_ms` 顺带标定与失败回退逻辑；HPET 不可用时的 PIT ch2 `5ms + 20ms` 后备路径、PIT ch0 最后兜底保持不变。2ms 窗口下 62.5MHz 的 LAPIC 约 12.5 万计数、HPET 约 2 万计数（10MHz 参考），量化误差远小于门限；改后 10 轮有效启动的 `[APIC] timer calibrated` 均来自 HPET 且无 `inconsistent` 回退。

同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）QEMU 6.2 TCG SMP2 对照（基线 `9d5b7915` 干净 worktree 镜像 vs `9d5b7915 + fixed.diff` 干净 worktree 镜像）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `security` 阶段 TSC 周期增量中位 | 85.48M cycles | 62.02M cycles | -23.46M（-27.4%） |
| 串口 `[BOOT] hw_driver`→`[BOOT] security` 墙钟中位 | 31.0ms | 22.0ms | -9.0ms（-29.0%） |
| 启动全部阶段周期合计中位（逐轮求和后取中位） | 227.64M cycles | 205.76M cycles | -21.88M（-9.6%） |
| 开机到桌面（交替 5 轮中位） | 984.8ms | 956.6ms | -28.2ms（-2.9%），TCG 宿主噪声内不单独归因 |
| Terminal / Files / Editor 冷启动首帧中位 | 173.4 / 202.2 / 224.7ms | 176.8 / 198.0 / 207.5ms | TCG 噪声内 |
| 100 文件创建+写+关 / 删除中位 | 259 / 55ms | 254 / 54ms | TCG 噪声内 |
| `openreadclose` / `forkwait` / `exec_hello` 中位 | 163 / 414 / 338ms | 159 / 400 / 330ms | TCG 噪声内 |

`security` 阶段下降（-23.46M cycles）与 `smp_timer` 诊断值 45.04M → 约 19.3M（临时诊断实测，-25.7M）量级吻合；5 对全部同向下降（base 83.66–87.29M vs opt 58.28–67.02M）。整机墙钟与三应用/IO 不能单独归因于本项，不宣称固定整机倍率或 100x。基线 `9d5b7915` 的干净构建内核与本次构建内核大小均为 1,072,056 B，内核告警 26、用户态告警 3、均为 0 error。

## 根因取证

- `bootsub-security-app.txt`（基线 `9d5b7915` 临时 `[BOOTSUB]` 诊断，诊断 worktree 未提交）：`smp_timer cycles=0x02AF14EA`（45.04M）、`smp_aps 0x1101420`（17.83M，含 `smp_start_single_ap` 规范等待）、`smp_sync 0x17EC94`（1.57M）、`smp_ipi 0x5B6B9E`（5.99M）；同文件还记录了 `app_framework` 细分（见下）。
- `kernel/arch/x86_64/apic64.c` 的 `apic64_calibrate_timer_inner()` 旧代码在 HPET 主路径调用 `apic64_calibrate_via_hpet(5ULL, &hz_a)` 与 `(10ULL, &hz_b)`，每个窗口用 `while (hpet64_read_ns() - start < window_ms*1000000)` 忙等，导致启动阶段固定耗时约 15ms。
- 两个窗口读同一 HPET 时基，交叉校验门限 `lo*10 <= hi*12`（20%）；缩短窗口后 5 轮 `tick_hz` 范围 62.023–62.372MHz（基线 62.434–62.471MHz，中位低约 0.3%），ICR 按 `hz/1000` 重算（0xF247–0xF3A4 vs 基线 0xF3E2–0xF406），两者均在 20% 门限内并全部走 HPET 主路径。
- 诊断同时发现 `app_framework` 内 `mouse_cfg` 步的 `ps2_wait_output()` 在 `PS2_CMD_READ_CONFIG` 后占 `0xB91298`（12.13M cycles）直到 100000 次 `inb` 超时，`process64_init` 5.42M、`user_process_init+cred_selftest` 7.41M、`keyboard64_init` 2.97M、`drv_register_all64`~4.25M、NIC 初始化~2.95M；本轮未改，记入下一步。

## 源码改动

- `kernel/arch/x86_64/apic64.c`：仅将 HPET 双窗口参数 `5ULL/10ULL` 改为 `2ULL/4ULL`，并更新注释说明量化与后备路径；未改 PIT ch2 后备窗口、PIT ch0 兜底、一致性门限、`g_tsc_per_ms` 写入、`hpet64_get_ms`/`tsc64_get_ms` 与 APIC 定时器编程逻辑。

## 验证

- 干净 worktree 完整 clean 构建：内核告警 26/0 error、用户态 3/0 error；`[BOOT-LAYOUT] OK: kernel=1072056/1441792 bytes (74.36%), margin=369736`；内核/镜像哈希见 `hashes.txt`（`fixed.diff` 仅 1 个源码文件）。
- 5 对交替顺序 TCG SMP2：`before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`、`security-phase-compare.txt`；每轮 `runs_ok=1`。说明：`base-2`/`base-4` 首跑在 IO 阶段的早期启动停在 `[OK] TSS loaded` 后串口 socket 超时失败，用同一镜像重跑成功；表中 10 轮均为有效轮次。
- 标定稳定性：基线 `[APIC] timer calibrated` 5 轮 `tick_hz` 范围 0x3B8AB7E–0x3B93989（相对中位扩散 0.058%），优化后 0x3B266CB–0x3B7B970（0.56%），均通过 20% 双窗口校验且未触发 PIT2 回退。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 1MB 分块/10MB/11 文件哈希一致；根分区 `e2fsck -fn` clean（173 files / 7832 blocks）。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；CI `qemu_smoke.py` PASS、`p1_5_timezone_smoke.py` PASS（日志见证据目录）。
- 本改动未触碰 ext2 实现，不需要重跑 `tools/fs_conform.sh`；未改系统调用，`gen_syscall_doc.py --check` 另行通过（见提交）。

## 边界与下一步

- 仅 QEMU 6.2 TCG SMP2 实测；真机 HPET/APIC 与不同 HPET 周期未实跑。2ms/4ms 仍保留双窗口与 20% 门限，HPET 不可用或窗口不一致时走原 PIT2/PIT 后备，功能回退路径不变。
- 下一步：优先评估 `app_framework` 的 PS/2 配置读超时（`mouse_cfg` 12.13M cycles，根因是 `ps2_wait_output()` 等 READ_CONFIG 无输出空转 100000 次 `inb`）与 `process64_init`/`userproc` 等子项；`net` 剩余 `gfx_ttf`/CONFORM64 写读、以及 `security` 中 `smp_aps` 17.83M 的规范等待（需谨慎评估时序，不擅自缩短）；继续按 5 对交替 + 门禁/fsck 流程推进。
