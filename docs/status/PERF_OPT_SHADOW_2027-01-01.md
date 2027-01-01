---
title: "性能优化记录：桌面首帧软阴影模糊热路径（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-01
owner: status
based_on: 75b768c7
---
# 性能优化记录：桌面首帧软阴影模糊热路径（2027-01-01）

> 对应规划：[PERF_SPRINT_PLAN_2027-01-01.md](../planning/PERF_SPRINT_PLAN_2027-01-01.md) P1-1（首帧软阴影热点）。
> 证据：`docs/status/evidence-perf-opt-shadow-2027-01-01/`。

## 1. 问题

`user/apps/desk_shell/desk_shell.c` 的 `soft_shadow_phys()` 为窗口/面板生成软阴影掩膜时：

- 3 遍盒式模糊（水平+垂直各 3 次）每个像素执行一次运行时 64 位除法 `sum / n`（TCG 下极慢）；
- `sh_u8_box_v()` 按列遍历，垂直滑窗跨 `mw` 步长访问整幅掩膜，缓存不友好；
- 阴影像素混合使用 `blend_rgb()`，每像素再做 3 次 `/255` 除法。

Editor 冷启动中第三窗口（`slot=2 mask=1024x792 blur_r=32 passes=3`）的 `READY` 到首帧约 435ms，其中阴影掩膜计算占约 372ms。

## 2. 改动（仅 `user/apps/desk_shell/desk_shell.c`）

- `sh_u8_box_h()/sh_u8_box_v()` 用 Q32 倒数乘法表 `g_sh_recip[128]` 把 `/n` 替换为 `(sum * recip[n]) >> 32`；已逐值验证 `n=1..89、sum<=255*n` 时与 floor 除法结果完全一致。
- `sh_u8_box_v()` 改为行优先滑窗：维护 `colsum[mw]`（通过 `SYS_BRK` 堆 scratch 扩容），每行连续读写，消除按列跨步长访问。
- `soft_shadow_phys()` 的阴影混合对黑色 alpha 混合直接算 `dst_channel * (255-a) / 255`，用精确无除法公式 `(v + 1 + (v >> 8)) >> 8` 替换 `blend_rgb()` 的 3 次除法。
- 阴影槽缓存键、3 pass 次数、blur 参数、混合公式与视觉结果均保持不变；未改内核、未改字体/缓存/文件系统。

## 3. 验证（干净 worktree，同镜像/同探针/同参数，5 轮中位，QEMU 6.2 TCG SMP2）

修复前基线为 `75b768c7`；修复后仅替换 `udesk64.elf`，内核与镜像构建参数一致。

| 指标 | 修复前 | 修复后 | 变化 |
|---|---:|---:|---:|
| Editor 冷启动到首帧 | 574.4 ms | 294.3 ms | **-48.8%** |
| Editor READY→首帧 COMMIT | 435 ms | 153 ms | **-64.8%** |
| Editor READY→阴影掩膜日志 | 372 ms | 98 ms | **-73.7%** |
| Terminal 冷启动到首帧 | 412.0 ms | 250.8 ms | **-39.1%** |
| Files 冷启动到首帧 | 603.4 ms | 383.9 ms | **-36.4%** |
| 开机到桌面 | 1539.1 ms | 1402.0 ms | -8.9%（TCG 同轮对照，仅记录） |

- 说明：本轮前后对照在同一宿主会话连续跑完（5 轮基线 + 5 轮优化后），中位可信；与更早的 `PERF_BASELINE_2027-01-01.md` 绝对值因宿主 TCG 速率不同不可直接横比。
- 视觉一致性：同镜像同场景 QEMU `screendump` 1024×768 前后逐像素对比 `diff_pixels=0 bbox=None`（`screenshot-diff.txt`）。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`gate64.py --mode shell --smp 2` PASS（`gate64-desktop-smp2.txt`、`gate64-shell-smp2.txt`）。
- 构建：干净 worktree `make -C user -j` rc=0（`build-user.log`）；未改内核，`hepu-kernel64.bin` 哈希与 `75b768c7` 基线一致（`hashes.txt`）。
- 5 轮原始串口/qemu 日志在 `before-runs/`、`after-runs/`，汇总在 `before-summary.json`、`after-summary.json`。

## 4. 边界与下一步

- 本项只优化阴影掩膜计算与阴影混合热路径，未改拖动/缩放脏区、壁纸预缩放/毛玻璃缓存（P1-1 其他子项，后续按需要推进）。
- 未单独重跑低内存 128MB 夹具；scratch 内存相比原来只增加 `colsum`（`mw` 个 uint32，约 4–7KB，随最大窗口宽度单调增长）。
- `sh_u8_box_v` 的 `colsum` 分配失败时沿现有逻辑回退无阴影，不崩溃、不写越界。
