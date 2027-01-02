---
title: "赫普OS 性能专项规划与优先级（2027-01-01）"
status: active
sys_version: 0.69.1
updated: 2027-01-02
owner: planning
based_on: 2620ae56
---
# 赫普OS 性能专项规划与优先级（2027-01-01）

> 起因：用户提出“让我的系统快一百倍”。本文把“快”拆成可测量、可复现、可验收的主力桌面体感指标，并给出先后顺序。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源；本专项不撤销 2026-12-29“先做好主力系统”冻结，不把服务器/算力集群/分布式计算纳入队列，也不改变“对外只讲已实现且实测功能”的口径。

## 1. 目标、口径与不承诺项

- **目标**：让主力桌面（开机、桌面交互、应用启动、文件读写、exec/进程创建）的体感速度尽可能提升；最终数字以基准前后对照为准。
- **不承诺**：没有实测前不写“快 100 倍”，不拿单项微基准替代整机体感，不用 TCG 数字冒充真机/KVM 性能。
- **两条性能来源分开报告**：
  1. **执行环境**：KVM 或真实硬件相对 QEMU TCG 的差距（当前执行环境无 `/dev/kvm`，只能跑 TCG 基线）；
  2. **系统自身优化**：同环境同镜像同参数下的前后对比。
- **阶段目标**：先做到主力桌面体感 1.5–2 倍；热点路径争取 3–5 倍；若配合 KVM/真机，再按实测报告综合倍率。100 倍只作为方向，不作为未经证实的验收结论。
- **红线**：不牺牲数据安全与正确性；不跳过 `gate64`、fsck、布局审计；不触碰用户未提交的 drvupd/check32 等 WIP；未完成项必须登记 `OPEN_BUGS.md` 并同步 `ROADMAP.md`。

## 2. 性能指标与基线（P0，必须先做）

在改任何优化代码前，先建立可重复基准，每项固定镜像、内核哈希、QEMU 参数与 CPU 负载，连续 3 次取中位/p95，原始串口、qlog 与摘要归档：

| 编号 | 指标 | 口径 |
|---|---|---|
| `PERF-BOOT-01` | 开机到内核 shell / 桌面首帧 | 周期计数 + 墙钟时间，分段拆解 fs/hw/gfx/desktop |
| `PERF-DESK-01` | 桌面静止 CPU/跳帧比、拖动/缩放 p95 帧耗时、开窗延迟 | `gate64` 桌面探针 + 串口/帧统计 |
| `PERF-APP-01` | Terminal/Files/Settings/Tasks 冷启动到 READY/首帧 | 从点击/exec 到首帧提交 |
| `PERF-FS-01` | 4KB 写读、1MB 写读、100 文件目录遍历、fsync | ext2 根分区，记录耗时与块/页缓存命中 |
| `PERF-EXEC-01` | fork/wait、exec、syscall ping-pong、进程退出 | SMP2 串口探针 |
| `PERF-DEV-01` | 干净 64 位内核/用户态构建与 `gate64` 耗时 | 开发效率单列，不混入用户体感 |

- **P0 交付（初版已完成）**：新增 `tools/perf_probe.c`、`tools/build_perf_probe.sh`、`tools/build_perf_image.sh`、`tools/perf_baseline.py`；输出 `docs/status/PERF_BASELINE_2027-01-01.md` 与 `docs/status/evidence-perf-baseline-2027-01-01/`（5 轮原始日志 + `summary.json`，初版基线见第 6 节；因 TCG 墙钟波动 12–29%，未全部满足 ≤10% 门禁，仅作初版基线，不作为“有效基线”宣称）。
- **基线门禁**：同一环境 3 次波动 ≤10% 才作为有效基线；TCG 与 KVM/真机分表，禁止混算。初版基线未过全项门禁，后续优化验收需同脚本 5 轮复测中位并与本报告对照。

## 3. 路线与优先级

