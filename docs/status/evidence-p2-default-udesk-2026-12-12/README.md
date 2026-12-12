# P2 默认桌面切换证据（2026-12-12）

## 结论

`udesk` 已注册为默认桌面，优先于内核 `hpdesk`：

- 32 位默认启动 `/bin/udesk.elf`
- 64 位默认启动 `/bin/udesk64.elf`
- 文件缺失或加载失败时回退 `hpdesk`，并跳过 `autostart.cmd`，避免再次拉起用户桌面形成循环

## 32 位默认桌面

镜像：`/tmp/hepu_default32.img`（已删除 `/etc/hepushell/autostart.cmd`）

串口关键输出见 `32-serial.log`：

```text
[EDESKTOP] desk_start on 32-bit
[UPROC] exec path=/bin/udesk.elf
[UDESK] start: 32-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
```

没有出现 `[Hepu Desktop] Initialized`，说明启动者是用户桌面，不是内核桌面。

截图：`32-default.jpg`

## 64 位默认桌面

镜像：`/tmp/hepu_default64.img`，由 `tools/make_single_img64.sh` 生成，包含 `/bin/udesk64.elf`。

串口关键输出见 `64-serial.log`：

```text
[DESKTOP64] Desktop initialized: 1920x1080
[UDESK] start: 64-bit user desktop
[UDESK] fb_desc ok
[UDESK] fb_acquire ok, owner=this pid
[UDESK] scene submitted to LFB
[UDESK] main loop alive, input active
```

没有出现 `[Hepu Desktop] Initialized` 或 `[DESKTOP64] Hepu Desktop started via desk_registry`。

截图：`64-default.jpg`

## 64 位回退验证

从 64 位测试镜像中删除 `/bin/udesk64.elf`，重新启动。

串口关键输出见 `64-fallback-serial.log`：

```text
[UPROC] exec path=/bin/udesk64.elf rc=-2
[Hepu Desktop] Initialized (1920x1080)
[DESKTOP64] Hepu Desktop started via desk_registry
```

没有出现 `[UDESK] start`，说明加载失败后确实回退到内核桌面。

截图：`64-fallback.jpg`

### 64 位桌面运行时退出回退

用一个取得前台后立即 `SYS_EXIT` 的 64 位测试桌面（5136 字节）替换
`/bin/udesk64.elf`，在 `-smp 2` 下启动。串口关键输出见
`64-runtime-fallback-serial.txt`：

```text
[UDESK] runtime-exit test
[UDESK] fb_acquire ok, owner=this pid
[FB] owner released on exit
[UPROC] exec path=/bin/udesk64.elf rc=100
[DESKTOP64] Hepu Desktop started via desk_registry
[DESKTOP64] Desktop running with mouse support
[USER64] exec: /bin/resident.elf
[PNG64] wallpaper 0 ok read=29667 512x288
```

截图：`64-runtime-fallback.jpg`，显示 hpdesk 锁屏，不是黑屏或复位。

这条路径修了两个 64 位特有问题：

- 桌面进程释放地址空间会连带拆掉 residentd 后面还要复用的共享页表；
  SMP2 下 residentd 首个 `wallpaper` 拷贝就会踩空。回退时先把这份地址空间
  和内核栈挂到延迟回收队列，等 residentd 完整建好新进程后再统一释放；
  回退路径本身不再冒险当场拆页表。
- 用户桌面可能在 ring3 留下 target/clip 绘制状态；切 hpdesk 之前重新
  `target_end` / `clip_disable`，避免 hpdesk 首帧被上一个桌面的裁剪区
  或离屏目标截断。

### 64 位桌面崩溃回退

同一个测试桌面不调用 `SYS_EXIT`，取得前台后写非法地址 `0xDEAD0000`，
在 `-smp 2` 下触发真实用户态 `#PF`：

