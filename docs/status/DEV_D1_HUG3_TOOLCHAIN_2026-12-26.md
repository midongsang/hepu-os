---
title: HUG3 工具链 D1 进度（2026-12-26）
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md
---

# HUG3 工具链 D1 进度（2026-12-26）

> 对应路线 [DEV_ENABLEMENT_ROUTE_2026-12-26.md](../planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md) 的 **D1**（与 S1 合并），状态：**进行中（宿主链路已通过；系统内 QEMU/自举回归、D2 启动端与 D3 安卓端未完成）**。本文件只记录已验证事实与未完成边界，不把部分实现写成完整支持。

## 1. 已完成并有宿主证据

### 1.1 `hug` / `hepkg` v0.3.0（HUG3 核心路径）

代码：`tools/hug/hug.c` + `tools/hug/hug3_impl.inc`（由 `hug.c` 包含；镜像构建脚本 `tools/make_single_img64.sh` 同步复制到 `/usr/src/hug/`，保证系统内可自编译）。

已实现：
- **写出**：`hug pack <dir> <out.hug>` 读取 `<dir>/manifest.json`；含 `"manifest_version": 1` 时写 HUG3（否则保持 HUG2 旧路径）。HUG3 为多文件分块格式：96 B 头、`HG3I` 索引、1 MiB 原始块（块上限 4 MiB）、每块/每文件 CRC32、路径安全校验、按路径排序保证重复打包字节确定性、原子替换目标文件。**当前写入器只写未压缩块（flags=0）**；读取器按规范支持 zlib 压缩块。
- **校验**：`hug verify` 校验头部字段/对齐/零填充/文件长度、manifest CRC 与必需字段、索引计数/连续性/文件-目录前缀冲突、路径安全、块大小/顺序/CRC、文件 CRC、entry 存在可执行且非空、entry ELF 类别/架构与 `runtime`/`target_arch` 匹配；签名区只做结构校验（80 字节×1..8、`key_id` 不重复），无信任库时明确报告 `signed-unverified(no trusted key)`，未签名报告 `unsigned`。
- **信息**：`hug info <file.hug>` 输出格式/HUG3 字段、文件数、块数、段偏移、签名状态；`hug info --json <file.hug>` 输出确定性 JSON（含 `format`、`app_id`、`name`、`version`、`version_code`、`arch`/`target_arch`、`runtime`、`session`、`entry`、可选 `icon`/`description`/`min_os_version`、`sha256`、`size`、`signature`）。
- **解包**：`hug unpack` 流式按块校验并写出文件树，保留可执行位（0755/0644）。
- **安装**：`hepkg install` 接受 HUG3 与 HUG2；HUG3 先做结构+全块/文件 CRC 校验与 `statvfs` 空间检查（解压后总大小 + 1 MiB 余量），在 `/data/apps/.staging` 展开后原子替换到 `/data/apps/<app_id>`，更新 `registry.tsv`，保留 `/cfg/<app_id>`，失败清理 staging；输出 `HUG3 INSTALL OK`。

### 1.2 `hbuild` v0.2.0

代码：`tools/hbuild/hbuild.c`。

- `hepu.json` 新增可选 `"assets": ["res", "extra/data.txt"]`，`hbuild pack` 递归复制普通文件/目录到安装目录（拒绝绝对路径、`..`、符号链接等）；`--target android-arm64` 下暂不支持 `assets`（保持 HUG2 直到 D3）。
- 原生目标 `hbuild pack` 生成 `manifest_version: 1` 的 HUG3 包（默认输出 `build/<name>.hug`），入口为 `bin/<name>`，`runtime=native64`、`target_arch=["x86_64"]`；安卓目标 `--target android-arm64` 保持 HUG2 兼容，不阻塞 D3 前旧流程。
- 新增 `hbuild release [out.hug]`（当前**仅原生 HUG3**）：`build → pack → hug verify → hug info --json`，计算 `sha256`/`size` 并写出 `<out.hug>.entry.json`（repo.json schema 2 条目字段：`format`/`app_id`/`name`/`version`/`version_code`/`entry`（同目录包文件名）/`sha256`/`size`/`arch`/`target_arch`/`runtime`/`session`/可选 `description`/`icon`/`min_os_version`/`min_memory_mb`）。
- 为宿主回归提供 `HEPU_CC` 环境变量覆盖原生编译器（默认仍 `/usr/bin/hepu-cc`，系统内行为不变）。

