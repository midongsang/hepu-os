# M2-05b：真·现成游戏在 HepuOS 上（进行中）

目标：跑一个真正的现成游戏（不是自写探针），验收为全屏可玩、能退出回桌面。
本轮选 `sopwith`（Debian 包 `sopwith 1.8.4-15`，SDL 1.2、无 GL、无外部数据文件、95KB）。

## 三条路线与结论

| 路线 | 做法 | 结果 |
| --- | --- | --- |
| A. Debian 预编译二进制 | 直接装 `sopwith`，链系统里的 `libSDL-1.2.so.0` | **失败**：加载期版本需求错位（见 OPEN-M2-05b-01）。这个坑在方案 A 里堵死，不绕过 |
| B. 源码重编 + 静态 SDL | `tools/build_sopwith.sh`，`NEEDED` 只剩 `libc.so.6` | **标题画面已出**：SDL 初始化 → 640x400 视频模式 → 8bpp 影子面 → `Blit1to4` 上屏，见 `shot_sopwith_title.png` |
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

## 现状与下一步

- 已达成：真·现成游戏（sopwith 1.8.4，SDL 1.2、8bpp 影子面）在 HepuOS 上
  渲染出完整标题画面，进程稳定存活。
- 待办：① 键盘没被游戏收到（注入 `s` 无反应，标题页要求 F1/按键），排查
  SDL fbcon 的 tty 键盘路径在这个程序里的状态；② 验收"可玩 5 分钟 + 正常退出"；
  ③ `statx`(383) 仍未实现，走 fstatat64 回退。