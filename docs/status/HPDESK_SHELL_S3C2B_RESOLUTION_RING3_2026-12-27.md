---
title: "hpdesk 能力迁入 S3c 切片 2b：运行时分辨率切换（SYS_DISPLAY SET_MODE、FB 重映射、窗口原生重排与冷启持久化）"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3c 切片 2b：运行时分辨率切换（2026-12-27）

> 范围：64 位 ring3 唯一默认桌面 `/bin/udesk64.elf`（`desk_shell`）、Settings GUI 与 64 位内核显示/内存路径。承接 [S3c-2a 状态](HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)。本切片只做**运行时分辨率切换 + 窗口原生重排 + 持久化**；UI 缩放 100–200%（原设计上限 250%，已按用户决定收口 200%） 仍归 S3c-2c。

## 1. 内核：SYS_DISPLAY SET_MODE 与 FB 重映射

- `kernel/include/hepu_display.h`：`HEPU_DISPLAY_ABI=2`，新增 `HEPU_DISPLAY_CMD_SET_MODE=1`（参数 `a2 = (w << 32) | h`）与错误码 `OK/ERR_MODE/ERR_PERM/ERR_SWITCH/ERR_REMAP`。
- `kernel/arch/x86_64/fs_mm_sys.c`：新增 `mm64_map_phys_internal_at(virt, phys, len, prot)`，在已预留 VA 上逐页建 PTE（`PRESENT|USER|可选 WRITE|NX|BORROWED`），失败撤销已建 PTE。
- `kernel/arch/x86_64/syscall64_full.c`：`wrap_fb_acquire` 不再按当前尺寸只映射一屏，而是按运行时模式表最大模式（1600×1200×4≈7.68 MB）用 `mm64_alloc_user_va` 预留 VA 再映射当前后台缓冲，记录 `g_fb_user_va/bytes/pages`；`wrap_display SET_MODE` 校验桌面进程为 FB owner + 模式在 `gfx64_runtime_mode_*` 表中，调用 `gfx64_switch_runtime_mode(w,h)`，成功后 `gfx64_clear_all(0)`，无论成败都用 `fb_owner_remap_current()` 在同一 VA 上拆旧 PTE 并重映射新后台缓冲；失败时若已切换则尝试回滚旧模式；owner 退出/释放时拆 PTE 并归还 VA。日志 `[SYSCALL] display set_mode WxH ok|...`。
- `kernel/arch/x86_64/shm64.c`：`SHM64_MAX_SEGS` 32→24、`SHM64_MAX_PAGES` 1024→2048（单段 8 MiB），段表 24×2048×8=384 KiB；内核布局 `check_boot_layout.py` 仍 PASS（73.39%，余量 383,672 B）。

## 2. 桌面：ceiling 表面、分辨率轮询与窗口原生重排

- 模式表（QEMU legacy std VGA 实测 6 个）：**1600×1200、1280×1024、1152×864、1024×768、800×600、640×480**；桌面所有窗口 SHM 按 ceiling=1600×1200、stride=1600 分配（每窗 7.68 MB），client 保持逻辑 w/h/stride 不变。
- `/data/k2_resolution`（内容 `WxH\n`）：Settings Display 页只写请求文件，`desk_shell` 启动时 `resolution_poll(1)` 应用一次，主循环每 16 tick `resolution_poll(0)` 检测变化→校验模式→`SYS_DISPLAY SET_MODE`→刷新 `SYS_FB_DESC`→`apply_runtime_resolution`；失败/非法则日志并回写当前有效模式。
- `apply_runtime_resolution`：全屏窗口铺满新屏并重算 `pre_fs_*`；最大化/贴靠窗口用 `snap_rect` 重算；普通窗口缩到工作区并夹回屏内；`restore_*` 夹紧；对 `HDESK_CAP_RESIZE` 应用发 `HDESK_EV_RESIZE` 由应用原生重排（旧应用保留盒式滤波回退）；跨分辨率不播壁纸淡入。锁屏缓冲 `g_lock_buf` 改为按 ceiling 一次性分配并复用。
- **ELF 段超限修复**：静态 `g_bg_cache[1600×1200]`（7.68 MB BSS）使 `udesk64.elf` RW PT_LOAD MemSiz 升到 `0x104f311`（≈17.1 MB），超过内核 `ELF64_MAX_LOADSZ=16 MiB`，首次启动报 `[ELF64] ERROR: Bad segment layout` 并回退文本模式（证据 `serial-elf-oversize-before-fix.txt`）。把壁纸缓存改为启动时按 ceiling `SYS_BRK` 动态分配（`g_bg_cache` 指针 + `g_bg_cache_cap_px`，失败则跳过背景缓存降级），ELF RW MemSiz 降到 `0x8fc311`（≈9.4 MB），通过加载；运行时仍获得 7.68 MB 缓存。

## 3. Settings Display 页

