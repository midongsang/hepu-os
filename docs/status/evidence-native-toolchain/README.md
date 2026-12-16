# 原生工具链证据目录

> 2026-12-16 建立。本目录归档原生工具链（TinyCC 路线）各门禁的真实 QEMU 串口证据。
> 口径：宿主只用于生成 bootstrap 工具；G1–G5 必须在 HepuOS 内运行，不接受宿主代跑。

## P0-1：嵌套 exec 返回现场修复（已通过）

### 现象（修复前 x217）

`forkexecprobe.elf` 打印 `FORKEXEC PASS` 后，主探针退出时触发 `PANIC-0D`，
`rip=0xDEADBEEFCAFEBABE`，缺少 `[SELFTEST] cmd returned ...`。

### 根因

1. 每个 CPU 只有一份 `g_user_saved_rsp / g_user_saved_cr3 / g_user_in_user_mode`。
   外层探针在栈 S0 保存返回现场后，fork 子进程执行 `exec` 创建新用户槽并做内层
   `user_process_switch`，把同核的 `g_user_saved_rsp` 覆盖为 S1；子进程以
   `_exit(42)` 从 fork-child 路径直退调度器，内层 `sys_execve` 返回恢复永远不执行；
   父探针随后退出时沿 S1 恢复外层栈，栈保护值 `0xDEADBEEFCAFEBABE` 被当成返回地址。
2. 新 exec 用户槽（pid=102）绑定到 fork 子进程的 process64 槽后，原按
   `pid=4 && fork_child=1` 查找的 `user_process_fork_release()` 找不到它，
   槽位与 fork 退出栈层长期泄漏；`s_uproc_last_pid` 也被内层 exec 覆盖，
   导致外层 `uproc_exec` 返回 102 而不是自身 pid 100。

### 修复

- `kernel/arch/x86_64/user_process.c`
  - `user_process_t` 增加 `saved_rsp / saved_cr3 / in_user_mode`，按用户槽位保存
    内核返回现场；`user_process_current_saved_* / restore_return_ctx / switch_impl /
    user_return_cleanup / user_exit_to_kernel` 优先使用当前槽位，保留每 CPU 镜像作兜底。
  - `uproc_exec_impl` 返回本次调用的局部 `pid`，不再读取会被嵌套 exec 覆盖的
    `s_uproc_last_pid`。
  - 新增 `user_process_release_proc64_slot()`：fork-child 退出按 process64 槽位释放
    当前绑定的用户槽（支持 exec 后 pid 变化），并归还被占用的 `exec_stack` 层。
  - `exec_level_active / exec_level_cpu` 标记用户槽由 `uproc_exec_impl` 占用一层，
    仅 fork-child 直退时归还，正常进程仍由原调用帧自行递减。
- `kernel/arch/x86_64/process64_full.c`
  - `process64_fork_exit_to_scheduler()` 在销毁子进程调度槽前调用
    `user_process_release_proc64_slot(idx)`。

### 回归结果

最终内核连续 10 次启动（x221–x230）全部满足：

- `FORKEXEC PASS` 出现 1 次
- `[SELFTEST] cmd returned 100` 出现且返回值为 100
- 无 `PANIC`、无 `vector=0xD`、无 `rip=0xDEADBEEFCAFEBABE`
- 随后 residentd 正常启动，槽位 0/1 复用正常

明细见 `runs.tsv`，原始串口日志见 `serial_forkexecprobe_x221.txt` … `x230.txt`。

### 复现

```sh
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -C kernel/arch/x86_64 -j4
cd /home/user/hepu-cache
./ink.sh                      # 将新内核替换进 m2f1.img
./mkimg.sh "/bin/forkexecprobe.elf"   # 如 rootfs 镜像已失效时重建
rm -f /tmp/hepu64-*.sock
./runx.sh /home/user/hepu-cache/logs/xNNN.log 25 40
grep -aE 'FORKEXEC PASS|cmd returned|vector=0xD|PANIC' \
  /home/user/hepu-cache/logs/xNNN.log.serial.txt
```

## P0-2：TCC bootstrap 启动摸底（已通过）

- `tcc -v` 输出 `0.9.28rc`（x232）
- `tcc -vv -static -Wl,-Ttext=0x40000000 -o /bin/hello_tcc /bin/hello_tcc.c`
  完成 crt/头文件/libc.a/libtcc1.a 读取并写出产物（x235）
- `tcc -run /bin/hello_tcc.c` 在系统内编译执行并打印 `HELLO-NATIVE-OK`（x236）
- 详细报告：`P0-2_TCC_BOOTSTRAP_REPORT.md`

## P1-1：系统内 hepu-cc 编译 hello（Gate G1，已通过）

- 修复 `waitpid(-1)` 的 any-child 等待路径：顶层 dash 必须走 `process64_up_wait_switch()`，不能直接 `process64_schedule()`。
- 修复 `sys_writev()` 非 socket 路径未真正写 fd 的问题（TCC/musl stdio `fclose` 缓冲刷新走 writev，导致输出 ELF 为 0 字节）。
- 系统内 `hepu-cc /bin/hello_tcc.c -o /bin/hello_tcc` 成功产出 11080 字节 ELF64 并运行输出 `HELLO-NATIVE-OK`（x244）。
- snapshot=off 两次启动：首次编译运行成功（x245），二次启动直接运行持久化 `/bin/hello_tcc` 输出 `HELLO-NATIVE-OK`（x246）。
- 详细报告：`P1-1_GATE_G1_REPORT.md`；原始串口日志：`serial_g1_compile_run_x244.txt`、`serial_g1_persist_boot1_x245.txt`、`serial_g1_persist_boot2_x246.txt`。

## 尚未归档的门禁

- P0-3 `NATIVE_ABI.md` 与 `.hug` v2 字段定稿
- P0-4 envp / 阻塞管道 / 进程回归探针
- P0-5 工具链证据目录与重复启动门禁脚本入库
