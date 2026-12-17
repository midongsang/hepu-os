# M2-10c 默认 quiet 启动证据

- `serial_boot.txt`：默认构建（非 S4_SELFTEST）在 QEMU TCG 2 vCPU / 1024×768 / 1GB / `-nic none` 下完整串口日志；`app_framework` 累计 cycles = `0x1C29CBB4`（472.5M），无 `[S4]` 行。
- `desktop_after_clean_boot.png`：同次启动 10 秒后桌面截图，桌面与 Settings/天气卡片正常。