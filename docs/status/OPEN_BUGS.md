---
title: 当前未关闭问题清单
status: active
sys_version: 0.63.0
updated: 2026-12-06
owner: status
source_of_truth: kernel/arch/x86_64/
---

# 当前未关闭问题清单（OPEN BUGS）

> 本文件只保留**当前仍需处理**的开放项。已关闭/已修条目、逐轮取证和长历史讨论全部移到
> [`docs/history/OPEN_BUGS_HISTORY_2026-12-01.md`](../history/OPEN_BUGS_HISTORY_2026-12-01.md)。
> 状态口径同 `docs/status/DOC_FACT_CORRECTION_2026-12-02.md`：源码存在、编入构建、调用链可达、运行证据四层全过才算可用。

## 2026-12-06 关闭

- `OPEN-06 residentd 用户态 daemon 服务化（子项）`：`residentd` 已注册为 `SERVICE_TYPE_DAEMON`、`SERVICE_START_MANUAL`、`stub=0`、`restart_on_failure=0`；`service start` 在 AP 创建线程并 `hepu_exec("/bin/resident.elf")`，`status` 同时检查内核线程槽、`g_resident_user_alive` 与用户进程名，`stop` 跨核 kill owner CPU 上的用户 PID 后让线程自摘。SMP2 实测单次 start `active healthy pid=4`，stop 后 `inactive unknown pid=0` 且 shell 存活；SMP1 下 `service start` 明确 `code=-3` 且 shell 可用；`hepu gui` 场景下 BSP `logd`（PID 101，16 条事件，退出）与 AP resident tick 6..14 并发。同 boot 重启已修复：新地址空间建页表改用 `vmm64_map_page_local()` 跳过无意义的跨核 TLB shootdown（原路径每页等 IPI ACK，BSP 关中断时表现为卡住）；`sys_sleep` 在 hlt 醒来后检查 `kill_requested` 并走 `user_exit_to_kernel`，stop 按 PID 等槽位 active 清零，`services_stop` 传播 stop 失败。连续 5 次 start/stop/restart/stop PASS（pid 4→5，用户 PID 100 复用 slot 0），`gate64` PASS、`gate_p15` PASS、32 位 `make` exit 0。证据 `docs/status/evidence-open06-residentd-2026-12-06/`、`docs/status/evidence-open06-resident-restart-2026-12-06/`。边界：ticker 不是业务 daemon；无自动启动/崩溃恢复；healthy 只表示已建槽并切 CR3，不表示第一条用户指令已执行；CPU 密集不 sleep 的用户 daemon 仍依赖用户态 IRQ 截获，通用跨核终止未设计。
- `OPEN-06 64 位常驻用户态调度可行性 spike（子项）`：在 `process64_full.c` 增加 `resident64_spawn()`，用 `process64_create_suspended("residentd", ...)` 建 AP 专属内核线程，`set_parent_pid(0)` 防止入队改回发起核，`set_affinity(ap)` 后显式入队；线程入口 `hepu_exec("/bin/resident.elf")`，用户 ELF 每秒打印 tick 且不退出。SMP2 实测 `residentd pid=4 cpu=1`、用户 PID=100，shell 立即回提示符；随后 `hepu gui` 桌面输出 `[DESKTOP64] Desktop running with mouse support`、`gui active healthy`，同时 `[RESIDENT] tick 6/8/10/12/14` 持续输出。SMP1 明确 `refused: single CPU (no AP)` 且 shell 仍可用。`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）、`gate_p15`、32 位 `make`、`check_docs` 均通过。证据 `docs/status/evidence-open06-resident-2026-12-06/`。边界：当时 `g_current_user_proc`/`g_user_in_user_mode`/`g_user_saved_*` 与 `uproc_exec_stack` 仍是全局单例，只允许一个用户态上下文；`resident` 是调试命令，不是服务，无自动启动/停止/崩溃恢复；AP 线程被 `hepu_exec` 独占，未验证 fork/clone/信号/真实 daemon 数据链路。2026-12-06 已把这些返回现场按核拆分并验证 AP `resident` 与 BSP `logd` 并发，见 `docs/status/evidence-open06-percpu-2026-12-06/`；该调试命令随后已收敛为 residentd 服务，见本日 `OPEN-06 residentd 用户态 daemon 服务化（子项）`。
- `OPEN-06 gui 条件桌面后端（子项）`：`gui` 在 `services_start_boot()` 时（桌面尚未初始化）仍登记为 STUB；`desktop64_run()` 进入事件循环前设置 `g_gui64_running`/`g_gui64_heartbeat` 并调用 `services_gui_refresh()`，只有 `desktop64_gui_ready()` 为真才去掉 STUB、挂 `svc_gui_status()`、置 `HEALTHY`，描述改为 `Hepu Desktop compositor (kernel desktop, no daemon)`；主循环每轮递增 heartbeat。预桌面 shell 实测 `gui active stub`；SMP2 与 SMP1 桌面实测 `[SERVICES] gui active healthy`。`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）、`gate_p15` 与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-gui-2026-12-06/`。边界：只证明事件循环已进入且心跳推进过一次，没有独立看门狗判断桌面冻结；不是用户态 daemon（`pid=0`）。

## 2026-12-05 关闭

- `OPEN-06 network 条件真实后端（子项）`：`network` 启动时（`services_start_boot()` 早于 PCI/NIC 枚举）仍登记为 STUB；e1000/RTL8139 初始化完成后 `services_network_refresh()` 仅在 `e1000_available()` 或 `rtl8139_available()` 为真时去掉 STUB、挂 `svc_network_status()`、置 `HEALTHY`，描述改为 `E1000/RTL8139 network backend (kernel device, no daemon)`；无网卡保持 STUB 并输出 `network backend absent, keep stub`。QEMU e1000 与 rtl8139 两配置实测均 `network active healthy`、`services=6 active=6 healthy=2`；`none` 对照 `network active stub`、`healthy=1`。`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-network-2026-12-05/`。边界：只验证控制器初始化与静态 IP 配置，不验证链路 up/DHCP/DNS/TCP 收发；不是用户态 daemon（`pid=0`）。
- `OPEN-06 audio 条件真实后端（子项）`：`audio` 启动时因 PCI/AC97 尚未枚举只能是 STUB；`ac97_init()` 后 `services_audio_refresh()` 仅在 AC97 真实存在时把 audio 置为非 STUB、health=`HEALTHY`，并挂 `svc_audio_status()` 做设备就绪检查。QEMU `-device AC97` 实测 `audio active healthy`、`services=6 active=6 healthy=2`；无设备对照仍 `audio active stub`、`healthy=1`。`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-audio-2026-12-05/`。边界：只验证 AC97 控制器初始化，不验证播放/录音/DMA；不是用户态 daemon。
- `OPEN-06 heartbeat 服务化（子项）`：把已在运行的 `kbeat` 内核线程登记为 `heartbeat` 非 STUB 服务，`service status/list` 显示 `pid=1`、`healthy`；`services_monitor_tick` 对 ACTIVE、非 STUB、带 `status_func` 的服务做进程槽存活检测，丢失时置 `FAILED` 并记 `SVC_EV_LIVENESS_LOST` 事件。P1-5 实测 `services=6 active=6 healthy=1`；在无 AC97、无 NIC 的默认 P1-5 预桌面/文本路径下其余四项内置仍是 `stub`（AC97 环境 audio、NIC 环境 network、桌面环境 gui 可升级，见 `evidence-open06-audio-2026-12-05`、`evidence-open06-network-2026-12-05` 与 `evidence-open06-gui-2026-12-06`）；`gate_p15`、`gate64`（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）与 32 位 `make` 均通过。证据 `docs/status/evidence-open06-heartbeat-2026-12-05/`。边界：不是用户态 daemon，无自动崩溃恢复；实测 `kill kbeat` 后 `sleep` 不再返回，故关闭监控路径自动重建，只保留显式 `service start heartbeat`。
- `OPEN-08 多用户/组账户库`：新增 `/users.conf`、`/groups.conf` 持久化注册表，`useradd <name> <password> [group]`、`userdel`、`groupadd`、`groupdel`、`users`、`groups`、`usercheck` 接入 64 位 shell；P1-5 实测重启后 `alice/bob` 与 `staff` 保留，重复用户名/错误密码/有成员组删除均明确拒绝，host `e2fsck` clean。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-open08-accounts-2026-12-05/`。边界：只是账户/组注册表与认证原语，未接图形登录/多会话切换；密码 hash 无 salt，shell 参数会出现在串口历史；整文件 rewrite 无 rename 原子替换。

