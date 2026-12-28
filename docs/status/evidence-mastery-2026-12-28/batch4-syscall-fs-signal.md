# 源码掌握续读证据（2026-12-28，第四批：system call 包装、fd/pipe/dup、信号、系统工具与权限闸门）

> 用户指令：“继续读和整理”。本轮只读补读 64 位主线源码并整理掌握档案/开放项，**未改产品源码、未动未提交 drvupd WIP、未重建/未跑 QEMU**。
> 基线 `HEAD = 10da9555`（相对 `b30afa1e` 只多上一轮 docs 提交）；`syscall64_full.c` 通过 `git show HEAD:kernel/arch/x86_64/syscall64_full.c` 隔离 WIP 后逐段读取，`user_process.c`、`fs_rw_sys.c` 同 HEAD。

## 1. 本轮补读范围

- `kernel/arch/x86_64/syscall64_full.c`（HEAD）：`fd` 分配/释放/复制 `:1248-1363`；`sys_newuname` `:2887-2899`；`sys_sigaction`/`sys_sigprocmask` `:3055-3125`；`sys_fcntl` `:3377-3425`；`sys_newfstatat` `:3502-3527`；`sys_pipe_ex` `:3531-3598`；`sys_getppid` `:4612-4619`；`sys_lnx64_statfs/fstatfs/prctl` `:4941-4970`；`syscall_table` 全表 `:6728-6883`；`sys_system_status`/`wrap_display`/`sys_power_action`/`wrap_task_*`/`wrap_auth`/`wrap_event_log`/`wrap_syslog_*`/`wrap_systools`/`wrap_weather_fetch` `:5497-6726`；`syscall64_dispatch` 与 per-CPU handled 机制复用上一轮核对结果。
- `kernel/arch/x86_64/user_process.c`：信号存储字段 `:206-210`、setter/getter `:559-600`、投递 `:775-845`；RLIMIT_NOFILE 读取/保存 `:668-722`。
- 确认既有行为：`sys_openat`/`fs_do_open` 的 dirfd/路径处理、fd 表起始槽 3、`dup` 共享 open file description 与清 CLOEXEC、pipe2 O_NONBLOCK/O_CLOEXEC 落位、`sys_pipe_ex` copy_to_user 失败回滚、syscall 表 154 项（113 语义 + 39 外部 + 2 ENOSYS）。
- 本轮新增开放项：**`OPEN-FS-PIPE-RACE-01`（P2）**、**`OPEN-FS-NOFILE-01`（P3）**、**`OPEN-FS-AT-01`（P3）**、**`OPEN-SIG-FLAGS-01`（P3）**、**`OPEN-HYG-STATIC-01`（P3）**、**`OPEN-HYG-UNAME-01`（P3）**；全部已在 `docs/status/OPEN_BUGS.md` 顶部新增批次登记，并同步路线图/卫生审计 §8/掌握档案 §12。

## 2. 新开放项取证摘要

### 2.1 `OPEN-FS-PIPE-RACE-01`（P2，SMP2 并发 pipe 相撞）

- `syscall64_full.c:3531-3598 sys_pipe_ex()`：`:3539-3543` 扫描 `g_pipes[0..MAX_PIPES)` 找空槽，`:3552-3559` 扫描 `sys_files[3..MAX_FILES)` 找两个空 fd，`:3561-3590` 直接写 `g_pipes[pid]` 与两个 `sys_files` 槽；整个函数无 `spinlock_lock`。
- 同文件锁反证：`g_pipe_lock` 定义在 `:452`，`pipe_ref_locked()` `:460-476`、pipe read `:893-902`、pipe write `:1161-1173`、`syscall_pipe_bytes()` `:1357-1362` 都持 `g_pipe_lock`；`fs_fd_alloc()` 在 `g_fd_lock` 下 `:1251-1281`。
- 可达性：`syscall64_dispatch()` 每个 CPU 独立进入（已读 per-CPU 标志），SMP2 下两核可同时执行 `SYS_PIPE`/`SYS_PIPE2`（无全局 syscall 大锁）。不同进程的 fd 表独立（`sys_files_tbl[slot]`），但 `g_pipes` 全局共享；同进程多线程共享同一 fd 表。
- 后果：同一 `pid` 管道槽被两个调用先后初始化，后者重置 ring/readers/writers；两进程各自 fd 指向同一管道产生串流/跨进程泄漏；同进程两线程可选中同一对 fd 导致槽位覆盖；close/refcount 失配可提前 `used=0` 回收。未在 SMP2 QEMU 实跑复现。

### 2.2 `OPEN-FS-NOFILE-01`（P3，RLIMIT_NOFILE 可被 pipe/dup 绕过）

- `fs_fd_alloc()` `syscall64_full.c:1250-1258` 取 `user_process_nofile_cur()` 并把 `max_i` 夹到限制，open 路径遵守。
- `sys_pipe_ex()` `:3552-3558` 固定从 3 扫到 `MAX_FILES=256`，不看 nofile。
- `fd_dup_to()` `:1313-1349`：`newfd < 0` 查找空号 `:1324-1328` 扫到 `MAX_FILES`；显式 `newfd` 只检查 `<MAX_FILES` `:1315-1316`；`sys_fcntl(F_DUPFD)` `:3407-3409` 直接调用它；`sys_dup` `:1598`、`sys_dup2` `:3044`、`sys_dup3` `:2318` 均经它。
- `user_process.c:701-722`：`user_process_set_nofile_limit` 保存 cur/max（max<=2048），`user_process_nofile_cur` 返回 cur，默认 2048。
- 结果：`prlimit(RLIMIT_NOFILE, cur=4)` 后 pipe2/dup/F_DUPFD 仍可拿到 fd 至 255，仅受 `MAX_FILES` 硬上限；预期 EMFILE 失效。

