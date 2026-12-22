---
title: "K0/K1 状态：64 位用户态桌面协议 + `libhepuui` + 计算器/hello-gui 迁移"
status: frozen
updated: 2026-12-19
owner: status
---
# K0/K1 状态：64 位用户态桌面协议 + `libhepuui` + 计算器/hello-gui 迁移

日期：2026-12-19
状态：K0/K1 代码实现完成，QEMU 实测通过；全量门禁结果见 §4。
设计文档：`docs/design/K0_USER_DESKTOP_PROTOCOL.md`
证据目录：`docs/status/k0-k1-evidence-2026-12-19/`

## 1. 本轮交付

| 项 | 内容 |
|---|---|
| K0 共享内存 syscall | `SYS_SHM_CREATE=254`、`SYS_SHM_ATTACH=255`，`SYS_MAX=256`；内核 `shm64.[ch]`：8 段、单段 ≤512 页（2MiB）、owner/mapper 引用、退出回收、SHM PTE 不换出/不随地址空间释放/fork 共享映射 |
| K0/K1 桌面协议 | `user/libhepuui/include/hepu/desk.h`：268B IPC 外层 + 96B `hdesk_wire_t`；CONNECT/WELCOME/COMMIT/CLOSE/EVENT；32bpp BGRX 共享表面 |
| K0 用户态合成器 | `desk_compositor.elf`（PID 100）：独占 `SYS_FB_*` 与 `SYS_INPUT_POLL`；IPC 收连接、创建 SHM、发 WELCOME/事件、blit 共享表面、全量合成、标题栏关闭按钮、ESC 退出、FB 释放与 SHM 回收 |
| K1 SDK | `libhepuui.a`：`ui_draw.c`（5×7 字体、矩形/边框/文字/居中）+ `desk_client.c`（连接/轮询/提交/关闭，真实 `SYS_SLEEP`） |
| K1 模板 | `hello-gui.elf`：420×280 窗口、CLICK ME 点击计数、键盘 LAST KEY、ESC/Q/标题栏关闭 |
| K1 迁移示例 | `calculator_gui.elf`：360×400 窗口，独立用户进程，不调用 FB/INPUT syscall；鼠标按键 + 键盘输入；四则运算；除零 `ERROR`；表达式日志 |
| 编译期测试开关 | `kernel/arch/x86_64/Makefile` 新增 `DESK_DEFAULT ?= hpdesk`，`desk_runtime.c` 用 `HEPU_DESK_DEFAULT`；发布默认仍 hpdesk，测试用 `DESK_DEFAULT=udesk` |
| SMP 修复 | ① 仅在 `desk_udesk_exec_active()` 的用户桌面启动期间，把 boot idle 上下文桌面 fork 出的子进程绑到在线 AP（否则 BSP idle 上下文永不 `process64_schedule()`；若对所有 idle fork 生效会把 shell 的 `ipc_client` fork 子进程也改绑 AP 并崩溃）；② AP per-CPU 初始化按 CPUID 补开 `EFER.NXE`，修复 AP 上 SHM PTE.NX 触发 `#PF error=0xF` 无限 COW |

## 2. 实测结果（QEMU，1024×768，SMP2）

### 2.1 calculator_gui（`/desk_app=/bin/calculator_gui.elf`）

- 启动链路：`[COMPOSITOR] start pid=100` → fork launcher pid=4 → AP 上
  `[FORKTRAMP] cpu=0x1` 执行 `execve(/bin/calculator_gui.elf)` →
  `[CALC-GUI] start pid=102` → SHM attach（compositor pid 0x64=100 与 app
  pid 0x66=102 各自 attach id=1，各 0x8D=141 页）→ CONNECT/WELCOME →
  `[HEPUUI] CONNECTED ... surface=360x400` → `[CALC-GUI] READY` →
  `[COMPOSITOR] COMMIT first frame app_pid=102 win=1`；
- 鼠标事件：QMP 注入绝对坐标依次点 `7`、`+`、`8`、`=`，串口
  `EXPR 7 + 8 = 15`，截图显示 `15`；
- 键盘事件：点 `C` 后键盘 `9`、`Shift+8(*)`、`9`、`Enter`，串口
  `EXPR 9 * 9 = 81`；键盘 `5 / 0 Enter` → `ERROR divide by zero`，截图显示红色
  `ERROR`；
