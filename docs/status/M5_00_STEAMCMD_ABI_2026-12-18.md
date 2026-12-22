---
title: "M5-00 过渡取证：steamcmd 32 位 ABI 与真实 net64 桥接（2026-12-18）"
status: frozen
updated: 2026-12-18
owner: status
---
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

## 续轮：长跑崩溃根因与 ABI 补齐

run66 之后把 `steamcmd` 从“能进下载”推进到“长时间下载不崩溃”，又暴露并修掉两条更底层的根因：

### 1. `manifest` 验签偶发失败：中断返回覆盖 XMM 现场

- 现象：同一镜像多次启动，Ed25519 manifest 验签偶发 `Failed to verify manifest` / `Fatal Error`。
- 根因：`irq_handler_64` 在中断返回前无条件执行 `fxrstor`，而中断期间可能已由 timer tick 切换到别的用户线程/进程；旧线程保存的 XMM 现场被恢复到新线程，破坏 SSE2 Ed25519 计算。
- 修复：
  - `lib64.c` 增加 `g_irq_ctx_switch_gen` / `irq_ctx_switch_note()` / `irq_ctx_switch_gen_snapshot()`，仅当本次中断没发生上下文切换时才恢复 XMM；用户异常日志增加 `EXCINFO vec/err/rip/cr2/cr3` 便于定位。
  - `entry_64.S` 在 `context_switch_64` 保存/恢复 `MSR_KERNEL_GS_BASE`（context 偏移 728）；`process64_full.c` 增加 `kernel_gsbase` 字段与 5 处切换前 `irq_ctx_switch_note()`。
  - `uthread64.c` 为每线程增加 512 字节 `fx_area` 与 `ut_fx_init/save/restore`，timer tick 切线程后调用 `irq_ctx_switch_note()`。
- 结果：25 秒冒烟连续 4/4 通过 `manifest` 校验并进入下载（`logs/m5_fpu1..4.log`）。

### 2. 长跑空指针崩溃：缺少 i386 `tgkill(270)`

- 现象：`m5_update1.log`（180 秒）下载到 14%（6030 KB）后以 `vector=0xE` 异常终止；`m5_update2/3.log` 的 `EXCINFO` 定位到 `rip=0x50135704 cr2=0x34`，即 `steamcmd` 的 `CVProfile` 节点释放函数 `[esi+0x34]`，`esi=0`。
- 根因链：
  - `CVProfile::Term()`（`0x138130`）会释放根节点并把 `[profile+0x10]` 置 0；
  - vprof 清理函数（`0x139400` 附近）通过 `0x132740` 检查线程存活：先 `getpid()` 再 `syscall 0x10E`（i386 `tgkill(pid, tid, 0)`），用返回 0 判断存活；
  - `int80_32.c` 未实现 270，返回 `-ENOSYS` 且打印 `[INT80] unhandled i386 syscall 0x10E`，清理逻辑把所有存活线程判死并 `CVProfile::Term()`，而 `CWorkThread::Run()`（返回点 `0x500ED01F`）仍在使用该 profile → 空指针崩溃。
- 修复：
  - `uthread64.c` 新增 `uthread_tid_exists_in_owner(owner, tid)`。
  - `syscall64_full.c` 重写 `sys_tgkill(tgid, tid, sig)`：参数非法 `-EINVAL`；`tgid==self` 时按当前 owner 的 uthread 表判断 tid 是否存在，不存在 `-ESRCH`；**`sig==0` 只做存在性检查返回 0，不再误杀进程**；`sig 9/15` 仍终止进程，其余信号暂返回 0；子进程分支同样处理 `sig==0`。
  - `int80_32.c` 增加 `case 270` 转发 `SYS_LNX64_TGKILL`，并增加 `case 158`（i386 `sched_yield`）。
- 结果：`m5_update6.log` 持久盘连续 300 秒无 `EXCINFO`、无 `terminated by exception`、无 `Fatal Error`；`/opt/steamcmd/package` 中 `steamcmd_linux.zip...` 已完整 6,114,450 字节，`steamcmd_bins_linux.zip...` 到 14,782,464 / 25,291,215 字节，`steamcmd_public_all.zip...` 60,349 字节，下载仍在推进但未在 300 秒内完成。