- `OPEN-08 64 位 fsck --fix 安全子集`：64 位 `fsck --fix` 不再空转，按块位图/inode 位图重算超级块 `s_free_blocks_count`/`s_free_inodes_count` 并写回；只修计数漂移，不移动/删除数据块或 inode。P1-5 驱动故意把 P1 的空闲块计数改大 13，客户机执行后输出 `corrected superblock free counts`，`[FSCK] RESULT: CLEAN`，`/cfg`、`/data` 文件仍可读，host `e2fsck -fn` 对 P1 切片 clean。证据 `docs/status/evidence-p15-cfg-data-2026-12-05/raw/fsck-fix.txt`、`raw/e2fsck-fsckfix-p1.txt`。边界：inode/目录损坏仍只报 `ISSUES` 并提示手工修复，不自动删除/改写 inode。

- `OPEN-08 内核内 mkfs（子项）`：64 位 shell `mkfs hd0p4` 可格式化非启动 P4（5000 扇区），格式化后挂载、写入 `P4_MKFS_OK`、host `e2fsck` clean；P1/P2/P3 与已挂载槽位明确拒绝。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-open08-mkfs-2026-12-05/`。边界：只开放 P4；无交互确认；失败注入未做。

- `OPEN-08 第二 ext2 实例 + 64 位 busy（子项）`：VFS ext2 后端改为 `translate=0`，新增 `vfs64_mount_ext2_slot()` 与 ext2 “挂载前缀 -> 槽位”别名表，P2/P3/P4 可分别用槽 1/2/3 挂到任意目录；`syscall64_fd_path_busy()` 扫描全部 fd 表，`sys_umount(2)` 与 shell `umount` 在路径被打开时返回 `EBUSY`。实测 `vfs_test64` 25 项全 PASS（含持 fd 时 `umount=-16`、关闭后 `=0`），shell 可挂 `hd0p2`/`hd0p3` 并读写，P1-5 全链路和 host `e2fsck` 仍 clean，完整 `gate64` 一次 PASS（UP/SMP2 shell + SMP2 desktop，KUnit 48/48）。证据 `docs/status/evidence-open08-multi-ext2-2026-12-05/`。边界：OPEN-08 仍余 `fsck --fix` 的 inode/目录自动修复、图形登录/多会话切换两项；alias 表 SMP2 并发压力未做。

- `P1-5 KUnit64`：64 位 KUnit 已接入 `tools/gate64.sh`。`ktest` 注册 `syscall` 10、`fs` 7、`time & timer` 13、`socket` 3，加共享 `string/math/bitops` 15，共 48 条；`shell-up` 串口 `[KTEST64] RESULT: PASS cases_failed=0 passed=48 total=48 skipped=0`。`ktest` 放在 `wait4_test` 之后、用户 shell 之前，避免其 socket/heap 活动改变 `swap_test` 扫描前提。最终镜像连续 3 次完整 gate 均为 `GATE64: PASS`（UP/SMP2 shell + SMP2 desktop）。证据 `docs/status/evidence-kunit64-2026-12-05/`。

- `P1-5 /cfg /data 目标盘`：四分区目标盘首次启动 P2/P3 自动 mkfs 成功，`/cfg`、`/data` 自动挂载；`mkdir`、直接 `write` 新建文件、`cat`、`stat` 全部通过，同镜像重启后 `/cfg` 保留、`/data` 可写。host `e2fsck -fn` 对 create 后与重启后的 P2/P3 切片均 clean。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-p15-cfg-data-2026-12-05/`。边界：手工 MBR 分区，不是 installer（OPEN-04）路径；仍不覆盖 OPEN-08 的 fsck inode/目录修复与图形登录。

