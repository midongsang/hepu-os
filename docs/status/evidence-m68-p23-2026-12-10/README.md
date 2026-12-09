# M68 P2-3 任务管理器证据（2026-12-10）

## 范围

- 进程表行选择：点击整行选中，End Task 只对 PID >= 100 的用户进程启用。
- End Task 二次确认：第一次点击进入 `End Task <name> (PID n) Enter=end Esc=cancel`；Enter 才执行，Esc 取消。
- 用户进程可见性：`process64_snapshot` 只覆盖内核调度线程，任务管理器另合入 `user_process_ui_snapshot()` 的 active ELF 进程。
- 内容区点击派发：任务管理器点击原来被误放在标题栏命中分支内，移到 `top_win` 命中后统一派发。

## 环境

- 镜像：`work/m68_taskmgr.img`（268435456 B，64 位内核在 LBA2000）。
- 启动：QEMU `-m 1024 -smp 2 -vga std -usb -device usb-tablet -display vnc=127.0.0.1:99`。
- 桌面取证入口：`/etc/hepushell/autostart.app` 内容 `9`（Task Manager）；`/etc/hepushell/autostart.cmd` 为空，避免同步 `exec` 阻塞桌面主循环。
- 测试用户进程：`residentd` 的 `/bin/resident.elf`，PID 100。

## 证据

1. `m68_final_row.png`：点击 PID 100 `resident` 行后整行高亮，底部 `Selected PID 100  click End Task`，End Task 按钮变为可用。
2. `m68_final_confirm.png`：点击 End Task 后进入二次确认，底部显示 `End Task resident (PID 100) Enter=end Esc=cancel`。
3. `m68_final_after.png`：Enter 后进程被结束；服务监督重新拉起 residentd（PID 100，内核线程槽变 PID 5），底部保留 `End requested: PID 100`。
4. `serial-excerpt.txt`：含 `[TASKMGR] end pid=100 rc=0`、`[USER64] Cross-CPU kill requested for PID 0x64`、服务 backoff/retry/healthy 行。

## 结论边界

- 已证明：行选择、二次确认、PID 100 用户进程结束、服务监督重启、任务管理器可看到用户进程。
- 未证明：裸机 UEFI 真机、真实鼠标硬件、32 位镜像上的同一交互。
- 本轮不发布版本；`0.68.0` 仍在 M68 剩余项完成后统一收口。
