---
title: "G2 状态：CS 1.6 桌面会话可玩主路径与正常退出恢复（2026-12-22）"
status: active
updated: 2026-12-22
owner: status
---
# G2 状态：CS 1.6 桌面会话可玩主路径与正常退出恢复（2026-12-22）

> 范围：`docs/planning/G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md` 的 **P0 G2 收尾** 与 `XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 **G2**。
> 边界：仍是 xash3d + 本地 CS 1.6 资源的过渡取证，**不等同于 Steam 客户端 GUI / M5 完成**。测试环境为 QEMU TCG 2 vCPU / 2048 MB / 3.1 GB 测试镜像，不是 KVM/真机性能结论。

## 结论

G2 主路径本轮在干净启动的同一台 QEMU 会话中人工跑通：

`桌面首屏 → 启动器搜索 cs 启动 CS 1.6 → Xorg/Xash de_dust 选队 → CHOOSE A CLASS → 自动选职业生成（HUD、第一人称手臂/手枪、准星可见）→ F10 菜单 → Quit → OK 确认 → xash rc=0 → desktop restored → desk_tick/PERF 持续 → 桌面键盘与鼠标输入可用`

- 内核：`build_x86_64/hepu-kernel64.bin`，sha256 `ff477bb741446338de78305cb74339741c6e881a05901b612346bac5b0afc23a`，对应提交 `987c0d8`（BSP pin 修复）。
- 串口证据：`docs/status/evidence-g2-2026-12-22/serial_g2_2026-12-22.log`。
- 本轮日志检查：`PANIC=0`、`#PF=0`、`#GP=0`、`Host_Error=0`、`Server was killed=0`、`Could not load model=0`、`LLVM ERROR=0`。

## 1. P0-1：HUD / 第一人称武器模型缺失的根因（已确认，不是系统渲染缺陷）

- `cstrike/sprites/hud.txt` 没有截断：测试盘文件 sha256 与 CS 1.6 stock `50b24f3579c9dd173c411105d1379388f24043a5d392f3c6415a42c1c81a0767` 一致。
- 真正原因：Xash 本地监听服务器默认 `maxplayers=1`，进入地图后选队提示 `The Terrorist team is full` / `status` 显示 `1 active (1 max)`，玩家一直停在 **SELECT TEAM**，没有选到 CT/职业也没有 spawn，所以 HUD/viewmodel/准星本来就不该出现。
- 解决：会话启动参数带 `+maxplayers 8 +map de_dust`。随后：
  - `2` 选 CT → 界面进入 **CHOOSE A CLASS**；
  - `5` AUTO-SELECT → 文本 `Scoring will not start until both teams have players` 出现，玩家生成；
  - 截图 `03_spawned_hud_viewmodel.png` 可见第一人称手臂/手枪、准星、底部/右侧 HUD（弹药 `12|24`、金钱 `$800`、血量等）。
- 注意：本测试盘 `cstrike/config.cfg` 另外注入了 `cl_hide_motd "1"`、`bind "j" "jointeam 2"` 作为输入辅助；它们不是 HUD 出现的原因，仓库不提交 CS 版权资源配置。

## 2. P0-3：退出后黑屏的根因与修复（已修复并完成本轮复测）

### 根因

不是渲染/显存/死锁，而是调度上下文被劫持：

1. 桌面主循环运行在 BSP idle（pid 0）上下文里；外部 X11 会话结束后回到桌面主循环，通常先同步执行周期 `/bin/logd.elf`。
2. 当时 64 位进程表里残留了 `fork_child`（slot 6）与内核 `kbeat`（pid 1）；定时器 tick 在桌面主循环/logd 返回时调用 `process64_schedule()`，把 BSP 从 idle 切到 `fork_child`/`kbeat`。
3. `fork_child` 因 ENOSYS/exit 1 退出后调度器选中 `kbeat`；`kbeat` 在 `process64_yield()` 循环里无可切换进程时按 SEC-02 分支“保持当前 RUNNING 返回 -1”，于是永远占住 CPU0。
4. 原桌面上下文保存在 process0.context 里再也回不去；串口只剩 `[RESIDENT] tick` / KSVC beat 刷屏，无 `desk_tick`/PERF，屏幕停在 Xorg 遗留 framebuffer（黑屏+旧光标），CPU 约 104%。因此仅打印 `[GAME] desktop restored` 并不代表桌面真的恢复。

### 修复（提交 `987c0d8`）

- `kernel/arch/x86_64/desktop64.c`：新增 `volatile int g_desktop64_bsp_pin`；桌面主循环开始置 1；进入外部 X11 会话前置 0；会话说 `desktop restored` 后重新置 1。
- `kernel/arch/x86_64/process64_full.c`：`process64_tick()` 在桌面 pin 生效且当前为 pid 0 时直接返回，不把 BSP 桌面上下文切到 kbeat/fork_child；外部会话期间 pin=0，Xorg/Xash 子进程照常参与调度。

### 本轮复测证据

- 游戏内按 `F10` 打开菜单（`04_esc_menu.png`）→ 鼠标悬停 `Quit` 并确认（`05_quit_confirm.png`）→ 点击 `OK`。
- 串口关键序列：
  - `[XASH-SESSION] xash exited rc=0`（本轮实际日志行：`[XASH-SESSION] exit rc=0`，由 `cleanup` trap 输出；之前脚本主体也记录 `xash exited rc=...`）
  - `[GAME] session return rc=0x65`
  - `[GAME] leftover fb owner pid=0x68 -> terminating` → `[GAME] fb owner after release=0xFFFFFFFFFFFFFFFF`
  - `[GAME] desktop restored`
  - `/bin/logd.elf` 成功执行并返回 `rc=101`（无卡死）
  - 连续 `[GAME] desk_tick enter` → `render enter dirty=0x1 frame=0xB43` → `before present` → `after present` → `render done` → `desk_tick done`；之后 `[PERF]` / `[PERF2]` 持续刷新。
