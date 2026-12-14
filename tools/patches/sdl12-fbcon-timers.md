# SDL 1.2 定时器后端改造（M2-05 第一步）

## 问题

SDL 1.2 在 `SDL_THREADS_DISABLED` 时把 timer 后端切到 `USE_ITIMER`
（`src/timer/unix/SDL_systimer.c`）：`SDL_SYS_TimerInit` 装 `SIGALRM`
handler，`SDL_SYS_StartTimer` 调 `setitimer(ITIMER_REAL, ...)`。

HepuOS 当前内核没有 `setitimer`，也没有用户态信号投递，于是：

- `SDL_Init(SDL_INIT_TIMER)` 失败；
- `SDL_GetTicks()` 走 `gettimeofday`，而 rawlibc 的 `gettimeofday` 是返回 0
  的占位实现，所有依赖时间的游戏逻辑（帧率控制、动画、超时）全部失效。

## 改法

1. `configure` 用 `--enable-timers`（原来是 `--disable-timers`，会把
   `SDL_SYS_TimerInit` 编成永远返回 -1 的 dummy）。
2. 定义 `HAVE_CLOCK_GETTIME`，`SDL_GetTicks` 改走
   `clock_gettime(CLOCK_MONOTONIC)`。内核 `sys_clock_gettime` 的
   CLOCK_MONOTONIC 直接映射到 PIT uptime（`pit64_get_ticks()`），是真时间。
3. `SDL_sysTimerInit/StartTimer/StopTimer` 全部空实现（不装信号、不设 itimer）。
4. `SDL_AddTimer` 的回调改由 `FB_PumpEvents` 每帧调
   `SDL_ThreadedTimerCheck()` 推进 —— 这个函数本来就在 `SDL_timer.c` 里无条件
   编译，只是历史上只给"线程版定时器"用。

## 代价与边界

- 定时回调精度 = 帧间隔（PumpEvents 调用频率），对帧循环类游戏够用；
  对需要 ms 级精度的时钟（如音频同步）不够，音频本来也还是占位。
- `SDL_Delay` 走 `nanosleep`，与定时器无关，不受影响。

## 复现

`tools/build_sdl12_fbcon.sh` 里已固化：`--enable-timers`、`HAVE_CLOCK_GETTIME`、
两个幂等补丁块（`grep -q HEPU_SOFTTIMER` 判重）。
