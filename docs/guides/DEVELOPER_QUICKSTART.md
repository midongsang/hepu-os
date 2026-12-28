---
title: DEVELOPER_QUICKSTART
status: active
sys_version: 0.69.1
updated: 2026-12-28
owner: guides
source_of_truth: docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md
---

# 开发者快速开始（D0 契约 + D1 宿主工具链）

本指南面向三类开发者：

1. 给 HepuOS 写原生 C 软件（CLI / `libhepuui` 桌面 GUI）；
2. 把已有的 Linux 软件/游戏导入 HepuOS；
3. 给安卓「赫普服务」写 arm64 原生小程序/共享画布应用。

> **状态（2026-12-26）**：HUG3 规范草案已完成（`docs/specs/HUG_FORMAT.md` §10）；**D1 宿主链路已实现并通过烟雾/负向探针**：`hug` v0.3.0 支持 HUG3 `pack/verify/info/unpack/install` 与 `info --json`，`hbuild` v0.2.0 的原生 `pack` 写 HUG3 并支持 `"assets"`，原生 `hbuild release` 生成 schema 2 条目文件（`.entry.json`）。**HepuOS 系统内验证（2026-12-26）**：QEMU 旧夹具镜像中已用系统内 `hepu-cc` 重新编译 `hug`/`hbuild` 并通过 `p14_gate.sh`（HUG3 打包/校验/安装/解包运行、HUG0/HUG1/HUG2 旧路径回归）与 `d1_hug3_gate.sh`（assets、重装保留 `/cfg`、`hbuild release` entry JSON 回读）；期间修复内核 Linux 兼容层 `fsync/fdatasync` 映射与 64 位 `sys_openat` 相对路径解析。**D2a 启动链路（2026-12-26 已完成）**：manifest `requires` 与 `hug info --json`、`hug install` 注册表第 9 列、`/bin/hepu-runapp.elf` 启动 helper、默认 `desk_shell` 右侧 `INSTALLED APPS` 外部应用面板、缺运行库红色错误横幅与默认镜像注入已在全新 256MB 镜像 QEMU 验证（native64/linux64 非 X11 应用可点击启动），见 [D2 进度](../status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)。**未完成**：HUG3 写入压缩、Ed25519 验签、HUG2 `info --json`、`p32_gate.sh`/`gate64.py` 全量回归重跑、D2b 的 `session-x11` 桌面交接/CS 迁移/`args`/`env`/`min_memory_mb`、D3 安卓 HUG3（安卓目标与 `hbuild release --target android-arm64` 仍保持 HUG2/暂不支持）。详见 [D1 进度](../status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)。
>
> 路线与优先级见 `docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md`；HUG3 字段定义见 `docs/specs/HUG_FORMAT.md` §10。

## 1. 四条验收场景

| 场景 | 目标 | 当前状态 | 验收证据 |
|---|---|---|---|
| A. HepuOS 原生 CLI | 系统内 `hbuild init` → `build` → `run` → `pack` → `hug install` | **HUG3 宿主链路与 QEMU 系统内验证可用**（`p14_gate.sh`/`d1_hug3_gate.sh` 通过） | 串口输出 + `hug verify/info` 文本 + [D1 证据](../status/evidence-dev-d1-2026-12-26/) |
| B. HepuOS 原生 GUI | C 工程链接 `libhepuui`，装成应用后从桌面启动，键鼠可交互 | 代码/系统镜像内已有 `hello-gui`/`calculator_gui` 示例；独立打包模板待 D4 | 截图 + 串口日志 |
| C. 已有 Linux 软件/游戏 | 现有 Linux 文件树不改源码 → `hug pack` → 干净 `/data` 安装 → 桌面启动 | **HUG3 打包/校验/安装宿主与 QEMU 系统内可用**；**D2a 非 X11 桌面入口、`requires` 缺库提示与 linux64/native64 启动已可用**；X11 会话切换/CS 迁移待 D2b | `.hug` sha256、安装/卸载日志、X11 会话截图/串口、`/cfg` 保留检查 |
| D. 安卓「赫普服务」arm64 | `hbuild build/pack --target android-arm64` → 安装/运行 | **HUG2 arm64 可用**；HUG3 与 schema 2 待 D3 | 真机截图 + 运行输出/退出码 |

统一证据目录约定：`docs/status/evidence-dev-<阶段>-<日期>/`，至少包含命令日志、版本/哈希、失败时串口或 stderr 片段；不把未跑通的场景写成通过。

## 2. 场景 A：HepuOS 原生 CLI

在 HepuOS 系统内（或对应 QEMU guest）执行（新版 `hbuild`/`hug` 的宿主路径已通过，系统内需重建镜像后回归）：

