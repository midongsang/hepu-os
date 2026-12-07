# OPEN-05：64 位 logd 尾部游标恢复、O_TRUNC 与 fsync（证据）

日期：2026-12-07。基线 HEAD：`c4a8cae docs(open05): record 64-bit syslog and unified syscall 240`。

## 结论

64 位 `logd` 补齐了 32 位已有的三条掉电保护：

1. **启动清游标**：`event_log` 每次启动 seq 从 1 重计，`kernel_main_64.c` 在 ext2 就绪后无条件删除 `/var/log/hepu/.cursor`，避免上一轮游标把本次启动早期事件跳过。此前删除被包在 `event_log_save() >= 0` 分支里，save 失败时不清，已修正。
2. **写后 fsync**：`write_whole()` 写完日志或游标后调用 `SYS_FSYNC(234)`，成功才返回。64 位块层是写穿（`blk_cache_write` 直写，`ide64_write_sectors` 每次写后发 `FLUSH CACHE`），`ide_ext2_sync()` 因此是幂等的 0；`SYS_FSYNC` 是 ABI 对齐和显式屏障，不是新的脏块缓存层。
3. **尾部游标恢复**：读 `.cursor` 后扫描当日日志最后一个 `# boot` 之后的行首 8 位 seq；若日志尾部 seq 大于游标，把 `after` 抬到该 seq。整文件重写时旧尾不是换行会补 `\n`，避免新条目粘在半行；游标为 0 时先写 `# boot` 会话头。

另外 64 位 `open(O_TRUNC)` 原先只创建不截断，新内容比旧文件短会留下旧尾巴。`fs_do_open()` 现在在 `O_TRUNC` 时先删旧 inode 再 create；`logd.c` 的日志/游标重写都带 `O_TRUNC`。64 位 ext2 没有独立 truncate，这是当前可用的整文件截断方式，代价是 inode 变化、写中途掉电会丢旧文件（边界见下）。

## 代码改动

| 文件 | 改动 |
|---|---|
| `user/apps/logd/logd.c` | `LOGD_O_TRUNC`；`write_whole()` 带 `O_TRUNC` 并在 close 前 `SYS_FSYNC(234)`；新增 `scan_log_line()`/`recover_cursor_from_log()`；游标为 0 且拉到事件时写 `# boot`；旧尾非换行补 `\n`；串口新增 `read=<cursor_before> recover=<recovered>` |
| `kernel/arch/x86_64/syscall64_full.c` | 新增 `wrap_fsync()`，注册 `[SYS_FSYNC] = wrap_fsync`；先用 `fs_fd_snapshot()` 校验 fd 已打开，再调用 `ide_ext2_sync()` |
| `kernel/arch/x86_64/fs_open_sys.c` | `FS_O_TRUNC 0x200`；已有文件带 `O_TRUNC` 时先 `ext2_64_delete_file()` 再 create |
| `kernel/kernel_main_64.c` | 启动清 `.cursor` 移出 `event_log_save` 成功分支，改为无条件执行 |
| `kernel/arch/x86_64/shell64.c` | `HEPU_LOGD64_PROBE` 下新增 `logd-recover`、`logd-trunc` 验收命令 |
| `kernel/arch/x86_64/Makefile` | `LOGD64_PROBE=1` 时定义 `HEPU_LOGD64_PROBE` |

## QEMU 验收

### 1. 正常远程 syslog（发布构建）

构建：`make -C user -B -j4`、`make -C kernel/arch/x86_64 -B -j4`、`tools/make_single_img64.sh`，均 rc=0。

串口：

```text
[LOGD-SYSLOG] config=10.0.2.2:514 newest=0x17
[LOGD] consumed=1 wrote=/var/log/hepu/2026-12-07.log bytes=105 last_seq=23 read=0 recover=0 remote=1/0
[LOGD-SYSLOG] logd rc=100
```

`net_sim` 采集：

```text
<14>00000023 0000000000000257 INFO  syslog       pid=0 code=1 remote syslog probe
```

盘上：`.cursor=23`；日志 105 字节，首行 `# boot 2026-12-07 18:39:40`，探针行只有一次；`syslog.conf=10.0.2.2 514` 13 字节。

### 2. 同盘二次启动：启动清游标

同一镜像第二次启动后跑 `logd`：

```text
[LOGD] consumed=16 ... last_seq=16 read=0 recover=0 remote=0/1
```

`read=0` 是启动清游标后的预期值，随后从本次启动 seq 1 开始消费 16 条；日志保留上一轮 `# boot` 和探针行，再追加本轮 `# boot` 与事件，未出现跨启动漏事件。

### 3. 尾部游标恢复探针

`LOGD64_PROBE=1` 构建，`logd-recover` 先写 `# boot` + `00000600` 假事件、`.cursor=1`，再执行 `logd`：

```text
[LOGD] consumed=0 wrote=... bytes=0 last_seq=22 read=1 recover=600 remote=0/0
[LOGD-RECOVER] logd rc=100
```

盘上 `.cursor` 仍为 1，日志仍只有假 `# boot` + `600` 两行；说明恢复只抬内存游标，没有新事件时不写盘。

### 4. O_TRUNC 截断探针

`logd-trunc` 写最后 seq=5 的假日志、8 字节旧游标 `00000001`，再执行 `logd`：

```text
[LOGD] consumed=16 wrote=... bytes=1441 last_seq=21 read=1 recover=5 remote=0/0
[LOGD-TRUNC] logd rc=100
```

盘上 `.cursor=21`，文件大小 2 字节；旧 8 字节 `00000001` 没有留下尾部，证明 `O_TRUNC` 生效。

### 5. 64 位门禁

第一次运行 desktop marker missing（`GATE64: FAIL: desktop marker missing`），原镜像立即重跑通过；这是既有桌面/SMP2 flake，不是本轮改动。重跑结果：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

`python3 tools/check_docs.py`：warns=0 errors=0。

## 边界

- 64 位 `write_whole()` 仍是**整文件重写**，不是 32 位的流式 append；旧文件只读前 4KB（`LOGD_OLD_BUF`），超长部分会被截掉。新条目优先，日志文件不是无限增长。
- `O_TRUNC` 用“删旧 inode + create”实现，不是原地截断；重写过程中掉电可能丢旧文件。它解决的是“旧尾巴残留”，不提供单文件事务。
- fsync 是全 ext2 写穿路径的显式屏障，`wrap_fsync` 会拒绝未打开的 fd；日志/游标仍是两次独立写，`write_whole` 先写日志再 `write_cursor`，掉电最多重放最后一批（at-least-once），不是原子提交。
- 启动清 `.cursor` 是无条件调用；无盘时 `ext2_64_delete_file` 返回失败，不影响启动。
- `logd-recover`/`logd-trunc` 只在 `LOGD64_PROBE=1` 探针构建中存在，发布构建不编入。
