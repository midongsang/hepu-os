---
title: OPEN-06 resident_data_probe 重启就绪、串口交叉与 ext2 瞬时读失败加固证据
status: verified
sys_version: 0.63.0
date: 2026-12-06
owner: kernel
---

# OPEN-06 数据探针重启就绪与 ext2 瞬时读失败加固

## 结论

`resident_data_probe.py` 的 restart/reboot 就绪判断不再依赖精确串口文本，改为 `service list` 里 `residentd active healthy` + 实际 `ping` 响应；`residentd` 去掉每个请求的串口打印，避免 AP 用户态输出与 BSP shell 的 `cat`/提示符交叉。

串口交叉修掉后，探针仍偶发暴露 ext2 瞬时失败：`logfill` 的 `SYS_LSEEK(SEEK_END)` 返回 -1、轮转 `rename` 失败导致 `.1` 未生成。给 `ext2_64_stat_ino` 补事务锁后，run64 又出现 `logstat` 请求被吞。直接原因是 `read_request()` 在 `SYS_READ<=0` 时仍无条件 `unlink` 请求文件，把一次瞬时读失败变成永久丢请求；改为读失败保留请求、下一轮重试，并把响应等待放宽到 15s 后，最终镜像 run71–run80 连续 10 次 PASS。

## 根因与修复

### 1. 串口输出交叉

reboot 后原探针等待 `[RESIDENT] start` + `[RESIDENT] data link ready`，但串口实际出现：

```text
[SERVICES] started: residentd (healthy)
[RES[SERVICES] late boot services started: 1
IDENT] start
```

精确子串永远不成立，而 `service status residentd` 已是 `active healthy`。另外 `residentd` 每处理一个请求就打印 `[RESIDENT] request <cmd>`，会插进 shell 的 `cat` 回显和提示符，出现 `ponsg tick=5`、`atush`、`epu@os:~$` 等污染，导致 `status` 响应 `None` 或 `logfill` 读到上一条 `logstat` 的旧响应。

修复：

- `user/apps/resident/resident.c`：删除每请求的 `puts("[RESIDENT] request ...")`；请求明细仍写 `/data/residentd.log`。
- `tools/regress/resident_data_probe.py`：新增 `service_resident_healthy()`、`wait_resident_ping()`；`ensure_resident(require_new=True)` 最多 25s 轮询 `service list`，healthy 后再用 `rm` + `write` + `cat` 实际 ping；新增 `clear_output()`，请求和两次 `logstat` 写入前先清空旧响应。

该阶段 run41–run50 连续 10 次 PASS，但 run51–run60 仍出现 run56/run58 两次失败，说明串口交叉之外还有底层 ext2 瞬时失败。

### 2. ext2 stat 无事务锁

`sys_lseek(SEEK_END)` 通过 `ext2_64_stat()` 取大小。`ext2_64_stat_ino` 原实现是 `lookup -> read_inode` 两段读且没有事务锁，可能与 create/delete/rename 的目录项读改写交叉。

修复：

- `kernel/arch/x86_64/ext2_64.c`：原 `ext2_64_stat_ino` 改为 `ext2_64_stat_ino_inner`，新增 `ext2_64_stat_ino` 包装，内部 `fs_lock_enter()/fs_lock_exit()`。
- `ext2_64_read_file`、`write_file_offset`、`create_file`、`delete_file`、`rename` 原本已有事务锁。

stat-lock 镜像 run61–run65 为 4 PASS / 1 FAIL，run64 仍失败。

### 3. `read_request()` 无条件 unlink

run64 串口里 `residentd` 的 tick 一直推进，服务 `active healthy`，但 `logstat` 没有响应，`/data/resident.out` 始终不存在。说明不是 daemon 卡死，而是请求文件被读空/读失败后删掉。

原逻辑：

```c
long n = sc6(SYS_READ, fd, buf, sizeof(buf) - 1, ...);
sc6(SYS_CLOSE, fd, ...);
sc6(SYS_UNLINK, PATH_REQ, ...);   /* 无条件删除 */
if (n <= 0) return 0;
```

`hepu_fs_read()` 底层 `ext2_64_read_file()` 瞬时返回 -1 时，`SYS_READ` 为 -1；`read_request` 把它当“空请求”，但文件已被删除，请求永久丢失。

修复：

- 只有 `n > 0` 才 `unlink(PATH_REQ)`；`n <= 0` 保留文件，下一轮重新 open/read。
- `resident_data_probe.py` 的 `wait_for()` 默认超时从 8s 放宽到 15s，给下一轮重试留窗口。

## 实测

最终镜像 `/tmp/hepu64_statlock2.img`，`--smp 2`，内核 1,350,488 字节、resident ELF 10,160 字节。

- `resident_data_probe.py` run71–run80：连续 10 次 PASS。
  - 每次初始 `logstat`：`log=215 old=-1`。
  - 每次 `logfill:120`：`filled 120 fail=0 err=0`。
  - 每次轮转后 `logstat`：`log=1733 old=8211`，`ls /data` 可见 `residentd.log.1`。
- `resident_service_probe.py --mode lifecycle`：PASS（start/stop/restart/stop，shell 存活）。
- `bash tools/gate64.sh`：PASS（UP shell、SMP2 shell、SMP2 desktop）。
- `bash tools/gate_p15.sh`：PASS（cfg persistence + data write + fsck --fix + accounts/group registry + host e2fsck）。
- 32 位 `make -B -j4`：exit 0，`build_v250/hepu-kernel.bin` 4,098,689 字节。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- 64 位内核 bin 1,350,488 / 分区上限 1,376,256，余量 25,768 字节。

## 残余风险

- `read_request` 修复的是“瞬时读失败不要吞请求”，不是 ext2/IDE 读失败的根因；底层仍可能瞬时返回 -1，只是请求会保留并重试。
- `log_line` 的 3 次整行重写仍可能全部失败并置 `g_log_error=7`；`rotate_log` 的 `rename` 失败仍会退化为删除当前日志。
- `hepu_fs_open()` 用 `ext2_64_read_file(..., 0)` 取初始大小，失败时置 0，仍无法区分“空文件”和“瞬时失败”。
- 串口仍无全局 console 锁；`[RESIDENT] tick` 每 2 秒打印，长命令输出理论上仍可能交叉。
- 数据链路仍是最小文件轮询 IPC；无 fsync、并发/认证。

## 证据文件

`raw/`：

- `data-final-10x.txt`：run71–run80 的初始/轮转后 `logstat`、`logfill` 结果。
- `data-10x.txt`：串口交叉修掉后的 run41–run50。
- `transient-failures.txt`：run56/58/64 的失败摘要与定位。
- `pre-fix-failures.txt`：run24/27/28 的串口交叉失败诊断。
- `lifecycle.txt`、`gate64.txt`、`gate-p15.txt`、`build32.txt`、`sizes.txt`、`final-gates.txt`。
- `code-diff.txt`：本轮探针与 resident 改动；`code-diff-final.txt`：最终 stat-lock、请求保留与文档改动全量 diff。

## 代码位置

- `tools/regress/resident_data_probe.py`：`ensure_resident()`、`wait_resident_ping()`、`clear_output()`、`wait_for()`。
- `user/apps/resident/resident.c`：请求循环去掉串口打印；`read_request()` 读失败保留请求。
- `kernel/arch/x86_64/ext2_64.c`：`ext2_64_stat_ino` 事务锁包装。
