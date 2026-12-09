---
title: HepuOS 全仓现状审计（2026-12-01）
status: active
sys_version: 0.65.0
updated: 2026-12-01
owner: status
source_of_truth: null
---

# HepuOS 全仓现状审计（2026-12-01）

审计对象：`main` @ `4e2b2e2`（`fix: shell 交互 stdin、时间与命令回归`），工作区干净。  
审计方式：全量清单 + 全量静态扫描 + 关键链路逐段人工核对；不是逐行抄读 53 万行。  
结论口径：**源码存在、编入构建、从启动/syscall/UI 可达、有运行证据，四层同时成立才算“可用”。**

## 0. 先回答：不是“都实现了”，也不是“都没实现”

上一轮把四个层次混成了一句话，这是表述错误：

1. **源码存在**：文件写了，甚至有完整函数体；
2. **编入构建**：Makefile 里有它；
3. **调用链接线**：启动链、syscall 表或 UI 真的会走到它；
4. **运行验收**：自动化或手工运行证明它工作。

这四层在 HepuOS 里大量错位：

- `clone` 是真实现，`OVERVIEW.md` 却写“ENOSYS”——**文档低估了代码**；
- `VFS64` 已经编入并承接大部分路径读写，`OVERVIEW.md` 却写“不在 64 位构建”——**文档低估了代码**；
- `socket64.c` 有真实 socket 对象和 TCP 调用，但 syscall 层用的是同文件 `static` 假桩——**代码存在，但没接线**；
- `hepu_exec` 能创建进程并运行 ELF，内核 shell 和桌面都在用，但 `SYS_EXECVE` 只加载 ELF 后返回入口点——**能力存在，但 ABI 没接线**；
- 37 个 syscall 只返回常量，`SYSCALL_ABI.md` 却按“已注册即已实现”生成——**文档把表项当功能**；
- `GATE: PASS` 只启动 32 位 QEMU，64 位只编译——**门禁把“编译通过”当“运行时通过”**。

所以：**不是“功能都实现了还在重做”，也不是“全都没实现”；是文档把不同层混成了 ✅/❌，导致既重复劳动，又放过假完成。**  
这次审计把每条能力拆层记录，后续规划也按层验收。

## 1. 审计规模与硬指标

| 项 | 实测 |
|---|---|
| 文档 | 226 篇 Markdown / 99,887 行 |
| 源码/头/汇编 | 1,413 个 / 530,834 行（`kernel`、`user`、`services`、`tools`，含 `kernel/shared`） |
| 现行文档 / 历史文档 | 166 / 60 |
| 现行文档中有 frontmatter | 67；99 篇没有 `sys_version/status` |
| 32 位编入 `.c` | 510 个（`kernel` 下 642 个 `.c` 的子集） |
| 64 位编入 `.c` | 169 个（`kernel/arch/x86_64/Makefile` 的 `C_SOURCES`） |
| 64 位目标文件 / 全局 `T` 符号 | 202 个 / 2,326 个 |
| 跨目标文件无引用的全局 `T` | 822 个（35.3%，含回调/内部辅助的假阳性，只能当上界指标） |
| syscall 宏 / dispatch 表项 | 154 个 `SYS_` 宏 / 109 个 `[SYSCALL_]` 表项 |
| 纯返回桩 | 37 个已注册 syscall 的函数体只有 `(void)` + 单条 `return` |
| 已确认死代码/仅初始化模块 | 8 个文件、至少 2,132 行编进 64 位内核但核心功能无调用方 |

目录规模：`arch/x86_64` 180 文件 / 84,563 行；`arch/x86` 140 / 80,022；`shared` 58 / 25,772；`drivers` 66 / 19,975；`net` 44 / 15,020；`fs` 32 / 10,536；`sched` 72 / 24,443；`security` 7 / 2,396；`kunit` 59 / 13,901；`user` 132 / 23,106；`services` 16 / 3,040；`tools` 203 / 41,069。

