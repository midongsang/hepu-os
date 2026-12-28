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
## 4. 第二轮（同日续）：干净 HEAD 实跑 + DOC-04 剩余 12 份校正

**做法**：新增临时 worktree `.hepu-verify`（detached HEAD `43faa927`，不含工作区 drvupd WIP），从零 `make -C kernel/arch/x86_64`、`make -C user`、`make -C tools/gnu-efi`、`make -C tools/hepboot/uefi`、`tools/build_uefi_dual.py`，再用 QEMU 6.2（TCG，OVMF）启动并截图/收串口日志；所有修改都先对源码或实跑日志确认。证据目录：[`evidence-verify-head-2026-12-28/`](evidence-verify-head-2026-12-28/README.md)。

### 4.1 构建/运行实跑摘要

| 项 | 结果 |
|---|---|
| 内核（HEAD `43faa927`，干净） | `hepu-kernel64.bin` **1,065,080 B**（工作区带 drvupd WIP 的旧产物 1,065,528 B，差 448 B）；`C_SOURCES` 188 C + 4 ASM |
| 用户态 | `udesk64.elf` 421,584 B；9 个 `*_gui.elf`（terminal 104,960 / files 210,312 / tasks 123,216 / settings 157,296 / notes 96,248 / calculator 96,344 / editor 96,400 / about 95,880 / systools 109,592 B）；`user/libhepuui` 编成 `libhepuui.a` |
| 引导器 | 需先 `make -C tools/gnu-efi` 生成库；`hepboot_uefi.efi` 106,722 B，`HepuBoot UEFI v0.08`，页脚 `Hepu OS 0.69.3`；`hepboot_uefi.efi` 在 `.gitignore:52` 中被忽略，新 worktree 必须重建 |
| 镜像/启动 | `build_uefi_dual.py` 产 UEFI+GPT 双镜像（256 MB）；`.vm-assets/OVMF_VARS_4M.fd` 的 NVRAM 带 `HepuBootFailCount=92` → 菜单 `previous boot failures: 92 -> protection mode forced`；经 QEMU 监控口发 `c`+`1` 后进 `[BOOT] Mode: 64-bit x86_64` |
| 首启 | `auth status=none` → `[OOBE] start: first boot wizard` → `[LOCK] boot lock deferred: OOBE active`；OOBE 显示“创建你的账户 步骤 4/4”，页脚“赫普 OS 0.69.3”（截图 `boot_menu.png`/`final_desktop.png` 等） |
| 配 `/account.conf` + `/system.conf(lock=0)` 后 | `auth status=configured user=dev role=2` → `[LOCK] boot lock disabled by /system.conf (lock=0)` → `[LOCK] boot lock disabled; entering desktop directly`；`[USER64] exec: /bin/udesk64.elf` → `[DESK-SHELL] K2.1 multi-window userspace desktop pid=101` |
| 桌面实测 | `[DESK-SHELL] ui cfg loaded ... bar=32 sidebar=10,50 280x500 island=120x28/20 weather=140,160 120x120/36/16 clock=380,200/48/20 cc=360x390 dock_margin=12 radius=12 fonts=12/14/18`；`app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7`；`ui_scale auto boot target=100% active`、`display backend switch=1 modes=16 cur=1920x1080 scale=100%`；`glass+soft-shadow enabled glass_radius=10 shadow_passes=3`；点侧栏手柄 `sidebar open (persist=1)` 列出 9 应用；点 About → `layout app=ABOUT win=1 scope=builtin default=620x440 min=440x320 actual=620x440 fs_modes=0x0 maximizable=1 launcher_rank=10 dock_rank=8`、`COMMIT first frame app_pid=104 win=1`；About 窗口显示 `HEPUOS 0.69.3 · X86_64 · RING3 DESKTOP`、`CPU 2 CORES`、`MEMORY 979 MB TOTAL / 860 MB AVAILABLE`、`DISPLAY 1920 X 1080 32 BPP`、`FALLBACK 80x25 TEXT CONSOLE + SHELL` |

### 4.2 12 份文档逐条处置

