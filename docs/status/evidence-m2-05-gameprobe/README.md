# M2-05 第二步：拿 SDL 自带的非探针程序试跑（graywin）

## 结论

| 项 | 结果 | 说明 |
|---|---|---|
| `exit` / `_exit` / `atexit` | ✅ 补进 rawlibc | graywin 链接时的第一组未定义符号 |
| `time` / `srand` / `rand` | ✅ 补进 rawlibc | `time()` 走 `clock_gettime(CLOCK_REALTIME)` |
| `graywin` 链接 | ✅ 234 KB ELF | SDL 自带程序，非自研探针 |
| 进入 SDL 事件循环 | ✅ | 串口出现 `[SEL] nfds=0x6 r=0x20/0x30`，说明 `SDL_SetVideoMode` 之后在 select 上等事件 |
| 屏幕画面取证 | ❌ | 18 秒时 screendump 抓到的是桌面锁屏，graywin 已退出/被覆盖 |

## 第二轮：抓屏时机修正后的结果

`game_run.py` 改成"看到 `[SEL]` 立刻抓一张，2 秒后再抓一张"。

- 第一张（`screendump_early.png`）：全黑 —— SetVideoMode 刚清屏，还没画。
- 第二张（`screendump_late.png`）：**已经是桌面锁屏**。

也就是说 graywin 在 2 秒内就退出了，不是取证太晚的问题。

`graywin.c` 的主循环是 `while (!done && SDL_WaitEvent(&event))`，退出条件里
`SDL_WaitEvent` 返回 0 就会跳出。当前 fbcon 的 `SDL_WaitEvent` 很可能在
没有事件时立即返回 0（而不是阻塞），程序于是"启动即退出"。

## 说明

`[SEL]` 是内核 select 路径既有的调试输出，出现即代表用户态已经进到
SDL 的 `FB_PumpEvents` → `select()`，也就是视频模式设置和事件循环都通了。
但没抓到 graywin 自己的窗口画面：它在 18 秒窗口内就退出了，之后桌面继续
启动到锁屏，screendump 抓到的是锁屏。

下一步：把 harness 改成"检测到 `[SEL]` 后立刻 screendump"，而不是等固定时长。

## 复现

```
gcc -m32 --sysroot=~/hepu-cache/i386sys ... -o graywin.elf \
    $SDL/test/graywin.c rawlibc.c fb32_sys.S sdl_start.S libSDL.a libgcc.a
# 镜像里 /bin/m1_sdlinput.elf 换成 graywin.elf，带 /sdlinput_autorun
python3 tools/regress/testtimer_run.py ~/hepu-cache/m1f1.img /tmp/gw.log 18
```

## 第三轮：纠正「启动即退出」

临时在 `SDL_WaitEvent` 里打点，连续 4 次都是 `[W]0`：

- `0` = 没有事件，走 `SDL_Delay(10)` 正常轮询；
- 不是 `-1`（`SDL_EventQ.active == 0` 才会返回 -1 并让 WaitEvent 返回 0）。

串口里同时没有 `sdlinput returned`、也没有 `Hepu Desktop booting`，说明
graywin 一直停在事件循环里，桌面**没有**启动。所以上一轮"程序退出、桌面
接管"的判断是错的。

真正的问题变成：画面为什么不对。graywin 请求 8bpp 调色板模式，抓到的
要么全黑、要么是旧帧残影。下一步先确认 `SD_SetVideoMode` 的 8bpp 分支。

## 第四轮：fb 只认 32bpp —— graywin 黑屏的直接原因

探针 `user/apps/linux_m1/fbmodes.c` 直接对 `/dev/fb0` 试三种 bpp：

```
[FB] cur 1024x768 bpp=32
[FB] try bpp=8  r=-22 actual bpp=32 1024x768
[FB] try bpp=16 r=-22 actual bpp=32 1024x768
[FB] try bpp=32 r=0   actual bpp=32 640x480
```

- 8bpp / 16bpp 请求一律 `EINVAL(-22)`，模式不变；
- 只有 32bpp 能真正切到 640x480。

graywin 请求 8bpp 调色板模式，硬件根本给不了 ⇒ 画面出不来。
这不是 SDL 事件循环的问题（`SDL_WaitEvent` 已验证正常）。

**两条路**：
1. 内核 fb 支持 8/16bpp（含调色板 `FBIOPUTCMAP`）—— 工作量大，且现代
   VBE 设备对 8bpp 支持参差；
2. **SDL 侧 shadow surface**：硬件固定 32bpp，SDL 按游戏请求的 bpp 建
   影子 surface，`SDL_UpdateRects` 时做转换 —— SDL 1.2 本来就有
   `SDL_ShadowSurface` / `SDL_UpdateRect` 这套机制，走这条不动内核，
   任何 bpp 的游戏都能进来。

建议走 2，把 1 作为以后真机兼容性的可选项。