- 关闭：点击标题栏 `X` → `[COMPOSITOR] title close clicked` →
  `[CALC-GUI] EXIT ticks=872` → `CLOSE app_pid=102 frames=14` →
  `[COMPOSITOR] exit ticks=1506 frames=14` → `[SHM64] release id=0x1 pid=0x64`。

### 2.2 hello-gui（`/desk_app=/bin/hello-gui.elf`）

- 连接：`[HELLO-GUI] start pid=102` → CONNECT 420×280 → SHM attach 0x73=115 页 →
  `[HELLO-GUI] READY pid=102 win=1 shm=1`；
- 鼠标点击 `CLICK ME` 3 次：串口 `CLICK count=1/2/3 pid=102`，截图显示
  `CLICKS: 3`；
- ESC 退出：`[COMPOSITOR] ESC received` → `[HELLO-GUI] exit key=27` →
  `[HELLO-GUI] EXIT clicks=3 ticks=319` → `[COMPOSITOR] exit ... frames=4` →
  `[SHM64] release id=0x1 pid=0x64`。

## 3. 截图

- `docs/assets/k0-user-compositor-calculator-2026-12-19.png`：合成器 + 计算器显示 15
- `docs/assets/k0-user-compositor-calculator-error-2026-12-19.png`：除零 ERROR
- `docs/assets/k0-user-compositor-hello-gui-2026-12-19.png`：hello-gui 点击 3 次

原始串口日志与全部帧在 `docs/status/k0-k1-evidence-2026-12-19/`。

## 4. 回归与门禁

- 默认内核构建：`make -C kernel/arch/x86_64 -j4`（`DESK_DEFAULT=hpdesk`）通过；
- 用户程序构建：`make -C user -j4` 通过（`libhepuui.a`、`desk_compositor.elf`、
  `hello-gui.elf`、`calculator_gui.elf`，以及既有全部目标）；
- 全量 `tools/gate64.sh`：**PASS**（`shell-up`、`shell-smp2`、`desktop-smp2` 全 PASS）；
  - 过程中发现并修复回归：`process64_enqueue_pid()` 最初无差别把 boot idle 上下文的
    fork 子进程绑到 AP，导致 `shell-smp2` 的 `ipc_client` 两个 fork 客户端在 AP 上
    超时/崩；加入 `desk_udesk_exec_active()` 作用域限定后复跑全量门禁 PASS。
  - 复测用户态桌面（`DESK_DEFAULT=udesk`，`/bin/udesk64.elf` 替换为
    `desk_compositor.elf`，`/desk_app=/bin/calculator_gui.elf`）：日志仍完整出现
    `[FORKTRAMP] cpu=0x1`、`CONNECT app_pid=102 win=1 shm=1 size=360x400`、
    `[HEPUUI] CONNECTED`、`[CALC-GUI] READY`、`[COMPOSITOR] COMMIT first frame`；
- 系统调用 ABI 文档：`python3 tools/gen_syscall_doc.py` 重新生成
  `docs/specs/SYSCALL_ABI.md`（含 254/255），`--check` PASS
  （`registered=122 semantic=85 external=35 enotsup=2`）；顺手修复
  `wrap_creat` 与前一函数粘在同一行的源码格式问题（文档生成器按行首匹配）；
- 文档检查：`python3 tools/check_docs.py` → `warns=0 errors=0`。

## 5. 已确认的边界与后续（K2+）

- 单窗口单应用，没有多窗口/焦点/叠放/拖拽缩放/系统任务栏；
- 共享表面单缓冲、全量合成、无脏矩形；无显式帧同步（COMMIT 后合成）；
- SHM 无 detach/destroy syscall，映射保留到进程退出，最多 8 段；
- BIOS 引导器尚未消费 `write_config.py` 的 LBA11 `HEPC` 配置；测试用
  `DESK_DEFAULT=udesk` 构建（默认仍 `hpdesk`）；UEFI 路径的 `hepu.desk=udesk`
  可继续使用；
- `calculator` 已作为 64 位用户态示例迁出/新增为独立窗口应用；`notepad`、
  `browser` 及完整 `hpdesk` 仍在后续迁移范围，A 主线（steamcmd → xash3d → CS 1.6）
  优先级不变。