---
title: 性能优化：IDE 从盘空槽探测快速失败（fs 启动阶段 -76.0%）
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/ide64.c
---

# P1-4：IDE 从盘空槽探测快速失败（2027-01-02）

## 结论

在 `830bd6a5` 的干净 worktree 上，启动周期标记 `[BOOT] security`→`[BOOT] fs` 的 `fs` 阶段增量中位为 42.04M cycles（串口墙钟 16ms），显著高于同阶段剩余工作。核对 `kernel/kernel_main_64.c` 该区间（`seccomp64_init()`、`elf64_init()`、`ide64_init()`、`ide64_get_capacity(0/1)`、MBR/ext2 探测、`storage_hal_init()`、AHCI/USB 探测）与 `kernel/arch/x86_64/ide64.c` 的 `ide64_identify()`：无从盘时发 `IDENTIFY` 后，旧的 `for (int i = 0; i < 100000; i++)` 轮询等待 `DRDY` 永远不命中——空槽读状态寄存器固定为 `0x00`（浮空/不存在），既没有 `ERR` 也没有 `DRDY`，循环只能空转满 100000 次 `inb`。在 QEMU TCG 下每次端口 I/O 都要经过 helper，这段纯空转约 10–12ms，是 `fs` 阶段的主要耗时。

修复：`ide64_identify()` 在发送 `IDENTIFY` 命令后调用既有的 `ide_delay_400ns()`（4 次状态读，满足 ATA 命令后 400ns 响应窗口），再读一次状态；若为 `0x00` 或 `0xFF`（无设备/浮空总线签名）立即返回 `-1`。真实设备在 400ns 后状态至少含 `DRDY`/`BSY`/`ERR` 之一，不会被该探测提前拒绝；主盘、DMA、扇区读写与旧超时循环逻辑均未改动。

同宿主同会话 5 对交替顺序（奇数 base→opt、偶数 opt→base）QEMU 6.2 TCG SMP2 对照（HEAD `830bd6a5` 干净基线 vs 干净 worktree 完整 clean 构建）：

| 指标 | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| `fs` 阶段 TSC 周期增量中位 | 42.04M cycles | 10.10M cycles | -31.94M（-76.0%） |
| 串口 `[BOOT] security`→`[BOOT] fs` 墙钟中位 | 16.0ms | 4.0ms | -12.0ms（-75.0%） |
| 启动全部阶段周期合计中位（逐轮求和后中位） | 375.95M cycles | 319.14M cycles | -56.81M（-15.1%） |
| 开机到桌面（交替 5 轮中位） | 1599.0ms | 1546.2ms | 同向 -52.8ms，TCG 宿主噪声大，不单独归因 |
| Terminal 冷启动首帧 | 272.0ms | 261.9ms | TCG 噪声内 |
| Files 冷启动首帧 | 321.4ms | 293.6ms | TCG 噪声内 |
| Editor 冷启动首帧 | 310.1ms | 307.2ms | TCG 噪声内 |
| `openreadclose` / `forkwait` / `exec_hello` | 260 / 483 / 444ms | 232 / 484 / 440ms | 噪声内（`forkwait` 作稳定对照） |
| 100 文件创建+写+关 / 删除 | 397 / 94ms | 352 / 78ms | TCG 噪声内 |

`fs` 阶段与 `security→fs` 墙钟的下降有明确源码根因和 5 对交替样本一致性；整机 `boot_to_desktop` 墙钟在当前宿主负载波动下不宣称固定收益百分比。

## 根因取证

- `kernel/kernel_main_64.c`：`boot_mark("security")` 与 `boot_mark("fs")` 之间依次执行 `seccomp64_init()`、`elf64_init()`、`ide64_init()`、`ide64_get_capacity(0)`（master）、`ide64_get_capacity(1)`（slave）、MBR/ext2 分区探测、`storage_hal_init()`、`ahci64_init()` 与可选 USB 探测；该区间的周期增量计入 `fs` marker。
- `kernel/arch/x86_64/ide64.c` 的 `ide64_identify()`：发 `IDE_CMD_IDENTIFY` 后进入 100000 次 `inb(IDE_PRIMARY_STATUS)` 循环；对未接从盘的镜像，状态恒为 `0x00`，`ERR` 与 `DRDY` 均不置位，循环跑满上限返回前未提前退出（且后续读 256 字数据也只发生在循环结束后）。
- 临时诊断曾在 `security`→`fs` 之间测到 `sec_ide_init→sec_capacity` 约 11ms，与本次 `fs` 阶段周期下降 31.94M cycles（约 12ms）吻合；修复后 `[BOOT] security`→`[BOOT] fs` 串口时间戳由 16ms 降到 4ms。

## 源码改动

- `kernel/arch/x86_64/ide64.c` 的 `ide64_identify()`：命令发出后先 `ide_delay_400ns()`，读取状态并在 `0x00`/`0xFF` 时立即返回 `-1`；其余等待 `DRDY`/`ERR` 的循环、`IDE_STATUS_DRDY` 判定及磁盘读写路径保持不变。
- 未改 `ide64_init()`、容量探测调用顺序、BMDMA DMA 路径、ext2 块设备挂载与任何用户态代码。

## 验证

- 干净 worktree（`830bd6a5` + 本改动）完整 clean 构建：64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` `1,072,056` B（sha256 `d906a75b…d708fc`）；用户态 rc=0、3 warnings/0 errors；相对基线 `1,071,992` B（sha256 `a0085819…2cae8`）仅增加 64B；单镜像布局 `kernel=1072056/1441792 bytes (74.36%)`。
- 5 对交替顺序 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；`fs` 周期 42.04M→10.10M cycles（-76.0%），`security→fs` 墙钟 16.0→4.0ms（-12.0ms，-75.0%），全启动阶段合计 375.95M→319.14M cycles（-15.1%）；逐轮明细见 `boot-fs-compare.txt`。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希一致；主盘检测与读写正常（正常挂载根分区、进入桌面并完成探针）；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景，本地时钟/时区字段正常）。
- 证据：`docs/status/evidence-perf-opt-ide-fastfail-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、fs 对照、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`）；TCG 墙钟受宿主负载影响，本轮只报 `fs` 阶段周期与对应串口墙钟的确定下降，不换算固定倍率/100x。
- 快速失败依据 ATA 规范：命令写入后设备须在 400ns 内响应（`BSY`/`DRDY`/`ERR` 至少之一），无设备/浮空总线返回 `0x00` 或 `0xFF`；若个别控制器在空槽上复用主盘状态，则不会命中快速失败而回退到原轮询循环（无功能回归）；真机 PATA/ICH/SATA 及其他控制器未实跑；AHCI/USB 路径未改。
- 下一步按实测：`fs` 阶段剩余约 10.1M cycles（master IDENTIFY、AHCI/USB 探测、seccomp/ELF init 等）与 `security`/`app_framework` 启动子区间细分；继续评估 `net` 剩余图形/字体约 9ms、BSS 清零/逐页建页表批量化或零页、fork 页表/COW、Settings/Tasks 冷启动自动化与 P1-1 渲染子项；每项保持 5 轮同脚本对照并过 `gate64`/fsck，失败回退登记 `OPEN_BUGS.md`。
