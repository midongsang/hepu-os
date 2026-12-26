---
title: "赫普服务与工具链协同方向（2026-12-26）"
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: planning
based_on: a6670d2
supersedes: null
---
# 赫普服务与工具链协同方向（2026-12-26）

> 背景：赫普服务（`midongsang/hepu-service`）已经是独立仓库的 Android 配套应用，负责 HUG 安装、arm64 运行、共享画布与静态应用源。hepu-os 主线已具备 `hbuild --target android-arm64` 与 `hug` 接受 AArch64 包的基本能力（`f14df23` / `a6670d2`），但两仓还没有统一的格式演进和工具链维护方式。
>
> 本文定**方向、边界、阶段与优先级**；2026-12-26 已把 HUG3 字段级规范草案落到 `docs/specs/HUG_FORMAT.md` §10（S0 完成），实现落点与门禁在 P1/P2 执行。总优先级仍以 [ROADMAP.md](ROADMAP.md) 为唯一来源。

## 1. 目标与总原则

目标：**一套格式、一套工具链、两个运行端**——同一份 HUG3 包和同一个 `hug`/`hbuild` 工具链，既能服务 HepuOS 本机的 Linux 软件/游戏安装，也能服务 Android「赫普服务」的安装与运行；继续坚持无服务器、静态 HTTPS 应用源。

1. **格式只有一个**：HUG3 延续 HUG 家族，同时服务 HepuOS 与安卓端；不另造“安卓专用包格式”，不把 HUG2 的规则改坏。
2. **工具链只有一个事实源**：`docs/specs/HUG_FORMAT.md` 与 `tools/hug/hug.c`、`tools/hbuild/hbuild.c` 在 hepu-os 维护；hepu-service 只消费规范、发布的工具或产物，不再长期维护复制后带本地补丁的 `hug.c`。
3. **仓库边界不变**：Android 应用代码留在 hepu-service，不并入 hepu-os；HepuOS 内核/桌面/安装器不依赖 Android 代码。两仓通过 HUG 格式、manifest、应用源 schema 和签名约定协作。
4. **静态源优先**：不建服务端、不做账号与上架后台；应用源仍是 HTTPS 静态 `repo.json` + 同目录 `.hug`，索引给 SHA-256，包逐步补 Ed25519 验签。
5. **大包不整包进内存**：HUG3 用分块/索引读取，内存占用由块大小决定，不再用 HUG2 的 64MB 单包上限卡住游戏和软件；具体大小上限按运行端策略设置，不写死在格式里。
6. **向后兼容**：HUG0/HUG1 读取保持；HUG2 继续被 `hug`、`hepkg` 和赫普服务支持；HUG3 是新增第四种魔数/版本，不通过改写旧包升级。
7. **不夸大边界**：HUG3 与安卓端先覆盖 arm64 原生 ELF；HepuOS 侧继续覆盖 x86_64 与既有 32 位 Linux 兼容层。x86_64 安卓兼容层、包内 X11/Wine 游戏在安卓运行仍不在本轮目标内。

## 2. 两仓职责

| 能力 | hepu-os（主线） | hepu-service（Android 端） |
|---|---|---|
| HUG 规范 | 唯一来源：`docs/specs/HUG_FORMAT.md`（HUG0/1/2/3 兼容矩阵） | 按规范实现解析/安装；发现规范缺口回到 hepu-os 讨论并更新规范，不单边加字段 |
| 打包/构建工具 | `hug`（pack/unpack/info/verify/install）、`hbuild`（build/pack/release） | 不维护第二套打包器；需要打包时使用官方发布工具或固定版本引用，禁止无机制地复制 `tools/hug/hug.c` |
| 安装器 | `hepkg`（HepuOS 内真安装、`/data/apps/<app_id>`、`/cfg` 保留） | `HugInstaller`（Android 内部事务安装，保留已安装应用/配置语义） |
| 应用源 | 提供 schema 约定与发布元数据生成工具；`hepkg` 侧按计划接入 | `repo.json` 客户端、HTTPS 拉取、下载缓存、SHA-256 校验；`update.json` 是应用自更新清单，属服务自身，不进入 HUG 格式 |
| 运行端 | 原生 ELF / 32 位 Linux 兼容层 / X11 会话（后续 HUG3 会话字段） | arm64 原生 runner（进程内装载回退）、共享画布、触摸输入、崩溃日志；只运行 manifest 声明且本机支持的架构 |
| 发布与更新 | 工具版本、规范版本、HUG2/HUG3 兼容测试 | APK 版本与自更新（`update.json`）、应用源刷新；不反向定义核心格式 |

