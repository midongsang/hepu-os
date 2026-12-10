# M70-5 EDID 取证（2026-12-11）

## 做了什么

stage2 在 `4F00` 成功后用 VBE `4F15` 读 EDID：

- `BL=00` 探测 DDC（返回 BX bit0/1）；
- `BL=01` 读 128 字节到 `ES:0x0200`（线性 `0x7200`）；
- 校验头 `00 FF FF FF FF FF FF 00` 与 128 字节校验和；
- 解析第一个 detailed timing descriptor（`+54`）：pixel clock、hactive/vactive（`+58/+61` 高 4 位）、
  物理尺寸 mm（`+68` 高/低 4 位）；
- 合理性检查后写 `0x6200`：`"HEDD" + w_mm + h_mm + pref_w + pref_h + clk + flags`；
- 串口打印 `[M70] edid=WxH mm=WxH`。

挑选顺序改为：**LBA32 用户请求 → EDID 首选 → 偏好表**。EDID 首选同样两轮：先 ≥24bpp，再任意 bpp。
选中后打印 `[M70] edid picked=WxHxBPP`。

桌面侧 `hpdesk.c`：

- `hs_edid_summary()` 读 `0x6200` 并校验 `HEDD` 与范围；
- `hs_edid_dpi()` 用 `px/mm` 对角线算 DPI（`math64_isqrt`，四舍五入）；
- `hs_display_auto_scale()` 改为「默认 100%，仅 DPI>200 时 150%」，串口 `[SCALE] edid dpi=… -> …%`；
- Settings Display 页 `Current:` 下新增 `Monitor preferred: <w>x<h> <w>x<h>mm <dpi> DPI`，
  无 EDID 时显示 `no EDID (100%)`；UI Scale 说明为 `Default 100%; auto 150% only if DPI > 200.`。

## 实测

### 1) `-vga std`，EDID 开启（QEMU 默认 EDID：1024×768 / 260×195mm / 100 DPI）

```
[M70] edid=0400x0300 mm=0104x00C3
[M70] edid picked=0400x0300x0018
[SCALE] edid dpi=00000064 -> 00000064%
```

stage2 选 1024×768×24；有 dispi 时内核随后切 1920×1080×32，桌面仍是 1920×1080。
Settings 显示页见 `shots/std64_display_edid.png`：`Current: 1920 x 1080`、
`Monitor preferred: 1024x768 260x195mm 100 DPI`、`Runtime: 1920x1080, 1600x1200, 1280x1024, 1152x864`。

### 2) `-vga std`，EDID 关闭（`-global VGA.edid=off`）

```
[M70] picked=0780x0438x0020
```

无 `[M70] edid=` 行，回落到偏好表首选 1920×1080×32；Settings 显示
`Monitor: no EDID (100%)`，UI Scale 仍 100%。见 `shots/std64_display_no_edid.png`、
`shots/std64_lock_no_edid.png`。

### 3) 32 位内核（`HPCF` choice=2）在 stage2 选中 1024×768×24 后

修掉一处 M70-4 遗留的不一致：`kernel.c` 只接受 32bpp 引导模式，EDID 选中的 24bpp 被丢掉后
`vbe_*` 为空，`init_sequence` 退回 320×200×8；同时 dispi 已在 `kernel_init` 把硬件切到
1920×1080×32，两边不一致时就出现整屏重复条纹。现在：

- `kernel.c` 接受 16/24/32bpp 引导模式（present 已支持这些扫描格式）；
- `kernel_init.c` 在 dispi 成功后把引导模式记录同步成 dispi 实际模式，
  `vga_gfx_init()` 再跑一次也得到同一组值。

```
[GFX] true-color mode applied: 0x00000780x0x00000438@32bpp fb=0x0xFD000000
[GFX-INIT] vbe_fb=0xfd000000 w=1920 h=1080 bpp=32
[GFX-INIT] mode=1920x1080@32bpp pitch=7680 need=8100KB max=8100KB
```

32 位桌面见 `shots/std32_desktop_after_edid.png`（1920×1080，正常）。

## 边界

- EDID 只在 legacy/stage2 读；UEFI 路径仍用 GOP 枚举 + `HEPBOOT.CFG resolution=`，未接
  `EFI_EDID_ACTIVE_PROTOCOL`。
- QEMU `cirrus-vga` 没有 `edid` 属性，无法在 cirrus 上验 EDID；cirrus 走偏好表/请求。
- QEMU 默认 EDID 报 1024×768，所以 `std` 的 stage2 选中值从 1920×1080 变成 1024×768×24，
  随后 dispi 再切 1920×1080×32；桌面分辨率不受影响，但串口 `picked=` 会与以前不同。
- 自动缩放只认 EDID 物理尺寸 + DPI>200；没有 EDID 时永不自动放大。
- `vbe_build_candidates` 仍限制 `640≤w≤2560 / 480≤h≤1440`；EDID 首选为 4K 时不会进候选表，
  会回落到偏好表（1920×1080），4K 输出不在本轮范围。
