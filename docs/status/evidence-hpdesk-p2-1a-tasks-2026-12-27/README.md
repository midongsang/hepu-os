# P2-1a 证据（2026-12-27）

对应状态文档：[HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md](../HPDESK_P2_1A_TASKS_DETAIL_2026-12-27.md)

基线镜像：最终源码重建的 `/tmp/hepu64_single.img`（内核 `hepu-kernel64.bin` 1,064,632 B，sha256 `eb2a50de0bae365c9dff3ec4e2f760b0eecfea88f302457efc43ec16c14033f4`）。交互测试使用在已跳过 OOBE 的 rootfs 上注入长负载 `/bin/spin.elf` 的 `/tmp/p2_1a/test.img`（无 `/data/k2_uiscale`，100%）；紧凑布局使用同一 rootfs 追加 `/data/k2_uiscale=200` 的 `/tmp/p2_1a/scale.img`；网络流量曲线使用 `/tmp/p2_1a/test.img` + `-nic user,model=e1000` 并在 Terminal 运行 `weatherd`。

## 截图（QEMU 1024×768 SMP2）

- `01-tasks-initial.png`：Tasks 初始宽窗（720×540）；顶部 Processes/Devices 双标签、规格行 `Hepu OS v0.69.3 | Kernel 64-bit SMP | 2 cores | 1023 MB | DSK 14%` + `UP Ns`、CPU/MEM/RX/TX 四条面积曲线、`THREADS 0 ACTIVE 4 PROCS 4`、8 列表格、底部 `END PID / REFRESH / END TASK`。
- `02-tasks-load-curves.png`：Terminal 启动 `spin`（PID 103）后 Tasks 采样；CPU 77%、MEM 12%、RX/TX 0B/s（无网络夹具），CPU 曲线明显波形；`spin 24%`、按 CPU 降序，`PROCS 7`。
- `03-tasks-devices.png`：Devices 标签页；摘要 `DRIVERS 8 ACTIVE 8 PCI 5 USB 0 STORAGE ATA/IDE PROC 7`，8 个驱动 `IDE/RTC/PIT/PS/2 Keyboard/PS/2 Mouse/PCI/AHCI/USB` 均为 ACTIVE。
- `04-tasks-row-selected.png`：`S` 键两行选中 spin 高亮。
- `05-tasks-end-confirm.png`：选中行 `K` 后弹 `END TASK? PID 103 spin` 二次确认框。
- `06-tasks-protected.png`：选中 udesk64 后 `K` 被拒，底栏完整显示 `PROTECTED TASK (DESKTOP/LAUNCHER)`，无 kill 请求。
- `07-tasks-pid-prompt.png`：按 `P` / END PID 后底栏进入 `END PID: 103_` 数字输入。
- `08-tasks-pid-confirm.png`：输入 103 后 Enter 弹 `END PID? PID 103 spin` 二次确认。
- `09-tasks-after-kill.png`：确认后串口 `[SYSCALL] task kill pid=103 rc=0`、`[TASKS-GUI] kill pid=103 rc=0`；`PROCS 6`、表格无 spin 行、底栏 `END REQUESTED PID 103`。
- `10-tasks-net-curves.png`：网络流量实测（e1000 + `-nic user`，Terminal 运行 `weatherd` 拉取 HTTP 正文）；Tasks 同步显示 `RX 2K/s`、`TX 374B/s`，RX（蓝）与 TX（琥珀）曲线出现真实尖峰；对应串口 `sample #5 ... rx=2801 tx=374`。
- `30-compact-processes.png`：`/data/k2_uiscale=200`（逻辑 1024×768→512×384）Tasks `488×258` compact；保留双标签、`PID/NAME/CPU/MEM/STATE` 五列表格与三按钮，无重叠。
- `31-compact-devices.png`：200% compact Devices 页；摘要 + `DRIVER/CATEGORY/STATE` 8 行均可见。
- `32-compact-pid-input.png`：200% compact 下 `P` 输入 PID：底栏 `PID 999_ ENTER=END ESC` 完整可读。
- `33-compact-no-such-pid.png`：200% compact 提交 999：底栏 `NO SUCH PID 999` 完整可读。

