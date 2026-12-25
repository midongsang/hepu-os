---
title: 赫普OS 未关闭问题清单
status: active
sys_version: 0.63.0
updated: 2026-11-30（OBS-08 根因定位并升级为 BUG-62：32 位 e1000 RX DMA 与 slab 页重叠，main 单后端已修复；fix/vfs-contract 已合并且 tools/gate.sh PASS；SEC-07 ext2 删除目录项跳过已复核关闭；原记录见下）2026-11-27（BUG-61/OBS-06 修复；OPEN-02 全盘逐扇区读闭环 + 写完成后掉电取证；原记录见下）OBS-08 追加取证进展：二分窗口、垃圾指针定性、TCG 数据断点不可用；**2026-11-18 前**（登记 OBS-08 32 位镜像布局位移敏感、OBS-09 x86 桌面局部刷新未生效；OBS-05 撤销为取帧时机问题；登记 OBS-07 linuxhello 崩溃、64 空口令拒登、ASan/UBSan 链接清单失败、32 KUnit 既有基线失败；文末「台账遗留项清理（2026-11-18）」为 32 位 / 64 位与主机侧遗留项复核记录；2026-11-18 桌面 GUI QEMU 实测：电源菜单、屏保、Accounts、tls12 探针四项均 PASS，结论与证据见文末「实测结论（2026-11-18）」表及 `evidence-desktop-gui-2026-11-18/`。历史：驱动层整固 BUG-52~56；BUG-49 更正为不成立；OPEN-02 复现未成功并写明下一步夹具）
owner: status
source_of_truth: kernel/arch/x86_64/
---

# 未关闭问题清单（OPEN BUGS）

> 只收录未关闭项。已修复项见 history/devlog/ 与 VERSIONING.md。
> 来源标注：DEVLOG=开发日志、BOOTLOADER_PLAN=引导器方案、VERSIONING=版本记录、SOURCE=源码。

## 编号前缀约定（规范化，2026-11-13）

编号前缀不是装饰，它标的是**这条记录定性到什么程度**。写错前缀等于对外
宣称了不成立的结论，后续审计会照着错误的前提往下推。四个前缀各自的
「判据」是必填项：不满足判据就不能用该前缀。

| 前缀 | 含义 | 用它的判据（全部满足） | 不该用它表示 |
|---|---|---|---|
| `BUG-` | 早期开发日志遗留缺陷 | ① 故障可复现 ② 失败点已定位到函数/行 ③ 修复方向明确 | 只知道现象、不知道哪行坏的 |
| `OPEN-` | 开放问题 / 待验证项 | ① 疑点已提出 ② 尚未取得结论性证据 ③ 下一步验证手段已写明 | 已定性为缺陷的（用 BUG/SEC） |
| `SEC-` | 安全审计项 | ① 有明确安全影响（隔离/权限/内存安全/ABI 违背）② 有攻击面或可触发路径描述 | 纯粹的性能或视觉问题 |
| `OBS-` | 观察项（Observation） | ① 现象实测确认 ② **根因未定位** ③ 可观测后果已处理或已缓解并写明 | 已定位根因的（应升级为 BUG/SEC） |

**升级规则**：`OBS-` 一旦定位到根因，必须改判为 `BUG-` 或 `SEC-` 并换号，
在原文保留「由 OBS-xx 升级而来」的说明，不另开一条平行记录——否则同一现象
会在清单里出现两次，一次说"根因未知"，一次说"已修"，读者无法判断哪个是现状。

**编号只增不复用**：条目关闭后号码作废，新问题取下一个未用号，避免历史
日志/提交信息里的旧引用指向另一件事。

**记录形态**：`BUG-`/`OPEN-`/`SEC-` 走上方表格（一行一条，便于扫）；
`OBS-` 因为需要完整证据链（实测数据、排除项、复现条件），采用正文小节
（`## OBS-xx 标题`）记录，不塞进表格。