### 2.3 `OPEN-FS-AT-01`（P3，`sys_newfstatat` 忽略 dirfd）

- `sys_newfstatat()` `syscall64_full.c:3516-3527`：仅当 `flags & 0x1000`（AT_EMPTY_PATH）时 `sys_fstat(dirfd)`；否则调用 `sys_stat(path, statbuf)`。`sys_stat` 对相对路径按当前进程 cwd 解析，完全不需要/不检查 dirfd；`flags` 其他位（AT_SYMLINK_NOFOLLOW 等）也未处理。
- 影响：真实 dirfd + 相对路径的 `fstatat` 命中 cwd 同名项或 ENOENT；对 glibc/第三方 64 位程序是正确性缺陷（无权限越界）。

### 2.4 `OPEN-SIG-FLAGS-01`（P3，`sigaction` 丢 `sa_flags`）

- `struct k_sigaction` 定义 `syscall64_full.c:3057-3062` 含 `sa_flags`（偏移 8）。
- `sys_sigaction()` `:3063-3097` 复制 kact 后只保存 handler/restorer/sa_mask（`:3082-3086`）；回读时 `kold.sa_flags = kold.sa_restorer ? KSA_SA_RESTORER : 0`（`:3092`）。
- `user_process.c:206-210` 仅有 `signal_handlers[32]`、`signal_restorers[32]`、`signal_sa_masks[32]`、`signal_mask`，无 flags；投递 `:775-845` 以 `rdi=sig` 单参进入 handler，无 SA_SIGINFO/SA_RESTART/SA_NODEFER 判别。
- 结果：SA_RESTART/SA_SIGINFO 等用户设置被丢弃且回读值不符；`SYS-04b` 既有 `sig_test` 只覆盖最小 handler/restorer/sa_mask 路径。

### 2.5 `OPEN-HYG-STATIC-01`（P3，syscall 内未加锁 static 共享态）

- `sys_event_log_pull()`：`static event_log_entry_t recs[64]` `syscall64_full.c:6089`，填充 `:6091` 后 copy_to_user `:6099-6101`；任意 ring3 可并发调。
- `wrap_cap_audit()`：`static cap_audit_rec_t recs[64]` `:6271`，copy_to_user `:6274`；任意 ring3 可并发调。
- `wrap_weather_fetch()`：`static uint8_t resp[...]` / `static uint8_t body[...]` `:6705-6706`，覆盖整个 HTTP 拉取（含网络等待）；`weatherd` 若多线程并发会互相覆盖。
- `wrap_syslog_tcp_send()`：`static uint32_t src_seq` `:6157` 无原子/锁，并发调用可复用同源端口。
- 未做 SMP2 并发探针；属于已确认的可重入性缺陷/卫生项。

### 2.6 `OPEN-HYG-UNAME-01`（P3，`sys_newuname` 日志噪声 + 忽略 copy 失败）

- `sys_newuname()` `syscall64_full.c:2887-2899`：先 `vga_puts("[UNAME buf=0x...")`，对 6 个 65 字节字段循环 `copy_to_user`（`:2893-2898`）但不检查返回值，固定 `return 0`；只检查起始地址是否落入 0x40000000..0x80000000，不检查整块 390 字节映射。未映射/跨页时可能部分写入却返回成功。

## 3. 已核实但本轮不新增开放项的行为/简化

- `sys_getppid()` `syscall64_full.c:4612-4619` 固定返回 0，注释明确“简化：返回0（root父进程）”；`sys_lnx64_prctl()` `:4950-4969` 的 PR_GET_NAME 固定写 `"xorg"`、PR_SET_NAME/SET_PDEATHSIG 等为 no-op；`sys_newuname` 固定返回 "Linux/localhost/6.0.0/1/x86_64/*"。这些属于兼容层已注明的简化桩，本轮记入掌握档案边界，不另立开放项。
- `sys_openat`、`sys_fcntl`、`fs_fd_alloc`、`dup` 共享 open file description 与 CLOEXEC 清零、pipe2 flags/起始 fd=3、copy_to_user 失败回滚等已有明确修复注释；syscall table 154 项口径与前轮一致。
- 权限闸门：`SYS_POWER_ACTION` 仅桌面；`SYS_DISPLAY_SET_MODE` 仅桌面 + FB owner + runtime mode 表 + remap 失败回滚；`SYS_TASK_KILL` 仅 `/bin/tasks_gui.elf`；`SYS_AUTH` 的 verify/create/login 仅 `/bin/udesk64.elf`，chpw 限桌面/设置中心；`SYS_SYSTOOLS` 的 mount/umount/fsck 限 systools_gui/settings_gui，LOG_CLEAR 仅 systools_gui；`SYS_WEATHER_FETCH` 仅 `/bin/weatherd.elf` 且 URL 固定；日志快照/设备快照用 kmalloc 后 kfree。

## 4. 本轮边界

- 未重跑 QEMU/OVMF、未重建镜像、未改产品代码/未动 WIP。
- `syscall64_full.c` 仍未逐行核对 socket 选项/epoll/rseq/waitpid/signal 投递细节等辅助分支；`gfx64.c` 渲染/字体/模糊算法、`net64` 其余协议、`desk_shell.c` 11k 行界面细节、32 位内核/旧 hpdesk 栈与真机/发布流水线仍保持未逐行状态（见掌握档案 §9、§12）。