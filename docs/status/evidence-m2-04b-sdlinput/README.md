# M2-04b 取证：SDL 1.2 fbcon 键盘 / 鼠标事件接通

结论：**PASS**。真实 SDL 1.2.15（fbcon 后端，i386 静态链接、不依赖 glibc）
在 HepuOS 上收到 QEMU 注入的按键与鼠标相对位移，连续两次跑出 `RESULT: PASS`。

## 结果

| 验收项 | 观测 | 结论 |
|---|---|---|
| `SDL_SetVideoMode(640,480,32)` | `mode w=640 h=480 pitch=2560` | PASS |
| 键盘 `KEYDOWN` | `sym=97 scancode=30`（注入 `sendkey a`） | PASS |
| 键盘 `KEYDOWN` | `sym=98 scancode=48`（注入 `sendkey b`） | PASS |
| 鼠标 `MOUSEMOTION` | `x=40 y=20 dx=40 dy=20`（QMP `rel x=40 y=20`） | PASS |

原始串口见同目录 `serial_sdlinput_run1.txt` / `run2.txt`，屏幕首帧见 `screen_sdlinput.png`。

## 复现

```bash
# 1) 构建探针（依赖 /tmp/i386sys 与 /tmp/SDL-1.2.15）
HEPU_I386_SYSROOT=/tmp/i386sys \
HEPU_SDL_STATIC=/tmp/SDL-1.2.15/build/.libs/libSDL.a \
bash tools/build_m1_suite.sh

# 2) 构建单盘镜像
HEPU_I386_LD=/tmp/i386root/lib/ld-linux.so.2 \
HEPU_I386_LIBC=/tmp/i386root/lib/i386-linux-gnu/libc.so.6 \
HEPU_IMG=/tmp/m1f1.img HEPU_BUILD_DIR=/tmp/m1f1_build \
bash tools/make_single_img64.sh

# 3) 打上 /sdlinput_autorun 标记（explained below），跑取证
python3 tools/regress/sdlinput_autorun.py /tmp/m1f1.img /tmp/sdli.log
```

`/sdlinput_autorun` 是一个标记文件：根分区里存在它时，内核在桌面主循环之前
自动跑一次 `/bin/m1_sdlinput.elf`。桌面主循环是阻塞的，串口只能在进桌面之前
抢一个窗口，靠"冷启动抢 shell"跑探针不稳定（实测连续 4 次没抢到）。把探针
钉在启动路径上，取证只看串口，不依赖时序。正常镜像里没有这个文件。

## 这一轮修掉的真缺陷

1. **`KDGKBENT`/`KDSKBENT` 是空壳**：早先 ioctl 垫片对这两个请求只回 0、不填数据，
   SDL 拿到栈上垃圾当键盘码，`keysym.sym` 恒为 0。新增 `kernel/arch/x86_64/kbdmap64.c`
   提供标准 US 布局（table0 无修饰、table1 Shift，128 个 scancode），ioctl 按
   i386 的 `struct kbentry {u8 table; u8 index; u16 value;}` 真实读写。
   注：**KDGKBENT 是 `0x4B46`**（不是 0x4B48，后者是 KDGKBSENT）——SDL 的调用序列
   `0x5600/0x5603/0x4B44/0x4B46...` 直接把这个编号钉死了。
2. **键盘原始字节没有后台泵**：IRQ1 在部分路径上不投递，`select` 又说"没数据"，
   SDL 永远不去 `read`。改成 pit tick（每 2ms）里 `keyboard64_poll()` + 交替
   `ps2mouse_poll()`：硬件字节统一在 tick 收进 raw 环与 evdev 队列，
   `select` 只查队列、不碰硬件（在 select 里轮询会和中断抢锁，实测把启动拖死）。
3. **SDL 侧 `hidden->mouse_fd` / `hidden->keyboard_fd` 会被清成 0**：`FB_OpenMouse`
   返回 5，进 `FB_PumpEvents` 已经是 0，于是 `FD_SET(0)` 去等 stdin，鼠标事件
   永远不读；键盘同理。用文件内静态变量记住真实 fd（`hepu_mouse_fd_cache` /
   `hepu_kbd_fd_cache`），PumpEvents 与 handle_* 一律用它。补丁见
   `tools/patches/sdl12-fbcon-mousefd.md`，`tools/build_sdl12_fbcon.sh` 自动打。
4. **探针自身的事件结构偏移错**：SDL 1.2 的 `SDL_KeyboardEvent` 里 keysym 从偏移 4
   开始（`type/which/state` + 1 字节 padding），`keysym.scancode` 在偏移 4、
   `sym` 在 8；`SDL_MouseMotionEvent` 的 `x` 在偏移 4。按"每个字段 1 字节顺排"
   读会全读到 0，看着像"SDL 没给事件"。

## 取证坑

- QMP 的 `input-send-event` 必须用 `{"type":"rel","data":{"axis":"x","value":40}}`；
  HMP 的 `mouse_move` 在 `-display none` 下不产生 PS/2 包。
- 探针主循环要有 `usleep`，纯自旋会把整机拖慢、注入的事件迟迟到不了。
- `/tmp` 会被周期性清空，`/tmp/SDL-1.2.15` 丢了要重跑 `tools/build_sdl12_fbcon.sh`。
