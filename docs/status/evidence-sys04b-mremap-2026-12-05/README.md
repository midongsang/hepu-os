# SYS-04b mremap 证据（2026-12-05）

## 范围

把 `mremap`(125) 从明确 ENOSYS 接到真实页表路径：

| 路径 | 行为 |
|---|---|
| 原地收缩/等长 | 保留旧地址，解映射 `new_size` 之后的尾页并回收物理页 |
| 增长（`MREMAP_MAYMOVE`） | `mmap` 新匿名区，逐页复制旧内容（新尾部清零），再解映射旧区 |
| `MREMAP_FIXED` | 目标地址必须页对齐、在用户窗口内且当前未映射；否则 `EINVAL/EBUSY` |
| 增长但无 `MAYMOVE` | `ENOMEM`；没有 VMA 表，不猜测旧区后面是否空闲 |
| 非对齐/零长度/未知 flags | `EINVAL`；旧区未映射 `EFAULT` |

权限沿用旧区第一页的 READ/WRITE/EXEC。实现位于 `kernel/arch/x86_64/fs_mm_sys.c`
的 `mm64_mremap`，`syscall64_full.c` 只做分发。

## 边界（不要过度解读）

1. 当前没有 VMA 表：只接受一段连续、已全部映射的旧区，不保留原文件映射的文件关联。
2. 权限按旧区第一页统一，混合权限区间不逐页还原。
3. `MREMAP_FIXED` 不做目标区替换；目标已映射时显式 `EBUSY`，避免泄漏旧页。
4. `MREMAP_DONTUNMAP` 未实现。
5. 增长路径先建新区再撤旧区，峰值会短暂多计 `new_size` 页；适合当前测试规模，
   P1-4 内存压力前若要用于大块 `realloc`，需改成按增量计费。

## 验证

- `user/apps/sys04b_test.c`：60 项断言；新增 16 项覆盖增长保内容、尾部清零、
  原地收缩、等长返回、非对齐、零长度、FIXED 缺 MAYMOVE、未映射区。
- shell UP/SMP2 串口均 `[SYS04B] RESULT: PASS`。
- 全量 `tools/gate64.sh`：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- 双架构 `tools/gate.sh`：`GATE: PASS`（32/64 位构建、VFS 跨启动、带盘冒烟、KUnit ×3、64 位 shell UP/SMP2 + desktop SMP2、布局审计）。

## 产物

- `gate64.log`：64 位门禁输出。
- `gate-full.log`：双架构全量门禁输出，末行 `GATE: PASS`。
- `serial-up.txt` / `serial-smp2.txt`：shell UP/SMP2 完整串口，各 60 条 `[SYS04B]`。
- `desktop-smp2.ser`：桌面 SMP2 串口。
- `sha256.txt`：默认内核与 `sys04b_test.elf` 哈希；gate 镜像每次重建，不记录固定哈希。
