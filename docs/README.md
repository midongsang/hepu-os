---
title: 赫普OS 文档索引
status: active
sys_version: 0.69.1
updated: 2027-01-02
generator: tools/gen_docs_index.py
source_of_truth: frontmatter of docs/*
---

# 赫普OS 文档索引

> 本文件由 `tools/gen_docs_index.py` 自动生成，禁止手写。文档分区：`现在是什么`(architecture) / `契约是什么`(specs) / `怎么做`(guides) / `下一步做什么`(planning) / `启动与固件`(boot) / `安全策略与审计`(security) / `现在到哪了`(status) / `过去发生了什么`(history) / `截图`(screenshots) / `架构图`(diagrams)。
> 唯一事实源：VERSIONING.md(版本)、ROADMAP.md(优先级)、SYSCALL_ABI.md(系统调用，源码生成)。
> 每组先列“当前生效”；`historical` / `completed` / `frozen` / `reference` 折叠在组尾的“历史 / 参考 / 冻结”段。


## architecture

- [ANTI_BURDEN](architecture/ANTI_BURDEN.md)
- [BOOT_FLOW](architecture/BOOT_FLOW.md)
- [BRAND_GUIDE](architecture/BRAND_GUIDE.md)
- [赫普OS 系统设计（现行）](architecture/DESIGN.md)
- [DESKTOP_INTERFACE](architecture/DESKTOP_INTERFACE.md)
- [GRAPHICS_BOUNDARY](architecture/GRAPHICS_BOUNDARY.md)
- [KERNEL](architecture/KERNEL.md)
- [MEMORY_STORAGE](architecture/MEMORY_STORAGE.md)
- [OVERVIEW](architecture/OVERVIEW.md)
- [Hepu OS 核心哲学与原生契约](architecture/PHILOSOPHY.md)
- [Hepu Shell 设计原则](architecture/SHELL_DESIGN.md)
- [USB 与无线输入支持（V0.13.62）](architecture/USB.md)
- [VISUAL_SPEC](architecture/VISUAL_SPEC.md)
- [WINDOW_LAYOUT_SYSTEM](architecture/WINDOW_LAYOUT_SYSTEM.md)

**历史 / 参考 / 冻结（8）**

- [ARCHITECTURE_LAYERS](architecture/ARCHITECTURE_LAYERS.md) `(historical)`
- [ARM64_REALBOARD_EVAL](architecture/ARM64_REALBOARD_EVAL.md) `(draft-evaluation)`
- [DESKTOP_SHELL](architecture/DESKTOP_SHELL.md) `(historical)`
- [GRAPHICS](architecture/GRAPHICS.md) `(historical)`
- [GRAPHICS_STACK](architecture/GRAPHICS_STACK.md) `(historical)`
- [GUI](architecture/GUI.md) `(historical)`
- [KERNEL_SCOPE](architecture/KERNEL_SCOPE.md) `(historical)`
- [UNIFIED_SOURCE_TREE](architecture/UNIFIED_SOURCE_TREE.md) `(historical)`

## design

- [64 位代码接入 32 位的取舍（2026-12-01）](design/ARCH_REUSE_DECISION_2026-12-01.md)
- [B4_NET32_ARP](design/B4_NET32_ARP.md)
- [CRASH_CTX_LANDING](design/CRASH_CTX_LANDING.md)
- [DIAGNOSTICS](design/DIAGNOSTICS.md)
- [DIAG_AUDIT_RUN](design/DIAG_AUDIT_RUN.md)
- [EVENT_LOG_AND_SERVICE_LAYER](design/EVENT_LOG_AND_SERVICE_LAYER.md)
- [EXT2_DIRECT_CALLS](design/EXT2_DIRECT_CALLS.md)
- [EXT2_METADATA_GUARD](design/EXT2_METADATA_GUARD.md)
- [EXT2_MOUNT_TIMING](design/EXT2_MOUNT_TIMING.md)
- [FS_CONTRACT](design/FS_CONTRACT.md)
- [K0_USER_DESKTOP_PROTOCOL](design/K0_USER_DESKTOP_PROTOCOL.md)
- [M67_OPEN06_IPC](design/M67_OPEN06_IPC.md)
- [M67_OPEN08_FSCK_LOGIN](design/M67_OPEN08_FSCK_LOGIN.md)
- [MOUNT_STRATEGY](design/MOUNT_STRATEGY.md)
- [OPEN05_LOG_ATOMICITY_DECISION](design/OPEN05_LOG_ATOMICITY_DECISION.md)
- [P1_STORAGE_RELIABILITY](design/P1_STORAGE_RELIABILITY.md)
- [P2_MEMORY_BACKEND](design/P2_MEMORY_BACKEND.md)
- [P3C_RESIDENT_LOGD_DECISION](design/P3C_RESIDENT_LOGD_DECISION.md)
- [P3E_TLS_TCP_TRANSPORT_DECISION](design/P3E_TLS_TCP_TRANSPORT_DECISION.md)
- [P3_SECURITY_CLOSURE](design/P3_SECURITY_CLOSURE.md)
- [P4_SHARED_FS](design/P4_SHARED_FS.md)
- [POWERLOSS_BASELINE](design/POWERLOSS_BASELINE.md)
- [ROADMAP_NEXT](design/ROADMAP_NEXT.md)
- [S1_MINIMAL_PRODUCTIVITY](design/S1_MINIMAL_PRODUCTIVITY.md)
- [SHELL_FS_TO_VFS](design/SHELL_FS_TO_VFS.md)
- [SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26](design/SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md)
- [UNIX_LESSONS](design/UNIX_LESSONS.md)
- [VFS32_VERIFY](design/VFS32_VERIFY.md)
- [VFS64](design/VFS64.md)
- [VFS_CONTRACT_LANDING](design/VFS_CONTRACT_LANDING.md)

## specs

- [API_REFERENCE](specs/API_REFERENCE.md)
- [赫普OS 驱动操作接口（DRIVER_OPS）](specs/DRIVER_OPS.md)
- [HUG_FORMAT](specs/HUG_FORMAT.md)
- [NATIVE_ABI](specs/NATIVE_ABI.md)
- [赫普OS 系统调用 ABI（源码自动生成）](specs/SYSCALL_ABI.md)

**历史 / 参考 / 冻结（1）**

- [DYNAMIC_LINKING](specs/DYNAMIC_LINKING.md) `(historical)`

## guides

- [BUILD](guides/BUILD.md)
- [DEVELOPER_QUICKSTART](guides/DEVELOPER_QUICKSTART.md)
- [ENVIRONMENT](guides/ENVIRONMENT.md)
- [NATIVE_SDK](guides/NATIVE_SDK.md)
- [QEMU_GDBSTUB](guides/QEMU_GDBSTUB.md)
- [REAL_HARDWARE_TEST](guides/REAL_HARDWARE_TEST.md)

**历史 / 参考 / 冻结（1）**

- [INSTALL](guides/INSTALL.md) `(historical)`

## planning

- [轻量浏览器 Dillo 支持路线与优先级（2026-12-18）](planning/BROWSER_DILLO_PLAN_2026-12-18.md)
- [外部能力提案核验与能力补齐路线（2026-12-22）](planning/CAPABILITY_ROADMAP_2026-12-22.md)
- [桌面外观迁入与 hpdesk 正统基线路线（2026-12-26）](planning/DESKTOP_APPEARANCE_MIGRATION_2026-12-26.md)
- [开发者接入与 HUG3 生态路线（2026-12-26）](planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md)
- [外部评估复查与整改路线（2026-12-21）](planning/EXTERNAL_REVIEW_REMEDIATION_2026-12-21.md)
- [赫普服务与工具链协同方向（2026-12-26）](planning/HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)
- [hpdesk → ring3 桌面能力差距清单与迁移优先级（2026-12-26）](planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)
- [赫普OS 中文输入法落地计划](planning/IME_PLAN_2026-11-28.md) `(active (M0-M3 done, M4 next))`
- [Linux 游戏与软件安装规范化 / 用户操作路线（2026-12-21）](planning/LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)
- [M5 范围决定（steamcmd 过渡路线）](planning/M5_SCOPE_DECISION.md)
- [M70 显示模式与分辨率方案（2026-12-10）](planning/M70_DISPLAY_MODES_PLAN_2026-12-10.md) `(in-progress)`
- [模块化设计准则（MODULARITY）](planning/MODULARITY.md)
- [赫普OS 原生软件开发工具链规划（2026-12-16）](planning/NATIVE_TOOLCHAIN_PLAN_2026-12-16.md)
- [赫普OS 原生工具链开发路线与优先级（TinyCC 路线）](planning/NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md)
- [HepuOS 网络协议补全路线与优先级（2026-12-18）](planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md)
- [P3 性能基线与系统小步优化计划（2026-12-22）](planning/P3_PERF_BASELINE_PLAN_2026-12-22.md)
- [赫普OS 性能专项规划与优先级（2027-01-01）](planning/PERF_SPRINT_PLAN_2027-01-01.md)
- [仓库卫生清理路线与优先级（2027-01-02）](planning/REPO_HYGIENE_ROUTE_2027-01-02.md)
- [赫普OS 开发路线图（唯一优先级来源）](planning/ROADMAP.md)
- [赫普OS 路线与优先级（2026-12-25，K2 桌面迁移优先）](planning/ROUTE_AND_PRIORITIES_2026-12-25.md)
- [RUST](planning/RUST.md)
- [64 位内核安全实测核验与整改路线（2026-12-22）](planning/SECURITY_HARDENING_ROADMAP_2026-12-22.md)
- [窗口布局开发路线与优先级（2026-12-03）](planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md)

**历史 / 参考 / 冻结（30）**

- [Android HAL 移植方案（ANDROID_HAL_PORTING）](planning/ANDROID_HAL_PORTING.md) `(historical)`
- [电池状态与机型识别方案（2026-11-27）](planning/BATTERY_STATUS_PLAN_2026-11-27.md) `(completed)`
- [COMPATIBILITY_LAYER](planning/COMPATIBILITY_LAYER.md) `(historical)`
- [兼容层落地路线（COMPAT_ROADMAP）](planning/COMPAT_ROADMAP.md) `(historical)`
- [epoll / eventfd2 / pselect6 v1 回归结论（2026-11-18）](planning/EPOLL_REGRESSION_2026-11-18.md) `(historical)`
- [执行计划（2026-12-15）：三条泳道与优先级](planning/EXEC_PLAN_2026-12-15.md) `(historical)`
- [Hepu 完整开发路线图](planning/FULL_ROADMAP.md) `(historical)`
- [赫普OS G2 收尾、多核与性能优先级路线（2026-12-22）](planning/G2_G3_MULTICORE_PERF_ROADMAP_2026-12-22.md) `(historical)`
- [内核优化与兼容预埋路线（KERNEL_OPT_PLAN）](planning/KERNEL_OPT_PLAN.md) `(historical)`
- [多架构移植可行性评估](planning/MULTIARCH_PORT_EVALUATION.md) `(historical)`
- [后续路线与优先级（2026-12-03）](planning/NEXT_ACTIONS_2026-12-03.md) `(historical)`
- [赫普OS 下一阶段路线（度量 / 可靠性 / 架构收敛）](planning/NEXT_PHASE_PLAN.md) `(historical)`
- [HepuOS 下一阶段规划（2026-12-01）](planning/NEXT_PLAN_2026-12-01.md) `(historical)`
- [赫普OS 下一步路线与优先级（2026-12-17）](planning/NEXT_ROUTE_2026-12-17.md) `(historical)`
- [赫普OS 底层能力缺口与执行路线（2026-12-20）](planning/NEXT_ROUTE_2026-12-20.md) `(historical)`
- [P1 重排路线（2026-12-02）](planning/P1_ROUTE_2026-12-02.md) `(historical)`
- [P3 远期项：真实阻塞点与前置条件（2026-11-18 核对）](planning/P3_BLOCKERS.md) `(historical)`
- [P4 GPU/DRM/显存评估](planning/P4_GPU_DRM_EVAL_2026-12-25.md) `(evaluated)`
- [组合B：SMP 硬化包实施计划（PLAN_SMP_HARDENING_R5）](planning/PLAN_SMP_HARDENING_R5.md) `(historical)`
- [32 位既有链接失败修复记录（2026-11-18）](planning/REGRESS32_FIX_2026-11-18.md) `(historical)`
- [ROADMAP 事实核对审计（2026-11-18，A 段）](planning/ROADMAP_AUDIT_2026-11-18.md) `(historical)`
- [SB-25 跨核调度：方案与风险评估（未验证方案）](planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md) `(historical)`
- [SMP 决策对比：选项 A 完整硬化 vs 选项 B 显式单核声明（R5）](planning/SMP_DECISION_A_VS_B_R5.md) `(historical)`
- [SMP 硬化包进度对齐与阶段 5（SB-25）前置设计](planning/SMP_PROGRESS_0_58_4.md) `(historical)`
- [STORAGE_MEMORY](planning/STORAGE_MEMORY.md) `(historical)`
- [SYSTEM_VERIFICATION](planning/SYSTEM_VERIFICATION.md) `(historical)`
- [技术债路线（2026-11-15，状态核对 2026-11-17）](planning/TECH_DEBT_ROUTE.md) `(historical)`
- [TECH_ROADMAP](planning/TECH_ROADMAP.md) `(historical)`
- [双视图交互方案（VIEW_SWITCH）](planning/VIEW_SWITCH.md) `(historical)`
- [CS 1.6 桌面启动与会话切换路线（2026-12-21）](planning/XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md) `(completed)`

## boot

- [BOOTLOADER_DECISION_LIMINE](boot/BOOTLOADER_DECISION_LIMINE.md)
- [BOOTLOADER_DEFINITION_PLAN](boot/BOOTLOADER_DEFINITION_PLAN.md)
- [BOOT_SPLASH_DESIGN](boot/BOOT_SPLASH_DESIGN.md)
- [HEPBOOT_DESIGN](boot/HEPBOOT_DESIGN.md)
- [UEFI_BOOT_DESIGN](boot/UEFI_BOOT_DESIGN.md)

## security

- [AUDIT_64BIT](security/AUDIT_64BIT.md)
- [64位内核安全审计（第二轮）](security/AUDIT_64BIT_R2.md)
- [AUDIT_DESKTOP_STABILITY_R3](security/AUDIT_DESKTOP_STABILITY_R3.md)
- [AUDIT_R3](security/AUDIT_R3.md)
- [BUG_FIX_GUIDELINES](security/BUG_FIX_GUIDELINES.md)
- [FIX_SECURITY_BUNDLE_A_R4](security/FIX_SECURITY_BUNDLE_A_R4.md)
- [OPEN_SOURCE_POLICY](security/OPEN_SOURCE_POLICY.md)

## status

- [C1 状态：64 位 futex 按线程阻塞（2026-12-23）](status/C1_FUTEX_BLOCK_2026-12-23.md)
- [C2 进展：非 sleep 阻塞 syscall 远程取消安全点审计与 pipe fd 路径残留修复（2026-12-23）](status/C2_BLOCK_CANCEL_2026-12-23.md)
- [C2 进展：解除 fork 子进程父核固定与跨核 fork 返回/等待（2026-12-23）](status/C2_FORK_CROSS_CORE_2026-12-23.md)
- [C2 进展：fork 子进程负载均衡放置与 AP 父进程→BSP 子进程定向验证（2026-12-23）](status/C2_FORK_PLACEMENT_2026-12-23.md)
- [C2 进展：OPEN-C2-04 远程返回栈占用与 futex 丢失唤醒收口（2026-12-23）](status/C2_FUTEX_OPEN_C2_04_2026-12-23.md)
- [C2 验收：G3 SMP2 与 LP_NUM_THREADS A/B（2026-12-24）](status/C2_G3_SMP2_AB_2026-12-24.md)
- [C2 进展：移除 smp_spin 文件名 opt-in，任意进程按需启用远程 uthread（2026-12-23）](status/C2_GENERIC_UTHREAD_2026-12-23.md)
- [C2 进展：uthread 锁按职责拆细与统计无锁化（2026-12-23）](status/C2_LOCK_SPLIT_2026-12-23.md)
- [C2 状态：多核用户线程设计 spike（2026-12-23）](status/C2_MULTICORE_UTHREAD_SPIKE_2026-12-23.md)
- [C2 进展：同 owner 多远程线程与 owner 退出远程回收（2026-12-23）](status/C2_REMOTE_LIFECYCLE_2026-12-23.md)
- [C2 进展：远程线程 futex 阻塞让出 runner 与跨 owner 共享（2026-12-23）](status/C2_REMOTE_SHARE_2026-12-23.md)
- [C2 进展：长内核 syscall（nanosleep）中 owner 退出的远程线程安全取消（2026-12-23）](status/C2_SLEEP_CANCEL_2026-12-23.md)
- [C2 进展：并发安全 TLB shootdown 与共享页表锁（2026-12-23）](status/C2_TLB_SHOOTDOWN_2026-12-23.md)
- [C2 进展：共享 PML4 并发映射压测与 TLB 超时兜底（2026-12-23）](status/C2_TLB_STRESS_2026-12-23.md)
- [C2 多核用户线程架构梳理与 OPEN-C2-06 边界（2026-12-24）](status/C2_UTHREAD_ARCHITECTURE_2026-12-24.md)
- [C2 进展：uthread 跨核状态锁与远程 futex 阻塞/唤醒探针（2026-12-23）](status/C2_UTHREAD_LOCKS_2026-12-23.md)
- [CI 修复记录：QEMU smoke marker 与原生 ELF 入口栈对齐（2027-01-01）](status/CI_SMOKE_FIX_2027-01-01.md)
- [代码卫生检查与静态门禁复核（2026-12-28）](status/CODE_HYGIENE_AUDIT_2026-12-28.md)
- [桌面应用启动失败提示改为模态弹窗（2026-12-26）](status/DESK_ERROR_DIALOG_2026-12-26.md)
- [HUG3 工具链 D1 进度（2026-12-26）](status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)
- [D2a 外部 HUG3 应用新侧栏网格复测（2026-12-26）](status/DEV_D2A_GRID_RETEST_2026-12-26.md)
- [HUG3 安装/启动端 D2 进度（2026-12-26）](status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)
- [文档时效体检与校正（2026-12-28）](status/DOC_DRIFT_AUDIT_2026-12-28.md)
- [功能收口：P3 联网驱动仓库检查与通知（drvupd，2027-01-01）](status/DRVUPD_P3_2027-01-01.md)
- [F0 状态：干净 G2 基线镜像修复与 SMP2 两连跑验证（2026-12-22）](status/F0_CLEAN_BASELINE_2026-12-22.md)
- [修复记录：ring3 桌面本地时钟与锁屏时区校验（2027-01-01）](status/FIX_TZ_RING3_2027-01-01.md)
- [G0 / I1 状态：Xash 会话脚本与真 hepkg（2026-12-21）](status/G0_I1_XASH_SESSION_HEPKG_2026-12-21.md)
- [G1 / I2 部分状态：桌面启动器进入 CS 1.6 并恢复桌面（2026-12-21）](status/G1_XASH_DESKTOP_LAUNCH_2026-12-21.md)
- [G2 状态：CS 1.6 桌面会话可玩主路径与正常退出恢复（2026-12-22）](status/G2_XASH_PLAYABLE_QUIT_2026-12-22.md)
- [G3 状态：Xash 桌面会话自动门禁连续三次通过（2026-12-22）](status/G3_XASH_DESKTOP_GATE_2026-12-22.md)
- [H0 状态：安全负向探针与门禁基线（2026-12-22）](status/H0_SECURITY_BASELINE_2026-12-22.md)
- [H1 状态：64 位文件权限统一闸门（2026-12-23）](status/H1_FILE_PERMISSIONS_2026-12-23.md)
- [H2 状态：MAP_PHYS 用户闸门（2026-12-23）](status/H2_MAP_PHYS_GATE_2026-12-23.md)
- [H3 状态：用户态 NX/W^X 与 ELF 段级权限映射（2026-12-23）](status/H3_NX_WX_GATE_2026-12-23.md)
- [H4 状态：RSA/TLS 严格化（2026-12-23）](status/H4_RSA_TLS_STRICT_2026-12-23.md)
- [hpdesk 能力迁入 S2f：单实例、Files 日期/属性/权限、应用右键路由与平铺可读性（2026-12-26）](status/HPDESK_FILES_S2F_RING3_2026-12-26.md)
- [hpdesk 外观 S2c：ring3 独立程序启动器与侧栏扩容/滚动/持久化（2026-12-26）](status/HPDESK_LAUNCHER_S2C_RING3_2026-12-26.md)
- [P1-1 全局快捷键与开机纸面锁屏（HOTKEYS-01 / BOOTLOCK-01）](status/HPDESK_P1_1_HOTKEYS_BOOTLOCK_2026-12-27.md)
- [P1-2 Terminal 与 shell 对齐（含 exec 栈层/嵌套退出/CR3 内核修复）](status/HPDESK_P1_2_TERMINAL_SHELL_2026-12-27.md)
- [P1-3 Files 基础增强、Notes 与 Calculator 对齐](status/HPDESK_P1_3_FILES_NOTES_CALC_2026-12-27.md)
- [P1-4 Tasks 内核 CPU/MEM 采样与列表排序](status/HPDESK_P1_4_TASKS_SAMPLE_2026-12-27.md)
- [P2-1a Tasks P2 详情（双标签/四曲线/规格行/Devices/PID 结束）](status/HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md)
- [P2-1b Files 高级能力（多标签/目录树/快捷目录/递归搜索/拖拽）与 JPEG 解码/壁纸](status/HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)
- [P2-2 窗口管理高级版（32 窗口/9 工作区/六布局与规则）与滚轮输入 ABI](status/HPDESK_P2_2_WINDOW_MANAGER_ADVANCED_2026-12-27.md)
- [P3 desk_shell 每应用布局规格与能力闸门（规格表 / 默认最小尺寸 / 全屏能力位 / 启动器与 Dock rank）](status/HPDESK_P3_APP_LAYOUT_SPECS_2026-12-28.md)
- [P3 控制中心 100%/200% 三页复验与 Audio 卡片裁切修复](status/HPDESK_P3_CC_200_READABILITY_2026-12-28.md)
- [P3 Settings 占位文案清理、Battery 固定电源计划行与窄窗页脚可读性](status/HPDESK_P3_CLEANUP_COMPACT_2026-12-28.md)
- [P3 desk_shell 灵动岛展开态（点击打开 / 360×120 缓动 / 时间·日期·天气·CPU·MEM·WiFi）](status/HPDESK_P3_DYNAMIC_ISLAND_EXPANDED_2026-12-28.md)
- [P3 Tasks 200% TILE 极小窗布局与 Devices/PID 可用性](status/HPDESK_P3_TASKS_TINY_2026-12-28.md)
- [P3 系统托盘 >12 行滚动与跨工作区聚焦自动化（验证收口）](status/HPDESK_P3_TRAY_SCROLL_2026-12-28.md)
- [P3 desk_shell 配置驱动面板几何/字号（/etc/hepushell/config.hsqml UI 键）](status/HPDESK_P3_UI_CONFIG_GEOMETRY_2026-12-28.md)
- [hpdesk 外观 S2b③b：PNG 图片壁纸、五种真实布局与 STRETCH（2026-12-26）](status/HPDESK_PNG_WALLPAPER_RING3_2026-12-26.md)
- [S4 收口：Hepu Desktop（hpdesk）最终命名落地与 64 位内核态 hpdesk 退役](status/HPDESK_S4_CLOSURE_2026-12-27.md)
- [hpdesk 外观 S2d：ring3 完整设置中心 8 页壳与 Appearance 真实后端（2026-12-26）](status/HPDESK_SETTINGS_S2D_RING3_2026-12-26.md)
- [P2-3 系统托盘、控制中心三页、Panels 双开关与 EDID 自动缩放](status/HPDESK_SHELL02_TRAY_CONTROL_CENTER_2026-12-28.md)
- [hpdesk 能力迁入 S3a：ring3 顶栏实时状态、控制中心、通知中心与电源菜单](status/HPDESK_SHELL_S3A_RING3_2026-12-26.md)
- [hpdesk 能力迁入 S3b（切片 2）：ring3 图形 OOBE 首启向导 + SYS_AUTH ABI 2](status/HPDESK_SHELL_S3B2_OOBE_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3b（切片 3）：Settings Accounts 真实后端 + 登录账户切换 + SYS_AUTH ABI 3](status/HPDESK_SHELL_S3B3_ACCOUNTS_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3b（切片 4）：CJK 字体回退 + English/中文界面切换 + SYS_AUTH ABI 4](status/HPDESK_SHELL_S3B4_CJK_LANG_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3b（切片 5）：ring3 拼音 IME + Settings Input 后端 + 锁屏揭示/解锁淡出 + CJK 字体扩充 + ext2 SMP 并发修复](status/HPDESK_SHELL_S3B5_IME_LOCK_2026-12-27.md)
- [hpdesk 能力迁入 S3b（切片 1）：纸面锁屏 + 登录页 + 内核账户校验 ABI](status/HPDESK_SHELL_S3B_RING3_2026-12-26.md)
- [hpdesk 能力迁入 S3c 切片 1：Display 页真实显示信息与基础外观开关（SYS_DISPLAY 只读 ABI / 屏保 / 窗口阴影 / 光标主题）](status/HPDESK_SHELL_S3C1_DISPLAY_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3c 切片 2a：高级配色与壁纸过渡（自定义强调色/背景色板、AUTO 壁纸取色、16 帧壁纸淡入）](status/HPDESK_SHELL_S3C2A_COLORS_WALLPAPER_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3c 切片 2b：运行时分辨率切换（SYS_DISPLAY SET_MODE、FB 重映射、窗口原生重排与冷启持久化）](status/HPDESK_SHELL_S3C2B_RESOLUTION_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3c 切片 2c：全局 UI 缩放 100–200%（逻辑表面、矢量重渲染与小屏断点）](status/HPDESK_SHELL_S3C2C_UI_SCALE_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3d-1：内置应用基础（Tasks/Files/Editor/About）](status/HPDESK_SHELL_S3D1_RING3_2026-12-26.md)
- [hpdesk 能力迁入 S3d-2：系统工具（System Tools 三页 + Settings System 真实后端）](status/HPDESK_SHELL_S3D2_SYSTEM_TOOLS_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3e-1：Panels 真实开关 + 桌面系统组件](status/HPDESK_SHELL_S3E1_PANELS_WIDGETS_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3e-2：受控联网天气后端 + 桌面天气卡/侧栏预报](status/HPDESK_SHELL_S3E2_WEATHER_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3e-3：悬停展开式图标 Dock、宽高/图标配置与高缩放布局修正](status/HPDESK_SHELL_S3E3_DOCK_RING3_2026-12-27.md)
- [hpdesk 能力迁入 S3e-4：面板真毛玻璃模糊、窗口/面板软阴影与外高光、组件 VOLUME/NETWORK 收口](status/HPDESK_SHELL_S3E4_GLASS_SHADOW_RING3_2026-12-27.md)
- [hpdesk 外观迁入 ring3 桌面首版（2026-12-26）](status/HPDESK_SKIN_RING3_2026-12-26.md)
- [hpdesk 外观迁入 S2b③a：字体/图标/光标与桌面几何收口（2026-12-26）](status/HPDESK_SKIN_S2B3_FONT_ICON_RING3_2026-12-26.md)
- [hpdesk 外观迁入 S2b：壁纸/布局持久化与主题联动（2026-12-26）](status/HPDESK_SKIN_S2B_RING3_2026-12-26.md)
- [hpdesk 外观迁入 S2a：统一标题栏与主题同步（2026-12-26）](status/HPDESK_SKIN_S2_RING3_2026-12-26.md)
- [P2-2 后续修复：任务栏贴底/Dock 让位、Tasks 窄宽页脚与 200% 三窗按钮](status/HPDESK_TASKBAR_DOCK_FOOTER_FIX_2026-12-28.md)
- [终端黑色半透明配色与中性黑标题栏（hpdesk / ring3）](status/HPDESK_TERMINAL_DARK_SCHEME_2026-12-28.md)
- [hpdesk 能力迁入 S2g：内置应用真实 resize/reflow，平铺/贴靠/最大化/全屏不再拉伸](status/HPDESK_TILE_REFLOW_S2G_RING3_2026-12-26.md)
- [hpdesk 外观 S2b③a+：顶栏显示模式 FULL/COMPACT/HIDDEN 可切换与持久化（2026-12-26）](status/HPDESK_TOPBAR_DISPLAY_MODES_RING3_2026-12-26.md)
- [hpdesk 窗口管理与工作区 S2e：ring3 桌面 16 窗口/贴靠平铺/切换器/全屏/4 工作区/右键菜单（2026-12-26）](status/HPDESK_WINDOW_MANAGER_S2E_RING3_2026-12-26.md)
- [M5-01 过渡验证：xash3d 在 HepuOS 上加载 de_dust 首帧（2026-12-21）](status/M5_01_XASH_DE_DUST_2026-12-21.md)
- [当前未关闭问题清单](status/OPEN_BUGS.md)
- [P0 整改执行结果：引导布局护栏与 32 位测试基线（2026-12-21）](status/P0_GUARDRAILS_2026-12-21.md)
- [P1-4 执行结果：LICENSE 与开源/分发政策对齐（2026-12-21）](status/P1_4_LICENSE_POLICY_2026-12-21.md)
- [P1-5 执行结果：锁屏时区与文案（2026-12-21）](status/P1_5_TIMEZONE_LOCK_2026-12-21.md)
- [P1-6 执行结果：32 位桩模块诚实标注（2026-12-21）](status/P1_6_STUB_LABELING_2026-12-21.md)
- [P2-7 执行结果：编译护栏与桌面应用映射统一（2026-12-21）](status/P2_7_COMPILE_GUARDS_2026-12-21.md)
- [P2-8 执行结果：桌面渲染入口拆分（2026-12-21）](status/P2_8_RENDER_SPLIT_2026-12-21.md)
- [P2 状态：多核基线、Xorg/llvmpipe 单核瓶颈与 TLB shootdown 收敛（2026-12-22）](status/P2_MULTICORE_PERF_2026-12-22.md)
- [P3-1 状态：可观测噪声清理（2026-12-22）](status/P3_1_NOISE_CLEANUP_2026-12-22.md)
- [P3-2 状态：渲染路径 A/B（2026-12-22）](status/P3_2_RENDER_AB_2026-12-22.md)
- [性能基线：Xash3D 帧间隔、Swap 耗时与阶段耗时（2026-12-22，P3-0）](status/PERF_BASELINE_2026-12-22.md)
- [P0 性能基线：开机、桌面应用冷启动与文件 I/O（2027-01-01）](status/PERF_BASELINE_2027-01-01.md)
- [性能优化记录：ext2 块缓存扩容消除应用重复读字体（2027-01-01）](status/PERF_OPT_EXT2CACHE_2027-01-01.md)
- [性能优化记录：顺序文件物理连续块批量读（2027-01-01）](status/PERF_OPT_READBATCH_2027-01-01.md)
- [性能优化记录：桌面首帧软阴影模糊热路径（2027-01-01）](status/PERF_OPT_SHADOW_2027-01-01.md)
- [性能优化记录：ext2 写路径间接表延迟落盘与 fsync 真实刷盘（2027-01-01）](status/PERF_OPT_WRITEMETA_2027-01-01.md)
- [项目源码掌握档案（2026-12-28）](status/PROJECT_MASTERY_2026-12-28.md)
- [仓库分支归档与快照标签索引（2026-12-23）](status/REPO_ARCHIVE_SNAPSHOTS_2026-12-23.md)
- [S1-1 第一阶段：匿名 VMA 表与按需分页（2026-12-21）](status/S1_1_ANON_VMA_LAZY_PAGING_2026-12-21.md)
- [系统工具台账（CLI）](status/SYSTEM_TOOLS.md)
- [VERSIONING](status/VERSIONING.md)
- [QEMU 实例隔离与并发规范](status/VM_INSTANCES.md)

**历史 / 参考 / 冻结（45）**

- [Android Limbo 可用性修复记录（0.69.2 / 0.69.3）](status/ANDROID_LIMBO_0_69_3_2026-12-13.md) `(frozen)`
- [C3 音频 OSS（/dev/dsp + AC97 流式播放 + SDL dsp 后端）状态](status/C3_AUDIO_OSS_2026-12-24.md) `(completed)`
- [C4 文件 mmap 共享语义 + 页缓存 + P3-3 采样状态](status/C4_MMAP_PAGECACHE_2026-12-24.md) `(completed)`
- [C5 未修改 32 位动态 ELF 版本归属与 fbdev 模式恢复](status/C5_VERNEED_FBDEV_2026-12-25.md) `(completed)`
- [C6 桌面/系统接口小项：proc/sysfs、EVIOCGRAB 独占与 X11 RandR](status/C6_SYSTEM_IFACES_2026-12-25.md) `(completed)`
- [0.65.0 → 0.68.0 开发台账](status/DEVELOPMENT_LEDGER_0_65_TO_0_68.md) `(frozen)`
- [0.68.1 → 0.69.0 开发台账](status/DEVELOPMENT_LEDGER_0_68_TO_0_69.md) `(frozen)`
- [P0-5 DNS 抗投毒基线（2026-12-19）](status/DNS_ANTI_POISON_P0_5_2026-12-19.md) `(frozen)`
- [DOC-03：OVERVIEW 运行证据逐条对照（2026-12-02）](status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md) `(frozen)`
- [文档说法与代码事实校正（2026-12-02）](status/DOC_FACT_CORRECTION_2026-12-02.md) `(frozen)`
- [运行证据索引（2026-12-02）](status/EVIDENCE_INDEX_2026-12-02.md) `(frozen)`
- [HepuOS 全仓现状审计（2026-12-01）](status/FULL_AUDIT_2026-12-01.md) `(frozen)`
- [2026-11-18 四条并行任务的集成交付记录](status/INTEGRATION_2026-11-18.md) `(frozen)`
- [2026-12-05 归档分支独有提交整合评审](status/INTEGRATION_2026-12-05.md) `(frozen)`
- [P1-1 IPv6 协议完整性（2026-12-19）](status/IPV6_FULL_P1_1_2026-12-19.md) `(frozen)`
- [K0/K1 状态：64 位用户态桌面协议 + `libhepuui` + 计算器/hello-gui 迁移](status/K0_K1_USER_DESKTOP_2026-12-19.md) `(frozen)`
- [K2 默认桌面收口：ring3 desk_shell、文本回退与门禁（2026-12-25）](status/K2_DEFAULT_DESKTOP_FINAL_2026-12-25.md) `(completed)`
- [K2.0 用户态桌面 shell 迁出与实测（2026-12-25）](status/K2_USERSPACE_DESKTOP_2026-12-25.md) `(completed)`
- [M5-00 过渡取证：steamcmd 32 位 ABI 与真实 net64 桥接（2026-12-18）](status/M5_00_STEAMCMD_ABI_2026-12-18.md) `(frozen)`
- [64 位内核网络协议栈收口（2026-12-18）](status/NET64_STACK_2026-12-18.md) `(frozen)`
- [P0-4 网络配置/诊断一致性与 socket errno 映射（2026-12-19）](status/NET_DIAG_ERRNO_P0_4_2026-12-19.md) `(frozen)`
- [P0-1 socket select/poll 修复状态（2026-12-18，2026-12-19 收口）](status/NET_POLL_FIX_2026-12-18.md) `(frozen)`
- [P4-A 状态：gfx64 后台缓冲按模式分配与延迟回收（2026-12-25）](status/P4A_GFX_BACKBUFFER_2026-12-25.md) `(completed)`
- [性能基线（A-1 / A-2，2026-11-18 实测）](status/PERF_BASELINE_2026-11-18.md) `(frozen)`
- [当前分支性能基线（2026-12-15，M2-07 进行中）](status/PERF_BASELINE_2026-12-15.md) `(frozen)`
- [外部性能评估复核（2026-12-15）](status/PERF_EVAL_REVIEW_2026-12-15.md) `(frozen)`
- [M2-09 桌面性能（2026-12-17）：静态 ratio 97% → 1%](status/PERF_M2_09_2026-12-17.md) `(frozen)`
- [M2-10b 启动早期 fb 镜像降噪（2026-12-17）：累计 3.10G → 0.66G（-79%）](status/PERF_M2_10B_2026-12-17.md) `(frozen)`
- [M2-10c 启动日志分级 + S4 自检门控（2026-12-17）：累计 657M → 472.5M（-28.1%）](status/PERF_M2_10C_2026-12-17.md) `(frozen)`
- [M2-10d 拆点后低风险优化（2026-12-17）：472.5M → 310.9M 中位（-34.2%）](status/PERF_M2_10D_2026-12-17.md) `(frozen)`
- [M2-10 启动阶段慢路径（2026-12-17）：fs 段 2.49G → 1.11G，累计 -32%](status/PERF_M2_10_2026-12-17.md) `(frozen)`
- [性能优化：APIC 定时器 HPET 标定窗口缩短（security 启动阶段 -27.4%）](status/PERF_OPT_APICCAL_2027-01-02.md) `(completed)`
- [性能优化：ext2/blk 缓存槽批量池化（net 启动阶段 -25.3%）](status/PERF_OPT_CACHEPOOL_2027-01-02.md) `(completed)`
- [性能优化：ELF 装载零内核镜像缓冲直映（消除双缓冲）](status/PERF_OPT_ELFDIRECT_2027-01-02.md) `(completed)`
- [性能优化：ELF 页映射、fork 地址空间复制与内核拷贝原语](status/PERF_OPT_EXECCOPY_2027-01-02.md) `(completed)`
- [性能优化：启动子区间细分与 ext2 块缓存重复初始化修复](status/PERF_OPT_EXT2DUP_2027-01-02.md) `(completed)`
- [性能优化：IDE PCI Bus-Master DMA 块传输](status/PERF_OPT_IDE_DMA_2027-01-02.md) `(completed)`
- [性能优化：IDE 从盘空槽探测快速失败（fs 启动阶段 -76.0%）](status/PERF_OPT_IDE_FASTFAIL_2027-01-02.md) `(completed)`
- [性能优化：PS/2 配置字节读取避免键盘抢占（app_framework 启动阶段 -29.8%）](status/PERF_OPT_PS2CFG_2027-01-02.md) `(completed)`
- [性能优化：启动早期时钟/事件日志解除 20ms 惰性 TSC 标定](status/PERF_OPT_TSCCALIB_2027-01-02.md) `(completed)`
- [《赫普OS-报告总览》核验（2026-12-25）](status/REPORT_OVERVIEW_VERIFY_2026-12-25.md) `(completed)`
- [本轮收尾状态（P1 存储 / P3 门禁 / OPEN-02 边界 / SB-25 方案）](status/ROUND_2026-11-26_P1_P3_OPEN02.md) `(frozen)`
- [P0-2 BSD socket API 补全状态（2026-12-19）](status/SOCKOPT_API_FIX_2026-12-19.md) `(frozen)`
- [赫普OS 系统评估与复盘（2026-12-17）](status/SYSTEM_ASSESSMENT_2026-12-17.md) `(frozen)`
- [P0-3 TCP/UDP 健壮性状态（2026-12-19）](status/TCP_UDP_ROBUSTNESS_P0_3_2026-12-19.md) `(frozen)`

## history

- [赫普OS 未关闭问题清单](history/OPEN_BUGS_HISTORY_2026-12-01.md)

**历史 / 参考 / 冻结（2）**

- [DESIGN_ITERATIONS](history/DESIGN_ITERATIONS.md) `(frozen)`
- [DESIGN_REVISION_NOTES](history/DESIGN_REVISION_NOTES.md) `(frozen)`

## history/devlog

- [00-original-full](history/devlog/00-original-full.md) `(frozen)`
- [01-boot-v4.94-v6.46](history/devlog/01-boot-v4.94-v6.46.md) `(frozen)`
- [02-v6.71-v7.65](history/devlog/02-v6.71-v7.65.md) `(frozen)`
- [03-v7.66-v0.10.5](history/devlog/03-v7.66-v0.10.5.md) `(frozen)`
- [04-x64-v0.10.6-v0.10.110](history/devlog/04-x64-v0.10.6-v0.10.110.md) `(frozen)`

## history/security

- [SECURITY_AUDIT_V7.65](history/security/SECURITY_AUDIT_V7.65.md) `(frozen)`

## 历史归档（history/archive）

`API_REFERENCE_V8.05`, `BRAND_GUIDE`, `COMPATIBILITY_LAYER_PLAN`, `DESIGN_V1.11`, `DESKTOP_SHELL_DEVELOPMENT`, `DEVELOPER_GUIDE`, `DEVELOPMENT_PLAN_V0.10.5`, `DEVELOPMENT_PLAN_V7.46`, `DEVELOPMENT_ROADMAP`, `DEVELOPMENT_STATUS`, `DEVELOPMENT_STATUS_V7.10`, `DEVELOPMENT_STATUS_V7.24`, `DYNAMIC_LINKING_V8.34`, `ENVIRONMENT_MAINTENANCE`, `GRAPHICS_SUBSYSTEM_DESIGN`, `GUI_DESIGN`, `HEPBOOT_MATURITY_PLAN`, `HUG_FORMAT`, `INSTALL_GUIDE`, `KERNEL_ARCHITECTURE_ANTI_BURDEN`, `KERNEL_RESOURCE_EXTENSION_V6.76`, `KERNEL_RESOURCE_EXTENSION_V6.77`, `KERNEL_RESOURCE_EXTENSION_V6.78`, `KERNEL_RESOURCE_EXTENSION_V6.79`, `MEMORY_STORAGE_DEVELOPMENT_PLAN`, `MEMORY_VRAM_STORAGE`, `MOBILE_REFACTOR_PLAN`, `PRIORITY_ROADMAP`, `PROJECT_STATUS_V6.80`, `PROJECT_STATUS_V6.81`, `REAL_HARDWARE_TEST_GUIDE_V7.94`, `REFACTOR_PROGRESS`, `REMAINING_TASKS_V0.10.0`, `REMAINING_TASKS_V0.10.5`, `RUST_DEVELOPMENT`, `SECURITY_AUDIT_64BIT`, `STORAGE_MEMORY_PLAN`, `SYSTEM_ARCHITECTURE_V8.40`, `SYSTEM_VERIFICATION_PLAN`, `TODO`, `X86_64_ARCHITECTURE`, `X86_64_DEVELOPMENT_PLAN`, `X86_64_PROGRESS`, `X86_64_SUPPORT_PLAN`

> 归档为只读历史，见 history/ 目录。