---
title: P4 GPU/DRM/显存评估
status: evaluated
date: 2026-12-25
scope: 64 位 gfx64 显示后端、virtio-gpu、DRM/KMS/GEM、virgl
decision: P4-B/C 暂不实现、条件触发；P4-A（gfx64 后台缓冲回收）已于 2026-12-25 完成
evidence: docs/status/evidence-p4-gpu-eval-2026-12-25/
---

# P4 GPU/DRM/显存评估（2026-12-25）

## 1. 结论

**当前不实现 64 位 virtio-gpu / DRM/KMS / GEM / virgl。P4 从“下一项”改为“条件触发、后置”，不占用当前主线。**

理由不是“GPU 没用”，而是三条前提在当前环境都不成立：

1. **当前测试环境没有硬件虚拟化、没有宿主 GPU**：QEMU 6.2 TCG、宿主 2 vCPU、无 `/dev/kvm`、无 `/dev/dri`；工具链 QEMU 的 `virtio-vga-gl`/`virtio-gpu-gl-pci` 均报 `missing object type 'virtio-gpu-gl-device'`，且无 `libvirglrenderer`。
2. **瓶颈在 CPU 光栅化，不在最后一步显示拷贝**：既有基线中 gameplay 帧间隔 p50 约 4.66–4.67 s，`swap_ms` p50 约 4.51–4.52 s（占 96.5–96.9%），vCPU0 97.3%、vCPU1 1.9%。llvmpipe 在 CPU0 上完成光栅化后，`SDL_GL_SwapWindow` 才进入 fbdev/LFB 呈现；2D virtio-gpu 只能替换/卸载呈现与 blit，无法加速占大头的 llvmpipe 软件光栅化。
3. **旧 32 位 `gfx_virtio.c` 不是可直接参考的可用实现**：实测在 QEMU `virtio-gpu-pci`（现代 PCI）上探到设备但 `IO base=0x0`、`host features=0x0`、`invalid queue size`；换 `-vga virtio`（transitional legacy I/O）后 `IO base=0x8`、`host features=0xFF00`，仍 `invalid queue size`，最终回退 VBE。它还是 32 位物理 PFN 队列的 legacy virtio、present-only 2D 实现，不能直接移植为 64 位后端，也不能当 3D 加速。

因此 64 位继续以 `gfx64` 的 LFB/dispi + 后台缓冲为稳定路径；GPU 只在有 KVM/真机 GPU 或带 virgl 的 QEMU 后再评估。**2D 显示与 virgl/3D 分开验收，不把 2D 出画冒充 3D 加速。**

> 2026-12-25 补充：无 GPU 依赖的 **P4-A 已完成**（`gfx64` 后台缓冲按当前模式精确分配，旧缓冲 1 s 宽限期后延迟释放；RandR 1024×768↔640×480 切换实测 768 页→300 页→768 页并回收旧 768 页，`RESULT PASS`；`gate64.sh` 第 3 轮 `GATE64: PASS`（前两轮 UP `m1_smp_spin_multi` 既有偶发失败，旧内核对照同样复现，已登记 `OPEN-UP-UTHREAD-01`））。P4-B/C 结论不变，仍条件触发。详见 [P4-A 状态](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)。

## 2. 环境与源码事实

| 项 | 实测/源码事实 | 证据 |
|---|---|---|
| QEMU | `6.2.0 (Debian 1:6.2+dfsg-2ubuntu6)` | `env_probe.txt` |
| 虚拟化/GPU | `host_nproc=2`，`/dev/kvm` 无，`/dev/dri` 无 | `env_probe.txt` |
| 2D 设备 | `-device help` 有 `virtio-gpu-pci`、`virtio-vga`、`virtio-gpu-device`、`virtio-gpu-gl-pci`、`virtio-vga-gl` | `env_probe.txt` |
| 3D | `virtio-vga-gl`/`virtio-gpu-gl-pci` 初始化对象缺失，无 virglrenderer 库 | `env_probe.txt` |
| 64 位图形 | `gfx64_set_mode()` 固定注册 `lfb_backend`，可选 `display_mirror_backend`；后台缓冲由 `pmm64_alloc_pages` 分配，`back_buf_reserve_locked` 只向上增长不释放旧缓冲；无 DRM/KMS/GEM/virtio-gpu | `kernel/arch/x86_64/gfx64.c` |
| 32 位旧 virtio-gpu | `kernel/gfx/gfx_virtio.c`（973 行）为 legacy virtio-pci I/O 端口 + 32 位物理 PFN 队列，静态 vq 4×4096 与约 8.3 MB 帧缓冲；`fill_rect/put_pixel/draw_char` 仍写软件缓冲，仅 `present()` 调 `TRANSFER_TO_HOST_2D`+`FLUSH`；64 位构建以 `GFX32_IN_64` 排除 `kernel/gfx/*` | `kernel/gfx/gfx_virtio.c`、`kernel/arch/x86_64/Makefile` |
| `/dev/fb0` | mmap 直接映射 LFB 物理区间，无 DRM 设备节点/对象模型 | `kernel/arch/x86_64/fs_mm_sys.c` |

