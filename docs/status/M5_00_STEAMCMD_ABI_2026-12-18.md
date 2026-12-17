# M5-00 过渡取证：steamcmd 32 位 ABI 与真实 net64 桥接（2026-12-18）

> 状态：M5-00 仍在进行中，**不算 M5 完成**（口径见 `docs/planning/M5_SCOPE_DECISION.md`）。
> 当前证据：QEMU TCG 2 vCPU / 1GB / `-nic user,model=e1000`，串口日志 `/home/user/hepu-cache/logs/m5_steam_quit66.log`。
> 构建：`make -C kernel/arch/x86_64 -j$(nproc)` 通过；镜像由 `/home/user/hepu-cache/mkimg.sh '/opt/steamcmd/linux32/steamcmd +quit'` 重建。

## 本轮结论

`steamcmd` 已能稳定走到自更新下载阶段：最新 run66 在 20 秒内出现 **10026 条 `Downloading update`**，到达 **4%（1694 / 41429 KB）**，无 `Fatal Error: Steamcmd needs to be online to update`、无内核 PANIC。此前 run42/43/44 也观察到持续下载，但会偶发失败（run41/45/50/60–63）。

本轮把失败链拆到了底部，主要修复如下：

### 1. 两个关键 ABI 语义错误

- **`getcwd` 返回值**（`kernel/arch/x86_64/syscall64_full.c`）：成功时原来返回用户缓冲区指针，Linux 规定返回写入字节数（含 NUL）。32 位 glibc 的 `getcwd(NULL, 0)` 把返回值当路径长度，触发 `realloc(0x645xxxxx)`（约 1.68 GB）→ 巨型 `mmap` 失败 → `CFileWriterThread` 退出 → `Fatal Error`。改为返回 `n + 1` 后巨型映射消失。
- **i386 `statfs64` 输出参数**（`kernel/arch/x86_64/int80_32.c`）：调用约定为 `statfs64(path, sz, buf)`，旧代码把结构体写到 `a2`（0x54，即结构体大小），每次触发 `copy_to_user` EFAULT 且 `a3` 未填写。改为写入 `a3` 后，`Fatal Error` 消失并稳定进入下载。

### 2. 32 位 Linux 兼容层（`int80_32.c` / `uthread64.c` / `user_process.c`）

- `socketcall` 的 `send/recv`（9/10）映射修正到 `sendto/recvfrom`（旧映射到空槽返回 ENOSYS），补充 i386 直连网络 syscall 359–373 与 `sendmsg/recvmsg` 布局转换。
- 修正 i386 `struct stat64` 布局，统一 `fstatat64/stat64/lstat64/fstat64`；`fstat64` 支持 `/dev/urandom` 等字符设备。
- 补齐 `poll`、`prlimit64`、`chdir`、`getcwd`、`mkdir`、`chmod`、`gettid`、`kill`、`waitpid`、`sigprocmask`、`sigaltstack`、`setresuid/gid`、`setuid/gid`。
- `/proc/self/exe`、`/proc/self/cmdline`、每进程 `RLIMIT_NOFILE`（可写并把上限用于 fd 分配）。
- `/dev/urandom`、`/dev/random`、`/dev/srandom` 接入内核 CSPRNG（供 OpenSSL 取熵）。
- i386 pthread：`clone(CLONE_VM)` 创建 32 位兼容线程（继承 compat CS/SS、GS TLS 基址走 `MSR_KERNEL_GS_BASE`、`CLONE_CHILD_CLEARTID`），并实现 `uthread_exit_current32` 的兄弟线程现场切换。

### 3. 真实网络栈桥接（`socket64.c` / `net64_tcp.c` / `net64_udp.c` / `epoll64.c` / `e1000_64.c`）

- `socket64` 的 `AF_INET` TCP/UDP 不再走本地 loopback，改为桥接 `net64` 真实协议栈；保留 AF_UNIX/本地端口 loopback。新增 UDP `bind/connect/sendto/recvfrom` 与 `pending/unbind`。
- TCP：接收缓冲 4KB → 64KB、窗口动态通告、应用读走后立即窗口更新；乱序段回重复 ACK、重复段只回 ACK、缓冲满截断并 ACK；FIN 在缺口补齐后处理；保存最近未确认段并实现真正超时重传；重传次数上限 5 → 12。
- `epoll_wait` / `poll` / `pselect` 循环中主动泵 `net64_poll()` 收包；e1000 RX 环 8 → 128；修正 idle 上下文调用 `process64_yield()` 回不来的问题。
- `socket64` fd 在 1024..2047 内复用，修复长跑后越过 `RLIMIT_NOFILE` 全部 EAGAIN；`ioctl(FIONBIO/FIONREAD)` 支持 socket。
- `sys_sleep`：存在 clone 兄弟线程时直接让出，避免内核 hlt 独占 CPU 饿死线程；idle 上下文不调用 `process64_schedule()`。
- 修复 `process64_up_wait_switch_ex` 切栈后局部变量留在易失寄存器导致的 PANIC（run65 暴露，`slot/cpu` 改为 volatile 后 run66 通过）。

### 4. 调试清理

已移除本轮临时诊断打印：`[TPS]/[TPR]/[RXDATA]/[TCPDBG]/[TCPOOO]/[TCPFULL]/[EPWAIT0]/[EPREADY]/[SECURITY] nr=...`、`int80` 的 `g_i386_dbg_*` 与栈扫描、`[CLONE32]`、`[SLP]/[SLPDBG]/[SC]/[UPW]/[UR]/[UTHREAD32]/[UTSW]/[UT32]` 等；保留原有调试输出如基础 `[MMAP2]`、`[INT80] unhandled`。

## 实测

- `make -C kernel/arch/x86_64 -j$(nproc)`：通过（0 error）。
- run66（20 秒，`snapshot=on`）：
  - `Fatal Error` 0 次、`PANIC` 0 次；
  - `Downloading update` 10026 行，进度到 `[  4%] Downloading update (1694 of 41429 KB)...`；
  - 网络侧仍观察到 `[SECURITY] copy_from_user: invalid user address`（4 次，均未造成退出，待后续排查）。
- 历史对照：run42/43/44 成功进入下载；run41/45/50/60–63 为旧失败样本（run60 起已无巨型 mmap，run65 暴露 wait 切栈 panic）。

## 未完成 / 下一步

1. **持久盘完成 steamcmd 自更新**：当前均用 `snapshot=on` 运行；下一步从最新镜像复制持久盘（如 `m2f1_update.img`）跑完整 41 MB 更新并保留 `/Steam` 文件。
2. **登录与 CS 1.6 资源**：`+login` 账号凭证、`app_update 10`（或确认可用的匿名/过渡口径）；需确认真实 Steam 账号及 CS 1.6 拥有情况。
3. **Xorg/GLX + xash3d 实跑 CS 1.6**：尚未开始。
4. **网络协议补齐**：IPv6 / ICMPv6 / DHCPv6 / SLAAC、raw socket、TCP 完整乱序重组/多段重传等尚未开始。
5. 排查剩余 4 次 `copy_from_user: invalid user address` 的来源，确认是否影响后续登录/asset 下载。