| 编号 | 问题 | 现状依据 | 状态 |
|------|------|---------|------|
| BUG-13 | **ATA PIO 读盘 BSY 恒 1** —— 根因是三处实现缺陷叠加：①写完 DRIVE/HEAD 寄存器立即读 STATUS，缺 ATA 规范要求的 400 ns 建立时间，读到的是切换前驱动留下的旧状态（"BSY 一直是 1"的直接来源）；②等 DRQ 的循环里 `if (!(status \& BSY)) return -1;` 把「BSY 清零、DRQ 尚未置位」这个**合法过渡态**判成失败；③只查 ERR(0x01) 不查 DF(0x20)。**修复（v0.59.1）**：拆成 `ide_delay_400ns()` / `ide_wait_not_busy()` / `ide_wait_drq()` 三个语义清晰的等待器，过渡态继续等、靠超时兜底、ERR/DF 统一判错。**附带优化**：`read_sectors`/`write_sectors` 从逐扇区发命令改成一条命令连续读（SECTOR COUNT=0x1F2），ext2 读文件的命令数从几十条降到 1 条 | `ide64.c`；实测 3 轮 `[IDE64] Drive ready` + `Drive master: 256MB (LBA48)`，读扇区失败 0 次，desk=1 EXC=0 PASS=1 | 已关闭（2026-11-18 在 f3b3c78 真实挂盘复验通过：slave 256MB IDE 盘 `Drive ready`/`master,slave 256MB (LBA48)`、高 LBA 自检 `cases=0x5 fails=0x0`、8 扇区多扇区回环无 mismatch；证据 evidence-storage/e1-64ide） |
| BUG-49 | **（由 OBS-01 升级而来）启动期 APIC timer 校准依赖 PIT 中断投递，IOAPIC 未配对时必然失败**。校准窗口靠 `pit64_get_ticks()` 推进，而启动早期已切纯 APIC 模式、IOAPIC 重定向表尚未配置，PIT 的 IRQ0 在部分启动里投不进来 → tick 不走 → 校准失败（回归里 `timercal=N`），回退 ICR 使调度 tick 频率错误。**修复（v0.59.1）**：改用 PIT 通道 2 门控（mode0 计数 + 轮询 0x42，1.193182 MHz 硬件基准），与中断投递彻底解耦；并用 5 ms / 20 ms 两个窗口交叉校验（偏差 >20% 判不可信、退回老路径）。实测 8 轮 `timercal=0`，tick_hz 稳定在 61~63 MHz（≈ 1 GHz/16，与 QEMU LAPIC 量级吻合），ICR≈61 500 → 目标 1 kHz | `apic64.c` `apic64_calibrate_via_pit2()`；串口 `[APIC] timer calibrated` 8/8；`inconsistent` 0 次 | **已关闭不成立（v0.59.2 复核，2026-11-17）**：同一份代码实测**每次启动** BSP 与 AP 各打一条 `[APIC] WARN: timer calibration failed, fallback ICR=35000`；原先"8/8 timercal=0"只反映了桌面起来后 `apic64_timer_recalibrate()` 补测成功，**boot 期校准从未成功过**。真实根因与修复见 BUG-52 |
| BUG-50 | **（AUDIT_R3 R3-1 新发现）sys_readdir 的缓冲边界差一**：条目序列化实际写 `l + 3` 字节（name 的 l 字节 + 结尾 0 + type 1 字节 + 结尾 0），但容量检查用的是 `need = l + 2`（`syscall64_full.c:1789` 起）。当前不越界，是因为 break 条件写成 `used + need >= sizeof(kbuf)`（严格 `>=`），通过检查时 `used + l + 3` 恰好不超过 2048 —— **两个错误互相抵消，不是正确**。任何把 kbuf 尺寸改掉、或把 `>=` 改成 `>` 的改动都会立刻越界 1 字节写栈。修复：`need = l + 3`，一行 | `syscall64_full.c` `sys_readdir`（静态 `names[64][256]` 之后） | **已修（V0.59.21，工作区未提交）**：`need = l + 3` + `used + need > sizeof(kbuf)`，按真实长度判断 |
| BUG-51 | **（AUDIT_R3 R3-2 新发现）sys_readdir 输出截断被静默**：`if (used > outsz) used = outsz;`（`syscall64_full.c:1796`）在用户缓冲不足时直接截断并返回截断后的长度，调用方（终端 ls / 文件管理器）会以为拿到了全部条目，最后一个条目还可能被切成半截字符串。**这是 SEC-11 已修过的同类模式换了个函数复发** —— SEC-11 的教训是「ext2 读块失败被 `break` 吞掉却仍返回完整 size」。修复方向二选一：返回 `-ENOBUFS` 让调用方换大缓冲，或按 Linux getdents 语义返回已写部分并让调用方反复调用推进。当前两者都不做 | `syscall64_full.c:1796` | **已修（V0.59.21，取第一种）**：缓冲不够直接 `return -1`，不再静默截断；`filemgr.c` 已有失败提示分支，回归 1/1 通过 |
| BUG-52 | **boot 期 APIC timer 校准从未成功（每次启动必失败）**：根因两层 —— ①`pit2_read_count()` 直接 `inb(0x42)` 连读两次拼 16 位，**没有发 0x80 计数器锁存命令**，低/高字节取自两个时刻的活计数器，跨 256 边界会拼出假 0 提前截短窗口；②QEMU 2.4 i8254 模型的 mode 0 计数到 0 后**按 16 位回卷到 0xFFFF**（不停在 0），只轮询 `count==0` 必然错过终止点。修复：校准基准改为 ACPI 枚举到的 **HPET 自由主计数器**（10 ns/tick，纯 MMIO 轮询，不依赖中断投递），按 HPET→ch2→PIT tick 三级降级且结果带 `src=` 标记；ch2 补 0x80 锁存 + 回卷上跳判定；HPET 换算改为先求 `1e15/period` 频率再乘，避开 `ticks*1e15` 的 2^64 溢出；OVMF 把 32 位基址写在 GAS 地址高 32 位的情况一并兼容。**实测**：5 次启动 `WARN` 0 次、每次出现 `[APIC] timer calibrated ... src=HPET`，tick_hz 62 547 145~62 586 122 Hz（极差 0.062%），ICR=⌊hz/1000⌋ 逐样本自洽 | `apic64.c`、`acpi.c`、`acpi.h` | 已修复（v0.59.2） |
| BUG-53 | **xHCI 控制器永远探不到**：`pci_find_class_bar0` 只扫 bus 0、且只读 BAR 低 32 位；QEMU `qemu-xhci` 的 BAR0 是 **64 位 MMIO `0x800000000`（低 dword=0）**，遂被判成"无控制器"，桌面 VM 的 usb-kbd/usb-mouse 因此全部退回 PS/2。修复：`pci64.c` 重写为真枚举（递归桥遍历 secondary 0x19/subordinate 0x1A + 访问位图防环、multifunction、header type 取 **0x0E**、64 位 BAR 高低段拼接、非显示类设备 BAR 写全 1 探测大小），旧导出符号签名与语义原样保留；`xhci64.c` 改用新枚举取 64 位安全基址并补写 MEMEN+BME。**关键边界**：显示类（class 0x03）**不做** BAR 写全 1 探测 —— 实测对在役 std-vga 的 LFB 写全 1 会打坏桌面帧缓冲下半屏（NONBLACK 2 073 597→123 195），故显示类只读地址解码，代码内有注释。**实测**：`[XHCI] at bus=0x0 dev=0x4 func=0x0`、`MMIO 0x800000000 slots=0x8 ports=0x8 AC64=0x1`、`[OK] XHCI initialized`，键盘 slot1/proto1、鼠标 slot2/proto2 均 `HID ready`；`sendkey` 后 USB 队列 head/tail 0→1→2 递增而 `g_kbd_irq_count` 全程不变，证明输入走的是 USB 路径 | `pci64.c`、`xhci64.c` | 已修复（v0.59.2）；2026-11-18 在 tip 61c53fa 复验通过：`[XHCI] MMIO 0x800000000 slots=0x8 ports=0x8 AC64=0x1`、`[OK] XHCI initialized`、键鼠 HID ready；sendkey a/b/c 后 USB 报告计数 0→6 而 PS/2 IRQ1 计数恒 0x3。证据 `evidence-pci/serial/boot2-serial.log`、`boot3tip-serial.log`、`shots/boot2-desktop.png` |
| BUG-54 | **`ahci64.c` 零实测覆盖，且在 QEMU ich9-ahci 上完全不可用**：四处叠加缺陷 —— ①端口结构体 `tfd` 写成 `uint64_t`，令 SIG/SSTS/SCTL/SERR/SACT/CI 等后续寄存器整体错移 4 字节；②PxCMD 的 FRE 误用 0x8000（该位是只读 MPSS），规范是 bit4=0x10；③H2D Register FIS(0x27) 的扇区计数错放在字节 11/12（规范应在 **12/13**，feature 高字节占 11），设备读到 count=0 → 命令立即完成却不搬数据，表现为"写成功、回读全 0、无报错"；④BAR 写死 BAR5、从不发 IDENTIFY（`total_sectors` 恒 0、`disk_present()` 恒 false）。修复：结构体与 PxCMD 位按规范改正、FIS 重排、BAR 扫 0..5 取首个内存型、补 IDENTIFY(0xEC) 填 LBA48/LBA28 容量、命令头首字节显式赋值（cfl=5, W=bit6）、完成等待补查 DF。另补 `storage_hal_raw_write` 的 AHCI 路由（原先读走 AHCI、写却回退 IDE，SATA rootfs 写不进去）。**实测**（`-device ich9-ahci` + SATA 盘）：`Found AHCI at PCI 0:4.0`、`port 1: SATA HDD sectors=0x80000`、LBA0 读出 MBR 签名 `55AA`、末扇区写读回环 `mismatch=0x0` | `ahci64.c`、`storage_hal64.c` | 已修复（v0.59.2；2026-11-18 在 f3b3c78 真实挂盘复验通过：`Found AHCI at PCI 0:4.0`、`port 0: SATA HDD sectors=0x80000`、LBA0 `sig=0x550xAA`、末扇区回环 `mismatch=0x0 irq 0x1→0x4`，宿主回读 SATA 盘 pattern 一致；证据 evidence-storage/e3-ahci。覆盖边界：本轮 SATA 测试盘无 rootfs 超级块，`g_ahci_root=0`，HAL 根盘写路由仍按设计走 IDE master，AHCI 驱动层读写已实测、HAL→AHCI root 路由待 SATA rootfs 场景覆盖） |
| BUG-55 | **32 位 IDE PIO 缺 BUG-13 的三条修正，且整条链路从未在挂盘条件下验证**：32 位冒烟历来不挂盘，日志恒为 `no drive present, skip` / `no disk, skip` / `VVRAM ... failed to read MBR (IDE not ready)`，于是 `kernel/drivers/ide.c`（被顶层 `find` 自动收录进 32 位内核）缺的 400 ns 建立时间、DF(0x20) 判定、DRQ 过渡态处理一直无人发现。修复：补 `ide_delay_400ns`；拆分 `ide_wait_not_busy` / `ide_wait_drq`（BSY=0 且 DRQ=0 判为合法过渡态继续等，ERR+DF 统一判错，超时兜底）；读写改为每扇区独立等 DRQ、单扇区超时 10 000→40 000；多扇区仍一条命令 `SECCOUNT` 连续读。**实测**（256 MB MBR+ext2 测试盘）：`[IDE] drive found: QEMU HARDDISK`、LBA0 与分区表 `#0 type=0x83 lba=2048 sectors=512000`、`write+readback last-sector PASS`、`[EXT2] read /hello.txt: hello from Hepu OS block-device test disk`、`bigfile(512KB,dbl-indirect) write+readback PASS`、`auto-fsck: OK`，IDE 等待失败 0 次；**不挂盘时三句 skip 原样保留**（挂盘仍是可选项，未变成必需） | `kernel/drivers/ide.c` | 已修复（v0.59.2；2026-11-18 在 f3b3c78 真实挂盘复验通过：`drive found: QEMU HARDDISK`、分区表 `#0 type=0x83 lba=2048 sectors=512000`、末扇区写读回 PASS、`/hello.txt` 读回正确、`bigfile(512KB,dbl-indirect) write+readback PASS`、`auto-fsck: OK`；不挂盘 boot 保留 `no drive present, skip` / `no disk, skip`；证据 evidence-storage/e2-32ide；rebase 后 32 位冒烟 `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1` PASS） |
| BUG-56 | **NET_HAL 与驱动注册表把实际在位的 e1000 报成 RTL8139**：`network_hal64.c` 无条件 `dev->type = NET_DEV_RTL8139` 并调 rtl8139 init，`drv_register64.c` 也无条件注册 `RTL8139 (ID=6)`，而同一次启动里 e1000 已正确探测到 MMIO 与 MAC —— 上层拿到的是一个不存在设备的 ops 表。32 位 `kernel/drivers/eth.c` 同类：RTL 失败后直接落"模拟实现"，从不接 e1000。修复：两侧改为按 PCI 探测选型（e1000 在位用 e1000 ops，真存在 RTL8139 才用 RTL，都没有则明确报 no NIC 且不伪造 eth0），注册表只登记真实在位设备、ID 槽位不漂移。**实测**：`[DRV] Registered: E1000 (ID=6)`、`[NET_HAL] E1000 initialized (eth0)`；DHCP 10.0.2.15 / 255.255.255.0 / 网关 10.0.2.2 / DNS 10.0.2.3，ARP `resolved 10.0.2.2 -> 52:55:0a:00:02:02`，ICMP `echo reply`，TCP `Connection established`（state=4） | `network_hal64.c`、`drv_register64.c`、`e1000_64.c`、`rtl8139_64.c`、`net64*.c`、`kernel/drivers/eth.c`、`kernel_main_64.c`（仅过时文案） | 已修复（v0.59.2）；2026-11-18 在 tip 61c53fa 复验通过：`Registered: E1000 (ID=6)` + `NET_HAL E1000 initialized (eth0)`，DHCP 10.0.2.15/255.255.255.0/网关 10.0.2.2/DNS 10.0.2.3，ARP `52:55:0a:00:02:02`，ICMP echo reply，TCP state=4；反向：无网卡明确 `No NIC present`/`no NIC found`，真 rtl8139 才注册 RTL8139 (ID=6)。证据 `evidence-pci/serial/boot2-serial.log`、`boot3tip-serial.log`、`d1nonic-serial.log`、`d2rtl-serial.log` |
| BUG-57 | **"32 位加约 1 KB BSS 就启动失败"被误判为"BSS 已贴边界"**：现象是自检里把临时结构从 `kmalloc` 改成 `static process_t`（约 192 B BSS）后，32 位稳定 `lines=193`、`initrd/net/desk` 全 0，崩在 `klog_capture_boot` 之前；改回 `kmalloc` 立刻恢复。此前的解释是"BSS 97 MB 已到边界、再加几百字节就炸"，据此还写进了文档。**实测推翻**：1 KB/2 KB 静态探针写入后仍 PASS（817 行）；`process_t` 仅 192 B 比探针还小却会崩；`mem_kb≈255 MB`、堆结束 129 MB、剩 126 MB；栈水位 `headroom=0x3D20`（只用 736 B / 16 KB）。用 `qemu-system-i386 -d int,cpu_reset` 抓到异常链：`e1000_init+0x157/0x305/0x34a` `#PF`（`CR2=0xFEB8xxxx`，把网卡 MMIO 物理址当指针直写）→ `kmalloc+0x1f2` `#PF`（写 `[edx+0x10]`=`block->prev`，free list 已被踩坏）→ `boot.S early_msg` 二次崩溃（`SP=0x5e000002`）→ `#DF` 撞 `#PF` → triple fault。真实机制是两条并存缺陷：①按需分页对**任意**缺页地址都 `alloc_frame()` 再映射 ⇒ 写 MMIO 等于把一块随机物理页映射过去并写入，等于随机篡改物理内存；②`e1000` 拿 `kmalloc` 堆块当 DMA 缓冲（`rx_bufs=kmalloc(64KB+16)`），块被 split 后紧邻下一个 `block_header`，越界/硬件写直接踩坏链表头（堆 canary 抓到伪块就在 `rx_bufs` 数据区内部，`magic=0`）。堆起点 = `__kernel_end` 按页对齐，BSS 一变 4 KB 所有分配地址整体偏移 —— 这才是"改任意一行代码崩溃就消失/出现"的来源。**修复**：超出 `mm_phys_limit()` 的缺页一律映射同一个哑页（写入只污染哑页）；四个 DMA 缓冲改 `mm_alloc_pages()` 页级独占（1/16/1/4 页）；`kheap` 遍历遇 `magic` 不符即停止，不再信任坏块的 `size/next`。**实测**：32 位冒烟 `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1` PASS；桌面 `NONBLACK=2073600`；64 位 959,408 B | `paging.c`、`pmm.c`、`kheap.c`、`kernel/drivers/e1000.c`、`sys_mem.c` | 已修复（v0.60.7） |
| BUG-48 | INT13 磁盘重置在关中断下调用 | tools/hepboot/hepboot.S | **已闭环（2026-11-17 代码核实）** |
| BUG-59 | **顶栏天气卡恒显示占位 `--`/`N/A`** —— 天气服务**已接入但取数失败**：`hpdesk_fetch_weather()`（`hpdesk.c:8653`）请求 `http://api.open-meteo.com/v1/forecast?...latitude=29.03&longitude=111.69&current_weather=true`；串口实测链路全程正常（`[DNS64]` 解析成功、`[ARP64] resolved`、`[HTTP64] Connecting to 51.81.167.44:80`、`[HTTP64] Sending request...`），但 **`[HTTP64] Received 0 bytes`** —— TCP 握手完成、请求已发出，响应一个字节都没收到，`total=0` 使 `http64_get_status` 拿不到状态码、函数 `return 0`。独立缺陷二：`desktop64.c:281` 触发条件是 `wx_tries < 1`、失败后 `wx_tries++`，**只给一次机会，失败即永久放弃**；TCG 下 60000 轮远超数分钟，实测 300 秒、200 秒两次采样均未自然触发，故把门槛临时降到 3000 轮取到的就是上面的证据（测试改动已还原） | `kernel/arch/x86_64/hpdesk.c:8653-8720`、`kernel/arch/x86_64/desktop64.c:273-289`、`kernel/arch/x86_64/net64_http.c:147-177`；串口证据 `/tmp/wx3/ser.log` | **已修（`308e72b`）**：换源 `t.weather.itboy.net`（又拍云，非常 Cloudflare）+ 温度取 `data.wendu`、天气取 `data.forecast[0].type`（中文直接拷 UTF-8）+ 缓冲 8192 + 最多 6 次重试。实测内核侧 `[HTTP64] Received 4320 bytes`、`[WX] temp=9 desc=多云`。**根因更正**：不是 `tcp64_recv` 的缺陷 —— 用本机服务器（10.0.2.2:18099）反证 TCP/HTTP 栈正常（回 564B 与 473B body 都收到、622B 帧正常）；open-meteo 侧（Cloudflare 前置）只 ACK 请求、不发响应体，属外部服务对 slirp 链路的行为，协议层无法解决 |
| BUG-60 | **64 位 MSC READ10/WRITE10 传输长度 BE16 编码放错字节**：`usb_storage_read_sectors` / `usb_storage_write_sectors` 命令块把 1 扇区长度写成 `cb[7]=1`，长度字段被编成 `0x0100`（256 块）；SCSI READ(10)/WRITE(10) 字节 7–8 是 BE16 块数，1 扇区应为 `0x0001`（`cb[7]=0`、`cb[8]=1`）。中前段 LBA 设备按 BOT `data_transfer_length`(512B) 截断传输尚可容忍，近末端 LBA 请求跨出容量即被设备拒绝：尾部 8 扇区读 `read_err=8 first_bad lba=0x1FFF8`，末扇区写 `rc=0xFFFFFFFFFFFFFFFD`、`wrc/rdrc=-1`。修复：长度高字节置 0、低字节放 `cb[8]=1` | `kernel/arch/x86_64/usb64.c` READ10 / WRITE10 命令块构造处 | 已修复（2026-11-26，分支 `test/open02-boundary-2026-11-26`）：修复前复现串口 `evidence-open02-boundary-2026-11-26/usb64-sweep-prefix-serial.log`；修复后 `[MSC-SWEEP] sampled=523 read_err=0 mismatch=0 wmism=0`，宿主核对 RESULT: PASS，证据 `docs/status/evidence-open02-boundary-2026-11-26/` |
| BUG-62 | **（由 OBS-08 升级而来）32 位 e1000 RX DMA 写坏 slab 页与 `vfs_root`** —— 旧 32 位内存管理同时维护 pmm 位图与 buddy 私有页账。`e1000_init()` 用 `mm_alloc_pages(16)` 分配 64KB RX 缓冲区（`0x09134000`，32 个描述符每 2048B 一个缓冲）；`dma_selftest()` 的 16KB 缓冲走 `buddy_alloc_pages(4)`，旧 buddy 不检查 pmm 位图，把同一组页再次发出；`dma_free_buffer` 调 `buddy_free_pages()` 逐页 `mm_free_page()`，把网卡仍在用的 RX 页清成空闲。随后 `slab_create()` 经 `mm_alloc_page()` 拿到 `0x09134000` 做 128B slab 页，`vfs_root=0x091340b8` 同页；e1000 描述符仍指向该页，QEMU SLIRP 收到 316B 帧后 DMA 写入，页头变成以太网帧（`ff:ff:ff:ff:ff:ff` 广播目的 MAC、`52:55:0a:00:02:02` 源 MAC、`45 10` IPv4），把 `slab->objects` 写成 `0x11400000` 并覆盖根节点。`kmalloc(0x70)` 返回 `0x11400000`，`memset` 写缺页；`vfs_add_child` 再把野指针写进 `root->children`，后续遍历落到 `0x82630000`。**修复**：`6759106 mm: buddy 作为 pmm 唯一后端 + 二次分配断言`，buddy 只在 pmm 位图上找连续空闲块，分配前 `mm_page_used()` 整块预检、分配时 `mm_alloc_page_at()` 记账，不再有第二套空闲位图 | `kernel/mm/buddy.c`、`kernel/mm/pmm.c`、`kernel/drivers/e1000.c`、`kernel/hal/dma.c`、`kernel/mm/slab.c`；证据 `docs/status/obs08-dma-2026-11-30/` | **已关闭（2026-11-30，main `e7b9db2` 复验）**：失败树（`obs08/verify-argv`，含 `0605304`）QEMU 256MB 仍复现；故障现场 e1000 RX desc0 `addr=0x09134000 len=0x013c status=0x07`，`slab_cache[2].partial=0x09134000`、`objects=0x11400000`、`vfs_root=0x091340b8`。main 单后端构建 `219385edb4f99ec590cd893e50246ed5`：e1000 RX=`0x07A50000`、DMA test2=`0x08808000` 不再重叠，`linuxhello done`、桌面首帧正常，无 `[PF] 0x11400000`/`0x82630000`。`0605304` argv 深拷贝不是充分根因。**边界**：QEMU 结论，未上真机；驱动不得再对非本分配器持有的地址调用 `buddy_free_pages` |
| N-1 | **2560×1600 壁纸缓存压 32MB 内核堆，余量偏薄**（原登记：`hs_wallpaper_build_cache` 按 `w*h*4` 再吃 16MB，叠加双缓冲合计打满 32MB 堆，后续分配失败 → 撕裂/壁纸全黑）。**tip 61c53fa 实测未复现 OOM**：2560×1600 稳态 kheap used 25,174,208 / 33,554,432、余 8,380,224 B、`fail=0`、无 `[KHEAP] OOM`，NONBLACK 4,095,993/4,096,000=100.0%。**口径更正**：64 位 UEFI 路径后台缓冲走 `pmm64_alloc_pages` 物理页（`[GFX-BB] pages=0xFA0 bytes=0xFA0000`），不经 kheap；原"双缓冲 16MB 吃 kheap"对 64 位不成立（仅 32 位 vga_gfx 后台缓冲走堆）。**处置（方案 a）**：壁纸缓存宽度封顶 1920、高度按屏幕全高（纵向不降精度），cover-fit 裁剪/居中几何仍按屏幕宽高重算，渲染时缓存横向均匀放大回屏幕宽；整屏与局部重铺两条路径同步改映射。改后 2560 缓存 12,288,000 B（省 4,096,000 B），稳态 used 21,078,208、余 12,476,224 B、`fail=0`、NONBLACK 100.0%；1920×1080 数字与改前完全一致（无回归），1280×800 正常；32 位冒烟 `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1` PASS。证据：`evidence-membudget/`（串口日志、截图、像素统计、前后内存对比表） | `hpdesk.c` `hs_wallpaper_build_cache` / `hs_wallpaper_render` / `hs_wallpaper_render_rect`；commit 见分支 `fix/gfx-membudget-2026-11-18` | **部分修（风险缓解）**：tip 上原 OOM/全黑/撕裂未复现，倾向原报告把 64 位后台缓冲口径误记为吃 kheap；已降低缓存占用、抬高堆余量，但未做大分辨率写实壁纸/内存压力极限压测 |
| OPEN-01 | **QEMU 高 LBA(P2/P3) 写成功读全 0** —— **实测不复现，关闭（v0.59.1）**。新增 `ide64_selftest_high_lba()`：在独立 slave 测试盘（QEMU `-drive if=ide,index=1`，256MB）上对 LBA `0 / 0x1000 / 0x20000 / 0x3FFFF / 0x7F000` 逐个写入递增 pattern → 读回逐字节比对，外加一段 8 扇区连续读写的多扇区回环。实测 `[ATA] high-lba selftest drive=0x1 cases=0x5 fails=0x0`，多扇区回环无 mismatch。历史现象最可能来自 0.13.57 时期「逐扇区发命令 + 写后未等 FLUSH 完成」，这两点在 v0.59.1 的 BUG-13 修复里已一并处理。注：自检只用 slave 盘，不碰系统盘 | `ide64.c ide64_selftest_high_lba()`；QEMU 双盘实跑；`fails=0x0` | 已关闭 |
| OPEN-02 | UHCI 控制/批量传输竞态与 usb-storage 端到端读写 | **2026-11-26 QEMU 运行时闭环（32 位主路径）**。根因：`kernel/drivers/usb/uhci.h` 的 TD 状态位写成低字节，`Active=0x80`，实际 UHCI 规范是 bit23 `0x00800000`，导致控制 TD 永远 ACTIVE、设备枚举不出来。修复：TD 状态位改高字；控制 TD `MaxLength` 按“长度-1”编码（SETUP 8 字节=`7<<21`，零长度 STATUS=`0x7FF<<21`+DATA1），IN `ActualLength` 从 DATA TD status 取；控制/批量轮询改读 `FRNUM` 推进帧；批量端点允许 `0x81` 方向位、max packet 按 64、TD 链挂 `bulk_qh` 并加 Depth-First、动态 16 字节对齐 TD 池、按 TD 序号交替 DataToggle；`usb_core` 读取完整配置描述符，解析接口/端点并按接口 class 匹配 usb-storage；MSC 读写按 8 扇区分块。证据：`[UHCI-CTRL-OK]` 覆盖 GET_DESCRIPTOR/SET_ADDRESS/SET_CONFIGURATION；`[MSC] QEMU HARDDISK 2.5+`、`blocks=0x20000 bsize=0x200`；LBA0 读回 `4F 50 45 4E 30 32 2D 41`；最后 8 扇区 4KB 写回读 `wr=0 rd=0 mismatch=0xFFFFFFFF`（`-1` 哨兵即逐字节无差异），宿主机镜像核对 `pattern_match=true`。日志 `docs/status/evidence-open02-2026-11-26/`。提交 `5083958`，合并 `82d46e3`。**2026-11-26 边界①（64 位 `usb64.c` 路径）追加闭环**：编译期探针 `MSC_SWEEP_TEST=1` 在 QEMU `piix3-usb-uhci` + usb-storage 64MB 盘上分段遍历读校验 + 末扇区写读回环，串口 `[MSC-SWEEP] sampled=523 read_err=0 mismatch=0 wmism=0`，宿主独立逐字节 diff + 校验和复算 + 32 个额外随机抽样全部 PASS；遍历中发现并修复 BUG-60。证据 `docs/status/evidence-open02-boundary-2026-11-26/` | `kernel/drivers/usb/uhci.h`、`uhci.c`、`usb_core.c`、`usb_msc.c`；边界①探针与 BUG-60 修复在 `kernel/arch/x86_64/usb64.c`、`kernel/arch/x86_64/Makefile` | **主路径已关闭（32 位 QEMU 运行时验证）；边界①步长抽样（64 位路径）已验证；边界④全盘逐扇区读已闭环（2026-11-27，64 位 QEMU `usb64.c`）**：`MSC_FULLREAD_TEST=1` 探针按 16 扇区/条（8KB 数据阶段）连续读完 131072/131072 扇区，串口 `blocks=131072 chunk=16 rounds=8192 sampled=131072 read_err=0 mismatch=0 checksum_sum=0xFE0001E6 checksum_xor=0x7A`；宿主对 64MB raw 镜像逐字节复算 `mismatch=0`、`RESULT: PASS`。块长选择有实测依据：64 扇区/条（32KB）首条即 STALL，32 扇区/条在第 889 条 `lba=0x6F00` 处 STALL，16 扇区/条稳定跑完；生产读路径仍为单扇区，探针不改生产行为。证据 `docs/status/evidence-open02-fullread-2026-11-27/`。**残余边界（未闭环，未宣称已修）**：①掉电持久化——已完成“写成功后立即 kill -9”这一时间点（QEMU `cache=none`，宿主镜像末扇区 `wmism=0`、`RESULT: PASS`，证据 `docs/status/evidence-open02-powerloss-2026-11-27/`）；**写中途/写命令执行中的部分写、多扇区写整体原子性、e2fsck 文件级一致性均未测**，不能宣称“掉电绝无部分写”，也未上真机；②STALL/NAK 错误恢复——尚未做可控注入夹具（端点 halt / 强制 STALL/NAK）复验批量路径是否补 CLEAR_FEATURE 端点 halt 恢复；探索阶段观察到的 `bulk TD err=0x400000` 已能稳定复现为 64/32 扇区块长下的数据阶段 STALL，16 扇区/条全盘读未复现；③真实硬件兼容性——尚未在真实 UHCI/USB 主控 + 真机 U 盘上复验。2026-11-30 QEMU 生产挂载写读闭环（`docs/status/p03-usb-mount-2026-11-30/`）：`usb mount` 干净挂载、`cat` 读回、`mkdir/write/cat` 写读、`usb umount` 回切根盘；真机边界不变。 |
| OPEN-03 | ~~QEMU sendkey 不被键盘驱动读取~~ **已关闭（非真 bug，旧测量误解）**。PS/2 与 USB HID 两条键盘链路端到端可用，无需先点击聚焦。四重实测证据（ef3c7cc 内核，PS/2 配置未挂 USB）：① 中断级 `g_kbd_irq_count`（符号地址 0x1f29f4）每次按键 +2（按下/释放各 1 次），键盘环形缓冲 head/tail 同步前移且条目被消费；`sendkey 2` 后计数 11→13、缓冲指针 3→4；② 界面级 `sendkey 2` 使 OOBE 由 1/4 推进到 2/4（截屏像素差 73616 px），账户创建页输入 h/e/p/u，用户名框真实回显 "hepu"；③ USB HID 键盘对照（`-device piix3-usb-uhci -device usb-kbd`）sendkey 改走 USB 队列（此时 PS/2 IRQ1 静默），同样推进向导、回显 hepu、Tab 切换输入框焦点（像素差 3008 px）。**应用层边界（避免再误判）**：OOBE 语言页只绑定数字键 `1`/`2`，Tab/方向键/回车在该页未绑定，属应用设计；旧「按了没反应」源于此，加之此前缺中断级取证，把「界面没变化」误判为「驱动没收到键」 | `g_kbd_irq_count` 中断计数 + 环形缓冲指针；OOBE 页面推进与文本回显；USB HID 对照链路 | 已关闭（非缺陷） |
| OPEN-04 | 安装器不拷贝系统文件 —— **已修，端到端实测通过（2026-11-18，commit 61c53fa）**。旧条目「280 行、无 rootfs 拷贝步骤、装完盘是空的」系过时描述：现 `user/apps/install64/install64.c` 为 335 行，流程 `[1/5]` 读源盘分区表 → `[2/5]` 目标盘布局 → `[3/5]` 克隆引导链(MBR+GPT+ESP) → `[4/5]` 源盘 rootfs 按扇区 `clone_region` 进目标 P1（245,760 扇区）→ `[5/5]` 格式化 P2/P3（P1 不 mkfs）；扇区克隆与引导链落地在 `install64.c` 的 `clone_region:165-187`、引导链 `:280-294`、rootfs 到 P1 `:299-308`、P2/P3 mkfs `:312-321`；修复落地于先前提交 `3cca450`，本轮未改源码；`b8509c0` 的白名单路径整串匹配保留（`user_process.c:2544` 宏 `INSTALLER_CANON_PATH "/bin/install64.elf"`，`installer_name_match:2547-2557` 先要求 `path[0]=='/'` 再整串逐字节比、长度必须相等，拒裸名/相对路径/前缀同名），本轮实测内核侧一次放行成功、无需补白名单 | 双盘 QEMU 实测走完 5 步并主动重启；宿主机独立核对：目标 P1 与源 P1 扇区级 `cmp` 差异 0 字节，ESP 的 KERNEL64.BIN/KERNEL32.BIN/HEPBOOT.CFG/BOOTX64.EFI 逐字节一致，`/system.conf`、`/account.conf`、`/bin/install64.elf`、`/bin/shell.elf` 等关键文件大小/块数两侧一致；目标盘单盘独立启动进桌面（串口 `[Hepu Desktop] loaded`/`Initialized (1920x1080)`，像素判定 DESKTOP）。证据：`evidence-installer/`（REPORT.md、`serial/`、`rootfs-list/`、`esp/`、`shots/`）。**2026-11-18 证据审计（HEAD 391e1db）**：留存产物复核上述 P1 零差异、ESP 四文件一致、关键文件一致、独立启动桌面像素判定均成立（有支撑）；但该轮实测基于旧基线 `61c53fa` 构建的镜像，**HEAD 391e1db 未独立复跑双盘安装**，旧结论不外推到 HEAD。白名单 HEAD 实际行号：宏 `INSTALLER_CANON_PATH` 在 `user_process.c:2285`，`installer_name_match:2288-2298`（旧记 2544/2547-2557 已漂移，逻辑不变）。审计清单：`evidence-ledger-2026-11-18/64/installer/OPEN-04-audit.md` | **已修；旧基线 61c53fa 已验证（产物复核有支撑），HEAD 391e1db 未独立复跑** |
| OPEN-05 | **事件日志外围（2026-11-26 第四阶段）已闭环项**：① 新增 64 位 syscall `SYS_EVENT_LOG_PULL(233)`：cmd0 按 `after_seq` 游标批量拉取普通环条目并回写本批最大 seq（flags bit0 附带 emergency 快照），cmd1 读 RTC 年月日时分秒到 `uint32_t[6]`；`user/ulib.h` 提供 `event_log_pull()` / `event_log_date()` 封装。② 非驻留 worker `/bin/logd.elf`（形态 B）：读 RTC 拼 `/var/log/hepu/YYYY-MM-DD.log`，逐级 mkdir，读 `.cursor` 游标 → 拉取新条目 → 读旧文件内存拼接整文件写回 → 游标落盘 → `exit(0)`；64 位桌面主循环按 6s 节流、仅在事件环出现新序号时 `hepu_exec` 拉起，worker 退出后主循环继续。③ emergency 异常环并入 `journal` 查询输出：`event_log_dump()` 普通环后追加 `---------- emergency ring ----------` 段，条目带 `[EMERG]` 前缀（32/64 共用） | `kernel/include/syscall.h`、`kernel/include/event_log.h`、`kernel/shared/log/event_log.c`、`kernel/arch/x86_64/syscall64_full.c`、`kernel/arch/x86_64/desktop64.c`、`kernel/kernel_main_64.c`、`kernel/arch/x86_64/Makefile`、`user/ulib.h`、`user/Makefile`、`user/apps/logd/logd.c`；证据 `docs/status/evidence-open05-2026-11-26/`（含 MainAgent 独立复核 `independent-verify.txt`；默认桌面串口、ext2 读回 dated 文件与 `.cursor`、探针镜像 `journal` 原文、门禁输出） | 部分闭环：用户态游标拉取/日期落盘/worker 周期拉起/`journal` 并入 emergency 已在真实 QEMU 启动验证。**未闭环（本轮明确未做，未宣称已修）**：① 远程 syslog——用户态 socket/sendto 当前为桩，无真实收包路径；② 32 位 logd 未实现，共用号表但 32 位分派表不登记，未知号返回 -1（ENOSYS 口径）；③ 常驻 daemon/存活探测/崩溃恢复未做（BSP 无可抢占用户调度，常驻会冻结桌面，故选形态 B 短命 worker）；④ 掉电原子性未做（ext2 整文件覆盖写，掉电窗口无原子保证）；⑤ 普通环 256 条容量淘汰历史未加固，游标落后过容量即丢历史；⑥ 跨午夜日期轮转未处理（单次执行按当时 RTC 日期命名） |
| OPEN-06 | **服务监督残余边界（2026-11-26 第三阶段）**：已闭环项——退避重试状态机接入两侧真实主循环的节流节拍（64 位桌面主循环/文本 shell、32 位文本 shell），退避到期的重试只在主循环上下文执行，中断上下文不直接调 `services_start()`；64 位 `shell64.c` 的 `shell_cmd_service()` 已对齐 32 位口径，`list`/`status` 均显示 health 列与 STUB 备注；显式开关（`hepu.svcprobe=1` 或构建宏 `HEPU_SVC_PROBE`）下注册 `svc-probe` 测试探针，在真实 boot 走完失败→退避排程→退避到期重试→成功(healthy)链路。未闭环残余：② 内置 network/audio/wifi/bluetooth/gui 仍为空壳（STUB 状态机），无真实 daemon/进程拉起、存活探测与崩溃恢复；探针夹具不代表具备真实后端能力 | `kernel/sched/services.c`、`kernel/include/services.h`、`kernel/sched/shell.c`、`kernel/arch/x86_64/desktop64.c`、`kernel/arch/x86_64/shell64.c`、`kernel/arch/x86_64/bootopts64.c`、`kernel/kernel_main_64.c`、两架构 Makefile；KUnit 夹具仍用 `services_set_clock_hook` 假时钟，套件 6/0/0 未受生产节拍干扰；证据 `docs/status/evidence-open06-2026-11-26/`（32 位无盘/带盘冒烟串口、64 位默认 HPET 桌面串口、探针启动串口与 `service list`/`status` 摘录） | 部分闭环：周期调度接入与 64 位命令展示已在真实 QEMU 启动验证；真实 daemon/进程拉起、存活探测、崩溃恢复未做，未宣称已修 |
| OPEN-07 | **布局卫生：私有头与平行件归属待归集**（2026-11-26 布局审计提出）。三类现状：① `kernel/include/seccomp64.h` 仅被 `arch/x86_64/seccomp64.c`、`syscall64_full.c` 包含，是 64 位私有头却位于跨架构共享 include（其余 64 私有头在 `arch/x86_64/include/{kernel_contracts,pmm64,vmm64}.h`）；② 架构平行件错置于子系统目录：`kernel/sched/smp.c`（32 SMP）、`kernel/boot/acpi.c`（32 ACPI）对应 64 侧 `arch/x86_64/smp.c`、`arch/x86_64/acpi.c`；③ `kernel/include` 中一批仅 32 侧消费的历史契约头（`vfs.h`、`ext2.h`、`process.h`、`shell.h`、`kstdio.h` 等）尚未逐个复核消费方。本轮审计（`tools/audit_layout.py`，基线 `9c942dc`）实测：shared 13/13 双侧收录一致、无 shared→arch 反向依赖、无 vpath 缺口；ERROR 0，仅 2 条同名平行 INFO | 静态包含关系 grep 核对；审计报告 `docs/status/evidence-layout-2026-11-26/layout-audit-report.md`；设计规则与分阶段路线 `docs/design/SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md` 第 4、6 节 | 阶段 1 已完成（2026-11-26）：`seccomp64.h` 已归位到 `arch/x86_64/include/`，64 全量构建与 UEFI 锁屏启动通过，布局审计 0 error；32 位未受影响。下一步：逐头复核 32 历史契约消费方；平行件等价性未证明前不合并 |
| OPEN-08 | **系统管理命令（2026-11-26 本路）已知延期边界**，代码已落地但未闭环：① **第二 ext2 实例挂载**——内核 ext2 上下文是单全局（超级块/GDT/块缓存无第二份槽位），`mount <设备> <目录>` 绑定其他分区本轮不落地，命中后明确报「second ext2 context not supported in this revision」；② **mkfs 内核内格式化**——无任何格式化代码，命令显式拒绝；真实格式化需主机 `mke2fs` 造盘再挂 IDE，内核内实现需初始化超级块/GDT/块位图/inode 位图/inode 表/根目录并处理挂载中磁盘的卸载重建；③ **64 位 `fsck --fix`**——64 `ext2_fsck_run` 当前仅只读检查，修复路径预留未接；32 位 `--fix` 走既有 `ide_ext2_fsck_fix()`；④ **64 位忙碌（busy）判定**——未接 shell/进程 fd 表，仅做非空目录判定；32 位忙碌判定经 VFS fd 表路径前缀扫描；⑤ **多用户/组模型**——账号为单属主 `account.conf`，无持久化本地多用户库与组模型，`useradd/userdel/usermod/groupadd` 显式拒绝，不包装内存态隐私空间注册表伪造登录能力 | `kernel/sched/shell_cmd_admin.c`、`kernel/arch/x86_64/shell_cmd_admin64.c`、`kernel/kunit/kunit_admin.c`；证据 `docs/status/evidence-sysadmin-cmds-2026-11-26/` | 开放（命令注册与只读/校验/落盘主路径已验证；上述五项未闭环，未宣称已实现） |
| OPEN-09 | **64 位启动回归：IRQ 使能后停机（2026-11-26 四路合入后暴露，已定位并两轮加固修复）**：根因不是事件日志/服务代码本身，而是 UEFI 入口栈布局：`x86_64_entry_64` 仍使用引导器留下的 `0x8F000–0x90000` 4KB 低内存栈，而 `jump_kernel_64` 的临时 GDT 位于 `0x8F050`，落在该栈范围内。四路合入增加 `irq64_init` 的调用深度/栈帧后覆盖 GDT[1]；`sti` 后首个 PIT IRQ 按选择子 0x08 取门描述符触发 `#GP(0x08)`，随后 `#DF` → triple fault 复位。QEMU `-d int` 现场：`v=20` → `v=0d e=0008` → `v=08` → `Triple fault`。**第一版修复**（提交 `50e6e52`）：`entry_64.S` 的 `x86_64_entry_64` 在 BSS 清零后、进入 C 主函数前把 RSP 切到内核自有 64KB 栈 `hepu_kstack_top`（0x20A000，范围 0x1FA000–0x20A000）；切换放在 BSS 清零之后，避免 `rep stosq` 清掉活动栈。**第二版加固**（本轮）：把 `x86_64_set_boot_info` 也移到切栈之后，入口首 5 字节仍保持引导器魔数 `BF 02 B0 AD 2B`（`movl $0x2BADB002,%edi`），再把 magic/mb_info 转存 `%r12d/%r13`；切栈前只做段设置与 `rep stosq`，不再有 C 调用。**必须保留首 5 字节魔数**：引导器 `load_kernel_to_memory()` 会校验，改成 `movl ...%r12d`（机器码 41 BC）会静默回退 32 位内核（本轮已实测：串口先打印 64 位模式，随后运行 32 位 `[SERIAL]`，`-d int` 为 CS32/EFER.LMA=0）。**构建期硬断言**：`tools/check_stage2_bss.py` 增规则 5（`hepu_kstack` 不得与 `0x8F000–0x90000` 引导栈/GDT 重叠且必须在 BSS 内）与规则 6（首指令为 0x2BADB002 魔数、`rep stosq` 后才切 `hepu_kstack_top`、切栈前无 call），本轮 6/6 PASS | 证据 `docs/status/evidence-open09-2026-11-26/`：修复前后 QEMU 中断日志；第一版默认 HPET 两次 64 位启动串口/锁屏截图/2,605 B 事件日志；第二版两次 64 位启动串口（`-no-hpet`，规避已登记 OBS-01 的 PIT 不投递导致桌面帧节流不推进）、1920×1080 锁屏截图、7,815 B 事件日志、`-d int` 摘要 0 次 triple fault/0 次 `v=0d e=0008`；32 位带盘/无盘冒烟原始输出；`check_docs` 与 6 条 stage2 断言输出；`independent/` 含 Organizer 路四条二分日志（回退服务三提交→完整启动；只保留 `9a48877`→仍停机；仅跳过 `services_start_boot()`→完整启动；post-sti/first tick 均未打印）及音频 A/B 被证伪记录 | **已修复并验证（2026-11-26）**：64 位第二版两次到锁屏；32 位带盘 `KTEST ALL PASS`（event-log 6/6、system admin 7/7、system-manager 6/6、p3-security 2/2）、无盘 `ALL PASS` 6 条显式 SKIP 未计 PASS；`check_docs warns=0 errors=0`；stage2 断言 6/6 PASS |
| SEC-01 | ~~用户程序可直接读写内核内存~~ **隔离主路径已修复**：私有 PML4/PDPT 默认开（`Makefile:205` `USER_ISOLATION ?= 1`）、SMEP+SMAP 按 CR4 真实状态门控、brk 分页+NX(W^X)；QEMU 512MB 隔离模式到桌面、sec_test 通过。**边界口径（勿与下文混淆）**：物理内存 >1GB 时内核恒等映射覆盖用户窗口，自动退回旧模式（`user_aspace64.c:76-77`）；fork 的 COW 复制已落地（`uaspace_fork_copy`），clone 仍共享父页表，见 SEC-02（部分）。**v0.33.0 补**：用户堆/TLS 预留区搬入用户窗口私有分区（PDPT[1]，原落在内核共享 PDPT[0] 树导致用户态写自己堆 #PF）；大页不可当页表写（新增 vmm64_split_huge_pde）；PMM 显式保留内核栈页（原与用户栈物理重叠） | user_aspace64.c:76-77；user_access64.c/vmm64.c/pmm64.c；Makefile:205；提交 3375fbe | 已关闭（隔离主路径；RAM>1GB 退回旧模式与 fork 复制见 SEC-02） |
| SEC-02 | **2026-11-30 双核 fork 最小闭环（QEMU）**：64 位 `-smp 2` 下 `/bin/forktest.elf` 的子进程被 AP(CPU1) 调度（`[APSCHED] cpu=1 pid=4`）、返回用户态并退出，父进程 `waitpid` 得到 `pid=4, status=7`，COW 隔离 `g_shared=1111`；`FORK`/`WAITPID` 均 OK，无 `STOP`。链路修复见证据 README；**2026-11-30 后续（并发 fork + 阻塞 waitpid）**：`sys_fork` 填完快照立即返回，父进程先于子进程输出；子进程在 AP 延迟后写 COW 并 `exit(7)`；父进程 `waitpid` 阻塞解除后得到 `pid=4, status=7`，`g_shared=1111` 隔离（`docs/status/sec02-async-fork-2026-11-30/`）。**边界**：父核用 `pause` 轮询而非睡眠等待队列；单核 `-smp 1`、`pid=-1/0`、AP 长期负载与真机未验。上一轮同步 fork 证据 `docs/status/sec02-crosscore-fork-2026-11-30/` 仍保留。**状态精确化（2026-11-12 源码复核）**：① **fork 已接入 COW** —— `sys_fork`（`syscall64_full.c:1875`）调 `uaspace_fork_copy`（`user_aspace64.c:165`），深拷贝 PML4/PDPT/PD/PT、物理页共享 + `cow_ref` + 清 W 位 + 打 `UA_COW` 标记，缺页走 `vmm64_try_cow`（`vmm64.c:432-457`，PAGE_COW bit9）。旧表述「fork 未接入」不成立。② **clone 已启用（V0.57.6 单核内用户线程调度闭环，SEC-20）** —— 历史缺陷是原 `sys_clone` 结构体偏移全错（`+8` 写 active 实际落在 rip、`+24` 写页表实际落在 rflags、真正的 `active(+4)`/`page_table(+32)` 从未赋值），子槽永远不会被调度；v0.57.1 曾改为明确返回 `-38 ENOSYS`。V0.57.6 起 `g_clone_threads_enabled=1`，trampoline + 独立内核栈 + 子 rax 清零 + 共享页表引用计数落地，单核内线程可调度；跨核调度与收尾边界仍见 SEC-20/SB-25。③ 旧模式（非隔离）下页表/用户页帧仍不释放（隔离模式已回收） | `syscall64_full.c:915-953`、`user_aspace64.c:165`、`vmm64.c:426-457`、`user_process.c user_process_release` | 部分（fork COW 与 QEMU 双核 fork/waitpid 最小闭环已验证；**clone 跨核共享页表与长期并发仍属 SB-25**；证据 `docs/status/sec02-crosscore-fork-2026-11-30/`、`docs/status/sec02-async-fork-2026-11-30/`） |
| SEC-03 | fork 父子进程调度。**v0.34.0 已修复**：根因是 schedule() 里 `if (old && old->stack)` 跳过上下文切换，去掉后子进程可调度；子进程exit后通过 fork_return_to_parent 切换到父进程CR3+恢复GPR快照+sysret回父用户态。forktest端到端通过：CHILD输出可见、g_shared隔离正确、PARENT恢复运行、干净exit(0)。 | process64_full.c, syscall64_full.c, entry_64.S | 已关闭 |
| SEC-04 | **本轮 R1/SEC-04 部分闭环**：凭据已从全局静态改为每进程 `proc_cred_t`（`kernel/include/user_cred.h` + `user_process.c`，uid/gid/euid/egid/umask + `caps`）；exec 继承调用者凭据，fork 子进程经 `g_fork_creds[]` 快照继承，子进程 setuid 不再污染父进程；能力位 `HEPU_PROC_CAP_RAW_DISK/MKFS/REBOOT` 绑定授权时 uid，setuid 改 uid 后自动失效；裸盘读写/mkfs/reboot 改走 `syscall_priv_allowed()`，安装器白名单授予能力位并保留旧白名单兜底。启动自测 `[CRED] selftest PASS`；64 位 S4 回归 `REGRESS64: PASS`。**未闭环（历史表述，2026-11-30 已收口）**：capability64 对象句柄尚未与进程能力位统一；`sys_kill` 仍仅限自身。**负向测试已补**：`/bin/credtest.elf` 在真实 ring3 进程 setuid(1000) 后调用 `disk_read`，串口 `disk_read rc=-1` / `[CREDTEST] PASS`；安装器允许路径沿用 OPEN-04 夹具。**2026-11-30 收口（SEC-04）**：新增独立进程主体句柄表 `cap64_proc_derive/check/release`（`CAP64_PROC_SUBJECTS=16`，句柄记录 subject + 授权 uid + generation）；`proc_cred_t` 增加 `cap_subject/cap_handles[3]`，授权走 `cred_cap_bind()` 派生句柄，`cred_has_cap()` 要求位图与有效句柄双通过；setuid 释放句柄、fork 重绑到 8..15 保留槽、release 清空槽位凭据。`syscall_priv_allowed()` 改为先查进程 capability 句柄，安装器白名单降为兜底。64 位 QEMU：`[CRED] selftest: grant-path cap bind PASS` / `proc cap handle uid binding PASS` / `selftest PASS`；`tools/gate.sh` `GATE: PASS`（32/64 0 error、VFS PASS、p3 2/2/0、KUNIT 3 次 ALL PASS）。边界：capability 对象 owner 仍为 domain，不是 uid 主体；安装器白名单仍在。`sys_kill` 已允许 `pid==self || process64_is_child(pid,self)`（旧“仅限自身”表述作废）。 | kernel/arch/x86_64/capability64.h；capability64.c；user_process.c；syscall64_full.c:syscall_priv_allowed/sys_disk_read/sys_disk_write/sys_reboot/sys_mkfs；kernel_main_64.c；证据 `docs/status/sec04-capability-2026-11-30/` | 已关闭（进程能力位 ↔ capability 进程句柄统一；对象 owner 仍域名） |
| SEC-05 | 原 `kernel_buf`/`file_buf`/`elf_buffer` 与 `sys_readdir` 的 `names[64][256]`/`types[64]` 均已在 0.60.7 改为调用期 `kmalloc/kfree`（`syscall64_full.c:276`、`:378`、`:1975`、`:1562-1598`，提交 3375fbe/0.60.7 批次），16KB BSS 常驻与 2.3KB 栈帧已撤；残留：`g_readdir_lock` 全局串行、内部打包上限 2048B，以及内核栈仅 4KB 的约束 | syscall64_full.c:276,378,1606-1607,1975 **AUDIT_R3 R3-3 补充两个此前未记的事实**：① `static char names[64][256]` 是 **16 KB 常驻 BSS**（不是栈），台账原先「静态表」的表述容易被读成局部变量；② `sys_readdir` 自身栈帧约 **2.3 KB**（`kernel_path[256]` + `kbuf[2048]`），内核栈上限 4 KB，单个函数吃掉一半以上，其下还要调 `ext2_64_list_dir_entries`，再叠加中断 trap frame（约 0xA8 字节）就有击穿风险。建议 `kbuf` 改 `kmalloc`（与主路径已有做法一致），或取消中间 kbuf 直接分段拷给用户 | 已闭环（0.60.7 撤 16KB static 表改调用期 kmalloc；2026-11-25 移除全局 g_readdir_lock 与 2048B 内部上限，按用户缓冲真实长度校验，不足直接 -1） |
| SEC-06 | ~~NX/W^X/SMEP/SMAP 未启用~~ **已修复（v0.16.0/v0.17.0/v0.18.0）**：SMEP、SMAP、堆 NX+brk 分页均已开；内核态缺页仍 hlt。**v0.33.0 补**：SMAP 在 x86-64 是可选特性（QEMU 默认 qemu64 不支持），原先无条件 stac/clac 会 #UD 死机；现按 CR4 真实状态门控（hepu_smap.h），启动打印 hardware state: SMEP/SMAP。**v0.33.0 收尾再补**：SMEP 与 SMAP 是**两个独立机制** —— SMAP 管数据访问（靠 AC 标志）、SMEP 管取指（靠 CR4 位），STAC 解除不了取指限制。内核在用户页表下执行用户代码（IRELATIVE resolver）时必须同时临时清 SMEP，否则 `--cpu max` 下必然 `#PF error=0x11`（bit4=1 取指违规）。`hepu_smap.h` 已补 `hepu_user_exec_enter/exit()`，按 CR4 真实状态对称处理 | vmm64.c、hepu_smap.h、x86_64.c、user_process.c、lib64.c | **已闭环**（SMEP/SMAP 启用与门控闭环；**内核态缺页已从"无声 hlt"改为走串口打完整现场**：`hepu_panic_kernel_fault()` 输出 vector/error/rip/cs/rflags/rsp + #PF 的 CR2 与"not present/protection violation、read/write"，栈回溯用中断帧 rbp 而非当前函数 rbp；无帧指针时自动降级为 raw rbp + fault rsp 处 8 个栈字。实测注入 `0xFFFFA00012345678` 读出 `vector=0x0E error=0x0 CR2=0xFFFFA00012345678 (not present) read`，正常启动零误触发、桌面 2073600 无回退） |
| SEC-07 | **部分落地**：用户态异常只终止该进程已实现（lib64.c 判定 stack_frame[20]&3==3 → user_process_fault_current() 改写中断帧经 user_return_trampoline 回内核，user_process_t 增 faulted/fault_vector，用户寄存器转储）。已落地：每进程 fd 表（`syscall64_full.c:227-237`，退出经 `syscall_fd_table_reset` 清空）、只读/只写 fd 限制（`:318` 只读禁写、`:374` 只写禁读）、sys_kill 限自身。**v0.59.20 复核（AUDIT_R3 R3-4）**：原记的「路径 ≥255 截断而非拒绝」**已不成立** —— 代码已改为拒绝。`copy_user_path`（`syscall64_full.c:32-41`）在 `n >= dstsz - 1` 时清空并返回 -1，且所有路径类 syscall 统一走这个入口（12 处调用点，无裸 `copy_str_from_user(path)` 遗漏）。路径长度策略这一项可以关掉。**2026-11-30 复核关闭：ext2 已删除目录项跳过已在共享遍历层和 readdir/lookup 验证** —— `ext2_dir_walk()` 只在 `entry->inode != 0 && nlen > 0` 时回调，`ext2_algo_find_in_dir()` 跳过 `inode==0`，`VFS-TEST` 读阶段 `disk.rmdir_gone 6/9 PASS`（删 `/p3test` 后重新枚举根目录确认消失）；证据 `docs/status/vfs-contract-2026-11-30/verify-p1p3.txt`。 | lib64.c、user_process.c；syscall64_full.c:227-237,318,374,32-41 | 已关闭（异常隔离 + fd 隔离/读写限制已验证，路径长度已拒超长；ext2 删除目录项跳过已复核） |
| SEC-08 | **已落地（v0.33.0）**：sec_test.elf 自动运行收进 HEPU_BOOT_SELFTEST 开关，默认关（make BOOT_SELFTEST=1 打开）；自检项含 Linux syscall、user_access、aspace、EXT2、[LINUXPIE]、[PIEPROBE]。**v0.33.0 收尾**：新增可判定汇总 `[SELFTEST] battery finished: exceptions total=N expected(hello_static)=M unexpected=K [PASS/FAIL]`（唯一计数源 = `g_user_exception_count`）；QEMU 默认 CPU 与 `--cpu max` **各连续 3 次** 均 `unexpected=0x0` [PASS]；默认构建（不带自检）双 CPU 均 0 异常进 shell；主机端 5 套件 5/5 | kernel_main_64.c、arch/x86_64/Makefile；VERSIONING 0.33.0 | 已关闭 |
| SEC-10 | **已修复（v0.33.0）**：① glibc static-PIE 崩溃 —— 根因是内核进入用户态时**未按 Linux ABI 清零通用寄存器**（`iretq` 只恢复 RIP/CS/RFLAGS/RSP/SS，其余 GPR 带着内核残留值进用户态）。glibc 静态程序 `_start` 把 `rdx` 当 `rtld_fini` 传给 `__libc_start_main`，后者把它注册成退出析构函数，进程退出时跳到该野指针 → 取指 #PF（实测 rip=0x202，恰好等于内核 `rflags` 字面量 0x202）。证据链：崩溃时 `r14=0x500C0108` = 兼容区基址+`__exit_funcs` 偏移 → 内核直读 glibc 退出链，`ror17(stored)^guard` 解码正好得到 0x202；atoi 与其它条目解码为正常代码地址。修复：`user_enter` 汇编按 Linux `ELF_PLAT_INIT` 清零 rax/rbx/rcx/rdx/rsi/rdi/rbp/r8-r15 ② `pie_probe.elf` AT_PHNUM 读到内核地址 —— 根因是 `entry_64.S` 的 `syscall_entry_64` 里 `movq %rsp,%r13` 发生在 `pushq %r13` **之前**，破坏了用户 r13，已删除该指令 ③ 探针读 raw stack 越界 —— 探针自身缺陷，已改为向下读并删除调试 dump ④ **v0.33.0 收尾追加**：`sys_newfstatat` 把用户指针直传 `ext2_64_stat`（漏 `copy_user_path`）⇒ SMAP 下内核态 #PF 整机挂死；`syscall_handler_64` 用 `-1` 兼表「未处理」与 errno ⇒ 合法 errno 被误报 `Unknown syscall`；`sys_arch_prctl` 未知 code 返回笼统 `-1`（改按 Linux 语义 `ENODEV`/`EINVAL`）；**SMEP 拦截内核态调用用户页 IRELATIVE resolver**（`error=0x11`，bit4=1 取指违规）⇒ 按 SMAP 对称方式临时清 `CR4.SMEP`；`syscall64_test()` 自测撞号 + 栈越界读 + 初始化顺序错（`full_init` 必须早于 `test`） | user_switch.S、entry_64.S、user_process.c、user_stack64.c、lib64.c、syscall64_full.c、syscall64_simple.c、hepu_smap.h、kernel_main_64.c、user/apps/pie_probe/ | 已关闭 |
| SEC-11 | **v0.33.0 新开**：**ext2 读块失败被静默吞掉**。`ext2_64_read_file()` / `ext2_64_read_file_offset()` 原来在块读取失败时 `break`，却仍返回完整 `size` ⇒ 调用方以为整份文件读成功，实际拿到「前半段正确、后半段是垃圾」的缓冲区。表现为低频且看起来毫不相关的故障：900KB 的 `glibc_test.elf` 跑到指令中间（rip 落在指令中间 ⇒ 控制流被破坏）、`.so` 模块加载偶发失败 / 符号解析不到（GOT 留 0 ⇒ 跳到地址 0）。**v0.33.0 已修上层语义**（失败如实返回 -1，不再谎报长度）。**v0.33.0 收尾复核**：修后 `hello_static.elf` 一度读不出（`[USER64] exec ERROR: Cannot read file`）—— 该文件在镜像内存在且与原件逐字节一致；主机端用 40KB 跨一级间接块的 `big.bin` 做逐字节比对**完全一致**，`ext2_algo_read_file()` 返回值与期望长度相符 ⇒ **ext2 共享算法本身正确，底层失败点未复现**；v0.33.0 最终回归中 `hello_static.elf` 读取正常（日志 `[USER64] exec: read 4736 bytes` + `Hello from static!`）。另发现 `ext2_algo_read_data_block()` 用 `ctx->block_buf` 兼作「间接块缓冲」与「目标数据块缓冲」，二者同址（读间接块会覆盖目标块），实测因写入顺序恰好自洽而未暴露 —— 属**潜在**缺陷，已登记待加固。**v0.33.1 补记**：补齐 SEC-12 源码后出现过一次同源但形态不同的偶发故障（ext2 读取**挂死**而非报错），详见 SEC-18 | ext2_64.c、kernel/shared/fs/ext2_algo.c | 部分（上层已修；底层未复现，见 SEC-18；**block_buf 同址复用已于第二轮审计 R2-7 修复**，改用独立 ind_buf，见 docs/security/AUDIT_64BIT_R2.md） |
| SEC-14 | **已关闭**：历史扩展 syscall 号与原生号表撞号。旧 `SYS_PUTS=2 / SYS_GETPID=4` 与原生号表 read=2/close=4 同号两套语义；撞号 `case` 分支已删除，仅保留原生表未占用的 `SYS_HELLO=0`/`SYS_PUTCHAR=1`（`syscall64_simple.c:10-15` 注释、`:91`/`:95` 分支）；自测改用原生 `getpid=20` 并修正初始化顺序（`full_init` 早于 `test`）。源码核实：文件内已无 `SYS_PUTS`/`SYS_GETPID=4` 撞号分支 | syscall64_simple.c:10-15,91-95；kernel_main_64.c；提交 3375fbe | 已关闭 |
| SEC-12 | **已关闭（v0.33.1）**：**启动自检依赖无源码的历史二进制产物**。`hello_linux.elf`、`hello_static.elf`、`hello_c2.elf`、`glibc_test.elf`、`dynhello.elf`、`dynhello2.elf`、`hello2/3/4.elf`、`libtest.so`、`libtest2.so` 只有 `user/build/` 里的编译产物，源码不在仓库中，也没有 Makefile 规则 ⇒ 镜像无法从源码完整重建（交付准则不满足）。**v0.33.1 已关闭**：通过反汇编 + 符号表 + 寄存器转储逐条还原这 12 个程序的语义（含 `test_add`=a+b、`my_syscall3`=裸 syscall 封装、`get_value`/`double_value`/`call_func` 走 `test_value` 指针与 `func_table` 间接表），源码补到 `user/apps/legacy/`（含共享头 `common_linux_abi.h`），并纳入 `user/Makefile` 的 `legacy` 目标与 `all`；`tools/make_single_img64.sh` 统一从 `user/build/legacy/` 写进镜像；旧的无源码产物已从工作区删除 ⇒ 镜像**完全**可从源码重建。补源码过程中牵出三个真实内核缺陷（SEC-15/16/17）与一处**错误的历史结论** | user/apps/legacy/、user/Makefile、tools/make_single_img64.sh | 已关闭 |
| SEC-15 | **已关闭（判据层）**：历史缺陷是内核对「是否动态链接」没有客观判据，靠「路径里含 `dyn` 三字符」猜 ELF 性质（`path[i]=='d' && path[i+1]=='y' && path[i+2]=='n'`），误走 V0.20.80 遗留 `hepu_dynlink_relocate()`，对 `/bin/dynhello.elf` 算出 load bias=0x1000（既不在兼容区也不在用户窗口），DT_NEEDED 读出乱码、在未初始化的 GOT/PLT 上跑飞 `#GP vector=0xD` 并打断自检电池；名字不含 dyn 的真动态程序则被漏判。**修复**：新增 `elf64_has_interp()`，判据取自 ELF 自身的 PT_INTERP 段（`elf64.c:75-85`、`elf64_find_interp:148-155`），删除文件名启发式及其调用。**口径变更（v0.54.6 P1-7，提交 3375fbe）**：当前源码**不再拒绝** PT_INTERP 程序 —— 内核把主程序与解释器 ld.so 各自按偏置装入用户地址空间，并填好 AT_BASE/AT_ENTRY/AT_PHDR（`user_process.c:1931-2128`）；DT_NEEDED、符号查找、重定位、TLS 初始化全部由用户态 ld.so 完成。v0.33.1 时期「带 PT_INTERP 即明确拒绝、只加载静态/静态 PIE」的描述已被该实现取代，台账各处不得再沿用「明确拒绝」说法 | elf64.c:61-85,147-155；user_process.c:1938-2128；提交 3375fbe | 已关闭 |
| SEC-16 | **v0.33.1 新开**：**`open()` 会占用 fd 0/1/2**。Linux 里 stdin/stdout/stderr 是保留槽位，进程启动时已打开，`open()` 永远分配不到这三个号；而 `sys_open()` 原来从 0 开始找空槽，于是进程的**第一次** `open()` 就拿到 fd=0。同时 `sys_read()` 把 `fd==0` 一律当 stdin 处理（阻塞等键盘，`while (!keyboard64_haschar()) hlt;`）—— 于是「打开一个文件再读它」这种最普通的用法会**永久卡死**。现场：`hello4.elf`（open `/bin/hello3.elf` 再 read 64 字节）打开成功拿到 fd=0，紧接着 `read(0,...)` 走进 stdin 分支 → 整机停在该进程上，启动自检电池直接断在那里（表现为「日志停在 [LINUX4] Running」）。**v0.33.1 已修**：`sys_open()` 改为从 fd=3 开始分配，与 Linux 语义一致 | syscall64_full.c | 已关闭 |
| SEC-17 | **v0.33.1 新开**：**启动自检电池对「预期异常」的归因是错的**。`kernel_main_64.c` 原来把 `hello_static.elf` 注释为「**故意**跳到坏地址的异常测试」，并把它产生的 1 次用户态异常计入 `expected`。反汇编证明这是**误判** —— `hello_static.elf` 的内容只有 `write(1,msg,25)` + `exit(42)`，**根本没有跳坏地址**；它当时之所以炸，是因为缺 `.note.ABI-tag` 被判成 Hepu 原生 ABI ⇒ Linux `exit(60)` 在原生号表里查不到（原生 `exit` 是 6）⇒ 进程不肯退出 ⇒ 执行流落到后面的字符串数据 ⇒ `"He"` 被解成 `rex.W gs insb` ⇒ CPL=3 执行 `insb` ⇒ **`#GP(0)`**（`vector=0xD error=0x0 rip=0x4000102E`，rip 恰好是字符串首地址 —— 这正是当初误判为「故意跳坏地址」的由来）。后果有两层：① 电池的「预期异常」数字与真实故障混在一起，掩盖了判别力；② SEC-07「用户态异常只终止该进程」的验证**建立在一个假故障上** —— 补上 ABI note 后 `hello_static` 干净退出，异常消失，SEC-07 的覆盖就归零了。**v0.33.1 已修**：补 ABI note 后 `hello_static` 正常 `exit(42)`；新增真正的 `crash_jump.elf`（显式写未映射地址 `0xDEAD0000` ⇒ `#PF`）承担 SEC-07 覆盖；电池判据改为 `expected(crash_jump)=N`，现双 CPU 各 3 次均 `exceptions total=0x1 expected(crash_jump)=0x1 unexpected=0x0 [PASS]` | kernel_main_64.c、user/apps/legacy/crash_jump.c、user/apps/legacy/hello_static.c | 已关闭 |
| SEC-18 | **v0.33.1 新开（未复现，登记备查）**：**ext2 文件读取路径偶发挂死**。补齐 SEC-12 源码后的第一次启动回归中，`hello4.elf`（`open("/bin/hello3.elf")` → `read(fd,buf,64)` → `close`）在切到用户进程后**日志完全停住**，整机不再有任何输出（无 EXCEPTION、无返回），表现为「启动自检电池断在 `[LINUX4] Running`」。**排除项**：① 用 `debugfs` 从镜像分区抽出 `/bin/hello3.elf` 与源文件 `cmp` **逐字节一致**（13400 字节），文件本身无损坏；② `ext2_64_read_file()` 的 `size` 被 `max_size` 夹到 4096 ⇒ 只读 1 个数据块，**不涉及间接块**；③ `ext2_find_in_dir()` 的目录遍历有 `rec_len == 0` 保护，**不会死循环**；④ 同一镜像加开 `HEPU_TRACE_LINUX_SYSCALL=1` 重跑，**一次通过**（`read+close ok`）；⑤ 随后双 CPU 各 3 次自检电池 + 各 3 次交付构建回归（共 12 次启动）**全部通过，无一次复现**。⇒ 判定为**低频偶发**，与 SEC-11 描述的「ext2 大文件/目录跨块读取偶发失败」同源，但**失败形态不同**（本次是挂死而非报错）。已加目录遍历 guard 上限（`ext2_64.c:332-333` `guard++ < 256`，另 `:338-339`/`:562-563`/`:938-943` 有 rec_len 越界/下溢保护），排除死循环与越界遍历；但**挂死的具体失败点仍未定位、未复现**，继续备查 | ext2_64.c:332-339,562-563,938-943；kernel/shared/fs/ext2_algo.c | **已关闭（v0.59.1）**（遍历 guard 已加；长观察窗 20/20 未复现；**大负载写入演练通过**：96KB×12 轮 + 512KB×8 轮，覆盖一级/二级间接块、目录项插入、块分配与释放，全部 `fails=0x0`，无挂死） |
| SEC-19 | **v0.57.2 新开**：**用户栈第二页 `#PF`（`ps` 触发）**。`SYS_HEPU_PS`(227) 返回后，`ps.elf` 第一次跨到栈的第二页（`0x6FFFEFE8`，`rsp=0x6FFFF008`）即 `#PF error=0x15 rip=0x0 CR2=0x0`，现场 `PML4e=0x25DD027`、`PDPTe=0x25C2023`、`PDe=0xE3`（PD 项物理地址部分为 0，指向物理 0 的 PT）。排查已排除：① 不是栈太小 —— `user_process.c` 的 `for i<256` 确实映射 1 MB 栈；② 不是初始 RSP 贴顶（已加 512 B head-room 并验证 rsp 落到 `0x6FFFF0xx`）；③ 不是 `vmm64_get_or_create_table` 分配失败（失败会打印 `[VMM64] ERROR`，日志无）；④ 不是进程名终止符（内核已补 `name[31]=0`）。**未定位**：PD 项为何被写成物理 0 —— 怀疑与 1 MB 栈的 256 次 `vmm64_map_page` 在同一 PD 项下反复创建/拆分 PT 有关（`vmm64_split_huge_pde` 会吃掉页表页）。影响面：任何栈用量 > 4 KB 的用户程序都会崩，故 `ps` 目前不进 autorun。 | `user/apps/ps.c`、`syscall64_full.c sys_ps`、`user_process.c`、`vmm64.c:197-265` | **已修复（v0.59.1）**：①7 处 `vmm64_map_page` 返回值全部改为检查并打日志（栈映射失败直接中止 exec）；②`vmm64_get_or_create_table` 见到大页（present+PS）直接拒绝返回 0，不再把 2MB 数据基址当页表写；③exec 后新增栈页自检 `vmm64_check_user_page`，逐页核对 256 页 present+USER。**实测 2 轮 `[SEC19] stack pages not user-accessible` 一次未出现、`map failed` 0 次，1MB 栈 256 页全部 present+USER。** 现场 0xE3 大页的直接成因（split 失败/大页被当表）已被堵住；`ps` 端到端已打通并验证。**第 4 条「`split_huge_pde` 继承 U=0」经实测排除（v0.59.1）**：新增
`vmm64_get_pde()` 诊断，每次 exec 后核对栈区间所在 PD 项的原始 PDE ——
若仍是大页(`PS=1`)会打 `[SEC19] stack PD entry STILL a huge page`。
实测 4 次 exec 一次未报，即 split 确实发生、PDE 已是普通页表指针；
同时 256 页全部 present+USER。结论：拆出的 511 个子项继承 U=0 是**语义
正确**的（它们指向的是原大页那块物理内存，本就不该给用户态访问），
而每个真正要映射的栈页由 `map_page` 自己写入并带 USER 位，不会被继承值
覆盖。故此项不改代码，记录为「已排查、非缺陷」。
**端到端已复现验证（v0.59.1）**：用编译开关 `HEPU_SEC19_PROBE` 在桌面起来后真跑一次 `/bin/ps.elf`（SEC-19 的原始复现程序），串口完整打印 `PID PPID STATE PRI PAGES NAME` 4 行进程列表，`Process exited with code 0`，全程无 `#PF`、`EXC=0`。（默认不编译该探针，回归不执行）剩余待办：`split_huge_pde` 继承 U=0 的 flags 修正（暂不动，观察是否复现）。**2026-11-17 复核（基线 `2b1cf9f`，`HEPU_SEC19_PROBE` 两轮独立启动）**：每次 exec 的 256 页栈自检均无 `[SEC19] stack pages not user-accessible`、无 `map failed`、无 `stack PD entry STILL a huge page` 告警；探针真跑 `/bin/ps.elf`，串口打印 `PID PPID STATE PRI PAGES NAME` 及 5 行进程列表（`idle`/`idle1`/`kbeat`/`khouse`/`kstat`），`Process exited with code 0`、`probe done ret=0x0`，全程无 `#PF`/`EXC`。结论维持「已修复」，本次复核未改代码 |
| SEC-13 | **v0.33.0 新开**：**用户态 ABI 约定的三处违背**（均由 v0.33.0 定位并修复，登记备查）：① 入口 GPR 未清零（同 SEC-10）② **用户栈 16 字节对齐**：内核给的初始 RSP 曾为 ≡0(mod16)，而 gcc 生成的 `_start` prologue 固定减少 0x38 字节，随后 `movaps %xmm0,(%rsp)` 要求 RSP≡0 ⇒ 实际落在 ≡8 ⇒ `#GP`（error code bit0=0 = 对齐检查失败）。按 SysV 约定改为 **RSP ≡ 8 (mod 16)** ③ **CR4.OSFXSR/OSXMMEXCPT 从未置位**：用户态执行任何 SSE 指令直接 `#GP`；x86-64 架构要求 SSE2，glibc/gcc 默认生成 SSE 指令 ⇒ 这不是可选加速而是用户态 ABI 硬要求（Linux `start_thread` 同样置位）。现三项均已修，启动打印 `hardware state: SMEP=.. SMAP=.. SSE=..` | user_switch.S、user_stack64.c、x86_64.c | 已关闭 |
| SEC-09 | ~~进程正常退出后记录仍 active，槽位不回收~~ **已修复（0.14.0）**：user_return_cleanup 正常退出也 release 槽位（active=0、释放内核栈、清 fd 表）；QEMU 连续 10 次 exec 无「No free process」、空闲页 delta=0 | user_process.c:user_return_cleanup | 已关闭 |
| SB-25 | **2026-11-30 跨核 fork 最小闭环（QEMU）**：就绪队列入队后按目标核发 `RESCHEDULE` IPI，fork 快照改为挂起创建后完整填写再入队，兜底工作窃取尊重 `cpu_id` 亲和，AP 按核置 `EFER.SCE`/`STAR`/`LSTAR`/`SFMASK` 与 GS 状态；`-smp 2` 下子进程在 AP 执行、父进程 `waitpid status=7`。**仍属方案阶段的部分**：每核独立运行队列、迁移/负载均衡、唤醒 IPI 的通用化、长时间压力。**跨核调度（每核运行队列、任务亲和与迁移、唤醒 IPI、负载均衡/工作窃取）**。方案与风险评估已出：目标模型、最小闭环（AP 先只跑本核 idle）、S1–S4 路线图与风险清单见 [../planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md](../planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md)。现状基线（HEAD 58d772d，锚点详见方案文档第二章）：单一全局就绪队列 + 调度锁（`process64_full.c:228-229,782`）；`current_user_proc` 仍为全局单值（`user_process.c:137`）；uthread 游标与时间片计数为全局单份（`uthread64.c:41-42,47-50`）；`RESCHEDULE` IPI 仅有接收分发、尚无发送方（`smp.c:387-394`）。前置关联：SEC-02（clone 共享页表边界）、SEC-20（单核内线程闭环，跨核部分属本条） | `docs/planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md`；`process64_full.c`、`user_process.c`、`uthread64.c`、`smp.c`、`vmm64.c` | 进行中（跨核 fork 最小闭环已验证，QEMU `-smp 2`；每核运行队列/迁移/负载均衡仍方案阶段） |

