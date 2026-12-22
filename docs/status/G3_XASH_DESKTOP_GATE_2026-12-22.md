---
title: "G3 状态：Xash 桌面会话自动门禁连续三次通过（2026-12-22）"
status: active
updated: 2026-12-22
owner: status
---
# G3 状态：Xash 桌面会话自动门禁连续三次通过（2026-12-22）

> 范围：`docs/planning/G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md` 的 **P1 G3 门禁与基线**，以及 `docs/planning/XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 **G3**。
> 边界：仍是 xash3d + 本地 CS 1.6 资源的桌面会话验收，**不等同于 Steam 客户端 GUI / M5 完成**；测试为 QEMU TCG 2 vCPU / 2048 MB / 3.1 GB 测试镜像，不是 KVM/真机性能结论，也没有把 3 GB 游戏镜像接入默认 CI。

## 结论

`tools/gate_xash_desktop.sh`（包装 `tools/gate_xash_desktop.py`）已编写、实测，并在最终脚本版本上**连续 3 次通过**：

| 轮次 | 结果 | 总耗时 | 证据 |
|---|---|---|---|
| run5 | PASS | 437.6 s | `evidence-g3-2026-12-22/run5_{report.txt,summary.json,serial.log}` |
| run6 | PASS | 426.2 s | `evidence-g3-2026-12-22/run6_{report.txt,summary.json,serial.log}` |
| run7 | PASS | 451.8 s | `evidence-g3-2026-12-22/run7_{report.txt,summary.json,serial.log}` + 关键截图 |

三次均为同一条命令、同一测试镜像 `hepu-g2.img`（3,227,881,472 bytes，内核为 `987c0d8` 构建的 `ff477bb7…0afc23a`），未人工干预：

```bash
HEPU_XASH_GATE_IMG=/home/user/Doubao/chats/38452875115179010/.m5work/g2test/hepu-g2.img \
  bash tools/gate_xash_desktop.sh --workdir /tmp/hepu_xash_gate_runN
```

> 说明：run4 也得到 PASS，但该轮之后把键盘检查从“按 2 切手枪槽”改成“按 3 武器槽响应”并调整了文案，因此连续三次以最终脚本口径的 run5–run7 为准，run4 不混入连续计数。

## 1. 门禁检查项（全部由脚本断言）

| 检查项 | 判定方式 | 三次结果 |
|---|---|---|
| `desktop_ready` | 串口 `[BOOT] desktop_frame1` 且首屏截图亮度 ≥ 25 | 通过（luma 139–143） |
| `launcher_start_cs` | 桌面空 QMP 空格打开启动器 → 输入 `c` `s` `ret` → 串口 `[GAME] session begin` | 通过 |
| `xorg_xash_launched` | 串口 `xorg ready` 与 `launching xash3d`（Xash exec） | 通过（约 31–34 s） |
| `de_dust_select_team` | 轮询截图 OCR 命中 `TERRORIST`+`FORCES` 或 `SELECT TEAM`；超时 480 s | 通过（约 323–338 s，poll_map_24..26） |
| `spawned_with_hud` | HMP 发送 `2`（CT）后循环发 `5`（AUTO-SELECT）并重试；等串口 `Scoring will not start`，再等 20 s 稳定并截图亮度 ≥ 25 | 通过（luma 119.5–125.9） |
| `mouse_look` | 相对移动鼠标 180 px 并等 8 s，与生成稳定基线像素差 ≥ 10000 | 通过（694301 / 112145 / 692893） |
| `keyboard_input` | QMP 按 `3`（CS 槽位 3 刀），等 10 s，与 W 后截图差 ≥ 10000；最多重试 1 次 | 通过（11373 / 14828 / 11373） |
| `quit_direct_via_f10` | QMP 按 F10，轮询串口 `[GAME] desktop restored` 或截图菜单；若进菜单则鼠标点 Quit→OK | 三次均为 F10 直接正常退出 |
| `desktop_restored` | 串口 `[GAME] desktop restored` | 通过 |
| `desktop_restore_redraw` | 恢复后桌面截图亮度 ≥ 25 且串口有 `PERF`/`desk_tick` | 通过（luma 140.8） |
| `desktop_input_after_restore` | 恢复后 HMP 空格打开启动器，截图相对桌面像素差 ≥ 10000 | 通过（diff=141932） |
| `serial_hygiene` | 串口 `PANIC/#PF/#GP/Host_Error/Server was killed/Could not load model/LLVM ERROR` 全为 0 | 通过（全部 0） |
| `xash_clean_exit` | 串口 `[XASH-SESSION] xash exited rc=0` 与 `[GAME] session return`/退出 rc=0 标记 | 通过 |

