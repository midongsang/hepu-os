# P3-3：最小调试能力（已通过）

> 日期：2026-12-17　｜　结论：P3-3 完成。
> 真实 QEMU 串口证据：`serial_p33_crash_x270.txt`（编译并崩溃）、`serial_p33_compile_x268.txt`（仅编译，用于取回 guest ELF）。
> 工具与夹具：`tools/hepu-addr2line.py`、`tools/probes/p33_crash_demo.c`、`tools/probes/p33_gate.sh`、`tools/probes/p33_compile.sh`。

## 目标与验收

- `hepu-cc -g` 编译保留符号表（TCC STABS `.stab`/`.stabstr` 与 `.symtab`）。
- 提供 `hepu-addr2line.py`，无需完整 gdb，可从 ELF + RIP 映射到函数、源文件:行。
- 故意崩溃后串口记录用户态 RIP，系统保持可用，且该 RIP 可映射回源文件:行。
- 附可选 QEMU gdbstub 流程文档：`docs/guides/QEMU_GDBSTUB.md`。

## 结果（x270，系统内编译并直接 exec 崩溃）

```text
P33-START
P33_BUILD_RC=0
P33-CRASH-START
P33-CRASH-SITE func=crash_here file=p33_crash_demo.c line=4
[EXCEPTION] vector=0xE error=0x7 rip=0x50003017 cs=0x23 ...
[EXCEPTION] user-mode fault handled: process terminated, returning to kernel
[USER64] Returned to kernel from user mode
[UPROC] exec path=/usr/src/p33/p33_crash_demo rc=101
...
[SYSCALL64] Process exited with code 0
```

`x270` 全日志无 `PANIC` / `ENOSYS` / `UNMAPPED`，崩溃后系统继续运行（logd 等正常）。

## 精确映射验证

1. x268 仅运行 `hepu-cc -g p33_crash_demo.c -o p33_crash_demo`（`P33_BUILD_RC=0`）。
2. 从镜像取回 guest 编译产物 `p33_crash_demo`：38,436 字节，静态 ELF，含 `.stab`、`.stabstr`、`.symtab`；sha256 `e438a9b4bc4f47883ac1472dcc0fb46bca3c9e7c926ce434d5c130cce554900c`。
3. 用该 guest ELF 映射 x270 串口 RIP：

```text
$ python3 tools/hepu-addr2line.py -f p33_crash_demo 0x50003017
crash_here
p33_crash_demo.c:5
```

第 5 行正是 `*p = 0x33;` 的故意空指针写，映射精确到行。

## 同时修复的嵌套 exec 崩溃缺陷

`exec` 内建命令直接替换当前 shell（不以 fork 子进程身份）时，`user_process_switch_impl` 曾把调用者自身槽位当陈旧 fork 槽释放，导致新进程崩溃返回后 shell 以兼容层状态丢失的姿态恢复并二次 `#GP` / `PANIC-0D`（x267）。现仅释放 `fork_child` 旧槽；owner 直接 exec 的调用者槽位保留，崩溃返回后系统保持可用（x270）。
