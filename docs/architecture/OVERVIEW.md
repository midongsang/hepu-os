---
title: OVERVIEW
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: architecture
source_of_truth: kernel/arch/x86_64/Makefile
supersedes: null
---

# 赫普OS 系统架构设计文档（64位实况）

> 本文档以 `kernel/arch/x86_64/Makefile` 中 **实际编入的 C_SOURCES/ASM_SOURCES** 为唯一事实源。
> 源码在仓库但未编入 Makefile 的模块一律标注「不在 64 位构建」，不再伪装 ✅。

---

## 一、系统概述

赫普OS（Hepu OS）当前为 **x86_64 单体内核**架构，C 语言核心 + 汇编入口 + 无 Rust 用户态打包（源码在 `user/rust/` 但未接入 `user/Makefile` 与镜像脚本）。
内核单体直链驱动、网络栈、文件系统、图形桌面，不走微内核 IPC 路线。

| 项目 | 值 |
|------|-----|
| 当前版本 | 正式发布基线 **0.69.1**（`docs/status/VERSIONING.md` frontmatter）；源码 `kernel/include/version.h` 与运行时（引导器页脚 / OOBE / About 窗口）的版本串是 **0.69.3**（候选，尚未打 tag，见 VERSIONING 2026-12-13 说明）；正文中 0.54.6 / 0.64.0 等为历史里程碑 |
| 内核架构 | x86_64 长模式 |
| 编译约束 | -m64 -mcmodel=small -mno-red-zone -ffreestanding -fno-pie |
| 工具链 | gcc / binutils (x86_64 宿主) |
| 内核地址 | 高半区直接映射 KERNEL_DIRECT_BASE = 0xFFFF800000000000 |
| 用户窗口 | [0x40000000, 0x80000000) 隔离私有 PML4 |
| 内存上限 | 2GB 以上支持（stage2 E801 探测，内核 pmm64_init 读 0x90100） |
| 默认图形 | VBE framebuffer（gfx64.c）→ ring3 Hepu Desktop（`/bin/udesk64.elf`，源码 `user/apps/desk_shell`）；启动失败/退出回退 80×25 帧缓冲文本控制台 + shell64 |

> **证据口径（2026-12-02，DOC-03）**：本文每个 ✅ 已逐条对照到可点开的运行证据，矩阵见
> [`docs/status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md`](../status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md)。
> 只有源码落点、32 位证据或初始化日志、没有 64 位运行证据的条目已降为 ⚠️；⚠️/❌ 按当前边界执行。
> 64 位原始串口基线：[`evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt`](../status/evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)。

### 设计理念
- **系统归人，数据归己，自由可控，极致纯净**
- 单体直链，不走微内核 IPC（V0.54 阶段不搞信号量/共享内存/消息队列/互斥锁）
- 安全优先：用户指针逐页校验（`user_access64.c`）、NXE/W^X；SMEP/SMAP 代码已接入但当前 QEMU 未启用，见 DOC-03 矩阵；fork 独立页表 + COW
- 渐进式完善：先最小可用，再逐步完善；**源码存在、编入构建、调用链可达、有运行证据**四层同时成立才算「可用」，Makefile 收录只满足第二层

---

## 二、系统架构

```
┌──────────────────────────────────────────────────────────┐
│                    用户态应用层（ELF64）                    │
│  ┌──────────────┐┌────────┐  ┌──────────┐  ┌────────────┐   │
│  │desk_shell    ││shell64 │  │install64 │  │k2apps 等    │   │
│  │(/bin/udesk64)││        │  │          │  │ELF64 应用   │   │
│  入口：entry_64.S sysretq  trampoline / fork_trampoline_64│
├──────────────────────────────────────────────────────────┤
│                    系统调用层（syscall_handler_64）          │
│  原生号表 syscall_table[SYSCALL_MAX]                       │
│  Linux x86_64 兼容翻译 linux_map[350]（按进程 env_type 判定）│
│  已接入：fork/execve( spawn 语义 )/waitpid/select/creat/dup/    │
│          chdir/getcwd/mount/umount/ioctl/readv/clock_gettime/  │
│          clock_nanosleep/socket 组/...                          │
│  明确 ENOSYS：vfork、set_robust_list、rseq                     │
│  SYS-04b：link/readlink、mlock/madvise、sigprocmask、mremap 已接│
├──────────────────────────────────────────────────────────┤
│                    单体内核层（全部直链 hepu-kernel64.bin）  │
│  ┌────────────┐ ┌─────────────┐ ┌─────────────────┐      │
│  │调度+进程   │ │内存管理      │ │中断+时间        │      │
│  │process64   │ │pmm64/vmm64  │ │irq64/apic64     │      │
│  │fork/COW    │ │user_aspace  │ │pit64/acpi       │      │
│  └────────────┘ └─────────────┘ └─────────────────┘      │
│  ┌────────────┐ ┌─────────────┐ ┌─────────────────┐      │
│  │文件系统    │ │网络协议栈    │ │安全地基        │      │
│  │ext2_64     │ │ARP/IP/ICMP  │ │user_access64    │      │
│  │blk_cache   │ │UDP/TCP/DHCP │ │SMEP+SMAP+NX    │      │
│  │swap64      │ │DNS/HTTP     │ │crypto(XTEA)    │      │
│  │partition   │ │socket64     │                 │      │
│  └────────────┘ └─────────────┘ └─────────────────┘      │
├──────────────────────────────────────────────────────────┤
│                    驱动层（全部编入 Makefile）               │
│  ┌────────────┐ ┌─────────────┐ ┌─────────────────┐      │
│  │存储        │ │网络网卡      │ │输入            │      │
│  │ide64/ahci64│ │rtl8139_64   │ │keyboard64       │      │
│  │usb64+ehci  │ │e1000_64     │ │ps2mouse64       │      │
│  │  +xhci     │ │pci64        │ │usb64(HID复合)  │      │
│  └────────────┘ └─────────────┘ └─────────────────┘      │
│  ┌────────────┐ ┌─────────────┐ ┌─────────────────┐      │
│  │显示+音频   │ │USB控制器    │ │通用HAL          │      │
│  │gfx64(VBE)  │ │ehci64/xhci64││storage_hal64    │      │
│  │ttf64/font  │ │usb64(core)  │ │network_hal64    │      │
│  │ac9764      │ │             │ │driver_framework │      │
│  └────────────┘ └─────────────┘ └─────────────────┘      │
├──────────────────────────────────────────────────────────┤
│                    硬件抽象层                                │
│  x86_64 架构 / GDT+IDT / PIC(8259)+APIC / ACPI / PCIe MMIO│
│  VBE framebuffer / UART 串口日志 / 8042 PS/2 控制器        │
├──────────────────────────────────────────────────────────┤
│                    引导层                                   │
│  multiboot_entry.S（Stage2 32 位 → 64 位长模式跳转）       │
│  混合镜像：MBR + ESP(FAT32) + ext2 根分区（LBA13000+）      │
│  tools/build_esp.py + tools/make_gpt.py 生成（替代 losetup）│
└──────────────────────────────────────────────────────────┘
```

