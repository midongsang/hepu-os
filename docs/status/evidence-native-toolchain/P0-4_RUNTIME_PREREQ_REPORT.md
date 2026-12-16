# P0-4：envp、阻塞管道与 fork/exec/pipe/wait/exit 回归（已通过）

> 日期：2026-12-16　｜　结论：P0-4 完成，P0 / G0 出口门禁关闭。
> 探针源码：`tools/probes/env_printer.c`、`tools/probes/rtprobe_p04.c`。

## 实现

### 1. execve 传递 envp

- `kernel/arch/x86_64/syscall64_full.c`：`sys_execve_common()` 不再丢弃 `envp`，按 32/64 位用户指针逐项复制到内核 `g_exec_envbuf[24][256]` / `g_exec_envp[25]`（`HEPU_EXEC_MAX_ENVC=24`），调用 `hepu_exec_env()`。
- `kernel/arch/x86_64/user_process.c`：新增 `hepu_exec_env(path,argc,argv,envc,envp)`，沿 `uproc_exec_impl → user_process_create_elf` 透传；原 `hepu_exec()` 保留为 `envc=0, envp=NULL` 的薄壳。
- `kernel/arch/x86_64/user_stack64.c`：Linux 兼容初始栈在 argv 之后写 envp 指针与 `NULL`，环境串接在 argv 串区之后；修复 envp 指针未叠加 argv 串区偏移的问题。
- `kernel/arch/x86_64/user_stack32.c`：同样支持调用方 envp；`envc==0` 时保留旧 `HOME=/ PATH=/bin TERM=linux` 兜底。

### 2. 空管道 read 阻塞与 pipe 引用计数

- `kernel/arch/x86_64/syscall64_full.c`
  - 为管道维护 readers/writers 引用计数；`fd` 复制、fork 克隆、关闭、`dup`、fd 表 reset 均增减引用。
  - `sys_read()` 管道分支改为循环：有数据即拷贝返回；无数据且 `writers==0` 返回 0（EOF）；`O_NONBLOCK` 返回 0；否则阻塞等待。
  - 阻塞让出路径：普通 `process64` 槽用户进程调用 `process64_schedule()`；顶层 `/sdlinput_cmd` 进程（current_idx==0）通过 `process64_up_wait_switch_any_child()` 切入同核子进程，子进程退出后沿 up-wait 栈恢复。
- `kernel/arch/x86_64/user_process.c`：fork 子进程退出时 `user_process_fork_release()` 先执行 `syscall_fd_table_reset()`，确保继承的管道写端在子进程退出时真正关闭，唤醒阻塞读者得到 EOF。

## 验收证据

### 独立 C 探针（x252，直接 `/sdlinput_cmd=/bin/rtprobe`）

`tools/probes/rtprobe_p04.c` + `tools/probes/env_printer.c` 静态 musl ELF64 在 HepuOS 内运行，串口输出：

```text
P0-4 PROBE START
ENV_PRINTER_START argc=2 argv1=arg1
ENV_PRINTER PATH=/hepu/bin HEPU_ENV_OK=1 HOME=/root
ENVP PASS
ENVP_WAIT pid=4 ret=4 st=0x0
PIPE_READ n=8 data=PIPEDATA
PIPE_EOF n=0
PIPE_WAIT pid=5 ret=5 st=0x700
P0-4 PROBE PASS
```

验证点：

- 子进程 `execve("/bin/env_printer", argv, envp)` 读到 3 个调用方环境变量（`PATH=/hepu/bin`、`HEPU_ENV_OK=1`、`HOME=/root`）。
- 父进程先调用 `read()` 进入空管道阻塞；同核 fork 写者被调度执行写入 `PIPEDATA`（8 字节）并 `_exit(7)`；父进程随后读出 8 字节，第二次 `read()` 得到 EOF=0。
- `waitpid` 状态为 Linux 编码：exit 0 → `0x0`，exit 7 → `0x700`。
- 管道写端由 fork 子进程继承并持有，证明 fork fd 继承与退出 close 生效。
- 原始日志：`serial_p04_probe_x252.txt`。

### 回归

- `forkexecprobe.elf`（x253）：`FORKEXEC PASS` + `[SELFTEST] cmd returned 100`，无 PANIC / vector=0xD。日志：`serial_forkexecprobe_p04regress_x253.txt`。
- Gate G1（x254，`/bin/dash /bin/tcc_test.sh`）：`FIRST-BOOT-COMPILE` → `COMPILE_RC=0` → `HELLO-NATIVE-OK` → `RUN_RC=0`。日志：`serial_g1_p04regress_x254.txt`。

## 复现

```sh
# 宿主侧仅编译探针并放入 rootfs
/home/user/hepu-cache/musl64/bin/musl-gcc -static -no-pie \
  -Wl,-Ttext-segment=0x40000000 -Wl,-Ttext=0x50000000 \
  tools/probes/env_printer.c /home/user/hepu-cache/toolchain-src/gnu_abi_note.o \
  -o /home/user/hepu-cache/rootsrc/bin/env_printer
/home/user/hepu-cache/musl64/bin/musl-gcc -static -no-pie \
  -Wl,-Ttext-segment=0x40000000 -Wl,-Ttext=0x50000000 \
  tools/probes/rtprobe_p04.c /home/user/hepu-cache/toolchain-src/gnu_abi_note.o \
  -o /home/user/hepu-cache/rootsrc/bin/rtprobe
cd /home/user/hepu-cache
./mkimg.sh "/bin/rtprobe" && ./ink.sh
rm -f /tmp/hepu64-*.sock
timeout 200 ./runx.sh /home/user/hepu-cache/logs/xNNN.log 20 45
grep -aE 'ENVP PASS|PIPE_READ|PIPE_EOF|P0-4 PROBE' logs/xNNN.log.serial.txt
```
