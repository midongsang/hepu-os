---
title: 运行证据索引（2026-12-02）
status: active
sys_version: 0.69.0
updated: 2026-12-05
owner: status
source_of_truth: null
---

# 运行证据索引（2026-12-02）

> `OVERVIEW.md` / `ROADMAP.md` / `KERNEL.md` 中的 ✅ 按能力域引用这里。
> 原则：**能点开运行证据的才算 ✅**。2026-12-02 的 `DOC-03` 已完成逐条对照：
> [`DOC03_OVERVIEW_EVIDENCE_2026-12-02.md`](DOC03_OVERVIEW_EVIDENCE_2026-12-02.md) 是 OVERVIEW 每个 ✅/⚠️ 的逐条台账；
> 本索引按能力域汇总，不替代各证据目录里的原始串口日志、截图和报告。

| 能力域 | 覆盖的 ✅ 条目 | 运行证据 |
|---|---|---|
| DOC-03 / OVERVIEW 逐条证据 | OVERVIEW 全部 ✅/⚠️ 的逐条结论、降级原因、64 位串口基线 | [`DOC03_OVERVIEW_EVIDENCE_2026-12-02.md`](DOC03_OVERVIEW_EVIDENCE_2026-12-02.md)；原始串口 [`evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt`](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| 64 位启动 / shell / 桌面 / P0-4 探针 / 时间 ABI | fork/waitpid/wait4、select、creat、dup/fcntl、ioctl、readv、clock_nanosleep、UP/SMP2 文本 shell、SMP2 桌面 | [`evidence-p01-docs-2026-12-02/gate64.txt`](evidence-p01-docs-2026-12-02/gate64.txt)：`GATE64-SHELL smp=1/2 PASS`、`GATE64-DESKTOP smp=2 PASS`、整体 `GATE64: PASS` |
| 64 位 socket loopback（SYS-01） | socketpair 双向收发、`bind/listen/getsockname`、`connect/accept`、本地 TCP echo；UP/SMP2 均 PASS | [`evidence-sys01-socket64-2026-12-02/README.md`](evidence-sys01-socket64-2026-12-02/README.md)：`serial-smp1.txt`/`serial-smp2.txt` 均含 `SYS-01: PASS`；`gate64.log` 为整体 `GATE64: PASS` |
| POSIX 高频语义（SYS-04a） | `chdir` 每进程槽位 cwd、相对路径归一化、`getcwd`、`open("hello.elf")`、`chdir ..`；`fcntl` 的 `FD_CLOEXEC/O_NONBLOCK`；`dup/dup2/dup3` 共享 open file description offset；`ENOTDIR/ENOENT` | [`evidence-sys04a-posix-2026-12-02/README.md`](evidence-sys04a-posix-2026-12-02/README.md)：`serial-smp1.txt`/`serial-smp2.txt` 均含 `dup shared offset = 1`、`getcwd /bin = 1`、`open relative from /bin = 1`、`[DUP] RESULT: PASS`；`gate64.log` 为整体 `GATE64: PASS` |
| 64 位 VFS open/mount（VFS open/mount） | `open` 不存在先 `ENOENT` 且不分配 fd；`/dev/vfsdemo` 节点 open/read/close；boot ext2 别名挂到 `/mnt` 后绝对/相对路径可读；`umount` 后路径消失；`ENOENT/ENOTDIR/ENODEV/EBUSY` | [`evidence-vfs-open-mount-2026-12-02/README.md`](evidence-vfs-open-mount-2026-12-02/README.md)：`serial-smp1.txt`/`serial-smp2.txt` 均含 `[VFS] RESULT: PASS`；`gate64.log` 整体 `GATE64: PASS` |
| 64 位 fsck 坏块指针 | 正常 ext2 `CLEAN`；注入 `Inode 89 block[0]=999999` 后报 `bad block pointer[0]`、`Errors found: 1`、`RESULT: ISSUES`；只读不修复 | [`evidence-vfs-open-mount-2026-12-02/fsck-bad-block.txt`](evidence-vfs-open-mount-2026-12-02/fsck-bad-block.txt)、[`fsck-clean.txt`](evidence-vfs-open-mount-2026-12-02/fsck-clean.txt) |
| 信号 / `rt_sigreturn` | `sigaction` 保存 `sa_restorer`、用户栈 `hepu_sigframe64_t`、handler 返回恢复完整现场 | [`evidence-p04b-signal-2026-12-02/README.md`](evidence-p04b-signal-2026-12-02/README.md)、[`gate64.txt`](evidence-p04b-signal-2026-12-02/gate64.txt)：`GATE64-SHELL smp=1/2 PASS` 且 `[SIG] RESULT: PASS` |
| fork 子进程独立信号身份（SYS-06） | 子进程独立 `user_process` 槽/PID、父→子 `SIGUSR1` pending 与 handler、`waitpid` 回收 | [`evidence-p1-sys06-fork-sig-2026-12-02/README.md`](evidence-p1-sys06-fork-sig-2026-12-02/README.md)、[`gate64-full.txt`](evidence-p1-sys06-fork-sig-2026-12-02/gate64-full.txt)：单次整体 `GATE64: PASS`；`fork-sig-smp1/smp2.txt` 均含 `[FSIG] RESULT: PASS` |
| 动态 glibc 加载（DYN-04） | `/bin/glibchello.elf` 经 `ld.so` + `libc.so.6` 输出 `Hello, World!`；`gui_test.py --scenario dyn`；64 位全量门禁 | [`evidence-p1-dyn04-glibc-2026-12-02/README.md`](evidence-p1-dyn04-glibc-2026-12-02/README.md)：`dyn-hello-run1/2/3.txt` 均含 `Hello, World!` 与退出码 0；`gui-dyn.log` 为 `[PASS]`；`gate64-full.txt` 整体 `GATE64: PASS` |
| 双盘安装 / 目标盘独立启动（OPEN-04） | 当前 HEAD OVMF 双盘五步安装；目标盘 P1 启动前 `cmp` 0、ESP 四文件相同、P2/P3 为 ext2；拔源盘后独立启动进 1920×1080 桌面 | [`evidence-p1-open04-install-2026-12-02/README.md`](evidence-p1-open04-install-2026-12-02/README.md)：`install-serial.txt` 五步齐全、`p1-cmp.txt` `cmp_rc=0`、`esp-cmp.txt` 四文件 `IDENTICAL`、`desktop.png` 与 `pixel-metrics.txt` 判定 `DESKTOP`；改动后 `gate64-full.txt` 整体 `GATE64: PASS` |
| SMP2 同核阻塞 `wait4` | `forktest` 阻塞 waitpid、`wait4_test` 退出码/rusage、UP/SMP2 shell、SMP2 桌面 | [`evidence-p04b-wait4-smp2-2026-12-02/README.md`](evidence-p04b-wait4-smp2-2026-12-02/README.md)、[`gate64-full.txt`](evidence-p04b-wait4-smp2-2026-12-02/gate64-full.txt)：单次整体 `GATE64: PASS`，串口含 `PARENT: waitpid returned pid=4, status=7` 与 `[WAIT4] RESULT: PASS` |
| e1000 / DHCP / ARP / ICMP / DNS / TCP / HTTP | 链路 up、DHCP 租约（guest `10.0.2.15`）、ARP 解析、ping 4/4、DNS 解析、TCP established、HTTP 收包 | [`evidence-showcase-0.63.0/taskmgr-serial-tail.txt`](evidence-showcase-0.63.0/taskmgr-serial-tail.txt)：`ARP64 resolved`、`TCP64 Connection established`、`HTTP64 Received 4450 bytes`；DHCP/guest IP 见 [`evidence-desktop-gui-2026-11-18/REPORT.md`](evidence-desktop-gui-2026-11-18/REPORT.md)；e1000/ICMP 见 [`VERSIONING.md`](VERSIONING.md) 0.62.1 B-4 与 [`evidence-open02-2026-11-26/uhci-final-serial.log`](evidence-open02-2026-11-26/uhci-final-serial.log) |
| 32 位运行时 / 桌面 / 时间 | 32 位构建、启动、VFS 跨启动、p3-security 2/2/0、KUnit 连续 3 次、1920×1080 桌面与日期/时钟 | [`evidence-p04c-gate32-2026-12-02/README.md`](evidence-p04c-gate32-2026-12-02/README.md)：整体 `GATE: PASS`；[`gate32.txt`](evidence-p04c-gate32-2026-12-02/gate32.txt)、[`desktop32-1920x1080.png`](evidence-p04c-gate32-2026-12-02/desktop32-1920x1080.png)（`NONBLACK=2073600/2073600`） |
| fork COW / 双核调度 / 跨核 waitpid | fork COW、独立地址空间、SMP2 子进程调度、阻塞 waitpid | [`sec02-crosscore-fork-2026-11-30/README.md`](sec02-crosscore-fork-2026-11-30/README.md)、[`sec02-async-fork-2026-11-30/README.md`](sec02-async-fork-2026-11-30/README.md) |
| VFS / ext2 / getdents | VFS 常规路径、ext2 64 位读写、readdir/getdents、unlink/mkdir/rmdir；三区挂载/自动扩展仍按 DOC-03 降 ⚠️ | [`evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt`](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)：`[EXT2_64] Verify read`、`[S4] mkdir/write-read/getdents-nonroot PASS`；32 位契约见 [`vfs-contract-2026-11-30/README.md`](vfs-contract-2026-11-30/README.md) |
| USB 存储 / 挂载读写 | USB Mass Storage、BOT、READ10/WRITE10、`usb mount/umount` | [`p03-usb-mount-2026-11-30/README.md`](p03-usb-mount-2026-11-30/README.md)；残余边界见 `evidence-open02-*` |
| 驱动签名 | kmod 签名校验、未签名模块拒绝 | [`p06-kmod-sign-2026-11-30/README.md`](p06-kmod-sign-2026-11-30/README.md)、`boot64-protect-serial.txt` |
| 桌面视觉 / 窗口 / 锁屏 / 终端 | 纸墨桌面、锁屏、登录、终端、天气卡、1920×1080 | [`evidence-showcase-0.63.0/README.md`](evidence-showcase-0.63.0/README.md)、[`desktop-visual-baseline-2026-11-28-100pct/`](desktop-visual-baseline-2026-11-28-100pct/) |
| 桌面 GUI 交互 | Settings、电源菜单、Accounts、锁屏、终端 | [`evidence-desktop-gui-2026-11-18/REPORT.md`](evidence-desktop-gui-2026-11-18/REPORT.md) |
| 中文字体 / 输入法 | GB2312 字体、拼音输入、候选条、词频 | [`ime-m3-2026-11-28/`](ime-m3-2026-11-28/)、[`ime32-m6-2026-11-30/`](ime32-m6-2026-11-30/)、[`font-m5-2026-11-29/`](font-m5-2026-11-29/) |
| 壁纸布局 | 五种壁纸布局、1920/2560 几何适配 | [`wallpaper-layouts-2026-11-28/`](wallpaper-layouts-2026-11-28/)；2560×1600 内存极限压测未留存，`OPEN_BUGS.md` N-1 保持开放 |
| 电池 / ACPI / AML | SMBIOS 电池、ACPI AML、EC 字段、`_PSR/_GLK` | [`evidence-battery-2026-11-27/README.md`](evidence-battery-2026-11-27/README.md)、[`evidence-aml-compat-2026-11-27/`](evidence-aml-compat-2026-11-27/) |
| TLS 1.2 客户端（探针级） | `tls12` ClientHello / ServerHello 解析、TCP 建连 | [`evidence-desktop-gui-2026-11-18/REPORT.md`](evidence-desktop-gui-2026-11-18/REPORT.md) 第 4 节：`tls12: ServerHello parsed OK`，`serial/tls12-probe.txt` |
| TLS 1.2 完整握手 / 加密 GET | 证书链、SAN/信任锚校验、RSA 密钥交换、AES-GCM、双向 Finished、`HTTP/1.0 200` | [`evidence-p1-tls12-e2e-2026-12-02/README.md`](evidence-p1-tls12-e2e-2026-12-02/README.md)：`serial.log` 含 `[TLS-E2E] TLS1.2 端到端通过`、`cipher=0x9c`、`解密响应正文 1692 字节`；复跑入口 `tools/tls12_e2e.sh` |
| HTTPS GET 路由（P1-3） | `net64_http` 解析 `https://`/默认 443，`https` 分支调 `tls12_client_run`；真实加密 GET 经 HTTP 路由 `status=200 bytes=1690`；shell `https` 返回 `HTTP 200, 1644 bytes` | [`evidence-p1-https-2026-12-02/README.md`](evidence-p1-https-2026-12-02/README.md)：`serial-selftest.txt` 含 `[HTTP-E2E] HTTPS GET 通过 status=200`，`shell-https.txt` 含 `https: HTTP 200, 1644 bytes`；`gate64.log` 整体 `GATE64: PASS` |
| SYS-04b POSIX 长尾 | `link/readlink`（ext2_64 硬链接 + 快速符号链接）、`mlock`（逐页映射校验 + P1-4 `PAGE_LOCKED` 锁定位）、`madvise`（NORMAL/WILLNEED 等；P1-4 接 `MADV_PAGEOUT`）、`sigprocmask`（进程屏蔽字 + fork 继承）、`prlimit64`（只读真实容量）、`mremap`（原地收缩 + MAYMOVE 复制）、`sa_mask`（handler 期间叠加、`rt_sigreturn` 恢复）；`vfork/set_robust_list/rseq` 仍 ENOSYS | [`evidence-sys04b-sa-mask-2026-12-05/README.md`](evidence-sys04b-sa-mask-2026-12-05/README.md)：shell UP/SMP2 均含 `[SYS04B] RESULT: PASS`（67 项断言），`gate64.log` 整体 `GATE64: PASS`；[`evidence-sys04b-mremap-2026-12-05/README.md`](evidence-sys04b-mremap-2026-12-05/README.md) 为 mremap 阶段证据 |
| P1-4 进程页换出 / 换入 | `memory_pressure` 压力等级 1/2 换出当前用户页；`MADV_PAGEOUT` 确定性触发；用户态缺页换入；fork 前 materialize、退出释放槽；`mlock` 锁定位跳过 | [`evidence-p1-4-swap-2026-12-05/README.md`](evidence-p1-4-swap-2026-12-05/README.md)：shell UP/SMP2 均含 `[SWAP] RESULT: PASS`（33 项断言），`gate64.log` 整体 `GATE64: PASS`，`gate-full.log` 末行 `GATE: PASS` |
| 事件日志 | 事件环、`journal`、logd 日期落盘 | [`evidence-open05-2026-11-26/`](evidence-open05-2026-11-26/) |
| 服务监督 | 失败→退避→重试→healthy、`service list/status` | [`evidence-open06-2026-11-26/`](evidence-open06-2026-11-26/) |
| 安全能力句柄 | 进程凭据、capability 句柄、ring3 `disk_read` 拒绝 | [`sec04-capability-2026-11-30/`](sec04-capability-2026-11-30/) |
| 布局审计 | shared 双侧收录、无 shared→arch 反向依赖、0 error | [`evidence-layout-2026-11-26/layout-audit-report.md`](evidence-layout-2026-11-26/layout-audit-report.md) |

## 未登记为运行证据的条目

- `gfx_algo`、`window64`、`security64`、`kernel_contracts` 等影子/壳实现没有运行证据，已在 `OVERVIEW/KERNEL` 标 ⚠️ 或“不作为当前实现”。
- `sigprocmask`、`link/readlink` 已由 SYS-04b 接通（`readlink` 仅快速符号链接，`prlimit64` 只读快照）；仍在 ✅ 范围外的明确 ENOSYS 为 `vfork/set_robust_list/rseq`；`mremap` 已部分实现，`sa_mask` 已生效。`chdir` 已由 SYS-04a 接通，socket 组已由 SYS-01 接本机 loopback，`mount/umount` 已由 VFS open/mount 接 boot ext2 别名，HTTPS GET 路由已由 P1-3 接通，见上表。
- `DOC-03` 降为 ⚠️ 且暂无 64 位运行证据的：自动扩展、三区制挂载、RTL8139、AHCI、AC97、EHCI、XHCI、USB HID、2.4G 无线 HID、SMEP、SMAP、brk NX、CSPRNG（仅初始化）、PS/2 鼠标（仅初始化）、系统设置（部分）、mbrtool、hello_linux。32 位 KUnit/32 位回归不能替这些条目恢复 64 位 ✅。
