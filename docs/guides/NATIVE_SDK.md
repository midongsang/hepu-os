---
title: NATIVE_SDK
status: active
sys_version: 0.69.1
updated: 2026-12-16
owner: guides
source_of_truth: docs/planning/NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md
---

# HepuOS 原生工具链指南（P1 / Gate G3）

本指南说明如何在 **HepuOS 系统内**用原生工具链完成：创建 C 工程 → 编译 ELF64 → 运行 → 打包 HUG2 `.hug` → 校验 → 安装到 `/data/apps/<app_id>/` 并启动。所有步骤均在系统内完成，不使用宿主代跑或桩库替代验收。

## 工具

| 工具 | 路径 | 作用 |
| --- | --- | --- |
| `hepu-cc` | `/usr/bin/hepu-cc` | TCC + 静态 musl sysroot 包装器，默认产出静态 ELF64 |
| `hbuild` | `/usr/bin/hbuild` | 原生构建器：`init / build / run / clean / pack` |
| `hug` | `/usr/bin/hug` | HUG2 打包/解包/信息/校验/安装（兼容读取 HUG0/HUG1） |

## 快速开始（系统内）

```sh
cd /data/dev
hbuild init hello
cd hello
hbuild build
hbuild run
hbuild pack
```

成功时 `hbuild run` 输出 `HELLO-NATIVE-OK`，`hbuild pack` 生成 `build/hello.hug`。

继续校验与安装：

```sh
hug verify build/hello.hug
hug info build/hello.hug
hug install build/hello.hug
/data/apps/com.hepu.hello/bin/hello
```

`hug install` 只接受 HUG2，输出 `HUG2 INSTALL OK app_id=...`，安装目录为 `/data/apps/<app_id>/`；入口 ELF 权限设为 0755，可直接从 shell 启动。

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
  "output": "build/hello"
}
```

- 多文件：把多个 `.c` 加入 `sources`。
- 头文件/库路径：分别加入 `include_dirs` / `library_dirs` / `libraries`（传给 `hepu-cc` 的 `-I/-L/-l`）。
- 静态库：用 `hepu-cc -c` 编译、`hepu-cc -ar rcs libfoo.a *.o` 归档，再在 `hepu.json` 的 `libraries` 中引用。
- 每次 `hbuild build` 输出产物大小与 FNV1a64 指纹，可用于确认干净构建一致。

仓库内也有可构建模板：`hug-sdk/examples/hello-cli/`。

## `hug` 命令

```sh
hug pack <app_dir> <out.hug>
hug unpack <file.hug> <out_dir>
hug info <file.hug>
hug verify <file.hug>
hug install <file.hug>
```

- `pack`：读取 `<app_dir>/manifest.json` 与 `entry` 指定的 ELF，生成 HUG2（64 B 头、manifest CRC32、独立 ELF64 段、可选资源段）。manifest 可用 `"resources": ["res/msg.txt", ...]` 显式列出资源（当前实现不自动扫描目录）。
- `verify`：校验头部字段、对齐、越界、manifest CRC32、JSON、ELF64 x86_64、资源记录路径与重复；未签名会报告 `signature=unsigned`。
- `info`：显示 `app_id`、`app_name`、`version`、`entry`、manifest CRC、ELF `type`/`e_entry`/ABI（`native` 或 `linux-compat`）、资源与签名状态。
- `install`：校验后安装到 `/data/apps/<app_id>/`；`unpack` 可用于解包检查或复用产物。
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

- `hug pack` 写入 HUG2 资源段当前不压缩（`flags2=0`）；读取/校验支持 zlib 资源解压。
- `hbuild pack` 当前打包构建产物与 manifest，不自动收集项目资源目录；需要带资源时按上文在 manifest 写 `resources`，或直接对应用暂存目录执行 `hug pack`。
- 当前内核 `opendir/readdir` 在系统内返回 `EPERM`，因此 `hug pack` 通过 manifest 显式 `resources` 数组收集资源，而非目录枚举。
- Ed25519 签名尚未实现生成/验签，`verify` 对未签名包报告 `unsigned`；开发模式允许未签名。

## 验收与证据

Gate G3 的真实 QEMU 串口证据见：

- `docs/status/evidence-native-toolchain/P1-4_GATE_G3_REPORT.md`
- `docs/status/evidence-native-toolchain/serial_g3_hug_x261.txt`
- 复现脚本：`tools/probes/p14_gate.sh`（在测试 rootfs 内先编译 `hug`/`hbuild`，再运行完整链路）