**64 位不是 32 位的等量移植**：169 个 C 源对 510 个 C 源，很多 32 位功能在 64 位没有对应实现，或者只有旧的 native 桩。这个差距是后面所有“64 位为什么不行”的结构性原因。

## 2. 门禁事实：`GATE: PASS` 的真实覆盖范围

当前重跑 `tools/gate.sh` 结果 `GATE: PASS`，日志 `/tmp/gate_audit_2026-12-01.log`：

- 32/64 构建 0 error；
- VFS 跨启动 PASS；
- 带盘冒烟 `p3-security` 2 passed / 0 failed / 0 skipped；
- kunit 连续 3 次 `ALL PASS`，但每次只显示 **2 passed**。

但脚本第 38 行固定 `ELF=build_v250/kernel.elf`，第 115 行启动 `qemu-system-i386`；64 位只执行 `make -C kernel/arch/x86_64`。`verify_p1p3.sh`、`smoke32.sh` 也都是 32 位。

64 位还有三处“自检默认关闭”：

- `kernel/arch/x86_64/Makefile` 不含 `kernel/kunit`，`shell64` 没有 `ktest`；
- `kernel/kernel_main_64.c:989` 的 `HEPU_BOOT_SELFTEST` 默认关闭；
- `kernel/arch/x86_64/shell64.c:3708` 的 `autostart_selftest = 0`。

**结论：`GATE: PASS` 能证明 32 位主线，不能证明 64 位 shell/桌面/fork/网络/文件系统。** 64 位当前没有自动运行时门禁，这是最大的系统性风险。

## 3. 四层状态矩阵（关键能力）

图例：✅ 成立；⚠️ 部分成立；❌ 不成立；— 不适用。

| 能力 | 源码 | 编入 64 位 | 调用链 | 运行证据 | 判定 |
|---|---|---|---|---|---|
| 32 位内核/桌面 | ✅ | — | ✅ | `gate.sh` PASS | 可用 |
| 64 位启动/桌面 | ✅ | ✅ | ✅ | 手工 QEMU 截图 | 可用，无自动门禁 |
| 64 位 fork/COW/SMP2 | ✅ | ✅ | ✅ | `forktest`、SMP2 日志 | 可用 |
| 64 位 `clone` 用户线程 | ✅ | ✅ | ✅ | 代码默认启用，单核线程证据有限 | 部分可用 |
| 64 位 `hepu_exec`（spawn 语义） | ✅ | ✅ | ✅ | 内核 shell、桌面 | 可用，但不是 POSIX `execve` |
| `SYS_EXECVE` | ✅ | ✅ | ❌ | ❌ | 名义实现 |
| `SYS_WAITPID` | ✅ | ✅ | ✅ | 仅 SMP2 通过 | UP 卡死 |
| VFS64 路径级读写/stat/目录 | ✅ | ✅ | ✅ | VFS 跨启动、手工 | 部分可用 |
| VFS 节点 open/close、mount/umount | ⚠️ | ⚠️ | ❌/部分 | ❌ | 不完整 |
| ext2 读写 | ✅ | ✅ | ✅ | 手工 | 基础可用，目录满不扩展 |
| TCP/HTTP/DHCP | ✅ | ✅ | ✅ | 手工端到端 | 可用 |
| socket syscall | ✅ 真实 + 假桩 | ✅ | ❌ | ❌ | 名义实现 |
| TLS 1.2 客户端 | ✅ | ✅ | 仅 `tls12` shell | E2E selftest | 可用；2026-12-02 后续已接 `net64_http` HTTPS GET（`docs/status/evidence-p1-https-2026-12-02/`） |
| 动态链接 P1-7 | ✅ | ✅ | ✅ | 曾经有，现崩溃 | 回归，不是完成 |
| epoll/eventfd/futex | ✅ | ✅ | ✅ | 代码与手工 | 可用 |
| 37 个纯桩 syscall | ✅ | ✅ | ✅ 注册 | ❌ | 假成功 |
| `security64` 安全层 | ✅ | ✅ | ❌ | ❌ | 死层 |
| `kernel_contracts` 契约层 | ✅ | ✅ | ❌ | ❌ | 死架构 |
| `window64` 窗口管理 | ✅ | ✅ | 仅 init | ❌ | 壳 |
| `gfx_algo` 抗锯齿抽象 | ✅ | ✅ | ❌ | ❌ | 影子实现 |
| `lib_shared`/`debug_shared` | ✅ | ✅ | ❌ | ❌ | 影子实现，文档自己警告不要接 |

