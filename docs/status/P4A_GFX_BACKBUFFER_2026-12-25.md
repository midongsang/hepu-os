---
title: "P4-A 状态：gfx64 后台缓冲按模式分配与延迟回收（2026-12-25）"
status: completed
updated: 2026-12-25
owner: status
---
# P4-A 状态：gfx64 后台缓冲按模式分配与延迟回收（2026-12-25）

> 范围：[P4_GPU_DRM_EVAL_2026-12-25.md](../planning/P4_GPU_DRM_EVAL_2026-12-25.md) 的无 GPU 依赖项 P4-A。
> 依据：P4 评估结论把 64 位 virtio-gpu / DRM / virgl 转为条件触发；`gfx64` 后台缓冲只增不减是可以在当前环境独立解决的内存问题。

## 结论

**P4-A 已完成。** `kernel/arch/x86_64/gfx64.c` 的后台缓冲从“固定 1080p 下限、只向上增长、旧缓冲永不释放”改为：

- 按当前请求模式精确分配（`w*h*4`，向上取整页），不再固定预占 8.3 MB；
- 模式切换时先分配并清零新缓冲、切换渲染目标，再把旧缓冲放进 4 槽退休表；
- 旧缓冲在 **1000 个 PIT tick（1 s）宽限期**后，由下一次 `gfx64_present()` 或下一次 reserve 在 `g_gfx_lock` 内释放回 `pmm64`；
- 退休表满时保留页面并打印 `[GFX-BB] retire-full keep pages=...`，宁可暂时多占也不在无锁绘制路径可能仍在读取时立即释放。

证据：`docs/status/evidence-p4a-backbuffer-2026-12-25/`。内核 `8b903330...`，大小 1,427,872 字节（上限 1,441,792，余量 13,920，布局审计 OK）。

## 1. 修改前后

| 项 | 修改前 | 修改后 |
|---|---|---|
| 分配尺寸 | `max(1920*1080*4, w*h*4)`，最小 8.3 MB | 当前 `w*h*4` 向上取整页；1024x768 = 768 页 = 3 MB，640x480 = 300 页 = 1.17 MB |
| 缩模 | 直接复用大缓冲，不释放 | 分配小缓冲，旧缓冲进入退休表，1 s 后释放 |
| 扩模 | 新缓冲分配后旧缓冲泄漏 | 新缓冲分配后旧缓冲进入退休表，1 s 后释放 |
| 宽限期 | 无（旧缓冲永不释放） | 1000 PIT ticks = 1 s；到期且在有锁路径调用 `back_buf_reap_locked()` 时 `pmm64_free_pages()` |
| 可观测 | 仅 `[GFX-BB] pages=... w=... h=...` | 增加 `old_pages=` 与 `[GFX-BB] reclaim pages=... bytes=...` |

设计约束：绘制路径（`gfx64_blend_image` 等）在无锁状态读取 `gfx_target`，因此不能在新缓冲一就绪就立刻释放旧缓冲；延迟回收保证已在另一颗 CPU 上开始的单次绘制先完成。锁定顺序保持 `g_gfx_lock -> g_pmm_lock`，与原有 alloc 路径一致；`gfx64_present()` 在原有锁内调用 reap，不引入新锁顺序。

## 2. 验证证据

### 2.1 X11 RandR 模式切换探针（SMP1 serial shell，单内核）

在同一内核上跑既有 C6 RandR 探针（`/usr/lib/xorg/Xorg -config /etc/X11/xorg.conf` + `/bin/c6randr` + `/bin/xtest64`），串口节选：

```text
[RANDR] root_initial=1024x768
[GFX-BB] pages=00000300 bytes=00300000 old_pages=00000000 w=00000400 h=00000300   # 初始 1024x768：768 页 = 3 MB
[RANDR] set640 rc=0 xerr=0 now=640x480 mode=408
[GFX-BB] pages=0000012C bytes=0012C000 old_pages=00000300 w=00000280 h=000001E0   # 切 640x480：新 300 页 = 1.17 MB
[GFX-BB] reclaim pages=00000300 bytes=00300000                                     # 宽限期后释放旧 768 页 = 3 MB
[RANDR] restore rc=0 xerr=0 now=1024x768 mode=406
[GFX-BB] pages=00000300 bytes=00300000 old_pages=0000012C w=00000400 h=00000300   # 恢复 1024x768：新 768 页 = 3 MB
[RANDR] rr12_switch_640x480=1
[RANDR] rr12_restore_1024x768=1
[RANDR] RESULT PASS fails=0
[XTEST] done
```

