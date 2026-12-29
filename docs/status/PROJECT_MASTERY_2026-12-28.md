---
title: 项目源码掌握档案（2026-12-28）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: status
source_of_truth: kernel/arch/x86_64/Makefile
---

# 项目源码掌握档案（2026-12-28）

> 目的：用户要求「完全掌握项目」后再继续修复。本档案记录我按源码（而非仅文档）建立的项目全景、关键不变量、当前工作边界，以及哪些区域只做了抽样、哪些尚未实跑。基线为本地 `main`（含本轮文档提交，领先 `origin/main` 8 个提交），不包含工作区未提交 WIP 的语义。
> 读法：先看 §1 一页提纲，修任何模块前查 §4 对应小节与 §6 雷区，再按 §9 的覆盖表确认该区域是否已精读；§10 记录 2026-12-28 第二轮「继续掌握」的补读与新增开放项。

## 1. 一页提纲（这个项目是什么）

- **形态**：自研 x86_64 单体内核 HepuOS（C11 + 少量汇编，188 个 C 源 + 4 个 `.S` 编入 64 位内核），不是微内核；`DESIGN.md` 的「微内核」是早期定位叙述。
- **两条启动线**：UEFI 主线 `BOOTX64.EFI`（HepuBoot UEFI v0.08）→ `KERNEL64.BIN`；Legacy BIOS 线另有一套 stage2/单镜像脚本；另有 `KERNEL32.BIN` 32 位回退与保护模式兜底。
- **运行时主线**：64 位内核完成初始化后不用内核态 hpdesk 画桌面，而是 `desktop64_init()` → `desk_start(100)` → `desk_udesk` 执行 `/bin/udesk64.elf`（即 `user/apps/desk_shell`，ring3 合成器/窗口管理器）；桌面退出或加载失败时落回内核文本 shell64。**hpdesk 是外观与能力正统基线（2026-12-26 纠偏），ring3 是现役唯一桌面入口**。
- **用户态**：`user/` 头部单头文件 `ulib.h`（无独立 ulib.c）提供 syscall 封装与最小 libc；`libhepuui` 通过 IPC + 共享内存与 `desk_shell` 通信并绘制各自窗口；9 个内置应用 = terminal/files/tasks/settings/notes/calculator/editor/about/systools。
- **内核子系统齐备度**：PMM/VMM/32MB 内核堆、进程/线程/信号/futex、ELF64（含 PT_INTERP 解释器加载）、VFS64+ext2+块缓存+swap、IPv4/IPv6 TCP/UDP/DHCP/DNS/HTTP/TLS1.2 socket、帧缓冲/EDID/字体/中文输入、PCI/AHCI/IDE/USB(UHCI/XHCI)/PS2/E1000/RTL8139/AC97/ACPI 电池、认证/OOBE/锁屏、seccomp/能力域/只读系统工具 syscall、内核内嵌 Lua 5.4（`lua64.c`）。
- **版本双口径**：文档/门禁固定 `0.69.1`（`VERSIONING.md` frontmatter 与 `check_docs.py` 强校验），运行时代码 `HEPU_OS_VERSION "0.69.3"`（菜单/OOBE/About 显示 0.69.3）；`OPEN_BUGS` 记为 `DOC-06`（P3），不要改 `VERSIONING.md` frontmatter。
- **当前执行起点**：`OPEN-DESK-SHELL-02` 余下 P3（触控/捏合、联网驱动仓库检查通知、EDID>200 真机）与既有 P2；其中「驱动仓库检查通知」对应工作区未提交的 `drvupd` WIP。

## 2. 仓库结构与"哪些真被编译"

- 顶层：`kernel/`、`user/`、`tools/`、`rootfs/`、`docs/`、`hug-sdk/`、`Makefile`（32 位）、`README.md`。
- **重要**：仓库里存在大量 32 位/历史源码（`kernel/sched/*`、`kernel/gfx/*`、`kernel/arch/x86/*` 等），它们**不在 64 位构建里**。64 位编译清单的唯一事实源是 `kernel/arch/x86_64/Makefile:31-225`（`C_SOURCES` 188 项 + `ASM_SOURCES` 4 项）。
- 图形边界守卫：Makefile 在 `GFX32_IN_64` 命中 `kernel/gfx/%`、`vga_gfx.c`、`vga_cjk.c`、`desktop_render.c` 等时直接 `$(error)`；64 位图形代码只允许 `gfx64.c` / `desktop64.c` / `shared/gfx/gfx_algo.c`。
- 64 位内核编译选项（Makefile ~262 行起）：`-m64 -march=x86-64 -std=gnu11 -mcmodel=small -mno-red-zone -mno-mmx -mno-sse -fstack-protector-all -fno-pic -fno-pie -Os -fwrapv`；`-Os` 是给 Legacy stage2 低端内存 640KB 内核区留余量；固定 `gnu11` 避免 GCC 14 默认 gnu23 的 bool 冲突；`-march=x86-64` 避免 BMI2 指令在 QEMU `qemu64` 上重启循环。
- 64 位内核产物：`kernel/arch/x86_64/build_x86_64/hepu-kernel64.elf` + `hepu-kernel64.bin`（干净 HEAD 实测 1,065,080 B）。
- 用户态：`user/Makefile` 的 `TARGETS` 列表（`.DEFAULT_GOAL := all`）；编译 `-ffreestanding -fno-pic -fno-pie -nostdlib -O2`，`user/user.ld` 文本基址 `0x40000000`、按页拆 RX/R/RW 三段（H3 W^X）；动态/静态 `-nostdlib -static`；`user/libhepuui` 先归档为 `libhepuui.a` 再链接。

## 3. 启动链路（已按源码走通）

### 3.1 UEFI（主线）

1. 固件加载 `EFI/BOOT/BOOTX64.EFI`（由 `tools/gnu-efi` + `tools/hepboot/uefi` 编译，版本串在 `hepboot_uefi.c:658` 为 `0.08`）。
2. `hepboot_uefi.c`：读 NVRAM 变量 `HepuBootFailCount`（约 828-847 行）；`load_config()`（870 行）读 `\HEPBOOT.CFG` 的默认模式/超时等；三种模式 `MODE_64=0 / MODE_32=1 / MODE_PROTECT=2`（906-908 行）；失败计数达到阈值（实测 NVRAM 为 92 时菜单显示 `previous boot failures: 92 -> protection mode forced`）强制保护模式。
3. 默认选择顺序：`avail[64] ? 64 : avail[32] ? 32 : protect`；键盘 `1/2/3` 切模式并 `save_default_mode`（1307-1309 行）。启动 64 位：`KERNEL64_PATH L"\\KERNEL64.BIN"`（663 行），`load_kernel_to_memory`（1751 行），失败则尝试另一内核或保护模式（1757 行）。
4. 跳转前取得 GOP 帧缓冲信息，`jump_to_kernel_64(0x100000, ...)` 进入长模式内核。
5. 内核入口 `kernel/arch/x86_64/entry_64.S:33 x86_64_entry`：设段/内核栈，调 `x86_64_set_boot_info(magic, mb_info)`，再调 `x86_64_kernel_main`。

### 3.2 64 位内核初始化顺序（`kernel/kernel_main_64.c`，实测可启动）

- `:371 pmm64_init` → `:416 kheap64_init(0x300000, 32MB)` → `:441 vmm64_init`（注意 `kheap64.c:191` 堆实为静态 32MB `kheap_memory`，`kheap64_init` 内部用 `KHEAP_SIZE` 而非入参，见 `:195-206`）。
- GDT/IDT/中断/PIC/APIC/SMP 初始化；`:556 syscall64_full_init()` 注册 syscall 表；时钟/PIT/RTC/串口等。
- `:702 storage_hal_init()` + `:707 ahci64_init()` → `:767 ext2_64_init()`（ext2 依赖块设备）。
- `:953 gfx64_init_from_bootloader()`（失败则置 `hepu_nographics=1` 走文本控制台）；`:971 net64_init()`；`:987 process64_init()`；`:1049 user_process_init()`。
- 之后驱动（`ac97_init` 等在 1344 行附近）、`:1465 auth64_init()`、`:1500 desktop64_init()`。
- 桌面分支：`desktop64_init()` 成功且非无图形 → `oobe`、账户/锁屏判定后 `:1746 desktop64_run()`；`desk_udesk` 通过 `hepu_exec("/bin/udesk64.elf")` **同步**切入用户态（`desk_udesk.c:29 ud_init`）。桌面进程退出/崩溃返回内核 → `desktop64_run` 返回，落回文本 shell；若 `desktop64_init` 失败或 `nographics` 则直接 `:1673/:1779 shell64_run()`。
- 文本 shell 命令入口保留在 `kernel/arch/x86_64/shell64.c`（回退/维护用，不等于 ring3 terminal 应用）。

### 3.3 镜像与发布

- `tools/build_uefi_dual.py`：`PROJECT` 为脚本相对路径；总镜像 256MB GPT，默认 `ESP 128MB FAT32`（`HEPU_ESP_MB` 可覆盖）+ `ext2 root 120MB`（`HEPU_DATA_MB`）；ESP 根放 `KERNEL64.BIN`（存在则放）、可选 `KERNEL32.BIN`、`BOOTX64.EFI`、`HEPBOOT.CFG`；rootfs 写 `rootfs/` 树并把 `user/build/*.elf` 扁平写进 `/bin`；默认输出 `/tmp/hepu_uefi_dual.img`（`HEPU_IMG` 覆盖）。
- `tools/release_build.sh` 6 步：32 位内核 → 64 位内核 + 用户态 → `make_single_img64.sh` Legacy 单镜像 → `make_uefi_img.py` → `make_32bit_disk.sh` → SHA256/manifest，默认跑 `tools/release_gate.sh`；要求工作区干净（`HEPU_RELEASE_ALLOW_DIRTY=1` 可放宽）。**本轮未实跑**。
- 根 `README.md` 构建块已含 `make -C user -j4`（第三轮补）。

## 4. 内核子系统地图

### 4.1 进程/线程/调度

- `user_process.c`（约 4k 行）：`MAX_USER_PROCS 44`、slot 表 `MAX_PROC64_SLOTS 64`（`:242/:272`）；`user_process_t` 管 pid/父/状态/地址空间（pml4、用户代码基址、栈顶 0x70000000、brk、栈扩张、`va_regions[16]`、fd 表等）；fork 子进程继承结构、COW 页表；exec 路径含 ELF 加载、argv/envp、`PT_INTERP` 解释器加载（`img.has_interp`/`interp_loaded`，DYN-04 已关闭，见 `OVERVIEW.md` §3.1）；`user_process_current_pml4()`、`user_process_get_current_pid()` 是 syscall 层常用入口。
- `uthread64.c`：`MAX_UTHREADS 64`、owner 表 32；支持 `clone` 线程、futex、TLS；`thread_exit` 用 per-CPU `GS:0x30` 标志（SMP2 修复点）。
- `process64_full.c`：内核线程/调度器（`process64_init()`）；`smp.c` ACPI MADT + AP 启动；`apic64.c` 本地/IO APIC；`kernel_main` 在 556 附近初始化。
- 信号/进程间：`SYS_KILL/TGKILL/SIGACTION/SIGPROCMASK` 封装、`ipc64.c`（队列 + `SYS_IPC_*`）、`shm64.c`（`SYS_SHM_*`）、`epoll64.c`、`futex`。

### 4.2 内存与地址空间

- `pmm64.c`：物理页分配（buddy/位图，启动期用 `real_mem`）；`vmm64.c`：内核页表、页映射；`kheap64.c`：32MB 静态堆、块头校验；`user_aspace64.c`：用户地址空间（PML4 克隆/释放、brk、栈）。
- `swap64.c`：2MB 交换区、512 槽（启动日志 `[SWAP] ready (2MB, 512 slots)`）；`blk_cache64.c`：256 槽 × 512B 块缓存（`:14`），`storage_hal` 初始化；`memory_pressure.c` 做压力/回收；`fs_mm_sys.c` 的 `sys_mmap/brk` 等 VMA 管理。
- 页权限：用户页默认 NX 位策略与 W^X（见 `user.ld` 注释、H3 记录）；`hepu_is_user_address()` 做用户指针边界检查（syscall wrapper 常用）。
- 地址空间约定（`compat_gate.c`/`uproc_loader64.h`）：原生程序基址 `0x40000000`，兼容/Linux 程序 `0x50000000-0x60000000`，共享库区 `0x60000000-0x70000000`，用户栈顶 `0x70000000`。

### 4.3 syscall 与兼容层

- 入口 `entry_64.S syscall_entry_64`（swapgs、保存寄存器、per-CPU 栈、分发）。C 侧 `syscall64_full.c` 的 `syscall_table[SYSCALL_MAX]` 稀疏表（编号定义在 `kernel/include/syscall.h`；`SYS_MAX` 当前提交态 270，WIP 把 `SYS_DRIVER_REPO_FETCH` 代入为 270 并把 `SYS_MAX` 提到 271）。
- 提交态 `gen_syscall_doc.py --check` 口径：registered=154 = 113 语义 + 39 外部 + 2 ENOSYS + 0 桩（`syscall_num_check.h` 与 `syscall.h` 需一致，由 `tools/check_syscall_unique.py` / `syscall_num_check.h` 约束）。
- 兼容层：`compat_gate.c` 用 ELF `.note.ABI-tag` 判 Linux ABI（`elf64_is_linux_abi()`），`linux_map[460]` 把 Linux x86_64 syscall 号映射到内部语义；`SYS_LNX64_*` 直接映射外部语义。Linux 程序按需加载 ld.so（`user/ldso` 32 位/`/lib64` 64 位按系统配置）。
- 安全过滤：`seccomp64.c` 支持 strict（仅少量放行）与 cBPF filter（≤512 指令、仅向前跳转）；`capability64.c` 能力/句柄域模型；`auth64.c` 认证。
- 外部 syscall 分组：文件/进程/时间/socket/epoll/futex/共享内存/IPC/系统工具（`SYS_SYSTOOLS` 只读设备/磁盘/日志/注册表/时钟、`SYS_WEATHER_FETCH` 仅 weatherd、`SYS_DRIVER_REPO_FETCH` 仅 drvupd）。