## 4. 关键发现

### P0-1 `SYS_EXECVE` 不是 exec，只是 ELF 加载器

`kernel/arch/x86_64/syscall64_full.c:2118-2227`：

- 读文件、`elf64_verify`、取入口、`elf64_load`、尝试 `PT_INTERP`；
- 尾句 `execve() ELF loaded successfully (jump pending)`，然后 `return entry`；
- **不切换地址空间、不创建/替换进程、不建用户栈、不跳用户态**；
- `argv`/`envp` 被 `(void)` 掉，根本没有参数传递；
- 失败路径中 `elf64_verify` 失败会漏 `elf_buffer`；成功路径漏 `loaded`；`PT_INTERP` 分支的 `interp_buf` 也没有释放。单次 2MB 级，反复 exec 会累积。

已有能力不在这个函数里：`user_process.c:2360` 的 `hepu_exec` → `uproc_exec_impl`（`:2266`）会 `uproc64_load_image`、`user_process_create_elf`、映射解释器、切用户态；内核 shell `exec` 和桌面启动器都在用。它也不是原地替换，而是“创建新进程 + 切换 + 等返回”的 spawn 语义。

实测（`/tmp/p3shell_smp2.ser`）：

```
[SYSCALL] fork() created child pid: 4
[SYSCALL] execve() called: /bin/hello.elf
[SYSCALL] execve() read 6904 bytes
[SYSCALL] execve() entry point: 0x40000320
[SYSCALL] execve() ELF loaded successfully (jump pending)
Command not found: hello
[SYSCALL64] Process exited with code 1
```

**判定：外部 ELF 运行能力存在；POSIX `execve` 不存在。** 这不是“功能没做”，是“既有能力没接到 ABI”。

### P0-2 `-smp 1` 的阻塞 `waitpid` 会卡死

`syscall64_full.c:785`：`pid > 0 && !WNOHANG` 时循环调用 `process64_waitpid`，失败返回 `-11` 就用 `__asm__ volatile("pause")` 关中断自旋。注释明确写“跨核：子进程在 AP 上独立推进”。

- `-smp 2`：子进程可被 AP 调度，父进程能等到 ZOMBIE，`forktest` 拿到 `status=7`；
- `-smp 1`：子进程永远得不到调度，父进程永远等不到，IRQ 关闭，整机卡死。

**判定：阻塞 `waitpid` 只在 SMP2 成立；UP 不成立。** 只测双核会把这个问题漏掉。

### P0-3 socket 是“真实实现被 `static` 假桩遮住”

`syscall64_full.c:862-921` 的 syscall 层：

- `sys_socket` 返回固定 `10`；
- `sys_connect` 返回 `0`；
- `sys_sendto` 返回 `len`；
- `sys_recvfrom` 返回 `0`；
- `sys_accept` 返回 `-1`；
- `bind/listen/setsockopt/getsockopt` 返回 `0`。

`kernel/arch/x86_64/socket64.c` 里另有全局 `sys_socket/sys_connect/sys_send/sys_recv/...`，`nm --defined-only build_x86_64/socket64.o` 可见 `T sys_socket`；但 `syscall64_full.c` 里同名 `static` 函数优先，`socket64.o` 的真实函数没有外部引用。`socket64_init` 只在 `kernel_main_64.c:1310` 初始化池，套接字 API 没有接上。

`socket64.c` 本身也不是完整 TCP socket：`connect` 调 `tcp64_connect` 后直接标 `CONNECTED`，UDP `send` 直接返回 `len`，`accept` 返回未连接对象。但 TCP 协议栈 `tcp64_connect/send/recv` 是现成的，接线是可行的。

