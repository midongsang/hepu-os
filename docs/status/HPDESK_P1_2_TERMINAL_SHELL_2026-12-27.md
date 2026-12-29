---
title: P1-2 Terminal 与 shell 对齐（含 exec 栈层/嵌套退出/CR3 内核修复）
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/k2apps/terminal_gui.c
---

# P1-2：Terminal / `user/shell.c` 对齐

> 范围：`OPEN-DESK-APPS-02` 的 P1 Terminal 子项——常用文件/系统命令、历史、Tab 补全、PgUp/PgDn 回滚、ESC 不再退出、行内光标编辑、终端字体配置与 `edit` 交接 Editor。
> 结论：**主体完成并验证**。终端与 shell 的日常文件/系统命令已迁入；同时修复验证过程中暴露的 3 个内核 bug（嵌套 exec 误判 fork 子进程退出、调度器保存 CR3 未还原、exec 私有内核栈层碰撞）。仍保留明确边界（见 §6），不写成与 hpdesk 完全等价。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `user/shell.c` | 补齐 `help/ls/cd/pwd/cat/head/wc/cp/mv/rename/rm/rmdir/mkdir/touch/sha256sum/edit/echo/pid/time/date/sleep/clear/cls/uname/ver/version/whoami/devmode/lang/mem/net/ps/drv/usb/disk/reg/run/exec/exit/quit/fontdemo`；串口 shell 保持原 `ush$ ` 交互，GUI 终端增加 Option C UI 握手（`0x1E`/`0x1D`）；`lang` 缺失配置输出 `language: en (default)` |
| `user/apps/k2apps/terminal_gui.c` | 完整重写：400 行滚动缓冲、UTF-8 宽度折行、512B 行输入、行内光标/Backspace/Delete/Left/Right/Home/End/插入、50 条历史、命令名与路径/目录 Tab 补全、PgUp/PgDn 回滚、`clear`/`cls`、`cd` 同步、块状光标 + IME 文本光标、本地 banner、`HDESK_KEY_CLOSE(0x9F)` 关闭、`/etc/terminal.conf` 字体配置（精确 `OpenMono Nerd`/`OpenMonoNerd`/`OpenMono` 用 `/fonts/OpenMonoNerd-ASCII.ttf`，否则 UI 字体回退并日志 `face=UI-fallback`） |
| `user/libhepuui/include/hepu/desk.h` | 新增 `HDESK_KEY_CLOSE 0x9F` |
| `user/apps/desk_shell/desk_shell.c` | 新增 `send_close_to_win()`；TERMINAL 窗口标题栏 X / Ctrl+W / 右键关闭 / 退出通知发 `0x9F`，其余应用仍发 `27`，共替换原 4 处调用 |
| `kernel/arch/x86_64/user_process.c` | 新增 `nested_exec_target` 字段及 reset；exec 私有内核栈改为按 user slot 动态 64KB 分层（每 CPU 位图 + `kmalloc`）；`user_process_exec_slot_restore` 恢复 process64 context CR3/page_table；`user_process_release_proc64_slot` 仅释放 fork-child 直退 target 的栈层；移除临时调试打印与重复声明 |
| `kernel/arch/x86_64/syscall64_full.c` | `sys_fork_child_exit_now()` 开头遇到 `user_process_current_is_nested_exec()` 直接返回 0，让内层同步 exec 目标走正常退出返回调用者 |

## 2. 终端与 GUI shell（Option C）

- **UI 握手协议**：`terminal_gui` fork 后立即向 stdin pipe 写 `0x1E`；`shell` 首发 banner/`ush$ ` 后首个 `ush_readline(..., negotiate=1)` 读到首字节 `0x1E` 返回 `-2`，转入 UI 循环并写 `0x1D` ready，之后每执行完一条命令写 `0x1D`。`terminal_gui` 初始 bootstrapping 丢弃所有输出（缓存 512B 供超时/提前退出诊断），收到首个 `0x1D` 后清屏并本地绘制 banner。串口/内核 shell 没有 magic，首字节按原普通行输入继续；该协议不改既有串口 shell 门禁检查（`date` 保留 UTC、`time` 保留 `Time:`、`pid` 含 `PID:`、`hello`/`exit` 输出保持兼容）。
- **命令**：`help`、`ls [dir]`、`cd [dir]`、`pwd`、`cat`、`head [-n N]`、`wc`、`cp`、`mv`/`rename`、`rm`、`rmdir`、`mkdir`、`touch`、`sha256sum`、`edit F`、`echo`、`pid`、`time`、`date`、`sleep`、`clear`/`cls`、`uname`、`ver`/`version`、`whoami`、`devmode`、`lang`、`mem`、`net`、`ps`、`drv`/`usb`、`disk`、`reg [get KEY]`、`run`/`exec`、`exit`/`quit`、`fontdemo`；未知命令回退 `/bin/<cmd>.elf`。
- **编辑/历史/滚动**：UTF-8 行内光标、Backspace/Delete/Left/Right/Home/End、插入、50 条历史、命令名与路径 Tab 补全、PgUp/PgDn 回滚；`clear`/`cls` 清屏；ESC 不再退出终端。
- **退出路径**：TERMINAL 标题栏 X / Ctrl+W / 右键关闭 / 退出通知由 `desk_shell` 发 `0x9F`，`terminal_gui` 退出并清理 shell 子进程；关闭窗口后 F12 可重新打开新实例。
- **`edit` 交接**：`shell edit F` 写 `/data/k2_editor_request` 后同步 `SYS_EXECVE /bin/editor_gui.elf`，阻塞 shell 直到 Editor 关闭；ESC 保存关闭后 shell 返回并显示 `edit: Editor closed`。这是同步打开 Editor，不是 hpdesk 终端内逐行编辑。

