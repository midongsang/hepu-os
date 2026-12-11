# P2 前置：32 位 UI 字体与默认壁纸迁到 rootfs（2026-12-11）

## 结论

32 位内核不再编入两块桌面资产：

- `kernel/arch/x86/ui_font32_data.c` 的 149,104 字节 UI 合并字体；
- `kernel/arch/x86/wallpaper_data.c` 的 331,776 字节预解码 RGBA 壁纸。

它们改为在 ext2 挂载后从 rootfs 读取：

- `/fonts/HepuUI32.ttf`
- `/usr/share/wallpapers/hepu-default-384x216.rgba`

32 位 BIN 从 2,403,557 降到 1,922,789 字节，少 480,768 字节；`nm` 中已无
`hepu_wp_default`、`hepu_ui_font32`、`dejavu_sans` 等内嵌符号。缺文件时仍有
点阵字体和纯色桌面兜底，不阻塞启动，也不再每帧重试壁纸读取。

这一块完成后，P2 前置的字体（32/64 默认字体、32 位 UI 字体）和壁纸都已经
离开内核二进制；桌面进程本身尚未搬出内核，边界见文末。

## 改动

- `kernel/fonts/HepuUI32.ttf`（新增，149,104 字节）
  - 从 `kernel/arch/x86/ui_font32_data.c` 的原字节导出，内容不变。
- `assets/wallpapers/hepu-default-384x216.rgba`（新增，331,776 字节）
  - 从 `kernel/arch/x86/wallpaper_data.c` 的原字节导出，384×216 RGBA。
- `kernel/arch/x86/font32.c`
  - 新增 `f32_ui_load_from_file()`：静态 200KB BSS 缓冲，读
    `/fonts/HepuUI32.ttf` 后调用原有 `f32_ttf_init()`；读不到打印
    `[FONT32] UI font missing, bitmap fallback`。
- `kernel/arch/x86/kernel_init.c`
  - 删除早期 `f32_ttf_init(hepu_ui_font32_data, ...)`；字体加载延后到
    ext2 可用之后。
- `kernel/arch/x86/init_sequence.c`
  - 在 `INIT_PHASE_SERVICES` 阶段、`font_load_default_config()` 之后调用
    `f32_ui_load_from_file()`。
- `kernel/shared/desktop/hpdesk.c`
  - 32 位 `hs_wp_load()` 对索引 0 优先读
    `/usr/share/wallpapers/hepu-default-384x216.rgba`，填进 `g_wp_png`，
    完全绕开会在 32 位卡死的 `png64_decode`。
  - 缓冲为 `WP32_RAW_SIZE + 1`：`ext2_64_read_file()` 对 331,776 字节实际
    返回 331,775（0x50FFF），多一个字节并接受 `rn >= 331776` 后稳定通过。
  - 新增 `g_wp_failed_idx`：同一索引读取失败后直接返回 0，避免无盘启动时
    每帧重试和串口刷屏；成功时清空。
- `Makefile`
  - 32 位 `C_SRCS` 过滤 `wallpaper_data.c`、`ui_font32_data.c`、
    `font_data32.c`；源文件保留，生成器仍可读取。
- `tools/make_hybrid_img.sh`、`tools/make_single_img64.sh`、
  `tools/build_uefi_dual.py`、`tools/make_uefi_dual_img.sh`
  - rootfs 写入 `HepuUI32.ttf`、`hepu-default-384x216.rgba`，并继续写入
    32/64 默认字体资产。

## 证据

体积与符号见 `raw/sizes.txt`；构建日志见 `raw/build32.txt`、`raw/build64.txt`。

32 位正常启动（`-kernel` + 混合镜像），关键串口：

```text
[FONT32] UI TrueType loaded from /fonts
[WP32] raw read=0x00051000 need=331776
[HPD] wallpaper done
[EDESKTOP] first frame via registry
```

- `screen-32-wallpaper-ui.jpg`：1920×1080 QEMU `screendump`，深色壁纸、中文
  Settings 界面，字体和壁纸都来自 rootfs。
- `raw/serial-32-wallpaper-ui.txt`：完整 32 位串口。

32 位无盘回退（不挂镜像）：

```text
[FONT32] UI font missing, bitmap fallback
[WP32] raw read=0xFFFFFFFF need=331776
[EDESKTOP] first frame via registry
```

`WP32` 只出现一次，桌面仍启动；完整串口见
`raw/serial-32-nofs-fallback.txt`。

64 位回归（壁纸失败缓存补丁后重建）：

```text
[GFX64] TrueType font loaded from /fonts/DejaVuSans-Subset.ttf
[GFX64] CJK font loaded from /fonts/DroidSansFallback-Subset.ttf
[DESKTOP64] Desktop initialized: 1920x1080
```

- `screen-64-lock.jpg`：64 位锁屏，壁纸正常。
- `screen-64-desktop.jpg`：点击解锁后的 64 位桌面，壁纸和 Settings 正常。
- `raw/serial-64-wallpaper.txt`：完整 64 位串口。

复现：

```bash
# 32 位
make -j4
bash tools/make_hybrid_img.sh
qemu-system-i386 -kernel build_v250/kernel.elf \
  -drive file=/tmp/hepu64_hybrid.img,format=raw -m 256 \
  -display none -serial file:/tmp/p2_final32.ser

# 64 位
make -C kernel/arch/x86_64 -j4
bash tools/make_single_img64.sh
qemu-system-x86_64 -drive file=/tmp/hepu64_single.img,format=raw \
  -m 256 -display none -serial file:/tmp/p2_final64.ser
```

32 位截图需等桌面首帧完成后再抓；本次在启动约 50 秒时第一次 `screendump`
仍只有顶栏，延后重抓才得到 `screen-32-wallpaper-ui.jpg`。

## 边界

- 桌面进程仍在核内。P2 的目标是把它搬出去时不再拖着大字体/壁纸镜像；本次
  只完成了资产外置，不等于桌面进程已经用户态化。
- `kernel/gfx/fonts/font_default.h`、`font_cjk.h`、`font_data32.c` 等源文件
  仍在仓库中，但已不参与 32 位链接；保留给生成器和后续清理。
- `kernel/arch/x86/font_zh_data.h`（约 407KB）仍被 `vga_cjk.c` 使用，属于
  文本模式 CJK 路径，不在本次桌面资产范围。
- `make_hybrid_img.sh` 仍未写入 `/fonts/OpenMonoNerd-Regular.ttf`，32 位终端
  继续回退 UI 字体；这是改动前就存在的镜像内容缺口。
- 32 位磁盘 stage2 仍走 CD-ROM LBA500 旧分支，本次验证是 `-kernel` 加挂载
  镜像，不等于 32 位磁盘完整引导通过。
- P1 真机三台（UEFI x86_64、legacy BIOS 32 位、8GB 以上 SMP2）仍未开始，
  没有物理机证据。