## v0.33.2–v0.33.5 安全修复记录

| 编号 | 问题 | 修复 | 状态 |
|------|------|------|------|
| SEC-14 | syscall64_simple.c 旧扩展号 SYS_PUTS=2/SYS_GETPID=4 与原生号表 read=2/close=4 撞号 | 删除撞号 case，保留 SYS_HELLO=0/SYS_PUTCHAR=1（`syscall64_simple.c:10-15,91-95`，提交 3375fbe） | 已关闭 |
| — | hepu_apply_irelative 在 ring0 call *resolver，r_addend 来自 ELF，可内核态执行任意代码 | 删除 call，GOT 直接写 r_addend+load_bias（`user_process.c`） | 已关闭（随 3375fbe 快照入仓） |
| — | sys_futex 直接解引用 uaddr 未校验 | 加 `verify_user_read`（`user_access64.c:231`；调用 `user_process.c:1694-1695`） | 已关闭（随 3375fbe 快照入仓） |
| — | hepu_user_ptr 不查 U/S 位和用户窗口 | 加 [0x40000000,0x80000000) 检查 + 每级 PTE 查 U/S（`user_access64.c`） | 已关闭（随 3375fbe 快照入仓） |
| — | hepu_elf_vaddr_to_fileoff 无边界检查 | 加 elf_size 参数，phnum/offset/filesz 校验（`elf64.c`） | 已关闭（随 3375fbe 快照入仓） |
| — | hepu_user_ptr 写用户页未查 NX(W^X) | 新增 `hepu_user_write_ptr`（`user_process.c:431`，GOT 写 `:596`），写用户页走它 | 已关闭（随 3375fbe 快照入仓） |
| — | syscall64_compat.c 曾是未接入的兼容层 | 已从构建与源码移除（死代码；64 位树内无该文件） | 已关闭（3375fbe） |
| BLD-15 | 构建/启动脚本硬编码绝对路径。源码核实（HEAD ef3c7cc）仍有 **4** 个脚本未相对定位：`tools/build_hybrid_iso.py:12`、`tools/build_iso.py:10`、`tools/build_uefi_dual.py:15` 写死 `/home/user/Doubao/chats/38448056008342018/...`；`tools/start_qemu.sh:3` 写死 `/home/user/.super_doubao/.../workspace/hepu-os`。旧条目称「v0.33.5 已改 `$(dirname $0)` 相对定位」与源码不符，予以更正 | 待改为 `$(dirname $0)`/脚本自定位 | 已闭环（build_hybrid_iso.py / build_iso.py / build_uefi_dual.py / start_qemu.sh 均脚本自定位） |