### 3. 性能与日志清理

- `e1000_64.c` 删除每个发送包串口打印 8 字节 hex（旧日志 13,000+ 行）。
- `int80_32.c` 清理临时 `g_i386_trace` / `[IT]` 打印、128 项 ring 与 clone/fork dump，恢复 24 项 ring。
- `lib64.c` 用户异常 `ret-stack` 从 40 项恢复为 8 项。
- `sched_yield(158)` 不能简单转发到 `process64_yield`：实测（`logs/m5_update7.log`）内核态切换整个进程会让应用停在 `Downloading update (0 of 41429 KB)`，串口只剩 `[KSVC] beat alive`；现改为直接返回 0 让 PIT tick 轮转 uthread，避免死锁。正确做法仍是后续实现“按 uthread 让出时间片”。

### 4. 清理后的复测

- `logs/m5_update8_smoke.log`（90 秒，`snapshot=on`，当前内核）：无 `EXCINFO`、无 `Fatal Error`、无 PANIC；`Downloading update` 最高 **30728 / 41429 KB（74%）**；剩余未实现 i386 syscall 只有 `0x1B3`（clone3，4 次，返回 ENOSYS 后 glibc 回退）与 `0xF2`（sched_getaffinity，1 次）。
- `logs/m5_update9.log`（180 秒，持久盘 `m5_update9.img`）：同样无异常终止，进度最高 30728 KB；`/Steam/logs/bootstrap_log.txt` 最后一条也是 30728 KB，之后控制台持续打印同一进度值。
- 超时强杀 QEMU 后从 `m5_update9.img` 读到的 `/opt/steamcmd/package`：`steamcmd_linux.zip...` 6,114,450 字节（完整）、`steamcmd_bins_linux.zip...` 4,153,344 字节、`steamcmd_public_all.zip...` 60,349 字节；比此前 300 秒 `m5_update6.img` 的 14,782,464 字节更少，说明强杀丢失了未刷盘的 ext2 写缓存，且 74% 之后可能再次停在网络/进度刷新上。**不能算自更新完成。**

### 4. 现阶段的真实瓶颈

- `m5_update5.log` + `/tmp/m5u5.pcap`：TCP 仍在传输，客户端端口 40003 从 `media.steampowered.com` 完整拉完 `GET /client/steam_cmd_linux` 的 6,176,704 字节；端口 40006 拉 `steamcmd_bins_linux.zip.vz...`（`content-length: 25291215`）35 秒收 3,245,058 字节，但客户端通告窗口经常只有 0–160 字节（约 150–200 KB/s）。
- `steamcmd` 主线程在等待下载期间高频调用 `sched_yield` / `futex` 并反复打印 `Downloading update (6030 of ...)`；`hepu_futex_wait` 目前只设置进程级 `blocked`，不能只阻塞单条 uthread，因此主线程忙等会与下载线程争 CPU/串口。这是自更新速度慢的主因候选。

## 未完成 / 下一步

1. **持久盘完成 steamcmd 自更新**：清理后 90 秒已到 74%（30728 / 41429 KB），但 180 秒仍在 74% 且超时强杀后盘上只有 4.15 MB bins 包。下一步带 pcap 抓 74% 之后卡在哪条连接，并让 QEMU 正常退出/刷盘后确认 `linux32/steamcmd` 真正替换。
2. **登录与 CS 1.6 资源**：`+login` 账号凭证、`app_update 10`（或确认可用的匿名/过渡口径）；需确认真实 Steam 账号及 CS 1.6 拥有情况。
3. **Xorg/GLX + xash3d 实跑 CS 1.6**：尚未开始。
4. **网络协议补齐**：IPv6 / ICMPv6 / DHCPv6 / SLAAC、raw socket、TCP 完整乱序重组/多段重传等尚未开始。
5. 排查剩余 4 次 `copy_from_user: invalid user address` 的来源，确认是否影响后续登录/asset 下载。