> **未编入 64 位构建**的模块（源码可能在 32 位遗留树或用户态目录，但 64 位 Makefile 没有）：
> NVMe、UHCI、VFS、fscrypt、ext4/exFAT/NTFS、WebSocket、IPC 信号量/共享内存/消息队列/互斥锁、FTP/SMTP/POP3、第三方库（zlib/libpng/libjpeg）。
> 其中 IPv6、virtio-gpu、virtio-blk、Secure Boot 签名验证在仓库内无对应源码；Rust 用户态打包未接入 `user/Makefile` 与镜像脚本。
> TLS 1.2 协议代码已编入 64 位 Makefile（见 3.4 / 5.4），并已接入 `net64_http` 的
> `https://` GET；编译期默认空锚，可用 `/cfg/tls-ca.der` 单张 DER CA 运行期补齐；仅 RSA-GCM 套件的边界见 3.4 / 5.4。
> 2026-12-09 另接 64 位 `logd` 的 TLS syslog：`SYS_SYSLOG_TLS_SEND(242)` 每条 RFC5424 报文一条 TLS1.2 短会话；32 位仍无 TLS。

---

## 三、内核子系统（实况）

### 3.1 进程管理 ⚠️（主体可用，信号/exec 有边界）
- **进程模型**：固定槽位进程表，每进程独立 PML4（隔离默认开启 `HEPU_USER_ISOLATION=1`）
- **调度器**：时间片轮转 + sched_yield，irq64 APIC 计时
- **fork**：`sys_fork` → `uaspace_fork_copy`（深拷贝页表）+ `fork_trampoline_64`（子进程从父进程 syscall 返回点继续，`rax=0`）
  - 安全地基：fork 走 COW 框架（`swap64` 目录有页换出原语），真实写时复制在缺页处理中落地
- **execve**：ELF64 加载器 `elf64_load`（边界检查 + 规范入口 + 栈 16 字节对齐），支持 PIE/ET_DYN；当前 syscall 采用 **spawn 语义**（加载后新进程执行，PID/fd 不保持），不是 POSIX in-place execve
- **信号**：`sigaction/kill/tgkill` 有真实投递；`sigaction` 保存 `sa_restorer`，投递时在用户栈构造 `hepu_sigframe64_t`（35×8=280 字节），handler 返回经 restorer 发 `rt_sigreturn` 恢复完整现场。`sigprocmask` 已由 SYS-04b 接进程屏蔽字与 fork 继承（SIGKILL/SIGSTOP 不可屏蔽）；`mremap` 已接原地收缩与 MAYMOVE 复制；`sigaction` 的 `sa_mask` 已在 handler 期间生效（叠加 `sa_mask` 与当前信号，`rt_sigreturn` 恢复旧屏蔽字）。SMP2 同核阻塞 `wait4` 已在 P0-4b 收口：BSP 直切前复制父内核栈并切 `gs:0x00` 到子进程栈，子进程在 AP 时迁移/轮询；直切窗口内定时器与 `uthread` 让路。
- **系统调用编号**：原生号表 `syscall_table[SYSCALL_MAX]` + Linux 兼容翻译 `linux_map[350]`（按进程 `user_process_t.env_type` 判定）
- **PT_INTERP 解释器加载**：已接入 exec 路径（`user_process.c:1938-2128`）：检测 PT_INTERP → 从 ext2 读取解释器（ld.so）→ 按偏置装入库区 `[0x60000000,0x70000000)` → 映射进进程并把入口切到解释器，`AT_BASE/AT_ENTRY/AT_PHDR` 填好。DT_NEEDED 符号查找/重定位/TLS 初始化交由用户态 ld.so 完成；内核遗留的 `hepu_dynlink_relocate()`（`user_process.c:1523`，含 DT_NEEDED 遍历与 JMPREL 重定位）已不再被 exec 调用（`user_process.c:2140-2150`）。**DYN-04 已关闭：`/bin/glibchello.elf` 在 64 位 QEMU 中连续 3 次打印 `Hello, World!` 并正常退出，证据见 [`evidence-p1-dyn04-glibc-2026-12-02`](../status/evidence-p1-dyn04-glibc-2026-12-02/README.md)。边界：只覆盖 glibc 基础路径，TLS/复杂 DT_NEEDED/多库依赖未逐项验收；P1-7 不再重新打开。**

