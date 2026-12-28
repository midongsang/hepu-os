---
title: "系统工具台账（CLI）"
status: active
updated: 2026-12-09
owner: status
---
# 系统工具台账（CLI）

> **2026-12-28 校对注记**：本文是 2026-12-09 的 CLI 台账快照。复核时按 64 位源码修正了三处过期表述：`swapon/swapoff` 只有命令缺失、64 位已有 swap 子系统（`kernel/arch/x86_64/swap64.c`，`free` 显示 `swapped_out`，见 `shell64.c:2730-2749`）；`ping` 缺的是 shell 命令，内核已有 `icmp64_ping()` 且入网后 `net64_postup_probe()` 只发非阻塞 ICMP echo 探测网关（`net64.c:66-82`；原固定 TCP `10.0.2.2:8081` 探测/3 秒忙等已移入显式开发开关 `HEPU_NET_DEBUG_PROBE`，默认关闭）；服务监督已在 OPEN-06 接入 `residentd`（启动/停止/重启/崩溃恢复/late boot/持久化配置，见 `OPEN_BUGS.md` OPEN-06 子条）。其余命令存在性未在 64 位 shell 逐条复跑，以 `kernel/arch/x86_64/shell64.c` 命令表和源码为准。

对应「基础系统信息 / 进程资源 / 存储 / 用户权限 / 网络 / 硬件 / 日志调试 / 包管理 / 服务 / 图形面板 / 高级」十一组清单的落地现状。
判定口径：**shell 里有真实实现并通过内核接口取数**才算「有」，只有名字没有数据的算「缺」。

## 一、基础系统信息

| 工具 | 状态 | 说明 |
|---|---|---|
| uname | 有 | 内核版本、架构、主机名 |
| hostname | 有 | 读写主机名 |
| uptime | 有 | 开机时长；负载未统计（无 loadavg 采样） |
| date | 有 | RTC 直读 |
| timedatectl | 有（v0.59.3 新增） | 时间 + 时区 + NTP 状态（NTP 未实现，如实回报） |
| id | 有（v0.59.3 新增） | 角色映射 uid：developer=0 / normal=1000 |
| who / w | 有（v0.59.3 新增） | 单会话 tty1 + 开机时长 |

## 二、进程与资源

| 工具 | 状态 | 说明 |
|---|---|---|
| ps | 有 | 开发者视图含 PID/PPID/PRIO/STATE/DOMAIN/CPU/MEM/RUNTIME |
| top / htop | 有 | `top` 为交互式；`htop` 是别名 |
| vmstat | 有（v0.59.3 新增） | 进程数 / 运行数 / 内存三项；swap 与块设备计数器未接入 |
| pstree | 有（v0.59.3 新增） | 按 parent_pid 递归，最多 8 层 |
| free | 有 | 物理页统计 |
| kill / killall | 有（v0.59.3 新增） | `process64_kill_pid` / `process64_kill_by_name`：标 SIGKILL + 置 ZOMBIE，资源交给 waitpid 回收；idle 与当前进程拒绝。**v0.59.21 已在真机实跑**（见下「取证通道现状」） |
| nice / renice | 有（v0.59.3 新增） | `process64_set_priority` 现在同步重算 default_slice（旧实现只改 prio 不改片长，renice 假生效）。**v0.59.21 已在真机实跑**，`renice 2 1` 实测 `priority 0 -> 2` |
| taskset | 有（v0.59.3 新增，受限） | `process64_set_affinity` 改 cpu_id；**AP 调度未开放（SB-25），绑到 AP 只记账不迁移**，命令里会明说 |

## 三、存储与文件系统