### 2.1 旧 32 位 virtio-gpu 驱动实测

用当前 32 位内核（`build_v250/kernel.elf`）和干净测试盘，启动参数只改显示设备，其余 `-m 256 -display none`、`hepu.kunit=1`：

| QEMU 设备 | 串口关键行 | 结果 |
|---|---|---|
| `-vga none -device virtio-gpu-pci` | `found virtio-gpu at bus=0 dev=3` → `IO base=0x0` → `host features=0x0` → `invalid queue size` → `failed to init control vq` | 回退 VBE；`[KTEST] RESULT: ALL PASS`（仅 KUnit，不涉及出画） |
| `-vga virtio` | `found virtio-gpu at bus=0 dev=2` → `IO base=0x8` → `host features=0xFF00` → `invalid queue size` → `failed to init control vq` | 回退 VBE；`[KTEST] RESULT: ALL PASS` |

说明：`virtio-gpu-pci` 是现代 PCI（无 legacy I/O BAR），旧驱动读不到 I/O 基址与特性；`virtio-vga` 虽提供 legacy 窗口，驱动仍在队列初始化失败。旧驱动在现有 QEMU 上连初始化都未通过，不能作为 64 位移植的“已存在参考实现”，只能作为协议字段的历史参考。

## 3. 候选路线评估

| 路线 | 能解决什么 | 不能解决什么 | 当前判断 |
|---|---|---|---|
| 保持 `gfx64` LFB/dispi | 稳定 2D 出画、模式切换、`/dev/fb0`、现有 Xorg/Xash 路径 | 后台缓冲只增不减、无多缓冲/对象回收、呈现全走 CPU memcpy | 保留为默认和回退路径 |
| 64 位 virtio-gpu 2D（现代 PCI/MMIO queue） | 可能减少 guest 中呈现/blit 的 CPU 拷贝，把 `TRANSFER_TO_HOST_2D`/`FLUSH` 交给设备 | 不加速 llvmpipe 光栅化；TCG 下 virtqueue 命令本身由宿主软件模拟，收益可能接近零甚至为负；无 device 时仍需 LFB 回退 | **暂不实现**；有 KVM/真机 GPU 后再做，2D 独立验收 |
| DRM/KMS + GEM | 标准对象/帧缓冲生命周期、显存回收、多缓冲、为 virtio-gpu 提供接口 | 当前 LFB 驱动无 GEM；需要新子系统、用户态 ioctl 与 `/dev/dri/card0`，工作量大；在 TCG 下不改变光栅化瓶颈 | **不先做完整 DRM/KMS**；可把“后台缓冲可回收/多缓冲”作为独立小项在 `gfx64` 内先做（见 P4-A），不改用户态 ABI |
| virgl 3D | 把 GL 光栅化卸载给宿主 GPU | 当前 QEMU 无 virglrenderer、无 KVM、无宿主 GPU，无法构建/验证；需要 guest 内核 DRM + virtio-gpu + virgl 命令流 | **当前不可做也不可验证**；仅条件触发，3D 独立验收 |

## 4. 条件触发与验收口径

只有满足以下任一条件才重新启动 P4：

- 有 KVM 或真机 GPU：`/dev/kvm` 可用，或真机具备受支持的 GPU/DRM 驱动与可测帧率；
- 或在 QEMU 中可加载 `virtio-vga-gl`/`virtio-gpu-gl-pci` 且存在 virglrenderer，可实际创建 GL 上下文。