补充约定：hepu-service 若需要 `hug` 生成示例包/测试包，应使用 hepu-os 的发布产物或通过明确的同步检查引用固定提交；任何差异先进入 hepu-os 的 `hug`，再更新引用版本。

## 3. 共享契约

### 3.1 HUG3 格式方向（P0 定稿字段）

在 HUG2 的“manifest + 单 ELF + resources + 可选 Ed25519 签名”基础上，HUG3 解决四个硬缺口：

- **完整文件树**：目录、普通文件、可执行位、启动入口；符号链接默认拒绝（如后续开放只允许显式白名单，禁止绝对路径与 `..` 越界）。
- **多文件与资源**：支持多个可执行/动态库/资源文件，不再把单个 ELF 和少量 resources 当成全部内容；与现有 32/64 位混合程序（例如 64 位 Xorg + 32 位 xash）兼容。
- **分块与大包**：64 位偏移、块索引、按块解压/读取；HepuOS 安装和解包可流式处理，安卓端只把当前需要的块/文件落到应用目录。压缩先沿用已有 zlib/deflate 依赖，不为了压缩率引入两仓都没有的新依赖。
- **可选签名**：沿用 Ed25519 方向，签名覆盖头部 + manifest + 索引 + 数据块；支持多把公钥用 key_id 区分。签名不是开发期打包的强制门槛，但正式应用源**必须**能校验签名；未签名包在客户端明确提示“未签名”，不能显示为已验签。

Manifest 需统一以下字段语义（HUG3 manifest v1 在 P0 写进 `HUG_FORMAT.md`）：

- 标识：`app_id`、`app_name`/`name_zh`、`version`、`version_code`、`description`、`icon`。
- 运行：`target_arch`（`x86_64` / `arm64` / `i386`，多值表示包内文件架构集合）、`runtime`（`native64` / `linux64` / `linux32` / `session-x11`）、`session`（`none` / `display` / `x11` / `fbdev`）、`entry`、`min_os_version`、`min_memory_mb`、`requires`（系统运行库包名）、`category`（`app`/`game`/`tool`）。
- 权限：`permissions` 与 `sandbox` 沿用已有 HUG1/HUG2 语义；Android 端不因包声明自动获得系统高危权限。

### 3.2 应用源 `repo.json` 方向

当前 `repo.json` schema 1 字段（`app_id`、`name`、`version`、`entry`、`sha256`、`size`、`arch`、`session`、`description`）保留为 HUG2 兼容基线。HUG3 阶段升级为 schema 2 时只增不改：

- 增加 `format`（`hug2`/`hug3`）、`version_code`、`target_arch` 数组、`signature`（可选，含 key_id/签名值或签名文件引用）、`icon`、`min_memory_mb`、`min_os_version` 等可选/必填字段。
- `entry` 仍只允许同目录仓库文件名（禁止 `/` 与 `..`）；包地址 = `repo.json` 同目录 + 文件名。
- 索引条目由工具链生成，不再由服务仓库手写哈希与大小：`hbuild release` 或 `hug meta --json` 输出确定性 JSON，服务端脚本只做汇总和排序。

### 3.3 安装与运行语义

