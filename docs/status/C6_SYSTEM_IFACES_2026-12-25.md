---
title: C6 桌面/系统接口小项：proc/sysfs、EVIOCGRAB 独占与 X11 RandR
status: completed
date: 2026-12-25
kernel_sha256: c254e4f0845bbcf13a801e5790429f8c67b51fef1f5a6d96202916e3989862e2
kernel32_sha256: ba69e2951237f57d2b2e4ee5df25a3d25304b15fcdfdbbbf4cee5ef69415e508
stage2_sha256: 30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb
---

# C6 桌面/系统接口小项（2026-12-25）

## 1. 范围与结果

C6 按 `CAPABILITY_ROADMAP_2026-12-22.md` 第 8 项实现四个小项：基于 VMA 的真实 procfs、只读 sysfs 输入属性、`EVIOCGRAB` 真独占，以及 X11 RandR 客户端查询与切换模式。定向探针在 QEMU 中全部通过；完成后先修复阻塞门禁的既有 `OPEN-C2-11`（SMP2 shell 远程线程栈/调度），再在最终代码上修复 32 位带盘 KUnit 的 ext2 刷盘顺序与 IDE PIO 写完未等 BSY 清零就发 FLUSH 的时序缺陷，最终完整 `tools/gate.sh` 为 **`GATE: PASS`**，本项标记 `completed`。定向探针结果：

| 验收 | 结果 | 证据 |
|---|---|---|
| `/proc/self/maps` 基于 VMA | **PASS**：`maps_lines=9`，包含 `libc.so.6` 的 6 个文件映射段（带路径与文件偏移）、匿名/堆/栈以及测试 `mmap(0x30000)` 的覆盖；`maps_has_stack=1`、`maps_has_anon=1`、`maps_has_mmap=1`、`maps_vma_real=1` | `serial_c6probe.txt` |
| `/proc/meminfo` | **PASS**：输出 `MemTotal 2097024 kB`、`MemFree 2031856 kB`、`MemAvailable 2032112 kB`、`Cached 256 kB`、`SwapTotal/SwapFree 2048 kB`、`Slab 674 kB` 等字段，`meminfo_fields=1` | `serial_c6probe.txt` |
| `/proc/self/status` | **PASS**：`Name=/bin/c6probe`、`Tgid/Pid=102`、`PPid=0`、`Uid/Gid=0 0 0 0`、`VmSize=11760 kB`、`VmRSS=448 kB`、`Umask=0022`；`status_fields=1` | `serial_c6probe.txt` |
| `/sys/class/input/*` 只读属性 | **PASS**：`event0/{name,phys,dev,uevent}` 为 `PS/2 Keyboard` / `isa0060/serio0/input0` / `13:64` / uevent 文本；`event1/name` 为 `PS/2 Mouse`；`mice/dev` 为 `13:63`；`stat` 为常规只读文件；写 `name` 返回 `EROFS`（`sysfs_name=1`、`sysfs_stat_regular=1`、`sysfs_write_erofs=1`、`sysfs_ro=1`） | `serial_c6probe.txt` |
| `EVIOCGRAB` 真独占 | **PASS**：两个 fd 打开后，fd1 grab 成功（`grab_rc=0`）；再 open 返回 `-1/EBUSY(16)`（`second_open_rc=-1 errno=16`）；fd2 读返回 `-1/EBUSY(16)`（`second_read_rc=-1 errno=16`）；ungrab 后重新 open 成功（`ungrab_rc=0 reopen_rc=5`）；`ev_grab_open_ebusy=1`、`ev_grab_reader_ebusy=1`、`ev_ungrab_reopen=1` | `serial_c6probe.txt` |
| X11 RandR 查询/切换/恢复 | **PASS**：`XRRQueryExtension=1`、`XRRQueryVersion=1.6`；初始 `1024x768`；RandR 1.2 枚举 3 个模式（1024x768/800x600/640x480）、1 CRTC、1 output；`XRRSetCrtcConfig` 切 640x480 返回 `rc=0 xerr=0 now=640x480 mode=408`；恢复 `rc=0 xerr=0 now=1024x768 mode=406`；`rr12_switch_640x480=1`、`rr12_restore_1024x768=1`、`[RANDR] RESULT PASS fails=0` | `serial_c6randr_xtest.txt`、`01_randr_initial_1024x768.png`、`02_randr_640x480.png`、`03_randr_restored_1024x768.png` |
| RandR 后 X11 连接回归 | **PASS**：恢复 1024x768 后 `/bin/xtest64` 连接 `127.0.0.1:0`，`opened display 1024x768 depth=24`，frame 0..35 `x=40/190` 交替，`[XTEST] done`；截图 `04_xtest_after_randr.png` 为 1024x768 蓝色窗口 | `serial_c6randr_xtest.txt` |
| 完整门禁 `tools/gate.sh` | **PASS**：32/64 位构建 0 error；VFS 跨启动 PASS；带盘冒烟 `p3-security 2/2/0`；32 位 `hepu.kunit=1` 连续 3 次 `ALL PASS`（每次 `[KTEST] ext2 sync OK`，`p3-security 2/2`）；64 位 `GATE64-SHELL smp=1 PASS`、`smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`；布局审计 `AUDIT: PASS`/`MATRIX: PASS`/`LAYOUT-MATRIX: PASS (cells=876)` | `full_gate_pass.txt`、`smoke32_gate_pass.txt`、`kunit32_gate_pass_run1..3.txt`、`gate64_full_runtime_pass.txt`、`layout_matrix_gate_pass.txt` |
| 构建与布局护栏 | **PASS**：`[BOOT-LAYOUT] OK: kernel=1427424/1441792 bytes (99.00%), margin=14368`；BSS end `0x02ed91e0 < 0x2f00000` 6 条规则 PASS；`[SYSCALL-GUARD] OK: native=174 aliases=126 unique` | `boot_layout.txt`、`stage2_bss.txt`、`syscall_unique.txt`、`kernel_stage2_sha256.txt` |

