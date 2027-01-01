# P1 实验：ext2 块缓存 64→512 槽（应用冷启动与重复读）（2027-01-01）

对应状态报告：`docs/status/PERF_OPT_EXT2CACHE_2027-01-01.md`。

## 改动

- `kernel/arch/x86_64/ext2_64.c`：`EXT2_CACHE_SLOTS` 64→512（64×4KB=256KB → 512×4KB=2MB kmalloc 堆），LRU 与写失效逻辑不变。目标：让 `/fonts/HepuCJK.ttf`（678KB≈170 块）在桌面首次加载后常驻，后续 UI 应用不再每进程从磁盘重读整份字体。
- `tools/perf_baseline.py`：`parse_perfio()` 改为只收完整 `key=数字`；`run_desktop()` 对 HMP 丢键补发一次（首次等 3s，未出现再补发），记录 `attempts`，计时从真正触发那次起算。

## 文件

- `fixed.diff`：相对基线 `f121e051` 的源码改动。
- `before-summary.json`：P0 初版 5 轮基线汇总（`f121e051`，cache 64）。
- `after-summary.json`：改动后同脚本 5 轮汇总（干净构建副本只替换 `ext2_64.c` 重编内核，其余镜像/账户/探针/参数不变）。
- `runs/`：改动后 5 轮完整 `raw_runs.json`、`summary.json` 与每轮带时间戳串口/qemu 日志（run3 Editor `attempts=2`，首次 HMP ctrl-e 丢键，计时从补发那次起算）。
- `gate64-shell-smp2.txt` / `gate64-desktop-smp2.txt`：改动内核镜像的门禁结果（均 PASS）。
- `clean-build.log`：干净副本 `make -C kernel/arch/x86_64` 重编日志；`kernel-sha256.txt`：本次内核 sha256/字节数。

## 前后对比（5 轮中位；TCG SMP2，无 KVM）

| 指标 | 基线 | 改动后 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 2527.8 ms | 2383.0 ms | -5.7%（波动内，不宣称） |
| Terminal 冷启动 | 1061.8 ms | 641.2 ms | **-39.6%** |
| Files 冷启动 | 1202.5 ms | 873.4 ms | **-27.4%** |
| Editor 冷启动 | 1039.0 ms | 862.4 ms | -17.0%（受第三窗口阴影 ~460ms 拖累） |
| 1MB 写 | 463 ms | 411 ms | -11.2% |
| 1MB 读 | 233 ms | 208 ms | -10.7% |
| 100 文件创建写关闭 | 2179 ms | 1989 ms | -8.7% |
| 100 文件删除 | 660 ms | 606 ms | -8.2% |
| fork+wait ×20 | 565 ms | 546 ms | -3.4%（基线均 ~28ms/次） |
| fork+exec hello ×8 | 493 ms | 537 ms | +8.9%（噪声/无收益） |

门禁：`gate64 shell smp=2: PASS`，`gate64 desktop smp=2: PASS`（使用改动内核的探针镜像，/tmp/hepu-perf-cache512.img）。

## 结论与边界

- 最大收益来自消除每个应用进程重复读 678KB CJK 字体的磁盘 I/O：Terminal 突破 P1-2 的 -25% 验收线，Files 也过线；Editor 未过 -25%，原因是首帧前第三窗口 `soft shadow slot=2 mask=1024x792 blur_r=32 passes=3` 约 460–500ms 计算，位于用户未提交 WIP 的 `user/apps/desk_shell/desk_shell.c`，按红线未触碰。
- `fsync_us` 仍为 0ms 探针分辨率；I/O 写路径未改，1MB 写等小幅变化主要来自目录/元数据/文件块缓存命中，视为初版收益。
- 5 轮墙钟极差：开机 11.8%（2383.0–2626.1），Terminal 15.6%，Files 20.1%，Editor 15.5%；仍需以 5 轮中位对照并避免把小差异当结论。
- 成本：内核常驻堆 +1.75MB（512×4KB，原 64×4KB）；低内存 128MB 门禁未单独重跑，后续需在低内存夹具复核。
