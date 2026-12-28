---
title: BUILD
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: guides
source_of_truth: 根目录 README.md「从源码构建」、tools/release_build.sh、tools/build_uefi_dual.py、tools/make_single_img64.sh、tools/make_uefi_img.py、kernel/arch/x86_64/Makefile、user/Makefile
supersedes: null
---

# 赫普OS 构建指南

> 2026-12-28 按干净 HEAD（`43faa927`）实跑校对：第 2 节第 1–4、6 步已实际执行（`-j2` 并行；含 gnu-efi、HepuBoot UEFI、64 位内核、用户态、UEFI/GPT 镜像构建与 QEMU/OVMF 启动到 ring3 桌面），第 5 步 32 位内核与第 3 节 `release_build.sh` 本轮未实跑（命令/顺序取自 README、`tools/release_build.sh` 源码）；证据在
> [`docs/status/evidence-verify-head-2026-12-28/`](../status/evidence-verify-head-2026-12-28/README.md)。
> 旧版 BUILD.md 里 `make` 一把梭、`build_v250/hepu-kernel.bin` 唯一产物、内核 4.1 MB、HepuBoot v1.02、`tools/qemu/x` 等说法已不适用于 64 位主线，已删除。

## 项目现状（一句话）

- 32/64 位 x86 单体内核（调度/内存/文件系统/网络/驱动在 ring0），64 位主线桌面是 **ring3 Hepu Desktop**（`user/apps/desk_shell` → `/bin/udesk64.elf`，9 个内置 `*_gui.elf` 应用）；32 位保留并行内核与 ring3 `udesk` 窗口合成器。
- 引导：**HepuBoot UEFI**（`tools/hepboot/uefi`，`HepuBoot UEFI v0.08`，源码内含 `Hepu OS 0.69.3`）是默认交付路径；另保留 Legacy/MBR 单镜像脚本作 32/64 兼容路径。
- 版本串双口径：`docs/status/VERSIONING.md` 正式基线 `0.69.1`，`kernel/include/version.h` 与运行时显示 `0.69.3`（候选）；见 `OPEN_BUGS.md` `DOC-06`。
- 内核规模（HEAD `43faa927` 干净构建）：`build_x86_64/hepu-kernel64.bin` **1,065,080 B**，188 个 C + 4 个 ASM。

## 1. 宿主依赖

```bash
sudo apt install build-essential gcc-multilib binutils python3 \
  gdisk dosfstools e2fsprogs mtools qemu-system-x86 ovmf
```

- 必需：`gcc`（64 位内核用 `-m64`；32 位内核与 stage2 需要 `-m32`，即 `gcc-multilib`）、`binutils`（ld/objcopy/nm）、`python3`、`make`。
- 镜像工具：`sgdisk`（gdisk）、`mkfs.ext2`（e2fsprogs）、`debugfs`、`mtools`；`build_uefi_dual.py` 还会用 `mkfs.vfat`（dosfstools）。
- 虚拟机：`qemu-system-x86_64` 与 OVMF（`OVMF_CODE_4M.fd`/`OVMF_VARS_4M.fd`，Debian/Ubuntu 在 `/usr/share/OVMF/`）。
- 内置 gnu-efi：`tools/gnu-efi` 随仓库提供源码，**需先 `make -C tools/gnu-efi` 生成库**，`tools/hepboot/uefi` 才能链接。

## 2. 从源码到可启动镜像（最短路径）

```bash
git clone https://github.com/midongsang/hepu-os.git
cd hepu-os

make -C tools/gnu-efi               # 1) 内置 gnu-efi 库
make -C tools/hepboot/uefi -B       # 2) hepboot_uefi.efi（gitignored，必须重建）
make -C kernel/arch/x86_64 -j4      # 3) 64 位内核 → build_x86_64/hepu-kernel64.bin/.elf
make -C user -j4                    # 4) 64 位用户态 → user/build/udesk64.elf + *_gui.elf 等
make -j4                            # 5) 可选：32 位内核 → build_v250/hepu-kernel.bin
python3 tools/build_uefi_dual.py    # 6) UEFI+GPT 双内核镜像 → /tmp/hepu_uefi_dual.img（256 MB）
```

- 第 4 步 `make -C user` 不能省：`build_uefi_dual.py` 把 `user/build/*.elf` 扁平化打进 rootfs `/bin/`，内核按 `/bin/<name>.elf` 执行；新克隆仓库没有 `user/build`。（根 README 旧版列表漏了这一步，2026-12-28 已补。）
- 镜像布局：保护性 MBR + GPT：ESP（FAT32，128 MB，含 `/EFI/BOOT/BOOTX64.EFI`、`/KERNEL64.BIN`、`/HEPBOOT.CFG`）+ ext2 根分区（120 MB，含 `rootfs/` 树与 `/bin/*.elf`）；输出路径可用环境变量 `HEPU_IMG=/path/out.img` 覆盖。
- 构建失败常见原因：`tools/gnu-efi` 未编译（`libefi.a` 缺失）；`tools/hepboot/uefi/hepboot_uefi.efi` 缺失（被 `.gitignore` 忽略）；缺 `sgdisk`/`mtools`/`mkfs.ext2`/`mkfs.vfat`（脚本会打印缺哪个包）。