### 4.4 文件系统与存储

- `vfs64.h/vfs64.c`：统一 VFS 接口（路径解析、fd 表、open/read/write/stat/readdir/unlink/rename/mkdir/fsync）；后端 `vfs64_ext2.c`（`ext2_64_*` 读写文件）、`devfs64.c`、`/proc` 类只读信息（具体以 `vfs64.c` 与 syscall 封装为准）。
- ext2：`ext2_64.c` 负责超级块/块组/间接块/inode 分配、目录项；`blk_cache64.c` 在最底层缓存扇区；`storage_hal64.c` 设备选择 `sel 0=IDE 默认、1=USB Mass Storage`，`storage_hal_raw_read/write` 路径：USB(sel==1) → AHCI(存在且 `ahci64_disk_present`) → `drv_ops` → `ide64_*` 兜底；切换设备会 `blk_cache_flush()`。
- 挂载/镜像：`build_uefi_dual.py` 的 ext2 数据分区写入 `rootfs/` 树与 `/bin/*.elf`；`/data` 为用户持久配置（主题/缩放/语言/状态文件）；账户配置在 `/account.conf`、`/system.conf`（不是 devrun 旧脚本写的 `/accounts.conf`，见 `DEV-DEVRUN-01`）。

### 4.5 网络

- 文件：`net64.c` + `net64_eth/arp/ip/icmp/udp/tcp/udp6/ipv6/dhcp/dns/http.c` + `tls12_client.c` + `socket64.c`；网卡驱动 e1000/rtl8139。
- `net64_init()` → `net64_poll()` 驱动收包状态机；`net64_get_stats` 统计 RX/TX 字节给桌面/Tasks。
- `socket64_t g_socks[SOCK64_MAX]`：支持 INET/INET6 的 STREAM/DGRAM，`SOCK_NONBLOCK`/`SOCK_CLOEXEC` 合进 `type`（glibc 习惯）；UDP/UDP6/TCP/TCP6 收发；`wrap_weather_fetch` 与 `wrap_driver_repo_fetch` 是内核内建受控 HTTP 拉取（后者仅允许 `/bin/drvupd.elf` 调用、固定 URL、超时 1-8s 钳制、返回 -1/-2/-3/-4/-5 语义）。
- 已知边界见 `OPEN_BUGS` 2026-12-18 网络栈条目与 `NETWORK_PROTOCOLS_FULL_PLAN`；未做/部分：TLS 仅 1.2 客户端、部分高阶 socket 选项。

### 4.6 图形、字体、输入、桌面内核侧

- 图形唯一 64 位实现 `gfx64.c`：UEFI GOP/帧缓冲初始化、模式表、双缓冲后台缓冲（`gfx64_back_buffer()`）、`gfx64_present()`；`hs_edid.c` 解析 EDID 得物理尺寸/首选模式；`hs_text_utf8.c`、字体/光标数据。
- 输入：PS/2 键鼠、USB HID（UHCI `usb64.c` / XHCI `xhci64.c`，QEMU 用 qemu-xhci + usb-kbd/usb-mouse）、`hsinput.c` 统一抽象、`hstouch.c` 多点触控/手势状态机；`SYS_INPUT_POLL` 同时消费 USB 队列（优先）和 PS/2；`hs_ime.c` 桌面输入法适配（`kernel/shared/ime/ime.c` 拼音逻辑、`ime-data` 表）。
- FB 契约（`KERNEL_SCOPE §5-4`）：`SYS_FB_DESC` 返回 `fb_desc_t`（phys/width/height/pitch/bpp/flags）；`SYS_FB_ACQUIRE` 一次映射后台缓冲到用户 VA 并把前台 owner 交给调用 pid（同 pid 幂等，异 pid 返回 -16 不排队，映射失败不授权）；`SYS_FB_FLIP` 仅 owner 可调；`SYS_FB_RELEASE` 回收 owner；内核/32 位共有 `desk_fb_owner_acquire/release/pid` 状态在 `desk_runtime.c`。
- 内核侧桌面运行：`desktop64.c:54 desktop64_init()`（检查 `hepu_nographics`、EDID、`gfx64_init_from_bootloader`，失败落 `[GFX-FALLBACK]` 文本）；`:155 desktop64_run()`；`desk_runtime.c` `desk_start(scale)` 注册 `udesk`（32 位失败回退 hpdesk，64 位不回退）；`desk_udesk.c` `ud_init` 固定 `/bin/udesk64.elf`；`desk_scale_hint()` 64 位恒 100（ring3 自己读 `/data/k2_uiscale`）。

### 4.7 驱动与存储外设

- `kernel/shared/drivers/driver_framework.h`：`drv_ops_t` 字段 `init/probe/remove/suspend/resume/ioctl/read/write/irq_handler`，`read/write(void *dev, uint64_t offset, void *buf, uint32_t size)` 字节语义；`drv_desc_t`（name/category/chipset/description/ops/private_data/state/id），`DRV_MAX_COUNT 64`；`drv_register64.c` 注册 10 项：IDE、RTC、PIT、PS/2 Keyboard、PS/2 Mouse、PCI、RTL8139、E1000、USB、AHCI（无 AC97）。
- 驱动文件：`ide64.c`、`ahci64.c`、`usb64.c`（UHCI）、`xhci64.c`、`pci64.c`、`e1000.c`、`rtl8139.c`、`ac97.c`（`ac9764.c` 编入内核，供 `SYS_SYSTEM_STATUS`/AC97）；`acpi_battery.c` + `aml64.c` 极简 AML 解释器读电池；`storage_hal64.c` 统一块设备入口。

### 4.8 认证、OOBE、锁屏与安全

- `auth64.c`：`/account.conf`（`user=/role=1|2/hash/adminhash` SHA-256）、`/system.conf`（如 `lock=0`）；角色 0 未配置/1 普通/2 开发者；会话身份 `g_session_user/role` 不落盘；`auth64_init()` 在 `kernel_main:1465`。
- 启动流程：`auth status=none` → `[OOBE] start: first boot wizard`，同时 `[LOCK] boot lock deferred: OOBE active`；配置后 `[LOCK] boot lock disabled by /system.conf (lock=0)` 或进入锁屏；`hs_oobe64.c` 管内核侧 OOBE 状态，`user/apps/desk_shell/oobe_ui.c` 是首启界面。
- 锁屏在 ring3 `desk_shell.c`（`draw_lock_screen`/`lock_handle_key` 等，约 10k 行段），纸面底色 `0x00DADAD2`（`desk_shell.c:10368`）；账户列表来自 auth 接口。
- 安全硬化（2026-12 路线 H0–H4）：H1 文件权限闸门、H2 `MAP_PHYS` 用户闸门、H3 用户态 NX/W^X 与 ELF 段权限、H4 RSA/TLS 严格化；H2b 32 位 `MAP_PHYS` 遗留 `OPEN-32-MAPPHYS-01`。

## 5. ring3 桌面与内置应用（现役入口）

- **desk_shell.c**（约 11,200 行）：`main()` 在 `:10982`；启动先加载 `g_ui_cfg`（`/etc/hepushell/config.hsqml` 的 UI 键，约 `:100-115`，默认 `bar=32 sidebar=10,50 280x500 island=120x28/20 weather=140,160 120x120/36/16 clock=380,200/48/20 cc=360x390 dock_margin=12 radius=12 fonts=12/14/18`）；`SYS_FB_ACQUIRE` 接管前台，主循环绘制帧并 `SYS_FB_FLIP`。
- **应用规格**：`g_app_specs[9]` 在 `desk_shell.c:472`（字段 `app_idx,title,default_w,h,min_w,h,fs_modes,maximizable,launcher_rank,dock_rank`）：
  TERMINAL 720×460/min480×300/IMMERSIVE/launcher1/dock1；FILES 780×500/560×360/1/1/dock2；TASKS 680×480/560×360/0/1/dock0；SETTINGS 600×560/480×440/0/1/dock4；NOTES 560×460/400×320/1/1/dock7；CALCULATOR 340×440/300×380/0/1/dock6；EDITOR 820×560/600×400/1/1/dock5；ABOUT 620×440/440×320/0/1/dock8；SYSTEM TOOLS 760×500/600×400/1/1/dock0。`DESK_FS_BIT_IMMERSIVE 1u`、`DESK_FS_BIT_CONTENT 2u`（保留未用）。
- **窗口系统**：`shell_win_t g_wins[MAX_WINS]`；每工作区布局模式 `g_ws_layout[NUM_WS]`（TILE/FLOATING/TAB/SINGLE/BSP/COLUMNS）、`g_col_scroll`、`g_ws_show_desktop`；窗口规则 `g_rules[MAX_WIN_RULES]`；拖拽/缩放/吸附预览/上下文菜单/Alt-Tab（`g_sw_*`）；Dock 展开（`g_dock_open_state`，WIP 中加了 2026-12-28 展开态锁存注释）；灵动岛单击展开（遵守既有经验，不把单击占为通知中心，不改双击）；控制中心/通知中心/托盘/电源菜单/电池面板/勿扰；壁纸 PNG/JPEG 解码（`wp_png.c`/`wp_jpeg_stb.c`）与五布局；主题 1/2/3 与 `hui_theme_apply` 色板。
- **应用与桌面协议**：`libhepuui`（`user/libhepuui/src/desk_client.c`）——客户端 `IPC_QUEUE_CREATE` → 读 `/desk.pid` → 发 `CONNECT(w,h,title)` → 等 `WELCOME(win_id,shm_id,尺寸)` → `SYS_SHM_ATTACH` 映射共享表面 → 本地绘制 → `COMMIT` → 轮询 `EVENT`（窗口本地键鼠坐标）；`hui_theme_poll()` 同步主题/语言/缩放变化。`desk.h` 定义 `hdesk_ipc_msg_t` 消息与 `hui_palette_t` 等。
- **9 个应用**：`user/apps/k2apps/{terminal_gui,files_gui,tasks_gui,settings_gui,notes_gui,editor_gui,about_gui,systools_gui}.c` + `user/apps/calculator_gui/calculator_gui.c`；终端配色常量在 `terminal_gui.c:32-36`（`TERM_BG_COLOR 0x00000000`、`FG 0x0047E27A`、`MUTED 0x005FC98F`、`FRAME 0x00303030`、`ERR 0x00FF9070`）；终端只有内部文字绿色，标题栏/边框保持中性深色（既有用户偏好/经验）。
- **主题与配置**：`load_pal()`（desk_shell.c ~5534）默认浅暖 topbar `#E8DFD0`/accent `#A87F42`/window `#FAF6EE`/bg `#1B3D46`；theme==2 DEEP TEAL（topbar `#211F26`/accent `#C9A96E`/bg `#161B20`）；theme==3 WARM AMBER（topbar `#F0E0C7`/accent `#A56830`/bg `#523A2A`）；ring3 不读 `config.hsqml` 的 `Theme` 块；主题存 `/data/k2_theme`、缩放在 `/data/k2_uiscale`（WIP 之前的 12-28 日志 `ui_scale auto boot target=100% active`）。
- **状态文件**：`/data/k2_drvupd.state`（WIP drvupd 写）、`/data/k2_uiscale`、`/data/k2_theme`、`/lang.conf`、`/etc/hepushell/config.hsqml`、`/account.conf`、`/system.conf`。

## 6. 工具链、构建与验收工具

- **用户态**：`user/Makefile` 定义 `TARGETS`、K2 GUI targets（`k2apps/*_gui.elf`、calculator、terminal）、`udesk64.elf`（`desk_shell` + `oobe_ui` + 壁纸解码 + libhepuui 链接）；`user/ulib.h` 是 header-only libc/syscall；`user/ldso/` 为 32 位动态链接器（不在 64 位主线构建）。
- **HUG 打包**：`tools/hug/hug.c` 版本 `0.3.0`（`info/verify/unpack/install/list/info-app/remove/doctor/pack`），支持 HUG3（`hug3_impl.inc`，96B 头、version=3）；`tools/hbuild/hbuild.c` 版本 `0.2.0`；`hug-sdk/examples/{hello-cli,hello-hepu}`、`tools/hbuild/tests/android-hello`。
- **镜像**：`tools/build_uefi_dual.py`（当前 UEFI 双内核镜像）、`tools/make_single_img64.sh`（Legacy 单镜像）、`tools/make_uefi_img.py`、`tools/make_32bit_disk.sh`、`tools/build_combo.sh`（依赖缺失会 exit 2）；`tools/gnu-efi` 为随仓库源码，`make -C tools/gnu-efi` 后 `make -C tools/hepboot/uefi -B`（`hepboot_uefi.efi` 被 `.gitignore:52` 忽略）。
- **门禁/验证**：`tools/gate.sh`（32 位构建、`verify_p1p3.sh` VFS、带盘 32 位冒烟 3 次、`gate64.sh` 64 位 shell UP/SMP2 + desktop SMP2）；`tools/gate64.sh`（构建 64 位内核/用户态/单镜像后跑 `regress/gate64.py`）；`tools/check_docs.py` + `gen_docs_index.py --check`（文档门禁）；`tools/gen_syscall_doc.py --check`（syscall 表口径，当前工作区 WIP 为 155/114）；`tools/check_syscall_unique.py`、`tools/check_gfx_boundary.sh`、`tools/audit_ui_layout.py`/`window_layout_matrix.py`（只针对旧 hpdesk）、`tools/regress/` 下大量专题探针。QEMU 6.2 位于仓库外 `../.toolchain/pkg/root2/usr/bin/qemu-system-x86_64`（TCG 无 KVM）。
- **本轮验证环境**（外部，不在仓库）：`/home/user/Doubao/chats/38462344005044482/devrun/`（mkimg64/lib/boot64/shot64）、`.vm-assets/OVMF_VARS_4M.fd`、`docs/status/evidence-verify-head-2026-12-28/`。