### 3.2 内存管理 ⚠️（主体可用，SMEP/SMAP/brk NX 见下）
- **物理内存**：`pmm64` 位图分配器，stage2 E801 探测 → 内核写 0x90100
- **虚拟内存**：四级页表，低身份映射 1GB + 高半区直接映射 0xFFFF800000000000
- **用户态隔离**：`user_aspace64` 私有 PML4/PDPT，内核映射清 U/S 位（ring3 不可访问）
- **安全地基**（已落地，但有运行边界，见 DOC-03 矩阵）：
  - **SMEP**：`cr4.smep=1`（CPUID.7.0.EBX[7] 检测后开启）代码存在；当前 QEMU TCG 串口明确 `SMEP not supported by CPU (not enabled)`，实际 `SMEP=off`，真机未验，OVERVIEW 状态已降为 ⚠️
  - **SMAP**：`cr4.smap=1`（CPUID.7.0.EBX[20] 检测后开启）代码存在；当前 QEMU 串口明确 `SMAP not supported by CPU (not enabled)`，实际 `SMAP=off`，真机未验，OVERVIEW 状态已降为 ⚠️
  - **NX/W^X**：`EFER.NXE=1` 启动串口已确认；sys_brk 分页映射带 `PT_NX`，但用户 brk 的 NX 无独立运行断言，OVERVIEW 状态已降为 ⚠️
  - **fork COW**：页级复制 + 换出框架
- **内核堆**：`kheap64` 32MB（`kernel/arch/x86_64/kheap64.c:191` `KHEAP_SIZE (32 * 1024 * 1024)`；2026-12-28 复核更正，旧文 8MB 有误），动态分配（防 BSS 越界）
- **块缓存**：`blk_cache64` 256 槽 × 512B = 128KB，LRU + 写穿
- **内存压力管理**：`memory_pressure.c` 挂桌面主循环 tick，自动回收 ext2 缓存

### 3.3 文件系统 ⚠️（部分）
| 组件 | 状态 | 源码落点 |
|------|------|---------|
| ext2 文件系统 | ✅ 完整 | `ext2_64.c` + `ext2_algo.c` |
| 块缓存 | ✅ | `blk_cache64.c` |
| 页换出 / 换入 | ✅ 内存压力触发（P1-4） | `swap64.c` + `memory_pressure.c` + `vmm64.c`；压力等级 1/2 换出用户页，缺页换入，`mlock` 锁定位跳过；`swap_test` 33 项 PASS |
| MBR 分区解析 | ✅ | `partition64.c` |
| mkfs（内核版） | ✅ | `ext2_64_mkfs`（4096B 块大小） |
| 自动扩展 | ⚠️ 仅源码/历史记录 | `ext2_64_expand_to_partition`；无 64 位独立运行断言，降级 |
| 三区制挂载 | ⚠️ 仅格式化已验证 | P1 系统 + P2 配置(/cfg) + P3 自由(/data)；当前只证 P2/P3 格式化，未证 GPT 条目与 `/cfg` `/data` 实际挂载 |
| fsck | ✅ 基础检查 + 坏块指针报错 | `ext2_fsck64.c` 在 64 位串口执行：正常镜像 `CLEAN`；注入 `Inode 89 block[0]=999999` 后报 `bad block pointer`、`RESULT: ISSUES`。只读检查，不自动修复；证据 `docs/status/evidence-vfs-open-mount-2026-12-02/fsck-bad-block.txt` |
| VFS 抽象层 | ✅ 常规路径已接入 | `vfs64*.c`：node/ops/mount/路径解析 + ext2 后端；read/write/pread/stat/open/readdir/mkdir/unlink 等已路由，未命中回退 ext2；运行时 `mount/umount` 走 boot ext2 别名，shell `ls` 优先经 `vfs64_iterate`。ioctl/mmap、多后端仍属 P3-6 后续，见 `docs/design/VFS64.md` |
| fscrypt 加密 | ❌ 不在 64 位构建 | 源码仅存于 32 位遗留树 `kernel/fs/fscrypt.c`（`kernel/include/fscrypt.h`），未编入 64 位 Makefile |
| ext4/exFAT/NTFS/FAT | ❌ 不在 64 位构建 | 源码仅存于 32 位遗留树 `kernel/fs/ext4.c`/`exfat.c`/`ntfs.c`/`vfat.c`，未编入 64 位 Makefile |

