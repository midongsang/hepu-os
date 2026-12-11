# `tools/demo.sh` 证据（2026-12-11）

状态：脚本结构、参数解析、截图路径和保护模式路径已验证；当前沙箱没有
`qemu-system-x86_64`，真实 QEMU 启动未在本机执行。

## 改动

新增 `tools/demo.sh`，目标是让已有 Release 镜像不重新构建就能跑起来：

- 默认在 `dist/` 下找最新的 `hepu64_uefi.img`；没有则回退 `hepu64_single.img`
- `--img` 指定镜像，`--legacy` 走 Legacy BIOS，`--uefi` 强制 UEFI
- UEFI 模式自动探测 `/usr/share/OVMF`、`/usr/share/edk2`、`/usr/share/qemu`
  以及仓库旁的 `.vm-assets` 兜底；找不到时打印 apt 安装命令并退出 2
- OVMF 变量存储复制到 `.run/demo-*/OVMF_VARS.fd`，不写系统文件
- `--text` 在启动菜单发送 `3`，进入保护模式（`hepu.graphics=0`）
- `--shot [SEC]` 等桌面标记出现后截图；最多等 `SEC` 秒，默认 75
- 运行时文件全部在 `.run/`；镜像用 `snapshot=on`，不写回发布资产
- 不自动构建、不使用 sudo、不写仓库外运行文件

README 的“快速开始”增加两条运行命令，避免陌生人先看到整页编译步骤。

## 验证

```text
bash -n tools/demo.sh                         # 语法通过
bash tools/demo.sh --help                     # 帮助文本完整
QEMU64=/bin/true bash tools/demo.sh --dry-run # 选中 dist/v0.69.1/hepu64_uefi.img
QEMU64=/bin/true bash tools/demo.sh --legacy --dry-run
QEMU64= bash tools/demo.sh                    # 缺 QEMU，退出 2，打印 apt 命令
QEMU64=/bin/true OVMF_CODE=/nope/... bash tools/demo.sh --dry-run
                                               # 缺 OVMF，退出 2
```

- `raw/demo-help.txt`：帮助文本。
- `raw/demo-dryrun-uefi.txt`：UEFI 解析结果，含 OVMF pflash 参数。
- `raw/demo-dryrun-legacy.txt`：Legacy 解析结果，含 `-boot c`，无 pflash。
- `raw/demo-no-qemu.txt`：缺 QEMU 的安装提示，退出码 2。
- `raw/demo-no-ovmf.txt`：缺 OVMF 的安装提示，退出码 2。

## 边界

`raw/demo-fake-shot.txt` 和 `raw/demo-fake-text.txt` 使用 `/tmp` 里的假
QEMU 进程验证脚本控制流：它只负责写串口标记、响应 monitor 的
`screendump`/`quit`，不是真实启动。两项都退出 0，截图文件落在
`.run/demo-*/screenshot.png`，保护模式日志包含 `[PROTECT]`。

真实 QEMU 启动需要带 `qemu-system-x86` 和 OVMF 的环境；验收命令：

```bash
# 桌面截图
bash tools/demo.sh --shot 75

# 保护模式
bash tools/demo.sh --text
```
