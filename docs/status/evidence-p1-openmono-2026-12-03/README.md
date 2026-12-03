# OpenMono Nerd 终端字体证据（2026-12-03）

## 范围

HepuOS **64 位与 32 位桌面终端均支持** `OpenMono Nerd` 等宽 Nerd Font，覆盖代码编辑和命令行场景：

- 终端独立 face 与 UI/CJK face 分离，ASCII、拉丁、制表符、Powerline、Git/文件/提示图标共用同一 600-unit cell；12px 下 cell 实测 7px。
- 运行时从 `/fonts/OpenMonoNerd-Regular.ttf` 加载完整字体（3,316,360 字节，16,317 glyphs）；文件缺失或自检失败时回退 UI 字体，内核不内置 632KB 子集，避免超过 stage2 的 1.25MB 载入上限。
- 终端按码点给 Nerd 图标着色：folder 琥珀、file 蓝、code 青、git 紫、check 绿、fail/warn 红、Powerline 青绿。
- `ls` 在终端 face 可用时显示 `U+F07B`/`U+F15B`/`U+F121` 图标；`ver` 输出 Git 分支和 check 图标；新增 `fontdemo` 展示 folder/file/code/git/check/warning 与等宽字符样张。
- 启用方式：`/etc/terminal.conf` 的 `font-family = "OpenMono Nerd"`，或注册表 `reg set font.terminal.family OpenMono Nerd` + `reg save`；注册表优先。改成 `DejaVu Sans` 等非 OpenMono 名称即关闭 terminal face。
- 32 位不单独维护 ttf32 光栅化器：`kernel/arch/x86/font32.c` 直接复用 `ttf64.c` 的 terminal face，并在 BSS 里放 3.4MB 静态缓冲，从 `/fonts/OpenMonoNerd-Regular.ttf` 一次读入；避开 32 位 kheap 的结构性问题。
- 32 位共享终端路径放开 `__i386__` 条件，`gfx64_compat.c` 补 `gfx64_set_font_face` / `gfx64_get_font_face` / `gfx64_term_font_available` / 终端测宽；`hpdesk_init` 在桌面启动前调用 `f32_term_load_from_disk()`。

## 验证

- 串口确认：`[TTF64] Terminal font loaded: 0x3FBD glyphs, 0xE tables`、`[FONT64] full OpenMono Nerd loaded from /fonts (0x329A88 bytes)`。
- 串口确认配置文件实际被读取：`[FONT64] terminal.conf font-family=OpenMono Nerd`。
- 截图 `terminal-fontdemo.png`：`fontdemo` 的 folder/code/file/git/check/warning 图标、大小写字母、数字、括号均在同一格宽内；`/etc/terminal.conf` 示例行可见。
- 截图 `terminal-ls.png`：`ls /` 的目录显示琥珀 folder 图标，配置文件/文本文件显示蓝色 file 图标，`ver` 显示 Git 分支 + 绿色 check。
- 截图 `terminal-config-off.png`：把 `font-family` 改为 `DejaVu Sans` 后，`fontdemo` 明确提示 `OpenMono Nerd is not active`，终端回退 UI 字体，证明配置开关真实生效。
- 32 位串口确认：`[FONT32] TrueType loaded`、`[HP32-FS] /fonts/OpenMonoNerd-Regular.ttf ... n=0x00329A88`、`[FONT32] OpenMono Nerd loaded from /fonts`、`[EDESKTOP] desk_start on 32-bit`、`[EDESKTOP] first frame via registry`。
- 32 位截图 `terminal32-fontdemo.png`：`fontdemo` 的 folder/code/file/git/check/warning 图标、大小写字母、数字与 `/etc/terminal.conf` 示例行可见；`ls` 的 `dev/` folder 图标与 `ver` 的 Git 分支/check 也在同一终端中渲染。
- 32 位内核 `build_v250/hepu-kernel.bin` 为 4,084,545 字节，仍低于 stage2 32 位 4.1MB 载入区上限；新增的 3.4MB 字体缓冲在 BSS，不增加 bin 文件体积。
- 全量门禁：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`，见 `gate64.log`。首轮 shell-up 曾在既有 `date` 断言上出现一次时序抖动；单独重跑和全量复跑均通过，与本次字体改动无关。
- 64 位演示镜像为 `/tmp/font_demo2.img`、`/tmp/font_demo_ls.img`、`/tmp/font_demo_fallback.img`，通过 `/system.conf` 的 `lock=0` 直进桌面，避免锁屏输入干扰取证。
- 32 位演示镜像为 `/tmp/font_demo32.img`，启动配置扇区（LBA33）写入 32 位选择，`/system.conf` 的 `lock=0` 直进桌面；`/etc/hepushell/autostart.cmd` 依次执行 `fontdemo`、`ls /`、`ver`。

## 产物

- `terminal-fontdemo.png` / `desktop-fontdemo.png`：64 位字体样张特写与整屏。
- `terminal-ls.png` / `desktop-ls.png`：64 位目录图标与 Git 状态特写与整屏。
- `terminal32-fontdemo.png` / `desktop32-fontdemo.png`：32 位字体样张、`ls` 图标与 Git 状态的终端特写/整屏。
- `serial32-fontdemo.txt`：32 位字体加载与桌面首帧串口证据。
- `terminal-config-off.png`：配置关闭后的回退效果。
- `serial-fontdemo.txt` / `serial-ls.txt` / `serial-config-off.txt`：对应串口日志。
- `gate64.log`：64 位全量门禁复跑输出。
- `sha256.txt`：内核、字体、配置和两张关键截图的哈希与大小。

## 边界（不要过度解读）

1. 终端 face 已接入 64 位与 32 位桌面；32 位走 `font32.c` 的复用路径，不是独立 ttf32 实现。
2. `ttf64` 只解析 cmap format 4；完整字体 BMP 图标可用，Material Design/Plane 15/16 等 format 12 图标尚不支持。
3. 终端字体依赖根分区存在 `/fonts/OpenMonoNerd-Regular.ttf`；无盘/安装介质未内置字体时回退 UI 字体，这是为守住 stage2 1.25MB 载入上限的取舍。
4. `OpenMonoNerd-Terminal.ttf` 632KB 子集作为历史候选保留，当前不链入内核，也不参与启动流程。
5. `font-family` 配置在首次终端绘制时缓存；修改 `/etc/terminal.conf` 后需重启生效。
6. `ls` 图标没有独立开关；只有 terminal face 可用时才显示。