- 安装目录继续统一到 `/data/apps/<app_id>`（HepuOS）和 Android 应用私有目录（赫普服务），配置/存档保留语义不因 HUG3 改变。
- HepuOS `hepkg install` 必须按索引/文件树原子替换，失败回滚，不能留下半安装目录；安装前校验结构、哈希、可选签名、空间与权限。
- 安卓端只运行 manifest 声明且本机满足架构、`session` 类型和最小内存要求的包；HUG3 多文件包先在安装目录展开（或按文件索引读取），执行入口与当前 arm64 静态 ELF 路径保持兼容。
- HUG2 的行为与安装格式不变，作为两端的长期回归基线；HUG3 全部通过后再把默认发布建议切到 HUG3。

## 4. 工具链升级方向

| 工具 | 升级内容 | 验收 |
|---|---|---|
| `hug` | HUG3 `pack/unpack/info/verify/install`；`info --json` / `meta` 供应用源元数据生成；保留 HUG0/1/2 读取与现有 HUG2 回归；`verify` 输出签名状态、块表与文件树摘要 | 自测+MUSL/宿主构建通过；HUG2 旧样本仍可 verify/install；HUG3 包可重复 pack/unpack 一致 |
| `hbuild` | `pack` 支持多文件工程与资源清单（`hepu.json` 扩展）；新增 `release`：构建→打包→校验→生成 `repo.json` 条目（`sha256`/`size`/架构/session/描述）；`--target android-arm64` 继续使用外部 zig，不被 HUG3 阻塞 | 两个目标（native 与 android-arm64）分别构建并产出 `.hug`；release 产出的条目能被 schema 校验；HUG2 示例不回归 |
| `hepkg` | 消费 `hug` 的 HUG3 安装路径；大包流式安装、空间检查、原子替换、保留 `/cfg`；`list/info` 显示格式版本与架构 | QEMU 内安装 HUG2 + HUG3 到干净 `/data`，重复安装与卸载无残留；串口/文件证据归档 |
| 工具链发布 | 明确 `hug`/`hbuild` 版本与 HUG 格式版本对应表；hepu-service 使用固定版本工具，不在仓库内再维护分叉源码 | 两仓文档写明版本对应；hepu-service 构建/CI 检查 `hug` 来源与版本 |

编译目标边界：Android arm64 交叉构建继续走外部 zig（`$HEPU_ANDROID_CC` / `$ZIG`）；系统内自编译 `hepu-cc`（TinyCC）保持 x86_64，不把“安卓交叉编译”与“TinyCC 自举”绑在一起。

## 5. 赫普服务支持方向（Android 端）

1. **先接 HUG3，不重写第二套解析器**：在现有 `HugParser`/`HugInstaller` 上增加 HUG3 分支；无法识别时给出明确中文原因，旧 HUG2 行为不变。
2. **安装事务**：大包下载到缓存 → 校验索引 SHA-256 → 校验可选 Ed25519 → 流式校验块/文件树 → staging + 原子替换；存储不足、包损坏、签名失败、版本不兼容都给出中文提示，不静默失败。
3. **运行兼容**：HUG3 的 arm64 入口、运行文件与共享库按安装目录展开后仍走现有 arm64 runner/共享画布；manifest 声明不支持的架构或 `session` 时明确拒绝并说明原因。
4. **应用源**：保留 0.5.1 的 HTTPS-only 静态源与预置示例源方向；0.6.0 的自更新与镜像回退仍属服务自身，不作为工具链前置条件；schema 2 支持后，旧 schema 1 源继续可读。
5. **不做**：不把 Android 端变成打包工具，不在 Android 上运行 x86_64 HUG，不在服务端保存账号数据或建设后端。

## 6. 阶段、优先级与完成标志

