---
title: 代码卫生检查与静态门禁复核（2026-12-28）
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: quality
source_of_truth: kernel/arch/x86_64/Makefile
---

# 代码卫生检查与静态门禁复核（2026-12-28）

> 范围：第六轮“继续校对，随便检查项目的代码卫生”。本轮只做只读检查与三个低风险工具/构建脚本修补，
> **未修改产品源码、未动未提交的 drvupd WIP、未构建新镜像、未跑 QEMU**。当前工作区本来就带有用户未提交的
> drvupd WIP（`SYS_DRIVER_REPO_FETCH 270`/`SYS_MAX 271`），所有检查均在该工作区上进行；提交只包含本轮的
> 工具/文档改动，WIP 原样保留。

## 1. 检查结果总览

| 检查项 | 命令/范围 | 结果 |
|---|---|---|
| Shell 全量语法 | `tools/**/*.sh` 130 个 `bash -n` | 全部通过 |
| Python 全量语法 | `tools/**/*.py` 106 个 `compile()` | 全部通过 |
| 系统调用号唯一性 | `python3 tools/check_syscall_unique.py` | `[SYSCALL-GUARD] OK: native=185 aliases=127 unique` |
| 图形边界 | `bash tools/check_gfx_boundary.sh` | 全部 pass |
| VFS ops 契约 | `bash tools/check_vfs_ops.sh` | 0 违规，ops 均为 `const` |
| 引导布局单一真源 | `python3 tools/check_boot_layout.py` | rc=0，常量一致（含 WIP 后的构建参数） |
| Stage2 PT vs 内核 BSS | `python3 tools/check_stage2_bss.py` | 修正脚本后 6/6 PASS（见 §2.1） |
| IME 字形覆盖 | `python3 tools/check_ime_glyphs.py` | OK（词库汉字 3769、`font_cjk_big` 码点 3789、点阵覆盖 3769/3769） |
| 系统调用文档同步 | `python3 tools/gen_syscall_doc.py --check` | PASS（含 WIP：registered=155 semantic=114 external=39 enotsup=2） |
| 空白/冲突标记 | `git diff --check` | rc=0 |
| 64 位内核增量构建 | `make -C kernel/arch/x86_64 -j2` | 已是最新，0 error / 0 warning；`__bss_start=0x00205000`、`__bss_end=0x02f97d80`、`kheap_memory=0x00da1000`（32 MB，结束 0x02da1000） |
| 用户态增量构建 | `make -C user -j2` | 已是最新，0 error / 0 warning；`user/build/udesk64.elf`、`user/build/drvupd.elf`（WIP）存在 |
| 布局审计 | `python3 tools/audit_layout.py --no-write` | 修正脚本后 errors=0（见 §2.2/§2.3） |
| 代码质量粗扫 | `python3 tools/code_quality.py` | 旧版全 `kernel/**/*.c` 粗正则共 3231 项（噪声高，**不可直接当门禁**，见 §3.2）；2026-12-29 已修复关闭：限定 64 位 188 C 文件、硬规则 0 + 趋势 180，证据 `docs/status/evidence-fix-toolquality-2026-12-29/` |
| 64 位编入源码专项扫描 | 按 `kernel/arch/x86_64/Makefile` 解析出的 188 个 C 源（`boot_guard.c` 按 vpath 取 `kernel/arch/x86`） | 仅 1 处 TODO；危险字符串族调用 45 处静态命中（见 §3.3） |

## 2. 本轮直接修复（3 项）

### 2.1 `tools/check_stage2_bss.py` 过期硬编码导致规则 2 误报

- **现象**：对本轮工作区产物运行该脚本，规则 1/3/4/5/6 PASS，规则 2 FAIL：
  `PT_BASE 0x2f00000 在 BSS 范围内 (BSS end = 0x2f97d80)`。
