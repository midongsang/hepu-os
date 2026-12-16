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

## P0-3：原生 ABI 与 HUG v2 契约（已定稿）

- `docs/specs/NATIVE_ABI.md`：64 位原生 ELF 判定、用户 VA 区间、入口状态、系统调用 ABI、sysroot 布局与当前 G1 `ENV_LINUX_COMPAT` 落地口径。
- `docs/specs/HUG_FORMAT.md` §9：HUG2 头部字段/偏移、manifest、独立 ELF64 段、resources 记录与 zlib、Ed25519 签名范围、HUG0/HUG1/HUG2 双读顺序。

## P0-5：证据目录与门禁脚本（已入库）

- 统一脚本：`tools/regress/run_native_toolchain_gate.sh <img> <log> [shot_sec] [total_sec] [marker]`。
- `tools/regress/probe_shot.py` 支持 `HEPU_SNAPSHOT=off`，用于持久化跨启动门禁；默认仍为 `snapshot=on`。
- x247 用统一脚本在 `snapshot=off` 镜像副本上确认 `PERSIST-EXISTS` + `HELLO-NATIVE-OK`。

## P0-4：envp、阻塞管道与进程回归（已通过）

- `sys_execve` 传递 `envp` 到 Linux 兼容初始栈（含 32/64 位栈构造与 envp 串区偏移修正）。
- 管道 readers/writers 引用计数 + fork fd 表复制/释放 + `read()` 空管道阻塞；普通进程走 `process64_schedule()`，顶层 `/sdlinput_cmd` 走 `process64_up_wait_switch_any_child()`。
- x252 独立 C 探针：`ENVP PASS`、`PIPE_READ n=8 data=PIPEDATA`、`PIPE_EOF n=0`、`PIPE_WAIT st=0x700`、`P0-4 PROBE PASS`。
- x253 `forkexecprobe` 通过；x254 Gate G1 复验通过。
- 详细报告：`P0-4_RUNTIME_PREREQ_REPORT.md`；探针源码：`tools/probes/env_printer.c`、`tools/probes/rtprobe_p04.c`。

## P1-2：TCC / mini-libc syscall 依赖收口（已通过）

- P0-2 trace 无 `ENOSYS` / `[UNMAPPED-LNX]`；P1-1 修复 `waitpid(-1)` 与 `writev`；P0-4 修复 `envp` 与阻塞管道读。
- x255 同一启动内 `hepu-cc` 编译 + 运行 hello 10 轮：`P12_C1..10=0`、`P12_R1..10=0`、`HELLO-NATIVE-OK` ×10，无 PANIC/ENOSYS。
- 详细报告：`P1-2_SYSCALL_CLOSURE_REPORT.md`；原始日志：`serial_p12_repeat_x255.txt`。

## P1-3 / Gate G2：原生 `hbuild` 构建器（已通过）

- 单文件 C 原生构建器：`init/build/run/clean`、`hepu.json` 解析、多文件 C、`-I/-L/-l`、静态库（`hepu-cc -c` + `hepu-cc -ar rcs`）、构建指纹。
- x259 系统内自编译 `hbuild` 后，`hbuild init hello && cd hello && hbuild build && hbuild run` 成功输出 `HELLO-NATIVE-OK`；3 次 clean/build 指纹一致（`11080 / d1a4cfbb6d15febc`）。
- x258 补充验证多文件工程 `MULTI-OK 42` 与静态库链接 `USE-LIB-OK 42`。
- 源码：`tools/hbuild/hbuild.c`；模板：`hug-sdk/examples/hello-cli/`；报告：`P1-3_GATE_G2_REPORT.md`。

## P1-4 / Gate G3：原生 `hug` v2 与安装启动（已通过）

- 单文件 C 工具 `tools/hug/hug.c`：`pack/unpack/info/verify/install`，HUG2 头部/manifest CRC32/独立 ELF64/资源记录/install 到 `/data/apps/<app_id>/`；内置 RFC1951 inflate 兼容读取 HUG1。
- `hbuild pack` 接通 `/usr/bin/hug pack`，生成 HUG2 `build/hello.hug`（manifest_crc32 `e6058db3`）。
- x261：系统内编译 `hug`/`hbuild`，`hbuild init hello → build → pack → hug verify/info/install → /data/apps/com.hepu.hello/bin/hello` 输出 `HELLO-NATIVE-OK`；`hug unpack` 后运行同样通过。
- 旧 HUG0/HUG1 读取回归：`verify/info` 通过，HUG1 `unpack` 还原 manifest 与 payload。
- HUG2 资源区：打包/校验/解包/安装 `res/msg.txt` 全通过（`RES-UNPACK-OK`、`RES-INSTALL-OK`）。
- 报告：`P1-4_GATE_G3_REPORT.md`；日志：`serial_g3_hug_x261.txt`；脚本：`tools/probes/p14_gate.sh`；资源 fixture：`tools/hug/tests/resapp/`。

## P3-1 / Gate G5：TCC 系统内自举（已通过）

- 系统内 bootstrap `hepu-cc` 编译 TCC 0.9.28rc 单源 `tcc.c` 得到 `/tmp/tcc.stage2`（510739 B）；`tcc.stage2 -v` 正常；stage2 独立编译 `stage2_hello.c` 并运行输出 `STAGE2-HELLO-OK`，退出码 0。
- 报告：`P3-1_GATE_G5_REPORT.md`；日志：`serial_g5_tcc_stage2_x264.txt`；脚本：`tools/probes/p31_gate.sh`；源夹具：`tools/probes/p31_stage2_hello.c`。

## 尚未归档的门禁

## P3-2：`hbuild` / `hug` 自编译（已完成）

- x265：`tcc.stage2` 重新编译 `hug 0.2.0` 与 `hbuild 0.1.0` 到 `/usr/bin`；`hbuild init/build/run/pack`、`hug verify/install`、安装启动输出 `HELLO-NATIVE-OK` 全通过。
- 报告：`P3-2_SELFHOST_REPORT.md`；日志：`serial_p32_selfhost_x265.txt`；脚本：`tools/probes/p32_gate.sh`。

## P3-3：最小调试能力（已完成）

- x268 仅编译、x270 编译后直接 exec 崩溃：串口 `[EXCEPTION] vector=0xE ... rip=0x50003017`；guest 编译产物经 `tools/hepu-addr2line.py` 精确映射 `crash_here` / `p33_crash_demo.c:5`；崩溃后系统保持可用，无 PANIC/ENOSYS/UNMAPPED。
- 同步修复 owner 直接 `exec` 被误当作陈旧 fork 槽释放导致的二次 `#GP` / `PANIC-0D`。
- 报告：`P3-3_GATE_REPORT.md`；日志：`serial_p33_compile_x268.txt`、`serial_p33_crash_x270.txt`；脚本：`tools/probes/p33_gate.sh`、`tools/probes/p33_compile.sh`；gdbstub 文档：`docs/guides/QEMU_GDBSTUB.md`。

## 尚未归档的门禁

- P2 的 Gate G4（GUI SDK / hello-gui）尚未完成。

## OPS-1 CI 启动冒烟
- 报告：`OPS-1_CI_SMOKE_REPORT.md`
- 状态：GitHub Actions `49865098477` 通过，`serial.log` artifact 含 `[DESKTOP64] Hepu Desktop started via desk_registry`。
