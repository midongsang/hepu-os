---
title: "S1-1 第一阶段：匿名 VMA 表与按需分页（2026-12-21）"
status: active
updated: 2026-12-21
owner: status
---
# S1-1 第一阶段：匿名 VMA 表与按需分页（2026-12-21）

对应路线：`docs/planning/NEXT_ROUTE_2026-12-20.md` S1 第 1 项（VMA + 按需分页 + 页缓存 MVP）的第一阶段。
本轮只做 **64 位内核的匿名 VMA + 按需零页分页**，不改文件映射语义；文件映射/页缓存、空洞表退役、
内核态页表大修留到后续子项。

## 改动

本轮修改 5 个文件，均位于 `kernel/arch/x86_64/`：

1. **`fs_mm_sys.c`：每进程匿名 VMA 表 + 缺页分发**
   - 新增 `MM_VMA_PROC_SLOTS=8`、`MM_VMA_MAX=128` 的进程槽 VMA 表（`start/end/prot/used`），
     提供增删、切分、相邻同权限合并、覆盖/重叠查询、容量预检、`mprotect` 局部改权限和替换操作。
   - 匿名 `mmap`（`!file_backed`）只登记 VMA：不再预分配物理页、不再按整段预 charge；
     `PROT_NONE`/guard 区间以 `prot=0` 登记，首次访问仍拒绝（#PF），后续 `mprotect` 可启用。
   - 新增 `mm64_lazy_alloc_page()`、`mm64_handle_user_fault()`、`mm64_ensure_user_page()`：
     首次读写/取指缺页或内核 `copy_to/from_user` 访问未 touch 的匿名页时，按 VMA 权限分配清零页，
     逐页调用 `user_process_mem_charge_fault(1)` 记账；已换出页先走 swap-in；只读 VMA 写入、无 EXEC VMA 取指失败。
   - `mm64_user_range_mapped()` 改为“PTE present / swap / 匿名 VMA 覆盖”三者之一；
     `mlock` 对未 touch 匿名页先 ensure 再锁；`munmap` 先裁 VMA 再释放 PTE/配额；
     `mprotect` 支持未 present 的 VMA；`mremap` 从 VMA 取权限并随收缩裁剪；
     VA 分配复用空洞时同时检查 VMA 重叠。
   - 文件映射和 `MAP_PHYS` 保持原有急切映射路径，语义未改。

2. **`lib64.c`：用户态 #PF 接入匿名按需分页**
   - 在 swap-in 检查之后、COW/用户异常终止之前调用 `mm64_handle_user_fault(cr3, cr2, err)`，
     成功则 `iretq` 重试指令；失败仍走原异常终止路径。

3. **`user_access64.c`：内核访问用户内存前 ensure**
   - `ua_page_ok()` 在非主机测试编译下调用 `mm64_ensure_user_page()`，使 `copy_to/from_user`
     能触发匿名 VMA 按需分配或 swap-in（主机端 uaccess 测试不受影响）。

4. **`user_process.c`：VMA 生命周期与故障配额**
   - 新增 `user_process_mem_charge_fault(pages)`：只检查本域配额上限，不在异常上下文做缓存回收。
   - `user_process_mem_init()` 清槽位 VMA；`user_process_release()` 先清 VMA（覆盖 fork 子进程提前返回路径）；
     `user_process_fork_clone()` 复制父进程 VMA 表。
   - `user_process_create_elf()` 的 `ENV_LINUX_COMPAT` 8MB TLS 预留区
     `[0x67810000, 0x68010000)` 与初始 brk 页 `[0x68010000, 0x68011000)` 改为登记匿名 VMA，
     不再在建进程时逐页分配清零物理页（此前每个 ELF64 compat 进程固定占用 2048+1 页）。

5. **`syscall64_full.c`：`brk` 惰性化与 fork 退出顺序修复**
   - `sys_brk` 增长只登记/替换匿名 VMA（RW/NX），不再预先 charge 或逐页分配；
     若 TLS 预留尚未登记则补登记；收缩时先裁 VMA，再释放已 present 页并 uncharge。
   - **顺带修复一个被 swap_test 暴露的既有 bug**：`sys_fork_child_exit_now()` 原先
     先调用 `process64_set_zombie_current()`（内部 `syscall64_clear_fork_snap()` 会把 `_fsn->child_pml4` 清零），
     再读取 `child_pml4`，导致传给退出路径的始终是 0，fork 子进程页表与其中 swap 槽从未销毁。
     现在改为置 ZOMBIE 之前取出 `child_pml4`，子进程退出后能正常做 `uaspace_fork_destroy()` 与 swap 槽回收。

