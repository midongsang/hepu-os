---
title: HUG3 安装/启动端 D2 进度（2026-12-26）
status: active
sys_version: 0.69.1
updated: 2026-12-26
owner: status
source_of_truth: docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md
---

# HUG3 安装/启动端 D2 进度（2026-12-26）

> **2026-12-26 外观迁移后的入口变更**：`desk_shell` 的右侧 `INSTALLED APPS` 面板已随 hpdesk 外观首版并入左侧栏 Apps 图标网格（6 个内置应用之后第 3 行起，最多 8 个外部应用）；`registry.tsv` 解析、`/bin/hepu-runapp.elf` 启动、缺库提示与红色错误横幅功能保留，已用 3 个外部测试应用回归通过（[外观首版状态](HPDESK_SKIN_RING3_2026-12-26.md)、`evidence-hpdesk-skin-2026-12-26/08-sidebar-installed-hug3-apps.png`、`09-missing-requires-banner.png`）。本文下方旧右侧面板坐标/旧截图作为 D2a 历史证据保留。

> 对应路线 [DEV_ENABLEMENT_ROUTE_2026-12-26.md](../planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md) 的 **D2**。本文件把 D2 分为两段，避免把阶段成果写成完整支持：
> - **D2a 启动链路（已完成并有 QEMU 证据）**：HUG3 manifest `requires`、注册表第 9 列、`hepu-runapp` 启动 helper、默认 ring3 桌面外部应用面板与刷新、缺库提示与错误横幅、默认镜像注入。
> - **D2b X11 会话切换（未完成）**：通用 `session-x11` 桌面显示/输入交接与 `/usr/bin/hepu-x11-session.sh`、CS 资源迁 `/data/apps/cs16`、manifest `args`/`env` 与 `min_memory_mb` 运行时检查等，见第 3 节与 `OPEN-D2-X11-01`。

## 1. D2a 已完成

### 1.1 HUG3 manifest `requires` 与注册表第 9 列

代码：`tools/hug/hug3_impl.inc`、`tools/hug/tests/hug3_smoke.sh`。

- manifest 新增可选 `requires`：必须是 1–16 个字符串，每项 ≤63 字符，字符集 `[A-Za-z0-9._+-]`；缺失/空表示无依赖；非法值使 manifest 校验失败并报 `manifest invalid requires`。
- `hug info` 输出 `requires: ...`；`hug info --json` 在非空时输出 `"requires": [...]`。
- `hug install` 写入 `/data/apps/registry.tsv` 第 9 列：

  ```text
  app_id<TAB>name<TAB>category<TAB>runtime<TAB>session<TAB>entry<TAB>icon<TAB>min_memory_mb<TAB>requires
  ```

  空 `requires` 保留空列；旧 8 列注册表兼容读取（缺第 9 列视为无 requires）。
- 宿主烟雾 `sh tools/hug/tests/hug3_smoke.sh build_x86_64/hug`：新增 `manifest requires -> info/registry` 正向与非法 token 负向，全部 `HUG3 SMOKE ALL PASS`。

### 1.2 `hepu-runapp` 启动 helper

代码：`tools/runapp/hepu_runapp.c`、`tools/build_runapp.sh`、`tools/runapp/tests/runapp_smoke.sh`；产物 `build_x86_64/hepu-runapp`（musl 静态，57,584 B），默认 64 位镜像注入为 `/bin/hepu-runapp.elf`。