- 新增 `RESOLUTION` 行（row 5）：6 个模式按钮（`1600X1200 … 640X480`），当前模式高亮；点击写 `/data/k2_resolution` 并日志 `[SETTINGS-GUI] resolution request WxH rc=0`；中英文目录新增 3 条（分辨率/分辨率切换/界面缩放：S3C-2C 接入）。
- 修复第六行加入后底部说明文案压住按钮：说明整体下移一行（`ny = 86 + 6*52 + 2`，行距 16/16/18）。

## 4. QEMU 验证（SMP2，最终源码重建镜像）

测试镜像 `/tmp/s3c2b/s3c.img` → 复制 `test.img` 注入 fixture（`/system.conf`、`/account.conf`、`/lang.conf=zh`、`/data/k2_display.conf`，无旧分辨率/配色/壁纸残留）。

| 场景 | 结果 | 证据 |
|---|---|---|
| Display 中文页新布局 | 1024×768：当前模式/EDID/屏保/阴影/光标/分辨率 6 按钮全部可见，底部 3 行说明无重叠 | `01-display-page-1024.png` |
| 运行时切 1280×1024 | 点 `1280X1024`：`[SETTINGS-GUI] resolution request 1280x1024 rc=0` → `[GFX64] runtime mode 0x500x0x400 pitch=0x1400` → `[SYSCALL] display set_mode 1280x1024 ok` → `[DESK-SHELL] reflow windows=1 screen=1280x1024`；截图为 1280×1024，顶栏/侧栏/天气卡铺满新屏，Settings 原生重排 | `02-live-switch-1280x1024.png`、`serial-run2-live-switch.txt` |
| 冷启持久化 800×600 | 预置 `/data/k2_resolution=800X600` 冷启：启动即 `display set_mode 800x600 ok` → `resolution applied 800x600 -> 800x600`；桌面按 800×600 绘制，Settings 窗口夹到新屏内 | `03-cold-persist-800x600-desktop.png`、`04-settings-at-800x600.png`、`serial-run3-persist800.txt` |
| 最大化窗口跨分辨率原生重排 | 切 1280×1024 后点最大化：`[SETTINGS-GUI] resize 1268x894 reflow`，铺满工作区；再点 `800X600`：`display set_mode 800x600 ok` → `reflow windows=1 moved=1 screen=800x600` → `[SETTINGS-GUI] resize 788x470 reflow`，最大化窗口仍铺满 800×600 并按新宽度重排，非位图缩放 | `05-maximized-1280x1024.png`、`06-maximized-reflow-800x600.png`、`serial-run4-maximize-reflow.txt` |
| 启动布局 | `[BOOT-LAYOUT] OK: kernel=1058120/1441792 bytes (73.39%), margin=383672` | `check_boot_layout.txt` |
| `gate64.py --mode shell --smp 2` | PASS | `gate64-shell-smp2.txt` |
| `gate64.py --mode desktop --smp 2` | PASS | `gate64-desktop-smp2.txt` |
| 异常检查 | run2/run3/run4 串口 `PANIC/EXCEPTION/STACK SMASH` 均为 0 | `anomaly-check.txt` |

- 构建：`make -C kernel/arch/x86_64 -j4` 与 `make -C user -j4` 成功无 error；`hepu-kernel64.bin` 1,058,120 B、`udesk64.elf` 281,864 B、`settings_gui.elf` 114,176 B；`HEPU_IMG=/tmp/s3c2b/s3c.img ... tools/make_single_img64.sh` 成功。
- 展示图：`docs/assets/desktop-s3c2b-display-resolution-zh-2026-12-27.png`（中文 Display 页分辨率行）、`desktop-s3c2b-live-1280x1024-zh-2026-12-27.png`（实时切 1280×1024）、`desktop-s3c2b-maximized-800x600-zh-2026-12-27.png`（最大化窗口切回 800×600 原生重排）。
- 证据目录：`docs/status/evidence-hpdesk-shell-s3c2b-2026-12-27/`。

## 5. 边界与后续

- 已完成 S3c-2b：运行时模式切换（6 模式实测可切 1280×1024/800×600/1600×1200）、FB 同 VA 重映射、SHM 扩容、窗口/设置原生重排、`/data/k2_resolution` 冷启持久化。
- **新登记开放项 `OPEN-DESK-SMALLRES-01`（P2）**：800×600 下 Settings 等固定尺寸布局底部说明/状态行与内容有轻微挤压（如 Appearance 页底部文案被窗口下沿裁剪、Display 页 footer 与最底状态行贴近）；属 S3c-2c UI 缩放/小屏断点范围，见 `docs/status/OPEN_BUGS.md`。
- 未覆盖/保留：锁屏缓冲在非 1024×768 模式下的解锁/屏保路径本次未单独截图验证（代码按 ceiling 分配复用，无崩溃）；640×480/1152×864/1600×1200 未逐个交互截图；外部未声明 resize 能力的旧应用仍走盒式滤波回退。
- 后续主线：S3c-2c UI 缩放 100–200%（原设计上限 250%，已按用户决定收口 200%） → S3d-2（USB/磁盘系统工具）→ S3e（联网天气/桌面组件/系统工具套件）。
- 既有开放 P2 保持不变：`OPEN-DESK-SKIN-01`、`OPEN-DESK-PARITY-01`、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。