# OPEN-05：32/64 位远程 syslog 统一到 240（2026-12-07）

## 结论

远程 syslog 从“只有 32 位 `logd32`”扩到 64 位 `logd`，并把 32/64 的 syscall 统一为 `SYS_SYSLOG_SEND(240)`。32 位改号后重新跑通，64 位首次跑通真实 QEMU 网卡路径。

64 位实测（QEMU e1000 + socket 后端 + `tools/net_sim.py`）：

```text
[LOGD-SYSLOG] config=10.0.2.2:514 newest=0x17
[LOGD] consumed=1 wrote=/var/log/hepu/2026-12-07.log bytes=78 last_seq=23 remote=1/0
[LOGD-SYSLOG] logd rc=100
```

采集端收到：

```text
[net_sim] UDP dport=514 dip=0x0A000202 len=124
[net_sim] SYSLOG 5514->514 <14>00000023 0000000000000246 INFO  syslog       pid=0 code=1 remote syslog probe
```

64 位持久盘读回：`syslog.conf=10.0.2.2 514`、`.cursor=23`、当日日志 78 字节、探针行 1 次。

32 位改 240 后复测（同一 QEMU socket + `net_sim` 口径）：

```text
[LOGD32-SYSLOG] config=192.168.1.1:514 newest=0x00000258
[LOGD32] consumed=1 batches=1 path=/var/log/hepu/2026-12-07.log bytes=78 from=599 after=600 failed=0 date_rc=1 repair=0 recover=0 lost=0 remote=1/0
[LOGD32-SYSLOG] logd rc=0x00000007
```

采集端收到 `5514->514 <14>00000600 000000027ffd31e4 INFO syslog ... remote syslog probe`；盘上 `.cursor=600`、日志 19,014 字节、259 行、探针行 1 次。

## 机制

- 统一号：`SYS_SYSLOG_SEND=240`。原先用 209，但 `kernel/arch/x86_64/syscall64_full.c` 已有 `SYSCALL_UMASK 209`，64 位表会撞号；`SYS_MAX` 从 239 提到 241，`kernel/include/constants.h` 同步到 241（该文件也有一份 `SYS_MAX`）。
- 64 位内核：`wrap_syslog_send()` 校验 `len<=1024` 和用户指针，`copy_from_user` 到内核栈，`eth64_get_ip()==0` 直接失败，然后 `udp64_send(dest_ip, 5514, dest_port, data, len)`；成功返回 0。
- 64 位用户态：`logd.c` 读 `/var/log/hepu/syslog.conf`（`a.b.c.d port`），每条事件发一条 `<PRI>`+本地日志行；PRI 仍为 user facility：DEBUG=15、INFO=14、WARN=12、ERROR=11、FATAL=10；首条失败关闭本轮远端发送。串口尾新增 `remote=<sent>/<fail>`。
- 64 位 shell：新增 `logd` 手动执行命令；验收专用 `logd-syslog` 写固定配置、清空启动期事件、压一条 `remote syslog probe`，再 `hepu_exec("/bin/logd.elf")`，避免 shell `write` 按空格分参写不进 `10.0.2.2 514`。
- 32 位只改号：`kernel/include/syscall.h`、`kernel/include/constants.h`、`user/apps/logd/logd32.c`、`kernel/arch/x86/syscall.c` 的 209→240；实现仍是 `udp_socket(5514)/udp_sendto/udp_close`。

## 验收命令

64 位构建：

```text
make -C kernel/arch/x86_64 -B -j4
make -C user -B -j4
HEPU_IMG=/tmp/hepu64-syslog.img HEPU_BUILD_DIR=/tmp/hepu64-syslog-build bash tools/make_single_img64.sh
```

64 位运行：

```text
python3 tools/net_sim.py 4000
qemu-system-x86_64 ... -drive file=/tmp/hepu64-syslog-run2.img,format=raw,if=ide \
  -nic none -netdev socket,id=n1,connect=127.0.0.1:4000 -device e1000,netdev=n1 \
  -serial unix:/tmp/run64-syslog/serial.sock,server=on,wait=on
```