| 文档 | 核对发现 | 处置 |
|---|---|---|
| `architecture/OVERVIEW.md` | 当前版本单写 0.69.1，与 `version.h` 0.69.3 并存；内核大小写的是工作区 WIP 产物 | 版本改双口径（正式基线 0.69.1 / 运行时 0.69.3 候选）；内核大小改干净 HEAD 1,065,080 B 并注明 WIP 值 |
| `architecture/KERNEL_SCOPE.md` | 原 active，内容为旧内核/旧边界（含已解决的越界①、hpdesk owner） | 加 frontmatter `historical` + `superseded_by: [OVERVIEW.md, KERNEL.md]` + 顶部归档横幅（188 C+4 ASM、1,065,080 B、现状引用） |
| `architecture/UNIFIED_SOURCE_TREE.md` | 同上，且 `shared/` 清单按旧 Makefile 口径 | 改 `historical` + `superseded_by: [OVERVIEW.md]` + 横幅列出 64 位实编 18 个 shared .c；DOC-01 措辞“本轮未重核” |
| `architecture/GRAPHICS_STACK.md` | 无 frontmatter，讲 S4 前 hpdesk 栈 | 加 `historical` + `superseded_by` + 归档横幅（现役 ring3 `desk_shell` + `libhepuui` + `k2apps`；`gfx64.c` + `display_backend.h`/lfb+mirror；无 virtio-gpu 源码） |
| `architecture/GRAPHICS.md` | frontmatter 标 active；`graphics.h` 体系仅 32 位引用、virtio-gpu 无源码 | 改 `historical` + 标题后归档横幅；旧 32 位图形子系统受 `GFX32_IN_64` 守卫 |
| `architecture/VISUAL_SPEC.md` | 7 处仍是 hpdesk 令牌/旧深色主题/旧终端配色 `#121814/#8FD6B0`；`Theme` 块 ring3 不读 | 重写为现役 ring3 口径：`desk_ui_cfg_t` 默认值/`config.hsqml` UI 键与实跑日志一致；`load_pal()` 三套色板（默认浅暖/DEEP TEAL/WARM AMBER）；终端新配色 `#000000/#47E27A/#5FC98F/#303030/#FF9070`；壁纸 `512×288` PNG、`glass_radius=10 shadow_passes=3`；旧 hpdesk 数值收进 §6 历史基线 |
| `architecture/WINDOW_LAYOUT_SYSTEM.md` | 策略表 12 行（含 Image/Viewer/Device/Disk/Log），无 Notes/About/System Tools；§7 API 是已退役 `hs_ui.h`；门禁脚本只测 hpdesk | frontmatter source_of_truth 改 `desk_shell.c` `g_app_specs`；加“现状落地”横幅；§6 改为真实 9 应用（default/min/fs_modes/maximizable/ranks，其中 5 个沉浸位=0x1、Tasks/System Tools 不进 Dock）；注明 `COMPACT/REGULAR/WIDE` 仅少量窄窗分支、`audit_ui_layout.py`/`window_layout_matrix.py` 仅覆盖 hpdesk |
| `architecture/DESKTOP_INTERFACE.md` | 原无 frontmatter；§五/§7 写“64 位经注册表进 hpdesk”“`desk_scale_hint` 由 hpdesk 导出”“fb owner 已有 owner 即 -1”等 | 加 frontmatter；§五 更新为 64 位唯一后端 ring3 `udesk`（`/bin/udesk64.elf`）、`display_name` 保留、失败 -3 落文本模式、legacy bootopt 忽略；§7.1/7.4/7.5/7.7/7.8 按 `desk_runtime.c`/`desk_udesk.c`/`x86_64/Makefile` 校正（`desk_scale_hint` 64 位恒 100；同 pid acquire 幂等；`desktop64_run()` 不再逐帧循环）；加 §7.10 校对记录 |
| `architecture/GUI.md` | 原 active，仅 11-12 代际注记且指向现已 historical 的 ARCHITECTURE_LAYERS/DESKTOP_SHELL | 改 `historical`；代际注记改指 `OVERVIEW.md` 3.5/5.1/5.2 + ring3 源码（`user/apps/desk_shell`、`user/libhepuui`、`user/apps/k2apps`），旧文档注明已归档 |
| `architecture/MEMORY_STORAGE.md` | 顶部注记写“8MB 内核堆（kheap64.c）”，实际 `kheap64.c:191` `KHEAP_SIZE (32*1024*1024)`；图形桌面全直链内核态已不准确 | 改 32MB 内核堆并注行号；注明 S4 起桌面在 ring3；块缓存 256×512B、swap 2MB/512 slots 源码复核一致 |
| `architecture/BOOT_FLOW.md` | 11-17 行号已漂移；§4.1 仍写 hpdesk 收尾；缺 OOBE/锁屏实际日志与失败计数实跑 | 基线改 `43faa927` 并注明行号漂移以符号为准；顶部加 QEMU 实跑条目（菜单 v0.08/0.69.3、fail 92→强制保护、`c`+`1` 进 64 位、OOBE/lock 日志）；§4.1 步骤 5、§5.1 按源码/实测更新（`oobe_ui_start`/`oobe_ui_active` `oobe_ui.c:438/456`，调用点 `desk_shell.c:11064/11067`）；§5.3 锁屏实现注明 ring3 纸面 |
| `specs/API_REFERENCE.md` | 版本说明写 sys_version 对齐 0.65.0；正文“内核版本 0.65.0”“系统调用 114 项” | 改 0.69.1（正式基线）/0.69.3（候选）；调用数改 154 项（113 语义 + 39 外部 + 2 ENOSYS + 0 桩，注明 WIP 多 1 项为 155） |
| `guides/REAL_HARDWARE_TEST.md` | 10/11 Legacy 清单；§2.2 写 `build_uefi_dual.py` 硬编码他处、UEFI 不可上机；P5 预期串口为已不存在的 hpdesk 串 | 顶部加状态校正横幅；划掉过期两句并说明 UEFI 构建链已产出 QEMU/OVMF 可启动镜像（真机未复测，HW-02 真机侧未关）；P5 改现役 `[USER64] exec: /bin/udesk64.elf` + `[DESK-SHELL] K2.1 ...`；注明全文未真机复测、仅源码侧核对 |

