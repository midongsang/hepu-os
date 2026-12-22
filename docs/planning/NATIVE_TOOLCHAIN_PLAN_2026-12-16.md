---
title: "赫普OS 原生软件开发工具链规划（2026-12-16）"
status: active
updated: 2026-12-16
owner: planning
---
# 赫普OS 原生软件开发工具链规划（2026-12-16）

> 目标：在 **HepuOS 系统内部**完成「写 C 源码 → 编译/链接 → 运行 → 打包 `.hug`」的最小闭环，再逐步补 GUI SDK、自举和调试。
> 本文只规划工具链；A 主线（A3 32 位硬化 → A4 steamcmd → A5 CS 1.6）优先级不变，工具链按 T 线穿插推进，不抢 A 主线关键路径。

## 1. 目标与非目标

### 目标

1. 系统内存在可用的原生 C 工具链：`hepu-cc hello.c -o hello && ./hello` 不依赖宿主 Linux。
2. 提供原生构建器与工程模板：`hbuild init / build / run / clean`，第三方开发者无需克隆整个内核仓库。
3. 提供原生 `.hug` 打包/校验/安装工具，并接入桌面启动链路。
4. 提供 64 位用户态 GUI 应用 SDK；应用以真实用户进程运行，不写进内核。
5. 最终达成可复现的自举验证：系统内编译出的工具能继续编译自身或同等级 C 工程。

### 非目标（本阶段不做）

- 不移植完整 GCC / Clang / LLVM；不追求全语言、全标准库。
- 不优先支持 32 位原生工具链；32 位只保留既有 `.hug` 兼容路径。
- 不把「宿主交叉编译出的程序」算作系统内工具链验收；宿主只用于生成最初的可信 bootstrap 二进制。
- 不做应用商店、在线更新、远程仓库下载；先做本地 `/data` 构建与打包。

## 2. 现状盘点

| 项 | 现状 | 缺口 |
|---|---|---|
| 系统内编译器 | 无；全部由宿主 `gcc -m32/-m64` 构建 | 无 `cc/as/ld`，无系统内头文件与静态库布局 |
| 原生应用 ABI | 32 位 legacy `.hug` 用 `libhepu` + `int 0x80`；64 位主线已有 ELF64 加载器和 Linux 风格 `syscall64` 兼容 ABI | 新 SDK 不能继续押在 32 位 legacy ABI 上；需要明确 64 位原生 ABI 契约 |
| 构建系统 | 仓库根 Makefile + `user/Makefile` + Python 脚本 | 无系统内构建器；第三方工程没有独立构建入口 |
| SDK | `hug-sdk/` 只有 `hugtool.py` 和 `hello-hepu` 示例 | 无 `build`、无模板、无 sysroot、示例未形成可重复构建链 |
| 打包 | `.hug` HUG1 原型；签名字段存在但 `sig_size=0`；旧 HUG0 由内核加载 | 未接 ELF64 原生应用；无原生打包器；权限/沙盒尚未执行 |
| GUI SDK | `user/lib/appfw` 是骨架，未证明接入真实桌面窗口/事件 | 需要与用户态窗口 API 一起收口，工具链只提供编译和模板 |
| 调试 | 主要靠串口打印 + QEMU | 无系统内调试器、符号解析或崩溃回溯工具 |
| Rust | 仅 32 位 `hepu-i686`、nightly、`build-std` 宿主交叉构建 | 不纳入第一阶段；等 C ABI/SDK 稳定后再评估 |

## 3. 关键决策

| 决策 | 选择 | 理由 |
|---|---|---|
| 原生 ABI | **64 位 ELF64 + 现有 `syscall64` 语义，兼容 Linux x86_64 系统调用约定** | 复用已跑通 glibc/Xorg 的内核路径，不另造一套 ABI；也便于后人移植现成 C 工具 |
| 原生 libc | **静态 musl 作为 SDK 基线**，先不做动态库；glibc 继续服务 Linux 兼容层对照 | musl 体积小、头文件清晰、静态链接依赖少，适合作为系统内自举底座；避免把 glibc 的动态链接复杂度引入工具链 |
| 首个系统内编译器 | **TinyCC（tcc）**，封装为 `hepu-cc` | 单二进制、内置 x86_64 代码生成/汇编/链接、依赖远小于 GCC；先用它打通 C99 最小编译闭环 |
| 系统内构建器 | **`hbuild`（C 单二进制）**，读取 `hepu.json` | 不先把 GNU make/autotools 搬进来；模板和依赖规则可控，后续可兼容简单 Makefile |
| `.hug` 格式 | **HUG v2：manifest + ELF64 可执行文件 + 资源**；旧 HUG0/HUG1 读取保留 | 兼容已有 32 位应用，同时让 64 位原生应用成为一等公民 |
| GUI 接入 | 用户态库 `libhepuui` 调真实窗口/输入 API；不沿用内核桌面模块 | 符合「应用是用户进程」的方向，也避免 appfw 继续停留在骨架 |
| 签名 | 打包器先预留 Ed25519 字段，验签与安装权限在后续阶段启用 | 先把编译-运行-打包闭环跑通，安全链路单独排期 |

