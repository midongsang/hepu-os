---
title: "修复证据：OPEN-FS-AT-01 fstatat 忽略 dirfd 与 flags 校验（2026-12-29）"
status: active
sys_version: 0.69.1
updated: 2026-12-29
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c, kernel/arch/x86_64/fs_stat_sys.c
---

# 修复证据：`OPEN-FS-AT-01`（P3，`sys_newfstatat` 忽略 dirfd 与 flags）

## 1. 问题与根因

- `HEAD` 中 `sys_newfstatat()` 只判断 `flags & 0x1000` 就无条件 `sys_fstat(dirfd)`，其余路径一律 `sys_stat(path)`：非 `AT_EMPTY_PATH` 的相对路径不按 `dirfd` 拼接，而是查询进程 cwd；`AT_EMPTY_PATH` 与非空路径组合也被错误当成 `fstat(dirfd)`；未知 flags 静默接受；坏路径错误码与空路径错误码不统一。
- 未修对照 QEMU/OVMF 实测：打开 `/data/atprobe_a` 为 dirfd、cwd 切到 `/data/atprobe_b`（两边同名 `rel` 分别 123/456 字节），`fstatat(dirfd, "rel")` 返回 456 字节（cwd 文件）而非 123 字节；`EMPTY_PATH`+非空路径返回目录 stat；未知 flags 被接受；无效 dirfd 仍返回 0；`bad path` 返回 -1；`empty path` 返回 -1，共 `FAIL count=8`，见 `serial-prefix.txt`。

## 2. 修复内容

- `kernel/arch/x86_64/fs_stat_sys.c` + `fs_sys.h`：抽出 `sys_stat_kernel_path(const char *kp, void *statbuf)`（内核已归一化路径直接解析/填 stat 并写用户缓冲），`sys_stat()` 先 `copy_user_path` 再调用它；行为/错误码保持与旧 `sys_stat` 一致，供 fstatat dirfd 分支复用。
- `kernel/arch/x86_64/syscall64_full.c` 的 `sys_newfstatat()`：
  - 保留 `statbuf` 窗口校验；仅允许 flags `AT_SYMLINK_NOFOLLOW(0x100)`、`AT_NO_AUTOMOUNT(0x800)`、`AT_EMPTY_PATH(0x1000)`，未知位返回 `EINVAL(-22)`。
  - 先用 `copy_str_from_user` 读取路径（避免空路径被 `copy_user_path` 误报 EFAULT）：空路径且带 `AT_EMPTY_PATH` 走 `sys_fstat(dirfd)`，否则返回 `ENOENT(-2)`；空路径时 `path==NULL`/拷贝失败返回 `EFAULT(-14)`。
  - 绝对路径或 `dirfd==AT_FDCWD(-100)` 沿用 `sys_stat(path)` 的 cwd/绝对路径归一化；真实 dirfd 相对路径用 `sys_fd_path_copy()` 取 fd 路径，拼成绝对路径后经 `fs_resolve_user_path()` 归一化，再调用 `sys_stat_kernel_path()`；无效/非根 dirfd 返回 `EBADF(-9)`。
  - 说明：当前 VFS/ext2 stat 不跟随最终符号链接，`AT_SYMLINK_NOFOLLOW` 被接受且语义与现状一致；未新增慢速/一般符号链接跟随能力。
- 未改 `fs_stat_sys.c` 的字段填充/布局，未改其他 syscall，未触碰工作区 drvupd WIP。

## 3. 验证

- 基线 `cb08f3c0` 干净 `git archive HEAD` 副本 `/tmp/hepu-at-verify` 应用补丁：64 位内核 `rc=0`、26 warnings/0 errors、`hepu-kernel64.bin` 1,066,168 B（md5 `c5a5ee4c37b4015468517377cf4cadd7`）；用户态 `rc=0`、3 warnings/0 errors；gnu-efi/hepboot UEFI `rc=0`。
- 临时探针 `at_probe.c`（仅存在于 `/tmp` 验证树与镜像，**非产品提交**）QEMU/OVMF 1024MB SMP2 `-nic none`：
  - `AT_FDCWD` 相对 stat 命中 cwd 456B；dirfd 相对 stat 命中 dirfd 123B，mode/ino 正确；
  - `AT_SYMLINK_NOFOLLOW`、`AT_NO_AUTOMOUNT`、`AT_EMPTY_PATH`+非空路径均命中 dirfd 123B；`AT_EMPTY_PATH`+空路径返回目录 mode；空路径无 `AT_EMPTY_PATH` 返回 -2；
  - 未知 flags 返回 -22、无效 dirfd 返回 -9、dirfd `..` 归一化返回 123B、绝对路径忽略 dirfd 返回 456B、坏路径指针返回 -14；
  - `[AT-PROBE] RESULT: PASS`、退出码 0、0 fault。
- 负向对照：同一探针在干净重建 `HEAD` 源码对照内核（md5 `6662567625b3b21420c8fb329a3ef4e1`）上输出 `RESULT: FAIL count=8`（dirfd rel/SYMLINK_NOFOLLOW/NO_AUTOMOUNT/EMPTY_PATH nonempty 大小错误、empty-without-flag=-1、unknown flags=0、bad dirfd=0、bad path=-1），退出码 1、0 fault，见 `serial-prefix.txt`。

## 4. 证据文件

- `serial-fix.txt` / `serial-prefix.txt`：修复后与未修对照完整串口文本（CR/控制字符已清洗）。
- `run_probe.py`：QEMU/OVMF SMP2 启动并执行 `/bin/at_probe.elf` 的取证脚本（`AT_IMGDIR`/`AT_RUN`/`AT_EXPECT` 控制）。
- `at_probe.c`：用户态 fstatat dirfd/flags 探针源码（临时夹具，未纳入产品代码）。
- `at-fix.diff`：`HEAD` 到修复版本的三文件差异（不含工作区 drvupd WIP）。
- `build-summary.txt`：干净构建、镜像与两套 QEMU 运行摘要。

## 5. 状态与边界

- `OPEN-FS-AT-01` 已关闭（P3）；关闭后 2026-12-28 分区实际余 0 个 P1/P2 + 9 个 P3（含 1 个 drvupd WIP 旁路项 `OPEN-HYG-STATIC-DRVUPD-01`）。
- 验证仅覆盖 64 位内核 QEMU/OVMF SMP2 静态用户态探针的普通文件/目录及上述 flags；未覆盖符号链接目标跟随、自动挂载 flags 实际语义、超长拼接路径、32 位内核/真机/未 push。
- 主工作区 `syscall64_full.c` 中用户未提交的 drvupd WIP 保持未暂存未提交。