### 4.3 实跑/校对中发现的不一致（已登记 `OPEN_BUGS.md`）

1. **版本双口径**：`docs/status/VERSIONING.md` 正式基线 0.69.1 vs `kernel/include/version.h` `HEPU_OS_VERSION "0.69.3"`（引导器/OOBE/About 全显示 0.69.3）→ 已登记 `DOC-06`（P3，只记录不改动，因 `check_docs.py` 规则 1 强制所有 frontmatter==0.69.1）。
2. **仓外镜像脚本与内核账户路径不一致**：`devrun/mkimg64.sh` 写 `/accounts.conf`、`/system.conf(oobe_done=1, lock=0)` 与 `/display.conf(scale=150)`；内核 `auth64.c` 读 `/account.conf`（`ACC_PATH`），ring3 `desk_shell` 缩放读 `/data/k2_uiscale`（日志 `ui_scale ... 100%`），故即便镜像写死 `oobe_done=1`，首启仍进 OOBE；`display.conf scale=150` 未影响 ring3 缩放 → 已登记 `DEV-DEVRUN-01`（P3，工具侧/仓外）。
3. **构建预备依赖**：新 worktree 缺 `tools/gnu-efi` 生成的库与 gitignored 的 `hepboot_uefi.efi`；需先 `make -C tools/gnu-efi`、`make -C tools/hepboot/uefi`（已在证据 README 与 `REAL_HARDWARE_TEST` 横幅记录）。
4. **OVMF_VARS 夹具带失败计数**：`.vm-assets/OVMF_VARS_4M.fd` NVRAM 存 `HepuBootFailCount=92`，导致默认进保护模式；本轮通过 QEMU monitor `sendkey c`+`1` 进入 64 位（`C` 清计数是否正确写 NVRAM 未单独验证）。
5. **QEMU 输入链路限制**：HMP `sendkey` 走 PS/2，ring3 桌面键盘走 XHCI USB HID，打字不可靠（OOBE 步骤 4/4 未能用键盘完成）；鼠标经 PS/2 相对移动与点击可用；本轮桌面交互取证以鼠标点击为主。

### 4.4 仍未覆盖（新登记 `DOC-05`）

`docs/guides/BUILD.md`、`DEVELOPER_QUICKSTART.md`、`ENVIRONMENT.md`、`INSTALL.md`、`NATIVE_SDK.md`、`QEMU_GDBSTUB.md` 及 `docs/specs/DRIVER_OPS.md`、`DYNAMIC_LINKING.md`、`HUG_FORMAT.md`、`NATIVE_ABI.md` 等**未在第二轮逐条复核**；其中可能仍含旧构建命令/旧版本/旧路径。`OLD` 计划与 `historical` 文档按规则不改正文。

## 5. 第二轮校验证书