## 7. 文档与工作流规则（修之前必须遵守）

- `tools/check_docs.py`：带 frontmatter 文档 `sys_version` 必须等于 `VERSIONING.md` 的 `0.69.1`（规则 1）；相对 `.md` 链接必须可解析（historical 豁免规则 1/3 但规则 2 不豁免，除 archive/history）；`status=active` 正文不得自称 `V\d+\.\d+` 为当前版本（DOC-06 只能以 0.69.3 候选表述）；active 含未实现类标记会告警；`planning/`、`status/` 顶层必须有 frontmatter；新增/改 frontmatter 后跑 `python3 tools/gen_docs_index.py`（`--check` 必须 PASS）。
- 文档边界：`architecture/OVERVIEW.md`、`KERNEL.md` 为现状权威；`ARCHITECTURE_LAYERS`/`DESKTOP_SHELL`/`GRAPHICS`/`GUIS`/`KERNEL_SCOPE`/`UNIFIED_SOURCE_TREE`/`DYNAMIC_LINKING`/`INSTALL` 等已归档 `historical`；`DESIGN.md` 已于 2026-12-28 全文补读（2402 行），它是设计原则/目标叙述不是现状清单——§12/§14.1/§15.1 已加注，但 §20/§21/§22.3/§23.3 仍残留“无 VFS/直连 ext2”“p_flags W/NX 未实现”等过期现状句，引用前必须按源码纠正（详见 §13 与 `evidence-mastery-2026-12-28/batch5-system-design-full-read.md`）；`ANTI_BURDEN`/`SHELL_DESIGN`/`GRAPHICS_BOUNDARY`/`BOOTLOADER_DECISION_LIMINE` 等已加 2026-12-28 时点注记。
- 用户偏好（memory `mem://preference/p1_AQBCT9ImDUg`）：HepuOS 开发/修 bug 遇问题顺手定位并解决；本轮修不完或不能可靠定位必须登记 `docs/status/OPEN_BUGS.md`（现象/根因判断/影响范围/复现证据/下一步），影响主次同步排入 `docs/planning/ROADMAP.md`；提交前同步状态文档与证据，不把未完成写成已完成。
- 安全红线（旧会话封控教训，经验 `hepuos-drvupd-test-no-host-tunnel.md`）：drvupd 验证禁止起 `0.0.0.0` 监听服务、禁止探测本机端口、禁止 QEMU `guestfwd -cmd` 隧道；QEMU 只用 unix socket monitor + serial 文件。
- 其他既定口径：`hpdesk` 外观/能力正统基线，ring3 统一桌面逐项迁入（`DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md`、`ROUTE_AND_PRIORITIES_2026-12-25.md`）；S4 起 64 位内核不再链接 `hpdesk.c`/`hs_apps.c`/`hs_ui.c`/`hsqml.c`；UDESK 注册名 `udesk`、展示名 `Hepu Desktop (hpdesk)`、二进制 `/bin/udesk64.elf` 是稳定标识。

## 8. 当前工作边界与未提交 WIP（读懂但未纳入提交）

- 工作区有 18 个已修改文件 + 2 个未跟踪项（`kernel/include/hepu_drvupd.h`、`user/apps/drvupd/`），**全部未提交**，属于 P3「联网驱动仓库检查通知」WIP：
  - `syscall.h` 新增 `SYS_DRIVER_REPO_FETCH 270`、`SYS_MAX 271`；`syscall64_full.c` 新增 `wrap_driver_repo_fetch`（仅 `/bin/drvupd.elf`、固定 `http://10.0.2.2:8081/drivers/index.txt`、1-8s 超时、-1/-2/-3/-4/-5 返回、statics 8KB 响应体）；`syscall_num_check.h` 同步计数。
  - `user/apps/drvupd/drvupd.c`（188 行）非驻留 worker：fetch → 解析 `name|category|chipset|desc|size`（丢弃空行/#/不足 4 个 `|`，最多 32 条）→ 原子写 `/data/k2_drvupd.state`（tmp/old rename + fsync）→ 输出 `[DRVUPD] ...`；`user/Makefile` 已加入构建。
  - `desk_shell.c` +109 行（解锁后启动满 1800 tick 且链路 up 时 fork+exec 拉起 drvupd，读取状态文件显示通知文案）；另有 `tools/*.sh`/`regress/*.py`/`vmshot/*.sh` 的路径/引号修补（未逐个核对）。
  - 未提交前不要把这些改动混入 `git add`；是否完成/是否提交由用户指示。
- 当前已记录开放项（`OPEN_BUGS` 顶部摘要）：P1 功能 `SYS-04b`、`OPEN-02` USB 写路径边界、`OPEN-05` 事件日志、`OPEN-06` 服务监督、`OPEN-07` 布局卫生、`OPEN-08` 系统管理命令、`SEC-02/SB-25` 跨核调度、`SEC-11` ext2 底层读失败、`GATE-FLAKE-01`、`N-1` 壁纸缓存；P1 图形 `SHTDWN-01`、`CURSOR-01`；P2 文档 `DOC-01/02/06`、`DEV-DEVRUN-01`；P3 远期 `P3-11`（蓝牙）。
- 仍未实跑/未验证（保持诚实）：32 位内核、Legacy/MBR 单镜像与 combo 脚本、`release_build.sh` 发布流水线、真机 UEFI 硬件链路、KVM 基线（QEMU 只有 TCG）；WIP drvupd 未构建也未做 QEMU 端到端验证（受安全红线约束，只可 unix socket + 无监听方案）。

## 9. 本轮源码阅读覆盖表（诚实边界）

| 区域 | 阅读深度 | 说明 |
|---|---|---|
| `kernel/kernel_main_64.c`（1787 行） | 分段读全文（273-1787） | 初始化顺序、图形/桌面/OOBE/锁屏/shell 回退均按源码 |
| `kernel/arch/x86_64/Makefile`、`user/Makefile`、`user/user.ld` | 主要段落精读 | 编译清单/选项/产物/链接脚本 |
| `entry_64.S`、`multiboot_entry.S`、`hepboot_uefi.c` | 入口/版本/模式/失败计数/加载点精读，其余未逐行 | 关键常量与跳转地址有行号 |
| `syscall64_full.c`（约 7k 行） | 表结构、FB/DRVUPD/入口/分派段精读；第二轮补读用户指针入口、fork/execve 全段、mmap/munmap/mprotect 包装、clone/clone3、fd 表、sys_write/read 接线；第三批补读分派/per-CPU handled、seccomp 原号检查、compat 未映射号、prlimit/ioctl/mremap/FB 包装；第四批补读 fd 分配/dup/pipe2、newfstatat、sigaction/sigprocmask、newuname/prctl/getppid、系统状态/显示/电源/任务/认证/systools/weather 闸门，确认 1 个 P2 + 5 个 P3 | socket 选项/epoll/rseq/waitpid 等辅助分支未逐行 |
| `user_access64.c`（285 行） | 全文精读（第二轮） | 严格用户窗口 `[0x40000000,0x80000000)`、逐页 PTE 检查、自动补页、COW 破页、SMAP 开关、字符串边界 |
| `user_process.c`、`uthread64.c`、`process64_full.c` | 结构体/上限/关键 API 与 exec/PT_INTERP 路径定位；第二轮补读隔离开关默认值、页表创建、`sys_fork` CR3 克隆与子进程挂起快照、exec 参数上限、线程槽（`MAX_UTHREADS=64`）；第四批补读信号 handlers/restorers/sa_masks/投递、RLIMIT_NOFILE 读写 | 未逐行读 4k 行正文 |
| `pmm64.c`/`vmm64.c`/`kheap64.c`/`user_aspace64.c`/`swap64.c`/`blk_cache64.c` | 头注释、常量、API 与关键点抽查；第二轮补读 VMM 缺页/COW 与 `sys_fork` 页表复制、`mm64` 懒分配路径 | 分配器内部算法未逐行 |
| `vfs64.c`/`vfs64_ext2.c`/`ext2_64.c`/`storage_hal64.c` | 接口/路径/设备优先级精读；第二轮补读 8 挂载点、未修改区路径解析/挂载表、共享 ext2 算法 `ppb` 索引、offset 写路径与全量写路径差异，并确认 `OPEN-FS-WRITE-01` | ext2 其余主体/32 位 vfs 未逐行 |
| `net64*.c`/`socket64.c`/`tls12_client.c` | 文件清单、主状态机入口、socket 结构体/类型位精读；第二轮补读 socket 512KB RX 缓冲按需分配、DHCP bound 后固定 TCP 探测与 3 秒忙等（`OPEN-NET-PROBE-01`）；第三批精读 `net64_tcp.c` 连接/缓冲/状态机、`net64_http.c` 解析/重定向/chunked/HTTPS 限制与 `kernel/net/tls12_client.c` 证书链/套件/会话槽 | 其余 IPv6/ARP/DHCP 细节未逐行 |
| `gfx64.c`/`desktop64.c`/`desk_runtime.c`/`desk_udesk.c`/`hs_edid.c` | 初始化/所有权/FB 契约精读；第三批补读后台缓冲池/退休回收、`gfx64_switch_runtime_mode()`、`gfx64_fb_mode_set/restore()` 与启动模式表（确认 `OPEN-GFX-BB-01`） | 渲染/字体/模糊算法未逐行 |
| `desk_shell.c`（约 11.2k 行）+ 9 应用 + `libhepuui` | 结构体/全局状态/主入口/`g_app_specs`/主题色板/协议前 120 行精读；其余 11k 行按函数名定位 | 具体界面绘制与 WIP 改动未逐行 |
| 驱动：`drv_register64.c`/`driver_framework.h`/`ahci64.c`/`usb64.c`/`xhci64.c`/`pci64.c`/`e1000.c`/`rtl8139.c`/`aml64.c` | 文件头/注册表/接口/常量抽查 | 控制器寄存器级实现未逐行 |
| 安全：`auth64.c`/`seccomp64.c`/`capability64.c` | 结构/常量/入口精读；第二轮补读 `auth64_sha256` 55 字节上限与登录/注册拒绝点、seccomp 强制点、能力域/文件权限闸门 | 策略执行细节需查源码 |
| `user/apps/drvupd/` + `hepu_drvupd.h` + WIP diff | 全文读完 | 唯一完整读过的 WIP 新代码 |
| `tools/hug/hug.c`/`hbuild.c`/`build_uefi_dual.py`/`release_build.sh`/`gate64.sh`/`gate.sh` | 命令表/入口/参数/流程段精读 | 数千行工具主体未逐行 |
| 文档（`docs/` 全量） | 现行类逐份过目+校正；历史记录仅定性 | 见 `DOC_DRIFT_AUDIT_2026-12-28.md` 第 1–8 节 |
| 32 位内核/旧桌面 `hpdesk.c`/历史 gfx 栈 | **未精读**（不在 64 位编译清单） | 修 32 位/HP 桌面前需重新按源码读 |
| `kernel/sched/*` 等未编入 64 位的旧模块 | 未读 | 仅确认不参与 64 位构建 |

> 结论：对「64 位主线现状 + 构建/启动/桌面协议/文档规则 + 当前 WIP 边界」已建立可追溯的源码级把握；对算法级细节、32 位路径、真机与发布流水线仍有明确未覆盖区，涉及这些区域的修改前会先补读/补跑，不会凭印象动手。

## 10. 第二轮「继续掌握」补读（2026-12-28 续）

用户要求“继续掌握”后，本轮继续只读精读 64 位主线源码并核对关键不变量；**未改产品源码、未动 drvupd WIP、未重跑 QEMU**。证据与复核输出见 `docs/status/evidence-mastery-2026-12-28/README.md`。