## 4. 目标布局

```text
/usr/bin/hepu-cc          # tcc 包装器：注入 sysroot/头文件/crt，默认输出 ELF64
/usr/bin/tcc              # TinyCC 本体（bootstrap 后系统内升级）
/usr/bin/hbuild           # 原生工程构建器
/usr/bin/hug              # 原生 .hug 打包/解包/校验/信息工具
/usr/include/             # musl 头文件 + hepu/ 扩展头
/usr/lib/crt1.o           # 启动代码
/usr/lib/libc.a           # 静态 musl
/usr/lib/libhepuui.a      # 后续 GUI 库
/usr/share/hepu/templates/ # hello-cli / hello-gui / lib 模板
/data/dev/                # 用户工程目录，可读写
/data/apps/               # 安装后的 .hug 应用
```

工程根目录约定：

```text
myapp/
├── hepu.json        # app_id、entry、源文件、target、权限声明
├── src/main.c
└── res/             # 图标、资源（可选）
```

## 5. 分阶段路线

| 阶段 | 任务 | 前置/依赖 | 验收（必须是 HepuOS 内真实运行证据） | 预估 |
|---|---|---|---|---|
| **T0 规范与契约** | 固化 64 位原生 ABI 文档、sysroot 布局、`.hug` v2 manifest schema、TCC 移植所需 syscall 清单 | 无；可与 A4/A5 并行做文档 | 文档落在 `docs/specs/`；清单逐项对应现有 `SYSCALL_ABI.md` | 1–2 天 |
| **T1 系统内最小编译闭环** | 用 musl 静态编出首版 `tcc` bootstrap 二进制；放入 rootfs；补 `crt1.o`/头文件/`libc.a`；封装 `hepu-cc`；跑通 hello.c 编译、链接、执行 | 先修 A3 嵌套 exec 返回现场 bug；补 `envp` 传递、阻塞管道读等（见 §7）；T0 | 在 HepuOS 串口控制台执行 `hepu-cc /data/dev/hello.c -o /data/dev/hello && /data/dev/hello`，输出 `HELLO-NATIVE-OK`；串口日志归档 | 3–5 天 |
| **T2 原生构建器 `hbuild`** | 系统内编译 `hbuild` 自身；实现 `init/build/run/clean`、多文件 C 工程、简单静态库、`hepu.json` 解析 | T1 | 系统内 `hbuild init hello && cd hello && hbuild build && hbuild run` 成功；连续 3 次干净构建结果一致 | 2–3 天 |
| **T3 `.hug` v2 与安装启动** | 原生 `hug` 工具 `pack/unpack/info/verify`；manifest 校验；ELF64 payload；安装到 `/data/apps`；桌面/文件管理器可启动 | T2；`.hug` v2 格式定稿 | 系统内 `hbuild pack` 生成 `.hug`，安装后在桌面启动 hello 应用并截屏/串口确认，不依赖宿主打包 | 2–4 天 |
| **T4 用户态 GUI SDK** | 64 位 `libhepuui` 绑定真实窗口创建、绘制、键鼠事件；提供 `appfw` 64 位头文件/实现；`hello-gui` 模板；把 notepad/calculator 迁成用户态示例 | 桌面用户态窗口 API 落地（与现状问题总结的 P0 GUI 项同项）；T3 | `hello-gui` 作为用户进程打开窗口、响应鼠标/键盘、退出；notepad 或 calculator 至少一个真实迁出内核并运行 | 1–2 周 |
| **T5 自举与调试** | 系统内用 `hepu-cc` 重编 `tcc` 自身（stage1→stage2）；`hbuild`、`hug` 自编译；编译 `-g` 符号、崩溃地址映射；可选移植 `make`、简单 `gdbstub`/串口调试流程 | T3；T1 稳定 | 系统内 stage2 编译产物可编译 hello 并运行；`hbuild`/`hug` 能自编译；同一源码两次构建哈希/行为一致 | 1–2 周 |
| **T6 后续语言（可选）** | 评估 Lua/MicroPython 等轻量脚本运行时；Rust 仅作为后续研究，不承诺 64 位完整 std | T5 | 单独立项评估，不在本计划验收内 | — |

## 6. 优先级与插入点

- **P0（先做）**：T0 规范；T1 的宿主 bootstrap 二进制预研（验证 tcc 静态 musl 版本在现有 HepuOS 上能启动）。
- **P1（A3 收口后立即做）**：T1 系统内编译闭环 → T2 `hbuild` → T3 `hug` v2。
- **P1（与 GUI 路线交汇时）**：T4 GUI SDK；它依赖用户态窗口 API，不能只靠工具链单方面完成。
- **P2**：T5 自举与调试；T6 其他语言。