```text
[UDESK] crash test: write bad address
[EXCEPTION] vector=0xE error=0x6 rip=0x40000114
[EXCEPTION] user-mode fault handled: process terminated, returning to kernel
[DESKTOP64] Hepu Desktop started via desk_registry
[DESKTOP64] Desktop running with mouse support
[USER64] exec: /bin/resident.elf
[PNG64] wallpaper 0 ok read=29667 512x288
```

截图 `64-crash-fallback.jpg` 显示 hpdesk 锁屏，不是黑屏或复位；串口见
`64-crash-fallback-serial.txt`。

异常路径不经过 `sys_exit`，此前不会释放前台 owner；hpdesk 回来时前台仍被
已终止进程占着，首帧黑屏。现在 `user_process_release()` 统一做兜底释放，
正常退出、异常终止和被 kill 都走同一条 owner 回收路径。

### 64 位回退资源的延迟回收

`keep_aspace` 不再只是“留着不释放”。桌面退出/崩溃时，内核把旧 PML4 与
16KB 内核栈挂到延迟回收队列；residentd 的 `user_process_create()` 完整建好
自己的页表后，再调用 `uaspace_free_isolated()` 回收旧地址空间并归还内核栈。

真实 `#PF` 回退串口见 `64-deferred-reclaim-serial.txt`：

```text
[UDESK] crash test: write bad address
[EXCEPTION] vector=0xE error=0x6 rip=0x40000114
[DESKTOP64] Hepu Desktop started via desk_registry
[USER64] exec: /bin/resident.elf
[USER64] deferred desktop aspace reclaimed
[PNG64] wallpaper 0 ok read=29667 512x288
```

截图 `64-deferred-reclaim.jpg` 仍是 hpdesk 锁屏。主动退出路径同样出现
`deferred desktop aspace reclaimed`，见 `64-deferred-reclaim-exit-serial.txt`。

回归：

- 64 位正常镜像仍显示 `[UDESK] start: 64-bit user desktop`、
  `fb_acquire ok`、`main loop alive, input active`，没有回归。
- 32 位标准镜像仍从 initrd 加载 `udesk.elf` 并进入主循环；带 ext2
  rootfs 的镜像仍优先 `src=vfs`。
- `tools/gate64.sh`：shell UP、shell SMP2、desktop SMP2 全部 PASS。

## 验证环境

- QEMU：仓库内 `.toolchain/pkg` 提供的 `qemu-system-x86_64`
- 显示：`-display none -vnc`
- 串口：`-serial file:...`
- 截图：QMP `screendump`

### 32 位 ext2 rootfs 启动

标准磁盘镜像可把 `udesk` 从 initrd 外置到 ext2 rootfs，布局与 Linux 一致：

```bash
HEPU_ROOTFS32=/tmp/rootfs32.ext2 \
  tools/make_32bit_disk.sh build/hepu-os-32-rootfs.img
```

- 分区 1：`0x83`，LBA 4096，rootfs 内是 `/bin/udesk.elf`
- 这个测试镜像的 initrd 不含 `/bin/udesk.elf`，确保加载确实来自 ext2
- 串口关键输出见 `32-rootfs-serial.txt`：

```text
[FS] ext2 filesystem found on IDE drive 0x00000000 partition LBA=0x00001000
[FS] page cache initialized (4096 pages, LRU)
[UPROC] exec path=/bin/udesk.elf src=vfs size=18448
[UDESK] start: 32-bit user desktop
[UDESK] main loop alive, input active
```

截图：`32-rootfs.jpg`

`hepu_exec` 对绝对路径先读 ext2 rootfs，再回退 initrd。把同一份 `udesk.elf`
同时保留在 initrd 和 rootfs 时，串口仍是 `src=vfs`，证明磁盘 rootfs 优先；
无 ext2 分区的标准镜像则回退 `src=initrd`。证据：`32-rootfs-priority-serial.txt`。

### 32 位默认 ext2 rootfs（发布形态）

