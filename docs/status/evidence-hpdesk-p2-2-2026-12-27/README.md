# P2-2 证据（2026-12-27）

对应状态文档：[HPDESK_P2_2_WINDOW_MANAGER_ADVANCED_2026-12-27.md](../HPDESK_P2_2_WINDOW_MANAGER_ADVANCED_2026-12-27.md)

基线镜像：最终 `make -C user clean && make -C user -j4`、`make -C kernel/arch/x86_64 -j4` 后由 `tools/make_single_img64.sh` 重建的 `/tmp/hepu64_single.img`（268,435,456 B，sha256 见 `image-sha256.txt`；`hepu-kernel64.bin` 1,065,016 B；rootfs ext2 234,881,024 B）。交互夹具 `/tmp/p2_2/test.img`（100% 默认）、`scale.img`（200% + 16 外部 Demo App）、`multi.img`（`winmulti.elf` 32 窗口夹具）由最终 rootfs 经 `prep2.sh` / `prepmulti.sh` 派生（skip_oobe=1、`/data/work` 夹具、删除旧 `/hs-quick.txt`；scale 追加 `/data/k2_uiscale=200` 与外部注册项）。QEMU 1024×768 SMP2，`-usb -device usb-tablet` 绝对指针。

## 截图（QEMU 1024×768 SMP2）

- `01-desktop-ws9.png`：解锁后桌面；顶栏 9 个工作区点、右上系统卡 `WS 1..9`、底部 9 个指示且当前 ws0。
- `02-floating-files.png`：默认 `FLOATING` 布局下 Files 初始 720×460 浮窗。
- `03-ws2-terminal.png`：`Ctrl+2` 切到 ws2 空区后 `F12` 打开 Terminal（仅 ws2 有窗口）。
- `04-ws9-editor.png`：`Ctrl+9` 切到 ws8 空区后 `Ctrl+E` 打开 Editor（ws9 独立窗口）。
- `05-sidebar-ws5.png`：左侧把手打开 Apps 侧栏，点右上系统卡 `WS 5` 切到 ws5 空区。
- `06-rules-floating.png`：Files + Terminal + Settings 三浮窗；启动日志 `window rules=3 defaults: TERMINAL=tile FILES=tile SETTINGS=floating`。
- `07-rules-columns-settings-float.png`：`COLUMNS` 布局只排 Files/Terminal 两列，Settings 依 `floating=1` 规则保持 800×540@(162,56) 浮在上层。
- `08-rules-tile-settings-float.png`：`TILE` 布局只排 Files/Terminal，Settings 仍以浮动规则不参与排布。
- `09-tab.png`：`TAB` 全窗标签页（Files/Terminal/Tasks 三标签，Tasks 激活）；点击第 2 标签切到 Terminal。
- `10-single.png`：`SINGLE` 布局仅显示焦点 Tasks 全窗。
- `11-bsp.png`：`BSP` 三窗：Files 左半 + Terminal 右上 + Tasks 右下。
- `12-columns-focus3.png`：`COLUMNS` 三列 614×548，进入时自动滚到右端显示焦点 Tasks 列。
- `13-columns-f10-a.png`：`COLUMNS` 首次 `F10` 后焦点列循环，横向滚动位置更新。
- `14-columns-f10-b.png`：`COLUMNS` 第二次 `F10` 后焦点回左列（串口 `hotkey F10 columns focus win=1 col=1/3 scroll=8`）。
- `15-columns-wheel.png`：`COLUMNS` 下顶栏滚轮两次，横向 scroll `212/850 → 424/850`，显示 Terminal+Tasks 列。
- `16-tile.png`：`TILE` 三窗：Files 主窗 + Terminal/Tasks 右侧堆叠。
- `17-showdesktop.png`：`FLOATING` 下 `Win+D` 隐藏三窗（纯桌面）。
- `18-restored.png`：再次 `Win+D` 恢复三窗原几何与焦点。
- `19-32windows.png`：32 窗口上限实测：`winmulti` 32 个窗口全部 CONNECT，第 33 个被拒 `reject CONNECT ... reason=window-table-full max=32 n=32`；底部 32 个任务条 chip 在 1024 宽下被压窄（见边界）。
- `20-sidebar-wheel200.png`：200% 侧栏滚轮 down 两次 `scroll=1→2`，从首行滚到 Editor/About/System Tools + Demo App 01..06。
- `21-launcher-wheel200.png`：200% 启动器连续 down 三次 `scroll=1,2,3`，显示 Demo App 04..11 且选中/视口同步。
- `22-settings-wheel200.png`：200% Settings compact 滚轮 `scroll=36/296 → 72/296`，内容滚动。
- `23-files-compact-wheel200.png`：200% Files 列表滚轮 `top=1→2`（列表滚动，compact 无树）。
- `24-files-tree-wheel.png`：100% Files `/data/work` 树滚轮 `scroll=1/2 → 2/2`。
- `25-terminal-wheel.png`：100% Terminal 两次 `help` 填满回滚后滚轮上滚 `scroll=3/63 → 6/63`。
- `26-tasks-wheel.png`：100% Tasks Processes 滚轮路由通（夹具 7 进程未超行数，夹紧 `scroll=0`）。
- `27-viewer-wheel.png`：100% Files 查看器 `small.png` 打开后滚轮 `viewer delta=-1 scroll=3 → 6`。
- `28-close-ctrl-w.png`：`F11` Files + `F12` Terminal 后 `Ctrl+W` 关闭焦点 Terminal，再按 `Ctrl+W` 关闭 Files（两次 `hotkey Ctrl+W close` 与 `EXIT` 日志）。

