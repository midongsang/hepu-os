<div align="center">

<h1>赫普OS</h1>

<p><strong>从零编写的 32/64 位 x86 操作系统</strong><br>
不基于 Linux · UEFI 双内核 · 同一套桌面 · ext2 · TCP/IP</p>

<p><a href="docs/assets/hepu-demo-0.69.1.gif" title="点击查看 8 秒实拍"><img src="docs/assets/hepu-demo-0.69.1.gif" width="860" alt="赫普OS 64 位桌面演示"></a></p>

<p><sub>v0.69.1 · 1920×1080 · QEMU 实拍：进桌面 → 终端 → 中文输入 → 任务管理器（8 秒 GIF，900×506，3.9 MB）</sub></p>

<p>
<a href="docs/status/VERSIONING.md"><img src="https://img.shields.io/badge/version-v0.69.1-2ea44f" alt="Version"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="License"></a>
<a href="#当前状态"><img src="https://img.shields.io/badge/tested-QEMU-2ea44f" alt="QEMU"></a>
</p>

<p>
<a href="#先看桌面">先看桌面</a>&nbsp;·&nbsp;
<a href="#从源码构建">从源码构建</a>&nbsp;·&nbsp;
<a href="#界面">界面</a>&nbsp;·&nbsp;
<a href="#当前状态">当前状态</a>&nbsp;·&nbsp;
<a href="#文档">文档</a>
</p>

</div>

赫普OS 是一个从固件开始写的 32/64 位 x86 操作系统：自带 UEFI 引导器、内核、图形桌面、
ext2 文件系统和 TCP/IP 协议栈，不基于 Linux。32 位与 64 位各自启动，共用同一套桌面
注册表与绘制路径。

## 先看桌面

三条命令，不编译：

```bash
# 1. 下载仓库和最新 UEFI 镜像
git clone https://github.com/midongsang/hepu-os.git && cd hepu-os && curl -L -o hepu64_uefi.img https://github.com/midongsang/hepu-os/releases/latest/download/hepu64_uefi.img

# 2. 启动到桌面
bash tools/demo.sh --img hepu64_uefi.img

# 3. 启动自检：能拍到锁屏，说明 GUI 已经起来
bash tools/demo.sh --img hepu64_uefi.img --shot 75
```

需要 `qemu-system-x86` 和 `ovmf`；缺依赖时脚本会打印安装命令。没有 OVMF 时：
`bash tools/demo.sh --img hepu64_single.img --legacy`。

- **双内核，一套桌面。** 32 位 i386 与 64 位 x86_64 分别进入内核，但窗口、Settings、
  终端和中文输入走同一套桌面代码。
- **从固件到桌面。** 引导菜单、加载屏、锁屏、桌面四段连续可见，中间没有黑屏空档。
- **不是只跑个壳。** ext2 读写、TCP/IP、ELF 加载、SMP 和 64 位门禁都有可复现的
  QEMU 证据；TLS 1.2 客户端已有完整握手与加密 GET 证据，并支持 `/cfg/tls-ca.der`
  运行期信任锚。动态 glibc 基础路径已恢复（DYN-04），复杂 `DT_NEEDED`/多库依赖未逐项验收。

## 现在能做什么

- **桌面**：1920×1080、四档 UI 缩放、窗口阴影与圆角、Settings、Terminal、Files、
  Task Manager，以及可上屏的简体中文输入法。
- **文件与进程**：ext2 读写、VFS、shell 内 `mount/umount`、`fsck` 基础检查与坏块指针报错；ELF 加载、
  `clone` 单核共享地址空间线程、**117 个系统调用注册表项**（其中 78 项语义实现、36 项外部
  接线、3 项明确 ENOSYS；注册≠可用，见 `docs/specs/SYSCALL_ABI.md`）。64 位 socket 组已接
  本机 loopback（socketpair、bind/listen/getsockname、connect/accept、sendto/recvfrom），
  UP/SMP2 均 `SYS-01: PASS`；`chdir/getcwd`、相对路径、`fcntl` 的 `FD_CLOEXEC/O_NONBLOCK`
  与 `dup` 共享 offset 已在 SYS-04a 接通（`docs/status/evidence-sys04a-posix-2026-12-02/`）；
  64 位 dispatch 已接 `SYS_MOUNT/SYS_UMOUNT`，当前只支持把 boot ext2 以别名挂到空目录
  （单实例边界，证据 `docs/status/evidence-vfs-open-mount-2026-12-02/`）。
