---
title: "F0 状态：干净 G2 基线镜像修复与 SMP2 两连跑验证（2026-12-22）"
status: active
updated: 2026-12-22
owner: status
---
# F0 状态：干净 G2 基线镜像修复与 SMP2 两连跑验证（2026-12-22）

> 范围：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md) 的 **F0 干净基线镜像** 与 [P3_PERF_BASELINE_PLAN_2026-12-22.md](../planning/P3_PERF_BASELINE_PLAN_2026-12-22.md) 的测试基座。原始 `hepu-g2.img` 保持不变；修复、注入与两轮验证都在副本上完成。

## 结论

**F0 完成。** 从原始 `hepu-g2.img` 的根分区副本修复 ext2 元数据并清除恢复出的异常硬链接，注入仓库当前 `xash-session.sh` 与重新构建的 32 位帧探针后：

- 修复后的干净 rootfs `e2fsck -fn` 退出码 0、0 错误；镜像烧回后根分区与 `rootfs-final.ext2` 逐字节一致。
- **同一镜像不重新 dd 根分区，连续两轮 SMP2（2048 MB）G3 门禁均 PASS**：613.1 s / 566.4 s，35 / 29 帧 `[FRAMESTAT]`，两轮都出现 `frame probe=/usr/lib/xash-frame-probe.so`，0 次 `invalid ELF header` / `cannot be preloaded`。
- 两轮结束后镜像内探针仍是 inode 12165 / 13744 字节，sha256 与 fresh build 一致，未被日志写覆盖；脚本 sha256 也与仓库一致。
- 验证完成后已把 `hepu-g2-clean.img` 恢复为验证前的原始干净镜像（sha256 `4dc973ce…`），供后续 P3-1/P3-2 复制使用。

## 1. 根因与修复

原始根分区 `e2fsck -fn` 报告 3340 行错误（详见 `docs/status/evidence-p3-2026-12-22/rootfs_e2fsck_summary.txt`）：

1. **目录互链**：`/var/log/hepu/20261220.log` 与 `/usr/lib/i386-linux-gnu/dri` 共用 inode 12133；`dri/swrast_dri.so`（27 MB）是 32 位软件 GL 的驱动文件。修复前先用 `debugfs unlink` 移除坏日志目录项，保留 `dri` 目录与 `swrast_dri.so`，再 `e2fsck -fy`。
2. **busybox inode 损坏**：inode 13（`/bin/busybox`）从逻辑块 #524 起大量非法块号并清除；`xash-session.sh` 已注明 busybox 在 HepuOS 上原本不可执行，不影响门禁路径。
3. **隐藏的普通文件硬链接**：`e2fsck` 把普通文件硬链接视为合法，不会报错，但 HepuOS 侧重写/删除其中一个路径会破坏另一个路径。扫描恢复副本发现 5 组重复 inode：
   - `5675`：`/bin/glxvis` == `/root/hlds2/engine.log`（engine log 已覆盖 glxvis，glxvis 为无引用残留）；
   - `12161`：`/tmp/.xash_id` == `/var/log/hepu/20261221.log`；
   - `6428`：`/root/.cache` == `/usr/bin/quick-session.sh`（合法 quick-session 脚本被多链到 `.cache`）；
   - `12157`：`/var/log/hepu/.cursor` == `.fontcache/Trebuchet MS_26_500_ft2_font.bmp`（2 字节坏缓存）；
   - `1371`：`/usr/bin/perl` == `/usr/bin/perl5.36.0`（发行版合法硬链接，保留）。
   清理前四组异常项（移除损坏/陈旧项与坏字体缓存，保留 `quick-session.sh`、`/tmp/.xash_id` 和日志目录），保留 perl 合法链接；清理后全盘重复 inode 只剩 perl 一组。
4. 注入仓库当前 `rootfs/usr/bin/xash-session.sh`（inode 1322，6483 字节，sha256 `467ed283…`）与按 `tools/build_frame_probe.sh` 重建的 `/usr/lib/xash-frame-probe.so`（inode 12165，13744 字节，sha256 `c43cb272…`）。注入后再跑 `e2fsck -fn` 为 0 错误。

最终镜像：`/home/user/Doubao/chats/38452875115179010/.m5work/f0/hepu-g2-clean.img`（3,227,881,472 字节，sha256 `4dc973ce05f262a80523c89a65de2bbf6236bf21958217b379438e18a5d27372`）。镜像含本地版权资源，不入库、不进默认 CI；构建记录见 [build_info.txt](evidence-f0-2026-12-22/build_info.txt)。

## 2. 两连跑验收

| 轮次 | 结果 | 总耗时 | `[FRAMESTAT]` 帧数 | 全部帧 period p50 / p95 | 全部帧 swap p50 / p95 | 探针加载/异常 |
|---|---|---|---|---|---|---|
| 第 1 轮 | PASS | 613.1 s | 35 | 7692 / 89218 ms | 6314 / 8170 ms | `frame probe=/usr/lib/xash-frame-probe.so`；0 异常 |
| 第 2 轮 | PASS | 566.4 s | 29 | 7293 / 89777 ms | 6128 / 8881 ms | `frame probe=/usr/lib/xash-frame-probe.so`；0 异常 |

两轮 `summary.json` 的 `serial_hygiene` 均为 0（PANIC/#PF/#GP/Host_Error/Could not load model/LLVM ERROR），均包含 `quit_direct_via_f10`、桌面恢复与恢复后输入检查。两轮详情分别见 `run1_report.txt` / `run2_report.txt` 与对应 `run*_perf_probe.json`。

两轮后镜像内检查（详见 [postrun_checks.txt](evidence-f0-2026-12-22/postrun_checks.txt)）：

- 探针：inode 12165，0644，13744 字节，sha256 `c43cb272…`，ELF32 shared object，与 fresh build 完全一致。
- 脚本：sha256 `467ed283…`，与仓库一致。
- 串口日志无 `invalid ELF header` / `cannot be preloaded`；两轮均出现探针加载标记。

## 3. 边界与遗留

- **运行后 rootfs 仍有一处 guest 写日志留下的目录项**：两轮结束后 `e2fsck -fn` 仅剩 `/root/hlds2/engine.log` 指向已释放 inode 5687（第 2 轮另多 1 个 free inode count 偏差）。这是客机自身创建/删除 `engine.log` 的文件系统语义边界，不是探针/脚本被覆盖，也不影响两轮门禁；后续性能采集建议每次 A/B 配置都从 pristine `hepu-g2-clean.img` 复制一份再跑，不要把已跑过门禁的镜像继续当干净基线。
- 原始 `hepu-g2.img` 未改写；本次未重建整个 rootfs，只在修复后的副本上消除既有元数据损坏与异常硬链接。`/bin/glxvis` 已损坏且全仓无引用，直接移除；`/bin/busybox` 由 fsck 清除，沿用既定“不可执行、不在门禁路径”的事实。
- 两轮耗时/帧数只用于验证测试基座稳定，不替代 P3-0 基线结论，也不作为性能优化收益。

## 4. 证据与下一步

证据目录：`docs/status/evidence-f0-2026-12-22/`（修复日志、注入日志、镜像 sha256、两轮 report/summary/perf_probe/serial、两轮后校验）。下一步 **P3-1 可观测噪声清理**，使用本 F0 干净镜像复制件做前后串口行数与门禁对比。