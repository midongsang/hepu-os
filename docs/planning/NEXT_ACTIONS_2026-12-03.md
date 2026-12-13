---
title: 后续路线与优先级（2026-12-03）
status: historical
sys_version: 0.69.1
updated: 2026-12-13
owner: planning
source_of_truth: docs/status/OPEN_BUGS.md, docs/planning/P1_ROUTE_2026-12-02.md
---

# 后续路线与优先级（2026-12-03）

> 输入：`OPEN_BUGS.md`（P0 当前无开放阻塞；原 P0-5 蓝牙已降为 P3-11，P1 表有 10 个编号，其中 OPEN-06/08 主体已完成）、`P1_ROUTE_2026-12-02.md`、本轮 UI 改动。
> 原则：先把“本轮改动真的过 64 位运行门禁”收口，再继续 P1 功能；不先铺新功能。
>
> **2026-12-13 状态校正**：本文件是 2026-12-03 的执行快照，已改为历史文档；其中 OPEN-08 fsck/图形登录、P2-1 安装器保留 `/cfg`、P2-3 任务管理器结束任务、P2-7 Calculator/Notes/About 均已在后续批次关闭。当前开放项以 `OPEN_BUGS.md` 为准。
>
> 执行状态（2026-12-03 21:35）：
> - **P0-1 已完成**：64 位桌面截图、标题栏裁切、串口摘录、`gate64` PASS 已进 `docs/status/evidence-p1-ui-windows-2026-12-03/`；此前 drv_mgr/404 Page Fault 本轮未复现，按“未复现保持备查”处理。
> - **P0-2 已完成**：`bash tools/gate.sh` 已统一 32/64，最终全量 `GATE: PASS`；负向注入 `HEPU_GATE64_CMD=/tmp/hepu_fail64.sh` 得到 `GATE: FAIL`、退出码 1。
> - **P0-3 第一轮完成**：Files、Settings 已从窗口比例改为 UI DPI 固定缩放；Files 780×500 打开态和 Settings 600×560 截图已补。用户指出的 Settings“460 宽内容整体居中、四周空一圈”已修成“左栏固定贴左、右侧卡片铺满”，32 位修复版截图已替换。Task Manager、Editor 已在 2026-12-03 晚完成 L4 迁移；Device/Disk/Log Manager 与 Image/Viewer 已在 2026-12-04 完成 L5 迁移。
> - **P0-3 规范已落地**：新增 [WINDOW_LAYOUT_SYSTEM.md](../architecture/WINDOW_LAYOUT_SYSTEM.md)，登记窗口角色、尺寸分级、区域策略、应用默认/最小尺寸、最大化/全屏模式、命中同源、验收矩阵与迁移阶段；`VISUAL_SPEC` / `DESKTOP_SHELL` / `ARCHITECTURE_LAYERS` 已加交叉引用。下一步按规范 Phase 1 扩 `hs_ui` 盒模型并迁移应用。
> - **P0-3 执行路线已拆**：新增 [WINDOW_LAYOUT_ROADMAP_2026-12-03.md](WINDOW_LAYOUT_ROADMAP_2026-12-03.md)，按 L1 布局基础层 → L2 应用策略表 → L3 Settings/Files 参考迁移 → L4/L5 其余应用 → L6 全屏 → L7 门禁排序；L1–L3 作为 P0-3 收口批次先做，L4/L5 可与 P1 内核主线交替。
> - **P0-3 L1/L2 与 Settings/Files 参考路径已落地**：`hs_ui` 支持尺寸分级、双向 flex、min/max、折叠与滚动；应用策略表覆盖 Generic + 10 类窗口，窗口创建和拖拽缩放读取每窗口最小尺寸；Settings Appearance 几何/色板与 Files 树/列表分栏已改为绘制和命中同源。38 项 `hs_ui` 主机测试通过，32/64 构建与统一门禁 `GATE: PASS`，取证见 [evidence-window-layout-2026-12-03](../status/evidence-window-layout-2026-12-03/README.md)。Settings 其余页签仍待推进。
> - **P0-3 L4 Task Manager/Editor 已落地**：删除 `MC()` 与 `e_sc()`，Task 表格列由 `m_table_geom()` 统一计算，`<600 DIP` 折叠 PRIO/CORE/TIME；Editor 字号/行高/边距全走 `ed_u()`。32/64 构建 PASS，统一门禁 `[7/7] GATE: PASS`；Task 默认/560 最小/最大化与 Editor 600/820/1102 宽截图见 [evidence-window-layout-l4-2026-12-03](../status/evidence-window-layout-l4-2026-12-03/README.md)。
> - **P0-3 L7 门禁已落地**：`tools/audit_ui_layout.py` 覆盖 11 条策略表与 10 个实际应用，`hs_win_k` 全库 0 处；`tools/window_layout_matrix.py` 跑 3 分辨率 × 4 缩放 × 5 模式 × 11 应用（无全屏位的应用跳过全屏格），共 612 单元格全绿；`tools/gate.sh` 新增 `[7/8]` 布局审计。1080p 手动 200% 运行时取证（Settings 1200×920、Files 1560×920）已入 [evidence-window-layout-l7-2026-12-04](../status/evidence-window-layout-l7-2026-12-04/README.md)。L8 已先收口 Files 路径栏几何与长路径省略，证据见 [evidence-window-layout-l8-2026-12-04](../status/evidence-window-layout-l8-2026-12-04/README.md)；COMPACT/WRAP/4K 仍待做。
> - **P0-3 L6 全屏已落地**：新增 IMMERSIVE/CONTENT 两态与 `restore_rect/state`，实现 `hs_window_set_fullscreen/exit/toggle`、单全屏约束、系统栏隐藏/恢复、`F8`/`Esc`、标题栏第 4 按钮。内容全屏按可见屏幕 FIT 居中、黑色留白、工具栏临时 OVERLAY 且 3 秒自动隐藏；Viewer 文本沉浸全屏显示行数从 26 增至 60、字号不变。普通→全屏→普通、最大化→全屏→最大化、按钮入口与 Image/Viewer 均已运行时取证。32/64 构建 PASS，统一门禁 `[7/7] GATE: PASS`，证据见 [evidence-window-layout-l6-2026-12-04](../status/evidence-window-layout-l6-2026-12-04/README.md)。下一步 L7：`audit_ui_layout.py`、`window_layout_matrix.sh` 与 1080p/1440p/4K × 100/125/150/200% 矩阵。
> - **P0-3 L5 Image/Viewer 与系统工具已落地**：Device/Disk/Log 删除 `ST_BASE_*`、私有缩放变量与 `SD/SK/SL`，统一走 `st_u()/st_content()/st_dev_tab_rect()`，绘制与命中共源；Image/Viewer 删除 `v_base_w`，改用 `VC(v)=hs_ui_sx(v)`，FIT 等比不拉伸。顺带修复窗口 surface 下 RGBA 位图写到后台缓冲及红蓝字节序问题。32/64 构建 PASS，主机测试 20/3（既有 3 项失败不变），统一门禁 `[7/7] GATE: PASS`；Device/Disk/Log、Image/Viewer、32 位启动截图与日志见 [evidence-window-layout-l5-2026-12-04](../status/evidence-window-layout-l5-2026-12-04/README.md)。

