---
title: P2-1a Tasks P2 详情（双标签/四曲线/规格行/Devices/PID 结束）
status: active
sys_version: 0.69.1
updated: 2026-12-27
owner: desktop
source_of_truth: user/apps/k2apps/tasks_gui.c
---

# P2-1a：Tasks P2 详情补齐（`OPEN-DESK-APPS-02`）

> 范围：把 ring3 `tasks_gui` 对照 hpdesk `hs_apps.c` 4067–4800 的 P2 基线补齐：Processes/Devices 双标签、CPU/MEM/RX/TX 四条实时面积曲线（M_HIST 288）、OS/内核/核数/内存/磁盘/uptime/线程数规格行、输入 PID 结束任务、Devices 驱动状态页；同步补齐 `SYS_TASK_SAMPLE` ABI 2 的线程统计并修复系统 RX/TX 采样一直为 0 的根因。
> 结论：**P2-1a 已实现、构建、双门禁与 QEMU 宽窗/200% 紧凑/联网流量验证完成**；P2-1b（Files 多标签/树/快捷目录/递归搜索/拖拽/JPEG 缩略图与 JPEG 壁纸）随后已完成并留证，见 [P2-1b 状态](HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)；`OPEN-DESK-APPS-02` 已收口。

## 1. 改动文件

| 文件 | 改动 |
|---|---|
| `kernel/include/hepu_task.h` | `HEPU_TASK_SAMPLE_ABI` 1→2；`hepu_task_sample_t` 末尾追加 `uint32_t threads_total; uint32_t threads_active;`，结构 72→80 B；更新 ABI 注释（72→80，对齐后 `sizeof=80`）。 |
| `kernel/arch/x86_64/user_process.c` | `user_process_task_sample()` 填 `threads_total/threads_active`（`uthread_get_stats(&tt,&ta,0,0)`，与 hpdesk THREADS 行同口径）；**修复 RX/TX 恒 0**：改用协议栈实际累计字节 `net64_get_bytes(&rx,&tx)`，不再读取只统计 HAL 路径的 `net_hal_get_stats()`。 |
| `kernel/arch/x86_64/syscall64_full.c` | `wrap_net_stats`（`SYS_NET_STATS`）同源修复：改用 `net64_get_bytes(&rx,&tx)`，修复 `net` 命令与旧调用方 tx/rx 恒 0；ABI/用户指针校验与返回语义不变。 |
| `kernel/arch/x86_64/Makefile` | 新增 `-MMD -MP` 与 `-include $(C_OBJECTS:.o=.d)` 跟踪内核头依赖；`PROJECT_ROOT` 改为解析期 `:=` 固化（避免 `.d` 改变 `MAKEFILE_LIST` 导致 `-I` 路径漂移）。修复改 `hepu_task.h` 后增量构建不重编 `syscall64_full.o` 触发内核栈 canary 损坏的根因。 |
| `user/Makefile` | 新增 `-MMD -MP` 与 `-include $(wildcard $(BUILD_DIR)/*.d)` 跟踪用户态头依赖（`clean` 后首轮 `.d` 为空安全）；K2 GUI 规则显式补 `hepu_task.h` 依赖。 |
| `user/apps/k2apps/tasks_gui.c` | 全量重写（1391 行）：Processes/Devices 双标签；规格行 + 四面积曲线 + THREADS/ACTIVE/PROCS；8 列表格、滚动条/键盘选行；Devices 摘要 + 驱动表；END PID 数字输入与二次确认；宽窗/compact 原生重排；完整串口诊断日志。 |

## 2. 采样 ABI 与口径

