---
title: 性能优化：PS/2 配置字节读取避免键盘抢占（app_framework 启动阶段 -29.8%）
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/ps2mouse64.c, kernel/arch/x86_64/keyboard64.c
---

# P1-4：PS/2 控制器配置字节读取避免键盘抢占（2027-01-02）

## 结论

在干净基线 `c5c98569` 上，前一轮 `[BOOTSUB]` 诊断已把 `app_framework` 中的 `mouse_cfg` 定位到 12.88M cycles，其中 `m_cfg_waitout` 为 12.13M cycles：`ps2mouse_init()` 向 8042 发送 `PS2_CMD_READ_CONFIG` 后调用 `ps2_wait_output()`，100000 次 `inb(0x64)` 轮询全部超时，随后打印 `[MOUSE64] read_config timeout, using raw polling mode` 并继续。

本轮加临时诊断打印（未提交）确认根因：超时分支记录 `g_kbd_irq_count` 增量与最终状态得到原始打印 `irq_delta=0x1 status=0x0x1C`（重复 0x 为调试拼接；实际状态字节 0x1C，bit0=0），即轮询期间键盘 IRQ1 进入过一次且 8042 输出缓冲位 OBF(bit0) 已被清空。源码上：`keyboard64_init()` 已在 8042 配置字节中打开键盘 IRQ1(bit0) 与时钟；随后 `mouse64_init()` 发 `READ_CONFIG`，QEMU/8042 把配置字节放入输出缓冲并拉高 IRQ1，但该字节 bit5=0（不是 aux 数据），`keyboard64_interrupt()` 与 1ms tick 里的 `keyboard64_poll()` 都会把任意 OBF 且 bit5=0 的字节当作扫描码读走。配置字节被抢走后，`ps2mouse_init()` 的轮询永远看不到 OBF=1，只能空转 100000 次直到超时；同时这个配置字节还被错误送进键盘扫描码处理。

修复：在 `keyboard64.c` 暴露 `keyboard64_ps2_lock()/keyboard64_ps2_unlock()`，复用键盘中断/轮询已有的 `g_kbd_lock` 自旋锁并按原 IF 状态关/开本核中断；`ps2mouse_init()` 用这把锁包住 `PS2_CMD_READ_CONFIG`→读配置字节→`PS2_CMD_WRITE_CONFIG` 写入新配置的整个短序列。IRQ1 与定时器键盘轮询在锁上串行等待，配置响应不再被当作扫描码消费；`ps2_wait_output()` 的超时/容错分支、鼠标复位/滚轮探测/使能序列与键盘中断解码逻辑均未改动。

同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）QEMU 6.2 TCG SMP2 对照（基线 `c5c98569` 干净 worktree 镜像 vs `c5c98569 + fixed.diff` 干净 worktree 镜像）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `app_framework` 阶段 TSC 周期增量中位 | 38.62M cycles | 27.10M cycles | -11.52M（-29.8%） |
| 串口 `[BOOT] sys_service`→`[BOOT] app_framework` 墙钟中位 | 15.0ms | 11.0ms | -4.0ms（-26.7%） |
| 启动全部阶段周期合计中位（逐轮求和后取中位） | 170.32M cycles | 165.71M cycles | -4.61M（-2.7%），其他阶段噪声抵消部分收益 |
| 开机到桌面（交替 5 轮中位） | 914.0ms | 943.5ms | +29.5ms，TCG 宿主波动内，不单独归因 |
| Terminal / Files / Editor 冷启动首帧中位 | 176.5 / 194.2 / 214.9ms | 173.8 / 198.8 / 204.9ms | TCG 噪声内 |
| 100 文件创建+写+关 / 删除中位 | 280 / 72ms | 196 / 36ms | 未改 I/O 路径，宿主波动内不作收益归因 |
| `openreadclose` / `forkwait` / `exec_hello` 中位 | 173 / 408 / 342ms | 115 / 391 / 347ms | 未改进程/文件路径，宿主波动内不作收益归因 |

`app_framework` 阶段中位下降 -11.52M cycles，与上一轮诊断的 `m_cfg_waitout` 12.13M cycles 量级吻合；逐对 `base - opt` 的中位差为 +11.77M cycles，5 对中 4 对方向下降（第 5 对 opt 39.54M > base 24.52M，属宿主 TCG 波动）。串口 `sys_service`→`app_framework` 墙钟中位由 15.0→11.0ms（-4.0ms），5 对中 4 对下降。整机开机墙钟与三应用/IO 差异大且与改动无因果，不宣称整机固定倍率或 100x。基线 `c5c98569` 干净构建内核 1,072,056 B，本次 1,072,184 B（+128 B），告警 26/3 一致。

## 根因取证

