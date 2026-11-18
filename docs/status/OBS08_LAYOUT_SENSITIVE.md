# OBS-08 32 位内核布局敏感点清单（静态排查）

- 分支：`obs08/inventory`（基线 `391e1db`，纯分析，未编译、未跑 QEMU）
- 日期：2026-11-18
- 范围：32 位 i386 镜像。仅做静态对表，供动态取证 agent 逐条验证/排除。
- 现象基线（来自 `wt-obs08/evidence-linuxhello32/investigation-trace-dbg12.log`）：
  - `linuxhello` 经 `process_create` 分出 64KB（`[KHEAP-BIG] size=0x00010000 caller=0x001A118E`）后，
    `idt vec=0xE err=0 eip=0x175B59 cs=0x8`，缺页地址 **`0x82630000`** → 毒页 → 看门狗复位。
  - 同树去掉 VFS 契约即恢复正常；结论：布局位移触发某处既有越界/错误假设，VFS 代码本身在 `pae_init` 之前无执行路径。

## 0. 产物来源与口径（先读）

| 标记 | ELF | 分支/用途 | 说明 |
|---|---|---|---|
| C（正常基线） | `wt-linuxhello32/build_v250/kernel.elf` | commit `5de0e09`（`391e1db` + OBS-07 修复），冒烟全绿 | 与失败树只差 VFS 契约补丁，**位移对比主口径** |
| B（失败代理） | `wt-vfs-contract/build_v250/kernel.elf` | `fix/vfs-contract` | 失败树 `wt-obs08` 当时尚未编出 `kernel.elf`（另一 agent 在编译），按任务约定用本产物代理 |
| A（参考） | `wt-integrate/build_v250/kernel.elf` | `integrate/verified` 后期分支 | 仅作旁证，不参与 C↔B 位移结论；它比基线多了 crash_ctx / diag-audit 等后续提交 |

> 局限：B 与 `wt-obs08`（`912cfc0` = `5de0e09` + OBS-07 修复 + VFS 契约）不是逐字节同一构建。
> 精确的 `EIP → 文件:行` 映射须待 obs08 树自己的 `kernel.elf` 出来后用 `nm`/`addr2line` 复核；
> 本清单中的绝对地址均标注来自哪份 ELF。段/符号位移结论以 C↔B 为准，两树 BSS 对象顺序与尺寸一致，可外推。

工具链：系统 `readelf/nm/objdump`（i386 静态链接、未 strip）。未重新编译，未改动任何他人 worktree。

---

## 1. 位移量化表

### 1.1 段级（C 正常 → B 失败）

| 段 | C start | C size | C end | B start | B size | B end | Δ start | Δ size |
|---|---|---|---|---|---|---|---|---|
| `.multiboot` | `0x100000` | `0x1c` | `0x10001c` | `0x100000` | `0x1c` | `0x10001c` | `0` | `0` |
| `.text` | `0x101000` | `0xd3cc2` | `0x1d4cc2` | `0x101000` | `0xd4292` | `0x1d5292` | `0` | `+0x5d0`（+1488 B） |
| `.data` | `0x1d5000` | `0x6228` | `0x1db228` | `0x1d6000` | `0x6288` | `0x1dc288` | `+0x1000` | `+0x60`（+96 B） |
| `.got` | `0x1db228` | `0x58` | `0x1db280` | `0x1dc288` | `0x58` | `0x1dc2e0` | `+0x1060` | `0` |
| `.got.plt` | `0x1db280` | `0xc` | `0x1db28c` | `0x1dc2e0` | `0xc` | `0x1dc2ec` | `+0x1060` | `0` |
| `.rodata` | `0x1dc000` | `0x27149d` | `0x44d49d` | `0x1dd000` | `0x27159d` | `0x44e59d` | `+0x1000` | `+0x100`（+256 B） |
| `.initrd` | `0x44d49d` | `0x490e8` | `0x496585` | `0x44e59d` | `0x490e8` | `0x497685` | `+0x1100` | `0` |
| `.bss` | `0x497000` | `0x5c96dbc` | `0x612ddbc` | `0x498000` | `0x5c96dbc` | `0x612edbc` | `+0x1000` | `0` |
| `.stack` | `0x612e000` | `0x4000` | `0x6132000` | `0x612f000` | `0x4000` | `0x6133000` | `+0x1000` | `0` |