## 串口与构建/门禁/文档日志

- `serial-ws.txt`：9 工作区全流程（Ctrl+2/9、F12 Terminal、Ctrl+E Editor、Ctrl+Tab/Ctrl+Shift+Tab 往返、顶栏点 slot3、底部胶囊 slot1、侧栏、右上 WS slot4）；0 `PANIC/EXCEPTION/STACK SMASH`。
- `serial-rules.txt`：窗口规则全流程（`window rules=3`、Files/Terminal/Settings 规则匹配、Settings 在 COLUMNS/TILE 保持浮动）；0 异常。
- `serial-layouts.txt`：六布局 / F9 / F10 / 顶栏滚轮 / 右键菜单循环 / Win+D 隐藏恢复；0 异常。
- `serial-multi32.txt`：32 窗口夹具（32 个 CONNECT 成功、33rd 被拒、无 owner gone 误剪）；0 异常。
- `serial-wheel-sidebar200.txt`：200% 侧栏滚轮 `scroll=1,2 changed=1`；0 异常。
- `serial-wheel-compact200.txt`：200% 启动器滚轮 `scroll=1,2`、Settings compact `36/296→72/296`、Files 列表 `top=1..4`；0 异常。
- `serial-wheel-wide.txt`：100% Files 树/列表、Terminal 回滚、Tasks 路由；0 异常。
- `serial-wheel-launcher200.txt`：200% 启动器滚轮 down 1/2/3 + 上滚回 2；0 异常。
- `serial-wheel-viewer.txt`：100% Files 查看器打开与滚轮 `scroll=3→6`；0 异常。
- `serial-close-ctrlw.txt`：`Ctrl+W` 关闭焦点 Terminal → Files，含两应用 `EXIT` 日志；0 异常。
- `build-user-clean.log`：`make -C user clean && make -C user -j4` rc=0，0 error、3 条既有 warning（`statprobe.c` shex/scat、`legacy/libtest.c` write 返回值）。
- `build-kernel-final.log`：`make -C kernel/arch/x86_64 -j4` rc=0，0 error、0 warning。
- `make-image-final.log`：`tools/make_single_img64.sh` rc=0。
- `prep.log`：最终 rootfs 派生夹具完成 `PREP2_OK`。
- `gate-shell-smp2.log`：`gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-SHELL smp=2: PASS`。
- `gate-desktop-smp2.log`：`gate64.py --mode desktop --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-DESKTOP smp=2: PASS`。
- `gen-syscall-doc-check.log`：`python3 tools/gen_syscall_doc.py --check` PASS（`registered=154 semantic=113 external=39 enotsup=2`）。
- `check-docs.log`：`python3 tools/check_docs.py` → `warns=0 errors=0`。
- `image-sha256.txt`：内核 bin/elf、最终镜像、rootfs、关键用户 ELF sha256。

## 夹具与脚本（/tmp/p2_2，未入库）

- `driver.py`：QEMU 串口/HMP/QMP/截图辅助（`VM2`，`hcmd/key/shot/waitlog`，`qmp.click/rclick/drag/to_abs`）。
- `prep2.sh`、`prepmulti.sh`：从最终 rootfs 派生 `test.img`/`scale.img` 与 `multi.img`（`winmulti.elf` 32 窗口夹具源码 `winmulti.c`，仅测试用）。
- `ws.py`、`rules.py`、`layouts3.py`、`multi32.py`、`wheel2.py`、`wheel3.py`、`wheel4.py`、`wheel5.py`、`wheelview.py`、`closew.py`：对应各串口/截图测试脚本。