- 视觉：`06_desktop_restored.png` 显示完整桌面与 Settings 窗口（非黑屏/非残影）。
- 输入：恢复后鼠标移动/点击有响应；按空格键打开启动器搜索面板并显示应用列表（`07_desktop_launcher_keyboard_after_restore.png`），证明键盘事件回到桌面而不是串回游戏。

## 3. 启动参数与 ABI 约束

- 测试镜像中的 `/usr/bin/xash-session.sh` 默认参数为：
  `-game cstrike -fullscreen -width 1024 -height 768 -nosound +maxplayers 8 +map de_dust`
  加脚本末尾 `-log "$XASH_LOG" 2` 后，argv 总数（含 argv0）恰为 16，不超过当前 `HEPU_EXEC_MAX_ARGC=16`。
- 本轮已把仓库 `rootfs/usr/bin/xash-session.sh` 的默认 `XASH_ARGS` 同步为该参数并补充注释；此前仓库仍是旧长参数（无 `+maxplayers 8`），测试盘与仓库不一致的问题已消除。
- **仍存在的内核 ABI 债务**：`HEPU_EXEC_MAX_ARGC=16`，超过的第 17 个及以后参数会被 `g_exec_argbuf[16]` 静默丢弃（`kernel/arch/x86_64/syscall64_full.c` 约 4017 行）。本轮未改内核 ABI；若用户通过环境变量自定义更长的 `XASH_ARGS`，尾部参数仍可能丢失，建议后续单独把上限扩到 32/64 并加告警。

## 4. 本轮未覆盖 / 仍需补强

1. **重复稳定性**：完整 G2 流程只做了本轮 1 次干净通过；P0-4 长时间稳定性与 G3 门禁的三次复跑尚未做（G1 历史有 1 次成功，不是三次连续）。
2. **操作覆盖**：本轮采集了选队/生成（含 HUD、枪模、准星）与退出恢复证据；开火/瞄准/移动的视觉量化在拆分前的前序会话曾观察（枪口闪光、弹药 12→11、画面变化），但本轮未重新采集独立证据，需纳入 G3 门禁统一验证。
3. **控制台输入**：本轮 F10/菜单退出路径稳定；HMP/QMP 在慢 TCG 下反复按 `grave_accent`/`esc` 存在丢键与聊天模式干扰（按 `u/i/t` 会触发 messagemode/showbriefing 等），不能把模拟器注入不稳定误判为系统输入故障。
4. **残留进程**：pin 只保证桌面 BSP 不再被切走；`process64` 表中残留 `fork_child`/kbeat 槽位没有彻底回收清理，属于后续调度器卫生项。
5. **Xorg 噪声**：dbus-core 报错周期刷日志仍未消除（P3 可观测噪声）。
6. **内存**：1GB 下 OOM（shader/shadow_circle 资源阶段）仍未解决，当前 G2 验证最低配置仍是 2GB。
7. **G3**：`tools/gate_xash_desktop.sh` 尚未编写，未接入 CI。

## 5. 证据清单（`docs/status/evidence-g2-2026-12-22/`）

| 文件 | 内容 |
|---|---|
| `01_desktop_initial.png` | 启动后的 hpdesk 桌面首屏（Settings 窗口） |
| `02_de_dust_select_team.png` | de_dust `SELECT TEAM`（CT/T 选项可用，无 team full） |
| `03_spawned_hud_viewmodel.png` | 选 CT + AUTO-SELECT 后生成，HUD/手枪/准星可见 |
| `04_esc_menu.png` | F10 打开的 CS 菜单 |
| `05_quit_confirm.png` | `Do you wish to stop playing now?` OK/Cancel 确认框 |
| `06_desktop_restored.png` | 退出后桌面恢复重绘（非黑屏） |
| `07_desktop_launcher_keyboard_after_restore.png` | 恢复后按空格打开启动器搜索面板（键盘可用） |
| `serial_g2_2026-12-22.log` | QEMU 完整串口日志（含 Xorg/Xash 启动、选队生成、退出、desktop restored、PERF/PERF2、logd） |
## 6. 2026-12-22 后续更新（G3 门禁收口）

- 第 4 节列出的 G2 单次通过/重复稳定性/门禁缺口已由 G3 门禁补齐：`tools/gate_xash_desktop.sh` 最终脚本口径连续 3 次 PASS（run5–run7），覆盖桌面→启动器→de_dust→生成 HUD→鼠标视角→键盘槽位 3 响应→F10 正常退出→桌面恢复→恢复后空格打开启动器→串口卫生（PANIC/#PF/#GP/Host_Error/Could not load model/LLVM ERROR 全 0）。
- 仍未做/仍未解决：G0b 独立 3 GB 游戏镜像构建脚本、1 GB OOM、`HEPU_EXEC_MAX_ARGC=16` 静默丢参、`fork_child`/`kbeat` 残留槽清理、Xorg dbus 噪声、KVM/真机基线；W 移动硬验收与开火强断言未纳入自动门禁（原因与口径见 `docs/status/G3_XASH_DESKTOP_GATE_2026-12-22.md` 第 3 节）。
