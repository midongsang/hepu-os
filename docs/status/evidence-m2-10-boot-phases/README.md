# M2-10 启动阶段慢路径收口证据（2026-12-17）

环境：QEMU 纯 TCG、`-smp 2`、`-m 1024`、`-vga std`、`-nic none`、1024×768、`m2f1.img`，默认 64 位内核（非 regress `S4_SELFTEST=1` 构建）。
启动命令 `/bin/dash -c /bin/true`，停在正常桌面后截屏。

## 文件

- `serial_boot_phases.txt`：完整串口日志（含 `[BOOT]` 累计周期、`[CONFORM64]`、`[S4]` 自检输出）。
- `desktop_after_clean_boot.png`：正常启动并进入桌面后的截图（Settings 窗口与 No network 提示可见，确认提速未破坏桌面）。

## `[BOOT]` 累计周期与阶段时长

`boot_mark(tag)` 在阶段**开始时**打印 `boot_rdtsc()-g_boot_tsc0`，因此阶段时长 = 下一 mark − 当前 mark。

| 阶段 | 起点 mark 累计（hex） | 阶段时长（cycles） |
|---|---:|---:|
| 进入 cores 前 | cores=0x28C81FA | 42.8M |
| cores | hw_driver=0x655DC70 | 63.5M |
| hw_driver | security=0x55552BAA | **1,325.4M**（IDT/APIC/ACPI/SMP/syscall + 串口输出） |
| security | fs=0x68D03BB8 | 326.8M |
| fs | net=0xAAF3503A | **1,109.6M** |
| net | sys_service=0xAC8EB76C | **27.0M**（≤100M 达标） |
| sys_service | app_framework=0xB891DA20 | 201.5M |

到 `app_framework` 累计 **0xB891DA20 ≈ 3.097G cycles**（M2-09 基线约 0x1104A31AA ≈ 4.566G，-32.2%）。