要点：

- `.data` 净增 **96 B（`+0x60`）**，与任务背景"data +96B"一致；`.text` 实测净增 **1488 B（`+0x5d0`）**，
  背景记的 +1712 B 为对象级口径，二者有差，建议待 obs08 自己的 ELF 出来后按 `.text` 段重测。
- `.data` 越过 4K 边界后，其后所有段（`.rodata`/`.initrd`/`.bss`/`.stack`）整体上移 **一页 `+0x1000`**。
- **`.bss` 段尺寸两版完全相同**（`0x5c96dbc`），BSS 内部对象顺序、尺寸未变，只是整体平移一页。
- 平移量 `+0x1000` 是页大小整数倍：所有内核镜像内地址的 **mod 4K 余数不变**；凡按 4K 对齐/取页内偏移的计算，位移前后行为一致。

### 1.2 关键全局符号（C → B）

| 符号 | C 地址 | B 地址 | Δ | 备注 |
|---|---|---|---|---|
| `_end` / `__kernel_end` / `__stack_top` | `0x6132000` | `0x6133000` | `+0x1000` | 均 4K 对齐 |
| `__bss_end` | `0x612ddbc` | `0x612edbc` | `+0x1000` | **未对齐**，低 12 位 `0xdbc`，两版相同 |
| `__stack_bottom` | `0x612e000` | `0x612f000` | `+0x1000` | |
| `heap_start`（kheap 游标变量，BSS） | `0x51c1280` | `0x51c2280` | `+0x1000` | 注意：与进程 `proc->heap_start`（用户 brk）不是一回事 |
| `heap_end`（kheap 变量） | `0x39c1268` | `0x39c2268` | `+0x1000` | |
| `kheap_lock` / `kheap_peak` | `0x39c1254` / `0x39c1244` | `0x39c2254` / `0x39c2244` | `+0x1000` | |
| `formats`（binfmt 表，`0xc0` B） | `0x612a8c0` | `0x612b8c0` | `+0x1000` | 尺寸不变 |
| `proc_table`（`0xac00` B / 256 槽） | `0x5e3c500` | `0x5e3d500` | `+0x1000` | 尺寸不变 |
| `service_table`（`0x300` B） | `0x397be60` | `0x397ce60` | `+0x1000` | |
| `gdt_ptr` / `gdt_entries`（`6` / `0x30` B） | `0x113394c` / `0x1133960` | `0x113494c` / `0x1134960` | `+0x1000` | |
| `idt_entries`（`0x800` B） | `0x241d6c0` | `0x241e6c0` | `+0x1000` | |
| `mainline_irq_stack`（`0x2000` B） | `0x2a78990` | `0x2a79990` | `+0x1000` | |
| `ext2_gdt` | `0x3454de4` | `0x3455de4` | `+0x1000` | |
| `stack_top` | `0x398335c` | `0x398435c` | `+0x1000` | |

新增于 B 的数据/只读对象（C 中不存在）：`rocfg_ops`（`.data` `0x1d8a00`，`0x1c` B）、`rocfg_blob`（`.rodata` `0x2815c0`，`0x33` B），以及 `vfs_read_kernel`/`vfs_op_read_user`/`vfs_op_write_user` 等 `.text` 函数。

### 1.3 相邻关系核对

- 逐符号排序比对：`proc_table`、`formats`、`service_table`、`idt_entries`、`gdt_entries`、`mainline_irq_stack`
  各自的前驱/后继对象**两版相同**，相对间距不变；**没有出现"从不相邻变相邻"或"从相邻错开"的 BSS 对象对**。