| 优先级 | 阶段 | 内容 | 为什么在这个位置 | 验收 | 量级 |
|---|---|---|---|---|---|
| **P0-0** | 环境确认（条件触发） | 争取 KVM/真机跑同一基准；当前无 `/dev/kvm`，不强做 | 执行环境可能是最大倍率来源，但必须与代码优化分开记账 | 有 KVM/真机时补第二张基线与前后表；没有则明确只报 TCG | S |
| **P0-1** | 基线工具与报告 | 建 `PERF-*` 六项基准，跑 TCG 基线 3 次，写瓶颈排名 | 没有基线就会把时间花在“看起来慢”的地方 | 报告 + 原始证据 + 可复现命令；至少识别 top 3 热点 | S/M |
| **P1-1** | 桌面渲染快路径 | 先做基线确认的渲染热点：壁纸按分辨率/布局/主题预缩放缓存；拖动/缩放脏区边带；避免逐帧全屏拷贝/逐像素缩放；保持静止 1% 跳帧优势 | 桌面交互是用户最直接体感，且 R0/R4 已有明确尾项 | 拖动/缩放 p95 帧耗时下降 ≥30%；静止 CPU 不回退；`gate64 desktop` PASS | M |
| **P1-2** | 应用冷启动与 exec（**当前 P1 首位**） | 初版基线实测 `HepuCJK.ttf` 每个应用进程重新解析，占 Terminal 冷启动中位 439/1062 ms（约 41%）；先做字体解析单次/共享或内置预解析缓存，再拆 READY→COMMIT 约 354 ms；exec 64KB 私有栈整块拷贝仅在证实为热点后优化，必须保留嵌套 exec 安全门禁 | 开应用“点下去等多久”是最大体感，且字体解析是当前最大单点；不能靠砍安全检查换速度 | Terminal/Files/Editor 冷启动中位数下降 ≥25%；`gate64 shell/desktop` PASS | M |
| **P1-3** | 文件 I/O 与 ext2 | 多扇区 PIO/批量传输、写回与 flush 批量化、目录/块缓存热点、减少同步等待；保留 fsck/元数据守卫/掉电边界 | 开机、应用启动、保存文件都吃 I/O；Ata PIO 与同步 flush 是已知慢路径候选 | 4KB/1MB 写读与 100 文件遍历中位数提升 ≥30%；`e2fsck` 与元数据守卫 PASS | M/L |
| **P1-4** | 启动/日志/调度热路径 | 默认 quiet 日志审计、串口批量输出、去掉热路径同步打印；确认 idle hlt、输入轮询、timer tick 无忙等 | 低风险高收益，QEMU 下串口输出尤其贵，但必须由基线定位 | 开机周期/时间下降 ≥15%；桌面响应不回退；`gate64 shell/desktop` PASS | S/M |
| **P2-1** | 内存/VMA/页缓存结构优化 | 按基线决定是否推进：按需分页/文件页缓存/mmap COW、减少 fork/exec 页复制、减少进程表线性扫描与锁竞争 | P1 榨干后再动结构，避免大改掩盖真实收益 | 目标场景内存拷贝/页故障/锁等待明显下降；长跑与门禁无回归 | L |
| **P2-2** | 合成器结构优化 | 面板毛玻璃/阴影缓存、damage 区域细分、减少重复混合与重绘；只对脏区做模糊 | 若 P1-1 后渲染仍占大头再启动 | 重绘面积/帧耗时继续下降；100%/200% 与中文场景无视觉回归 | M/L |
| **P3-1** | 软件渲染与存储深度优化 | 壁纸缩放/混合循环优化（SIMD/整数快路径）、存储传输批量化实测、必要时利用现有 AHCI 路径 | 收益依赖硬件/负载，排在 P1/P2 后 | 对应微基准提升且整机体感不回归；真机/KVM 另表 | L |
| **P3-2** | 开发/门禁速度 | 并行构建、增量/分层回归、测试夹具缓存 | 提开发效率，不算用户体感成绩 | 干净构建与常用门禁耗时下降，不跳过必跑项 | S/M |

