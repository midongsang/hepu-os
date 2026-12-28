---
title: "修复证据：OPEN-FS-WRITE-01 ext2 整文件写路径 4K 块间接索引硬编码（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/ext2_64.c、kernel/shared/fs/ext2_algo.c
---

# 修复证据：`OPEN-FS-WRITE-01`（P2，4K 块下超 1,097,728 B 整文件写读回零）

## 1. 问题与根因

- `ext2_64_write_file_inner()` 在 4K 块下仍把间接索引单位写死为 256：`max_blocks = 12+256+65536+16777216`、一级间接界限 `12+256`、二级界限 `12+256+65536`，二级/三级索引按 `/256`、`%256` 计算。
- 共享读路径 `ext2_algo_read_data_block()` 与同文件 `ext2_64_write_file_offset_inner()` 均按 `ppb = block_size/4` 推导（4K 块 = 1024）。
- 因此 4K 块下 block 268 起，写入路径把它映射到 `inode.i_block[13]` 的双重间接（dbl=0,sing=0），读取路径却按一级间接 `inode.i_block[12][256]` 查询；值为 0 时按未映射零填充并返回成功，造成 `(12+256)*4096 = 1,097,728 B` 之后内容静默变零，`write_file_inner` 仍返回原 size。
- 影响范围：直接调用 `ext2_64_write_file` 的 64 位内核路径（accounts/notes/klog/registry/IME storage/hepu_fs64 等；当前这些调用缓冲区未超过阈值），以及未来任何整文件写大文件的调用方；用户态 `SYS_WRITE`/`SYS_PWRITE` 走 offset/VFS 路径，不在此次修复范围。
- 修复前 QEMU/OVMF 对照：`blocks=267/268` 通过，`269/1036/1037` 均写入/读取返回字节数成功但首个不一致偏移都是 `1097728`（block 268 起点），`RESULT FAIL fails=3`。见 `serial-prefix.txt`。

## 2. 修复内容

`kernel/arch/x86_64/ext2_64.c` 仅改 `ext2_64_write_file_inner()`：

- 引入 `uint32_t bs = ext2_block_size;` 与 `uint32_t ppb = bs / 4;`。
- `max_blocks` 改为 `uint64_t`：`12ULL + ppb + (uint64_t)ppb*ppb + (uint64_t)ppb*ppb*ppb`。
- 循环上界使用 `(uint64_t)b < max_blocks`；一级间接界限 `b < 12 + ppb`；二级间接界限 `b < 12 + ppb + ppb*ppb`；二级索引 `idx / ppb`、`idx % ppb`；三级索引 `idx / (ppb*ppb)`、`(idx % (ppb*ppb)) / ppb`、`idx % ppb`。
- 块偏移/写长/清零范围改用 `bs`；其余分配、FS-06 缩短回收与返回语义不变。

未修改 `ext2_64_write_file_offset_inner`、共享读路径、用户态 syscall 路径；未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `14bff57d` 干净副本只替换 `ext2_64.c` 做 64 位内核构建：`rc=0`、26 warnings/0 errors（与基线一致，`ext2_64.c` 无告警）、`hepu-kernel64.bin` 1,065,272 B，md5 `f0ff605eee92ea37a05f6c51eb4a81ad`。
- 功能验证使用临时 `wprobe` shell 命令（仅存在于 `/tmp` 验证副本与镜像，**未提交为产品代码**；补丁归档在 `shell64-wprobe.patch`），直接调用 `ext2_64_write_file` → `ext2_64_read_file` → `ext2_64_delete_file`，在 QEMU/OVMF（1024MB、SMP2、`-nic none`、串口 unix socket、ext2 块大小 4096）上逐字节比对 5 个边界：
  - 267 块 = 1,093,632 B：PASS
  - 268 块 = 1,097,728 B：PASS
  - 269 块 = 1,101,824 B（跨 block 268）：PASS
  - 1036 块 = 4,243,456 B（一级间接满）：PASS
  - 1037 块 = 4,247,552 B（跨入二级间接 block 1036）：PASS
  - 全部 `wr/rd` 等于请求字节数、`first=-1`、`del=0`，最终 `[WPROBE] RESULT: PASS fails=0`，串口 0 次 `PANIC/STACK SMASH/EXCEPTION`。见 `serial-fix.txt`。
- 负向对照：同一临时 `wprobe` 放入旧 `ext2_64.c` 内核，`blocks=269/1036/1037` 均在偏移 `1097728` 首次不一致，`RESULT: FAIL fails=3`；见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（控制字符已转可读 `?`）。
- `run_probe.py`：QEMU/OVMF 启动并发送 `wprobe` 的取证脚本（宿主路径按环境调整；`WRITE_IMGDIR`/`WRITE_RUN`/`WRITE_EXPECT` 控制）。
- `shell64-wprobe.patch`：临时 shell 命令补丁（仅验证夹具，不含产品改动；产品提交只含 `ext2_64.c`）。
- `build-summary.txt`：干净构建与两套 QEMU 结果摘要。

## 5. 状态与边界

- `OPEN-FS-WRITE-01` 已关闭（P2）；当前当轮新增开放项余 1 个 P1/P2（`OPEN-FS-PIPE-RACE-01`）+ 12 个 P3。
- 4K 块下 1,097,728 B 之后整文件写读恢复正确；未新增 ext2 大文件上限相关语义，不改用户态 `SYS_WRITE` 已走的 offset 路径。
- 未跑 32 位 QEMU、未上真机、未 push；未触碰工作区 drvupd WIP。