---
title: "64 位内核安全实测核验与整改路线（2026-12-22）"
status: active
updated: 2026-12-23
owner: planning
---

# 64 位内核安全实测核验与整改路线（2026-12-22）

> 来源：第三方《赫普OS 代码质量与安全实测报告》及随附 QEMU 串口日志（12,417 B）。
> 复查基准：当前 `HEAD` `6357cca5c7381bf2ef8f307e2f1e5b44318bf6a7`，64 位内核重新构建后逐项核对源码、ELF 节权限与反汇编。
> 结论：报告的核心问题成立，但部分表述范围需要收窄；本文件只把能从源码/产物复核的条目排入整改，不照单全收报告里的覆盖面判断。

## 1. 核验结论

### 1.1 确认成立的问题

| 级别 | 问题 | 本轮复核证据 |
|---|---|---|
| **高** | **64 位 ELF / 用户栈 / 模块映射没有按 `p_flags` 设置 NX，关键建页路径是 RWX** | `kernel/arch/x86_64/*.c` 中 `p_flags` 命中只有 `xhci64.c` 的 xHCI `drop_flags`，ELF 加载器未读取程序头权限位；`user_process.c` 的 `upc_map_page_checked` / `upc_map_page_new_aspace` 签名只有 `pml4, virt, phys, flags`，没有 `prot`；栈、ELF 段、模块映射处均传 `PAGE_PRESENT\|PAGE_WRITABLE\|PAGE_USER`（`user_process.c:911/996/1017/2191/2646/2758`）。重建 64 位 ELF 后 `objdump` 看到 `upc_map_page_checked` 直接把 `0x7` 放进 `%ecx` 调用 `vmm64_map_page`（bit63 NX=0）；同一产物 `sys_mmap` 中有 `bts $0x3f,%rbx` 和 `btsq $0x3f,0x20(%rsp)`，确实存在两套页标志写法。 |
| **高** | **64 位文件类 syscall 缺少 uid/权限判定，`open(O_TRUNC)` 可删除任意文件** | `fs_open_sys.c` / `fs_rw_sys.c` / `fs_dir_sys.c` 对 `uid/euid/permission/EACCES` 均 0 命中；`fs_stat_sys.c` 仅命中 `st_uid=0` 的注释与字段写入，没有授权检查。`fs_do_open_kernel` 在 `FS_O_TRUNC` 分支直接调用 `ext2_64_delete_file(kpath)`（`fs_open_sys.c:157`）后才分配 fd；`sys_unlink/sys_mkdir/sys_rmdir/sys_rename` 同样没有属主/目录写权限判断；`sys_access` 显式 `(void)mode;` 只查存在性。`do_chmod_path`/`do_chown_path` 有 root/属主判断，安全模型只在 chmod/chown 局部存在，未形成横切闸门。 |
| **高** | **用户态自定义 `MAP_PHYS` 没有能力闸门，可把任意物理页映射进用户进程** | `fs_mm_sys.c:77` 定义 `MAP_PHYS 0x1000`，`:710` 直接按用户传入 `addr` 作为物理地址建页表；整个 `sys_mmap` 入口和该分支未调用 `syscall_priv_allowed`（当前能力位只有 `RAW_DISK/MKFS/REBOOT`）。注意：`/dev/fb0` 的 mmap 在 `fs_mm_sys.c:788` 通过 `sys_mmap(d->phys + off, ..., flags \| 0x1000, ...)` 复用 `MAP_PHYS`，整改时必须区分“用户主动传 `MAP_PHYS`”与内核内部帧缓冲映射，不能误伤 Xorg/Xash 的显示路径。 |
| **中** | **RSA 验签缺少 PKCS#1 v1.5 定长断言；`rsa_encrypt` 使用固定 `0xFF` 填充** | `kernel/crypto/rsa.c:360` 的 `rsa_verify_signature` 只检查 `idx + digest_len > key_bytes`，没有 `idx + digest_len != key_bytes` 的末尾拒绝，也没有校验 `0xFF` 填充不少于 8 字节；`rsa_encrypt`（`:454-455`）把填充全部写成固定 `0xFF`，不是随机非零字节。该函数不是死代码：`tls12_client.c:692` 与 `tls_client.c:522` 在 TLS 1.2 RSA 密钥交换路径实际调用它，需纳入整改。 |
| **中** | **SysV SHM / SEM 没有属主或权限校验** | `sysv_shm.c` 的 `sv_find_by_key_locked`/`sv_do_shmat` 只按 key/id 查找，结构体 `owner_pid` 只赋值/导出，不参与权限比较；`sysv_sem.c` 的 `do_semget`/`do_semctl`/`do_semop` 只校验 semid/nsops 范围，不校验调用者。单用户阶段影响有限，但会与多用户桌面和 X11 MIT-SHM 的安全边界冲突。 |

