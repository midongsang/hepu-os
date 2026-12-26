---
title: "hpdesk 能力迁入 S3d-1：内置应用基础（Tasks/Files/Editor/About）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md
---
# hpdesk 迁入 S3d-1：内置应用基础（2026-12-26）

> 范围：64 位 ring3 唯一桌面 `/bin/udesk64.elf`（`user/apps/desk_shell/desk_shell.c`）及其内置应用 `files_gui`/`editor_gui`/`tasks_gui`/`about_gui`/`settings_gui`，64 位内核任务快照/结束任务 syscall。承接 S3a。不合并 32/64 内核，`hpdesk.c` 保留为基线。

## 1. 内核 ABI

- 新增 `kernel/include/hepu_task.h`、`SYS_TASK_SNAPSHOT=263`、`SYS_TASK_KILL=264`（`SYS_MAX=265`，`syscall_num_check.h` 同步）：快照对任意 ring3 只读（pid/name/exe/cpu/state/内存等，最多 `HEPU_TASK_MAX`）；结束任务仅允许 exe 为 `/bin/tasks_gui.elf` 的进程调用，并保护 `/bin/udesk64.elf` 与自身。
- **S3d-1 修复的两个内核生命周期缺陷**：
  1. `user_return_cleanup()` 在 `kill_requested` 分支 `user_process_release(current_user_proc)` 后仍落入下方正常退出路径再次 release，形成 double-free（页表/内核栈）；改为 `else if` 并清 `g_current_user_proc[cpu]`。
  2. `user_process_kill()` 对“同核非当前”进程直接 `user_process_release`：目标仍被 process64 调度器挂起（被抢占的 Calculator），PCB 仍可再次调度且旧 `g_proc64_user_slot` 指向已复用给 About 的新槽。实测 Tasks 结束后启动 About，About 在 `hui_text_width` 指令中间 RIP(0x4000559F) 触发 `PANIC-00 Divide Error` 或 `PANIC-0E Page Fault`。现统一为非当前目标只登记 `kill_requested`，由目标恢复执行后的下一个用户态 IRQ 截获、经 `user_return_cleanup` 释放（与跨核路径一致）；`desk_shell` 的 `prune_dead_windows()` 在进程真正消失后清理残留窗口/任务栏 chip。
- 键盘：PS/2 F1–F10 映射改为 `0xA0..0xA9`、F11/F12 `0xAA/0xAB`（与 USB HID 一致），修复大写 `@/A/B` 与 `F7/F8` 冲突导致 Editor 输入大写 A 切工作区的问题。

## 2. desk_shell 与内置应用

- **侧栏 8 应用**：Terminal/Files/Tasks/Settings/Notes/Calculator/Editor/About；重复点击单实例聚焦原窗。
- **Files（files_gui）**：`NAME / MODIFIED / SIZE` 日期列；空白右键菜单（NEW FILE / PASTE / REFRESH）；行右键菜单（OPEN / VIEW / OPEN IN EDITOR / COPY / RENAME / DELETE / PROPERTIES）；新建文件输入浮层、复制/粘贴（`name (copy).txt`）、重命名、删除二次确认；只读查看器浮层；属性浮层（类型/大小/mtime/打开方式/权限 R/W/X + APPLY）；修复空画布 PASTE 被 `row<0` 提前 return 拦截的问题。
- **Editor（editor_gui）**：独立 GUI 应用，可经 Files 打开文件（`/data/k2_editor_request` 交接）、编辑/保存、Esc 退出；单实例；已打开脏草稿时从 Files 打开另一文件先保存旧文件再热加载新文件。
- **Tasks（tasks_gui）**：任务列表行选择、END TASK 二次确认浮层（Esc 取消）、udesk64/自身受保护提示、确认后结束 Calculator；刷新改为等待真实消失。
- **About（about_gui）**：660×452 独立窗口，版本/内核/桌面/CPU/厂商/内存/显示/uptime/回退信息，R 刷新，Esc 退出。
- **Settings About**：7 行动态 CPU/内存等实时值；`hui_text_width()` 改为与实际绘制一致的 `with_edge=1` 字宽推进，修复右对齐值截断。
- **工作区快捷键**：F7 下一工作区、F6 上一工作区（与 F5 等新统一码配合）。

## 3. QEMU 验证（1024×768，SMP2，`/tmp/s3d1/s3d1.img`）

| 场景 | 结果 | 证据 |
|---|---|---|
| 默认启动 + 侧栏 8 应用 | 顶栏/侧栏/壁纸正常 | `01-desktop-boot.png`、`02-sidebar-8-apps.png` |
| Files 新建/右键/复制粘贴/重命名/删除 | 全链路 `rc=0`，`s3d1demo (copy).txt`、`renamed.txt`、确认删除 | `03`–`07`、`12`–`16` |
| Editor 打开/编辑/保存/退出 + 热加载 | 保存 28 bytes，退出码正常；大写 AB 不切工作区 | `08`–`10`、`serial-tail.txt` |
| Files VIEWER / PROPERTIES | 只读查看器显示；属性浮层类型/时间/打开方式/权限 | `11`、`17` |
| Tasks 保护/确认/结束 Calculator | udesk 与自身受保护；确认后 `[TASKS-GUI] kill pid=104 rc=0`，`window owner gone ... (pruned)` | `18`–`23` |
| kill 后启动 About（原崩溃路径） | **修复后** `[ABOUT-GUI] start pid=104` + `READY`，截图正常 | `24-about-window.png` |
| Settings About 动态页 | 1023 MB TOTAL / 926 MB AVAILABLE 完整显示 | `25-settings-about.png` |
| F7/F6 工作区切换 | 切到空工作区并切回 | `26`、`27` |
| `gate64.py --mode desktop --smp 2` | PASS | `/tmp/s3d1/gate_desktop.log` |
| `gate64.py --mode shell --smp 2` | PASS | `/tmp/s3d1/gate_shell.log` |
| 引导布局审计 | OK（kernel 1,048,456 / 1,441,792 B，margin 393,336） | `tools/check_boot_layout.py` |

- 证据目录：`docs/status/evidence-hpdesk-shell-s3d1-2026-12-26/`（27 张截图 + `serial-tail.txt`）。展示图：`docs/assets/desktop-s3d1-boot-2026-12-26.png`、`desktop-s3d1-files-row-menu-2026-12-26.png`、`desktop-s3d1-files-properties-2026-12-26.png`、`desktop-s3d1-editor-2026-12-26.png`、`desktop-s3d1-tasks-2026-12-26.png`、`desktop-s3d1-about-2026-12-26.png`。

## 4. 边界与后续

- 本阶段完成 S3d-1 的 Tasks/Files 文件动作+查看器/Editor/About；`OPEN-DESK-FILETIME-01`（ext2 无 birth time）、`OPEN-DESK-TZ-01`（RTC 时区契约）仍开放。
- S3d-2：Device Manager / Disk Manager / Log Viewer；S3d-3（P2）：Terminal 行编辑/历史/滚动对齐；S3b 锁屏/登录/OOBE/CJK/IME；S3c 显示与高级外观；S3e 桌面组件与面板配置。
- 结束任务现为异步：`SYS_TASK_KILL` 返回 0 表示请求已登记，实际释放由目标下一个用户态 IRQ 完成；Tasks 通过快照轮询确认消失，`desk_shell` 随之清理窗口。
