# M2-05 第二步：拿 SDL 自带的非探针程序试跑（graywin）

## 结论

| 项 | 结果 | 说明 |
|---|---|---|
| `exit` / `_exit` / `atexit` | ✅ 补进 rawlibc | graywin 链接时的第一组未定义符号 |
| `time` / `srand` / `rand` | ✅ 补进 rawlibc | `time()` 走 `clock_gettime(CLOCK_REALTIME)` |
| `graywin` 链接 | ✅ 234 KB ELF | SDL 自带程序，非自研探针 |
| 进入 SDL 事件循环 | ✅ | 串口出现 `[SEL] nfds=0x6 r=0x20/0x30`，说明 `SDL_SetVideoMode` 之后在 select 上等事件 |
| 屏幕画面取证 | ❌ | 18 秒时 screendump 抓到的是桌面锁屏，graywin 已退出/被覆盖 |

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