上面的 `HEPU_ROOTFS32=...` 已改为默认行为：

```bash
# 默认构建 rootfs 并写入 0x83 分区
tools/make_32bit_disk.sh build/hepu-os-32-rootfs.img

# 恢复旧的仅 initrd 形态
HEPU_32_INITRD_ONLY=1 tools/make_32bit_disk.sh build/hepu-os-32.img
```

`build/hepu-os-32-rootfs.ext2` 由 `tools/make_rootfs32.sh` 生成，根里带
`/bin/udesk.elf`、32 位应用（`.hug`）、`logd32.elf`、字体、壁纸和 `/etc`；
initrd 保留同一份桌面，rootfs 缺失或读失败时回退。构建机在支持用户命名空间时
用 `unshare -r` 写盘，rootfs 的 `/`、`/bin`、`/etc` 属主为 `root:root`。

验收（QEMU 标准 BIOS 盘，512MB 和 1GB 各一次）：

```text
[FS] ext2 filesystem found on IDE drive 0x00000000 partition LBA=0x00001000
[UPROC] exec path=/bin/udesk.elf src=vfs size=18448
[UDESK] start: 32-bit user desktop
[UDESK] main loop alive, input active
```

无 rootfs 分区、以及 rootfs 前 4KB 清零时都回退 `src=initrd` 并进入同一桌面。
完整串口、截图、rootfs 清单和哈希见
`docs/status/evidence-p2-rootfs32-release-2026-12-12/`。

这一轮还修了两个标准盘启动问题：ACPI 的 EBDA 指针从错误的 `0x400` 改为
BIOS 规定的 `0x40E`；32 位直接映射从固定 256MB 改为按实际 RAM 建到 1GB，
避免 512MB/1GB 机器的 ACPI 表落在未映射的高端内存。

#### 根因

之前把 `uproc32` 的执行缓冲直接扩到 64KB 静态数组版；静态区增长改变了 BSS 布局，
启动过程中 `binfmt` 注册表被清零（`fmt_count` 从 3 变 0），所有可执行文件都被判为
未知格式，`hepu_exec` 返回 `-3`。改为 16KB 小静态缓冲 + ext2 路径按 inode 大小
`kmalloc` 临时读入（不再固定 64KB），不再把加载器缓存压进 BSS；同时不再把
`udesk.elf.elf` 这种拼接名传给 `binfmt_exec`。

### 32 位桌面退出回退

用“取得前台后立即 `SYS_EXIT`”的测试桌面验证：`sys_exit` 在首次退出阶段识别出
这是用户桌面（`desk_udesk_exec_active()` + 前台 owner），不再走“首次退出就启动
shell”的旧路径；回收进程后 `longjmp` 回 `hepu_exec` 返回点，`desk_runtime`
重新选 `hpdesk`。

```text
[EDESKTOP] desk_start on 32-bit
[UPROC] exec path=/bin/udesk.elf src=initrd size=18456
[UDESK] runtime-exit test
[UPROC] exec path=/bin/udesk.elf src=initrd size=18456 rc=1
[EDESKTOP] res=0x00000780x0x00000438 desk_start rc=0x00000000
[EDESKTOP] first frame via registry
```

截图：`32-runtime-fallback.jpg`

### 32 位桌面崩溃回退

同一测试桌面改成取得前台后写非法地址 `0xDEAD0000`，触发真实用户态
`#PF`；异常回收后仍走 `desk_start()` 的 hpdesk 回退，但 32 位 init 序列
原本会继续跑 KUnit/init/procb，把 hpdesk 首帧盖掉。现在只在“尝试过用户
桌面并回退”时进入内核桌面空闲环，持续 `desk_tick_if_due()`：

```text
[UDESK] crash test: write bad address
[EDESKTOP] res=0x00000780x0x00000438 desk_start rc=0x00000000
[EDESKTOP] first frame via registry, cycles=...
[EDESKTOP] fallback hpdesk, entering idle loop
[HPD] wallpaper done
```

