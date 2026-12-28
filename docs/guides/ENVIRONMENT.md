---
title: ENVIRONMENT
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: guides
source_of_truth: README.md「从源码构建」、tools/release_build.sh、env_setup.sh、tools/build_uefi_dual.py
supersedes: null
---

# HepuOS 开发环境维护指南

> 2026-12-28 按当前仓库校正：旧版正文写死的 `/home/user/Doubao/chats/.../hepu_os_src/hepu-os`、`tools/bin`、`tools/firmware`、`build/hepu-os-v0.62.1.img` 等路径在仓库中不存在；`env_setup.sh` 是早期的 apt 源/QEMU/gnu-efi 初始化脚本（它下载的是 `/tmp/gnu-efi-3.0.13`，**不是**本仓库 `tools/gnu-efi` 的必要前置）。
> 宿主构建/运行步骤以 [BUILD.md](BUILD.md) 为准；本节只记环境事实与排障。

## 环境事实（当前仓库）

- 仓库自带 `tools/gnu-efi` 源码，先 `make -C tools/gnu-efi` 生成库；`tools/hepboot/uefi/hepboot_uefi.efi` 被 `.gitignore` 忽略，每次干净检出后需 `make -C tools/hepboot/uefi -B`。
- OVMF 使用发行版包（`/usr/share/OVMF/OVMF_CODE_4M.fd` 与一份可写的 `OVMF_VARS_4M.fd` 副本），仓库不存固件；QEMU 使用系统 `qemu-system-x86_64`。
- 镜像工具缺一不可：`sgdisk`、`mkfs.ext2`/`debugfs`（e2fsprogs）、`mtools`（`mcopy`）、`mkfs.vfat`（dosfstools）；缺时 `tools/build_uefi_dual.py` 会打印 apt 包名并以非零退出。
- 构建产物都在仓库内被忽略目录或 `/tmp`：内核在 `build_x86_64/`（64 位）与 `build_v250/`（32 位），用户态在 `user/build/`，临时镜像默认 `/tmp/hepu_uefi_dual.img`（`HEPU_IMG` 可改）。**重要产物/证据不要只放 `/tmp`**，需要长期保留的复制到项目目录（如 `docs/status/evidence-*/`）。
- `env_setup.sh` 仅作旧环境参考：会改 apt 源并用 sudo 安装 `qemu-system-x86`/`ovmf`；已在正常环境里不必运行。

## 环境初始化（推荐命令）

```bash
cd <hepu-os 仓库根目录>
sudo apt install build-essential gcc-multilib binutils python3 \
  gdisk dosfstools e2fsprogs mtools qemu-system-x86 ovmf
make -C tools/gnu-efi
make -C tools/hepboot/uefi -B
make -C kernel/arch/x86_64 -j4
make -C user -j4
python3 tools/build_uefi_dual.py          # → /tmp/hepu_uefi_dual.img
```

## 常用命令

```bash
# 64 位内核 / 用户态
make -C kernel/arch/x86_64 -j4
make -C user -j4

# 32 位内核（需 -m32 支持）
make -j4

# UEFI 引导器
make -C tools/gnu-efi && make -C tools/hepboot/uefi -B

# 一键产出发布三件镜像（Legacy 单镜像 / UEFI / 32 位 rootfs）
JOBS=4 bash tools/release_build.sh

# QEMU/OVMF 启动 UEFI 双镜像（完整参数见 BUILD.md §4）
qemu-system-x86_64 -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS_4M.fd -drive format=raw,file=/tmp/hepu_uefi_dual.img \
  -m 1024 -smp 2 -vga std -serial file:/tmp/hepu_serial.log
```

## 故障排查

### QEMU 启动后无输出 / 直接进 Protection Mode
1. 串口日志：`tr -d '\000' < /tmp/hepu_serial.log | grep -a "\[BOOT\]\|\[DESK\|\[USER64\]"`；日志混有二进制，记得去 NUL/`-a`。
2. 是否用了被旧 OVMF VARS 污染出 `HepuBootFailCount≥3` 的 NVRAM（菜单显示 `previous boot failures: N -> protection mode forced`）：菜单按 `C` 清零或换干净 VARS 副本。
3. 镜像是否包含 ESP 的 `KERNEL64.BIN` 与 `EFI/BOOT/BOOTX64.EFI`：`build_uefi_dual.py` 的输出日志会打印两段写入信息。

### 编译失败
1. `make -C tools/gnu-efi` 是否先跑过（`tools/gnu-efi/x86_64/lib/libefi.a` 是否存在）。
2. 32 位目标是否缺 `gcc -m32`（`gcc -m32 -E - < /dev/null`）。
3. 新 worktree 是否缺 `tools/hepboot/uefi/hepboot_uefi.efi`（gitignored，`make -C tools/hepboot/uefi -B` 重建）。