- `P1-4 swap` 单扇区写丢失：`swap_test` 曾在 600 页校验出现 `q511=0`，磁盘槽位内容同样缺最后一扇区。根因是 IDE PIO 写完最后扇区只等 `BSY=0` 就发 `FLUSH CACHE`（`DRQ` 未清时 FLUSH 可能被忽略），且 `ext2_64_write_file_offset_inner` 不检查 `ext2_write_block` 返回值，块没落盘仍向 swap 报成功并释放物理页。修复：`ide64.c` 增加 `BSY=0 && DRQ=0` 完成等待（读写单/多扇区均覆盖）；`ext2_write_block_inner`/`ext2_read_block_inner` 整块重试 3 次；文件偏移写路径传播数据块与 inode 写失败，`vmm64_swap_out` 不再错误释放页。修复后单独 SMP2 swap 探针 30/30 PASS，最终镜像连续 3 次完整 gate PASS。证据同上目录的 `swap-probe-30x.log` 与三次 gate 串口。
- `SEC-02 / gate64` shell SMP2 `fork_sig` 回归：`fork_sig_test` 在 SMP2 下超时，根因是 QEMU 6.2 TCG 的 `sysret` 后首条用户指令定时器中断/`iret` 不回用户态窗口、SMP2 全局 syscall 返回快照被另一核覆盖、direct wait 的 `gs:0x00` 残留子进程栈顶。修复为 per-CPU 返回 RIP/RFLAGS/kstack（GS:0x18/0x20/0x28）、`sys_fork` 使用本核快照、hypervisor 下 fork 子进程首指令 IF=0 且首个 syscall 恢复 IF、kstack 校验失败时按 64KB 对齐反推修回 `gs:0x00`。`fork_sig_test` 标准 `0x40000000` 链接，`user/Makefile` 无改动；`tools/gate64.sh` 单次全量三段 PASS：`GATE64-SHELL smp=1`、`GATE64-SHELL smp=2`、`GATE64-DESKTOP smp=2`，最终 `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。证据 `docs/status/evidence-sec02-gate64-2026-12-05/`。边界：本项仅关闭 gate64 shell SMP2 回归；SEC-02 的 clone 跨核共享页表、每核运行队列、迁移/负载均衡仍未闭环。

## 2026-12-02 关闭

- `SYS-02` `rt_sigreturn` 用户现场恢复：已实现 `sa_restorer` 保存、用户栈 `hepu_sigframe64_t` 构造、`rt_sigreturn` 读回并恢复完整 GPR/RIP/RSP/RFLAGS；`sig_test` 在 UP 与 SMP2 均通过 64 位门禁。证据 `docs/status/evidence-p04b-signal-2026-12-02/`。
- `SYS-03` SMP2 同核阻塞 `wait4`：`sys_waitpid` 改为 BSP 直接切换（父内核栈复制到私有副本、`gs:0x00` 切到子进程内核栈，父进程阻塞挂起）+ 子进程已在 AP 时迁移/轮询；直切窗口内定时器与 `uthread` 让路，EOI 提前到调度前，AP idle 切回恢复 IF。`forktest` 与 `wait4_test` 在 UP/SMP2 文本 shell 均 PASS，SMP2 桌面 PASS。最终以 `tools/gate64.sh` 单次全量取证：`GATE64: PASS`（UP/SMP2 shell + SMP2 desktop），镜像 `/tmp/hepu64_p04b_v24.img`。证据 `docs/status/evidence-p04b-wait4-smp2-2026-12-02/`。
- `SYS-06` fork 子进程独立用户信号身份：子进程分配独立 `user_process` 槽与真实 PID，`getpid()` 子≠父；父→子 `SIGUSR1` 形成 pending 并投递到子 handler；`forktest`/`wait4_test`/`fork_sig` 在 UP 与 SMP2 shell 均 PASS，SMP2 桌面 PASS。单次全量 `GATE64: PASS`，镜像 `/tmp/hepu64_sys06_v14.img`。证据 `docs/status/evidence-p1-sys06-fork-sig-2026-12-02/`。
- `DYN-04` 动态 glibc 回归：根因是 `sys_openat()` 在 ring0 内误调用户侧 `sys_open()` wrapper，嵌套 `syscall` 二次 `swapgs` 后 `GS_BASE=0`，入口从 BIOS IVT 取到 `0xF000FF53F000FF53` 作栈，`push` 触发 `vector=0x8`。改为内核受理端 `fs_do_open()` 后，真实 QEMU 连续 3 次输出 `Hello, World!` 且退出码 0；`gui_test.py --scenario dyn` 返回 0；单次全量 `GATE64: PASS`。证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`。
- `TLS-E2E` TLS 1.2 完整握手证据：`TLS_E2E_SELFTEST=1` 测试构建在 QEMU e1000 + slirp 中对宿主 `openssl s_server` 完成证书链/SAN/信任锚校验、RSA 密钥交换、双向 Finished、AES-128-GCM 记录层，解出 `HTTP/1.0 200` 正文 1692 字节，串口 `[TLS-E2E] TLS1.2 端到端通过`。复跑入口 `tools/tls12_e2e.sh`，测试 CA 只走临时头，生产默认仍为空锚。证据 `docs/status/evidence-p1-tls12-e2e-2026-12-02/`。
- `HTTPS` HTTPS GET 路由接线：`net64_http` 新增 `http_url_t`，支持 `http://`/`https://`/无 scheme、显式端口与默认 80/443；`http64_get_timeout` 的 `https` 分支调 `tls12_client_run`，返回解密后的原始响应供 `http64_get_status/body` 复用。HTTP/TLS 每次连接递增本地端口，修掉同一远程四元组二次 SYN-ACK 被旧 `FIN_WAIT` 吞掉的问题；非 443 的 TLS `Host` 带端口；shell 新增 `https <url>`。自检在直连 TLS GET 通过后再经 `http64_get_timeout("https://10.0.2.2:4433/")` 解出 `[HTTP-E2E] status=200 bytes=1690`；shell `https` 返回 `HTTP 200, 1644 bytes`；默认重建后全量 `GATE64: PASS`。边界：生产默认空信任锚、仅 TLS1.2 RSA-GCM、HTTPS POST 未支持、不跟随重定向/不拆 chunked。证据 `docs/status/evidence-p1-https-2026-12-02/`。
- `OPEN-04` 安装器 HEAD 双盘复跑：当前 HEAD + 本轮修复在 OVMF 双盘上完成五步安装（`INSTALL_DONE=True elapsed=29.0`），目标盘 P1 在首次独立启动前与源盘 P1 `cmp` 0 差异、SHA-256 相同；ESP 四文件逐一相同；P2/P3 为 ext2；拔掉源盘后目标盘独立启动进入 1920×1080 桌面并截图。改动后 `GATE64: PASS`。复跑入口 `tools/regress/open04_uefi_install.py`、`tools/regress/open04_standalone.py`。证据 `docs/status/evidence-p1-open04-install-2026-12-02/`。
- `SYS-01` 64 位 socket 组接线：`syscall64_full.c` 的 `socket/bind/listen/accept/connect/sendto/recvfrom/socketpair/getsockname/getpeername/shutdown/setsockopt/getsockopt` 全部由 ENOSYS 桩改为调用 `socket64_*`；`socket64.c` 重写为 32 槽本机 loopback，`socketpair` 参数改为 `uint64_t` 不再截断用户指针。`socket_test64` 在 `-smp 1/2` 均输出 `SYS-01: PASS`，覆盖 socketpair、`bind/listen/getsockname`、`connect/accept`、双向 echo；`dup_test` 的旧 `socket ENOSYS` 断言改为校验可返回 fd。全量 `tools/gate64.sh` 为 `GATE64: PASS`。证据 `docs/status/evidence-sys01-socket64-2026-12-02/`。
- `SYS-04a` POSIX 高频语义：`copy_user_path` 成为唯一的用户路径入口，按 `MAX_FD_TABLES` 每进程槽位 cwd 拼接相对路径并归一化 `.`/`..`/重复斜杠；`sys_chdir` 校验目录后写 cwd，`sys_getcwd` 返回真实 cwd；`fcntl` 的 `F_GETFD/F_SETFD` 保存 `FD_CLOEXEC`，`F_GETFL/F_SETFL` 保存 `O_NONBLOCK`；fd 表项新增 `desc`，`dup/dup2/dup3/F_DUPFD` 共享 `open_desc_t.offset` 并带引用计数。`dup_test` 新增共享 offset、相对路径 `open("hello.elf")`、`chdir ..`、`ENOTDIR/ENOENT` 断言，UP/SMP2 均 `[DUP] RESULT: PASS`；全量 `GATE64: PASS`。证据 `docs/status/evidence-sys04a-posix-2026-12-02/`。
- `VFS open/mount` 64 位 VFS 节点与挂载：`SYS_MOUNT/SYS_UMOUNT` 已进 dispatch；`vfs64_mount_alias` 在锁内注册带前缀翻译的挂载，lookup/create/iterate/stat/unlink/mkdir/rmdir 统一按最长前缀翻译；`sys_mount` 只接受 boot ext2、空 flag 或 `MS_MGC_VAL`，错误码 `ENOENT/ENOTDIR/ENODEV/EBUSY/EINVAL` 明确；`sys_umount` 拒绝内置根/`/dev`。`vfs_test64` 覆盖 ENOENT 不分配 fd、`/dev/vfsdemo` 节点 open/read/close、别名绝对/相对读、umount 后消失；UP/SMP2 均 `[VFS] RESULT: PASS`，全量 `GATE64: PASS`。边界：单 ext2 实例、无 `MS_RDONLY`；`fsck` 已报坏块指针但只读不修复。证据 `docs/status/evidence-vfs-open-mount-2026-12-02/`。
- `DOC-03` OVERVIEW 逐条证据挂接：`docs/status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md` 已把每个 ✅ 对到 64 位串口/截图/门禁/安装日志；无 64 位运行证据的自动扩展、三区制挂载、RTL8139、AHCI、AC97、EHCI、XHCI、USB HID、2.4G、SMEP、SMAP、brk NX、CSPRNG、PS/2 鼠标、系统设置（部分）、mbrtool、hello_linux 已降 ⚠️；同时修正 `3.1` DYN-04 过期 double fault 叙述与 `5.4` TLS “E2E 未保留” 过期叙述。64 位串口基线 `docs/status/evidence-doc03-overview-audit-2026-12-02/`。
- `SYS-05` 32 位运行时/桌面回归：`tools/gate.sh` 整体 `GATE: PASS`（32/64 构建 0 error、VFS 跨启动、p3-security 2/2/0、KUnit 连续 3 次 ALL PASS）；`desktop32_direct.sh` 直启 1920×1080 全屏非黑 `2073600/2073600`，截图含正确日期与 UTC 时钟。证据 `docs/status/evidence-p04c-gate32-2026-12-02/`。锁屏未单独截图。

