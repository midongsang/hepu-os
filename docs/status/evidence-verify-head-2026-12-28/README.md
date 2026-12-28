---
title: "验证证据：clean HEAD 构建 + QEMU/OVMF 实跑 64 位桌面（2026-12-28）"
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: status
source_of_truth: kernel/arch/x86_64/Makefile、user/Makefile、tools/hepboot/uefi、rootfs/etc/hepushell/config.hsqml
---

# 验证证据：clean HEAD 构建 + QEMU/OVMF 实跑（2026-12-28）

本轮“自己跑一遍代码”是为了核对文档中的现状陈述。构建在**干净临时 worktree**（`git worktree add --detach ../.hepu-verify 43faa927`）里做，
不含当时工作区的 drvupd WIP，避免把未提交功能算进提交态事实。

## 1 构建

| 步骤 | 命令 | 结果 |
|---|---|---|
| 64 位内核 | `make -C kernel/arch/x86_64 -j2`（worktree `.hepu-verify`） | 成功；`build_x86_64/hepu-kernel64.bin` = **1,065,080 B**（工作区带 drvupd WIP 的旧产物为 1,065,528 B） |
| 用户态 | `make -C user -j2` | 成功；产出 `udesk64.elf` 421,584 B 与 9 个 `*_gui.elf`（terminal 104,960 / files 210,312 / tasks 123,216 / settings 157,296 / notes 96,248 / calculator 96,344 / editor 96,400 / about 95,880 / systools 109,592 B） |
| 内置 gnu-efi | `make -C tools/gnu-efi` | 成功；新 worktree 里 `tools/gnu-efi/x86_64/lib/libefi.a` 等库原本未生成，必须先跑这一步 |
| UEFI 引导器 | `make -C tools/hepboot/uefi` | 成功；`hepboot_uefi.efi` 106,722 B，内含 `Hepu OS 0.69.3`、`HepuBoot UEFI v0.08`（该 .efi 是 gitignore 的构建产物，仓库里没有现成文件时需本步） |
| 镜像 | `devrun/mkimg64.sh .hepu-verify verify-head-2026-12-28`（仓外工具，调用 `tools/build_uefi_dual.py`） | 成功；`hepu.img` 256 MB UEFI/GPT 镜像（含 ESP `HEPUBOOT.EFI` 与 ext2 根分区） |

## 2 启动环境

- QEMU 6.2.0（`.toolchain/pkg/root2/usr/bin/qemu-system-x86_64`），TCG（无 `/dev/kvm`），`-m 1024 -smp 2 -display none -vga std -nic user,model=e1000 -device qemu-xhci -device usb-kbd -device usb-mouse`
- 固件：`.vm-assets/OVMF_CODE_4M.fd` + 该目录的 OVMF NVRAM 变量副本；串口写文件，monitor 走本机 unix socket（未起任何网络监听）。
- 镜像配置：ext2 根分区写入 `/account.conf`（`user=dev role=2`，hash 为夹具口令）与 `/system.conf`（追加 `lock=0`）。
  说明：`devrun/mkimg64.sh` 写的是 `/accounts.conf`，而内核 `auth64.c` 读取 `/account.conf`，两者不一致（见第 4 节）。

## 3 运行时观察（与截图对应）

- 引导菜单：`1. Hepu OS 64-bit graphical desktop`、`2. Hepu OS 32-bit (no KERNEL32.BIN)`、`3. Protection Mode`；NVRAM 累计失败 92 次时显示 `previous boot failures: 92 -> protection mode forced`、`C clear`；实跑经 QEMU monitor 发 `c` 与 `1` 后进入 64 位图形模式 → `boot_menu.png`（`C` 是否真正写入 NVRAM 清零、真实键盘时序，本轮未单独验证）。
- 引导器加载并跳转 64 位内核，串口出现 `[BOOT] Mode: 64-bit x86_64`；内核加载 `/bin/udesk64.elf` 后：
  - `[DESK-SHELL] K2.1 multi-window userspace desktop pid=101`
  - `[DESK-SHELL] ui cfg loaded path=/etc/hepushell/config.hsqml bar=32 sidebar=10,50 280x500 island=120x28/20 weather=140,160 120x120/36/16 clock=380,200/48/20 cc=360x390 dock_margin=12 radius=12 fonts=12/14/18`
  - `[DESK-SHELL] app specs n=9 launcher_order=0,1,3,6,5,4,2,7,8 dock_order=0,1,3,6,5,4,7 dock_count=7`
  - `[DESK-SHELL] ui_scale auto boot target=100% active`、`display backend switch=1 modes=16 cur=1920x1080 scale=100%`
  - 壁纸 `/usr/share/wallpapers/wallpaper.png`（512×288 PNG）加载成功（`final_desktop.png` 等截图为深青色壁纸底）