```bash
python3 tools/check_docs.py            # warns=0 errors=0
python3 tools/gen_docs_index.py        # 更新 docs/README.md（GUI 移入历史段）
python3 tools/gen_docs_index.py --check
python3 tools/gen_syscall_doc.py --check   # 提交态：154 项一致（工作区 WIP 为 155）
```

> 提交范围：只 `git add docs/`（含证据目录 4 张 PNG 与本 README）；drvupd WIP 与 `tools/` 下未提交改动不在本轮提交。远端 push 仍无凭据，未推送。

## 6. 第三轮（同日续）：DOC-05 剩余 guides/specs 全部复核

按相同口径（先读源码/脚本，再改文档；引用路径逐个 `[ -e ]` 核对）处理 DOC-05 点名的 10 份，并顺带修正根 README 构建步骤与 `DESIGN.md`/`USB.md` 的明显过期处。

| 文档 | 核对发现 | 处置 |
|---|---|---|
| `guides/BUILD.md` | 全篇为 0.62.1 时代：`make` 一把梭、只有 `build_v250/hepu-kernel.bin`、内核 4.1 MB、HepuBoot v1.02、`tools/qemu/x`、`build/hepu-os-uefi-v0.08.img`、旧 syscall 步骤；与实际 64 位构建链完全不符 | **整篇重写**：宿主依赖、最短构建 6 步（含 `make -C user`）、`tools/release_build.sh` 发布流水线、QEMU/OVMF 参数、校验入口、代码约定；所有路径/命令对照 `README.md`、`tools/release_build.sh`、`build_uefi_dual.py`、`make_single_img64.sh`、`make_uefi_img.py` 及 2026-12-28 clean HEAD 实跑 |
| `guides/DEVELOPER_QUICKSTART.md` | 12-26 内容新鲜；仅场景 B 路径需确认 | 核对 `user/libhepuui/{include,src}`、`hello_gui.c`、`k2apps` 均存在；updated→12-28，补路径抽查/未重跑 QEMU 的边界说明 |
| `guides/ENVIRONMENT.md` | 旧路径（另一会话目录 `hepu_os_src`）、不存在的 `tools/bin`/`tools/firmware`/`build/hepu-os-v0.62.1.img`、`build_esp.py`、ELF“PT_INTERP 拒绝”旧口径 | 前半重写为当前环境事实/命令/排障（gnu-efi 必建、gitignored efi、OVMF VARS 失败计数、缺工具包名）；外部参考表 ELF/UEFI 两行修正 |
| `guides/INSTALL.md` | 顶部已有“32 位历史”警告，但仍 `status: active`；指路指向 README 已不存在的「系统安装所需配置」；警告所述 5 个缺失文件仍缺 | 改 `status: historical`；警告补 2026-12-28 复核；指路改为 README「先看桌面 / 从源码构建」+ UEFI 真机未复测 |
| `guides/NATIVE_SDK.md` | 12-26 内容正确；引用路径存在 | updated→12-28，补路径抽查（`tools/hug/hug.c` v0.3.0、`tools/hbuild/hbuild.c` v0.2.0、示例、probe 脚本、p14/d1 gate）；注明系统内工具沿用 12-26 证据 |
| `guides/QEMU_GDBSTUB.md` | 符号 `kernel_main64` 不存在（实际 `x86_64_kernel_main`，`nm` 可证）；“静态 ELF 默认基址 0x50000000”与 `user/user.ld`（原生 `0x40000000`）不符；示例地址 `0x50003017` 无对应文件 | 修正符号与基址说明（原生 `[0x40000000,0x50000000)` / 兼容 `0x50000000`）、改通用 addr2line 用法；加 frontmatter + 核对注记 |
| `specs/DRIVER_OPS.md` | 旧文 `read/write` 写成 lba/buffer/count*512、只列 3 类设备、缺 `ioctl/irq_handler`；设备选择含义错（实际 0=IDE/1=USB） | 按 `driver_framework.h`/`drv_register64.c`/`drv_mgr64.c`/`storage_hal64.c` 重写：ops 真实签名（offset/size 字节语义）、10 个已注册驱动、驱动管理器 API、storage HAL 四层读路径（USB→AHCI(root)→drv ops→IDE fallback）、blk_cache 写穿约束 |
| `specs/DYNAMIC_LINKING.md` | 主体是 32 位 i386 设计稿；含待办 `[ ]` 项与 11-11 的 64 位状态注记 | 改 `status: historical`，顶部说明 64 位现役契约看 `NATIVE_ABI.md`（`compat_gate.c`/`uproc_loader64.c`/`user_process.c`），旧行号未重核；32 位 `user/ldso/` 保留 |
| `specs/HUG_FORMAT.md` | 12-26 内容与源码一致（抽查） | updated→12-28，补 HUG3 header 96B / `HG3I` / `version=3` 与 `tools/hug/hug3_impl.inc`、`hug` v0.3.0、`hbuild` v0.2.0 一致性核对；未完成项维持原口径 |
| `specs/NATIVE_ABI.md` | 12-16 内容与源码一致（抽查 `compat_gate.c` 常量、`linux_map[460]`、`user_stack64.c` 栈顶 0x70000000、auxv 定义） | updated→12-28，补源码复核注记；`user_process.c` 行号沿用快照未逐行重核 |
| `README.md`（根） | 「从源码构建」漏了 `make -C user -j4`；新克隆仓库无 `user/build`，`build_uefi_dual.py` 会把空 `/bin` 打进镜像 | 在 64 位内核与 32 位内核两行之间补 `make -C user -j4` 并注明原因（BUILD.md §2 同步说明） |
| `architecture/USB.md` | 0.62.1 快照标题；`hepushell_render`/`hsinput` 是 hpdesk 口径；蓝牙编号写旧 P0-5 | 加 2026-12-28 校对注记：UHCI→EHCI→XHCI 回退仍成立、QEMU `qemu-xhci` 实跑日志、桌面/光标/输入归 ring3 `desk_shell`、蓝牙编号 `P3-11` |
| `architecture/DESIGN.md` | 版本说明写“当前版本 0.62.1”；“微内核”叙述与单体内核现状并列 | 版本说明改 0.69.1 正式基线 / 0.69.3 候选并指向 `OVERVIEW.md`/`KERNEL.md` 为实现现状；明确本轮未逐条重核 2395 行正文 |

