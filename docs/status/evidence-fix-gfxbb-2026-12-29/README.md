---
title: "修复证据：OPEN-GFX-BB-01 fbdev 模式切换/恢复事务式后台缓冲与失败回滚（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/gfx64.c, tools/audit_ui_layout.py
---

# 修复证据：`OPEN-GFX-BB-01`（P3，`gfx64_fb_mode_set/restore` 忽略后台缓冲扩容失败）

## 1. 问题与根因

- `HEAD` 的 `gfx64_fb_mode_set()` 先把 bochs dispi 切到目标模式并 `gfx64_set_mode()` 更新 `gfx_width/gfx_height`，随后调用 `gfx64_back_buffer_reserve(ow, oh)` 但不检查返回值，仍 `gfx64_fb_clear(0)` 并返回 0。`gfx64_fb_mode_restore()` 同样忽略 `reserve` 失败并把 `g_fb_mode_saved.valid` 清 0。
- `back_buf_reserve_locked()` 在 `pmm64_alloc_pages()` 失败时保持旧 `back_buffer/back_buf_pages`。因此内存紧张或大模式分配失败时，硬件几何已变大而后台缓冲仍是旧的小尺寸，后续 32bpp 绘制按新 `gfx_width*4` pitch/`gfx_height` 写入旧缓冲，可跨出原物理页造成内核物理页越界写。
- 同源边界：`gfx64_switch_runtime_mode()` 虽在切硬件前 reserve，但 dispi/BAR 失败回滚到旧模式时没有恢复旧缓冲；缩小时新缓冲更小，回滚后旧几何配小缓冲也会越界。`gfx64_lfb_map_cover()` 原实现忽略 `vmm64_map_page()` 失败并直接推进 `g_lfb_map_bytes`，低内存下跨页表边界切大模式可能留下未映射 LFB 页。
- 未修对照 QEMU/OVMF SMP2 `-m 128` 实测：空闲页压到 1802 页（目标 1920×1091 需 2046 页）时 `FBIOPUT_VSCREENINFO` 仍返回 0，`FBIOPUT/FBIOGET` 回读变为 1920×1091，`[GFXBB] RESULT: FAIL`（见 `serial-prefix.txt`）。

## 2. 修复内容

- `kernel/arch/x86_64/gfx64.c` 引入事务式后台缓冲 `back_buf_plan_t`：`back_buf_plan_prepare_locked()` 只按目标尺寸分配并清零连续页，不改当前 `back_buffer`；`back_buf_plan_commit_locked()` 才切换全局缓冲并把旧缓冲送入退休表；`back_buf_plan_discard_locked()` 释放未提交的预备页。旧 `back_buf_reserve_locked()`/`gfx64_back_buffer_reserve()` 保留为一次 prepare+commit 兼容包装。
- `gfx64_fb_mode_set()`：先 prepare 目标后台缓冲；分配失败立即返回 -1（`FBIOPUT_VSCREENINFO` 原有路径映射为 `EINVAL(-22)` 并释放刚取得的 FB owner），硬件模式不动。`gfx64_dispi_try_mode()` 或 `gfx64_lfb_map_cover()` 失败时，用 `gfx64_dispi_try_mode(old_w, old_h)` 回滚硬件并 discard 预备页。只有全部成功后才保存原模式几何、提交缓冲、`gfx64_set_mode()` 与清屏；扩容时先提交新缓冲再更新几何，缩小时先更新几何（旧大缓冲仍够用）再提交，避免“新几何配小缓冲”窗口。
- `gfx64_fb_mode_restore()`：先 prepare 存档模式所需缓冲，失败直接返回 -1 并保持 `g_fb_mode_saved.valid=1` 供下次重试；dispi/LFB 映射失败会 discard、回滚当前硬件模式并同样保持 `valid=1`；成功提交后才清 `valid`。
- `gfx64_lfb_map_cover()` 改为返回成功/失败，逐页推进 `g_lfb_map_bytes` 仅在映射成功前缀上；失败不再误认为整个区间已映射。
- `gfx64_switch_runtime_mode()` 同步改用 plan prepare/commit/discard；dispi/BAR/LFB 映射失败均 `gfx64_dispi_apply(old_w, old_h)` 回滚并 discard，保留原有 `[GFX64] lfb map pages=... fail=...` 串口字段。`tools/audit_ui_layout.py` 对应静态审计 needle 更新为 `if (back_buf_plan_prepare(w, h, &plan) != 0) return -5;`；未改 syscall 层 owner 逻辑，未触碰 WIP。

