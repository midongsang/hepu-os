# 64 位 `lib64.c` TCP 兼容层接入真实栈（2026-12-08）

## 范围

`kernel/arch/x86_64/lib64.c` 里的 32 位风格网络 API 原来是“未集成”假桩：

- `net_poll()` 空实现；
- `tcp_get_state/tcp_send/tcp_receive/tcp_close/tcp_connect` 全部返回 -1。

它们用于让旧 TLS 客户端等共享源码保留链接符号，但任何运行时调用都会失败。本次改为转发到 `net64_poll` / `tcp64_*`。

## 语义

- `tcp_get_state(fd, &state)`：把 `tcp64_get_state()` 的 `int` 状态写回调用方指针，非法 fd 返回 -1。
- `tcp_send()`：`tcp64_send()` 返回线上发送字节数，兼容层回填请求长度，和 32 位语义一致。
- `tcp_receive()`：直接返回 `tcp64_recv()` 的实际字节数。
- `tcp_close()`：转发 `tcp64_close()`，保留 FIN 状态机。
- `tcp_connect()`：转发 `tcp64_connect()`，同步分配槽并发 SYN；建立状态由调用方 `net_poll()` 轮询。
- `net_poll()`：转发 `net64_poll()`。

## 验证

临时把 `net64_postup_probe()` 的五处调用切到兼容层，连宿主 `10.0.2.2:18091` 的受控 Python 服务。该探针只用于本轮验收，验收后已还原，提交里只保留 `lib64.c` 改动。

串口：

```text
[NET64] Probe: TCP connect sock=0x0
[NET64] Probe: TCP state=0x4
[NET64] Probe: TCP send rc=0x4
[NET64] Probe: TCP recv=0x4
```

宿主服务：

```text
LISTEN
ACCEPT ('127.0.0.1', 36368)
RECV b'PING'
SENT PONG
DONE
```

状态 `0x4` 是 ESTABLISHED；`send rc=4` 是兼容层回填的请求长度；`recv=4` 是 PONG 四字节，说明握手、发送、接收、关闭都走了真实 64 位 TCP 栈。

回归：

- 还原探针后重建 64 位内核 rc=0。
- `tools/gate64.sh` 完整复跑 PASS：`GATE64-SHELL smp=1: PASS`、`smp=2: PASS`、`GATE64-DESKTOP smp=2: PASS`、`GATE64: PASS`。
- 首轮 gate64 的 UP shell 因串口把 `hello` 误发成 `helllo` 而失败，同镜像单独复跑 UP PASS；最终完整复跑三项全 PASS。
- `check_docs.py` 0/0；`gen_syscall_doc.py --check` PASS。

## 边界

这只修好“旧 32 位风格 TCP API 在 64 位内核里是假桩”的问题，不等于 TLS 已对用户态开放：

- 旧 `tls_client.c` 仍没有用户 syscall 入口；
- 现代 `tls12_client.c` 本来就直连 `tcp64_*`，不受本兼容层影响；
- `logd` 的 TLS 仍需单独立项，不能因为兼容层通过就标 TLS 闭环。

## 文件

原始文件均在 `raw/`。

- `ser64-lib64probe3.log`、`lib64_tcp_server3.log`、`qemu64-lib64probe3.log`：受控探针串口、宿主服务与 QEMU 日志。
- `build64-lib64probe3.log`、`mk64-lib64probe3.log`：临时探针内核与镜像构建。
- `build64-final-lib64.log`：探针还原后的最终 64 位内核构建。
- `gate64-lib64-run2.log`：最终完整 gate64 PASS。
- `gate64-lib64.log`、`gate64-lib64-up3.log`：首轮 UP 串口误输失败与单独复跑 PASS。
- `lib64-tcp.patch`、`git-status.txt`：代码差异与工作区状态。
- `checkdocs.log`、`syscallabi.log`：门禁输出。
