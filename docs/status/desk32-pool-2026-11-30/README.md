# 32 位桌面层池耗尽与 Settings 信息桩值修复（2026-11-30）

## 结论

两项 32 位问题在 **QEMU 合成环境**中修复并取证通过；64 位共享改动后编译链接通过、进桌面与 Settings 渲染无回归。所有结论仅来自 QEMU 合成环境，**不代表真机已验证**。

1. **桌面离屏层绘制池耗尽**：修复前 32 位串口每帧刷 `[HPD32-POOL] full`；修复后主跑 80,601 帧（`0x13AD9`）`full` 计数为 **0**，池在用字节稳态后不再单调增长。
2. **Settings → System 页信息桩值**：修复前 32 位显示内存 0 MB / CPU 1 核 / 驱动 0 条；修复后真实显示 **内存 976 MB / 处理器 1 核 / 驱动 7 条**。64 位对照页为 **CPU 2 cores / Memory 978 MB / Drivers 9**。

## 现象

- 32 位桌面运行数帧后，串口持续打印 `[HPD32-POOL] full, req=... used=... highwater=...`，离屏层回退直绘；时钟、顶栏等层宽度或位置一旦变化就重新分配。
- 32 位 Settings System 页：内存 `0 MB`、处理器 `1 核`、驱动 `0 条`；其中核数虽然数值为 1，但来源是桌面侧写死的常量桩，不是内核 SMP 账本。

## 根因

### 项 1：纯 bump 静态池 + 对池指针误释放

- `kernel/arch/x86/hpdesk32_deps.c` 的 `s_hpd32_pool` 原为 4MB BSS **纯 bump 分配器**，只增不减、没有 free 回收接口。
- `kernel/arch/x86_64/hpdesk.c` 的 `hs_layer_ensure()` 在 32 位路径下，只要层几何（w/h/x/y）任一变化，就先 `kfree(L->surf)` 再重新分配。
- 该 surface 来自静态池而非 kmalloc；对静态池指针调 `kfree()` 走不到 kheap 合法块路径（`kernel/mm/kheap.c` 按 `ptr-HEADER_SIZE` 读 magic），属**误释放**；旧块永不回收，几何一变就泄漏一块（0.7~2.7MB 量级），几帧后池顶到 `0x3FC780`，之后每帧分配失败并回退直绘。
- 复用条件原为 w/h/x/y 全部相等；时钟宽度/位置抖动、顶栏侧栏定位变化都会触发释放—重分配。

### 项 2：32 位信息源三处桩值/未回填

- `pmm64_get_stats()`（`kernel/arch/x86/gfx64_compat_ext.c`）32 位路径直接把 total/used/free 写 0。
- `smp_get_cpu_count()`（`kernel/arch/x86/hpdesk32_deps.c`）恒返回 1 并打 note，未接内核 SMP 账本。
- 驱动数走共享 `drv_get_count()`（`kernel/shared/drivers/driver_framework.c`），但 32 位启动路径从未调用 `drv_init/drv_register`，`drv_mgr.count` 恒 0。

## 修复点

### 池改为可回收分配器（`kernel/arch/x86/hpdesk32_deps.c`）

- 块头 `h32_hdr_t { total, free, next, prev }`，64 字节对齐；维护一条空闲链。
- 分配：先 first-fit 复用空闲链上足够大的块（放不下则切出剩余块），不足再从池顶 bump；空闲块不足时才打 `[HPD32-POOL] full`（诊断带 `used` 与 `highwater`）。
- 释放：块回空闲链并与物理相邻的前后空闲块合并；回收对象是静态池块，**不再走 kheap/kfree**。

### 层记录容量复用（`kernel/arch/x86_64/hpdesk.c`，`#if defined(__i386__)` 守卫内）

- `hs_layer_t` 增加 `cap_w / cap_h` 容量字段。
- 32 位路径：新尺寸不超过容量就**复用原 surface**，只更新 x/y/w/h；超过容量才把旧块交回池分配器回收、再重新分配。时钟宽度/位置抖动、顶栏侧栏定位变化不再持续消耗池。
- 64 位路径保持原样：全等比较复用，否则 `kfree + kmalloc`；整段差异在 `__i386__` 守卫内，64 位不进此分支。

### 32 位信息源回填