## 3. 内核修复 1：嵌套 exec 误判 fork 子进程退出

**现象**：GUI 终端执行 `run /bin/hello.elf` 完成后，终端误报 shell 退出，shell 调用帧不再返回。
**根因**：GUI 终端 fork 出的 shell 在 process64 槽上遗留 terminal_gui 的 fork 快照；shell 通过同步 `SYS_EXECVE` 运行 hello 时，hello 退出被 `sys_fork_child_exit_now()` 当成 shell 这个 fork 子进程退出。
**修复**：`user_process_t` 新增 `nested_exec_target`；`uproc_exec_impl` 按调用者是否为 `fork_child` 设置：调用者非 fork_child（如已 exec 过的 shell run 外部程序）的同步目标标记为 1，fork_child 自身 exec 的目标保持 0；新增 `user_process_current_is_nested_exec()`；`sys_fork_child_exit_now()` 开头对嵌套目标直接返回 0，走正常 `user_exit_to_kernel` 返回调用者。
**验证**：`run /bin/hello.elf` 输出完成后回到 `ush$`，随后 `echo back-ok` 正常输出并停在提示符（21-run-hello-back.png）。

## 4. 内核修复 2：调度器保存的 CR3 未还原

**现象**：嵌套 exec 的 hello 退出后，shell 下一次阻塞在 pipe read 被调度器切回时，加载了已释放的 hello 页表并触发 `#PF`（`[EXCEPTION] vector=0xE ... cr3=0x6CAD000`，shell RIP `0x400043C3`）。
**根因**：`user_process_switch_impl` 把 process64 槽的 `context.cr3/page_table` 改成内层 hello 页表；hello 退出后 `sys_execve_common` 只恢复 user slot 映射，未恢复 process64 context。
**修复**：`user_process_exec_slot_restore(old_slot, pidx)` 恢复槽映射后，调用 `process64_set_context_cr3(process64_get_current_pid(), user_procs[old_slot].page_table)` 与 `process64_set_page_table(...)`。
**验证**：`run /bin/hello.elf` 返回后 `echo back-ok` 正常，未再出现 #PF（21-run-hello-back.png）。

## 5. 内核修复 3：exec 私有内核栈层碰撞

**现象**：`edit /data/tag2.txt` 打开 Editor 期间，desk_shell/logd 在同一 CPU 上 fork+exec `/bin/logd.elf` 时 shell 被误杀：串口出现 `[EXECVE] caller slot released (exec target aborted), finishing fork child` 与 `[SYSCALL64] fork-child exit pidx=8 code=136`。Editor 保存退出后，执行流返回到被覆盖的 logd exec 调用帧。
**根因**：`uproc_exec_stack[16][UPROC_EXEC_STACK_DEPTH=4][65536]` 静态 4 层 + 每核 `uproc_exec_depth` 递增计数；常驻 fork-child exec 进程（desk_shell/weatherd/terminal_gui/shell 等）的 exec 调用不返回，层永不释放；当实际嵌套深度 ≥4 时 clamp 到最后一层，shell 的 `edit` exec 与 logd 的 fork-child exec 共用同一层 64KB 私有内核栈。logd 启动复制当前内核栈时整块覆盖了 shell 停在层栈上的 `sys_execve_common` 返回帧（old_slot/old_pidx）。
**修复**：
- `UPROC_EXEC_STACK_DEPTH=MAX_USER_PROCS(24)`，每 CPU 位图 `uproc_exec_stack_mask` + 锁内按需 `kmalloc(64KB)`，不再静态占 4MB BSS（最终内核 BSS 44,416,352 B，较修复前减少约 4.0MB）。
- `user_process_t` 新增 `exec_stack_layer` / `exec_stack_cpu`，`user_process_signal_reset`/`user_process_fork_release`/`release_proc64_slot` 清理。
- `uproc_exec_impl` 建新槽后申请层；失败走 `user_process_release(new_slot)` 返回 -1；`user_process_switch(pid)` 返回后按实际 CPU 释放。
- `user_process_release_proc64_slot` 只对不会再返回的 fork-child 直退 target 释放层；嵌套同步 exec 目标退出后会回到 `uproc_exec_impl`，由其统一释放，避免双重释放。
- 删除临时 `[EXEC-RESTORE]` 调试日志与重复前向声明。