- **网络**：e1000 上的 DHCP / ARP / ICMP / TCP / DNS / HTTP 端到端链路；TLS 1.2 客户端
  已编入，2026-12-02 QEMU e1000 + slirp 对 `openssl s_server` 完成完整握手，并通过
  `net64_http` 的 `https://` 路由解出 `[HTTP-E2E] status=200 bytes=1690`；
  shell `https https://10.0.2.2:4433/` 也返回 `HTTP 200, 1644 bytes`
  （`docs/status/evidence-p1-https-2026-12-02/`）。HTTPS 默认端口 443、仅 TLS1.2
  RSA-GCM；编译期默认为空锚，可用 `/cfg/tls-ca.der` 补一张运行期 CA，未放 CA 时失败关闭，
  公开站点证书链尚未逐站验证；HTTPS POST 未支持。64 位 `logd` 已可把 RFC5424
  报文按 `tls` 配置发到远程 syslog（`docs/status/evidence-open05-tls-syslog-2026-12-09/`）。
  64 位 socket syscall 已接本机 loopback（`docs/status/evidence-sys01-socket64-2026-12-02/`），
  但不等同于 e1000/TCP 网卡栈已打通。
- **兼容性**：用户态 `ulib` C 库；通过 `PT_INTERP` 启动 glibc `ld-linux` 的路径已打通，
  `/bin/glibchello.elf` 在 64 位 QEMU 连续 3 次输出 `Hello, World!` 且退出码 0
  （DYN-04，证据 `docs/status/evidence-p1-dyn04-glibc-2026-12-02/`）；静态 PIE/Linux ELF 也可运行。
- **构建**：本机 `gcc -m32/-m64` 直接编译，不需要交叉工具链；最终由
  `tools/build_uefi_dual.py` 产出 256 MB UEFI 双内核镜像。

## 32 位与 64 位

**64 位主线**  
`x86_64` · UEFI · PS/2 + USB HID · e1000 · 1 GB 起

**32 位并行内核**  
`i386` · multiboot / GRUB · PS/2 · e1000 / RTL8139 · 256 MB 起

两支内核共用同一套桌面源码；差异主要停留在架构入口、设备后端和内存管理。
当前所有硬件结论都来自 QEMU，真机只做过有限验证。

## 当前状态

**发布基线：v0.69.1**（2026-12-11，M70 收口：4K 缓冲与显示请求）。legacy stage2 与 UEFI 引导器枚举模式并读 EDID，内核与桌面共用一份模式表；能即时切就不重启，不能则写请求扇区重启生效。默认 UI 100%，仅 EDID 物理尺寸且 DPI>200 才自动 150%。

- **发布候选：v0.69.3**（2026-12-13，Android Limbo 桌面修复）。Dock 放大图标命中区、拖动窗口内容缺失、PS/2 逐字节组包、拖动脏区从“窗口 + 192px”缩到“窗口 + 16px”，并包含 M0 门禁稳定性修复。正式门禁 Legacy 10/10 + UEFI 3/3 已过；待真机复测后 tag/Release。→ [修复与遗留](docs/status/ANDROID_LIMBO_0_69_3_2026-12-13.md)

- **多分辨率与 EDID（M70）**：三条启动路径（Limbo/legacy、UEFI、QEMU dispi）共用引导期探测、统一模式表 `0x6100` 与 EDID 块 `0x6200`；Settings 显示 `Current`/`Firmware`/`Monitor preferred`/`Runtime`，有 dispi 时点击即切，无 dispi 时 `Saved for next boot`；32 位补齐 16/24bpp 扫描输出。M70-7 收口：64 位后台缓冲按需增长到 4K 33MB，运行中 1080p→4K 补 LFB 映射；32 位候选封顶 1080p；LBA32 与 `HEPBOOT.CFG` 的保存请求都能在 Display 页看到并清除。→ [模式探测](docs/status/evidence-m70-1-modes-2026-12-10/README.md) · [显示页](docs/status/evidence-m70-3-settings-2026-12-10/README.md) · [重启生效](docs/status/evidence-m70-2b-bootreq-2026-12-10/README.md) · [32 位](docs/status/evidence-m70-4-32bit-display-2026-12-10/README.md) · [EDID](docs/status/evidence-m70-5-edid-2026-12-11/README.md)
- **16bpp 扫描输出（M69）**：`v0.68.0` 在 1024×768×16bpp 帧缓冲上桌面已初始化却不显示。现在渲染目标与扫描输出解耦：后台/窗口 surface 固定 32bpp XRGB，`present`/`present_region` 经 `gfx64_blit_rect32()` 写 RGB565/BGR888 且只转脏区，`fb_desc_t` 明确描述扫描格式并新增 `FB_DESC_FLAG_ACQUIRE_32BPP`。→ [证据](docs/status/evidence-m69-16bpp-2026-12-10/README.md)
- **桌面与系统管理（M68）**：任务管理器进程行选中 / 结束任务二次确认、Files F9 粘贴、Settings 单实例、Calculator / Notes / About 真实应用、任务管理器中文界面、壁纸切换只淡化壁纸层的 16 帧 Crossfade。→ [P2-3](docs/status/evidence-m68-p23-2026-12-10/README.md) · [P2-4](docs/status/evidence-m68-p24-files-2026-12-10/README.md) · [P2-5](docs/status/evidence-m68-p25-settings-2026-12-10/README.md) · [P2-7](docs/status/evidence-m68-p27-apps-2026-12-10/README.md) · [P1-6](docs/status/evidence-m68-p16-visual-2026-12-10/README.md) · [P2-6](docs/status/evidence-m68-p26-i18n-2026-12-10/README.md)
- **服务与存储（M67）**：64 位 IPC 邮箱与 residentd 服务化、`fsck --fix` 目录/inode 安全修复、图形登录附加账户、安装器重装保留 `/cfg`。→ [IPC](docs/status/evidence-m67-ipc-2026-12-09/README.md) · [OPEN-08](docs/status/evidence-m67-open08-2026-12-09/README.md)
- **稳定化（M66）**：SWAP-01 IDE PIO/块缓存/输入竞态修复、日志两阶段提交与重复窗口结论、SMP2 父子并发 clone 压力 6/6 线程。→ [SWAP-01](docs/status/evidence-v0651-2026-12-09/README.md)
- **门禁**：同一批次提交 32/64 全量 `gate.sh` PASS；正式双镜像再跑 Legacy 10/10、UEFI 3/3、`check_docs` 0 error，上传后回读 digest。

