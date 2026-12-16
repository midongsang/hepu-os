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
(gdb) break kernel_main64
(gdb) continue
```

说明与限制：

- 内核是 `build_x86_64/hepu-kernel64.elf`，可直接加载符号；`-s` 等价于 `-gdb tcp::1234`，本仓库需要固定本地地址时优先显式 `-gdb tcp:127.0.0.1:1234`。
- 用户程序是静态 ELF（默认链接基址 `0x50000000`），QEMU 硬件断点用绝对地址：`hbreak *0x50003017`，寄存器查看用 `info registers` / `x/8i $pc`。
- 用户程序的 TCC STABS 由仓库自带工具离线映射，不依赖 gdb 读取 stabs：

```bash
python3 tools/hepu-addr2line.py -f p33_crash_demo 0x50003017
# crash_here
# p33_crash_demo.c:5
```

- 挂 gdbstub 会暂停所有 vCPU，串口取证仍以 `tools/regress/probe_shot.py` 的非暂停运行日志为准。
