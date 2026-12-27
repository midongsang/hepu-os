---
title: P1-4 Tasks 内核 CPU/MEM 采样与列表排序
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: kernel/arch/x86_64/user_process.c
---

# P1-4：Tasks 接入任务快照 ABI 2 与系统采样

> 范围：`OPEN-DESK-APPS-02` 的 P1 最后一片——内核任务快照补每进程用户态 CPU tick / RSS 内存 KB / 所在核；新增 `SYS_TASK_SAMPLE` 返回系统 CPU/MEM/RX/TX 原始累计采样；`tasks_gui` 显示 CPU/MEM 列、按 CPU 降序并保留 END TASK 保护/确认。
> 结论：**P1-4 数据与列表已实现并验证完成**，`make -C kernel/arch/x86_64`、全量 `make -C user`、`bash tools/make_single_img64.sh` 与 `gate64 shell/desktop --smp 2` 双 PASS。P2 的曲线、Devices 页、规格行、PID 输入结束未做，见 §6，不写成与 hpdesk 全量等价。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `kernel/include/hepu_task.h` | `HEPU_TASK_ABI` 1→2；`hepu_task_info_t` 末尾追加 `cpu_ticks`（1 tick=1ms 累计用户态）、`mem_kb`、`core`（-1=未运行），结构 64B；`mem_pages` 语义改为经用户页表统计的驻留物理页（RSS）。新增 `hepu_task_sample_t`（72B）：`abi/size/ncpu/proc_count/uptime_ms/busy_ticks/mem_total_bytes/mem_used_bytes/mem_free_bytes/net_rx_bytes/net_tx_bytes`，`HEPU_TASK_SAMPLE_ABI=1` |
| `kernel/include/syscall.h` | 新增 `SYS_TASK_SAMPLE=269`，`SYS_MAX` 269→270 |
| `kernel/arch/x86_64/user_process.c` | `cpu_ticks` 随 fork/signal reset 清零、fork 克隆；新增 `user_process_tick_account()`（定时器在确认中断帧 CPL=3 时对当前核用户进程 +1）；新增 `user_process_rss_pages_slot()`（走用户页表 PML4 低 3 项、只统计 P+U 页、2MB 大页×512、封顶 16GB，失败回退旧 `mem_pages`）；`user_process_task_snapshot` 输出 RSS 页/KB、`cpu_ticks`、`core`；新增 `user_process_task_sample()` 汇总活动进程 tick、`pit64_get_ticks()` uptime、`pmm64_get_stats()`、`net_hal_get_stats(0,...)`、`smp_get_cpu_count()` |
| `kernel/arch/x86_64/lib64.c` | IRQ0 PIT CPL=3 与 APIC/HPET vector 0x40/0x42 CPL=3 处调用 `user_process_tick_account()`；APIC 模式启动时已 `outb(0x21,0xFF)` 屏蔽 PIC，实际单路记账 |
| `kernel/arch/x86_64/syscall64_full.c`、`syscall_num_check.h` | `wrap_task_sample` 校验 `abi/size/ncpu>=1` 后拷贝 72B 采样到用户缓冲；分发表 `[SYS_TASK_SAMPLE]=wrap_task_sample`；号表检查补 269 |
| `user/apps/k2apps/tasks_gui.c` | 重写为 ABI 2 + `SYS_TASK_SAMPLE`：每进程 CPU% 用两次 `cpu_ticks` 差/单调墙钟差（单进程上限 100%），按 CPU 降序（同值 PID 升序）；系统摘要 `CPU x% MEM y% RX ..B/s TX ..B/s`（compact 隐藏）；宽窗列 PID/PPID/NAME/CPU/MEM/PAGES/CORE/STATE，compact 仅 PID/NAME/CPU/MEM/STATE；REFRESH 移到右下 END TASK 左侧（修复遮 CORE/STATE 表头）；1 秒自动刷新、R 刷新；日志 `[TASKS-GUI] sample #N cpu=.. mem=.. rx=.. tx=.. procs=.. top_pid=.. top_cpu=..`；保留 END TASK 确认/保护拒绝/自身拒绝 |
| `tools/gen_syscall_doc.py`、`docs/specs/SYSCALL_ABI.md` | 修复文档生成器只解析 `SYSCALL_*` 别名而漏掉直接 `[SYS_*]` 派发项的问题（原漏 45/226/236/261–269 等 27 项）；现在 154 项已注册（语义实现 113/外部 39/ENOSYS 2），已重新生成并含 269 `TASK_SAMPLE` |
| `tools/make_single_img64.sh` | 打包前若 `user/build/linux_m1/futex_stress.elf` 缺失则自动运行 `tools/build_m1_suite.sh`，修复 `make -C user clean` 后 M1 探针被清掉、`gate64 shell` 缺 `/bin/m1_futex_stress.elf` 的构建可复现性问题 |