**未在本轮逐条核对（边界）**：其余 `architecture/`（`ANTI_BURDEN`/`BRAND_GUIDE`/`PHILOSOPHY`/`SHELL_DESIGN`/`GRAPHICS_BOUNDARY`）、`boot/`（5 份 11 月初设计稿）、`planning/` 计划文档、`status/` 历史证据目录属于设计/规划/取证材料，非“现状契约”；若其中出现与现状冲突的表述，以 `OVERVIEW.md`/`KERNEL.md` 与源码为准，留待后续按需校订（不新开开放项：按文档性质它们不承诺现状）。

## 7. 第三轮校验证书

```bash
python3 tools/check_docs.py            # warns=0 errors=0
python3 tools/gen_docs_index.py        # docs/README.md 重生成（INSTALL、DYNAMIC_LINKING 移入历史段）
python3 tools/gen_docs_index.py --check
python3 tools/gen_syscall_doc.py --check
```

## 8. 第四轮（同日续）：剩余现行类文档全量过目（用户要求“全部”）

用户明确要求先“全部”了解清楚再继续修复。本轮把第三轮留作边界的 `architecture/` 6 份、`boot/` 5 份全部过目（目录/关键结论/现状段；原则与 VI 类只确认性质），并逐份列出 `planning/` 51 份、`status/` 129 份、`design/` 30 份、`audit/` 6 份、`security/` 7 份确认性质（不逐行通读历史记录）；对仍自称“现状”的段落按源码校正，对设计稿/时点评估/计划/证据记录不改成现状。

