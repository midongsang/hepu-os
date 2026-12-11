# P2 前置：32 位内嵌字体迁到 rootfs（2026-12-11）

## 结论

32 位内核不再把 `font_default.h`（4.6MB 源码）和 `font_cjk.h`（5.9MB 源码）编进二进制。
启动到 `INIT_PHASE_SERVICES`、ext2 已挂载后，从 rootfs 读取：

- `/fonts/DejaVuSans.ttf`
- `/fonts/NotoSansCJK-Subset.ttf`

读不到时明确打印 `missing`，保留原有 8×16 点阵兜底，不阻塞启动。内核二进制从
4,139,205 字节降到 2,403,557 字节，少 1,735,648 字节（约 1.66MiB）。

这是 P2 的第一块，不是全部：64 位字体、32 位 UI 合并字体和壁纸数组仍在核内，见“边界”。

## 改动

- `kernel/gfx/gfx_font_manager.c`
  - 删除 `#include "fonts/font_default.h"`、`#include "fonts/font_cjk.h"`。
  - 新增 `font_load_file()`，用 `ext2_64_read_file()` 读字体到两个长期 BSS 缓冲：
    `g_font_default_buf[900K]`、`g_font_cjk_buf[1100K]`；字体注册表只保存指针。
  - `font_load_default_config()` 改为先读 rootfs；无盘启动走 `8×16` 点阵。
- `tools/make_hybrid_img.sh`
  - 32 位混合镜像的 ext2 根分区新建 `/fonts`，写入 `DejaVuSans.ttf` 与
    `NotoSansCJK-Subset.ttf`。
- `tools/make_single_img64.sh`、`tools/build_uefi_dual.py`、`tools/make_uefi_dual_img.sh`
  - 同步写入 `NotoSansCJK-Subset.ttf`，为后续 64 位字体外置准备同一份 rootfs 资产。

## 证据

- `raw/sizes.txt`：改动前后 ELF/BIN 与 section 对比。
- `raw/build32.txt`：重建日志。
- `raw/serial-32-fonts.txt`：32 位直接 `-kernel` 启动并挂载镜像，关键行：

```text
[GFX-FONT] loading default font config...
[GFX-FONT] registered font: DejaVu Sans (0x000B8D54 bytes)
[GFX-FONT] loaded /fonts/DejaVuSans.ttf
[GFX-FONT] registered font: CJK (Noto subset) (0x0004437C bytes)
[GFX-FONT] loaded /fonts/NotoSansCJK-Subset.ttf
[GFX-FONT] loaded 0x00000002 font(s) from config
[DESKTOP] elastic free desktop init done
```

- `raw/serial-32-nofs-fallback.txt`：无盘启动时两条 `missing`，随后
  `no default fonts found, using built-in bitmap`，桌面仍启动。
- `screen-32-fonts.jpg`：1920×1080 QEMU `screendump`，32 位桌面与设置窗口，
  字体来自 `/fonts`。

复现：

```bash
make -j4
bash tools/make_hybrid_img.sh
# 用 python 把 LBA33 配置扇区写成 HPCF + 02（32 位）
qemu-system-i386 -kernel build_v250/kernel.elf \
  -drive file=/tmp/p2_32.img,format=raw -m 256 -display none \
  -serial file:/tmp/p2k.ser
```

## 边界

- 64 位仍走 `gfx64.c` 内的 `dejavu_sans_font_data` / `hepu_cjk_font_data`，本次未动。
- 32 位 UI 仍用 `ui_font32_data.c` 的 149KB 合并字体，本次未动；它和
  `/fonts` 的默认字体是两条路径。
- `wallpaper_data.c` 的 331KB RGBA 仍在核内；32 位 PNG 解码会卡死，搬它需要
  预解码 RGBA 文件或保留无盘兜底。
- 32 位磁盘镜像的 stage2 目前仍按 CD-ROM LBA500 分支加载 32 位内核，直接
  `-kernel` 验证通过；磁盘镜像完整引导 32 位属于 P1 真机/引导器工作，不在本次改动内。
- `make_hybrid_img.sh` 没有写入 `OpenMonoNerd-Regular.ttf`，32 位终端继续回退
  UI 字体；这是改动前就存在的镜像内容缺口，不是本次引入。