## 2. 内核数据与口径

- **每进程 CPU**：定时器每核每 1ms 在 CPL=3 中断帧调用 `user_process_tick_account()`，给当前核正在用户态执行的用户进程 `cpu_ticks++`；内核态/睡眠/hlt 不计。`tasks_gui` 按 `Δcpu_ticks / Δwall_ms * 100` 计算并钳制单进程上限 100%。
- **每进程 MEM**：由 `mem_pages` 改为用户页表 RSS：扫描当前进程页表已映射且 Present+User 的物理页，2MB 大页按 512 页计；`mem_kb = pages*4`。修掉旧口径只记 mmap/brk/模块配额、ELF/栈/SHM 未记导致多数应用 MEM=0 的问题。实测 udesk64≈39 MB、tasks_gui≈9.8 MB、resident≈1 MB、spin≈1 MB。
- **系统采样**：`SYS_TASK_SAMPLE` 只返回累计原始值——`busy_ticks`（所有活动用户进程 `cpu_ticks` 之和）、`mem_total/used/free`（pmm 物理页口径）、`net_rx/tx_bytes`（0 号网卡累计，无设备=0）、`uptime_ms`、`ncpu`、`proc_count`；百分比/速率由 ring3 用两次采样差计算，内核不返回模拟值。`system CPU% = Δbusy_ticks / (Δuptime_ms * ncpu) * 100`，`MEM% = used/total`，RX/TX 为 `Δbytes / Δt`。
- **单路记账确认**：排查初期见到 udesk64 100% 且 2 核系统 CPU 100%，原因一是测试夹具的 `spin` 几乎全在 `SYS_SLEEP`（用户态 tick 很少→显示 0%，不是记账错）；二是 TCG 下桌面重绘瞬间占满单核且进程按 100% 截顶，系统平均 65% 时容量 130% 与可见进程和 101% 的差来自单进程 100% 截顶/采样窗，不是双计。APIC 模式屏蔽 PIC，PIT IRQ0 不投递；正确负载下实测系统 24%×2≈udesk 26%+spin 21%+tasks 1%，账目闭合。

## 3. Tasks UI

- **列与排序**：宽窗 `PID / PPID / NAME / CPU / MEM / PAGES / CORE / STATE`，表头下方摘要 `CPU x% MEM y% RX ..B/s TX ..B/s`；按 CPU 降序、同值按 PID 升序；系统守护进程显示 `SYSTEM`/`SYS`，受保护项 END TASK 拒绝。
- **紧凑布局**：`g_win_w < 620 || g_win_h < 300` 进入 compact：保留 `PID / NAME / CPU / MEM / STATE`，隐藏 PPID/PAGES/CORE 与摘要行；REFRESH/END TASK 按钮收窄在底部右侧且互不遮挡。
- **交互与刷新**：每秒自动刷新（`SYS_SLEEP 10` 累 100 tick），`R` 立即刷新；`S`/`W`/方向键选行，`K` 或 END TASK 进入 `END TASK? PID ...` 确认，Enter/确认按钮提交 `SYS_TASK_KILL`，Esc/CANCEL 取消；受保护（udesk64/fork_child）与自身拒绝并底栏提示；结束成功后清空选中、打印 `[TASKS-GUI] kill pid=.. rc=..`、立即刷新并重置 tick 基线避免 CPU% 跳变。