最终 64 位内核 sha256：`c254e4f0845bbcf13a801e5790429f8c67b51fef1f5a6d96202916e3989862e2`（1,427,424 字节，上限 1,441,792，余量 14,368）；32 位内核 sha256：`ba69e2951237f57d2b2e4ee5df25a3d25304b15fcdfdbbbf4cee5ef69415e508`（2,148,252 字节）；Stage2 sha256：`30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb`（见 `final_kernel_sha256.txt`、`kernel32_sha256.txt`、`kernel_stage2_sha256.txt`）。探针源码：`tools/probes/c6_probe.c`、`tools/probes/c6_randr.c`。

## 2. 实现摘要

- **procfs（`kernel/arch/x86_64/proc64.c`）**：`PROC_BUF` 从 4096 扩到 65536，只读伪文件从 5 个扩到 7 个（新增 `/proc/meminfo`、`/proc/self/status`）。`build_maps()` 不再伪造固定 text/stack 两行，改为调用 VMA 快照并按起点排序输出：文件映射显示路径与文件偏移，匿名段按地址归为 `[stack]`/`[heap]`/`[vdso]`/`[anon]`；每行写入前预留 256 字节，避免长路径在 64KB 边界截出半行。`build_meminfo()` 从 `pmm64_get_stats`、`kheap64_get_stats`、`ext2_cache_used_count`、`swap64_get_stats` 生成字段。`build_status()` 输出 `Name/Umask/State/Tgid/Pid/PPid/Uid/Gid/VmSize/VmRSS`；`Umask` 为四位八进制（`0022`），`VmSize` 为当前 VMA 总长度，`VmRSS` 为进程 `mem_pages * 4096`。
- **VMA 快照（`include/mm_vma_snapshot.h`、`fs_mm_sys.c`）**：新增 `mm64_vma_snapshot_current(out, max, &total)`，在 `g_mmap_lock` 内复制 VMA 字段和文件路径，出锁后壳排序；每次读 proc 时在 `build_maps()`/`build_status()` 用 `kmalloc(sizeof(mm_vma_snap_t) * 1024)` 临时分配并在返回前 `kfree`，避免把约 200KB 静态快照数组塞进 BSS 撞到 `PT_BASE=0x2F00000`。`user_process.c` 新增当前进程 `mem_pages`/`ppid` 取值接口，并在 Linux compat 进程创建时登记栈 VMA `0x6FF00000..0x70000000`（prot=3）。
- **sysfs（`sysfs64.c`/`sysfs64.h`、`fs_open_sys.c`、`fs_stat_sys.c`、`syscall64_full.c`）**：提供只读虚拟节点 `/sys/class/input/event0/{name,phys,dev,uevent}`、`event1/{name,phys,dev,uevent}`、`mice/{name,phys,dev,uevent}`，内容为 PS/2 键盘/鼠标的固定属性；`fs_open_sys.c` 为 `sysfs64_id>0` 分配 fd，`fs_stat_sys.c` 返回常规只读文件属性 `0100444`，`sys_read` 分流读取，`sys_write` 对任意 `/sys/` 路径返回 `-EROFS`。
- **evdev 独占（`input_dev64.c`、`fs_open_sys.c`、`fs_do_close`、`syscall64_full.c`）**：新增 `g_grab[INDEV_COUNT]`，属主编码为 `(user_slot << 16) | fd`。grab 后 `inputdev64_open_allowed()` 让新 open 返回 `EBUSY`；非属主 `inputdev64_read()` 返回 `EBUSY`；`EVIOCGRAB arg=0` 释放；`fs_do_close` 按 owner 释放，`syscall_fd_table_reset` 按 slot 释放整个进程的 grab；`sys_read`/`sys_ioctl` 传入当前 owner。
- **X11 RandR 验证客户端（`tools/probes/c6_randr.c`）**：动态链接 `libX11` + `libXrandr`，先尝试 RandR 1.2 `XRRGetScreenResources`/`XRRGetCrtcInfo`/`XRRSetCrtcConfig`，失败时回退 RandR 1.1；创建 600x400 红色标记窗口并在各阶段 hold 供主机抓屏；恢复 1024x768 后由 `/bin/xtest64` 验证 X11 连接。
- **门禁阻塞修复**：64 位 C2 多核栈与 runner 调度修复见第 3 节与 `OPEN-C2-11` 历史；32 位 `kunit_autorun()` 结束时 `vfs_sync()` 落盘，`ide_write_sectors()` 在 PIO 数据阶段后等待 `!BSY` 再发 FLUSH。

