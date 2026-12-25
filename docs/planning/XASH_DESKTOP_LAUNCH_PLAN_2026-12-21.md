---
title: "CS 1.6 桌面启动与会话切换路线（2026-12-21）"
status: completed
updated: 2026-12-25
owner: planning
completed: 2026-12-22
residual: G0b 独立 3GB 游戏镜像脚本未做（已登记 `OPEN-DIST-01`，P1，见 ROUTE_AND_PRIORITIES_2026-12-25.md）
---
# CS 1.6 桌面启动与会话切换路线（2026-12-21）

> 目标：在 HepuOS 默认桌面 `hpdesk` 上点游戏图标，直接进入 Xash3D/CS 1.6；退出后回到桌面，不重启、不敲命令。
> 边界：这是 **M5-01 过渡取证（xash3d + 本地 CS 资源）的桌面化**，不等同于 Steam 客户端 GUI，也不改变 `M5_SCOPE_DECISION.md` 的 M5 完成口径。
> 输入事实：M5-01 已实测到 `map de_dust` 首帧，但启动路径是启动自测 `/xrun_xash.sh`，不是桌面。

## 0. 现状核查（决定路线的事实）

| 事实 | 代码/文档依据 |
|---|---|
| 默认桌面 `hpdesk` 是内核内桌面，应用是固定枚举 + 内核窗口，不是外部进程启动器 | `kernel/shared/desktop/hpdesk.h:443-457`（`HS_APP_*` 1..14）；`hpdesk.c:11868-11881` 注册应用；`hpdesk.c:2477-2485` launcher 把索引映射到 `g_pending_app`，没有通用 exec |
| 桌面主循环能同步执行外部用户进程，已有先例 | `kernel/arch/x86_64/desktop64.c:202` 注释说明 `hepu_exec` 同步阻塞；`:255` 启动 `/bin/ps.elf`、`:340` 启动 `/bin/logd.elf`；`:435` 消费 `g_pending_app` |
| 内核 shell 能执行外部程序（`run`/`exec`） | `kernel/arch/x86_64/shell64.c:336,4381` |
| Xash 当前由启动自测 `/xrun_xash.sh` 拉起 Xorg + xash3d；测试镜像 3.2GB，而默认镜像只有 256MB / 系统分区 224MB | `docs/status/M5_01_XASH_DE_DUST_2026-12-21.md`；`docs/status/evidence-m5-xash-2026-12-21/serial_xash_de_dust_2g.log:275,304,763`；`tools/make_single_img64.sh:13-14` |
| Xorg 的 fbdev 直接接管 `/dev/fb0`；hpdesk 也画 framebuffer 并轮询输入，两者不能同时占用 | `docs/design/K0_USER_DESKTOP_PROTOCOL.md`（compositor/桌面独占 FB 与输入）；Xash 测试运行命令见 M5-01 文档 |
| 测试盘曾用 `AutoRepeat "60000 1000"` 规避 Xorg 重复键；这不是生产配置 | M5 运行记录与测试 `xorg.conf`（临时盘 `/tmp/rootbase_map.img`，未入仓） |
| 当前只验证到地图首帧 + 持续渲染；鼠标视角、New Game 点击流程、正常退出未逐项验证；1GB 内存仍 OOM，2GB 通过 | `docs/status/M5_01_XASH_DE_DUST_2026-12-21.md` |

**架构决定（P0）：走“桌面会话切换（session handoff）”，不做 Xorg-in-window 嵌入。**
理由：hpdesk 与 Xorg 都独占 FB/输入，先把屏幕让给 Xorg、退出后还回桌面，改动集中且可验证；Xephyr/窗口化 Xorg、把 X11 塞进 hepuui 窗口是长期工作，不阻塞桌面启动目标。

## 1. 路线与优先级

