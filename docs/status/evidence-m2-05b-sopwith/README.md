# M2-05b：真·现成游戏在 HepuOS 上（进行中）

目标：跑一个真正的现成游戏（不是自写探针），验收为全屏可玩、能退出回桌面。
本轮选 `sopwith`（Debian 包 `sopwith 1.8.4-15`，SDL 1.2、无 GL、无外部数据文件、95KB）。

## 三条路线与结论

| 路线 | 做法 | 结果 |
| --- | --- | --- |
| A. Debian 预编译二进制 | 直接装 `sopwith`，链系统里的 `libSDL-1.2.so.0` | **失败**：加载期版本需求错位（见 OPEN-M2-05b-01）。这个坑在方案 A 里堵死，不绕过 |
| B. 源码重编 + 静态 SDL | `tools/build_sopwith.sh`，`NEEDED` 只剩 `libc.so.6` | **走到了视频模式**：`[GFX64] Mode set: 640x480x32`，即 SDL 真的在 fbdev 上申请到全屏；随后跳飞崩溃（OPEN-M2-05b-02） |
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

## 下一步（按优先级）

1. 查 OPEN-M2-05b-02 的跳飞：先确认是否 `%gs` 基址在进出内核时没切换（内核态
   `CR2` 正好是用户 TLS 基址，是最强线索）。
2. 修好后重跑，抓到首帧（sopwith 是自带字体的标题画面，好判读）。
3. 再谈 `statx`（383）与看门狗误杀（`SDL_CheckKeyRepeat` 处被判 unresponsive）。