## P0 当前阻塞

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| — | 当前无 P0 阻塞 | — | — |

## P1 功能 / 验证缺口

> 2026-12-02 执行顺序已重排，见 [`docs/planning/P1_ROUTE_2026-12-02.md`](../planning/P1_ROUTE_2026-12-02.md)；本表保留逐项边界，不改变编号。

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| SYS-04b | **POSIX 长尾：7 项已接线（含只读/部分边界），3 项仍明确 ENOSYS** | 2026-12-03 已关闭 `link/readlink`（ext2_64 硬链接 + 快速符号链接）、`mlock`（逐页映射校验 + P1-4 每页 `PAGE_LOCKED` 锁定位，换出扫描跳过锁定页）、`madvise`（NORMAL/RANDOM/SEQUENTIAL/WILLNEED，DONTNEED 明确 EINVAL）、`sigprocmask`（进程屏蔽字 + fork 继承）、`prlimit64`（只读真实容量，写限制 EPERM）。2026-12-05 已接 `mremap`：原地收缩回收尾部页；增长必须带 `MREMAP_MAYMOVE`，先建新匿名区再逐页复制，权限沿用旧区第一页；`MREMAP_FIXED` 目标必须未映射。2026-12-05 已接 `sa_mask`：handler 期间叠加 `sa_mask` 与当前信号，帧内保存旧屏蔽字，`rt_sigreturn` 恢复。仍开放：`vfork/set_robust_list/rseq` 明确 ENOSYS；`readlink` 慢速链接未实现；`mlock` 仍无 `munlock`/每页锁计数 | 后续按真实使用场景补剩余三项；`mremap` 不保留文件关联、增长不做原地扩张、`MREMAP_DONTUNMAP` 未实现；P1-4 已用锁定位避免锁定页换出；`munlock` 与锁计数仍开放；不要用 `return 0` 冒充成功。证据 `docs/status/evidence-p1-sys04b-2026-12-03/`、`docs/status/evidence-sys04b-mremap-2026-12-05/` 与 `docs/status/evidence-sys04b-sa-mask-2026-12-05/` 与 `docs/status/evidence-p1-4-swap-2026-12-05/`，UP/SMP2 均 PASS、`GATE64: PASS` |
| OPEN-02 | **USB 写路径残余边界** | 32 位主路径、64 位步长抽样、全盘逐扇区读已闭环；**写中途掉电/部分写原子性、e2fsck 文件级一致性、STALL/NAK 注入恢复、真机 U 盘未测** | 保持“已读未写死”口径；需要掉电夹具与真机才能关闭；证据 `docs/status/evidence-open02-*-2026-11-27/` |
| OPEN-05 | **事件日志外围未闭环** | 用户态游标拉取/日期落盘/周期 worker/journal 已验证；远程 syslog、32 位 logd、常驻 daemon/崩溃恢复、掉电原子性、容量淘汰、跨午夜轮转未做 | 按残余项逐条排期；证据 `docs/status/evidence-open05-2026-11-26/` |
| OPEN-06 | **服务监督已接入首个真实用户态 daemon，但无业务数据链路/自动恢复** | `heartbeat`（`pid=1`）、`audio`（AC97）、`network`（e1000/RTL8139）、`gui`（桌面事件循环）均已按真实后端/线程升级 health；2026-12-06 用户态返回现场按核拆分，AP `resident` 与 BSP `logd` 并发通过；`residentd` 已注册为真实用户态 daemon（manual、`stub=0`），SMP2 单次 `start/stop/status` 通过，stop 可跨核终止 AP 用户 PID，桌面下 logd 与 resident tick 并发；2026-12-06 同 boot 重启已修复（连续 5 次 start/stop/restart/stop PASS），自动启动/崩溃自动恢复仍未实现，wifi/bluetooth 仍空壳 | 把 residentd 接业务数据链路并补自动恢复；audio/network/gui 只验证后端启动，不验证数据链路/桌面冻结恢复；证据 `docs/status/evidence-open06-heartbeat-2026-12-05/`、`docs/status/evidence-open06-audio-2026-12-05/`、`docs/status/evidence-open06-network-2026-12-05/`、`docs/status/evidence-open06-gui-2026-12-06/`、`docs/status/evidence-open06-resident-2026-12-06/`、`docs/status/evidence-open06-percpu-2026-12-06/`、`docs/status/evidence-open06-residentd-2026-12-06/`、`docs/status/evidence-open06-2026-11-26/` |
| OPEN-07 | **布局卫生阶段 1 已完成** | `seccomp64.h` 已归位，布局审计 0 error；32 位历史契约头消费方、架构平行件等价性未复核 | 逐头复核消费方；等价性未证明前不合并；证据 `docs/status/evidence-layout-2026-11-26/` |
| OPEN-08 | **系统管理命令延期边界** | 第二 ext2 实例挂载、64 位 busy 判定、内核内 mkfs（P4）、64 位 `fsck --fix` 的 free 计数子集、多用户/组账户库已于 2026-12-05 完成；`fsck --fix` 的 inode/目录自动修复、图形登录/多会话切换未做 | 不伪造全量能力：fsck 只做安全子集，账户库未接登录；证据 `docs/status/evidence-open08-multi-ext2-2026-12-05/`、`docs/status/evidence-open08-mkfs-2026-12-05/`、`docs/status/evidence-open08-accounts-2026-12-05/`、`docs/status/evidence-p15-cfg-data-2026-12-05/`，原始边界 `docs/status/evidence-sysadmin-cmds-2026-11-26/` |
| SEC-02 / SB-25 | **clone 跨核与长期并发未闭环** | fork COW、双核 fork/waitpid 最小闭环已验证；clone 跨核共享页表、每核运行队列、迁移/负载均衡、长时间压力仍属方案阶段（gate64 shell SMP2 `fork_sig` 回归已于 2026-12-05 修复，见上） | 按 `SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md` 推进；证据 `docs/status/sec02-*-2026-11-30/` |
| SEC-11 | **ext2 底层读失败静默吞掉（上层已修）** | 上层已修；底层未复现，`block_buf` 同址复用已改独立 `ind_buf`；仍需长观察窗与故障注入 | 保持备查；不要因未复现而标记彻底关闭；参考 `docs/security/AUDIT_64BIT_R2.md` |
| N-1 | **2560×1600 壁纸缓存余量偏薄（风险已缓解）** | 缓存宽度封顶 1920 后 kheap 余量抬高；未做大分辨率写实壁纸/内存压力极限压测 | 补极限压测后再关闭；证据 `docs/status/evidence-membudget/` |

