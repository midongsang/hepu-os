# P1-4 证据（2026-12-27）

对应状态文档：[HPDESK_P1_4_TASKS_SAMPLE_2026-12-27.md](../HPDESK_P1_4_TASKS_SAMPLE_2026-12-27.md)

基线镜像：最终源码重建的 `/tmp/hepu64_single.img`（含自动重建的 M1 探针）；交互/负载测试使用在 OOBE 已完成 rootfs 上注入 `/bin/spin.elf` 的 `/tmp/p1_4/test.img`，紧凑布局测试使用注入 `/data/k2_uiscale=200` 的 `/tmp/p1_4/scale.img`。三次运行均来自同一份最终内核与 ring3 构建。

## 截图（1024×768，QEMU SMP2 无网络 `-nic none`）

- `01-tasks-initial.png`：`test.img` 冷启解锁后打开 Tasks 的空载初始画面（`abi=2 ncpu=2 procs=4`，列 PID/PPID/NAME/CPU/MEM/PAGES/CORE/STATE，摘要 CPU/MEM/RX/TX；udesk64≈30 MB、tasks_gui≈9.8 MB、resident≈1 MB）。
- `02-tasks-cpu-sorted-load.png`：Terminal 运行 `/bin/spin.elf`（PID 103，1000 轮用户态 2,000,000 次循环 + `SYS_SLEEP 10`）时 Tasks 采样：`udesk64 26% / spin 21% / tasks_gui 1% / 其余 0%`，按 CPU 降序；系统摘要 `CPU 24%`（2 核容量 48%≈26+21+1）。
- `03-tasks-spin-selected.png`：`S`×2 选中 spin 行高亮（spin 24%、udesk64 73%）。
- `04-tasks-end-confirm.png`：`K` 弹 `END TASK? PID 103 spin` 二次确认。
- `05-tasks-after-kill.png`：确认后串口 `task kill pid=103 rc=0`、`procs 7→6`，Tasks 剩 6 行无 spin，底栏 `END REQUESTED PID 103`。
- `06-tasks-protected.png`：选中受保护 udesk64 后 `K` 被拒，底栏 `PROTECTED: DESKTOP / LAUNCHER CANNOT BE ENDED`，进程表不变。
- `07-tasks-compact-200pct.png`：`/data/k2_uiscale=200`（逻辑屏 512×384）下 Tasks `size=488x258` 进入 compact：列 PID/NAME/CPU/MEM/STATE、隐藏摘要/PPID/PAGES/CORE，REFRESH 与 END TASK 无重叠。

## 日志与脚本

- `serial-initial.txt`：`test.img` 解锁开 Tasks 初始采样（`#1 cpu=0 mem=9`、`#2 cpu=18 mem=10`、`#3 cpu=6 mem=10`）与 `READY abi=2 ncpu=2 procs=4`。
- `serial-spin-sort.txt`：负载排序夹具串口（`spin` 启动到 `SYS_SLEEP` 循环，`sample #4 ... top_pid=101 top_cpu=26`，无 PANIC/EXCEPTION/STACK SMASH）。
- `serial-kill.txt`：选中/确认/结束 spin 串口（`user_process_kill` 请求 PID 0x67、`[SYSCALL] task kill pid=103 rc=0`、`[TASKS-GUI] kill pid=103 rc=0`、`sample #5/#6 procs=6`）。
- `serial-protected.txt`：保护拒绝夹具串口（`PROTECTED: DESKTOP / LAUNCHER CANNOT BE ENDED`，无 kill 请求）。
- `serial-compact.txt`：200% UI 缩放紧凑布局串口（`ui_scale=200%`、`geometry 1024x768 logical=512x384`、Tasks `CONNECT ... size=488x258`、`READY`）。
- `gate-shell-smp2.log`：`gate64.py --mode shell --smp 2` PASS。
- `gate-desktop-smp2.log`：`gate64.py --mode desktop --smp 2` PASS。
- `build-kernel.log`：最终内核 `make -C kernel/arch/x86_64 -j4` rc=0。
- `build-user.log`：`make -C user clean && make -C user -j4` rc=0（`tasks_gui.c` 0 warning；仅 3 条既有 warning）。
- `build-m1.log`、`make-image.log`：删除 `user/build/linux_m1` 后 `make_single_img64.sh` 自动重建 M1 探针并打包成功（rootfs 内 18 项 `/bin/m1_*` 含 `m1_futex_stress.elf`）。
- `gen-syscall-doc-check.log`：`gen_syscall_doc.py --check` PASS（registered=154 semantic=113 external=39 enotsup=2）。

## 夹具

- `/tmp/p1_4/spin_test.c`：`1000` 轮循环，每轮 `2,000,000` 次 `volatile` 累加 + `syscall1(SYS_SLEEP, 10)`，启动打印 `[SPIN] start pid=...`、结束打印 `[SPIN] done`；编译为 `spin.elf` 注入 rootfs `/bin/spin.elf`。早先 200k 循环 + `SYS_SLEEP 20` 夹具在 TCG 下睡眠占比过高，不作为最终证据。
- `/tmp/p1_4/gui.py`：VM/QMP HMP 启动、串口、截图、键鼠驱动（解锁按 `ret`，`meta_l-m` 开 Tasks，`meta_l-t` 开 Terminal）；测试镜像分别由 `/tmp/hepu64_single.img` + debugfs 注入 `spin.elf` 或 `/data/k2_uiscale=200` 生成。
- 注：`test.img` 的 OOBE 已完成，直接用于交互；纯 `/tmp/hepu64_single.img` 首次启动先进入 OOBE，不作为 Tasks 截图来源。贴靠 506 宽与 488 宽同属 `g_win_w < 620` 紧凑分支，本轮未单独截图。