- 关键邻接（C/B 一致）：
  - `proc_lock` → `proc_table` → `pae_mode_enabled`；
  - `fmt_count` → `formats` → `binfmt_next_cpu_limit`；
  - `semaphores` → `service_table` → `results.0` → `bench_page_buf`；
  - `idt_ptr` → `idt_entries` → `init_stats`。
- 正常树串口实测内存参数：`mem_kb=0x3FDFF`，`kern_end=0x6132000`，`heap_base=0x6132000`，
  `heap_size=0x3000000`（48MB），`heap_end=0x9132000`。失败树按 `+0x1000` 平移后预期为
  `kern_end/heap_base=0x6133000`、`heap_end=0x9133000`（待动态日志核对）。

---

## 2. 敏感点清单（按概率排序）

> 每条给出：`文件:行:函数`、失效条件、触发后果、一条即可判伪/证实的实验。
> 概率排序依据：崩溃 EIP 在失败代理 ELF 中落在 `vsnprintf` 内（见 S1），野指针 `0x82630000`。

### S1（P1）格式化输出目标缓冲 / `%s` 指针被踩成野值 —— 崩溃 EIP 落点

- **位置**：`kernel/lib/kstdio.c:45:vsnprintf()`；失败代理 ELF 中故障 `eip=0x175B59` 落在 `vsnprintf`（`0x175720` 起）内的缓冲写指令段。
- **机理**：`vsnprintf` 入口只判 `buf != NULL`（`kstdio.c:47`），不做范围/合法性校验；`buf[pos++]`（`:54/:87/:113/:123/:130/:143/:149`）
  或 `%s` 分支取到的 `str`（`:126`）若是被踩过的非空野指针，首次解引用即 #PF。
  `0x82630000 ≥ mm_phys_limit()`，被 `paging.c:360` 当 MMIO 陷阱映射毒页。
- **失效条件**：栈帧/堆块/结构体内某个 `char*` 或缓冲指针越界写后变成高位野值；随后一条 `*printf` 用它做目的缓冲或 `%s` 参数。
- **触发后果**：内核态解引用 `0x82630000` 类野址 → #PF（vec=0xE）→ 毒页 → 看门狗复位。
- **一条实验验证**：在 PF 处理路径补两个返回地址回溯（栈上回溯链），用失败树 `kernel.elf` 的 `nm`/`addr2line` 把
  EIP 与调用者解析到函数:行；确认是哪一条 `vga_printf/snprintf/serial_printf`、野值是目的缓冲指针还是 `%s` 实参，
  再回查该实参来自哪个结构字段/栈局部。

### S2（P1）kheap 首链脆弱，64KB 用户栈分配拿到坏块 / 相邻堆元数据被踩

- **位置**：
  - `kernel/mm/kheap.c:199:kheap_init()`（`heap_start = start_addr`，单一大块，`:211-215` 写首块头）
  - `kernel/mm/kheap.c:257:kmalloc()`（first-fit 遍历 `:295-313`，`split_block` `:222-237`）
  - `kernel/mm/kheap.c:376:kmalloc_aligned()`（`total = size + alignment + 8`，`:384-390`）
  - `kernel/mm/kheap.c:44:KF_POOL_BYTES`（24MB 静态兜底池 `kf_pool`，`:48-77` bump 分配）
- **背景注释自承**：`kheap.c:32-38` 记录"32 位 kheap 主链只维护 9 个节点、maxfree=0、链尾停在 heap_start+103KB，
  后面 31.9MB 再没回到链表"——主链损坏路径本就没定位干净，兜底池是绕开而非修复。
- **失效条件**：分配顺序为 slab（≤1024B，`:269-279`）→ 主链 first-fit（`:295-313`，坏 magic 即停遍历 `:300`）→
  `kf_pool` bump 兜底（`:314-…`）。`heap_base` 上移一页后，块分裂/合并的相对几何改变；既有未暴露的链损坏、
  或某块越界写踩到的相邻堆头，在新布局下落到不同的相邻块。64KB 用户栈（`USER_STACK_SIZE=65536`，`constants.h:87`）
  主链大概率分不出（见上方自承注释），实际由 `kf_pool` 静态 BSS bump 提供；但主链/slab 为更小的页目录、栈头等分配，
  其块头 `magic/size/next/prev` 若被相邻越界写污染，返回指针或后续链表即可能成野值。