重启时按阶段推进，每阶段必须有前后证据，失败可回退到 LFB：

| 阶段 | 内容 | 验收 |
|---|---|---|
| P4-A（不依赖 GPU，**2026-12-25 已完成**） | `gfx64` 后台缓冲/显示缓冲对象化：可释放旧缓冲、支持至少双缓冲与 worst-case 显存统计；不新建 DRM 用户态 ABI | 验收已满足：按当前模式精确分配（1024×768 768 页/3 MB、640×480 300 页/1.17 MB），缩/扩模均进入 4 槽退休表并在 1 s 后由 present/reserve 释放；RandR 切换 + XTEST `RESULT PASS`，shell-smp2/desktop-smp2 PASS；证据 `docs/status/evidence-p4a-backbuffer-2026-12-25/`。未做 `/proc/meminfo` 图形专用计数，回收通过 `[GFX-BB] reclaim` 串口计数验收 |
| P4-B（2D virtio-gpu） | 现代 virtio-pci（MMIO/PCI capabilities，非 legacy I/O）控制队列 + cursor 队列；`RESOURCE_CREATE_2D`/`ATTACH_BACKING`/`TRANSFER_TO_HOST_2D`/`FLUSH`；GEM-like 资源回收；无设备时回退 LFB；与 virgl 严格分离 | 同分辨率同场景 A/B：帧间隔 p50/p95、`swap_ms`、vCPU0/vCPU1 占用、资源回收计数；必须至少不劣于 LFB，且失败自动回退；不宣称 3D 加速 |
| P4-C（virgl 3D） | 仅在有 virglrenderer 的环境做；DRM/KMS/GEM + virtio-gpu virgl 命令提交 | GL 客户端（如 Xash3D GLX）实际出画，独立帧率/CPU 证据；与 P4-B 2D 结果分开报告 |

## 5. 不做清单

- 不把旧 32 位 `gfx_virtio.c` 原样包进 64 位；不在现代 PCI 设备上依赖 legacy I/O 端口。
- 不在没有 virgl 的环境里用 2D `TRANSFER/FLUSH` 宣称“GPU 加速/3D 加速”。
- 不为“接口好看”先铺完整 DRM/KMS/GEM 用户态 ABI 而没有真实设备/性能需求驱动。
- 不用 GPU 评估阻塞当前软件渲染路径的 P3-2 补测与性能收尾。

## 6. 下一步

**P4-A 已完成（2026-12-25）**，证据 `docs/status/evidence-p4a-backbuffer-2026-12-25/`，状态见 [P4A_GFX_BACKBUFFER_2026-12-25.md](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)；P4-B/C 保持条件触发。

主线回到 **P3-2 未跑项**：`ShadowFB=false` 与 `640×480` 各至少 2 轮 gameplay A/B（同 `LP_NUM_THREADS=2` 口径，记录帧间隔 p50/p95、`swap_ms`、vCPU 占用、门禁结果；无收益即记录并回退）。2026-12-25 当日已构造变体镜像并尝试，但宿主 CPU 争用（`run_delay_usec` 约 37%，同一旧镜像 `xorg ready` 从 23.1s 退化到 47.2s）使 control 轮 map_load 在 900s 超时，未取得有效数据；已登记到 [P3-2 状态](../status/P3_2_RENDER_AB_2026-12-22.md) 第 4 节，待宿主空闲后按 1800s 超时重跑，不把这次失败当作系统回归。

## 7. 关联文档

- [P4A_GFX_BACKBUFFER_2026-12-25.md](../status/P4A_GFX_BACKBUFFER_2026-12-25.md)（P4-A 状态与证据）

- [CAPABILITY_ROADMAP_2026-12-22.md](CAPABILITY_ROADMAP_2026-12-22.md)
- [ROADMAP.md](ROADMAP.md)
- [PERF_BASELINE_2026-12-22.md](../status/PERF_BASELINE_2026-12-22.md)
- [P3_2_RENDER_AB_2026-12-22.md](../status/P3_2_RENDER_AB_2026-12-22.md)
- [P2_MULTICORE_PERF_2026-12-22.md](../status/P2_MULTICORE_PERF_2026-12-22.md)
- 证据目录：`docs/status/evidence-p4-gpu-eval-2026-12-25/`