### 3.4 网络协议栈 ⚠️（部分）
| 层 | 协议 | 状态 | 源码落点 |
|----|------|------|---------|
| 物理 | RTL8139 PCI 网卡 | ⚠️ | `rtl8139_64.c`；64 位启动 `[RTL8139] Device not found`，32 位 KUnit 不能替 64 位，降级 |
| 物理 | e1000 PCI 千兆 | ✅ | `e1000_64.c` |
| 链路 | ARP | ✅ | `net64_arp.c` |
| 网络 | IPv4 | ✅ | `net64_ip.c` |
| 网络 | ICMP | ✅ | `net64_icmp.c` |
| 网络 | IPv6 / ICMPv6 / NDP | ✅ 基本 | `net64_ipv6.c` + `net64_udp6.c`：0x86DD 收发、NS/NA/RS/RA、SLAAC/DAD、MLDv2、Redirect、64KB 分片重组、RA 生命周期/RDNSS；边界见 `docs/status/NET64_STACK_2026-12-18.md`、`docs/status/IPV6_FULL_P1_1_2026-12-19.md` |
| 传输 | TCP | ✅ | `net64_tcp.c`（重传定时器已接线） |
| 传输 | UDP | ✅ | `net64_udp.c` |
| 应用 | DHCP | ✅ | `net64_dhcp.c`（自动 client，桌面主循环 poll） |
| 应用 | DNS | ✅ | `net64_dns.c`：A/AAAA/CNAME/PTR/TXT/MX/NS/SRV + 抗投毒基线（随机事务 ID/源端口、严格校验、清洗缓存） |
| 应用 | HTTP/1.1（明文） | ✅ | `net64_http.c`：GET/POST/HEAD、302 重定向、chunked 解码 |
| 应用 | TLS/HTTPS | ⚠️ TLS1.2 + HTTPS GET 已打通；公共信任锚未内置 | `kernel/net/tls12_client.c` 实现真实 ClientHello/证书链/SAN/信任锚/RSA-GCM 记录层；`net64_http.c` 已解析 `https://`（默认 443）并调用 TLS 客户端。2026-12-02 在 QEMU e1000 + slirp 中对 `openssl s_server` 完成完整握手，再经 HTTP 路由解出 `[HTTP-E2E] status=200 bytes=1690`；shell `https` 命令返回 `HTTP 200, 1644 bytes`（[`evidence-p1-https-2026-12-02`](../status/evidence-p1-https-2026-12-02/README.md)）。边界：默认空编译期锚，可用 `/cfg/tls-ca.der` 单张 DER CA 运行期补齐；仅 `TLS_RSA_WITH_AES_128_GCM_SHA256`、HTTPS POST 未支持，TLS1.3/ECDSA/ALPN 未做 |
| 应用 | WebSocket/FTP/SMTP/POP3 | ❌ 不在 64 位构建 | WebSocket 源码仅存于 32 位遗留树 `kernel/net/websocket.c`；FTP/SMTP/POP3 仅用户态样例 `user/apps/{ftp,smtp,pop3}_client/`，均未编入 64 位内核或用户态构建 |
| Socket API | BSD 兼容 | ✅ 双栈 | 64 位 syscall 组接 `socket64.c`：AF_INET/AF_INET6、UDP/TCP，loopback 与真实 e1000 路径均已验收（`docs/status/NET64_STACK_2026-12-18.md`）；`shutdown/setsockopt/getsockopt` 等边界见 `docs/specs/SYSCALL_ABI.md` |
| 可观测 | 链路检测 + 真实速率 | ✅ | 任务管理器 DHCP 绑定状态 + `net_hal_get_stats` DL/UL KB/s |

### 3.5 图形子系统 ⚠️（主体可用，影子路径已标注）
| 组件 | 状态 | 源码落点 |
|------|------|---------|
| 显示后端 | VBE framebuffer | ✅ `gfx64.c` + `vg64.c` |
| 字体 | TrueType 解析 | ✅ `ttf64.c` + `font64.c` + `font_data.c` |
| CJK 中文 | GB2312 全汉字集 | ✅ `cjk_font_data.c` |
| 抗锯齿渲染 | AALine/AAFill | ⚠️ 实际在 `gfx64.c`/`vg64.c` | `shared/gfx/gfx_algo.c` 编入但 0 调用方，是影子实现；圆角/圆/光标 AA 在 `gfx64.c`（SDF 圆角、覆盖率混合），扫描线覆盖率 AA 在 `vg64.c`。证据：`grep -R gfx_algo_ kernel/arch/x86_64` 仅返回定义文件 |
| 窗口管理 | 创建/移动/缩放/贴靠/工作区 | ✅ | ring3 `user/apps/desk_shell/desk_shell.c` 自管窗口（32 窗、9 工作区、六种布局）；内核 `window64.c` 仅 `window64_init`、无调用方 |
| 桌面环境 | Hepu Desktop（hpdesk，ring3） | ✅ | `user/apps/desk_shell`（`/bin/udesk64.elf`）+ 内核 `desk_udesk.c`/`desk_runtime.c`/`desk_surface.c`/`desktop64.c`；`desktop64.c` 只做初始化并调 `desk_start()`，失败落文本控制台；内核态旧 `hpdesk.c` 已退出 64 位构建（仅 32 位兜底，`docs/status/HPDESK_S4_CLOSURE_2026-12-27.md`） |
| 桌面应用 | 9 个 ring3 内置应用 | ✅ | Terminal/Files/Tasks/Settings/Notes/Calculator/Editor/About/System Tools（`user/apps/k2apps/*_gui.c` + `libhepuui`，由 `desk_shell` 拉起 `/bin/*_gui.elf`）；旧内核态 `term64.c` 等仍在构建但不再是 64 位默认桌面路径；浏览器未实现（Dillo 仅规划） |
| virtio-gpu 虚拟化 | ❌ 不在构建 | 源码不存在 |
| GOP UEFI 协议 | ❌ 不在构建 | 内核不依赖 UEFI GOP，Stage2 用 VBE 设置 framebuffer |