- **ABI**：`HEPU_TASK_SAMPLE_ABI=2`，`sizeof(hepu_task_sample_t)=80`；字段顺序 `abi,size,ncpu,proc_count,uptime_ms,busy_ticks,mem_total_bytes,mem_used_bytes,mem_free_bytes,net_rx_bytes,net_tx_bytes,threads_total,threads_active`。`wrap_task_sample` 先校验 `abi/size/ncpu>=1` 再拷贝完整 80 B 到用户缓冲。
- **线程数**：`threads_total` 取 `g_ut_total_created`（累计 clone 创建的线程数），`threads_active` 取 `g_ut[]` 当前 `used` 槽数（包含主线程槽），与 hpdesk `uthread_get_stats` 同一口径；当前无 clone 线程的桌面夹具实测 `THREADS 0 ACTIVE 4..7`，不是伪造值。
- **RX/TX 修正**：`net64` 协议栈收发直接走 `eth64_send/eth64_recv` 并累计到 `eth_devices[0].tx_bytes/rx_bytes`，旧 `net_hal_get_stats(0,...)` 只在网络 HAL 层计数，导致 `SYS_TASK_SAMPLE` 与 `SYS_NET_STATS` 在有网卡、有 DHCP/HTTP 流量时也恒为 0。改用 `net64_get_bytes(&rx,&tx)`（内部 `eth64_get_bytes`）后：`-nic none` 为 0 属真实值；`-nic user,model=e1000` 下 Terminal 运行 `weatherd` 拉取 HTTP 正文时，Tasks 实测 `RX 2K/s`（2801 B/s）、`TX 374B/s`，蓝/琥珀曲线出现对应尖峰。
- **CPU/MEM/曲线**：沿用 P1-4 的 `busy_ticks/uptime_ms` 与 pmm 内存差；Tasks 每 200ms tick 检查并在 `dt_ms>=200` 时 push 历史，`M_HIST=288`；首次采样以当前值预填整条历史；CPU/MEM 固定 0–100，RX/TX 固定 0–65536（原始 B/s）。每条曲线 2px 步进面积填充 + 1px 顶线 + 25/50/75% 网格。

## 3. Tasks UI

- **双标签**：顶部 `Processes` / `Devices`（中文界面为“进程/设备”），支持鼠标点击、左右方向键、数字 `1/2` 切换；切换 Devices 时调用 `SYS_SYSTOOLS(267) HEPU_SYS_CMD_DEV_SNAPSHOT` 并打日志 `[TASKS-GUI] tab=devices|processes`。
- **宽窗 Processes**（默认 720×540，可 resize，compact 判定 `g_win_w<620 || g_win_h<380`）：
  - 规格行 `Hepu OS v0.69.3 | Kernel 64-bit SMP | N cores | 1023 MB | DSK 14%`，右侧 `UP Ns`（来自 `kernel/include/version.h`、`SYS_TASK_SAMPLE` 与 `SYS_SYSTOOLS` 磁盘快照）。
  - 四条曲线区：CPU(绿 0x52C41A)、MEM(紫 0x9C6ADE)、RX(蓝 0x4A9EEC)、TX(琥珀 0xE0A44E)。
  - 计数行 `THREADS n ACTIVE n PROCS n`。
  - 8 列表格 `PID/PPID/NAME/CPU/MEM/PAGES/CORE/STATE`，选中行高亮；Up/Down 或 `W/S`、PgUp/PgDn、Home/End 选行，滚动条与自动保持选中可见；CPU 降序、同值 PID 升序。
  - 底栏按钮 `END PID / REFRESH / END TASK`；`R` 刷新任务与设备，`Esc` 取消确认/退出。
- **结束任务**：
  - 行选中后 `K` 或 END TASK：校验 PROTECTED/自身/STOPPING 后弹 `END TASK? PID x name`（420×176）二次确认；Enter/END TASK 提交，Esc/CANCEL 取消。
  - `P` 或 END PID：底栏进入数字输入（最多 5 位，Backspace 删除，Enter 提交，Esc 取消），查快照成功且通过保护检查后弹 `END PID? PID x name`，确认后调用 `SYS_TASK_KILL`；未知 PID 显示 `NO SUCH USER PROCESS: PID x`（宽窗）/`NO SUCH PID x`（compact）。
  - 拒绝路径均写串口：`reject protected/self/stopping/no-pid ...`；成功后清选中、重置进程基线并立即刷新，底栏 `END REQUESTED PID x`。
- **Devices 页**：摘要 `DRIVERS n ACTIVE n PCI n USB n STORAGE ATA/IDE|USB|N/A PROC n`；表格 `DRIVER / CATEGORY / STATE` 来自 `g_dev.drivers[]`，ACTIVE 绿、ERROR 红；支持 Up/Down/PgUp/PgDn/Home/End 滚动与滚动条。当前夹具 8 个驱动：IDE/RTC/PIT/PS/2 Keyboard/PS/2 Mouse/PCI/AHCI/USB，PCI 5、USB 0、storage ATA/IDE。
- **compact 200%**（逻辑 512×384，窗口 488×258）：隐藏规格行/曲线/PPID/PAGES/CORE，保留双标签、5 列表格 `PID/NAME/CPU/MEM/STATE` 与三按钮；底栏提示缩短为 `PROTECTED TASK`、`NO SUCH PID x`、`PID x_ ENTER=END ESC`，实测无重叠/截断。

