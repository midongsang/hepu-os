---
title: M2-03 运行时改模式（fbdev FBIOPUT_VSCREENINFO）证据
status: passed
date: 2026-12-14
owner: m2
---

# M2-03：fbdev 运行时改模式

## 结论

| 验收项 | 结果 | 证据 |
| --- | --- | --- |
| SDL 请求 640×480 后整屏变成 640×480，无左上角贴图、无黑边 | 通过 | `fullscreen_640x480.png`（640×480 全橙） |
| 中途不再出现"探完模式停在最大分辨率"的多余切换 | 通过 | `serial_fullscreen.txt` 只有一次 `[GFX64] Mode set: 0x280x0x1E0` |
| 进程退出后显示模式恢复 1024×768 | 通过 | `after_exit_1024x768.png`（1024×768，全黑=已清场，无橙色残留） |
| 退出后桌面自动重绘 | 未覆盖 | 本轮自动化会话停在 pre-desktop shell，桌面主循环没起（见下） |

屏幕尺寸与像素取样：

- 全屏图 640×480，`(0,0)`、`(1,1)`、`(320,240)`、`(638,478)`、`(639,479)` 全为 `(255,128,0)`。
- 退出后图 1024×768，整屏单色 `(0,0,0)`，没有任何橙色残留。

## 探针

`user/apps/linux_m1/sdlfb.c` 同一份源码编两个产物：

- `m1_sdlfb.elf`：填一帧后死循环持有前台 → 拍全屏图。
- `m1_sdlfb_once.elf`（`-DSDLFB_EXIT_AFTER_FRAME`）：填一帧后 `exit(0)` → 验恢复。

## 这一轮真正修掉的三个内核缺陷

1. **`bits_per_pixel` 取错字段**
   `FBIOOPUT_VSCREENINFO` 只拷前 3 个 `u32` 时，`want[2]` 是 `xres_virtual` 不是 bpp。
   SDL 请求 640×480 时内核以为 bpp=640，直接 `EINVAL`。`fb_var_screeninfo` 里
   `bits_per_pixel` 是第 7 个 `u32`（偏移 24），现在读 `want[6]`。

2. **`FB_ACTIVATE_TEST` 被当成真切换**
   SDL 1.2 的 `FB_CheckMode` 会用 `activate = FB_ACTIVATE_TEST(2)` 连试
   `1600×1200 → 320×200` 一整串尺寸来"问内核这个模式行不行"。内核以前无视
   `activate` 真去切，最后停在 1600×1200；而内核页表只覆盖启动时 1024×768 的
   3MB 显存，写 `0xFD300000` 直接 PANIC-0E（`CR2=0xFD300000`，PTE=0）。
   现在 `activate` 在偏移 84（`want[21]`），TEST 只校验参数、不碰硬件。

3. **运行中切到更大模式时 LFB 没补页表**
   `gfx64_init_from_bootloader()` 只按启动模式的 `h*pitch` 建映射。补了
   `gfx64_lfb_map_cover()`：切模式后按新几何把新增显存页追加进内核页表
   （`g_lfb_map_bytes` 记录已覆盖范围，缩小不回收）。

4. **接管前台不清场**
   `mmap("/dev/fb0")` 首次接管时整屏清黑；`gfx64_fb_mode_set()` 切完也清一次。
   之前没人画的区域会留着上一帧桌面像素（M2-02 截图右上角的标题栏残影）。

## 退出路径

`sys_exit`（owner 是本进程）→ `gfx64_fb_mode_restore()` → 用同样一层模式栈切回
`1024×768` 并清屏 → 再 `desk_fb_owner_release()`。串口顺序：

```
[SDL] filled, holding
[GFX64] Mode set: 0x400x0x300x0x20 pitch=0x1000 fb=0xFD000000
[FB] mode restored on exit
[FB] owner released on exit
```

## 已知边界

- 只在有 bochs dispi 的 QEMU 上验证。真机没有 dispi 时 `gfx64_dispi_try_mode()`
  返回 -1 → ioctl `EINVAL` → SDL 认为模式设不了。路线里的"无 dispi 退居中+黑边"
  还没做（OPEN-FB-01）。
- 退出后的桌面重绘依赖桌面 16ms 主循环无条件重画；本轮自动化跑在 pre-desktop
  shell（桌面主循环未启动），所以截图是黑屏——分辨率与清场能证明，桌面重绘
  这一层要等桌面会话里复测（OPEN-FB-02）。
- SMP 下切模式与另一核 `present` 的竞态没有加栅栏，靠"先抢前台再切"把窗口压到
  一帧内（OPEN-FB-03）。

## 复现

```bash
bash tools/fetch_i386_sysroot.sh                 # /tmp 被清后重建 sysroot
bash tools/fetch_i386_runtime.sh
bash tools/build_sdl12_fbcon.sh
HEPU_I386_SYSROOT=/tmp/i386sys HEPU_SDL_STATIC=/tmp/SDL-1.2.15/build/.libs/libSDL.a \
  bash tools/build_m1_suite.sh
HEPU_I386_LD=/tmp/i386root/lib/ld-linux.so.2 \
HEPU_I386_LIBC=/tmp/i386root/lib/i386-linux-gnu/libc.so.6 \
HEPU_IMG=/tmp/m1f1.img HEPU_BUILD_DIR=/tmp/m1f1_build bash tools/make_single_img64.sh
# QEMU 里串口 shell 跑 /bin/m1_sdlfb.elf（全屏）或 /bin/m1_sdlfb_once.elf（退出恢复）
```