## 4. 执行顺序规则

1. **先测后改**：每项先留修复前基线，再改源码；改后同环境复测并保留 `gate64 shell/desktop`、fsck/元数据守卫、布局审计与串口证据。
2. **按瓶颈插队**：P0-1 报告出来后，若实际 top 热点不是 P1-1/P1-2 的假设项，允许在 P1 内按实测排名换序；但不得跳过 P0-1。
3. **数据安全优先**：若出现新的 P1 数据安全/崩溃缺陷，暂停性能优化先修；不把已知缺陷藏在性能改动里。
4. **单项止损**：一项优化 2 天没有可复现收益或引入回归，回退并记录到 `OPEN_BUGS.md`（现象/根因/证据/下一步），不硬堆。
5. **对外口径**：只写“在何种环境、何种基准、前后各多少”的实测数字；不写“整体快 100 倍”除非完整基准确实支持。

## 5. 明确不做

- 不把服务器/算力集群/分布式计算拉回当前队列。
- 不用关闭日志/跳过校验/放松锁/删功能冒充性能优化。
- 不在没有 KVM/真机的 TCG 环境上宣称真实硬件性能。
- 不触碰用户 WIP（drvupd、`tools/check32.sh`、`syscall64_full.c` 等）；涉及这些文件的热点先登记，等 WIP 收口。

## 6. 当前状态

