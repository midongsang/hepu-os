---
title: C4 文件 mmap 共享语义 + 页缓存 + P3-3 采样状态
status: completed
date: 2026-12-24
kernel_sha256: d84fd1d2425e4b11f0ff3644cb6a273594cd00c73a7b9c8684a8673f76fefa9f
stage2_sha256: 30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb
---

# C4 文件 mmap 共享语义 + 页缓存 + P3-3（2026-12-24）

## 1. 范围与结果

C4 目标是在 64 位主线内核上区分 `MAP_PRIVATE`/`MAP_SHARED` 文件映射，建立共享文件页缓存与 `msync`/`munmap` 写回、跨进程一致语义；文件与匿名映射改为按 fault 懒加载，缓解大映射/累计大分配 OOM；同时落地 P3-3 的 VMA 查表与页缓存热点采样。结果：

| 验收 | 结果 | 证据 |
|---|---|---|
| 文件模式 / `MAP_PRIVATE` 隔离 | **PASS**（T0 文件模式、T1 私有写不泄到文件与另一私有映射） | `serial_c4_probe.log` |
| `MAP_SHARED` 共享页缓存与 fork 跨进程一致 | **PASS**（T2 两共享映射同页；T3 fork 子进程独立 mmap 写页父进程可见） | `serial_c4_probe.log` |
| `msync` / `munmap` 写回与跨映射可见 | **PASS**（T4 `msync` 后文件内容立即可读；T5 不 `msync` 仅 `munmap` 也写回，另一共享映射立即可见） | `serial_c4_probe.log` |
| 大映射懒加载 | **PASS**：T6 240MB 私有映射只登记 VMA，首页读/写与超 EOF 远页为 0（返回 VA `0x70000000`）；T8 5 轮 240MB（累计 1.2GB）map/unmap 每轮仅 touch 首页全部成功 | `serial_c4_probe.log` |
| 单次 1GB mmap | **边界记录**：T7 `mmap(1GB)` 返回 `-12`（ENOMEM），受 64 位用户高区 VA 窗口约 256MB 上限限制；`mmstat` 显示 `pcache full=0`，不是页缓存耗尽。登记 `OPEN-C4-01`（P1） | `serial_c4_probe.log`、`serial_probe_mmstat.log` |
| P3-3 采样 | **PASS**：`mmstat` 输出 `vma calls=23 hits=18 steps=5164 avg_x10=2245`、`pcache hit=5 miss=3 full=0 flush_pages=18 flush_err=0`、`fault anon=0 priv=10 shared=8 prefetch hit=10 miss=2` | `serial_probe_mmstat.log` |
| 最终内核 SMP2 G3 回归 | **PASS**（`g3_c4`，总时长 442.1s）：桌面就绪 6.6s、`xorg ready +23.1s`、`xash3d exec`、选队 335.2s、生成 HUD 365.8s（luma=128.9）、鼠标 diff=657351、键盘槽 3 diff=27584、F10 退出回桌面 433.7s、桌面恢复 luma=140.8/输入 diff=141932、0 PANIC/0 `#PF`/`#GP`、xash/session rc=0 | `evidence-c4-mmap-2026-12-24/g3_c4/`（`report.txt`、`gate_stdout.log`、`serial.log`、截图、`summary.json`） |

最终内核 sha256：`d84fd1d2425e4b11f0ff3644cb6a273594cd00c73a7b9c8684a8673f76fefa9f`；Stage2 sha256：`30e3ea5586e2a51c3d0e5ccbf20c1bcadc1b6ab67daea9f4153e4effdf4a7ddb`（见 `kernel_stage2.sha256`）；`check_boot_layout.py` 输出 `[BOOT-LAYOUT] OK`（见 `boot_layout.txt`）。

## 2. 实现内容

### 2.1 VMA 文件后端与查表

- `kernel/arch/x86_64/fs_mm_sys.c`：扩展 `mm_vma_t` 为 `kind`（`MM_VMA_KIND_ANON=0`、`FILE_PRIVATE=1`、`FILE_SHARED=2`）、`file_id`、`file_page_off`、`file_size` 等字段；新增 `g_mm_files[256]` 路径表（同路径复用 `file_id`，表项不复用），由 `g_mmap_lock` 保护。
- 新增 `mm_vma_lookup_locked` / `mm_vma_info_t` 快照查询；`mm_vma_add_ex_locked`/`mm_vma_replace_ex_locked` 以及 split/merge、`mprotect` 均携带文件 kind/file_id/file_page_off/file_size。
- 新增统计 `mm_stats_t g_mm_stats` 与 `fs_mm_print_stats()`；`shell64.c` 增加 shell 命令 `mmstat`，统计 VMA 查表步数、页缓存命中/缺失/满、写回页数/错误、按 kind 分派的缺页数与私有预读命中/缺失。

### 2.2 按 fault 懒加载与共享文件页缓存