- **根因**：`stage2_64.S:1684` 在 S2e（commit `81fa24f8`）已把 `.equ PT_BASE` 上移到 `0x3100000`、低/高映射扩到
  `25×2MB=50MB`，`tools/boot_layout.env` 也已是 `STAGE2_PT_BASE=0x3100000`；但 `tools/check_stage2_bss.py`
  顶部仍写 `PT_BASE=0x2F00000`、`PD_ENTRIES=24`（48MB），未随 S2e 同步。**这是门禁脚本过期，不是当前内核真实
  越界**；真实页表区在 49MB，BSS 结束 47.6MB，有约 1.4MB 余量。
- **修复**：更新脚本常量为 `PT_BASE=0x3100000`、`PD_ENTRIES=25`（覆盖 50MB），并新增运行时交叉校验：
  读取 `tools/hepboot/x86_64/stage2_64.S` 的 `.equ PT_BASE` 与 `tools/boot_layout.env` 的 `STAGE2_PT_BASE`，
  与脚本常量不一致即报错。修复后 6 条规则全 PASS。

### 2.2 64 位 Makefile 的 `boot_guard.c` 路径靠 vpath 兜底

- `kernel/arch/x86_64/Makefile` 原写 `$(KERNEL_DIR)/../arch/x86/boot_guard.c`，字面解析到仓库根
  `arch/x86/boot_guard.c`（不存在），实际靠 `vpath %.c ... $(KERNEL_DIR)/arch/x86` 按 basename 找到
  `kernel/arch/x86/boot_guard.c` 才编过，导致 `audit_layout.py` 报 `missing-on-disk`。
- 已改为真实路径 `$(KERNEL_DIR)/arch/x86/boot_guard.c`；文件存在，布局审计磁盘缺失降为 0。

### 2.3 `tools/audit_layout.py` 未跟上 S4 的 32 位专属文件事实

- **现象**：运行默认模式报 7 个 ERROR：6 个 `shared-only-32`（`kernel/shared/desktop/{desk_hpdesk,hpdesk,hs_apps,hs_simple_apps,hs_ui,hsqml}.c`）+ 1 个上述 `missing-on-disk`。
- **根因**：S4 起 64 位内核停编 hpdesk 及其配套 UI，这 6 个文件按设计只保留给 32 位内核/外观基线，不是“两侧共用模块”；脚本仍按“shared 必须双侧编入”一律报错。
- **修复**：新增显式常量 `S4_32_ONLY_SHARED` 列出这 6 个文件，从 ERROR 中剔除并在报告里以说明列出；其他未登记的 shared 单边缺失仍按 ERROR 处理。配合 §2.2 后 `errors=0`（保留 2 条 INFO 平行实现：`boot/acpi.c`、`sched/smp.c`）。
- **工具提示**：该脚本默认会把报告写到 `docs/status/evidence-layout-2026-11-26/layout-audit-report.md`（历史证据文件）；只检查不改证据时请用 `--no-write`，需要更新报告再用 `--out` 或默认写。

## 3. 已登记待办（未在服务代码上改动，全部为 P3）

### 3.1 `OPEN-TOOL-CONCURRENCY-01`：测试脚本残留全局 `pkill` 与固定 `/tmp` 路径（非 WIP 部分已于 2026-12-29 修复关闭，证据 `docs/status/evidence-fix-toolconc-2026-12-29/README.md`）

- `tools/check32.sh:9,34`（该文件本身处于未提交 WIP，本轮不碰）、`tools/regress32.sh:34` 使用
  `pkill -9 -x qemu-system-i386`；`tools/regress_linux.sh:39,54` 使用 `pkill -9 -x qemu-system-x86`。
