---
title: NATIVE_SDK
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: guides
source_of_truth: docs/planning/NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md
---

# HepuOS 原生工具链指南（P1 / Gate G3）

本指南说明如何用原生工具链完成：创建 C 工程 → 编译 ELF64 → 运行 → 打包 `.hug`（原生默认 HUG3，HUG2 兼容保留）→ 校验 → 安装到 `/data/apps/<app_id>/` 并启动。HUG3 宿主链路与 HepuOS QEMU 系统内验证已于 2026-12-26 通过烟雾/负向探针与 `p14_gate.sh`/`d1_hug3_gate.sh`（`docs/status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md`）；系统内 QEMU 自举/安装启动回归待补。

## 工具

| 工具 | 路径 | 作用 |
| --- | --- | --- |
| `hepu-cc` | `/usr/bin/hepu-cc` | TCC + 静态 musl sysroot 包装器，默认产出静态 ELF64 |
| `hbuild` | `/usr/bin/hbuild` | 原生构建器：`init / build / run / clean / pack / release`（v0.2.0；native pack 写 HUG3，支持 `assets`；android 目标暂保持 HUG2） |
| `hug` | `/usr/bin/hug` | HUG3/HUG2 打包/解包/信息/校验/安装（兼容读取 HUG0/HUG1；v0.3.0；`info --json` 输出元数据/sha256/size） |

## 交叉构建到安卓（`--target android-arm64`，M3-A2）

HepuOS 系统内的 `hepu-cc` 是 TinyCC 包装器，只能产出 x86_64；要产出能在普通安卓手机上由「赫普服务」（`midongsang/hepu-service`）运行的 arm64 静态 ELF，在**构建机（Linux 宿主）**上用 `hbuild` 的 `--target android-arm64`：

```sh
# 需要 zig（自带 clang + musl）：ZIG 指向 zig 可执行文件，或 HEPU_ANDROID_CC 给完整命令前缀
export ZIG=/path/to/zig
# 或者：export HEPU_ANDROID_CC="zig cc -target aarch64-linux-musl"

hbuild build --target android-arm64      # → aarch64-linux-musl 静态 ELF（链接加 -O2 -static -s，构建后核对 e_machine=183）
hbuild pack  --target android-arm64      # → build/<name>.hug（当前仍为 HUG2，供赫普服务 0.5.x；HUG3 在 D3 接入）：manifest target_arch ["arm64"]、runtime "native64"、session 取 hepu.json 的 "session"（默认 none；图形应用写 display）
```

- `hepu.json` 新增可选字段 `"session"`：`"none"`（默认，文字输出，赫普服务进运行页）或 `"display"`（共享画布全屏显示 + 触摸）。
- 打包用的 `hug`：默认 `/usr/bin/hug`，可用环境变量 `HUG` 指定（例如宿主上编译的 `tools/hug/hug.c`）。`tools/hug/hug.c` 的 ELF 检查已同时接受 x86_64(62) 与 aarch64(183)。
- `hbuild run` 不能直接运行 `--target android-arm64` 的产物（会报错提示），请装到安卓手机用赫普服务运行。
- 默认（不带 `--target`）行为与之前完全一致：`/usr/bin/hepu-cc` → x86_64。
- 示例工程：`tools/hbuild/tests/android-hello`（输出 `HELLO-ANDROID-OK Linux aarch64`）。

## 快速开始（系统内）

```sh
cd /data/dev
hbuild init hello
cd hello
hbuild build
hbuild run
hbuild pack          # 原生目标生成 HUG3 build/hello.hug
hbuild release       # 额外 verify、算 sha256/size，写 build/hello.hug.entry.json
```

成功时 `hbuild run` 输出 `HELLO-NATIVE-OK`，`hbuild pack` 生成 `build/hello.hug`（HUG3）。

继续校验与安装：

```sh
hug verify build/hello.hug
hug info build/hello.hug
hug info --json build/hello.hug
hug install build/hello.hug
/data/apps/com.hepu.hello/bin/hello
```

`hug install` 接受 HUG3 与 HUG2：HUG3 输出 `HUG3 INSTALL OK app_id=...`，先校验全部块/文件 CRC 与空间检查，再 staging 原子替换到 `/data/apps/<app_id>/` 并保留 `/cfg/<app_id>`；HUG2 仍输出 `HUG2 INSTALL OK`。入口按文件表可执行位写为 0755。

## 工程配置 `hepu.json`

`hbuild init` 生成的模板：

```json
{
  "name": "hello",
  "version": "0.1.0",
  "type": "executable",
  "sources": ["src/main.c"],
  "include_dirs": [],
  "library_dirs": [],
  "libraries": [],
  "cflags": [],
  "output": "build/hello",
  "assets": ["res"]
}
```

- 多文件：把多个 `.c` 加入 `sources`；需要打进安装目录的资源/数据目录用 `assets`（相对路径，不能含 `..`/绝对路径/符号链接；`--target android-arm64` 暂不支持 `assets`，等 D3 HUG3）。
- 头文件/库路径：分别加入 `include_dirs` / `library_dirs` / `libraries`（传给 `hepu-cc` 的 `-I/-L/-l`）。
- 静态库：用 `hepu-cc -c` 编译、`hepu-cc -ar rcs libfoo.a *.o` 归档，再在 `hepu.json` 的 `libraries` 中引用。
- 每次 `hbuild build` 输出产物大小与 FNV1a64 指纹，可用于确认干净构建一致。