## 3. 排查记录

- **`OPEN-C2-11`（SMP2 shell `m1_smp_spin` 超时 / uthread 远程栈损坏，已关闭）**：根因一是 `process64_stack_top_for_user_slot()` 扫描 `g_proc64_user_slot[]` 命中槽位复用残留的 runner 映射，导致 syscall 入口帧覆盖 runner 保存帧；二是 `smp_timer_tick()` 在 `sti;hlt`/iret 恢复路径未清理旧进程 `running_on`，ZOMBIE 子进程 `waitpid` 无限返回 `-11`；三是单 BSP runner 与 shell 探针主线程同在 cpu0 形成同核死锁。最终改为每在线 CPU 一个 runner（空闲让回 idle）、只向「非当前核、非 owner 主线程所在核」空闲 runner 投递、清理残留 `run_cpu` 时检查 `!g_remote_active`，并给远程忙时同 owner READY 非主线程最多 30 tick 本地轮转延迟。最终内核 `c254e4f0...` 的 `gate64.py --mode shell --smp 2` 连续 3 次 PASS，完整门禁的 `shell-smp2`/`desktop-smp2` 亦 PASS；证据 `c2_11_shell_smp2_pass_summary.txt`、`serial_c2_11_shell_smp2_run1.txt`、`gate64_shell_smp2_pass_run1..3.txt`、`gate64_full_runtime_pass.txt`。
- **`OPEN-FS32-SYNC-01`（32 位 KUnit 结束未刷 ext2 脏缓存，已关闭）**：完整门禁第一轮中阶段 5 第 1 次 ALL PASS、第 2/3 次 `p3-security` 失败并刷 `[IDE] write: wait_ready FAIL`。对失败测试盘 `e2fsck -fn` 报 inode 18 refcount 12≠9、目录计数与位图差异；根因是 KUnit 写盘只进块缓存，`hepu.kunit=1` 随后进入桌面并被门禁 120s 超时强杀，脏元数据半持久。`kunit_autorun()` 在 `kunit_run_all()` 后调用 `vfs_sync()` 并打印 `[KTEST] ext2 sync OK`；复测 `kunit32_after_sync_boot1/2.txt` 均 ALL PASS（见 `OPEN_BUGS.md` 已关闭条目与历史）。
- **`OPEN-IDE-FLUSH-BUSY-01`（32 位 IDE PIO 写完未等 BSY 清零即 FLUSH，已关闭）**：修完 ext2 同步后，完整门禁第二轮仍出现个别干净盘首次启动在 `p3-security` 爆 `wait_ready FAIL`，手工/循环冷盘启动复现不稳定。审查 `ide_write_sectors()` 发现 `ide_write_pio()` 返回后未等设备 `BUSY` 清零就发 `CMD_FLUSH`；QEMU 在宿主写回较慢时仍处于 BSY，FLUSH 被拒绝并残留 ERR 位，下一笔 WRITE 的 `ide_wait_ready()` 立即失败并连续报错。修复为 PIO 数据完成后 `ide_wait_not_busy(io_base, 40000)`（超时 40000），失败时打印状态寄存器十六进制定位；`wait_ready`/`post_pio`/`flush` 失败均带 `st=` 诊断。修复后冷盘 `hepu.kunit=1` **50/50 全部 ALL PASS**（`kunit32_fresh_boot_stress50.txt`），完整门禁阶段 5 **3/3 ALL PASS**。
- **`c6randr` 连接 Xorg 60 秒失败（测试脚本问题）**：最初串口反复打印 `waiting_display`，`errno=111 (ECONNREFUSED)`；对照 `/xrun.sh` 后确认 C6 的 `/randrrun.sh` 漏了 `-listen tcp`，而 `-nolisten local` 又关掉了本地 socket，Xorg 根本没有监听任何传输。补上 `-listen tcp` 后 `XOpenDisplay("127.0.0.1:0")` 立即成功，RandR 与 XTEST 均通过；不是内核缺陷。
- **`Umask` 输出多一位**：初版用 `"0"` + 四位八进制输出成 `00022`（5 位），修正为直接输出四位八进制 `0022` 并重新跑探针确认。
- **探针 `strtok_r` 截断 maps 打印**：初版探针在原地把换行改为 NUL，导致只显示第一行；改为 `strdup` 后解析、打印原始内容，最终日志完整显示 9 行。