- `tools/check32.sh` 还固定 `/tmp/c32.qmp`、`/tmp/c32.ser`（无每次运行的唯一命名/清理）。
- 与 `docs/status/VM_INSTANCES.md` 的硬规则冲突：禁止全局 pkill、应按本次启动的 pid 精确回收；并发或宿主另有 QEMU 时会误杀/串文件。
- 下一步：WIP 收口后统一改为记录子进程 pid 并按 pid 终止、`mktemp -d` 独立目录；改完做并发两路实跑验证。
- **2026-12-29 收口**：9 个非 WIP 脚本 + 同模式新发现 `tools/start_qemu.sh` 已全部改为 `mktemp -d` 独立目录、删除全局 `pkill`/`pgrep`/`killall`、按自身 `$!`/pidfile 精确回收；`mini_nat_proxy.py` 支持动态端口/独立日志，`vgaread.py` 支持 monitor 参数；`run_hepu.sh` 截图改 Python socket 不再挂起；`ext2_meta_guard.sh` 修正 `debugfs clrb`→`freeb`。10 脚本静态扫描 0 命中、两路并发实跑 4 组全 PASS + 同名 QEMU 哨兵存活（证据目录见上）。WIP `tools/check32.sh` 按红线未触碰，残留另立 `OPEN-TOOL-CONCURRENCY-CHECK32-01`；修正注入后暴露的 32 位 `ext2_meta_guard` 失败另立 `OPEN-TOOL-METAGUARD-01`（均 P3）。

### 3.2 `OPEN-TOOL-QUALITY-01`：`tools/code_quality.py` 噪声过高，不能作为门禁（已于 2026-12-29 修复关闭，证据 `docs/status/evidence-fix-toolquality-2026-12-29/README.md`）

- 当前扫描全部 `kernel/**/*.c`（含 32 位历史源码与旧路径），且使用粗正则：本轮输出魔法数字 2740、缓冲区风险 473、TODO/FIXME 18、总计 3231 项。
- 大量命中为数组大小/常量/结构体字段赋值等正常写法，不具备可操作性。
- 下一步：限定到 64 位 Makefile 实际编入清单，消除注释/宏/static 常量误报，拆分为可门禁的硬规则与仅供参考的趋势报表；在此之前只在报告引用，不接入构建阻断。

### 3.3 `OPEN-HYG-STR-01`：64 位编入源码的 1 处 TODO 与 45 处危险字符串族静态命中

- TODO/FIXME 仅 1 处：`kernel/arch/x86_64/hsservices.c:449` `/* TODO: 检查文件mtime变化 */`（服务列表实时性相关，未确认是否影响功能）。
- `strcpy/sprintf/gets/strcat` 静态命中 45 处：`kernel/sched/services.c` 23、`ext2_64.c` 7、`kernel/kunit/kunit_fs.c` 5、`vfs64.c` 2、`shell_cmd_admin64.c` 2、`taskmgr64.c` 2、`kunit_tests.c` 1、`lib64.c` 1、`drv_mgr64.c` 1、`hs_systools64.c` 1。
- 抽查 `services.c` 多为向定长 `name/description/depends` 字段写字符串字面量；`ext2_64.c` 有 `strcpy(new_name, slash+1)` 等目标为路径片段缓冲区的写法。**静态命中不等于已确认溢出**；需逐一核对源/目标长度、路径最大长度与调用约束后再决定是否修。
- 用户态（含未编入 64 位主线的历史/Linux 应用）另有 74 处同类命中（`smtp_client` 20、`user/libhepu/time.c` 11、`ftp_client` 9、`pop3_client` 8、`cJSON` 6 等），本轮未逐项审。
- 下一步：先用编译期 `-D_FORTIFY_SOURCE`/`-Wstringop-overflow` 或 ASan 夹具筛真实越界，再按文件逐个收口；未确认前不改逻辑。

## 4. 本轮边界与未覆盖

