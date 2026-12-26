---
title: "开发者接入与 HUG3 生态路线（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: planning
based_on: ee146ab
supersedes: null
---
# 开发者接入与 HUG3 生态路线（2026-12-26）

> 依据：[赫普服务与工具链协同方向](HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)（S0 已完成）、[HUG3 规范草案](../specs/HUG_FORMAT.md) §10、[Linux 软件安装路线](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)。本文回答“开发者怎么开发、怎么愿意接入”，给出 D0–D4 路线与优先级；总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源。

## 1. 核心判断

- **不要求开发者为 HepuOS 重写软件或学习新的源码级 SDK**。现有 Linux 软件/游戏继续按原方式编译，HUG3 只做安装与分发容器；原生 C 应用继续走 `hepu-cc` + `hbuild` + `libhepuui`；安卓端走 arm64 静态 ELF + 共享画布。
- **先降低“打包成本”，再谈生态**：如果从已有 Linux 构建目录到可安装 `.hug` 需要改代码、手写 manifest、手工计算哈希，开发者不会接入。目标是把这条路径压到“一条命令、无源码改动”。
- **优先服务开源项目、独立开发者和社区打包者**；商业游戏厂商需要用户规模，不在近期假设内。HUG 不搞独占渠道，原 `.deb`/源码/Steam 发布可以并存。
- **`.deb` 只做导入，不做 apt/dpkg**：不把 HepuOS 变成 Debian；`.deb` 作为 D4 的实验入口，最终落入同一套应用目录/注册表/运行库模型，不修改 `/usr`。
- **内核主线不降级**：`OPEN-UP-UTHREAD-01` 仍是内核门禁最高优先；本路线是工具链/开发者主线，不改变 32/64 内核、默认桌面、安全边界。

## 2. 目标验收场景（不是功能清单）

先定四条“真的能开发、能装、能跑”的场景，所有实现按这四条验收：

| 场景 | 开发者 / 用户动作 | 通过标准 |
|---|---|---|
| **A. HepuOS 原生 CLI** | 系统内 `hbuild init hello` → `build` → `pack` → `hug install` | QEMU 内输出标记，退出码 0；HUG2 旧路径不回归 |
| **B. HepuOS 原生 GUI** | C 工程链接 `libhepuui`，`hbuild pack` 后从桌面/文件管理器启动 | 窗口显示、键鼠输入有响应；截图+串口证据归档 |
| **C. 既有 Linux 软件/游戏** | 已编译好的 Linux 文件树（如 Dillo 64 位 X11；CS 1.6 仅本地合法资源验证，不入库分发）→ `hug pack` → 干净 `/data` 安装 → 桌面点击启动 | 无需改源码；`session=x11` 会话可拉起与退出恢复；缺库按 `requires` 提示；安装/卸载/保留 `/cfg` 通过 |
| **D. 安卓「赫普服务」arm64** | 同一 C 源码用 zig 交叉构建 `--target android-arm64` → HUG3 → 静态 `repo.json` → 真机赫普服务安装 | CLI 与共享画布示例在真机运行；HUG2 样本仍可运行；坏包/签名/空间不足提示可核验 |

补充：**“从已有 Linux 目录到通过 `hug verify` 的 HUG3”目标 ≤ 2 条命令、≤ 10 分钟、无源码改动**；这是开发者是否愿意接入的第一道门槛，必须作为 D1 的硬指标。

## 3. 路线 D0–D4