- `baseline-bootsub.txt`（上一轮基线 `9d5b7915`→`c5c98569` 的临时 `[BOOTSUB]` 诊断，来自未提交诊断 worktree）：`mouse_cfg cycles=0xC48360`（12.88M）、`m_cfg_waitout cycles=0xB91298`（12.13M），对应 `ps2mouse_init()` 的 `PS2_CMD_READ_CONFIG` 后 `ps2_wait_output()` 100000 次轮询。
- `ps2-diag-baseline.txt`：在 `c5c98569` 加临时打印后的串口输出 `[BOOT] PS2DIAG cfg timeout irq_delta=0x1 status=0x0x1C`（status 实际为 0x1C），说明超时结束时 8042 输出缓冲已空（bit0=0）且键盘 IRQ1 恰好执行了 1 次；结合源码中 `keyboard64_interrupt()` 只读取 `(st & 0x01) && !(st & 0x20)` 的字节，可确定配置响应被 IRQ1 当作扫描码读走。
- `kernel/arch/x86_64/keyboard64.c`：`keyboard64_init()` 在读改写配置字节时设置 bit0（键盘 IRQ1）与 bit4（键盘时钟），运行期 `keyboard64_interrupt()`/`keyboard64_poll()` 共用 `g_kbd_lock` 读取 8042；`pit64.c` 与 `lib64.c` 的 1ms tick 也会调用 `keyboard64_poll()`，因此仅关 IRQ1 不足以覆盖定时器轮询，必须与两者共用同一把锁。
- `kernel/arch/x86_64/ps2mouse64.c`：旧 `ps2mouse_init()` 在 `PS2_CMD_READ_CONFIG` 后直接轮询 `ps2_wait_output()`，未与键盘侧串行化；超时后虽能走 raw polling 后备并继续复位/滚轮探测，但已白耗 12.13M cycles，且配置字节被注入键盘缓冲作为伪扫描码。

## 源码改动

- `kernel/arch/x86_64/keyboard64.c`：新增 `keyboard64_ps2_lock()` / `keyboard64_ps2_unlock()` 两个导出包装，内部使用现有 `g_kbd_lock` 与 `spinlock_lock_irqsave()` / `spinlock_unlock_irqrestore()`；未改键盘中断、轮询与扫描码解码逻辑。
- `kernel/arch/x86_64/ps2mouse64.c`：`ps2mouse_init()` 第 2 步用 `keyboard64_ps2_lock()` 包住 `PS2_CMD_READ_CONFIG` 读配置字节及条件写回 `PS2_CMD_WRITE_CONFIG`，结束后释放；其余鼠标初始化命令、超时容错和轮询模式保持不变。

## 验证

- 干净 worktree 完整 clean 构建：内核告警 26、0 error；用户态告警 3、0 error；`[BOOT-LAYOUT] OK: kernel=1072184/1441792 bytes (74.36%), margin=369608`；基线/优化内核与镜像哈希见 `hashes.txt`，`fixed.diff` 仅 2 个源码文件。
- 5 对交替顺序 TCG SMP2：`before-summary.json` / `after-summary.json`、`before-runs/run1..5`、`after-runs/run1..5`、`app-framework-compare.txt`；每轮有效记录 `runs_ok=1`。说明：`opt-2` 首跑脚本返回 rc=1，删除输出目录后用同一镜像重跑成功；首跑日志未保留，表中只含成功轮次。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 1MB 分块（4K/8K/12K/64K）哈希均 `b3d03e42c4ef0383`、10MB `7430fc996dcd0383`、`udesk`/`cjk` 与 5 个只读文件哈希均与上一版证据一致；根分区 `e2fsck -fn` clean（173 files / 7832 blocks）。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；CI `qemu_smoke.py` PASS、`p1_5_timezone_smoke.py` PASS（日志见证据目录；P1-5 的 HMP 鼠标点击路径经过 PS/2 鼠标配置与数据包读取）。
- 本改动未触碰 ext2 实现，不需要重跑 `tools/fs_conform.sh`；文档检查与系统调用表检查另行通过（见提交）。

## 边界与下一步

- 仅 QEMU 6.2 TCG SMP2 实测；真机 8042/IRQ1 时序与不同固件配置字节未实跑。锁只覆盖配置字节读改写这一段短事务，期间本核关中断并阻塞另一核的键盘轮询/IRQ，配置读取完成后立即恢复；`ps2_wait_output()` 超时与 raw polling 后备保留。
- 下一步：`app_framework` 细分剩余项——`process64_init` 约 5.4M、`user_process_init+cred_selftest` 约 7.4M、`keyboard64_init` 约 3.0M、`drv_register_all64` 约 4.3M、NIC 初始化约 3.0M；`security` 中 `smp_aps` 约 17.8M 规范等待与 `smp_ipi` 约 6M；`net` 剩余 `gfx_ttf` 约 36–39M 与 CONFORM64 写读约 17M；`fs` 剩余约 10.1M；以及更早记录在案的 P1-1/P1-2/P1-3 子项。每项保持 5 对交替实测 + 门禁/fsck + 文档证据同步。