- **用户指针安全底层**（`user_access64.c` 全文 285 行）：严格用户窗口固定 `[0x40000000, 0x80000000)`（`HEPU_STRICT_USER_RANGE=1`），`copy_from_user`/`copy_to_user` 逐页走当前 CR3 四级页表并检查 P/U 位，写路径要求 W=1；`ua_page_ok` 先通过 VMA 调 `mm64_ensure_user_page` 补页；`copy_to_user` 写预检失败时仅对用户窗口内页尝试 `vmm64_cow_break` 再重检（不放行普通只读代码页）；访问用户页统一用 `hepu_user_access_enter/exit` 处理 SMAP AC；`copy_from_user`/`copy_to_user` 对 `size==0` 返回 -1，非法指针写 VGA 日志后返回 -1。`copy_str_from_user` 每跨页检查映射并在 `max_size-1` 处截断；`hepu_is_user_address(END, 0)` 在零长度边界会返回真（当前调用方不影响）。
- **进程与线程边界**：`HEPU_USER_ISOLATION` 默认 1（`user_process.c:134-138`，`-DHEPU_USER_ISOLATION=1`），ELF 进程按隔离页表创建；`MAX_USER_PROCS=44`、`MAX_PROC64_SLOTS=64`、`MAX_UTHREADS=64`；每进程 fd 表 45 槽（44 用户进程 + 1 回退）× `MAX_FILES=256` = 11,520 fd，`cwd` 每槽 256B。`sys_fork`（`syscall64_full.c:4146`）对已用用户页表的进程按**当前 CR3** 调 `uaspace_fork_copy` 克隆地址空间（32 位 ELF 进程的 proc->page_table 可能是模板而非活动 CR3，代码显式取 CR3），复制 fd/凭据并先挂起子进程再快照；`sys_execve_common` 静态上限 `HEPU_EXEC_MAX_ARGC=16`、每参数 256B（`syscall64_full.c:4362-4365`）。
- **内存映射与写时复制**：补读 VMM 缺页/COW 与 `fs_mm_sys.c` 的匿名 VMA 懒分配/换入路径、`sys_mmap/munmap/mprotect` 包装及 `uaspace_fork_copy` 复制；用户页必须在用户窗口内且 PTE 可访问，COW 只读页写入由 `vmm64_cow_break` 解除。
- **VFS/ext2 文件边界**：VFS64 最多 8 个挂载点（`vfs64.c:29-57`）；`SYS_WRITE`/`SYS_PWRITE` 经 `fs_rw_sys.c` 按 64KB 分块并走 `ext2_64_write_file_offset`（偏移上限 0x7FFFFFFF），该 offset 写路径已在 `b062f287` 改为真实 `ppb=block_size/4`。但**整文件写 `ext2_64_write_file_inner` 仍硬编码 256 指针/块**（`ext2_64.c:1567,1588,1609,1612-1613,1652-1655`）：4K 块下从 block 268（1,097,728 B）起写入双重间接，而共享读算法（`ext2_algo.c:173-235`）按 `ppb=1024` 查一级间接，越界内容按未映射块零填充且 `write_file_inner` 仍返回成功。已登记 **`OPEN-FS-WRITE-01`（P2）**：当前用户 `SYS_WRITE` 主路径不受影响，直接调用 `ext2_64_write_file` 的 auth/accounts/notes/klog/registry/IME/shell64/hepu_fs64 等当前缓冲区均远小于阈值，属潜在 API 数据损坏。
- **网络**：`socket64.c:81` 每 socket RX 缓冲 512KB 按需 `kmalloc`（`peer->rx`，不是静态数组）；补读 socket 表/type 位/loopback 队列与 TCP 状态。`net64_postup_probe()`（`net64.c:62-111`，由 `net64_dhcp.c:584-589` 的 BOUND 状态调用一次）除 ICMP 探测网关外，还固定对 QEMU slirp 宿主 `10.0.2.2:8081` 发起 TCP connect，并忙等 `net64_poll` 最多 3 秒；真实网络下 10.0.2.2 不可达时可能同步卡住首次 DHCP 绑定后的调用路径，且现行 `SYSTEM_TOOLS.md` 只写 ICMP 探测。已登记 **`OPEN-NET-PROBE-01`（P3）**。
- **认证与调试痕迹**：`auth64_sha256` 单缓冲仅支持 `len<=55`，超长输入清零哈希（`auth64.c:81-90`），登录/注册入口也有 `>55` 拒绝（`:356,369,388`）；`sys_fork` 每次无条件向 VGA/串口打印 `[SYSCALL] fork()`、`[FORKDBG]`（含用户栈前 8 个 qword、CR3、pcpu/retrip），既泄漏用户栈内容又增加日志噪声，已登记 **`OPEN-HYG-DEBUG-01`（P3）**（`syscall64_full.c:4152-4172,4180-4182`）。
- **新增开放项汇总**：`OPEN-FS-WRITE-01`（P2）、`OPEN-NET-PROBE-01`（P3）、`OPEN-HYG-DEBUG-01`（P3），已同步 `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md` 与 `docs/status/CODE_HYGIENE_AUDIT_2026-12-28.md` §6；`OPEN-FS-RENAME-01`（P1）与 `OPEN-SVC-DESC-01`（P2）仍按上次口径“静态确认、未修”，未在未掌握完成前动产品代码。
- **运行时基线核对**：当前 HEAD 与实跑基线 `43faa927` 相比，`kernel/`、`user/`、`rootfs/`、`tools/gnu-efi`、`tools/hepboot` 仅 `kernel/arch/x86_64/Makefile` 1 行路径修正（`boot_guard.c` 真实路径），其余运行时源码一致；`docs/status/evidence-verify-head-2026-12-28/` 仍对应此运行时代码，但本轮未重跑 QEMU/OVMF、未重建镜像，不把既有证据称作新实跑。
- **仍未完全掌握**：`syscall64_full.c` 其余 150+ 轻量 wrapper 的逐条语义、`gfx64.c` 渲染/字体/模糊算法、`desk_shell.c` 11k 行界面细节、32 位内核/旧 hpdesk 栈与真机/发布流水线。涉及这些区域的修改前仍需补读或补跑，不把本档案当作“完全掌握”的证明；TCP/HTTP/TLS1.2 与 gfx 模式/后台缓冲已在第三批补读（见 §11）。

## 11. 第三批「继续掌握」补读：TCP/HTTP/TLS1.2、gfx64 与 syscall 分派（2026-12-28 续）

用户再次指令“继续”后，本轮只读补读 64 位主线源码（**未改产品源码、未动 drvupd WIP、未重跑 QEMU**；基线 HEAD `b30afa1e`，`syscall64_full.c` 以 `git show HEAD:` 隔离 WIP 核对）。完整行号与复核记录见 `docs/status/evidence-mastery-2026-12-28/batch3-network-gfx-syscall.md`。

- **TCP（`net64_tcp.c`，1701 行）**：`TCP_MAX_CONNECTIONS=64`、每连接 `tcp_mem_t` 内嵌 RX 256KB + TX 32KB + 4 个 OOO 槽（约 294 KiB/连接，`kmalloc` 按连接分配，64 连接满配约 18.4 MiB/32 MiB kheap）；状态机覆盖 LISTEN/SYN_SENT/SYN_RCVD/ESTABLISHED/FIN_WAIT1/2/CLOSE_WAIT/LAST_ACK/TIME_WAIT/CLOSING；出站段走 32 槽 `g_tcp_txq`，公共入口在 `g_tcp_lock` 外 `tcp64_tx_drain()`，避免 `ip64_send`/ARP 等待嵌套 `net64_poll()` 重入；入站校验长度/data_offset/校验和并解析 MSS/WS，listener SYN 分配子槽、支持 OOO、延迟 ACK 40ms、重传、TIME_WAIT 4s、FIN_WAIT2 60s、零窗口探针；timer 在 `net64_tcp_timer` 处理。
- **HTTP（`net64_http.c`，543 行）**：GET/POST/HEAD；`HTTP_HDR_MAX=1024`、`HTTP_URL_MAX=640`、重定向最多 4 次（301/302/303/307/308）；Host 端口、Content-Length、chunked 解码；拒绝 IPv6 字面量；明文 connect 超时 5s、`http64_get` 默认传输超时 15s，响应写入上限由调用方传入（`cap=max_response-1` 并保 NUL）；HTTPS 仅支持 GET 且无 body，POST/HEAD 明确不支持，走 `tls12_client_run`。
- **TLS1.2（`kernel/net/tls12_client.c`，1017 行）**：仅 TLS1.2 + RSA 密钥交换套件 `TLS_RSA_WITH_AES_128_GCM_SHA256 (0x009C)`；校验证书链日期、SAN 优先/CN 兜底主机名、编译期信任锚或运行时 `/cfg/tls-ca.der`（<=4096 B）链验签、transcript 哈希与双向 Finished；单静态会话槽 `g_tls_conns[1]` 不支持并发；`tls12_client_write` 单次上限 1500 字节；不支持 TLS1.3/ECDHE/ECDSA/ChaCha/PSK/会话恢复/压缩/ALPN。源码位于 `kernel/net/` 而非 `arch/x86_64/`。
- **GFX（`gfx64.c`，3529 行）**：后台缓冲按当前模式向 PMM 申请 `w*h*4` 页并清零；旧缓冲进入 4 槽退休表，至少过 `GFX_BB_GRACE_TICKS=1000` ticks 且有后续 present 才释放；`gfx64_switch_runtime_mode()` 要求 bochs dispi 且先 reserve（失败返回 -5）再切换，检查 BAR 一致否则回滚，并补映射新 LFB 页；启动模式表从物理 `0x6100` 读取，最多 16 项，过滤 320..4096×200..2304 后去重排序。**发现 `gfx64_fb_mode_set/restore` 忽略 `gfx64_back_buffer_reserve()` 返回值（`:2161,2181`），已登记 `OPEN-GFX-BB-01`（P3）**：OOM/大模式时模式已变大而旧后台缓冲仍为小尺寸，后续绘制按新 pitch/height 写旧缓冲可致内核物理页越界写；`restore` 失败还清 saved 标记。（已于 2026-12-29 修复关闭，见 §28。）
- **syscall 分派与边界（HEAD `syscall64_full.c`）**：269 个 `static int64_t (wrap_|sys_)` 函数（含内部函数，不等于注册数；注册仍 154 项=113 语义+39 外部+2 ENOSYS）。`syscall64_dispatch()` 用每 CPU `g_syscall64_handled[16]` 与返回值分离“处理过/ENOSYS”；Linux 号表按进程 env_type 由 `compat_gate_translate_nr` 翻译，未映射 Linux 号直接 ENOSYS（防止号碰撞）；seccomp 检查翻译前原始号；未知/空表项去重日志后返回 -38。补读 `select/poll/ppoll`、`mlock/madvise`、`sysinfo`、`ioctl`（dsp/input/tty/fbdev/FIONBIO/TIOCGWINSZ/FIONREAD）、`mremap` 委派 `mm64_mremap`、`prlimit64`（仅 RLIMIT_NOFILE 可写，其余只读/EPERM）、`fb_desc/acquire/flip/release`（owner 唯一、异 pid -16、映射失败清理、reserve 最大运行时模式 VA）。
- **新增开放项**：`OPEN-GFX-BB-01`（P3）已同步 `docs/status/OPEN_BUGS.md`、`docs/planning/ROADMAP.md`、`docs/status/CODE_HYGIENE_AUDIT_2026-12-28.md` §7 与本档案 §11；未修产品代码（该 P3 已于 2026-12-29 修复关闭，见 §28）。
- **边界**：仍未逐条读完 150+ 轻量 syscall wrapper、`gfx64.c` 渲染/字体/模糊算法、`net64` 其余协议（IPv6/ARP/DHCP 细节）、`desk_shell.c` 11k 行界面细节、32 位内核/旧 hpdesk 栈与真机/发布流水线；本轮未重跑 QEMU/OVMF、未重建镜像、未动 WIP。

## 12. 第四批「继续读和整理」补读：syscall 包装、fd/pipe/dup、信号与权限闸门（2026-12-28 续）

用户指令“继续读和整理”后，本轮只读补读 HEAD `syscall64_full.c` 的剩余主要包装与系统工具/权限闸门、`user_process.c` 的信号与 RLIMIT_NOFILE 段（**未改产品源码、未动 drvupd WIP、未重建/未跑 QEMU**；基线 `HEAD=10da9555`，相对上一轮只多 docs 提交）。完整行号和取证见 `docs/status/evidence-mastery-2026-12-28/batch4-syscall-fs-signal.md`。

- **新增开放项（已同步 `OPEN_BUGS.md` 顶部、`ROADMAP.md`、`CODE_HYGIENE_AUDIT_2026-12-28.md` §8 与本档案 §12）**：
  - `OPEN-FS-PIPE-RACE-01`（**P2**）：`sys_pipe_ex()` `:3531-3598` 扫描/占用全局 `g_pipes[]` 与 `sys_files[]` 全程未持 `g_pipe_lock`/`g_fd_lock`，而其他 pipe 路径和 `fs_fd_alloc` 都持锁；SMP2 并发 `pipe/pipe2` 可同槽/同 fd 相撞，造成管道串流/跨进程泄漏、refcount 失配提前回收或 fd 覆盖。未做 SMP2 实跑触发。
  - `OPEN-FS-NOFILE-01`（P3）：`RLIMIT_NOFILE` 只在 `fs_fd_alloc()` `:1250-1258` 夹紧；`sys_pipe_ex()` `:3552-3558` 扫到 256、`fd_dup_to()` `:1313-1349` 只限制 `<MAX_FILES`，`dup/dup2/dup3/fcntl(F_DUPFD)` 可绕过 `prlimit(NOFILE)`；不突破 MAX_FILES 硬上限。
  - `OPEN-FS-AT-01`（P3）：`sys_newfstatat()` `:3516-3527` 只对 `AT_EMPTY_PATH` 用 `dirfd`；其余相对路径直接 `sys_stat(path)` 按 cwd 解析，忽略真实 `dirfd` 和 `AT_SYMLINK_NOFOLLOW` 等 flags。
  - `OPEN-SIG-FLAGS-01`（P3）：`sys_sigaction()` `:3063-3097` 不保存 `sa_flags`，回读仅合成 `SA_RESTORER`；`user_process.c:206-210,775-845` 只存 handler/restorer/sa_mask 且单参投递 handler，SA_RESTART/SA_SIGINFO 等不生效。
  - `OPEN-HYG-STATIC-01`（P3）：syscall 内仍有多处未加锁 static 共享态——`sys_event_log_pull` `static recs[64]` `:6089`、`wrap_cap_audit` `static recs[64]` `:6271`、`wrap_weather_fetch` `static resp/body` `:6705-6706`、`wrap_syslog_tcp_send` `static src_seq` `:6157`；SMP2 并发可串数据/重复源端口。
  - `OPEN-HYG-UNAME-01`（P3）：`sys_newuname()` `:2887-2899` 每次打印 `[UNAME]`，6 次 `copy_to_user` 返回值全忽略且固定返回 0，非法/跨页缓冲可能部分写入却成功。