- 2027-01-01：规划完成并启动 P0。已完成初版 5 轮 TCG 基线，报告 `docs/status/PERF_BASELINE_2027-01-01.md`，证据 `docs/status/evidence-perf-baseline-2027-01-01/`。
- 初版基线中位：开机 2527.8 ms（`net` 区间 239M cycles 占 44%，需细分）；Terminal/Files/Editor 冷启动 1061.8/1202.5/1039.0 ms；其中 `HepuCJK.ttf` 解析 439 ms 为最大单点；100 文件创建写关闭 2179 ms、1MB 写 463 ms。
- 5 轮墙钟波动 12–29%，未全部满足 ≤10% 门禁；本报告定位为初版基线（TCG 噪声偏大），同环境对照以 5 轮中位为准。
- 2027-01-01 后续：P1-2 首项已实施并验收——`ext2_64.c` 块缓存 64→512 槽（2MB 堆）让 678KB `HepuCJK.ttf` 常驻，5 轮中位 Terminal 1061.8→641.2ms（-39.6%）、Files 1202.5→873.4ms（-27.4%）、Editor 1039.0→862.4ms（-17.0%，受第三窗口阴影约 460–500ms 拖累）；`gate64 shell/desktop smp2` PASS；记录 `docs/status/PERF_OPT_EXT2CACHE_2027-01-01.md` 与 `docs/status/evidence-perf-opt-ext2cache-2027-01-01/`。
- 2027-01-01 后续 2：P1-3/P1-2 读路径已实施——共享 ext2 算法支持物理连续块批量读（最多 31 块/124KB，直接单扇区/间接映射复用）、ext2 批量回调直读多扇区并填块缓存、blk_cache 连续缺失扇区合并；5 轮中位 1MB 顺序读 208→179ms（-13.9%）、串口 `exec udesk64.elf → read 421584` 280→192ms（-31.4%）、exec hello ×8 537→509ms（-5.2%）；开机 2383→2388ms、Terminal 641→626ms、Files 873→910ms、Editor 862→817ms 均在 TCG 波动内（Files/1MB 写 +4~11% 噪声）；11 项数据完整性 FNV-64 与宿主一致、`gate64 shell/desktop smp2` PASS；记录 `docs/status/PERF_OPT_READBATCH_2027-01-01.md` 与 `docs/status/evidence-perf-opt-readbatch-2027-01-01/`。
- 2027-01-01 后续 3：P1-3 写路径已实施——`ext2_64_write_file_offset_inner()` 单/双/三级间接表改为 dirty 延迟到本次 write 结束刷盘（按 数据块→低层间接表→高层间接表→位图/GDT→inode 顺序；切换间接表索引前先刷旧表），单级间接区 1MB 写间接表落盘由约 1952 扇区降到约 128 扇区；同时核实并修复 64 位 `ide_ext2_sync()` 空实现（新增 `ide64_flush_cache()`，SYS_FSYNC 真实发 IDE FLUSH CACHE）。5 轮中位 1MB 写 455→281ms（-38.2%，相对 512 槽缓存版 411ms -31.6%）；开机 2388→2386ms、Terminal 626→595ms、Files 910→886ms、Editor 817→854ms、1MB 读 179→213ms、100 文件创建 1981→1933ms/删除 561→667ms 均在 TCG 波动内（读/删路径未改，噪声）；`verify_big.c` 1MB+10MB（2560 块，跨两张二级间接表）读回哈希一致、11 文件哈希一致、根分区 `e2fsck -fn` clean；`gate64 shell/desktop smp2` PASS；记录 `docs/status/PERF_OPT_WRITEMETA_2027-01-01.md` 与 `docs/status/evidence-perf-opt-writemeta-2027-01-01/`。
- 2027-01-01 后续 4：P1-1 首帧软阴影热路径已实施——`desk_shell.c` 的 3 遍盒式模糊用 Q32 倒数乘法消除逐像素 64 位除法，垂直滑窗改行优先 `colsum` 连续访问，阴影黑色混合用精确无除法 `/255`；同会话 5 轮中位 Editor 574.4→294.3ms（-48.8%，READY→COMMIT 435→153ms、掩膜计算 372→98ms -73.7%）、Terminal 412.0→250.8ms（-39.1%）、Files 603.4→383.9ms（-36.4%）、开机 1539.1→1402.0ms（-8.9%）；1024×768 screendump 前后逐像素 `diff_pixels=0`；`gate64 shell/desktop --smp 2` 双 PASS；记录 `docs/status/PERF_OPT_SHADOW_2027-01-01.md` 与 `docs/status/evidence-perf-opt-shadow-2027-01-01/`。
- 2027-01-02 后续 5：P1-4 IDE PCI Bus-Master DMA 已实施——`ide64.c` 对 PIIX3/PIIX4 兼容控制器、`count>=2` 的读写启用 BMDMA（PRDT 逐页翻译，不假设缓冲区物理连续；失败清状态置 `g_bm_ok=0` 后软复位走 PIO；未识别控制器保持 PIO）；同会话 5 轮中位 1MB 写 377→100ms（-73.5%）、1MB 读 268→43ms（-84.0%）、100 文件创建+写+关 2539→1356ms（-46.6%）、删除 933→207ms（-77.8%）、开机 2533.2→1941.8ms（-23.3%）、Terminal/Files/Editor -31.5%/-27.1%/-17.4%，未触盘 `getpid`/`forkwait` 稳定；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean、`gate64 shell/desktop --smp 2` 双 PASS、CI qemu_smoke/P1-5 smoke PASS；记录 `docs/status/PERF_OPT_IDE_DMA_2027-01-02.md` 与 `docs/status/evidence-perf-opt-ide-dma-2027-01-02/`。
- 2027-01-02 后续 6：P1-2 ELF 页映射 / fork 地址空间复制 / 内核拷贝原语已实施——`lib64.c` 的 `memcpy`/`memset` 改为 64 位字循环（每次 64B，`rep movsb/stosb` 在 TCG 下仍逐字节 helper），`elf64.c`、`user_process.c`（exec 页映射/PIE 头段/map_extra/module PT_LOAD/vDSO 清零）、`user_aspace64.c`（fork 4KB 页深拷贝/2MB 大页拆分）改调内核原语；同会话 5 轮中位开机 1342.5→1110.3ms（-17.3%）、Terminal/Files/Editor 241.7/374.2/295.2→191.6/230.3/232.1ms（-20.7%/-38.5%/-21.4%）、1MB 写/读 60/31→32/10ms、100 文件创建/删除 1010/112→268/61ms、openreadclose 528→181ms、`forkwait` 473→408ms（-13.7%）、`exec_hello` 388→374ms、`getpid` 3→3ms；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean、`gate64 shell/desktop --smp 2` 双 PASS、CI qemu_smoke/P1-5 smoke PASS；记录 `docs/status/PERF_OPT_EXECCOPY_2027-01-02.md` 与 `docs/status/evidence-perf-opt-execcopy-2027-01-02/`。
- 2027-01-02 后续 7：P1-2 ELF 装载双缓冲消除已实施——新增 `elf64_prepare_direct()`，对无 `PT_INTERP`/`PT_DYNAMIC` 的原生 `ET_EXEC` 跳过 `elf64_load_biased()` 的整块 kmalloc/清零/拷贝，`uproc_loader64.c` 将 `img.loaded` 留空，`user_process.c` 的 `create_user_page_table_ex()` 直接从 `raw_elf` 的 `PT_LOAD` 建用户页（BSS/页尾空洞只清零一次，仍按 `p_flags` 设 W^X）；PIE/解释器/动态重定位镜像保持原路径。同会话 5 轮中位开机 1117.8→1055.1ms（-5.6%）、Terminal/Files/Editor 202.9/243.2/259.6→191.5/224.7/232.5ms（-5.6%/-7.6%/-10.4%）、`openreadclose` 179→169ms、`forkwait` 421→420ms、`exec_hello` 374→371ms、1MB 写/读 30/11→30/11ms；串口 ELF 装载+映射子区间 UDESK 27→20ms、Files 27→12ms（-55.6%）、Editor 5→4ms；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI qemu_smoke/P1-5 smoke PASS；记录 `docs/status/PERF_OPT_ELFDIRECT_2027-01-02.md` 与 `docs/status/evidence-perf-opt-elfdirect-2027-01-02/`。
- 2027-01-02 后续 8：P1-4 `net` 启动子区间细分 + P1-2 ext2 块缓存重复初始化修复已实施——临时 `[BOOTSUB]` 标记测得 `net` 阶段内 `ext2_64_init()` 占 29/42ms；根因为 init 开头手写 512 次 `kmalloc(4096)` 后 `ext2_cache_init()` 又分配 512 次并覆盖 `data` 指针（每次启动泄漏 2MB 堆）。删除重复循环并让 `ext2_cache_init()` 只对 `data==NULL` 槽位分配后：同会话 5 轮中位 `net` 阶段 107.6→73.9M cycles（-31.3%）、串口 `fs`→`net` 墙钟 42→28ms（-33.3%）；开机 1055.1→1062.3ms、Terminal/Files/Editor 191.5/224.7/232.5→193.8/226.0/232.6ms 均在 TCG 噪声内，`openreadclose` 169→160ms、100 文件 259/51→256/50ms；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI qemu_smoke/P1-5 smoke PASS；记录 `docs/status/PERF_OPT_EXT2DUP_2027-01-02.md` 与 `docs/status/evidence-perf-opt-ext2dup-2027-01-02/`。
- 2027-01-02 后续 9：P1-4 启动早期事件日志/时间源解除 20ms 惰性 TSC 标定已实施——临时 `[BOOTSUB]`/周期标记把 `event_log_platform_init64()` 首次 emit 的约 21ms 追到 `event_log_clock64()→pit64_get_ticks()→tsc64_get_ms()` 的首次 PIT ch2 20ms 标定窗口；只改事件日志时钟后首个 `pit64_get_ticks()` 又移到 `services_start_boot()` 的 `svc_now_ticks()`。修复为删除惰性 PIT2 标定、改由 APIC 定时器校准的 HPET/PIT2/PIT ch0 窗口顺带写 `g_tsc_per_ms`，`hpet64_get_ms()` 早期失败可重试，事件日志直接读 TSC。5 对交替顺序 TCG SMP2：`cores` 周期 68.83→16.60M cycles（-75.9%）、`Kernel booting`→`[BOOT] cores` 墙钟 26.0→6.0ms（-20.0ms/-76.9%）、全启动阶段周期合计 409.7→345.5M（-15.7%）；整机墙钟与三应用冷启动落在宿主噪声内，不宣称整机百分比；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI smoke/P1-5 PASS；记录 `docs/status/PERF_OPT_TSCCALIB_2027-01-02.md` 与 `docs/status/evidence-perf-opt-tsccalib-2027-01-02/`。
- 2027-01-02 后续 10：P1-4 IDE 从盘空槽探测快速失败已实施——`[BOOT] security`→`[BOOT] fs` 增量中位 42.04M cycles/16ms，根因是 `ide64_identify()` 对无设备从盘发 `IDENTIFY` 后状态恒为 `0x00`，旧循环空转 100000 次 `inb` 等 `DRDY` 才超时（TCG 约 10–12ms）。`ide64.c` 命令后先 `ide_delay_400ns()` 再判状态 `0x00`/`0xFF` 立即返回 `-1`，主盘/DMA/扇区读写与旧循环保留；5 对交替顺序 TCG SMP2：`fs` 周期 42.04→10.10M cycles（-76.0%）、`security→fs` 墙钟 16→4ms（-12ms/-75.0%）、全启动阶段合计 375.95→319.14M cycles（-15.1%），整机/三应用/IO 墙钟在宿主噪声内不宣称固定倍率；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI smoke/P1-5 PASS；干净构建内核 1,071,992→1,072,056 B（+64B）、告警 26/3 一致；记录 `docs/status/PERF_OPT_IDE_FASTFAIL_2027-01-02.md` 与 `docs/status/evidence-perf-opt-ide-fastfail-2027-01-02/`。
- 2027-01-02 后续 11：P1-4/P1-2 ext2/blk 缓存槽批量池化已实施——临时 `[BOOTSUB]` 诊断把 `net` 阶段中的固定开销定位到 `ext2_cache_init()`（11.94M cycles）和 `e2_gdt` 内首次触发的 `blk_cache_alloc_slots()`（14.13M cycles）：两者在 `kheap64.c` first-fit 线性堆上分别逐槽执行 512×`kmalloc(4096)` 与 256×`kmalloc(512)`，每次扫描累计成 O(N²)。`ext2_64.c` 改为一次 2MB 连续池切片（失败回退逐槽 `kmalloc`），`blk_cache64.c` 改为一次 128KB 数据池切片；淘汰/读写/落盘逻辑未改。5 对交替顺序 TCG SMP2：`net` 阶段 111.23→83.13M cycles（-25.3%）、串口 `fs→net` 42.0→32.0ms（-10.0ms/-23.8%）、全启动阶段合计 328.61→302.46M cycles（-8.0%）；开机/三应用/IO 处于 TCG 噪声内；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`tools/fs_conform.sh` PASS（并修复其 clean 构建 `grep error` 误命中 `kunit_error_boundary.c`）、`gate64 shell/desktop --smp 2` 双 PASS、CI smoke/P1-5 PASS；内核字节数持平 1,072,056 B、告警 26/3 一致；记录 `docs/status/PERF_OPT_CACHEPOOL_2027-01-02.md` 与 `docs/status/evidence-perf-opt-cachepool-2027-01-02/`。
- 2027-01-02 后续 12：P1-4 APIC 定时器 HPET 标定窗口缩短已实施——临时 `[BOOTSUB]` 诊断把 `security` 阶段中的 45.04M cycles（`smp_timer`，占该阶段约 45%）定位到 `apic64_calibrate_timer_inner()` 的 HPET 5ms+10ms 双窗口忙等（共 15ms）。`kernel/arch/x86_64/apic64.c` 把 HPET 双窗口改为 2ms+4ms，保留双窗口互校/20% 门限/`g_tsc_per_ms` 顺带标定与 PIT2 5ms+20ms/PIT ch0 后备路径。5 对交替顺序 TCG SMP2：`security` 阶段 85.48→62.02M cycles（-27.4%）、串口 `hw_driver→security` 墙钟 31.0→22.0ms（-9.0ms/-29.0%）、全启动阶段合计 227.64→205.76M cycles（-9.6%）；开机/三应用/IO 处于 TCG 噪声内不单独归因；10 轮 `tick_hz` 均在 20% 内且 `src=HPET`，verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI smoke/P1-5 PASS；内核 1,072,056 B 持平、告警 26/3 一致；记录 `docs/status/PERF_OPT_APICCAL_2027-01-02.md` 与 `docs/status/evidence-perf-opt-apiccal-2027-01-02/`。
- 2027-01-02 后续 13：P1-4 PS/2 控制器配置字节读取避免键盘抢占已实施——`[BOOTSUB]` 已定位 `app_framework` 中 `mouse_cfg` 12.88M cycles（`m_cfg_waitout` 12.13M）；临时诊断 `[BOOT] PS2DIAG cfg timeout irq_delta=0x1 status=0x1C` 确认 `PS2_CMD_READ_CONFIG` 的响应 bit5=0 被已启用的键盘 IRQ1/1ms tick `keyboard64_poll()` 当扫描码读走，导致 `ps2_wait_output()` 空转 100000 次超时。`keyboard64.c` 导出共享 `g_kbd_lock` 的 `keyboard64_ps2_lock/unlock()`（irqsave），`ps2mouse64.c` 用它包住配置读改写序列，保留超时后备与鼠标初始化其余步骤。5 对交替 TCG SMP2：`app_framework` 阶段 38.62→27.10M cycles（-29.8%）、串口 `sys_service→app_framework` 墙钟 15.0→11.0ms（-4.0ms/-26.7%），全启动阶段合计 170.32→165.71M（-2.7%，其他阶段噪声抵消）；开机/三应用/IO 在 TCG 宿主波动内不归因；verify_big 1MB 分块/10MB/11 文件哈希一致、`e2fsck -fn` clean（173/7832）、`gate64 shell/desktop --smp 2` 双 PASS、CI smoke/P1-5 PASS；内核 1,072,056→1,072,184 B（+128 B）、告警 26/3 一致；记录 `docs/status/PERF_OPT_PS2CFG_2027-01-02.md` 与 `docs/status/evidence-perf-opt-ps2cfg-2027-01-02/`。
- 下一步（按实测）：`app_framework` 剩余 `process64_init` 约 5.4M、`user_process_init+cred_selftest` 约 7.4M、`keyboard64_init` 约 3.0M、`drv_register_all64` 约 4.3M、NIC 初始化约 3.0M；`security` 中 `smp_start_single_ap` 规范等待（约 17.8M cycles，需谨慎评估时序）与 `smp_ipi` 自检约 6M；`net` 剩余 `gfx_ttf` 约 36–39M（待细分子项）与 `ext2_64_init` 的 CONFORM64 写读约 17M（受 `FS_CONTRACT.md` 约束）；`fs` 剩余约 10.1M cycles（master IDENTIFY、AHCI/USB 探测、seccomp/ELF init 等）；BSS 清零/逐页建页表批量化或零页、fork 深拷贝页表/COW、P1-2 剩余 Settings/Tasks 冷启动自动化、P1-3 剩余（目录/位图、批量数据写与 flush 频率评估、ext2 缓存哈希）、P1-1 其它子项（拖动/缩放脏区边带、壁纸预缩放/毛玻璃缓存）；AHCI DMA 与故障注入另立评估。每项 5 轮同脚本对照并过 `gate64`/fsck，失败回退登记 `OPEN_BUGS.md`。