- **未跑 QEMU/镜像重建**：本轮只做静态/工具/增量构建检查；`docs/status/evidence-verify-head-2026-12-28/` 是此前干净 HEAD 的实跑证据，不代表含 WIP 的当前工作区已重新启动验证。
- **未重新从 clean 构建**：`make -C kernel/arch/x86_64` 与 `make -C user` 均为“nothing to be done”的增量状态，不能替代 clean build；改动仅涉及 64 位 Makefile 中一个已有源文件路径，编译目标仍为已存在的 `boot_guard.o`。
- **未验证**：32 位内核与 `check32.sh` 路径、Legacy/MBR 单镜像、`tools/release_build.sh`、真机 UEFI、drvupd WIP 的提交资格。
- 本轮未新增产品功能、未修改内核/用户态 C 代码；所有未决项均已按用户规则登记到 `docs/status/OPEN_BUGS.md` 并同步 `docs/planning/ROADMAP.md`。

## 5. 续查（同日第二轮，2026-12-28）

用户要求“继续检查”。本轮在 `git archive 454d8c1e` 的干净临时副本做从零构建（不含 drvupd WIP），并继续做静态扫描；
**仍未改产品源码、未跑 QEMU**。

### 5.1 干净构建与告警实况（修正上一节的增量印象）

| 目标 | 结果 | 产物 |
|---|---|---|
| 64 位内核 `make -C kernel/arch/x86_64 -j2` | rc=0，0 error / **26 warning** | `hepu-kernel64.bin` 1,064,952 B，sha256 `0a3db8b5…2cb2e` |
| 用户态 `make -C user -j4` | rc=0，0 error / **3 warning** | `user/build/udesk64.elf` 等 |
| 32 位内核 `make -j2`（仓库根） | rc=0，0 error / **99 warning** | `build_v250/hepu-kernel.bin` 1,950,516 B，sha256 `8cfc5cd6…5bdc3` |

- 上一节 §1 的“0 error / 0 warning”是工作区增量构建（没有文件重编）；从零构建有上述告警，已登记 `OPEN-BUILD-WARN-01`（P3）。32 位内核本轮首次确认可编译，但未跑 QEMU。告警清单与门禁原始输出见 `docs/status/evidence-hygiene-2026-12-28/`。
- 干净副本上 `check_stage2_bss.py` 6/6 PASS（`__bss_end=0x02f92d80`、`kheap_end=0x02d9c000`）、`check_boot_layout.py` OK、`audit_layout.py --no-write` errors=0（2 条 INFO 平行实现）。

### 5.2 危险字符串静态命中逐项复核：确认 2 类真实越界（未改产品代码）

上一节 §3.3 的 45 处 `strcpy/sprintf/gets/strcat` 命中已逐项核对，不再是“待核对”：

| 新登记 | 位置 | 结论 |
|---|---|---|
| `OPEN-FS-RENAME-01`（P1） | `kernel/arch/x86_64/ext2_64.c:2638,2652` | `ext2_64_rename_inner` 把 basename 用无长度检查的 `strcpy` 写入 `old_name[128]`/`new_name[128]`；`SYS_RENAME` 路径上限 256（最多 254 字节），ext2 名字可达 255；同文件 `:1304` 的创建路径有 `nl >= sizeof(new_name)` 检查而 rename 漏掉。128–254 字节 basename 可造成内核栈溢出最多约 127 字节；`old_dir[256]`/`new_dir[256]` 的 `memcpy` 也缺显式检查（syscall 路径当前被 256B 上限间接限制）。 |
| `OPEN-SVC-DESC-01`（P2） | `kernel/sched/services.c:1118,1250` | `SERVICE_DESC_LEN=64`，`strcpy(def.description, ...)` 写入 83/92 字符 + NUL（84/93 字节），按宿主 gcc 偏移（`desc=32, type=96, policy=100, start=104, stop=112, status=120, sizeof=408`）覆盖到相邻字段。residentd 路径随后重设了这些字段（当前不一定崩，但为确定越界写/UB）；`svc-probe` 路径覆盖 `status_func` 低 5 字节且未重设，开启 `hepu.svcprobe=1` 后 `services_monitor_poll` 可能调用垃圾指针。 |