## 3. 验证

- 基线 `b415bf9a` 干净 `git archive HEAD` 副本 `/tmp/hepu-gfxbb-verify` 应用 `gfxbb-fix.diff`：64 位内核 `make -C kernel/arch/x86_64 -j2` rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,656 B（md5 `b1c017bd5f9d65e4a70dde24406dc4af`）；用户态 rc=0、3 warnings/0 errors；gnu-efi/hepboot UEFI rc=0；`python3 tools/audit_ui_layout.py` PASS（0 error/0 warning）。未修对照 HEAD 内核 1,065,912 B（md5 `d68bcc94a37f80e7ba7a9a8881abb876`）。
- QEMU/OVMF 128MB SMP2 `-vga std -nic none`（干净 OVMF_VARS，unix monitor/serial，临时探针仅存在于 `/tmp` 验证树与镜像，非产品提交）：
  - 低内存夹具：探针 fork 3 个子进程各 `mmap` 并逐页触达 61MB，父进程轮询 `SYS_LNX64_SYSINFO` 空闲页直至 `<=1900` 页（子进程保持存活，不执行 kill）；随后请求 `FBIOPUT_VSCREENINFO` 1920×1091（需 2046 页）并回读。
    - 未修对照：`mem1 free_pg=1802`，`lowmem_put1920x1091 put_r=0`，`lowmem_get 1920x1091`，`checks_fail=1`，`RESULT: FAIL`，无 fault；证明模式已变大而缓冲分配失败被忽略。
    - 修复版：`mem1 free_pg=1784`，`lowmem_put1920x1091 put_r=-22`，`lowmem_get 1920x1080`，`checks_fail=0`，`RESULT: PASS`，无 fault；证明失败被传播为 EINVAL、几何保持原值。
  - 常规切换回归（修复版，无内存压力）：1920×1080→1920×1200 PUT/GET 成功；→1600×900（缩小）PUT/GET 成功；→1920×1080 PUT/GET 成功；`[GFXBB] RESULT: PASS`，退出时 `[FB] mode restored on exit` / `[FB] owner released on exit`，无 fault（见 `serial-fix-mode.txt`）。
- 串口文件均去除 `\r` 并把非可打印控制字符替换为 `?`；完整哈希、尺寸与命令摘要见 `build-summary.txt`。

## 4. 证据文件

- `gfxbb-fix.diff`：`HEAD` 到修复版本 `kernel/arch/x86_64/gfx64.c` 与 `tools/audit_ui_layout.py` 差异。
- `gfxbb_lowmem_probe.c`、`gfxbb_mode_probe.c`：低内存失败夹具与常规模式切换回归探针源码（临时夹具，未纳入产品代码）。
- `run_probe.py`：QEMU/OVMF SMP2 `-nic none` 启动并执行 `/bin/gfxbb_probe.elf` 的取证脚本（`NETPROBE_IMGDIR`/`NETPROBE_RUN`/`QEMU_MEM` 控制）。
- `serial-prefix.txt`：未修对照低内存 FAIL 串口。
- `serial-fix.txt`：修复版低内存 PASS 串口。
- `serial-fix-mode.txt`：修复版常规扩容/缩小/恢复 PASS 串口。
- `build-summary.txt`：干净构建、内核/镜像/探针哈希与运行摘要。

## 5. 状态与边界

- `OPEN-GFX-BB-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 4 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证覆盖 64 位内核 QEMU/OVMF SMP2 低内存分配失败拒绝（`set` 路径）与常规扩容/缩小/退出恢复；`restore` 分配失败分支通过源码路径（prepare 失败返回 -1 且不清 `valid`）与常规模块回归核对，未单独构造“切模式后压低内存再触发退出恢复失败”的运行夹具；未跑 32 位/真机/未 push。
- 主工作区未提交的 drvupd WIP 与 `docs/README.md` 保持未暂存未提交。
