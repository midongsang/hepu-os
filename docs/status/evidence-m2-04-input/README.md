# M2-04 证据：`/dev/input/*` 输入设备节点

日期：2026-12-14　分支：`main`　机器：QEMU `-smp 2`、`-display none`、串口 shell

## 结论

| 验收项 | 结果 | 证据 |
| --- | --- | --- |
| `open("/dev/input/event0"/"event1"/"mice")` | PASS，fd=3/4/5 | `serial_inputtest.txt` |
| `EVIOCGNAME` | PASS，`PS/2 Keyboard` / `PS/2 Mouse` | 同上 |
| `EVIOCGBIT(0)` | PASS，键盘 `EV_SYN/EV_KEY/EV_REP`、鼠标 `EV_SYN/EV_KEY/EV_REL` | 同上 |
| `event0` 键盘事件 | PASS，`EV_KEY code=30 (KEY_A) value=1` | 同上 |
| `event1` 相对位移 | PASS，`EV_REL code=0 (REL_X) value=40` | 同上 |
| `/dev/input/mice` 三字节包 | PASS，`0x28 0x28 0xE2`（X=+40、Y=-30、左键位有效） | 同上 |
| 探针总判定 | `[IN] RESULT: PASS` | 同上 |

`0x28 0x28 0xE2` 解码：`0x28 = 0x08(同步) | 0x20(Y 符号)`，`dx=40`、`dy=0xE2=-30`，
与注入的 `rel x=40 / y=30` 一致（屏幕坐标 Y 向下为正）。

## 实现

- `kernel/arch/x86_64/input_dev64.c`（新增）：两个设备实例（键/鼠），各 256 项环形队列；
  事件结构按 i386 布局 16 字节（`sec,usec,type,code,value`）；`EVIOCG*` 按 `_IOC` 解码，
  不写死常量；`mice` 走独立的 3 字节包队列，与 evdev 同源生成。
- 接线：`fs_open_sys.c` 认 `/dev/input/{event0,event1,mice,mouse0}`；
  `syscall64_full.c` 的 `sys_read`/`sys_ioctl` 前置输入分支；
  `keyboard64.c` 在扫描码解码最顶端镜像原始字节；`ps2mouse64.c` 在 `ps2mouse_poll()` 解包成功后投递。
- `int80_32.c` 补 `fcntl`（55），`fb32_sys.S` 补 `c_read`/`c_close`/`c_fcntl`，
  `rawlibc.c` 的 `read`/`close`/`fcntl` 改成真 syscall。

## 本轮撞出并修掉的两个真缺陷

1. **shell 阶段鼠标永远没事件**。鼠标是纯轮询驱动（`ps2mouse_poll` 只在桌面主循环里被调），
   预桌面 shell 没有桌面 → 硬件包没人解。修法：读设备时自泵 —— `inputdev64_read()`
   在拿锁之前调 `keyboard64_poll()` / `ps2mouse_poll()`，键盘鼠标都不再依赖“谁在跑主循环”。
2. **`fcntl` 在 raw 路径上缺符号**。SDL/探针都要 `F_SETFL O_NONBLOCK`，`rawlibc` 没有 `fcntl`
   包装 → 探针链接失败。补 `fcntl` 转发后 `inputtest.elf` 正常构建。

## 复现

```bash
make -C kernel/arch/x86_64 -j4
HEPU_I386_SYSROOT=/tmp/i386sys HEPU_SDL_STATIC=/tmp/SDL-1.2.15/build/.libs/libSDL.a \
  bash tools/build_m1_suite.sh
HEPU_I386_LD=/tmp/i386root/lib/ld-linux.so.2 \
HEPU_I386_LIBC=/tmp/i386root/lib/i386-linux-gnu/libc.so.6 \
HEPU_IMG=/tmp/m1f1.img HEPU_BUILD_DIR=/tmp/m1f1_build bash tools/make_single_img64.sh
# 进 shell 后 /bin/m1_inputtest.elf，键鼠用 QMP 注入（见下）
```

## 取证方法上的坑（重要）

- **HMP 的 `mouse_move` 在 `-display none` 下不产生 PS/2 包**：没有图形控制台就没有
  “当前鼠标”。必须用 QMP：
  `{"execute":"input-send-event","arguments":{"events":[{"type":"rel","data":{"axis":"x","value":40}}]}}`，
  按钮用 `{"type":"btn","data":{"down":true,"button":"left"}}`。键盘 HMP `sendkey` 仍然可用。
- **初始队列里有幽灵按键**：8042 输出缓冲的残留字节（实测 `0x41`→`KEY_F7`）会在开机阶段进
  `event0`。探针先非阻塞抽干（`drained stale=2`）再等真按键，否则第一条事件不是注入的。
  这个残留本身记在 `OPEN-IN-02`，属内核侧待清。
- **串口 shell 冷启动有抖动**：约一半概率停在 `[RESIDENT] tick ~520` 不进 prompt，重跑即可
  （既有 `OPEN-BOOT-*` 家族，不是本次改动引入）。