---
title: "DOC-03：OVERVIEW 运行证据逐条对照（2026-12-02）"
status: frozen
updated: 2026-12-02
owner: status
---
# DOC-03：OVERVIEW 运行证据逐条对照（2026-12-02）

本表把 `docs/architecture/OVERVIEW.md` 中所有 ✅ 条目逐条落到运行证据入口；找不到 64 位运行证据的，在 OVERVIEW 中降为 ⚠️ 并写明边界。

## 口径

- 优先使用 **64 位真实启动/门禁** 日志；32 位证据只能支撑 32 位能力，不能替 64 位 ✅ 背书。
- 源码存在、Makefile 收录只是前两层；没有运行证据的驱动/应用不再标 ✅。
- 证据文件均为仓库内可点开文件，不指向 `/tmp` 临时产物。
- 本轮只改文档与证据索引，不改内核/用户态代码；不需要重跑代码门禁。

## 证据基线

- 64 位启动原始串口：[`overview64-serial.txt`](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)（`/tmp/hepu64_gate_run/shell-up/serial-full.txt` 归档，930 行）。
- 64 位全量门禁：[`gate64-full.txt`](evidence-p1-open04-install-2026-12-02/gate64-full.txt)，`GATE64: PASS`。
- 安装器/目标盘：[`OPEN-04 README`](evidence-p1-open04-install-2026-12-02/README.md)。

## 3.2 内存管理

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| 内存管理（pmm/vmm/kheap/COW） | ✅ 核心 / ⚠️ 安全子项 | 64 位启动 `KHEAP` 初始化、`EFER NXE`、fork/wait4/信号门禁；SMEP/SMAP/brk NX 另列 ⚠️；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)、[GATE64](evidence-p1-open04-install-2026-12-02/gate64-full.txt) |
| user_aspace 私有 PML4 / 隔离 | ✅ | `[USERACC] User window`、fork/wait4 门禁；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |

## 3.3 文件系统

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| ext2 文件系统 | ✅ | 64 位 `[EXT2_64] ext2 found on master drive`、`Verify read`、`[S4] fs selftest PASS`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| 块缓存 | ✅（间接） | ext2 64 位读写全部经 `blk_cache64`，`[S4] write-read PASS`；无独立缓存命中率断言；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| 页换出（框架） | ⚠️（原文已标） | 有原语无进程级调用者，`P1-4` 跟踪 |
| MBR 分区解析 | ✅ | 安装串口打印 `P1/P2/P3` 分区布局；[OPEN-04 install-serial](evidence-p1-open04-install-2026-12-02/install-serial.txt) |
| mkfs（内核版） | ✅ | 安装器 P2/P3 `P2 格式化完成`、`P3 格式化完成`，宿主 `file` 识别 ext2；[OPEN-04 README](evidence-p1-open04-install-2026-12-02/README.md) |
| 自动扩展 | ⚠️ | 仅源码 `ext2_64_expand_to_partition` 与历史版本记录，无 64 位独立运行断言；降级 |
| 三区制挂载 | ⚠️ | 当前只验证 P2/P3 已格式化，未验证 GPT 条目、`/cfg`/`/data` 实际挂载；降级 |
| fsck | ✅ | 64 位串口执行 `fsck`：正常镜像 `CLEAN`；注入坏块指针后报 `Inode 89 bad block pointer[0] = 999999`、`RESULT: ISSUES`；证据 `evidence-vfs-open-mount-2026-12-02/fsck-bad-block.txt`。只读检查，不修复 |
| VFS 抽象层 | ✅ | 64 位 `[S4] mkdir PASS`、`[S4] getdents-nonroot PASS`、`write-read PASS`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)、[32 VFS 契约](vfs-contract-2026-11-30/README.md) |