| 顺序 | 优先级 | 阶段 | 任务 | 验收（DoD） | 粗估 |
|---|---|---|---|---|---|
| 1 | **P0** | **G0 启动脚本与镜像固化** | 把测试盘里临时 `/xrun_xash.sh` 固化成仓库脚本 `/usr/bin/xash-session.sh`（或等效路径）：清残留 `/tmp/.X0-lock`、启动 Xorg、等待 X socket、按 M5-01 参数启动 xash3d、trap 清理 Xorg/锁、错误退出非 0、打印 `[XASH-SESSION]` 阶段日志 | 新镜像里从 shell `run /usr/bin/xash-session.sh` 能到主菜单，`quit` 后脚本退出、无残留 Xorg/锁；重复 2 次；串口有阶段日志 | 0.5–1 天 |
| 2 | **P0** | **G0b 可复现游戏镜像** | 新增 `tools/make_xash_img64.sh`（包装 `make_single_img64.sh`，设足够 `HEPU_IMG_SIZE_MB/HEPU_SYS_MB`）把 Xorg/GLVND/llvmpipe/32 位库、xash3d、CS 资源、脚本铺入 ext2；CS 版权资源不入 git，只从本地缓存/用户提供路径注入并校验 | 从仓库脚本可重复生成启动镜像；默认 256MB 日常镜像不膨胀；记录校验和与体积；镜像内路径固定 | 0.5–1 天 |
| 3 | **P0** | **G1 桌面入口 + 会话切换** | 新增 `HS_APP_GAME` 与 `CS 1.6` 启动项；集中 launcher 索引到 app id 的重复映射表（当前 `hpdesk.c:2480/9566/9619` 至少三处，改成一个 helper）；桌面主循环消费 `HS_APP_GAME`：停桌面输入/渲染 → 清空输入事件 → 阻塞调用 `hepu_exec("/bin/dash", ... "/usr/bin/xash-session.sh")` → 返回后恢复显示模式/切回桌面渲染/重置输入/标脏重绘；防重入与失败回退 | 从 `hpdesk` 点击/搜索“CS”进入 Xash 主菜单，画面无桌面残影；`quit` 回桌面后 Terminal/Settings 仍可打开；失败路径（缺文件）回到桌面并留日志；连续 3 次成功 | 1–2 天 |
| 4 | **P0** | **G2 可玩输入与退出** | 验证并修桌面切回后的输入独占/焦点：Xorg 下鼠标移动/按键/视角、`New Game` 或控制台 `map de_dust`、Esc/控制台 `quit` 退出；处理测试遗留的 `AutoRepeat` 临时绕过（生产配置不再用 60000ms hack；若仍重复键则单独修 8042/XKB repeat） | 从桌面图标启动到 `de_dust` 可用鼠标视角+键盘移动/攻击，退出回桌面且输入不串到桌面；串口 0 `PANIC`、0 `Host_Error`、0 `Could not load model` | 1–2 天 |
| 5 | **P1** | **G3 门禁、文档与体验** | 加 `tools/gate_xash_desktop.sh`（QEMU 2GB 全流程：桌面截图 → 点图标 → 主菜单 → `map de_dust` 首帧 → 控制台 `quit` → 桌面恢复截图；3 次重复可选）；归档 `docs/status/evidence-xash-desktop-*/`；更新状态文档/README 截图/ROADMAP；补错误提示（可选桌面弹窗或终端日志） | 门禁可重复通过；证据入库；状态文档明确仍非 M5 完成；默认门禁不依赖 3GB 游戏镜像（单独脚本） | 0.5–1 天 |
| 6 | P1（并行） | 内存债 | 1GB 下 `sprites/shadow_circle.spr` 后 OOM 属已有 S1 内存模型债（`NEXT_ROUTE_2026-12-20.md` 的 VMA/按需分页/页缓存），不阻塞 2GB 桌面启动 | 按 S1 验收；本轮不定 | 4–6 周 |

**总预估**：G0–G2 约 3–5 个工作日，G3 约 0.5–1 天；若鼠标/输入或 Xorg 切回暴露新 ABI 问题，按实际加 1–3 天。实现顺序是 **G0 → G0b → G1 → G2 → G3**，不要先只做图标：图标本身很小，真正风险是显示/输入所有权交接和退出恢复。

## 2. 关键设计（G1 会话切换）

