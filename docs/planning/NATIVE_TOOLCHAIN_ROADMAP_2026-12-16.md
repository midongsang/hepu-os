---
title: "赫普OS 原生工具链开发路线与优先级（TinyCC 路线）"
status: active
updated: 2026-12-16
owner: planning
---
# 赫普OS 原生工具链开发路线与优先级（TinyCC 路线）

> 日期：2026-12-16　｜　状态：执行计划（active）
> 上游规划：`docs/planning/NATIVE_TOOLCHAIN_PLAN_2026-12-16.md`
> 已确认技术选型：**64 位 ELF64 + 现有 `syscall64` ABI + 静态 musl + TinyCC（tcc）+ `hbuild` + `.hug` v2**
> 冲突裁决：A 主线（A3 32 位硬化 → A4 steamcmd → A5 CS 1.6）仍是最高优先级；工具链用 P0 前置和空档并行推进。若 A 主线出现可推进的明确下一步，先推进 A 主线。

## 0. 总目标与最短关键路径

最短验收目标：在 HepuOS 系统内，不依赖宿主运行：

```sh
cd /data/dev/hello
hbuild build
hbuild run          # 输出 HELLO-NATIVE-OK
hbuild pack         # 生成 hello.hug
hug install hello.hug
```

关键路径：

```text
[P0-1] 修 A3 嵌套 exec 返回现场
   └─> [P0-2] tcc bootstrap 可行性摸底
          └─> [P1-1] 系统内 hepu-cc 编译 hello 并运行（Gate G1）
                 └─> [P1-3] hbuild build/run（Gate G2）
                        └─> [P1-4] hug v2 打包/安装/启动（Gate G3）
                               └─> [P2-1] 用户态 GUI SDK / hello-gui（Gate G4）
                                      └─> [P3-1] TCC 自举 / 自编译（Gate G5）
```

并行支线：

```text
[P0-3] NATIVE_ABI / HUG v2 规范文档 ──> P1-1 / P1-4
[P0-4] envp + 阻塞管道读 + 进程回归 ──> P1-1 / P1-3
[P2-1] 用户态窗口 API（依赖桌面路线） ──> P2-2 GUI 模板
```

---

## 1. P0：解除阻塞 + 可行性验证（约 4–6 天）