### 3.6 安全机制 ⚠️（部分）
| 组件 | 状态 | 源码落点 |
|------|------|---------|
| 用户指针逐页校验 | ✅ | `user_access64.c`（CR3 四级页表 P/U/S/R/W 校验） |
| 地址空间隔离（私有页表） | ✅ | `user_aspace64.c`（默认开启） |
| SMEP（内核不可执行用户页） | ⚠️ 代码接入，当前未启用 | `irq64_simple.c`（CR4.SMEP）；64 位串口 `SMEP not supported by CPU (not enabled)`、`SMEP=off`，降级 |
| SMAP（ring0 不可访问用户页） | ⚠️ 代码接入，当前未启用 | `irq64_simple.c`（CR4.SMAP，copy_*_user 用 STAC/CLAC）；64 位串口 `SMAP not supported by CPU (not enabled)`、`SMAP=off`，降级 |
| brk 分页 + NX/W^X | ⚠️ NXE 已开，brk NX 未单测 | `vmm64.c`（用户堆带 PT_NX）；启动串口 `EFER NXE enabled`，无用户 brk NX 独立断言 |
| fork COW + 独立地址空间 | ⚠️ 可用，边界未闭环 | fork 走 `uaspace_fork_copy`（深拷贝页表 + 共享物理页 + 清 W + `UA_COW`，`user_aspace64.c:165`，`sys_fork` 调用）；**clone 已启用**（`g_clone_threads_enabled=1`，trampoline + 独立内核栈 + 共享页表引用计数，单核内用户线程闭环）；跨核 clone 与长期并发仍属 SEC-02/SB-25。证据：`docs/status/sec02-crosscore-fork-2026-11-30/`、`docs/status/sec02-async-fork-2026-11-30/` |
| 用户程序异常只终止自身 | ✅ | vec40 用户异常 trampoline，不再整机 hlt |
| 加密原语 | ⚠️ 编入但页加密未接线 | `kernel/crypto/` 全部编入；**XTEA/XTS 页级加密 API 与 `crypto_init` 当前 0 调用方，不能称“在用”**；AES/SHA/HMAC/HKDF/ECDHE/RSA/X.509 由 TLS1.2 路径使用（`tls_crypto.c`、`tls12_client.c`），RSA/X.509 证书校验有 E2E 证据 |
| Secure Boot 签名验证 | ❌ | 仓库内无对应源码，引导器不传签名校验 |
| fscrypt 文件加密 | ❌ 不在 64 位构建 | 源码仅存于 32 位遗留树 `kernel/fs/fscrypt.c`，未编入 64 位 Makefile |
| CSPRNG ChaCha20 | ⚠️ 初始化已接线，缺返回值验收 | `kernel/crypto/csprng.c:162/214/296`（ChaCha20 块函数 + init + get_bytes），Makefile:94；启动串口 `[CSPRNG] algo: ChaCha20`；`getrandom` syscall 已注册，但无返回值/熵质量运行断言，降级 |

---

## 四、驱动支持（对照 Makefile 实况）

### 4.1 存储驱动
| 驱动 | 状态 | 源码落点 | 备注 |
|------|------|---------|------|
| IDE (PATA) | ✅ | `ide64.c` | 标准 PATA 控制器 |
| AHCI (SATA) | ⚠️ 64 位未发现控制器 | `ahci64.c` | BAR5 高区 MMIO 映射 + storage_hal 接入；64 位启动 `[AHCI64] No AHCI controller found`，32 位 KUnit 不能替 64 位 |
| USB Mass Storage | ✅ | `usb64.c`（BOT 协议） | Bulk-Only Transport + SCSI INQUIRY/READ10/WRITE10 |
| NVMe (PCIe SSD) | ❌ 不在 64 位 Makefile | 源码仅存于 32 位遗留树 `kernel/drivers/nvme.c`（32 位 Makefile:131 编入），64 位树无 `nvme64.c` |
| virtio-blk | ❌ | 仓库内无对应源码，不在 Makefile |

### 4.2 网络驱动
| 驱动 | 状态 | 源码落点 |
|------|------|---------|------|
| RTL8139 | ⚠️ 64 位未发现设备 | `rtl8139_64.c` | 10/100 PCI；32 位 KUnit 只作驱动逻辑参考 |
| e1000 | ✅ | `e1000_64.c` | 千兆 PCI |
| PCIe NIC | ❌ | **不在 Makefile** | 无其他有线/无线 |

### 4.3 输入驱动
| 驱动 | 状态 | 源码落点 | 备注 |
|------|------|---------|------|
| PS/2 键盘 (8042) | ✅ | `keyboard64.c` | 中断 IRQ1，读-改-写 配置字节 + 0xF4 开扫描 |
| PS/2 鼠标 | ⚠️ 仅初始化 | `ps2mouse64.c` | IRQ12；64 位串口 `MOUSE64 PS/2 mouse ready`，无移动/点击事件断言 |
| USB HID（键盘/鼠标/复合） | ⚠️ 无 64 位 HID 输入证据 | `usb64.c` | 单设备多端点支持；64 位 USB 存储不能替 HID 输入 |
| 蓝牙 HCI/L2CAP/HID-over-GATT | ❌ | **不在 Makefile** | 无 `usb64_bt.c` |
| 2.4G 无线 HID 接收器 | ⚠️ 无真实硬件证据 | `usb64.c` | 通过复合 HID 接口兼容；无 2.4G 接收器输入取证 |