仓库内也有可构建模板：`hug-sdk/examples/hello-cli/`。

## `hug` 命令

```sh
hug pack <app_dir> <out.hug>
hug unpack <file.hug> <out_dir>
hug info <file.hug>
hug info --json <file.hug>
hug verify <file.hug>
hug install <file.hug>
```

- `pack`：读取 `<app_dir>/manifest.json`；含 `"manifest_version": 1` 时写 **HUG3**（多文件目录树、分块、每块/每文件 CRC32、路径安全校验、确定性排序、当前未压缩块），否则保持 HUG2 兼容（64 B 头、manifest CRC32、独立 ELF64 段、manifest `resources` 显式列表）。HUG3 会自动扫描目录并排除根 `manifest.json`，`res/` 等资源直接进入文件树。
- `verify`：HUG3 校验头部/对齐/填充/文件长度、manifest 必需字段与 CRC32、索引连续性/前缀冲突/路径安全、块与文件 CRC32、entry ELF 架构匹配，签名区只做结构检查（报告 `unsigned` 或 `signed-unverified(no trusted key)`）；HUG2/HUG1/HUG0 走原有校验。
- `info`：HUG3 显示字段/文件数/块数/偏移/签名状态；`info --json` 输出元数据 JSON（含 `format`、`app_id`、`name`、`version`、`version_code`、`arch`/`target_arch`、`runtime`、`session`、`entry`、`sha256`、`size`，当前仅 HUG3）。HUG2 显示原有字段。
- `install`：HUG3 校验结构、全块/文件 CRC 与 `statvfs` 空间后展开 staging，原子替换到 `/data/apps/<app_id>/`，更新 `registry.tsv`，保留 `/cfg/<app_id>`；HUG2 行为不变；`unpack` 可用于解包检查。
- `hbuild release [out.hug]`（仅 native HUG3）：`build → pack → hug verify → hug info --json`，写 `<out.hug>.entry.json`（repo.json schema 2 条目）。
- 兼容：`verify/info/unpack` 支持 HUG0/HUG1；HUG1 的 zlib manifest/payload 由内置 inflate 解压。

### manifest 示例

```json
{
  "app_id": "com.hepu.example",
  "app_name": "example",
  "version": "0.1.0",
  "version_code": 1,
  "abi": "hepu-elf64",
  "entry": "bin/example",
  "resources": ["res/msg.txt"],
  "min_os_version": "0.69.1",
  "target_arch": ["x86_64"],
  "permissions": [],
  "sandbox": {"network": "deny", "filesystem": "isolated", "ipc": "none"}
}
```

`entry` 与资源路径都必须是应用目录内的相对路径（禁止绝对路径和 `..`）。

## 已知边界

- HUG3 写入器当前只写未压缩块（`flags=0`，规范允许）；读取器支持 zlib 压缩块；HUG2 资源段同样未压缩。
- `hbuild pack --target android-arm64` 目前仍写 HUG2（赫普服务 0.5.x 兼容），`assets` 在安卓目标暂不支持；HUG3 与 `release --target android-arm64` 待 D3 接入。
- HUG3 系统内（QEMU/自举）回归与 HUG2 完整样本回归尚未跑；`hug` v0.3.0 源码包含 `tools/hug/hug3_impl.inc`，重建镜像时由 `tools/make_single_img64.sh` 一并写入 `/usr/src/hug/hug3_impl.inc`。
- 旧镜像若仍见目录枚举 `EPERM`，说明内核/工具未更新到含 getdents64 的版本；HUG2 仍可用 manifest `resources` 显式列表。系统内行为以重建镜像后的 QEMU 回归为准。
- 签名区仅做结构校验（80 字节记录、`key_id` 不重复），无 Ed25519 信任库验签；开发模式允许未签名，但必须显示 `unsigned` 或 `signed-unverified(no trusted key)`。
- `hug info --json` 当前只支持 HUG3；HUG2 元数据 JSON 待后续补。

## 验收与证据

Gate G3 的真实 QEMU 串口证据见：

- `docs/status/evidence-native-toolchain/P1-4_GATE_G3_REPORT.md`
- `docs/status/evidence-native-toolchain/serial_g3_hug_x261.txt`
- 复现脚本：`tools/probes/p14_gate.sh`（在测试 rootfs 内先编译 `hug`/`hbuild`，再运行完整链路）

> 2026-12-28 路径抽查：`tools/hug/hug.c`（v0.3.0）、`tools/hbuild/hbuild.c`（v0.2.0）、`hug-sdk/examples/hello-cli`、`tools/hbuild/tests/android-hello`、`tools/probes/p14_gate.sh`、`tools/probes/d1_hug3_gate.sh` 均在仓库；系统内 `/usr/bin/hepu-cc`、`hbuild`、`hug` 属镜像内工具，本轮未重新启动 QEMU 验证（沿用 2026-12-26 证据）。
