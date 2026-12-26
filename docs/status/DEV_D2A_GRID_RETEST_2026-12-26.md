---
title: "D2a 外部 HUG3 应用新侧栏网格复测（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# D2a 外部 HUG3 应用新侧栏网格复测（2026-12-26）

> 范围：把 D2a 的三个外部应用（native64、缺 `requires`、linux64）注入全新 256MB 默认 64 位镜像 `/data/apps`，验证 S1/S2 后的 280×500 侧栏 80×88 三列新网格（TTF 标签）、点击启动、缺库红色横幅与 `hepu-runapp` 启动链路；不新增功能、不改内核。

## 1. 夹具与结果

- 用最新源码与 `tools/make_single_img64.sh` 构建全新镜像（256MB），注入：
  - `com.hepu.d2demo`（native64，打印 `D2-NATIVE-APP-OK` 后退出 0）；
  - `com.hepu.d2missing`（native64，`requires=runtime-x11,runtime-32`，应被拦截）；
  - `com.hepu.d2linux`（linux64，musl 静态 + `.note.ABI-tag`，`requires=runtime-test`，marker 在 `/usr/share/hepu/runtime/runtime-test`，打印 `D2-LINUX-APP-OK cwd=... HOME=/cfg/com.hepu.d2linux`）。
- `desk_shell` 启动日志 `[DESK-SHELL] registry apps=3`，依次注册 `ext[0..2]`；串口 `external app clicked=3`。
- 侧栏新网格：三行 9 格（内置 6 + 外部 3），第 3 行为 `D2 Demo / Missing X11 / D2 Linux`，标签为 TTF 比例字体并正确换行（见 `01-sidebar-external-grid.png`）。
- 点击 `D2 Demo` → `D2-NATIVE-APP-OK` 一次，应用退出后回桌面（`02-after-d2-demo.png`）。
- 点击 `Missing X11` → 底部红色横幅 `ERROR: missing required runtime: runtime-x11,runtime-32 (app=com.hepu.d2missing)`，未启动应用（`03-missing-x11-banner.png`）。
- 点击 `D2 Linux` → `D2-LINUX-APP-OK` 一次，`hepu-runapp` 退出后回桌面（`04-after-d2-linux.png`）。
- QEMU 1024×768 SMP2 全程串口无 `PANIC` / `EXCEPTION` / `STACK SMASH`；`python3 tools/regress/gate64.py --mode desktop --smp 2 --img ...` PASS。

## 2. 证据

- `docs/status/evidence-dev-d2-grid-2026-12-26/01-sidebar-external-grid.png`
- `docs/status/evidence-dev-d2-grid-2026-12-26/02-after-d2-demo.png`
- `docs/status/evidence-dev-d2-grid-2026-12-26/03-missing-x11-banner.png`
- `docs/status/evidence-dev-d2-grid-2026-12-26/04-after-d2-linux.png`
- `d2_grid_serial.txt`、`qemu.log`、`summary.txt`、`gate64-desktop-smp2.txt`、`artifact_sha256.txt`

## 3. 结论与后续

D2a 外部应用新网格补图完成，`OPEN-DESK-SKIN-01` 中“外部 HUG3 应用新 80×88 网格未在本轮默认镜像重截”的残留已关闭；后续按 P1 顺序进入 **S2c 独立程序启动器页**（500×350 搜索卡片、6 列×3 行、过滤/方向键/回车/滚动；侧栏滚轮与收起把手持久化、外部槽位 8→16）。