| 工具 | 状态 | 说明 |
|---|---|---|
| lsblk | 有（v0.59.3 新增） | 走 partition64，仅 MBR；GPT 盘如实回报「无 MBR 签名」 |
| blkid | 有（v0.59.3 新增） | 分区类型 + ext2 判定；**UUID 未持久化**，不伪造 |
| df | 有 | ext2 超级块统计 |
| du | 有 | 递归统计 |
| sync | 有（v0.59.3 新增） | `blk_cache_flush` + `ext2_cache_flush_all` |
| mount / umount | 部分（2026-11-26 补齐校验链） | 无参列挂载表；启动根记录种子化、不可卸载。校验链覆盖：设备不存在、重复挂载设备、重复挂载点、挂载点缺失/非目录、非空目录；失败回滚不留半挂。**边界**：内核当前单 ext2 上下文（块缓存/超级块/GDT 不支持第二实例），把另一分区挂到目录的真实绑定本轮未落地，命中后明确报降级；32 位忙碌判定接 VFS fd 表前缀扫描，64 位 fd 忙碌判定延期 |
| fdisk / parted | 缺 | 无分区编辑器；只读扫描 |
| mkfs | 缺（命令显式拒绝） | 内核内无 ext2 格式化能力；活动文件系统不可原地重建。真实格式化需在主机用 mke2fs 造盘再挂 IDE。成本：需实现超级块/GDT/块位图/inode 位图/inode 表/根目录初始化，并处理挂载中磁盘的卸载与重建，本轮延期 |
| fsck | 有（2026-11-26 接 shell 命令） | 复用既有 ext2 一致性检查：超级块魔数/块组计数/位图与空闲计数/目录 inode 引用；默认只读 `--check-only`，`--fix/-f` 在 32 位接既有修复路径，64 位修复路径预留。结论行可 grep：`[FSCK] RESULT: CLEAN|ISSUES|ERROR` |
| swapon / swapoff | 缺（仅命令） | 64 位内核已有 swap 子系统（`swap64.c`，启动日志 `[SWAP] ready (2MB, 512 slots)`；`free` 显示 `swapped_out`，`shell64.c:2730-2749`）；缺的是 CLI 开关命令 |

## 四、用户与权限

| 工具 | 状态 | 说明 |
|---|---|---|
| id | 有 | 见上 |
| useradd / userdel / usermod | 缺（命令显式拒绝） | 账号体系是单属主（`/account.conf`），无持久化本地多用户数据库（无 /etc/passwd、无组模型）；内存态隐私空间注册表不是登录账号且不落盘，命令显式拒绝并说明原因，不伪造多用户能力。`usermod` 同口径 |
| groupadd 等 | 缺 | 无组模型 |
| passwd | 部分 | 有改密入口（account 重写），无独立命令 |
| chmod / chown / chgrp | 有（2026-11-26 补齐） | 仅数字八进制模式（**不支持 ugo+rwx 符号模式**）；chown 支持 `uid[:gid]`、`chgrp` 改属组。inode 具备 i_uid/i_gid 字段，属性改写落盘 ext2 inode 并 sync；内存态无属主字段的节点只改内存并告警。32/64 行为对齐，64 位 shell 暂无角色门禁（与现有 fs 命令一致） |
| su / sudo | 缺 | 角色模型是 developer/normal，无提权切换 |

## 五、网络

| 工具 | 状态 | 说明 |
|---|---|---|
| ifconfig | 有 | 地址/掩码/网关 |
| ip | 缺 | 未做 `ip addr/route` 子命令解析 |
| netstat / ss | netstat 有，ss 为别名 | 套接字列表 |
| ping | 缺（仅命令） | 内核已有 ICMP echo 发送：`icmp64_ping()`（`net64_icmp.c`），DHCP 入网后 `net64_postup_probe()` 只发非阻塞 ICMP echo 探测网关（`net64.c:66-82`；`HEPU_NET_DEBUG_PROBE` 开发开关默认关闭，不再固定 TCP `10.0.2.2:8081`/忙等 3 秒）；缺 shell `ping` 命令 |
| route | 缺 | 路由表由 DHCP 写入，无查询命令（可并入 `ip route`） |
| dhclient | 部分 | DHCP 客户端在启动流程里，非独立命令 |
| tcpdump | 缺 | 无抓包钩子 |

## 六、硬件

| 工具 | 状态 | 说明 |
|---|---|---|
| lspci / pci | 有（lspci 为别名） | PCI 枚举 |
| lsusb / usb | 有（lsusb 为别名） | USB 枚举 |
| lscpu / cpuinfo | 有（lscpu 为别名） | CPU 型号/核数 |
| sensors | 缺 | 无温度/风扇采集（ACPI thermal zone 未接） |

## 七、日志与调试