- **已核实行为**：`sys_pipe_ex` 起始 fd=3、pipe2 的 O_NONBLOCK 落 `status_flags`/O_CLOEXEC 落 `fd_flags`、copy_to_user 失败清管道/双 fd 槽回滚；`fs_fd_alloc` 持 `g_fd_lock` 且夹 nofile、`fd_dup_to` 共享 open file description/offset 并清 CLOEXEC；`sys_fcntl` 覆盖 F_GETFD/F_SETFD/F_GETFL/F_SETFL/F_DUPFD；`sys_openat` 已处理真实 dirfd；`sys_sigprocmask` 对 Linux 位图左移一位、屏蔽 KILL/STOP 并在 sigreturn 恢复；`sys_system_status` get 经 `copy_to_user`、SET_VOLUME/MUTE 仅桌面；`SYS_DISPLAY_SET_MODE` 仅桌面+FB owner+模式表且 remap 失败回滚；`SYS_POWER_ACTION` 仅桌面；`SYS_TASK_KILL` 仅 tasks_gui；`SYS_AUTH` verify/create/login 仅 udesk64、chpw 限桌面/设置中心；`SYS_SYSTOOLS` mount/umount/fsck 限 systools_gui/settings_gui、LOG_CLEAR 仅 systools_gui；`SYS_WEATHER_FETCH` 仅 weatherd 且固定 URL；设备/日志/注册表/关联表快照用 kmalloc 后 kfree。
- **已记录但不另立开放项的简化桩/边界**：`sys_getppid()` `:4613-4619` 固定 0；`sys_lnx64_prctl()` `:4950-4969` PR_GET_NAME 恒写 `"xorg"`、PR_SET_NAME/SET_PDEATHSIG 等 no-op；`sys_newuname` 固定 Linux/localhost/6.0.0/1/x86_64/*。这些是代码注释可见的最小兼容实现，后续按真实使用场景补齐。
- **边界**：仍未逐行核对 socket 选项/epoll/rseq/waitpid 等辅助分支，以及 `gfx64.c` 渲染/字体/模糊算法、`net64` 其余协议、`desk_shell.c` 11k 行界面细节、32 位内核/旧 hpdesk 栈与真机/发布流水线；本轮未重跑 QEMU/OVMF、未重建镜像、未动 WIP。

## 13. 系统设计文档 `docs/architecture/DESIGN.md` 全文补读（2026-12-28）

此前只读了目录、frontmatter 与 §12/§14.1/§15.1 等关键段；本轮已补读全文 2402 行并对照源码核验，证据见 `docs/status/evidence-mastery-2026-12-28/batch5-system-design-full-read.md`。**它定义原则/目标/约束，不是现状清单；现状仍以 `OVERVIEW.md`/`KERNEL.md` 与源码为准。**

- **三条最高优先级约束**：① 兼容层（Windows EXE/Linux ELF/macOS 等外部格式加载与 ABI 翻译）必须用户态化，禁止入内核主干，禁止 `.ko`/Linux 内部结构进主干；② 统一沙盒，外部程序权限默认降级不升级；③ 兼容预期管理，不承诺 100% 兼容，性能只按固定清单实测、不做固定百分比承诺。
- **设计本原/七公理**：内核只做资源隔离管理器；服务与域在用户态；能力唯一授权、零拷贝、每应用独立域、安全底座在内核/业务权限在用户态、兼容层可嵌套但经同一能力 IPC 组合；跨模块/跨域只传句柄/ID/能力令牌，禁止裸指针。
- **通用原语与明确不做**：能力令牌 + 每域句柄表、跨域共享页、同步会合、死亡事件**尚未提供**（§0.8/§0.11.6）；不做核内 uid/gid/cap 业务权限、字符串令牌/按名字授权、ABI 自签硬件能力、透传底层句柄。
- **设计 vs 现状核验**：
  - 单体内核而非微内核；64 位主线仍把部分 Linux/32 位兼容放进内核，违反约束一，属已登记架构债（`OPEN-32-MAPPHYS-01` 等）；后续不新增核内 Linux 业务权限、不扩大内核兼容语义。
  - 高危操作（`sys_mkfs`/`sys_disk_read`/`sys_disk_write`/`sys_reboot`）已走 `syscall_priv_allowed(cap)`（HEAD `syscall64_full.c:128-141`：pid0 / `user_process_cred_has_cap(cap)` / installer 兼容兜底），有进程级 capability 位而非纯进程身份；但仍不是通用能力令牌/每域句柄/可撤销模型。电源/显示/认证/systools/weather 仍是 exe 路径业务门禁（§0.11.6 已承认的过渡差距），不能宣称能力模型已完整落地。
  - `DESIGN.md` 有过期现状句不能当现状引用：§20/§21/§23.3 称“无 VFS、直接 ext2”，实际已有 `vfs64.c/vfs64_dev.c/vfs64_ext2.c`；§22.3 称“p_flags W/NX 未实现、代码页统一 RW”，实际 `elf64.c:63-135` + `user_process.c:60,1005,1113,1767-1794` + `vmm64.c:529-552` 已落 H3 NX/W^X（.text RX、.rodata R、data/stack RW NX、内核写 RX 页拒绝）。文档顶部总注已声明现状以 OVERVIEW/KERNEL 为准，但 §20/§21/§22.3/§23.3 正文仍待后续加注纠正。
- **对后续修复的约束**：P1/P2 内存安全/并发/隔离缺陷优先；兼容类 P3 只做局部正确性，不在内核新增通用 Linux/业务权限模型；设计文档只作原则/目标依据，判断现状先查源码与 OVERVIEW/KERNEL。本次全文补读未发现需新登记的独立源码 bug；已存在的架构差距已在 DESIGN §0.11.6 与本档案记录，不重复挂新 ID。

## 14. `docs/` 全量文件清点与通读（2026-12-28）

按用户“先读完文档里所有的文件”要求，本轮只读清点 `docs/` 全部 **5355 个文件（282.76 MB）**：Markdown 583 个（7.83 MB；active 178、frozen 80、historical 36、completed 10、verified/verified-qemu 12、archived 2、其他 5、无 frontmatter 260）、txt 1803、png 1618、log 876、json 123、jpg 82 等；其余为证据/截图/归档。逐文件生成路径/大小/SHA-256 临时清单，并对全部 583 个 Markdown 做 frontmatter、一二级标题与规则行解析（历史/取证文档按结论与标记核对，现行约束/设计/规划入口全文读过）；3565 个文本类文件（42.8 MB）程序化扫描空文件、UTF-8 异常与 `PANIC-/KUNIT-FAIL/RESULT: FAIL/GATE: FAIL` 标记（82 个历史/取证文件命中，未据此新增运行时缺陷）；1702 张图片校验文件头，1684 正常、18 个 `.png` 实为 WebP。

- **新登记 `OPEN-HYG-DOCIMG-01`（P3）**：`docs/assets/cursors/c0.png`…`c16.png`（17 个，源图）与 `docs/status/evidence-hbuild-android-arm64-2026-12-25/real-device-helloandroid-success.png`（1 个）扩展名为 `.png` 但文件头是 `RIFF…WEBP`；`tools/gen_modern_cursor.py` 经 PIL 按内容嗅探可读，暂不影响生成，但严格 PNG 工具/归档可能异常。未改源资产，已同步 `OPEN_BUGS.md`/`ROADMAP.md`，证据 `docs/status/evidence-mastery-2026-12-28/batch6-docs-full-sweep.md`。
- **覆盖边界（诚实）**：未逐张目视 1702 张截图、未逐行读 876 个历史原始 `.log`（已做扫描）；历史 `docs/history/` 与 `evidence-*` 旧失败记录不当作现行约束。现行权威链：`OVERVIEW.md`/`KERNEL.md` 是现状，`DESIGN.md` 是设计原则，`ROADMAP.md` 是优先级唯一来源，`VERSIONING.md` 是版本，`SYSCALL_ABI.md` 由源码生成，`BUILD.md` 是构建/回归流程。

## 15. 代码修复记录：`OPEN-FS-RENAME-01` 关闭（2026-12-28）

用户指示“现在开始修代码吧”后，首先修复 P1 `OPEN-FS-RENAME-01`，遵循 `BUG_FIX_GUIDELINES` 的证据优先/最小修改/验证闭环；只改 `kernel/arch/x86_64/ext2_64.c`，未触碰 drvupd WIP，证据见 `docs/status/evidence-fix-rename-2026-12-28/README.md`。

- **根因与运行时证据**：`ext2_64_rename_inner()` 两个 `strcpy` 写入 128B 栈缓冲无长度校验；200 字节 basename 经 254B 用户路径可达，反汇编栈布局 `old_name@0x198`、`new_name@0x218`，200 字节名向 old_name 多写 73 字节覆盖 new_name 且丢失 NUL 终止；未修内核临时透传原始错误码测得 `rc=-3`（旧条目未找到），正式接口映射成 `-1` 掩盖了越界；`ext2_create_file_owner()` 的 256B 路径缓冲也缺显式内部入参校验。
- **修改**：rename 先算 `dl/ndl` 与 `old_base_len/new_base_len`，空名/`>= sizeof(old_name)`/`>= sizeof(old_dir)`（新旧路径同规则）立即返回 `-1`，改用 `memcpy+NUL` 并统一 `sizeof`；创建文件同步补 `path` 非空、`dir_len < sizeof(dir_path)`、`name_len ∈ [1, sizeof(file_name))` 检查与 `memcpy`。保持 basename 上限 127（不在本次安全修复中扩到 ext2 255，避免改变语义面）。
- **验证**：干净 `git archive HEAD` 副本仅替换修复版 `ext2_64.c`：64 位内核 rc=0、26 warnings/0 errors（`ext2_64.c` 无告警）、`hepu-kernel64.bin` 1,065,080 B；用户态 rc=0；gnu-efi/UEFI rc=0；`mkimg64.sh` 镜像内 `KERNEL64.BIN` 与构建字节一致。QEMU 6.2 TCG/OVMF 1024MB SMP2 `-nic none` 串口执行 `rename_probe.elf`：短名成功、127 字节成功、200 字节旧名拒绝且文件保留、200 字节新名拒绝且旧文件保留，输出 `[RENAME-PROBE] RESULT: PASS`；`hello.elf` 回归 OK；串口 0 次 `PANIC/STACK SMASH/EXCEPTION`。探针源码/串口/构建摘要/对照日志均已入库。
- **状态**：`OPEN-FS-RENAME-01` 已从 `OPEN_BUGS.md` 移出（当轮新增项余 3 个 P1/P2 + 12 个 P3）；`ROADMAP.md` 顶部记录本轮修复。

## 16. 代码修复记录：`OPEN-SVC-DESC-01` 关闭（2026-12-29）

随后修复 P2 `OPEN-SVC-DESC-01`，证据见 `docs/status/evidence-fix-svc-desc-2026-12-29/README.md`。

- **根因与运行时证据**：`services.c` 两处 `strcpy(def.description, ...)` 向 `description[64]` 写入 84B/93B，第二处覆盖 `service_def_t.status_func`（offset 120..127）低 5 字节且未重设。QEMU/OVMF `SVC_PROBE=1` 修复前对照在 `svc-probe` 第 4 次启动成功后出现 `EXCEPTION vector=0xE rip=0x65727574`（ASCII `"ture"`，来自旧描述 `fixture` 尾部）并 `PANIC-0E`，确认是真实控制流劫持。
- **修改**：新增 `_Static_assert` 校验描述数组大小；新增 `svc_copy_description` 有界复制并替换所有服务描述写入（含 network/gui/audio/heartbeat/residentd/stubs/svc-probe）；residentd 描述缩为 52 字符、svc-probe 缩为 55 字符并显式 `status_func=0`；`services_register` 入库后强制补 name/description 末字节 NUL；`kunit_system_manager.c` 新增 `service_desc_bounded` 用例（检查全部描述 NUL 终止及 residentd status_func 未被覆盖）。
- **验证**：干净 `91f2f15e` 副本仅替换 `services.c` 与 KUnit 文件：64 位常规/`SVC_PROBE=1` 内核均 rc=0、26 warnings/0 errors（`services.c` 无告警），用户态 rc=0，gnu-efi/hepboot UEFI rc=0；32 位内核 rc=0、99 warnings（基线）；QEMU/OVMF SMP2 `-nic none` 修复探针镜像 `svc-probe active healthy`、描述完整显示且之后 `deps=0` 未被覆盖、串口 0 fault；未修对照出现上述 `rip=0x65727574` 故障。
- **状态**：`OPEN-SVC-DESC-01` 已从 `OPEN_BUGS.md` 移出（当轮新增项余 2 个 P1/P2 + 12 个 P3）；`ROADMAP.md` 顶部记录。

## 17. 代码修复记录：`OPEN-FS-WRITE-01` 关闭（2026-12-29）

随后修复 P2 `OPEN-FS-WRITE-01`，证据见 `docs/status/evidence-fix-fs-write-2026-12-29/README.md`。

- **根因与运行时证据**：`ext2_64_write_file_inner` 硬编码 256 指针/块，4K 块下 block 268 被写入路径放入 `i_block[13]` 双重间接，共享读与 offset 写却按 `ppb=1024` 走一级间接，导致 1,097,728 B 后读回零但仍返回原 size；旧内核 QEMU 临时 `wprobe` 在 269/1036/1037 块测试均在偏移 1,097,728 首次不一致（FAIL 3 项）。
- **修改**：`bs=ext2_block_size`、`ppb=bs/4`，`max_blocks` 用 uint64，一级/二级界限与二/三级索引全部按 `ppb` 推导；块偏移/写长/清零用 `bs`。与 `ext2_64_write_file_offset_inner`/共享读路径统一；未改 offset 路径与用户态 `SYS_WRITE`。
- **验证**：`14bff57d` 干净副本仅替换 `ext2_64.c` 后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,272 B（md5 `f0ff605eee92ea37a05f6c51eb4a81ad`）；功能验证用 `/tmp` 临时 `wprobe` shell 命令（补丁存档未入产品源码）在 QEMU/OVMF 4K 块镜像实测 267/268/269/1036/1037 块边界写读逐字节一致、`PASS fails=0`、0 fault；未修对照 `FAIL fails=3`、首错偏移 1,097,728。
- **状态**：`OPEN-FS-WRITE-01` 已从 `OPEN_BUGS.md` 移出（当轮新增项余 1 个 P1/P2 + 12 个 P3）；`ROADMAP.md` 顶部记录。
## 18. 代码修复记录：`OPEN-FS-PIPE-RACE-01` 关闭（2026-12-29）

随后修复 2026-12-28 分区最后一个 P2 `OPEN-FS-PIPE-RACE-01`，证据见 `docs/status/evidence-fix-pipe-race-2026-12-29/README.md`。

- **根因与运行时证据**：`sys_pipe_ex()` 无锁扫描/写入全局 `g_pipes[MAX_PIPES]` 与进程 fd 表，而其他管道路径持 `g_pipe_lock`、fd 分配/dup/close/fork 持 `g_fd_lock`；SMP2 两核并发 `pipe/pipe2` 可撞同一管道槽或同一对 fd。未修 `HEAD` 对照内核在 QEMU/OVMF SMP2 压力探针下子进程 `pid=5/pidx=7` 以退出码 3（写入/读回字节不一致）失败，父进程输出 `[PIPE-RACE] FAIL child stress`。
- **修改**：仅改 `kernel/arch/x86_64/syscall64_full.c`：`pipe_t` 加 `gen` 与 `g_pipe_gen`；`sys_pipe_ex` 在 `g_fd_lock -> g_pipe_lock` 同一临界区分配/初始化管道槽与两个 `FS_FD_STDIO_RESERVED..MAX_FILES` 空 fd（含 path 清零），锁外 `copy_to_user`；失败时 `pipe_rollback_pair` 二次加锁按 `gen` 与 fd 表项匹配回滚，避免误清并发 close/复用后的新对象。未触碰工作区 drvupd WIP。
- **验证**：`03188a2b` 干净副本应用管道补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,144 B（md5 `00b6864c1fe28bca721660409f88253f`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时用户态探针 `pipe_race_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none`：16 次非法指针 `SYS_PIPE` 返回 -1 后正常 `pipe2` 可用（回滚无泄漏）；2 子进程+父进程各 2500 次并发 `pipe2(O_NONBLOCK|O_CLOEXEC)` 唯一序列写读比对全部通过，`[PIPE-RACE] RESULT: PASS`、两子退出码 0、串口 0 fault（`[FORKDBG] cpu=0x0`/`[FORKTRAMP] cpu=0x1` 证两核）；未修对照子进程退出码 3、父进程 `FAIL child stress`。
- **状态**：`OPEN-FS-PIPE-RACE-01` 已从 `OPEN_BUGS.md` 移出（2026-12-28 分区余 0 个 P1/P2 + 12 个 P3）；`ROADMAP.md` 顶部记录。提交仅暂存 `HEAD+管道修复` 的 `syscall64_full.c` 内容，工作区 drvupd WIP 保留未提交。

## 19. 代码修复记录：`OPEN-FS-NOFILE-01` 关闭与 socket NOFILE 新项（2026-12-29）

随后处理 2026-12-28 分区首个 P3 `OPEN-FS-NOFILE-01`，证据见 `docs/status/evidence-fix-nofile-2026-12-29/README.md`。

- **根因**：`fs_fd_alloc()` 用 `user_process_nofile_cur()` 夹 open 的扫描上限，但 `sys_pipe_ex()` 固定扫到 `MAX_FILES=256`，`fd_dup_to()` 的空号查找/显式目标校验只看 `<MAX_FILES`，`F_DUPFD` 复用该函数还按“覆盖指定 fd”语义覆写占用槽。
- **修改**：仅改 `kernel/arch/x86_64/syscall64_full.c`：新增 `fd_nofile_limit()`；`sys_pipe_ex` fd 扫描受 `cur` 约束；`fd_dup_to(oldfd,arg,mode)` 分 `FD_DUP_LOWEST`（dup，无空号 EMFILE）、`FD_DUP_FROM`（F_DUPFD，arg<0 或 >=cur 返回 EINVAL，从 max(arg,3) 找最小空号不覆写，无空号 EMFILE）、`FD_DUP_EXACT`（dup2/dup3，目标 >=cur 返回 EBADF，oldfd==newfd 保持 no-op/dup3 EINVAL）。按 Linux man-pages 核对 dup2/dup3 与 F_DUPFD 错误码。未触碰工作区 drvupd WIP。
- **验证**：`5206e022` 干净副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,400 B（md5 `641c9fb921d281df224573ff761577d8`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时探针 `nofile_probe.c`（未入产品）QEMU/OVMF 1024MB SMP2 `-nic none` 36 项检查 `[NOFILE] RESULT: PASS`、退出码 0、0 fault（cur=4/5/6/7 下 pipe/pipe2/open/dup/F_DUPFD/dup2/dup3 全边界）；未修对照 14 项 FAIL（pipe/dup 越限成功、F_DUPFD 越限/覆写 fd 4、dup2/dup3 目标 6 成功）。
- **新发现**：`socket64.c` 的 `alloc_sock()` 固定扫 256..1023 且不查 `user_process_nofile_cur()`，`prlimit(cur=4)` 后 `socket()/socketpair()/accept` 仍可取得高号段 fd（失败返回 EAGAIN 而非 EMFILE）；不在本次范围，已登记 `OPEN-FS-NOFILE-SOCK-01`（P3）并记入 `ROADMAP.md`（2026-12-28 分区余 0 P1/P2 + 12 P3）。

## 20. 代码修复记录：`OPEN-FS-NOFILE-SOCK-01` 关闭（2026-12-29）

随后关闭上一项修复时发现的 socket 高号段 NOFILE 旁路，证据见 `docs/status/evidence-fix-sock-nofile-2026-12-29/README.md`。

- **根因**：`socket64.c` 的 `alloc_sock()` 固定从 256..1023 扫描，不查 `user_process_nofile_cur()`；`socket()/socketpair()/accept/loopback connect` 均经该路径，`prlimit(cur=4)` 后 socket 仍返回 fd 256+，失败返回 `EAGAIN` 而非 `EMFILE`。
- **修改**：仅改 `kernel/arch/x86_64/socket64.c`：`sock64_nofile_limit()` 夹到 1024；`alloc_sock_ex(...,limit_hit)` 扫描 `range=limit-256` 并按 range 取模，受限置 `limit_hit`；`alloc_sock()` 保留为 `limit_hit=NULL` 包装；`socket64_socket()`/`socket64_socketpair()` 在限制/范围内号耗尽时返回 `SOCK64_EMFILE(-24)`，仅内部 `g_socks` 表满返回 `EAGAIN(-11)`；`socketpair` 任一端受限时释放已分配端点。默认 `cur=2048`（完整 256..1023）行为不变；未触碰 drvupd WIP。
- **验证**：`299bbd14` 干净副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,528 B（md5 `cf28a3ef9328c9a8048436784d293dbd`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时探针 `sock_nofile_probe.c`（未入产品）QEMU/OVMF SMP2 `-nic none` 13 项检查 `[SNOFILE] RESULT: PASS`、退出码 0、0 fault：默认 fd 256..1023；`cur=4` socket/socketpair EMFILE；`cur=257` 仅 fd 256 可用后第二个 EMFILE；`cur=300` 44 个 fd 256..299 后第 45 个 EMFILE。未修对照 6 项 FAIL（cur=4 socket 返回 257、socketpair 成功、cur=257 返回 260/261、cur=300 出现 301）。
- **边界**：`socket64` 是全局 fd 号段（非每进程独立），`accept`/loopback 内部 `alloc_sock()` 低限额下会以现有 `EAGAIN` 失败（不再越限但错误码未统一 EMFILE）；未跑 32 位/真机/accept 低限额回归。2026-12-28 分区实际余 0 P1/P2 + 11 P3。


## 21. 代码修复记录：`OPEN-HYG-STATIC-01` 关闭与 drvupd WIP 旁路登记（2026-12-29）

随后处理 2026-12-28 分区静态暂存并发项，证据见 `docs/status/evidence-fix-static-2026-12-29/README.md`。

- **根因与运行时证据**：`syscall64_full.c` 中 `sys_event_log_pull()`（`static event_log_entry_t recs[64]`）与 `wrap_cap_audit()`（`static cap_audit_rec_t recs[64]`）在并发 syscall 间共享同一缓冲，`copy_to_user` 前可被另一调用覆盖；`wrap_weather_fetch()` 的 `static resp/body` 跨阻塞 HTTP 占用；`wrap_syslog_tcp_send()` 的 `static src_seq++` 非原子。修复前对照 QEMU/OVMF SMP2 父子并发探针中，子进程 5000 次 `SYS_EVENT_LOG_PULL` 检测到快照首条与基线不符，退出码 12（wait status 3072），父进程输出 `[STATIC] FAIL event concurrent`。
- **修改**：仅改 `kernel/arch/x86_64/syscall64_full.c`：`sys_event_log_pull()` 改每次调用 `kmalloc(EVENT_LOG_PULL_MAX*sizeof(event_log_entry_t))`，分配失败 -1，`copy_to_user` 失败/成功路径均 `kfree`；`wrap_cap_audit()` 改每次调用 `kmalloc(64*sizeof(cap_audit_rec_t))`，`n<=0`/copy 失败/成功均 `kfree`；`wrap_weather_fetch()` 改每次调用分别 `kmalloc(HEPU_WEATHER_BODY_MAX+1024u)` 与 `kmalloc(HEPU_WEATHER_BODY_MAX)`，所有错误分支与成功路径成对 `kfree`；`wrap_syslog_tcp_send()` 保持 `static uint32_t src_seq` 但改用 `__sync_fetch_and_add(&src_seq,1u)` 再取模 32。未触碰工作区 drvupd WIP。
- **验证**：`3066bcb4` 干净副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,720 B（md5 `68ca7e800523339ef17bfbcdebf234aa`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时探针 `static_race_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none`：父进程 CPU0 与 fork 子进程 CPU1 屏障同步，事件日志各 5000 次拉取校验基线前缀/递增/`last_seq`，`event parent=0 child=0`；先 300 次 `MAP_PHYS` 拒绝填满 256 条能力审计环，再父子各 2000 次并发触发拒绝并读 64 条校验 `ts/reason/rights/handle_idx`，`cap_audit parent=0 child=0`；最终 `[STATIC] RESULT: PASS`、退出码 0、0 fault。未修对照内核（md5 `0d03a465fa8c26e598377bb327430e52`）同一探针事件日志子进程退出码 12、`FAIL event concurrent`、退出码 2、0 fault。
- **新发现/边界**：未提交 drvupd WIP 的 `wrap_driver_repo_fetch()` 也有同构 `static resp/body`，按用户红线未改动，已登记 `OPEN-HYG-STATIC-DRVUPD-01`（P3，待 WIP 收口时迁移/回归）。`wrap_weather_fetch` 因 `-nic none`/exe 门禁未做运行时 HTTP 拉取，`wrap_syslog_tcp_send` 因无网络仅源码核对；未跑 32 位/真机/未 push。
- **状态**：`OPEN-HYG-STATIC-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 11 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`；此前“12 P3”沿用了含已关闭 `OPEN-HYG-STR-01` 的旧计数，已校正）；`ROADMAP.md` 顶部记录。提交仅暂存 `HEAD+静态修复` 的 `syscall64_full.c` 内容，工作区 drvupd WIP 保留未提交。


## 22. 代码修复记录：`OPEN-HYG-UNAME-01` 关闭（2026-12-29）

继续处理 2026-12-28 分区 `newuname` 项，证据见 `docs/status/evidence-fix-uname-2026-12-29/README.md`。

- **根因与运行时证据**：`syscall64_full.c` 的 `sys_newuname()` 每次调用 `vga_puts("[UNAME buf=0x...")` 打调试日志，逐字段 `copy_to_user` 但完全不检查返回值且最后固定返回 0。修复前对照 QEMU/OVMF SMP2 探针中，有效字段正确，但 `buf=0x1000` 返回 -1 而非 -14，`buf=0x7FFFFFF0`（跨窗口上界）与 `buf=0x7F000000`（窗口内未映射页）均返回 0，`[UNAME-PROBE] RESULT: FAIL count=3`、退出码 1。
- **修改**：仅改 `kernel/arch/x86_64/syscall64_full.c`：删除 `[UNAME buf=...]` 打印；栈上构造 6×65 字节 `utsname`（`memset` 清零后按原字段 `Linux`/`localhost`/`6.0.0`/`1`/`x86_64`/`*` 填充，字段仍 ≤64 字节并保持 NUL 填充）；先 `hepu_is_user_address(buf, 390)` 再单次 `copy_to_user` 并检查返回值，失败返回 `HEPU_EFAULT(-14)`。未触碰工作区 drvupd WIP。
- **验证**：`abfed0fd` 干净 `git archive HEAD` 副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,784 B（md5 `17d847d916fe036a74afa1d483e73655`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时探针 `uname_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none`：有效缓冲字段与 NUL 填充精确匹配；`0x1000`、`0x7FFFFFF0`、`0x7F000000` 均返回 -14；串口无 `[UNAME buf=]`；`[UNAME-PROBE] RESULT: PASS`、退出码 0、0 fault。未修对照干净重建内核（md5 `7ac2a73807e1acf24653232ff63b3f2c`）输出 `FAIL count=3`、退出码 1、0 fault。
- **状态**：`OPEN-HYG-UNAME-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 10 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。未跑 32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。


## 23. 代码修复记录：`OPEN-FS-AT-01` 关闭（2026-12-29）

处理 2026-12-28 分区 `fstatat` dirfd/flags 项，证据见 `docs/status/evidence-fix-at-2026-12-29/README.md`。

- **根因与运行时证据**：`sys_newfstatat()` 只把 `flags & 0x1000` 分流为 `sys_fstat(dirfd)`，其余一律 `sys_stat(path)`：非空相对路径忽略真实 dirfd 而查 cwd，`AT_EMPTY_PATH` 与非空路径组合误走 `fstat(dirfd)`，未识别 flags 静默接受，无效 dirfd 也按 cwd 成功。未修对照探针（dirfd `/data/atprobe_a`、cwd `/data/atprobe_b` 同名 `rel` 123B vs 456B）得到 dirfd 查询 456B，`EMPTY_PATH`+非空路径返回目录，未知 flags/bad dirfd 返回 0，`FAIL count=8`。
- **修改**：`fs_stat_sys.c`/`fs_sys.h` 新增 `sys_stat_kernel_path()`，`sys_stat()` 复用；`syscall64_full.c` 的 `sys_newfstatat()` 校验 flags（只允许 0x100/0x800/0x1000，未知 `EINVAL`），先 `copy_str_from_user` 分流空路径（仅 `AT_EMPTY_PATH` 走 `sys_fstat(dirfd)`，否则 `ENOENT`），绝对路径/`AT_FDCWD` 走原 `sys_stat`，真实 dirfd 相对路径用 `sys_fd_path_copy` + 拼接 + `fs_resolve_user_path` 后走 `sys_stat_kernel_path`，坏 dirfd `EBADF`、坏路径 `EFAULT`。当前 VFS/ext2 stat 不跟随最终符号链接，`AT_SYMLINK_NOFOLLOW` 接受且与现状一致；未新增跟随能力。
- **验证**：`cb08f3c0` 干净 `git archive HEAD` 副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,066,168 B（md5 `c5a5ee4c37b4015468517377cf4cadd7`）；用户态 rc=0/3 warnings，gnu-efi/hepboot UEFI rc=0。临时探针 `at_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none` 跑 22 项检查全过：AT_FDCWD/绝对路径/dirfd 相对、三个合法 flags、空路径、未知 flags、坏 dirfd、`..` 归一化、坏路径，`[AT-PROBE] RESULT: PASS`、退出码 0、0 fault。未修对照干净重建内核（md5 `6662567625b3b21420c8fb329a3ef4e1`）`FAIL count=8`、退出码 1、0 fault。
- **状态**：`OPEN-FS-AT-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 9 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。未跑 32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。

## 24. 代码修复记录：`OPEN-HYG-DEBUG-01` 关闭（2026-12-29）

处理 2026-12-28 分区 `sys_fork` 调试日志/用户栈转储项，证据见 `docs/status/evidence-fix-forkdbg-2026-12-29/README.md`。

- **根因与运行时证据**：`sys_fork()` 每次调用无条件打印 `[SYSCALL] fork() called`、`[FORKDBG] cpu/pcpu/retrip/ursp/w0..w7`（用 `copy_from_user` 读取并逐字打印用户栈前 8 个 qword）、`[FORKDBG] proc_pml4/cr3`、`[SYSCALL] fork: cloned user address space` 与 `[SYSCALL] fork() created child pid`；未修对照 QEMU/OVMF SMP2 实测探针虽 PASS，但串口出现全部 4 类调试噪声。
- **修改**：`kernel/arch/x86_64/syscall64_full.c` 用 `#ifdef HEPU_DEBUG_FORK` 门控上述 5 处调试打印，默认构建不输出；保留 `[SYSCALL] fork() failed` 错误摘要和 `[ASPACE]`/`[PROC64]`/`[USER64]`/`[FORKTRAMP]` 通用日志；未改 fork 逻辑。残留检查仅 `tools/perf_smp_probe.py:235` 解析 `[FORKDBG] cpu=`，默认关闭后该行只在显式 `-DHEPU_DEBUG_FORK` 构建可用。
- **验证**：`280a6a0b` 干净 `git archive HEAD` 副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,656 B（md5 `df874c969ef513e6cc78702846063c70`）；用户态/gnu-efi/hepboot UEFI rc=0。临时探针 `forkdbg_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none` 做 pipe+fork 同步（子进程写 `0x5A` 并 `exit(7)`，父进程校验字节与 `waitpid` 状态）：`[FORK-PROBE] RESULT: PASS`、退出码 0、0 fault、`debug_noise=[]`。未修对照干净重建内核（md5 `df3ee472a75570421d18f2118ab425e5`）上探针同样 PASS，但 4 类门控调试噪声全出现（`len(noise)==4`）、0 fault。
- **状态**：`OPEN-HYG-DEBUG-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 8 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。未测试显式 `-DHEPU_DEBUG_FORK` 构建、32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。

## 25. 代码修复记录：`OPEN-SIG-FLAGS-01` 关闭（2026-12-29）

处理 2026-12-28 分区 `rt_sigaction` 丢弃 `sa_flags` 项，证据见 `docs/status/evidence-fix-sigflags-2026-12-29/README.md`。

- **根因与运行时证据**：`sys_sigaction()` 只保存 handler/restorer/sa_mask，未存储 `sa_flags`；回读固定成仅 `SA_RESTORER`，`SA_SIGINFO`/`SA_ONSTACK`/未知位静默接受；投递时不区分 `SA_NODEFER`，handler 内当前信号总被屏蔽。未修对照 QEMU/OVMF SMP2 探针 `FAIL count=10`：flags 回读截断为 `0x4000000`、`SA_SIGINFO`/`SA_ONSTACK`/未知位返回 0、`SA_NODEFER` 下当前信号仍被屏蔽、fork 子进程继承 flags 截断（exit 24）。
- **修改**：`hepu_sig64.h` 新增 `HEPU_SA_*` 常量与支持掩码；`user_process_t` 新增 `signal_flags[32]`（重置清零、fork 继承），新增 setter/getter；`sys_sigaction()` 在修改状态前校验 `sa_flags & ~(RESTORER|RESTART|NODEFER)`，未支持标志返回 `EINVAL(-22)`，保存 `SA_RESTART`/`SA_NODEFER`，回读真实 flags 并按 restorer 补 `SA_RESTORER`；`user_process_deliver_signals()` 在 `SA_NODEFER` 下不额外屏蔽当前信号，`sa_mask` 仍生效。`SA_RESTART` 仅保存/回读（当前阻塞 syscall 无 EINTR 路径）；`SA_SIGINFO` 三参帧/`SA_ONSTACK`/`SA_RESETHAND` 等未实现语义明确拒绝，不再静默忽略。
- **验证**：`b9ac1f70` 干净 `git archive HEAD` 副本应用补丁后 64 位内核 rc=0、26 warnings/0 errors、`hepu-kernel64.bin` 1,065,912 B（md5 `a8f141cdb17588d4cb8cc2fb5e7a9b38`）；用户态 3 warnings/0 errors、gnu-efi/hepboot UEFI rc=0。临时探针 `sigflags_probe.c`（未入产品）在 QEMU/OVMF 1024MB SMP2 `-nic none`：flags/mask 回读全匹配、三个未支持标志返回 -22 且不改写原动作、`SA_NODEFER` 屏蔽语义与默认屏蔽对照、fork 继承全匹配、SIG_DFL 重置清零，`[SIGFLAGS] RESULT: PASS`、退出码 0、0 fault。未修对照干净重建内核（md5 `4a8190d6deca377f452790b66b067f5c`）`FAIL count=10`、退出码 1、0 fault。
- **状态**：`OPEN-SIG-FLAGS-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 7 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。未跑 32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。

## 26. 文档资产修复记录：`OPEN-HYG-DOCIMG-01` 关闭（2026-12-29）

处理 2026-12-28 分区 18 个 `.png` 实为 WebP 项，证据见 `docs/status/evidence-fix-docimg-2026-12-29/README.md`。

- **根因与对照**：历史光标源图/真实设备截图以 WebP 容器保存但沿用 `.png`；PIL 按内容嗅探使 `gen_modern_cursor.py` 未报错，门禁也未校验 PNG 魔数。干净 `git archive HEAD` 副本上复制新门禁运行得到 18 条 `[PNG-MAGIC]`（`warns=0 errors=18`），其余 1,600 个 `.png` 正常。
- **修改**：18 个文件重编码为真 PNG（光标 17 个 RGBA 128×128、截图 RGB 1080×2400），逐文件解码像素等价；`tools/check_docs.py` 新增规则 8，遍历 `docs/**/*.png` 校验前 8 字节 `89504e470d0a1a0a`，否则 `[PNG-MAGIC]` 阻断。
- **验证**：修复后 `check_docs.py` `warns=0 errors=0`、`gen_docs_index.py --check` rc=0；全量 1,618 个 docs `.png` `bad=0`；未改文件名/引用，未触碰 WIP `tools/gen_modern_cursor.py`。文档/门禁资产修复未重建镜像/QEMU。
- **状态**：`OPEN-HYG-DOCIMG-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 6 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录；未 push。