1. **入口**：`hpdesk.h` 增 `HS_APP_GAME`；`hpdesk_add_app("CS 1.6", "xash", ...)`；补 Dock/Launcher/侧栏的图标与所有 `app_map` 分发点（建议抽 `hs_app_launch_id(index)` 统一映射，避免漏改）。若先最小化，可只做 Launcher 搜索 `CS` + 桌面图标，不做 Dock。
2. **挂起桌面**：进入游戏前停止 `desktop64` 的 `desk_tick()` 渲染、`hs_input` 输入轮询与周期消费，清空/丢弃旧键鼠事件；记录当前桌面模式（分辨率/bpp）。因为 `hepu_exec` 同步阻塞桌面主循环，期间不会重绘；但需用显式状态位挡住其他 pending app 与定时动作。
3. **让出显示**：由 `/usr/bin/xash-session.sh` 顺序启动 Xorg（fbdev）与 xash3d，启动前删除过期 `/tmp/.X0-lock`/socket；退出时先结束 xash3d，再结束 Xorg，trap 保证异常退出也清理；全部阶段写串口前缀 `[XASH-SESSION]`。
4. **恢复桌面**：`hepu_exec` 返回后重新确认 VBE/fb 模式与分辨率，重新初始化输入层（清掉 Xorg 期间残留事件），置桌面全屏脏区重绘，打 `[GAME] exit rc=...`。若恢复失败，至少打印明确错误并尝试重设桌面模式。
5. **失败与超时**：脚本不存在/退出码非 0/超时（例如 Xorg 起不来）都回桌面并保留日志；不能让整机停在黑屏。Xorg 启动等待必须有超时（如 20–30s）而不是死等。
6. **显示配置**：现有 Xash 参数为 `-windowed -width 640 -height 480`，在 1024×768 上周围是 Xorg 黑底；G2 中二选一验证：Xash 1024×768 全屏或 `-fullscreen` 匹配桌面模式，避免“窗口 + 黑边”像没进桌面。

## 3. 测试与证据口径

- **G0 手动脚本**：从桌面终端/shell 执行脚本 → 等 `ver. 4065 initialized` → 控制台 `quit` → 检查无 Xorg 残留、锁删除、脚本 rc=0。
- **G1 桌面启动**：干净盘启动到 `hpdesk`（截桌面）→ 启动器点 `CS 1.6`（截桌面启动瞬间/主菜单）→ 控制台 `map de_dust` → `Spawn Server: de_dust` + 首帧截图 → `quit` → 桌面恢复截图 + 打开 Terminal 截图。连续 3 次覆盖旧锁/重复进入。
- **必须 grep 的串口**：`PANIC`/`#PF`/`#GP`=0，`Host_Error`/`Server was killed`=0，`Could not load model`=0，`[XASH-SESSION]` 有完整 enter/exit；日志和截图归档到 `docs/status/evidence-xash-desktop-YYYY-MM-DD/`。
- **边界**：Steam 客户端 GUI 仍未做，`M5_SCOPE_DECISION.md` 的 M5 完成口径不变；本轮只证明“桌面入口 + xash3d 本地 CS 可玩/可回桌面”。

## 4. 风险与前置验证

1. **输入所有权**：hpdesk 与 Xorg 都读 8042/`/dev/input`；G0 之前先用串口/日志确认 `hs_input` 是否消费事件队列。若消费，G1 必须彻底停 `hs_input` 并复测键盘、鼠标分别可用；这是最大风险，优先于图标美化。
2. **FB 恢复**：Xorg fbdev 可能改 VBE 模式；回桌面需重设模式并刷新桌面缓存。若 Xorg 不改模式，恢复代价很小，但仍要实测 3 次。
3. **输入重复**：测试盘的 `AutoRepeat "60000 1000"` 只是取证绕过；生产启动脚本不能依赖该 hack，G2 必须用正常 Xorg 配置验证（必要时改内核键盘 repeat 行为）。
4. **`hepu_exec` 阻塞主循环**：桌面主循环已有同步 exec 先例（`ps.elf`/`logd.elf`），但 Xash 会话长达数分钟；需确认这段时间 logd 等常驻服务不被卡死（可把服务放 AP，或只让桌面主循环等待，已有调度路径需实测）。
5. **内存**：游戏会话需 `-m 2048`；1GB 仍会在 `shadow_circle.spr` 后 OOM，这是既有内存债，不在本路线内偷换为“已解决”。

