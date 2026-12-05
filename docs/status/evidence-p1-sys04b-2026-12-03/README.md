# SYS-04b 证据（2026-12-03）

> 2026-12-05 更新：`mremap` 已由 `docs/status/evidence-sys04b-mremap-2026-12-05/`
> 接管，`mlock` 已由 P1-4 加上 `PAGE_LOCKED` 锁定位；本文保留 2026-12-03
> 当时的历史结论与串口。

## 范围

本批把 6 个仍为 `ENOSYS` / 降级的 POSIX 长尾 syscall 落到真实内核路径：

| 项 | 结果 | 关键实现 |
|---|---|---|
| `link` (77) | 语义实现 | `sys_link` → `vfs64_link` → `ext2_64_link`；建目录项并增加 `i_links_count`，失败回滚计数 |
| `readlink` (128) | 语义实现（快速符号链接） | `sys_readlink` → `vfs64_readlink` → `ext2_64_readlink`；普通文件 `EINVAL`，缺失路径 `ENOENT` |
| `mlock` (103) | 语义实现（2026-12-03 无换出；P1-4 已加锁定位） | `sys_mlock` 逐页校验映射；未映射 `ENOMEM`，零长度 `EINVAL` |
| `madvise` (104) | 部分实现 | NORMAL/RANDOM/SEQUENTIAL/WILLNEED 返回 0；DONTNEED/未知建议 `EINVAL` |
| `sigprocmask` (123) | 语义实现 | 新增 `user_process_t.signal_mask`；投递前检查屏蔽位，fork 继承；SIGKILL/SIGSTOP 不可屏蔽 |
| `prlimit64` (126) | 只读快照 | `sys_prlimit64` 返回真实容量（栈 1MB、fd 16、AS 按 `mem_limit_pages`）；写限制明确 `EPERM` |

仍未实现、继续明确 `ENOSYS`：`vfork`(71)、`mremap`(125)、`set_robust_list`(109)、`rseq`(110)。没有用 `return 0` 冒充成功。

## 验证

- `user/apps/sys04b_test.c`：44 项断言，UP/SMP2 串口均 `[SYS04B] RESULT: PASS`。
- `tools/regress/gate64.py`：SYS-04b 探针加入 shell UP/SMP2 门禁。
- 全量门禁：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- `dup_test` 已把旧的 `link/readlink/mlock/madvise ENOSYS` 断言改为新语义，仍 `[DUP] RESULT: PASS`。

## 产物

- `gate64.log`：全量门禁输出。
- `serial-up.txt` / `serial-smp2.txt`：shell UP/SMP2 完整串口，含 44 项 `[SYS04B]` 断言。
- `desktop-smp2.ser`：桌面 SMP2 串口。
- `sha256.txt`：默认内核、`sys04b_test.elf`、gate 镜像哈希。

## 边界（不要过度解读）

1. `readlink` 只支持 ext2 快速符号链接（目标 ≤60 字节，存 `i_block`）；慢速链接未实现。当前也没有 `symlink` syscall 创建入口，探针只能验证普通文件/缺失路径的错误分支。
2. `mlock` 的“锁定”目前只验证范围已映射。P1-4 进程页换出尚未闭环，页本来就常驻；等换出落地后，必须在同一入口加锁定计数，不能保持 no-op。
3. `prlimit64` 只读是刻意选择：没有 fd/栈/内存硬限制执行器时，允许写回会制造假成功。需要真正的 `setrlimit` 语义时，先补执行器再放开写。
4. `sigprocmask` 已处理进程级屏蔽字；`sigaction` 的 `sa_mask` 仍未保存/在 handler 期间生效，属 SYS-04b 的剩余细分项。
5. `madvise` 的 DONTNEED 需要页回收/清零后端；当前明确 `EINVAL`，不是成功。