## v0.34.0+ 开发记录

| 版本 | 内容 | 状态 |
|------|------|------|
| v0.34.0 | fork调度修复（schedule()跳过idle进程） | ✅ |
| v0.35.x | 恢复图形桌面 + hepu_nographics标志 | ✅ |
| v0.36.x | tgkill + shell kill + ps PPID/MEM/PRIO + hepu_panic栈回溯 | ✅ |
| v0.37.x | kill统一 + sigaction桩 + install命令 | ✅ |
| v0.38.0 | install命令（ext2文件复制） | ✅ |
| v0.38.4 | SEC-18 ext2 目录遍历 guard 上限（`ext2_64.c:332-333`）；偶发挂死根因未复现，条目未全闭环 | 🟡 部分 |
| v0.39.0 | 页错误处理框架（CR2/PTE转储） | ✅ |
| v0.40.0 | SEC-02 COW：缺页复制框架 `vmm64_try_cow`（`vmm64.c:432-457`，引用计数+清 W 位+PF 复制页）；后续 `uaspace_fork_copy` 让 **fork** 接入 COW，**clone 仍未接入** | 🟡 部分 |
| v0.40.2 | signal框架（sigaction存handler） | ✅ |
| v0.41.0 | 抢占式调度（PIT IRQ0触发schedule） | ✅ |
| v0.42.0 | 信号投递（用户栈改写 + pending_signals位图） | ✅ |
| v0.42.1 | pkg list命令 | ✅ |
| v0.43.0 | QoS优先级调度 + nice命令 | ✅ |
| v0.43.1 | 隔离域列表 + process64_count_by_env | ✅ |
| v0.44.1 | wm list命令 | ✅ |
| v0.45.0 | hepua AI命令（v1.0+启用） | ✅ |
| v0.54.6 | P1-7 动态链接：内核按 PT_INTERP 加载 ld-linux 并摆 auxv（`user_process.c:1931-2128`），DT_NEEDED 由用户态 ld.so 解析；`hello_dyn` 输出 Hello, World!（提交 3375fbe） | ✅ |

## P1-7 动态链接修复记录（2026-11）

| 编号 | 问题 | 修复 | 状态 |
|------|------|------|------|
| DYN-01 | **syscall 入口丢弃第 6 个参数**。`entry_64.S` 只把用户 rdi/rsi/rdx/r10/r8（arg1..5）交给 C 处理函数，Linux 的 arg6（r9）从未传出。mmap 的第 6 参正是文件偏移 ⇒ ld.so 的 `MAP_FIXED` 分段映射全部按 offset=0 读文件，libc 各段内容错位，最终在 ld.so 内部 `#PF`（rip=0x60015E11） | 入口把栈槽里的用户 r9 作为第 7 个参数压栈传给 `syscall_handler_64`（`entry_64.S:104` 保存 r9、`:131-138` arg6 栈槽传参），dispatch/表调用把 arg6 继续下传（seccomp args[5] 同步）；提交 3375fbe | 已关闭 |
| DYN-02 | **fstat 的 st_dev/st_ino 恒为 0**。glibc 的 `_dl_map_object_from_fd` 用这对值判断「文件是否已加载」；全为 0 时 libc.so.6 被误判成主程序已加载对象，于是版本检查对主程序做（`no version information available`），符号查找报 `undefined symbol: __libc_start_main, version GLIBC_2.34`，进程 exit 127 | `ext2_64_stat_ino()` 返回 ext2 inode 号；`sys_fstat`/`sys_newfstatat` 填 st_dev=1、st_ino=真实 inode（`syscall64_full.c:1484,1489-1490`、`:2172,2179-2180`）；提交 3375fbe | 已关闭 |
| DYN-03 | Linux 兼容层若干桩实现阻塞 ld.so：`openat` 固定返回 fd 3、`fstat` 恒返回 0、`read` 只读首 4KB、缺少 `pread64` | `openat` 转真 `sys_open`；`fstat` 填完整 Linux struct stat；`read` 按 fd 偏移读；新增 `pread64`（`syscall64_full.c:401`，`SYS_LNX64_PREAD=136` 分发 `:2646`）；文件偏移 `mmap`（含 MAP_FIXED）与 `USER_MMAP_BASE=0x64000000` 避开程序/解释器区；提交 3375fbe | 已关闭 |

## 路线图完成状态

| 优先级 | 内容 | 状态 |
|--------|------|------|
| P0 安全 | SEC-02 COW（部分：缺页框架已有，fork 已接入，clone 已启用单核内线程调度）/ SEC-04 裸盘（已关闭：per-process 凭据 + RAW_DISK/MKFS/REBOOT 位图已统一到 capability 进程句柄，句柄带 uid 绑定；对象 owner 仍域名）/ SEC-05 动态缓冲（已闭环：readdir 去全局锁与 2048B 上限）/ SEC-06 panic栈（部分：SMEP/SMAP 启用与门控已闭环，内核态缺页仍 hlt）/ SEC-07 fd隔离（已关闭：异常隔离+每进程 fd 表+读写限制已验证；路径超长已拒绝；ext2 删除目录项跳过已复核）/ SEC-14 撞号（已关闭）/ SEC-18 ext2挂死（部分：遍历 guard 已加，根因未复现） | 🟡 未全部完成（SEC-04/SEC-07/SEC-14 已关闭；其余为部分/待解决，详见主表） |
| P0 驱动 | P0-6 驱动加载签名：`kmod64.c` 增加 300B trailer（SHA-256 body + RSA-2048 PKCS#1 v1.5），信任锚 `/etc/hepu/module_pubkey.der`；未签名/篡改/缺信任锚均拒绝，签名模块 `module_init` 实测加载；工具 `tools/sign_kmod.py`；证据 `status/p06-kmod-sign-2026-11-30/` | ✅ QEMU 64 位已闭环（信任锚在可写 ext2、无安全启动/只读根；P3-3 在线下载未开始；真机待验） |
| P1 进程 | fork/waitpid/kill/tgkill/ps/sigaction/抢占调度/信号投递已落地；COW 写时复制见 SEC-02（部分） | 🟡 基本完成（COW 未闭环） |
| P2 文件 | 基础工具/install/pkg list | ✅ 基本完成 |
| P3 隔离域 | 优先级调度/nice/domains | ✅ 基本完成 |
| P4 图形生态 | VBE桌面/gui/wm list/hepua | ✅ 基础完成 |

**v1.0+ 目标**：glibc兼容层、gcc移植、shell脚本解释器、Vulkan后端、窗口拖动完善。

## R1–R4 审计修复落地清单（已关闭，含证据与提交）

> 口径：一条「已关闭」同时具备 (a) 源码对应修复代码 file:line、(b) 提交 hash。R1/R2/R3/R4 均在 HEAD `ef3c7cc` 之前合入；64 位树早期修复随初始快照 `3375fbe` 进入本仓，无独立分拆 hash。

### R4 · 组合 A 安全止血包（提交 `ef3c7cc`，6 P0 + 12 P1）

修复详情与回退方式见 `docs/security/FIX_SECURITY_BUNDLE_A_R4.md`（该文档结论不改写）。

| 编号 | 缺陷 | 证据 file:line | 提交 | 状态 |
|------|------|---------------|------|------|
| INT-01 | LAPIC 定时器校准到真实 1kHz（弃用硬编码 ICR=6250，改用 PIT channel-0 1ms tick 测 50ms 窗口；校准期屏蔽 LVT） | `apic64.c:507`（CAL_WINDOW_MS）、`:511`（g_apic_timer_hz）、`:520`（apic64_calibrate_timer）、`:570`（icr=hz/1000） | ef3c7cc | 已关闭 |
| SC-01 | writev 任意用户指针/无界长度：iovcnt 上限 1024、总字节封顶 1MB，iov 与数据分批走 copy_from_user | `syscall64_full.c:1210-1213`（常量）、`:1214`（sys_writev） | ef3c7cc | 已关闭 |
| SC-02 | clone child_tid 裸写 / TLS 裸写：写前 hepu_is_user_address 校验，child_tid 改 copy_to_user | `syscall64_full.c:915`（sys_clone）、`:938-942`（child_tid）、`:946-950`（tls） | ef3c7cc | 已关闭 |
| SC-03 | reboot 无权限闸：入口 PID==0 临时闸 | `syscall64_full.c:2613-2614` | ef3c7cc | 已关闭（临时闸，见文末 PID 口径注记） |
| SC-04 | mkfs 仅靠源码内魔数鉴权：魔数之外加 PID==0 临时闸 | `syscall64_full.c:484-485`（闸）、`:486`（魔数保留） | ef3c7cc | 已关闭（临时闸，见文末 PID 口径注记） |
| SC-05 | sigaction 把 act 指针当 handler 存储：新增 k_sigaction 按 glibc x86_64 布局 copy_from_user，解析真实 sa_handler | `syscall64_full.c:1347-1377` | ef3c7cc | 已关闭 |
| MM-01 | COW 缺页丢失 NX 位：新 PTE 保留 bit63 NX | `pmm64.c:116` | ef3c7cc | 已关闭 |
| MM-02 | 用户栈字符串区越界：strbuf[512] 填充前按 strings_len 上限校验 | `user_stack64.c:224`（strbuf）、`:227-230`（上限判断） | ef3c7cc | 已关闭 |
| NET-01 | TCP 发送成功判据恒假、序列号不推进：判据改 `sret > 0` | `net64_tcp.c:159` | ef3c7cc | 已关闭（真机/带网络后端环境待复核，见 R4 文档第五节） |
| NET-02 | 纯 ACK 静默丢弃：新增 tcp_process_ack helper（RTT 平滑/清未确认/cwnd），data 与纯 ACK 分支均调用 | `net64_tcp.c:275`（helper）、`:370`/`:374`（调用点） | ef3c7cc | 已关闭（真机流量待复核） |
| NET-05 | 接收缓冲填满后新数据静默丢弃：取尽复位游标，部分取走则压缩剩余数据到缓冲头 | `net64_tcp.c:241-250` | ef3c7cc | 已关闭（长连接待复核） |
| FS-03 | 块设备部分写失败后脏读：raw write 失败先 blk_cache_invalidate 再返回 -1 | `blk_cache64.c:115`（前向声明）、`:127`（失效调用） | ef3c7cc | 已关闭 |
| FS-04 | free_inode inode 表块 32 位截断：先 64 位算 itb64、校验后再截断 | `ext2_algo.c:625-626`、`:647-648` | ef3c7cc | 已关闭 |
| FS-05 | 写文件末尾偏移 32 位溢出：end_offset 改 64 位计算 | `ext2_64.c:1319`（end_offset64） | ef3c7cc | 已关闭 |
| FS-06 | 覆盖写变小文件泄漏数据块：`inode.i_size > size` 时走删除重建，回收直接/一~三级间接块后重新分配 | `ext2_64.c`（`ext2_64_write_file_inner` 开头） | 7865c01 | 已关闭 |
| FS-07 | 删空的目录块不回收：删除后若整块已无有效项且是最后一块直接块，释放该块并收缩 `i_size`/`i_blocks` | `ext2_64.c`（`ext2_64_delete_file_inner` 目录项清除段） | 本次 | 已关闭 |
| BLD-14 | CSPRNG 熵源 extern 宽度/元素数不匹配：extern 改 uint64_t irq_count[256]，256 项 uint64 累加 | `csprng.c:64-69` | ef3c7cc | 已关闭 |
| GFX-01 | Tab 补全候选列表栈溢出：out[80] 改逐字符有界拼接，将满安全截断并强制 NUL | `hs_apps.c:461`（t_complete）、`:495`/`:504`/`:507`（有界写） | ef3c7cc | 已关闭 |
| DRV-02 | 内核模块 PLT 静态索引跨模块累计：删 static 改模块级局部 | `kmod64.c:287`（plt_slot_idx 局部） | ef3c7cc | 已关闭 |
| WM-02 | 鼠标/平板坐标按硬编码 1024 钳制：改取 gfx64_get_width/height 真实尺寸 | `usb64.c:1357-1362`（scr_w/scr_h/max_x/max_y） | ef3c7cc | 已关闭 |

### R1 · 首轮内核安全审计修复（提交 `fec3c87`）

| 编号 | 缺陷 | 证据 | 提交 | 状态 |
|------|------|------|------|------|
| R1-1 | auth64 SHA-256 单缓冲强制 len≤55，修复超长密码写穿 msg[128] 栈缓冲 | `auth64.c` | fec3c87 | 已关闭 |
| R1-2 | net64_ip total_len 自报值钳制到实际帧长，防截断包越界读内核内存 | `net64_ip.c` | fec3c87 | 已关闭 |
| R1-3 | sys_pipe/wrap_net_stats 直写用户指针改 copy_to_user | `syscall64_full.c` | fec3c87 | 已关闭 |
| R1-4 | ext2_64(legacy) 目录项遍历校验 offset+8/rec_len 不跨块/rec_len≥actual/GDT 组号<32 | `ext2_64.c` | fec3c87 | 已关闭 |

### R2 · 第二轮审计（提交见下；报告 `docs/security/AUDIT_64BIT_R2.md`）

| 编号 | 缺陷 | 证据 | 提交 | 状态 |
|------|------|------|------|------|
| R2-1 | DNS 压缩指针无限循环（DoS）：指针须包内且严格前移，跳转计数上限 64 | `net64_dns.c` | b64a2df | 已关闭 |
| R2-2 | CSPRNG 种子被 reseed 抹成固定值 + getrandom 假随机：删自毁 reseed，getrandom 接 csprng_get_bytes | `csprng.c`、`syscall64_full.c`、`kernel_main_64.c` | 9ba7098 | 已关闭 |
| R2-3 | pmm64 MAX_MEMORY_SIZE 整数溢出：强制 uint64 运算 | `pmm64.c` | e16dd10 | 已关闭 |
| R2-4 | getdents 直写用户指针：内核栈构造条目后 copy_to_user | `syscall64_full.c` | f0ed982 | 已关闭 |
| R2-5 | DHCP 内联选项遍历缺边界检查 | `net64_dhcp.c` | 9a41ea0 | 已关闭 |
| R2-6 | TCP data_offset 缺合法性校验 | `net64_tcp.c` | 363c0ba | 已关闭 |
| R2-7 | ext2 间接块与目标数据同址复用（SEC-11 底层）：独立 ind_buf | `ext2_algo.c` | ea9cdd8 | 已关闭 |
| R2-8 | 构建链 MBR 无自动构建：缺失自动构建，失败即中止 | `tools/make_single_img64.sh` | 77d57c8 | 已关闭 |

### R3 · 桌面体验与稳定性（提交 `4fbafb5`；报告 `docs/security/AUDIT_DESKTOP_STABILITY_R3.md`）

| 编号 | 缺陷 | 证据 | 提交 | 状态 |
|------|------|------|------|------|
| R3-1 | HepuShell 窗口槽位泄漏：id==-1 空闲槽 + 统一回收 hs_window_recycle | `hepushell.c`；主机测试 `tools/host-tests/winslot_test.c` | 4fbafb5 | 已关闭 |
| R3-2 | 纯 APIC 模式 PIT 中断冻结（MADT ISA IRQ0→GSI2 覆盖）：acpi_irq_to_gsi 翻译真实 GSI | `acpi.c`/`acpi.h`、`apic64.c`、`kernel_main_64.c` | 4fbafb5 | 已关闭 |

## PID 权限闸口径注记（避免误判为「闸失效」）

- **用户进程 PID 恒 ≥100**：`user_process.c:289`/`:629` `proc->pid = idx + 100`；clone 子线程为 `200 + idx`（`syscall64_full.c:930`、`:940`、`:952`）。不存在 PID=0 的真实用户进程。
- 因此 reboot/mkfs/disk 路径上的 **PID==0 临时闸对所有真实用户进程一律拒绝**；这与既有 `sys_disk_read`/`sys_disk_write` 的 `pid != 0` 闸（`syscall64_full.c:2572`、`:2587`）是**同一口径的有意策略**，不是闸没生效。
- 用户态 install64（调 disk 26/27、mkfs 31、reboot 28）与 mbrtool 的 reboot 路径，本就被既有 disk 闸阻断；OPEN-04 主体（真实安装流程）未在双盘 QEMU 跑过、目标盘文件齐全性未核对，属**已知不完整遗留路径**。
- 长期授权安装流需随未来 uid/capability 能力模型一并解决；本轮临时闸不搭 cred/capability 大体系。

## 已复核关闭条目（实测定论）

### OPEN-03 · QEMU sendkey 是否被键盘驱动读取 —— 已关闭（非真 bug，旧测量误解）

- **结论**：sendkey 链路端到端可用，PS/2 与 USB HID 两条键盘路径均被键盘驱动正常接收与消费，无需先点击聚焦。旧问题属测量误解，**无修复动作**。
- **实测环境**：本轮 ef3c7cc 内核；PS/2 配置（未挂 USB）；USB HID 键盘对照（`-device piix3-usb-uhci -device usb-kbd`）。
- **四重证据**：
  1. **中断级**：`g_kbd_irq_count`（符号地址 0x1f29f4）每次按键 +2（按下 + 释放各 1 次）；键盘环形缓冲 head/tail 同步前移且条目被消费。执行 `sendkey 2` 后计数 11→13、缓冲指针 3→4。
  2. **界面级（PS/2）**：`sendkey 2` 使 OOBE 由 1/4 页推进到 2/4 页（截屏像素差异 73616 px）；随后在账户创建页输入 h/e/p/u，用户名输入框真实回显 "hepu"。
  3. **USB HID 对照**：sendkey 改走 USB 队列（此时 PS/2 IRQ1 静默），同样推进向导、回显 hepu、Tab 切换输入框焦点（像素差异 3008 px）。
  4. **边界确认**：两条链路均端到端可用，不存在「驱动收不到键」。
- **应用层边界（避免后续误判）**：OOBE 语言页只绑定数字键 `1`/`2`，Tab/方向键/回车在该页未绑定，属应用设计而非驱动缺陷。此前「按了没反应」的两个成因：(a) 语言页按键绑定有限；(b) 缺少中断级取证，把「界面没变化」误判为「驱动没收到键」。

### R3-CURSOR · 渲染光标坐标 `g_shell.mouse_x/y` 与全局 `mouse_x/y` 一致性 —— 测量误解（关闭，非真 bug，无需修复）

- **结论**：Shell 选定坐标源后逐帧直拷，渲染侧无二次偏移、无错位；两套坐标源的差异是相对/绝对语义与设备路径不同造成的测量误解。**修复动作：无**。
- **符号与偏移**（nm + 链接后 ELF 反汇编互证）：`g_shell` = 0x23ced60；`mouse_x` 结构内偏移 0x5148（即 0x23d3ea8）、`mouse_y` 偏移 0x514c（即 0x23d3eac）；`hepushell_update_mouse` 对这两个字段为直拷赋值。
- **PS/2 路径证据**：7 组移动/钳制采样点，`g_shell` 内坐标与 `ps2mouse64.c` 文件内静态 `mouse_x/y` **逐点相等**（512,384 → 562,384 → 612,384；边缘钳制 1020,767），增量、方向、边界全部一致。
- **tablet 路径证据**：`g_shell` 跟随 USB tablet 的绝对坐标（结构 `abs_x` 偏移 0x30、`abs_y` 偏移 0x34、结构大小 0x48、基址 0x30b1e0），基线为 (0,0)；而 HMP `mouse_move` 只向 PS/2 发相对 delta，改不到绝对指针设备，`mouse_set 0/1/2` 亦无效，7.2.0 无绝对定位命令 —— 于是 tablet 光标停在初始 (0,0)（左上角出屏），被误读成「光标不动/坐标错」。
- **误解机制**：把两套独立坐标源（Shell 结构内坐标 vs PS/2 驱动文件内静态变量）直接对比，并混用相对/绝对两套语义；实际渲染无错位。
- **可选加固建议（非缺陷，本轮未实施）**：tablet 在首个报告前把坐标默认到屏幕中心而非 (0,0)（`usb64.c:223` 字段定义与 `:1787` `usb64_tablet_get` 路径，约 ≤5 行）。该项不计入缺陷台账，仅作后续体验优化记录。

## SEC-20 用户线程不是调度单元（clone 无法真正并发）—— **功能层已闭环（V0.57.6），剩余部分属 SB-25 范围**

> **复核记录（v0.59.1）**：本条标题写的是「clone 无法真正并发」，按现状逐项核对：
> ① `syscall64_full.c:1064` `g_clone_threads_enabled = 1`，sys_clone 已**启用**
> （此前"对外返回 ENOSYS"的记载已过期）；② `uthread_timer_tick()` 已接在**两条**
> 中断返回路径上 —— PIT IRQ0（`lib64.c:436`，用户态时钟真正落地的地方）与 APIC
> 0x40（`lib64.c:496`），且都带 CPL=3 判据；③ clone 端到端实测
> `PASS: child ran in shared address space, both counters advanced`，10/10 轮稳定。
> 所以「用户执行流不在调度表里」这件事已经解决，功能层闭环。
>
> **真正剩下的不是 SEC-20 这个缺陷，而是 SB-25**：`smp_timer_tick()`
> (`smp.c:289`) 里 AP 调度仍是 `if (cpu_id != bsp_cpu_id && 0)`，AP tick 也不调
> `uthread_timer_tick`，因此用户线程只在 BSP 上轮转、AP 只跑 idle —— **单核内并发
> 已成立，跨核并发未开放**。这正是 SMP 计划里明确「不在本包实现、单独立项」的
> SB-25（放开 AP 调度、每核运行队列、唤醒 IPI、迁移策略）。
>
> **2026-11-26 更新**：SB-25 的方案与风险评估已出，见
> [../planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md](../planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md)，
> 状态为**方案阶段，实现未验证**，本轮未做真实验证。上文历史描述（`&& 0` 禁用位等）
> 为当时记录；现行源码锚点以方案文档第二章为准，本条不改动 SEC-20 的既有结论。

- 现象：`sys_clone` 能创建线程（`[CLONE] created thread pid=0x4`），但子线程
  从不运行；父线程被 `context_switch` 抽走后回来 `rip=0 / CR2=0`。
- 根因：`process64_tick()` 只轮转内核线程；`user_process_switch` 的用户执行流
  不在调度表里，无上下文保存槽位；`smp_timer_tick` 的 AP 调度被 `&& 0` 关闭。
- 影响：所有依赖用户态并发的功能（线程、并行、异步 IO 回调）。
- 现状：`sys_clone` 保留实现但 `g_clone_threads_enabled=0`，对外返回 ENOSYS。
- V0.57.4 进展：用户线程调度单元（`uthread64.c`）已把"线程不在调度表"补上，
  切换逻辑成立（`g_ut_cur` 交替、帧注入 `rax/rip/rsp` 均正确），但子线程被切到后
  现场不推进，下一轮继续定位中断返回路径。
- 修法方向：为每条用户执行流建立 rip/rsp/rflags/GPR/fsbase 上下文，由中断
  调度器轮转并保证恢复；fork 的显式恢复路径可作为模板。
- **V0.57.6 已修复（功能层）**：`uthread64.c` 的 `UT_FRAME_GPR_BASE 2` 修正了
  IRQ 帧偏移（`IRQ_ENTRY` 把 `ds/es` 压在最顶，rax 在 `f[16]` 而非 `f[14]`，
  此前写 rax 其实写进了 rbx）。同时给每个线程配独立 syscall 内核栈。
  实测串口出现 `PASS: child ran in shared address space, both counters advanced`，
  共享地址空间、独立用户栈、子 rax=0、交替推进计数器四项成立。
- 剩余：进程收尾阶段的 #PF 未收敛，见 SEC-21；两次运行有一次 FAIL 的波动同源。

## SEC-21 用户线程进程收尾阶段 rip=0 的 #PF（**已关闭，V0.57.7 修复 + v0.59.1 复核**）

> **复核记录（v0.59.1）**：修复早已落地（内核栈槽位复用不随退出释放 + crt0 改用
> 64 位 `exit()`），本轮连跑 10 次回归 `EXC=0` 一致、`PASS=1` 10/10，未再出现
> `rip=0x0` 取指 #PF。账簿状态补齐为「已关闭」。

- 现象：clone 测试父线程打印 `PASS` 后，紧接着
  `[EXCEPTION] vector=0xE error=0x15 rip=0x0 / CR2=0x0`，
  用户寄存器 `rsp=0x6FFFF008`（正好是 `USER_INIT_RSP + 8`），
  随后 `[CLONE] aspace kept: live clone threads=0x1`、进程因异常终止。
- error=0x15 含义：保护违例 + 用户态 + 取指（P=1,W=0,U=1,I/D=1），即从地址 0 取指。
- 影响：不影响系统整体（异常被用户态 fault 处理器捕获，进程终止后内核继续，
  桌面正常加载），但会污染测试结论，且导致偶发 FAIL。
- 已排除：栈太小（256 页）、初始 RSP 贴顶（已留一页 + 512B head-room）、
  `vmm64_map_page` 分配失败（无 `[VMM64] ERROR`）。
- 可疑点：`create_user_page_table_ex` 的 256 页循环未检查 `vmm64_map_page` 返回值；
  syscall 返回路径的 `g_syscall_ret_rip/rflags/ustack` 仍是全局单值。
- 关联：与 SEC-19（用户栈第二页 #PF / `PDe=0xE3`）高度同型，怀疑同一根因。
- **V0.57.7 已修复**。两个独立根因：
  (1) `uthread_clear_owner` 在 `sys_exit` 路径里释放了**当前正在使用**的内核栈页，
      返回路径把栈上的 rcx（sysretq 的 RIP）踩成 0；
  (2) crt0 用 32 位 `int $0x80` 退出，在被 clone 切换过的上下文里返回不可靠。
  修法：内核栈改为槽位复用、不随退出释放；clone_test 改用 64 位 `exit()`。
  三次独立启动实测 `PASS=1 FAIL=0 EXCEPTION=0`。