- 首启无 `/account.conf` 时：`[DESK-SHELL] auth status=none user=- role=0` → `[OOBE] start: first boot wizard`、`[LOCK] boot lock deferred: OOBE active`（画面上为创建账户步骤 4/4，页脚“赫普 OS 0.69.3”）。
- 写入 `/account.conf` + `/system.conf` `lock=0` 后：`auth status=configured user=dev role=2`、`[LOCK] boot lock disabled by /system.conf (lock=0)`、`[LOCK] boot lock disabled; entering desktop directly` → 直接桌面 `final_desktop.png`。
- 鼠标点击左侧手柄：`[DESK-SHELL] sidebar open (persist=1)`，侧栏 Apps 页列出 9 个应用（Terminal/Files/Settings/Editor/Calculator/Notes/Tasks/About/System Tools）→ `final_sidebar.png`。
- 点击 About：`launch request /bin/about_gui.elf`、`layout app=ABOUT win=1 scope=builtin default=620x440 min=440x320 actual=620x440 fs_modes=0x0 maximizable=1 launcher_rank=10 dock_rank=8`、`COMMIT first frame app_pid=104 win=1`；窗口显示 `HEPUOS 0.69.3 · X86_64 · RING3 DESKTOP`、`KERNEL 64-BIT X86_64 SMP`、`DESKTOP HPDESK RING3 - /BIN/UDESK64.ELF`、`MEMORY 979 MB TOTAL / 860 MB AVAILABLE`、`DISPLAY 1920 X 1080 32 BPP`、`FALLBACK 80x25 TEXT CONSOLE + SHELL` → `final_about.png`。

## 4 本轮发现的文档/工具与源码不一致

1. **版本号两个口径**：`docs/status/VERSIONING.md` frontmatter 仍是 `0.69.1`（正式发布基线），正文注明 `0.69.3` 为“候选（未发布）”；而 `kernel/include/version.h` 的 `HEPU_OS_VERSION` = `0.69.3`，引导器、OOBE 页脚、About 窗口都显示 `0.69.3`。文档应同时写明“正式基线 0.69.1 / 源码与运行时版本串 0.69.3 候选”。
2. **`devrun/mkimg64.sh` 写错账户文件**：写入 `/accounts.conf`，内核 `kernel/arch/x86_64/auth64.c` 实际读 `/account.conf`（`ACC_PATH`）；`oobe_done=1` 也不被 ring3 OOBE 使用（它看 `SYS_AUTH` 的 configured 状态 + `config.hsqml` 的 `UI.skip_oobe`）。这是仓外验证工具的漂移，不是内核 bug。
3. **`display.conf` 的 `scale=150` 未生效**：ring3 在 1920×1080 下 `ui_scale auto boot target=100% active`，运行时 `scale=100%`；与 `VISUAL_SPEC` 所述默认 100% 一致，但 `mkimg64.sh` 写的 `_disp.conf` 是旧 hpdesk 口径。
4. **引导器源码重建依赖**：干净 worktree 里 `tools/gnu-efi` 只有源码无已编译库，`make -C tools/hepboot/uefi` 需先 `make -C tools/gnu-efi`；`hepboot_uefi.efi` 被 `.gitignore` 忽略，仓库里不随源码交付。
5. **启动失败计数会留在 OVMF NVRAM**：反复中断启动会累加 `HepuBootFailCount`，≥3 后菜单强制 Protection Mode，需在菜单按 `C` 清零（源码逻辑见 `BOOT_FLOW.md` / `hepboot_uefi.c`；本轮在 QEMU 实际遇到强制保护模式，`c`+`1` 后进入 64 位，但 `C` 清零写 NVRAM 未单独验证）。

## 5 未验证范围

- 32 位内核路径、`tools/make_single_img64.sh`（Legacy/MBR）路径未在本轮实跑。
- 真机（物理机）未测，`docs/guides/REAL_HARDWARE_TEST.md` 的条目只做了源码侧核对。
- drvupd（`SYS_DRIVER_REPO_FETCH`）是工作区未提交 WIP，不在本轮 clean HEAD 构建与验证范围。