## 2. 关键指标（`summary.json`）

| 指标 | run5 | run6 | run7 |
|---|---|---|---|
| `look_diff_pixels` | 694301 | 112145 | 692893 |
| `move_diff_pixels`（W，仅记录） | 945 | 656103 | 940 |
| `keyboard_switch_diff_pixels`（按 3 槽位 HUD 响应） | 11373 | 14828 | 11373 |
| `attack_diff_pixels`（左键，仅记录） | 21727 | 10706 | 21735 |
| 禁用关键字计数 | 全 0 | 全 0 | 全 0 |

## 3. 判定口径中的诚实边界（不要多读）

1. **W 移动不做硬判定**：本地单队 warmup 中 CS 显示 `Scoring will not start until both teams have players`、HUD 计时 0:00，玩家可能被冻结；三次中 run5/run7 W 差约 940 像素，run6 因解冻后真实位移达 656103。故 W 只记录，不把 940 当输入失败、也不拿 run6 当稳定移动验收。
2. **游戏内键盘判定是“槽位 3 武器选择 HUD 响应”**：截图 `run7_06b_keyboard_slot3_try1.png` 左上出现武器槽面板（按键确实进入游戏并触发 HUD）；慢 TCG 下 10 s 内不保证第一人称刀模型已切换完成，所以文档不声称“刀模已显示”。桌面键盘可达性另由 `desktop_input_after_restore` 空格打开启动器独立证明。
3. **攻击只记录像素变化**：`attack_diff_pixels` 约 1–2 万，未做“枪口闪光/弹药 12→11”的强断言，不作为自动开火成功证据；该现象仍以 G2 人工取证和前序会话证据为准。
4. **F10 退出路径**：三次都直接正常退出到桌面（无需鼠标点 Quit/OK）；脚本仍保留菜单 Quit/OK 分支以兼容会弹出菜单的运行。
5. **未覆盖**：KVM/真机性能、1 GB 内存下 OOM、`HEPU_EXEC_MAX_ARGC=16` 静默丢参、`fork_child`/`kbeat` 残留槽清理、Xorg dbus 噪声、独立 3 GB 游戏镜像构建脚本（G0b）均不在本次门禁解决范围。门禁约 7–7.5 分钟一轮，默认 CI 不跑（需要 3.1 GB 含版权资源测试镜像）。

## 4. 脚本与使用

- `tools/gate_xash_desktop.sh`：入口包装，`exec python3 tools/gate_xash_desktop.py "$@"`。
- `tools/gate_xash_desktop.py`：纯标准库 + PIL/numpy（OCR 可选依赖 `tesseract`）；参数 `--img`/`HEPU_XASH_GATE_IMG` 必填，`--workdir` 默认 `/tmp/hepu_xash_gate_run`，默认 `-m 2048 -smp 2`，QEMU 路径默认仓库同级 `.toolchain/pkg/root2`（可用 `QEMU64`/`QEMU_DATADIR` 覆盖）。
- 输出：`summary.json`（`checks`/`metrics`/`notes`/`result`）、`report.txt`、`serial.log` 与各阶段截图；结束时通过 QMP `quit` + 进程回收清理 QEMU。

## 5. 证据清单（`docs/status/evidence-g3-2026-12-22/`）

| 文件 | 内容 |
|---|---|
| `run5_report.txt` / `run5_summary.json` / `run5_serial.log` | 第 1 次通过（最终脚本口径） |
| `run6_report.txt` / `run6_summary.json` / `run6_serial.log` | 第 2 次通过（含解冻后 W 位移 656103） |
| `run7_report.txt` / `run7_summary.json` / `run7_serial.log` | 第 3 次通过（截图取自本轮） |
| `run7_01_desktop_initial.png` | 启动后的 hpdesk 桌面首屏 |
| `run7_02_launcher_cs.png` | 桌面输入 `cs` 启动 CS 1.6 |
| `run7_03_de_dust_select_team.png` | de_dust `SELECT TEAM` |
| `run7_04_spawned_hud_viewmodel.png` | 生成后 HUD/手枪/准星 |
| `run7_06b_keyboard_slot3_try1.png` | 按 3 后左上武器槽 HUD 响应 |
| `run7_07_attack_after_click.png` | 左键后画面（仅记录，不作开火强断言） |
| `run7_11_desktop_restored.png` | F10 正常退出后桌面恢复 |
| `run7_12_launcher_after_restore.png` | 恢复后空格打开启动器（桌面键盘可用） |