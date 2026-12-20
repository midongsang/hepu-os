# M5-01 xash3d de_dust 首帧证据（2026-12-21）

- 运行配置：QEMU TCG 2 vCPU，`-m 2048`，`img65map.img`（3.1GB 可启动盘，ext2 分区偏移 6656000）；内核为清理后最终构建 `hepu-kernel64.bin`（1,368,960 B）。
- `serial_xash_de_dust_2g.log`：完整串口日志（108K）。关键行：`>map de_dust`、`Spawn Server: de_dust`、`loading maps/de_dust.bsp`、`0 entities inhibited`；`Could not load model` 0 次、`Host_Error` 0 次。
- `shot_menu.png`：Xash 主菜单（确认窗口/GL 正常）。
- `shot_console_map_de_dust.png`：控制台输入 `map de_dust`。
- `shot_de_dust_first_frame.png`：Spawn 后 150s 抓屏，de_dust 场景首帧（非黑采样 1300/3072）。

边界：1GB 内存下同镜像/内核加载到 `sprites/shadow_circle.spr` 后用户态 `_Mem_Alloc` OOM，fork 因物理页耗尽失败；2048MB 通过。仅到地图首帧与持续渲染，未逐项验证可玩输入流程，不算 M5 完成。
