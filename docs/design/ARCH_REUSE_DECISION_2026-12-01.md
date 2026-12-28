---
title: 64 位代码接入 32 位的取舍（2026-12-01）
status: active
sys_version: 0.69.1
updated: 2026-12-01
owner: architecture
source_of_truth: Makefile；kernel/arch/x86_64/Makefile；tools/audit_layout.py
supersedes: null
---

# 64 位代码接入 32 位的取舍

> **2026-12-28 校对注记（时点决策记录）**：本文依据 2026-12-01 的 32/64 清单与布局，结论（不把 64 位桌面主循环加进 32 位白名单、共享层下沉 `kernel/shared`）仍有效；但「下一步是用户态桌面 / hpdesk 32/64 共用」已继续演进：S4 起 64 位内核不再链接 `hpdesk.c`/`hs_apps.c`/`hs_ui.c`/`hsqml.c`，64 位默认/唯一桌面走 ring3 `udesk64.elf`（`desk_shell`），`hpdesk` 保留为外观基线；64 位当前编译清单为 188 C + 4 ASM（见 `kernel/arch/x86_64/Makefile`），32 位白名单与源文件计数请以当时清单/`tools/audit_layout.py` 重跑为准。

## 1. 结论

**不把 `arch/x86_64` 下的桌面应用/主循环继续加进 32 位白名单。** 白名单已从 7 项降到
4 项（`l10n64.c`、`hs_ime.c`、`ttf64.c`、`png64.c`）。`hs_ui.c`、`hsqml.c`、
`hs_text_utf8.c`、`hs_apps.c`、`hpdesk.c` 已经移到 `kernel/shared/desktop`，不再走
白名单；`hs_apps.c` 的 32 位平台符号由 `arch/x86/hs_apps32_compat.c` 补齐。白名单
仍是历史例外，不是可复制的接入方式。

**共享桌面层已经打通，下一步是用户态桌面。** `hs_ui` / `hsqml` / `hs_apps` /
`hpdesk` 现在由 32/64 两侧编译同一份 `kernel/shared/desktop` 源码；`hpdesk.c`
里只保留 `#ifdef __x86_64__` 的固件/ACPI 平台分支。按 `desk_surface` 契约继续把
`gfx64_*` / `font64_*` / `process64_*` 收口到平台适配层，然后进入 P3。

**JPEG 是能力缺口，不是架构主线。** `jpeg64.c` 确实是 32 位缺失项（
`docs/audit/03-arch-asymmetry.md` #14），但它依赖 stb 的 `<stdlib.h>`，当前 32 位
交叉环境没有 32 位 libc 头；先把解码器挪到 `shared/media` 并补平台分配器，再谈接线。
这项排在共享桌面之后，不抢主线。

## 2. 逐项判定

| 模块 | 判定 | 依据 | 处置 |
|---|---|---|---|
| `ttf64.c` | 已接 | `ttf32.c` 是手工拷贝，diff 只有 `ttf64_cjk_has`；32 位调用方本来就调 `ttf64_*` | 已提交 `22c28c7`：32 位直接编译 `ttf64.c`，删除副本 |
| `hs_apps.c` | **已下沉，32 位已接** | 4,851 行纯 UI；已移到 `kernel/shared/desktop`，`hs_apps32_compat.c` 把 20 个链接符号全部定义/转调；32 位链接 0 未定义 | 仍是临时平台适配，后续把符号收口到 `desk_platform` 契约 |
| `hpdesk.c` | **已下沉，32/64 共用** | 11,723 行桌面主循环；已移到 `kernel/shared/desktop`，两侧编译同一份源码；32 位通过 `hpdesk32_deps.c` 的同签名图元接口运行 | 64 专属的固件/ACPI 分支仍用 `#ifdef __x86_64__` 隔离，后续收口到平台 ops |
| `desktop64.c` | **不接** | 64 位桌面主循环，绑 `keyboard64` / `mouse64` / `shell64`；32 位没有同签名输入后端 | 留在 64 位；未来由用户态桌面事件循环取代 |
| `hsservices.c` | **不接** | `docs/design/SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md` 已把它归类为“64 桌面服务集成/平台适配”，不是架构无关实现 | 服务注册单一事实源继续是 `kernel/sched/services.c` |
| `font64.c` | **暂不接** | 32 位已有同构的 `font32.c`（点阵 + 缩放 + 2x2 抗锯齿），不是能力缺口；`font64.c` 依赖 `gfx64.c` 的 `font8x16[128][16]`，32 位是 `hepu_font8x16` 一维表 | 等共享字体层确定后再统一，避免为“少一个文件”制造符号桥 |
| `jpeg64.c` | **接，但先下沉** | 32 位无对应解码器；但 stb 需要 `<stdlib.h>`，32 位环境当前无 i386 libc 头，直接编译失败 | 移到 `kernel/shared/media`，补 `jpeg_set_allocator()` 一类的平台分配接口，再接壁纸/图片查看 |
| `kernel/shared/*` | **接契约，不接影子实现** | `gfx_algo.c` / `lib_shared.c` / `debug_shared.c` 编了但调用方为 0；`lib_shared` 是逐字节循环，不能替换热路径 `memcpy` | 只接有真实调用方、契约稳定的实现；不为了“看起来共享”硬接 |

## 3. 为什么不能“把 64 位桌面文件都编进 32 位”

`docs/design/SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md` 的 R3 红线写得很清楚：
`arch/x86` 与 `arch/x86_64` 互不直接 include，唯一例外是 `HP_DESK_DEPS` 白名单的
纯软件文件。把 `hs_apps.c` 直接塞进白名单会带来三个问题：

