# M2-05 第一步取证：SDL timers + stdio（未通过）

## 结论

| 项 | 结果 | 证据 |
|---|---|---|
| SDL 启用 timers 后重新编译 | ✅ 通过，`build/.libs/libSDL.a` 339 KB | `/tmp/sdl_make.log` |
| `HAVE_CLOCK_GETTIME` + 内核 PIT 时间 | ✅ 编译期接通 | `SDL_config.h:138` |
| rawlibc 补 `stderr/stdout` + `fprintf/__fprintf_chk/snprintf` | ✅ 编过 | `rawlibc.c` 末尾 |
| SDL 自带 `test/testtimer.c` 链接 | ✅ 229912 字节 ELF | — |
| testtimer 在 QEMU 里运行 | ❌ 用户态 page fault | `serial_run1.txt` |

## 失败现场

```
[SELFTEST] /sdlinput_autorun -> /bin/m1_sdlinput.elf   (此处换成 testtimer)
[EXCEPTION] vector=0xE error=0x4 rip=0x500023C6 cs=0x2B
  CR2=0x5F316D2F
  PML4e=0x3649027 PDPTe=0x364B027 PDe=0x0
  user regs: rax=0x5F316D2F rcx=0x5F316D2F rdx=0x50002EF0 rsi=0x0 rdi=0x0
```

- rip 在 `0x500023C6`，比 ELF entry `0x50002914` 更靠前，说明崩溃发生在
  main 之前的初始化路径里。
- `CR2` 与 `rax/rcx` 同值，是一个被当指针解引用的坏值（形如 ASCII 片段）。
- 对比：同一镜像里旧的 `m1_sdlinput.elf` 能跑出 `RESULT: PASS`，所以崩溃
  来自 testtimer 这一侧新增的路径（stdio 或 timers 初始化）。

## 复现

```
# 镜像里 /bin/m1_sdlinput.elf 换成 testtimer.elf（内核 autorun 钩子路径固定）
python3 tools/regress/testtimer_run.py /tmp/m1f1.img /tmp/testtimer.log 50
```

## 下一步

1. 用 `-Wl,-Map` 出符号表，把 `0x500023C6` 定位到具体函数（怀疑
   `hepu_vfmt` 的 `%s` 分支或 `SDL_SYS_TimerInit` 之后的 `SDL_SetTimer`）。
2. 把 `fprintf` 换成最小 `write(2, "A", 1)` 打点，二分定位。