- 用法：`hepu-runapp <app_id>` 启动；`hepu-runapp --check <app_id>` 只校验并输出 `HEPU-RUNAPP CHECK OK ...` 或 `HEPU-RUNAPP CHECK MISSING ...`。
- 读 `HEPKG_DATA_ROOT`（默认 `/data`）下 `/data/apps/registry.tsv`，解析 9 列；校验 `entry` 必须以 `/data/apps/<app_id>/` 开头且无 `..`，目录与入口存在、入口可执行。
- `runtime` 限 `native64`/`linux64`/`linux32`/`session-x11`，`session` 限 `none`/`display`/`x11`/`fbdev`，未知值拒绝。
- **`requires` 缺库提示**：逗号拆分并检查每个 token；缺失时打印 `HEPU-RUNAPP: missing required runtime: <list> (app=<id>)`，把同一消息写入 `/tmp/hepu-runapp.err`（先 `mkdir("/tmp", 01777)`，避免全新镜像无 `/tmp` 时丢失错误），退出码 127。
- **提供者检查约定**：`runtime-x11` 检查 `/usr/lib/xorg/Xorg` + `/etc/X11/xorg.conf`（可用 `HEPU_XORG_BIN`/`HEPU_XORG_CONF` 覆盖）；`runtime-32` 检查 i386 libc 与 `/lib/ld-linux.so.2`；`runtime-gl-llvmpipe` 检查 libGL.so.1；未知 token 检查 `<HEPU_RUNTIME_MARKER_DIR|/usr/share/hepu/runtime>/<token>` 标记文件（含 `/` 或 `..` 的 token 判不可用）。
- **非 X11 启动契约**：`chdir(<app_dir>)`；`HOME=/cfg/<app_id>`（不存在时尝试创建，仍失败才回退 `/tmp`）；设置 `PATH`；`linux64`/`linux32` 额外设置 `LD_LIBRARY_PATH=<app_dir>/lib:<app_dir>/lib64:/usr/lib/x86_64-linux-gnu:/lib/x86_64-linux-gnu:/usr/lib/i386-linux-gnu:/lib/i386-linux-gnu:/usr/lib:/lib` 与 `XDG_CONFIG_HOME`；打印 `HEPU-RUNAPP: launch app=... runtime=... session=... entry=...` 后 `execv(entry)`；失败写错误文件并退出 126。
- **X11 边界**：当 runtime=`session-x11` 或 session=`x11` 时，尝试 `/bin/dash /usr/bin/hepu-x11-session.sh <app_id> <app_dir> <entry>`（可用 `HEPU_X11_SESSION_SH` 覆盖）；脚本缺失时输出 `session-x11 not available yet: ... missing (app=<id>)` 并退出 126。**当前未实现通用 `hepu-x11-session.sh` 与桌面 FB/输入交接**，不得声称 X11 游戏已能从默认桌面一键启动。
- 宿主烟雾 `sh tools/runapp/tests/runapp_smoke.sh build_x86_64/hepu-runapp` 全部 PASS：缺 requires 报 token、marker 满足后 `--check` OK、linux64 启动 cwd/HOME/LD_LIBRARY_PATH 正确、未知 app 拒绝。
- 说明：在 HepuOS 上，Linux 兼容 `execve` 当前是同步嵌套执行语义；子应用正常退出会让启动者随之结束，目标异常终止时 helper 返回并写错误信息。宿主 smoke 的普通 `exec` 与 QEMU 的 native64/linux64 启动均已验证。

### 1.3 默认 ring3 桌面 `desk_shell` 外部应用入口

代码：`user/apps/desk_shell/desk_shell.c`。

- 启动时及每 100 个主循环 tick 重载 `/data/apps/registry.tsv`（最多 16 KiB；解析 7/9 列，最多显示 8 个应用）；列表变化时重绘并打印 `[DESK-SHELL] registry apps=N` 与 `[DESK-SHELL] ext[i] id=... name=... runtime/session`。registry 为空时面板隐藏；安装/卸载后自动刷新。
- 右侧 `INSTALLED APPS` 面板：宽 188，`x = g_fw - 188 - 16`，`y = TOPBAR_H + 14 = 54`；标题栏 24 px，按钮高 36、间距 6；1024×768 下按钮中心约 `(914,96)`、`(914,138)`、`(914,180)`。面板位于窗口之下，只有点击未命中可见窗口时才生效。
- 点击按钮调用 `launch_cmd("/bin/hepu-runapp.elf", app_id)`，经 launcher 管道以 `\n` 分隔最多 4 个 argv 后 `execve`；打印 `[DESK-SHELL] external app clicked id=...`。
- `poll_runapp_error()` 每 20 tick 读取并删除 `/tmp/hepu-runapp.err`，去掉行尾 CR/LF，去重后保存消息、设置 450 tick 显示窗口、打印 `[DESK-SHELL] runapp error:`，在底部绘制红色 `ERROR:` 横幅。
- 构建：`make -C user -j4 "$(pwd)/user/build/udesk64.elf"`（Makefile 目标为绝对路径，相对目标不命中）。

### 1.4 默认 64 位镜像衔接

代码：`tools/make_single_img64.sh`。

- loop mount 与 debugfs 备用两条路径都写入 `/bin/hepu-runapp.elf` 并设 0755。
- 两条路径都创建 rootfs `/tmp` 并设 1777，修复全新 256MB 镜像原先没有 `/tmp` 导致启动器错误文件写入失败、桌面横幅收不到消息的问题。
- 新镜像实际构建验证：`HEPU_IMG=/tmp/d2_final.img HEPU_BUILD_DIR=/tmp/d2_build_final bash tools/make_single_img64.sh` rc=0，`/tmp` 存在且 `/bin/hepu-runapp.elf`、`/bin/udesk64.elf` 就位；`bash -n` 通过。

### 1.5 内核 `hepu_exec` 私有栈副本修复

代码：`kernel/arch/x86_64/user_process.c`。

