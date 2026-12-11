# P2 前置：64 位内嵌字体迁到 rootfs（2026-12-11）

## 结论

64 位内核不再链接 `font_data.c`（DejaVuSans 子集）和 `cjk_font_data.c`
（DroidSansFallback 子集）两个数组。`gfx64_init()` 在 ext2 已挂载后从 rootfs 读取：

- `/fonts/DejaVuSans-Subset.ttf`
- `/fonts/DroidSansFallback-Subset.ttf`

64 位内核二进制从 1,389,304 字节降到 1,226,488 字节，少 162,816 字节
（约 159KiB）。`nm` 中已无 `dejavu_sans_font_data` / `hepu_cjk_font_data`
符号。

## 为什么 CJK 用 Droid 而不是 Noto

`NotoSansCJK-Subset.ttf` 是 CFF/OpenType；`ttf64_init_cjk()` 只解析 TrueType
`glyf`，实测会打印 `CJK font parse failed`。因此从 `cjk_font_data.c` 的原字节
导出 `kernel/fonts/DroidSansFallback-Subset.ttf`（119,612 字节，TrueType），
rootfs 与内核使用同一份字形，避免字体格式不兼容和视觉漂移。

## 改动

- `kernel/arch/x86_64/gfx64.c`
  - 删除 `dejavu_sans_font_data` / `hepu_cjk_font_data` 的 extern 和初始化。
  - 新增两个静态 BSS 缓冲（64K / 400K），用 `ext2_64_read_file()` 读取；
    缺文件时退到 8×16 点阵，并明确打印 `missing` / `parse failed`。
- `kernel/arch/x86_64/Makefile`
  - 从链接列表移除 `font_data.c`、`cjk_font_data.c`；源文件保留给
    `tools/gen_ui_cjk_font.py` 等生成器使用。
- `kernel/fonts/DroidSansFallback-Subset.ttf`
  - 新增，从 `cjk_font_data.c` 原字节导出，作为 rootfs 的 CJK 资产。
- `tools/make_single_img64.sh`、`tools/make_hybrid_img.sh`、
  `tools/build_uefi_dual.py`、`tools/make_uefi_dual_img.sh`
  - rootfs `/fonts` 同步写入 `DejaVuSans-Subset.ttf` 和
    `DroidSansFallback-Subset.ttf`。

## 证据

- `raw/sizes.txt`：改动前后 64 位内核体积与 section。
- `raw/build64.txt`：重建日志。
- `raw/serial-64-fonts.txt`：QEMU 启动日志，关键行：

```text
[GFX64] TrueType font loaded from /fonts/DejaVuSans-Subset.ttf
[GFX64] CJK font loaded from /fonts/DroidSansFallback-Subset.ttf
[DESKTOP64] Desktop initialized: 1920x1080
```

- `screen-64-fonts.jpg`：1920×1080 QEMU `screendump`，64 位锁屏，字体从
  `/fonts` 加载后正常渲染。
- `raw/check_docs.txt`：`warns=0 errors=0`。

复现：

```bash
make -C kernel/arch/x86_64 -j4
bash tools/make_single_img64.sh
qemu-system-x86_64 -drive file=/tmp/hepu64_single.img,format=raw \
  -m 256 -display none -serial file:/tmp/p2_64d.ser
```

## 边界

- 32 位 UI 仍使用 `ui_font32_data.c` 的 149KB 合并字体；`wallpaper_data.c`
  的 331KB RGBA 也仍在核内。它们属于 P2 下一块。
- `gfx64_init()` 在 `bootopts_nographics()` 保护模式下不会执行，文本终端仍走
  8×16 点阵，不依赖 `/fonts`。
- 如果 rootfs 缺少字体，64 位图形不会崩溃，但会退回点阵；这和无盘调试启动
  的行为一致。