### 1.2 需要修正的表述与边界

1. **“用户页从来没有一页带 NX”范围过宽。** 实际是“通过 `PAGE_*` 宏组的 ELF/栈/模块等建页路径没有 NX”；`fs_mm_sys.c` 的匿名 `mmap`、`mprotect` 以及 `sysv_shm.c`/`shm64.c` 手写 `1ULL << 63`，这些路径是有 NX 的。报告正文后面自己也写了“两套页标志体系”，整改文档和验收口径应使用收窄后的说法。
2. **“直接解引用用户指针 0 处”是源码检索结论，不等于运行时证明。** 报告第 2.2 节自己也限定为 ①③ 层；本轮没有跑静态分析器或 fuzz，不能把它写成“已经证明不存在”。
3. **随附 QEMU 串口日志是“降级桌面启动”证据，不是完整用户态验收。** 日志中 `[EXT2_64] ERROR: invalid superblock parameters, refuse to mount`，随后 `/bin/hello.elf`、`/bin/sec_test.elf`、`/bin/clone_test.elf`、`/bin/ps.elf`、`/bin/comptest.elf`、`/bin/logd.elf` 多次 `Cannot read file`/`spawn -> not found`；但引导链走到了 `[BOOT] desktop_frame1`、`[DESKTOP64] Hepu Desktop started`，时区日志为 `utc=11:48:31 local=19:48:31 offset=480`，DHCP/HTTP 天气也通。它能证明内核+桌面降级路径能启动，不能证明 NX 阻断或完整 rootfs 功能。
4. **构建尺寸有小差异。** 当前本地构建产物为 `1,383,232 B`（bin）/`1,616,784 B`（elf），报告写 `1,383,424`/`1,616,976`，相差 192 字节；关键函数地址与反汇编（`15bb82`、`mov $0x7,%ecx`、`bts $0x3f`）一致，不影响问题成立，但报告里的绝对尺寸不作为本仓库事实引用。
5. **正向加固抽查成立：** `x86_64.c` 的 SMEP/SMAP 写 CR4（`:95`/`:104`）、Makefile `-fstack-protector-all`（`:262`）、ELF `.text` 为 `AX`、`.data/.bss` 为 `WA`、`elf64_scan_segments` 六项边界检查（`elf64.c:297-302`）、TLS 证书链/SAN/TLS 记录长度检查均在当前源码中可核对。报告完整覆盖的 44/192 个文件之外（`ext2_64.c`、`aml64.c`、`usb64.c`/`xhci64.c`、`kheap64.c`/`vmm64.c`/`epoll64.c`、`services.c`/`smp.c`/`apic64.c`）本轮不下“无问题”结论。

## 2. 整改路线与优先级

安全整改作为独立 `H` 轨道插入当前主线：**H0–H3 已完成并排在 C1（64 位 futex）和 C2（多核）之前**，因为都是确定性的权限/隔离缺口、改动集中在少数入口、失败可回退；H2b（32 位遗留 `MAP_PHYS`，P1）与 H4/H5 在 H3 后接续，再回到 C1→C2→C3→C4。P3-2 只保留已跑出的 LP 线程 A/B 数据，`ShadowFB=false` 与 `640×480` 两项降为 P2 可选，不阻挡安全整改。