| ID | 任务 | 具体动作 | 验收 / DoD | 依赖 | 预估 |
|---|---|---|---|---|---|
| **P0-1** ✅ | 修 A3 嵌套 exec 退出返回现场 | 把每 CPU 单份 `g_user_saved_rsp / g_user_saved_cr3 / g_user_in_user_mode` 改为可按用户槽位/进程保存；fork 子进程 exec 退出不得覆盖外层探针返回栈 | `forkexecprobe.elf` 打印 `FORKEXEC PASS`，随后正常返回 `[SELFTEST] cmd returned 100`，无 `PANIC-0D`；连续 10 次启动无 panic/槽位泄漏；证据归档（2026-12-16 x221–x230 全通过，见 `docs/status/evidence-native-toolchain/`） | 当前未提交 A3 修复继续收口 | 0.5–1 天 |
| **P0-2** ✅ | TCC bootstrap 可行性摸底 | 宿主用静态 musl 编出一版 `tcc`（x86_64），放入 `/data` 或 `/bin` 在现有 QEMU 镜像启动；用内核 syscall trace 记录从启动到尝试编译 `hello.c` 的调用序列 | 得到三类清单：① 已可用 syscall；② 缺失/语义不符 syscall；③ 阻塞与非阻塞差异。能运行 `tcc -v` 或至少跑到明确报错点；日志写 `docs/status/evidence-native-toolchain/`（2026-12-16 完成：x232 `tcc -v`、x235 编译写出产物、x236 `tcc -run` 输出 `HELLO-NATIVE-OK`，报告 `P0-2_TCC_BOOTSTRAP_REPORT.md`） | 无；可与 P0-3/P0-4 并行 | 1–2 天 |
| **P0-3** ✅ | 固化 ABI 与包格式契约 | 新增 `docs/specs/NATIVE_ABI.md`：64 位原生 ELF64 入口、栈/auxv、sysroot 布局、ABI 版本；在 `docs/specs/HUG_FORMAT.md` 增加 `.hug` v2：manifest + ELF64 + 资源，明确旧 HUG0/HUG1 双读 | 文档可被实现直接引用；字段有偏移/长度/魔数/版本；旧格式读取不回归（2026-12-16 完成：新增 `docs/specs/NATIVE_ABI.md`；`docs/specs/HUG_FORMAT.md` 增补 §9 HUG2 v2 头部/Manifest/ELF64/Resources/签名与 HUG0/HUG1/HUG2 双读规则） | 无 | 1 天 |
| **P0-4** ✅ | 运行时前置补齐 | ① `sys_execve` 传递 `envp` 到新进程初始栈；② 空管道 `read()` 按 Linux 语义阻塞（或提供经测试的 poll/select 路径）；③ 检查 `fork/exec/pipe/wait/exit` 状态码与 fd 继承 | 独立 C 探针验证：子进程读到 `envp` 中的 `PATH`；空管道先阻塞、写入后读出；`forkexecprobe` 通过（2026-12-16 完成：x252 `ENVP PASS` / `PIPE_READ n=8 data=PIPEDATA` / `PIPE_EOF n=0` / `PIPE_WAIT st=0x700` / `P0-4 PROBE PASS`；x253 `forkexecprobe` 通过；x254 G1 复验 `HELLO-NATIVE-OK`；见 `P0-4_RUNTIME_PREREQ_REPORT.md`） | P0-1 可并行 | 1–2 天 |
| **P0-5** ✅ | 建立工具链证据目录与门禁脚本 | 新建 `docs/status/evidence-native-toolchain/README.md`；记录「宿主仅 bootstrap」口径；准备重复启动/日志抓取脚本 | 后续 P1 每条验收直接按统一命名归档，不用临时路径（2026-12-16 完成：证据目录与报告已入库；新增 `tools/regress/run_native_toolchain_gate.sh`，`probe_shot.py` 支持 `HEPU_SNAPSHOT=off` 持久化跨启动门禁；x247 用统一脚本复验 snapshot=off 产物直接运行 `HELLO-NATIVE-OK`） | 无 | 0.5 天 |

**P0 出口门禁（G0）** ✅：`forkexecprobe` 干净退出（x253）+ TCC bootstrap 启动报告齐全 + `NATIVE_ABI.md` / `.hug` v2 字段定稿 + P0-4 envp/管道/进程回归通过（x252）。

---

## 2. P1：系统内最小闭环（约 2–3 周）