## 4. 验证与证据

- **构建**：`make -C kernel/arch/x86_64 clean && make -C kernel/arch/x86_64 -j4` rc=0（188 C 对象，`hepu-kernel64.bin` 1,064,632 B，< 1,441,792 B 上限）；`make -C user clean && make -C user -j4` rc=0（仅 3 条既有 warning）；`tools/make_single_img64.sh` rc=0。改 `hepu_task.h` 后分别执行增量 `make -C kernel/arch/x86_64 -j4` 与 `make -C user -j4` 均 rc=0：内核日志确认 `[CC] user_process.c`、`[CC] syscall64_full.c` 均重编，用户态确认 `shell.elf`/`tasks_gui.elf` 重新链接。
- **门禁**：最终 `/tmp/hepu64_single.img` 上 `gate64.py --mode shell --smp 2 --img ... --workdir ...` 与 `--mode desktop --smp 2` 均 PASS；两份门禁日志 0 `PANIC/EXCEPTION/STACK SMASH`；`python3 tools/gen_syscall_doc.py --check` PASS（registered=154 semantic=113 external=39 enotsup=2）。
- **QEMU 1024×768 SMP2 宽窗（`test.img` = skip_oobe + 长负载 `/bin/spin.elf`，无网络）**：
  - 启动 Tasks `READY pid=104 procs=4 sys_ok=1 ncpu=2`，初始截图 01 显示规格行、四曲线、`THREADS 0 ACTIVE 4 PROCS 4` 与 8 列表格；`[TASKS-GUI] disk rc=0 ok=1 pct=14 total_blocks=57344 block_size=4096`。
  - Terminal 裸命令 `spin` 启动 ELF PID 103；Alt+Tab 回 Tasks 后 `PROCS 7`，`spin 24%` 与 `udesk64 100%` 按 CPU 降序，CPU 曲线出现负载波形（截图 02）。
  - 切 Devices：`[TASKS-GUI] devices rc=0 ok=1 pci=5 drv=8/8 ret=8 usb=0 ... storage=0`，截图 03 显示 8 驱动 ACTIVE。
  - `S,S` 选中 spin → `K` 产生 `confirm end pid=103 name=spin mode=row`（截图 05）→ Esc 取消；Home 选 udesk64 → `K` 产生 `reject protected pid=101 name=udesk64`，底栏完整显示 `PROTECTED TASK (DESKTOP/LAUNCHER)`（截图 06）。
  - `P` 输入 103：`pid-input start/pid=103/found idx=1` → `confirm end pid=103 name=spin mode=pid`（截图 07/08）→ Enter 后 `[SYSCALL] task kill pid=103 rc=0`、`[TASKS-GUI] kill pid=103 rc=0`；`PROCS 6`、spin 行消失、底栏 `END REQUESTED PID 103`（截图 09）。
  - 网络流量：`gui_net.py` 使用 `-nic user,model=e1000`，Terminal 运行 `weatherd`，`HTTP64 GET ... Received 4473 bytes` 当秒采样 `sample #5 ... rx=2801 tx=374 procs=6`；切换回 Tasks 截图 10 显示 `RX 2K/s`、`TX 374B/s` 与两条曲线尖峰（该轮 `serial-net.txt` 无 PANIC/EXCEPTION/STACK SMASH）。
- **QEMU 200% compact（`scale.img` 注入 `/data/k2_uiscale=200`，逻辑 512×384）**：`[UDESK] fb_desc ... logical=512x384 scale=200%`，Tasks `size=488x258`；截图 30/31/32/33 分别验证 Processes 五列表格 + 三按钮、Devices 摘要 + 8 行、`PID 999_ ENTER=END ESC` 输入提示、`NO SUCH PID 999` 提示完整可读；串口 `tab=devices→processes`、`pid-input pid=999`、`found idx=-1`、`reject no-pid pid=999`。
- **证据**：`docs/status/evidence-hpdesk-p2-1a-tasks-2026-12-27/`（14 张截图 + 3 份交互串口 + 构建/增量依赖/双门禁/镜像/文档检查日志 + README）；展示图 `docs/assets/desktop-p2-1a-tasks-curves-2026-12-27.png`、`desktop-p2-1a-tasks-devices-2026-12-27.png`、`desktop-p2-1a-tasks-pid-confirm-2026-12-27.png`、`desktop-p2-1a-tasks-compact-2026-12-27.png`、`desktop-p2-1a-tasks-net-curves-2026-12-27.png`。

## 5. 本轮定位并修复的问题