| 顺序 | 编号 | 优先级 | 任务 | 做法与范围 | 验收（DoD） | 粗估 |
|---|---|---|---|---|---|---|
| 0 | **H0** | **P0 前置** | 安全负向探针与门禁基线 ✅ **已完成（2026-12-22）** | 新增 ring3 探针：① 尝试执行栈/堆地址；② 以 uid=1000 对 root 属主文件执行 `open(O_WRONLY\|O_TRUNC)` / `unlink` / `mkdir` / `rename` / `access(W_OK)`；③ 用户态传自定义 `MAP_PHYS`；④ 畸形 RSA 签名（尾部多余字节/短 FF 填充）。先在当前 HEAD 跑出“按预期失败”的基线并归档串口/摘要，再修代码把同一探针翻绿 | 四个探针在未修基线可复现问题；接入 64 位门禁脚本（可独立跑，不阻塞现有 G3 默认流程）；证据保留。落地见 [H0 状态](../status/H0_SECURITY_BASELINE_2026-12-22.md) | 0.5 天 |
| 1 | **H1** | **P0** | 64 位文件权限统一闸门 ✅ **已完成（2026-12-23）** | 在 VFS/ext2 上收口一个中央 `fs_permission_check(path, need)`（按 euid/egid、属主/组、st_mode、目录搜索/写位，root 与既有 capability 可越权；粘滞位用于 unlink/rename）；接入 `fs_do_open_kernel`（含 `O_TRUNC` 先检查写权限再删除）、`fs_rw_sys` 的访问模式、`fs_dir_sys` 的 unlink/mkdir/rmdir、`sys_rename`、`sys_access`（按 mode 返回）、`fs_stat_sys` 填充 `st_uid/st_gid`；创建文件/目录时写入调用者 euid/egid 与 mode；保留现有 `chmod/chown` 属主/root 语义。避免把权限判断散落各模块 | uid=1000 对 root 属主 0644/0755 文件的写、截断、删除、建目录、重命名全部被拒；`O_TRUNC` 返回 `EACCES` 且原文件仍在；自己的可写目录可正常读写；root 与既有安装器/系统服务不回归；G3/Xash 门禁 PASS。落地见 [H1 状态](../status/H1_FILE_PERMISSIONS_2026-12-23.md) | 1–2 天 |
| 2 | **H2** | **P0** | `MAP_PHYS` 用户闸门 ✅ **已完成（2026-12-23）** | 用户态 `SYS_MMAP` 传自定义 `MAP_PHYS` 一律返回 `HEPU_EPERM(-7)` 并记录能力审计 `CAP_DENY_RAW_MEM=5`；把 `/dev/fb0` mmap 与 `SYS_FB_ACQUIRE` 改为显式内部 helper `mm64_map_phys_internal`（保留 NX/借用页/VA 范围/配额语义并收紧 fb0 页对齐与 `off+length` 范围）；不新增用户可用 RAW_MEM capability，保留 raw disk/mkfs/reboot 原闸门。落地见 [H2 状态](../status/H2_MAP_PHYS_GATE_2026-12-23.md) | 普通用户传自定义 `MAP_PHYS` 返回 `EPERM`；Xorg/`/dev/fb0` 映射、CS 桌面启动与退出 G3 PASS；能力审计环记录拒绝事件。已达成 `H0-GATE: PASS (h2)`、`GATE64: PASS`、`GATE_XASH: PASS`（13/13） | 0.5 天 |
| 3 | **H3** | **P0** | 用户态 NX/W^X ✅ **已完成（2026-12-23）** | 先给 `upc_map_page_*` 增加显式 `prot`/NX 版本：栈页立即可 NX，模块页按 RX/RW 映射；再让 `elf64_scan_segments` 输出每段 `p_flags`，ELF 加载按 `PF_R/PF_W/PF_X` 映射（代码 RX、只读数据 R、数据 RW NX）；处理 `hepu_user_write_ptr` 与 IRELATIVE/GOT 重定位的“先可写后封权”顺序，避免加载器回归；保留 `mmap`/`mprotect` 既有 NX 实现。落地见 [H3 状态](../status/H3_NX_WX_GATE_2026-12-23.md) | 执行栈/堆触发用户态 `#PF` 且只终止该进程；ELF `.text` 为 RX、`.data` 为 RW NX；Xorg/llvmpipe（JIT 走 `mmap PROT_EXEC`）、Xash、G3 门禁 PASS；IRELATIVE 重定位测试不回退。已达成 `H0-GATE: PASS (h3)`（栈/数据 `#PF error=0x15`、`.text` 写 `#PF error=0x7`、六项 SECURE）、`GATE64: PASS`、`GATE_XASH: PASS`（12/12，476.9s）；期间发现并修复 `OPEN-WX-COW-01`（#PF 无条件 COW 绕过 W^X） | 1–2 天 |
| 3b | **H2b** | **P1** | 32 位遗留内核 `MAP_PHYS` 闸门（`OPEN-32-MAPPHYS-01`） | 与 H2 同口径收口 `kernel/arch/x86/sys_mem.c` 的用户 `MAP_PHYS` 分支（拒绝并返回 `EPERM`）；把 `kernel/arch/x86/sys_fb.c` 的 `sys_fb_acquire` 与 `kernel/arch/x86/sys_mem.c` 的 `sys_mmap_selftest` 改为内部映射 helper，不再复用用户可见 `0x1000` flag；补 32 位负向探针或可复现验证路径 | 用户态传 `MAP_PHYS` 被拒且不建 PTE；帧缓冲获取/自测与既有 32 位构建、启动回归通过；证据归档。已登记 [OPEN_BUGS](../status/OPEN_BUGS.md) `OPEN-32-MAPPHYS-01` | 0.5 天 |
| 4 | **H4** | **P1** | RSA/TLS 严格化 ✅ **已完成（2026-12-23）** | `rsa_verify_signature` 增加 `idx + digest_len != key_bytes` 拒绝，并校验 PKCS#1 v1.5 `0xFF` 填充长度不少于 8；`rsa_encrypt` 用内核 CSPRNG 生成非零随机填充；补畸形签名与 TLS 1.2 RSA 握手回归 | 尾部多余字节、短填充签名被拒；正常 X509/模块验签通过；TLS 1.2 RSA-GCM 握手和 HTTPS 天气/测试服务仍通过。已达成 `H0-GATE: PASS (h4)`（7 项 RSA 全符合、`VULN count=0`）、`GATE64: PASS`、`TLS-E2E: PASS`（`cipher=0x9c`、HTTPS GET 200）与 kmod 正常/负向验签；落地见 [H4 状态](../status/H4_RSA_TLS_STRICT_2026-12-23.md) | 0.5 天 |
| 5 | **H5** | **P1/P2** | SysV SHM/SEM 属主与权限 | 给 `sysv_shm_seg_t`/`sysv_sem_set_t` 增加 uid/gid/mode；实现 `IPC_CREAT/IPC_EXCL` 语义、读/写/控制权限校验、只允许属主/root 做 `IPC_RMID`/改权限；`shmat/semop` 校验凭据；与 X11 MIT-SHM 同用户路径对齐 | uid=1000 不能读写或销毁另一 uid 的 shm/sem；同用户 X11 MIT-SHM 与 G3 门禁 PASS | 1 天 |
| 6 | **H6** | **P2** | 覆盖补盲与静态检查 | 按报告未覆盖清单分阶段审计 `ext2_64.c`、`aml64.c`、`usb64.c`/`xhci64.c`、`kheap64.c`/`vmm64.c`/`epoll64.c`、`services.c`/`smp.c`/`apic64.c`；补一版用户指针/越界静态检索或 fuzz；不把“未测”写成“安全” | 每项有审计记录与可复现命令/证据；新发现按严重度单独排期；不改变本轮 H0–H5 验收 | 2–4 天 |