## 续轮：自更新安装完成 + 新 steamcmd 启动进入 Steam Console Client（2026-12-19/20）

> 口径不变：以下仍是 steamcmd 过渡取证，**不算 M5 正式完成**；所有验证都在 QEMU TCG 2 vCPU / 1GB / e1000 user net 的测试镜像里完成。

### 1. 环境层根因（仅当前沙箱 harness，不进发布 rootfs）

- 早期 `http error 0` 不是内核 TLS/TCP 缺陷：沙箱出网 HTTPS 被透明代理 MITM，代理根为自签 `CN=volcengine alb-outbound-gateway CA`；guest 原 `/etc/ssl/certs/ca-certificates.crt` 不含该根，Valve 客户端在发完 TLS Finished 后因证书校验失败不发 HTTP，超时后报 `http error 0`。用自写 TLS1.3 测试服务器做过受信 CA（HTTP 200）/不受信 CA（74B Finished 后静默）对照。
- 测试镜像 `img65full.img` 的 rootfs 临时追加了该环境代理根 CA，**只是沙箱测试 harness，不能进入发布 rootfs**。
- 测试镜像中的 `steamcmd_bins_steamrt64.zip.vz`（29,657,367B，sha1 `55821c96979b3f4509fdab0e519590c8fbfe0d37`）由 host 下载并注入，用于排除当时 guest 下载的该包 `Corrupt package file` 干扰；其余包由 guest 自己下载。不能把 host 注入包当作 guest 下载能力的完整取证。
- 测试 rootfs 的 `/xrun_steam.sh` 直接 `exec /opt/steamcmd/linux32/steamcmd "$@"`，没有 Valve 官方 `steamcmd.sh` 对退出码 42 的重启循环（`MAGIC_RESTART_EXITCODE=42`）；因此每次自更新/修复后 `exit_group code=42` 都需要重启 QEMU 继续。

### 2. 已落地内核修复（commit `f3c85e2`）

- i386 `rename`（syscall 38）补齐：此前 steamcmd 安装提交阶段 `rename ./linux32/crashhandler.so -> .old` 报 `error 38` 并回滚；补上后能完成 4 个更新包解包与提交。
- i386 `fchmod`/`chmod`/`fchmodat`（94/15/306）：旧实现把 94 错写成 `ftruncate64`，`chmod` 是空操作；补齐后权限调用语义正确（但真正阻塞权限的是下一条）。
- `open(O_CREAT, mode)` 创建路径真正应用 mode：`fs_do_open_kernel()` 原来直接忽略 mode，新文件全部 0644；修复后解包临时文件出现 100755，最终 `linux32/steamcmd` 为 100755 / 13,239,000B。

### 3. QEMU 实测时间线（真实串口与持久盘快照）

1. **旧版 steamcmd 完成安装提交**（`run65.py` 长跑，`new65_update_complete.log` / `new65_update_complete.out`）：
   - 23:52:17 `Installing update...` → 23:53:58 `Cleaning up...` → 23:54:46 `Update complete, launching Steamcmd...` / `Shutdown`；
   - 随后 `[EXITDBG] exit_group code=42`（正常自更新重启退出码；`rc=101` 是 hepu_exec 返回的 PID，不是错误码）。
   - 盘上新文件：`/opt/steamcmd/linux32/steamcmd` inode 6047、mode 100755、大小 13,239,000B；全部 linux32/linux64 文件 100755。
2. **重启新二进制（13.2MB，`[ELF32] loaded base=0x50000000 size=0xCE3000 entry=0x5033D000`）**（`new65_reboot2_repair.log`）：
   - 00:14 前一轮：23:57:24 检查更新，`Download skipped ... installed version 1797452023` → `Nothing to do` → `Verifying installation...` → 4 分钟后查出 `BVerifyInstalledFiles: siteserverui/js/chunk~ff7d7748af.js is -1 bytes, expected 516175`，触发重新下载 manifest（命中本地包）→ 00:01:53 `Extracting package...` → 00:09:09 `Installing update...` → 00:12:43 `Cleaning up...` → 00:12:44 `Update complete, launching Steamcmd...` / `Shutdown` → 再次 `exit_group code=42`；
   - 修复后该文件存在：`chunk~ff7d7748af.js` inode 6071、100755、516,175B；`siteserverui/js` 活跃条目 132 个、无重名活跃条目（早期快照的 193/603 计数是安装中或 inode=0 墓碑项）。
