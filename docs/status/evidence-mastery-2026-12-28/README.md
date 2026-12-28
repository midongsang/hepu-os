# 源码掌握续读证据（2026-12-28，第二轮）

> 用户指令：“继续掌握”。本轮只读补读 64 位主线源码、更新掌握档案与开放项，**未改产品源码、未动未提交的 drvupd WIP、未重建镜像/未跑 QEMU**。
> 源码引用基于 `HEAD = 10bdc36c`（工作区 WIP 单独隔离，不计入结论）；`git diff --stat 43faa927..HEAD -- kernel user rootfs tools/gnu-efi tools/hepboot tools/build_uefi_dual.py tools/make_single_img64.sh` 仅显示 `kernel/arch/x86_64/Makefile` 1 行路径修正，其余运行时源码与该实跑基线一致。

## 1. 本轮补读清单与核实事实

| 区域 | 关键源码 | 核实结果 |
|---|---|---|
| 用户指针边界 | `kernel/arch/x86_64/user_access64.c:33,129,164,208` | 用户地址窗口固定 `[0x40000000, 0x80000000)`；`copy_from_user`/`copy_to_user` 按页校验 PTE 的 P/U 位，写路径要求 W=1；`ua_page_ok` 先按 VMA 调 `mm64_ensure_user_page` 补页；`copy_to_user` 写预检失败且地址在用户窗口内时逐页尝试 `vmm64_cow_break` 再重检（仅解除 COW，不放行普通只读页）；非法指针写 VGA 日志后返回 -1。`copy_from_user`/`copy_to_user` 对 `size==0` 返回 -1（调用方需自行处理零长度）。 |
| 用户态隔离与进程上限 | `user_process.c:134-138,242,272,1167-1182` | `HEPU_USER_ISOLATION` 默认 1（Makefile `-DHEPU_USER_ISOLATION=1`），ELF/代码页按隔离页表创建；`MAX_USER_PROCS=44`，`MAX_PROC64_SLOTS=64`；每进程页表包含内核高地址映射（监督位隔离）。 |
| 文件描述符表 | `syscall64_full.c:352,427-435` | `MAX_FILES=256`，`MAX_FD_TABLES=45`（44 个用户进程槽 + 1 个无槽回退表），`MAX_OPEN_DESCS=45*256`；每槽保存 256 个 fd 与 256B `g_cwd`。 |
| fd 读写/大文件写 | `fs_rw_sys.c:48-97,125-160` | `SYS_WRITE` 普通文件按 64KB 分块，优先 `vfs64_write_path`（后端 ext2 走 `ext2_64_write_file_offset`），否则 `ext2_64_write_file_offset`；单次偏移上限 0x7FFFFFFF。`SYS_PWRITE` 同样分块并做负偏移/上界防御。 |
| fork/exec 关键路径 | `syscall64_full.c:4080-4320,4362-4517` | `sys_fork` 在已映射用户态时克隆当前 CR3 的地址空间（`uaspace_fork_copy`）、复制 fd/凭据，子进程先挂起后快照；`HEPU_EXEC_MAX_ARGC=16`、每参数 256B 静态缓冲（`sys_execve_common` 上限，不是无限 argv）。 |
| 线程模型 | `uthread64.c:23,74` | `MAX_UTHREADS=64`，每线程槽 `uthread_t g_ut[64]`；调度/切换/退出均以槽位为界。 |
| VFS/ext2 | `vfs64.c:29-57`；`ext2_64.c:1529-1732,1746-1950`；`kernel/shared/fs/ext2_algo.c:173-235` | VFS 最多 8 个挂载点；ext2 共享算法按 `ppb = block_size/4` 索引；**全量写旧路径 `ext2_64_write_file_inner` 仍硬编码 256 指针/块**，与共享读算法不一致（新登记 `OPEN-FS-WRITE-01`）；偏移写路径 `ext2_64_write_file_offset_inner` 已于 `b062f287` 改为 `ppb`。 |
| socket/网络 | `socket64.c:81,1056,1101`；`net64.c:62-111`；`net64_dhcp.c:584-589` | 每 socket RX 缓冲 512KB，`kmalloc` 按需分配（非静态数组）；`DHCP_STATE_BOUND` 首次进入会调 `net64_postup_probe()`：ICMP 网关 + 固定 TCP `10.0.2.2:8081` 探测并忙等最多 3 秒（新登记 `OPEN-NET-PROBE-01`）。 |
| 认证边界 | `auth64.c:81-90,356,369,388` | SHA-256 单缓冲实现限制密码长度 `<=55`，`auth64_sha256` 对超长输入清零哈希，登录/注册入口也有 `>55` 拒绝检查。 |
| fork 调试痕迹 | `syscall64_full.c:4152-4172,4180-4182` | 每次 `fork()` 无条件向 VGA/串口打印 `[SYSCALL] fork()`、`[FORKDBG]` 及用户栈前 8 个 qword、CR3/pcpu 值（新登记 `OPEN-HYG-DEBUG-01`）。 |
| 运行时基线一致性 | `git diff --stat 43faa927..HEAD -- ...` | 与 `docs/status/evidence-verify-head-2026-12-28/` 实跑基线相比，运行时源码仅 `kernel/arch/x86_64/Makefile` 1 行路径修正；未重跑 QEMU，沿用该实跑证据并明确边界。 |

