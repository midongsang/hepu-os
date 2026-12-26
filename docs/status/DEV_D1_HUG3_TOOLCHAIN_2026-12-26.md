---
title: HUG3 工具链 D1 进度（2026-12-26）
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md
---

# HUG3 工具链 D1 进度（2026-12-26）

> 对应路线 [DEV_ENABLEMENT_ROUTE_2026-12-26.md](../planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md) 的 **D1**（与 S1 合并），状态：**D1 宿主链路与 HepuOS 系统内 QEMU 验证已通过；D1 残余（HUG3 写入压缩、Ed25519 验签、HUG2 `info --json`、32 位探针复跑）与 D2 启动端 / D3 安卓端未完成**。本文件只记录已验证事实与未完成边界，不把部分实现写成完整支持。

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

### 1.4 HepuOS 系统内 QEMU 验证与内核兼容修复（2026-12-26 完成）

- 测试镜像用旧 K2 rootfs 夹具组装（3GB ext2），注入当前 `hug.c`/`hug3_impl.inc`、`hbuild.c`、`hug3_assets` fixture、K2 用户态桌面 ELF 与探针。最终内核 `73bc174ebbd427b67eb0dd17a50232aa12d6d820550a7d78c2242c34909d60d4`（1,017,096 / 1,441,792 B，70.54%，余量 424,696 B，**BOOT-LAYOUT OK**）；`d1_rootfs.ext2` sha256 见证据目录 `qemu_inputs_sha256.txt`。
- `tools/probes/p14_gate.sh`（已有探针，宿主 `hug`/`hbuild` 在系统内用 `hepu-cc` 重新编译）：`HUG3 PACK/VERIFY/INFO/INSTALL/UNPACK` 与运行输出 `HELLO-NATIVE-OK`；HUG0/HUG1 `verify/info/unpack` 全 PASS；HUG2 `resapp` `pack/verify/info/unpack/install` 全 PASS（`RES-INSTALL-OK`）；无 `UNMAPPED-LNX`/PANIC/EXCEPTION。摘要 `evidence-dev-d1-2026-12-26/p14_gate_summary.txt`，原始串口 `p14_gate_serial.txt`。
- 新增 `tools/probes/d1_hug3_gate.sh` 与 fixture `tools/hbuild/tests/hug3_assets/`（`hepu.json` 带 `"assets": ["res", "extra/data.txt"]`、`src/main.c` 输出 `D1-HUG3-ASSETS-OK`）：`hbuild build/run/pack`、`hug verify/info/info --json/unpack/install` 全 RC=0；解包树含 `res/msg.txt`、`res/sub/bin.dat`、`extra/data.txt`；`/cfg/com.hepu.h3demo/keep.txt` 在首次安装与重装后均保留；`hbuild release` 写出 `build/h3demo.hug.entry.json`，串口完整回读 JSON：`format=hug3`、`app_id=com.hepu.h3demo`、`entry=h3demo.hug`、`sha256=3d756b2fb2819cb9f98fd8fed7bb48febde235f6fcab2a92c68fcb4f4583a32d`、`size=11853`、`arch=x86_64`、`target_arch=["x86_64"]`、`runtime=native64`、`session=none`、`min_memory_mb=64`；`HUG3 PACK` 摘要 `total=11853 files=4 blocks=4 crc32=47fea919`。摘要 `d1_hug3_gate_summary.txt`，原始串口 `d1_hug3_gate_serial.txt`。
- 期间定位并修复 64 位内核两个 Linux 兼容层缺口（均已重编验证）：
  1. `kernel/arch/x86_64/compat_gate.c`：Linux x86_64 `fsync(74)`/`fdatasync(75)` 未映射，`hug pack` 串口报 `[UNMAPPED-LNX] 74`；补 `[74]=SYS_FSYNC,[75]=SYS_FSYNC` 及 selftest 项。
  2. `kernel/arch/x86_64/syscall64_full.c` 的 `sys_openat`：相对路径曾拼成 `/<相对名>` 后把内核缓冲当用户指针传给 `fs_do_open`，二次拷贝失败返回 `-1`（dash 显示 `Operation not permitted`），导致 `hbuild release` 后 `while read < build/h3demo.hug.entry.json` 无输出；改为 `AT_FDCWD` 直接 `fs_do_open`（统一由 `copy_user_path` 按进程 cwd 归一化），真实 `dirfd` 先把 fd 路径与相对名拼成绝对路径再走 `fs_do_open_kernel`。QEMU 相对读 `/etc/terminal.conf`、`/cfg/com.hepu.h3demo/keep.txt` 与上述 entry JSON 均通过。
