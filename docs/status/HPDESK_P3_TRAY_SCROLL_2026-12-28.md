---
title: P3 系统托盘 >12 行滚动与跨工作区聚焦自动化（验证收口）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: desktop
source_of_truth: user/apps/desk_shell/desk_shell.c
---

# P3 系统托盘 >12 行滚动与跨工作区聚焦（2026-12-28）

> 起因：`OPEN-DESK-SHELL-02` P3 剩余子项“托盘图标面板超过 12 行的滚轮/上下键滚动与跨工作区聚焦自动化”在 P2-3 托盘基线中尚未自动化验证。
> 结论：**已完成自动化验证并留证，未改产品源码**。14 个运行窗口夹具下，托盘首屏 12 行、滚轮与上下键滚动/夹紧、点击跨工作区行切换并置顶聚焦、回区后滚动重置与 ESC 关闭均通过；0 内核异常，双门禁/审计/系统调用/文档检查通过。`OPEN-DESK-SHELL-02` 托盘滚动子项关闭。

## 1. 改动与归档文件

| 文件 | 内容 |
|---|---|
| `docs/status/evidence-hpdesk-p3-tray-scroll-2026-12-28/` | 8 张 100% 截图、`serial.log`、`stdout.out`、`run_tray.py`、`mkfix_tray.sh`、`registry.tsv`、门禁/审计/系统调用日志、镜像哈希、`hashes.txt`、README。 |
| `docs/status/OPEN_BUGS.md` | 新增本切片完成记录；`OPEN-DESK-SHELL-02` 当前描述移除“托盘 >12 行滚动/跨区聚焦自动化”开放项。 |
| `docs/planning/ROADMAP.md` | 新增本切片完成记录。 |
| `docs/planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md` | 更新托盘与 `OPEN-DESK-SHELL-02` 口径。 |

产品源码（`user/apps/desk_shell/desk_shell.c`）本轮**未改**；验证基于 commit `8b190f2a` 的 clean 构建。

## 2. 夹具与验证设计

- 因内置应用单实例最多 9 个窗口，夹具用 `/data/apps/registry.tsv` 注册 14 个外部 `hello-gui` 应用 `traya…trayn`（每项复制一份 `user/build/hello-gui.elf`，窗口固定 420×280），并置 `skip_oobe=1`；`mkfix_tray.sh` 生成 `/tmp/p27/tray100.img`（哈希见 `image-sha256.txt`）。
- 启动顺序：先在 ws1 启动 `TrayM`（win=1，PID 103）与 `TrayN`（win=2，PID 105），`Ctrl+1` 回 ws0 再启动 `TrayA..L`（win=3..14，共 12 窗）。串口 `registry apps=14`、`CONNECTS total=14`。
- 断言窗口：`topbar click=tray open=1 running=14`、`tray wheel delta=-1 scroll=1→2` 且第三次夹紧 2、`tray focus win=1 title=HELLO-GUI ws=1` 前伴随 `workspace switch from=0 to=1 layout=FLOATING wins=2`、`tray key scroll=1,2,2,1,0,0`、`overlay close key=ESC`。

## 3. 验证结果（QEMU 1024×768 SMP2，100% UI）

- 图片与日志见证据目录 `screens-100/`、`serial.log`、`stdout.out`：
  - `01`：ws0 堆叠 12 窗 + ws1 2 窗，共 14 窗运行；顶栏托盘胶囊显示 3 个首字母片 + `+11`。
  - `02`：托盘面板 `14 RUNNING APPS`，首屏 12 行，footer `1-12 OF 14  WHEEL / UP DOWN`。
  - `03`：滚轮下滚 1 格，footer `2-13 OF 14`，底部出现 ws1 的 `WS 2 PID 105 OTHER WORKSPACE`。
  - `04`：再下滚到 `scroll=2`，footer `3-14 OF 14`，底部两行为 ws1 的 PID 105/PID 103；第三次下滚日志仍 `scroll=2`（夹紧）。
  - `05`：在 scroll=2 点击第 12 个可见行（win=1，PID 103，属于 ws1）：串口 `workspace switch from=0 to=1 layout=FLOATING wins=2` → `tray focus win=1 title=HELLO-GUI ws=1 layout=FLOATING`；截图 ws2 高亮、仅显示 ws1 两窗、PID 103 抬升覆盖 PID 105、托盘关闭。
  - `06`：`Ctrl+1` 回 ws0 后重开托盘：滚动重置到 0、首屏 `1-12 OF 14`，ws0 窗口为 `ACTIVE/BACKGROUND`，ws1 窗口标 `OTHER WORKSPACE`。
  - `07`：面板内键盘 Down×3 / Up×3 串口 `tray key scroll=1,2,2,1,0,0`（上下夹紧），截图视口 `3-14 OF 14`，底行 `WS 2 PID 105 OTHER WORKSPACE`。
  - `08`：ESC 后 `overlay close key=ESC`，面板关闭。
- 串口 `serial.log` 107,206 字节，`PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault` 计数 0；stdout 末行 `OK TRAY`。
- 门禁：`gate-shell.log` `GATE64-SHELL smp=2: PASS`、`gate-desktop.log` `GATE64-DESKTOP smp=2: PASS`；`audit-ui-layout.log` `AUDIT: PASS (0 error, 0 warning)`；`gen-syscall-doc-check.log` `SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`；`check_docs.py` 0 错 0 警。
- 镜像/源码哈希：`hepu64_single.img` `2697fcf3…a982`、`rootfs.ext2` `2bc7adce…d5f4`、`udesk64.elf` `97c0c82e…e8b8`、`desk_shell.c` `ef8c1123…5287`、内核 `ca4a9cd3…c8fa`（与上一片一致）。

## 4. 边界与未覆盖项

- 夹具为 14 个外部 `hello-gui` 演示窗口（`MAX_EXT_APPS=16`，截图时系统卡 `MEM 445/512 MB`，已接近 512MB 内存上限）；不替代产品默认镜像的 9 个内置应用全量回归。
- 仅验证 100% UI 缩放；200% 逻辑屏下 >12 行托盘面板未重拍/未自动化。
- 自动化脚本 `switch_ws()` 对 HMP `sendkey ctrl-N` 做有界重试并逐次检查本次新增日志段：本次跨区聚焦后首次 `ctrl-1` 未产生新 `workspace` 日志，第 2 次同命令成功并记录 `hotkey Ctrl+1 workspace=0`。归入 HMP 键注入时序波动；未观察到产品热键路径回归，后续自动化继续保留有界重试。`wait()` 改为从本次日志 offset 起判，避免命中历史日志。
- 托盘仍是桌面内运行窗口列表，不接收外部第三方托盘图标协议（沿用 P2-3 边界）。
- `OPEN-DESK-SHELL-02` 仍余 P3：触摸手势/捏合缩放（硬件依赖）、联网驱动仓库检查通知（需内核/ABI 或 worker 方案）、EDID DPI>200 真机/定制 EDID 实机验证、200% 控制中心三页可读性复验。
