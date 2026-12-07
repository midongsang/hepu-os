# OPEN-05 P2b：事件墙钟 ABI 与按条目日期落盘

日期：2026-12-08
范围：在既有 64 位整文件重写 + 两阶段提交、32 位流式 append 之上，为事件追加墙钟字段并让 32/64 位 `logd` 按条目日期分组落盘；不改变 `rename` 覆盖语义，不把 64 位 `logd` 改成 append。

## ABI

`event_log_entry_t` 末尾追加：

```c
uint32_t wall_date;    /* YYYYMMDD, RTC 本地时间, 0=未知 */
uint32_t wall_time;    /* HHMMSS, RTC 本地时间, 0=未知 */
```

原有字段偏移不变。32 位结构为 192 B，64 位为 200 B；`user/ulib.h`、`logd32.c` 的 `ev32_t` 均有编译期尺寸断言。平台钩子 `event_log_platform_wall_date()` 分别在 `kernel/drivers/rtc.c`、`kernel/arch/x86_64/rtc64.c` 实现；`event_log_write()` 在进入环锁前盖章，避免持锁访问 RTC。

## 路径决定

日志路径统一为 `/var/log/hepu/YYYYMMDD.log`（例如 `20261208.log`）。这是有意的 P2b 变更，不是临时偏差：

- 32/64 位 `dated_path()` 都按 `YYYYMMDD` 生成；
- P1 的 `logd-recover`、`logd-trunc`、`logd-atomic`、`logd-atomic-tmp` 探针已同步改到新路径；
- 旧格式 `YYYY-MM-DD.log` 历史文件不会被新进程按同一日期路径续写，迁移/兼容未做，已在设计文档登记。

## 分组逻辑

- 64 位 `flush_log_group()` 每个日期组独立执行 `atomic_log_recover()`、读取旧文件、合并新条目、`write_log_atomic()`；同一批跨午夜先落旧组，再切新组。
- 32 位 `append_whole()` 按日期组追加；切组时先落旧组，再对新组 `repair_tail()` 处理掉电半行。
- RFC5424 时间戳优先使用条目自带 `wall_date/wall_time`，缺失才回退启动 `tm`。

## 验收结果

### 64 位正常远程路径

镜像 `/tmp/hepu64-p2b-release.img`（门禁用同一镜像）。串口：

```text
[LOGD] consumed=1 wrote=/var/log/hepu/20261208.log bytes=105 last_seq=23 read=0 recover=0 remote=1/0
```

采集端：

```text
[net_sim] SYSLOG 5514->514 <14>1 2026-12-08T01:22:31+08:00 hepu-os logd - - - 00000023 000000000000028b INFO  syslog       pid=0 code=1 remote syslog probe
```

盘上 `20261208.log` 105 B、`.cursor=23`。

### 64 位跨日探针

探针镜像上用 `logd-wall` 造两条事件（2026-12-07 23:59:59 / 2026-12-08 00:00:01）。串口：

```text
[LOGD] consumed=2 wrote=/var/log/hepu/20261208.log bytes=198 last_seq=24 read=0 recover=0 remote=0/0
[LOGD-WALL] logd rc=100
```

盘上：

```text
20261207.log  72 B  -> 00000023 ... old day entry
20261208.log  99 B  -> # boot 2026-12-08 01:24:06 + 00000024 ... new day entry
.cursor=24
```

`20261208.log.tmp` / `20261207.log.tmp` 的零 inode 项是 rename 删除后留下的目录槽，不是残留文件内容。

### 32 位正常路径与远程

探针构建 + QEMU `-rtc base=localtime`。串口关键行：

```text
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/20261208.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=0/0
[LOGD32] consumed=1 batches=1 path=/var/log/hepu/20261208.log bytes=78 from=599 after=600 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=1/0
```

采集端收到：

```text
[net_sim] SYSLOG 5514->514 <14>1 2026-12-08T01:15:20+08:00 hepu-os logd32 - - - 00000600 ... remote syslog probe
```

盘上 `.cursor=600`、`20261208.log` 38110 B。

### 32 位跨日探针

盘上预置非空 `.wall_probe` 与 `.cursor=0`（注意：探针要求 `read_whole > 0`，空文件不会触发）。串口第一轮：

```text
[LOGD32] consumed=256 batches=16 path=/var/log/hepu/20261208.log bytes=19095 from=0 after=298 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=0/0
```

盘上：

```text
20261207.log  73 B  -> 00000043 ... wrap flood 23
20261208.log 38037 B -> # boot 2026-12-08 01:13:01 + 其余事件
.cursor=600
```

第一条是 KUnit 的 `wrap flood 23`，不是专门命名的两事件；但分组证明同批跨日会先落 `20261207.log` 再切 `20261208.log`。

### P1 探针路径同步复核

在 64 位探针构建上重跑四个 P1 命令，均命中 `20261208.log`：

```text
logd-recover   consumed=0 ... read=1 recover=600 ... [LOGD-RECOVER] logd rc=100
logd-atomic    consumed=0 ... read=1 recover=600 ... [LOGD-ATOMIC] logd rc=100
logd-atomic-tmp consumed=0 ... read=1 recover=600 ... [LOGD-ATOMIC-TMP] logd rc=100
logd-trunc     consumed=16 wrote=/var/log/hepu/20261208.log bytes=1441 last_seq=21 read=1 recover=5 ... [LOGD-TRUNC] logd rc=100
```

`logd-atomic` / `logd-atomic-tmp` 盘上 current 为伪造副本，证明 `.old` / `.tmp` 恢复后新路径被正确读取，而不是仍读旧连字符文件。

## 构建与门禁

```text
64 位: make -C user -B -j4; make -C kernel/arch/x86_64 -B -j4 -> rc=0
64 位镜像: tools/make_single_img64.sh -> rc=0
64 位门禁: GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
32 位: make -B -j4 -> rc=0
32 位冒烟: ktest_result=PASS ... skip_cases=2 -> 冒烟通过
check_docs: warns=0 errors=0
SYSCALL_ABI: PASS registered=112 semantic=73 external=36 enotsup=3
```

## 已知边界

- 64 位 KUnit 链接列表没有 `kunit_event_log.o`，`ktest` 48/48 PASS 但不包含 event-log 套件；新增墙钟断言实际在 32 位 `format_filters` 路径执行。若要求 64 位也执行，需要单独把该对象和 registry 接入 64 位 KUnit，未在本阶段扩。
- 32 位 KUnit 的 `event-log` 文件操作两个用例仍因 ext2 后端不可用而 SKIP；`format_filters`（含墙钟断言）未报失败。
- 32 位跨日第一条事件是 KUnit `wrap flood 23`，不是两条专属命名事件；夹具仍能证明按条目日期拆分。
- RFC5424 时区仍硬编码 `+08:00`；32 位 QEMU 必须加 `-rtc base=localtime`，否则时间戳会取 UTC 却标 `+08:00`。
- 远程 syslog 仍是单条 UDP，无重试/队列；本地落盘不受远程失败影响。
- 跨日期启动时 `recover_cursor_from_log()` 仍只扫当前启动日期路径，跨日期尾部恢复未覆盖。
- 旧 `YYYY-MM-DD.log` 历史文件不迁移、不续写。