**判定：`OVERVIEW.md:160`、`ROADMAP.md:156` 的 socket ✅ 不成立。** 这是“实现存在、调用链断裂”，不是“没有 socket 代码”。

### P0-4 37 个已注册 syscall 是纯返回桩

`syscall64_full.c` 的 100 个 `static sys_*` 定义中，37 个已注册项函数体只有 `(void)` + 单条 `return`；另有 1 个未注册的 `sys_ppoll` 也是纯返回桩。典型：

| 调用 | 实际返回 | 后果 |
|---|---|---|
| `chdir` | `0` | 当前目录不变，仍为 `/` |
| `dup` / `dup2` / `dup3` | 原 fd / newfd | 没有复制 fd 表项，关闭一个影响另一个 |
| `socket` / `connect` / `sendto` / `recvfrom` | `10` / `0` / `len` / `0` | 假连接、假发送、假接收 |
| `accept` / `socketpair` | `-1` | 显式失败，但不是 `ENOSYS` |
| `wait4` | `0` | 不回收子进程，glibc `waitpid` 可能走这里 |
| `rt_sigreturn` | `0` | 信号处理函数返回时上下文不恢复，可能直接崩 |
| `creat` | `3` | 文件没创建，却返回一个 fd |
| `link` | `0` | 没有硬链接 |
| `getpgrp` | `1` | 固定进程组 |
| `vfork` | `0` | 父子继续跑同一上下文，语义错误 |
| `select` | `0` | 永远“超时”，不等待 |
| `mlock` / `madvise` | `0` | 没做内存操作，但调用方以为成功 |
| `ioctl` | `0` | `TIOCGWINSZ` 等全部假成功 |
| `set_tid_address` | `100` | 固定 TID 地址 |
| `set_robust_list` / `rseq` | `0` | 没注册，调用方以为成功 |
| `readv` | `0` | 不读 |
| `sigprocmask` | `0` | 不改变信号掩码 |
| `mremap` / `prlimit64` | `0` | 不移动、不设置 |
| `readlink` | `0` | 不返回目标 |
| `fcntl` | `0` | 函数签名甚至是 `sys_fcntl(void)`，完全忽略参数 |
| `clock_nanosleep` | `0` | 立即返回，不睡 |

37 个里 35 个返回非负值，只有 `accept/socketpair` 返回 `-1`。**“假成功”比 `ENOSYS` 更危险**：调用方无法区分“已完成”和“没实现”，会继续用错误状态。

同时：154 个 `SYS_` 宏与 109 个 dispatch 表项不是 1:1 映射——有 `SYSCALL_*` 别名、有未注册的 Hepu 私有号；不能从宏数量推出可用数。109 个表项里只有 72 个不是纯桩，而这 72 个也并非全部完整（`execve`、`waitpid`、socket 都是部分实现）。

### P0-5 64 位没有运行时门禁

见第 2 节。`GATE: PASS` 只覆盖 32 位；64 位只有编译。`ROADMAP` 的 P1-7 动态链接 ✅、socket ✅、execve/waitpid ✅，都没有被门禁抓住。

### P0-6 动态链接 P1-7 是回归，不是完成

`ROADMAP.md:48` 写 `exec /bin/glibchello.elf` 端到端输出 `Hello, World!`；`docs/planning/EPOLL_REGRESSION_2026-11-18.md:36-58` 记录同一 `/bin/glibchello.elf` 在 `uname` 后触发 `vector=0x8` 双重错误（`rip=0x1001C5`、`cs=0x8`、`rsp=0xF000FF53`），`gui_test.py --scenario dyn` 未取得输出。

**判定：P1-7 必须重新打开。** 历史验收过，不等于当前 HEAD 过。

### P1-1 时间语义三套，且都不符合 POSIX

