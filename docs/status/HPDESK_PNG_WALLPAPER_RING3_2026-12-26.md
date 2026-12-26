---
title: "hpdesk 外观 S2b③b：PNG 图片壁纸、五种真实布局与 STRETCH（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 外观 S2b③b：PNG 图片壁纸、五种真实布局与 STRETCH（2026-12-26）

> 范围：把 ring3 桌面壁纸从“6 套程序化预设 + STRETCH 等同 FILL”升级为 hpdesk 的图片壁纸模型：`0..2` 运行时解码 `/usr/share/wallpapers/wallpaper.png`、`wallpaper-1.png`、`wallpaper-2.png`，`3=DUSK`、`4=OCEAN`、`5=SOLID`；`FILL/FIT/STRETCH/TILE/CENTER` 五种布局按各自语义真实实现（`STRETCH` 不再等同 `FILL`）。只改 ring3 用户态 `desk_shell` / `settings_gui`、用户态 PNG 解码器与 64 位镜像脚本，不改内核、32 位桌面与文本回退。

## 1. 完成内容

- **用户态 PNG 壁纸解码器**：新增 `user/apps/desk_shell/wp_png.c/.h`（不新增 `libpng`/libc 依赖，静态缓冲区上限 1600×900）：
  - 读取 `/usr/share/wallpapers/wallpaper*.png`（读取上限 2 MiB），校验 PNG 签名与 `IHDR/PLTE/IDAT/IEND`，合并多 `IDAT` 后使用内置 zlib inflate 解压，处理 5 种 PNG 行滤波（None/Sub/Up/Average/Paeth），最终去掉滤波字节按紧密行排列；
  - 支持 8-bit、非隔行 PNG 的灰度(0)/RGB(2)/索引色(3)/灰度+Alpha(4)/RGBA(6)；透明通道不参与合成（壁纸按不透明 RGB 使用）；隔行、16 位、超 1600×900 或损坏文件拒绝并回退；
  - 解码结果按壁纸编号缓存（`g_wp_img_style`），仅在壁纸编号变化或首次需要时解码一次；缓存构建后逐帧只做整屏拷贝，不逐帧解码/缩放。
- **壁纸编号对齐 hpdesk + 一次性迁移**：
  - 新编号 `0=DEFAULT`（`wallpaper.png`，512×288 默认青绿渐变）、`1=WARM`（`wallpaper-1.png`，512×288 暖色渐变）、`2=SANTORINI`（`wallpaper-2.png`，1600×900 海岛图）、`3=DUSK`（程序化紫橙落日）、`4=OCEAN`（程序化青蓝渐变）、`5=SOLID`（当前主题底色）；
  - 旧 S2b 编号（1=DUSK、2=OCEAN、3=SUNRISE、4=FOREST）只在 `/data/k2_wp_schema` 缺失时迁移：1→3、2→4、3/4→0、5→5、0→0，写回 `/data/k2_wallpaper` 并写 `/data/k2_wp_schema=2`；全新镜像构建脚本直接写入 `/data/k2_wp_schema=2` 与三张壁纸；
  - `settings_gui.c` 六个按钮同步改为 `DEFAULT/WARM/SANTORINI/DUSK/OCEAN/SOLID`（按钮位置与既有交互不变）。
- **五种真实布局**（`build_bg_cache` 统一源像素模型，缓存键含主题/壁纸/布局/屏幕宽高）：
  - `FILL`：等比覆盖全屏、居中裁剪溢出（16:9 源图在 1024×768 上放大到 1365×768 并裁左右）；
  - `FIT`：等比完整入屏、居中留边（同一源图缩为 1024×576，上下留 `g_pal.bg` 主题底色）；
  - `STRETCH`：忽略宽高比直接铺满 `w×h`，与 `FILL` 有可见几何差异；
  - `TILE`：按源图原始像素尺寸平铺：512×288 的 `DEFAULT/WARM` 在 1024×768 上清晰可见 2 列×3 行（末行截断）重复；1600×900 的 `SANTORINI` 原始尺寸大于屏幕时按 hpdesk 语义显示源图左上角，不缩小；
  - `CENTER`：按源图原始尺寸居中，四周留 `g_pal.bg`；源图大于屏幕（1600×900）时居中裁剪，小于屏幕（512×288）时居中留边；
  - `SOLID`：所有布局均直接铺当前主题 `g_pal.bg`；
  - 程序化 `DUSK/OCEAN` 与 PNG 失败回退使用 0..1024 连续归一化坐标直接计算颜色（`DUSK` 落日圆不再因 512×288 虚拟源量化出现台阶），放大时渐变/落日边缘平滑。