### 4.4 音频驱动
| 驱动 | 状态 | 源码落点 |
|------|------|---------|------|
| AC'97 声卡 | ⚠️ 64 位未发现设备 | `ac9764.c` | AC97 标准音频控制器；64 位启动 `[AC97] No AC'97 audio device found`，32 位 KUnit 不能替 64 位 |

### 4.5 显示驱动
| 驱动 | 状态 | 源码落点 | 备注 |
|------|------|---------|------|
| VBE framebuffer | ✅ | `gfx64.c` + `vg64.c` | Stage2 VBE 模式设置 → 内核读 0x6000 处信息 |
| UEFI GOP 协议 | ❌ | **不在 Makefile** | Stage2 不用 UEFI 引导，内核无 GOP 实现 |
| virtio-gpu | ❌ | **不在 Makefile** | 源码不存在 |

### 4.6 USB 驱动
| 驱动 | 状态 | 源码落点 | 备注 |
|------|------|---------|------|
| EHCI（USB 2.0） | ⚠️ 无 64 位传输证据 | `ehci64.c` | QH/qTD/异步列表（模拟器异步列表不执行，真机行为待验证） |
| XHCI（USB 3.0） | ⚠️ 无 64 位传输原始日志 | `xhci64.c` | TRB/EP context/DCI 多端点，复合 HID 支持；历史任务有，但仓库内未保留 64 位 XHCI 传输日志 |
| UHCI（USB 1.1） | ❌ 不在 64 位 Makefile | 源码仅存于 32 位遗留树 `kernel/drivers/usb/uhci.c`（`uhci.h`）；64 位由 EHCI/XHCI 接管 |
| USB 核心（设备管理） | ✅ | `usb64.c` | 枚举/配置/驱动匹配 |

### 4.7 PCI / APIC / ACPI
| 组件 | 状态 | 源码落点 |
|------|------|---------|------|
| PCI 总线遍历 | ✅ | `pci64.c` |
| APIC（本地+I/O） | ✅ | `apic64.c` |
| ACPI 表解析 | ✅ | `acpi.c` | RSDT/MADT 走高半区映射，解决真机 >=1GB ACPI 表访问 |

---

## 五、用户态生态（实况）

### 5.1 C 语言应用（ELF64）
| 应用 | 位置 | 状态 |
|------|------|------|
| hello（原生 ELF64） | `/bin/` | ✅ 可执行（64 位串口 `Hello World from ELF64 user space!`） |
| hello_linux（Linux 静态 ELF） | `/bin/` | ⚠️ 镜像内有 `hello_linux.elf`，但本轮未执行，仅 `ls` 可见 |
| forktest | `/bin/` | ✅ fork 隔离验证 |
| sec_test | 可选 `/bin/` | ✅ 安全回归（`make BOOT_SELFTEST=1` 编译开关） |
| shell64（文本终端） | 内核内置 | ✅ F12 打开 |
| Hepu Desktop（ring3 `desk_shell`） | `user/apps/desk_shell` → `/bin/udesk64.elf` | ✅ 默认图形；启动失败/退出回落文本控制台 |
| install64（安装向导） | 镜像 `/bin/` | ✅ MBR+mkfs+引导区+内核拷贝闭环 |
| mbrtool | `/bin/` | ⚠️ 有历史产物，本轮无 64 位执行日志 |

### 5.2 桌面内置应用（ring3 Hepu Desktop）
`desk_shell` 内置 9 个应用（规格表 `g_app_specs[N_BUILTIN_APPS]`，二进制在 `user/apps/k2apps/`，统一用 `libhepuui` 自绘；支持多语言/全局 100–200% UI 缩放）：

| 应用 | 二进制 | 备注 |
|------|--------|------|
| Terminal | `/bin/terminal_gui.elf` | 本地行编辑器、历史、Tab 补全、终端专用黑底绿字配色 |
| Files | `/bin/files_gui.elf` | 列表/网格双视图、排序/过滤、多选、PNG 缩略图、属性浮层 |
| Tasks | `/bin/tasks_gui.elf` | 进程/系统采样（`SYS_TASK_SAMPLE`）、Devices、结束任务（`SYS_TASK_KILL`） |
| Settings | `/bin/settings_gui.elf` | 8 页设置中心（Appearance/Panels/System/About/Display/Accounts/Battery/Input） |
| Notes | `/bin/notes_gui.elf` | 笔记编辑与本地存储 |
| Calculator | `/bin/calculator_gui.elf` | 计算器 |
| Editor | `/bin/editor_gui.elf` | 文本编辑器 |
| About | `/bin/about_gui.elf` | 关于本机（DESKTOP 行 `HPDESK RING3 - /BIN/UDESK64.ELF`） |
| System Tools | `/bin/systools_gui.elf` | 设备/磁盘/日志/注册表/时钟（`SYS_SYSTOOLS`） |

+ 外部 HUG3 应用由启动器按安装注册表拉起（最多 16 个）；浏览器未实现（Dillo 仅规划）。

### 5.3 Rust 用户态 ❌ 未接入构建
- `user/rust/` 目录下有 15+ crate（app-store、file-server、net-server 等）
- **`user/Makefile` 没有 cargo 目标，`tools/make_single_img64.sh` 不打包 Rust 产物**
- `hello-rust.elf` 是历史产物，不是当前构建链的一部分

### 5.4 网络应用
| 功能 | 状态 | 备注 |
|------|------|------|
| DHCP 自动联网 | ✅ | 桌面主循环 `dhcp64_poll` |
| HTTP/1.1 客户端（明文） | ✅ | `net64_http.c`：GET/POST/HEAD、302、chunked |
| DNS 解析 | ✅ | `net64_dns.c`（A/AAAA/CNAME/PTR/TXT/MX/NS/SRV、抗投毒基线），IP 字面量直返 |
| TLS/HTTPS | ⚠️ TLS1.2 + HTTPS GET 已打通；编译期锚为空，可运行期补 CA | 同 3.4：`tls12_client.c` 真实实现，2026-12-02 QEMU e1000 + slirp 对 `openssl s_server` 完成 TLS1.2 握手，并经 `net64_http` HTTPS 路由解出 `[HTTP-E2E] status=200 bytes=1690`；证据 [`evidence-p1-https-2026-12-02`](../status/evidence-p1-https-2026-12-02/README.md)。`net64_http` 支持 `https://`/默认 443 与 GET；编译期空锚、RSA-GCM-only、HTTPS POST 未支持；`/cfg/tls-ca.der` 运行期锚见 2026-12-08 证据。2026-12-09 64 位 `logd` 另接 `SYS_SYSLOG_TLS_SEND(242)`，配置第三段 `tls`，每条报文一条 TLS1.2 短会话；32 位仍无 TLS |
| FTP/SMTP/POP3/WebSocket | ❌ 不在 64 位构建 | WebSocket 仅 32 位遗留树 `kernel/net/websocket.c`；FTP/SMTP/POP3 仅用户态样例 `user/apps/{ftp,smtp,pop3}_client/`，未编入构建 |

