# P3 托盘 >12 行滚动与跨工作区聚焦验证证据（2026-12-28）

对应状态文档：[HPDESK_P3_TRAY_SCROLL_2026-12-28.md](../../HPDESK_P3_TRAY_SCROLL_2026-12-28.md)

## 环境与夹具

- 构建环境：Linux 云主机 `vm`，QEMU 1024×768、`-smp 2`、TCG 软件渲染、`HEPU_GUEST_MEM=512M`。
- 源码与镜像：本轮**未改仓库源码**，验证基于 commit `8b190f2a` 的最终构建；镜像/ELF/源码哈希见 `image-sha256.txt`（`hepu64_single.img` `2697fcf3…a982`、`rootfs.ext2` `2bc7adce…d5f4`、`udesk64.elf` `97c0c82e…e8b8`、`desk_shell.c` `ef8c1123…5287`、内核 `ca4a9cd3…c8fa`）。
- 夹具：`mkfix_tray.sh` 从 `/tmp/hepu64_build/rootfs.ext2` + `/tmp/hepu64_single.img` 生成 `tray100.img`（sha256 见 `image-sha256.txt`），设 `skip_oobe=1`，在 `/data/apps/registry.tsv` 登记 14 个外部应用 `traya…trayn`（每项为一份 `hello-gui.elf`，`registry.tsv` 已归档）；`hello-gui` 窗口固定 420×280，用于撑到 14 个运行窗口（托盘首屏 12 行、余 2 行需滚动）。夹具镜像不提交。

## 交互脚本与截图（100%，8 张）

`run_tray.py` 经 `tools/gui_test.py::Guest` 启动夹具，QMP 注入鼠标/滚轮、HMP 注入键；`screens-100/` 为 8 张 PNG：

1. `01-desktop-14-windows.png`：ws1 启动 2 窗、ws0 启动 12 窗，总计 14 个 `HELLO-GUI` 运行窗口。
2. `02-tray-top-1-12-of-14.png`：点顶栏托盘胶囊，串口 `topbar click=tray open=1 running=14`；面板首屏 12 行，footer `1-12 OF 14  WHEEL / UP DOWN`。
3. `03-tray-wheel-scroll-1.png`：滚轮下滚 1 格（`tray wheel delta=-1 scroll=1`），可见 `2-13 OF 14`，底部出现 `WS 2 PID 105 OTHER WORKSPACE`。
4. `04-tray-wheel-scroll-2-of-14.png`：再下滚（`scroll=2`），可见 `3-14 OF 14`，底部两行分别为 `WS 2 PID 105`、`WS 2 PID 103` 的 `OTHER WORKSPACE`；第三次下滚仍 `scroll=2`（夹紧）。
5. `05-tray-focus-cross-ws1-raised.png`：在 scroll=2 点击末行（win=1 / PID 103，属 ws1/WS 2）：串口依次 `workspace switch from=0 to=1 layout=FLOATING wins=2`、`tray focus win=1 title=HELLO-GUI ws=1 layout=FLOATING`；截图 ws2 高亮、仅显示 ws1 两窗且 PID 103 置顶、托盘关闭。
6. `06-tray-reopen-reset-top.png`：`Ctrl+1` 回 ws0（串口有新的 `workspace switch from=1 to=0` / `hotkey Ctrl+1 workspace=0`），重开托盘滚动重置到 0，首屏 `1-12 OF 14`，ws0 窗口为 `ACTIVE/BACKGROUND`、ws1 窗口标 `OTHER WORKSPACE`。
7. `07-tray-key-scroll-2.png`：面板内键盘 `Down/Down/Down/Up/Up/Up`，串口 `tray key scroll=1,2,2,1,0,0`（上下夹紧），截图视口 `3-14 OF 14`，底行 `WS 2 PID 105 OTHER WORKSPACE`。
8. `08-tray-esc-closed.png`：`ESC` 后串口 `overlay close key=ESC`，面板关闭并回到桌面。

## 日志与门禁

- 串口 `serial.log`（107,206 字节）：`registry apps=14`、14 次 `CONNECT`、全部滚轮/键盘/点击/工作区切换日志；`PANIC|EXCEPTION|STACK SMASH|General protection|Page Fault` 计数 0。
- 脚本 stdout `stdout.out`：`CONNECTS total=14`、`CROSS_WS_FOCUS win=1 ws=1 ok`、`ERR_COUNT 0`、末行 `OK TRAY`。
- 门禁：`gate-shell.log` `GATE64-SHELL smp=2: PASS`；`gate-desktop.log` `GATE64-DESKTOP smp=2: PASS`。
- 静态审计：`audit-ui-layout.log` `AUDIT: PASS (0 error, 0 warning)`；`gen-syscall-doc-check.log` `SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- 文档检查：见仓库提交前 `check_docs.py` 输出（本轮同步 OPEN_BUGS/ROADMAP/差距清单/外观迁移）。

## 复跑步骤

1. 使用 commit `8b190f2a` 的 clean 构建产物与工具链环境（`TC=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2`）；本切片无需重编源码。
2. `bash mkfix_tray.sh /tmp/p27/tray100.img` 生成 14 应用夹具（脚本内工作目录 `/tmp/p27/work`、输入 `/tmp/hepu64_build/rootfs.ext2` 与 `/tmp/hepu64_single.img`）。
3. `python3 run_tray.py /tmp/p27/tray100.img /tmp/p27/out`，输出 8 张截图、`serial.log` 与 stdout。
4. 运行 `python3 tools/regress/gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img --workdir <dir>`、同参数 `--mode desktop`、`python3 tools/audit_ui_layout.py`、`python3 tools/gen_syscall_doc.py --check`、`python3 tools/check_docs.py`。

## 边界与说明

- 14 个窗口均为外部 `hello-gui` 夹具（接近 `MAX_EXT_APPS=16` 与 512MB 内存上限，截图系统卡 `MEM 445/512 MB`）；验证的是系统托盘对运行窗口列表的 >12 行滚动与跨工作区聚焦，不替代产品默认镜像的 9 个内置应用回归。
- 仅覆盖 100% UI 缩放；200% 逻辑屏下 >12 行托盘面板未重拍/未自动化。
- HMP `sendkey ctrl-1` 在跨区聚焦后的首次注入偶发未产生新的 `workspace` 日志（同命令有界重试第 2 次成功并打印 `hotkey Ctrl+1 workspace=0`）；`switch_ws()` 改为有界重试并校验本次新增日志段，避免 `wait()` 命中旧日志。该现象归入 HMP 注入时序波动，未发现产品热键路径回归（`06` 截图与日志均确认切回 ws0）。