## 2. `OPEN-FS-WRITE-01` 的可复算索引差异

`ext2_64_write_file_inner`（`ext2_64.c:1567,1588,1609,1612-1613,1652-1655`）：
`max_blocks = 12 + 256 + 65536 + 16777216`，一级/二级/三级间接均匀按 256 计算；4K 块下 `ppb=1024`，而共享读路径 `ext2_algo_read_data_block`（`ext2_algo.c:173-235`）按 `pointers_per_block=1024` 查间接表。差异从 block 268 开始：

```
block 267: write_file_inner=('single', 255) -> read_algo=('single', 255) same_root=True
block 268: write_file_inner=('double', 0, 0) -> read_algo=('single', 256) same_root=False
block 269: write_file_inner=('double', 0, 1) -> read_algo=('single', 257) same_root=False
threshold bytes = (12+256)*4096 = 1,097,728
read block 268 -> single-indirect inode[12][256]=0 -> 共享读路径按未映射块零填充
```

- 写路径把 block 268 起写入 `inode.i_block[13]` 的双重间接第 0 槽；读路径把 block 268 当作一级间接 `inode.i_block[12][256]`，读到 0 后按 `ext2_algo_read_data_block` 语义零填充并返回成功，导致 >1,097,728 字节的文件内容静默变零，而 `write_file_inner` 仍返回 `size`（`ext2_64.c:1731`）。
- 影响范围：直接调用 `ext2_64_write_file` 的内核路径（auth/accounts/notes/klog/registry/IME storage/shell64/hepu_fs64 等，当前缓冲区均远小于阈值）；**用户态 `SYS_WRITE` 走已修正的 `ext2_64_write_file_offset` / VFS 偏移写，不在此路径**。属潜在数据损坏 API bug（P2），不是当前用户写文件主路径的已发生回归。

## 3. 本轮未覆盖（保持诚实）

- 未重跑 QEMU / OVMF 与镜像重建；运行时一致性仅由源码 diff 结论支撑，不等于本轮重新实跑。
- 未逐行读完 `syscall64_full.c` 剩余 150+ 个轻量 wrapper、`net64_tcp.c`/HTTP/TLS 状态机、`gfx64.c` 渲染主体、32 位内核/旧 hpdesk 栈。
- 未修改产品代码；新发现问题已按用户规则登记到 `docs/status/OPEN_BUGS.md` 并同步 `docs/planning/ROADMAP.md`。

> 第三批（同日“继续”：TCP/HTTP/TLS1.2/gfx64/syscall 分派）的独立取证见 [batch3-network-gfx-syscall.md](batch3-network-gfx-syscall.md)，其中登记 `OPEN-GFX-BB-01`。
>
> 第四批（同日“继续读和整理”：syscall 包装、fd/pipe/dup、信号、系统工具与权限闸门）的独立取证见 [batch4-syscall-fs-signal.md](batch4-syscall-fs-signal.md)，其中登记 `OPEN-FS-PIPE-RACE-01`（P2）、`OPEN-FS-NOFILE-01`、`OPEN-FS-AT-01`、`OPEN-SIG-FLAGS-01`、`OPEN-HYG-STATIC-01`、`OPEN-HYG-UNAME-01`。
>
> 第五批（系统设计文档 `docs/architecture/DESIGN.md` 全文 2402 行补读与设计—现状核验）见 [batch5-system-design-full-read.md](batch5-system-design-full-read.md)。
>
> 第六批（`docs/` 全量文件清点、583 个 Markdown 逐文件解析、文本/图片完整性校验与新登记 `OPEN-HYG-DOCIMG-01`）见 [batch6-docs-full-sweep.md](batch6-docs-full-sweep.md)。