其余 41 处命中为：`ext2_64.c` 已做长度/`<510` 检查的 5 处、`services.c` 安全短字面量 21 处、`vfs64.c` 2、`shell_cmd_admin64.c` 2、`taskmgr64.c` 2（IP 串最长 15 + `" DOWN"` 5 < 24 字节）、`kunit_fs.c`/`kunit_tests.c` 短路径测试 6 处、函数声明/实现 3 处。`OPEN-HYG-STR-01` 关闭并拆成上述两条；`hsservices.c:449` 的 TODO 作为普通清理项保留。

### 5.3 其他卫生补充

- **脚本全局进程匹配扩查**：除上一节 3 个脚本外，又发现 `ext2_meta_guard.sh`、`hepu_qemu_boot.sh`、`mount_full_test.sh`、`quick_run.sh`、`regression.sh`、`run_hepu.sh`、`stress_long.sh`，共 10 个脚本含 `pkill`/`pgrep`（含 bracketed 形式），已扩充 `OPEN-TOOL-CONCURRENCY-01`。未改任何脚本。
- **文档相对链接**：全仓相对 Markdown 链接检查发现 11 处断链；已修 7 个现行文件共 9 处（`docs/planning/TECH_DEBT_ROUTE.md` 两张图片路径、5 个 `docs/status/evidence-hpdesk-*/README.md` 的状态文档路径、`docs/status/evidence-window-layout-l5-2026-12-04/README.md` 两条规范/路线路径）。剩 2 处位于 `docs/history/archive/DEVELOPER_GUIDE.md`（历史归档，未改）。
- **其他观察（不改）**：仓库跟踪 7132 个文件，主要体积为字体/证据图片/2 个证据目录内 `KERNEL*.BIN`（历史取证）；`user/apps/dynhello/hello_dyn.elf` 为动态链接夹具；`kernel/arch/x86/font_data32.c` 与 `kernel/arch/x86_64/font_data.c` 内容完全相同（平行数据文件，可按需合并但非缺陷）；10 个 `tools/probes/*.sh` 为写入 guest 的 init 片段、无 shebang 属预期。
- **未做**：未验证 32 位内核 QEMU 启动、未跑 64 位 QEMU/门禁全量（本轮仅静态/编译），未改 WIP。

## 6. 续查（同日第三轮“继续掌握”源码精读，2026-12-28）

用户要求“继续掌握”。本轮继续只读精读 64 位主线源码（未改产品源码、未动 drvupd WIP、未重建/未跑 QEMU），补读用户指针/进程线程/VFS-ext2/网络/认证/调试路径，并新增登记 3 项（证据见 `docs/status/evidence-mastery-2026-12-28/README.md`）：