## SEC-22 crt0 的 32 位 `int $0x80` 退出路径（已修复，V0.58.3）

- **原记录与实测不符**：原来写的是"`crt0.S` 结尾 `int $0x80`（32 位约定），
  所有 return 而非 exit() 的程序都可能命中"。核查后发现两件事：
  1. `user/libhepu/crt0.S` **从未被任何 Makefile 链接** —— 每个程序自己定义
     `_start`，crt0 是孤儿文件；
  2. 真正的缺陷在 `ps.c` 与 `clone_test.c`：它们只写了 `main`、没有 `_start`，
     而 `user.ld` 用的是 `ENTRY(_start)`。找不到该符号时 ld 打印
     `cannot find entry symbol _start; defaulting to 0000000040000000`，
     把入口退化成"段起始地址" —— 对 ps 来说那正是辅助函数 `put_int`
     （`main` 在 0x400000e0），**程序一启动就跑错函数**。
     `clone_test` 的 `main` 恰好落在 0x400000，所以一直"能跑"，但那只是布局巧合。
- 修法：`ps.c` / `clone_test.c` 各补一层 `_start { exit(main()); }`；
  `crt0.S` 一并改成正确的 64 位版本（`call main` + `rdi` 传码 + `syscall`），
  它虽未被链接，但作为入口模板不该留着 32 位写法。
- 验证：
  - 7/7 用户 ELF 的 `e_entry` 与 `_start` 地址逐一对齐，`cannot find entry
    symbol` 警告消失；
  - 临时把 `ps.elf` 加进 autorun 实跑：`entry=0x400000E0`，打印
    `PID PPID STATE PRI PAGES NAME` 与进程行后正常返回，**未出现 #PF**
    （`kernel_main_64.c` 里"跨用户栈第二页必崩"的注释据此更新）；
  - 3/3 连续启动 `PASS`、`FAIL=0`、`EXCEPTION=0`、`[REG] autorun done` 均出现。
- 后续（V0.58.3 §1.97 已解决）：ps 的 NAME/PAGES 错位来自 `sys_ps()` 自写的
  `typedef process_t` 与真实结构字段顺序不符；改由内核提供
  `process64_get_ps_fields()` 取值后，实机输出 idle/kbeat/khouse/kstat 四行
  正常（PAGES=4），ps 已正式进 autorun。

## SEC-23 clone 测试偶发 `child never ran` —— **已关闭（v0.59.1）**

> **关闭记录（v0.59.1）**：本条有两层原因。第一层（时间片归属没记录，`g_ut_slice`
> 被 `g_ut_slice_owner` 当场复位）早在 V0.58.2 修好；第二层「约 5% 启动仍失败」
> 指向中断控制器投递 —— 校准失败的那次启动里 CPL=3 的时钟中断为零 —— 即
> **OBS-01**，本轮已定位为 **BUG-49**（APIC 校准依赖 PIT 中断投递）并修复。
> 复核：连跑 10 次回归 `PASS=1` 10/10、`timercal=0` 10/10、`FAIL=0`、
> `EXC=0`，`[CLONE] aspace kept` 后不再出现异常终止。第二层原因消失，
> 本条随之关闭。

> **V0.58.4 状态更新**：本条的调度器时间片归因是**真实缺陷，修法有效**，但它不是
> 唯一原因。之后仍有约 5% 的启动出现同样的 `FAIL: child never ran`，根因指向
> 中断控制器层的投递问题（校准失败的那次启动里，CPL=3 的时钟中断为零），
> 已单独立案为 **OBS-01**，详见 `FIXES_0_58_0.md` §1.98 的「后续复核」与 §1.99。

**根因**：`uthread_create()` 为了让子线程"下一次 tick 必定被切到"，把时间片计数
直接顶到阈值（`g_ut_slice = 10`），但没有同时记录这个计数属于哪个 owner。
`uthread_timer_tick()` 开头的 `if (g_ut_slice_owner != owner) { g_ut_slice = 0; }`
会把它当场复位成 0，于是"立即切换"的意图被悄悄取消，退化成要等满 10 个 tick。
父线程在这 10ms 内跑完计数进入等待，子线程就整轮轮不到 —— 表现为
`FAIL: child never ran`，且 `EXCEPTION=0`、`[CLONE] aspace kept: live clone threads=0x1`
（线程创建成功了，但一直没被调度）。

**修法**：create 时把 `g_ut_slice_owner` 一并写成当前 owner，让"顶满时间片"真正生效。
保留 `[UT] exit ticks2=<n> switches=<m>` 退出取证日志：前者是同 owner 存在多线程时
的 tick 次数，后者是实际切换次数，二者都为 0 才说明调度没跑起来。

**验证**：修复前同一镜像 6 次启动出现 2 次失败；修复后连续 20 次启动 **20/20 PASS**，
每次 `switches` 稳定在 0x21~0x25（33~37 次切换），子线程确实被反复调度过。

**关联问题（已修）**：`sys_sleep` 原本是内核态 `nop` 忙等，睡眠期间用户态 tick
不触发，"sleep 兜底"等于没有。已把 `ulib.h` 的 `sleep()` 改为用户态忙等（见
FIXES §1.91），睡眠期现在能正常轮转。真正的阻塞式 sleep（`wake_tick` +
tick 跳过未到期线程）仍未实现，属独立改造。

## SEC-24 桌面主循环长时间停止推进（已修复，V0.58.3）

- 现象：`desktop64_run()` 的 `while(1)` 只推进十余轮就不再前进，画面冻结，
  时钟与侧栏 Uptime 一起停住；放在主循环里创建的新窗口永远等不到重绘。
- **原判断有误**：一度记为"主循环在 `hlt` 后停止推进"并怀疑 cli/EOI 遗留。
  用 gdbstub 四次采样锁定 RIP 连续停在同一处 —— `http64_get+421`，
  即**桌面主循环被同步 HTTP 请求阻塞**，与 `hlt`、EOI 无关。
- 两处成因：
  1. `net64_http.c` 连接等待是 `5000 轮 × 100 万次空转`。QEMU 软件 CPU 下单轮
     需数十毫秒，外网不可达时会跑满 5000 轮 —— 主循环被堵住数分钟。
     → 改为 RTC 秒级 3 秒墙钟上限 + 短空转，连不上最多损失 3 秒。
  2. `gfx64.c` 的 `TTF_CACHE_ITEMS` 只有 24 槽，而一屏有上百个（字符,字号）
     组合，缓存几乎全程未命中，每次重绘都要重新光栅化 —— 单串文本绘制被放大到
     数百毫秒。
     → 扩到 256 槽，单槽 128×128 收到 64×64（总占用 1 MB）。
- 附带：天气重试从 6 次×60 帧降到 3 次×300 帧，启动期累计阻塞控制在 10 秒内。
- 验证：到桌面耗时 46–55 s → **13–14 s**；HOL blocking 消失后 Uptime 连续推进
  （15 s → 2 m 39 s），时钟逐分前进，通知与网络状态正常渲染。

## OBS-01 部分启动里 PIT 中断不投递（偶发约 16%）—— **已定位根因并修复，升级为 BUG-49（v0.59.1）**

> **2026-11-26 后续修复（默认 HPET 桌面首帧）**：OBS-01 还有一个独立出口 ——
> `pit64_get_ms()` 仍直接返回 `pit_ticks`，即使 `pit64_get_ticks()` 已用
> `g_kernel_tick64` 的 1kHz APIC tick 兜底，毫秒入口仍会冻在 0。默认 HPET
> 启动时表现为串口已打印 `[DESKTOP64] Desktop initialized` / `Desktop running`，
> 但桌面主循环的 `now - last_render_ms >= 16` 永不成立，没有 `desktop_frame1`，
> 画面停在引导加载屏。**修复**：`pit64_get_ms()` 改为复用
> `pit64_get_ticks()`，与 tick 入口共用同一兜底口径；默认 HPET 连续两次
> 64 位 UEFI 启动到锁屏，`-d int,cpu_reset` 0 次 triple fault / 0 次
> `v=0d e=0008`。证据 `docs/status/evidence-obs01-2026-11-26/`。

> **升级记录（v0.59.1）**：根因已定位 —— 不是"PIT 本身不投递"这个笼统现象，
> 而是**启动期 APIC timer 校准把「等 PIT 中断」当成了时间基准**，而那个时刻
> IOAPIC 重定向表还没配好，IRQ0 投不进来是必然结果，与概率无关。修复见主表
> **BUG-49**：改用 PIT ch2 门控（纯轮询、1.193182 MHz 硬件基准）测窗口，
> 8 轮回归 `timercal` 全 0。下面保留原始排查记录（含已排除假设与临时计数器
> 数据），供追溯当时的推理路径。


> **状态更新（V0.58.4）**：**可观测后果已消除，根因仍未定位。**
> 定位过程中发现「慢启动 43~57 秒」与「clone FAIL」是两件不同的事：
> 前者已修 —— 它是校准失败后 `CAL_SPIN_LIMIT=20000000` × 3 次重试 × 2 核
> × 2 个等待循环 ≈ 27 秒的自旋堆出来的；缩短超时并去掉重试后，
> 25 次回归 25/25 PASS，其中 4 次仍 `calfail=1`，但 `desk` 全部 15~17 s、
> clone 全部 PASS。另外给 `pit64_get_ticks()` 加了 APIC tick 兜底，
> 防止 PIT 冻住时桌面帧节流卡死。
> 设计与证据见 `FIXES_0_58_0.md` §1.98「第三轮复核」。
> **下面保留原始排查记录，供后续定位根因时追溯。**

**现象**。约 16% 的启动出现以下组合：

- 串口有 `[APIC] WARN: timer calibration failed, fallback ICR=...`（BSP 与 AP 各一次）
- 到桌面耗时从正常 15~16 s 暴涨到 43~57 s（V0.58.4 已修）
- 部分启动里 autorun 的 `clone_test` 报 `FAIL: child never ran`（V0.58.4 已不再出现）
- 除此之外 `EXCEPTION=0`、`ps` 输出正常、`[REG] autorun done` 齐全

**已排除的假设**：

1. **不是用户态关中断**。失败样本里 `[CLONE] ret_rflags=0x246`（IF=1）。
2. **不是 tick 频率太快**。把校准失败回退值从 `ICR=6250`（≈5.6kHz）改成
   `ICR=35000`（≈1kHz，与校准成功的实测值同量级），失败样本行为**完全不变**。
3. **不是"等待窗口里中断被关"**。校准 wrapper 已改为 `pushfq` 记 IF → `sti`
   跑窗口 → 按原状态恢复，仍然失败。

**诊断数据（临时计数器，已移除）**：

| 指标 | 成功样本 | 失败样本 |
|---|---|---|
| `uthread_timer_tick` 进入次数 | 0x1A 起稳步增长 | **0x0** |
| APIC timer 中断总数 | ~9,000 | **~45,000** |
| 其中 CPL=3 的次数 | 0xDC | **0x0** |
| 中断帧 CS 分布 | 含 `u` | **全 `k`** |

即：中断一直在来（且数量更多），但**一次都没落在用户态**。

**当前定位（推断，未验证）**。问题在中断控制器层的启动期配置，而非某个 tick
的频率。下一个要查的方向：`apic64_switch_to_apic_mode()` 配好的 IOAPIC 重定向
表是否会被 `smp_init` 中 AP 核的初始化覆盖或部分失效；以及
`apic64_timer_recalibrate()` 失败时没有恢复 LVT 周期模式的遗留隐患。

**影响与缓解**。不影响数据正确性（ps 读数、autorun 完成标记都正常），只影响
那一次启动的桌面加载时间与 clone 测试结论。回归脚本应把这三种现象当作同一个
事件识别（判据：`timer calibration failed` 出现）。

---

## OBS-02 内置 Modern 光标只挂了 4 个形态 —— **2026-11-26 部分关闭（resize + no-drop 路径）**

**现象**：内置 Modern 套共 17 个形态（arrow/wait/help/hourglass/cross/text/pen/no/sb_v/sb_h/
diag1/diag2/move/sb_up/hand），但系统目前只有 4 个形态场景，映射表只接
`arrow / hand / text / move`，其余 13 个躺在数据表里没有触发路径。

**影响**：不出现错误，只是白占约 25KB 内核体积；悬停在窗口边缘没有 resize 光标，
等待/禁用状态也没有反馈。

**下一步**：先补 resize 场景（窗口边缘 4px 内切 `sb_v`/`sb_h`/`diag1`/`diag2`），
再接 busy（长任务）与 no-drop（禁止拖拽区域）。

> **2026-11-26 修复记录（部分关闭）**：`CUR_KIND_MAX` 扩到 9，Modern 表补
> `size-hor/size-ver/size-diag/wait/not-allowed`；浮动窗口四边/四角 4px 抓取带
> 返回 kind 4/5/6，并补了真实边缘缩放（`hs_window_resize_begin_at/move/end`）。
> 实测 Settings 右边缘 kind=4、右下角 kind=6、下边缘 kind=5，斜向拖拽
> 690×645 → 840×750，且钳制在桌面工作区内；Settings 内容块加宽后水平居中。
> Files 拖拽非法落点返回 not-allowed(8)，但本轮未做 GUI 拖拽取证。`wait`
> 素材已装载，仍没有真实长任务触发点。证据
> `docs/status/evidence-obs02-obs04-2026-11-26/`。

## OBS-03 窗口本体是直角，投影掩膜是圆角 —— **已关闭（v0.59.2）**

> **修复记录（v0.59.2，重做）**：v0.59.1 的 vg 方案（`68c6fb3`）被放大核对否决——
> 弧与直边接缝有缝、角外有直角残块。回炉后的最终方案：
> ① 半径仍 16，只对齐不改圆度；`hs_window_corner_radius()` 供窗口与投影共用同一公式；
> ② 背景与标题栏走新增的 `gfx64_fill_round_rect_aa()`（圆方程 + SDF 抗锯齿），边缘平滑；
> 标题栏底部用整宽 `gfx64_fill_rect` 补齐，保持"上圆下直"；
> ③ 边框走 `hs_stroke_round()`：逐行扫左右最外层像素、逐列只画中段（`x ∈ [r, w-1-r]`），
> 得到严格 1px 的闭合轮廓。最大化窗口与面板仍走 `gfx64_draw_rect` 直角。
>
> **踩过的三个坑（均已修）**：
> - **两条曲线不同源**：vg 贝塞尔（`k=0.5523r`，45° 处比纯圆弧外凸约 0.43px）与阴影掩膜
>   `sh_in_rounded()` 的纯圆方程（`d2 <= rc²`）数学上不是同一条线。v0.59.1 用 vg 画窗口、
>   阴影按圆方程算，角上必然错开。最终窗口与掩膜统一到圆方程。
> - **角区逐列 = 斜切**：`hs_stroke_round` 最初逐列也按 inset 画圆角区，但角区边界是弧不是
>   水平线，逐列算出来的是从角点出发的 45° 斜线，会在角外拖出一道斜痕（5x 放大明显）。
>   逐列限定 `x ∈ [r, w-1-r]`，角区交给逐行左右边界覆盖后消失。
> - **标题栏漏 1px**：第二笔曾用 `x+1` / `w-2`，左右各露 1px 背景色，标题栏底边出现两条暗缝。
>   改整宽后消除。
>
> 另修 `gfx64_draw_rounded_rect()` 的 1px 坐标错位（直边按 `h-1`、四角弧按 `h` 展开，
> 底部两角会多出直角凸起）。
>
> **阴影侧第二轮（同一版）**：四角对上之后阴影仍"像没补上"，查到两个原因——
> ① `sh_blit_slice()` 判"窗口内部"用的是 `pad` 起算的矩形，而遮挡体在 mask 里是
> `pad + off` 起算（阴影整体下移 off）。这导致窗口上方 `pad..pad+off`、下方
> `pad+h-1..pad+off+h-1` 的阴影被当成内部整条抹掉，四边只剩贴边 1px 的一道暗线；
> 改为与遮挡体同一组坐标后消失。② `off = rc/2+4`（最大 12）本身太大，遮挡体下移
> 后上/左/右三边的近场阴影都被吃掉；降到 3px，四边都有近场暗部。
> ③ 阴影颜色原为 `0x0A1620`，与默认壁纸 `#103F50` 几乎同色，实测贴边只降 7% 色阶，
> 肉眼等于没有；改纯黑后贴边降约 40%（`g 61→35`），深色壁纸上也看得见，
> OBS-04 的"深色底不显眼"因此同步缓解（是否彻底关闭看后续观感）。
>
> **实测**：四角 5x 放大逐角核对，弧连续、边框 1px 均匀、填充无锯齿、阴影沿圆角贴合；
> 回归 3/3 全绿（`desk=1 EXC=0 PASS=1 FAIL=0 SPINERR=0 timercal=0`），内核体积 881368 B。
> 证据图：`docs/assets/window-corner-radius.jpg`、`docs/assets/window-corner-corners.png`。

**现象**：`hs_window_render_all()` 用 `gfx64_fill_rect` 画窗口背景（直角），
而 `sh_build()` 的遮挡体用 `sh_in_rounded(..., rc)`（圆角）。四个角上投影形状比窗口
略圆 1-2px，放大看能看出窗口底角"压"在阴影上一点点。

**影响**：只在放大观察时可见；150% 缩放下几乎无感。

## OBS-04 深色壁纸上投影天然不显眼 —— **2026-11-26 已关闭（1px 外高光）**

**现象**：默认壁纸 `#103F50`，投影峰值 alpha 只有 20% 左右，混上去只差几个色阶；
浅色壁纸下对比明显得多。

**影响**：不是 bug，是深色底上的客观限制；用户仍可能觉得"看不出来"。

**下一步**（未定）：可加"窗口下缘亮一档、上方暗一档"的高光边制造分离感，
或按壁纸亮度自动调 `SH_STRENGTH`。两条都要先和用户确认方向。

> **2026-11-26 修复记录（已关闭）**：采用"窗口外 1px 低透明度高光边"方案，
> 只画在窗口本体之外（alpha=20/255），不覆盖边框、不依赖壁纸取色，只在
> `window_shadow` 开启时生效。同一默认壁纸下逐点实测：右边缘 x=1305 从
> `(21,40,44)` 到 `(39,56,60)`、`(28,44,45)` 到 `(45,60,61)`，顶边 y=179 从
> `(8,34,43)` 到 `(27,51,59)`；紧邻背景 x=1306 不变，窗口本体不变。
> 截图与逐点数据见 `docs/status/evidence-obs02-obs04-2026-11-26/`。

## 驱动层现状盘点（v0.59.2，2026-11-17）

本轮只动驱动层，桌面视觉代码（`hpdesk.c` / `gfx64.c` / 兼容层绘制路径）一行未改。
四条链路从"看起来有、实测没有"变成"实测有据"：

| 域 | 改前实测 | 改后实测 | 台账 |
|---|---|---|---|
| 定时器 | 每次启动 2 条 `timer calibration failed`，boot 期 tick 用 ICR=35000 顶着跑；两次"补校准"结果差 1.95 倍 | 5 次启动 WARN 0 次，`calibrated src=HPET`，62.55 MHz 波动 0.062% | BUG-52 |
| PCI/USB | `[XHCI] Controller not found`，USB HID 全退 PS/2 | xHCI 起、键鼠各一枚 HID 设备、输入经 USB 队列消费 | BUG-53 |
| 块设备 | 32 位挂盘不可用；64 位 `[AHCI64] No AHCI controller found`（零覆盖） | 32 位跑通 MBR+ext2+512KB 间接块回环；64 位 AHCI 读 LBA0 + 末扇区回环 0 mismatch | BUG-54/55 |
| 网络 | HAL 把 e1000 报成 RTL8139 | 选型正确，DHCP/ARP/ICMP/TCP 四段齐全 | BUG-56 |

**仍存在的缺口（如实列出，未修，不是遗漏）**

1. **TCP 无真正重传**：`net64_tcp.c` 的定时器只累加重试计数、减半 cwnd，超上限直接关连接，**不重发未确认段**；SYN_SENT 不进定时器。一次握手成功即可，丢包路径无回归。
2. **DHCP 无续租/重绑定**：未保存 lease time，REQUESTING 超时退回 INIT 重发 Discover 而非重发 Request。
3. **32 位网络收发（部分打通）**：`b34a5bc` 修正 IP/UDP/DHCP 整数字节序与 IP 校验和后，32 位 DHCP 收包已打通（`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log`：RDH=0→2、rx_cur=2、两帧 UDP 上送；Offer op=2/xid 匹配/msg_type=2 的字段解析见旧档 `evidence-rxnet-2026-11-17/serial/rxnet-dbg2.log`）；`ff5d603` 后 MAC 回读 `52:54:00:12:34:56`、link up。**未复测**：32 位 ICMP echo reply 与 TCP 路径本轮未取证；此前"硬件没收到"的判断被推翻——根因是发送侧小端直写 + 校验和按小端取字，对端按大端解析判非法帧丢弃，不是硬件未收到，也不是 `5f93c2d` 的 BSIZE 常量问题。
4. **AHCI 未接中断、未做 FLUSH CACHE**：完成靠轮询 CI；单 PRDT 条目；只扫 bus 0；掉电持久化语义未验证；SERR 统计与端口软复位未做。
5. **LBA48 只读不写**：两侧 IDE 读写命令仍是 0x20/0x30（LBA28），>128 GB 盘写入不可用；32 位 `total_sectors` 还是 uint32。
6. **HPET 只有"当基准"**：主计数器用来校准 APIC 频率，**没有装比较器/中断路由**，即没有作为 tick 源。PIT ch0 + APIC 定时器已能提供 1 kHz tick，故属可选缺口而非阻塞。
7. **串口只出不进**：`uart64.c` 置了 IER_RDI 但没有注册 IRQ4 处理程序，RX 中断路径空挂（TX 控制台不受影响）。
8. **PCI 枚举只验证过扁平拓扑**：本 QEMU 拓扑里 8086:7113 桥的下游为空，桥递归未真正下钻；真实多级桥拓扑待验证。显示类 BAR 大小探测被有意禁用（写全 1 会打坏 LFB），故 `bar_size=0`。
9. **OPEN-02 主路径已闭环（2026-11-26，32 位）**：QEMU `piix3-usb-uhci` + usb-storage 实测控制枚举、BOT INQUIRY/READ CAPACITY、4KB 写回读通过。**边界①步长抽样已闭环（2026-11-26，64 位 `usb64.c`）**：步长抽样覆盖末端 LBA，读校验 + 末扇区写读回环串口与宿主双证据 PASS，见 `evidence-open02-boundary-2026-11-26/`。**边界④全盘逐扇区读已闭环（2026-11-27，64 位）**：16 扇区/条连续读完 131072 扇区，`read_err=0 mismatch=0`，宿主逐字节复核 `RESULT: PASS`，见 `evidence-open02-fullread-2026-11-27/`；**写完成后 kill -9 的 QEMU 掉电取证 PASS**，见 `evidence-open02-powerloss-2026-11-27/`。剩余边界：写中途/多扇区原子性、STALL/NAK 错误恢复、真实硬件兼容性。
10. **AHCI/真机差异**：只在 QEMU ich9-ahci 上实测；不同厂商控制器的 ABAR 落点与端口复位流程未做硬件验证。

**判据（本轮总验收，均跑在合并后的正式树）**

- 32 位冒烟：`serial=1 initrd=1 net=1 desk=1 fault=0 bound=1`，`== 32 位内核冒烟 PASS`。
- 64 位内核 `hepu-kernel64.bin` 956 080 字节（上限 1 048 576）；桌面帧缓冲非黑像素 2 073 597 / 2 073 600，与基线一致，无像素回退。

### BUG-48 结案说明（2026-11-17）

**原描述**：「INT13 磁盘重置在关中断下调用」，一直挂「待 QEMU 验证」。

**代码核实结果 —— 这条已经不成立，三个层次**：

1. **磁盘重置本身已被禁用**。`tools/hepboot/hepboot.S` 里 AH=00H 那段
（`movb $0x00, %ah` / `sti` / `int $0x13` / `cli`）**整块被注释掉**，连同它的
`rs_skip_reset` 标签一起。既然重置不再执行，「重置在关中断下调用」这条路径
已经不存在。
2. **实际在跑的 INT13 是开中断的**。真正执行的是 AH=42H LBA 扩展读，
调用前一行是 `sti`（注释写着「V0.10.5: 开中断，确保 INT13 卡住时键盘仍有响应」），
调用后 `int13_ret:` 立刻 `cli` 把中断状态收回 —— 这是正确顺序（BIOS 调用期间开中断，
返回后立刻关）。
3. **而且它有卡住保护**。调用前把 `SP` 和返回地址存到 `0x4000`、置递归标志
（`V6.44 保存SP+返回地址到0x4000, 设置递归标志`），BIOS 真卡死时有恢复路径。

**为什么一直挂着**：原记录指向 `boot/BOOTLOADER_DEFINITION_PLAN.md`（该文件实际在
`docs/boot/` 下且内容已迁移），代码经过多轮 V5.x/V6.x 改造后这段早被重写，
但条目没跟着关。属「台账比代码旧」。

**残余风险（如实保留）**：legacy BIOS 引导链本身**不在当前交付路径上**
（64 位走 UEFI，32 位走 QEMU `-kernel`/GRUB），所以即使有遗留问题也不影响
双架构镜像。真机从 BIOS 介质启动时的行为本轮没有实测，这一点标注在这里。

## BUG-58 e1000 RAL 写回循环错位 —— **已关闭（`ff5d603`，2026-11-17）**

**位置**：`kernel/drivers/e1000.c`（原 `:309-312`）

**现象（登记时的历史记录，保留备查）**：`e1000_set_mac` 的 RAL 写回循环按
`i+=2` 逐 32 位寄存器写，第一次写 `0x5400`（RAL 低半），第二次落到 `0x5402` ——
这个偏移跨在 RAL 高半与 RAH 低半之间，写出来的过滤地址是高半错位拼出来的；
紧接着又无条件重写一次 RAH，把上一步刚拼的内容盖掉。

**修复（`ff5d603`）**：RAL（0x5400）放 `mac[0..3]`，RAH（0x5404）低 16 位放
`mac[4..5]` 且 AV（bit31）=1，两个对齐 32 位写，不再未对齐访问/跨寄存器；
另补只读 `e1000_diag_dump`（`kernel/net/net_selftest.c`）打印 PCI_CMD/MASTER、
环基地址、RCTL/STATUS/RDH/RDT/RDLEN、MMC 收包计数与前 8 个 RX 描述符。

**验证**：`evidence-rxnet-2026-11-17/build32-rebase-61c53fa.log`、`evidence-rxnet-2026-11-17/build64-rebase-61c53fa.log` 0 error；
`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log` after-init 串口回读 MAC `52:54:00:12:34:56`、link up。

## 观察项：fd 写不再隐式截断（2026-11-17）

`P3-12` 的 offset 写落地后，`fs_do_write` 的语义从「整文件替换 + 带 FS-06 删旧回收」
变成「按 offset 追加/覆盖」，文件不再随写入隐式缩短。FS 没有 `truncate` 接口，
所以**若某个应用靠「整文件重写」来缩短文件，尾部会残留旧内容**。

这不是回归（旧语义本身就丢 offset），是新语义下暴露的接口缺口。要给出保证，
需要另立一条 `ftruncate` 或「写长度小于文件长度时清零尾块」的约定。

## 台账口径纠正（2026-11-17）

1. **`lib_shared.c` 调用方不是 0**：64 位 `lib64.c` 有 3 个薄包装共 5 处调用点
   （`shared_memcmp`×1、`shared_itoa`×3、`shared_strncpy`×1），其余 12 个函数才是 0；
   32 位全仓 0。原「调用方为 0」是只数了 32 位。