- **SWAP-01 热修复**：IDE PIO 发命令前等 `BSY=0 && DRQ=0`、命令后补 400ns、1KB 块**读写都拆单扇区**；块缓存读/写/失效/flush/stats 加同一把 irqsave 锁；PS/2 IRQ 只处理 `OUTPUT_FULL && !AUX` 的字节。修复镜像 Legacy 10/10，发布构建同一份字节再跑 10/10、UEFI 3/3、32/64 gate PASS。→ [证据](docs/status/evidence-v0651-2026-12-09/README.md)
- **OPEN-05 传输层**：32/64 位 logd 远程 syslog（UDP/TCP）、持久重试队列、按日日志、
  RFC5424/RFC6587；64 位新增 `SYS_SYSLOG_TLS_SEND(242)`，`logd` 配置第三段可写 `tls`，
  每条事件一条 TLS 1.2 短会话，信任锚走 `/cfg/tls-ca.der`。→ [证据](docs/status/evidence-open05-tls-syslog-2026-12-09/README.md)
- **OPEN-06 常驻服务**：residentd 用户态 daemon 生命周期、自启/崩溃重启/孤儿回收、
  `/cfg` 策略持久化与日志轮转。→ [证据](docs/status/evidence-open06-residentd-2026-12-06/README.md)
- **32 位登录与改密闭环**：锁屏、错误口令拒绝、正确口令解锁、Accounts 改密落盘，
  重启后旧口令失效。→ [证据](docs/status/auth32-2026-11-30/README.md)
- **32 位 kheap 主链审计**：移除从未使用的 24 MB `kf_pool` 兜底；1 GB / 256 MB 两档
  回归主链 `bad=0`，当前没有可复现的结构损坏。→ [证据](docs/status/kheap32-2026-11-30/README.md)
- **32 位桌面层池**：约 8 万帧压力回归 `[HPD32-POOL] full=0`；System 页显示真实
  内存、核心数和驱动数。→ [证据](docs/status/desk32-pool-2026-11-30/README.md)

**边界要看清：**

- 换机器最可能踩 VBE 模式号与显存起始、PCI 多级桥下的 BAR 落点、AHCI 厂商差异。
- 明确未对接：NVMe、WiFi（无协议栈）、GPU 硬件加速、音频 / 摄像头 / GPS。
- 仍在收口：64 位 AP 每核队列与迁移、Dock 的 Browser 仍是占位页、安装器真机双盘、
  USB 写盘与高 LBA 真机；图标字体全量管线与设计令牌留到 `0.70.0`。

详细未关闭项见 [`OPEN_BUGS.md`](docs/status/OPEN_BUGS.md)，优先级见
[`ROADMAP.md`](docs/planning/ROADMAP.md)。

## 界面

<p align="center">
  <a href="docs/assets/desktop-32-0.63.0.jpg" title="点击查看原图"><img src="docs/assets/desktop-32-0.63.0.jpg" width="860" alt="赫普OS 32 位桌面"></a>
  <br>
  <sub>32 位桌面 · 与 64 位共用同一套桌面代码 · 点击图片查看原图</sub>
</p>

<details>
<summary><b>更多实拍：64 位桌面 / 启动菜单 / 锁屏 / 任务管理器 / 保护模式</b></summary>
<br>