> - **OPEN-08 多用户/组账户库已完成（2026-12-05）**：`/users.conf`、`/groups.conf` 持久化，`useradd/userdel/groupadd/groupdel/users/groups/usercheck` 接入 64 位 shell；P1-5 重启保留、重复/错密/组成员守卫、host `e2fsck` clean。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-open08-accounts-2026-12-05/`。边界：未接图形登录/多会话切换。
> - **OPEN-08 fsck --fix 安全子集已完成（2026-12-05）**：64 位 `fsck --fix` 按位图重算超级块 free 计数并写回，P1 计数故意改大 13 后修复成功，host `e2fsck` clean；只修计数，不自动修 inode/目录。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-p15-cfg-data-2026-12-05/raw/fsck-fix.txt`。
> - **P1-5 /cfg /data 目标盘已完成（2026-12-05）**：P2/P3 首次自动 mkfs、`/cfg` `/data` 挂载、`mkdir`/直接 `write`/`cat`/`stat`、重启保留与 `/data` 可写均通过；host `e2fsck -fn` clean；P1-5 后完整 `gate64` 连续 3 次 PASS（KUnit 48/48）。复跑 `bash tools/gate_p15.sh`，证据 `docs/status/evidence-p15-cfg-data-2026-12-05/`。安装器（OPEN-04）路径与 OPEN-08 余项仍未做。