2. **32 位 `net=1` 冒烟口径（基线 `61c53fa` 复核）**：`regress32.sh` 不带网卡，`eth.c`
   从不绑定 e1000 ops，串口里那条 `[ETH] eth0 MAC: 00:1A:36:5D:A7:C9` 是默认模拟 MAC，
   冒烟 `net=1` 不代表真实收发。真实收发以 `b34a5bc`/`ff5d603` 的直载取证为准
   （`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log`）：两帧 UDP 上送、MAC 回读正确、link up。
   **2026-11-18 复测结论：ICMP echo reply 与 TCP 对外路径 FAIL**（非未复测）：保护模式 +
   `qemu-system-i386 -nic user,model=e1000` 实跑，交互 DHCP 完成后 `ping 10.0.2.2` 4 次 ARP miss
   无 Echo Reply，`tcp connect 10 0 2 2 18080` SYN_SENT 后 ARP miss、宿主 listener 0 连接；
   阻塞于 ARP 解析（`kernel/net/ip.c:128-133`）。证据
   `evidence-ledger-2026-11-18/32/net/ser.log`、`net/host-listener.log`、`net/evidence-summary.md`。
   仍不得以冒烟 `net=1` / DHCP 收包记为 ICMP/TCP 已通。

## 本轮闭环批次（2026-11-17，分支 `docs/sync-2026-11-17`）

> 本批为 2026-11-17 已合入基线 `5f93c2d` 的修复项台账。每条记录提交哈希、代码位置、
> 验证方式与证据；既有 SEC/BUG/OBS 开放条目的编号与状态一律未改动。
> 验证口径分两档：**已闭环** = 有同日实测证据；**代码已修 / 端到端未复测** = 代码改动
> 经源码核实，但对应端到端场景本轮未重跑，缺什么证据在备注里写明。

| 修复项 | 提交 | 代码位置 | 验证方式与证据 | 状态 |
|---|---|---|---|---|
| 开机进锁屏，补齐「锁屏 → 登录 → 桌面」链路 | `ebf3e05` | `kernel/arch/x86_64/hpdesk.c`：开机置 `g_locked=1`（`:7486-7489`）；状态三态（`:4554`）；锁屏/登录键处理（`:7201-7234`） | 同日实测（实例 `docsrec2`，2026-11-17 23:11）：首帧为锁屏时钟画面；QMP 注入空格后帧 `f0107` 进入登录页（头像 `U` / 用户名 `hepu` / Unlock 按钮）；两次回车后帧 `f0143`、`f0199` 进入桌面（顶栏 + Settings 窗口）。证据：`evidence-docs-sync/rec-sendkey/boot_docsrec.mp4`、帧目录 `.toolchain/run/inst/docsrec2/frames/`、`record.log` | 已闭环（64 位图形路径） |
| 菜单与内核之间的系统加载屏；`load_config` 先于 `init_gop` 的顺序换回 | `5d890c4` | `tools/hepboot/uefi/hepboot_uefi.c`：`load_config()`（`:1658`）→ `init_gop()`（`:1663`）；加载屏 `ld_begin`（`:1163`）、读镜像（`:1365`）、CRC 校验（`:1739`）、预热页（`:1754`）、交接准备（`:1771`） | 同日实测（实例 `nodisp4`，2026-11-17 21:19，`-display none`）：串口 `[FBDESC] phys=0x80000000 w=1920 h=1080 pitch=7680 bpp=32`、`[DESKTOP64] Desktop initialized: 1920x1080`；`screendump` 原始 PPM 头 `P6 1920 1080`。证据：`evidence-docs-sync/nodisp-none/nodisp4-serial.txt`、`nodisp4-1920x1080.png`；顺序回归/修复提交见 `65483b4`（回归）与本条 | 已闭环 |
| 加载屏留到桌面；拔掉开机自检程序把屏幕刷成绿/红 | `57aba61` | `kernel/arch/x86_64/gfx64.c`、`kernel/kernel_main_64.c`、`tools/hepboot/uefi/hepboot_uefi.c` | 同日实测（实例 `docsrec2`）：帧序列从引导加载屏过渡到桌面第一帧覆盖，中途无绿/红自检刷屏；桌面帧 `f0143`。证据：`evidence-docs-sync/rec-sendkey/` 帧序列与 mp4 | 已闭环（64 位图形路径） |
| net32 `RCTL.BSIZE` 位段写错（接收缓冲实际只有 256B，RX 等不到完成位） | `5f93c2d` | `kernel/drivers/e1000.c`：`BSIZE=0x00030000` 位于 RCTL bit9:8；MMIO 改 `volatile` + 屏障 | 源码核实：RCTL.BSIZE 按位域写入。**端到端复核（基线 `61c53fa` 重出证，`b34a5bc`/`ff5d603`）**：32 位 DHCP 收包已打通（`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log` RDH=2、rx_cur=2、两帧上送 UDP；Offer 字段解析见旧档 `evidence-rxnet-2026-11-17/serial/rxnet-dbg2.log`）；此前"RX 等不到完成位"的实测根因实为发送侧字节序/校验和错误（见 `b34a5bc`），不是 BSIZE 常量本身。**未复测**：32 位 ICMP echo reply、TCP 路径。修前基线串口 `evidence-rxnet-2026-11-17/serial/rxnet-baseline.log` | 代码已修；DHCP 收包已取证，ICMP/TCP 未复测 |
| 保护模式按实际内核架构跳转，不再误走 32 位交接 | `9d39038` | `tools/hepboot/uefi/hepboot_uefi.c`：跳转判定（`:1960` 起），按解析出的 `use32` 选 64/32 交接 | 源码核实：保护模式不再误走 32 位交接。端到端引用同日独立验证 `evidence-combined/REPORT.md`：E5（64 位保护模式 `[PROTECT] arch=x86_64`，无 desktop64/hpdesk/gfx64 初始化行，`help`/`ls` 回显可见）、E7（32 位保护模式 `[PROTECT] arch=i386`，无桌面初始化行，`help` 有输出）。该验证 HEAD `fd469e1` 含本条提交 | 已闭环（引用同日独立验证） |
| uproc 统一用户程序加载 ABI（契约头 / 32 位适配 / 64 位适配 + argv 上栈 / 成功路径回传真实 pid） | `d1dd19d`、`5096f0a`、`421d358`、`fd469e1` | `kernel/include/uproc.h`（契约头、错误码、栈布局）；32 位 `services/compat/uproc32.c`、`services/compat/binfmt*.c`（`f3b3c78` 由 `kernel/compat/` 迁出）、`kernel/arch/x86/kernel.c`；64 位 `kernel/arch/x86_64/user_process.c`、`user_stack64.c`、`shell64.c` 等 | 同日独立验证 `evidence-combined/REPORT.md` E6：hello/sec_test/clone_test/ps 四条 rc=100；`/bin/no_such_uproc.elf` rc=-2；pid=100 slot=0 active=1。契约条文见 `evidence-uproc/REPORT.md` | 已闭环 |
| 保护模式文本 shell 独立枚举 USB HID，双源合流键盘输入 | `8a0af11` | `kernel/arch/x86_64/shell64.c`、`kernel/kernel_main_64.c`（保护/文本分支独立 `usb64_init()`，`:1389-1398`） | 源码核实：保护/文本分支单独枚举 USB HID，与 PS/2 兜底双源合流。**未验证**：保护模式下 USB 键盘端到端输入本轮未单独复测；E5 仅验证 `help`/`ls` 命令回显，未区分按键来源是 USB 还是 PS/2 | 代码已修；保护模式 USB 输入端到端未单独复测 |
| `hepu.graphics=0` 保护模式：32/64 跳过图形进文本终端 | `db4cf31` | `kernel/arch/x86_64/bootopts64.c`、`kernel/arch/x86/init_sequence.c`、`kernel/boot/multiboot.c`、`kernel/kernel_main_64.c` 等 | 同日独立验证 `evidence-combined/REPORT.md`：E5（64 位保护模式进文本终端、无图形后端初始化行）、E7（32 位保护模式进文本终端、无桌面初始化行）。该验证 HEAD `fd469e1` 含本条提交 | 已闭环（引用同日独立验证） |

## 第二批闭环 / 降级批次（基线 `3d0bd23`，2026-11-17）

> 本批条目随 main 前进到 `3d0bd23` 后补登。状态分两档：**已闭环** = 功能/改动落地并有验证；
> **降级 / 明确化** = 把"假成功 / 假装通过"改成"显式未实现"，**真实校验或算法仍未实现**，
> 不得记为"已修好"。既有开放条目编号与状态未改动。

| 修复项 | 提交 | 代码位置 | 验证方式与证据 | 状态 |
|---|---|---|---|---|
| 接通 `hepu.lock` 关机开关，补齐鼠标解锁路径；开机置锁收敛为唯一一处 | `ebf438c` | `kernel/arch/x86_64/hpdesk.c`：开关判定 `lock_cfg_disabled()`（`:4563`，32 位兜底 `:4580`）；锁屏点击→登录（`:5664-5668`）；登录按钮→桌面（`:5778-5782`）；键盘迁移（`:7240-7260`）；置锁点（`:7526-7530`） | 键盘路径同日实测（实例 `docsrec2`，2026-11-17 23:11）：锁屏→空格登录页 `f0107`→回车桌面 `f0143`/`f0199`；证据 `evidence-docs-sync/rec-sendkey/`。鼠标点击路径源码核实已接入同一状态机；本轮未单独录鼠标点击帧。提交记录：64/32 双架构编译通过，32 位兜底锁屏关闭保持旧桌面行为 | 已闭环（64 位图形路径；鼠标点击帧未单独复测） |
| 关掉两处常驻验收探针：desktop64 每 5 帧 SB-08 浮点负载、shell64 四程序 autostart | `0202461` | `kernel/arch/x86_64/desktop64.c`（SB-08 探针改 `if (0)`，复核改 1）；`kernel/arch/x86_64/shell64.c`（`autostart_selftest = 0`，程序本体与命令保留、可手动执行） | 提交记录（2026-11-17 构建）：64 位内核 968,496 → 967,536 B，折叠掉的正是被关探针代码；重启实拍仍停锁屏，`[AUTOSTART]` 出现 0 次。`kernel_main_64.c` 启动期一次的 BSP 浮点自检保留，作为 SMP/FXSAVE 可用证据，不算持续负载 | 已闭环（测试逻辑移出启动路径） |
| 32 位三处"看起来验了密码其实没验"的假实现改为显式未实现 | `0de2133` | `kernel/arch/x86/login.c`：`login_authenticate()`、`login_unlock_screen()`；`kernel/arch/x86/multi_user.c`：`mu_private_unlock()` | 三处保留"未设密码即放行"既有行为（32 位冒烟 `desk=1` 口径依赖），但每次调用打未实现警告并区分返回口径，不再静默假装成功。**真校验未实现**：`mu_user_t` 无密码/hash 字段，multi_user 无密码存储与持久化；硬接只会变成另一种伪装，需先加 hash 字段 + 持久化（独立工程）。验证：32 位编译 0 error；`tools/regress32.sh` 冒烟 `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1` PASS，桌面口径未变 | **降级 / 明确化（历史记录；已由 `c57be4f` 补齐真实校验）** |
| 32 位锁屏/解锁/私有空间接真实 SHA-256 校验（补齐 `0de2133` 的降级缺口） | `c57be4f` | `kernel/arch/x86/auth64_compat32.c`：`/account.conf` 读取/写回、`parse_line` 换行截断修复；`kernel/arch/x86/sys_user.c`：`auth32_set_password_hash_for_uid()`、`auth32_has_password_for_uid()`；`kernel/arch/x86/login.c`、`multi_user.c`：真实校验；`kernel/arch/x86_64/hpdesk.c`：32 位锁屏策略、登录提交、Settings Accounts 改密路由与按键；`kernel/arch/x86/s1_terminal32.c`：改密输入拦截 | 同日 QEMU 实测（`docs/status/auth32-2026-11-30/`）：`boot32_auth.sh` 状态 `BOOT32=1 WRONG_REJECT=1 UNLOCK=1 ACCT_MODE=1 ACCT_SAVE=1 BOOT2=1 OLD_REJECT=1 NEW_ACCEPT=1`；串口命中 `[AUTH32] account loaded: dev`、`[LOCK] login: auth failed (32-bit)`、`[LOCK] auth ok (32-bit)`、`[AUTH32] account.conf saved`；`system_reset` 后旧口令拒、新口令过。同时重跑 `boot32_ps2.sh`：`PS2_KBD=1 PS2_MOUSE=1 WRONG_REJECT=1 UNLOCK=1 LANG_TOGGLE=1 IME_ZH=1 COMMITTED=1 POOL_FULL=0`。证据含 `01-lock.png`…`08-reboot-new-accepted.png`、`serial-auth.txt`、`state.txt`、`ps2-state.txt` | 已闭环（QEMU；仅 32 位当前 uid，普通用户/组模型仍属 OPEN-08） |
| 安全启动三处"验证恒通过"空桩改为明确返回未实现 | `3d0bd23` | `kernel/arch/x86/secure_boot.c`：`sb_verify_stage()`、`sb_verify_signature()`、`sb_verify_hash()`；新增 `SB_ERR_NOT_IMPLEMENTED (-2)` | 度量（sb_measure）是真做的，验证一半原先是常量跟自己比 / 只查 key 存在未吊销 / 一字节未比就 `return 0`；现三接口一律返回 `SB_ERR_NOT_IMPLEMENTED` 并打 `[SECBOOT] WARNING`；`sb_verify_stage` 非严格模式警告后继续启动，严格模式判失败。仓库当前无调用方（仅 `secure_boot.h` 声明），改动不影响运行链路。**签名/哈希算法仍未实现**。验证：32 位编译 0 error；`regress32.sh` 冒烟 PASS | **降级 / 明确化（非已实现真实校验）** |

> 不计入本批闭环：`ed68299`（展示页补启动链路四阶段实拍）属文档/展示素材更新，
> 不是缺陷修复，不在本台账记为 bug 闭环。

### 开机自检口径说明（2026-11-17 核实）

- 自检电池整段包在 `#if defined(HEPU_BOOT_SELFTEST) && HEPU_BOOT_SELFTEST`
  （`kernel/kernel_main_64.c:895`）；`HEPU_BOOT_SELFTEST` 只在
  `kernel/arch/x86_64/Makefile` 的 `ifeq ($(BOOT_SELFTEST),1)` 内定义，默认构建不定义。
  即**编译期开关、默认关闭**；默认构建串口不应出现 PIEPROBE/FBSYN/FBDESC/STATP 等电池输出。
- 易误读点：默认值分散在 Makefile 与源码注释两处；Makefile 已补注释说明开关归属与守卫位置。
- 真正持续过的常驻探针是 SB-08 每 5 帧负载与 shell 四程序 autostart，已由 `0202461` 关闭；
  `kernel_main_64.c` 启动期一次的 BSP 浮点自检保留，不算持续负载。

## 第三批（网络线，基线 `61c53fa`，分支 `fix/rxnet-2026-11-17`，2026-11-18 重出证）

> 本批为网络线 4 个提交的台账登记（`61c53fa` 上重新出证，哈希已替换为 rebase 后版本）。
> 状态分：**已闭环（附验证级别）**、**未关闭（加固/未验证）**。既有网络类开放条目编号未改动。

| 修复项 | 提交 | 代码位置 | 验证方式与证据 | 状态 |
|---|---|---|---|---|
| 32 位 IP/UDP/DHCP 整数字节序 + IP 校验和修正，打通 DHCP 收包 | `b34a5bc` | `kernel/net/ip.c`（total_length/id/src_ip/dest_ip/checksum 发送侧 `htons/htonl`、接收侧 `ntohs/ntohl`，校验和按 RFC1071 大端拼字）；`kernel/net/udp.c`（端口/长度 `htons/ntohs`）；`kernel/net/dhcp.c`（xid/flags/magic_cookie `htonl/htons`/`ntohl`，Discover 复用 `iface->xid`） | 直载 `qemu-system-i386 -kernel build_v250/kernel.elf -nic user,model=e1000`；`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log`：after-dhcp-poll `RDH=0→2`、`rx_cur=2`、两帧 UDP 上送、MAC `52:54:00:12:34:56`、link up；构建 `evidence-rxnet-2026-11-17/build32-rebase-61c53fa.log`、`evidence-rxnet-2026-11-17/build64-rebase-61c53fa.log` 0 error。Offer 字段级解析（op=2、xid 匹配、msg_type=2）见旧档 `evidence-rxnet-2026-11-17/serial/rxnet-dbg2.log`。**根因**：发送侧小端直写 + 校验和按小端 u16 取字，slirp 按大端解析判非法帧丢弃；**不是硬件没收到，也不是 `5f93c2d` 的 BSIZE 常量问题**。**2026-11-18 复测：ICMP echo reply、TCP 路径 FAIL**——阻塞于 ARP 解析（`kernel/net/ip.c:128-133`），证据 `evidence-ledger-2026-11-18/32/net/` | 已闭环（32 位 DHCP 收包路径）；**ICMP/TCP 对外路径 FAIL（2026-11-18 复测）** |
| BUG-58：e1000 RAL/RAH 改对齐 32 位写，补只读 RX 诊断 dump | `ff5d603` | `kernel/drivers/e1000.c`（RAL 0x5400 放 mac[0..3]，RAH 0x5404 低 16 位放 mac[4..5]、AV bit31=1）；`kernel/net/net_selftest.c`（`e1000_diag_dump`） | 构建 `evidence-rxnet-2026-11-17/build32-rebase-61c53fa.log`、`evidence-rxnet-2026-11-17/build64-rebase-61c53fa.log` 0 error；`evidence-rxnet-2026-11-17/serial/rxnet-rebase-61c53fa.log` 串口 MAC 回读 `52:54:00:12:34:56`、link up | 已闭环（编译 + 串口 MAC/link 取证） |
| OPEN-04 子项（误授权）：匹配条件收紧为规范绝对路径整串匹配 | `0e30c70` | `kernel/arch/x86_64/user_process.c`：宏 `INSTALLER_CANON_PATH "/bin/install64.elf"`（`:2544`）；`installer_name_match`（`:2547-2557`）先要求 `path[0]=='/'`，再整串逐字节比、长度必须相等，拒绝裸名/相对路径/前缀同名。改动类型是只收紧匹配条件，不是加白名单配置、也不是编译期排除；无配置项、无默认清单，唯一可信路径是编译期单值宏 | 64 位 `make -C kernel/arch/x86_64` 0 error；静态核对 `tools/make_hybrid_img.sh`、`tools/make_single_img64.sh` 写到 `/bin/install64.elf`、autostart 绝对路径 exec。**没跑过真实安装**：未在双盘 QEMU 跑安装流程，未检查目标盘系统文件是否齐全；主体（安装器拷贝系统文件的真实安装流程）仍开放，详见 OPEN-04 行 | **子项（误授权匹配）已修；主体真实安装流程仍开放，运行时未验证** |
| OPEN-02：UHCI 控制/批量传输与 usb-storage 整扇区读写 | `5083958` / merge `82d46e3` | `kernel/drivers/usb/uhci.h`（TD 状态位高字 `0x00800000`）；`uhci.c`（控制 MaxLength/ActualLength、QH+depth-first、动态 TD、DataToggle、FRNUM 轮询）；`usb_core.c`（配置/接口/端点解析与 interface class 匹配）；`usb_msc.c`（8 扇区分块） | QEMU 6.2 `piix3-usb-uhci` + `usb-storage`：控制枚举 `[UHCI-CTRL-OK]`；MSC INQUIRY/READ CAPACITY；LBA0 读回 `OPEN02-A`；4KB 写回读 `mismatch=-1`（无差异），宿主机 `pattern_match=true`；证据 `docs/status/evidence-open02-2026-11-26/` | **已关闭（QEMU 运行时验证）**；未做满盘/掉电/错误恢复/真机 |
| OPEN-02 边界①：64 位 usb-storage 分段遍历读校验 + 末扇区写读回环（含 BUG-60 修复） | 分支 `test/open02-boundary-2026-11-26` | `kernel/arch/x86_64/usb64.c`（`usb64_msc_sweep_test()` 探针、READ10/WRITE10 长度 BE16 修正）；`kernel/arch/x86_64/Makefile`（`MSC_SWEEP_TEST=1` 编译期开关，默认不编入） | QEMU 6.2 `piix3-usb-uhci` + `usb-storage` 64MB 测试盘：`[MSC-SWEEP] sampled=523 read_err=0 mismatch=0 wmism=0`，末端 LBA `0x1FFFF` 写读回环通过；宿主逐字节 diff + 校验和复算 + 32 随机抽样 PASS；修复前 `read_err=8 first_bad 0x1FFF8`。证据 `docs/status/evidence-open02-boundary-2026-11-26/` | **边界①已验证（步长抽样，非逐扇区全读）**；残余：写中途原子性、STALL/NAK 错误恢复、真机 |
| OPEN-02 边界④：64 位 usb-storage 全盘逐扇区读 + 写完成后掉电 | 待提交（2026-11-27） | `kernel/arch/x86_64/usb64.c`（`usb64_msc_fullread_test()` / `usb_storage_read_sectors_bulk()`）；`kernel/arch/x86_64/Makefile`（`MSC_FULLREAD_TEST=1`，默认不编入） | QEMU 6.2 `piix3-usb-uhci` + `usb-storage` 64MB 盘：16 扇区/条，`blocks=131072 sampled=131072 read_err=0 mismatch=0 checksum_sum=0xFE0001E6 checksum_xor=0x7A`；宿主 64MB 逐字节 `mismatch=0`，`RESULT: PASS`；`MSC-SWEEP=1` 写末扇区后 `kill -9`，宿主 `wmism=0`、`RESULT: PASS`。证据 `docs/status/evidence-open02-fullread-2026-11-27/`、`docs/status/evidence-open02-powerloss-2026-11-27/` | **边界④全盘读已闭环（QEMU 64 位）；掉电仅完成“写完成后”时间点**；写中途/多扇区原子性、STALL/NAK 注入、真实硬件未做 |

> 取证工具与基线报告：`cc10817`（分支 `test/regress-2026-11-17`，基线 `3d0bd23`）落库
> `tools/regress/` 串行构建/全链路/保护模式/加载屏录像/NONBLACK 度量与报告编排，
> 以及 `tools/regress/REPORT.md` 三态基线结果；该提交不含产品代码修复，不记为 bug 闭环。

## BUG-61 32 位 VBE 整帧提交落在旧 VGA 窗口，桌面只显示顶部约 410 行（由 OBS-06 升级而来，2026-11-27 修复）

**现象（实测确认）**：32 位选完后桌面只有顶部约 410 行有内容，下面全黑；
`NONBLACK=786,391/2,073,600`。串口已打印 `[EDESKTOP] res=0x00000780x0x00000438` 和
`[EDESKTOP] first frame via registry`，说明不是桌面没画，而是提交没落对地方。

**根因（已定位）**：`kernel/gfx/gfx_vbe.c` 的 `vbe_detect_from_boot_params()` 把
`vbe_fb_phys` 硬编码成 `0xFD000000`，这是旧 VGA LFB 窗口；QEMU bochs dispi 当前
1920×1080 的真实 LFB 是 BAR0 `0x80000000`（16MB）。整帧 `0x7E9000`（8,294,400 B）
的拷贝确实执行了，但目标落在只有约 3MB 可见的旧窗口，后段被截掉：
`1920×410×4≈3.15MB`，正好对应用户看到的顶部约 410 行。

**修复**：`vbe_fb_phys` 改为取当前 `gfx_fb_addr`（dispi BAR0），仅当该地址不在
LFB 范围（`<0x10000000`）时才回退 `0xFD000000`。同时校正 `vbe_present()` 的注释，
明确“长度正确”与“基址正确”是两件事。提交见 `2ac2708`（`fix/obs06-32bit-frame`）。

**验证（真实 QEMU，2026-11-27）**：
- 32 位 UEFI 链路：`NONBLACK=2,073,600/2,073,600`（100%），连续 4 帧一致；
  `desktop_1.png` 全屏可见顶栏、Settings、时钟、底部 Dock。
- 提交前取证打印 `dst=0x80000000 phys=0x80000000`，3MB/5MB 偏移
  `dst3m==src3m`、`dst5m==src5m`；清理临时打印后最终镜像重新构建并复测通过。
- 64 位 UEFI 回归：锁屏/登录/桌面链路全过，桌面 `NONBLACK=2,073,597/2,073,600`。
- 构建：64 位 `kernel64.bin=1,023,696 B`；32 位 `kernel32.bin=3,864,141 B`。

**证据**：`docs/status/evidence-obs06-2026-11-27/`（修复后桌面截图、串口、
像素统计、修复前后对照；旧证据保留在 `evidence-obs06-2026-11-26/`）。

**历史排除项**（保留备查）：早期怀疑的 `boot_clear`/`splash_show`/HLDY magic
三条均已实测排除；2026-11-26 复核确认 `vbe_present()` 的提交长度已是
`gfx_pitch*gfx_height`，真正未闭环的是目标基址。

---

## OBS-05 32 位桌面非黑占比 —— **已撤销：测量方法/取帧时机问题，现象不复现（2026-11-18 改判）**

**改判结论**：2026-11-17 登记的"32 位桌面只画 38%、下半屏纯黑"在基线 `61c53fa` 上
**不成立**。32 位 multiboot 直启两帧实测 NONBLACK **2,073,598 / 2,073,600（≈100.00%）**，
九宫格 9 格占比≈1.00。旧值 **786,399（37.9%）系首帧未整帧上色的稀疏帧（取帧时机过早），
勿再引用**；本条按"测量方法/取帧时机问题"撤销，不再作为渲染缺陷跟踪。

**2026-11-18 重测（基线 `61c53fa`，回归分支 `test/regress-2026-11-17`：`93c3147` 61c53fa 复跑与九宫格度量、`0f4b9d4` 采帧时序降级）**：

- 32 位直启：`evidence-regress-2026-11-17/frames32-direct/desktop_1.png` = 2,073,598/2,073,600，
  `desktop_2.png` = 2,073,598/2,073,600；九宫格仅右上格 230,398/230,400，其余 8 格 230,400/230,400。
- 64 位桌面/锁屏各 4 帧 strict NONBLACK 最低 2,073,597/2,073,600，九宫格无黑块分区。
- UEFI 链路那 4 帧 `evidence-regress-2026-11-17/frames32/desktop_1..4.png` 是 `linuxhello`
  崩溃后回灌菜单的残留，**不代表桌面**，不计入任何桌面度量；UEFI 链路 32 位桌面记 **UNVERIFIED**。
- **2026-11-18 复核（仍不可取证，依赖 `fix/linuxhello32`）**：本轮在 UEFI 链路重新高频采帧 12 帧
  （`evidence-ledger-2026-11-18/32/frames32-uefi/`，0→17.05s），崩溃前窗口仅见菜单、OBS-06（现 BUG-61）稀疏
  过渡帧与固件重启早期 GOP 文本帧，`f009–f011` 为回灌菜单残留；崩溃前未抓到可度量的真实桌面帧。
  串口 `desk_start` / `first frame via registry` 在场，但可见表面未出现桌面终态。该链路桌面取证
  **依赖 `fix/linuxhello32` 修复**（已分派，本仓不修）；在修复合入前维持不可取证，不以菜单残留凑数。

