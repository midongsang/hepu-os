---
title: 性能优化：启动早期时钟/事件日志解除 20ms 惰性 TSC 标定
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/apic64.c, kernel/arch/x86_64/klog64.c
---

# P1-4：启动早期事件日志/时间源解除 20ms 惰性 TSC 标定（2027-01-02）

## 结论

在 `92e6eede` 的 scratch worktree 临时加入仅串口 `[BOOTSUB]` 与周期标记细分启动早期，定位到 `event_log_platform_init64()` 的首次 `event_log_emit()` 约耗时 21ms；继续拆分 `event_log_write()` 后确认 RTC 墙钟只占约 1ms，真正耗时来自 `event_log_now() → event_log_clock64() → pit64_get_ticks() → tsc64_get_ms()`：`tsc64_get_ms()` 首次调用会启动 `tsc64_calibrate_via_pit2_once()` 的 20ms PIT ch2 门控标定窗口。只把事件日志时钟改为直接读 TSC 后，`cores` 周期没有下降，标记显示首个 `pit64_get_ticks()` 转移到了 `services_start_boot()` 的 `svc_now_ticks()`（`service.start_time`），仍会在启动关键路径白等 20ms。说明问题不是某一条日志，而是“首次调用 `pit64_get_ticks()` 就惰性做 20ms PIT2 标定”的设计。

修复：删除 `tsc64_get_ms()` 的 20ms 惰性 PIT2 标定，TSC 标定统一由启动流程中本来就要执行的 APIC 定时器校准窗口顺带完成——HPET 路径原本就会写 `g_tsc_per_ms`，并在 PIT2/PIT ch0 后备路径用同一窗口的 TSC 差值补齐；未标定前 `tsc64_get_ms()` 返回 0（不再在早期日志/服务启动路径触发校准）。`hpet64_get_ms()` 不再把早期（vmm 未建立时）初始化失败永久锁存，页表可用后可重试；事件日志 `event_log_clock64()` 直接读 TSC，保留早期单调诊断 tick。

同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）QEMU 6.2 TCG SMP2 对照（HEAD `92e6eede` 干净基线 vs 干净 worktree 完整 clean 构建）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `cores` 阶段 TSC 周期增量中位 | 68.83M cycles | 16.60M cycles | -75.9% |
| 串口 `Kernel booting`→`[BOOT] cores` 墙钟中位 | 26.0ms | 6.0ms | -20.0ms（-76.9%） |
| 启动全部阶段 TSC 周期合计中位 | 409.7M cycles | 345.5M cycles | -15.7% |
| 开机到桌面（交替 5 轮中位） | 1537.3ms | 1581.2ms | TCG 宿主噪声内，不宣称整机收益 |
| Terminal 冷启动首帧 | 257.1ms | 256.6ms | 噪声内 |
| Files 冷启动首帧 | 312.3ms | 314.5ms | 噪声内 |
| Editor 冷启动首帧 | 300.2ms | 289.9ms | 噪声内 |
| `openreadclose` / `forkwait` / `exec_hello` | 236 / 490 / 429ms | 259 / 480 / 436ms | TCG 噪声内 |
| 100 文件创建+写+关 / 删除 | 355 / 78ms | 411 / 78ms | 创建段宿主噪声内 |

`cores` 阶段与 `entry→cores` 墙钟的 20ms 下降有明确源码根因和稳定的周期/时间戳对照；整机 `boot_to_desktop` 墙钟在当前宿主负载波动下未能稳定体现 20ms，不宣称整机百分比。

## 根因取证

- 诊断 worktree `/tmp/hepu-bootsub2`（detached at `92e6eede`，临时 `[BOOTSUB]` 标记不进入产品提交）首轮测得 `elog_init_done→elog_emit_done` 21ms；给 `rtc64.c` 的 `event_log_platform_wall_date()` 前后加标记后 `rtc_start→rtc_done` 仅 1ms，余下 20ms 落在 `event_log_write()` 的 `e->tick = event_log_now()`。
- 首次尝试仅把 `event_log_clock64()` 改为 `rdtsc`，`cores` 仍是 68M cycles；给 `services_boot` 前后加周期标记后显示 `event_log_platform_init64` 仅 1.3ms，而 `services_start_boot()` 约 24ms，根因是其中 6 次 `services_start()` 的 `svc_now_ticks()` 首次调用 `pit64_get_ticks()`，把 20ms PIT2 标定挪到了这里。
- 最终方案不再让 `pit64_get_ticks()` 在未标定时做阻塞标定：APIC 定时器校准的 HPET 5ms/10ms 窗口已写 `g_tsc_per_ms`，本轮在 PIT2/PIT ch0 后备窗口也记录 TSC 差值并覆盖 `g_tsc_per_ms`；因此无论 HPET 或 PIT2 后备成功，APIC 校准后毫秒时钟都照常可用。未标定前服务 `start_time` 记录 0，校准后恢复真实 uptime；`services_monitor_poll` 等后续调用器在 APIC 校准后拿到正常毫秒值。

## 源码改动

- `kernel/arch/x86_64/apic64.c`：
  - 删除 `tsc64_calibrate_via_pit2_once()` 与 `tsc64_get_ms()` 的惰性 20ms 标定；未标定返回 0，标定由 APIC 定时器校准完成。
  - `apic64_calibrate_via_pit2()` 与 `apic64_calibrate_timer_inner()` 的 PIT ch0 后备路径，在与现有窗口同一段测量中读取前后 `rdtsc64()` 并写入 `g_tsc_per_ms`（合法性范围与 HPET 路径一致，后写的长窗口覆盖短窗口）。
  - `hpet64_get_ms()` 的 `ready` 从 -1/0 锁存改为可重试：早期 vmm 未建立失败返回 0，页表可用后仍可映射 HPET。
- `kernel/arch/x86_64/klog64.c`：`event_log_clock64()` 直接 `rdtsc` 返回诊断 tick，避免最早事件日志调用 `pit64_get_ticks()`；不改变事件日志环形缓冲/落盘/紧急日志逻辑。

## 验证

- 干净 worktree（`92e6eede` + 本改动）完整 clean 构建：64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` `1,071,992` B（sha256 `a0085819…2cae8`）；用户态 rc=0、3 warnings/0 errors；与干净基线 `1,072,120` B（sha256 `6a4e569f…59c34`）相比仅减少 128B。
- 5 对交替顺序 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；`cores` 周期 68.83M→16.60M cycles（-75.9%），`entry→cores` 墙钟 26.0→6.0ms（-20.0ms，-76.9%），总启动阶段周期合计 409.7M→345.5M（-15.7%）；逐轮明细见 `boot-early-compare.txt`。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希一致；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景，本地时钟/时区字段正常）。
- 证据：`docs/status/evidence-perf-opt-tsccalib-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、早期对照、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`），TCG 墙钟受宿主负载影响；本轮只报阶段周期与早期墙钟的确定下降，不换算固定倍率/100x。
- 未标定前的 `pit64_get_ticks()` 返回 0 依赖 APIC 定时器校准在启动早期完成；HPET/PIT2/PIT ch0 三条校准路径均已写 `g_tsc_per_ms`，若三条路径同时失败则回退到既有 tick 计数路径（与原有失败后备一致）。
- 下一步按实测：继续细分 `net` 剩余图形/字体约 9ms、`security`/`app_framework` 启动子区间，评估 BSS 清零/逐页建页表批量化或零页、fork 页表/COW、Settings/Tasks 冷启动自动化与 P1-1 渲染子项；每项保持 5 轮同脚本对照并过 `gate64`/fsck，失败回退登记 `OPEN_BUGS.md`。