## P0：本轮发布门槛（现在做）

### P0-1 64 位桌面与 UI 回归

**为什么先做**：窗口尺寸、标题栏图标、侧栏颜色都是 32/64 共享桌面代码，但本轮只在 32 位截图验证，64 位只编译通过；此前一次 64 位启动在 `[DRVMGR] Fetching repo index` 后接 `HTTP/1.1 404 Not Found`，随后在 `drv_mgr_update` 内出现 Page Fault（`RIP=0x143EF0`、`CR2=0x1C0000000A`）。该崩溃尚未入 `OPEN_BUGS`，不能确认与 UI 改动直接相关，但必须复现/定位后才能收口。

**动作**：

- 用最新 `build_x86_64/hepu-kernel64.bin` 启动 64 位桌面，截 Terminal/Settings 同屏图，核对 720×460、600×560、标题图标和侧栏把手。
- 重跑 `tools/gate64.sh`（UP + SMP2），确认 `GATE64: PASS`；观察 drv_mgr/HTTP 路径是否复现崩溃。
- 若复现：按 `drv_mgr_update` + 404 响应栈定位，补 `OPEN_BUGS` 条目；若不复现：记录启动时长与测试条件，保持“已观察一次、未复现”的边界，不直接关闭。

**出口**：64 位桌面截图 + `GATE64: PASS` + drv_mgr 崩溃有结论。

### P0-2 门禁统一成一条命令

**为什么**：当前 `tools/gate.sh` 只跑 32 位；`tools/gate64.sh` 已存在，但需要人工记得分开跑。P0-1 不解决“以后还会漏 64 位”。

**动作**：

- 把 `gate64.sh` 的构建、UP/SMP2 启动、shell/桌面断言收进 `gate.sh`；一条命令输出 `GATE32` 与 `GATE64`。
- 做一次负向验证：故意让 64 位某个断言失败，确认 `gate.sh` 返回非 0。
- UI/桌面批次至少加一条“启动到首帧 + 窗口标题图标存在”的冒烟断言，避免视觉改动只靠截图。

**出口**：`bash tools/gate.sh` 单次输出 32/64 双 PASS；失败能阻断。

### P0-3 把“窗口变大”从 Terminal 推广到其余应用

**为什么**：上一轮只把 Terminal 字号与窗口解耦；Files、Settings、Task Manager、Editor 仍按窗口比例缩放内容，窗口放大后字体/控件会同比变大，和用户说的“不是窗口缩放”不完全一致。

**动作**：

- 先定桌面排版基准：应用正文 14/16px、标题 18/20px、行高 1.3–1.4；窗口变大只增加行数/列数，不整体放大字体。
- Files 先做：列表行高、树栏宽、三列布局固定基准，窗口增宽只增加可见列；Task Manager/Editor 按同一规则跟进。
- Settings 从“按 460×470 等比缩放”改成“600×560 固定排版 + 内容区滚动/分栏”，避免底部裁切；收起/展开侧栏在浅色和深色主题各截一张。
- 在 1080p、1440p、4K 各跑一次截图，重点看文字是否仍 16px 左右、是否溢出。

**出口**：至少 Files + Settings 完成解耦；三档分辨率截图；不出现“窗口越大字越大”的回归。

**执行顺序（2026-12-03 起）**：按 [WINDOW_LAYOUT_ROADMAP_2026-12-03.md](WINDOW_LAYOUT_ROADMAP_2026-12-03.md) L1 布局基础层、L2 应用策略表、L3 Settings/Files 参考迁移、L4 Task Manager/Editor、L5 Image/Viewer 与系统工具、L6 全屏、L7 静态门禁与矩阵均已完成；L8 先收口 Files 路径栏几何与长路径省略，COMPACT/WRAP/4K 仍待做。不要按窗口逐个临时改坐标。

