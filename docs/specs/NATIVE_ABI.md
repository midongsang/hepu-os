---
title: NATIVE_ABI
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: specs
source_of_truth: kernel/arch/x86_64/compat_gate.c + kernel/arch/x86_64/uproc_loader64.h + kernel/arch/x86_64/user_process.c
---

# 赫普OS 64 位原生 ABI 规范（v1）

本文是 64 位 x86_64 用户态程序的加载、入口、地址空间与系统调用契约。实现真源是
`compat_gate.c`（ABI 判定）、`uproc_loader64.[ch]`（加载与 VA 区间）、
`user_process.c` / `user_stack64.c`（初始栈）与 `syscall64_full.c`（系统调用入口）。

## 1. ABI 分类与 ELF 判定

当前 64 位用户态支持两类 ABI，加载器按 ELF 内容自动判定：

| 分类 | 判定条件（满足任一即 Linux 兼容） | 执行方式 |
|---|---|---|
| **原生 ABI（ENV_NATIVE）** | ELF64、小端、无 `PT_INTERP`、无 `NT_GNU_ABI_TAG`、`e_type == ET_EXEC`、链接基址位于 `[0x40000000, 0x50000000)` | 直接按链接地址映射，系统调用号使用原生 `SYS_*` 表 |
| **Linux 兼容 ABI（ENV_LINUX_COMPAT）** | 有 `PT_INTERP`，或有 GNU ABI tag，或 `e_type == ET_DYN`，或链接基址不在原生区 `[0x40000000, 0x50000000)` | 静态非 PIE 必须链接在兼容区 `[0x50000000, 0x60000000)`；PIE 由加载器在兼容区分配偏置；系统调用号经 `linux_map` 翻译 |

说明：

- Linux 兼容的静态 `ET_EXEC` 若链接基址 `< 0x40000000`（例如默认 `0x400000`），加载器会明确拒绝并提示重建为 PIE；这是 G1 bootstrap 必须使用 `-Wl,-Ttext=0x50000000` 的原因。
- **当前落地口径（2026-12-16）**：Gate G1 的 `hepu-cc` 产物是静态 musl 的 `ET_EXEC`，链接在 `0x50000000` 并带 `.note.ABI-tag`，因此运行在 `ENV_LINUX_COMPAT`，不是纯 `ENV_NATIVE`。原生 SDK/`libhepuui` 目标按本文 `ENV_NATIVE` 契约执行；两条路径共存，不互相替代。

### 1.1 文件格式

- ELFCLASS64、ELFDATA2LSB、EM_X86_64。
- 原生程序：`ET_EXEC`，至少一个 `PT_LOAD`，无 `PT_INTERP`；入口为 `e_entry`。
- Linux 兼容程序：`ET_EXEC`（静态，基址在兼容区）或 `ET_DYN`（PIE），可带 `PT_INTERP`；解释器映射在 `[0x60000000, 0x70000000)`。
- `PT_GNU_STACK` 不要求可执行；用户栈页由内核建立为 NX。

## 2. 用户地址空间布局

| 区间 | 用途 |
|---|---|
| `[0x40000000, 0x50000000)` | 原生程序映像区（`ENV_NATIVE` 代码/数据） |
| `[0x50000000, 0x60000000)` | Linux 兼容程序映像区（静态非 PIE / PIE 加载偏置） |
| `[0x60000000, 0x70000000)` | 共享库 / `PT_INTERP` 解释器区 |
| `[0x6FFFF000, 0x70000000)` 栈页组 | 64 位用户栈：栈顶 `0x70000000`，共 256 页（1 MiB）按需/连续映射；栈向下增长 |
| 其余 `[0x70000000, 0x80000000)` | 保留 |

原生进程初始 `RSP = 0x6FFFF000`（`USER_STACK_TOP - 0x1000`），保留栈顶一页
head-room，避免短程序一进入就贴顶。Linux 兼容进程在栈页组顶部构造 SysV 初始栈，
`RSP` 位于字符串/向量区之下并保留 512 字节余量。

## 3. 进程入口状态