```sh
cd /data/dev
hbuild init hello
cd hello
hbuild build
hbuild run          # 期望 HELLO-NATIVE-OK
hbuild pack         # 生成 build/hello.hug（HUG3；旧 HUG2 manifest 仍按 HUG2）
hug verify build/hello.hug
hug info build/hello.hug
hug info --json build/hello.hug   # 元数据 + sha256/size
hug install build/hello.hug       # 输出 HUG3 INSTALL OK（HUG2 仍兼容）
/data/apps/com.hepu.hello/bin/hello
```

带资源时在 `hepu.json` 增加 `"assets": ["res", "extra/data.txt"]`；`hbuild pack` 会递归复制到安装目录根。`hbuild release [out.hug]`（仅 native HUG3）会额外 verify、计算 sha256/size 并写出 `<out.hug>.entry.json`。

`hepu.json` 最小字段：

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

边界：系统内 `hepu-cc` 是 TinyCC + 静态 musl 包装器，只产 x86_64；运行期支持 64 位静态 ELF。`hug pack` 直接扫描目录（HUG3 排除根 `manifest.json`；旧 HUG2 仍可用 manifest `resources` 列表）；系统内目录枚举相关行为需在重建镜像后用 QEMU 回归确认。

## 3. 场景 B：HepuOS 原生 GUI（`libhepuui`）

源码/库位置：

- 公共头文件：`user/libhepuui/include/hepu/desk.h`
- 客户端/绘制实现：`user/libhepuui/src/desk_client.c`、`ui_draw.c` 等（整目录 `user/libhepuui/src`）
- 示例：`user/apps/hello_gui/hello_gui.c`、`user/apps/k2apps/*_gui.c`
- 2026-12-28 路径抽查：以上文件与目录均在仓库中；本轮未重跑 D1/D2 的 QEMU 系统内门禁（沿用 2026-12-26 证据）。

约束：GUI 应用不直接碰 framebuffer 和输入设备；通过 `hug` 安装到 `/data/apps/<app_id>`，由桌面合成器提供窗口/共享表面与事件。HUG3 下多文件工程可在 `manifest.json` 声明 `entry`、`icon`、`args` 等（见 §5）；独立 GUI 模板与 `hbuild init` 扩展在 D4 补齐，当前可用系统镜像内 `hello-gui` 作为参考实现。

## 4. 场景 C：已有 Linux 软件/游戏 → HUG3（打包/安装与非 X11 启动已可用，X11 会话待 D2b）

### 4.1 目录准备

把现有 Linux 产物整理成一个目录（不改源码）：

```text
dillo-app/
├── manifest.json
├── bin/dillo
├── lib/...          # 应用自带的库（如需要）
└── share/...        # 应用资源、图标
```

规则：

- 路径全部是相对路径；禁止 `..`、绝对路径、反斜杠、NUL、符号链接/设备文件/FIFO（HUG3 v1）；
- 需要的系统运行库（Xorg/Mesa/llvmpipe/32 位 glibc 等）不放进包内的 `/usr`，而是在 manifest 的 `requires` 声明（如 `runtime-x11`、`runtime-32`、`runtime-gl-llvmpipe`），由 HepuOS 运行库包管理；
- 验证用的商业游戏资源（例如 CS 1.6）只放本地合法目录，不提交到仓库。

### 4.2 `manifest.json`（HUG3 示例，计划格式）

```json
{
  "manifest_version": 1,
  "app_id": "org.dillo.browser",
  "app_name": "Dillo",
  "version": "3.2.0",
  "version_code": 1,
  "category": "app",
  "description": "轻量 X11 浏览器",
  "icon": "share/icons/dillo.png",
  "target_arch": ["x86_64"],
  "runtime": "linux64",
  "session": "x11",
  "entry": "bin/dillo",
  "args": [],
  "min_memory_mb": 128,
  "min_os_version": "0.69.1",
  "requires": ["runtime-x11"],
  "permissions": [],
  "sandbox": {"network": "allow", "filesystem": "isolated", "ipc": "none"}
}
```

字段以 `docs/specs/HUG_FORMAT.md` §10.4 为准；`hug pack` 在 manifest 含 `manifest_version: 1` 时写 HUG3，不含时保持 HUG2（§10.12）。

### 4.3 命令（HUG3 打包/校验/解包/安装已实现；D2a 非 X11 桌面启动已实现；X11 会话待 D2b）

```sh
hug pack dillo-app dillo.hug
hug verify dillo.hug
hug info dillo.hug
hug install dillo.hug
```

验收要求（硬指标）：

