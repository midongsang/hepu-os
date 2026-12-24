---
title: C5 未修改 32 位动态 ELF 版本归属与 fbdev 模式恢复
status: completed
date: 2026-12-25
kernel_sha256: bdfecf2d4e6edac155fa582dab5f00c0f2580b1fc927aacafc06f73617b91109
stage2_sha256: 30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb
---

# C5 未修改 32 位动态 ELF 版本归属与 fbdev 模式恢复（2026-12-25）

## 1. 范围与结果

C5 目标是查清 `OPEN-M2-05b-01` 中 Debian 原版 i386 `sopwith` 的 `GLIBC_2.x not found` 版本归属问题，在不修改 libc 版本表、不重编游戏的前提下让原版二进制通过动态加载并完成标题、对局、键盘与退出；同时补齐排查中发现的 fbdev 模式切换回归。结果：

| 验收 | 结果 | 证据 |
|---|---|---|
| Debian 原版 `sopwith`（sha256 `a4358e3b…`，NEEDED `libSDL-1.2.so.0` + `libc.so.6`）在 Debian glibc 2.36 rootfs | **PASS**：`[ELF32] loaded … entry=0x6001B5C0`，640x400 彩色标题页；QEMU monitor `sendkey c` 进入对局；`up/up/space/right/space` 后飞机升空、分数 100；三次 Ctrl-C 退出，`[SYSCALL64] Process exited with code 0`、`[UPROC] exec path=/bin/sopwith_deb rc=100`；全程无 `GLIBC_2.x not found` | `serial_sopwith_deb_glibc236.txt`、`01_sopwith_title.png`、`02_sopwith_gameplay.png`、`03_sopwith_moved.png`、`04_sopwith_exit_black.png` |
| 旧 Ubuntu glibc 2.35 rootfs 对照 | **PASS（加载/版本归属）**：`[ELF32] loaded … size=0x38000 entry=0x6001C830`，正常进入 SDL `[GFX64] Mode set: 0x280x0x190x0x20`，无版本报错；未在该 rootfs 上重复完整键盘/退出交互 | `serial_sopwith_deb_glibc235.txt` |
| 版本表核对 | **PASS**：`sopwith_deb` 的 verneed 仅指向 `libc.so.6`（7 个 GLIBC 版本），对 `libSDL-1.2.so.0` 无版本需求；libSDL 自身带 `SDL_1.2` verdef 及 `libc.so.6`/`libm.so.6` verneed。未改任何 libc 版本表或补空版本节点 | `readelf_V_sopwith_deb.txt`、`readelf_d_sopwith_deb.txt`、`readelf_V_libSDL-1.2.so.0.txt` |
| 64 位动态 glibc 回归 | **PASS**：`/bin/glibchello.elf` 输出 `Hello, World!`，`Process exited with code 0` | `serial_glibchello.txt` |
| Xorg/XTEST 回归 | **PASS**：`/bin/dash /xrun.sh` 启动 Xorg 与 `/bin/xtest64`，`opened display 1024x768 depth=24`，frame 0/5/…/35 交替输出 `x=40/190`，`[XTEST] done`，`Process exited with code 0`；截图 1024x768（蓝窗口/白边/绿条/橙块） | `serial_xorg_xtest.txt`、`05_xorg_xtest.png` |
| fbdev 模式恢复 | **PASS**：原版 `sopwith` 起 640x400 模式后退出，日志有 `[FB] mode restored on exit`、`[FB] owner released on exit`，恢复 1024x768 | `serial_sopwith_deb_glibc236.txt`、`04_sopwith_exit_black.png` |

最终内核 sha256：`bdfecf2d4e6edac155fa582dab5f00c0f2580b1fc927aacafc06f73617b91109`；Stage2 sha256：`30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb`（见 `kernel_stage2_sha256.txt`）；`check_boot_layout.py` 输出 `[BOOT-LAYOUT] OK`（见 `boot_layout.txt`）。

## 2. 版本归属定位与结论