- 段寄存器：`CS = 0x23`（64 位用户代码，RPL3），`SS = 0x1B`（用户数据，RPL3）。
- `RFLAGS`：`IF=1`（初始 `0x202`）。
- 首次进入用户态时通用寄存器全部清零（`RAX..R15 = 0`），避免内核残留值污染
  `rdx`（`rtld_fini`）等 SysV 约定寄存器。
- 原生 ABI：内核不构造 `argc/argv/envp/auxv` 初始栈；`_start` 从空栈开始，参数需由程序自身或运行时库约定。原生程序直接使用 `SYS_*` 号。
- Linux 兼容 ABI：严格按 SysV x86_64 初始栈布局：
  `argc, argv[0..argc-1], NULL, envp[0..envc-1], NULL, auxv[AT_PAIR...], AT_NULL`；
  字符串区位于向量区之上。入口对齐：带解释器时 `RSP % 16 == 0`，静态/PIE 可执行入口 `RSP % 16 == 8`。
  当前 `auxv` 提供 `AT_PHDR/PHENT/PHNUM/PAGESZ/BASE/FLAGS/ENTRY/UID/EUID/GID/EGID/HWCAP/CLKTCK/SECURE/RANDOM/EXECFN/AT_NULL`（17 项）。

## 4. 系统调用 ABI

- 入口指令：`syscall`（64 位）。
- 调用号：`RAX`；参数：`RDI, RSI, RDX, R10, R8, R9`；返回值：`RAX`；错误用负 errno 返回。
- 原生 ABI：直接使用 `kernel/include/syscall.h` 的 `SYS_*` 号；处理器表见 `docs/specs/SYSCALL_ABI.md`。
- Linux 兼容 ABI：用户传入 Linux x86_64 调用号，内核在入口经 `compat_gate_translate_nr()`（`linux_map[460]`）翻译为 `SYS_*`；未映射号返回 `-ENOSYS`，不静默当成其他调用。
- 32 位 `int 0x80` 仅属于 IA32 兼容层，不在本原生 ABI 范围内。
- 阻塞/非阻塞语义属于各调用定义（参见 SYSCALL_ABI）；工具链验收必须用真实系统调用探针取证。

## 5. sysroot 与工具链布局（当前 bootstrap）

```
/usr/bin/hepu-cc                  静态 TCC 0.9.28rc（默认 -static -Wl,-Ttext=0x50000000）
/usr/bin/tcc                      同源 TCC，显式参数可用
/usr/lib/tcc/                     TCC 私有 include/libs（libtcc1.a 等）
/usr/include/                     musl 1.2.5 头文件
/usr/lib/x86_64-linux-gnu/        crt1.o crti.o crtn.o libc.a libm.a libpthread.a libdl.a libcrypt.a
/bin/                             用户命令与测试探针
```

- 宿主只负责生成并注入 bootstrap `tcc` 与 musl sysroot；G1–G5 验收必须在 HepuOS 内部编译/链接/运行。
- `hepu-cc` 当前默认链接参数仍是 Linux 兼容基址 `0x50000000`；纯原生 SDK 编译模式在 P2 GUI SDK / 原生 libc 适配时切换，不改变旧二进制兼容性。

## 6. ABI 版本与兼容规则

- 本文 `abi_version = 1`，对应 HUG2 头部 `abi_version` 字段。
- 新增字段/调用只做增量扩展；已发布二进制依赖的地址区间、入口寄存器和调用号不得变更。
- `ENV_NATIVE` 与 `ENV_LINUX_COMPAT` 判定是加载器唯一真源；工具链不得用文件名/路径猜测 ABI。

> 2026-12-28 对照源码复核：`compat_gate.c` 的 `HEPU_NATIVE_PROG_BASE/END` = `0x40000000/0x50000000`、`linux_map[460]`；`uproc_loader64.h` 的 `VA_COMPAT_BASE/END`=`0x50000000/0x60000000`、`VA_LIB_BASE/END`=`0x60000000/0x70000000`；`user_stack64.c` 栈顶 `0x70000000` 与 auxv `AT_*` 定义一致。文中 `user_process.c` 行号沿用 12-16 快照，未逐行重核。