- `sys_time`（`:1802`）返回 `rtc64_seconds_since_midnight()`：0–86400 的“当天秒数”，不是 Unix epoch；
- `sys_gettimeofday`（`:768`）用 `pit64_get_ticks()`：开机以来毫秒折算的秒/微秒，不是墙钟；
- `sys_clock_gettime`（`:1310`）同样忽略 `clockid`，返回 uptime；
- `rtc64_get_timestamp()`（`rtc64.c:192`）从 2000 年起算，不是 Unix epoch。

后果：shell 的 `date/time` 能显示 `HH:MM:SS`，但 glibc 的 `time()`、`gettimeofday()`、`clock_gettime(CLOCK_REALTIME)` 语义全错；任何依赖时间戳的程序、日志、HTTP `Date`、证书外部校验都会得到错误值。TLS 客户端因为改用 RTC 年月日字段做证书有效期，才没有立刻暴露。

### P1-2 VFS 文档口径完全漂移

`OVERVIEW.md:140` 和 `:369` 都说“VFS 不在 64 位构建”；实际 `kernel/arch/x86_64/Makefile` 编入 `vfs64.c`、`vfs64_ext2.c`、`vfs64_dev.c`。`read/write/pread/stat/open/readdir/getdents/unlink/mkdir/rmdir` 大部分已走 VFS 路径，未命中回退 ext2。

但也不是“全部完成”：

- `fs_open_sys.c` 只做 `vfs64_lookup` + `vfs64_create`，没有走节点 `open` 钩子；`vfs64_open` 只被 `vfs64_read_path/write_path` 内部调用；
- 64 位 dispatch 没有注册 `SYS_MOUNT/SYS_UMOUNT`，README 的 `mount/umount` 对 64 位不成立；
- `docs/design/VFS64.md:145` 还写“open 不存在文件仍分配 fd”，实际已改为先 `vfs64_lookup`、不存在返回 `ENOENT`；
- `ext2_64.c:1101` 目录满直接 `return -1`，不分配新目录块；`ext2_fsck64.c:277-282` 的块指针检查是空循环，只查 `i_links_count`。

**判定：VFS 真实状态是“路径级 part OK，节点 open/close 与 mount/umount 不完整”，既不是“不在构建”，也不是“全部完成”。**

### P1-3 `security64`、`kernel_contracts` 是死层

`kernel/arch/x86_64/security64.c:227 sec_init` 在 64 位启动链没有调用；32 位 `kernel/arch/x86/init_sequence.c:337` 调的是 `kernel/security/security.c` 的另一套 `sec_init`。`domain64` 是 QoS 域表，不是访问控制。也就是说：32 位有 `[SEC] sec_init done`，不等于 64 位安全层生效。

`kernel_contracts.c:14 kernel_get_contracts` 定义 `pmm_ops/vmm_ops/syscall_ops/process_ops` 契约表，但 `kernel_contracts.h` 只被 `kernel_contracts.c` 自己 include；`kernel_get_contracts` 零调用方，`pmm64.c:463 pmm64_get_ops` 也零调用方。`KERNEL.md:42-48` 把“每个子系统只暴露 xxx_ops”写成既定模式，实际模块全部直接函数调用。

**判定：`security64` 500 行未初始化；`kernel_contracts` 114 行零调用。不是“实现了一半”，是“设计目标被写成了现状”。**

### P1-4 桌面文档路径失真，多个模块是壳

- `OVERVIEW.md:171` 把桌面 ✅ 指向 `hepushell.c`；该文件不存在。当前是 `desktop64.c` + `shared/desktop/hpdesk.c`。`ROADMAP.md:144/145/47`、`KERNEL.md:79` 也沿用这个不存在的路径。
- `OVERVIEW.md:170` 把窗口管理 ✅ 指向 `window64.c`；`window64_init` 在 `kernel_main_64.c:1319` 被调用，但 `window64_create/draw_all` 无调用方，64 位窗口管理走 `hs_ui`/`hpdesk`。
- `OVERVIEW.md:169` 把抗锯齿 ✅ 指向 `gfx_algo.c`；`shared/gfx/gfx_algo.c` 编了但调用方为 0，实际 AA 走 `vg64`/`gfx64`。`UNIFIED_SOURCE_TREE.md:165-205` 自己就写了“三个编了但没接上的实现”，并警告 `lib_shared` 是逐字节循环、不要替换热路径 `memcpy`。
- `security64`、`kernel_contracts`、`window64`、`gfx_algo`、`lib_shared`、`debug_shared`、`socket64` 真实 API、`appstore64` 仅 init：8 个文件、至少 2,132 行编进 64 位内核，核心功能无调用方或仅初始化。