## 4. 验证与证据

- **构建**：`make -C kernel/arch/x86_64 -j4` rc=0（按最新头文件重编）；`make -C user clean && make -C user -j4` rc=0（`tasks_gui.c` 无 warning；全量仅 3 条既有 warning：`statprobe.c` `shex/scat` 未使用、`legacy/libtest.c` write 返回值）；`bash tools/make_single_img64.sh` rc=0（含 M1 探针自动重建，`/bin/m1_futex_stress.elf` 等 18 项在镜像内）。
- **门禁**：最终 `/tmp/hepu64_single.img` 上 `gate64.py --mode shell --smp 2`、`--mode desktop --smp 2` 均 PASS；`python3 tools/gen_syscall_doc.py --check` PASS（registered=154 semantic=113 external=39 enotsup=2）。
- **QEMU 1024×768 SMP2 交互（最终源码镜像）**：
  - **初始/空载**：最终镜像（OOBE 已完成夹具）Tasks READY `pid=104 abi=2 sys_ok=1 ncpu=2`，窗口 `720x420`；sample `#1 cpu=0 mem=9 rx=0 tx=0 procs=4` → `#2 cpu=18 mem=10 procs=4 top_pid=101 top_cpu=33` → `#3 cpu=6 mem=10 top_pid=101 top_cpu=10`（TCG 启动瞬间后回落）；截图 `01-tasks-initial.png` 显示列/摘要/真实 RSS（udesk64≈30 MB、tasks_gui≈9.8 MB、resident≈1 MB）。
  - **CPU 负载排序**：夹具 `/bin/spin.elf`（PID 103，1000 轮 `2,000,000` 次用户态循环 + `SYS_SLEEP 10`，从 Terminal `run /bin/spin.elf` 启动）运行中 Tasks sample `#4 procs=7 top_pid=101 top_cpu=26`；截图 `02-tasks-cpu-sorted-load.png` 显示 `udesk64 26%`、`spin 21%`、`tasks_gui 1%`、其余 0%，严格按 CPU 降序；摘要 `CPU 24%`（2 核容量 48%≈26+21+1）。早前 250k 循环/SYS_SLEEP20 夹具因几乎全在睡眠显示 0%，加大用户态 burst 后即正确计账。
  - **选中/确认/结束**：`S`×2 选中 spin（`03-tasks-spin-selected.png`，spin 24%、udesk64 73%）；`K` 弹确认 `END TASK? PID 103 spin`（`04-tasks-end-confirm.png`）；Enter 后串口 `[USER64] Kill requested for PID 0x67 (will terminate at next user IRQ)`、`[SYSCALL] task kill pid=103 rc=0`、`[TASKS-GUI] kill pid=103 rc=0`，随后 `sample #5 ... procs=6`、`#6 procs=6`；`05-tasks-after-kill.png` 进程表只剩 6 行、spin 消失、底栏 `END REQUESTED PID 103`。
  - **保护拒绝**：`S` 选 udesk64，`K` 不弹确认，底栏 `PROTECTED: DESKTOP / LAUNCHER CANNOT BE ENDED`（`06-tasks-protected.png`），进程表不变。
  - **紧凑布局**：注入 `/data/k2_uiscale=200` 夹具（逻辑屏 512×384），`/bin/tasks_gui.elf` CONNECT `size=488x258` 走 compact；`07-tasks-compact-200pct.png` 显示 `PID/NAME/CPU/MEM/STATE` 五列、隐藏摘要/PPID/PAGES/CORE，REFRESH/END TASK 完整不重叠。贴靠 506 宽走同一 `<620` 分支，本轮未单独截图。
- **稳定性**：`serial-spin-sort.txt`/`serial-kill.txt`/`serial-protected.txt`/`serial-compact.txt` 均 0 `PANIC/EXCEPTION/STACK SMASH`。
- **证据**：`docs/status/evidence-hpdesk-p1-4-2026-12-27/`（7 张截图 + 4 份交互串口 + 双门禁/内核与用户构建/镜像/M1 自动重建/gen_syscall_doc 检查日志 + README）；展示图 `docs/assets/desktop-p1-4-tasks-sort-2026-12-27.png`、`desktop-p1-4-tasks-end-confirm-2026-12-27.png`、`desktop-p1-4-tasks-after-kill-2026-12-27.png`、`desktop-p1-4-tasks-protected-2026-12-27.png`、`desktop-p1-4-tasks-compact-2026-12-27.png`。