- **触发后果**：返回坏指针 / 释放时按坏链回写 → 堆元数据损坏 → 下游解引用野地址（与 S1 的野值相互印证）。
- **一条实验验证**：两树各在 `process_create` 的 64KB 分配前后，dump `kheap_stats`（used/total/free）、首块
  `magic/used/size/next/prev`、链表节点数与最大空闲块；再记录该次分配的返回指针与 `kmalloc_aligned` 的 raw 指针。
  对比两树节点数/空闲块分布是否一致；若失败树首块 magic 已非 `0x48455055`，即定位堆链损坏。

### S3（P1，任务指定复核项）堆起点 4K 对齐 —— 源码层面已排除，留一条动态核对

- **位置**：`kernel/arch/x86/kernel_init.c:383`（`kern_reserve_end = roundup(__kernel_end)`）、
  `:389`（`heap_base = roundup(__kernel_end)`）；`kernel/linker.ld:50-58`（`.stack` 后 `_end = .`）。
- **复核结论**：
  - 堆起点由 `__kernel_end` 显式 `+0xFFF & ~0xFFF` 向上取整，**不依赖 `__bss_end`**；
  - ELF 实测两版 `_end/__kernel_end`（`0x6132000` / `0x6133000`）均 4K 对齐，`heap_base` 同址对齐；
  - `__bss_end` 虽未对齐（低 12 位 `0xdbc`），但全仓仅 `kernel_init.c:379-380` 以 `(void)__bss_end` 引用，
    **没有任何消费者用它算堆起点/边界**（已 grep 全仓 `__bss_end/__bss_start/_end/__kernel_end`）。
- **残余风险**：若存在未纳入 grep 的汇编/链接脚本路径按 `__bss_end` 取堆底，96B 增量可能丢掉页对齐；
  但当前链接脚本与 C 源码均未见此用法。
- **一条实验验证**：启动早期打印 `__bss_end`、`__kernel_end`、`heap_base`、`heap_end` 及各自低 12 位；
  核对 `heap_base & 0xFFF == 0`，且 `heap_base == roundup(__kernel_end)`。两树对照即可判定对齐假设是否成立。

### S4（P2）硬编码 `.text` 地址范围校验 —— 边界常量已陈旧

- **位置**：`kernel/arch/x86/syscall.c:293-296:syscall_handler()`
  `if (fn < 0x100000u || fn >= 0x1A0000u) { 判 corrupt table 并拒绝 }`。
- **失效条件**：注释假定"内核 .text 在 `0x100000-0x1A0000`"，但实测失败代理 `.text` 末端 `0x1d5292`
  （正常基线 `0x1d4cc2`），早已越过 `0x1A0000`。注册在该界限之上的合法处理函数会被误判为坏表项；
  反过来，落在窗口内的坏指针则漏过该校验。
- **触发后果**：合法 syscall 被拒（返回 -1），或坏表项通过校验后被调用跳飞。本次崩溃 EIP 在 `.text` 内，
  尚不支持"坏表项被调用"这一分支，但该界限是明确的布局敏感常量，需一并核对。
- **一条实验验证**：遍历 `syscall_table[0..SYS_MAX)`（`syscall.c:166`，`SYS_MAX=238`）打印每个 `fn`，
  标出 `<0x100000` 或 `≥0x1A0000` 的表项；结合 `nm` 确认这些地址是否为合法 `.text` 符号。

### S5（P2）硬编码镜像绝对地址 / 固定 4K 槽（诊断与统计类）

