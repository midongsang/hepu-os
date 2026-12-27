---
title: "S4 收口：Hepu Desktop（hpdesk）最终命名落地与 64 位内核态 hpdesk 退役"
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# S4 收口：最终命名与旧 `hpdesk.c` 处置（2026-12-27）

> 范围：64 位唯一默认桌面 `/bin/udesk64.elf`（`user/apps/desk_shell`）。承接 S3e-4（S3e 计划内功能项收口）。用户此前把“最终桌面命名”和“旧 `kernel/shared/desktop/hpdesk.c` 处置”留给我自行拍板（“你自己来”），本文件记录决策、落地代码、验证证据与剩余边界。

## 1. 决策（用户授权自行拍板）

| 问题 | 决策 | 理由 |
|---|---|---|
| 最终桌面叫什么 | **对外统一名：Hepu Desktop（hpdesk）**；ring3 唯一默认桌面，源码 `user/apps/desk_shell` | `hpdesk` 是用户一直认可的正统外观/能力基线与产品名，S1–S3e 全部按它迁入；对外用这个名字不丢正统名号 |
| 内部技术标识是否改名 | **不改**：注册名 `udesk`、二进制 `/bin/udesk64.elf`、源码目录 `user/apps/desk_shell`、`DESK_KIND`/门禁标记 `[UDESK]` | 这些标识被镜像脚本、`gate64.py`、内核 `desk_udesk.c`、大量状态文档/证据引用；改名只有连锁回归风险，不带来用户可见收益。About/Settings 的 DESKTOP 行已标 `HPDESK RING3 - /BIN/UDESK64.ELF` 说明二者是同一物 |
| 旧 `kernel/shared/desktop/hpdesk.c` 处置 | **冻结为只读参考基线，并停止编入 64 位内核**；32 位内核仍保留它作为兜底桌面；源码不删除 | 64 位里 `hpdesk.o` 的桌面函数早已被 `--gc-sections` 丢弃（旧 ELF 只剩 5 个 helper 符号），继续把 613 KB 源码列进 64 位构建只增加编译时间与误改风险；保留源码可作外观/能力对照，也保住 32 位构建 |
| 旧 hpdesk 配套文件 | `desk_hpdesk.c`、`hs_apps.c`、`hs_simple_apps.c`、`hs_ui.c`、`hsqml.c` 与 `hpdesk.c` 一起 **不再编入 64 位**，仍留在 `kernel/shared/desktop/` 供 32 位内核（根 `Makefile` 的 `find` 收编）与参考 | 这 5 个文件是内核态 hpdesk 的窗口/应用/UI 树/QML 配置配套，64 位 ring3 桌面全部用用户态实现 |

## 2. 代码落地

### 2.1 64 位内核退役旧内核态桌面（`kernel/arch/x86_64/Makefile`）

- `C_SOURCES` 移除：`shared/desktop/desk_hpdesk.c`、`shared/desktop/hs_apps.c`、`shared/desktop/hs_simple_apps.c`、`shared/desktop/hpdesk.c`、`shared/desktop/hsqml.c`、`shared/desktop/hs_ui.c`（及 `hs_simple_apps.o` 的专用规则）。
- 64 位桌面运行路径本来就只注册 `desk_udesk`（`desk_runtime.c` 的 `#ifdef __x86_64__` 分支不调 `desk_register_hpdesk()`）；启动失败由 `kernel_main` 落 80×25 文本控制台，不回退 hpdesk，与既有口径一致。
- 用 `nm` 复核新 `build_x86_64/hepu-kernel64.elf`：无任何 `hpdesk_*` / `hs_apps*` / `hsqml*` / `hs_ui*` / `hs_ime*` / `hs_simple*` / `hs_notification*` 符号。ELF 文本段 1,051,348 → 1,050,330 B（-1,018 B），镜像仍为 1.06 MB 级（原本 gc 已丢弃未用的桌面代码，本次主要是把源码真正移出构建）。

### 2.2 5 个仍被 64 位可达代码引用的 helper 的落点

旧 `hpdesk.c` 在 64 位链接后仅剩 5 个符号：`hs_edid_summary`、`hs_edid_dpi`、`desk_scale_hint`、`hpdesk_mark_dirty`、`hs_notification_send`。逐项处置：