| 工具 | 状态 | 说明 |
|---|---|---|
| dmesg | 有（2026-11-26 第二阶段） | 默认读统一事件流 `event_log`（序号/tick/级别/pid/来源/消息），`-l` 级别过滤；`-k`/`--legacy` 回退 32 位 `klog` 文本环 / 64 位 `klog64_snapshot` |
| journal / log | 有（2026-11-26 基础版） | 32/64 共用 `event_log`；带序号/级别/来源/pid/事件码；`journal stat/save/clear` |
| journald / syslog | 部分 | 内核事件环 + ext2 落盘 `/hepu_events.log`，跨启动追加、超 8KB 一级轮转 `.1`；32/64 用户态 logd 已落地，按条目日期写 `/var/log/hepu/YYYYMMDD.log`（32 位流式追加、启动清游标、6s PIT 空闲节拍、尾部半行补换行、日志尾部游标恢复、可选远程 syslog）；容量淘汰写 `# lost` 缺口标记后从最旧可读条目继续；32/64 位远程 syslog 均已接（`/var/log/hepu/syslog.conf`，`SYS_SYSLOG_SEND(240)`，UDP `<PRI>`+行；首条失败停本轮并写 `/var/log/hepu/syslog.queue`，下次启动重试；64 位经 `udp64_send` 发真实网卡；64 位整文件重写已补 `O_TRUNC`+`SYS_FSYNC(234)`+尾部游标恢复，启动无条件清游标）；事务原子性结论：日志文件为提交记录、cursor 为派生检查点，at-least-once；cursor 两阶段写，重复窗口≤最后一批（见 `docs/design/OPEN05_LOG_ATOMICITY_DECISION.md`）、单轮跨午夜轮转；增量拉取已补 1024 条历史环，热环溢出但历史环内可恢复，超出历史环仍写 `# lost` |
| strace | 缺 | 需内核侧系统调用桩（大工程） |
| gdb | 缺 | 无调试器 |
| objdump / readelf | 缺 | elf64 解析器在内核里，未暴露成命令 |

## 八~十一

- 包管理：只有 App Store（GUI），无 CLI 包管理器；`sha256sum <path>` 已落地（auth64 流式 init/update/final，4KB 分块读取）
- 服务管理（部分）：32/64 共用 `kernel/sched/services.c` 统一服务表，`service list|status|start|stop|restart|enable|disable` 已接；第二阶段已落地依赖拓扑顺序启动、缺依赖/循环依赖检出、健康状态（UNKNOWN/STUB/HEALTHY/FAILED）标注与失败指数退避（上限放弃）；2026-12-06 起 `residentd` 已作为真实用户态 daemon 接入（`SERVICE_TYPE_DAEMON`、`SERVICE_START_BOOT_LATE`、`restart_on_failure=1`；`service start/stop/status`、AP 线程 + `hepu_exec("/bin/resident.elf")`、崩溃恢复、`/cfg/services.conf` 持久化已按 OPEN-06 子条验证）；network/audio/wifi/bluetooth 仍为 STUB，通用跨核终止/更多 daemon 未做；平行集合盘点见 `evidence-service-supervisor-2026-11-26/service-registry-mapping.md`
- 统一事件日志：`kernel/shared/log/event_log.c` + `kernel/include/event_log.h`，`klog`/`klog64` 作为文本适配器写入；详见 `docs/design/EVENT_LOG_AND_SERVICE_LAYER.md`
- 图形面板：任务管理器、磁盘管理器、设备管理器、日志查看器、设置（显示/外观）均已有，后端就是上面这些 CLI 的同一批数据源

## 下一步建议（按依赖排序）

1. ~~kill / killall / renice / taskset~~ 已完成（v0.59.3）。剩 `nice <prio> <cmd>` 的启动前设优先级，等有 spawn 命令后再说。
2. **ip / ping**：`ip addr`、`ip route` 走现有网卡与路由表；ping 需要 ICMP 发送，可与 e1000 驱动共用。
3. ~~sha256sum~~ 已完成（V0.59.21）：`auth64_sha256` 已导出，终端命令走 4KB 分块流式读取。
4. ~~**chmod / chown**~~ 已完成（2026-11-26）：数字八进制模式可落盘；符号模式（`u+x`）与多属主/组模型仍未做。
5. **objdump / readelf**：把 elf64 的节表解析暴露成命令。

## 取证通道（v0.59.3）

这台开发机跑 QEMU 用 `-display none`，鼠标/键盘事件进不到系统里，CLI 改动没法手动验证。
解决办法是一条「启动即执行」通道：

1. 写命令到 `rootfs/etc/hepushell/autostart.cmd`（一行一条），重新构建镜像；
2. 桌面初始化末尾读这个文件，逐行交给 `hs_terminal_run_line()` —— 它会开终端窗口并执行；
3. 命令输出经 `shell_set_output()` 钩到终端行缓冲（按 `\n` 切行、`TERM_MAX_LEN` 截断），
   于是 `vga_puts` 写的文本模式输出直接显示在终端窗口里；
4. `qemu` 起来 7 秒后 `screendump`，截图就是证据。

配套修的两个真实缺陷：
- **rootfs/ 从来没被打包进镜像**：`build_uefi_dual.py` 只写了字体/壁纸/光标，
  所以 `/etc/hepushell/config.hsqml` 一直是「期望存在、实际缺失」，配置读取永远落回内核内嵌模板。
  现在 `_pack_rootfs()` 递归写入，镜像配置才真正生效。