| 阶段 | 优先级 | 工作 | 交付/门禁 |
|---|---|---|---|
| **D0 契约与快速开始（✅ 2026-12-26 已完成）** | **P0** | 维护 HUG3 规范与本文；冻结“零改代码打包”体验与验收场景；写开发者快速开始骨架（原生 CLI/GUI、既有 Linux 目录、安卓 arm64）；明确 manifest/`repo.json` 字段生成方式；修正文档字段漂移 | 文档无自相矛盾；四条场景有明确验收命令和证据目录约定；不改代码行为。产出 [DEVELOPER_QUICKSTART.md](../guides/DEVELOPER_QUICKSTART.md)、`HUG_FORMAT.md` §10.12 打包入口规则 |
| **D1 HUG3 工具链与零改造打包（进行中，2026-12-26 宿主链路与 HepuOS QEMU 系统内验证完成）** | **P1**（与既有 S1 合并） | `hug` 实现 HUG3 `pack/unpack/info/verify/install`，支持直接以已有文件树为输入；`hbuild pack` 支持多文件工程/资源；`hbuild release` 生成 `repo.json` schema 2 条目（sha256/size/架构/session/description），支持 `info --json`；补路径穿越、截断、超限、CRC、未签名等负向探针 | 目标 A/C 通过 `hug`/`hbuild` 在宿主或 QEMU 跑通；HUG2 旧样本回归；重复 pack 字节确定性；从已有 Linux 目录到 verify ≤2 条命令/≤10 分钟；证据归档。**已做**：`hug` v0.3.0 HUG3 核心与 `hbuild` v0.2.0 native pack/assets/release 宿主烟雾+负向探针通过；HepuOS QEMU 内自编译与 `p14_gate.sh`/`d1_hug3_gate.sh` 通过（HUG3 pack/verify/info/unpack/install/run、assets、`/cfg` 保留、`release` entry JSON、HUG0/HUG1/HUG2 旧路径回归，无 `UNMAPPED-LNX`），并修复内核 Linux 兼容层 `fsync/fdatasync` 映射与 64 位 `sys_openat` 相对路径解析（见 [D1 状态](../status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)）；**未做**：HUG3 写入压缩、Ed25519 验签、HUG2 `info --json`、`p32_gate.sh`/`gate64.py` 全量回归重跑、D2 启动端、D3 Android HUG3/schema 2 |
| **D2 HepuOS 安装/启动端收口（进行中：D2a 启动链路 ✅ 2026-12-26；D2b X11 会话未完成）** | **P1**（与 D1 并行/紧接） | `hepkg` 接 HUG3 事务安装、空间检查、原子替换、保留 `/cfg`；`session-x11` 启动契约与 `hepu-runapp.sh`（或等价启动器）；`requires` 运行库检查与提示；桌面入口/`registry.tsv` 刷新生效；与 `OPEN-DIST-01` G0b 镜像衔接 | 场景 C 在干净 `/data` 从 `.hug` 安装并从桌面启动；卸载干净/保留存档可选；缺库提示可复现；不改 `/usr`；QEMU 证据归档。**已做（D2a）**：`requires` manifest/`info --json`/注册表第 9 列；`/bin/hepu-runapp.elf` 非 X11 启动 helper（缺库 token 提示+`/tmp/hepu-runapp.err`、`HOME=/cfg/<app_id>`、Linux `LD_LIBRARY_PATH`）；`desk_shell` 左侧栏 Apps 网格的外部应用入口（2026-12-26 外观迁移后；原 D2a 右侧面板已被取代）/注册表周期刷新/点击启动/缺库红色横幅；默认 64 位镜像注入与 `/tmp` 创建；全新 256MB 镜像 SMP2 QEMU 验证 native64、缺库提示、linux64 三链路并留证（[D2 状态](../status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)、`docs/status/evidence-dev-d2-2026-12-26/`）。**未做（D2b）**：通用 `session-x11` 桌面 FB/输入交接与 `/usr/bin/hepu-x11-session.sh`、单会话锁、CS 迁 `/data/apps/cs16`、manifest `args`/`env`/`min_memory_mb` 运行时检查、启动器路径统一（`OPEN-D2-X11-01`） |
| **D3 安卓「赫普服务」接 HUG3** | **P1/P2**（与既有 S2 合并） | 在 `HugParser`/`HugInstaller` 增加 HUG3 分支；多文件、分块、校验、可选签名；schema 2 静态源与示例源；移除长期复制的 `hug.c` 依赖，改为固定版本官方工具产物 | 场景 D 真机通过；HUG2 样本回归；同一 `repo.json` schema 被HepuOS 与安卓端消费；证据归档 |
| **D4 开发生态与低摩擦发布** | **P2** | 独立开发工具包分发（头文件、`libhepuui`、`hug`/`hbuild`、模板、示例）；`hbuild init` 增 GUI/安卓模板；CI 模板；`.deb` 实验导入（解包+架构/缺库检查，不执行系统脚本、不改 `/usr`）；Ed25519 签名与静态源发布脚本；社区打包说明（AUR/Flathub 式，不要求原作者改代码） | 外部开发者不看源码只按指南能在 QEMU/HepuOS 内构建、打包、安装一个 GUI/游戏示例；`.deb` 小工具导入能装能开、缺库提示明确；签名包验签/篡改拒绝；文档与证据同步 |

## 4. 优先级排序与并行规则

