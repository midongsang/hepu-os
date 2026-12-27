# P3 desk_shell 配置驱动面板几何/字号证据（2026-12-28）

对应状态文档：[HPDESK_P3_UI_CONFIG_GEOMETRY_2026-12-28.md](../HPDESK_P3_UI_CONFIG_GEOMETRY_2026-12-28.md)

镜像：`/tmp/hepu64_single.img` sha256 `852b0ea60ba786abc43d26d78cfb9f6c2c3984e3ea70caad2ce3b16f8d250954`（最终 clean 构建，见 `image-sha256.txt`）。
测试夹具：由 `mkfix.sh` 从该镜像的 `/tmp/hepu64_build/rootfs.ext2` 注入 `skip_oobe: 1`；`base200` 另写 `/data/k2_uiscale=200`、`/data/k2_uiscale_auto=0`；`custom100` 改写 `config.hsqml` 的 UI 键并生成 `/tmp/p25/final-custom100.img`。QEMU 1024×768 SMP2，三份串口 `PANIC/EXCEPTION/STACK SMASH` 计数均为 0。

## 截图（18 张）

| 文件 | 场景 |
|---|---|
| `01-100-idle.png` | 100% 默认配置：`bar=32`，时钟 `380,200/48/20`，天气卡 `120×120`（`margin 140,160` → x884,y608），Dock `margin=12` |
| `02-100-sidebar-apps.png` | 100% 点收起把手展开侧栏：`10,50 280×500`，`radius=12`，Apps 页 3×3 图标 |
| `03-100-cc-quick.png` | 100% 控制中心 `360×390`（x654,y50）QUICK：6 状态砖 + 音量区，无叠字/溢出，隐藏底部说明提示 |
| `04-100-cc-devices.png` | 100% DEVICES：NETWORK/AUDIO/POWER/DISPLAY 四行值完整右对齐，`BATTERY DECLARED NO READING` 不与 `POWER` 叠字 |
| `05-100-cc-audio.png` | 100% AUDIO：大号值/滑条/MUTE/输出设备卡与页脚按钮完整 |
| `06-100-sidebar-weather.png` | 100% 点天气卡切到侧栏 Weather 页；`sidebar_height=500` 时页脚在 `424/442` 完整 |
| `01-200-idle.png` | 200%（物理 1024×768，逻辑 512×384）默认配置：顶栏/时钟/天气卡/系统卡按逻辑屏钳制，天气卡与系统卡不重叠 |
| `02-200-sidebar-apps.png` | 200% 侧栏紧凑模式（高 330）：网格起点 y=58，`Applications` 标题与首行图标不再重叠；3×3 图标可读 |
| `03-200-cc-quick.png` | 200% 控制中心（高被钳到 322）QUICK：状态砖、VOLUME 标签/值（y+236）、轨道（y+252）、页脚按钮均不重叠 |
| `04-200-cc-devices.png` | 200% DEVICES 紧凑模式：四行设备卡 40 高/间隔 4，`OPEN SETTINGS`/`TASK MANAGER` 与页脚按钮全部可见 |
| `05-200-cc-audio.png` | 200% AUDIO 紧凑模式：卡片上移（y+206）+ 三行摘要，`NO AC97 - VOLUME/MUTE DISABLED` 完整且不盖页脚 |
| `06-200-sidebar-weather.png` | 200% 紧凑侧栏 Weather 页（`sidebar_height=500` 被钳为 330），标题/云/状态/Today/Tomorrow/Change 全在面板内 |
| `01-custom-idle.png` | 自定义 100%：`bar=40`、岛 `140×30/18`、天气 `176,190 160×130/28/14`、时钟 `90,150/40/16`、`dock_margin=24` 全部生效 |
| `02-custom-sidebar-apps.png` | 自定义侧栏 `30,64 300×440`、`radius=8`、`fonts=11/13/17`：面板移至自定义位置，3×3 应用完整 |
| `03-custom-cc-quick.png` | 自定义 CC `420×460`（x594,y58）：QUICK 砖、VOLUME/BRIGHTNESS 行、3 行提示与页脚按钮均不重叠、不截断 |
| `04-custom-cc-devices.png` | 自定义 CC DEVICES：宽面板四行与两按钮完整，`BATTERY DECLARED NO READING` 留间距 |
| `05-custom-cc-audio.png` | 自定义 CC AUDIO：大号 `NO AC97 DEVICE`、滑条、MUTE、设备卡与页脚完整 |
| `06-custom-sidebar-weather.png` | 自定义侧栏 Weather 页：`sidebar_height=440` 时页脚上移到 `sh-34/sh-16`，`Weather service offline` 仍在面板内 |

## 日志/脚本

- `serial-100.txt`、`stdout-100.out`：`run_ui.py` 模式 `base100`；串口含 `ui cfg loaded ... bar=32 sidebar=10,50 280x500 ... cc=360x390 ...` 与 `ui_scale=100%`。
- `serial-200.txt`、`stdout-200.out`：模式 `base200`；串口含同一 `ui cfg loaded` 默认值、`logical=512x384 scale=200%`、`ui_scale geometry 1024x768 logical=512x384`。
- `serial-custom100.txt`、`stdout-custom100.out`：模式 `custom100`；串口含 `ui cfg loaded ... bar=40 sidebar=30,64 300x440 island=140x30/18 weather=176,190 160x130/28/14 clock=90,150/40/16 cc=420x460 dock_margin=24 radius=8 fonts=11/13/17`，Dock 偏好 `dock prefs width=400 height=64 icon=44 idx=212 (persist=1 source=config)`。
- `mkfix.sh`、`run_ui.py`：本轮夹具生成与 QEMU 交互脚本（`tools/gui_test.py` + `-smp 2` 包装）。
- `build-user-clean.log`：最终 `make -C user clean && make -C user -j4` rc=0，0 error，3 条既有 warning；`build-kernel.log`：内核 rc=0 未改（无重建产物）；`make-image.log`：镜像构建 rc=0。
- `gate-shell-smp2.log`、`gate-desktop-smp2.log`：双门禁 PASS。
- `gen-syscall-doc-check.log`：`SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `image-sha256.txt`：镜像/rootfs/内核/desk_shell ELF/desk_shell.c 哈希。
