# M70-7 4K 与大屏缓冲扩容证据（2026-12-11）

状态：代码已提交前验证完成；未发版，版本仍为 `0.69.0`。

## 改动

- `kernel/arch/x86_64/gfx64.c`
  - 后台缓冲从固定 `GFX_MAX_BUF=1920*1080*4` 改为按需增长：
    `back_buf_reserve_locked()` 按 `max(1920*1080*4, w*h*4)` 分配，旧缓冲不释放；
  - 扩容时若 `gfx_target` 原指旧缓冲，跟随切到新缓冲，避免 4K 坐标写进 8.3MB 旧块；
  - `gfx64_switch_runtime_mode()` 切模式前先扩容，失败返回 `-5` 不切；
  - 切模式后只补 `old_h*old_pitch..w*h*4` 的 LFB 页表映射，避免整段重映射；
  - 启动 4K 时首次 `set_target_back()` 直接分配 33MB。
- `tools/hepboot/x86_64/stage2_64.S`
  - VBE 候选过滤上限 `2560x1440` → `3840x2160`。
- `tools/hepboot/uefi/hepboot_uefi.c`
  - GOP 评分不再对 `3840x2160` 扣 2,000,000；其他超过 2560x1440 的模式仍扣分。
- `tools/audit_ui_layout.py`
  - 静态检查从“固定按 1080p 分配”改为“有按需扩容函数 + 切模式前调用”。
- `tools/hepboot/x86_64/stage2_64.S`（M70-7b）
  - 32 位候选封顶 `1920x1080`，串口打印 `[M70] 32-bit cap 1920x1080`；
    避免 32 位内核在 4K 下 33MB 分配失败后回退 8.3MB 越界。

## 实测矩阵

| 场景 | 结果 | 关键日志 |
|---|---|---|
| 64 位最终镜像，1080p 启动 | 1920×1080 桌面正常 | `[GFX-BB] pages=000007E9 bytes=007E9000` |
| 64 位，2560×1440 启动 | 2560×1440 桌面正常，缓冲 14.7MB | `[GFX-BB] pages=00000E10 bytes=00E10000` |
| 64 位，3840×2160 启动 | 3840×2160 桌面正常，缓冲 33MB | `[GFX64] bochs dispi 0xF00x0x870x32`、`[GFX-BB] pages=00001FA4` |
| 1080p 启动后运行中切 4K | 成功，无页故障 | `[GFX-BB] 0x7E9→0x1FA4`、`[GFX64] lfb map pages=000017BB fail=0`、`[DISPLAY] live mode ... rc=0` |
| 32 位最终镜像，1080p | 1920×1080 桌面正常 | 见 `raw/final_32bit_1080_serial.txt` |
| 32 位候选封顶 | 候选 0x36→0x2A，桌面 1920×1080 | `[M70] 32-bit cap 1920x1080` |
| 64 位候选不受影响 | 候选仍 0x36，桌面正常 | 见 `raw/64bit_after_32bit_cap_serial.txt` |
| 64 位门禁 gate64 | PASS（一次 desktop marker 缺失，同字节重跑 PASS） | `raw/gate64.log` |
| 布局审计 / 文档检查 | 0 error / 0 warning | `raw/audit_ui_layout.log`、`raw/check_docs.log` |

截图：

- `shots/boot_2560x1440.png`（2560×1440）
- `shots/boot_3840x2160.png`（3840×2160）
- `shots/runtime_1080_to_3840.png`（运行中切到 4K 后）
- `shots/final_1920x1080.png`（最终 64 位 1080p）
- `shots/final_32bit_1920x1080.png`（最终 32 位 1080p）

## 测试条件与边界

- 4K 需要 QEMU `-device VGA,vgamem_mb=64 -m 1536`；默认 16MB vgamem 下 dispi 拒绝 4K。
- 4K 启动与运行中切 4K 的截图使用临时测试补丁把 4K 加入启动/运行时模式表；
  补丁已删除，提交代码只保留通用的按需扩容与映射逻辑。真实 4K 由 EDID/请求/固件模式表进入同一路径。
- UEFI GOP 的 4K 选择只做了编译，QEMU OVMF 无法构造 4K GOP 模式，未做启动实测。
- 32 位不做 4K：候选封顶 1920×1080。原因是 32 位没有运行期 VBE 设模式，
  `gfx_target_realloc()` 失败会回退静态 8.3MB 并越界；封顶后不会再进入 4K 路径。
- 4K 100% 缩放下 UI 按像素保持原尺寸，视觉上很小；当前缩放口径仍是“默认 100%，仅 EDID DPI>200 自动 150%”。
