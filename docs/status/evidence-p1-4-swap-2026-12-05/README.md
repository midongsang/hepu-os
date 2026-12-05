# P1-4 进程页换出证据（2026-12-05）

## 范围

`memory_pressure` 不再只回收 ext2 块缓存：压力等级 1/2 会在缓存回收后按上限
换出当前用户进程页；`madvise(MADV_PAGEOUT)` 提供同一条 helper 的确定性触发路径。

| 路径 | 行为 |
|---|---|
| 压力 tick | `level>=1` 先回收块缓存；level 1 最多换出 16 页，level 2 最多 64 页；换出后重新采集空闲内存 |
| `MADV_PAGEOUT` | 校验范围全部已映射后，以 `max_pages=0`（不限量）调用同一个 `mem_pressure_reclaim_user_range` |
| 换出选择 | 只换出 present、USER、非 COW、非 `PAGE_LOCKED` 的 4K 页；内核页、大页、共享 COW 页跳过 |
| 换入 | 用户态 `#PF` 且 PTE 带 `PAGE_SWAPPED` 时，`lib64.c` 在 COW 之前调用 `vmm64_swap_in`，恢复原 W/U/A/D/NX 后 iretq 重试 |
| 进程退出 | 拆页表前 `vmm64_release_swapped_pages` 释放所有换出槽，避免槽位泄漏 |
| fork | 复制地址空间前 `vmm64_swap_in_all` 把父进程换出页材料化，子进程不继承指向父进程槽的非 present PTE |
| `mlock` | 设置 PTE `PAGE_LOCKED`(bit10)；换出扫描跳过锁定页 |

实现位于 `kernel/arch/x86_64/vmm64.c`、`memory_pressure.c`、`lib64.c`、
`user_aspace64.c`、`fs_mm_sys.c`、`syscall64_full.c`。

## 同时修掉的旧问题

- `PAGE_MASK` 原为 `~(PAGE_SIZE-1)`，会把 PTE 的 NX(bit63) 掩进物理地址；
  `vmm64_swap_out` 的 `memcpy` 因此解引用非规范地址 `#GP`。改为
  `0x000FFFFFFFFFF000`，同时修掉 `vmm64_virt_to_phys` 返回 NX 位、
  mremap 释放物理页时页号超界静默泄漏的问题。
- `vmm64_get_pte`、swap 复制源/目标统一走 `vmm64_phys_to_virt`，不再用裸物理指针。
- `swap64_read` 必须读到完整 4096 字节；短读返回失败，不再把半页当成功。
- swap 槽位分配/释放加自旋锁，降低 SMP 下重复分配同槽风险。
- `sysinfo` 的 totalram/freeram/totalswap/freeswap 改为真实字节数（仍是既有
  8×uint64 自定义 ABI）；`meminfo` 增加 swap used/total 与累计换出页数。

## 边界（不要过度解读）

1. 只处理 4K 用户私有页；COW 共享页、内核页、2M 大页不换出。
2. swap 文件固定 2MB / 512 槽；槽满时 `vmm64_swap_out_range` 跳过该页继续扫描，
   返回值只计成功页，不报告失败。
3. 压力等级 1/2 的**自然阈值**没有在 1GB QEMU 里强行耗尽；`swap_test` 用
   `MADV_PAGEOUT` 确定性触发，和压力 tick 共用 `mem_pressure_reclaim_user_range`
   → `vmm64_swap_out_range`，换出选择、换入、槽释放逻辑是同一段代码。
4. `mlock` 目前是每页一个软件锁位，没有每页锁计数，也没有 `munlock` syscall；
   `mremap` 增长/搬迁不保留锁定位。`mlock` 未映射页仍返回 `ENOMEM`。
5. 压力 tick 每轮从 `0x40000000` 顺序扫描整个 1GB 用户窗口；持续压力下可能偏高，
   尚未实现轮转 cursor 或只扫堆区。
6. `madvise(MADV_PAGEOUT)` 对范围内已有 swapped 页的重复调用仍返回 `ENOMEM`
   （范围校验要求全部 present）；当前没有改成幂等成功。

## 验证

- `user/apps/swap_test.c`：33 条断言。覆盖 swap 统计初值、32 页换出/逐页换入
  数据完整、fork 前 materialize、子进程退出释放槽、`mlock` 锁定页不被换出、
  未映射/零长度/未知 advice 错误码。
- shell UP/SMP2 串口均 `[SWAP] RESULT: PASS`，各 33 条 `[SWAP] ok`，无 `[SWAP] FAIL`。
- `sys04b_test` 仍 67 项 PASS（`mlock zero len EINVAL` 在 syscall 层保留）。
- `tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- 双架构 `tools/gate.sh`：`GATE: PASS`（32/64 位构建、VFS 跨启动、带盘冒烟、
  KUnit ×3、64 位 shell UP/SMP2 + desktop SMP2、布局审计）。

## 产物

- `gate64.log`：64 位门禁输出，末行 `GATE64: PASS`。
- `gate-full.log`：双架构全量门禁输出，末行 `GATE: PASS`。
- `serial-up.txt` / `serial-smp2.txt`：shell UP/SMP2 完整串口。
- `desktop-smp2.ser`：桌面 SMP2 串口。
- `sha256.txt`：默认内核、`swap_test.elf`、`sys04b_test.elf` 哈希；gate 镜像每次重建，不记录固定哈希。