- `pmm64_get_stats()` 改接 32 位 PMM 账本 `mm_stats()`（`kernel/mm/pmm.c`，单位页）：total/used/free = 页数 × 4096，口径对齐 64 位 pmm64。
- `smp_get_cpu_count()` 改调 `smp_cpu_count()`（`kernel/sched/smp.c`）。**核实结论**：32 位启动路径只把 BSP 置 online、没有 AP INIT-SIPI 拉起流程，`smp_cpu_count()` 恒返回 1——这是 32 位内核真实在线核数，不是桌面侧常量桩。
- 新建 `kernel/arch/x86/drv_register32.c` 的 `drv_register_all32()`：PIT/RTC/PS/2 键盘/PS/2 鼠标/PCI/IDE 无条件登记；网卡（e1000 `8086:100E/100F/1000` 或 RTL8139 `10EC:8139`）、USB（`usb_device_count()>0`）、声卡（PCI 多媒体音频类 `0x04/0x01` 在位）按探测条件登记。在 `kernel/arch/x86/init_sequence.c` APPS 阶段 `drivers_real_init()` 之后、`#ifdef __i386__` 守卫内调用，不影响 64 位。

## 验证（QEMU 合成环境）

### 编译链接

- 64 位 `make -C kernel/arch/x86_64 -j1`：exit 0；32 位 `make -j1`：exit 0（归档 `build/make64-after2.log`、`build/make32-after2.log`）。

### 32 位池浸泡（`frames32/ser.log`，纯 PS/2 命令行，不挂 USB HID）

- `grep -ac "HPD32-POOL" ser.log` = **0**（整段日志无 full）。
- 临时探针帧序列 404 行，帧号 `0x00000001` .. `0x00013AD9`（80,601 帧）：
  - 首帧：`peak=now=highwater=0x001DF680`（1,963,648 B ≈ 1.873 MiB）。
  - 稳态（帧 `0x4D59`=19,801 起至末帧 `0x13AD9`=80,601，约 6.08 万帧）：`now=0x0020B800`（2,144,256 B ≈ 2.045 MiB）、`highwater=0x0021D8C0`（2,218,176 B ≈ 2.115 MiB），now/peak 不再单调增长。
- 时钟跨分钟：`01-settings-system-zh.png` 09:38 → `06-final-desktop.png` 09:40，期间池不增长。
- 探针为临时取证代码，**已从交付源码移除**；上述数字来自归档的探针构建镜像与日志。

### 32 位界面闭环

- System 页真实值：内存 976 MB、处理器 1 核、驱动 7 条（`frames32/01-settings-system-zh.png`）。
- 语言往返：中文 → 英文（`02-settings-system-en.png`）→ 中文（`03-settings-system-zh-back.png`）。
- 标签页往返（干净内核复跑，`frames32/ser-tabs.log`，full=0）：系统 → 面板（`08-settings-panels.png`）→ 输入（`09-settings-input.png`：中文 ZH / 每页候选 9 / 词频开）→ 系统（`10-settings-system-r3.png`）。
- 终端：F12 打开 `Hepu Terminal 32-bit (S1)`（`04-terminal.png`）。

### 64 位对照（`frames64/ser.log`、`frames64/01-settings-system.png`）

- 进桌面：`[DESKTOP64] Desktop running with mouse support`；登录空口令被拒，夹具口令 `hepu123` 后解锁。
- System 页：Kernel `64-bit SMP`、CPU `2 cores`、Memory `978 MB`、Drivers `9`；无黑块、无 UEXC/CRASH。

## 证据目录

- 归档根目录：`/home/user/Doubao/chats/38452875115179010/evidence-desk32-2026-11-30/`
  - `frames32/ser.log`（主跑探针日志）、`frames32/ser-tabs.log`（干净内核标签页往返）、`frames32/state.txt`
  - `frames64/ser.log`、`frames64/state.txt`
  - `build/`（双内核镜像与编译日志）、`tests/`（取证脚本，仓库外不入库）
- 本文档同级 `frames32/`、`frames64/` 为关键截图副本。

## 边界与未闭合项

- **仅 QEMU 合成环境**：未在真机/实机固件上验证；64 位本次只验证到解锁进桌面与 Settings System 渲染，64 位 Input 页点击与 IME 候选未在本段重测。
- **既有用户态 GPF 未定性**：`winargs.exe` 触发 `[UEXC] General Protection Fault`，`[CRASH-FRAME] eip=0x0040304B cs=0x1B ...`，`[CRASHLOG] recorded: winargs.exe`；崩溃记录后系统继续运行。干净内核复跑同样出现，属既有问题，本次改动未定位、未修复。
- 32 位长跑覆盖范围仅本次探针时长（约 8 万帧 / 75s 浸泡），未做小时级长跑；空闲链合并在长时间碎片下的表现未压测。
- 32 位单核是当前内核真实状态（无 AP 拉起流程）；若后续要在 32 位跑多 SMP，需另补 AP INIT-SIPI 启动流程，不在本次范围。