1. **符号债**：直接编入时 `nm -u` 有 90 个引用，扣掉 32 位内核已定义后仍有 20 个
   链接缺口，集中在 `auth64_*`、`ext2_64_*`、`usb64_*`。补齐它们需要一层平台适配，
   后续每改一个 64 接口都要同步。
2. **方向债**：D-8 的目标是桌面搬用户态、32/64 共用桌面。把 `hs_apps.c` 留成
   arch 白名单，会让“内核内桌面”这条即将退役的路径更粗，未来搬迁时要拆两次。
3. **布局债**：`audit_layout.py` 会把新的跨 arch 引用记为例外；例外越多，红线越难守。

本轮实际处置：`hs_apps.c`、`hpdesk.c` 连同 `hpdesk.h`、`hs_apps.h`、`png64.h`、
`jpeg64.h`、`hsservices.h`、`hsinput.h`、`l10n64.h`、`hs_ime.h`、`hs_icons_data.h`、
`hs_battery_glyph.h`、`hs_systools.h` 下沉到 `kernel/shared/desktop`；`spinlock.h`
移到 `kernel/include`，32 位不再从白名单回追桌面主循环。白名单只剩 4 个真正
平台相关的后端文件（`l10n64.c`、`hs_ime.c`、`ttf64.c`、`png64.c`）。

## 4. 执行顺序

### P0：冻结白名单（本轮）

- 不再向 `HP_DESK_DEPS` 增加 `arch/x86_64` 文件。
- 新增 32 位复用必须走 `kernel/shared`，且两侧构建清单同时收录（R5）。

### P1：纯 UI 基础件下沉（已完成 2026-12-01）

- 已把 `hs_ui.c/.h`、`hsqml.c/.h` 移到 `kernel/shared/desktop`；
  这两个文件只依赖 `<stdint.h>/<stddef.h>` 和自身头，无硬件、无 64 后端。
- 两份 Makefile 改路径，`-I kernel/shared/desktop` 两侧补齐；32 位
  `HP_DESK_DEPS` 从 7 项降到 4 项。
- 验收实测：32/64 构建 0 error，32 位冒烟
  `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1`，`tools/audit_layout.py`
  `errors=0`，`tools/gate.sh` 六项全过 `GATE: PASS`。

### P2：桌面运行时共享（已完成 2026-12-01）

- 已完成：`hs_apps.c/.h`、`hpdesk.c` 与桌面头（`hpdesk.h`、`png64.h`、
  `jpeg64.h`、`hsservices.h`、`hsinput.h`、`l10n64.h`、`hs_ime.h`、
  `hs_icons_data.h`、`hs_battery_glyph.h`、`hs_systools.h`）下沉到
  `kernel/shared/desktop`；`hs_apps32_compat.c` 定义/转调 20 个 32 位平台符号，
  32 位链接 0 未定义。
- 32 位和 64 位编译同一份 `shared/desktop` 源码；`HP_DESK_DEPS` 只剩真正
  平台相关的 4 个后端（`l10n64.c`、`hs_ime.c`、`ttf64.c`、`png64.c`）。
- 边界：`hpdesk.c` 的固件/ACPI 分支仍在 `#ifdef __x86_64__` 内；32 位不伪造
  电池/ACPI 数据。`shell_set_output`、USB、文件关联仍是明确的过渡实现。
- 验收：32/64 构建 0 error；32 位非带盘冒烟
  `serial=1 initrd=1 net=1 desk=1 fault=0 bound=1 lines=816`；32 位带盘冒烟
  `ext2_mounted=1`、`p3-security` 2/2/0；`tools/audit_layout.py` errors=0；
  `tools/gate.sh` GATE: PASS。64 位镜像启动另修了 stage2 的 1MB 加载上限
  （扩到 1.25MB，32 位内核后移到 LBA4700），S4 自检通过。窗口功能仍未逐项取证。

### P3：用户态桌面（D-8）

- 地基已比原计划多：32 位 `sys_fb.c` 已有 `SYS_FB_ACQUIRE/RELEASE` 并经
  `MAP_PHYS` 把 LFB 映射进 ring3；64 位 `syscall64_full.c` 也有同名 syscall。
- 32 位：`SYS_MMAP` 的 `MAP_PHYS` 已存在，剩余工作是把 `SYS_FB_DESC` 的
  LFB 映射、输入事件分发、用户态桌面主循环接成一条链。
- 64 位：保留 `SYS_FB_ACQUIRE/RELEASE` 的前台所有权，补用户态合成器与
  内核退让路径。
- 共享 UI 代码以 `desk_backend_t` 注册；内核只留 `desk_registry` 与帧缓冲后端。
- 验收：同一份桌面二进制在 32/64 都能启动；内核内桌面可关闭。

## 5. 不做什么

- `hs_apps.c` / `hpdesk.c` 已在 `shared/desktop`，但 `arch/x86/hs_apps32_compat.c`
  仍是过渡平台层；下一步把符号收口到 `desk_platform` 契约，不把过渡层当成终态。
- 不把 `desktop64.c` / `hsservices.c` 直接加进 32 位构建。
- 不为了“让 32 位多几个窗口”复制 64 位后端桩。
- 不用 `shared_memcpy` / `shared_memset` 替换内核热路径。
- 不把 `jpeg64.c` 留在 `arch/x86_64` 再以第 5 个白名单文件接进 32 位。

## 6. 与既有文档的关系

- 分层判据：`docs/architecture/ARCHITECTURE_LAYERS.md`
- 统一源码树与 shared 现状：`docs/architecture/UNIFIED_SOURCE_TREE.md`
- 目录职责与 R1–R6 红线：`docs/design/SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md`
- 双架构能力缺口：`docs/audit/03-arch-asymmetry.md`
- D-8 用户态桌面：`docs/planning/TECH_DEBT_ROUTE.md` D-8