### 2.1 为什么这样排

1. **H0–H4 已收口，主线回到 C1**：H1 已用统一入口闸门堵住 uid=1000 通过 `open(O_TRUNC)`/`unlink`/`mkdir`/`rename` 越权改 root 文件；H2 已封死 64 位用户态 `MAP_PHYS` 任意物理映射并保住 `/dev/fb0` 内部显示路径；H3 已让 64 位栈/ELF 段/模块/解释器按 NX/W^X 映射并修复 `#PF` 无条件 COW 绕过；H4 已堵住 RSA 验签尾随字节/短 `0xFF` 填充并让 `rsa_encrypt` 使用 CSPRNG 非零填充。安全轨道剩 H2b（32 位遗留 `MAP_PHYS`，P1 并行）与后置 H5（SysV IPC 属主权限）；主线回到 **C1 64 位 futex 按线程阻塞**。
2. **H2b 只针对 32 位遗留内核**：`OPEN-32-MAPPHYS-01` 与 64 位 H2 是同一根因，但不在默认 64 位主线；作为 P1 按同口径收口并补 32 位验证，不把 64 位 H2 PASS 写成 32 位也已修复。
3. **H3 是纵深防御主项（已完成）**：ELF/栈/模块全部可执行会让 ROP/栈溢出利用难度大幅降低；本轮已按完整页权限落地并通过独立门禁、Gate64 与 G3，后续修改不得回退到 RWX 或把只读页交给无条件 COW。
4. **H4 小而立即可验**：验签定长断言和随机填充改动局部，且有 TLS/X509/kmod 现成回归路径；不修会让签名消息可延展、TLS RSA 填充不合规范。
5. **H5 依赖多用户边界成熟度**：当前桌面多为同一会话，SysV IPC 权限的现实影响低于前四项，但在多用户/浏览器/外部应用接入前必须补；放在主功能线后面不阻塞。
6. **不先做 H6 大扫除**：未覆盖模块体积大，先把已知 P0 修掉并建立探针，再按证据排下一批，避免把审计范围变成拖延交付的理由。