- 历史失败证据 `docs/status/evidence-m2-05b-sopwith/serial_sopwith_debian_verneed_fail.txt` 中，加载原版/探针时出现 `libSDL-1.2.so.0: version 'GLIBC_2.1/2.3/2.4/2.7/2.15/2.17/2.28/2.29/2.34' not found (required by /bin/m1_sdlinput.elf)`。当时据此推断“verneed 的 `vna_other` 被拿去查错了 `link_map`”，但未做对象级验证，也未锁定具体提交。
- 本轮用 `readelf -V` 复核：`sopwith_deb` 可执行文件的 `DT_VERNEED` **只有 `libc.so.6`** 一项，不含对 libSDL 的 GLIBC 版本需求；libSDL 的 `DT_VERDEF` 为自有 `SDL_1.2`，`DT_VERNEED` 为 `libc.so.6`/`libm.so.6`。当前 ELF32 加载路径按对象各自的索引解析，未出现版本错位。
- 当前内核在 Debian glibc 2.36 与旧 Ubuntu glibc 2.35 rootfs 上都能加载 libSDL/libc 并进入游戏/设置模式，不再复现历史报错；不需要也不采用“给 libc 补空 GLIBC 版本节点”的绕行。历史报错发生在 2026-12-15 的 i386 ABI/ELF32/文件映射连续修复窗口，本轮未逐 commit 二分到唯一消除提交（旧 C3 测试内核对照同样不再报版本错，但在加载后停住，无法作为有效分界）；关闭依据是当前内核在两种 glibc rootfs 上的实测与版本表原样通过，而不是对旧内核行为的推断。

## 3. 排查中修复：`FBIOPUT_VSCREENINFO` 被 fbdev no-op 提前拦截

- 现象：修复前启动原版 `sopwith_deb` 能加载但不报版本错误，画面近全黑（16 色、绝大部分像素 0..3）。QEMU monitor 寄存器/栈回溯显示进程实际停在 `Timer_Sleep → SDL_Delay → nanosleep → clock_nanosleep → sys_sleep`，已进入标题菜单等待输入，并非死锁。
- 根因：`kernel/arch/x86_64/syscall64_full.c` 的 `sys_ioctl` 中，早期为固定 32bpp 帧缓冲加入的写侧 no-op 分支把 `0x4601 FBIOPUT_VSCREENINFO` 与 `FBIOPUTCMAP`/`FBIOBLANK`/`FBIO_WAITFORVSYNC`/`FBIOPAN_DISPLAY` 一起直接返回 0（该分支由 `19ff0a6` 引入）。SDL 请求 640x400 8bpp 时得到成功返回，误以为模式已切换，按 8bpp 索引写实际 32bpp 帧缓冲，画面变成近黑噪点；真正的 M2-03 模式切换分支从未执行。
- 修复：将 `0x4601 FBIOPUT_VSCREENINFO` 从提前 no-op 条件中移除，保留其它写侧 ioctl 的无害接受语义，让 `FBIOPUT_VSCREENINFO` 进入后续真正的模式切换/尺寸切换分支。修复后串口打印 `[GFX64] Mode set: 0x280x0x190x0x20 pitch=0xA00 fb=0xFD000000`，640x400 彩色标题页、对局与键盘操作恢复；退出时恢复 1024x768 并释放 fb owner。

## 4. 边界与后续

- **pre-desktop serial shell 退出后黑色帧缓冲（非缺陷边界）**：本轮在未进桌面的串口 shell 中启动全屏 SDL 程序，退出后日志确认 `[FB] mode restored on exit`、`[FB] owner released on exit` 且进程 `code 0`，但帧缓冲保持黑色（`04_sopwith_exit_black.png`）。原因是该启动路径没有桌面/图形合成器接管重绘，串口 shell 只输出串口日志；不是模式或 owner 未恢复。桌面路径退出恢复由 C4 G3 证据覆盖（`evidence-c4-mmap-2026-12-24/g3_c4/11_desktop_restored.png`）。
- 本轮未重跑完整 SMP2 G3（C5 验收要求为原版 `sopwith` 与 `glibchello`/Xorg 回归，均已通过）；下一阶段 C6 按路线推进桌面/系统接口小项。
- 历史 C3/C4 开放项保持原状态：`OPEN-C3-01`（根 fs SDL1.2 无音频）、`OPEN-C4-01/05`（P1）及 `OPEN-C4-02/03/04/06`（P2）等不因 C5 关闭。

## 5. 关联

- 路线：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)、[ROADMAP.md](../planning/ROADMAP.md)
- 已关闭问题：[OPEN_BUGS.md](OPEN_BUGS.md)（`OPEN-M2-05b-01` 关闭并归档至 [OPEN_BUGS_HISTORY_2026-12-01.md](../history/OPEN_BUGS_HISTORY_2026-12-01.md)）
- 证据目录：[evidence-c5-verneed-2026-12-25](evidence-c5-verneed-2026-12-25/)
- 相关历史证据：[evidence-m2-05b-sopwith](evidence-m2-05b-sopwith/)