1. **改 `hepu_task.h` 后增量构建栈 canary 损坏**：内核 Makefile 不跟踪头依赖，首次只重编 `user_process.o`，`syscall64_full.o` 仍按旧 72 B 布局调用 80 B 的 `user_process_task_sample()`，写越界覆盖内核栈 canary，串口 `!!! STACK SMASHING DETECTED !!!`、Tasks 黑屏。临时 clean 全量重建恢复；根因修复为内核 Makefile `-MMD -MP` + include `.d`，并把 `PROJECT_ROOT` 改成解析期 `:=`（否则 `.d` 加入 `MAKEFILE_LIST` 会让路径漂移、`-I` 丢失）。实测 touch 头文件后两个对象均重编，用户态也补 `-MMD -MP` 与 K2 GUI 规则显式 `hepu_task.h` 依赖。
2. **Tasks RX/TX 恒为 0**：`user_process_task_sample` 与 `SYS_NET_STATS` 读取 `net_hal_get_stats`，但实际协议栈收发走 `eth64_send/eth64_recv`，统计在 `eth_devices[0]`，HAL 计数器不增长。改用 `net64_get_bytes(&rx,&tx)` 后，在线 HTTP 拉取时 Tasks 实测 RX 2801 B/s / TX 374 B/s，曲线出现尖峰；无网络夹具仍如实显示 0。
3. **compact 提示截断**：新增 END PID 按钮后底栏变窄，宽窗保护长句与 compact PID 提示会截断；宽窗改 `PROTECTED TASK (DESKTOP/LAUNCHER)`、compact 改 `PROTECTED TASK` / `NO SUCH PID x` / `PID x_ ENTER=END ESC`，最终 200% 截图复看无截断。
4. **Terminal 启动负载路径**：`ush` 会自动补 `/bin/` 与 `.elf`，输入 `/bin/spin.elf` 会变成 `/bin/bin/spin.elf.elf`；夹具改用裸命令 `spin`，不是产品缺陷，记录避免复测踩坑。

## 6. 边界与下一步

- **未实测/边界（不写成已完成）**：
  - 鼠标点击 Tasks 标签/按钮/进程行的交互仅按既有 `hui_hit` 坐标代码路径实现，本轮 QEMU 自动化未用 HMP 鼠标完成端到端点击实测（HMP 相对鼠标在该桌面不易稳定定位）；键盘路径与全部按钮同用一套动作函数。
  - Devices 当前夹具 8 个驱动未超过可见行数，滚轮/滚动条滚动能力只做了代码层支持，未制造 >可见行数的驱动夹具实测；该页也继承 `OPEN-DESK-WHEEL-01` 无滚轮 ABI 的边界（用方向键/PgUp/PgDn/滚动条点击）。
  - 200% compact 下 PROTECTED 提示未单独截图（同一代码路径的宽窗保护与 compact 其他三条提示已截图）；compact 未测拖拽/贴靠到 506 宽的同分支窗口（应为同一 `<620` 分支）。
  - RX/TX 65536 B/s 上限与曲线尖峰衰减按常量设计，只验证了 2801/374 B/s 量级；网络夹具只在 `-nic user,model=e1000` 下验证，RTL8139 路径未单独跑（`eth64_get_bytes` 为统一计数点，源码同一路径）。
  - `THREADS` 沿用 hpdesk `uthread_get_stats` 口径：无 clone 线程时 `total=0`、`active` 包含主线程槽（`0/4..7`），不是漏统计任务本体；若未来要求“线程总数=进程+clone 线程”需另改 ABI 口径并同步 hpdesk 对照。
- **下一步（P2-1b）**：Files 多标签、树形侧栏、快捷目录钉选、递归搜索、拖拽移动、JPEG 缩略图；JPEG 壁纸解码（hpdesk `jpeg64.h`），随后再按差距清单推进 `OPEN-DESK-SHELL-02`/`OPEN-DESK-WHEEL-01` 等 P2/P3 项。`OPEN-DESK-APPS-02` 在 P2-1b 完成前保持开放。（P2-1b 随后已完成，见 [P2-1b 状态](HPDESK_P2_1B_FILES_ADVANCED_2026-12-27.md)；`OPEN-DESK-APPS-02` 已收口，下一执行起点按 ROADMAP 转 P2-2 S2e-2 + `OPEN-DESK-WHEEL-01`。）详见 [差距清单 §6.2](../planning/HPDESK_RING3_GAP_INVENTORY_2026-12-26.md)。