**验证**：最终镜像中执行 `edit /data/tag2.txt`，在 Editor 打开约 8–9 秒跨越同核 logd fork+exec 周期，输入 `persist-edit` 后 ESC 保存关闭；Editor 日志 `saved ... bytes=12`、`EXIT ticks=713`，shell 返回显示 `edit: Editor closed`，随后 `cat /data/tag2.txt` 输出 `persist-edit`，提示符与块光标恢复（22-edit-race-saved.png、23-cat-tag2.png）；串口无 EXCEPTION/PANIC/STACK SMASH。关闭终端标题栏 X 后窗口关闭、`TERM-GUI EXIT ticks=1479`、shell 子进程 `fork-child exit pidx=8 code=0`，F12 重新打开正常（24-term-closed.png、25-term-reopen.png）。

## 6. 验证与证据

构建：本片 `make -C user -j4`（用户态改动期）、`make -C kernel/arch/x86_64 -j4`（最终内核修复后，无新增 warning）、`bash tools/make_single_img64.sh` 成功。早期交互截图（证据 01–20）来自最终内核修复前的同一套用户态构建；最终内核修复后重建镜像并复跑关键路径与双门禁。

| 场景 | 结果 | 证据 |
|---|---|---|
| 终端启动/握手/banner/块光标 | READY，banner 与 `ush$ ` 正常 | [01](evidence-hpdesk-p1-2-2026-12-27/01-terminal-banner.png) |
| `help` / `ls` / ESC 不退 | 命令输出完整，ESC 后仍在终端 | [02](evidence-hpdesk-p1-2-2026-12-27/02-help.png)、[03](evidence-hpdesk-p1-2-2026-12-27/03-ls-root.png)、[04](evidence-hpdesk-p1-2-2026-12-27/04-esc-not-exit.png) |
| 命令 Tab 补全 / echo 执行 | `ech+Tab` 补全 `echo`，`echo tab-ok` 输出 `tab-ok` | [05](evidence-hpdesk-p1-2-2026-12-27/05-tab-command.png)、[06](evidence-hpdesk-p1-2-2026-12-27/06-echo-tab.png) |
| 路径 Tab 补全 / UTF-8 | `/etc/` 补全到 `terminal.conf`，`cat` 中文显示 | [07](evidence-hpdesk-p1-2-2026-12-27/07-tab-path-etc.png)、[08](evidence-hpdesk-p1-2-2026-12-27/08-tab-path-terminal-conf.png)、[09](evidence-hpdesk-p1-2-2026-12-27/09-cat-utf8.png) |
| 历史 / 行内编辑 | Up 回填历史；Left/Delete/插入得到 `pwd` 并执行 | [10](evidence-hpdesk-p1-2-2026-12-27/10-history-up.png)、[11](evidence-hpdesk-p1-2-2026-12-27/11-inline-edit-pwd.png)、[12](evidence-hpdesk-p1-2-2026-12-27/12-inline-pwd-exec.png) |
| `cd` / `pwd` | `cd data` 后 `pwd` 输出 `/data` | [13](evidence-hpdesk-p1-2-2026-12-27/13-cd-data-pwd.png) |
| 文件操作 | `cp/head/wc/sha256sum/mv/rm/mkdir/rmdir/touch/ls` 输出符合预期 | [14](evidence-hpdesk-p1-2-2026-12-27/14-file-ops.png)、[15](evidence-hpdesk-p1-2-2026-12-27/15-mv-ls-data.png)、[16](evidence-hpdesk-p1-2-2026-12-27/16-rm-mkdir-ls.png) |
| 系统信息命令 | `mem/net/ps` 与 `drv/usb/disk/reg` 输出 | [17](evidence-hpdesk-p1-2-2026-12-27/17-sysinfo-1.png)、[18](evidence-hpdesk-p1-2-2026-12-27/18-sysinfo-2.png) |
| PgUp/PgDn 回滚 | 两屏回滚看到 `ver/whoami/devmode/lang/mem`，PgDn 回底 | [19](evidence-hpdesk-p1-2-2026-12-27/19-pgup-scrollback.png)、[20](evidence-hpdesk-p1-2-2026-12-27/20-pgdn-bottom.png) |
| 嵌套 `run /bin/hello.elf` + `echo back-ok` | 返回提示符，后续命令正常 | [21](evidence-hpdesk-p1-2-2026-12-27/21-run-hello-back.png) |
| `edit` 跨越同核 logd exec（最终镜像） | 保存 `bytes=12`，返回 `edit: Editor closed`，`cat` 输出 `persist-edit` | [22](evidence-hpdesk-p1-2-2026-12-27/22-edit-race-saved.png)、[23](evidence-hpdesk-p1-2-2026-12-27/23-cat-tag2.png)、[串口](evidence-hpdesk-p1-2-2026-12-27/serial-final-run.txt) |
| 标题栏 X 关闭 / F12 重开（最终镜像） | `title close clicked win=1` → `TERM-GUI EXIT` → shell 子进程 exit 0；重开 READY | [24](evidence-hpdesk-p1-2-2026-12-27/24-term-closed.png)、[25](evidence-hpdesk-p1-2-2026-12-27/25-term-reopen.png)、[串口](evidence-hpdesk-p1-2-2026-12-27/serial-final-run.txt) |
| 字体回退（最终镜像） | `/etc/terminal.conf` 设 `DejaVu Sans` → 串口 `font-family=DejaVu Sans face=UI-fallback`，`echo fallback-ok` 输出正常 | [26](evidence-hpdesk-p1-2-2026-12-27/26-terminal-fallback.png)、[串口](evidence-hpdesk-p1-2-2026-12-27/serial-fallback.txt) |
| `gate64.py --mode shell --smp 2` | PASS | [gate64-shell-smp2.txt](evidence-hpdesk-p1-2-2026-12-27/gate64-shell-smp2.txt)、[串口](evidence-hpdesk-p1-2-2026-12-27/gate64-shell-serial.txt) |
| `gate64.py --mode desktop --smp 2` | PASS | [gate64-desktop-smp2.txt](evidence-hpdesk-p1-2-2026-12-27/gate64-desktop-smp2.txt)、[串口](evidence-hpdesk-p1-2-2026-12-27/gate64-desktop-serial.txt) |