| ID | 任务 | 具体动作 | 验收 / DoD | 依赖 | 预估 |
|---|---|---|---|---|---|
| **P1-1** ✅ | 系统内 `hepu-cc` 编译 hello | 把 bootstrap `tcc` 固化进 rootfs：`/usr/bin/tcc`、`/usr/bin/hepu-cc`；准备 musl 静态 `crt1.o` / `libc.a` / 头文件 + `hepu/` 扩展头；`hepu-cc` 默认注入 `--sysroot` 与静态链接参数；跑通单文件 `hello.c` → 可执行 ELF64 → 运行 | **Gate G1**：HepuOS 控制台内 `hepu-cc /data/dev/hello.c -o /data/dev/hello && /data/dev/hello` 输出 `HELLO-NATIVE-OK`；不调用宿主，不依赖宿主 X/glibc；串口原始日志 + ELF `file`/`readelf` 信息归档（2026-12-16 完成：修复 `waitpid(-1)` 丢失顶层父栈与 `writev` 未写文件；x244 系统内编译出 11080 字节 ELF64 并输出 `HELLO-NATIVE-OK`，x245/x246 两次启动验证持久化执行；见 `docs/status/evidence-native-toolchain/P1-1_GATE_G1_REPORT.md`） | P0-1、P0-2、P0-3 | 3–5 天 |
| **P1-2** ✅ | 按实测补齐 tcc/mini-libc 依赖 | 只按 P0-2 + P1-1 的真实 syscall trace 补缺口（如 stat/rename/mmap/brk/ioctl/termios/时间/随机数等），不做无证据大补全；若某功能不是 hello 必需，登记到 P1 backlog 不阻塞 MVP | syscall trace 中阻塞项清零或明确有工作区替代；`hello` 编译通过且 10 次重复不失败（2026-12-16 完成：P0-2 trace 无 ENOSYS/UNMAPPED；P1-1 修 waitpid/writev；P0-4 修 envp/管道阻塞；x255 连续 10 轮编译+运行全 0 退出码、`HELLO-NATIVE-OK` ×10；见 `P1-2_SYSCALL_CLOSURE_REPORT.md`） | P0-2、P1-1 | 1–3 天（按 trace 浮动） |
| **P1-3** ✅ | `hbuild` v0.1 原生构建器 | 实现 `hepu.json` 解析、`init / build / run / clean`；支持单文件与多文件 C 工程、简单静态库、`-I/-L/-l` 基础字段；提供 `hello-cli` 模板；先用系统内 `hepu-cc` 编译 `hbuild` 自身 | **Gate G2**：系统内 `hbuild init hello && cd hello && hbuild build && hbuild run` 成功；干净目录连续 build 3 次一致；日志归档（2026-12-16 完成：x259 系统内自编译 `hbuild` 后 G2 全流程通过，`HELLO-NATIVE-OK`，3 次构建 `size=11080 fnv1a64=d1a4cfbb6d15febc` 一致；x258 多文件 `MULTI-OK 42` 与静态库链接 `USE-LIB-OK 42`；见 `P1-3_GATE_G2_REPORT.md`） | P1-1 | 2–3 天 |
| **P1-4** ✅ | 原生 `hug` 工具与 `.hug` v2 | 实现原生 C 版 `hug pack / unpack / info / verify`；按 P0-3 的 v2 字段打包 manifest + ELF64 + 资源；支持 `hug install app.hug` 到 `/data/apps` 并可从 shell 启动；保留旧 HUG0/HUG1 读取回归 | **Gate G3**：系统内 `hbuild pack` 生成 `.hug`，`hug install` 后启动 hello 应用并输出标记；旧 `.hug` 测试仍可运行；日志归档（2026-12-16 完成：`tools/hug/hug.c` + `hbuild pack`；x261 `hbuild pack` 生成 `build/hello.hug`，`hug verify/info/install` 通过，`/data/apps/com.hepu.hello/bin/hello` 输出 `HELLO-NATIVE-OK`；HUG0/HUG1 读取回归与 HUG2 资源区打包/安装均通过；见 `P1-4_GATE_G3_REPORT.md`） | P0-3、P1-1、P1-3 | 2–4 天 |
| **P1-5** ✅ | 文档与模板收口 | 新增 `docs/guides/NATIVE_SDK.md`（从创建工程到打包安装）；`hug-sdk/examples` 增加可构建模板；更新 `docs/guides/BUILD.md` 标明宿主构建 vs 系统内构建 | 新人只按一篇指南能在系统内构建 hello；文档不引用宿主代跑验收（2026-12-16 完成：`docs/guides/NATIVE_SDK.md`、`hug-sdk/examples/hello-cli/README.md`，`BUILD.md` 增加宿主/系统内边界说明；流程与 x261 Gate G3 证据一致） | P1-1~P1-4 | 1 天 |

**P1 出口门禁（G3）** ✅：系统内完成「源码 → ELF64 → 运行 → `.hug` → 安装启动」，全程有 QEMU 串口证据（x261，见 `P1-4_GATE_G3_REPORT.md`）；这标志 MVP 工具链成立。