- `sys_mmap` 文件映射改为只登记 VMA 并立即返回地址，不再整段 eager 读取/逐页预建 PTE/按最大页数预记配额；`file_off0 = off + (aligned - map_addr)`，按 `MAP_SHARED(0x01)` 选 `FILE_SHARED`，否则 `FILE_PRIVATE`；`[MM-FILE]` 仅打印前 8 次。
- 新增全局共享文件页缓存 `g_pcache[8192]`（32MB 上限，键 `file_id + file_off` 存物理页），`g_pcache_lock` 保护；`mm_pcache_get_or_load` 在锁内查找/找空槽，锁外分配页并读文件，锁内复查插入，竞争时释放多余页；缓存页归内核，PTE 标 `PAGE_SHM(0x400)`，不扣当前进程配额、`munmap`/退出不归还；满 8192 页打印 `[MM-PCACHE] FULL` 并返回 `-12`（无淘汰/回写回收，见 `OPEN-C4-04`）。
- `mm64_lazy_private_file_page` 每页扣进程配额、分配物理页、`mm64_file_read_page` 读（超 EOF 零页）、按 VMA prot 建 PTE；`mm64_lazy_shared_file_page` 检查文件范围、取页缓存物理页，以 `PRESENT|USER|0x400`（prot 允许加 `WRITABLE`，非 EXEC 置 NX）调用 `vmm64_map_page_if_absent` 映射；`mm64_handle_user_fault`/`mm64_ensure_user_page` 按 VMA kind 分派 `mm64_lazy_vma_page`。
- 私有文件读取使用 `g_pf_buf[256KB]` 单槽预读缓冲 + `g_pf_lock`，并加 `g_pf_last_file_id`/`g_pf_last_base` 约束为**仅顺序预读**（同 chunk 或与上次/chunk 相邻 ±256KB 才重填；非顺序 miss 精确 `ext2_64_read_file_offset` 4KB 且保留原缓冲），避免 Xorg 在多个库/段跳转时单槽缓冲抖动放大盘读。
- 新增 `fs_mm_invalidate_prefetch()`：`fs_rw_sys.c` 在 `fs_do_write` 成功后与 `fs_do_ftruncate` 成功后调用，失效私有预读缓冲（共享页缓存与 write/ftruncate 的完整一致性见 `OPEN-C4-05`）。

### 2.3 `msync`、写回与清理

- 新增 `sys_msync(addr, length, flags)`：flags 仅允许 `1|2|4`，校验长度上限和页对齐用户窗口，调 `mm64_file_flush_current_range` 同步写回；`mm_pcache_flush_range` 持锁分批拷出最多 32 页，锁外调用 `ext2_64_write_file_offset` 写回，写回成功后使 `g_pf_buf` 失效。
- `sys_munmap`、`MAP_FIXED` 替换旧页、`mremap` 原地收缩尾部、`mm64_vma_clear_slot`（进程退出/清理）均按范围先 flush 共享文件 VMA，再释放物理页；释放循环跳过 `0x400(PAGE_SHM)`/`0x800` 页，避免误释放内核页缓存页。
- 新增 `SYS_LNX64_MSYNC 259`、`SYS_MAX 260`；`syscall_num_check.h` 加入唯一性检查；`syscall64_full.c` 增加 `SYSCALL_MSYNC` 表项与 `wrap_msync`；`compat_gate.c` 的 `linux_map[26]` 映射 `SYS_LNX64_MSYNC`；`int80_32.c` `case 144` 转 64 位分派。

### 2.4 排查中修复：`pipe2` 标志与空管道非阻塞读

- 现象：C4 内核首轮 G3 在 `xorg ready` 120s 超时；直接启动 Xorg 卡在内核 `sys_read` 的管道等待路径（QEMU monitor RIP 在 `sti; hlt; cli`，CR3 为 Xorg），串口止于 `[UNMAPPED-LNX] 27`。
- 根因：Xorg 启动时用 `pipe2(O_NONBLOCK|O_CLOEXEC)` 建自管道后立刻 `read(fd, 1)` 排空；`wrap_pipe2` 旧实现忽略 flags 只建阻塞管道，空管道 `read` 永久阻塞在 `hlt`。原 `sys_read` 对 `O_NONBLOCK` 空管道还错误返回 0 而非 `-EAGAIN`。
- 修复：`syscall64_full.c` 增加 `sys_pipe_ex(fds, flags)`，仅接受 `O_NONBLOCK|O_CLOEXEC`，把 `status_flags`（`00004000`）和 `fd_flags`（`CLOEXEC`）落到读写两端；`wrap_pipe2` 透传 flags；`sys_read` 管道非阻塞空读返回 `-EAGAIN`。修复后 Xorg 可正常 fork/exec `/usr/bin/xkbcomp` 并 `[XASH-SESSION] x ready`（G3 实测 `+23.1s`）。

### 2.5 验收探针