- **`OPEN-FS-WRITE-01`（P2，静态确认，未修）**：`ext2_64.c:1529-1732` 的整文件写 `ext2_64_write_file_inner` 仍把间接索引按 256 指针/块硬编码（`max_blocks = 12+256+65536+16777216`，一级/二级/三级均 256），而共享读算法 `kernel/shared/fs/ext2_algo.c:173-235` 按真实 `ppb=block_size/4` 查询。4K 块下写 block 268 起落到双重间接，读却查一级间接 `inode[12][256]=0` 并零填充且返回成功；阈值 `(12+256)*4096=1,097,728 B`。同文件 offset 写路径已在 `b062f287` 修为 `ppb`（`ext2_64.c:1782-1787`），用户 `SYS_WRITE` 走该 offset/VFS 路径**不在此 bug 路径**；直接调 `ext2_64_write_file` 的 auth/accounts/notes/klog/registry/IME/shell64/hepu_fs64 当前缓冲区均远小于阈值，属潜在 API 数据损坏。下一步：把 `write_file_inner` 的 `max_blocks`/边界/除法取模统一改为 `ppb=bs/4`，补 1MB/268 块边界单测与 QEMU 回归。
- **`OPEN-NET-PROBE-01`（P3，源码确认，未修）**：`net64.c:62-111 net64_postup_probe()` 由 `net64_dhcp.c:584-589` 在 `DHCP_STATE_BOUND` 首次调用：除 ICMP 网关外固定 `tcp64_connect(10.0.2.2, 8081, 20000)` 并忙等 `net64_poll` 最多 3 秒；真实网络 10.0.2.2 不可达时可能阻塞绑定后首次轮询路径，且 `SYSTEM_TOOLS.md` 只记载 ICMP 探测。下一步：移到启动参数/开发开关后或删除 TCP 探测，并同步文档。
- **`OPEN-HYG-DEBUG-01`（P3，源码确认，未修）**：`syscall64_full.c:4152-4172,4180-4182` 每次 `fork()` 无条件打印 `[SYSCALL] fork()`、`[FORKDBG]`，并读取/打印用户栈前 8 个 qword、CR3/pcpu/retrip；属调试残留与用户栈内容泄漏到串口，同时拖慢 fork。下一步：用启动参数/编译开关门控或移除，仅保留错误/摘要日志。
- **其他已核实事实（不改）**：`user_access64.c` 严格窗口 `[0x40000000,0x80000000)`、逐页 PTE 校验、写路径 COW 破页；`HEPU_USER_ISOLATION` 默认 1；`MAX_USER_PROCS=44`/`MAX_FD_TABLES=45`/`MAX_FILES=256`/`MAX_UTHREADS=64`；`socket64` 每 socket RX 512KB 按需 `kmalloc`；`auth64_sha256` 仅支持 `<=55` 字节且入口拒绝超长密码。
- **边界**：本轮未重跑 QEMU/OVMF；当前 HEAD 与实跑基线 `43faa927` 的运行时源码仅 `kernel/arch/x86_64/Makefile` 1 行路径修正，故沿用既有实跑证据并明确未新验证。

## 7. 续查（同日第四轮“继续掌握”第三批补读，2026-12-28）

用户指令“继续”。本轮只读补读 64 位主线 `net64_tcp.c`/`net64_http.c`/`kernel/net/tls12_client.c`、`gfx64.c` 后台缓冲与模式切换、HEAD 版 `syscall64_full.c` 分派与边界（未改产品源码、未动 drvupd WIP、未重建/未跑 QEMU）。新增登记 1 项，证据见 `docs/status/evidence-mastery-2026-12-28/batch3-network-gfx-syscall.md`：

- **`OPEN-GFX-BB-01`（P3，源码确认；已于 2026-12-29 修复关闭，证据 `docs/status/evidence-fix-gfxbb-2026-12-29/README.md`）**：`gfx64.c:2137-2164 gfx64_fb_mode_set()` 在 `gfx64_set_mode()` 后调用 `gfx64_back_buffer_reserve(ow, oh)`（`:2161`）不检查返回值仍返回 0；`gfx64_fb_mode_restore()`（`:2166-2184`）在 `:2181` 同样忽略并把 `g_fb_mode_saved.valid` 清 0。`back_buf_reserve_locked()`（`:265-326`）失败时保留旧 `back_buffer/back_buf_pages`，而同文件 `gfx64_switch_runtime_mode()`（`:2009`）对 reserve 失败返回 `-5`。模式已切大但缓冲仍小，后续 32bpp 绘制按新 `gfx_width*4`/`gfx_height` 写入旧缓冲会越界写内核物理页；入口 `SYS_IOCTL(FBIOPUT_VSCREENINFO)`（`syscall64_full.c:2577-2608`，需 FB owner），需 PMM 分配失败（内存紧张或大模式）。下一步：检查并传播 reserve 失败，回滚模式/归还 owner，restore 失败保留 `valid=1`，补最大模式/失败夹具。
- **已核实行为（不改代码）**：TCP 64 连接、每连接约 294 KiB 动态缓冲、32 槽 TX 队列与锁外 drain、状态机/OOO/延迟 ACK/重传/4s TIME_WAIT；HTTP 仅 HTTPS GET、重定向最多 4、`cap=max_response-1`、15s 默认超时；TLS1.2 仅 RSA AES128-GCM、证书链/主机名/信任锚校验、单静态会话槽、write <=1500；gfx 后台缓冲 4 槽/1000 tick 退休回收、switch 模式先 reserve 再 dispi 并验 BAR；syscall 每 CPU handled、per-process compat 翻译、seccomp 原始号检查、未映射号 ENOSYS、prlimit 仅 NOFILE 可写、FB owner 闸门。
- **边界**：本轮未重跑 QEMU/OVMF，未改 WIP；仍剩 150+ 轻量 syscall wrapper 逐条语义、gfx 渲染/字体/模糊算法、net64 其余协议细节、desk_shell 11k 行、32 位与真机/发布流水线未逐行精读。