- **位置**：
  - `kernel/arch/x86/kernel.c:383-384`：早期探针直接解引用 `0x001498A0` / `0x00149800` 读"表区"，
    仅做串口输出（`[EARLY] tbl0=… ver=…`），不参与控制流；镜像平移后读到的是错位对象的字节。
  - `kernel/arch/x86/kperf.c:42:kperf`：`kperf_symbol_add(0x100000 + i*0x1000, …)`，16 个固定 4K 符号槽，
    按 1MB 起逐页铺，不随真实 `.text` 符号表走。
  - `kernel/arch/x86/kernel_core.c:30`：`kcore.buddy.start_addr = 0x100000`，统计字段写死 1MB 起点。
- **失效条件**：任何把"内核镜像内固定偏移"当绝对地址用的代码，在镜像段位移后指向错误对象。
- **触发后果**：诊断数值/性能符号错位（前两条）；统计口径偏差（第三条）。当前未见直接解引用跳飞路径，列中优先级低于 S1/S2。
- **一条实验验证**：用失败树 `nm` 核对 `0x149800/0x1498A0` 与 `0x100000+i*0x1000` 各槽当前实际落在哪个符号，
  对照正常树是否已错位。

### S6（P2）固定容量静态位图/表深 —— 按 256MB 物理内存写死，无越界钳制

- **位置**：`kernel/mm/buddy.c:37-60:buddy_bitmap_storage[]`（按 65536 页 / 256MB 手算各 order 字数）；
  `buddy.c:81-102:buddy_init()` 按实际 `total_pages` 计算各 order 字数并累加 `offset`（`:93` 切片进 `buddy_bitmap_storage`），**未对存储上限做钳制**。
- **失效条件**：若 `mem_kb` 对应的 `total_pages` 超过位图容量（>256MB RAM），高 order 位图下标越界，
  写进紧随其后的 BSS 全局。当前实测 `mem_kb=0x3FDFF`（≈255.25MB，页数贴 65536 上限），刚好未越界；
  布局位移本身不放大该容量，但它是同类"固定容量假设"里最贴边的一个。
- **触发后果**：伙伴位图越界写 → 相邻全局被踩 → 后续分配返回坏帧/坏指针。
- **一条实验验证**：`buddy_init` 打印 `total_pages`、各 order `num_blocks/字数` 与累加 `offset`（字数），
  核对 `offset ≤ sizeof(buddy_bitmap_storage)/4`；两树对照页数是否一致。
- 同类已守卫、不列为嫌疑：`kernel/mm/pmm.c:36,41` `page_table_pages[MAX_PT_PAGES=1024]` 有 count 守卫；
  `kernel/arch/x86/sys_mem.c:34,40,84,91` `user_allocs[MAX_USER_ALLOCS=256]` 索引有界；
  `kernel/fs/vfs.c:19,41,200` `fd_table[VFS_MAX_FDS=256]` 索引有界。

### S7（P3）循环上界常量与表深不一致（欠扫描，非越界写）

- **位置**：`kernel/sched/process.c:66:sched_ready_clear()` `for (i = 0; i < 64; i++)`，
  注释仍写 `MAX_PROCESSES=64`；实际 `constants.h:83 MAX_PROCESSES=256`，`proc_table[256]`。
- **失效条件/后果**：仅扫描前 64 槽，64 号以后的就绪进程不参与"是否还有同优先级进程"判定，
  可能误清就绪位图；**不构成数组越界写**，内存安全风险低，记为陈旧常量待修。
- **一条实验验证**：把循环上界改为 `MAX_PROCESSES`，观察调度位图行为是否变化（静态核对即可，无需复现崩溃）。

### S8（P3）栈上大帧 —— 实测两树最大帧 4KB，OBS-07 的 64KB 帧已消除

- **反汇编实测**（两版 ELF `objdump -d` 统计 `sub esp, imm` 帧大小）：最大栈帧均为 **4096 B**，
  16KB 内核栈（`constants.h:85 KERNEL_STACK_SIZE=16384`）内有余量。OBS-07 的
  `transcomp_mgr_t` 64KB+ 栈帧已修：`kernel/fs/transcomp.c:418-426` test7 改为直读静态 `tc_mgr`，
  失败代理中 `transcomp_selftest` 帧回到 4KB。
