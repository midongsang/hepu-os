---
title: 性能优化：ELF 装载零内核镜像缓冲直映（消除双缓冲）
status: completed
updated: 2027-01-02
owner: performance
source_of_truth: kernel/arch/x86_64/elf64.c
---

# P1-2：ELF 装载双缓冲消除（2027-01-02）

## 结论

简单原生 `ET_EXEC`（无 `PT_INTERP`、无 `PT_DYNAMIC`）exec 时，不再先由 `elf64_load_biased()` 把 `code_start..max_end` 整块 `kmalloc` + `memset` 成内核镜像、再由 `user_process.c` 逐页 `memcpy` 到用户物理页。现在 `elf64_prepare_direct()` 只做布局校验并设置 `g_elf_last_*`，`uproc_loader64.c` 将 `img.loaded` 留空，`create_user_page_table_ex()` 直接从 `raw_elf` 的 `PT_LOAD` 取文件字节建页，BSS/页尾空洞只清零一次。需要偏置的 PIE、带解释器或 `PT_DYNAMIC` 重定位的镜像仍完整走旧 `elf64_load_biased()` 路径，错误码与日志口径不变。

同宿主同会话 5 轮 QEMU 6.2 TCG `-M pc` SMP2 对照（先测 HEAD `4454f026` 干净基线，再改代码，干净 worktree 完整构建后测）：

| 指标（中位） | 优化前 | 优化后 | 变化 |
|---|---:|---:|---:|
| 开机到桌面 | 1117.8ms | 1055.1ms | -5.6% |
| Terminal 冷启动首帧 | 202.9ms | 191.5ms | -5.6% |
| Files 冷启动首帧 | 243.2ms | 224.7ms | -7.6% |
| Editor 冷启动首帧 | 259.6ms | 232.5ms | -10.4% |
| 1MB 顺序写 / 读 | 30 / 11ms | 30 / 11ms | 0% |
| 100 文件创建+写+关 / 删除 | 261 / 53ms | 259 / 51ms | 噪声内 |
| `openreadclose` | 179ms | 169ms | -5.6% |
| `forkwait` | 421ms | 420ms | -0.2% |
| `exec_hello`（8 次） | 374ms | 371ms | -0.8% |
| `getpid`（未触盘对照） | 3ms | 4ms | TCG 采样噪声 |

ELF 装载子区间（串口 `Total memory needed`→`Mapped code`，5 轮原始值见 `elf-load-subphase.txt`）：

| 镜像 | 优化前中位 | 优化后中位 | 变化 |
|---|---:|---:|---:|
| UDESK（3258 页，总计 0xCBA000，含约 12.6MB BSS） | 27ms | 20ms | -25.9% |
| Files（2820 页，总计 0xB04000，含约 11.3MB BSS） | 27ms | 12ms | -55.6% |
| Editor（312 页，总计 0x138000） | 5ms | 4ms | -20.0% |

TCG 绝对值受宿主速率影响，只能同会话前后对照；不把本表换算为跨轮固定倍率或“100x”。

## 源码改动

- `kernel/arch/x86_64/elf64.c` / `elf64.h`：新增 `elf64_prepare_direct()`。仅当 ELF64、小端 x86_64、`ET_EXEC`、无 `PT_INTERP`、无 `PT_DYNAMIC`、`map_base=0` 场景（由 loader 调用条件保证）且 `elf64_scan_segments()` 与逐段 `p_offset/p_filesz/p_memsz` 边界校验通过时返回 1；校验不过或不适用返回 0，让 loader 走原 `elf64_load_biased()` 的报错路径。通过时打印与原加载器同口径的 `[ELF64]` 日志（新增 `direct` 标记）、设置 `g_elf_last_load_size/code_start/origin/entry`，不分配内核镜像缓冲。
- `kernel/arch/x86_64/uproc_loader64.c`：先调用 `elf64_prepare_direct()`；返回 1 时 `img.loaded = NULL` 并继续沿既有流程保存 `raw_elf` 等字段；返回 0 时回退 `elf64_load_biased()`。`uproc_exec_impl()` 既有 `kfree(img.loaded)` 对 NULL 安全。
- `kernel/arch/x86_64/user_process.c`：`create_user_page_table_ex()` 在 `code_data==NULL` 且 `code_size>0` 时按 `raw_elf` 直映：防御性解析 ELF64 头/程序头，每页 `memset(dst,0,4096)` 后仅把落在该页的 `PT_LOAD` 文件字节 `memcpy` 进来（偏移按 `image_origin/code_vaddr` 反算，与旧扁平镜像布局逐字节一致）；W^X 页权限仍由 `elf_page_prot()` 按 `p_flags` 计算，物理页分配、隔离窗口检查、失败回滚与旧路径一致。`code_data!=NULL` 的路径保持原 `memcpy` 行为不变。

## 验证

- 干净 worktree（HEAD `4454f026` + 本改动）完整构建：64 位内核 rc=0、26 warnings/0 errors（与基线 26/3 一致）、用户态 rc=0、3 warnings；内核 `1,071,032`→`1,072,248` B，镜像与哈希见 `hashes.txt`。
- 5 轮 TCG SMP2 对照：`before-summary.json` / `after-summary.json` 与 `before-runs/run1..5`、`after-runs/run1..5`；所有 10 轮串口日志、qemu 日志归档。
- 数据完整性（带盘无 snapshot）：`verify_big.c` 通过 1MB 分块写读（4K/8K/12K/64K）哈希一致（`b3d03e42c4ef0383`）、10MB 跨二级间接表哈希一致（`7430fc996dcd0383`）、11 个只读文件哈希与上一轮证据一致；随后根分区 `e2fsck -fn` PASS（`173/57344 files, 7832/57344 blocks`），输出见 `verify-big-result.txt`、`e2fsck-root-after-verify.txt`。
- 门禁：`gate64.py --mode desktop --smp 2` PASS、`--mode shell --smp 2` PASS；`tools/ci/qemu_smoke.py` PASS（`[UDESK] main loop alive, input active`）；`tools/ci/p1_5_timezone_smoke.py` PASS（无密码/有账户两场景）。
- 证据：`docs/status/evidence-perf-opt-elfdirect-2027-01-02/`（README、fixed.diff、前后 summary、10 轮日志、ELF 子区间、verify 探针结果与 e2fsck、双门禁、CI smoke/P1-5、构建日志、hashes）。

## 边界与下一步

- 仅实跑 QEMU 6.2 `-M pc` TCG SMP2（无 `/dev/kvm`）；真机/KVM 下未测。
- 直映只覆盖无解释器、无 `PT_DYNAMIC` 的原生 `ET_EXEC`；PIE/动态/需要重定位的镜像走旧路径，未改变其语义；`loaded_modules` 不登记直映主镜像（当前无运行时代码依赖主镜像模块符号查找）。
- 仍存在的开销：直映仍需 `Ext2` 读 ELF 到 `elf_buffer`，BSS 页仍需逐页清零并逐页建页表（Files 约 12ms、UDESK 约 20ms 中主要部分），下一步可评估零页/COW、批量页表映射或启动子区间细分；Settings/Tasks 冷启动自动化、P1-3 剩余目录/位图/批量写/flush、P1-1 其它渲染子项继续按路线排队。