## 串口与构建/门禁日志

- `serial-final-wide.txt`：100% 宽窗最终运行（解锁→Win+M Tasks→Win+T Terminal `spin`→Alt+Tab 回 Tasks→Devices/Processes→行选中→K 确认/Esc→udesk64 保护拒绝→P 输入 103→确认→kill→procs 7→6）。
- `serial-compact.txt`：200% compact 最终运行（`logical=512x384 scale=200%`、Tasks `488x258`、切页、P 输入 999、`reject no-pid pid=999`）。
- `serial-net.txt`：网络流量最终运行（`-nic user,model=e1000`，`weatherd` 拉到 4009 body 字节，`sample #5 cpu=99 mem=12 rx=2801 tx=374 procs=6`）。
- `gate-shell-smp2.log`：`gate64.py --mode shell --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-SHELL smp=2: PASS`（串口 0 PANIC/EXCEPTION/STACK SMASH）。
- `gate-desktop-smp2.log`：`gate64.py --mode desktop --smp 2 --img /tmp/hepu64_single.img ...` → `GATE64-DESKTOP smp=2: PASS`（串口 0 PANIC/EXCEPTION/STACK SMASH）。
- `build-kernel.log`：内核 Makefile 加 `-MMD -MP` 后 clean 全量构建 rc=0（188 C 对象，`hepu-kernel64.bin` 1,064,632 B）。
- `build-kernel-incremental.log`：`touch kernel/include/hepu_task.h` 后增量 `make -C kernel/arch/x86_64 -j4` rc=0，日志显示 `[CC] user_process.c` 与 `[CC] syscall64_full.c` 均被头依赖触发重编（修复前只重编前者导致栈 canary 损坏）。
- `build-user.log`：`make -C user clean && make -C user -j4` rc=0（含 `-MMD -MP` 头依赖；仅 3 条既有 warning：`statprobe.c` 的 `shex/scat` 未使用与 `legacy/libtest.c` write 返回值）。
- `build-user-incremental.log`：`touch kernel/include/hepu_task.h` 后 `make -C user -j4` rc=0，`shell.elf` 与 `tasks_gui.elf` 重新链接。
- `make-image.log`：`tools/make_single_img64.sh` rc=0，产出 `/tmp/hepu64_single.img` 与新 rootfs（含 clean user 后自动重建的 M1 探针）。
- `gen-syscall-doc-check.log`：`python3 tools/gen_syscall_doc.py --check` → `SYSCALL_ABI: PASS registered=154 semantic=113 external=39 enotsup=2`。
- `check-docs.log`：`python3 tools/check_docs.py` → `warns=0 errors=0`。

## 夹具与脚本

- `/tmp/p2_1a/spin_long.c`：长负载夹具（20000 轮 × 200000 次用户态循环 + `SYS_SLEEP 10`），编译为 `/tmp/p2_1a/spin_long.elf` 并注入 rootfs `/bin/spin.elf`；Terminal 中裸命令 `spin` 启动（ush 自动补 `/bin/` 与 `.elf`）。
- `/tmp/p2_1a/prep_imgs.sh`：由最终 `/tmp/hepu64_build/rootfs.ext2` 派生 `rootfs_test.ext2`（skip_oobe=1 + spin）与 `rootfs_scale.ext2`（+ `/data/k2_uiscale=200`），再复制 `/tmp/hepu64_single.img` 并用 `dd bs=512 seek=13000 conv=notrunc` 写入 rootfs 生成 `test.img`/`scale.img`。
- `/tmp/p2_1a/gui.py`、`gui_net.py`：QEMU HMP/串口/截图驱动；`gui_net.py` 仅将 `-nic none` 换成 `-nic user,model=e1000`。
- `/tmp/p2_1a/final_wide.py`、`step4_compact.py`、`net_probe4.py`：宽窗交互、200% compact、网络流量曲线的可复现脚本。