- 原 `uproc_exec_impl` 只识别 `kstack_top - 16384` 栈顶 16 KiB 窗口且只复制 16 KiB；嵌套 `hepu_exec` 返回后内核调用链仍留在上一层的 `uproc_exec_stack` 副本，RSP 深度超过 16 KiB 时出现 `[UPROC-EXEC] no owned stack range for rsp=...`。
- 修复：所有内核栈候选判断改用 `UPROC_EXEC_STACK_SIZE`（65536）并整块复制 64 KiB；RSP 落在任意已存在的 `uproc_exec_stack[cpu][0..3]` 槽时认作可信源；源与目标同槽时不复制并保持当前 RSP/RBP。
- 结果：旧夹具日志中的 `[UPROC-EXEC] no owned stack range` 已消除；本轮全新默认 256MB 镜像 SMP2 QEMU 测试中桌面与三个外部应用流程全程 `panic=False exception=False smash=False`。最终 64 位内核 `28c0a25724bb4867227ab2d077f6e40fbcd9e6a22accb758640da79cf4b45e78`（1,017,160 B），`tools/check_boot_layout.py` 输出 `BOOT-LAYOUT OK`。
- 旧夹具探针结束后的 `STACK SMASHING DETECTED` 仍可在旧 `/tmp/hepu_d1_test.img` 复现（`OPEN-DESK-FIXTURE-01` 未关闭），不能把该夹具上的桌面稳定性写成已解决；官方全新默认镜像未复现。

## 2. QEMU 端到端验证与证据

证据目录：`docs/status/evidence-dev-d2-2026-12-26/`。

- 输入镜像：全新 256MB 默认镜像（`tools/make_single_img64.sh` 构建），注入三个 HUG3 测试应用到 `/data/apps/` 与 `/data/apps/registry.tsv`，内核与 `desk_shell`/`hepu-runapp` 均取本轮最终构建。
- QEMU：`-m 1024 -smp 2 -display none -vga std -nic none -usb -device usb-tablet`，QMP 绝对坐标点击，HMP screendump 截图。
- 结果（摘要 `d2_ui_summary.txt`，原始串口 `d2_ui_serial.txt`，QEMU 日志 `d2_ui_qemu.log`）：
  1. 启动：`[DESK-SHELL] registry apps=3`，三个外部应用面板项加载成功；`[UDESK] main loop alive, input active`；无 PANIC/EXCEPTION/STACK SMASH。
  2. 点击 `D2 Demo`（native64，无 requires）：`[DESK-SHELL] external app clicked id=com.hepu.d2demo` → `HEPU-RUNAPP: launch ... native64` → `D2-NATIVE-APP-OK`，桌面存活。
  3. 点击 `Missing X11`（native64，`requires=["runtime-x11","runtime-32"]`，镜像无 Xorg/32 位 libc）：`HEPU-RUNAPP: missing required runtime: runtime-x11,runtime-32 (app=com.hepu.d2missing)` → `[DESK-SHELL] runapp error: ...` → 底部红色 `ERROR:` 横幅显示，桌面存活。
  4. 点击 `D2 Linux`（linux64，`requires=["runtime-test"]`，镜像有 marker）：`HEPU-RUNAPP: launch ... linux64` → `D2-LINUX-APP-OK cwd=/data/apps/com.hepu.d2linux HOME=/cfg/com.hepu.d2linux LD_LIBRARY_PATH=/data/apps/com.hepu.d2linux/lib:...`，桌面存活。
- 截图：`01-desktop-ext-panel.png`（右侧 `INSTALLED APPS` 面板首帧）、`02-after-native-app.png`（native 应用运行后桌面）、`03-missing-requires-banner.png`（缺运行库红色错误横幅）。
- 宿主回归：`host_smoke.txt`（`hug3_smoke.sh`、`runapp_smoke.sh`、`make_single_img64.sh` 语法检查全部通过）；`gate64.py --mode desktop --smp 2 --img /tmp/d2_final.img` 输出 `GATE64-DESKTOP smp=2: PASS`（`gate64_desktop.txt`）；产物哈希见 `artifact_sha256.txt`。
- 夹具经验：链接到 `0x40000000` 的静态 musl 测试程序若没有 `.note.ABI-tag` 会被 ELF ABI 判定为原生程序，运行 `arch_prctl(158)` 时出现 `ENOSYS` 并触发 TLS 初始化异常；链接时加入 `tools/hug/gnu_abi_note.S` 目标文件（或使用标准 Linux 链接地址/带 PT_INTERP 的标准发行版二进制）即可正常进入 Linux 兼容域。正式 HUG 的 `linux64` 包使用系统发行版 ELF，通常已带 PT_INTERP 或 ABI 标记。