| 阶段 | 优先级 | 工作 | 完成标志 | 大致工作量 |
|---|---|---|---|---|
| **S0 方向与契约**（✅ 2026-12-26 已完成） | **P0** | 本文档；`HUG_FORMAT.md` §10 增 HUG3 规范草案（头部/索引/文件树/分块/签名/manifest/限制）与 §10.11 兼容矩阵；两仓单一工具链方案与 ROADMAP 登记 | 规范草案可评审；hepu-os/hepu-service 分工与禁止事项写清；无代码行为变化 | 0.5–1 天 |
| **S1 工具链 HUG3** | **P1** | `hug` HUG3 容器/文件树/分块；`hbuild pack` 多文件与 `hbuild release`；`hepkg` 安装 HUG3；HUG2 回归 | HUG2 旧样本不回归；HUG3 打包/解包/校验/安装全链路测试通过；QEMU 安装证据归档；发布 `repo.json` 条目可由脚本校验 | 3–5 天 |
| **S2 赫普服务接入** | **P1/P2** | hepu-service HUG3 解析/安装/运行；多文件与签名校验；移除 vendored `hug.c` 依赖；真机回归 | 真机安装并运行 HUG3 示例/真实包；HUG2 样本仍可运行；设备上签名/坏包/空间不足提示可核验 | 2–4 天 |
| **S3 签名与发布标准化** | **P2** | Ed25519 签名生成/校验、key_id 分发约定；静态源 schema 2 与示例源更新；发布检查脚本 | 签名包验签通过、篡改包被拒；静态源发布物可被两端消费；文档与证据同步 | 2–3 天 |

排序规则：

- **S0 立即做**，只动规范/路线文档，不打断当前内核主线。
- **S1 优先于 S3**，也优先于“只改 Android 端外观/功能”的需求；HUG3 是两端共同的地基。
- S1/S2 与现有内核队列并行时需要保持“内核 P1 不降级”：`OPEN-UP-UTHREAD-01` 仍是内核门禁最高优先；S1 作为工具链主线插入，不改变 32/64 内核、桌面与安全整改口径。
- 旧路线中的 [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md) I3（HUG3）与本文 S1 **合并为同一项工作**，不为安卓端另开 HUG3 实现。
- `OPEN-DIST-01`（G0b 独立桌面/游戏镜像）与 HUG3 解耦：镜像先可凭现有方式生成，包格式升级不阻塞镜像脚本；HUG3 完成后该镜像再优先改用 HUG3 包分发。

## 7. 明确不做

- 不把 hepu-service 代码并入 hepu-os，也不把 hepu-os 内核/桌面并入 hepu-service。
- 不新增第二套应用包格式，不改坏 HUG0/HUG1/HUG2 读取路径；不用“改写旧包”冒充升级。
- 不在 hepu-service 长期维持带本地补丁的 `hug.c` 副本。
- 不建设服务端、账号体系、开发者后台或在线数据库；应用源继续是静态 HTTPS 文件。
- 不承诺 Android 运行 x86_64/32 位包、不把 X11/Wine 桌面游戏说成安卓端已支持；这些属于后续兼容层评估。
- 不因为 HUG3 改动内核 32/64 合并、默认桌面或安全边界；不把未验证的规划写成已完成。

## 8. 关联文档

- [DEV_ENABLEMENT_ROUTE_2026-12-26.md](DEV_ENABLEMENT_ROUTE_2026-12-26.md)（开发者接入与 D0–D4 路线）
- [ROADMAP.md](ROADMAP.md)（唯一优先级来源）
- [HUG_FORMAT.md](../specs/HUG_FORMAT.md)（格式契约，P0 在此补 HUG3 章节）
- [NATIVE_SDK.md](../guides/NATIVE_SDK.md)（`hbuild --target android-arm64` 使用说明）
- [LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md)（I3 HUG3 与本方向合并）
- [ROUTE_AND_PRIORITIES_2026-12-25.md](ROUTE_AND_PRIORITIES_2026-12-25.md)（当前内核主线顺序）
- 赫普服务仓库：`https://github.com/midongsang/hepu-service`（Android 端规划见其 `docs/planning/ANDROID_HEPU_SERVICE_PLAN_2026-12-25.md` 与 `docs/planning/M4_APP_SOURCE_DESIGN_2026-12-25.md`）