**判定：不是“窗口/桌面没做”，是“文档指向了错误的落点，真正的实现用了另一套名字”。** 这也是“看起来像重复劳动”的一个来源。

### P1-5 XTEA/XTS 页级加密没有在用

`OVERVIEW.md:186` 说 XTEA+XTS 页级加密为在用路径。实际 `crypto_encrypt_page/decrypt_page/encrypt_xts/decrypt_xts/encrypt_ecb/decrypt_ecb/generate_key/set_tweak_key` 全仓 0 调用方，`crypto_init` 0 调用方；只有 `crypto_selftest` 在 32 位 `kernel_init.c:153` 跑。64 位 `crypto_init_core` 被调用，但只初始化 CSPRNG。

**判定：有算法代码和自测，没有页加密路径。** README 没把这条写成主卖点，但 OVERVIEW 的 ✅ 不成立。

### P2-1 文档元数据与正文双重过期

- 226 篇里 60 篇是 `history/`，166 篇现行；现行里 99 篇没有 frontmatter；
- `OPEN_BUGS.md` 1,216 行是历史流水，不是可执行的 open list；
- 文档代码路径引用扫描（现行 166 篇，仅统计以 `kernel/`、`user/`、`tools/`、`docs/`、`shared/` 等开头且存在的路径）发现 236 个缺失/漂移引用；因存在“相对 `kernel/`”写法，不能全判错，但 `hepushell.c`、`window64.c`、`gfx_algo.c`、`hpet` 等已确认是实际错误；
- 过期主要发生在正文，不是元数据：有元数据的现行文档基本是 0.63.0。

**判定：文档不是可靠事实源；需要“状态层”而不是再写一篇长文。**

### P2-2 文档虚假的系统性来源在生成器

`tools/gen_syscall_doc.py:9` 明确写“表格 `[SYSCALL_xxx] = wrap_yyy` —— 已注册即已实现”；`:104` 生成标题“已注册（已实现）系统调用”；`:139` 只把 `epoll_create/epoll_ctl/epoll_wait/eventfd2` 列为“注册了但实现是桩”，而这四个现在已是真实现。

生成器没有函数体语义检测，所以 `SYSCALL_ABI.md` 把 37 个纯桩也标成“已实现”。这不是个别手误，是**文档生成规则错误**；不修生成器，下一版还会复发。

## 5. 文档说法 vs 代码事实（对照表）

