---
title: "性能优化记录：ext2 块缓存扩容消除应用重复读字体（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: f121e051
---
# 性能优化记录：ext2 块缓存 64→512（2027-01-01）

> 对应规划：[PERF_SPRINT_PLAN_2027-01-01.md](../planning/PERF_SPRINT_PLAN_2027-01-01.md)；初版基线：[PERF_BASELINE_2027-01-01.md](PERF_BASELINE_2027-01-01.md)。
> 证据：`docs/status/evidence-perf-opt-ext2cache-2027-01-01/`。

## 1. 改动（源码）

- `kernel/arch/x86_64/ext2_64.c`：`EXT2_CACHE_SLOTS` 64→512。每槽 4KB（`kmalloc` 动态分配），缓存从 256KB 增到 2MB；LRU、写后失效、`lba` 防误命中逻辑不变。512×24B 槽表只增约 11KB BSS。
- `tools/perf_baseline.py`：串口行只解析完整 `key=数字` 对（避免 `[RESIDENT]` 插行污染统计）；HMP 丢键时补发一次并记录 `attempts`，不把丢键算成应用耗时。
- 未改用户态源码、未触碰任何未提交 WIP（包括 `desk_shell.c`、`user/Makefile`、`syscall64_full.c`）。

## 2. 动机（来自 P0 基线）

初版基线显示应用冷启动中 `HepuCJK.ttf`（3814 字形、678KB≈170 个 4KB 块）在 Terminal 冷启动中位占 439/1062ms（约 41%）。根因不是 TTF 表解析（`hui_tt_parse_into` 只读表目录，微秒级），而是每个应用进程 `hui_font_load_file()` 都用 `read()` 把整份 678KB 字体读进自己堆里；64 槽 ext2 块缓存只有 256KB，装不下整份字体，导致每个应用进程都从磁盘逐块重读（每 4KB 块还要拆 8 次单扇区 PIO 命令）。扩容到 512 槽后可容纳 CJK 字体 + DejaVu 字体 + 若干 ELF/元数据块，桌面首次加载后其余应用命中内存缓存。

## 3. 验收结果（干净副本重编内核，同镜像/探针/参数，5 轮中位，TCG SMP2）

| 指标 | 基线 | 改动后 | 变化 | 计划目标 |
|---|---:|---:|---:|---|
| Terminal 冷启动 | 1061.8 ms | 641.2 ms | **-39.6%** | -25%（达成） |
| Files 冷启动 | 1202.5 ms | 873.4 ms | **-27.4%** | -25%（达成） |
| Editor 冷启动 | 1039.0 ms | 862.4 ms | -17.0% | -25%（未达成） |
| 开机到桌面 | 2527.8 ms | 2383.0 ms | -5.7% | 未设门槛（波动内） |
| 1MB 写 / 读 | 463 / 233 ms | 411 / 208 ms | -11% / -11% | 记录 |
| 100 文件创建写关闭 / 删除 | 2179 / 660 ms | 1989 / 606 ms | -8.7% / -8.2% | 记录 |
| fork+exec hello ×8 | 493 ms | 537 ms | +8.9% | 无收益，按噪声记录 |

- 门禁：`gate64.py --mode shell --smp 2` PASS，`gate64.py --mode desktop --smp 2` PASS；证据 `gate64-*.txt`。
- 5 轮墙钟极差：开机 11.8%，Terminal 15.6%，Files 20.1%，Editor 15.5%；仍属 TCG 噪声范围，结论来自中位与一致方向。
- 内存成本：内核常驻堆 +1.75MB；低内存 128MB 夹具未单独重跑，列入后续回归检查。

## 4. 未达成项与下一步

- **Editor -17% 未达 -25%**：串口分段显示 Editor `launch`→`READY` 已缩到约 165–233ms，但 `READY`→`COMMIT first frame` 约 500ms，主要耗在桌面 `soft shadow slot=2 mask=1024x792 blur_r=32 passes=3`（3 次可分离盒式模糊，6 趟整屏像素循环，每像素整数除法）。该路径位于用户未提交 WIP 的 `user/apps/desk_shell/desk_shell.c`（当前 WIP 是 drvupd 通知，未改阴影），按“不触碰用户 WIP”红线本轮未改；待 WIP 提交后再做 P1-1（阴影 mask 缓存/复用、盒式模糊用乘法倒数替代除法或预生成）。
- **`net` 启动阶段 cycles 中位从 239M 增至 288M**：512 槽线性扫描/LRU 与首次填充拷贝增加少量首次读开销；开机墙钟中位仍下降 5.7%（波动内），暂不宣称启动收益。后续可把 ext2 缓存查找改为哈希索引再复测。
- **P1-3 文件 I/O 仍是大头**：100 文件 1.99s、1MB 写 411ms；后续独立优化 ext2 写路径/目录操作，并先核实 `fsync_us=0` 语义与 `blk_cache64` 256 扇区缓存是否值得扩容。
- **P1-2 剩余**：Settings/Tasks 冷启动尚未纳入自动化；Files ELF 冷读约 100–200ms（缓存只帮助重复读），可评估启动预取或 ELF 加载路径优化，但不得拖慢开机。