- **仍需留意的局部大缓冲**：
  - `kernel/net/tls_client.c:259` `uint8_t response[8192]`（8KB 局部），循环边界用 `sizeof(response)` 守卫（`:263/:267`），
    TLS 客户端不在 linuxhello 启动路径；
  - `kernel/sched/mobile_camera.c:28` `cam_bmp_buf[65578]` 是**全局 BSS**（非栈），不占内核栈。
- **一条实验验证**：动态记录内核栈水位（栈底 canary `KERNEL_STACK_CANARY`，`process.c:170-171`）；
  或对失败 ELF 重跑 `objdump -d` 帧大小表，确认无 >4KB 帧。

### S9（P3）物理地址当指针直解引用（历史 MMIO 类）

- **位置**：`kernel/drivers/e1000.c:311` 取 `pci->bar[0] & ~0xF` 为 `mmio_phys`，
  `:333` `e1000_dev.mmio_base = (volatile uint32_t *)(uintptr_t)mmio_phys`，按物理=虚拟直访假设解引用。
- **拦截现状**：`kernel/mm/paging.c:360` 对 `fault_addr ≥ mm_phys_limit()` 一律映射毒页（`:361-377`），
  即本次 `0x82630000` 的落点；`paging.c:508` 另对 `<32MB` 非内核态缺页直接 fatal。
- **失效条件**：BAR 物理址落在直映未覆盖区、或 BAR 值被踩坏，直解引用即踩野址。
- **触发后果**：与历史 e1000 踩堆同类。但本次故障 EIP 在 `vsnprintf`（S1），无证据指向网卡 BAR，列中优先级低。
- **一条实验验证**：PF 现场回溯指针来源，判断 `0x82630000` 是否等于某 PCI BAR 窗口值；若不是 BAR，则排除本类。

### S10（P3）依赖相邻布局的取巧 / 越界写邻居

- **静态核对结论**：
  - 未发现 `&a + sizeof(a)` 把两全局拼成一块、或 `(char*)&table + idx*size` 越界访问类写法；
  - BSS 邻接关系两版保持一致（见 §1.3），纯平移一页未改变谁挨着谁；
  - ELF 启动栈物理帧算术有单页内界约束：`binfmt_elf.c:415 frame_top = stack_phys + PAGE_SIZE`、
    `:430 pstr = frame_top - 512`、`:441 argv_virt = stack_page + (slot - stack_phys)`，
    字符串/auxv 均落在 `[stack_phys, frame_top)` 内。
- **残余可能**：某堆块/全局缓冲存在既有越界写，位移后踩到的邻居对象不同；这正是 S2 堆链与影子校验（§3 实验 4）要抓的。
- **一条实验验证**：见 §3 实验 4 的表影子完整性检查。

---

## 3. 给动态取证的最小对照实验清单

按"一次实验/一条日志即可判伪或证实"排序：

1. **对齐与堆起点核对**（对应 S3）：启动早期打印 `__bss_end`、`__kernel_end`、`heap_base`、`heap_end`、
   `mm_phys_limit()` 及各自低 12 位。判据：`heap_base & 0xFFF == 0` 且等于 `roundup(__kernel_end)`；
   失败树相对正常树整体 `+0x1000`。
2. **堆链健康体检**（对应 S2）：在 64KB 用户栈分配前后 dump `kheap_stats`、首块 `magic/used/size/next/prev`、
   链表节点数、最大空闲块、该次分配返回指针与 aligned raw 指针。判据：两树节点数/空闲块分布一致；
   失败树首块 magic 应为 `0x48455055`，若不符即堆链损坏。
