---
title: SYS-04a POSIX 高频语义证据
status: active
sys_version: 0.63.0
updated: 2026-12-02
owner: status
source_of_truth: kernel/arch/x86_64/syscall64_full.c
---

# SYS-04a：chdir / 相对路径 / fcntl / dup 共享 offset

## 结论

`SYS-04a` 已关闭。64 位内核在 `-smp 1` 与 `-smp 2` 下均通过 `user/apps/dup_test.c` 的
`[DUP] RESULT: PASS`，全量 `tools/gate64.sh` 为 `GATE64: PASS`（UP/SMP2 文本 shell +
SMP2 桌面）。

运行证据：

- `serial-smp1.txt`：UP 完整串口，含 `dup shared offset = 1`、`getcwd /bin = 1`、
  `open relative from /bin = 1`、`chdir .. = 0`、`chdir file ENOTDIR = -20`、
  `chdir missing ENOENT = -2`、`[DUP] RESULT: PASS`。
- `serial-smp2.txt`：SMP2 同一组断言，结论同上。
- `gate64.log`：全量门禁输出，三段均为 PASS。
- `dup_test.c`：本轮测试源码副本（与 `user/apps/dup_test.c` 一致）。
- `sha256.txt`：内核、测试 ELF、镜像与门禁镜像哈希。

## 改了什么

### 1. 每进程槽位 cwd + 统一相对路径解析

- `syscall64_full.c` 新增 `g_cwd[MAX_FD_TABLES][256]`，按 `fd_table_index()` 的用户进程
  槽位隔离；`syscall_fd_table_reset(slot)` 在槽位释放时把 cwd 复位到 `/`。
- `copy_user_path()` 仍是所有 64 位路径类 syscall 的唯一入口；新增
  `fs_resolve_user_path()`：
  - 绝对路径直接归一化；
  - 相对路径拼 `cwd + "/" + path`；
  - 消掉 `.`、`..` 与重复 `/`；根目录的 `..` 保持 `/`；
  - 结果超 256 字节返回失败，不静默截断。
- 因此 `open/stat/unlink/mkdir/rmdir/execve/chmod/chown` 等不需要各自再写一遍相对路径。
- `sys_chdir()`：`copy_user_path` 后先用 `vfs64_lookup()` 校验 `VFS_DIR`，未挂载/未命中
  再回退 `ext2_64_stat()`；目录不存在回 `-ENOENT`，存在但不是目录回 `-ENOTDIR`。
- `sys_getcwd()`：从 cwd 槽位读真实路径；缓冲不足回 `-ERANGE`，用户指针失败回 `-EFAULT`。

### 2. fcntl 的 FD_CLOEXEC / O_NONBLOCK

- `sys_file_t` 新增 `fd_flags` 与 `status_flags`。
- `F_GETFD` 返回 `FD_CLOEXEC` 位；`F_SETFD` 只接受 `FD_CLOEXEC`，其它位回 `-EINVAL`。
- `F_GETFL` 返回访问模式 + `O_NONBLOCK`；`F_SETFL` 只接受 `O_NONBLOCK`，其它位回
  `-EINVAL`，不假装支持没有运行时语义的 flag。
- `dup/dup2/fcntl(F_DUPFD)` 生成的新 fd 按 POSIX 清掉 `FD_CLOEXEC`；`dup3(O_CLOEXEC)`
  显式置位。
- 边界：当前 `execve` 是“创建新进程”的 spawn 语义，新进程不继承父 fd 表，因此
  `FD_CLOEXEC` 没有实际可关闭的继承 fd；本轮只保证 flag 的 set/get/dup 清位语义，不伪造
  exec 关闭动作。`O_NONBLOCK` 当前只作为状态位保存，文件读写路径本身没有会阻塞等待的
  后端，所以没有额外的行为分叉。

### 3. dup 共享 open file description offset

- 新增 `open_desc_t`（`used/refs/offset`）与 `g_open_descs[MAX_FD_TABLES * MAX_FILES]`。
- `sys_file_t` 新增 `desc` 下标；`fs_fd_alloc()` 分配 desc，`fs_fd_release()` 减引用，
  最后一个 close 释放。
- `fs_fd_snapshot()`/`fs_fd_set_offset()`/`sys_lseek()` 都读写 desc 的 offset，不再读写
  fd 表项内的旧 `offset` 镜像字段。
- `fd_dup_to()` 复制 fd 表项后对同一个 desc 加引用；覆盖已占用 `newfd` 时先释放原 desc，
  避免引用泄漏。`dup/dup2/dup3/F_DUPFD` 共享同一个读位置。

## 验收断言

`dup_test` 本轮新增/修改的断言：

- `dup shared offset = 1`：读旧 fd 1 字节后，新 fd 的 `SEEK_CUR` 为 1。
- `dup3 O_CLOEXEC = 12` 且 `dup3 cloexec flag = 1`。
- `fcntl F_SETFD(1) = 0`、`F_GETFD cloexec = 1`、`F_SETFD(0) = 0`。
- `fcntl F_SETFL O_NONBLOCK = 0`、`F_GETFL nonblock = 2048`、`F_SETFL(0) = 0`。
- `chdir /bin = 0`、`getcwd /bin = 1`、`open relative from /bin = 1`。
- `chdir .. = 0`、`getcwd / = 1`。
- `chdir file ENOTDIR = -20`、`chdir missing ENOENT = -2`。

## 复跑方式

```bash
# 1) 构建 64 位内核与用户程序
make -C kernel/arch/x86_64 -j4
make -C user -j4

# 2) 生成镜像
HEPU_IMG=/tmp/hepu64_sys04.img HEPU_BUILD_DIR=/tmp/hepu64_sys04_build \
  bash tools/make_single_img64.sh

# 3) 进 pre-desktop serial shell，执行 dup_test
#    （可用 tools/regress/gate64.py 的 boot_common + Serial 自建脚本）
exec /bin/dup_test.elf

# 4) 全量门禁
HEPU_GATE_RUNDIR=/tmp/hepu64_gate_sys04 \
HEPU_GATE_IMG=/tmp/hepu64_gate_sys04.img \
HEPU_GATE_BUILD=/tmp/hepu64_gate_build_sys04 \
  bash tools/gate64.sh
```

## 边界

- cwd 按 `user_process` 槽位隔离，不是按完整 task/线程隔离；fork 子进程与父进程共享同一
  槽位时，`chdir` 会互相可见。这与当前 fd 表按槽位隔离的既有架构一致，未在本轮改成
  每 task cwd。
- `execve` 仍是 spawn 语义，子进程 cwd 默认 `/`；shell 的 `exec` 路径已在 `sys_execve`
  入口解析成绝对路径，所以外部命令文件本身不受影响，但子进程内部的相对路径不继承父 cwd。
- `copy_user_path` 的统一归一化会改变路径字符串的原始形态（如 `/a//b` 变 `/a/b`）；依赖
  原始字符串的后端（目前没有）需要另行适配。
- `sys_lseek(SEEK_END)` 仍沿用既有实现的 `newpos = cur` 行为，本轮没有补真实文件大小；
  这是 SYS-04a 之外的既有缺口，未冒充已修。