1. **`hs_edid_summary` / `hs_edid_dpi`** → 新共享文件 `kernel/shared/desktop/hs_edid.c`（32/64 共用：64 位显式列入 `C_SOURCES`，32 位由根 `Makefile` 的 `find` 自动收编并使用既有的 `math64_isqrt`）。`hpdesk.c` 删除原定义，`hpdesk.h` 增加声明。依赖方不变：`syscall64_full.c` 的 `SYS_DISPLAY` 显示信息（wmm/hmm/pref/DPI）与 `desktop64.c` 的初始几何；32 位 `hpdesk.c` 内部对 `hs_edid_dpi` 的调用照旧。
2. **`desk_scale_hint`** → 在 64 位 `desk_runtime.c` 内以 `#ifdef __x86_64__ uint32_t desk_scale_hint(void) { return 100; }` 提供同签名实现。ring3 桌面自己读 `/data/k2_uiscale` 缩放（`[UDESK] fb_desc ok ... scale=100%` 仍由桌面打印），内核 surface 按 100% 建立与原行为一致（原 `g_ui_scale_pct` 在 64 位不跑 hpdesk 时恒为 100）。
3. **`hpdesk_mark_dirty`** → 删除 `kernel/arch/x86_64/process64_full.c` 的 `khouse_entry` 每秒置脏调用（ring3 桌面自带帧循环，不需要）；`kernel/arch/x86_64/hs_ime.c` 的同名调用目标文件在 64 位链接中已被 `--gc-sections` 整体丢弃（`nm` 旧 ELF 无 `hs_ime_handle_key` 等符号），未改动该文件。
4. **`hs_notification_send`** → 删除 `kernel/arch/x86_64/net64_dhcp.c` DHCP 成功后的旧桌面通知块（原为内核态 hpdesk 通知中心准备；ring3 桌面通过网络状态行/顶栏图标 `LINK UP` 实时反映，S3e-4 已有 NETWORK 行）。`hs_ime.c` 的调用随该目标被 gc 丢弃，未动。

### 2.3 命名落地

- `kernel/shared/desktop/desk_udesk.c`：后端展示名 `"Hepu User Desktop"` → `"Hepu Desktop (hpdesk)"`；注册名保持 `"udesk"`。
- `user/apps/k2apps/about_gui.c` About 窗口 DESKTOP 行：`/BIN/UDESK64.ELF (RING3)` → `HPDESK RING3 - /BIN/UDESK64.ELF`。
- `user/apps/k2apps/settings_gui.c` Settings → About 页同款 DESKTOP 行改为 `HPDESK RING3 - /BIN/UDESK64.ELF`。
- `kernel/shared/desktop/hpdesk.c` 与 `desk_hpdesk.c` 文件头注明：S4 起为只读参考基线 / 仅 32 位内核使用，新功能只进 `desk_shell`。
- `kernel/arch/x86_64/Makefile` 顶部注释记录 64 位退役边界与 `hs_edid.c` 落点。

## 3. 构建与验证（2026-12-27，QEMU 1024×768，SMP 2）

