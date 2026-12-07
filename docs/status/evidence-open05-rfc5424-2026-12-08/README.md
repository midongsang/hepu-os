# OPEN-05 P2：32/64 位远程 syslog RFC5424 头（2026-12-08）

## 结论

`logd32` 与 64 位 `logd` 的远程报文从“`<PRI>` + 本地日志行”改为 RFC5424：

```text
<PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID STRUCTURED-DATA MSG
```

实测 64 位：

```text
<14>1 2026-12-08T00:34:55+08:00 hepu-os logd - - - 00000023 00000000000002bd INFO  syslog       pid=0 code=1 remote syslog probe
```

实测 32 位（QEMU 加 `-rtc base=localtime`）：

```text
<14>1 2026-12-08T00:37:56+08:00 hepu-os logd32 - - - 00000600 0000000306122e74 INFO  syslog       pid=0 code=1 remote syslog probe
```

两端仍各发单条 UDP，`remote=1/0`；本地日志和游标不受影响（64 位 `.cursor=23`、105 B；32 位 `.cursor=600`、19,014 B）。

## 实现

- `user/apps/logd/logd.c`：`syslog_send_event()` 增加 `tm[6]` 参数；用 `l_dec` 写 `<PRI>1`、`YYYY-MM-DDTHH:MM:SS+08:00`、`hepu-os`、`logd`、三个 `-`（PROCID/MSGID/STRUCTURED-DATA），再接原日志行；报文缓冲从 256 扩到 512。
- `user/apps/logd/logd32.c`：同样格式，APP-NAME 用 `logd32`。
- 时间不可用（`tm[0] <= 1970`）时 TIMESTAMP 写 RFC5424 NILVALUE `-`。
- 保留原失败策略：首条发送失败关闭本轮远端发送；不做重试/队列/TLS。

## 验收命令

- 64 位：`make -C kernel/arch/x86_64 -B -j4`、`make -C user -B -j4`、`tools/make_single_img64.sh`，均 rc=0；QEMU `-rtc base=localtime` + `tools/net_sim.py 4000`，shell 执行 `logd-syslog`。
- 32 位探针：`make -B -j4 LOGD32_PROBE=1`，rc=0；`bash tools/regress/make_smoke32_disk.sh`，rc=0；QEMU `-rtc base=localtime -kernel build_v250/kernel.elf -drive /tmp/hepu-smoke32-test.img`，探针自动执行 `logd32_syslog_probe()`。
- `GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- `python3 tools/check_docs.py`：`warns=0 errors=0`。
- `python3 tools/gen_syscall_doc.py --check`：`SYSCALL_ABI: PASS registered=112 semantic=73 external=36 enotsup=3`。

## 边界

- TIMESTAMP 使用 RTC 返回的日期时间并固定标注 `+08:00`；这假设 RTC 是本地时区（中国标准时间）。QEMU 必须加 `-rtc base=localtime`，否则 RTC 是 UTC，时间会被错误标成 `+08:00`。时区配置/UTC 转换仍未做。
- RFC5424 STRUCTURED-DATA 固定 `-`，无自定义 SD-ID；PROCID/MSGID 固定 `-`。
- 仍是单条 UDP、无重试、无落盘队列、无 TLS/TCP；网络失败只丢远端副本，本地日志照常落盘。
- 32 位 `event_log_date` 与 64 位 RTC 的时区口径仍未统一到显式 ABI；跨午夜批次仍按 `logd` 启动时算出的 `dated` 落一个文件。

## 原始文件

- `raw/serial64.txt`、`raw/receive64.txt`、`raw/disk64.txt`
- `raw/serial32.txt`、`raw/receive32.txt`、`raw/disk32.txt`
- `raw/build64.log`、`raw/builduser.log`、`raw/build32-release.log`、`raw/build32-probe.log`
- `raw/gate64.log`、`raw/check-docs.log`、`raw/syscallabi.log`、`raw/code-diff.txt`