截图：`32-crash-fallback.jpg`，显示稳定的 hpdesk Settings，不是首帧后
被后续 init 覆盖。串口见 `32-crash-fallback-serial.txt`。

## 未覆盖

- 真机掉电/reset 不属于上述进程退出回退路径；仍需 P1 真机验证。

## 64 位交互

早期拖拽/系统窗口关闭使用 QEMU `usb-tablet` + `input-send-event`；WM 自身关闭
改用无 tablet 的 PS/2 + HMP 鼠标事件：

- 标题栏拖拽：`64-drag.jpg`，WM 窗口从默认位置拖到 (650,384)
- SYSTEM 窗口关闭：`64-close-system.jpg`，关闭后只剩 WM
- WM 自身关闭：`64-close-wm-before.jpg` → `64-close-wm.jpg`，点击标题栏右侧 X 后 WM
  消失，只剩 SYSTEM 窗口

测试夹具说明：PS/2 鼠标下使用 HMP `mouse_move` + `mouse_button 1`；QMP
`input-send-event` 的 `btn` 事件在无 tablet 时不能稳定产生按下，不能据此判定 OS
关闭逻辑失败。此前“WM 关闭按钮未触发”的结论已撤销。

## 32 位磁盘完整引导

以前 32 位只用 QEMU `-kernel` 验证，磁盘引导仍是旧 CD-ROM/LBA500 路径。现补成标准
BIOS 磁盘链路：

- 构建：`tools/make_32bit_disk.sh`
- 布局：MBR@LBA0 → stage2@LBA34 → 32 位内核@LBA100
- 全流程不传 `-kernel`，QEMU 直接 `-drive file=...`

串口关键输出见 `32-disk-serial.txt`：

```text
[EDESKTOP] desk_start on 32-bit
[UPROC] exec path=/bin/udesk.elf src=initrd size=18448
[UDESK] start: 32-bit user desktop
[UDESK] fb_acquire ok, owner=this pid
[UDESK] main loop alive, input active
```

截图：`32-disk.jpg`

### 32 位交互

同一 32 位磁盘镜像，无 tablet，HMP `mouse_move` + `mouse_button`：

- 光标移到 WM 标题栏关闭按钮并点击：`32-disk-close-before.jpg` → `32-disk-close.jpg`
- 关闭后 WM 消失，只剩 SYSTEM 窗口，证明 32 位 ring3 桌面鼠标输入链路可用

修复：32 位 `init_sequence` 在 `kernel_main` 的 `mouse_init()` 之前就调用
`desk_start()` 并切入 `udesk`，导致 `mouse_state` 未建立、aux 数据流未打开。
`desk_udesk.c` 在 32 位 exec 前补 `mouse_init()`，并让 `mouse_init()` 幂等。

### 32 位缺失桌面回退

用同一 32 位磁盘镜像，把 initrd 中的 `/bin/udesk.elf` 去掉后重建内核：

```text
[MOUSE32] init done x=160 y=100
[UPROC] exec path=/bin/udesk.elf rc=-2 src=none
[EDESKTOP] res=0x780x0x438 desk_start rc=0
[EDESKTOP] first frame via registry
```

没有 `[UDESK] start`，截图 `32-fallback.jpg` 是内核自带 hpdesk 的 Settings
界面，回退链路成立。串口见 `32-fallback-serial.txt`。

### 根因

`tools/hepboot/hepboot.S` 在 `CS.D=0` 的 16 位代码段里用 `.long` 编码远跳转，CPU 只读
16 位 offset，随后把 0x0008 的高半当作选择子 0，触发 #GP → 三重故障。改为 16 位
远跳转进入低地址 `pm_final`，进入 32 位代码段后再用 32 位远跳转跳到 1MB 内核。
