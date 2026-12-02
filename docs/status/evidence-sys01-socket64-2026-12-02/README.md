# SYS-01 64 位 socket 接线证据（2026-12-02）

## 结论

- `-smp 1`：`SYS-01: PASS`，退出码 0。
- `-smp 2`：`SYS-01: PASS`，退出码 0。
- 覆盖 socketpair 双向收发、`bind/listen/getsockname`、`connect/accept`、client→server→client 双向 echo。
- 全量 64 位门禁复跑：`GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)`。
- 验收对象是 `socket64.c` 的内核本机 loopback，不是 e1000/TCP 网卡栈；该边界不因本证据改变。

## 测试程序

`user/apps/socket_test64.c`（已随证据复制为 `socket_test64.c`）。程序直接用 Hepu 原生 syscall 号：

| 调用 | 编号 |
|---|---:|
| `write` | 10 |
| `close` | 11 |
| `socket` | 47 |
| `bind` | 48 |
| `listen` | 49 |
| `accept` | 50 |
| `connect` | 51 |
| `exit` | 5 |
| `socketpair` | 135 |
| `getsockname` | 140 |
| `sendto` | 143 |
| `recvfrom` | 144 |

程序入口 `_start` 在 `0x40000040`，`main` 在 `0x40000060`；镜像内路径 `/bin/socket_test64.elf`。

## 运行方式

1. 构建 64 位内核：

```bash
make -C kernel/arch/x86_64 BUILD_DIR=$(pwd)/build_x86_64 -j4
```

2. 构建测试程序：

```bash
make -C user BUILD_DIR=$(pwd)/user/build $(pwd)/user/build/socket_test64.elf
```

3. 打包镜像：

```bash
HEPU_IMG=/tmp/hepu64_sys01.img \
HEPU_BUILD_DIR=/tmp/hepu64_sys01_build \
bash tools/make_single_img64.sh
```

4. 用 `tools/regress/gate64.py` 的启动/串口辅助函数分别以 `-smp 1`、`-smp 2` 启动同一镜像；串口进入内核 pre-desktop shell 后执行：

```text
exec /bin/socket_test64.elf
```

原始串口全文见 `serial-smp1.txt`、`serial-smp2.txt`（最终复跑使用全量门禁镜像 `/tmp/hepu64_gate.img`，与上一轮 `/tmp/hepu64_sys01.img` 内核与 socket 测试程序相同，哈希见 `sha256.txt`）。

## 全量门禁

在 socket 测试通过后执行：

```bash
HEPU_GATE_RUNDIR=/tmp/hepu64_gate_sys01b bash tools/gate64.sh
```

结果：

```text
GATE64-SHELL smp=1: PASS
GATE64-SHELL smp=2: PASS
GATE64-DESKTOP smp=2: PASS
GATE64: PASS (serial shell UP/SMP2 + desktop SMP2)
```

门禁原 `user/apps/dup_test.c` 有一条 `socket ENOSYS = -38` 断言，SYS-01 接线后必然失效；已改为校验 `socket(2,1,0)` 返回非负 fd 并关闭。该项属于预期行为变更，不是门禁放宽。

门禁原始产物：`gate64.log`、`gate-shell-up-serial.txt`、`gate-shell-smp2-serial.txt`、`gate-desktop-smp2-serial.txt`。

## 关键断言

UP 与 SMP2 原始串口均出现：

```text
[SOCKET64] socketpair: fds=200/201
SOCK64: socketpair PASS
[SOCKET64] socket: fd=202 type=1
[SOCKET64] bind: fd=202 port=18080
[SOCKET64] listen: fd=202 backlog=4
SOCK64: bind/listen/getsockname PASS
[SOCKET64] socket: fd=203 type=1
[SOCKET64] connect: client=203 -> server=204 listen=202 port=18080
[SOCKET64] accept: listen=202 -> fd=204 peer=203
SOCK64: connect/accept PASS
SOCK64: echo PASS
SYS-01: PASS
[SYSCALL64] Process exited with code 0
```

## 产物哈希

`sha256.txt`：

- `user/build/socket_test64.elf`
- `build_x86_64/hepu-kernel64.bin`
- `/tmp/hepu64_sys01.img`（SYS-01 单独复跑用）
- `/tmp/hepu64_gate.img`（全量门禁镜像）
- `user/build/dup_test.elf`

## 已知边界

- `socket64.c` 是 32 个固定槽位的本机 loopback，每个 socket 4KB 接收缓冲；不是通用 TCP/IP 栈。
- 当前未接 e1000 网卡；`SYS_SEND=52` / `SYS_RECV=53` 尚未单独接表，本轮用 `sendto/recvfrom` 验收。
- `socket64.c` 无并发锁；SMP2 证据是单进程顺序调用，未覆盖多进程并发操作 socket 表。
- 本轮未做 `shutdown/setsockopt/getsockopt` 的独立断言，仅保证 syscall 已接线且不返回 ENOSYS。