- **桌面终端和 shell 命令表是两套**：`shell_execute` 注释写着「导出给图形终端调用」但从未接线，
  于是在终端里敲 `dmesg` 得到 `Unknown command`。现在未识别命令转给 `shell_has_command()`
  判定后走 `shell_execute()`，shell64 里的全部命令（ps/df/dmesg/ss/pstree…）在桌面终端里可用。

文件默认留空 —— 空文件不执行任何命令，只在需要取证时写进去。

## 取证通道现状（V0.59.20 修订）

**输入注入：不可靠，不要用它做验收。**

V0.59.4 曾把 HMP `mouse_move dx dy`（相对位移）记为可用（python 连 monitor socket 发
`mouse_move 40 6`，实测桌面 `g_shell.mouse_x/y` 更新到 x=592 y=396）。**后续多轮实测
推翻了这条**：

- QMP **绝对坐标不可用**：`-device usb-mouse` 不吃 abs 事件。
- 换 `usb-tablet` 后 abs 生效，但**坐标换算错**，实测点到了 Weather 卡片而不是目标位置。
- HMP `mouse_move` 的相对位移同样不可靠 —— 光标确实动了，但落点与时序都不受控，
  无法用它构造"按下-拖动-释放"这类确定性手势。
- HMP `mouse_button 1/0` 存在且被接受，但没有可靠的定位手段配合，等于不可用。

**因此可靠的取证只剩四条**：

1. **内核注入自测**（`hs_drag_selftest()` 这类 `#if 0` 保留的代码），配合 rdtsc 探针打印；
2. **`screendump` + 原始 PPM 逐像素扫描**（1920×1080，不要用 1280×720 缩略图目测 3px 级偏差）；
3. **`autostart.cmd` 起终端跑命令 + 截图**（一次性统计，不依赖帧号与启动时序；前提是窗口渲染正常）；
4. **`autostart.cmd` + 串口旁路**（V0.59.21 新增）—— 唯一一条「既能执行命令、又能直接拿到文本」的通道，见下。

### 串口旁路：为什么 autostart 必须配这个

桌面终端的命令输出走 `shell_set_output(t_out_multi)`，**只进 `t_lines` 行缓冲，不进 `vga_puts`，
因此也不进 COM1**。串口上只看得到 `[Autostart] xxx` 那一行「我要执行什么」，看不到「执行结果是什么」。
一旦窗口内容没画出来（见下「构建产物陷阱」），这条取证链就彻底断掉 —— 这正是本轮 `kill`/`renice`
长期「有实现、未实跑」的原因。

修法（v0.59.21）：`hs_apps.c` 把转发给 shell64 时的输出钩子从 `t_out_multi` 换成
`t_out_multi_tap`，它在写终端缓冲的同时调 `serial_puts_raw()`（`lib64.c` 新增，只写 COM1、不上屏、
走同一把 print_lock）。于是命令结果直接落进 `ser_*.log`，可以 `grep`，完全不依赖像素。

实测（`autostart.cmd` 六行，串口原文）：

```
[Autostart] ps
[Autostart] kill 999           -> kill: no such process 999
[Autostart] kill 0             -> kill: refused (idle or self)
[Autostart] killall nosuchproc -> killall: 0 process(es) named nosuchproc terminated
                                  (self is never killed)
[Autostart] renice 5 0         -> renice: no such pid, or prio out of 0-4
[Autostart] renice 2 1         -> renice: pid 1 priority 0 -> 2 (slice recomputed)
```

截图存 `docs/assets/process-tools-terminal.jpg`。覆盖到的分支：杀不存在的进程、杀 idle 的拒绝路径、
按名杀 0 个命中、prio 越界拒绝、以及一次真实成功的优先级改写。**未覆盖**：真正杀掉一个站点进程、
`killall` 命中 ≥1 的情形 —— 需要在同一段 autostart 里先拉起一个用户程序再杀。

### 构建产物陷阱（本轮踩到，务必先 make）

`build_uefi_dual.py` 打包的是**现存的** `build_x86_64/hepu-kernel64.bin`，它不会自动重编内核。
本轮用一份 13:03 的旧二进制打包，结果桌面窗口（Terminal / Settings）内容全部空白、只剩标题栏和底色，
一度被误判成「autostart 破坏渲染」。重新 `make -C kernel/arch/x86_64 -j4` 后同一份 autostart 完全正常。

**纪律**：任何「改了源码就起 QEMU 看现象」之前，先 `make` 并核对 `ls -l build_x86_64/hepu-kernel64.bin`
的时间戳；否则看到的可能是上一次的二进制，结论会指向错误的方向。

取证结束后必须清空 `rootfs/etc/hepushell/autostart.cmd`。