- 构建：64 位内核 `make -C kernel/arch/x86_64 -j4` rc=0（新 ELF 无旧桌面符号）；`make -C user -j4` rc=0、0 error/0 warning；`tools/make_single_img64.sh` rc=0、`check_boot_layout.py` 通过；32 位内核 `make -j4` rc=0（新 `hs_edid.c` 在 32 位 `find` 收编下正常编译链接，`hpdesk.c` 仍可用）。
- 测试镜像：全新 `hepu64_single.img` 的 rootfs 把 `/etc/hepushell/config.hsqml` 的 `skip_oobe` 置 1（`snapshot=on`，不改底图）；e1000 + AC97 设备同在。

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认启动（ring3 `udesk64.elf`） | 串口 `[DESKTOP64] Starting final userspace desktop (udesk)` → `[USER64] exec: /bin/udesk64.elf` → `[UDESK] start...fb_desc ok/acquire ok/main loop alive`；桌面玻璃/软阴影/Dock 与 S3e-4 一致，系统卡 `VOLUME 75%` / `NETWORK LINK UP`，在线天气 `8.3°C 晴` | `01-desktop-default.png`、`100-serial.txt` |
| DHCP 去旧通知后网络 | `[DHCP64] IP assigned: 10.0.2.15`、netmask/gateway/DNS 打印正常，无 PANIC；桌面状态 `LINK UP`，weatherd 取数成功 | `100-serial.txt`、`01-desktop-default.png` |
| About 窗口命名 | About 窗口 DESKTOP 行显示 `HPDESK RING3 - /BIN/UDESK64.ELF`（同时 `HEPUOS 0.69.3 / KERNEL 64-BIT X86_64 SMP / DISPLAY 1024 X 768 32 BPP`） | `03-about-hpdesk-ring3.png` |
| Settings → About 命名 | About 页 DESKTOP 行显示 `HPDESK RING3 - /BIN/UDESK64.ELF`，OS/KERNEL/CPU/MEMORY/DISPLAY/UPTIME 均正常 | `05-settings-about-hpdesk.png` |
| EDID/DPI 迁移回归（`hs_edid.c`） | Settings → Display 串口 `display info 1024x768 bpp=32 edid=1 dpi=100`；界面 `CURRENT MODE 1024 X 768 - 32 BPP - 100 DPI`、`EDID / DPI 260 X 195 MM - PREF 1024 X 768` | `06-settings-display-edid.png`、`100-serial.txt` |
| 门禁 1：desktop | `gate64.py --mode desktop --smp 2 --img /tmp/hepu64_single.img` → `GATE64-DESKTOP smp=2: PASS` | `gate64-desktop-smp2.txt`、`gate64-desktop-serial.txt` |
| 门禁 2：shell | `gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img` → `GATE64-SHELL smp=2: PASS`（首次运行因宿主残留 3 个旧 QEMU 占 CPU 超时，清理后独立复跑 PASS） | `gate64-shell-smp2.txt`、`gate64-shell-serial.txt` |
| 异常扫描 | 交互串口 + 2 份门禁串口 grep `PANIC/EXCEPTION/STACK SMASH` 均为 0；`gate64 desktop` 亦检查 PANIC/EXCEPTION | 全部 `*.txt` |
| 32 位构建 | `make -j4` rc=0（含 `hs_edid.c`、`hpdesk.c` 改动） | `build-32bit.log` |

- 证据目录：`docs/status/evidence-hpdesk-s4-2026-12-27/`（6 张截图 + 5 份串口/门禁文本 + 4 份构建/镜像日志 + `ui.py`，共 16 个文件）。
- 展示图：`docs/assets/desktop-s4-about-hpdesk-2026-12-27.png`、`desktop-s4-settings-about-2026-12-27.png`、`desktop-s4-display-edid-2026-12-27.png`。

## 4. 边界与仍未完成（不写成已完成）

- **只退役了 64 位内核态的 hpdesk 本体与直接配套**（`hpdesk.c`/`desk_hpdesk.c`/`hs_apps.c`/`hs_simple_apps.c`/`hs_ui.c`/`hsqml.c`）。同目录的旧桌面周边（`hsinput.c`、`hs_ime.c`、`hstouch.c`、`hs_oobe64.c`、`hs_systools64.c`、`hsipc.c`、`hsservices.c`、`hsextras.c`、`window64.c`、`taskmgr64.c`/`filemgr64.c`/`syssettings64.c`/`notes64.c`/`term64.c`/`appstore64.c`、`desk_demo.c`）仍在 64 位 `C_SOURCES` 中；`nm` 显示其中部分仍被最终 ELF 保留（例如 `term64` 12/13、`hsservices` 10/21 个符号），部分已被 gc 丢弃。它们不属于 hpdesk.c 本体，本轮未逐文件审计清理；后续如继续瘦身需单独核对符号依赖，未完成前不宣称“64 位内核已完全无内核态 GUI 遗留”。
- 32 位内核未跑 QEMU 回归，仅验证 `make -j4` 构建 rc=0；`hpdesk.c` 在 32 位仍是兜底桌面，未冻结删除。
- 内部标识（`udesk64.elf`、`desk_shell`、注册名 `udesk`、门禁 `[UDESK]` 标记）一律未改名；若未来要对齐成 `hpdesk64.elf` 需单独做一次构建立签迁移并同步镜像脚本/门禁/文档。
- 既有 P2 仍开放（本轮未触碰）：`OPEN-DESK-SKIN-01` 的 S2b④ 通知视觉等余项、`OPEN-DESK-PARITY-01` 的既有差距子项、`OPEN-DESK-PID-01`、`OPEN-DESK-TINY-REFLOW-01`、`OPEN-DESK-S3A-BACKEND-01`、`OPEN-DESK-FILETIME-01`、`OPEN-DESK-TZ-01`、`OPEN-DESK-WHEEL-01`、`OPEN-DESK-I18N-01`、`OPEN-D2-X11-01`、`OPEN-DEV-HUG3-01`、`OPEN-FS-INODE-ATTR-01`。