和现有泳道的关系：

- **A 主线优先**：T 线不改变 A3→A4→A5 的关键路径；A3 的 fork/exec/pipe 修复本身就是 T1 前置，不算额外分叉。
- **B 体感**：只在等构建/等 A 主线结论时插入 T0 与 bootstrap 预研。
- 工具链不是「先做编译器再玩 CS」；目标是 **A5 可玩后，系统内已经具备写小工具/小应用的最短闭环**。

## 7. 先决条件（工具链会放大的内核缺口）

1. **A3 嵌套 exec 退出返回现场**：fork 子进程 exec 后退出会覆盖每 CPU 的 `g_user_saved_rsp`，导致外层进程退出 `PANIC-0D`；需改成按进程/用户槽位保存返回栈。
2. **`sys_execve` 的 `envp`**：目前忽略 `envp`；tcc/hbuild 需要 `PATH`、`HOME`、临时目录环境变量。
3. **管道阻塞语义**：当前空管道 `read()` 返回 `-1` 而非阻塞/等待；构建器管道与编译器驱动需要可用的阻塞读或明确 `poll/select` 封装。
4. **基础文件系统/POSIX 兼容面**：目录创建/删除、rename、stat、mode、临时文件、`getcwd` 等按 tcc 实际 syscall 追踪逐项补齐。
5. **进程与信号**：`fork/exec/wait` 状态码、退出清理、基础信号处理在 64 位原生路径稳定；工具链验收必须包含重复启动 10 次不泄漏槽位。
6. **内存与 `/proc`**：tcc 编译大文件需要 `mmap/brk/mprotect` 稳定；`/proc/self/exe`、`/proc/self/maps` 若 tcc 需要再补最小只读项。

## 8. 验收与证据规则

- 所有验收命令在 **HepuOS 内**执行；宿主只允许用于最初生成 `tcc` bootstrap 二进制和对照测试，不得代跑用户程序。
- 每阶段证据放 `docs/status/evidence-native-toolchain/`，至少包含：串口日志、命令原文、输入/输出文件哈希、失败时完整异常向量与 CR2/RIP。
- 每个阶段必须能重复：干净目录构建 3 次；连续启动 10 次无 panic、无进程槽位泄漏。
- 对外口径：在 T1 通过前，只能说「宿主 SDK 原型」；T1 后才可写「系统内可编译 C」；T5 后才可写「自举」。

## 9. 风险表

| 风险 | 影响 | 应对 |
|---|---|---|
| TCC 依赖的 libc/syscall 面比预期大 | T1 从 3–5 天延长 | 先用 `strace`/内核 syscall 日志列出 tcc 启动到编译 hello 的实际调用集，逐项补；必要时裁剪 tcc 功能（先只支持单文件 C99） |
| musl 静态程序与现有 ELF64 加载器/auxv 不兼容 | T1 卡在启动 | 先用最小 musl hello 做 ELF64 加载回归；复用现成 glibc 程序验证过的 `AT_PHDR/AT_BASE/AT_RANDOM` 路径 |
| 嵌套 exec / 进程表问题反复暴露 | 工具链编译失败并拖垮桌面 | 先修 §7 第 1 项并加入 10 次重复门禁；tcc 不依赖多线程 |
| GUI API 未用户态化 | T4 无法开始 | T4 明确依赖桌面窗口 API 收口；工具链先交付 CLI + `.hug`，不让 GUI 阻塞 T1–T3 |
| `.hug` v2 与旧 HUG0/HUG1 混淆 | 旧应用回归 | 双格式读取保留，新增 magic/version 分支；所有旧 `.hug` 回归纳入门禁 |
| 范围膨胀成「移植 GCC」 | 拖慢主线 | 本阶段只承诺 TCC + C99 子集；GCC/Clang/C++/Rust 全部后置 |

## 10. 立刻可做的下一步

1. 补 T0 两份契约文档：`docs/specs/NATIVE_ABI.md`（64 位原生 ABI 与 sysroot 布局）和 `.hug` v2 字段表。
2. 在宿主用 musl 静态编译一个最小 `tcc` 二进制，先在当前 QEMU 镜像中做「能否启动/报什么 syscall 缺失」的摸底；只作为 bootstrap 预研，不算 T1 完成。
3. 修完 A3 嵌套 exec 返回现场后，把 `forkexecprobe` 退出无 panic 作为 T1 的入口门禁。
4. 建 `docs/status/evidence-native-toolchain/README.md`，先记录阶段、证据命名和「宿主只做 bootstrap」口径。

---

*优先级执行清单：`docs/planning/NATIVE_TOOLCHAIN_ROADMAP_2026-12-16.md`。

*相关文档：`docs/planning/ROADMAP.md`、`docs/planning/EXEC_PLAN_2026-12-15.md`、`docs/specs/HUG_FORMAT.md`、`docs/specs/SYSCALL_ABI.md`、`hug-sdk/tools/hugtool.py`。*
