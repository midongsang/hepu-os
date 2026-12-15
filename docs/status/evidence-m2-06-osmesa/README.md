# M2-06 第一步：真 Mesa（OSMesa）在 HepuOS 上跑起来了 ✅

目标：在**没有窗口系统**的前提下，让真 Mesa 的软件光栅化管线在 HepuOS 用户态跑
起来，并把画面直接落到 `/dev/fb0`。CS 1.6 走 OpenGL，GL 是 M5 的硬前置，这一小
步先把「GL 管线 + 动态库加载 + fbdev 上屏 + 用户态计时」这条链打通。

状态：**已收口（2026-12-15）**。三角形 1024×768 逐帧旋转出画 142 fps，用户态
计时链（`gettimeofday` / `time` / `clock_gettime` / `sleep`）修到与墙钟一致。

## 用了什么

| 组件 | 版本 | 说明 |
| --- | --- | --- |
| Mesa / libOSMesa | 10.3.2-1（Debian jessie，i386） | **classic swrast**，不拖 LLVM |
| libglapi | 10.3.2-1 | OSMesa 的分发层 |
| libstdc++ / libgcc_s | gcc-10 的 i386 构建 | 向下兼容，直接复用 |

为什么不用新版 Mesa：Debian bullseye/bookworm 的 `libosmesa6`（20.x/22.x）是 gallium
llvmpipe，硬依赖 `libLLVM-11.so.1`（75 MB）。实测在现内核上加载直接失败：

```
/bin/m1_sdlinput.elf: error while loading shared libraries:
libLLVM-11.so.1: failed to map segment from shared object
```

原因是本内核的 mmap arena 只有 `0x64000000-0x67800000`（56 MB），装不下 75 MB 的
DSO —— 这条记成 `OPEN-M2-06-01`，等真要跑 CEF/Steam 那种巨库时必须解决。
classic swrast 不但没有这个依赖，在 TCG 下也快得多，符合路线里「刻意选老版本 Mesa」。

## 探针

`user/apps/linux_m1/gl_osmesa_tri.c`：OSMesa 建 1024×768 RGBA 上下文 → `glFrustum`
透视 + 逐帧旋转 + 顶点色插值 + 深度测试 → 每帧 `glFinish()` 后整屏 memcpy 到
`/dev/fb0`（自己拿 fb owner，桌面合成器让位）。持续出画，每 50 帧打印校验和；第
300 帧做一次「帧率 + `sleep(10)` 时长」自检，用来给计时链留证。

构建/安装：

```bash
bash tools/fetch_osmesa_i386.sh        # 取 Debian jessie 的 i386 运行库（解包，不装系统）
bash tools/build_osmesa_probe.sh       # 链 libOSMesa.so.8，NEEDED 只剩 libc/libOSMesa
python3 tools/install_osmesa_img.py    # 装进测试镜像 /lib、/usr/lib + /bin/m1_sdlinput.elf
python3 tools/regress/probe_shot.py <img> <log> 40,55 62 "[ELF32] ready"
```

## 结果（2026-12-15，`serial_osmesa_timing.txt`）

```
[gl] start, proc addr OSMesaCreateContext=0x50001110
[gl] context ok
[gl] make current ok
[gl] fb mapped ok
[gl] t0=1797347341808 ms
[gl] 300 frames in 2112 ms -> 142.0 fps
[gl] sleep(10): mono=10001 ms wall=10 s
[gl] frame=3000 sum=835310
```

- **142 fps**（1024×768、单三角形、纯软件光栅化、TCG 下），远超 ROADMAP 要求的
  30 fps 门槛。
- 两张不同时刻的抓屏里三角形的**朝向与顶点色插值都不同**，证明是真逐帧渲染：
  `shot_gl_triangle_a.png`（抓于 40 s）、`shot_gl_triangle_b.png`（抓于 55 s）。
- `t0` 是 2026-12-15 的真 Unix 毫秒（`1797347341808`），说明墙钟不再是 0 或 2000 年基。
- `sleep(10)` 单调钟 10001 ms、墙钟 10 s，两条口径一致；宿主机侧独立量到
  「300 帧完成 → sleep 结束」正好 10.0 s，三方对齐。
- 全过程无异常、无看门狗、无未实现系统调用。

## 顺带修掉的三层计时病（`OPEN-M2-06-02`，已解决）

一开始探针里 `gettimeofday` 返回全 0、`sleep(25)` 立刻返回，游戏的时间轴整个是
坏的。逐层拆出三个独立根因：

1. **i386 根本没有 `gettimeofday(78)` / `time(13)`**。`int80_32.c` 的 switch 里
   这两个号从来没实现过，glibc 拿到 `ENOSYS`，`tv` 保持全 0。补上真实现（i386 的
   `timeval` 是 4+4 字节，不能按 64 位写，否则踩到后面 `tz` 指针）。
2. **`CLOCK_REALTIME` 的 `tv_nsec` 恒为 0**，而 glibc 2.35 的 `gettimeofday()`
   实际就是 `clock_gettime(CLOCK_REALTIME)` 填 `timeval`（32 位 `time_t` 时代内核
   已不推荐 `gettimeofday`）。于是就算 syscall 通了，`tv_usec` 也永远是 0，帧率
   测量全部失真。改为「秒取 RTC + 纳秒取毫秒 tick」。
3. **中断计数的 tick 在 TCG 下会丢**。`pit64_get_ticks()` 原本取
   `max(g_kernel_tick64, pit_ticks)`，而 1 kHz 的 LAPIC/HPET 周期中断在 QEMU TCG
   下会被合并丢弃：实测 `sleep(10)` 期间内核只数到约 5 s，真实过了 10 s（`time()`
   差 19 s），整个系统的时间轴慢一倍。改成 **HPET 标定出的 TSC** 做时间基准
   （`hpet64_get_ms()` / `tsc64_get_ms()`，仍保留 HPET 直读兜底和中断计数兜底），
   因为它不依赖中断投递。

4. 附带：glibc 的 `time()` 发的是 `clock_gettime64(CLOCK_REALTIME_COARSE=5)`。
   我们只接了 `clockid 0/1/4`，`time()` 直接失败返回 −1。补上 5/6/7
   （REALTIME_COARSE / MONOTONIC_COARSE / BOOTTIME）。

## 仍未做（下一步）

- `OPEN-M2-06-01`：mmap arena 只有 56 MB，巨库（LLVM/CEF）装不下。Steam 之前必须
  解决（扩 arena，或给文件映射做按需分页）。
- OSMesa 三角形只是「管线通」；真正要压的是 `glTexImage2D` / 大块贴图和
  `pthread`+futex 多线程软光栅（Mesa classic 是单线程，下一步 GLX 才需要）。
- GLX 要等真 Xorg（`M2-07`）；OSMesa 只是把 GL 反在最前面先验证掉。