- 从已有 Linux 目录到 `hug verify` 通过 **≤ 2 条命令、≤ 10 分钟、无源码改动**；
- 安装到干净 `/data` 后，默认 `desk_shell` 右侧 `INSTALLED APPS` 面板会自动出现入口；native64/linux64（`session=none`）应用点击即可启动，缺 `requires` 运行库时显示红色错误横幅并列出缺失 token。`session=x11` 的桌面交接与退出恢复仍待 D2b（当前会明确提示 `session-x11 not available yet`）；
- 卸载后应用目录消失，`/cfg/<app_id>` 默认保留（`--purge` 才删除）；
- 缺库给出缺失的 `runtime-*` 名称，不静默失败；
- 负向测试：截断包、坏 CRC、路径穿越、超限块/文件数、未签名状态均给出明确结果。

## 5. 场景 D：安卓「赫普服务」arm64（当前 HUG2 可用）

```sh
export ZIG=/path/to/zig
# 可选：export HEPU_ANDROID_CC="zig cc -target aarch64-linux-musl"
hbuild build --target android-arm64
hbuild pack  --target android-arm64   # 生成 build/<name>.hug（当前 HUG2，manifest 写 arm64）
```

`hepu.json` 中可加 `"session": "display"`（共享画布+触摸）或保持默认 `"none"`（CLI 输出）。产物可通过赫普服务应用源安装；`hbuild run` 不支持交叉产物，必须装到安卓设备运行。

HUG3 + 静态源 schema 2 接入属 D3 目标；在 D3 完成前，安卓端只验收 HUG2 arm64 样本（`samples/sample-hello-arm64.hug`、`sample-gfx-arm64.hug`、`sample-hbuild-android.hug`）。

## 6. 发布与应用源（目标流程）

1. 原生 HUG3 用 `hbuild release [out.hug]` 生成 `<out.hug>.entry.json`（确定性 schema 2 条目，含 `format`、`app_id`、`name`、`version`、`version_code`、`arch`/`target_arch`、`runtime`、`session`、`entry`（同目录包文件名）、`sha256`、`size` 与可选 `description`/`icon`）；也可直接读 `hug info --json <file.hug>` 获取包元数据；Android arm64 的 `hbuild release` 需等 D3；
2. 把 `repo.json` 和 `.hug` 放在同一个静态 HTTPS 目录（GitHub Releases/Pages 或其他静态托管）；
3. 安卓「赫普服务」填写 `repo.json` 地址即可刷新/安装/更新；HepuOS `hepkg` 使用同一份包与元数据模型；
4. 正式分发补 Ed25519 签名（S3/D4）；开发期允许未签名包，但 `hug verify` 必须显示 `unsigned`。

示例 `repo.json` schema 2 条目（目标形态）：

```json
{
  "schema": 2,
  "name": "示例源",
  "apps": [
    {
      "app_id": "org.dillo.browser",
      "name": "Dillo",
      "version": "3.2.0",
      "version_code": 1,
      "format": "hug3",
      "entry": "dillo.hug",
      "sha256": "<64 位小写 hex>",
      "size": 12345678,
      "target_arch": ["x86_64"],
      "session": "x11",
      "description": "轻量 X11 浏览器"
    }
  ]
}
```

## 7. 常见错误与边界

- 把 `.deb`/scatter ELF 直接拷进 `/data` 是开发/排障方式，不是安装；不会自动有桌面入口、注册表和卸载；
- 不要在包内提供修改 `/usr`、`/etc` 的安装脚本；系统运行库由 `requires` 声明；
- 安卓端只接受 `runtime=native64`、`session=none/display`、`target_arch` 含 `arm64` 的入口；`session=x11`、x86_64、Linux 兼容运行时明确拒绝；安卓 HUG3 在 D3 完成前仍用 HUG2；
- HUG3 写入器当前只写未压缩块（规范允许）；`hug verify` 对签名包只做结构校验并报告 `signed-unverified(no trusted key)`，不是验签通过；
- `hug pack` 默认仍按 HUG2 处理没有 `manifest_version` 的旧 manifest，避免破坏旧工程；
- 未验证/未实现的能力必须按“当前状态”标注，不写进成功标准。

## 8. 关联文档

- [HUG_FORMAT.md](../specs/HUG_FORMAT.md) §10（HUG3 规范草案）
- [D1 进度与证据](../status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)
- [NATIVE_SDK.md](NATIVE_SDK.md)（系统内工具链与安卓交叉构建）
- [DEV_ENABLEMENT_ROUTE_2026-12-26.md](../planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md)（D0–D4 路线）
- [HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md](../planning/HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)（S0–S3 路线）
- [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](../planning/LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)（安装/运行库/.deb 导入）