<p align="center">
  <a href="docs/assets/desktop-0.69.1.jpg" title="点击查看原图"><img src="docs/assets/desktop-0.69.1.jpg" width="720" alt="赫普OS 64 位桌面"></a>
  <br>
  <sub>64 位桌面 · v0.69.1 · 1920×1080</sub>
</p>

<p align="center">
  <a href="docs/assets/boot-menu-0.63.0.jpg" title="点击查看原图"><img src="docs/assets/boot-menu-0.63.0.jpg" width="720" alt="引导菜单"></a>
  <br>
  <sub>引导菜单：64 位、32 位、保护模式，连续失败 3 次自动落到保护模式</sub>
</p>

<p align="center">
  <a href="docs/assets/lock-screen-0.69.1.jpg" title="点击查看原图"><img src="docs/assets/lock-screen-0.69.1.jpg" width="720" alt="锁屏"></a>
  <br>
  <sub>锁屏：大时钟、日期与解锁提示（v0.69.1）</sub>
</p>

<p align="center">
  <a href="docs/assets/task-manager-0.69.1.jpg" title="点击查看原图"><img src="docs/assets/task-manager-0.69.1.jpg" width="720" alt="任务管理器"></a>
  <br>
  <sub>任务管理器：进程、设备与实时负载（v0.69.1，中文界面）</sub>
</p>

<p align="center">
  <a href="docs/assets/text-mode-0.69.1.png" title="点击查看原图"><img src="docs/assets/text-mode-0.69.1.png" width="720" alt="保护模式文本输出"></a>
  <br>
  <sub>保护模式：关闭图形栈后仍能启动到 80×25 文本输出；引导连续失败 3 次会自动落到这里，不会变砖</sub>
</p>

<p align="center">
  <a href="docs/status/evidence-p1-boot-evidence-2026-12-11/raw/text-mode-badvbe.png" title="点击查看原图"><img src="docs/assets/boot-evidence-text-0.69.1.png" width="720" alt="图形初始化失败的启动取证屏"></a>
  <br>
  <sub>图形初始化失败：最后 20 条启动事件打到 80×25 文本屏；32 位早期完整日志走 COM1，64 位正常启动追加 <code>/data/boot.log</code></sub>
</p>

</details>

## 从源码构建

需要 Linux 主机、支持 `-m32` 的 `gcc`；镜像脚本还需要 `mtools`、`e2fsprogs`、
`qemu-system-x86` 与 OVMF。

```bash
git clone https://github.com/midongsang/hepu-os.git
cd hepu-os

make -C tools/gnu-efi
make -C tools/hepboot/uefi -B
make -C kernel/arch/x86_64 -j4     # 64 位内核
make -j4                           # 32 位内核
python3 tools/build_uefi_dual.py   # 输出 /tmp/hepu_uefi_dual.img
```

<details>
<summary><b>依赖安装与 QEMU 启动命令</b></summary>

```bash
sudo apt install build-essential gcc-multilib binutils python3 \
  gdisk dosfstools e2fsprogs mtools qemu-system-x86 ovmf
```

```bash
qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file=OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS_4M.fd \
  -drive format=raw,file=/tmp/hepu_uefi_dual.img \
  -m 1024 -smp 2 -vga std -serial file:/tmp/hepu_serial.log
```

启动到桌面约 50 秒。串口日志混有二进制输出，`grep` 要带 `-a`。真机写盘用 Rufus 的
**DD 模式**，并在固件里打开 UEFI、关闭 CSM/Legacy：镜像 LBA 0 是保护性 MBR，
没有 BIOS 引导代码。

</details>

## 文档

- [系统设计](docs/architecture/DESIGN.md)：从引导、内存、进程到桌面的整体结构。
- [构建指南](docs/guides/BUILD.md)：从源码到双内核 UEFI 镜像。
- [路线图](docs/planning/ROADMAP.md)：现在做到哪、下一步做什么。
- [未关闭问题](docs/status/OPEN_BUGS.md)：仍然开放的内核、驱动与桌面缺口。
- [版本记录](docs/status/VERSIONING.md)：版本号与发布历史。
- [系统调用 ABI](docs/specs/SYSCALL_ABI.md)：32/64 位系统调用契约。
- [全部文档](docs/README.md)。

## 参与

- 讨论：[GitHub Discussions](https://github.com/midongsang/hepu-os/discussions)
- 贡献指南：[`CONTRIBUTING.md`](CONTRIBUTING.md)
- 安全问题：[`SECURITY.md`](SECURITY.md)

## 许可

核心代码采用 **GPLv3**。赫 = 赫然革新、突破壁垒；普 = 普惠自由、全设备通用；
**HEPU** = Hyper Evolve Pure Union。
