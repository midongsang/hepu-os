# P0-3：32 位运行时正式收口（i386 fork/exec 与真实动态程序）

日期：2026-12-17　状态：✅ 已关闭

## 范围

- 关闭 `OPEN-M2-07-01`（i386 fork 子进程首条指令 page fault / exec 返回链长尾）。
- 连续门禁：`forkprobe.elf` / `forkexecprobe.elf` 单次 QEMU 启动内各连续 10 次 PASS，无 PANIC、无 vector=0xD。
- 真实 32 位动态程序冒烟：`udevadm --version`、`udevadm --help`、`systemd-hwdb --version`。

## 前置修复（已有提交）

- `b55e66e` A3：i386 fork/exec/pipe2 兼容路径（ELF32 AT_PHDR/image_origin、fork trampoline iretq CS=0x2B/SS=0x33、i386 GPR/GS/TLS 保存、pipe2(331)/execve(11) argv32、嵌套 exec 内核栈）；
- `7d7f527` P0-1：每槽保存返回上下文 + fork-child exec 槽清理（嵌套 exec 退出 PANIC 修复）；
- `2a348ce` P0-4：envp、阻塞 pipe read、fork fd 引用计数与 wait 状态修复；
- `1ed8fd3` P0-2：`sys_execve_common` 调用者槽已释放时结束 fork 子进程、`waitpid(-1)` any-parent 唤醒。

## 验收结果

### 1) 10 连 fork / forkexec 门禁（单次 QEMU 启动）

`gate1` 脚本（`/bin/dash /xrun_p03_fork_gate.sh`）内循环 10 轮：

- 10/10 轮输出 `[P03-GATE] iter N forkprobe_rc=0 forkexecprobe_rc=0`；
- `FORKPROBE DONE` ×10（每次 `child pid=.. ppid=1`、`parent got .. status=1792`，即退出码 7）；
- `FORKEXEC PASS` ×10（pipe 传 `PIPE-OK`，子进程 exit 42，父 waitpid 状态正确）；
- `EXCEPTION`=0、`PANIC`=0、`vector=0xD`=0、`vector=0x0`=0；
- 末尾 `[P03-GATE] 10x both done`，随后 `cmd returned 100` 正常。

证据：`serial_fork_gate_10x.txt`、`fork_gate_summary.txt`。

### 2) 真实 32 位动态程序（distro i386 ELF）

- `/bin/udevadm --version` → rc=0
- `/bin/udevadm --help` → rc=0
- `/bin/systemd-hwdb --version` → rc=0
- 日志无 `ENOSYS` / `UNMAPPED-LNX` / `unhandled`，无 `EXCEPTION` / `PANIC`，末尾 `[P03-REAL] done` + `cmd returned 100`。

证据：`serial_real32_dynamic_bins.txt`、`real32_summary.txt`。

## 边界

- 真实程序仅覆盖上述三个动态 i386 命令的启动/参数解析路径，不代表 udev 全量硬件操作、PAM 或其他 32 位服务已完成；
- Steam/xash3d 真正引入的 32 位依赖（libstdc++/OpenSSL/GTK2 等）归 A4/A5/A6，遇到新的 32 位 syscall/ioctl 缺口继续按“真实程序触发”补。
