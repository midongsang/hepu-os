# M2-10d 深拆后低风险优化启动证据

- `serial_boot.txt`：默认构建（非 S4_SELFTEST）在 QEMU TCG 2 vCPU / 1024×768 / 1GB / `-nic none` 下完整串口日志；`app_framework` 累计 cycles = `0x135519BC`（324.3M），无 `[S4]` 行。
- `desktop_after_deep_boot.png`：同次启动 25 秒后桌面截图，Settings 窗口与天气卡片正常；字体从 rootfs 经批量读加载成功。
- 同最终内核另跑两次默认 quiet 启动：`0x12888CD0`（310.9M）、`0x10545104`（274.0M）；三次中位数 310.9M。`[APIC] timer calibrated` 均出现且无 `inconsistent`。