| 文档 | 核对发现 | 处置 |
|---|---|---|
| `architecture/DESIGN.md`（2395 行） | 过目目录与各章结论段、核对 §12/§14.1/§15.1：主体是原则/产品/评估/路线叙述，但 §12“已完成开发成果”、§14.1“现状基线（0.54.6）”、§15.1“现状基线（0.54.6）”仍以旧时点描述现状（无页缓存/swap/VFS、AC97/驱动枚举等与现役 64 位不符） | 顶部注记改为“已过目目录与现状段、本文为设计叙述非现状清单”；§12、§14.1、§15.1 就地加 2026-12-28 校对注记（vfs64/blk_cache/swap64 已存在、驱动注册表 10 项、exec 已支持 PT_INTERP 解释器加载见 OVERVIEW §3.1、无 GPU 驱动） |
| `architecture/ANTI_BURDEN.md` | §十“当前状态”写于 0.10.5：称 UEFI 为规划/原型、BIOS 为当前引导 | 加顶部校对注记：原则仍有效，现状段已过期，现状看 `OVERVIEW.md`/`KERNEL.md`（现役 UEFI→64 位内核→ring3 桌面） |
| `architecture/SHELL_DESIGN.md` | “当前实现状态（0.62.1）”把 shell 说成当前唯一/过渡入口 | 加校对注记：当前正常入口是 ring3 桌面/`desk_shell`，`shell64.c` 为回退/维护入口；“70+ 命令”未逐项重数 |
| `architecture/GRAPHICS_BOUNDARY.md` | 无 frontmatter 的 32 位图形攻坚期边界文档，§五含 32 位状态表 | 加校对注记：规则/脚本现行（`tools/check_gfx_boundary.sh` 存在），本轮只实跑 64 位 UEFI/GOP，32 位表未重跑 |
| `architecture/PHILOSOPHY.md`、`BRAND_GUIDE.md`、`ARM64_REALBOARD_EVAL.md` | 分别为哲学/原生契约、VI 手册、带 `draft-evaluation` 的静态评估（自述未上真板）；未发现与源码冲突的“现状”断言 | 不改正文（只读通览） |
| `boot/BOOTLOADER_DECISION_LIMINE.md` | 11-12 决策意见；§2.3/2.4 说 UEFI 线“未接进 64 位主线/写死路径/跳 32 位壳”，已过时：`hepboot_uefi.c:663` `KERNEL64_PATH=\KERNEL64.BIN`、`:1751` 加载、`:2040` `jump_to_kernel_64(0x100000,...)`；`build_uefi_dual.py:15` 已改相对自身路径，12-28 QEMU/OVMF 实跑成功 | 加校对注记说明时点事实已变（另记源码规模/EFI 字节为当时值），保留 HepuBoot 的结论不变 |
| `boot/BOOT_SPLASH_DESIGN.md` | 启动画面方案 A/B 设计稿（09-24），无“现状”自称 | 加注记：设计稿非实现清单，现实现见 `tools/hepboot/` 与验证证据 |
| `boot/HEPBOOT_DESIGN.md`、`BOOTLOADER_DEFINITION_PLAN.md`、`UEFI_BOOT_DESIGN.md` | 已有“正文为 v0.13~0.33 设计稿、以 Makefile 实际编入为准”版本说明；通览确认属设计/规划稿 | 不改正文 |
| `planning/`（51 份） | 均为带日期的计划/决策/评估稿（ROADMAP 由日常维护；其余含 M70、M5、XASH、hpdesk 迁移、RUST、SMP 等，多为 `active` 但正文是计划而非现状契约） | 仅通览标题/结论定位，不改历史计划正文；其中 2026-12-26 两条（`DESKTOP_APPEARANCE_MIGRATION`、`ROUTE_AND_PRIORITIES` 纠偏）明确 **hpdesk 是外观/能力正统基线、ring3 是现役入口**，后续修复不得再按“K2 新外观替代 hpdesk”理解 |
| `status/`（129 份，含证据目录外 md）、`design/`（30）、`audit/`（6）、`security/`（7） | 除 `OPEN_BUGS`/`VERSIONING`/`SYSTEM_TOOLS`/`VM_INSTANCES`/两本 ledger 外均为带日期的状态快照、决策记录、审计/安全报告与证据；按记录性质不改写 | 不修改；`OPEN_BUGS`/`VERSIONING`（已含候选 0.69.3 注）/`SYSTEM_TOOLS`/`VM_INSTANCES` 抽查未见与 12-28 现状冲突的硬断言 |

**本轮结论**：现行契约类文档（`architecture` 22、`boot` 5、`guides` 6、`specs` 5、根 `README`）已全部过目；仍有“现状”自称的旧基线已就地标注/校正，其余设计/规划/记录类按其性质保留原文。未新开开放项。仍未实跑：32 位内核、Legacy/MBR 单镜像、`tools/release_build.sh`、真机 UEFI。

## 9. 第四轮校验证书

```bash
python3 tools/check_docs.py
python3 tools/gen_docs_index.py
python3 tools/gen_docs_index.py --check
```

## 10. 第五轮（同日续）：常青 status / 根项目文档 / design 契约记录

用户要求继续校对。本轮转向此前按“记录类”未逐份改写的常青文档、根目录社区文档与 design 目录中仍有“生效/状态”自称的文档，逐条对源码核实。

