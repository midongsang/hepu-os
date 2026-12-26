---
title: "Linux 游戏与软件安装规范化 / 用户操作路线（2026-12-21）"
status: active
updated: 2026-12-21
owner: planning
---
# Linux 游戏与软件安装规范化 / 用户操作路线（2026-12-21）

> 目标：以后装新 Linux 游戏/软件，用户不用敲命令、不用往 `/usr` 里手抄文件。双击 `.hug` 安装包或在“软件”里点安装，确认名称/大小/权限，装完桌面出现图标；卸载保留存档（可选彻底删除）。
> 边界：这是安装器/软件中心路线，不改变 `M5_SCOPE_DECISION.md` 的 M5 完成口径（Steam 客户端 GUI 仍未做）；本轮先定规范与顺序，再按 I0→I4 落地。
> 2026-12-26 协同：I3 的 HUG3 同时是安卓端「赫普服务」的包格式升级，两仓共用一套格式与工具链；方向与阶段见 [HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md](HEPU_SERVICE_TOOLCHAIN_DIRECTION_2026-12-26.md)，不在安卓端另做 HUG3 实现。

## 0. 用户看到的样子（最终操作）

1. **装软件/游戏（推荐）**：把 `.hug` 安装包放到 U 盘或 `/data/Downloads`，双击或在“软件”里选“安装本地包”。
2. **确认卡片**：显示“名称 / 版本 / 大小 / 需要空间 / 需要内存（如 2GB）/ 显示方式（桌面窗口或全屏游戏）”；点“安装”，有进度，完成出现“打开”。
3. **使用**：桌面启动器/“软件”列表出现图标，点开即用；游戏走桌面会话切换（见 `XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的 G1），退出回桌面。
4. **卸载**：图标右键或“软件 → 已安装 → 卸载”；弹窗默认勾选“保留存档和设置”，也可彻底删除。
5. **缺少运行库**：提示“缺少运行库 runtime-32（约 xx MB），需要安装吗？”，点一下补齐；不显示裸 `error while loading shared libraries` 就当失败。
6. **终端只给开发和排障用**：`hepkg install/list/remove/doctor`；普通用户不需要敲。

## 1. 现状核查（决定不能重复造什么、不能相信什么）

| 现状 | 依据 |
|---|---|
| 现有 `hpkg` 是演示桩：`install/remove/list/search` 只打印成功/空，未接任何安装逻辑 | `user/apps/hpkg/hpkg.c:89,103,117,125,139,153`（TODO）；`docs/audit/01-debug-residue.md:156` |
| 真正可用的是 `.hug` v2 工具：可 pack/unpack/info/verify/install 到 `/data/apps/<app_id>`，但只支持**单个 ELF64 + 资源**、单文件上限 64MB、无多文件目录/32 位/X11 会话/桌面注册 | `tools/hug/hug.c:1-14,161,482-626`；`docs/status/evidence-native-toolchain/P1-4_GATE_G3_REPORT.md:14,62` |
| 默认桌面“App Store”只是占位：launcher 索引映射到 `HS_APP_ABOUT`，没有真正的软件中心 | `kernel/shared/desktop/hpdesk.c:11876,2477-2485` |
| 三区制安装器已能分出 `/cfg`（配置）和 `/data`（用户区）；`STORAGE_MEMORY.md` 曾规划 `/data/Programs`、`/data/Games`，但现有 `.hug` 实现用 `/data/apps/<app_id>` | `docs/planning/STORAGE_MEMORY.md:41,83`；`ROADMAP.md` P2-1；`tools/hug/hug.c`。**本规范统一到 `/data/apps/<app_id>`**，不再新造两套目录 |
| CS 1.6 测试资源目前手工放在 `/root/hlds2` 与 `/root/xash`，不在 `/data/apps`，没有 manifest/注册表，也没有桌面入口 | `docs/status/M5_01_XASH_DE_DUST_2026-12-21.md`；`serial_xash_de_dust_2g.log:1002-1008` |
| 游戏与 X11 程序需要 X11/GLX/llvmpipe/32 位 glibc 等运行库；CS 地图在 1GB 下 OOM、2GB 通过 | `docs/status/M5_01_XASH_DE_DUST_2026-12-21.md` |

**结论**：规范化不是再写一个假 `hpkg`，而是把已有的 `hug` 安装能力扩成**统一包格式 + 真安装事务 + 注册表 + 桌面启动器/软件中心 + 运行库声明**。Linux 游戏和原生应用的安装位置、卸载、桌面图标走同一套。

## 2. 安装规范 v1（I0 冻结项）

### 2.1 磁盘布局（单一规范）

```text
/data/apps/<app_id>/            # 程序本体，可执行、资源、图标、manifest.json
/data/apps/.staging/<tmp>/      # 安装临时目录，成功后原子改名；失败清理
/data/apps/registry.tsv         # 桌面/软件中心读取的轻量索引（原子更新）
/cfg/<app_id>/                  # 该软件的设置/存档，卸载默认保留
```

- **不再用** `/data/Programs`、`/data/Games` 两个目录；分类由 manifest 的 `category` 字段（`app`/`game`/`tool`）和 UI 展示决定。
- 单个 `app_id` 规则：`[a-z0-9][a-z0-9._-]{1,63}`，例如 `cs16`、`org.dillo.browser`；禁止 `/`、`..`、空格。
- 安装器只能写 `/data/apps` 与 `/cfg/<app_id>`；**不得**执行包内脚本修改 `/usr`、`/etc`、`/root`。系统级运行库由“运行库包”统一管理。

### 2.2 `manifest.json`（v1，最小字段）

| 字段 | 必填 | 说明 |
|---|---|---|
| `schema` | 是 | 固定 `1` |
| `app_id` | 是 | 与目录名一致 |
| `name` / `name_zh` | 是/否 | 桌面显示名（中文优先） |
| `version` | 是 | 升级比较用，如 `1.0.0` |
| `arch` | 是 | `x86_64` / `i386` / `multi` |
| `runtime` | 是 | `native64`（原生 ELF64）；`linux64` / `linux32`（Linux 兼容 CLI/窗口）；`session-x11`（全屏 Xorg 会话，CS/Dillo 等）；`steam`（保留，后期） |
| `entry` | 是 | 相对应用目录入口路径（或启动脚本） |
| `args` | 否 | 启动参数数组（例如 `-game cstrike`） |
| `session` / `display` | 否 | `none` / `x11` / `fbdev`；窗口还是全屏、建议分辨率 |
| `icon` | 否 | 相对路径的 PNG；缺省用分类默认图标 |
| `category` | 是 | `app` / `game` / `tool` |
| `min_memory_mb` | 否 | 最低内存（CS 为 `2048`）；启动前检查并明确提示 |
| `requires` | 否 | 运行库包名列表，如 `runtime-x11`、`runtime-32`、`runtime-gl-llvmpipe` |
| `env` | 否 | 启动附加环境变量（仅由启动器注入，不由包脚本改全局环境） |
| `package_sha256` | 是 | 安装包完整性校验；签名 `signature` 字段先预留，I6 再启用 |

- `registry.tsv` 由安装器从 manifest 生成，每行：`app_id<TAB>name<TAB>category<TAB>runtime<TAB>session<TAB>entry<TAB>icon<TAB>min_memory_mb`，UTF-8；桌面 `hpdesk` 只读这一张表，不解析 JSON。
- `/cfg/<app_id>/` 存配置/存档；`HOME` 或 `XDG_CONFIG_HOME` 指向它，卸载默认保留，用户勾“彻底删除”才删。

### 2.3 包格式：统一 `.hug`，兼容 v2

- **HUG2**（现有）：原生单 ELF64 + 资源，继续可安装（`hello` 回归）。
- **HUG3（新增，Linux 软件/游戏主格式）**：一个 `.hug` 包含完整文件树（多文件、可执行位、符号链接白名单、图标、`manifest.json`）、压缩块、分块读取；支持 32/64 位混合与会话启动脚本，不把整个包读进内存（游戏包可达几百 MB 到数 GB）。
- 包内路径必须相对、拒绝 `..`、绝对路径、设备节点、setuid 位；符号链接只能指向应用目录内部。
- 打包工具 `hug pack` 升级到 v3；生成/解包/校验/安装共用同一套 manifest 校验和路径检查。

### 2.4 安装事务（不能“解压一半就算装好”）

1. 检测 `/data` 已挂载且可写、剩余空间 ≥ 解包后大小 + 余量；缺失则明确提示“未找到软件分区 /data”，不偷偷写系统分区。
2. 读取 manifest，检查 `arch` 与当前系统、`requires` 是否满足、`min_memory_mb` 与实际内存（不够只警告/阻止并说明，不静默 OOM）。
3. 校验包 SHA256（I6 加签名验证）和路径安全。
4. 解包到 `/data/apps/.staging/<app_id>.<pid>/`，逐文件写完后 `fsync`，验证 manifest/ELF/资源。
5. 原子替换：旧版本改名为 `.old`，staging 改名为正式目录，更新 `registry.tsv`（tmp+fsync+rename），成功后删 `.old`；失败回滚旧版本并清理 staging。
6. 升级同 `app_id` 时保留 `/cfg/<app_id>`；卸载只删 `/data/apps/<app_id>` 并更新注册表（除非勾选彻底删除）。

### 2.5 启动契约

- `native64`：直接 `hepu_exec`；控制台程序在终端窗口运行。
- `linux64` / `linux32`：由 `/usr/bin/hepu-runapp.sh <app_id>` 组装 `LD_LIBRARY_PATH`、`HOME=/cfg/<app_id>`（或可写子目录）和 `requires` 运行库，再由桌面/终端启动。
- `session-x11`：接入 G1 会话切换：桌面停渲染/输入 → Xorg + 应用 → 退出恢复桌面；同一次只能有一个 X 会话。
- 运行库包（`runtime-x11`、`runtime-32`、`runtime-gl-llvmpipe` 等）放系统管理区 `/usr`，只随系统/软件中心的运行库包更新，不由单个 `.hug` 往 `/usr` 拷贝。

## 3. 路线与优先级

| 顺序 | 优先级 | 阶段 | 任务 | 验收（DoD） | 粗估 |
|---|---|---|---|---|---|
| 1 | **P0** | **I0 规范冻结** | 本文件 + manifest v1 / `registry.tsv` / `/data/apps` 布局定稿；替换 `hpkg` 假实现的方案；更新过时 `/data/Programs,/data/Games` 说法 | 文档合入；schema 字段与路径固定；后续实现不再各自造路径 | 0.5–1 天 |
| 2 | **P0** | **I1 真安装器 CLI `hepkg`** | 重写 `user/apps/hpkg` 为真 `hepkg`：`install/remove/list/info/doctor`；安装 HUG2 原生包到 `/data/apps/<id>`；staging+原子替换+注册表+保留 `/cfg`；把 `hug`/`hepkg` 编进默认镜像 | QEMU 内 `hepkg install hello.hug` → `hepkg list` 有项 → 运行 `/data/apps/com.hepu.hello/bin/hello` 输出 `HELLO-NATIVE-OK`；`hepkg remove` 后目录/注册表干净；重复装/覆盖装 3 次无残留；证据入库 | 2–3 天 |
| 3 | **P0** | **I2 通用外部应用注册与桌面入口** | 与 `XASH_DESKTOP_LAUNCH_PLAN_2026-12-21` G1 合并：桌面读 `registry.tsv` 生成启动器条目（不再只有固定 `HS_APP_*`）；新增/卸载后刷新；`hepu-runapp.sh` 处理 runtime/session；**把 CS 1.6 迁成 `/data/apps/cs16` 第一个真游戏包** | 干净 `/data` 装入 `cs16.hug` 后桌面出现“CS 1.6”，点击进主菜单→`map de_dust` 首帧→`quit` 回桌面；卸载后图标消失；与 G1 共用会话切换 | 2–3 天 |
| 4 | **P0/P1** | **I3 HUG3 多文件 Linux 包** | `hug` 升 HUG3：目录树、多文件、32/64 混合、压缩/分块、manifest v1、路径安全；`hug pack/verify/install`；先打 Dillo（linux64 X11）与 `cs16`（session-x11，64 位 Xorg+32 位 xash）两个真包 | 生成的 `.hug` 可重复安装到空 `/data`；Dillo 本地页可开；CS 可进 de_dust；包大小/校验/耗时记录；旧 HUG2 hello 回归仍过 | 3–5 天 |
| 5 | **P1** | **I4 “软件”窗口（替代 App Store 占位）** | 把 `App Store` 图标改为真“软件”窗口：已安装列表、安装本地 `.hug`（从 `/data/Downloads`/`/data/Packages` 选择或输入路径）、打开、卸载（保留存档勾选）、空间/内存/缺库的中文提示；不先用复杂文件选择器 | QEMU 截图：桌面开“软件”→ 安装 → 列表出现 → 打开 → 卸载；全程键鼠不敲终端；错误路径（空间不足/缺库/坏包）给出中文提示 | 3–5 天 |
| 6 | **P1/P2** | **I5 `.deb` 兼容导入 + 运行库包** | “导入 Linux .deb（实验）”：解包到应用目录、检查架构/依赖，缺库给出 `runtime-*` 一键安装；先拿一个纯 X11 小工具验证；不支持的（Wayland/CEF/Steam runtime）明确拒绝 | 一个真实小 `.deb` 能装能开；缺库案例提示缺哪个运行库并可补装；不修改 `/usr` 系统文件（除运行库包） | 3–5 天 |
| 7 | **P2** | **I6 签名/在线源/Steam 库** | HTTPS 软件源、Ed25519 签名、更新检查；Steam 客户端 GUI 完成后扫描 `/data/SteamLibrary` 自动注册游戏 | 未签名包默认警告；验签失败拒绝；Steam 游戏可出现在启动器（依赖 Steam GUI，不在本轮） | 后续排期 |

**总值**：I0–I3（能双击/CLI 装 HUG 包并桌面启动）约 **1–1.5 周**；I4–I5（有图形软件窗口 + .deb 导入）再 **1–1.5 周**；不含 Steam GUI。先做 I0→I1→I2→I3，**不要先做软件中心界面**：底层事务/注册表/启动器不牢，界面只是空壳。

## 4. 用户操作对照（从“现在”到“规范后”）

| 场景 | 现在 | 规范后 |
|---|---|---|
| 装新 Linux 游戏 | 手工拷到 `/root`、改启动脚本、敲命令 | 把 `.hug` 放 U 盘/下载目录 → 双击/软件里点安装 → 桌面图标启动 |
| 装普通 Linux 软件 | 同上；`.deb` 无法直接装 | 原生 HUG3 包双击安装；`.deb` 走“导入（实验）”并自动检查缺库 |
| 看装了什么 | 无（假 `hpkg list`） | “软件”窗口/`hepkg list` 列出名称、大小、版本 |
| 卸载 | 手删文件 | 右键卸载/软件窗口卸载；默认保留 `/cfg/<id>` 存档 |
| 卸载后重装 | 配置/存档容易丢 | 程序在 `/data/apps`、配置在 `/cfg/<id>`，升级/重装默认保留 |
| 空间/内存不足 | 直接失败/OOM | 安装前提示需要多少、剩余多少；`min_memory_mb` 不满足先说明 |

## 5. 风险与约束

1. **`/data` 分区必须存在**：三区制硬盘安装器会建 `/cfg`、`/data`；单分区测试镜像若没有 `/data`，安装器必须明确报错（或测试构建显式创建 `/data` 目录），不能悄悄改装到 `/`。
2. **大文件/掉电一致性**：SteamCMD 曾出现强制杀 QEMU 后未刷盘丢数据；安装器必须在报告成功前 `fsync` 文件、目录和注册表，并做 staging 回滚。
3. **32/64 位与图形栈边界**：`manifest` 只声明已验证组合；当前可承诺的是 64 位原生 ELF、i386 Linux 动态程序、X11/GLX/llvmpipe/fbdev 路径；Wayland、CEF/Steam runtime、GTK3/4 等未验证依赖必须报“不支持”，不能假装修好。
4. **内存债**：CS 类地图需 2GB（1GB OOM 属 S1 内存模型债），manifest 的 `min_memory_mb` 用来提前提示，不等于修了按需分页。
5. **安全**：v1 本地包默认用户信任 + SHA256 + 路径清洗 + 不执行包脚本；签名/沙箱/权限声明放 I6；不要为了兼容放任包往 `/usr` 写文件。
6. **版权资源**：CS 1.6 资源只做本地打包与校验脚本，不入 git；`.hug` 包也不提交仓库。

## 6. 冻结项（现在不做）

- 不实现 apt/dpkg 全系统包管理，不把系统变成 Debian；`.deb` 只做“兼容导入到应用目录”。
- 不做在线应用商店/账号/支付/云同步，先做本地安装事务与离线包。
- 不做 AppImage/FUSE、Wine、Windows 安装器、Android APK 安装。
- 不在安装器里内置 root 脚本执行；不把游戏安装到 `/usr/bin`、`/usr/lib`。
- 不先做软件中心动画/推荐页；I4 只做列表、安装、打开、卸载和清晰错误。

## 7. 改道判据

1. I1 若发现 64 位路径缺少 `fsync`/`rename`/目录原子替换能力，先补内核/文件语义最小实现并开状态文档，不跳过事务直接解压进正式目录。
2. I2/I3 若 CS 包安装后因启动会话/输入切回失败，按 `XASH_DESKTOP_LAUNCH_PLAN_2026-12-21.md` 的改道判据处理，不把问题藏在安装器里。
3. I4 若在 hpdesk 内核窗口里做文件选择/复杂布局代价过大，先做“固定下载目录 + 路径输入/最近文件列表”的极简窗口，不为此重启整套 GUI 框架。
4. 任何“安装成功”必须有：串口日志、`registry.tsv`/`hepkg list` 输出、安装目录 `ls`、程序启动输出/截图；缺任一不算完成。

## 8. 实施状态（2026-12-21）

- **I1 已完成并 QEMU 实测**：真 `hepkg`（`tools/hug/hug.c`）支持 install/list/info/remove/doctor、staging+原子替换+注册表+保留 `/cfg`；`tools/build_hepkg.sh` 构建，`tools/make_single_img64.sh` 已写入 `/usr/bin/hug`、`/usr/bin/hepkg`；旧假桩 `user/apps/hpkg/hpkg.c` 已删除。证据见 `docs/status/G0_I1_XASH_SESSION_HEPKG_2026-12-21.md`。
- **I2 部分完成**：旧内核桌面 `hpdesk_registry_reload()` 曾读 `/data/apps/registry.tsv` 并启动外部 `session-x11` 应用（CS 1.6 桌面入口已实测，见 `docs/status/G1_XASH_DESKTOP_LAUNCH_2026-12-21.md`）；2026-12-26 默认 ring3 桌面 `desk_shell` 已接外部应用面板（最多 8 项、周期重载 `registry.tsv`、点击 `/bin/hepu-runapp.elf`），详见 `docs/status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md`。CS 资源仍在 `/root/xash`+`/root/hlds2`，未迁 `/data/apps/cs16`，通用 `session-x11` 桌面交接与 `/usr/bin/hepu-x11-session.sh` 未写。
- **未做**：manifest `package_sha256` 校验 / `args`/`env`/`min_memory_mb` 运行时检查、CS 迁 `/data/apps/cs16` 与 `session-x11` 桌面交接、软件窗口（I4）、`.deb` 导入（I5）、签名/在线源（I6）。
- **2026-12-26 更新（D1/D2a）**：I3 的 HUG3 工具链与 `hepkg install`（多文件/资源/CRC/原子替换/`/cfg` 保留/`requires` 注册表第 9 列）已在宿主与 HepuOS QEMU 验证（`docs/status/DEV_D1_HUG3_TOOLCHAIN_2026-12-26.md`）；D2a 非 X11 启动链路已完成并有全新镜像 QEMU 证据（`docs/status/DEV_D2_RUNAPP_DESKTOP_2026-12-26.md`、`docs/status/evidence-dev-d2-2026-12-26/`）。X11 会话交接/`hepu-x11-session.sh`/CS 迁移另登记 `OPEN-D2-X11-01`；启动器当前实现为 `/bin/hepu-runapp.elf`，与规格 `/usr/bin/hepu-runapp.sh` 的路径契约待统一。