## 3. 正式发布流水线（`tools/release_build.sh`）

需要一次产齐 Legacy 单镜像、UEFI 镜像、32 位 rootfs 并跑发布门禁时：

```bash
JOBS=4 bash tools/release_build.sh          # 要求工作区干净；输出 dist/v<version>/
# 只构建不跑门禁：HEPU_RELEASE_SKIP_GATE=1 JOBS=4 bash tools/release_build.sh
```

顺序（源码 `tools/release_build.sh`）：①32 位内核 `make` → `build_v250/hepu-kernel.bin` 等产物；②64 位内核 + `make -C user`；③`tools/make_single_img64.sh` → `hepu64_single.img`（Legacy/MBR）；④`tools/make_uefi_img.py` 基于单镜像生成 `hepu64_uefi.img`；⑤`tools/make_32bit_disk.sh` → `hepu32_rootfs.img`；⑥写 `SHA256SUMS` 与 `manifest.json`，默认随后在**同一份镜像字节**上跑 `tools/release_gate.sh`。

## 4. QEMU 运行

UEFI/OVMF（推荐，与 2026-12-28 实跑一致）：

```bash
qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS_4M.fd \
  -drive format=raw,file=/tmp/hepu_uefi_dual.img \
  -m 1024 -smp 2 -vga std -serial file:/tmp/hepu_serial.log
```

- 串口日志混有二进制字节，`grep` 需带 `-a`，或 `tr -d '\000'` 后再看。
- 若沿用旧 OVMF VARS 副本，NVRAM 里可能有 `HepuBootFailCount≥3`，启动菜单会强制 Protection Mode；在菜单按 `C` 清计数（或换一份干净 VARS）再选 64 位。
- Legacy/MBR 单镜像（`tools/demo.sh --img hepu64_single.img --legacy`）只在需要对照 32 位/Legacy 路径时使用；UEFI 镜像 LBA 0 是保护性 MBR，没有 BIOS 引导代码，不能当 Legacy 盘启。

## 5. 校验与回归入口

```bash
python3 tools/check_docs.py            # 文档规则：0 错 0 警
python3 tools/gen_docs_index.py --check
python3 tools/gen_syscall_doc.py --check   # SYSCALL_ABI 与源码号表/桩一致（工作区有 WIP 时按 WIP 统计）
bash tools/gate64.sh                   # 64 位门禁（需要 QEMU/OVMF；见脚本帮助）
```

## 6. 代码约定（保持）

- **命名**：函数/变量 `snake_case`，宏 `UPPER_SNAKE_CASE`，类型 `*_t`；64 位内核源码在 `kernel/arch/x86_64/`，跨架构共享在 `kernel/shared/`。
- **C 风格**：4 空格缩进；函数头用 `/* ... */` 注释块；提交信息用 `类型: 摘要`（常见 `DOC:`、`FIX:`、`FEAT:`），正文写清实跑证据与边界。
- **新增系统调用（64 位）**：在 `kernel/include/syscall.h` 分配号并更新 `SYS_MAX` → `kernel/arch/x86_64/syscall64_full.c` 加处理器/包装 → 必要时改 `kernel/arch/x86_64/syscall_num_check.h` → 跑 `python3 tools/gen_syscall_doc.py > docs/specs/SYSCALL_ABI.md` 更新 ABI 文档，并在 `docs/specs/API_REFERENCE.md`/`SYSCALL_ABI.md` 核对口径。32 位号表与 64 位不同，以源码生成的 `SYSCALL_ABI.md` 为准。
- **新增用户态应用**：源码放 `user/apps/<name>_gui/` 或 `user/apps/k2apps/<name>_gui.c`，把目标（如 `$(BUILD_DIR)/<name>_gui.elf`）加入 `user/Makefile` 的 `TARGETS` 并写对应规则；`user/build/*.elf` 会被镜像脚本自动扫进 `/bin/`。界面控件用 `user/libhepuui`，不要直接碰 framebuffer。
- **驱动**：统一通过 `kernel/shared/drivers/driver_framework.h` 的 `drv_desc_t`/`drv_ops_t` 注册（64 位注册在 `kernel/arch/x86_64/drv_register64.c`），存储访问经 `storage_hal64.c` 的 `storage_hal_read/write`（块缓存 `blk_cache64.c`）；接口细节见 `docs/specs/DRIVER_OPS.md`。
- **文档随代码走**：实跑/源码改动后同步 `docs/status/OPEN_BUGS.md`（未完成不得写成已完成）与 `docs/planning/ROADMAP.md`。

## 7. 相关文档

- [README「从源码构建」](../../README.md#从源码构建)
- [DEVELOPER_QUICKSTART](DEVELOPER_QUICKSTART.md)（HepuOS 原生/跨平台应用开发工具链）
- [NATIVE_SDK](NATIVE_SDK.md)（`hepu-cc`/`hbuild`/`hug` 系统内指南）
- [ENVIRONMENT](ENVIRONMENT.md)（宿主环境与外部权威参考）
- [REAL_HARDWARE_TEST](REAL_HARDWARE_TEST.md)（真机 checklist，仅源码侧核对，未真机复测）
- [OVERVIEW](../architecture/OVERVIEW.md)（系统架构总览）