展示图（`docs/assets/`）：[终端 ls 输出](../assets/desktop-p1-2-terminal-ls-2026-12-27.png)、[edit 跨越 logd 后保存返回](../assets/desktop-p1-2-terminal-edit-2026-12-27.png)、[字体 UI 回退](../assets/desktop-p1-2-terminal-fallback-2026-12-27.png)。

## 7. 边界与残留（不写成与 hpdesk 完全等价）

- **ring3 shell 权限边界**：不能调用 `SYS_AUTH` 的 `devmode` toggle/系统语言设置、`SYS_SYSTOOLS` 的 `FSCK/USB_MOUNT/USB_UMOUNT/LOG_CLEAR`；当前用只读快照 + `desktop-only` 提示，未伪装成功。
- **`fontdemo`**：仅提示 `GUI-only`，未迁 hpdesk 的 GUI demo。
- **`edit` 交接**：同步阻塞式打开独立 Editor，不是 hpdesk 终端内逐行编辑器；已实现保存/返回与日志。
- **`reg set`**：只读提示，无注册表写入口。
- **Ctrl+U 清行**：HMP 测试下未确认，不作通过条件。
- **`hepu_exec_env` 返回码口径（已关闭，2026-12-29）**：原 `s_uproc_last_pid[cpu]` 静态槽会被同核其他嵌套 exec 覆盖（例如 logd 打印 rc=103）；后续 `7d7f5273` 已改为返回本次调用帧局部 `pid`，本轮删除残留静态槽/过时注释并完成 SMP2 嵌套 exec 门禁验证，见 `docs/status/evidence-fix-execrc-2026-12-29/README.md`；`OPEN-EXEC-RC-01` 关闭。
- **终端字体**：只有精确 `OpenMono Nerd`/`OpenMonoNerd`/`OpenMono` 加载 Nerd ASCII 等宽字体，其余配置回退 UI 字体（比例字体，字符对齐不如等宽，属明确回退行为）。

## 8. 下一步

按 [差距清单 §6.5](../planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md) 与 [ROADMAP](../planning/ROADMAP.md)：**P1-3 Files 基础增强 + Notes/Calculator**（Files 排序/过滤/多选/网格+PNG 缩略图/进度取消；Notes 光标/滚动/Ctrl+S/清空/4096B 与旧 `/notes.txt` 兼容；Calculator 5×4 键、小数/退格/正负号）。P2 再收尾 Files 多标签/树形/快捷目录/递归搜索/拖拽/JPEG、Tasks 曲线/Devices/规格行、终端细节与 `OPEN-EXEC-RC-01`。