## P1：P0 之后的主线（2–4 周）

按 `P1_ROUTE_2026-12-02.md` 的 S/A/B 顺序继续，不另起编号：

1. **SYS-04b 长尾**：`mremap` 已于 2026-12-05 接原地收缩与 MAYMOVE 复制；`vfork/set_robust_list/rseq` 仍 ENOSYS；慢速符号链接未实现；`sigaction.sa_mask` 已于 2026-12-05 在 handler 期间生效。按真实使用场景补，不用 `return 0` 冒充成功。
2. **P1-4 swap**：2026-12-05 `b062f28` 收尾，`swap_test` 43 项覆盖 512 槽满，30 分钟自然压力 PASS（free 27–29MB、level2、512 页换出/换入、117744 页完整）；fail/slotfull/skipped/level/cursor 已进 `sysinfo`/`meminfo`。`gate64` shell SMP2 `fork_sig_test` 回归已由 SEC-02 修复（2026-12-05）：标准 `0x40000000` 链接下 `GATE64: PASS`，证据 `docs/status/evidence-sec02-gate64-2026-12-05/`。
3. **SEC-02 / SB-25**：clone 跨核共享页表、每核运行队列、迁移/负载均衡仍是方案；先做跨核 clone 最小闭环，再做压力。
4. **64 位 KUnit 入闸**：✅ 2026-12-05 已完成。`ktest` 接入 `gate64`，syscall 10 / fs 7 / time & timer 13 / socket 3，加共享 15 共 48；最终镜像连续 3 次完整 `GATE64: PASS`。同轮修复 IDE PIO 完成判据与 ext2 写失败传播，swap 单探针 30/30 PASS。证据 `docs/status/evidence-kunit64-2026-12-05/`。
5. **OPEN-06 服务监督**：`heartbeat` 已把 `kbeat` 内核线程纳入服务表并做进程槽存活检测，`audio` 在 AC97、`network` 在 e1000/RTL8139、`gui` 在桌面事件循环启动后升级为 healthy（缺失仍 STUB）；2026-12-06 用户态返回现场已按核拆分，SMP2 下 AP `resident` 与 BSP `logd` 并发通过；同日 `residentd` 已收敛为真实用户态 daemon（`SERVICE_TYPE_DAEMON`、late boot、`stub=0`），SMP2 单次 `start/stop/status` 与桌面并发通过，SMP1 明确 `-3` 拒绝（`docs/status/evidence-open06-residentd-2026-12-06/`）。边界：同 boot 重启已修复（新地址空间跳过跨核 shootdown + `sys_sleep` kill 检查 + stop 等槽位释放，连续 5 次 start/stop/restart/stop PASS，`docs/status/evidence-open06-resident-restart-2026-12-06/`）；崩溃自动恢复已打通（用户 ELF 退出后线程自摘、预桌面 shell 空闲跑监督、`restart_on_failure=1`，recover 3/3、lifecycle 3/3 PASS，`docs/status/evidence-open06-resident-recovery-2026-12-06/`）；SMP2 late boot 自动启动已打通（`SERVICE_START_BOOT_LATE` + 空闲监督首次轮询，autostart 3/3，`docs/status/evidence-open06-resident-autostart-2026-12-06/`），SMP1 保持 inactive；2026-12-06 启停策略已持久化到 `/cfg/services.conf`，residentd 禁用/启用跨重启、BOOT 服务及依赖者停启、损坏配置回退默认均已验证（`persist`/`corrupt`/`bootsvc` PASS，`docs/status/evidence-open06-services-config-2026-12-06/`）；2026-12-06 `service disable` 已从只改持久化字段补成立即停当前 active 实例及依赖者（`disable-live` PASS，`docs/status/evidence-open06-service-disable-2026-12-06/`）；2026-12-06 文件请求/响应数据链路已打通（`/data/resident.in` -> `/data/resident.out`，`ping`/`status`/`events`/`echo`，同 boot restart 与 QEMU reset 后 P3 日志保留，`resident_data_probe.py` PASS，`docs/status/evidence-open06-resident-data-2026-12-06/`），并定位修复 AP per-CPU 16KB 内核栈溢出到 `pmm64` 的根因（扩到 64KB）；2026-12-06 继续补底层语义：`SYS_LSEEK SEEK_END` 对 ext2 返回真实 `i_size`，`SYS_RENAME` 接 `ext2_64_rename`，residentd 日志 8192B 轮转为 `residentd.log.1`，`meminfo` 页数按 4096 换算；`resident_data_probe.py` 连续 3 次 PASS（`log=1733 old=8211`），`logfill` 单行失败补整行重写最多 3 次后连续 8 次 `fail=0`；2026-12-06 数据探针就绪改为 `service list` + 实际 ping，并去掉 residentd 逐请求串口打印；之后又定位到 `read_request()` 在 `SYS_READ<=0` 时无条件 unlink 会吞请求，改为读失败保留请求、响应等待放宽到 15s，并给 `ext2_64_stat_ino` 补事务锁；run71–run80 连续 10 次 PASS（每次初始 `logstat log=215 old=-1`、`logfill:120 fail=0 err=0`、轮转后 `log=1733 old=8211`），`lifecycle`/`gate64`/`gate_p15`/32 位 `make -B -j4`/`check_docs` 本轮全 PASS（`docs/status/evidence-open06-resident-probe-harden-2026-12-06/`）；边界：文件轮询最小 IPC，`SEEK_END` 仅 ext2、rename 不更新 VFS 内存树、轮转仅一代 `.1` 且 rename 失败丢弃当前日志，仍无 fsync/并发/认证；`parent_pid=0` 的孤儿 ZOMBIE 已由同核调度/监督空闲路径回收（stress 40/40×2，pid 5..45 未耗尽，`docs/status/evidence-open06-resident-reap-2026-12-06/`），fork 子进程僵尸仍走 waitpid；CPU 密集不 sleep 的用户 daemon 仍依赖用户态 IRQ 截获，fork/clone/信号、>2 CPU 压力仍未验证；wifi/bt 无硬件前保持空壳。
6. **OPEN-05 事件日志**：32 位 logd 已完成（`SYS_EVENT_LOG_PULL` 4 参数 + `logd32.elf` 流式追加 + 启动清游标，连续 3 次带盘 PASS，同盘二次启动无漏事件）。2026-12-06 补 32 位周期节拍：shell/键盘空闲路径按 PIT 秒每 6s `hepu_exec` 一次 `logd32.elf`，仅 ext2 已挂载时执行；60s 观测 8 次、180s 观测 28 次，无进程槽耗尽。掉电/截断尾部：worker 追加前检查日志最后字节，半行补 `\n`，QEMU 预置无换行尾实测 `repair=1`、旧尾与新 `# boot` 头分行。2026-12-06 补容量淘汰缺口：32 位 syscall 新增 `cmd=2` oldest/newest 查询，`logd32` 在游标落后超过 256 条时写 `# lost <n> seq <a>-<b> newest <c>`，再把游标抬到 oldest-1 从仍可读条目继续；`logd-gap` 探针实测 `# lost 341 seq 2-342 newest 598`、256 条 343..598、`.cursor=598`，带盘 60s 冒烟 PASS。2026-12-07 补 fsync 屏障：新增 `SYS_FSYNC(234)`/`vfs_fsync()`，`logd32` 每批 append 关闭 fd 前刷 ext2 脏块缓存，再推进 `.cursor`；发布构建 180s 带盘实测 `.cursor=298`、日志 257 行 19,095 字节、单次 `# boot`，探针 `logd-gap` 仍 `lost=341`、`.cursor=598`。同日补日志尾部游标恢复：`.cursor` 落后于当日日志最后一条 seq 时先扫尾部抬游标，正常 boot 探针 `recover=298 consumed=0`、gap 探针 `recover=598 consumed=1 bytes=72`、`.cursor=599`；发布 180s 仍 `after=298 recover=0`。同日补 32 位远程 syslog：`logd32` 读 `/var/log/hepu/syslog.conf`，每条事件经 `SYS_SYSLOG_SEND(240)` 发 UDP；QEMU socket + net_sim 实测 `remote=1/0`、采集端收到 `<14>00000600 ...`。2026-12-07 补 64 位远程 syslog：64 位 `logd` 读同一配置，经 `wrap_syslog_send`/`udp64_send`/e1000 发 UDP，串口 `remote=1/0`、采集端 `5514->514 <14>00000023 ...`、盘上 `.cursor=23`、配置与日志均落盘；32 位改 240 后复测仍 `remote=1/0`、`.cursor=600`。同日补 64 位 logd 尾部保护：启动无条件清 `.cursor`、`SYS_FSYNC(234)` 接线、`O_TRUNC` 先删旧 inode、日志尾部游标恢复；正常 `read=0 recover=0 remote=1/0`，恢复探针 `read=1 recover=600 consumed=0`，截断探针 `.cursor=21` 仅 2 字节；`GATE64: PASS`。2026-12-08 补 64 位两阶段日志提交：`tmp` 写完 `fsync`，`current -> .old`、`tmp -> current`、删 `.old`；启动先 `atomic_log_recover()`，current 缺失时从 `.old`/`.tmp` 恢复完整副本。`logd-atomic`/`logd-atomic-tmp` 均 `recover=600 consumed=0`，盘上 current 98 B、旧路径清空；正常 1352 B、`.cursor=16`。桌面改为每 6s 无条件执行，空轮静默、失败非 0 下一周期重试；32s 桌面实测 6 次 tick。修正非共享 `ext2_find_in_dir` 跳过 `inode==0`。`GATE64: PASS`、32 位 `make -B -j4`、远程 syslog `remote=1/0`、`check_docs 0/0`、`SYSCALL_ABI PASS`，证据 `docs/status/evidence-open05-logd64-atomic-2026-12-08/`。2026-12-08 补 32/64 位远程 syslog RFC5424 头：`<PRI>1 TIMESTAMP hepu-os logd/logd32 - - - MSG`，TIMESTAMP 取 RTC 本地时间、`+08:00`，无时间时写 `-`；64 位采集端收到 `<14>1 2026-12-08T00:34:55+08:00 ...`，32 位 `-rtc base=localtime` 收到 `<14>1 2026-12-08T00:37:56+08:00 ...`，两端 `remote=1/0`、本地落盘不变，证据 `docs/status/evidence-open05-rfc5424-2026-12-08/`。2026-12-08 补事件墙钟 ABI：`event_log_entry_t` 末尾加 `wall_date`/`wall_time`（32 位 192 B、64 位 200 B），RTC 平台钩子在追加时盖章；`logd`/`logd32` 按条目日期分组写文件，跨午夜不再整批归启动日。64 位 `logd-wall` 夹具两文件 72 B/99 B、`.cursor=24`，32 位盘上夹具 `20261207.log` 73 B 与 `20261208.log` 分开；日志路径统一为 `YYYYMMDD.log`，P1 探针同步到新路径，旧格式历史文件不续写。2026-12-08 补远程失败持久队列：32/64 位失败报文写 `/var/log/hepu/syslog.queue`，下次启动重试，成功删除、失败保留，8 KB 上限、至少一次语义；64 位入队 `queue=0/0/1/0`、二次启动出队 `queue=1/0/0/0`，32 位预置队列 `queue=1/0/0/0`。2026-12-08 补 1024 条增量历史环：热环仍 256 条，`event_log_pull_after()` 从历史环补齐；32 位 gap 探针清环灌 300 条、游标 `oldest-1`，实测 `consumed=300 lost=0`、盘上 seq 299..598 无 `# lost`；64 位连续 20 轮 logd 落盘 300 条 seq 23..322 无 `# lost`。历史环溢出后仍写 `# lost`，保留上限 1024 条。证据 `docs/status/evidence-open05-wallclock-2026-12-08/`、`docs/status/evidence-open05-syslog-queue-2026-12-08/`、`docs/status/evidence-open05-history-2026-12-08/`。剩余常驻 daemon/崩溃恢复、事务原子性（fsync 已补，append+cursor 仍非单事务；尾部恢复把重复窗口缩到最后一批）、缺口后的历史恢复，远程 syslog 的持久重试队列已补，队列损坏已隔离，剩 TLS/TCP 与 P3c 形态。证据 `docs/status/evidence-open05-logd32-tick-2026-12-06/`、`docs/status/evidence-open05-logd32-gap-2026-12-06/`、`docs/status/evidence-open05-logd32-fsync-2026-12-07/`、`docs/status/evidence-open05-logd32-recover-2026-12-07/`、`docs/status/evidence-open05-logd32-syslog-2026-12-07/`、`docs/status/evidence-open05-syslog64-2026-12-07/`、`docs/status/evidence-open05-logd64-tail-2026-12-07/`。2026-12-08 补 64 位队列两阶段提交：`syslog.queue` 复用 `write_log_atomic`，启动先 `atomic_log_recover`，入队/重写先写 `.tmp` 再改名，`.old/.tmp` 可恢复；无网入队 `queue=0/1/1/0`、重试 `queue=18/0/0/0` 后队列删除、注入 `.old` 恢复 2561 B，证据 `docs/status/evidence-open05-queue-atomic-2026-12-08/`。2026-12-08 补 32 位队列两阶段提交：`queue_atomic_recover`/`write_queue_atomic`，预置 `.old` 后首轮 `queue=2/0/0/0` 并删除队列；证据 `docs/status/evidence-open05-queue-atomic-2026-12-08/`。2026-12-08 修 32 位 ARP 等待：`kernel/net/ip.c` 不再依赖 PIT ticks，改为 300 轮固定忙等+收包泵；`-nic none` 下 `[IP] ARP timeout` 后 `logd32` 入队，`queue=0/0/1/0`、盘上 140 B 头 `00000131`，32 位“发送失败后入队”已独立取证。2026-12-08 补队列损坏隔离：32/64 `logd` 在长度头非法或尾部不足 9 字节时，把剩余原始字节追加到 `syslog.queue.bad`（16 KB 上限），主队列继续处理完整记录，状态加 `bad=<bytes>`；64 位 `queue=0/1/16/0 bad=6`、32 位 `queue=0/1/1/0 bad=6`，`.bad` 均为 6 B `BADBAD`。2026-12-08 P3c 常驻 logd 可行性判定：AP 唯一用户态现场已被 residentd 长期占用，不能同核再起第二个常驻 ELF；BSP 无抢占用户调度，常驻循环会冻结桌面。只保留“并入 residentd tick”或“等 OPEN-06 通用 daemon 调度”两条路线，见 `docs/design/P3C_RESIDENT_LOGD_DECISION.md`；未落地前保持 P3c 未完成，生产路径仍是 6 秒短命 worker。2026-12-08 P3e 传输判定：TCP 列为 P0（32/64 都有真实 `tcp_*` 基础，新增 `SYS_SYSLOG_TCP_SEND` + `tcp` 配置字段 + net_sim TCP 514），TLS 列为 P1 单独立项（64 位 `tls12_client` 未暴露用户 syscall，32 位只有非加密 `tls.c`），见 `docs/design/P3E_TLS_TCP_TRANSPORT_DECISION.md`。2026-12-08 补队列满策略：32/64 `logd` 在 8 KB 队列写不下时淘汰队首完整旧记录，按原 framing 追加到 `syslog.queue.drop`（16 KB 上限），再入新报文；空队列仍放不下时新报文直接写 `.drop` 并计 `queue_drop`；状态加 `evict=<n>`，`.drop`/`.bad` 共用两阶段 side append，不参与重放、不改变至少一次语义。32 位 8154 B 夹具实测 `queue=0/54/1/0 evict=1`、主队列 8143 B 首条 `OLD01`、`.drop` 151 B `OLD00`；64 位预置 8154 B + 无网 16 条启动事件实测 `queue=0/54/16/0 evict=15`、主队列 8174 B 首条 `OLD15`、`.drop` 2265 B 从 `OLD00` 起 15 条；证据 `docs/status/evidence-open05-queue-full-2026-12-08/`。2026-12-08 补跨午夜游标补扫：`prev_date()` 处理月末/年末/闰年，`logd`/`logd32` 在当天日志缺失或尾部低于游标时补扫前一天 `YYYYMMDD.log`，取较大值；`after==0` 不补扫，避免新 boot 被旧日志跳过；恢复值大于旧游标时立即写 `.cursor`，即使无新事件。32 位夹具游标 800 + 前一天 seq900、当天日志缺失，实测 `from=900 after=900 recover=900`、盘上 `.cursor=900`；64 位自动 logd `read=800 recover=900`、`.cursor=900`；证据 `docs/status/evidence-open05-crossday-2026-12-08/`。2026-12-08 补 TCP 远程 syslog：新增 `SYS_SYSLOG_TCP_SEND(241)`、`SYS_MAX=242`，`syslog.conf` 第三段可选 `tcp`/`udp`（缺省 udp），线上 RFC6587 octet-counting，每条事件一条短连接、FIN 后立即释放，源端口 `5514..5545` 轮转。32 位终版 `remote=1/0 queue=0/0/0/0`、采集端 `5514->514 len=131`、`.cursor=600`；旧两段配置 UDP 回归 `remote=1/0`；64 位终版 23 条全 TCP（`5514..5536`）、`remote=16/0`+`7/0`、`.cursor=23`；32 位发布构建与 `smoke32.sh` PASS。同时修 32 位 `tcp_send` 窗口误判与发送失败回滚。剩余远程传输项只剩 TLS（P1）与 P3c 常驻形态（P2）。证据 `docs/status/evidence-open05-tcp-syslog-2026-12-08/`。
7. **OPEN-08 系统管理命令**：第二 ext2 实例挂载、64 位 busy 判定、内核内 mkfs（P4）已完成（2026-12-05，`docs/status/evidence-open08-multi-ext2-2026-12-05/`、`docs/status/evidence-open08-mkfs-2026-12-05/`）；64 位 `fsck --fix`、多用户/组模型两项仍保持“未实现明确报错”。
8. **OPEN-02 USB 写路径**：写中途掉电/部分写原子性、e2fsck 文件级一致性、STALL/NAK 注入、真机 U 盘；需要掉电夹具，不能只靠读路径通过就关闭。