### 5.5 第三方库 ❌ 未接入
- **zlib / libpng / libjpeg**：源码在 `user/third_party/{zlib,libpng,libjpeg}/`，但 `user/Makefile` 未编入、用户态 ELF 不链接任何第三方库
- 用户态链接脚本 `user/user.ld` 只有内置 syscall stub
- 另：壁纸/图标解码不靠这些库——内核自带 `png64.c`/`jpeg64.c`，ring3 桌面自带 `wp_png.c` 与 `wp_jpeg.c`（`third_party/stb/stb_image.h`，只编 JPEG 部分）

---

## 六、构建与调试

### 6.1 构建系统
```bash
# 64 位内核（在 hepu-os 仓库根目录执行）
make -C kernel/arch/x86_64 BUILD_DIR=$(pwd)/build_x86_64
# 产物：build_x86_64/hepu-kernel64.bin

# 镜像打包（256MB 稀疏单镜像）
bash tools/make_single_img64.sh
# 产物：/tmp/hepu64_single.img（LBA13000+ ext2 分区）
```

### 6.2 调试工具
| 工具 | 用法 |
|------|------|
| QEMU 启动（图形） | `qemu-system-x86_64 -m 512M -drive file=/tmp/hepu64_single.img -vga std` |
| QEMU 启动（文本） | 加 `-vga none` 强制 shell64 |
| QEMU 监控 | `-monitor unix:/tmp/hepu_mon.sock,server,nowait` → `sendkey`/`screendump`/`mouse_move` |
| 串口日志 | `-serial file:/tmp/hepu.log` |
| GDB 远程调试 | `qemu-system-x86_64 -s -S ...` → gdb `target remote :1234` |
| debugfs | 读 ext2 镜像交叉验证（宿主工具） |

### 6.3 引导工具
| 工具 | 功能 |
|------|------|
| `tools/make_single_img64.sh` | 生成单镜像（稀疏 + 可选 gz） |
| `tools/make_hybrid_img.sh` | 生成 MBR+GPT 混合镜像 |
| `tools/build_esp.py` | 直写 ESP 分区 Fat32（替代 losetup） |
| `tools/make_gpt.py` | 手写 GPT（保护性 MBR + ESP C12A7328 + ext2 0FC63DAF） |
| `tools/fat32_generator.py` | Fat32 卷创建 |

---

## 七、系统参数（实测）

| 参数 | 值 | 来源 |
|------|-----|------|
| 内核大小 | 约 1.0–1.3 MB（2026-12-28 干净 HEAD `43faa927` 重建 **1,065,080 B**；带未提交 drvupd WIP 时 1,065,528 B） | `ls -l build_x86_64/hepu-kernel64.bin`；证据 `docs/status/evidence-verify-head-2026-12-28/` |
| 代码规模 | 188 个 C 文件 + 4 个 ASM | Makefile C_SOURCES/ASM_SOURCES |
| 最大物理内存 | 依赖 stage2 E801 探测（实测 2GB 正常） | `pmm64_init` |
| 进程表上限 | 固定槽位 | `process64_full.c` |
| 默认分辨率 | 800×600 起，1024×768 / 1080p / 4K 等由 M70 模式表与 EDID 决定，可运行时切换 | VBE 模式 / SYS_DISPLAY SET_MODE |
| 块缓存 | 256 槽 × 512B | `blk_cache64.c` |
| swap 槽 | 512 × 4KB = 2MB | `swap64.c` |
| socket 池 | 固定数组 | `socket64.c` |
| syscall 编号上限 | SYSCALL_MAX | `syscall64_full.c` |

---

## 八、版本历史（关键里程碑）

| 版本 | 主要内容 |
|------|----------|
| V0.10.x~0.13.x | 32 位 → 64 位迁移，图形桌面 hepushell、USB HID、ext2 |
| **V0.13.43** | **64 位用户态 syscall 链路打通**（syscall 栈布局三 offset 修复） |
| V0.13.46~0.13.49 | 进程管理：ps/kill/看门狗 + 三区制安装向导 + 磁盘 syscall |
| V0.13.54~0.13.59 | 根分区自动扩展 + 出厂镜像 256MB + 统一块缓存 + 多实例挂载 + swap 页换出框架 |
| V0.13.62 | UEFI 引导链重构（build_esp.py + make_gpt.py）+ 真机黑屏回 BIOS 修复 |
| V0.13.63 | AHCI 存储接入 + 内存 E801 探测 + 读盘重试 + ACPI 高半区访问修复 |
| V0.13.64~0.13.66 | EHCI → XHCI 驱动 + 复合 HID + e1000 RX 全链路 + DHCP 自动联网 |
| V0.13.67 | XHCI 多端点复合 HID（无线接收器形态） |
| V0.13.68 | 安全地基：用户指针逐页校验 + 边界检查 + 每进程 fd 表 + ring3 异常只终止自身 |
| V0.14~0.18 | 内存隔离阶段 1（私有 PML4 默认开启）+ 阶段 2（fork 深拷贝 / 高半区 / SMEP / SMAP / brk 分页 NX/W^X） |
| V0.19~0.20 | 安装器闭环 + crypto 入 64 位 + stat/readdir/mmap/munmap/mprotect/chdir/dup/umask/gettimeofday 新 syscall + Linux 翻译表 |
| V0.33 | PIE/ET_DYN 装载跑通 + Linux syscall 翻译按进程 env_type 判定 + glibc static-PIE 端到端 |
| **V0.54.6** | **里程碑：动态链接 P1-7 落地 + 命令规范统一**（该行保留为历史里程碑；当前发布版本以 frontmatter `sys_version` 与 `VERSIONING.md` 为准） |