## 27. 代码修复记录：`OPEN-NET-PROBE-01` 关闭（2026-12-29）

处理 2026-12-28 分区 DHCP 绑定后固定 TCP 探测/3 秒忙等项，证据见 `docs/status/evidence-fix-netprobe-2026-12-29/README.md`。

- **根因与源码事实**：`net64_postup_probe()` 在 DHCP `BOUND` 首次调用时除非阻塞 ICMP echo 网关外，固定对 QEMU slirp `10.0.2.2:8081` 发起 `tcp64_connect()`，并循环 `net64_poll()` + volatile 空转最多 3 秒；`SYSTEM_TOOLS.md` 只描述 ICMP 探测。真实网络 10.0.2.2 不可达时会阻塞绑定后首次轮询最多 3 秒。
- **修改**：`net64.c` 默认路径只保留一次性非阻塞 `icmp64_ping(gw)`；TCP 探测、日志、`rtc64_get_timestamp()` 3 秒忙等、`tcp64_close()` 整段移入 `#ifdef HEPU_NET_DEBUG_PROBE`（默认未定义，不参与编译）；`SYSTEM_TOOLS.md` 两处描述同步为默认仅非阻塞 ICMP、开发开关默认关闭。未改 DHCP/TCP 状态机。
- **验证**：干净 `git archive HEAD` 副本默认构建 64 位内核 rc=0、26 warnings/0 errors、1,065,656 B（md5 `a592d6cc3e45fe3c7c027d3531abd5dc`），用户态 3 warnings/0 errors、gnu-efi/hepboot UEFI rc=0；未修对照 1,065,912 B（md5 `d68bcc94a37f80e7ba7a9a8881abb876`）；显式 `-DHEPU_NET_DEBUG_PROBE` 临时副本可编译（26 warnings/0 errors，md5 `2a3fa9c19cc01fe9047e2b12862445af`）。二进制 `[NET64] Probe: TCP connect` 出现次数 fixed 0 / prefix 2 / debug 2，`[NET64] Probe: ICMP echo` 三版均 1；`net64_postup_probe` 反汇编 call 数 fixed 7（仅 dhcp/gateway/vga/icmp/stack check）vs prefix 21（含 tcp64_connect/rtc/net64_poll/tcp64_get_state/tcp64_close）。QEMU/OVMF 1024MB SMP2 `-nic none` fixed/prefix 均启动到 shell 并执行临时冒烟探针 PASS、0 fault（见 `serial-fixed.txt`/`serial-prefix.txt`）。
- **边界**：按 QEMU 安全红线 `-nic none`，无法运行时触发 DHCP BOUND 做绑定后耗时对照；本项通过默认构建字符串消失与函数调用图裁剪证明忙等已移出产品，并验证开发宏分支可编译。未跑 32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。
- **状态**：`OPEN-NET-PROBE-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 5 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。

## 28. 代码修复记录：`OPEN-GFX-BB-01` 关闭（2026-12-29）

处理 2026-12-28 分区 fbdev 模式切换/恢复忽略后台缓冲扩容失败项，证据见 `docs/status/evidence-fix-gfxbb-2026-12-29/README.md`。

- **根因与源码事实**：`gfx64_fb_mode_set()` 先 `gfx64_dispi_try_mode()`/`gfx64_set_mode()` 扩大几何再调用 `gfx64_back_buffer_reserve()` 且不检查返回值；`gfx64_fb_mode_restore()` 同样忽略 reserve 失败并清 `g_fb_mode_saved.valid`。分配失败时旧小缓冲配新大几何可越界写内核物理页。同源问题：`gfx64_switch_runtime_mode()` 回滚时未恢复旧缓冲、`gfx64_lfb_map_cover()` 忽略映射失败仍推进 `g_lfb_map_bytes`。
- **修改**：`gfx64.c` 引入 `back_buf_plan_t` 事务式 prepare（按目标尺寸分配并清零，不改当前缓冲）/commit（切换并退休旧缓冲）/discard（释放预备页）；`gfx64_fb_mode_set()` 先 prepare，失败返回 -1（`FBIOPUT_VSCREENINFO` 既有路径回 `EINVAL(-22)` 并释放 owner），dispi/LFB 失败回滚旧硬件模式并 discard；`gfx64_fb_mode_restore()` 先 prepare 存档模式，失败保持 `valid=1`，dispi/映射失败回滚当前硬件模式并保持 `valid=1`；扩容先 commit 再 `set_mode`、缩小先 `set_mode` 再 commit；`gfx64_lfb_map_cover()` 返回成功/失败且仅推进已映射前缀；`gfx64_switch_runtime_mode()` 改事务 plan 并对 dispi/BAR/LFB 失败回滚；`tools/audit_ui_layout.py` 静态 needle 同步。未改 syscall owner 逻辑。
- **验证**：干净 `git archive HEAD` 副本修复版 64 位内核 rc=0、26 warnings/0 errors、1,065,656 B（md5 `b1c017bd5f9d65e4a70dde24406dc4af`），用户态 3 warnings/0 errors、gnu-efi/hepboot UEFI rc=0、`audit_ui_layout` PASS；未修对照 1,065,912 B（md5 `d68bcc94a37f80e7ba7a9a8881abb876`）。QEMU/OVMF 128MB SMP2 `-nic none` 低内存夹具（fork 3 子进程各触 61MB、等待空闲页<=1900 页）：未修对照 free=1802 页时 PUT 1920×1091 r=0、GET 1920×1091、`RESULT: FAIL`；修复版 free=1784 页时 PUT r=-22、GET 1920×1080、`RESULT: PASS`；均无 fault。修复版常规 1920×1200 / 1600×900 / 1920×1080 切换与退出恢复 `RESULT: PASS`（`serial-fix-mode.txt`）。
- **边界**：`restore` 分配失败分支通过源码路径核对（prepare 失败返回 -1 且不清 `valid`）与常规恢复回归覆盖，未单独构造切模式后压低内存触发退出恢复失败的运行夹具；未跑 32 位/真机/未 push；主工作区 drvupd WIP 保持未提交。
- **状态**：`OPEN-GFX-BB-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 4 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。