截图尺寸确认：`c6_randr_initial.png` 1024×768、`c6_randr_640.png` 640×480、`c6_randr_1024.png` 1024×768；640 切换后的呈现与 XTEST 回归均有画面。恢复 1024x768 后旧 300 页保留在退休表中（探针在 1 s 内结束，未等到下一次 present 触发释放），符合延迟回收设计，不是泄漏。

### 2.2 64 位运行时门禁

- `tools/gate64.sh` 共跑 3 轮（同一新内核与镜像）：第 1、2 轮 `shell-smp2 PASS`、`desktop-smp2 PASS`，`shell-smp1` 在 `m1_smp_spin_multi.elf` 失败（`child1 worker1 enter` 后 `#PF vector=0xE error=0x4 rip=0x6405A2AB cr2=0xC8236E4B`，返回 `rc=100`），总判定 `GATE64: FAIL`；第 3 轮以 `HEPU_GATE_SKIP_BUILD=1` 复用同镜像，`shell-smp1/smp2` 与 `desktop-smp2` 全 PASS，**`GATE64: PASS`**。证据：`gate64_run1.txt`、`gate64_run2.txt`、`gate64_run3_pass.txt`。
- 为判断该 UP 失败是否为 P4-A 引入：同一新内核共 7 次 UP（3 轮 `gate64.sh` + 初次单独重跑 + 3 次独立重跑）为 **3 PASS / 4 FAIL**；把 `gfx64.c` 回退到 HEAD（内核 `c254e4f0...`）重编并注入同一镜像，UP 5 次为 **4 PASS / 1 FAIL**，失败串口签名完全相同（`child1 worker1 enter` → `#PF rip=0x6405A2AB cr2=0xC8236E4B`）。**结论：该 UP 失败在 P4-A 之前就存在，不是 P4-A 回归**；已登记 `OPEN-UP-UTHREAD-01`（P1 门禁偶发，SMP2 路径不受影响）。证据：`up_flake_trials.txt`、`up_flake_new_serial.txt`、`up_flake_old_serial.txt`、`gate64_shell1_rerun.txt`、`backbuffer_serial_excerpt.txt`。

## 3. 边界与后续

- 本次不引入 DRM/KMS/GEM 用户态 ABI，不新增 ioctl；外部接口保持 `/dev/fb0` + `FBIOPUT_VSCREENINFO`。
- `gfx64_fb_mode_set()` 在 `gfx64_back_buffer_reserve()` 返回失败（例如 4K 模式 pmm 连续页不足）时仍沿用既有行为，不自动回滚模式；这是 P4-A 之前就存在的边界，记录在此，待 P4-B 之前处理（或登记 `OPEN_BUGS.md`）。（2026-12-29 已按 `OPEN-GFX-BB-01` 修复关闭：改为事务式 prepare/commit/discard，失败回滚且不移动几何；证据见 `docs/status/evidence-fix-gfxbb-2026-12-29/README.md`。）
- 退休表上限 4 个缓冲；极端连续扩容（1 s 内 5 次以上）会走 `retire-full` 保留路径，不保证即时回收；正常 UI 模式切换远低于此频率。
- P4-B（64 位 2D virtio-gpu）与 P4-C（virgl 3D）仍按 P4 评估结论保持条件触发，不在本轮。
- 同日的 P3-2 补测尝试因宿主 CPU 竞争未得到可比较结果，详见 `P3_2_RENDER_AB_2026-12-22.md` 的 2026-12-25 记录。

## 4. 关联文档

- [P4_GPU_DRM_EVAL_2026-12-25.md](../planning/P4_GPU_DRM_EVAL_2026-12-25.md)
- [ROADMAP.md](../planning/ROADMAP.md)
- [CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)
- [P3_2_RENDER_AB_2026-12-22.md](P3_2_RENDER_AB_2026-12-22.md)
- 证据目录：`docs/status/evidence-p4a-backbuffer-2026-12-25/`