**旧记录（保留备查，结论已作废）**：2026-11-17 旧档
`evidence-regress-2026-11-17/old-3d0bd23/frames32/desktop_1..4.png` NONBLACK 均为
786,399/2,073,600（≈37.9%），上半深蓝、下半纯黑。该数值来自启动过渡期（选完 32 位
+4.5 s 前后）的稀疏帧，不是桌面终态；过渡画面本身的问题记录在 BUG-61（原 OBS-06）。

### 测量口径（2026-11-18 复核）

1. **截图**：32 直启 `frames32-direct/desktop_1.png`、`desktop_2.png`；64 位
   `frames64/desktop_1..4.png`、`frames64/lock_1..4.png`、`frames64/login_1..4.png`；
   九宫格叠加图在 `evidence-regress-2026-11-17/obs05/`（如
   `32-desktop_desktop_1_grid.png`）。
2. **采集参数**：1920×1080，未缩放、未裁剪。64 位实例
   `qemu-system-x86_64 -m 1024 -smp 2`，挂 256MB raw 镜像 `snapshot=on`、私有 OVMF 副本、
   VNC 5902、USB 键鼠；32 位直启
   `qemu-system-i386 -kernel build_v250/kernel.elf -m 256 -smp 1`，不挂盘、`-no-reboot`。
   抓图走 unix monitor `screendump` 出 PPM 再转 PNG，帧间隔 1.5–2 s，串口等待上限 60–70 s。
3. **分子/分母**：strict 口径 RGB 三通道全 0 才判黑（`!= (0,0,0)`），不排除背景色、不裁剪；
   near 参考口径任一通道 ≥16；分母整帧 2,073,600，九宫格每格 640×360 = 230,400。
4. **九宫格**：32 直启 9 格≈1.00（TR 230,398），64 位锁屏/桌面各格≥1.00、无黑块分区；
   红框网格与占比画在副本上，原图不回写。
5. **复核结论**：`61c53fa` 上 32 位桌面 2,073,598≈100.00%，与旧 38% 不一致，差异来自
   取帧时机，非分区回退。

### 32 位锁屏 / 登录路径现状限制（2026-11-18 复核）

> **2026-11-30 M8 更新**：本节是 11-18 的历史状态，已被 `c57be4f` 取代。32 位现已按 `/account.conf` 决定是否锁屏并做真实 SHA-256 校验，证据见 `docs/status/auth32-2026-11-30/`。以下保留原文用于追溯。

**锁屏（N/A，设计现状，非证据缺失）**：

- 32 位在设计上兜底关闭锁屏。`kernel/arch/x86_64/hpdesk.c:4634-4637` 为 `#else`（32 位）分支，
  `lock_cfg_disabled()` 直接 `return 1`（`:4636`）；调用点 `:7652-7657`，禁用时 `g_locked=0`，
  `[Hepu Desktop] booting to lock screen` 仅在 `:7656` else 分支打印。本轮三份 32 位串口
  （直启 KUnit、保护模式网络、UEFI 链路）均无 `booting to lock` 标记。
- 这是产品现状限制，不是 32 位锁屏已通过；三态记 **N/A**，不再记 UNVERIFIED。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/ser32.txt`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/ser.log`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/frames32-uefi/ser.log`。

**登录/认证路径（不可取证：无调用方）**：

- 全仓 grep 核实：`login_show`（`kernel/arch/x86/login.c:47`，声明 `kernel/include/login.h:34`）
  无外部调用方；`login_authenticate`（`login.c:85`）仅被内部状态机 `login.c:305` 调用，
  `login_unlock_screen`（`login.c:164`）仅被 `login.c:319` 调用，`mu_private_unlock`
  （`kernel/arch/x86/multi_user.c:232`）零调用方。内核 shell 分发 `kernel/sched/shell_execute.c:102-160`、
  用户态 shell `user/shell.c:219-245` 均无 login/unlock 命令，autostart 无登录应用。
- 三处显式未实现桩路径不可达，本轮串口无 `[LOGIN] WARNING` / `[MULTI_USER] WARNING`；
  要复现该路径需先在 32 位侧接上拉起登录页的入口（命令或 autostart 应用）。
- 证据：同上三份串口；代码位置见上一条各文件行号。

## 回归线实测登记（基线 `61c53fa`，分支 `test/regress-2026-11-17`：`576c6c1` → `93c3147` → `0f4b9d4`）

> 本节登记 2026-11-18 复跑回归线的四条实测；三态口径 PASS / FAIL / UNVERIFIED，
> 证据目录 `evidence-regress-2026-11-17/`。

### OBS-07 32 位 `linuxhello` 用户态崩溃（2026-11-18 定位并修复；原 FAIL 既有不稳定项）

**现象**：直启与 UEFI 两条路径都在 `[AUTO] linuxhello start` 后退出/重启回灌菜单：直启
`-no-reboot` 下 QEMU 退出（`frames32-direct/state.txt` `CRASHED=1`）；UEFI 路径重启回灌
引导菜单。
**定性**：既有不稳定项；未做隔离编译验证，**不判为本次合并回归**。对照上一基线 `a787a01`，
同位置 `linuxhello` 故障被回收（rc=3 继续跑后续应用），本轮 escalate 为重启；`53e53cb`
仅修 32 位文案空串兜底、`61c53fa` 仅统一顶栏 bar_height，未改动 32 位内核执行路径。
**证据**：`evidence-regress-2026-11-17/frames32-direct/ser.log`、
`frames32/ser.log`、`frames32-direct/state.txt`。

#### 2026-11-18 定位结论（结论 A：定位并修好）

**坏在哪一步**：自检序列 `cmd_run_auto("linuxhello")` → `binfmt_exec` 按格式表
`formats[]` 分发到对应 ELF/PE/Mach-O 加载器之前，格式表已被踩坏；分发时跳到野指针，
进入 `#PF/#GP` 异常风暴，看门狗复位/低电量挂起退出，`cmd_run_auto` 永远等不到
`linuxhello done`，后续 `linuxc/linuxbrk/linuxcrt/winhello/winargs/macho_demo` 全部不再执行。
**不是**用户态异常，**不是**调度/退出卡住，**不是**串口被遮挡：改后干净构建里
`linuxhello` 能进用户态并打印 `Hello from Linux ELF on HEPU!`。

**什么异常/为什么（根因）**：`kernel/fs/transcomp.c` `transcomp_selftest()` 的 test7 在
**内核栈上**声明 `transcomp_mgr_t stats;` 并 `transcomp_get_stats(&stats)`。该结构含
`block_map[4096]`，每项 16 B，共 65 536 B，再加 7 个计数字段 ≈ 65 564 B（`transcomp.h`）；
而 32 位 `KERNEL_STACK_SIZE=16384`（`constants.h:85`）。64 KB 栈帧在 16 KB 主线栈上向下
越界，踩踏相邻 BSS，正好覆盖 binfmt 格式探测/加载指针表 `formats[]`。
探针（影子副本 + 完整性检查）二分结果：`binfmt_init` 结束时表完好（3 条：ELF32 id=1、
PE32 id=2、MACHO id=3，probe/load 均为合法 `.text` 地址）；`after-kmalloc-test` 仍完好；
到 `transcomp_selftest()` 之后 `fmt_count=2`、id/probe/load 全成垃圾。加载器随后按垃圾
指针分发 → 野跳转。

**旁证排除**：`fork-test rc=-2`（`HEPU_E_NOENT`）是 initrd 内无此文件的预期返回，
不创建进程槽、不污染后续 exec，不是污染源；跳过 `transcomp_selftest()` 的隔离实验中
格式表损坏窗口仍锁定在 transcomp 自测。

**最小修复**：删掉 test7 的 64 KB 栈上局部 `stats`。自测只需要两个标量计数，改为直接读
静态管理器字段 `tc_mgr.compress_count` 与 `transcomp_get_ratio()`；公共 API
`transcomp_get_stats()` 原样保留未删。修复后 `transcomp_selftest` 帧最大
`sub $0x24,%esp`（objdump 实量），在 16 KB 栈内。

**修复后实跑验证**（干净构建，临时探针已全部移除）：transcomp 自测 7/7 PASS；
`linuxhello` 创建进程 pid=3、entry=0x08049000、进入用户态打印
`Hello from Linux ELF on HEPU!`，`[UPROC] exec path=linuxhello rc=3`（3 为子进程 pid，
非错误码），`[AUTO] linuxhello done`；序列继续：`linuxc` pid=4、`linuxbrk` pid=5、
`linuxcrt` pid=6、`noent` rc=-2、`winhello.exe` pid=7、`winargs.exe` pid=8、
`macho_demo` 打印 `macho: hello from HEPU!`。
五条冒烟判据：`serial=1 initrd=1 net=1 desk=1 fault=0 bound=1`（见
`evidence-linuxhello32/smoke-results.txt`，判定脚本 `evidence-linuxhello32/smoke_check.sh`，
未执行 `tools/regress32.sh`）。

**证据路径**：`evidence-linuxhello32/before-baseline.log`（改前：`linuxhello start` 后
`[PM] low battery, auto suspend pending`，无 `done`）、`after-fix.log`（改后：`done` 出现
且序列续跑）、`excerpt-before.txt`、`excerpt-after.txt`、`investigation-trace-dbg12.log`
（探针期完整性检查全部 `ok count=0x00000003`，`elf_load enter` 进入）。

**遗留观察（非 OBS-07 残留缺陷）**：插桩构建（dbg14–16）曾在加载器绑定标准流时
`vfs_find("/dev/console")` 遍历 VFS 链表尾部命中野指针触发 `#PF`（vec=0xE、err=0）；
剥离探针后的干净构建未复现，判定为插桩导致内存布局偏移下的次生现象。若在干净树再次出现，
下一步：在 desktop/app init 各阶段打点转储 root 子链表与 slab 块头，定位写入者。
`winargs.exe` 运行期有一条 `[CRASHLOG]` 记录但仍返回 pid 并 `done`，属既有应用级行为。

**探针处置**：所有临时 `[DBG32]` 打点（cmd_run_auto 入口/出口、exec 返回码、加载器分发、
syscall、异常向量、`formats[]` 影子完整性、VFS 链表遍历转储）在收尾时已从源码删除；
提交内只保留 `kernel/fs/transcomp.c` 的栈局部修复。

### OBS-08 32 位镜像布局位移敏感（2026-11-30 已升级为 BUG-62；根因已定位，main 已修复）

**2026-11-30 根因收口（取代下方“写入源未定性”）**：写入者是 **QEMU e1000 的接收 DMA**。旧 buddy 与 pmm 双套页账把 e1000 已占的 RX 页误发给 DMA 自检，`buddy_free_pages()` 又把 e1000 仍在使用的页在 pmm 位图里清空；slab 随后拿到同一页做 128B slab 页 + `vfs_root` 所在页，e1000 描述符仍指向它，收到的以太网帧直接覆盖 slab 页头，`objects` 变成 `0x11400000`，`kmalloc(0x70)` 返回野指针，最终表现为 `0x11400000`/`0x82630000` 与 VFS 链污染。修复是 `6759106` 的 buddy 单后端；main 32 位 QEMU 256MB 已复验 `linuxhello done`、桌面首帧正常、无上述 `[PF]`。完整证据链与失败/修复串口见 `docs/status/obs08-dma-2026-11-30/`，台账条目见 BUG-62。以下保留 2026-11-18/19 的历史取证记录，其中“写入源未指名”的结论已被本节取代。

**现象（两类，均随镜像 text/data 体积变化出现或消失）**

1. `fix/vfs-contract` 分支（text +1712 B / data +96 B，bss 整体后移一页）：
   `integration/subsystem memory`、`performance/perf memory usage` 两项 KUNIT 断言
   `heap_total > 0` 失败（运行时 `heap_total == 0`），干净基线 `391e1db` 同环境通过。
   探针显示 `kheap_init` 时 `0x03000000` 正常，损坏发生在 `pae_init()` 内部；第 4 个
   4K 对齐页表分配回落 `kf_pool` 兜底池，池内写波及紧邻的 kheap 静态变量
   （`heap_total` 位于池起点前 0x1C 字节）。
2. 同一 VFS 分支并入"391e1db + OBS-07 修复 + crash_ctx + diag"后：自检停在
   `[AUTO] linuxhello start`，`process_create` 分配 64 KB 后踩野地址 `0x82630000`：
   `[PF] MMIO trap addr=0x0x82630000 -> poison page` → `[WATCHDOG] kernel heartbeat
   timeout, resetting...` → 复位，永不出现 `[AUTO] linuxhello done`。
   把 VFS 分支从同一集成树移除后，同位置恢复正常（`Hello from Linux ELF on HEPU!` 后
   `done`，`ALL DONE`，冒烟 `fault=0`）。

**定性**：野指针写入源尚未定位；触发条件是**镜像布局位移**这一事实已由两组对照实验确证
（含 VFS 自身的 KUNIT 对照）。倾向既有 32 位 kheap 首链 / PAE 对齐分配 / `kf_pool` 兜底
路径的脆弱性，被布局位移暴露。与 OBS-07 属同族（OBS-07 已定性为 64 KB 栈帧踩穿 16 KB
内核栈、覆盖邻接 bss 的 `formats[]`），但本条不是栈越界，写入者仍未知。

**处置（2026-11-30 更新）**：`fix/vfs-contract` 已合并到 `main`（合并提交 `9ce1d6b`，后续 `28c4f09` / `8eeeccb`）。当时“暂不合并”的依据是“写入者未知 / 布局敏感”，该依据已被 BUG-62 的 e1000 DMA 根因取代；合并后 `tools/gate.sh` → `GATE: PASS`，证据 `docs/status/vfs-contract-2026-11-30/`。原处置保留为历史：分支保留、契约/门禁/只读设备已在其基线验收通过，集成交付只带 diag / OBS-07 修复 / crash_ctx 三条。

**证据**：`evidence-integration/run-default-full.log`（去 VFS 后正常）、
`evidence-integration/run-diag-hoisted.log`；`fix/vfs-contract` 分支的
`docs/design/VFS_CONTRACT_LANDING.md` §9.1（KUNIT 对照与探针窗口）。

**2026-11-19 取证进展（追加；写入源仍未指名，但性质已改写）**

- **二分窗口**：给 `vfs_add_child` 加指针合法性校验 + 在 `init_sequence` 逐阶段打 root
  快照（临时插桩，跑完已 `git checkout` 回退）。在复现布局下得到：
  `vfs_init`/`devfs`/`ipc`/`net`/`touch`/`smp`/`dynld` 全 ✔；HW driver / fs / net proto /
  security / services / app framework 阶段入口全 ✔；APPS 阶段内 21 个 init
  （appframework → id_randomizer，含 hug 全家与 compat/container）全 ✔；
  **`after-init_sequence` 变 ✘**（`name='' children=0x82630000 type=0`）。
  **换轻量插桩后布局变化（root 0x0913B0B8 → 0x0913C0B8），`elastic_desktop_init`
  与 `gfx_fb_stats` 之后 root 仍完好** —— 即"写坏者 = elastic_desktop_init"这一结论
  **已被自己推翻**，不能作为结论使用。
- **性质改写：不是"VFS 建树写坏内存"，而是"垃圾指针被当成结构指针访问"**。同一次启动
  poison page 机制记录了全部越界访问：
  `0x11400000`、`0xBBBBB000`、`0xCCCCC000`、`0x82630000`。
  其中 `0xBBBB*/0xCCCC*` 是典型的未初始化内存填充模式，`0x11400000` 正是 `ADD-BAD`
  里那个 child 地址。`kernel/mm/paging.c:345-372` 的注释已记过同族问题：
  *"32 位 e1000 把 BAR 物理址当指针，写 MMIO 却踩坏内核堆 …… 布局敏感的启动失败"*。
  因此本条与那条同族：**某处把一块未初始化/被覆盖的内存当成了结构指针**；
  `0x82630000` 超出物理内存上限，被 poison page 兜住 → 表现为"偶发不崩"，
  换布局后该值落进真实内存才踩坏 vnode。
- **数据断点路线在此环境不可用**：按设计给 root 的 name 槽下 4 字节写断点
  （`DR0=root, DR7=0x000D0001`），整个启动**零 `[DBG-HIT]`**，且武装后出现
  `[WATCHDOG] kernel heartbeat timeout`。QEMU 纯 TCG 对 i386 数据断点支持不可靠，
  该路线在本环境不可继续。
- **另修一个取证流程漏洞**：`grep -E " error"` 会漏掉 GCC 的 `Error:`（大写），
  曾导致"编译失败却拿旧镜像跑测试"。构建校验统一改为 `grep -Ei "error"`。
- **当前状态**：已由 poison page 兜底（不崩内核、不污染真实内存）；**写入者仍未指名**。
  证据留档 `evidence-obs08-2026-11-18/`（`ser32-ckpt-bisect.log`、`bisect-chain.txt`、
  `ser32-dr-watch.log`、`dr-watch-result.txt`）。

**下一步（收敛版）**：不再赌布局二分。优先做**结构自证**（`vfs_node` 尾部余量放
magic/checksum，进入 VFS 前校验，坏即当场报错）与**不再把未初始化内存当指针**的入口
校验（`vfs_find` 遍历前校验 name/type）。定位到写入者后再评估 VFS 分支合并。

**2026-11-19 止损落地（提交 `6d3404e`）**：按上面的收敛版做了第一道闸 ——
`vfs_node_sane()`：地址落在内核可直接使用的区间、4 字节对齐、`name` 在
`VFS_MAX_NAME` 内必须有 NUL 收尾；`vfs_add_child` 与 `vfs_find` 遍历前都过这道闸，
非法则跳过并限流打印 `[VFS] insane node pointer skipped (OBS-08 guard)`。

**实测拦截证据**（`tools/regress32.sh` 串口原文）：

```
[PF] MMIO trap addr=0x0x11400000 -> poison page (no real mem touched)
[VFS] insane node pointer skipped (OBS-08 guard)
```

即真实启动中确实挡住了一次野指针，系统随后正常跑完（`fault=0 lines=896` PASS）。
**性质说明：这是止损，不是定位** —— 写入者仍未指名；后续要么补 magic/checksum
把"坏在哪一步"变成可读的报错，要么继续追写入者。

**2026-11-19 magic 自证（提交见下）**：地址闸只能抓野指针；地址合法但内容被覆盖的
节点会漏过。`struct vfs_node` 首位加 `uint32_t magic`（`0x564E4F44` 'VNOD'）：
`vfs_create_node` 创建时盖章、`vfs_add_child` 进树时兜底盖章、`vfs_find` 遍历前用
`vfs_node_verify()` 双重校验（地址 sane + magic），不匹配时打印
`[VFS] node magic mismatch (OBS-08, node overwritten)`。

**实测**（人为把 magic 写成 `0xDEADBEEF` 后跑 regress32，插桩已回退）：

```
[VFS] node magic mismatch (OBS-08, node overwritten)
serial=1 initrd=1 net=1 desk=1 fault=0 bound=1 lines=870  PASS
```

两点结论：① 校验真的会报（不是死代码）；② 报的时候系统不崩，`find` 失败只影响
查找、不影响跑完。正常回归（无插桩）`lines=869 fault=0` PASS。
**仍未做到的**：报的是"某个节点被覆盖"，还报不出"谁写的" —— 要指名写入者仍需
写监视点或堆审计（TCG 下数据断点已确认不可用）。

### 32 位 kheap 主链审计与 `kf_pool` 移除（2026-11-30）

- 新增 `kheap_audit()`，在 32 位 `hpdesk_init()` 结束后校验节点地址、`magic`、
  `size` 边界和 `prev` 链。1GB 内存：64MB 堆、12 节点（11 used + 1 free）、
  `maxfree≈61.4MB`、`lastend=heap_end`、`bad=0`；256MB 无盘：48MB 堆、
  11 节点（10 used + 1 free）、`maxfree≈42.8MB`、同样 `bad=0`。
- 历史“只维护 9 个节点、`maxfree=0`、链尾停在 `heap_start+103KB`”在两种内存档、
  带盘/无盘、锁屏 + Settings + 终端 + IME 全链路中均未复现。当前不再记作主链损坏。
- 移除 24MB `kf_pool` 静态 bump 兜底与 `kmalloc` 回退；`kheap_init`/`split_block`
  显式清零 `reserved`，避免 `kfree` 对齐启发式误读旧内存。移除后全量 PS/2、32 位
  认证、256MB 无盘冒烟均 PASS，串口无 `KHEAP-OOM`。
- 与 OBS-08 的关系：`kf_pool` 紧邻 kheap 全局变量的布局风险已消除，但 OBS-08
  的野指针写入源仍未定位，`vfs_node` magic/地址闸仍是止损。证据
  `docs/status/kheap32-2026-11-30/`。

### 64 位空 Enter 拒登（预期行为，非回归）

- `/account.conf` 已配置账户时，空口令两次被拒：串口 `[LOCK] login: auth failed`（两次），
  画面红条 "Wrong password"；输入夹具口令后 `login -> desktop (auth ok)`、解锁进桌面。
  这是 `hpdesk.c` `hs_login_submit()` 三分支的预期行为，非回归。
- **口令口径**：当前 64 位认证走 auth64（`/account.conf`，hash 由 OOBE 首设），仓库不内置
  可登录的默认口令；`hepu123` 仅是本回归夹具口令，**非内置默认口令**。
- 证据：`evidence-regress-2026-11-17/frames64/ser.log`、`frames64/login_reject_1.png`、
  `frames64/login_1..4.png`、`frames64/desktop_1..4.png`。

### 主机端 ASan/UBSan：已修复（8 过 0 败，2026-11-18 复核；原为 7 过 1 败）

- 改动前：通过 7 / 失败 1；唯一失败项 `elf`，链接报
  `undefined reference to compat_gate_detect_elf`，主机测试链接清单只编 `elf64.c`、漏编
  `compat_gate.c`（定义 `compat_gate_detect_elf`）；属测试脚手架链接清单未随源码重构同步，
  非内核运行时缺陷。
- **修复（2026-11-18，最小改动，未重构）**：
  - `tools/host-tests/run_host_tests.sh:64`：elf `run_one` 链接清单补 `$ARCH/compat_gate.c`；
  - `tools/host-tests/elf_test.c:9-10`：补进程表访问器桩
    `int user_process_current_env_type(void){ return 0; }`（ENV_NATIVE=0）；主机测试无进程表，
    不把 `user_process.c` 编入（实测会级联 pmm/vmm/ext2/domain/uproc 一大批未定义符号）。
- **实测结果**：全套主机测试 `=== 结果: 通过 8 / 失败 0 ===`，elf `ALL ELF TESTS PASSED`。
- 证据：`evidence-ledger-2026-11-18/64/host-tests/host-tests.log`；改动前旧日志
  `evidence-regress-2026-11-17/tests/host-tests.log`。

### 32 位 KUnit：4 套件 / 6 用例失败（既有基线项，非本轮新增）

- 失败套件：`syscall deep`（1 用例）、`user scenario`（3 用例）、`integration`（1 用例）、
  `security E2E`（1 用例），共 4 套件 6 用例。
- **2026-11-18 实跑复核**：直启 `kernel.elf` 跑 32 位 KUnit，`[KTEST] RESULT: FAIL`，4 套件 6 用例；
  与 `old-a787a01/tests/baseline/a787a01-kunit32.txt`、`tests/baseline/61c53fa-kunit32.txt`
  两份基线逐条一致（same_as_baseline），`new_fails` 空、`fixed_fails` 空；属既有基线项，非新增回归。
- **根因定位**：5 例时间/中断类——KUnit 在 `kernel/arch/x86/kernel.c:638-651` 早于 `sti`
  （`kernel/sched/shell.c:180`）运行，PIT tick 仅 IRQ0 自增（`kernel/arch/x86/pit.c:48-50`）、IF=0，
  `sys_time`/`pit_get_ticks` 返回 0；断言点 `kunit_syscall_deep.c:68`、`kunit_user_scenario.c:17/:27/:140`、
  `kunit_integration.c:149`。1 例超大分配——`kunit_security_e2e.c:29-30` `kmalloc(0xFFFFFFFF)` 期望 NULL；
  `kernel/mm/kheap.c:260` 仅拒收 size==0，`:261` ALIGN 回绕，`kf_pool_alloc`（`kheap.c:48-55`）
  `need=HEADER_SIZE+size` 32 位回绕后按小块落池，返回非 NULL。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/kunit32-ledger.txt`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/ser32.txt`；
  旧档 `evidence-regress-2026-11-17/tests/ser32.txt`、`tests/baseline/61c53fa-kunit32.txt`、`tests/results.json`。


## 实测结论（2026-11-18，QEMU 内已实测）

| 项 | 代码位置 | 实测结论 |
|---|---|---|
| 顶栏电源按钮弹出菜单（注销/重启/关机） | `hpdesk.c` g_power_menu_open + hs_top_bar_render / hpdesk_mouse_down | **PASS**。发现并修复顶栏层裁剪 bug（提交 `dbf9b4a`）：菜单打开时条件化扩高 TOP_BAR 层包围盒（常态几何不变）。修复后 `Log out / Reboot / Shut down` 三项全部可见，点菜单外空白区菜单收起；全程未点注销/重启/关机。证据 `evidence-desktop-gui-2026-11-18/shots/10-power-menu-open-fixed.jpg`、`11-power-menu-closed.jpg`（旧版只露 Log out 的裁剪证据 `08-power-menu-open.jpg`）。 |
| 屏保（Off/1/5/10 分钟，黑屏 + 任意键唤醒） | `hpdesk.c` g_screensaver_min / hpdesk_render / hpdesk_handle_key | **PASS**。取值按 `Off → 1 min → 5 min → 10 min → Off` 完整循环，逐步截图 `shots/03…07`。可选加强项（设 1 min 静置 ~70s 黑屏、按键唤醒）本轮未跑；结束时屏保已回 Off。 |
| 设置 → Accounts 页（用户名/角色/改密码） | `hpdesk.c` page 5 + auth64_user_name | **PASS**。页面渲染 `User: hepu`、`Role: (none)`（全新镜像无持久化账户，属真实口径，非渲染缺陷）、`Change password` 按钮；点击进入改密输入模式，键入 `abcdef` 后输入框出现 6 个掩码圆点。证据 `shots/02-accounts-page.jpg`、`12-accounts-input-mode.jpg`、`13-accounts-password-echo.jpg`、`serial/accounts-mode.txt`。≥6 字符建账户提交路径与 `<6 字符` 提示分支本轮未覆盖。 |
| TLS ClientHello 探针（`tls12` 命令） | `kernel/net/tls.c` tls12_probe | **PASS（ServerHello 解析级，非完整握手）**。TCP 建连 → ClientHello 101 字节 → 收 512 字节 → `ServerHello parsed OK`；宿主侧 `ss` 记录 qemu ↔ openssl s_server ESTABLISHED。本轮修复两处：① TCP_ESTABLISHED 状态码误写 1（实为 LISTEN）改为 4；② SNI 扩展数据长度多算 1 字节导致 OpenSSL `bad extension`。证据 `shots/14-tls12-serverhello-ok.jpg`、`serial/tls12-probe.txt`、`serial/tls12-server-established.txt`、`tlsserver.log`。Certificate 校验与 Finished 等完整握手步骤未走。 |

> 以上四项为 2026-11-18 在单独 QEMU（TCG，guest 10.0.2.15）内实测取得，逐项判据、阶段拆解与遗留项见 `evidence-desktop-gui-2026-11-18/REPORT.md`。


## 台账遗留项清理（2026-11-18）—— 32 位项

> 工作树 `wt-ledger32-2026-11-18`（分支 `test/ledger-32-2026-11-18`，基于 main HEAD `391e1db`）；
> 证据根 `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/`。
> 每条：原文摘要 → 本次结论 → 证据绝对路径 → 代码位置。未改产品源码；未 push。

