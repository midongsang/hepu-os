# P1-1 / Gate G1：系统内 hepu-cc 编译并运行 hello（已通过）

> 2026-12-16。全部步骤在 HepuOS QEMU 内由系统 `/bin/dash` 串行执行，宿主只提供预先放进 rootfs 的 bootstrap TCC / musl sysroot。

## 门禁结果

系统内执行：

```sh
/usr/bin/hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc
/bin/hello_tcc
```

得到：

- `COMPILE_RC=0`
- 产物 `/bin/hello_tcc`：11080 字节、ELF64 x86_64 ET_EXEC，入口 `0x50002660`
  （`read` 前 32 字节：`7f 45 4c 46 02 01 01 ... 02 00 3e 00`）
- 运行输出 `HELLO-NATIVE-OK`，`RUN_RC=0`
- 无 PANIC、无用户异常

## 本轮定位并修复的两个系统问题

### 1. 64 位 dash `waitpid(-1)` 不返回

- 现象：`/bin/dash /bin/tcc_test.sh` fork/exec 子进程后子进程正常退出，
  但父 dash 停在 `[WAIT] pid=-1 opt=0`，只重复 `[KSVC] beat alive`。
- 根因：`sys_waitpid` 的 `pid <= 0` 分支调用 `process64_schedule()` 循环等待。
  顶层用户进程（`/sdlinput_cmd` 启动的 dash）没有独立的 process64 调度槽，
  直接 `process64_schedule()` 不会保存它的父内核栈；而 fork 子进程退出时
  `process64_fork_exit_to_scheduler()` 的唤醒槽依赖父进程先走
  `process64_up_wait_switch()`。两者不匹配，父进程永久丢失。
- 修复（`kernel/arch/x86_64/syscall64_full.c`）：any-child 分支在仍有
  `spin_child > 0` 时也走 `process64_up_wait_switch(wpid)`，并保留 SMP
  同核迁移兜底；子进程退出由 fork exit wait 槽唤醒父进程返回。

### 2. TCC 输出 ELF 大小为 0

- 现象：`hepu-cc` 打印 `<- /bin/hello_tcc`、退出码 0，但文件存在且 size=0，
  随后 exec 报 `Cannot read file`。
- 根因：`sys_writev()` 的非 socket 路径只做 `copy_from_user` 并把字节数
  计入返回值，没有真正写入 fd（stdout 只直接打印到串口，普通文件/管道
  完全被丢弃）。TCC 用 musl stdio `fwrite` 缓冲、`fclose` 刷新走 `writev`，
  所以返回成功但 ext2 文件保持 0 字节；shell 重定向走 `write` 所以正常。
- 修复（`kernel/arch/x86_64/syscall64_full.c`）：非 socket 的 `sys_writev`
  逐块委托 `sys_write()`，统一处理 fd 表、管道、重定向和 ext2 文件。

## 持久化验证（两次启动）

为避免 `runx.sh` 的 `snapshot=on` 掩盖写盘结果，在镜像副本
`m2persist.img` 上用 `snapshot=off` 连续启动两次：

- 第一次启动（`serial_g1_persist_boot1_x245.txt`）：
  `FIRST-BOOT-COMPILE` → `COMPILE_RC=0` → `HELLO-NATIVE-OK` → `RUN_RC=0`
- 第二次启动（`serial_g1_persist_boot2_x246.txt`）：
  `PERSIST-EXISTS`（不再编译，直接执行上次产出的 `/bin/hello_tcc`）
  → `HELLO-NATIVE-OK` → `RUN_RC=0`

## 原始串口日志

- `serial_g1_compile_run_x244.txt`：同一次启动内编译 + stat/ELF 头 + 运行
  输出 `HELLO-NATIVE-OK`
- `serial_g1_persist_boot1_x245.txt`：snapshot=off 首次启动编译并运行
- `serial_g1_persist_boot2_x246.txt`：snapshot=off 二次启动直接运行持久化产物