---

## 九、已知缺口（未编入或未闭环）

以下功能至少有一项未通过「源码存在 / 编入构建 / 调用链可达 / 运行证据」：

1. **NVMe**、**UHCI（USB 1.1）** — 仅 32 位遗留树有源码（`kernel/drivers/nvme.c`、`kernel/drivers/usb/uhci.c`），未编入 64 位 Makefile；**virtio-gpu** 仓库内无源码
2. **VFS 抽象层** — 64 位常规路径已接入 `vfs64*.c`；ioctl/mmap、多文件系统后端、getdents 的 fd→路径映射仍属 P3-6 后续（`docs/design/VFS64.md`）
3. **fscrypt / 加密文件系统** — 仅 32 位遗留树 `kernel/fs/fscrypt.c`，未编入 64 位构建
4. **IPv6 边界** — IPv6/ICMPv6/NDP 主体已落地（`net64_ipv6.c`/`net64_udp6.c`）；未做 DHCPv6、出站 IPv6 分片、IPsec ESP，RDNSS 未接入 DNS 解析器（`docs/status/IPV6_FULL_P1_1_2026-12-19.md`）
5. **HTTPS 公共信任与 TLS1.3** — TLS1.2 RSA-GCM 的 `https://` GET 路由已打通（`docs/status/evidence-p1-https-2026-12-02/`）；生产默认 `tls12_trusted_ca.h` 仍为空锚，但可在 `/cfg/tls-ca.der` 放一张 DER CA 作为运行期信任锚（2026-12-08 已验证）。公共站点若不链到该单张根 CA 仍会失败；TLS1.3/ECDHE/ECDSA/ALPN、HTTPS POST 未做。crypto 套件（AES/SHA/RSA/X509）已编入，见 3.6
6. **WebSocket / FTP / SMTP / POP3** — WebSocket 仅 32 位遗留树；FTP/SMTP/POP3 仅用户态样例，均未编入 64 位构建
7. **蓝牙 HCI/L2CAP/HID-over-GATT** — 仅 32 位遗留树 `kernel/net/{bluetooth,bt2,bt_gatt,hci,l2cap,rfcomm}.c`，64 位无 `usb64_bt.c`，未接入
8. **IPC** — 64 位已有最小 SysV 共享内存（`sysv_shm.c`，XShm 路径）与 SysV 信号量（`sysv_sem.c`，steamcmd 路径）；消息队列与完整 POSIX IPC 未做
9. **Secure Boot 签名验证** — 仓库内无源码，引导器不传签名校验
10. **Rust 用户态打包** — `user/rust/` 有 crate，但 `user/Makefile` 未接 cargo、镜像脚本不打包 Rust 产物
11. **第三方库（zlib/libpng/libjpeg）** — 源码在 `user/third_party/`，未编入用户态构建
12. **动态链接（仅剩边界）** — DYN-04 已关闭：`/bin/glibchello.elf` 在 64 位 QEMU 连续 3 次输出 `Hello, World!`，证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`；TLS/复杂 DT_NEEDED/多库依赖仍未逐项验收，但不再作为 P1-7 阻塞项
13. **进程级 swap 换出** — 已由 P1-4 接通：`memory_pressure` 等级 1/2 回收缓存后换出用户页，缺页自动换入；`madvise(MADV_PAGEOUT)` 提供确定性触发
14. **桌面 P1/P2 增强** — 壁纸 Crossfade 与主题取色已在 M68 落地；图标字体全量管线与设计令牌仍留到 `0.69.0`

---

## 十、开发规范

### 代码规范
- C 语言：C11 标准，4 空格缩进
- 汇编：AT&T 语法（entry_64.S / multiboot_entry.S / user_switch.S）
- 内核编译约束：-m64 -mcmodel=small -mno-red-zone -ffreestanding -fno-pie
- 注释：中文注释，函数头说明

### 提交规范
- 每次交付四件套：源码 + 单镜像 img + 混合镜像 img + 数据盘
- 文档版本与镜像版本对应（`sys_version` frontmatter 必须匹配 VERSIONING.md）
- **错误历史完整记录**（docs/status/ 下的 OPEN_BUGS.md 等）
- 规范化修复，避免错删误判

### 安全规范（已编入内核）
- 所有系统调用必须走 `copy_from_user` / `copy_to_user`（`user_access64.c` CR3 四级页表校验）
- 内核堆分配必须检查返回值 + BSS 越界兜底
- ring0 访问用户页需 STAC/CLAC（SMAP），执行用户页禁止（SMEP）
- 用户堆页必须带 NX 位（EFER.NXE + PT_NX，实现 W^X）

---

*文档结束 · 事实源：kernel/arch/x86_64/Makefile*