### L1. 32-锁屏 —— N/A（现状限制，非未取证）

> **2026-11-30 M8 更新**：以下为 2026-11-18 历史结论，已被 `c57be4f` 取代；32 位当前已有可验证的锁屏/登录闭环，证据 `docs/status/auth32-2026-11-30/`。

- **原文摘要**：REPORT 三态表原记 UNVERIFIED；旧档记「32 位兜底关闭锁屏，串口无 `booting to lock` 标记」。
- **本次结论**：设计上 32 位兜底关闭锁屏。`lock_cfg_disabled()` 32 位分支恒返回 1；调用点禁用时
  `g_locked=0`，`booting to lock screen` 标记只在 64 位（else）分支打印。本轮三份 32 位串口均无该标记。
  属产品现状限制，三态改 **N/A**，不是证据缺失。
- **证据**：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/ser32.txt`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/ser.log`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/frames32-uefi/ser.log`。
- **代码位置**：`kernel/arch/x86_64/hpdesk.c:4619-4637`（32 位兜底 `:4634-4637`，`:4636` 返回 1）、
  `:7652-7657`（置锁/打印分支）。

### L2. 32-登录/认证路径 —— 不可取证：无调用方

- **原文摘要**：三处显式未实现桩（`login_authenticate` / `login_unlock_screen` / `mu_private_unlock`）
  未触发，串口无 LOGIN WARNING；旧档记 UNVERIFIED。
- **本次结论**：`login_show` 全仓无外部调用方；两桩仅被登录状态机内部调用，`mu_private_unlock` 零调用方；
  内核 shell 与用户态 shell 命令表均无 login/unlock 命令，autostart 无登录应用。路径不可达，
  判 **不可取证：无调用方**；不存在不改产品行为的低成本入口（无命令可拉起登录页），故未实跑注入。
- **证据**：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/ser32.txt`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/ser.log`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/frames32-uefi/ser.log`。
- **代码位置**：`kernel/arch/x86/login.c:47`（`login_show`）、`:85`（`login_authenticate`）、
  `:164`（`login_unlock_screen`）、`:305`/`:319`（内部调用点）；`kernel/include/login.h:34`；
  `kernel/arch/x86/multi_user.c:232`（`mu_private_unlock`）；`kernel/sched/shell_execute.c:102-160`；
  `user/shell.c:219-245`。

### L3. 32-UEFI 链路桌面帧 —— 不可取证（依赖 `fix/linuxhello32`）

- **原文摘要**：旧 4 帧为 linuxhello 崩溃后回灌菜单残留，UEFI 链路 32 位桌面记 UNVERIFIED。
- **本次结论**：本轮 UEFI 链路 12 帧采帧（0→17.05s；TCG 全帧 dump 阻塞，实测间隔约 1.6–2.1s），
  崩溃前窗口仅见菜单、OBS-06（现 BUG-61）稀疏过渡帧（strict≈786,385–786,387）与重启早期 GOP 文本帧；
  `f009–f011` 为回灌菜单残留（中心色 `(232,234,236)`）。崩溃前未抓到可度量的真实桌面帧，
  **不以菜单残留凑数**；该链路桌面取证依赖 `fix/linuxhello32` 修复（已分派，本仓不修）。
- **证据**：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/frames32-uefi/measure.csv`、
  `frames.csv`、`ser.log`、`state.txt`、`f000.png`–`f011.png`；脚本
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/run_uefi_frames_v2.sh`、
  度量 `analyze_uefi_frames.py`。
- **代码位置**：桌面启动链 `kernel/arch/x86_64/hpdesk.c`；崩溃项 OBS-07 `linuxhello`（修复分支
  `fix/linuxhello32`，不在本仓）。

### L4. 32 位 KUnit 4 套件 / 6 用例失败 —— FAIL（既有基线项，非新增回归）

- **原文摘要**：4 套件 6 用例失败，与 a787a01 快照逐条一致。
- **本次结论**：实跑 `[KTEST] RESULT: FAIL`，4 套件 6 用例；与 a787a01、61c53fa 两份基线逐条一致
  （same_as_baseline），**既有基线项，非新增回归**。根因：5 例时间/中断类（KUnit 早于 `sti` 运行，
  PIT tick 未累加、IF=0）；1 例超大分配未拒收（大小校验缺失 + 32 位回绕落池）。
- **证据**：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/kunit32-ledger.txt`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/tests/ser32.txt`；
  脚本 `run_kunit32.sh`。
- **代码位置**：断言 `kernel/kunit/kunit_syscall_deep.c:68`、`kunit_user_scenario.c:17/:27/:140`、
  `kunit_integration.c:149`、`kunit_security_e2e.c:29-30`；机制 `kernel/arch/x86/kernel.c:638-651`、
  `kernel/sched/shell.c:180`、`kernel/arch/x86/pit.c:48-50`、`kernel/arch/x86/sys_time.c:39-47`、
  `kernel/mm/kheap.c:260-261`、`kheap.c:48-55`。

### L5. 32 位 ICMP echo reply 与 TCP 路径 —— FAIL（阻塞于 ARP，部分根因未定位）

- **原文摘要**：578-582、635 两处标「ICMP echo reply 与 TCP 路径本轮未复测」；不得以冒烟 `net=1` / DHCP 冒充已通。
- **本次结论**：命令行入口存在（`ping`、`tcp connect/...`、`net_selftest`），保护模式 +
  `qemu-system-i386 -nic user,model=e1000` 实跑，宿主 listener `127.0.0.1:18080`。交互 DHCP 完成后
  `ping 10.0.2.2` 4 次 ARP miss、无 Echo Reply；`tcp connect 10 0 2 2 18080` SYN_SENT 后 ARP miss、
  无 established；宿主 listener 0 连接。**FAIL**：ICMP echo reply 未通、TCP 对外连接未建立。
  阻塞点 ARP 解析（miss 即 `return -1`，帧未出 guest；ARP 请求 `sender_ip=0`）。
  另有一条现场线索：交互 DHCP 已打印 `DHCP configuration complete`，但紧接着 `ifconfig` 输出 `DOWN`
  （接口标志位未置 up），与 ARP 无应答同时出现，未证实二者因果，按待查线索记录
  （串口 `.../32/net/ser.log:1575-1593`）。
  ARP 应答未进缓存的根因未完全定位（缺 guest 侧 ARP 抓包 / slirp 报文计数；DHCP 分配 IP 仅打 VGA 未镜像串口）。
- **证据**：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/ser.log`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/host-listener.log`、
  `/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/32/net/evidence-summary.md`；
  脚本 `run_net32.sh`。
- **代码位置**：`kernel/net/ip.c:107-133`（发送/ARP miss 分支）、`kernel/net/arp.c:28-62`（`:52` sender_ip=0）、
  `kernel/net/icmp.c:51-80`（自检组包不上线）、`:112-163`（`ping_once`）、`kernel/net/tcp.c:185-230`
  （connect/握手）、`kernel/net/ip.c:209-252`（协议/以太网类型分发）；命令入口
  `kernel/sched/shell.c:375-410`、`kernel/sched/shell_cmd_adv.c:283`、`kernel/sched/shell_execute.c:152-160,465-466`。


## 台账遗留项清理（2026-11-18）—— 64 位与主机侧

复核基线 HEAD `391e1db`；新证据根
`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/`。
每条：原文摘要 → 结论 → 证据绝对路径 → 代码位置。

### A. 64-加载屏静态帧 / 64-加载阶段帧覆盖（原 REPORT.md L16/L17，UNVERIFIED）
- 原文摘要：首轮 4 帧晚于 splash；Loading 64-bit kernel image / Verifying kernel image /
  Preheating kernel pages 三阶段亚秒闪过，未采到独立静态帧。
- 结论：**PASS**。120 ms 高频 screendump 轮询 81 帧，font8x16 点阵匹配（score≥0.50）+ 目视复核：
  Loading `p0051-0054`、Verifying `p0055-0058`、Preheating `p0059-0068`、handoff `p0069-0078`。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/loading/evidence_summary.md`、
  `frames/p0051.png`、`frames/p0055.png`、`frames/p0059.png`、`frames/p0069.png`、`ser.log`。
- 代码位置：`tools/hepboot/uefi/hepboot_uefi.c:1709/1740/1757/1771`；字体 `tools/hepboot/uefi/hepboot_gop.c`。

### B. 64-鼠标解锁路径（原 REPORT.md L22，UNVERIFIED）
- 原文摘要：只测了键盘，锁屏点击→登录页→点 Unlock→桌面未单独取证，未记录坐标/点击事件。
- 结论：**PASS**。QMP `input-send-event` 绝对鼠标两段点击；按钮从登录帧色带实测中心 (959,611)；
  串口 `lock -> login (click)`、`login -> desktop (auth ok)`、`login -> desktop (button click)` 三条在场；
  锁屏/登录页/桌面三帧像素统计区分明确。口令 `hepu123` 走键盘夹具，鼠标只负责点击。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/mouse/mouse_lock.png`、
  `mouse_login.png`、`mouse_desktop.png`、`ser.log`、`mouse_report.txt`、`mouse_unlock.py`。
- 代码位置：`kernel/arch/x86_64/hpdesk.c:5777`、`:5891-5896`；`kernel/arch/x86_64/usb64.c:1456-1457`。

### C. 64 位 KUnit（原 REPORT.md L32，UNVERIFIED）
- 原文摘要：64 位保护 shell 执行 `ktest` 返回 `Command not found: ktest`，未取得 64 位 KUnit 结果。
- 结论：**不可取证**。64 位根本没有 KUnit 运行入口：Makefile 源清单不含 `kernel/kunit/` 与 `kernel/sched/`，
  `shell64.c` 命令表无 `ktest`；`ktest` 仅是 32 位命令。缺编译入口与命令分发，不是"跑过未验到"。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/kunit/kunit_audit.md`；
  旧串口 `/home/user/Doubao/chats/38452875115179010/evidence-regress-2026-11-17/protect64/ser.log`。
- 代码位置：`kernel/kunit/`；`kernel/arch/x86_64/Makefile`；`kernel/arch/x86_64/shell64.c`；
  32 位接线 `kernel/sched/shell_cmd_system.c:75-80`、`kernel/sched/shell_execute.c:115`、
  `kernel/arch/x86/kernel.c:638-651`。

### D. 安全启动验证桩（原 REPORT.md L33，UNVERIFIED）
- 原文摘要：三处桩改返回 -2 后，本次非严格模式启动未触发 verify 调用，串口未见 NOT implemented 警告。
- 结论：**不可取证（无调用方）**。三 verify 桩全仓零调用方，启动链路不进入该路径；唯一外部引用是
  `secure_boot_init()`。另附主机级单元调用 harness（**非启动链路实测**）：signature/hash 返回 -2、
  严格模式 stage 返回 -2，harness PASS。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/secboot/secboot_audit.md`、
  `harness.c`、`harness.log`。
- 代码位置：`kernel/arch/x86/secure_boot.c`；`kernel/include/secure_boot.h`；
  `kernel/arch/x86/init_sequence.c:101,370`。

### E. OPEN-04 真实安装（本行 L57）—— 证据审计
- 原文摘要：2026-11-18 在 `61c53fa` 端到端实测通过，P1 扇区级 cmp 差异 0、ESP 四文件一致、
  目标盘单盘启动进桌面、像素判定 DESKTOP，证据 `evidence-installer/`。
- 结论：**旧基线产物复核有支撑；HEAD 391e1db 未独立复跑**。P1 零差异、ESP 一致、关键文件 size/blocks
  一致、standalone 桌面像素判定本轮从留存原始磁盘独立复算通过；但镜像派生自 `61c53fa`，HEAD 未重跑双盘安装，
  不外推。未复跑卡点：交互式安装菜单分支无自动化点击方案；两轮 TCG 双盘 + 独立启动受多 agent 锁争用；
  空白第二盘预置本轮未做。白名单 HEAD 行号漂移：`user_process.c:2285` 宏、`:2288-2298` 匹配函数。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/installer/OPEN-04-audit.md`；
  旧证据 `/home/user/Doubao/chats/38452875115179010/evidence-installer/`。
- 代码位置：`user/apps/install64/install64.c:165-187/281-294/299-308/312-321`；
  `kernel/arch/x86_64/user_process.c:2285,2288-2298`。

### F. 主机端 ASan/UBSan elf 用例（原 750-757 行，7 过 1 败）
- 原文摘要：elf 用例链接清单缺 `compat_gate.c`，报 `undefined reference to compat_gate_detect_elf`；
  待办为补链接清单，不是修内核缺陷。
- 结论：**已修复，8 过 0 败**。补编 `compat_gate.c` + 测试桩进程表访问器（返回 ENV_NATIVE=0）；
  全套主机测试通过 8 / 失败 0，elf `ALL ELF TESTS PASSED`。
- 证据：`/home/user/Doubao/chats/38452875115179010/evidence-ledger-2026-11-18/64/host-tests/host-tests.log`。
- 代码位置：`tools/host-tests/run_host_tests.sh:64`；`tools/host-tests/elf_test.c:9-10`。

## OBS-09：x86 桌面局部刷新未生效（cursor-only 恒为 0）—— **2026-11-26 部分关闭（cursor-only 已恢复）**

**现象**（2026-11-18 实测日志 /tmp/vq.log）：
```
[P0] frames: redraw=134 skip=1666 skip_pct=92
[P0] cursor-only frames=0
[P0] dirty-region frames=0
```

**代码现状**：光标脏区快速路径与脏矩形局部路径都已实现，`gfx64_present_region`
后端也在，但两条路径的计数器曾为 0。

**已定位的直接原因**：`hpdesk_render_inner()` 的状态采样块在每 30 帧调用
`hs_status_update()` 后无条件置 `g_content_dirty = 1`（CPU/内存/USB 状态刷新），
并非只有 `g_frame_no % 300` 的兜底。光标快速路径要求 `!g_content_dirty`，
因此每 30 帧被状态采样打断一次，窗口期内即使鼠标真的移动也进不去。
`937d9f0` 只放宽了 300 帧兜底，没有处理这条状态采样路径，所以 cursor-only 仍为 0。

**修复**（2026-11-26）：状态采样只在网络连通状态变化时
`hs_dirty_add(0, 0, screen_width, bar_height + 16)` 标顶栏；CPU/内存数值不再
无条件触发全屏重绘。`g_frame_no % 300` 的独立兜底保留，用于漏标兜底。

**复核**（`docs/status/evidence-obs09-2026-11-26/`）：
- 64 位默认 HPET，测试镜像临时把 `/account.conf` 改为无口令 `dev` 仅用于进桌面；
  串口确认 `[LOCK] login -> desktop (no account configured)`。
- 连续移动鼠标后的第一个统计窗口：`[P0] cursor-only frames=82`，
  `[P0] cursor-only fast path active (x=984 y=552)`；停止移动后的下一个窗口回到 0，
  属预期。
- **边界**：本次没有成功用 VNC/HMP 拖动窗口（输入注入坐标漂移），
  `dirty-region frames=0` 不能据此判断脏矩形路径；该项仍未独立验证。
  `cursor-only` 结论不受影响。

**预期收益**：ARM64 侧 M2S 已量化 —— 24×24 脏区 vs 整屏是 **151.8×**；
x86 光标 128×128 区域理论也在同一量级（整屏 8.3MB vs 64KB）。

**另一个待跟进**：`dirty-region frames=0` 说明拖动窗口的脏矩形路径仍未独立验证，
需要单独查 `g_dirty_x1` 的置位条件或用可定位的输入注入重测。

## 2026-12-25 已关闭（C5）

### OPEN-M2-05b-01：第三方 .so 在场时，ld.so 把 GLIBC 版本需求算到该 .so 头上
- 现象：Debian 预编译 `sopwith`（`NEEDED libSDL-1.2.so.0` + `libc.so.6`）
  加载时先报 `symbol lookup error: undefined symbol: stdout, version
  GLIBC_2.0`；给我方 `.so` 加上 `SDL_1.2` 版本脚本后，改报
  `libSDL-1.2.so.0: version 'GLIBC_2.1/2.3/2.4/2.7/2.15/2.17/2.28/2.29/
  2.34' not found (required by /bin/m1_sdlinput.elf)`。
- 结论：`.so` 有没有 verdef 都失败，只是报错换了面貌 —— 这是**版本索引
  与对象对不上**（verneed 的 `vna_other` 被拿去查了错误的 `link_map`），
  不是符号本身缺失。单测 ET_EXEC/PIE 程序的 `R_386_COPY stdout@GLIBC_2.0`
  重定位是好的（`evidence-…/cout.log`、`pie.log`）。
- 绕开方式（已采用，不是终点）：游戏从源码重编，把 SDL 静态链进来，
  `NEEDED` 只剩 `libc.so.6`（`tools/build_sopwith.sh`）。
- 待办：核对 `_dl_check_map_versions` 依赖的 `l_info[DT_VERNEED]` /
  `l_versions` 索引在"多一个带 verdef 的 DSO"时如何错位；可对比官方
  `libsdl1.2debian_1.2.15+dfsg2-8_i386.deb` 里的 `.so` 是否同样触发。
- 证据：`evidence-m2-05b-sopwith/serial_sopwith_debian_verneed_fail.txt`。

- **2026-12-25 关闭结论**：当前内核在 Debian glibc 2.36（entry `0x6001B5C0`）与旧 Ubuntu glibc 2.35（entry `0x6001C830`）rootfs 上均不再出现 `GLIBC_2.x not found`，原版 `sopwith` 标题/对局/键盘/退出通过，`glibchello` 与 Xorg/XTEST 回归通过；修复 fbdev `FBIOPUT_VSCREENINFO` 被 no-op 拦截造成的近黑画面。完整证据与边界见 `docs/status/C5_VERNEED_FBDEV_2026-12-25.md`、`docs/status/evidence-c5-verneed-2026-12-25/`。

## 2026-12-25 已关闭（C6）

### OPEN-IN-01：输入设备没有真正互斥
- 现象：`EVIOCGRAB` 直接返回成功不建锁，桌面和游戏同时读 `event1` 会互相抢包（一个包只解一次，谁读谁得）；旧证据场景无并发读者。
- 关闭结论（2026-12-25，C6）：`input_dev64.c` 增加 `g_grab[]` 唯一属主（`(user_slot << 16) | fd`）：grab 后第二个 open 返回 `EBUSY`，非属主读返回 `EBUSY`，`EVIOCGRAB=0`、close 和 fd 表重置释放。QEMU 探针实测 `grab_rc=0`、`second_open_rc=-1 errno=16`、`second_read_rc=-1 errno=16`、`ungrab_rc=0 reopen_rc=5`，`[C6] RESULT PASS fails=0`。
- 保留边界：未实现内核侧多客户端输入事件分发，登记 `OPEN-C6-02`；严格拒绝 grab 后新 open 为 C6 验收口径。
- 证据：`docs/status/C6_SYSTEM_IFACES_2026-12-25.md`、`docs/status/evidence-c6-system-2026-12-25/serial_c6probe.txt`。

## 2026-12-25 已关闭（C2 门禁）

### OPEN-C2-11：SMP2 shell 门禁 `m1_smp_spin` 超时与 uthread 远程栈损坏
- 现象：`tools/gate.sh` 的 `gate64 --mode shell --smp 2` 在 `m1_smp_spin` 阶段超时或报 `GATE64: FAIL: smp_spin failed`；后续压力出现 `[CSTRESS] thread_exit returned`、`[UTREMOTE] cancel timeout owner=0x1`、`STACK SMASHING DETECTED`。早期 QEMU 现场见 `docs/status/evidence-c6-system-2026-12-25/open-c2-11_root_cause.txt`、`gate64_shell_smp2_fail.txt`。
- 根因（已定位并修复）：① 单 BSP runner 与 shell `exec` 的探针主线程同在 cpu0，AP 定时器把自旋 worker offer 到 cpu0 后与主线程互相抢占，worker 等 `g_stop`/join、主线程等不到 cpu0。② `process64_stack_top_for_user_slot(uslot)` 扫描 `g_proc64_user_slot[]` 会命中槽位复用后的旧 PCB 映射（例如 uthread runner 的 PCB），把 runner 栈顶 `0x3E18000` 当作该用户进程主线程栈，syscall 入口帧覆盖 runner 保存帧 `0x3E17F50`，恢复 `ret` 变成 `0x0` 或 `0x100286`，随后 `RSP=0` 触发 `#PF vector=0xE` 或 canary 损坏。③ 上下文经 `sti;hlt` 唤醒或中断 iret 恢复时不走 `process64_schedule` 返回路径，旧进程 `running_on` 未清，ZOMBIE 子进程 `waitpid` 无限返回 `-11`。
- 修复：① `user_process_proc64_slot(uslot)` 只以活动 `user_procs[uslot].proc64_slot` 为权威，废弃槽位表扫描；`process64_create()` 初始化新 PCB 时 `user_process_set_proc64_slot(idx, -1)` 清除复用残留。② `smp_timer_tick()` 顶部调用 `process64_retire_switched_old(cpu_id)` 兜底清理 `running_on`。③ `uthread64.c` 改为每个在线 CPU 一个 runner（cpu0 runner 空闲时通过 `process64_bsp_runner_yield()` 让回 idle，AP runner 保持 `sti;hlt` 等待）；`uthread_t` 记录线程所属 owner 主线程核 `home_cpu`（远程线程再 clone 继承），offer 只投递到「非调用核 `c`、非 `home_cpu`」且 `!g_remote_active && offer<0` 的在线 runner；清理空闲 runner 核上的残留 `run_cpu` 时必须同时满足 `!g_remote_active[cc]`，修复活跃远程线程的 `g_ut_cur` 被误清零导致 `uthread_exit_current()` 返回 0 的问题。④ `uthread_timer_tick()` 在目标 runner 忙且同 owner 有 READY 非主线程时，最多延迟 30 个 tick 的本地轮转，让 runner 空出后第二条线程仍能走远程 dispatch（满足 `m1_smp_spin_multi` 每 owner 至少 2 条不同 tid 的远程判据）；超过 30 tick 或 runner 空闲即正常本地调度，避免远程长自旋饿死同进程兄弟线程。
- 验证：最终内核 `sha256 c254e4f0845bbcf13a801e5790429f8c67b51fef1f5a6d96202916e3989862e2`（1,427,424 字节，上限 1,441,792）连续 3 次 `gate64.py --mode shell --smp 2 --img /tmp/c211e.img` PASS；`gate64_shell_smp2_pass_run1..3.txt` 均为 `GATE64-SHELL smp=2: PASS`，`serial_c2_11_shell_smp2_run1.txt` 含 `[CSTRESS] RESULT: PASS`、`[M1:futex] RESULT: PASS`、`[M1:smp] RESULT: PASS`（`c0=517537792 c1=12124160`）、`[M1:smpwait] RESULT: PASS`、`[M1:smpmulti] RESULT: PASS`、`[KTEST64] RESULT: PASS`，0 PANIC/0 `STACK SMASHING`/0 `[TLB] WARN`/0 `cancel timeout`。
- 证据：`docs/status/evidence-c6-system-2026-12-25/c2_11_shell_smp2_pass_summary.txt`、`serial_c2_11_shell_smp2_run1.txt`、`gate64_shell_smp2_pass_run1.txt`~`run3.txt`、`kernel_sha256_c2_11.txt`。

## 2026-12-25 已关闭（32 位带盘门禁）

### OPEN-FS32-SYNC-01：32 位 KUnit 结束未刷 ext2 脏缓存导致第二次带盘启动写盘失败
- 现象：`tools/gate.sh` 阶段 5 连续三次 `hepu.kunit=1`（同一 64MB 确定性 ext2 盘）中第 1 次 ALL PASS，第 2/3 次 `[KUNIT-FAIL] p3-security/s3_normal_user_denied`、`p3-security/posix_error_table`，串口大量 `[IDE] write: wait_ready FAIL`，断言在 `create own.txt`/`create keep`。完整失败日志 `docs/status/evidence-c6-system-2026-12-25/full_gate_kunit32_fail.txt`、`kunit32_second_boot_fail_before_sync.txt`、`kunit32_third_boot_fail_before_sync.txt`。
- 根因：32 位 ext2 写路径只更新块缓存/页缓存（`ext2_write_block` 仅标 dirty，`vfs_fsync/vfs_sync` 才回写），KUnit 套件结束后 `hepu.kunit=1` 直接进入桌面，门禁 `timeout 120` 杀 QEMU 而非正常关机/umount；脏元数据只有随机淘汰块落盘，目录/inode 表/位图与 superblock/GDT 写回顺序不一致。对失败盘抽分区跑 `e2fsck -fn`：`Inode 18 ref count is 12, should be 9`、目录计数 15 vs 11、block bitmap 4 块差异、inode bitmap 34-36 差异。下次启动创建 `/data/p3sec` 时 metadata 写回触发 IDE `wait_ready FAIL`（ERR 位未被清，后续写连败）。
- 修复：`kernel/arch/x86/kernel.c` 的 `kunit_autorun()` 在 `kunit_run_all()` 后（保持原中断状态）调用 `vfs_sync()` → `ide_ext2_sync()` 回写 superblock+GDT 常驻区与全部脏块/脏页，并输出 `[KTEST] ext2 sync OK/FAIL`。这是补上 KUnit 带盘测试的落盘边界，没有修改门禁超时/磁盘重建来绕过。
- 验证：同镜像同一测试盘连续两次 120s 运行 `hepu.kunit=1` 均 `[KTEST] ext2 sync OK`、`p3-security 2/2`、`[KTEST] RESULT: ALL PASS`（`kunit32_after_sync_boot1.txt`、`kunit32_after_sync_boot2.txt`）；完整 `tools/gate.sh` 全量回归最终 `GATE: PASS`（阶段 5 三次启动 3/3 ALL PASS，见 `full_gate_pass.txt`），详见 C6 状态文档与证据目录。

### OPEN-IDE-FLUSH-BUSY-01：32 位 IDE PIO 写完未等 BSY 清零即 FLUSH，偶发 wait_ready FAIL
- 现象：修完 KUnit ext2 同步后，完整门禁第二轮在个别干净测试盘首次启动时 `p3-security` 两项均失败并刷大量 `[IDE] write: wait_ready FAIL`；后续启动同一盘可 ALL PASS，冷盘循环复现不稳定。
- 根因判断：`kernel/drivers/ide.c:ide_write_sectors()` 在 `ide_write_pio()` 写完最后一批数据后立刻 `outb(CMD_FLUSH)`，没有先等 BSY 清零；ATA 要求发命令前设备不处于 BUSY。QEMU 在宿主写回较慢时仍为 BSY，FLUSH 被拒绝/中止并置 ERR，随后 WRITE 的 `ide_wait_ready()` 读到 ERR 位，`attempt` 重试仍失败并连续刷 `wait_ready FAIL`。
- 修复：`ide_write_pio()` 成功后先 `ide_wait_not_busy(io_base, 40000)` 再发 FLUSH；在 `wait_ready`/`post_pio`/`flush` 失败路径打印状态寄存器十六进制 `st=` 便于后续定位。未放宽超时、未改门禁磁盘重建逻辑。
- 验证：修复后 32 位内核 `sha256 ba69e2951237f57d2b2e4ee5df25a3d25304b15fcdfdbbbf4cee5ef69415e508` 在确定性新盘连续 50 次 `hepu.kunit=1` 冷启动 50/50 `ALL PASS`（`kunit32_fresh_boot_stress50.txt`）；完整 `tools/gate.sh` 阶段 5 连续 3 次 ALL PASS，总判定 `GATE: PASS`（`full_gate_pass.txt`、`kunit32_gate_pass_run1..3.txt`）。