## 4. 回归与边界

- 最终完整门禁：`bash tools/gate.sh` 退出 0，最后一行 **`GATE: PASS`**（完整输出 `full_gate_pass.txt`）。阶段结果：32/64 位构建 0 error；`verify_p1p3` 写/读 PASS；带盘冒烟 `p3-security: passed=2 failed=0 skipped=0`；32 位 kunit 连续 3 次 `[KTEST] RESULT: ALL PASS` 且每次 `[KTEST] ext2 sync OK`；64 位 `GATE64-SHELL smp=1 PASS`、`GATE64-SHELL smp=2 PASS`、`GATE64-DESKTOP smp=2 PASS`、`GATE64: PASS`；布局审计 `AUDIT: PASS`、`MATRIX: PASS`、`LAYOUT-MATRIX: PASS`（`cells=876`）。
- 稳定性证据：最终 32 位内核在修复 IDE BSY/FLUSH 时序后，用确定性新盘连续 50 次 `hepu.kunit=1` 冷启动全部 `ALL PASS`（`kunit32_fresh_boot_stress50.txt`）；最终完整门禁内 3/3 连续启动全过（`kunit32_gate_pass_run1..3.txt`）。此前失败样本与诊断保留于 `full_gate_kunit32_fail.txt`、`kunit32_second_boot_fail_before_sync.txt`、`kunit32_third_boot_fail_before_sync.txt`。
- 保留边界已登记 `docs/status/OPEN_BUGS.md`：
  - `OPEN-C6-01`（P2）：`/proc/self/maps` 只枚举 VMA 表，未包含主可执行文件与 `ld.so` 的 ELF 段；当前探针的 9 行里有 `libc.so.6` 文件段，但没有 `/bin/c6probe` 和解释器行。
  - `OPEN-C6-02`（P2）：`EVIOCGRAB` 强互斥按“设备唯一读者”实现，未实现内核侧多客户端事件订阅/分发；grab 前已打开的非属主 fd 读取返回 `EBUSY`，非属主不会收到事件副本。
  - `/proc/meminfo` 的 `MemAvailable≈MemFree+ext2 页缓存`、`Cached=ext2 缓存槽*4KB`、`Slab=kheap_used`、`Buffers=0`、`SReclaimable/SUnreclaim=0` 是内核现有统计的近似映射，不宣称完整 Linux meminfo 语义。
- 本轮未重跑完整 SMP2 G3（CS1.6 长门禁）；C6 验收以定向探针、RandR/XTEST 与完整 `tools/gate.sh` 回归为准。`OPEN-C2-11`、`OPEN-FS32-SYNC-01`、`OPEN-IDE-FLUSH-BUSY-01` 已关闭并归档历史，其余既有开放项保持原状态。

## 5. 关联

- 路线：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)、[ROADMAP.md](../planning/ROADMAP.md)
- 开放问题：[OPEN_BUGS.md](OPEN_BUGS.md)（当前开放 `OPEN-C6-01/02` 及已有长期项；`OPEN-C2-11`、`OPEN-FS32-SYNC-01`、`OPEN-IDE-FLUSH-BUSY-01`、`OPEN-IN-01` 已关闭并归档至 [OPEN_BUGS_HISTORY_2026-12-01.md](../history/OPEN_BUGS_HISTORY_2026-12-01.md)）
- 证据目录：[evidence-c6-system-2026-12-25](evidence-c6-system-2026-12-25/)
- 探针源码：[c6_probe.c](../../tools/probes/c6_probe.c)、[c6_randr.c](../../tools/probes/c6_randr.c)
