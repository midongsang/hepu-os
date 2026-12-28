# 支持资源 · SUPPORT

## 快速开始

完整构建说明见 [docs/guides/BUILD.md](docs/guides/BUILD.md)，最短路径：

```bash
git clone https://github.com/midongsang/hepu-os.git
cd hepu-os

make -C tools/gnu-efi               # 内置 gnu-efi 库
make -C tools/hepboot/uefi -B       # HepuBoot UEFI v0.08（被 gitignore，必须重建）
make -C kernel/arch/x86_64 -j4      # 64 位内核
make -C user -j4                    # 64 位用户态（udesk64.elf + *_gui.elf）
python3 tools/build_uefi_dual.py    # 256MB UEFI+GPT 镜像 → /tmp/hepu_uefi_dual.img

# UEFI/OVMF 启动（推荐）
qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=OVMF_VARS_4M.fd \
  -drive format=raw,file=/tmp/hepu_uefi_dual.img \
  -m 1024 -smp 2 -vga std -serial file:/tmp/hepu_serial.log
```

需要 Legacy/MBR 单镜像时再执行 `make -j4`（32 位内核）与 `bash tools/make_single_img64.sh`；完整门禁入口是 `bash tools/gate64.sh`（64 位）或 `bash tools/gate.sh`（32+64 联合），见各脚本头部说明。串口日志混有二进制字节，`grep` 需带 `-a`。

## 沟通渠道

| 类型 | 去哪 | 怎么写 |
|---|---|---|
| **疑问 / 讨论** | [GitHub Discussions](https://github.com/midongsang/hepu-os/discussions) | 普通帖子，标题说清楚问题 |
| **Bug 报告** | [GitHub Issues](https://github.com/midongsang/hepu-os/issues) · `bug` 模板 | 标题前缀 + 复现步骤 + serial.log 片段 + 截图 |
| **功能建议** | [GitHub Issues](https://github.com/midongsang/hepu-os/issues) · `enhancement` 模板 | 说清"要什么 / 为什么 / 替代方案" |
| **安全漏洞** | 见 [SECURITY.md](SECURITY.md) | `[SECURITY]` 标题或私有邮件 |

## 版本策略

- **tag 规则**：`vMAJOR.MINOR.PATCH`，三数字递增
  - MINOR 跳级（如 `v0.54` → `v0.55`）= 大功能合并
  - PATCH 递增（如 `v0.54.6` → `v0.54.7`）= 修复 + 仓库整理
- **哪个分支看**：所有开发在 `main`，**没有** develop/feature 分支
- **Release 页面**：当前仓库已清空版本发布，仅保留 `historical-milestones-v1` 历史里程碑源码归档；镜像由 `tools/make_single_img64.sh` 本地构建

## 构建依赖

```bash
sudo apt install build-essential gcc-multilib binutils python3 \
  gdisk dosfstools e2fsprogs mtools qemu-system-x86 ovmf
```

- 编译器：`gcc`（64 位 `-m64`，32 位内核与 stage2 需 `-m32`，即 `gcc-multilib`）、`binutils`、`make`、`python3`。
- 引导器：`tools/gnu-efi` 随仓库提供源码，先 `make -C tools/gnu-efi`；`tools/hepboot/uefi` 需 `make -B` 生成 `hepboot_uefi.efi`。
- 镜像：`sgdisk`（gdisk）、`mkfs.ext2`/`debugfs`（e2fsprogs）、`mtools`、`mkfs.vfat`（dosfstools）。
- 虚拟机：`qemu-system-x86_64` 与 OVMF（`/usr/share/OVMF/OVMF_CODE_4M.fd`、`OVMF_VARS_4M.fd`）；无 KVM 时走 TCG。

### Fresh clone 缺少外部二进制怎么办？

v0.54.7 起，以下文件**不在仓库里**：

| 需要 | fallback |
|---|---|
| `libc.so.6` + `ld-linux` | `ldconfig -p` → 宿主系统 glibc |
| OVMF `.fd` | 宿主 `/usr/share/OVMF/` 或 `apt install ovmf` |
| Secure Boot 密钥 | `tools/hepboot/uefi/secureboot/generate_keys.sh` 本地生成 |
| Shim `.efi` | Fedora shim 项目，真机 Secure Boot 时才需要 |

如果想**完全离线构建**，把宿主 glibc 复制到 `user/apps/dynhello/`：
```bash
cp /lib/x86_64-linux-gnu/libc.so.6       user/apps/dynhello/
cp /lib/x86_64-linux-gnu/ld-linux-x86-64.so.2  user/apps/dynhello/
```

## 回归测试

- 文档门禁：`python3 tools/check_docs.py`（0 错 0 警）、`python3 tools/gen_docs_index.py --check`。
- 64 位运行时门禁：`bash tools/gate64.sh`（内核/用户态/单镜像构建 + `tools/regress/gate64.py` 的 shell UP/SMP2 与 desktop SMP2）。
- 32+64 联合门禁：`bash tools/gate.sh`（32 位构建、VFS 跨启动、带盘冒烟、`gate64.sh`）。
- 专项回归脚本在 `tools/regress/`，QEMU/OVMF 依赖与无 KVM 限制见 `docs/status/VM_INSTANCES.md`。

## 贡献

见 [CONTRIBUTING.md](CONTRIBUTING.md)。

简版：发 PR，标题加 `[feat]`/`[fix]`/`[refactor]`/`[docs]`/`[chore]`，附 serial.log / 截图 / 回归结果。