## P2 文档 / 代码卫生

| 编号 | 问题 | 现状 / 边界 | 下一步与证据 |
|---|---|---|---|
| DOC-01 | **7 个文件编入 64 位但无调用方或仅 init** | `security64`、`kernel_contracts`、`window64`、`gfx_algo`、`lib_shared`、`debug_shared`、`appstore64`，至少 2,132 行；部分已证实为影子实现 | 逐个决定：接线、标注、或移出构建；不要在文档里当当前实现；见 `FULL_AUDIT_2026-12-01.md` 第 4 节 |
| DOC-02 | **其余现行文档仍有旧路径引用** | `OVERVIEW/ROADMAP/KERNEL/DESKTOP_SHELL/GRAPHICS_BOUNDARY/VISUAL_SPEC/DESIGN` 已校正；`ARCHITECTURE_LAYERS` 的迁移表和 `PLAN_SMP_HARDENING_R5` 的 window64 处置段仍按旧实现叙述 | 按 `DOC_FACT_CORRECTION_2026-12-02.md` 同口径清理；历史计划保留但标注“基于旧 window64”，不再当当前实现 |

## 发布状态

- 本地 `main` 与 `origin/main` 同步（含 SEC-02 gate64 shell SMP2 `fork_sig` 修复，以及 OPEN-06 heartbeat/audio/network/gui 子项、用户态按核拆分与 residentd 服务化）。
- 历史提交 `584e770`、`aad1b44`、`ae5e619`、`0c81fc7`、`ef64cad`、`e558dda`、`b062f28`、`44c66d7` 均已在远端。