- **失败回退**：PNG 缺失/损坏/超限时，`draw_wallpaper` 输出 `[DESK-SHELL] wallpaper PNG style=<NAME> path=<...> rc=<n> fallback=gradient`，按主题渐变铺底，桌面继续启动且可再切回其他壁纸；成功时输出 `[DESK-SHELL] wallpaper PNG style=<NAME> path=<...> ok <w>x<h> ch=<n>`。
- **镜像接入**：`tools/make_single_img64.sh` 的 loop 挂载与 debugfs 备用两条分支都会把 `wallpaper.png`、`wallpaper-1.png`、`wallpaper-2.png` 写入 `/usr/share/wallpapers/`，并建 `/data/k2_wp_schema`=2。

## 2. 验证结果（全新 256MB 默认 64 位镜像，QEMU TCG 1024×768，SMP2）

| 验证项 | 结果 | 证据 |
|---|---|---|
| 默认 PNG 壁纸启动 | `[DESK-SHELL] wallpaper=DEFAULT(0) layout=FILL(0)`、`wallpaper PNG style=DEFAULT path=/usr/share/wallpapers/wallpaper.png ok 512x288 ch=3`；空桌面实际显示 `wallpaper.png` 青绿渐变 | `01-desktop-default.png`、`serial_ui.txt` |
| Settings 新按钮 | 6 个按钮显示 `DEFAULT / WARM / SANTORINI / DUSK / OCEAN / SOLID`，行宽/对齐无溢出；默认选中 DEFAULT | `02-settings-wallpaper-names.png` |
| SANTORINI 解码与 FILL | 首次切到 SANTORINI：`wallpaper PNG style=SANTORINI ... ok 1600x900 ch=3`，`wallpaper=SANTORINI(2) layout=FILL(0)`；全屏铺满裁左右 | `03-santorini-fill.png`、`serial_ui.txt` |
| 五种布局（SANTORINI） | TILE/FILL/STRETCH/FIT/CENTER 串口日志逐项变化；STRETCH 画面相对 FILL 横向/纵向比例变化；FIT 上下出现主题底色留边；CENTER 居中裁剪 | `04-santorini-tile.png`、`05-santorini-stretch.png`、`06-santorini-fit.png`、`07-santorini-center.png`、`serial_ui.txt` |
| 512×288 源图 TILE | `DEFAULT + TILE`：1024×768 上可见 2 列 × 3 行平铺分块（末行 192 px） | `10-default-tile.png` |
| WARM PNG 与 DUSK 程序化 | `WARM + FILL` 显示暖色渐变 PNG；`DUSK + FILL` 显示平滑落日圆与紫橙渐变（无 8-bit 台阶） | `08-warm-fill.png`、`09-dusk-fill.png`、`serial_ui.txt` |
| 主题 3 重截 | `WARM AMBER` 下 `SANTORINI + FIT`：Settings 标题/按钮/背景底部留边与窗口同步暖琥珀色，桌面上下留边为暖琥珀底 | `11-theme3-santorini-fit-settings.png`、`12-theme3-santorini-fit.png` |
| 持久化冷启动 | ext2 预置 `/data/k2_wallpaper=2`、`/data/k2_wallpaper_layout=2`（镜像自带 schema=2），冷启动直接 `wallpaper=SANTORINI(2) layout=STRETCH(2)`、PNG ok 1600×900；画面与交互版 STRETCH 一致 | `13-persist-santorini-stretch.png`、`serial_persist.txt` |
| 损坏 PNG 回退 | 将 `wallpaper-2.png` 替换为 15 字节非 PNG 文件，预置 `wallpaper=2 layout=0` 冷启动：日志 `rc=-2 fallback=gradient`，桌面显示主题渐变、无黑屏/崩溃 | `14-fallback-corrupt-santorini.png`、`serial_fallback.txt` |
| 旧编号迁移 | 移除 `/data/k2_wp_schema` 并预置旧 `/data/k2_wallpaper=1`（旧 DUSK），冷启动日志 `wallpaper schema 1->2 old=1 new=3`、`wallpaper=DUSK(3) layout=FILL(0)`，画面为 DUSK | `15-migration-old-dusk.png`、`serial_migration.txt` |
| 门禁 | `gate64.py --mode desktop --smp 2` → `GATE64-DESKTOP smp=2: PASS`；`--mode shell --smp 2` → `GATE64-SHELL smp=2: PASS`；`check_boot_layout.py` → `[BOOT-LAYOUT] OK: constants consistent` | `gate64_*_smp2.txt/.serial.txt`、`check_boot_layout.txt` |
| 稳定性与耗时观察 | 全部 UI 交互与三次冷启动串口 `PANIC/EXCEPTION/STACK SMASH` 计数 0；QEMU TCG 到 `main loop alive`：DEFAULT 约 2.2s，SANTORINI 1600×900 PNG 约 2.9s（仅观察值，未作为性能门禁） | 各 `serial*.txt`、`/tmp/hpdesk_s2b4_png_boot.log` 等探针日志 |