## 3. 明确不做 / 风险边界

- 不把本报告当作“全内核已审计”：仅 44/192 文件、23% 覆盖，未测模块继续按未测处理。
- 不把 `copy_from_user` 0 命中直接写成“运行时不存在用户指针问题”；需静态分析或负向探针补证。
- 不在 H3 中把 NX 简化成“给所有 `PAGE_USER` 位或 `1ULL << 63`”了事：H3 已核对并落地 ELF 段权限、栈、模块、mmap/mprotect、COW/fork 和 `hepu_user_write_ptr` 的写入时序；后续改动不得回退到 RWX 或让无条件 COW 覆盖只读页。
- 不加“看起来很安全”但无调用的权限钩子；H1/H2/H5 都必须有 ring3 负向探针和 G3/Gate64 回归双重验证。
- 不因安全整改中断已完成的 P3-1 证据与 P3-2 已采数据；P3-2 的 `ShadowFB` / `640×480` 未跑项不写成已完成，也不阻塞 H0–H3。

## 4. 关联文档

- [赫普OS 开发路线图（唯一优先级来源）](ROADMAP.md)
- [外部能力提案核验与能力补齐路线（2026-12-22）](CAPABILITY_ROADMAP_2026-12-22.md)
- [P3 性能基线与系统小步优化计划（2026-12-22）](P3_PERF_BASELINE_PLAN_2026-12-22.md)
- [64 位审计（历史基线）](../security/AUDIT_64BIT.md)
- [当前未关闭问题清单](../status/OPEN_BUGS.md)

## 5. 执行进展