3. **崩溃现场回溯定位野值来源**（对应 S1/S9）：PF 路径记录 `fault_addr`、`EIP`、`cs`、`err`、
   栈上两个返回地址；用失败树自己的 `kernel.elf` 解析到函数:行。判据：定位是哪条 printf 的目的缓冲/`%s` 实参成野值，
   野值来自栈局部、结构字段还是堆；并核对 `0x82630000` 是否等于某 PCI BAR。
4. **全局表影子完整性里程碑检查**（对应 S10/S2）：在 `binfmt_init` 后、`process_create` 前、段映射后三个里程碑，
   影子校验 `formats[]`（probe/load 指针 + `fmt_count`）、`proc_table[]` 槽状态、`fd_table[]`、`service_table[]`。
   判据：记录第一个被踩坏的对象及其前后邻居，反推越界写来源。
5. **syscall 表边界 dump**（对应 S4）：遍历 `syscall_table[0..237]` 打印 `fn`，标出
   `<0x100000` 或 `≥0x1A0000` 的项；判据：确认误判/漏网表项数量。

---

## 4. 已排除 / 不用重复劳动的方向

- **VFS 契约代码本身的逻辑**：在 `pae_init` 之前没有执行路径；同树去掉 VFS 即恢复正常（任务背景与既有结论）。
- **`formats[]` 被 64KB 栈帧踩穿**：OBS-07，已单独修好；失败树已带该修复，`transcomp_selftest` 实测帧 4KB。
- **64 位侧源码**：`arch/x86_64/%`、`arch/aarch64/%` 被根 Makefile 排除出 32 位镜像（`Makefile:74`），与本问题无关；
  单独放行的 `hpdesk.c/hs_ui.c/hsqml.c/l10n64.c/png64.c` 是纯软件复用，不在本次位移嫌疑内。
- **用 `__bss_end` 算堆起点**：全仓仅 `(void)` 引用，无消费者；堆起点走 `__kernel_end` 取整（S3）。
- **`proc_table` 64/256 循环越界**：`process.c:66` 是欠扫描，写不越界（S7）。
- **`crash_ctx` 表**：本分支（`5de0e09`/`obs08 repro`）不存在该符号；它是 integrate 后期分支的产物，不在 32 位失败树镜像里。
- **GDT/IDT/IRQ 栈对象被位移踩坏**：`gdt_entries`/`idt_entries`/`mainline_irq_stack` 尺寸两版不变，
  仅随整镜像 `+0x1000` 平移；表内相对布局未变。
- **PMM 页表页登记数组**：`pmm.c:36,41` 有 `MAX_PT_PAGES` 计数守卫。
- **mobile.c 一组 extern 数组**（`calc_buf/mob_toggles/al_h/al_m/al_armed/wc_name/wc_off/calls_*` 等）：
  均在 `mobile.c`/`mobile_sms.c` 有同尺寸定义，声明与定义匹配。
- **kf_pool 兜底池**：24MB 静态 BSS，bump 分配，不依赖镜像绝对地址；其内部不做链表合并。
- **ELF 解析边界**：`binfmt_elf.c:63` `phnum ≤ MAX_PHDR_LOAD(16)`、`:65` 程序头范围校验、`:105/:109` 段地址内核空间拒绝、
  `:356` 文件拷贝越界保护；静态程序头/段映射路径有界。

## 5. 未覆盖 / 局限

- 失败树 `wt-obs08` 当时未出 `kernel.elf`，失败侧地址用 `wt-vfs-contract` 产物代理；**EIP→行号** 待 obs08 ELF 构建后复核。
- 未编译、未跑 QEMU；所有段尺寸、符号地址、栈帧大小均来自既有 ELF 反汇编 / `nm`，未做源码重编验证。
- 局部大数组按"声明行 + objdump 帧大小"双通道核对；未逐一展开函数调用嵌套深度（嵌套叠加的栈峰值需动态水位确认）。
- 野指针 `0x82630000` 的**原始产生字段**未静态定位，需 §3 实验 3 的栈回溯给出。
- `.text` 实测增量（+1488 B）与背景口径（+1712 B）有差，建议以 obs08 自建 ELF 的段表为准重测。