3. **再次重启验证通过并进入 Steam Console Client**（`new65_steamapi_hang.log` / `run65_reboot3_steamapi.out`；rootfs 快照 `.m5work/part67_steamapi.img`）：
   - 00:14:35 新 steamcmd 启动，00:14:36–37 manifest 请求完成、Download skipped、`Nothing to do`；00:14:37 `Verifying installation...` → 00:19:21 `Verification complete`（全量 executable checksums 约 4 分 44 秒）；
   - 随后串口出现：
     - `Steam Console Client (c) Valve Corporation - version 1797452023`
     - `-- type 'quit' to exit --`
     - `Loading Steam API...`
   - 期间 i386 `clone3(0x1B3)` 未实现打印 6 次并返回 `-ENOSYS`，glibc 回退 `clone` 成功（`[CLONE] thread registered, pt_ref=0x5`，新 uthread tid=1004）；之后只余 `[KSVC] beat alive`。
   - **当前停滞点**：`Loading Steam API...` 之后 >6.5 分钟无新输出；`net65.pcap` 停在 13,917B（最后仍是 manifest/update 连接，Steam API 尚未发 DNS/TCP）；QEMU 进程 CPU 约 110–117%，`/proc/<qemu>/io` rchar 停在 ~907.5MB（+7KB），无盘 I/O。说明停在新线程创建后的本地等待/空转（futex/epoll/线程调度候选），尚未进入登录或 CS 1.6 下载。

### 4. 本轮新增待办 / 下一轮入口

1. **定位 `Loading Steam API...` 停滞**：新 thread 1004 由 clone3→clone 回退创建后主线程不再调用 clock_gettime64/无网络；下一轮在测试内核里加按 uthread 的周期性状态/最后 syscall dump（或对 futex/epoll/clone 路径加条件日志），不要仅凭 QEMU CPU 猜测。重点核对 clone 回退子线程入口现场、futex wait/wake、epoll_wait 兄弟线程虚假唤醒循环、pthread_join 路径。
2. **测试 harness**：若要多次跨 exit 42 重启，建议在测试 rootfs 的 `/xrun_steam.sh` 里按 `steamcmd.sh` 语义循环 `rc==42`（注意此前观察过 dash 在子进程退出后被 watchdog 卡死，需同时确认父进程 wait/调度）；或继续手工重启 + 保存 rootfs 快照。
3. **后续阶段仍未开始**：`+login` 账号凭证方案、`app_update 10` 拉 CS 1.6、xash3d 运行 CS 1.6；以及 `ext2_64_rename_inner` 目标存在应覆盖（当前返回 -2）等 POSIX 语义补齐。
4. 性能观察：全量 checksum 验证 ~4m44s、重新解包安装 ~7m15s、清理 ~1m30s，后续可优化 ext2 目录墓碑/重复项与元数据刷盘开销（不阻塞当前取证）。

### 5. 本轮证据文件（host 工作目录 `.m5work/`，不在仓库内）

- `.m5work/part65.img`：旧版完成安装后的 1GiB rootfs 快照（23:56）。
- `.m5work/part66.img`：新二进制完成修复安装后的 rootfs 快照（00:13，含 `chunk~ff7d7748af.js`）。
- `.m5work/part67_steamapi.img`：校验通过并启动到 `Loading Steam API...` 的最终 rootfs 快照（00:26）；后续续跑建议以此镜像为基线。
- 日志：`new65_update_complete.log/.out`、`new65_reboot2_repair.log/.out`、`new65_steamapi_hang.log`、`run65_reboot3_steamapi.out`；`img65_after_extract.img`、`root_bak.img`、`bins.vz` 为可重建干净 pre-update 镜像的基线材料。