- **2026-12-22：H0 ✅ 完成**。`bash tools/h0_security_gate.sh` 与 `HEPU_GATE_H0=1 bash tools/gate64.sh` 在当前 `HEAD` `9ecc186` 上均得到按预期失败的基线：ring3 文件权限 5 项 + `MAP_PHYS` 全 `VULN`，栈/`.data` 执行 `rc=42 verdict=VULN`，RSA 畸形签名 `VULN count=2`；G3 三段门禁仍全 PASS。证据与边界见 [H0 状态](../status/H0_SECURITY_BASELINE_2026-12-22.md)。下一步按本表进入 **H1 64 位文件权限统一闸门**；H0 期间观察到的同 boot 连续 `exec` 复位（`OPEN-EXEC-01`）已定位为 `MAP_PHYS` 借用页被误归还 PMM，并以 `PAGE_BORROWED/UA_BORROWED` 修复，门禁改为同 boot 顺序执行并加入 `seq_exec_no_reset` 回归（证据 `docs/status/evidence-h0-2026-12-22/fix-exec01/`）。
- **2026-12-23：H1 ✅ 完成**。新增 `fs_perm64` 统一闸门并接入 open/creat、unlink/rmdir/mkdir、rename/link、access、chdir、execve、stat 属主/模式读取及创建路径属主写入；独立 H1 门禁 `H0-GATE: PASS (h1)`（H0 五项文件越权全部翻 `SECURE`，H1 五项正向/属性全 PASS，MAP_PHYS/NX/RSA 按路线仍为待修项）。`gate64.sh` + H1 钩子 `GATE64: PASS`，G3 桌面/Xash 回归 PASS。期间定位并修复 64 位启动隐患 `OPEN-BOOT-PT-01`（PMM 未保留 Stage2 真实页表 `0x2E00000..0x2E07FFF`）与 VFS 伪设备无 `stat` 导致 `/dev/vfsdemo` 被 H1 闸门误拒；元数据父目录 X 检查低危缺口 `OPEN-FS-STAT-TRAVERSE` 已登记，归 H6。证据与边界见 [H1 状态](../status/H1_FILE_PERMISSIONS_2026-12-23.md)。下一步进入 **H2 `MAP_PHYS` 用户闸门**。
- **2026-12-23：H2 ✅ 完成**。用户态 `SYS_MMAP` 传自定义 `MAP_PHYS` 一律返回 `HEPU_EPERM(-7)` 并写入能力审计环 `CAP_DENY_RAW_MEM=5`；`/dev/fb0` mmap 与 `SYS_FB_ACQUIRE` 改走内核内部 helper `mm64_map_phys_internal`（保留 NX、`PTE_BORROWED`、VA 范围/配额语义），并额外收紧 `/dev/fb0` offset 页对齐与 `[off, off+length)` 区间校验。独立门禁 `H0-GATE: PASS (h2)`（六项全 `SECURE`，`map_phys child_rc=-7`，审计 `records=1 hits=1`），`gate64.sh` + H2 钩子 `GATE64: PASS`，G3 `GATE_XASH: PASS`（13/13，412.4s）。发现 32 位遗留内核同类缺口并登记 `OPEN-32-MAPPHYS-01`，排入 **H2b（P1）**；未修改 32 位代码。证据与边界见 [H2 状态](../status/H2_MAP_PHYS_GATE_2026-12-23.md)。下一步进入 **H3 用户态 NX/W^X**（H2b 并行排期）。
- **2026-12-23：H3 ✅ 完成**。新增 `elf_image_page_prot()` 按 ELF64/ELF32 `PT_LOAD` 的 `p_flags` 合并逐页权限；`user_process.c` 以 `PAGE_NX`/`prot_to_pte_flags()` 将栈立即可 NX、主镜像/低段/PIE、解释器、模块与扩展映射按 RX/R/NX 映射；`uproc_loader64/32.c` 为解释器生成逐页权限位图并在失败路径清理；`user.ld` 段间页对齐使全部 50 个用户 ELF 无 RWX LOAD。新增 `.text` 写探针 `sec_h3_textwrite.elf` 时暴露并修复 `OPEN-WX-COW-01`：`lib64.c` 用户写只读页不再无条件走 `cow_handle_fault()`，改调只处理 `PAGE_COW` 的 `vmm64_cow_break()` 并保留 NX，`pmm64.c` 增加 bit9 防护。独立门禁 `H0-GATE: PASS (h3)`（六项 SECURE，栈/数据 `#PF error=0x15`，`.text` 写 `#PF error=0x7`，`VULN count=0 errors=0 total=6`，`seq_exec=True`），`gate64.sh` + H3 钩子 `GATE64: PASS`，最终内核 G3 `GATE_XASH: PASS`（12/12，476.9s，`xash/session rc=0`，串口禁词 0）。内核 `1,388,032 B`、sha256 `526a9cdc45ec4e9d6c5d4563b60719e013b49d31a459eadfb0325468fac91552`，boot-layout 余量 53,760 B；G3 测试镜像内核切片哈希一致。边界：仅 64 位主线；`hepu_module_load` 段权限路径已编译审查但本轮未单列模块专项探针；32 位 `OPEN-32-MAPPHYS-01` 仍留 H2b（P1）。证据与边界见 [H3 状态](../status/H3_NX_WX_GATE_2026-12-23.md)。下一步进入 **H4 RSA/TLS 严格化**。
- **2026-12-23：H4 ✅ 完成**。`rsa_verify_signature()` 校验 key bits/n_len/e_len、`key_bytes>=11`、PKCS#1 v1.5 `0xFF` 至少 8 字节，并要求 DigestInfo 精确填满到模数字节末尾（拒绝尾部多余字节）；`rsa_encrypt()` 用 `csprng_get_bytes()` 拒绝采样生成全非零随机 PS，CSPRNG 失败返回 `-1` 且不回退固定填充，并清零临时缓冲。主机 RSA 探针新增 4 项加密检查（7 项 verdict 全部符合、`VULN count=0`）；独立门禁 `H0-GATE: PASS (h4)`、`gate64.sh` + H4 钩子 `GATE64: PASS`、`tools/tls12_e2e.sh` `TLS-E2E: PASS`（TLS 1.2 RSA-GCM `cipher=0x9c`、X509 链校验、HTTPS GET 200/1682 B）与 kmod 2048-bit 合法模块加载/篡改与未签名拒绝/卸载全部通过。顺手修复 `tls12_e2e.sh` 清理遗漏 `bootopts64.o`/`tls12_client.o` 导致默认构建残留测试宏的问题（重建内核恢复 `1,388,416 B`，sha256 `7223f1b94...20ce3`）。边界：仅 64 位主线，G3 未重跑，HTTPS 为本地联调服务；证据与边界见 [H4 状态](../status/H4_RSA_TLS_STRICT_2026-12-23.md)。下一步主线 **C1 64 位 futex**；H2b（P1）并行，H5 后置。
