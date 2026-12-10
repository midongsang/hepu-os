# M70-4：32 位内核吃引导器的显示模式（2026-12-10）

## 变更

1. `kernel/boot/multiboot.c`
   - 16bpp（type=1）模式不再判"不支持"。原来只有 8/24/32bpp 能进 LFB，
     cirrus 这类只有 16bpp 的卡上 32 位线直接回落 VGA 320×200。
2. `kernel/gfx/gfx_vbe.c`、`kernel/arch/x86/vga_gfx.c`
   - 绘制格式与扫描输出格式拆开：`gfx_bpp/gfx_pitch` 描述绘制缓冲（≥16bpp 模式
     固定 32bpp XRGB），新增 `gfx_out_bpp/gfx_out_pitch` 描述真实扫描输出；
   - 新增 `gfx_present_rows()`，present 时逐行把 32bpp 转成扫描输出的
     32/24/16/8bpp（16bpp 按 RGB565）；
   - `gfx_flip()` 与 `vbe_present()` / `vbe_present_region()` 全部走这条转换，
     不再按 32bpp 直接 memcpy（24/16bpp 下原来整屏横条纹）。
3. `kernel/arch/x86/init_sequence.c`
   - 引导器已经给了 VBE 模式（`gfx_boot_vbe_present()`）时也让 `vga_gfx_init()`
     接管，把 `gfx_*` 落到真实模式。原来被 `gfx_has_vbe_fb()` 挡掉，`gfx_width/
     bpp` 停在 320×200×8，提交 stride 全错。
4. `kernel/arch/x86/gfx64_compat.c`、`kernel/arch/x86/font32.c`
   - 16bpp 的 alpha 混合（填充圆角、图标/壁纸合成、字体抗锯齿）补 RGB565 读写；
     字体入口不再对非 32bpp 直接 return。
5. `kernel/arch/x86/kernel.c`
   - 读 `0x6000` 模式块作为 multiboot 字段缺失时的兜底（32bpp 才采纳）。
6. `tools/hepboot/x86_64/stage2_64.S`
   - LBA32 分辨率请求匹配时，同一 (w,h) 优先选 ≥24bpp 的候选，扫不到再放宽到
     任意 bpp。原来按 4F01 枚举顺序取第一条，1920×1080 常先命中 16bpp，
     32 位内核只能丢弃。

## 结果（QEMU 6.2 + 自研 stage2，选 32 位内核）

| 配置 | 请求 | stage2 选中 | 32 位桌面 |
|---|---|---|---|
| `-vga std` | 无 | 1920×1080×32（dispi 同模式） | 1920×1080，正常 |
| `-vga cirrus` | 1024×768 | 1024×768×24 | 1024×768，正常 |
| `-vga cirrus` | 800×600 | 800×600×24 | 800×600，正常 |
| `-vga cirrus` | 1280×1024 | 1280×1024×16 | 1280×1024，正常（RGB565） |

串口关键行：

```
[M70] req picked=0500x0400x0010
[MB-VBE] 1280x1024 bpp=16 pitch=2560 type=1 fb=0xfc000000
[GFX] adopting boot VBE mode
[GFX-INIT] mode=1280x1024@32bpp pitch=5120 need=5120KB max=8100KB
```

## 回归

- `-vga std` 64 位锁屏仍 1920×1080（`shots/std64_regression_lock.png`）；
- `-vga std` 32 位（dispi 1920×1080×32）桌面正常（`shots/std_1920x1080x32.png`）；
- `tools/gate64.sh`：shell UP / shell SMP2 / desktop SMP2 全 PASS；
- `tools/audit_ui_layout.py` 0 error 0 warning；`tools/check_docs.py` 0/0。

## 未覆盖

- 真实硬件（无 dispi、只有 VBE 16bpp 的老卡）未实测；
- 24bpp 仅在 cirrus 的 VBE 模式上验证，没有真实 24bpp 硬件；
- 32 位 `Settings → Display` 的即时切换仍只走 dispi，cirrus 上依旧"重启生效"
 （LBA32 请求路径已可用）；
- 800×600 下部分窗口（Settings 约 590×450 逻辑像素）会互相遮挡，属最小尺寸/
  COMPACT 布局问题，不是本次显示格式问题。