### 1.3 宿主验证与证据

证据目录：`docs/status/evidence-dev-d1-2026-12-26/`

- `build_hug.log` / `build_hbuild.log`：musl 静态编译日志（hug 119,256 B；hbuild 未落仓二进制，仅宿主临时产物）。
- `hug3_smoke.log`：`tools/hug/tests/hug3_smoke.sh` 全部 PASS：
  - pack/verify/info、重复 pack 字节确定性、unpack 树一致；
  - install 到隔离 `HEPKG_DATA_ROOT`、可执行位、大文件（2.25 MiB / 3 块）一致、registry 行、重装保留 `/cfg`；
  - 负向：数据 CRC 破坏、尾部多余字节、截断、非法 `app_id`、非 ELF 入口、源树符号链接均被拒绝。
- `hbuild_release_smoke.log`：`HEPU_CC=/usr/bin/gcc tools/hbuild/tests/release_smoke.sh /tmp/hbuild_musl build_x86_64/hug` PASS：`hbuild pack` 生成 HUG3（含 `res/` 与 `extra/data.txt` 资源）、verify/info/unpack 树一致；`hbuild release` 生成 `build/hello.hug.entry.json`，其 `sha256`/`size` 与包文件实算一致、`entry=hello.hug`、`target_arch=["x86_64"]`。
- `hug_info_json_sample.json`：`hug info --json` 样例（sha256 与 Python `hashlib.sha256` 交叉核对一致）。
- `sha256.txt`：当次测试的 `build_x86_64/hug` 与宿主测试 `hbuild` 二进制哈希。

## 2. 未完成 / 下一步（不得当作已完成）

1. **HepuOS 系统内（QEMU）验证未跑**：需重建含 `hug3_impl.inc` 的 rootfs/镜像，确认系统内 `hepu-cc`/TinyCC 能编译新版 `hug.c`（`include "hug3_impl.inc"` 已随 `make_single_img64.sh` 写入 `/usr/src/hug/`），再跑 `hbuild pack → hug install → 启动`、HUG2 旧样本回归与 `tools/gate.sh` 相关门禁；未跑前不宣称系统内通过。
2. **HUG3 写入压缩未实现**：当前 writer 块全为未压缩；reader 已支持 zlib 块。规范允许未压缩，但大包压缩收益留待后续（需补 deflate 写入与压缩负向探针）。
3. **Ed25519 签名生成/验签**（S3）：目前仅结构校验与状态报告，无信任库验签。
4. **D2 启动端未收口**：`session-x11` 启动契约/`hepu-runapp.sh`、`requires` 运行库检查/提示、桌面入口刷新、HepuOS `hepkg` 与 G0b 镜像衔接仍未做；场景 C 的 X11 桌面启动验收未跑。
5. **D3 安卓端未接入 HUG3**：hepu-service 当前仍是 HUG2 + schema 1；`hbuild release --target android-arm64` 明确报错暂不支持（`assets` 在 android 目标同样未开放）；`hug info --json` 目前只支持 HUG3（HUG2 需 D3/D1 后续补）。
6. **HUG2 回归**：宿主未构造完整 HUG2 ELF 样本回归（旧 `resapp` 无 ELF 文件），需在 QEMU/现有 probe p14/p32 覆盖；未完成前保留 D1“进行中”。

## 3. 复现命令（宿主）

```sh
HEPU_MUSL_GCC=/home/user/hepu-cache/musl64/bin/musl-gcc sh tools/build_hepkg.sh
sh tools/hug/tests/hug3_smoke.sh build_x86_64/hug
/home/user/hepu-cache/musl64/bin/musl-gcc -static -O2 -no-pie \
  -Wl,-Ttext-segment=0x40000000 -o /tmp/hbuild_musl tools/hbuild/hbuild.c
HEPU_CC=/usr/bin/gcc sh tools/hbuild/tests/release_smoke.sh /tmp/hbuild_musl build_x86_64/hug
```

相关开放项已登记到 `docs/status/OPEN_BUGS.md`（`OPEN-DEV-HUG3-01`），路线同步见 `docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md` 与 `docs/planning/ROADMAP.md`。