## 3.4 网络协议栈

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| RTL8139 | ⚠️ | 64 位启动 `[RTL8139] Device not found`；32 位 KUnit `rtl8139 detect/init/mac PASS` 不能替 64 位；降级 |
| e1000 | ✅ | 展示证据中 e1000 MMIO 修复 + TCP/HTTP 收包；[展示证据](evidence-showcase-0.63.0/README.md)、[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| ARP | ✅ | `ARP64 resolved`；[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| IPv4 | ✅ | TCP/ICMP 路径真实收发包；[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| ICMP | ✅ | 展示证据 `ping 4/4`；[展示证据](evidence-showcase-0.63.0/README.md) |
| TCP | ✅ | `TCP64 Connection established`；[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| UDP | ✅ | DHCP/DNS 运行路径使用 UDP；[展示证据](evidence-showcase-0.63.0/README.md) |
| DHCP | ✅ | guest `10.0.2.15`、lease 状态；[展示证据](evidence-showcase-0.63.0/README.md) |
| DNS | ✅ | DNS 解析与 IP 字面量直返；[展示证据](evidence-showcase-0.63.0/README.md) |
| HTTP/1.0 明文 | ✅ | `HTTP64 Received 4450 bytes`；[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| TLS/HTTPS | ⚠️（公共信任锚未内置） | TLS1.2 E2E + `net64_http` HTTPS GET 路由已通过；生产空锚、仅 RSA-GCM；[TLS-E2E](evidence-p1-tls12-e2e-2026-12-02/README.md)、[HTTPS GET](evidence-p1-https-2026-12-02/README.md) |
| Socket API | ⚠️（原文已标） | syscall 组仍 ENOSYS，`P1-1` 跟踪 |
| 链路检测 + 速率 | ✅ | 任务管理器网络状态/速率曲线；[展示证据](evidence-showcase-0.63.0/README.md) |

## 3.5 图形与桌面

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| VBE framebuffer | ✅ | 64 位 `[GFX64] Mode set 1920x1080x32`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt)、[OPEN-04 桌面](evidence-p1-open04-install-2026-12-02/desktop.png) |
| TrueType 字体 | ✅ | `TrueType font loaded (DejaVuSans subset)`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| CJK 中文字体 | ✅ | `CJK font loaded (DroidSansFallback subset)`；中文 UI/输入法证据 [l10n](l10n-m4-2026-11-29/README.md)、[IME](ime-m3-2026-11-28/README.md) |
| Hepu Desktop | ✅ | `[DESKTOP64] Desktop running` + 1920×1080 截图；[OPEN-04 README](evidence-p1-open04-install-2026-12-02/README.md) |
| 桌面应用（终端/文件/任务/设置/编辑器） | ✅（部分） | 文件/设置/终端同框截图 [three-windows](desktop-batch4-2026-11-28/07-three-windows.png)；任务管理器 [taskmgr](evidence-showcase-0.63.0/taskmgr-serial-tail.txt)；编辑器 [IME 截图](ime-m3-2026-11-28/11-persist-boot2-editor.png)；计算器/浏览器/笔记仍占位，不计入本行 |

## 3.6 安全机制

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| 用户指针逐页校验 | ✅ | `sec_test` 的 `valid write ret=24`、`invalid user address` 返回 `-1`、进程正常退出；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| 地址空间隔离（私有页表） | ✅ | `[USER64] Switching ... CR3`、fork/wait4 门禁；[SYS-06](evidence-p1-sys06-fork-sig-2026-12-02/README.md) |
| SMEP | ⚠️ | 64 位串口明确 `SMEP not supported by CPU (not enabled)`、`SMEP=off`；代码有检测/开启，但当前 QEMU 未启用，真机未验；降级 |
| SMAP | ⚠️ | 64 位串口明确 `SMAP not supported by CPU (not enabled)`、`SMAP=off`；降级 |
| brk 分页 + NX/W^X | ⚠️ | `EFER NXE` 已开，但用户 brk 的 PT_NX 无独立运行断言；降级 |
| 用户程序异常只终止自身 | ✅ | `sec_test` 非法用户地址返回错误且不崩溃；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| CSPRNG ChaCha20 | ⚠️ | 启动 `CSPRNG init`、算法/熵源串口有；无 `getrandom` 返回值/熵质量验收；降级 |
| fork COW | ⚠️（原文已标） | 单核闭环，跨核/长期并发由 `SEC-02` 跟踪 |

## 4.1 存储驱动

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| IDE (PATA) | ✅ | 双盘安装读源盘/写目标盘全程；[OPEN-04 README](evidence-p1-open04-install-2026-12-02/README.md) |
| AHCI (SATA) | ⚠️ | 64 位启动 `[AHCI64] No AHCI controller found`；32 位 KUnit `ahci read sector PASS` 不能替 64 位；降级 |
| USB Mass Storage | ✅ | 64 位 `usb mount/umount`、文件写读闭环；[p03 USB](p03-usb-mount-2026-11-30/README.md) |
| NVMe / virtio-blk | ❌（原文已标） | 不在 64 位构建 |

## 4.2 网络驱动

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| RTL8139 | ⚠️ | 同 3.4；64 位未发现设备，降级 |
| e1000 | ✅ | 同 3.4；展示证据 TCP/HTTP，[展示证据](evidence-showcase-0.63.0/README.md) |

## 4.3 输入驱动

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| PS/2 键盘 | ✅ | 64 位 `KEYBOARD64 Keyboard initialized`；OPEN-04 独立启动用 `sendkey` 解锁成功，[standalone-serial](evidence-p1-open04-install-2026-12-02/standalone-serial.txt) |
| PS/2 鼠标 | ⚠️ | 64 位 `MOUSE64 PS/2 mouse ready` 只证明初始化；无移动/点击事件断言；降级 |
| USB HID（键盘/鼠标/复合） | ⚠️ | 无 64 位 HID 输入事件证据；USB 存储不能替 HID；降级 |
| 2.4G 无线 HID 接收器 | ⚠️ | 无真实 2.4G 接收器/复合 HID 输入证据；降级 |

## 4.4 音频

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| AC'97 声卡 | ⚠️ | 64 位启动 `[AC97] No AC'97 audio device found`；32 位 KUnit `ac97 detect/init/volume PASS` 不能替 64 位；降级 |

## 4.5 显示

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| VBE framebuffer | ✅ | 同 3.5；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |

## 4.6 USB

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| EHCI（USB 2.0） | ⚠️ | 原文已注“模拟器异步列表不执行，真机待验证”；无 64 位 EHCI 传输证据；降级 |
| XHCI（USB 3.0） | ⚠️ | 代码/历史任务有，但仓库内无 64 位 XHCI 传输原始日志；降级 |
| USB 核心（设备管理） | ✅ | 64 位 USB 存储枚举/挂载/写读；[p03 USB](p03-usb-mount-2026-11-30/README.md) |

## 4.7 PCI / APIC / ACPI

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| PCI 总线遍历 | ✅ | 64 位 `[PCI64] enumerate count=5` 与设备行；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| APIC（本地+I/O） | ✅ | `[APIC64] Local APIC initialized`、`[IOAPIC] Initialized`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| ACPI 表解析 | ✅ | `[ACPI] MADT found`、`HPET table present`；电池/AML 证据 [battery](evidence-battery-2026-11-27/README.md) |

## 5.1 C 应用

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| hello（原生 ELF64） | ✅ | 64 位 `Hello World from ELF64 user space!`；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| hello_linux（Linux 静态 ELF） | ⚠️ | 镜像 `/bin/hello_linux.elf` 存在并在 `ls` 中列出，但本轮未执行；降级 |
| forktest | ✅ | 64 位 `[FT]`/fork 流程、`[SYS-06](evidence-p1-sys06-fork-sig-2026-12-02/README.md)` |
| sec_test | ✅ | 64 位 `SEC-OK`、`SEC-TEST DONE`、退出码 0；[64串口](evidence-doc03-overview-audit-2026-12-02/overview64-serial.txt) |
| shell64 | ✅ | 64 位串口 shell `hepu@os:~$`；[GATE64](evidence-p1-open04-install-2026-12-02/gate64-full.txt) |
| Hepu Desktop | ✅ | 同 3.5；[OPEN-04](evidence-p1-open04-install-2026-12-02/README.md) |
| install64 | ✅ | 五步安装 + 目标盘启动；[OPEN-04](evidence-p1-open04-install-2026-12-02/README.md) |
| mbrtool | ⚠️ | 镜像内有历史产物，但本轮无 64 位执行日志；降级 |

## 5.2 桌面内置应用

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| 文件管理器 | ✅ | Files 窗口截图 [three-windows](desktop-batch4-2026-11-28/07-three-windows.png) |
| 任务管理器 | ✅ | `Win+M` 打开 + 串口 [taskmgr](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| 系统设置 | ⚠️（部分） | Settings 窗口/Appearance/Panels 有截图；语言/驱动/文件关联未逐项取证；降级 |
| 终端 | ✅ | Terminal 窗口 + 64 位 shell；[three-windows](desktop-batch4-2026-11-28/07-three-windows.png) |
| 编辑器 | ✅ | 编辑器中文上屏截图 [IME](ime-m3-2026-11-28/11-persist-boot2-editor.png) |
| 计算器 / 浏览器 / 笔记 | ⚠️/❌（原文已标） | 占位，不计 ✅ |

## 5.4 网络应用

| OVERVIEW 条目 | 结论 | 证据 / 降级原因 |
|---|---|---|
| DHCP 自动联网 | ✅ | 同 3.4；[展示证据](evidence-showcase-0.63.0/README.md) |
| HTTP 客户端（明文） | ✅ | 同 3.4；[taskmgr 串口](evidence-showcase-0.63.0/taskmgr-serial-tail.txt) |
| DNS 解析 | ✅ | 同 3.4；[展示证据](evidence-showcase-0.63.0/README.md) |
| TLS/HTTPS | ⚠️（公共信任锚未内置） | TLS1.2 E2E + HTTPS GET 路由已通过；[TLS-E2E](evidence-p1-tls12-e2e-2026-12-02/README.md)、[HTTPS GET](evidence-p1-https-2026-12-02/README.md) |

## 结论

- 保留 ✅：有 64 位原始串口/截图/门禁入口，或明确是间接覆盖且路径可追。
- 降为 ⚠️：自动扩展、三区制挂载、RTL8139、AHCI、AC97、EHCI、XHCI、USB HID、2.4G、SMEP、SMAP、brk NX、CSPRNG、PS/2 鼠标、系统设置（部分）、mbrtool、hello_linux。
- 计算器/浏览器/笔记原本就是 ⚠️/❌，本次不改状态，只从“桌面应用”汇总行移除，避免把占位算进 ✅。
- `DOC-03` 关闭不等于这些 ⚠️ 项已经可用；它们仍按 `OPEN_BUGS.md` 的对应开放项/后续批次处理。
