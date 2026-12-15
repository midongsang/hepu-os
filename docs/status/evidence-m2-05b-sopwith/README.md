# M2-05b：真·现成游戏在 HepuOS 上（已收口 ✅）

目标：跑一个真正的现成游戏（不是自写探针），验收为全屏可玩、能退出回桌面。
本轮选 `sopwith`（Debian 包 `sopwith 1.8.4-15`，SDL 1.2、无 GL、无外部数据文件、95KB）。

## 三条路线与结论

| 路线 | 做法 | 结果 |
| --- | --- | --- |
| A. Debian 预编译二进制 | 直接装 `sopwith`，链系统里的 `libSDL-1.2.so.0` | **失败**：加载期版本需求错位（见 OPEN-M2-05b-01）。这个坑在方案 A 里堵死，不绕过 |
| B. 源码重编 + 静态 SDL | `tools/build_sopwith.sh`，`NEEDED` 只剩 `libc.so.6` | **通过**：标题页 + 实际对局都能跑，键鼠可用，可退出回桌面（见下） |
| C. 动态 glibc 探针 | 动态链接 `graywin`（ld.so + glibc 2.35） | **通过**：640x480 黑白渐变完整出画，证明动态 glibc 路线可用 |

## 关键日志

- `serial_sopwith_boot.txt` —— 路线 B 完整串口。要点：
  - `[ELF32] interpreter=/lib/ld-linux.so.2`、`set_thread_area` 成功
  - `[GFX64] Mode set: 0x280x0x190x0x20`（640x480x32，pitch 0xA00）
  - `[EXCEPTION] vector=0xE error=0x5 rip=0x640A45EA CR2=0x0`
  - 内核态二次 fault：`rip=0x14D015 cs=0x8 CR2=0x640010C0`（= 用户 TLS 基址）
- `serial_sopwith_debian_verneed_fail.txt` —— 路线 A 的失败链（先 `stdout`
  未定义，加版本脚本后变成一串 `version 'GLIBC_2.x' not found`）。
- `shot_after_modeset.png` —— 模式已切 640x480，画面仍黑（崩在首帧前）。

## 复现

```bash
tools/build_sdl12_fbcon.sh                       # 静态 libSDL.a（含全部 HepuOS 补丁）
tools/build_sdl12_shared.sh                      # 可选：共享库，用于路线 A 排查
tools/build_sopwith.sh                           # 路线 B 的 ELF
# 装进镜像 /bin/m1_sdlinput.elf（autorun 钩子固定跑这个路径）
```

## 本轮解决的四个根因

1. **中断入口没 swapgs**：32 位用户态异常后内核带着用户 TLS 的 GS 跑，
   `hepu_exec` 的 `mov %gs:0x0` 缺页到 `CR2=0x640010C0`，内核二次崩溃。
   修在 `entry_64.S` 两个宏的入口/出口。
2. **`AT_FDCWD` 未处理**：`sys_fd_path_copy()` 对 `-100` 直接返回失败，
   相对路径的 `open/stat` 一律 EFAULT（`cant open .sopwithrc: Bad address`）。
3. **初始栈没有环境变量**：`getenv("HOME")` 返回 NULL，`Create_Custom_File()`
   在 libc 里对 NULL 做 strlen 直接崩 —— 这才是"跳飞"的真身。
4. **看门狗阈值太紧**：10 秒无系统调用就杀；整屏 `Blit1to4` 在 TCG 下单帧
   就要十几秒，被误杀。

## 第五个根因：i386 的 `select` 不是 82，是 308

标题页出来后键盘完全没反应。诊断链（每一步都有串口实证）：

1. 游戏侧 `SDL_PollEvent` 一次都拿不到事件（`getevents()` 的打印 0 条）。
2. SDL fbcon 的 `FB_PumpEvents` 里 `select()` 恒返回 0 → `handle_keyboard()` 从不被调用。
3. 内核侧确实收到了扫描码（`[K64] sc=...`），`/dev/tty` 打开成功（`keyboard_fd=4`）、
   `FD_SET` 也进去了（`rw=0x30`，fd 4 与 fd 5 都置位）、`pending` 判定路径正确。
4. 用 int80 环形缓冲在游戏里 dump 出真实系统调用序列：`nr=0x134 a1=0x6 a2=0x6FFFFCB0`
   —— 也就是 **308 `pselect6`**，而内核把 308 当成 `set_robust_list` 直接返回 0。

根因：**i386 的系统调用号在 300 之后与 x86_64 完全不同**（`fchmodat=306`、
`faccessat=307`、`pselect6=308`、`ppoll=309`、`set_robust_list=311`）。我们当初按
x86_64 的记忆把 308 当 `set_robust_list` 空实现，于是 glibc 2.35 的 `select()`
（`__select` → `__select64` → `pselect6`）永远拿到 "没有事件"。

修法：

- `case 308` 改成真 `pselect6`（32 位 timespec，4+4 字节），走同一条等待循环。
- `set_robust_list` 挪回 `case 311`。
- 顺手补 `case 413 pselect6_time64`（32 位 time64 ABI，timespec 64+64 位），
  新版 glibc 在时间值超出 32 位范围时会走这条。
- `pselect_core` 拆出 `pselect_loop(nfds, readfds, has_timeout, ms)`，三条入口
  （82 old_select / 308 pselect6 / 413 pselect6_time64 / 64 位）共用同一份等待逻辑。

## 验收（2026-12-15）

sopwith 由 autorun 探针以 `-c`（单人 vs 电脑）启动 —— 网络菜单那套 `asyn` 在
HepuOS 上还没通，用参数直接开局，游戏本体不改。

| 项 | 结果 | 证据 |
| --- | --- | --- |
| 进对局 | 640×400 全屏，飞机在地面、底部状态栏（分数/油量/雷达）齐全 | `shot_sopwith_gameplay_start.png` |
| 键盘可控 | 注入 `up/up/space/right/space` 后飞机位移、分数从 -150 变 -50 | `shot_sopwith_gameplay_moved.png` |
| 连续运行 | 56 次按键、约 5 分钟无崩溃、无看门狗 | `serial_sopwith_5min.txt` |
| 正常退出 | `Ctrl-C`×3 → `[FB] mode restored on exit` → `[FB] owner released on exit` → 进程 rc=100 → 回桌面 | `shot_sopwith_exit_desktop.png`、`serial_sopwith_gameplay.txt` |

## 仍未通（不阻塞本项收口）

- `statx`(383) 未实现，动态程序启动仍刷一次 `unhandled i386 syscall 0x17F`，
  靠 glibc 回退 `fstatat64`。
- `OPEN-M2-05b-01`：第三方 `.so` 在场时 ld.so 把 `GLIBC_2.x` 版本需求算到该 `.so`
  头上，仍未解（本轮用源码重编绕开，不作为长期方案）。
- 帧率：整屏 `Blit1to4` 在 TCG 下仍是瓶颈，观感约 1–3 fps，属性能问题不是正确性问题。

## 复现

```bash
tools/build_sdl12_fbcon.sh                       # 静态 libSDL.a（含全部 HepuOS 补丁）
tools/build_sopwith.sh                           # 路线 B 的 ELF
# 装进镜像 /bin/m1_sdlinput.elf；内核 autorun 钩子带 -c 启动
```