- 残余现象（非本次修改引入，已登记 `OPEN-DESK-FIXTURE-01`，P2）：旧夹具 rootfs 上探针结束后的 late-boot 默认桌面启动出现 `UPROC-EXEC no owned stack range for rsp=...` 与 `STACK SMASHING DETECTED`；用 baseline 内核 `c243fe17a7688ee168c6f7c0278fe01eeb64719043241ae40f0d322c4c3d4bb6` 与仅含 fsync 修复的内核 `9e1df88745b27d580768d9d90c22afc91958391e33da44f262a71e4c51cc1d8d` 在同一夹具均复现，官方默认 K2 镜像门禁本轮未重跑。

## 2. 未完成 / 下一步（不得当作已完成）

1. **HUG3 写入压缩未实现**：当前 writer 块全为未压缩；reader 已支持 zlib 块。规范允许未压缩，但大包压缩收益留待后续（需补 deflate 写入与压缩负向探针）。
2. **Ed25519 签名生成/验签**（S3）：目前仅结构校验与状态报告，无信任库验签。
3. **D2 启动端：D2a 已完成，D2b 未收口**：2026-12-26 已完成 `requires` 注册表/启动 helper/默认 `desk_shell` 外部应用面板/缺库横幅/镜像注入并在全新镜像 QEMU 验证（见 [D2 状态](DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)）；**仍未做**通用 `session-x11` 桌面 FB/输入交接与 `/usr/bin/hepu-x11-session.sh`、单会话锁、CS 迁 `/data/apps/cs16`、manifest `args`/`env`/`min_memory_mb` 运行时检查、启动器路径统一（`OPEN-D2-X11-01`）；场景 C 的 X11 桌面启动验收未跑。
4. **D3 安卓端未接入 HUG3**：hepu-service 当前仍是 HUG2 + schema 1；`hbuild release --target android-arm64` 明确报错暂不支持（`assets` 在 android 目标同样未开放）；`hug info --json` 目前只支持 HUG3（HUG2 需 D3/D1 后续补）。
5. **32 位探针与 64 位主回归尚未重跑**：`p32_gate.sh` 未在新版 `hug.c`/`hbuild.c`/`hug3_impl.inc` 下重跑；`gate64.py` 全量门禁未在本轮 D1 修改后跑（本轮只跑了 `p14_gate.sh` 与 `d1_hug3_gate.sh`）。下一步提交前补跑或按门禁计划执行。
6. **旧夹具桌面 STACK SMASH**：见 `OPEN-DESK-FIXTURE-01`；不影响 D1 探针本身，但在官方默认镜像复测并定位前不得宣称旧夹具桌面稳定。

## 3. 复现命令（宿主）

```sh
HEPU_MUSL_GCC=/home/user/hepu-cache/musl64/bin/musl-gcc sh tools/build_hepkg.sh
sh tools/hug/tests/hug3_smoke.sh build_x86_64/hug
/home/user/hepu-cache/musl64/bin/musl-gcc -static -O2 -no-pie \
  -Wl,-Ttext-segment=0x40000000 -o /tmp/hbuild_musl tools/hbuild/hbuild.c
HEPU_CC=/usr/bin/gcc sh tools/hbuild/tests/release_smoke.sh /tmp/hbuild_musl build_x86_64/hug
```

相关开放项已登记到 `docs/status/OPEN_BUGS.md`（`OPEN-DEV-HUG3-01`），路线同步见 `docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md` 与 `docs/planning/ROADMAP.md`。