## 5. 本轮定位并修复的问题

1. **改 `hepu_task.h` 后旧对象错读 ABI**：首次只重编 `tasks_gui`，`desk_shell` 仍按 ABI1（48B）读 64B 快照，窗口被 `window owner gone ... (pruned)` 误删；全量 `make -C user clean && make -C user -j4` 后恢复。提醒：改任务结构头文件后必须全量重编用户态并重建镜像。
2. **多数进程 MEM=0**：旧 `mem_pages` 只记 mmap/brk/模块配额，ELF/栈/SHM 未统计；改为用户页表 RSS 统计（含 2MB 大页）后 udesk64≈30–39MB、tasks_gui≈9.8MB、resident≈1MB，真实显示。
3. **CPU 记账口径排查**：`lib64.c` PIT IRQ0 与 APIC/HPET 两处都挂 CPL=3 记账，一度怀疑双计；核对 `apic64.c` APIC 模式 `outb(0x21,0xFF)` 屏蔽 PIC 及实测进程和≈系统容量后确认单路。spin 从 0%→21% 的差异来自夹具睡眠占比，不是记账缺陷。
4. **REFRESH 按钮遮 CORE/STATE 表头**：把宽窗 REFRESH 从表头右侧移到右下 END TASK 左侧，表头不再被遮；compact 同步收窄。
5. **SYSCALL_ABI 文档漏新 syscall**：`gen_syscall_doc.py` 只识别 `SYSCALL_*` 别名，直接 `[SYS_*]` 派发的 261–269 未生成（269 也不在文档）；修复解析器识别 `[SYS_xxx]=wrap_xxx` 并核查无 stub/missing（`--check` PASS），重新生成含 `269 TASK_SAMPLE`。
6. **clean 构建后 gate shell 失败**：`make -C user clean` 清掉 `user/build/linux_m1`，`make_single_img64.sh` 只在目录存在时复制 M1 探针，导致 `gate64 --mode shell` 报 `/bin/m1_futex_stress.elf` not found；脚本补缺失自动执行 `tools/build_m1_suite.sh`，验证镜像内 18 项 `m1_*` 探针齐全并双门禁复跑 PASS。

## 6. 边界与下一步

- 保留 P2（`OPEN-DESK-APPS-02` 继续开放）：Tasks 的 Processes/Devices 两标签、CPU/MEM/RX/TX 四条实时面积曲线（hpdesk `M_HIST 288`）、OS/内核/总内存/磁盘/uptime/线程数规格行、输入 PID 结束、Devices 页驱动状态；本轮只做每进程 CPU/MEM/核/状态列、系统摘要原始采样与 CPU 降序。
- 采样细节：CPU tick 粒度 1ms（QEMU/TCG 下采样抖动、瞬时 100% 截顶属正常）；`SYS_TASK_SAMPLE` 的 RX/TX 读取 0 号网卡累计字节，夹具 `-nic none` 下为 0 属真实值；MEM 的 `used = total - free` 为 pmm 物理内存口径，不等于进程 RSS 之和；RSS 扫描只在快照/1Hz 刷新时发生，后续 P2 若做曲线需注意大进程页表扫描成本。
- 紧凑布局已用 200% 缩放 488×258 验证 `<620/<300` compact 分支；贴靠 506 宽同属该分支，本轮未单独截图留证。
- 下一步（P2 主线）：先做 Tasks 四曲线与 Devices/规格行/PID 结束，再收 Files 多标签/树/快捷目录/递归搜索/拖拽/JPEG 缩略图与 JPEG 壁纸；`OPEN-DESK-APPS-02` 收口后转 `OPEN-DESK-SHELL-02` 与 `OPEN-DESK-WHEEL-01`。详见 [差距清单 §6.5](../planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)。