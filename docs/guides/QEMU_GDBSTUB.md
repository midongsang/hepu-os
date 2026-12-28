---
title: QEMU_GDBSTUB
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: guides
source_of_truth: tools/regress/gate64.py、kernel/kernel_main_64.c、user/user.ld
---

# QEMU gdbstub 调试 HepuOS（可选）

需要逐步断点时，可在 `tools/regress/gate64.py` 的 QEMU 参数（`qemu_cmd`）里追加 gdbstub 端口，再启动 QEMU：

```text
-gdb tcp:127.0.0.1:1234
```

另一个终端启动 gdb：

```bash
gdb -q
(gdb) file build_x86_64/hepu-kernel64.elf
(gdb) target remote 127.0.0.1:1234
(gdb) break x86_64_kernel_main
(gdb) continue
```

说明与限制：

- 内核是 `build_x86_64/hepu-kernel64.elf`（`nm` 确认入口符号为 `x86_64_kernel_main`，`kernel/kernel_main_64.c`；**没有** `kernel_main64` 这个符号），可直接加载符号；`-s` 等价于 `-gdb tcp::1234`，本仓库需要固定本地地址时优先显式 `-gdb tcp:127.0.0.1:1234`。
- 用户程序按 ABI 分两区（见 `docs/specs/NATIVE_ABI.md` 与 `compat_gate.c`）：原生程序（`user/user.ld` 默认 `0x40000000`）在 `[0x40000000,0x50000000)`；Linux 兼容静态程序在 `0x50000000`。断点前先 `nm <elf> | grep <symbol>` 或 `readelf -h <elf>` 取真实地址，再用绝对地址：`hbreak *<addr>`；寄存器查看用 `info registers` / `x/8i $pc`。
- 用户程序的 TCC STABS 由仓库自带工具离线映射，不依赖 gdb 读取 stabs：

```bash
python3 tools/hepu-addr2line.py -f <elf 或名字> <地址>
# 输出函数名与 文件:行；地址取自实际崩溃/断点地址
```

- 挂 gdbstub 会暂停所有 vCPU，串口取证仍以 `tools/regress/probe_shot.py` 的非暂停运行日志为准。

> 2026-12-28 源码核对：`build_x86_64/hepu-kernel64.elf` 中有 `x86_64_kernel_main`；`user/user.ld` 链接基址 `0x40000000`；`tools/regress/gate64.py` 用 `QEMU64` 环境变量与 `-serial`，gdbstub 仍按上文手工追加参数。