---

## 3. P2：可用 SDK 与 GUI 应用（约 2–4 周）

> 这一级依赖「用户态窗口 API」真正接到桌面合成器/输入；工具链不能单独完成 GUI，必须和桌面路线交汇。CLI 工具链在 P1 已可独立使用，不被 P2 阻塞。

| ID | 任务 | 具体动作 | 验收 / DoD | 依赖 | 预估 |
|---|---|---|---|---|---|
| **P2-1** | 用户态窗口/输入 API 收口 | 定义并实现 64 位用户进程创建窗口、绘制缓冲区、提交帧、接收键鼠事件的最小 API；应用不写内核；复用现有 fbdev/输入分发 | 一个最小用户态测试程序能开窗、画矩形、收键鼠事件；10 次启动无 panic | 桌面窗口子系统改造（独立项） | 随桌面项排期 |
| **P2-2** | `libhepuui` 与 `hello-gui` 模板 | 基于 P2-1 做 64 位静态库；提供 `hbuild` 模板 `hello-gui`；`hbuild pack` 生成 `.hug` 并能从桌面/文件管理器启动 | **Gate G4**：系统内编译 `hello-gui` 为 ELF64，运行后窗口显示、鼠标点击/键盘输入有响应，截图 + 串口证据归档 | P2-1、P1-3、P1-4 | 3–5 天 |
| **P2-3** | 迁移一个真实系统应用 | 选择 `notepad` 或 `calculator` 中较简单的一个，从内核/32 位 `.hug` 迁成 64 位用户态应用（保留旧实现兼容） | 新应用作为用户进程启动、编辑/计算有真实交互；进程列表可见；崩溃不拖垮内核 | P2-2 | 2–4 天 |
| **P2-4** | SDK 文档与示例完善 | 图形应用指南、事件/绘制示例、常见构建错误；`hug-sdk` 稳定目录布局 | 按指南从零创建并在系统内运行一个 GUI 示例 | P2-2 | 1–2 天 |

---

## 4. P3：自举、调试与生态扩展（P1 后 2–4 周）

| ID | 任务 | 具体动作 | 验收 / DoD | 依赖 | 预估 |
|---|---|---|---|---|---|
| **P3-1** ✅ | TCC 系统内自举 | 在 HepuOS 内用 `hepu-cc` 编译 tcc 源码得到 `tcc.stage2`，再用 stage2 编译 hello 并运行；对比行为/产物 | **Gate G5**：stage2 可独立编译并运行 hello；日志归档；记录与 bootstrap tcc 的版本/行为差异（2026-12-17 完成：x264 系统内 `hepu-cc -I/usr/src/tcc tcc.c` 生成 510739 字节 `/tmp/tcc.stage2`，`tcc.stage2 -v` 显示 0.9.28rc，stage2 编译 `stage2_hello.c` 并运行输出 `STAGE2-HELLO-OK`；无 PANIC/ENOSYS/UNMAPPED；见 `P3-1_GATE_G5_REPORT.md`） | P1 稳定、P0-4 | 3–5 天 |
| **P3-2** ✅ | `hbuild` / `hug` 自编译 | 系统内重新编译 `hbuild` 与 `hug` 源码并替换自身运行验证 | 两个工具都能在系统内完成一次自编译并正常执行 `--version`/构建 hello（2026-12-17 完成：x265 用 `tcc.stage2` 编译 `hug 0.2.0` 与 `hbuild 0.1.0` 到 `/usr/bin`，`hbuild init/build/run/pack`、`hug verify/install`、安装启动输出 `HELLO-NATIVE-OK` 全通过；见 `P3-2_SELFHOST_REPORT.md`） | P3-1、P1-3、P1-4 | 1–2 天 |
| **P3-3** ✅ | 最小调试能力 | 编译 `-g` 符号表保留；提供 `hepu-addr2line` 或等价的崩溃地址映射；串口打印可控符号；可选 QEMU gdbstub 流程文档 | 程序故意崩溃时能从串口 RIP 映射到源文件:行；不要求系统内完整 gdb（2026-12-17 完成：x270 系统内 `hepu-cc -g` 编译崩溃探针并 exec 运行，`#PF` RIP `0x50003017` 经 guest ELF + `hepu-addr2line.py` 精确映射 `crash_here` / `p33_crash_demo.c:5`；崩溃后系统保持可用、无 PANIC/ENOSYS；同时修复 owner 直接 exec 被误释放槽位的二次异常缺陷；见 `P3-3_GATE_REPORT.md`） | P1-1 | 2–4 天 |
| **P3-4** | 兼容与扩展 | 评估简单 Makefile 兼容层、`pkg-config` 替代、Ed25519 签名验签与安装权限执行；Rust/脚本语言只做独立评估 | 每项单独立项、单独验收；不阻塞 P1/P2 | P1–P3 | 按项评估 |