## P2：工程卫生与体验（主线后）

- **OPEN-07 布局卫生**：32 位历史契约头消费方、架构平行件等价性逐头复核；未证明等价前不合并。
- **DOC-01/02**：`security64`、`kernel_contracts`、`window64`、`gfx_algo`、`lib_shared`、`debug_shared`、`appstore64` 逐个给“接线/标注/移出构建”结论；旧路径文档按 `DOC_FACT_CORRECTION` 口径清理。
- **SEC-11 / N-1**：ext2 底层读失败保持备查，补故障注入；2560×1600 壁纸缓存补极限压测后再关闭。
- **桌面 P1-6 / P2 应用**：图标字体、壁纸 Crossfade、Dock 占位应用、任务管理器结束进程、文件管理器预览等，按用户可见路径逐个补，不重写 `hpdesk`。

## P3：需要硬件/远期，不占当前主序列

- OPEN-02 真机 U 盘与写掉电夹具。
- NVMe/virtio-gpu、IPv6、Secure Boot、Rust 用户态、驱动在线下载。
- 32 位/64 位安装器三区制与 `/cfg` 保留的长期验证。

## 建议执行顺序（一句话版）

**64 位 UI 截图与 gate64 → gate.sh 双架构统一 → Files/Settings 字号解耦 → 窗口布局 L1–L4 → L5 → SYS-04b →（L4/L5 与内核主线交替）→ swap/KUnit64 → SEC-02 → OPEN-06/05/08 → OPEN-02 硬件项 → 文档/卫生。**

## 不要做

- 不要在 64 位 UI 未截图、`GATE64` 未重跑前继续叠新视觉改动。
- 不要把“窗口外框放大”当成“内容不缩放”；两者要分开验收。
- 不要用“曾经通过”替代当前 HEAD 的运行证据。
- 不要在 P0 未收口时先开 OPEN-02 真机、NVMe、Secure Boot 等远期项。