## 验证

| 项目 | 命令/方法 | 结果 |
|---|---|---|
| 64 位全量清洁构建 | `make -C kernel/arch/x86_64 -B -j4` | RC=0，0 error，0 个 `implicit declaration`；两次构建 `sha256` 一致（`c0db90ea…dae1`）；见 `build64.log` |
| 启动布局护栏 | `python3 tools/check_boot_layout.py --kernel build_x86_64/hepu-kernel64.bin` | OK：1,381,504 / 1,441,792 字节（95.82%），余量 60,288 |
| 链接符号/系统调用守卫 | `nm … \| grep ' U '`；`python3 tools/check_syscall_unique.py` | 未定义符号 0；`[SYSCALL-GUARD] OK: native=173 aliases=125 unique` |
| 32 位全量构建 | `make -B -j2` | RC=0，生成 `build_v250/hepu-kernel.bin`；见 `build32.log` |
| 32 位 KUnit | `python3 tools/ci/kunit32.py build_v250/kernel.elf … --timeout 90` | `KUNIT32: PASS`，`[KTEST] RESULT: ALL PASS`（56 套件 / 629 通过 / 0 失败 / 6 跳过）；见 `kunit32.log` |
| 64 位镜像打包 | `HEPU_IMG=/tmp/mm_fix.img HEPU_BUILD_DIR=/tmp/mm_fix_build bash tools/make_single_img64.sh` | RC=0，生成 256M 镜像；见 `build_image.log` |
| 64 位 UP shell 门禁 | `gate64.py --mode shell --smp 1 --img /tmp/mm_fix.img …` | `GATE64-SHELL smp=1: PASS`；含 `swap_test` 全部 43 项 ok（600 页换出/换入、`big mapping slots released = 0`、`[SWAP] RESULT: PASS`），其余探针与用户 shell 全部通过；见 `gate64_up.out` / `swap_test_ok.txt` |
| 64 位 SMP2 shell 门禁 | `gate64.py --mode shell --smp 2 …` | `GATE64-SHELL smp=2: PASS`；见 `gate64_smp2.out` |
| 64 位 desktop 门禁 | `gate64.py --mode desktop --smp 1 …` | `GATE64-DESKTOP smp=1: PASS`；见 `gate64_desktop.out` |
| 64 位 QEMU 冒烟 | `python3 tools/ci/qemu_smoke.py … --timeout 120` | `SMOKE PASS: marker seen: [DESKTOP64] Hepu Desktop started via desk_registry`；见 `qemu_smoke64.out` |
| P1-5 锁屏/时区冒烟 | `python3 tools/ci/p1_5_timezone_smoke.py /tmp/mm_fix.img` | `P1-5 TIMEZONE SMOKE: PASS`（无密码直达桌面、有账户进登录页两场景）；见 `p1_5_smoke.log` |
| 在线 GitHub Actions | run `50814052651`（head `9e98fe0`） | `completed/success`；15 个步骤全部 success（含 64 位构建、布局检查、32 位构建与 KUnit、打包、QEMU 冒烟、P1-5 两项）；见 `ci_success.txt` / `ci_run_summary.json` |

证据目录：`docs/status/evidence-s1-1-vma-2026-12-21/`。

## 效果与边界

- **结构性收益**：匿名 `mmap`、`brk` 堆、8MB glibc TLS 预留区与线程栈不再在登记/建进程时占物理页，
  只在真正 touch 时按 4KB 分配清零页；未 touch 页不占物理帧、不预占配额。对旧实现，
  每个 ELF64 compat 进程仅 TLS 预留 + 初始 brk 就固定分配 2049 页（约 8.0MB），现在为 0 页直到 touch。
- **未做/未覆盖**：
  - 文件映射仍走急切读入/逐页分配，**页缓存 MVP 未做**；`MAP_SHARED` 写回未改。
  - VA 分配仍使用 `mmap_holes[64]` 空洞表与两个单调 arena 游标，VMA 表本身也是固定 8×128 槽；
    尚未换成动态 VMA/红黑树或去固定上限。
  - 只改了 64 位内核；32 位内存模型未动。
  - 本轮未新增专门的 `PROT_NONE` 物理页计数探针，也未做优化前后 `MemFree`/1GB Xash 地图压测对比；
    收益来自代码路径与现有 `swap_test`/`sys04b_test`/桌面门禁验证，下一步应补 `PROT_NONE` 计数与 1GB Xash 复测。
  - 64 位 KUnit 全量套件仍未运行（沿用既有边界：64 位仅 4 套件）。
