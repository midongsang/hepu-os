# P2-3 系统托盘 / 控制中心三页 / Panels 双开关 / EDID 自动缩放证据（2026-12-28）

对应状态文档：[HPDESK_SHELL02_TRAY_CONTROL_CENTER_2026-12-28.md](../../HPDESK_SHELL02_TRAY_CONTROL_CENTER_2026-12-28.md)

镜像：`/tmp/hepu64_single.img` sha256 `42ff0c7e817e1f67466c44fc359d021f731ecf85897c5f0cd663154e36b090ec`（最终 clean 构建，见 `image-sha256.txt`）。
测试夹具：由该镜像注入 `skip_oobe: 1`；200% 夹具另写 `/data/k2_uiscale=200` 与 `/data/k2_uiscale_auto=0`。QEMU 1024×768 SMP2，`-usb -device usb-tablet`。三份串口 `PANIC/EXCEPTION/STACK SMASH` 计数均为 0，各有 2 条既有 `[USER64] exec ERROR: Cannot read file`。

## 截图

| 文件 | 场景 |
|---|---|
| `01-desktop-tray-idle.png` | 100% 空闲桌面，顶栏右侧托盘胶囊 `TRAY 0` |
| `02-tray-pill-running.png` | F11 Files + F12 Terminal 运行，托盘胶囊显示 `T` `F` 首字母片与 `APPS` |
| `03-tray-panel.png` | 点托盘打开 `SYSTEM TRAY` 面板：`2 RUNNING APPS`，TERMINAL ACTIVE / FILES BACKGROUND |
| `04-tray-focus-files.png` | 点托盘第二行 FILES，面板关闭、Files 置顶聚焦、任务条高亮 FILES |
| `05-cc-quick.png` | 控制中心 QUICK CONTROLS 页：三页导航 + 6 状态砖 + 音量条 |
| `06-cc-devices.png` | 控制中心 DEVICES 页：NETWORK/AUDIO/POWER/DISPLAY 四行真实数据完整右对齐（不再截断） |
| `07-cc-audio.png` | 控制中心 AUDIO 页：OUTPUT VOLUME 大号值/滑条/MUTE 不重叠 |
| `08-cc-audio-muted.png` | 无 AC97 时点 MUTE 后的界面（值/按钮逻辑不变） |
| `09-panels-12rows.png` | Settings Panels 12 行完整：8 个 ON/OFF 开关（含 DYNAMIC ISLAND/CONTROL CENTER）+ NOTIFICATIONS + Dock 三行 |
| `10-island-cc-off.png` | 关 DYNAMIC ISLAND + CONTROL CENTER：顶栏时钟岛与齿轮消失，托盘胶囊仍在 |
| `11-back-on.png` | 两开关重新打开后顶栏恢复时钟岛与齿轮 |
| `12-display-auto.png` | Display 页 UI SCALE 5 档，AUTO 高亮；CURRENT MODE 100 DPI，EDID 260×195mm |
| `13-display-scale150.png` | 点 150% 后原生重排，150% 高亮，顶栏托盘胶囊在 682 逻辑宽下仍可见 |
| `14-scale200-tray-pill.png` | 200% 夹具（逻辑 512×384），Files+Terminal 运行，托盘回退到 APPS 与时钟岛之间显示小方块 + `2` |
| `15-scale200-tray-panel.png` | 200% 点托盘打开面板，两行应用完整可见 |

## 日志/脚本

- `serial-100-tray-cc.txt`、`stdout-100-tray-cc.out`：run 100%（`run_final_a.py`）——`topbar click=tray open=1 running=2`、`tray focus win=1 title=FILES ws=0 layout=FLOATING`、`topbar click=gear control_center=1 page=0`。
- `serial-settings-display.txt`、`stdout-settings-display.out`：run Settings/Display（`run_b2_settings_display.py`）——`panel=7 CONTROL CENTER value=0/1`、`panel=6 DYNAMIC ISLAND value=0/1`、`ui scale auto target=100 rc=0 edid_ok=1 edid=1 dpi=100`、`ui scale request 150 rc=0 auto=0`。
- `serial-scale200-tray.txt`、`stdout-scale200-tray.out`：run 200%（`run_d_scale200.py`）——`ui_scale=200%`、`logical=512x384`、`topbar click=tray open=1 running=2`。
- `build-user-clean.log`、`build-user.log`、`build-kernel.log`、`make-image.log`：最终 clean 构建（0 error，3 条既有 warning；内核 `Nothing to be done` 未改）。
- `gate-shell-smp2.log`、`gate-desktop-smp2.log`：双门禁 PASS。
- `gen-syscall-doc-check.log`：`SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `image-sha256.txt`：镜像 / rootfs / 修改源码 / 内核 bin 哈希。