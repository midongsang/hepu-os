---
title: OPEN-06 residentd SEEK_END / rename / 日志轮转证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 residentd 底层文件语义与日志轮转

## 结论

本轮把 residentd 依赖的三个底层语义补齐，并修掉 `meminfo` 的页数单位：

- 64 位 `SYS_LSEEK SEEK_END` 不再是“返回当前位置”的占位实现，而是对 ext2 路径读取 inode `i_size`，返回真实文件尾；
- `SYS_RENAME` 从固定返回 -1 改为接 `ext2_64_rename`，相对路径先按当前进程 cwd 归一化；
- residentd 日志追加改为 `open -> lseek(SEEK_END) -> write`，当前日志达到 `LOG_MAX=8192` 时执行一代轮转：
  `unlink residentd.log.1` -> `rename residentd.log -> residentd.log.1` -> 重新创建 `residentd.log`；
  rename 失败时退化为 unlink 当前日志，保证 daemon 还能继续写；
- 新增 `logfill:<n>` 诊断命令（n 上限 200），连续写 n 条填充日志，用于稳定触发 8192 字节阈值；
- `meminfo` 的括号页数由“pmm64 返回的字节数”改为字节数除以 4096。

端到端结果：

- `resident_data_probe.py` 连续 3 次 PASS；
- `logstat` 在 fresh boot 返回 `log=215 old=-1`，说明 `SEEK_END` 已返回真实大小（旧占位实现会返回 0）；
- `logfill:120` 返回 `filled 120 fail=0 err=0`，轮转后 `logstat` 返回 `log=1733 old=8211`，`ls /data` 同时看到 `residentd.log` 与 `residentd.log.1`；
- `meminfo` 显示 `Total: 1023 MB (262112 pages)`、`Used: 59 MB (15248 pages)`、`Free: 964 MB (246864 pages)`；
- `resident_service_probe.py --mode lifecycle`、`gate64`、`gate_p15`、32 位 `make -B -j4`、`check_docs` 全 PASS。

## 改动点

### `kernel/arch/x86_64/syscall64_full.c`

`sys_lseek`：

- `SEEK_SET` / `SEEK_CUR` 保持原有锁内读改写；
- `SEEK_END` 分两阶段：锁内复制 fd 路径并记录 `desc`、`is_pipe`，释放锁；管道直接 -1；调 `ext2_64_stat(path, &size, &isdir)` 取 `i_size`；`size + offset` 用 `__builtin_add_overflow` 防溢出并限制在 `0..0x7FFFFFFF`；重新持锁复核 fd 仍有效、`desc` 与路径未变，才写回 offset；
- 回写前复核是为了防止查询 ext2 期间 close/reopen 把偏移写到新文件上。

`sys_rename`：

- `copy_user_path` 拷入两个路径；
- `fs_resolve_user_path` 按当前进程 cwd 归一化为绝对路径；
- 调 `ext2_64_rename`，返回码按本文件文件 syscall 口径简化为 `0` / `-1`。

### `user/apps/resident/resident.c`

- `log_size()` 改为 `open` + `lseek(0, SEEK_END)`；
- `rotate_log()` 先删 `.1`，再 rename 当前日志，失败则 unlink 当前日志；
- `log_line()` 达到阈值先轮转再写；`g_log_error` 记录 1..6 的内部错误码；
- `logstat` 返回 `log=<当前字节数> old=<.1 字节数>`，缺失为 `-1`；
- `logfill:<n>` 返回 `filled <n> fail=<失败条数> err=<首个错误码>`；
- `echo:<text>` 的请求日志记录完整 `req`，轮转测试可用正常请求推进日志。

### `kernel/arch/x86_64/shell64.c`

`meminfo` 的 `total` / `used` / `free` 页数改为 `/ 4096`。

## 验证矩阵

| 项目 | 结果 |
|---|---|
| `resident_data_probe.py` run 1 | PASS（`log=215 old=-1` -> `log=1733 old=8211`，`residentd.log.1` 存在） |
| `resident_data_probe.py` run 2 / run 3 | PASS |
| `resident_service_probe.py --mode lifecycle` | PASS（start/stop/restart/stop，shell alive） |
| 64 位 `gate64` | PASS（serial shell UP/SMP2 + desktop SMP2） |
| `gate_p15` | PASS（cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck） |
| 32 位 `make -B -j4` | PASS（exit 0，`build_v250/hepu-kernel.bin` 4,098,657 字节） |
| `check_docs.py` | PASS（warns=0 errors=0） |

## 明确边界

- `SEEK_END` 只对 ext2 路径有效；管道返回 -1；`/dev/*` 设备节点、已 unlink 但仍打开的 fd 不能查 size；跨 VFS 后端的 lseek 未覆盖。
- `SYS_RENAME` 只走 `ext2_64_rename`，不更新 VFS 内存树；目标已存在时 ext2 返回冲突，syscall 统一 -1；未做跨挂载点/目录类型/权限语义验证。
- 日志轮转只保留一代 `.1`：下一次轮转会删掉旧 `.1`；rename 失败时退化为 unlink 当前日志，会丢当前日志内容；没有 fsync、轮转计数、跨午夜/容量策略；日志行缓冲 192 字节。
- `logfill` 是诊断钩子，不是通用日志 API；正常请求路径不应依赖它。
- 调试期 `logfill:120` 曾出现一次单行写失败（`fail=1`）；补 `err` 诊断码后连续 3 次 `fail=0`，未再复现。该偶发失败未完全归因，按残余风险保留。
- 数据链路仍是文件轮询、单请求串行、无认证/权限隔离；`service status healthy` 只表示线程/用户进程存活，不表示最后请求已处理。

## 复现命令

```bash
cd /home/user/Doubao/chats/38452875115179010/hepu-os
make -C kernel/arch/x86_64 -j4
make -C user -j4
HEPU_IMG=/tmp/hepu64_lseek_final3.img \
HEPU_BUILD_DIR=/tmp/hepu64_lseek_final3_build \
bash tools/make_single_img64.sh
# 手工补 P2 LBA472000/16384、P3 LBA488500/30000、类型 0x83

export QEMU64=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2/usr/bin/qemu-system-x86_64
export QEMU_DATADIR=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/datadir
export QEMU_MODULE_DIR=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu/qemu
export LD_LIBRARY_PATH=/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2/usr/lib/x86_64-linux-gnu:/home/user/Doubao/chats/38452875115179010/.toolchain/pkg/root2/lib/x86_64-linux-gnu

python3 tools/regress/resident_data_probe.py \
  --img /tmp/hepu64_lseek_final3.img --smp 2 \
  --workdir /tmp/resident-data-lseek9
```

## 原始证据

`raw/`：

- `probe-pass-1.log` / `probe-pass-2.log` / `probe-pass-3.log`：三次 PASS；
- `logstat-before.txt` / `logstat-after.txt` / `ls-after-rotate.txt`：SEEK_END 与轮转结果；
- `residentd-log.txt` / `residentd-log.1.txt`：轮转后当前日志与 `.1`；
- `meminfo-before-stop.txt`：页数单位修复后的输出；
- `response-logfill_120.txt`、`service-status.txt`、`qemu.log`；
- `build64.log`、`build-user.log`、`build-img.log`、`gate64.log`、`gate_p15.log`、`build32.log`、`lifecycle.log`。