- 新增 `tools/c4_mmap_probe.c`：freestanding x86_64 ELF，链接基址 `0x50000000`，直接 syscall 验收 T0–T8（文件模式、私有隔离、共享页缓存、fork 跨进程一致、`msync` 写回、`munmap` 写回、240MB 懒映射、1GB 映射边界记录、5×240MB 累计 map/unmap）。
- 编译命令：
  `gcc -m64 -Os -nostdlib -static -no-pie -fno-pie -ffreestanding -fno-stack-protector -fno-asynchronous-unwind-tables -Wl,-Ttext-segment=0x50000000 -Wl,-e,_start -o c4_probe hepu-os/tools/c4_mmap_probe.c`
- 测试镜像：`test4.img` 由干净 rootfs `part.img` 重建并注入最终内核；探针在 QEMU `-m 2048 -smp 1 -nic none` 下运行并自动执行 `mmstat`。

## 3. 探针与采样摘录

`serial_c4_probe.log`：

```
[C4] T0 file pattern OK
[C4] T1 MAP_PRIVATE isolated OK
[C4] T2 MAP_SHARED page cache OK
[C4] T3 cross-process coherence OK
[C4] T4 msync writeback OK
[C4] T5 munmap writeback + cross-map OK
[C4] T6 big mmap -> 0x0000000070000000
[C4] T6 240MB lazy mapping OK
[C4] T7 mmap_1g rc=-12
[C4] T8 5x240MB (1.2GB cumulative) lazy map/unmap OK
[C4] PASS
```

`serial_probe_mmstat.log`：

```
[MMSTAT] vma calls=23 hits=18 steps=5164 avg_x10=2245
[MMSTAT] pcache hit=5 miss=3 full=0 flush_pages=18 flush_err=0
[MMSTAT] fault anon=0 priv=10 shared=8 prefetch hit=10 miss=2
```

## 4. G3 回归（SMP2，`test4.img`，`-m 2048 -smp 2`）

- 总时长 **442.1s**，`GATE_XASH: PASS`；桌面就绪 6.6s，launcher 会话 15.1s 开始，`xorg ready +23.1s`，xash 启动后选队界面 335.2s，生成 HUD 365.8s（串口 `Scoring will not start` + 截图 luma=128.9），鼠标视角 diff=657351，按 `3` 武器槽 diff=27584，F10 直接退出并于 433.7s 恢复桌面，桌面重绘 luma=140.8，恢复后输入 diff=141932；`PANIC/#PF/#GP/Host_Error/Could not load model/LLVM ERROR = 0`，xash/session rc=0。
- `ld.so` 私有 `.so` 映射未回归：Xorg 启动阶段正常映射 libc 等共享库并运行 xkbcomp，X11/Xash3D/CS1.6 全链路通过。

## 5. 边界与后续（同步登记 OPEN_BUGS / ROADMAP）

- `OPEN-C4-01`（P1）：单次 1GB `mmap` 受 64 位用户高区 VA 窗口约 256MB 上限限制返回 ENOMEM；240MB 级懒映射与 5 轮累计 1.2GB 通过，但不得宣称“单次 1GB mmap 已支持”。
- `OPEN-C4-02`（P2）：匿名 `MAP_SHARED|MAP_ANONYMOUS` 仍私有 COW，不跨进程共享。
- `OPEN-C4-03`（P2）：文件映射 `mremap` 移动/增长退化为匿名复制，丢失文件/共享页缓存语义。
- `OPEN-C4-04`（P2）：共享页缓存固定 32MB/8192 页，无淘汰/回收/脏位，满时共享缺页拒绝；`msync`/`munmap`/退出全量写回。
- `OPEN-C4-05`（P1）：`write(2)`/`ftruncate` 只失效私有预读缓冲，不与 `g_pcache` 做双向一致性；混用写与共享映射可能读到旧页或被旧缓存回写覆盖。
- `OPEN-C4-06`（P2）：VMA 查表仍线性扫描，采样平均约 224.5 步/次，后续按地址排序/二分或区间树优化。
- 现有历史开放项（`OPEN-C3-01`、`OPEN-UT-BLOCK-01`、`OPEN-EXEC-02`、`OPEN-SMP4-01`、`OPEN-INT80-02`、`OPEN-FUTEX-01/02`、`OPEN-32-MAPPHYS-01`、`OPEN-FS-STAT-TRAVERSE`、旧 `OPEN-FB-*`/`OPEN-IN-*`）保持原状态。

## 6. 关联

- 路线：[CAPABILITY_ROADMAP_2026-12-22.md](../planning/CAPABILITY_ROADMAP_2026-12-22.md)、[ROADMAP.md](../planning/ROADMAP.md)
- 未关闭问题：[OPEN_BUGS.md](OPEN_BUGS.md)（`OPEN-C4-01` ~ `OPEN-C4-06`）
- 证据目录：[evidence-c4-mmap-2026-12-24](evidence-c4-mmap-2026-12-24/)