## 3. 未完成与保留边界

1. **解码格式边界**：当前 PNG 解码器只接受 8-bit 非隔行、最大 1600×900、压缩文件 ≤2 MiB；16 位、隔行（Adam7）、超出尺寸、APNG 动画均不支持并按失败回退；透明通道不合成（视作不透明 RGB）。三张内置壁纸均为 8-bit RGB 非隔行，符合支持范围。
2. **布局细节与 hpdesk 的差异**：`FIT/CENTER` 留边使用当前主题底色 `g_pal.bg`（沿用 S2b 主题联动口径）；hpdesk 内核版使用固定近黑 `0x0b0f12`。`TILE` 对大图（1600×900）不缩小、只显示源图左上角，这是按 hpdesk `hs_wallpaper_build_cache` 原始尺寸语义实现，不是裁切错误；若要小图铺满应选 512×288 的 DEFAULT/WARM。
3. **移除项**：旧 S2b 临时程序化预设 `SUNRISE/FOREST` 不再作为独立选项（由三张 PNG 壁纸替代）；旧持久化值 3/4 在一次性迁移时回退 `DEFAULT`（PNG 0）。迁移只在缺少 `/data/k2_wp_schema` 时触发；全新镜像直接带 schema=2。
4. **未重跑**：本轮未重跑 32 位门禁、D2a 外部应用夹具镜像、主题 2 深色下全部壁纸/布局组合；只重截主题 3 的 `SANTORINI+FIT` 与主题 1 全套交互。外部 HUG3 应用新 80×88 网格截图仍待 D2a 夹具补图。
5. **既有开放项**：`OPEN-DESK-SKIN-01` 仍保留（S2b④ 布局/workspace/通知视觉、S3 完整能力）；`OPEN-DESK-PID-01`（P2，连续 10 次冷启动）未关闭；本轮多次 Settings 启动均正常 `READY`/`EXIT`，未复现 `desk.pid not found`。

## 4. 代码落点与证据

- 代码：`user/apps/desk_shell/wp_png.c`、`user/apps/desk_shell/wp_png.h`（新）；`user/apps/desk_shell/desk_shell.c`（PNG 源缓存/连续程序化源/五布局缓存/失败回退/编号迁移/启动期 schema 处理）；`user/apps/k2apps/settings_gui.c`（壁纸按钮文案）；`user/Makefile`（`wp_png.o` 编入 `udesk64.elf`）；`tools/make_single_img64.sh`（三张 PNG + `/data/k2_wp_schema`）。
- 证据目录：`docs/status/evidence-hpdesk-png-wallpaper-2026-12-26/`（15 张截图 `01-desktop-default.png`..`15-migration-old-dusk.png`；`serial_ui.txt`、`serial_persist.txt`、`serial_fallback.txt`、`serial_migration.txt`、`qemu_ui.log`、`gate64_desktop_smp2.txt/.serial.txt`、`gate64_shell_smp2.txt/.serial.txt`、`check_boot_layout.txt`、`artifact_sha256.txt`）。
- 展示资产：`docs/assets/desktop-default-png-2026-12-26.png`、`docs/assets/settings-wallpaper-png-2026-12-26.png`、`docs/assets/wallpaper-santorini-fill-2026-12-26.png`、`docs/assets/wallpaper-santorini-stretch-2026-12-26.png`、`docs/assets/wallpaper-default-tile-2026-12-26.png`。
- 前置：[HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md](HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)、[HPDESK_SKIN_S2B_RING3_2026-12-26.md](HPDESK_SKIN_S2B_RING3_2026-12-26.md)；路线：[DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md](../planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)。