| 文档 | 核对发现 | 处置 |
|---|---|---|
| `docs/status/SYSTEM_TOOLS.md` | 2026-12-09 台账快照。三处与现状不符：①`swapon/swapoff` 写“无 swap 子系统”，实际 64 位 `swap64.c` 已就绪（`[SWAP] ready (2MB, 512 slots)`，`shell64.c:2730-2749` `free` 读 `swap64_get_stats`）；②`ping` 写“无 ICMP 发送路径”，实际 `net64_icmp.c` 有 `icmp64_ping()`、`net64.c:64-89` 入网后探测网关，缺的只是 shell 命令；③服务段写“daemon/存活探测/崩溃恢复未实现”，实际 OPEN-06 已接 `residentd`（`process64_full.c:813`、`services.c:1117-1128 restart_on_failure=1`、`services_monitor_poll` 在 shell/desktop 空闲轮询） | 顶部加 2026-12-28 校对注记；就地修正 swap/ping/服务监督三行；其余命令存在性未逐条复跑，注记中明确以 `shell64.c` 为准 |
| `docs/status/VM_INSTANCES.md` | 脚本路径写成旧 `shots/.shot.sh|.bootmenu.sh|.record.sh`（仓库实际为 `tools/vmshot/{shot,shot_w,bootmenu,record}.sh`，`shots/` 目录不存在）；`hepboot_uefi.c` 行号注 `:1655-1658` 已漂移，现 `load_config():1698`、`init_gop():1703` | 顶部加注记并同步三处脚本路径、行号说明；并发/快照/网络取证等规则未改 |
| `SUPPORT.md` | 快速开始只 `make clean && make`（仅 32 位内核）再 `make_single_img64.sh`，缺 `make -C tools/gnu-efi`、`make -C tools/hepboot/uefi -B`、`make -C kernel/arch/x86_64`、`make -C user` 与 UEFI 镜像脚本；QEMU 512M/无 OVMF；依赖表缺 `gcc-multilib`/`gdisk`/`dosfstools`/`ovmf`；回归节仍列旧 `gui_test.py` 7 场景 | 快速开始、构建依赖、回归测试三节按 `docs/guides/BUILD.md`/根 `README.md` 与现有脚本重写；沟通渠道/版本策略保留 |
| `CONTRIBUTING.md` | 开发节写 `make` + `make test`；根 `Makefile` 只有 `clean/all`，并无 `test` 目标，且 `make` 只编 32 位内核 | 改为 32/64 构建 + 文档校验 + `gate64.sh`/`gate.sh` 入口，保持原有问题处理原则 |
| `docs/design/FS_CONTRACT.md` | 状态“生效”，但 §1 称“64 位直调 `ext2_64_*`，没有 VFS”，与现行 VFS64（`vfs64.c`/`vfs64_ext2.c`/`vfs64_dev.c` 编入 Makefile）不符 | 顶部加注记：§1 过时，§2 盘上不变式/§4 边界/`fs_conform.sh` 回归要求仍有效（本轮未重跑） |
| `docs/design/VFS64.md` | 484 行 v1 设计落地记录，“哪些 syscall 已走 VFS”为当时快照 | 顶部加注记限定为 v1 记录，现状以 `vfs64.c`/`API_REFERENCE`/`SYSCALL_ABI` 为准 |
| `docs/design/K0_USER_DESKTOP_PROTOCOL.md` | 2026-12-19 K0 初始协议；此后已增 `HDESK_MSG_CAPS`/`HDESK_CAP_RESIZE`/`HDESK_EV_RESIZE`/`HDESK_MSG_TEXT_CARET=9`/`HDESK_EV_TEXT=4`（`desk.h:34-51`） | 顶部加注记，协议常量以 `desk.h` 为准 |
| `docs/design/ARCH_REUSE_DECISION_2026-12-01.md`、`SYSTEM_LAYOUT_AND_NAMESPACES_2026-11-26.md` | 均 `status: active` 的时点决策/基线：文内“32/64 共用 hpdesk、下一步用户态桌面”“当前 64 位 156 个 C、shared/desktop 含 hpdesk/hs_apps/hs_ui/hsqml”“seccomp64.h 待归位”等已随 S4/后续整理变化 | 顶部加 2026-12-28 校对注记（决策/红线仍有效；64 位现编 188 C+4 ASM，`shared/desktop` 只编 7 文件，`seccomp64.h` 已归位） |
| `docs/security/*`（4 份审计报告 + 2 份规范 + OPEN_SOURCE_POLICY）、`docs/audit/*`（6 份，2026-11-17 只读审计）、`docs/design/` 其余 26 份无状态/无日期记录 | 均为带日期审计/决策记录或政策规范；规范类（`BUG_FIX_GUIDELINES`、`OPEN_SOURCE_POLICY`）为流程约束非现状清单；本轮未发现需就地修正的“当前能力”硬断言 | 不改正文；历史缺陷的当前状态以 `OPEN_BUGS.md` 为准（security 审计中多项已修复并移到 history） |
| 其他根文档（`README.md`、`SECURITY.md`、`TRADEMARK.md`、`CODE_OF_CONDUCT.md`、`CONTRIBUTORS.md`） | `README.md` 构建/QEMU 块第三轮已核对（含 `make -C user -j4`）；其余为政策/社区文本 | 未改 |