| # | 文档说法 | 代码事实 | 判定 |
|---|---|---|---|
| 1 | `ROADMAP.md:48` P1-7 动态链接 ✅，端到端 `Hello, World!` | `EPOLL_REGRESSION` 记录 `glibchello.elf` `vector=0x8` double fault；`gui_test.py --scenario dyn` 无输出 | 回归，重新打开 |
| 2 | `OVERVIEW.md:160`、`ROADMAP.md:156` Socket ✅ | syscall 层 `static` 假桩；`socket64.c` 真实 API 无外部引用 | 虚报 |
| 3 | `OVERVIEW.md:140/369` VFS 不在 64 位构建 | 64 位编入 `vfs64*.c`，路径读写已走 VFS | 过期低估 |
| 4 | `OVERVIEW.md:184` clone ENOSYS | `sys_clone` 默认启用 `CLONE_VM` 用户线程，`uthread_create` 共享 PML4 | 过期低估 |
| 5 | `ROADMAP.md:153-156` fork/execve/exit/waitpid、pipe/ioctl/kill/sigaction/sigprocmask ✅ | execve 只加载返回；waitpid UP 卡死；ioctl/sigprocmask 纯桩 | 部分虚报 |
| 6 | `OVERVIEW.md:169` 抗锯齿 ✅ 指向 `gfx_algo.c` | `gfx_algo` 0 调用方；实际 AA 走 `vg64`/`gfx64` | 死路径 |
| 7 | `OVERVIEW.md:170` 窗口管理 ✅ 指向 `window64.c` | 仅 `window64_init` 被调；`create/draw_all` 无调用方 | 壳 |
| 8 | `OVERVIEW.md:171` 桌面 ✅ 指向 `hepushell.c` | 文件不存在；实际 `desktop64.c` + `hpdesk.c` | 路径错 |
| 9 | `OVERVIEW.md:186` XTEA/XTS 页级加密在用 | 8 个页加密 API 0 调用方；`crypto_init` 0 调用方 | 虚报 |
| 10 | `KERNEL.md:42-48` 子系统只暴露 `xxx_ops` 契约 | `kernel_contracts` 零调用；模块直接函数调用 | 设计目标当现状 |
| 11 | `SYSCALL_ABI.md:18` 已注册（已实现） | 37 个纯桩；生成器规则“注册=实现” | 系统性虚报 |
| 12 | `VFS64.md:145` open 不存在文件仍分配 fd | 实际先 `vfs64_lookup`，不存在返回 `ENOENT` | 过期细节 |
| 13 | README `mount/umount`、64 位文件系统 | 64 位 dispatch 无 `SYS_MOUNT/SYS_UMOUNT` | 64 位不成立 |
| 14 | `KERNEL.md:146` epoll/eventfd2 是桩 | `epoll64.c` 已真实实现 | 过期低估 |
| 15 | README 109 个系统调用表项 | 109 项是数量事实，不等于 109 个可用 | 口径误导 |
| 16 | README glibc 动态链接可跑部分 PIE | 当前 `/bin/glibchello.elf` double fault | 当前不成立 |

## 6. 真正可用、下一阶段不要重做的能力

这些是有证据的资产：

- **32 位主线**：`gate.sh` PASS；VFS 跨启动；`p3-security` 2/2；kunit 连续 3 次 `ALL PASS`（每次 2 个用例）。
- **64 位启动/桌面**：QEMU 1920×1080 桌面、锁屏、终端、`exit` 回锁屏；PS/2 与 XHCI boot/non-boot HID、热插拔有截图证据。
- **64 位 shell 内置命令**：`help/pwd/ls/cat/echo/pid/time/uname/date/sleep/clear/exit` 已通过；`pid` 返回 100，`date/time` 能显示时间。
- **64 位 fork + COW + 私有 PML4**：SMP2 `forktest` 父进程拿到 `status=7`；跨核 fork 用户态状态覆盖已修。
- **64 位 clone 用户线程**：`sys_clone` 默认启用，要求 `CLONE_VM`，共享 PML4，不是 ENOSYS 桩。
- **VFS64 路径级**：`read/write/pread/stat/open/readdir/getdents/unlink/mkdir/rmdir` 大部分已接，未命中回退 ext2。
- **TCP/HTTP/DHCP/DNS**：e1000 上端到端可用；`tls12` shell 能跑真实 TLS 1.2 客户端（`TLS_RSA_WITH_AES_128_GCM_SHA256`），`TLS_E2E_SELFTEST=1` 下对 `openssl s_server` 完成握手并收 `HTTP/1.0 200`。
- **epoll/eventfd/futex**：`epoll64.c` 真实 `epoll_create/ctl/wait`、`eventfd2`、`pselect6`；`futex` 真实等待/唤醒。
- **32 位账户认证**：`/account.conf` + SHA-256，锁屏/改密闭环有证据；32 位 kheap 主链已修。
- **共享桌面**：32/64 共用 `hpdesk` 注册表/绘制路径，不是两套 UI 重写。

**规划的第一原则：这些不要重写。** 要重写的是“没接线的 ABI”和“假成功”，不是已经跑通的桌面、fork/COW、VFS 路径层、TCP 栈、TLS 客户端。

