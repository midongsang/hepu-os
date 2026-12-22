---
title: "G1 / I2 部分状态：桌面启动器进入 CS 1.6 并恢复桌面（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# G1 / I2 部分状态：桌面启动器进入 CS 1.6 并恢复桌面（2026-12-21）

> 范围：`XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 **G1**（桌面入口 + 会话切换 + 退出恢复桌面）；`LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md` 的 **I2 部分**（桌面读 `registry.tsv` 外部应用）。不包含 G2 输入/可玩全流程、G3 门禁、I2 的 CS 迁 `/data/apps/cs16`、HUG3。

## 已完成

1. **桌面外部应用入口**
   - `hpdesk.h/.c`：新增 `HS_APP_GAME`（15）与外部应用表（最多 16 项）；`hpdesk_registry_reload()` 读取 `/data/apps/registry.tsv` 8 列
     `app_id name category runtime session entry icon min_memory_mb`；启动器搜索 `cs` 可选中 `[G] CS 1.6`。
   - 统一启动映射：内置应用走原 `HS_APP_*`，外部 `session-x11` 应用走会话启动回调；支持退出后重载 registry。
2. **桌面会话切换与恢复**
   - `desktop64.c` `desktop64_run_external_session()`：记录/停桌面渲染与输入，清空键鼠事件 → `hepu_exec("/bin/dash", ["/bin/dash", "/usr/bin/xash-session.sh"])` 同步阻塞运行 Xorg + xash3d → 返回后恢复 fb 模式、清输入、重载 registry、整屏重绘。
   - 退出兜底：若会话结束后仍有残留 fb owner（脚本清理找不到的 Xorg），打印 `[GAME] leftover fb owner pid=... -> terminating`，调用 `user_process_kill` + `desk_fb_owner_release`，然后恢复桌面。
   - `hsinput.h/.c`：新增 `hs_input_reset_after_session()`，清掉会话期间残留键鼠事件。
3. **最小 `rm` 工具（修复 exit 清理）**
   - 新增 `tools/rm/rm.c` + `tools/build_rm.sh`，构建静态 `build_x86_64/hepu-rm`；`rootfs/usr/bin/xash-session.sh` 的 `bb_rm` 优先调用 `/usr/bin/hepu-rm -rf`；`tools/make_single_img64.sh` 两条注入路径写入 `/usr/bin/hepu-rm`。
   - 原因：测试盘 `/bin/rm` 缺失、`/bin/busybox` 读文件异常，旧清理静默失败导致 `/tmp/.X0-lock` 残留，下一次 Xorg 报 `Server is already active for display 0`。
4. **根因修复：fork 快照残留导致恢复后 BSP 停转**
   - 现象：会话正常退出并打印 `[GAME] desktop restored` 后，主循环拉起 `/bin/logd.elf`，BSP 不再进入 `desk_tick`，抓屏全黑。
   - 根因：游戏期间 BSP 的 `per_cpu_current_idx` 被调度到 fork 子进程槽（slot 6）；残留 `g_fork_snaps[6].child_pml4` 非 0，logd 退出时 `sys_fork_child_exit_now()` 把它误判为 fork 子进程，切走并永久 `hlt`；AP 的 residentd tick 仍在跑，所以串口看似活着。
   - 修复：
     - `syscall64_full.c` 新增 `syscall64_clear_fork_snap()`；`process64_full.c` 在槽创建、置 ZOMBIE、waitpid 回收时清理快照；
     - `process64_kernel_exec_enter/leave()` 在桌面同步 `hepu_exec` 前后保存/恢复本核调度槽（执行期间临时切本核 idle 槽），避免同步 exec 继承历史调度槽身份。

## 实测证据

证据目录：`docs/status/evidence-xash-desktop-2026-12-21/`

- `serial_g1_desktop_2026-12-21.log`（132,168 字节，QEMU 2GB / 2 vCPU / TCG，完整流程 301.4s）：
  - `[GAME] session begin id=cs16 runtime=session-x11 entry=/usr/bin/xash-session.sh`
  - Xorg 就绪、xash3d `ver. 4065 initialized`、主菜单截图有效；
  - 控制台 `quit`：`[XASH-SESSION] exit rc=0`、`[GAME] leftover fb owner pid=0x68 -> terminating`、`[GAME] fb owner after release=0xFFFFFFFFFFFFFFFF`、`[GAME] desktop restored`；
  - 恢复后：`/bin/logd.elf` 正常退出（`UPROC exec path=/bin/logd.elf rc=101`），随后连续出现
    `[GAME] desk_tick enter` → `[GAME] render enter dirty=0x1 frame=0x326` → `before present` → `after present` → `render done` → `desk_tick done`；后续 `[PERF]` / `[PERF2]` 继续刷新。
- `shot_desktop.png`：初始 hpdesk 桌面（1024×768，全屏有效）。
- `shot_launcher_cs.png`：启动器搜索 `cs`，选中 `[G] CS 1.6`。
- `shot_xash_menu.png`：CS 1.6 / Xash 主菜单有效画面。
- `shot_desktop_restored.png`：退出后恢复桌面（全屏有效，非黑屏）。

## 构建与回归

- `make -C kernel/arch/x86_64 -j2`：成功，`build_x86_64/hepu-kernel64.bin` 1,373,440 字节（Stage2 加载上限 1,441,792，占 95.26%）。
- `./tools/build_rm.sh`：成功。
- `python3 tools/gen_docs_index.py`、`python3 tools/check_docs.py`：0 warn / 0 error。

## 未完成 / 未验证

1. **G2**：鼠标视角、New Game 点击、`map de_dust` 首帧在桌面会话路径下、正常退出后键鼠不串桌面均未测；1GB OOM 未修；Xorg `sigaction` `Operation not permitted` 日志仍在。
2. **连续 3 次** G1 流程（含旧锁残留/重复进入）只跑了 1 次完整成功；轻量 quick-session 另测 1 次验证恢复路径。
3. **G3**：`tools/gate_xash_desktop.sh` 门禁脚本未写。
4. **I2 剩余**：CS 资源仍在 `/root/xash` + `/root/hlds2`，`/data/apps/cs16` 只有 manifest，未迁 `/data/apps/cs16`；`hepu-runapp.sh` 未写；HUG3/I3–I6 未开始。
5. 外部复查中 P0/P1 项尚未动：LBA 常量收敛与内核大小护栏、32 位 kunit 过期断言与 CI 接线、LICENSE/政策、锁屏时区/文案、32 位桩模块标注。
## 2026-12-22 更新：G2 主路径与退出恢复复测

- **后续发现（已修复并完成复测）**：G1 修复后仍存在“退出后打印 `desktop restored` 却黑屏”的第二次调度劫持：桌面主循环回到 BSP idle(pid 0) 后，定时 tick 可被残留 `fork_child`/`kbeat` 切走并永不返回。提交 `987c0d8` 增加 `g_desktop64_bsp_pin`：桌面主循环 pin 住 pid 0，外部会话期间释放 pin。本轮完整复测见 `docs/status/G2_XASH_PLAYABLE_QUIT_2026-12-22.md` 与 `docs/status/evidence-g2-2026-12-22/`。
- **G2 HUD/viewmodel 结论**：不是 hud.txt 截断或渲染缺陷；Xash 本地监听服务器默认 `maxplayers=1` 导致选队 team full、无法选职业生成。使用 `+maxplayers 8 +map de_dust` 后选 CT/职业生成，HUD/枪模/准星出现。仓库 `rootfs/usr/bin/xash-session.sh` 默认参数已同步为精简 16 argv 以内的版本。
- 本文件“未完成 1”中“正常退出后键鼠不串桌面”已在本轮覆盖（退出后桌面重绘、鼠标移动/点击、空格打开启动器）；连续 3 次、攻击/视角量化与 G3 门禁仍待完成。
