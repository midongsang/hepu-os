---
title: "文档时效体检与校正（2026-12-28）"
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: status
source_of_truth: kernel/arch/x86_64/Makefile、kernel/arch/x86_64/syscall64_full.c、user/apps/desk_shell/desk_shell.c、user/Makefile
---

# 文档时效体检与校正（2026-12-28）

> 做法：不按文档自述判断时效，先读源码（Makefile 的 C_SOURCES、`syscall.h`/`syscall64_full.c`、`desk_shell.c`、`user/Makefile` 等），
> 再改文档。只改本次能对到源码的条目；没复核的不算已校正，列在文末。

## 1. 本轮按源码校正

| 文档 | 原说法（过期） | 源码事实 | 处置 |
|---|---|---|---|
| `architecture/OVERVIEW.md` | 当前版本 0.64.0 | `docs/status/VERSIONING.md` frontmatter = 0.69.1 | 改为 0.69.1 |
| `architecture/OVERVIEW.md` | 默认图形是内核 `desktop64 + hpdesk`，`hepushell.c` 作废 | S4（2026-12-27）起 64 位默认是 ring3 `desk_shell`（`/bin/udesk64.elf`，`user/apps/desk_shell`）：`Makefile:12` `DESK_DEFAULT ?= udesk`、`desktop64.c:155-244` `desktop64_run()` 只做初始化→`desk_start()`→失败落文本控制台；64 位 `C_SOURCES` 无 `hpdesk.c`/`hs_apps.c`/`hs_ui.c`/`hsqml.c` | 改写作图、3.5 表、5.1/5.2 表；5.2 改为 9 个 ring3 内置应用（`desk_shell.c:65` `N_BUILTIN_APPS 9`，`g_app_specs` 见 `:472`，实现在 `user/apps/k2apps/*_gui.c`） |
| `architecture/OVERVIEW.md` | IPv6「❌ 源码不存在」 | `Makefile:82-83` 编入 `net64_ipv6.c`、`net64_udp6.c`；主体能力与边界见 `NET64_STACK_2026-12-18.md`、`IPV6_FULL_P1_1_2026-12-19.md` | 改为 ✅ 基本并写边界 |
| `architecture/OVERVIEW.md` | HTTP/1.0；DNS 仅一行；Socket 为「本机 loopback，不是 e1000/TCP」 | `socket64.c` 双栈 AF_INET/AF_INET6 + UDP/TCP，loopback 与 e1000 均已验收；`net64_http.c` HTTP/1.1 GET/POST/HEAD/302/chunked；`net64_dns.c` A/AAAA/CNAME/... + 抗投毒 | 3.4 / 5.4 表同步 |
| `architecture/OVERVIEW.md` | 5.5 第三方库未接入=无图像解码；7 内核大小 4–6 MB、100+ C 文件；9.4 IPv6 缺口、9.8 IPC 未实现 | `build_x86_64/hepu-kernel64.bin` 1,065,528 B；`C_SOURCES` 188 个 C + 4 个 ASM；内核 `png64.c`/`jpeg64.c` 与 ring3 `wp_png.c`/`wp_jpeg.c` 已做解码；`sysv_shm.c`/`sysv_sem.c` 已编入 | 5.5 补注、7 数值更新、9.4/9.8 改写为现状边界 |
| `architecture/KERNEL.md` | 「桌面 hpdesk 也在内核里，ring3 没有窗口/输入契约」；桌面表指向 hpdesk/hs_ui；网络只列 IPv4 系 | 同 S4；64 位桌面 = `desk_udesk.c`/`desk_runtime.c`/`desk_surface.c`/`desktop64.c` + ring3 `desk_shell`；`Makefile` 网络编入 IPv6/UDPv6 + TLS1.2 | 顶部现状注记、2.3 表两行改写 |
| `architecture/KERNEL.md` | 4.3 标题「（0.64.0）」，统计「111 项 = 65 + 36 + 10 ENOSYS」；5.3 标题「（0.64.0）」 | 提交态 `syscall.h` `SYS_MAX 270`；`gen_syscall_doc` 统计 154 项 = 113 语义 + 39 外部 + 2 ENOSYS + 0 桩（与 `specs/SYSCALL_ABI.md` 一致） | 去掉版本号；统计改为 154 项，并注明以 SYSCALL_ABI.md 为准 |
| `architecture/ARCHITECTURE_LAYERS.md` | `status: active`，按内核态 hpdesk 栈讲「谁在画像素」 | 该栈 64 位已退役（S4） | 改为 `status: historical` + `superseded_by` + 顶部归档说明；正文不动 |
| `architecture/DESKTOP_SHELL.md` | `status: active`，2026-10-22 的 hpdesk 时代开发指南 | 同上 | 改为 `status: historical` + `superseded_by` + 顶部归档说明；正文不动 |

本轮还核过但未发现需改的：`README.md`（12-28 已同步 ring3/P2-3 现状）、`ROADMAP.md`（12-28 入口）、`BOOT_FLOW.md`（旧 hpdesk 段已标「已冻结参考，非当前默认桌面」）、`API_REFERENCE.md`/`UNIFIED_SOURCE_TREE.md`/`GUI.md`/`MEMORY_STORAGE.md`（已有代际/号表声明）、`ARCHITECTURE_LAYERS` 之外的 `GRAPHICS_BOUNDARY.md`（`Makefile` 的 `GFX32_IN_64` 守卫仍在）。

## 2. 已知但不在本轮完成的边界

- **未提交的 drvupd WIP**：工作区 `kernel/include/syscall.h` 已有 `SYS_DRIVER_REPO_FETCH 270`、`SYS_MAX 271`，`syscall64_full.c` 有 `wrap_driver_repo_fetch`；`docs/specs/SYSCALL_ABI.md` 仍是提交态的 154 项。该功能未完成、未提交，等 drvupd 收口时再跑 `python3 tools/gen_syscall_doc.py > docs/specs/SYSCALL_ABI.md`，不在本轮把它写成完成。
- **其余现行文档未逐条复核**（已登记 `OPEN_BUGS.md` DOC-04）：`GRAPHICS_STACK / GRAPHICS / VISUAL_SPEC / WINDOW_LAYOUT_SYSTEM / DESKTOP_INTERFACE / KERNEL_SCOPE / UNIFIED_SOURCE_TREE / GUI / MEMORY_STORAGE / BOOT_FLOW / specs/API_REFERENCE / guides/REAL_HARDWARE_TEST` 等仍带 0.62–0.64 口径或只有代际注记。`DESKTOP_INTERFACE` 的 `desk_client.c`/`hepu/desk.h` 仍在 `libhepuui` 与 k2apps 中使用，不能整篇当历史；`VISUAL_SPEC` 的 `config.hsqml` 键仍被 ring3 读取——都要逐份对源码判断，不能只改日期。
- **旧计划文档**（`status: historical/frozen/completed`，共 60+ 份）不改正文，只由 `tools/gen_docs_index.py` 自动归入索引“历史 / 参考 / 冻结”段。

## 3. 校验证书

```bash
python3 tools/check_docs.py            # warns=0 errors=0
python3 tools/gen_docs_index.py        # 重生成 docs/README.md（ARCHITECTURE_LAYERS/DESKTOP_SHELL 移出 active 段）
python3 tools/gen_docs_index.py --check
python3 tools/gen_syscall_doc.py --check   # SYSCALL_ABI: PASS（注：--check 只查桩/缺失，不等于文档已重生成）
```