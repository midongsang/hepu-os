# M69 16bpp 扫描输出兼容（2026-12-10）

## 现象

Android Limbo x86 上直接跑已发布的 `v0.68.0` `hepu64_single.img`（`cirrus` 显卡、
1024×768×16bpp）时黑屏，只剩引导器进度条残留。本地 QEMU 6.2 复现完全一致：

- `-vga cirrus`：`[GFX64] Mode set: 0x400x0x300x0x10 pitch=0x800`，串口已经走到
  `[DESKTOP64] Desktop running with mouse support`，但 screendump 停在启动文本，
  非黑像素只有 4.05%。
- `-vga std`：`bochs dispi 1920x1080x32`，桌面正常，非黑 100%。

## 根因

`gfx64.c` 把“32bpp”当成全局前提：`put_pixel`/`fill_rect`/`blend_image`/
`blit_to`/快照/清屏都按 `uint32_t` 指针与 `gfx_pitch/4` 步进，并且多处直接
`if (gfx_bpp != 32) return`。于是 16bpp 下后台缓冲能合成、`present` 却没有可用的
提交路径，屏幕停在引导器留下的文本帧。

## 做法（对齐 Linux `simpledrm` / `fbdev`）

不写 Limbo 专用镜像，也不给后端加格式参数，而是把“渲染格式”和“扫描输出格式”分开：

- **渲染目标固定 32bpp XRGB8888**：后台缓冲、窗口 surface、静态层一律 `width*4` 紧排；
  非前台 `gfx_target` 不再读扫描输出 pitch。
- **扫描输出按 `gfx_bpp` 转换**：`present` / `present_region` 走 `gfx64_blit_rect32()`，
  写 32bpp、RGB565（16bpp）或 BGR888（24bpp）；只转脏区，保留光标局部刷新。
- **契约如实描述**：`fb_desc_t` 的 `pitch/bpp/format` 描述扫描输出，
  `FB_DESC_FLAG_ACQUIRE_32BPP` 明示 `SYS_FB_ACQUIRE` 拿到的是 32bpp 后台；
  结构仍是 7 字段 / 32 字节，ABI 未变。
- **自检不再跳过 16bpp**：`gfx64_display_backend_selftest()` 比较显存读回的原生字节
  与后台按扫描格式打包的期望字节，同时校验 mirror 与后台逐字节一致。

改动文件：`kernel/arch/x86_64/gfx64.c`、`kernel/arch/x86_64/lib64.c`、
`kernel/arch/x86_64/display_mirror.c`、`kernel/shared/gfx/display_backend.h`、
`kernel/arch/x86/sys_fb.c`、`user/apps/fbdesc.c`、`user/apps/udesk32/udesk32.c`、
`user/libhepu/include/hepu/fb.h`、`docs/architecture/GRAPHICS_STACK.md`。

## 验证

同一构建镜像 `/tmp/hepu_m69_p2/hepu64_single.img`，QEMU 6.2，`-cpu qemu64 -smp 1 -m 1024`，
固定 `-rtc base=2026-12-10T06:00:00,clock=vm`：

| 场景 | 结果 |
|---|---|
| `cirrus` 1024×768×16 锁屏 | `shots/m69_16bpp_lock_1024x768.png`，整屏锁屏 |
| `cirrus` 16bpp 点击→登录→进桌面 | `[LOCK] lock -> login -> unlocking -> desktop`，`shots/m69_16bpp_desktop_1024x768.png` 为完整桌面（顶栏/Dock/Settings/天气卡） |
| `cirrus` 16bpp 后端自检 | `[GFXDB] backend equivalence PASS bpp=0x10 lfb=0x37B19DC5 exp=0x37B19DC5 mirror=0x52F49DC5` |
| `std` 1920×1080×32 | `shots/m69_32bpp_lock_1920x1080.png`；后端自检 `PASS bpp=0x20 lfb=exp=mirror=0xEB919DC5` |
| 32bpp 与 `adb77ff` 基线逐像素比对 | 同 RTC、同光标位置，`diff bbox=None`，0 差异 |
| 16bpp present 转换正确性 | `lfb` 原生字节 hash == 后台按 RGB565 打包 hash |
| 完整门禁 | `raw/gate.log`：`GATE: PASS`（32/64 构建、VFS 跨启动、p3-security 2/2/0、KUnit 3/3、64 位 shell UP/SMP2 + desktop SMP2、布局审计 612 单元格 0 error） |
| 文档一致性 | `tools/check_docs.py` warns=0 errors=0 |

## 边界

- 24bpp 转换代码已写，但 QEMU 6.2 的 `cirrus` 只给 16bpp、`std` 只给 32bpp，
  没有可用的 24bpp 模式实测。
- `mirror` 固定为 32bpp RAM 副本；16bpp 下的等价性由“mirror == 后台”这一半覆盖，
  `lfb == 期望打包字节` 由另一半覆盖，未做 24bpp 实测。
- `font64_draw_char()` 的点阵兜底仍按 32bpp 写；正常路径 TTF 已加载，未触发兜底。
- `gfx64_blit_to()` 通过 `dstfb == front_buffer` 推断目标格式，非前台目标默认 32bpp
  紧排；将来接 24bpp 离屏 RT 需要显式目标描述。
- Limbo 真机尚未实测：用户配置里 `CPU n270` 是 32 位 Atom、无 long mode，64 位镜像
  在该 CPU 模型上无法执行，需要改成 `qemu64` 等 x86_64 模型。
- 分辨率/EDID 策略（M70）未混进本次改动。
