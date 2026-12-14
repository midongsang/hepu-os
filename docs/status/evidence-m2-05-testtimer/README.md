# M2-05 第一步取证：SDL timers + stdio（部分通过）

## 结论

| 项 | 结果 | 说明 |
|---|---|---|
| rawlibc 补 `stderr/stdout` + `fprintf/__fprintf_chk/snprintf` | ✅ | 现成程序的诊断输出能链接、能写串口 |
| SDL 启用 timers（`--enable-timers`） | ✅ | `SDL_Init(SDL_INIT_TIMER)` 不再失败 |
| `SDL_GetTicks` 走 `clock_gettime(CLOCK_MONOTONIC)` | ✅ | 内核 `i386_clock_gettime` 按 32 位 timespec 写入 |
| **启动桩传 argc/argv** | ✅ 本轮关键修复 | 见下 |
| **i386 `nanosleep` 恒返回 EINVAL** | ✅ 本轮修复 | 之前所有延时变忙等，见 `serial_nanosleep.txt` |
| SDL 自带 `test/testtimer.c` 运行 | ✅ 不再崩 | 串口打出 `Waiting 10 seconds` |
| `SDL_SetTimer` 回调真正被调用 | ✅ | `ticks != 0`，程序打印出 `actual` 行；回调体内的 `printf` 仍未见，见 OPEN-M2-05-04 |
| `SDL_AddTimer` 多定时器 | ❌ | `This platform doesn't support multiple timers` |

## 本轮关键修复：启动桩从来没传 argv

`user/apps/linux_m1/sdl_start.S` 原来是：

```asm
_start:
    call main
```

main 的 `argc/argv` 直接读栈上残留，`argv[1]` 于是是个野指针。之前所有探针
都写 `main(void)`，没人读参数，所以这个缺陷一直没暴露。

SDL 的 `testtimer.c` 第一句就是 `if ( argv[1] ) desired = atoi(argv[1]);`，
一进来就 page fault：

```
[EXCEPTION] vector=0xE error=0x4 rip=0x500023C6 cs=0x2B
  CR2=0x5F316D2F
```

`0x5F316D2F` 正好是 `"/m1_"` 的小端读法 —— 一个字符串片段被当成了指针。
`rip=0x500023C6` 用 map 定位到 `strtol+6`（GCC 把 `atoi` 内联成 `strtol`）。

修法：按 Linux i386 ABI 从栈顶取 `[argc][argv...]` 压栈后再 `call main`。

## 重复验证（回退后）

```
Waiting 10 seconds
Testing multiple timers...
Could not create timer 1: This platform doesn't support multiple timers
...
Waiting 10 seconds
```

## 本轮第二个关键修复：i386 nanosleep 恒 EINVAL

`int80_32.c` 的 `case 162` 把 i386 的 `nanosleep` 直接转给 64 位的
`sys_clock_nanosleep`，后者按 16 字节读 timespec（两个 uint64），而 i386 传的
是 8 字节（4+4）：`ts[0]` 变成 `sec | (nsec<<32)` 的巨大值，`ts[1]` 从栈上多读
8 字节垃圾，几乎必然 `>= 1e9` → 恒返回 `EINVAL(-22)`。

修前探针（`serial_nanosleep.txt` 对照）：

```
[NS] i=0 r=-22
[NS] done delta=5 ms        # 50 次 10ms 睡眠总共 5ms
```

修后：

```
[NS] i=0 r=0
[NS] done delta=507 ms      # 真睡满
```

这是"系统卡"的一条硬根因：用户态任何 `usleep/nanosleep/SDL_Delay` 以前都是
忙等，CPU 打满、桌面掉帧。

## 定时回调：已通

`SDL_SetTimer` 的回调在 itimer 版里靠 `SIGALRM` 异步推进，本内核没有信号，
所以改成软定时器：

- `SDL_SYS_TimerInit` 返回 0、`StartTimer/StopTimer` 空实现；
- 回调由 `HEPU_TimerPump()` 推进：`FB_PumpEvents` 每帧一次，`SDL_Delay`
  按 <=10ms 切片每片一次；
- `SDL_SYS_TimerInit` 必须**不**调 `SDL_SetTimerThreaded(1)`：threaded 模式
  在 `--disable-threads` 下没有 mutex，`SDL_SetTimer` 会走 `SDL_AddTimer`
  分支，`SDL_alarm_callback` 永远为空。

证据：testtimer 打出 `Timer resolution: desired = 1 ms, actual = %f ms` ——
这行只在 `ticks != 0`（回调真的跑过）时打印，随后程序正常退出
（`Process exited with code 0`）。

仍未通：`SDL_AddTimer`（多定时器）仍报 `doesn't support multiple timers`；
回调体内的 `printf` 没出现在串口，见 OPEN-M2-05-04。

## 复现

```
python3 tools/regress/testtimer_run.py ~/hepu-cache/m1f1.img /tmp/tt.log 70
```
（镜像里 `/bin/m1_sdlinput.elf` 换成编好的 testtimer.elf，并带 `/sdlinput_autorun`）