## 5. 冻结项（现在不做）

- 不做 Xorg-in-window / Xephyr / 把 X11 嵌进 hepuui 合成器。
- 不做 Steam 客户端 GUI（CEF/GTK2/NSS）和登录界面。
- 不把 CS 1.6 版权资源提交进 git；不把 3GB 游戏镜像塞进默认 CI。
- 不先做鼠标 hover 动效/图标美术；先把 G0–G2 的启动、输入、退出闭环打穿。

## 6. 改道判据

1. G0 脚本在干净镜像里重复 2 次失败，先查 Xorg 起不来的原因（锁、fbdev、输入设备节点），不要先加桌面代码。
2. G1 输入验证若发现桌面与 Xorg 抢占事件队列且不能在 1–2 天内靠停/清队列解决，再评估加内核输入多路分发或 Xorg 独占会话模式，不硬贴图标。
3. 回桌面恢复失败或整机卡死超过 1 天，退回“先 shell 启动脚本 + 强制重启”的过渡，不把半坏的桌面切换合入 main。
4. 任何“完成”必须附串口/截图证据与未测清单；没有截图与日志不算完成。

## 7. 实施状态（2026-12-21）

- **G0 已完成并实测到主菜单**：`rootfs/usr/bin/xash-session.sh`；QEMU 2GB 通过 `/bin/dash` 启动到 Xash 主菜单（llvmpipe/X11、UI_LoadProgs），证据见 `docs/status/G0_I1_XASH_SESSION_HEPKG_2026-12-21.md`。退出清理/残留锁已被 G1 后续实测覆盖。
- **G0b 部分完成**：默认镜像构建 `tools/make_single_img64.sh` 已预置 `/usr/bin/xash-session.sh`、`/usr/bin/hepu-rm`、`/usr/bin/hug`、`/usr/bin/hepkg`；独立 3GB 游戏镜像构建脚本尚未写。
- **G1 已完成（主路径）**：hpdesk 读 `/data/apps/registry.tsv` 出现 `[G] CS 1.6`；启动器点击进入 `xash-session.sh` → Xorg → Xash 主菜单；控制台 `quit` 后清理残留 Xorg/fb owner，桌面恢复并持续 `desk_tick/render/present`；证据见 `docs/status/G1_XASH_DESKTOP_LAUNCH_2026-12-21.md` 与 `docs/status/evidence-xash-desktop-2026-12-21/`。连续 3 次由 G3 门禁覆盖（见下）。
- **G2 主路径已人工跑通（2026-12-22）**：桌面启动器 → de_dust 选队/职业 → 生成（HUD/枪模/准星）→ F10/Quit 确认 → `desktop restored` + `desk_tick/PERF` → 桌面键鼠可用；HUD 缺失根因是 `maxplayers=1` 队伍满，已用 `+maxplayers 8 +map de_dust` 解决；退出黑屏根因是 BSP 桌面主循环被调度到 `kbeat`（提交 `987c0d8` BSP pin 修复）。仓库 `rootfs/usr/bin/xash-session.sh` 默认参数已同步为 16 argv 以内版本。详见 `docs/status/G2_XASH_PLAYABLE_QUIT_2026-12-22.md`。1GB OOM 未修。
- **G3 已完成（2026-12-22）**：`tools/gate_xash_desktop.sh` / `gate_xash_desktop.py` 自动跑通「桌面→启动器→de_dust 选队→生成 HUD→鼠标视角→键盘槽位 3 响应→F10 正常退出→桌面恢复/键盘可用」，最终脚本口径**连续 3 次 PASS**（437.6 s / 426.2 s / 451.8 s），串口禁用关键字全 0；证据 `docs/status/evidence-g3-2026-12-22/`，详见 `docs/status/G3_XASH_DESKTOP_GATE_2026-12-22.md`。边界：单队 warmup 下 W 移动仅记录、攻击仅记录像素变化不作强断言；3 GB 版权资源镜像不接入默认 CI；G0b 独立游戏镜像脚本仍未写。