1. **P0：D0 文档/契约收尾 ✅（2026-12-26）**。快速开始与四条验收场景已落到 `docs/guides/DEVELOPER_QUICKSTART.md`。
2. **P1：D1（进行中）→ D2（D2a 已完成，D2b 进行中），不允许只做 D1 不做 D2**。2026-12-26 已完成 `hug` HUG3 `pack/verify/info/unpack/install`/`info --json` 与 `hbuild` native `pack`(assets)/`release` 的宿主验证，以及 HepuOS QEMU 系统内自编译、HUG3 安装/解包/运行与 HUG0–HUG2 旧路径回归（[D1 状态与证据](../status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md)）；**D2a 启动链路**已完成（`requires`/注册表第 9 列/`hepu-runapp` 非 X11 启动/`desk_shell` 外部应用面板与缺库横幅/默认镜像注入，[D2 状态](../status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md)）。当前工具链主线依次：**D2b `OPEN-D2-X11-01`（`session-x11` 桌面交接与脚本、CS 迁 `/data/apps/cs16`、`args`/`env`/`min_memory_mb`）→ D3 安卓 HUG3/schema 2**；穿插 D1 残余（写入压缩、Ed25519 验签、HUG2 `info --json`、`p32_gate.sh`/`gate64.py` 回归），旧夹具桌面 STACK SMASH 另登记 `OPEN-DESK-FIXTURE-01`。能打 HUG3 包但 HepuOS 起不来 X11 会话仍不算闭环；D1/D2 合并作为工具链主线（对应 S1，也吸收 [LINUX_SOFTWARE_INSTALL_PLAN](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md) 的 I2/I3）。
3. **P1/P2：D3 与 D1/D2 并行推进解析器/安装事务**，但真机验收要等 HUG3 工具链稳定；不先改 Android UI 外观。
4. **P2：D4 后置但不遗忘**。SDK 分发、GUI 模板、`.deb` 导入、签名与 CI 模板在 D1–D3 可运行后再投入，避免做没有包可用的“空 SDK”。
5. **内核主线顺序不变**：`OPEN-UP-UTHREAD-01` → `OPEN-DIST-01`/G0b → P3-2 未跑 A/B（穿插 `OPEN-IOCTL-01`）… 仍按 [ROUTE_AND_PRIORITIES_2026-12-25.md](ROUTE_AND_PRIORITIES_2026-12-25.md) 执行；HUG3/开发者主线在工具链窗口推进，不能把内核 P1 挂起。
6. **每个阶段结束后**更新 `docs/status/` 状态文档与证据，不把规划写成已实现；未完成项按用户要求在 `OPEN_BUGS.md` 登记，影响顺序的同步回 `ROADMAP.md`。

## 5. 先做哪个真实包（建议顺序）

1. **Dillo（Linux x86_64 X11）**：现成、体积可控、无版权游戏资源问题，最容易验证“已有 Linux 目录 → HUG3 → 桌面安装启动”闭环。
2. **原生 C GUI 示例（`hello-gui` / 小工具）**：验证 `libhepuui` + `hbuild` + HUG3 的多文件/图标/注册。
3. **安卓 arm64 共享画布示例**：验证同一格式在赫普服务真机安装与显示。
4. **CS 1.6（仅本地合法资源验证，不入库分发）**：验证 32/64 混合、大包、X11 会话切换、`min_memory_mb` 与运行库依赖；不要把游戏资源提交进仓库。

## 6. 明确不做

- 不要求开发者改源码以适配 HUG；不把 HUG3 做成新的编程语言/SDK。
- 不先做完整 IDE、可视化商店后端、账号系统、开发者门户或上架审核。
- 不实现 apt/dpkg 全系统包管理；`.deb` 只做导入且不执行包内系统脚本。
- 不为了“生态”把未经验证的规划或外部数据写成已完成事实；商业游戏适配不作为近期前提。
- 不把 GC 资源/商业游戏资源入库；验证用本地合法资源。
- 不阻塞内核主线、不修改 32/64 内核合并与默认桌面口径。

## 7. 关联文档

- [赫普服务与工具链协同方向](HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)
- [HUG_FORMAT.md](../specs/HUG_FORMAT.md) §10（HUG3 规范草案）
- [NATIVE_SDK.md](../guides/NATIVE_SDK.md)（当前系统内工具链与安卓交叉构建）
- [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)（I2/I3/I5 安装与 .deb 导入）
- [ROADMAP.md](ROADMAP.md)（唯一优先级来源）