## 7. 风险排序

| 级别 | 问题 | 为什么先修 |
|---|---|---|
| P0 | 64 位无运行时门禁 | 所有 64 位回归都不可见；`GATE: PASS` 会继续误导 |
| P0 | `SYS_EXECVE` 只加载不跳转 | 外部命令、glibc `execve`、`system`、`posix_spawn` 全断 |
| P0 | `-smp 1` 阻塞 `waitpid` 卡死 | 单核是默认/最常见配置；双核测试会漏 |
| P0 | 37 个 syscall 假成功 | 调用方拿到错误状态继续跑，比 ENOSYS 更难查 |
| P0 | socket 假桩 | 网络应用“能编译、能调用、不能通信” |
| P0 | P1-7 动态链接回归 | 对外宣称的 glibc 兼容性当前不成立 |
| P1 | 时间 ABI 错误 | 所有时间戳/日志/HTTP Date/证书外部校验错 |
| P1 | VFS open/close、mount/umount 不完整 | 文件语义和挂载能力不完整 |
| P1 | `security64`/`kernel_contracts` 死层 | 安全/架构文档与运行事实不符 |
| P1 | 死模块与文档错误落点 | 继续制造“实现过了”或“没做”的误判 |
| P2 | ext2 目录扩展、fsck 深度 | 基础可用，但边界一到就失败 |
| P2 | 文档元数据/历史流水 | 事实源不可信，重复审计成本高 |

## 8. 复现与证据

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os

# 门禁（只跑 32 位 QEMU）
bash tools/gate.sh
tail -30 /tmp/gate_audit_2026-12-01.log

# 64 位只编译
make -C kernel/arch/x86_64 -j2

# 关键事实
grep -n 'jump pending\|return entry' kernel/arch/x86_64/syscall64_full.c
grep -n 'pause' kernel/arch/x86_64/syscall64_full.c
nm --defined-only build_x86_64/socket64.o | grep ' T sys_'
nm -u build_x86_64/syscall64_full.o | grep socket   # 预期看不到对 socket64 真实 API 的引用
grep -c '^#define SYS_' kernel/include/syscall.h
grep -c '^[[:space:]]*\[SYSCALL_' kernel/arch/x86_64/syscall64_full.c
```

关键日志/镜像：

- `/tmp/gate_audit_2026-12-01.log`：`GATE: PASS`，32 位 QEMU；
- `/tmp/p3shell_smp2.ser`：SMP2 外部 `hello` 失败，`Command not found`；
- `/tmp/p3shell_final3.ser`：shell 内置命令回归，`PID: 100`、`ls/time/exit`；
- `/tmp/hepu_shell_final3.img`：最终 shell 测试镜像；
- `/tmp/p3shell_final_exit.png`：`exit` 后回锁屏。

## 9. 审计边界

- 没有逐行阅读 530,834 行源码；做的是 226 篇文档全量扫描、1,413 个源码/头/汇编文件清单与构建比对、64 位 2,326 个全局符号引用图、37 个桩的函数体分类、20+ 个关键文件逐段核对。这个口径可复现，但不等于“每一行都人工读过”。
- 运行结论来自已有 QEMU 日志/截图与本轮门禁重跑；没有真机验证。
- 文档路径引用扫描的 236 个缺失项包含“相对 `kernel/`”写法造成的假阳性；只有 `hepushell.c`、`window64.c`、`gfx_algo.c`、`hpet` 等已逐项确认。
- 822 个“跨目标文件无引用”的全局符号含回调/内部辅助假阳性，只能当上界指标，不能当死代码精确数；2,132 行是 8 个已逐项核对模块的合计，不含全部可疑符号。

---

**一句话：HepuOS 的真实基础比文档的 ✅ 窄，但比“全都没做”宽。当前最该做的不是再写新功能，而是把已有能力接上 ABI、把假成功改成真失败、把 64 位拉进自动门禁，然后才谈下一阶段功能。**
