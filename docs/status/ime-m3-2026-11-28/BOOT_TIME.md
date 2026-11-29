# M3 64 位冷启动时间（2026-11-29）

状态：已量化。这是 QEMU/TCG 合成环境计时，不是真机启动时间。

## 1. 口径

- QEMU/TCG，1024MB 内存，2 vCPU，`snapshot=on` 的 ext2 镜像，无 NIC。
- 不按菜单键，默认 5 秒菜单超时；默认项为 64 位。
- `t0` 为 QEMU 进程启动前；串口标记：
  - `HepuBoot UEFI v0.08`（bootloader banner）
  - `=== HepuOS 64-bit Kernel booting ===`（内核接管）
  - `[DESKTOP64] Desktop running`（桌面运行）
- 轮询间隔 150ms，因此各时间点分辨率约 ±150ms。
- 干净镜像 `kernel64.bin=1,263,312B`，无临时串口调试代码。

## 2. 结果

| 轮次 | bootloader banner | 内核接管 | 桌面 running |
|---|---:|---:|---:|
| 1 | 4,825 ms | 14,398 ms | 15,600 ms |
| 2 | 4,621 ms | 14,136 ms | 15,380 ms |
| 3 | 4,705 ms | 14,143 ms | 15,312 ms |

| 区间 | 最小 | 中位 | 最大 |
|---|---:|---:|---:|
| QEMU 启动 → 桌面 | 15,312 ms | 15,380 ms | 15,600 ms |
| banner → 内核 | 9,438 ms | 9,515 ms | 9,572 ms |
| 内核 → 桌面 | 1,168 ms | 1,201 ms | 1,244 ms |

**中位总启动 15,380ms；内核接管后到桌面 1,201ms。** 三次总启动跨度 288ms，属于 QEMU/TCG 的正常抖动。

## 3. 复跑与证据

```bash
bash tools/regress/boot64_time_probe.sh /tmp/hepu-boottime-clean 3
```

证据目录包含 `SUMMARY.md`、`summary.json`、`run1.tsv`–`run3.tsv`、`run1-ser.log`–`run3-ser.log`。原始运行日志：`/tmp/m3-boottime-clean.log`。

## 4. 边界

- 这不是真机启动时间；QEMU/TCG 与固件/磁盘性能不同于真实硬件。
- 桌面标记出现时尚未解锁、尚未登录，因此该数字是“到桌面运行”，不是“到可操作桌面”。
- 计时包含 QEMU 进程启动和 OVMF 固件初始化，不等于单内核启动耗时。