## 3. 未完成 / D2b 边界（不得当作已完成）

1. **通用 `session-x11` 会话切换未实现**：`hepu-runapp` 已识别 `session-x11`/`session=x11` 并约定调用 `/bin/dash /usr/bin/hepu-x11-session.sh <app_id> <app_dir> <entry>`，但该脚本尚未编写，桌面 `desk_shell` 也未实现停渲染/释放 FB 所有权/交出输入→启动 Xorg 与应用→退出后恢复桌面的握手；无“同一时刻仅一个 X 会话”的运行时锁。当前缺脚本时明确报 `session-x11 not available yet` 并退出 126。
2. **CS 1.6 真游戏包迁移未做**：`rootfs/usr/bin/xash-session.sh` 仍只处理 `/data/apps/cs16/xash` 或 `/root/xash`，CS 资源仍在 `/root/xash`+`/root/hlds2`，未迁 `/data/apps/cs16`；脚本的 standalone Xorg cleanup PID 与 HepuOS exec PID 不一致缺口仍在。
3. **manifest 扩展字段运行时检查未做**：`args`/`env` 未解析；`min_memory_mb` 只入注册表第 8 列，`hepu-runapp` 未在启动前检查可用内存；`min_os_version` 未在安装/启动时校验。
4. **启动器名称/位置需统一**：[LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md](../planning/LINUX_SOFTWARE_INSTALL_PLAN_2026-12-21.md) 写的是 `/usr/bin/hepu-runapp.sh`，当前实现是 musl 静态 `/bin/hepu-runapp.elf`（意图等价的启动 helper，无 shell 依赖）；文档与安装脚本需在 D2b 明确统一或保留别名。
5. **桌面注册表面板边界**：最多显示 8 个外部应用，超出部分当前不显示分页/滚动；`registry.tsv` 刷新间隔约 100 tick；`hpdesk` 旧内核桌面未接第 9 列与外部应用面板（已非默认/回退，稳定后退役）。
6. **`requires` 提供者判定仍是路径/标记约定**：`runtime-x11`、`runtime-32`、`runtime-gl-llvmpipe` 为固定路径检查，其它 token 依赖 `/usr/share/hepu/runtime/<token>` marker；尚未与真实运行库包安装器联动，也没有版本约束语法。
7. **回归覆盖**：本轮未重跑 `p32_gate.sh` 与完整 `gate64.py` 全量门禁（已重跑 `gate64.py --mode desktop --smp 2` 并 PASS）；D1 旧夹具 `d1_hug3_gate.sh` 在本轮内核源码下未重新完整执行（宿主 HUG3 smoke 与全新默认镜像桌面/应用链路已重跑）。

## 4. 下一步顺序（D2b → D3）

1. 实现 `desk_shell` 会话交接与 `/usr/bin/hepu-x11-session.sh`：桌面暂停渲染并释放 FB/输入，启动独立 Xorg 会话运行应用，应用结束（含异常）清理 Xorg 并恢复桌面；加同一时刻单会话锁与失败回退。
2. 用 Dillo（X11）或本地合法 CS 1.6 资源在全新默认镜像验证“`.hug` 安装 → 桌面点击 → X11 窗口 → 退出恢复桌面”闭环；CS 资源迁 `/data/apps/cs16`。
3. 补 `args`/`env` + `min_memory_mb` 检查，并把 `hepu-runapp` 路径契约与 `LINUX_SOFTWARE_INSTALL_PLAN` 对齐；按需给外部应用面板加分页/滚动。
4. 回归 `p32_gate.sh`、`gate64.py`、D1 探针后，转入 D3 安卓「赫普服务」HUG3/schema 2 接入与 D4 SDK/模板。

相关开放项：`OPEN-DEV-HUG3-01`、`OPEN-D2-X11-01`、`OPEN-DESK-FIXTURE-01`（`docs/status/OPEN_BUGS.md`）；路线同步见 `docs/planning/DEV_ENABLEMENT_ROUTE_2026-12-26.md` 与 `docs/planning/ROADMAP.md`。

## 5. 复现命令（宿主）

```sh
HEPU_MUSL_GCC=/home/user/hepu-cache/musl64/bin/musl-gcc sh tools/build_hepkg.sh
sh tools/build_runapp.sh
sh tools/hug/tests/hug3_smoke.sh build_x86_64/hug
sh tools/runapp/tests/runapp_smoke.sh build_x86_64/hepu-runapp
make -C user -j4 "$(pwd)/user/build/udesk64.elf"
bash -n tools/make_single_img64.sh
HEPU_IMG=/tmp/d2_final.img HEPU_BUILD_DIR=/tmp/d2_build_final bash tools/make_single_img64.sh
```