## 29. 代码修复记录：`OPEN-TOOL-QUALITY-01` 关闭（2026-12-29）

处理 `tools/code_quality.py` 全盘粗扫噪声过高、不能直接作门禁项，证据见 `docs/status/evidence-fix-toolquality-2026-12-29/README.md`。

- **根因与源码事实**：旧脚本 `os.walk("kernel")` 扫描全部 `kernel/**/*.c`（含 32 位历史/未编入文件），仅逐行子串匹配，注释/字符串/声明定义/宏/数组大小/常量表/结构体初值全部误报；旧版输出魔法数字 2739、缓冲区风险 459、TODO/FIXME 18、总计 3216。
- **修改**：改为解析 64 位 `kernel/arch/x86_64/Makefile` 的 `C_SOURCES`（变量展开 + `vpath %.c`，188 个唯一 C 文件、0 缺失）；新增词法级 `split_code_comments()` 区分代码/注释/字符串并保留行号；拆分可阻断硬规则（`gets`/`sprintf`/`vsprintf` 无条件调用，排除声明定义；当前 0 命中，发现返回 1）与趋势参考（逻辑表达式内非掩码/非二次幂十六进制候选 151、`strcpy`/`strcat` legacy 调用 28、TODO 注释 1，合计 180）；`-v` 输出逐条明细，未知参数返回 2，任意 cwd 可运行。
- **验证**：真实仓库旧版 3216 项 -> 新版硬规则 0/趋势 180 项、rc=0；`-v` 222 行、从 `/tmp` 运行输出一致。合成隔离树 `/tmp/cq-test`（2 个 C 文件，其中一个经 vpath 以 basename 解析）验证注释/字符串/`const`/声明/二次幂掩码过滤、vpath 解析、`strcpy` 趋势 1、TODO 1、`rc=0`；把 `b.c` 改为真实 `gets(buf)` 调用时声明不误报、硬规则 1、`rc=1`。纯开发工具不进入内核/用户态/UEFI 构建，未重建镜像/QEMU。
- **边界**：硬规则当前仅含 `gets/sprintf/vsprintf`；`strcpy`/`strcat` 28 处仍为趋势项（未确认越界，不伪装成已修），魔法数字 151 处为趋势项；后续若要升级 `strcpy`/`strcat` 为硬规则需先清理或显式 allowlist。未跑 32 位/真机/未 push。
- **状态**：`OPEN-TOOL-QUALITY-01` 已从 `OPEN_BUGS.md` 移出；2026-12-28 分区实际余 0 个 P1/P2 + 3 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）；`ROADMAP.md` 顶部已记录。

