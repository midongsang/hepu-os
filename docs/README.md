---
title: 赫普OS 文档索引
status: active
sys_version: 0.69.1
updated: 2026-12-17
generator: tools/gen_docs_index.py
source_of_truth: frontmatter of docs/*
---

# 赫普OS 文档索引

> 本文件由 `tools/gen_docs_index.py` 自动生成，禁止手写。文档分区：`现在是什么`(architecture) / `契约是什么`(specs) / `怎么做`(guides) / `下一步做什么`(planning) / `启动与固件`(boot) / `安全策略与审计`(security) / `现在到哪了`(status) / `过去发生了什么`(history) / `截图`(screenshots) / `架构图`(diagrams)。
> 唯一事实源：VERSIONING.md(版本)、ROADMAP.md(优先级)、SYSCALL_ABI.md(系统调用，源码生成)。


## architecture

- [ANTI_BURDEN](architecture/ANTI_BURDEN.md)
- [ARCHITECTURE_LAYERS](architecture/ARCHITECTURE_LAYERS.md)
- [ARM64_REALBOARD_EVAL](architecture/ARM64_REALBOARD_EVAL.md) `(draft-evaluation)`
- [BOOT_FLOW](architecture/BOOT_FLOW.md)
- [BRAND_GUIDE](architecture/BRAND_GUIDE.md)
- [赫普OS 系统设计（现行）](architecture/DESIGN.md)
- [DESKTOP_INTERFACE](architecture/DESKTOP_INTERFACE.md)
- [DESKTOP_SHELL](architecture/DESKTOP_SHELL.md)
- [GRAPHICS](architecture/GRAPHICS.md)
- [GRAPHICS_BOUNDARY](architecture/GRAPHICS_BOUNDARY.md)
- [GRAPHICS_STACK](architecture/GRAPHICS_STACK.md)
- [GUI](architecture/GUI.md)
- [KERNEL](architecture/KERNEL.md)
- [KERNEL_SCOPE](architecture/KERNEL_SCOPE.md)
- [MEMORY_STORAGE](architecture/MEMORY_STORAGE.md)
- [OVERVIEW](architecture/OVERVIEW.md)
- [Hepu OS 核心哲学与原生契约](architecture/PHILOSOPHY.md)
- [Hepu Shell 设计原则](architecture/SHELL_DESIGN.md)
- [UNIFIED_SOURCE_TREE](architecture/UNIFIED_SOURCE_TREE.md)
- [USB 与无线输入支持（V0.13.62）](architecture/USB.md)
- [VISUAL_SPEC](architecture/VISUAL_SPEC.md)
- [WINDOW_LAYOUT_SYSTEM](architecture/WINDOW_LAYOUT_SYSTEM.md)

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
- [DYNAMIC_LINKING](specs/DYNAMIC_LINKING.md)
- [HUG_FORMAT](specs/HUG_FORMAT.md)
- [NATIVE_ABI](specs/NATIVE_ABI.md)
- [赫普OS 系统调用 ABI（源码自动生成）](specs/SYSCALL_ABI.md)

## guides

- [BUILD](guides/BUILD.md)
- [ENVIRONMENT](guides/ENVIRONMENT.md)
- [INSTALL](guides/INSTALL.md)
- [NATIVE_SDK](guides/NATIVE_SDK.md)
- [QEMU_GDBSTUB](guides/QEMU_GDBSTUB.md)
- [REAL_HARDWARE_TEST](guides/REAL_HARDWARE_TEST.md)

## planning

- [Android HAL 移植方案（ANDROID_HAL_PORTING）](planning/ANDROID_HAL_PORTING.md)
- [BATTERY_STATUS_PLAN_2026-11-27](planning/BATTERY_STATUS_PLAN_2026-11-27.md)
- [COMPATIBILITY_LAYER](planning/COMPATIBILITY_LAYER.md)
- [兼容层落地路线（COMPAT_ROADMAP）](planning/COMPAT_ROADMAP.md)
- [EPOLL_REGRESSION_2026-11-18](planning/EPOLL_REGRESSION_2026-11-18.md)
- [EXEC_PLAN_2026-12-15](planning/EXEC_PLAN_2026-12-15.md)
- [Hepu 完整开发路线图](planning/FULL_ROADMAP.md)
- [赫普OS 中文输入法落地计划](planning/IME_PLAN_2026-11-28.md) `(active (M0-M3 done, M4 next))`
- [内核优化与兼容预埋路线（KERNEL_OPT_PLAN）](planning/KERNEL_OPT_PLAN.md)
- [M5_SCOPE_DECISION](planning/M5_SCOPE_DECISION.md)
- [M70 显示模式与分辨率方案（2026-12-10）](planning/M70_DISPLAY_MODES_PLAN_2026-12-10.md) `(in-progress)`
- [模块化设计准则（MODULARITY）](planning/MODULARITY.md)
- [MULTIARCH_PORT_EVALUATION](planning/MULTIARCH_PORT_EVALUATION.md)
- [NATIVE_TOOLCHAIN_PLAN_2026-12-16](planning/NATIVE_TOOLCHAIN_PLAN_2026-12-16.md)
- [NATIVE_TOOLCHAIN_ROADMAP_2026-12-16](planning/NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md)
- [后续路线与优先级（2026-12-03）](planning/NEXT_ACTIONS_2026-12-03.md) `(historical)`
- [赫普OS 下一阶段路线（度量 / 可靠性 / 架构收敛）](planning/NEXT_PHASE_PLAN.md) `(proposed)`
- [HepuOS 下一阶段规划（2026-12-01）](planning/NEXT_PLAN_2026-12-01.md)
- [NEXT_ROUTE_2026-12-17](planning/NEXT_ROUTE_2026-12-17.md)
- [P1 重排路线（2026-12-02）](planning/P1_ROUTE_2026-12-02.md) `(historical)`
- [P3_BLOCKERS](planning/P3_BLOCKERS.md)
- [组合B：SMP 硬化包实施计划（PLAN_SMP_HARDENING_R5）](planning/PLAN_SMP_HARDENING_R5.md)
- [REGRESS32_FIX_2026-11-18](planning/REGRESS32_FIX_2026-11-18.md)
- [赫普OS 开发路线图（唯一优先级来源）](planning/ROADMAP.md)
- [ROADMAP 事实核对审计（2026-11-18，A 段）](planning/ROADMAP_AUDIT_2026-11-18.md)
- [RUST](planning/RUST.md)
- [SB-25 跨核调度：方案与风险评估（未验证方案）](planning/SB25_SMP_CROSS_CORE_PLAN_2026-11-26.md)
- [SMP 决策对比：选项 A 完整硬化 vs 选项 B 显式单核声明（R5）](planning/SMP_DECISION_A_VS_B_R5.md)
- [SMP 硬化包进度对齐与阶段 5（SB-25）前置设计](planning/SMP_PROGRESS_0_58_4.md)
- [STORAGE_MEMORY](planning/STORAGE_MEMORY.md)
- [SYSTEM_VERIFICATION](planning/SYSTEM_VERIFICATION.md)
- [TECH_DEBT_ROUTE](planning/TECH_DEBT_ROUTE.md)
- [TECH_ROADMAP](planning/TECH_ROADMAP.md)
- [双视图交互方案（VIEW_SWITCH）](planning/VIEW_SWITCH.md)
- [窗口布局开发路线与优先级（2026-12-03）](planning/WINDOW_LAYOUT_ROADMAP_2026-12-03.md)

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

- [Android Limbo 可用性修复记录（0.69.2 / 0.69.3）](status/ANDROID_LIMBO_0_69_3_2026-12-13.md)
- [0.65.0 → 0.68.0 开发台账](status/DEVELOPMENT_LEDGER_0_65_TO_0_68.md)
- [0.68.1 → 0.69.0 开发台账](status/DEVELOPMENT_LEDGER_0_68_TO_0_69.md)
- [DOC03_OVERVIEW_EVIDENCE_2026-12-02](status/DOC03_OVERVIEW_EVIDENCE_2026-12-02.md)
- [文档说法与代码事实校正（2026-12-02）](status/DOC_FACT_CORRECTION_2026-12-02.md)
- [运行证据索引（2026-12-02）](status/EVIDENCE_INDEX_2026-12-02.md)
- [HepuOS 全仓现状审计（2026-12-01）](status/FULL_AUDIT_2026-12-01.md)
- [2026-11-18 四条并行任务的集成交付记录](status/INTEGRATION_2026-11-18.md)
- [2026-12-05 归档分支独有提交整合评审](status/INTEGRATION_2026-12-05.md)
- [当前未关闭问题清单](status/OPEN_BUGS.md)
- [PERF_BASELINE_2026-11-18](status/PERF_BASELINE_2026-11-18.md)
- [PERF_BASELINE_2026-12-15](status/PERF_BASELINE_2026-12-15.md)
- [PERF_EVAL_REVIEW_2026-12-15](status/PERF_EVAL_REVIEW_2026-12-15.md)
- [本轮收尾状态（P1 存储 / P3 门禁 / OPEN-02 边界 / SB-25 方案）](status/ROUND_2026-11-26_P1_P3_OPEN02.md)
- [SYSTEM_ASSESSMENT_2026-12-17](status/SYSTEM_ASSESSMENT_2026-12-17.md)
- [SYSTEM_TOOLS](status/SYSTEM_TOOLS.md)
- [VERSIONING](status/VERSIONING.md)
- [VM_INSTANCES](status/VM_INSTANCES.md)

## history

- [DESIGN_ITERATIONS](history/DESIGN_ITERATIONS.md) `(frozen)`
- [DESIGN_REVISION_NOTES](history/DESIGN_REVISION_NOTES.md) `(frozen)`
- [赫普OS 未关闭问题清单](history/OPEN_BUGS_HISTORY_2026-12-01.md)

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