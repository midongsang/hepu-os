# P0 性能基线证据（2027-01-01）

对应报告：`docs/status/PERF_BASELINE_2027-01-01.md`。

## 环境

- 干净构建：`git archive 2620ae56` 解出副本构建（未触碰工作区 WIP），`tools/build_perf_probe.sh` 构建探针，`tools/build_perf_image.sh` 从该副本 `base.img` 派生测试镜像。
- QEMU 6.2.0 TCG，无 `/dev/kvm`；SMP2，1024MB，`-vga std`，`-nic none`，`-snapshot`。
- `hepu-kernel64.bin` sha256 `b4230eb62709fa59d035d7316640e3084e6d2f5edbcb279ead032858ef79ea33`（1,067,128 B）。
- 测试镜像 sha256 `fe2ff0d94606491e84394470a64705fdd85b38966415292099a494ad10668ba3`。
- 探针 ELF sha256 `56f4ec408c27e4df757a5d1b05bac7b543aff9bb8cd58f2a78852b549823d144`（9408 B）。

## 文件

- `raw_runs.json`：`perf_baseline.py --runs 5` 原始 5 轮结果（桌面 boot/分阶段周期、三应用冷启动、探针各用例）。
- `summary.json`：由 `tools/perf_baseline.py` 的 `summarize()` 对 5 轮原始数据汇总（中位数与原始 values）。
- `run1..run5/serial-desk.ts.log`：每轮桌面会话串口带宿主时间戳日志；`qemu-desk.log` 为 QEMU stderr。
- `run1..run5/serial-io.ts.log`：每轮串口 shell 跑 `/bin/perf_probe.elf` 的日志；`qemu-io.log` 为 QEMU stderr。

## 重跑

```bash
# 干净副本构建内核+用户态+base.img 后：
bash tools/build_perf_probe.sh /tmp/hepu-perf-probe.elf
bash tools/build_perf_image.sh <clean>/base.img /tmp/hepu-perf.img /tmp/hepu-perf-probe.elf
TC=/home/user/Doubao/chats/38462344005044482/.toolchain/pkg/root2
DD=/home/user/Doubao/chats/38462344005044482/.toolchain/pkg/datadir
PATH=$TC/usr/bin:$PATH \
LD_LIBRARY_PATH=$TC/usr/lib/x86_64-linux-gnu:$TC/lib/x86_64-linux-gnu \
QEMU_DATADIR=$DD QEMU_MODULE_DIR=$TC/usr/lib/x86_64-linux-gnu/qemu \
python3 tools/perf_baseline.py --img /tmp/hepu-perf.img \
  --out docs/status/evidence-perf-baseline-2027-01-01 --runs 5
```

## 已知数据边界

- TCG 墙钟波动 12–29%（见报告第 3 节），5 轮未全部满足 ≤10% 门禁，本证据只作初版基线。
- run2 1MB 第 3 次迭代的 `open_us=7000[RESIDENT]` 为串口 `[RESIDENT]` 心跳行插入探针输出造成；解析器已改为只取完整 `key=数字` 对，该字段在 `summary` 中自动忽略。原始日志保留不改。
- `fsync_us` 探针观测为 0–1 ms（毫秒分辨率），不代表 fsync 已优化。