串口 shell 先空回车驱动 DHCP，再执行 `logd-syslog`。64 位持久盘用 `debugfs` 读回，切片命令是 `dd ... skip=13000`。

32 位构建与探针：

```text
make -B -j4 LOGD32_PROBE=1
bash tools/regress/make_smoke32_disk.sh
qemu-system-i386 ... -nic none \
  -netdev socket,id=n1,connect=127.0.0.1:4000 -device e1000,netdev=n1 \
  -drive file=/tmp/hepu-smoke32-test.img,format=raw,if=ide \
  -serial file:/tmp/ser32-syslog240.log
```

`make_smoke32_disk.sh` 与 `smoke32.sh` 本轮补了三个夹具修正，避免冷盘 IDE 假失败：整盘预分配并显式写末尾扇区、串口/monitor 日志放本地 `/tmp`、QEMU 盘用 `cache=unsafe`。这是测试夹具修正，不改变产品 IDE 驱动。

## 回归

- 64 位 `GATE64: PASS`：serial shell UP/SMP2 + desktop SMP2 均 PASS；见 `raw/gate64.txt`。
- 32 位发布构建 `make -B -j4` rc=0；带盘 60s PASS、带盘 180s PASS、无盘 60s PASS。
- 180s 带盘读回 `.cursor=298`、当日日志 19,095 字节、`syslog.conf` 不存在（发布默认不发远端）。
- `python3 tools/check_docs.py` warns=0 errors=0。
- `python3 tools/gen_syscall_doc.py` 已把 240 登记进 `docs/specs/SYSCALL_ABI.md`；`--check` PASS。

## 边界

- 仍是简化 syslog：只有 `<PRI>` + 本地日志行，没有 RFC5424 版本/时间戳/host/app/procid/msgid 头。
- 每条事件一个 UDP 报文，无重试、队列、ack、TLS/TCP、限速；发送失败只丢远端副本，本地日志/游标不受影响。
- 端点固定 `/var/log/hepu/syslog.conf`，无动态重载、DNS、IPv6；源端口固定 5514。
- 64 位 `logd.c` 本轮只补远程发送；尾部游标恢复、`fsync`/`O_TRUNC` 与启动清游标已在后续 `docs/status/evidence-open05-logd64-tail-2026-12-07/` 补齐。
- QEMU socket 后端 + `net_sim` 只证明以太帧/UDP 载荷可达，不证明真实网络路由；64 位测试用 `10.0.2.2:514` 对应 QEMU 网关，32 位探针仍用 `192.168.1.1:514` 对应其默认网段。

## 原始文件

- `raw/build64.txt`、`raw/build-user64.txt`、`raw/make-image64.txt`：64 位内核/用户/镜像构建。
- `raw/serial-syslog64.txt`：64 位 QEMU 串口全文。
- `raw/net-sim-syslog64.txt`、`raw/syslog-payload-64.txt`：64 位采集端与 UDP 载荷。
- `raw/cursor-syslog64.txt`：64 位持久盘 `syslog.conf`/`.cursor`/日志。
- `raw/build32-release.txt`、`raw/build32-probe.txt`：32 位发布与探针构建。
- `raw/serial-syslog32-240.txt`、`raw/net-sim-syslog32-240.txt`、`raw/syslog-payload-32-240.txt`：32 位改 240 后复测。
- `raw/cursor-syslog32-240.txt`：32 位探针盘 `.cursor=600` 与日志。
- `raw/release-60-disk.txt`、`raw/release-180-disk.txt`、`raw/release-60-nodisk.txt`：32 位发布回归。
- `raw/gate64.txt`、`raw/check-docs.txt`：64 位门禁与文档检查。
- `raw/code-diff.txt`：本轮源码差异。
- `raw/qemu-64.txt`、`raw/qemu-32.txt`：启动参数。