### 镜像脚本失败
1. `which sgdisk mkfs.ext2 debugfs mtools mcopy mkfs.vfat` 是否有缺。
2. 重新 `make -C user -j4`：`build_uefi_dual.py` 打包 `user/build/*.elf` 到 `/bin/`，缺了会没有桌面/应用。

## 外部权威参考资源

以下资源在内核开发遇到"为什么 x86 硬件是这样"、"MSR/IO APIC 到底怎么写"、"x86-64 长模式规范细节"等问题时，**优先查这些**，不要靠猜或 Grep 旧代码：

### OSDev Wiki（首查）

| 链接 | 说明 | 赫普OS 对应落点 |
|------|------|----------------|
| [OSDev Expanded Main Page](https://wiki.osdev.org/Expanded_Main_Page) | 全站导航页，777 篇文章，按 Introduction / Design / Hardware / Reference 分类 | **开发排障第一站**：遇到新问题先在这里搜 |

#### 赫普OS 高频使用页

| 话题 | OSDev 页面 | Hepu 源码落点 |
|------|-----------|-------------|
| x86-64 长模式规范 | [x86-64](https://wiki.osdev.org/X86-64) | `multiboot_entry.S` + `irq64_simple.c`（EFER.NXE、CR0.PE、CR4.SMEP/SMAP） |
| 中断门 / IDT / 异常 | [Interrupts](https://wiki.osdev.org/Interrupts) · [Interrupt Descriptor Table](https://wiki.osdev.org/Interrupt_Descriptor_Table) | `irq64_simple.c`（64 位 IDT） |
| 8259 PIC / Local APIC / IO APIC | [PIC](https://wiki.osdev.org/PIC) · [APIC](https://wiki.osdev.org/APIC) | `irq64_simple.c`（主 IRQ 控制器）+ `apic64.c`（定时器/EOI） |
| x86-64 页表（四级） | [Paging](https://wiki.osdev.org/Paging) | `vmm64.c`（PML4/PDPT/PD/PT + 1G/2M/4K + EFER.NXE + 高半区 0xFFFF800000000000） |
| MSR（STAR/LSTAR/SFMASK/GS_BASE） | [Model Specific Registers](https://wiki.osdev.org/Model_Specific_Registers) | `syscall64_simple.c`（MSR_STAR=0xC0000081 / LSTAR=0xC0000082 / SFMASK=0xC0000084 / GS_BASE=0xC0000102） |
| System V ABI x86-64 | [System V ABI](https://wiki.osdev.org/System_V_ABI) · [Calling Conventions](https://wiki.osdev.org/Calling_Conventions) | `entry_64.S` 保存/恢复 r15→rbx；C 侧参数 rdi/rsi/rdx/r10/r8 |
| PS/2 8042 控制器（键盘 IRQ 修复） | [PS/2 Keyboard](https://wiki.osdev.org/PS/2_Keyboard) | `keyboard64.c`（读-改-写配置字节 bit0 + 0xF4 Enable Scanning） |
| PCI 配置空间 + MMIO 映射 | [PCI](https://wiki.osdev.org/PCI) | `pci64.c` + `vmm64_map_page`（ahci64/ehci64 BAR 高区 4KB 页映射） |
| VBE（VESA BIOS Extensions） | [Drawing In a Linear Framebuffer](https://wiki.osdev.org/Drawing_In_a_Linear_Framebuffer) · [VGA Hardware](https://wiki.osdev.org/VGA_Hardware) | `gfx64.c` + `vg64.c`（Stage2 设置模式 → 内核读 0x6000 处信息） |
| AHCI SATA | [AHCI](https://wiki.osdev.org/AHCI) · [SATA](https://wiki.osdev.org/SATA) | `ahci64.c`（BAR5 高区 MMIO + storage_hal 接入） |
| RTL8139 | [RTL8139](https://wiki.osdev.org/RTL8139) | `rtl8139_64.c` |
| ELF 可执行格式 | [ELF](https://wiki.osdev.org/ELF) | `elf64.c` + `uproc_loader64.c`（ET_EXEC/ET_DYN PIE 装载、`PT_INTERP` 解释器加载；ABI 判定见 `compat_gate.c` 与 `docs/specs/NATIVE_ABI.md`） |
| GDT 切换（32→64） | [Global Descriptor Table](https://wiki.osdev.org/Global_Descriptor_Table) | `gdt64.c` + `multiboot_entry.S` |
| CMOS / PIT 定时器 | [Programmable Interval Timer](https://wiki.osdev.org/Programmable_Interval_Timer) · [CMOS](https://wiki.osdev.org/CMOS) | `pit64.c` + `rtc64.c` |
| UEFI | [UEFI](https://wiki.osdev.org/UEFI) | 默认引导器 `tools/hepboot/uefi/hepboot_uefi.c`（`HepuBoot UEFI v0.08`，GOP 取帧缓冲，经 `build_uefi_dual.py`/`make_uefi_img.py` 生成 GPT/ESP 镜像）；Legacy Stage2 仍走 VBE + multiboot 0x6000 块 |
| APIC timer | [APIC Timer](https://wiki.osdev.org/APIC_timer) | `apic64.c` |
| ACPI（RSDT/MADT 定位） | [ACPI](https://wiki.osdev.org/ACPI) · [RSDP](https://wiki.osdev.org/RSDP) | `acpi.c`（高半区 phys_to_virt 访问 >=1GB ACPI 表） |
| Floppy FDC | [Floppy Disk Controller](https://wiki.osdev.org/Floppy_Disk_Controller) | 不使用（直接 IDE/AHCI） |

### QEMU 用户手册

- [QEMU Wiki](https://wiki.osdev.org/QEMU) — OSDev 上的 QEMU OSD 开发专用页（推荐）
- [QEMU Documentation](https://www.qemu.org/docs/master/) — 官方用户手册
  - `-m` 内存大小、`-vga std/none` 图形、`-monitor unix:` 监控通道、`-serial file:` 串口日志、`-netdev` 网卡模型

### Intel / AMD 官方文档

| 文档 | 说明 |
|------|------|
| [Intel 64 and IA-32 Software Developer's Manual, Volume 3](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html) | **x86-64 权威规范**：MSR 列表、CPUID leaf、异常/中断向量、页表、Ring 切换 |
| AMD64 Architecture Programmer's Manual | AMD 对应版本，MSR 定义可能略有不同 |
| [UEFI Specification (UEFI Forum)](https://uefi.org/specifications) | UEFI 引导链（Stage2/HEPBOOT 参考） |
| PCI Local Bus Specification | PCI 配置空间 / MMIO 规范 |

### QEMU monitor 常用命令（自动化测试）

```bash
# 启动时挂 unix monitor
qemu-system-x86_64 ... -monitor unix:/tmp/hepu_mon.sock,server,nowait
# 注入键盘输入
sendkey h/e/l/p/ret
# 截图
screendump /tmp/x.ppm
# 鼠标移动/点击
mouse_move dx dy
mouse_button 1
mouse_button 0
```

> ⚠️ `-vga none` 下 QEMU 没有图形控制台输入路径，`sendkey` 不会被键盘驱动收到——这不是键盘驱动 bug。

### 录屏脚本的定时按键注入（`tools/vmshot/record.sh`）

`record.sh` 在 QMP 循环 `screendump` 抓帧合成 mp4 的基础上，支持录制中途定时注入按键。
第 5 个位置参数 `KEYSPEC` 留空则不注入。

```bash
# 用法: bash tools/vmshot/record.sh <TAG> [DUR_SEC] [FPS] [OUT.mp4] [KEYSPEC]
# 例：录制 80 秒、4fps，第 26 秒按空格进登录页，第 32/36 秒各按一次回车解锁
bash tools/vmshot/record.sh docsrec2 80 4 boot.mp4 "@26=spc;@32=ret;@36=ret"
```

`KEYSPEC` 格式：多个事件用分号分隔，每个事件 `@<秒>=<键>[,<键>...]`。

- 键名（QEMU QKeyCode，脚本内置别名）：回车 `ret/enter/return`；方向 `up/down/left/right`；
  空格 `spc/space`；`tab`；`esc/escape`；退格 `backspace/bs`；字母 `a-z`；数字 `0-9`；
  修饰键 `shift/alt/ctrl/altgr/meta`。未识别的名字原样透传，QEMU 不认会在 QMP 回复里报错，
  脚本记一条 warning，不中断录制。
- 内部按 QEMU 6.2 `send-key` 协议把每个键包成 KeyValue 对象
  `{"type":"qcode","data":<键名>}`；调用方只写键名。

限制：

1. **时间是宿主机墙钟，不是 Guest 时钟**。TCG 软件模拟下 Guest 跑得比宿主机慢，
   `@N 秒`对应的 Guest 进度只是近似，不同轮次会漂移；稳妥做法是把事件时刻留早一点、
   多排一个重复键。
2. 按键走 QMP `send-key`，不依赖 VNC 聚焦；Guest 侧是否消费取决于当时界面绑没绑这个键。
3. 组合键只发一次 keys 数组，不做按下-保持-释放的时序展开；连续文本输入请排多个独立事件。
4. 键码集合以 QEMU 6.2 `QKeyCode` 为准；超出该集合的键名 QMP 会拒绝。