---

## 5. 不做的优先级陷阱

1. **不要在 TCC hello 通过前移植 GCC/Clang/C++/Rust**：范围会爆炸，MVP 遥遥无期。
2. **不要先做 GUI 而绕过 CLI 闭环**：先证明系统内能编译运行，再谈窗口和桌面集成。
3. **不要为工具链继续扩 32 位原生 ABI**：32 位只做兼容，工具链只认 64 位主线。
4. **不要无证据补 syscall**：按 P0-2/P1-1 的真实 trace 补，每一项都要有探针/日志。
5. **不要把宿主预研当验收**：宿主只用于生成 bootstrap tcc；所有 G1–G5 必须在 HepuOS 内跑。

## 6. 总览优先级（一眼看）

| 优先级 | ID | 一句话 | 关键产物 |
|---|---|---|---|
| P0 ✅ | P0-1 | 修嵌套 exec 退出 panic | `forkexecprobe` 干净退出 |
| P0 ✅ | P0-2 | tcc bootstrap 摸底 | 缺失 syscall 清单 / 可行性结论 |
| P0 ✅ | P0-3 | 定稿原生 ABI 与 `.hug` v2 | `NATIVE_ABI.md`、`HUG_FORMAT.md` 更新 |
| P0 ✅ | P0-4 | envp / 管道阻塞 / 进程回归 | 原生探针通过 |
| P1 ✅ | P1-1 | 系统内 `hepu-cc hello.c` | Gate G1 串口证据 |
| P1 ✅ | P1-2 | 按 trace 补 syscall | 阻塞项清零 |
| P1 ✅ | P1-3 | 原生 `hbuild` | Gate G2 |
| P1 ✅ | P1-4 | 原生 `hug` v2 + 安装启动 | Gate G3 |
| P2 | P2-1~P2-4 | 用户态 GUI SDK + 真实应用迁移 | Gate G4 |
| P3 ✅ | P3-1~P3-3 | TCC 自举 + 调试 | Gate G5 + P3-3 映射取证 |
| OPS ✅ | OPS-1 | CI 真实 QEMU 启动冒烟 | Actions run `49865098477` 通过，serial.log artifact 含桌面启动标记（见 `docs/status/evidence-native-toolchain/OPS-1_CI_SMOKE_REPORT.md`） |

## 7. 下一步立即执行顺序

P0、P1、P3 与 OPS-1（CI 真实 QEMU 启动冒烟）全部完成。下一步按路线裁决推进：

1. **A 主线优先**：若 A3 32 位硬化 / steamcmd 等有明确可推进步骤，先推进 A 主线。
2. **P2-1~P2-4 / Gate G4**：与桌面窗口子系统改造对齐用户态窗口/输入 API，为 `hello-gui` 铺路，并迁移一个真实系统应用。
3. **P3-4 按项评估**：Makefile 兼容层、pkg-config 替代、Ed25519 验签等只单独立项，不阻塞 P2。