**本轮结论**：除 `docs/status/` 下 119+ 份带日期报告与 `docs/history/`、`docs/design/` 历史记录外，现行契约/台账/根文档中残留的现状冲突已清完；本轮未新增开放项。

## 11. 第六轮（同日续）：代码卫生与静态门禁复核

用户要求“继续校对，随便检查项目的代码卫生”。本轮对 64 位编入源码、工具脚本与构建门禁做静态检查（不改产品源码、不动 drvupd WIP），并顺手修复 3 处工具/构建脚本问题：`tools/check_stage2_bss.py` 的 `PT_BASE/PD_ENTRIES` 仍停在 S2e 前的 `0x2F00000/24`（实际 `stage2_64.S` 已是 `0x3100000/25`，导致当前内核被误报规则 2 FAIL；已同步并加运行时交叉校验，6/6 PASS）；`kernel/arch/x86_64/Makefile` 的 `$(KERNEL_DIR)/../arch/x86/boot_guard.c` 假路径改为真实路径；`tools/audit_layout.py` 将 S4 后按设计仅 32 位的 6 个 `shared/desktop` 文件登记为 `S4_32_ONLY_SHARED` 说明项，配合路径修复后 `errors=0`。检查记录与剩余 P3（`OPEN-TOOL-CONCURRENCY-01` 脚本全局 pkill/固定 `/tmp`、`OPEN-TOOL-QUALITY-01` `code_quality.py` 高噪声、`OPEN-HYG-STR-01` 64 位源码 1 处 TODO 与 45 处危险字符串族静态命中待核对）见 [CODE_HYGIENE_AUDIT_2026-12-28.md](CODE_HYGIENE_AUDIT_2026-12-28.md)。本轮未跑 QEMU、未重新 clean 构建，32 位/Legacy/发布脚本/真机仍未复核。

## 12. 第七轮（同日续）：代码卫生续查（干净构建 + strcpy 实查）

在 `git archive 454d8c1e` 的干净副本从零构建：64 位内核 rc=0（26 warnings/0 errors，1,064,952 B）、用户态 rc=0（3 warnings/0 errors）、32 位内核 rc=0（99 warnings/0 errors，1,950,516 B）；clean 副本 `check_stage2_bss` 6/6 PASS、`check_boot_layout` OK、`audit_layout` errors=0。据此修正上一轮“增量 0 warning”的口径：clean 构建有 26+3（+32 位 99）条告警，登记 `OPEN-BUILD-WARN-01`（P3）。对 45 处危险字符串族命中逐项复核，确认两处真实越界并登记：`OPEN-FS-RENAME-01`（P1，`ext2_64.c:2638/2652` 无检查 `strcpy` 至 128B 栈缓冲，`SYS_RENAME` 路径可达 254B）与 `OPEN-SVC-DESC-01`（P2，`services.c:1118/1250` 83/92B 字面量写入 64B `description`，覆盖相邻字段，`svc-probe` 覆盖 `status_func`）。其余 41 处经核对为已有边界检查/安全短字面量/声明实现/短路径测试，`OPEN-HYG-STR-01` 关闭。另将全局 `pkill`/`pgrep` 扩查至 10 个脚本（扩充 `OPEN-TOOL-CONCURRENCY-01`），修复 7 个现行文档 9 处断链（剩 2 处归档链接），证据 `docs/status/evidence-hygiene-2026-12-28/`。产品源码未改、未跑 QEMU。