## 8. 续查（同日第五轮“继续读和整理”只读补读，2026-12-28）

用户指令“继续读和整理”。本轮只读补读 HEAD `syscall64_full.c` 的 fd/pipe/dup/newfstatat/sigaction/newuname/prctl/系统工具/权限闸门段与 `user_process.c` 信号/NOFILE 段（未改产品源码、未动 WIP、未重建/未跑 QEMU；基线 `HEAD=10da9555`，`syscall64_full.c` 用 `git show HEAD:` 隔离 WIP）。新增登记 1 个 P2 + 5 个 P3，证据 `docs/status/evidence-mastery-2026-12-28/batch4-syscall-fs-signal.md`：

- **`OPEN-FS-PIPE-RACE-01`（P2，未修）**：`sys_pipe_ex()` `:3531-3598` 分配全局 `g_pipes[]` 槽与当前进程 fd 槽无锁（未持 `g_pipe_lock`/`g_fd_lock`），而同文件 pipe 读写/引用及 `fs_fd_alloc` 都持对应锁；SMP2 并发 `pipe/pipe2` 可撞同一管道槽或同进程同 fd 槽，导致串流/泄漏/提前回收/fd 覆盖。
- **`OPEN-FS-NOFILE-01`（P3，未修）**：RLIMIT_NOFILE 仅 `fs_fd_alloc()` `:1250-1258` 夹紧；`sys_pipe_ex()` `:3552-3558` 扫到 256、`fd_dup_to()` `:1313-1349` 只查 `<MAX_FILES`，dup/dup2/dup3/F_DUPFD 可绕过。
- **`OPEN-FS-AT-01`（P3，未修）**：`sys_newfstatat()` `:3516-3527` 除 AT_EMPTY_PATH 外直接 `sys_stat(path)`，忽略 dirfd 相对解析及 AT_SYMLINK_NOFOLLOW 等 flags。
- **`OPEN-SIG-FLAGS-01`（P3，未修）**：`sys_sigaction()` `:3063-3097` 丢弃 `sa_flags`，回读只合成 SA_RESTORER；`user_process.c:206-210,775-845` 单参投递 handler，SA_RESTART/SA_SIGINFO 不生效。
- **`OPEN-HYG-STATIC-01`（P3，未修）**：syscall 路径遗留未加锁 static 共享态：event_log recs `:6089`、cap_audit recs `:6271`、weather resp/body `:6705-6706`、syslog src_seq `:6157`；SMP2 并发可串数据/重复源端口。
- **`OPEN-HYG-UNAME-01`（P3，未修）**：`sys_newuname()` `:2887-2899` 每次打印 `[UNAME]` 且忽略 6 次 copy_to_user 失败仍返回 0。
- **已核实边界（不改代码）**：pipe2 flags/起始 fd=3/copy 失败回滚、dup 共享描述并清 CLOEXEC、openat dirfd、系统状态/显示切模式/电源/任务结束/认证/系统工具/天气的 exe/owner 权限闸门；getppid 恒 0、prctl PR_GET_NAME 恒 "xorg"、newuname 固定字段为已注明的简化兼容桩。未重跑 QEMU；仍未逐行 socket/epoll/rseq/waitpid 辅助分支、gfx 渲染、net64 其余协议、desk_shell 11k 行、32 位与真机/发布流水线。