## 30. 工具修复记录：`OPEN-TOOL-CONCURRENCY-01` 非 WIP 部分关闭与两个新登记（2026-12-29）

处理旧测试/辅助脚本全局 `pkill`/`pgrep` 与固定 `/tmp` 路径项，证据见 `docs/status/evidence-fix-toolconc-2026-12-29/README.md`。

- **范围与根因**：`docs/status/OPEN_BUGS.md` 原列 10 个脚本（`check32.sh` WIP + 9 个旧 helper）使用全局 `pkill -f`/`pkill -x`/`pgrep` 或固定 `/tmp/hmon.sock`/`/tmp/hserial.log`/`/tmp/meta_guard*` 等；按相同模式全仓扫描又发现漏列的 `tools/start_qemu.sh`（`pgrep -c qemu-system` + 固定 `/tmp/hmon.sock`）。这些旧脚本按单实例假设编写，并发/宿主另有 QEMU 时会违反 `VM_INSTANCES.md` 硬禁止。
- **修改**：9 个旧 helper 与 `start_qemu.sh` 全部改为 `mktemp -d "${TMPDIR:-/tmp}/hepu-*.XXXXXX"` 独立目录，删除全部 `pkill`/`pgrep`/`killall`，QEMU/代理只按本次 `$!` 或自己的 pidfile/daemonize pid 终止，`trap cleanup EXIT INT TERM` 幂等回收，超时用自建 deadline + TERM→KILL；`hepu_qemu_boot.sh`/`quick_run.sh`/`run_hepu.sh` 支持 `HEPU_IMG` + `snapshot=on` 复用镜像与 `HEPU_QEMU_DATADIR` 兜底；`quick_run.sh`/`run_hepu.sh` 动态 NAT 端口并写自身 pid 文件；`mini_nat_proxy.py` 新增 `HEPU_NAT_PORT`/`HEPU_NAT_LOG`，`vgaread.py` 新增可选 monitor 路径参数；`run_hepu.sh` 的 monitor 截图由 `nc -U` 改为 Python unix socket 避免阻塞挂起；`ext2_meta_guard.sh` 顺带修正无效 `debugfs clrb` 为 `freeb`。
- **验证**：修复前 HEAD 10 脚本 `pkill/pgrep/killall|/tmp/` 扫描 62 行命中，修复后同 10 脚本 0 命中，全仓残余可执行命中仅 `tools/check32.sh`（WIP，未触碰）；10 个 `.sh` `bash -n` 与 2 个 `.py` `py_compile` 通过。`run_concurrency.sh` 两路并发实跑：`mount_full_test` 双 PASS、`hepu_qemu_boot` 双存活且自身 PID 均回收（独立 run_dir/monitor/serial）、`run_hepu` 双截图 OK（动态 NAT 端口 36379/42361，QEMU 均回收）、`quick_run` 双启动（动态端口 40126/40128，自身代理/QEMU 均回收）；无关同名 `qemu-system-i386`/`qemu-system-x86_64` sleeps 哨兵在两轮并发后仍存活并被按自身 pid 清理。`regress32.sh` 单跑 `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1 lines=489` PASS（当时未留串口文件，不计入证据化回归）。
- **新发现/边界**：① 修正 `ext2_meta_guard.sh` 注入命令后实际清零 32 个元数据块位，但 `build_v250/kernel.elf` 启动出现 `[IDE] write: flush FAIL st=0x000000C0`、`[EXT2] selftest: mount FAIL`、`META-GUARD: FAIL`，根因未定位，另立 `OPEN-TOOL-METAGUARD-01`（P3）；② WIP `tools/check32.sh` 仍含全局 pkill 与 `/tmp/c32.*`，另立 `OPEN-TOOL-CONCURRENCY-CHECK32-01`（P3）等 WIP 收口；③ `stress_long.sh` 30 分钟默认时长、`regression.sh`/`start_qemu.sh`（缺 `build/ext2disk.img` 旧夹具）、`regress_linux.sh`（会重建 `BOOT_SELFTEST=1` 内核）仅做静态/语法核对，未做全量实跑；未改内核/用户态/UEFI，未重建镜像，未 push。
- **状态**：`OPEN-TOOL-CONCURRENCY-01` 非 WIP 部分关闭；2026-12-28 分区实际余 0 个 P1/P2 + 4 个 P3（`OPEN-HYG-STATIC-DRVUPD-01`、`OPEN-TOOL-CONCURRENCY-CHECK32-01`、`OPEN-TOOL-METAGUARD-01`、`OPEN-BUILD-WARN-01`）；`ROADMAP.md` 顶部已记录。

## 31. 32 位 ext2 元数据保护对抗闭环与 64 位缺口登记（2026-12-29）

处理 `OPEN-TOOL-METAGUARD-01`，证据 `docs/status/evidence-fix-metaguard-2026-12-29/README.md`。

- **三层根因均定位并修复**：① `tools/ext2_meta_guard.sh` 先 `freeb` 再注入 `/vfs_selftest`，debugfs 把已清成“空闲”的 GDT block 2 分给标记文件，覆盖元数据 → 改为先注入并校验 regular file，再 `freeb`；② `kernel/shared/fs/ext2_shared.h` 偏移 0xCE 的 `s_reserved_gdt_blocks` 被误命名 `s_padding1`，`kernel/fs/ext2_alloc.c:ext2_is_metadata_block()` 未保护 mke2fs 默认 3 个预留 GDT 块（block 3–5），VFS 写阶段把文件/目录分到这些块并覆盖 inode 7（group descriptor inode）→ 字段正名并保护 `s_reserved_gdt_blocks`；③ 非稀疏 64MB 盘触发 QEMU 宿主 fsync 慢，`kernel/drivers/ide.c` FLUSH 后 `ide_wait_not_busy(40000/100000)` 超时 `st=0xC0` → FLUSH 等待提高到 5,000,000 次，登记并关闭 `OPEN-IDE-FLUSH-TIMEOUT-01`（P2）。
- **验证**：`tools/ext2_meta_guard.sh` 输出 `[VFS-TEST] RESULT: PASS`、e2fsck 仅报故意制造的 Block bitmap differences/Free blocks count wrong（无 multiply-claimed/结构损坏）、`META-GUARD: PASS`；非稀疏 64MB 零盘 `[IDE] selftest: write+readback last-sector PASS`；`bash tools/mount_full_test.sh` `MOUNT-FULL: PASS`；32 位内核 make rc=0。
- **新开放项**：检查发现 64 位默认 `kernel/arch/x86_64/ext2_64.c:ext2_alloc_block()` 经 `kernel/shared/fs/ext2_algo.c:algo_alloc_one_cached()` 分配块时完全未跳过元数据块、也没有组 0 bit0 防线，与 32 位 P1-1 原始缺陷同构；登记 `OPEN-EXT2-META64-01`（P1，未修，待接入共享元数据守卫并补 64 位对抗证据）。`docs/design/EXT2_METADATA_GUARD.md` 已同步收口注记与边界。

## 32. 64 位 ext2 元数据保护补齐并关闭 `OPEN-EXT2-META64-01`（2026-12-29）

- **根因**：64 位默认分配路径 `ext2_64.c:ext2_alloc_block()` → `ext2_algo.c:algo_alloc_one_cached()` 与 `ext2_64.c` fallback 分配器都不识别元数据块，也无组 0 bitmap bit0 防线；元数据位图位被清零后，数据文件会被分到超级块/GDT/预留 GDT/位图/inode 表块并清零覆盖。
- **修改**：`ext2_shared.h` 新增共享 `ext2_metadata_block_p()`/`ext2_block_is_metadata()`，覆盖每组组首超级块/GDT/`s_reserved_gdt_blocks` 预留 GDT/块位图/inode 位图/inode 表；`ext2_algo.h`/`ext2_algo.c` 组缓存记录 inode bitmap/inode table 块数，候选块先过共享守卫，组 0 位图首字节为 0 时清缓存返回失败；`ext2_64.c` fallback 分配器补组 0 `bitmap[0]==0` 失败返回并在置位前跳过元数据块。
- **验证**：干净 `git archive HEAD` 副本 + 4 个修复文件构建 64 位内核 rc=0，`hepu-kernel64.bin` 1,067,064 B，sha256 `44ec7b06114e1fd41e96475c95186d29896abf27398348cb14239b102bb1f5a2`。224MB ext2 根分区先注入 `/c32.txt` 再清零 13 个元数据位图位：旧 64 位内核 `/c64.txt` 分到 block 3，e2fsck 报 `/s4dir` 目录损坏、inode 103 refcount 错误、大范围 Block bitmap differences 与 free count 错误（`META64-GUARD: FAIL`）；修复版 `/c64.txt` 分到普通块 4604，e2fsck 仅报故意制造的 `Block bitmap differences: +(2--4) +(15--17) +(32769--32772) +(32783--32785)` 与 `Free blocks count wrong`，无 multiply-claimed/illegal block/结构损坏（`META64-GUARD: PASS`）。证据 `docs/status/evidence-fix-meta64-2026-12-29/README.md`。
- **边界与状态**：默认盘验证覆盖 `ext2_algo.c` 分配路径；`ext2_64.c` fallback 分支同样接入守卫与组 0 bit0 防线，但未单独构造触发；未覆盖任意元数据位组合与掉电时序。`OPEN-EXT2-META64-01` 已关闭，`OPEN_BUGS.md`/`ROADMAP.md`/`EXT2_METADATA_GUARD.md` 已同步；未触碰用户未提交的 drvupd/check32 WIP。

## 33. 关闭 `OPEN-EXEC-RC-01`（64 位 exec 返回码按调用帧回传，2026-12-29）

- **核对**：`OPEN-EXEC-RC-01` 原登记为 `s_uproc_last_pid[cpu]` 每核静态槽被同核嵌套 exec 覆盖；当前源码在 `7d7f5273` 已让 `uproc_exec_impl()` 直接 `return pid;`、`hepu_exec_env()` 直接使用局部返回码，静态槽只写不读，遗留旧注释。
- **修改**：删除 `kernel/arch/x86_64/user_process.c` 残留 `s_uproc_last_pid[16]`、写入语句与过时注释，行为不变；同步 `OPEN_BUGS.md`/`ROADMAP.md`/`HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md`。
- **验证**：干净 `git archive HEAD` 副本 + 新 `user_process.c` 构建 64 位内核 rc=0（sha256 `66aedf6926b06eb9f10098f130c77e80aba6cb7cea5da3c7b101d4b7e11bf35c`）；全新 256MB 镜像 QEMU/OVMF `gate64.py --mode shell --smp 2` PASS、0 fault；嵌套同步 exec 内层 `hello.elf` PID=102 返回 `rc=102`，外层 `shell.elf` 返回 `rc=101`（PID=101），全部 65 条 exec/created 记录无错配。证据 `docs/status/evidence-fix-execrc-2026-12-29/README.md`。
- **边界**：未单独复刻桌面终端 `edit`+`logd` 并发时序，但代码已无跨 exec 共享返回槽；未触碰 WIP `syscall64_full.c`。`OPEN-EXEC-RC-01` 关闭。
