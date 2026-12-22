---
title: "P0-2 BSD socket API 补全状态（2026-12-19）"
status: frozen
updated: 2026-12-19
owner: status
---
# P0-2 BSD socket API 补全状态（2026-12-19）

基线计划：`docs/planning/NETWORK_PROTOCOLS_FULL_PLAN_2026-12-18.md`（P0-2）
证据目录：`docs/status/evidence-sockopt-2026-12-19/`

## 结论

P0-2 已完成：`shutdown`、`setsockopt/getsockopt` 常用选项、非阻塞 `connect` 的 `EINPROGRESS`/`SO_ERROR`/`poll POLLERR`、`accept4` 与 `SOCK_NONBLOCK/SOCK_CLOEXEC`、`getsockname/getpeername` 均有 64 位探针与真实 QEMU 日志；`gate64.sh` 三段全 PASS 不回退。

## 改动

1. **socket() 类型标志**：`SOCK_NONBLOCK(0x800)` 与 `SOCK_CLOEXEC(0x80000)` 不再被剥掉后丢弃，分别落到 `s->nonblock` / `s->cloexec`；未知高位返回 `EINVAL`。
2. **accept4**：新增内号码 `SYS_ACCEPT4=253`（`SYS_MAX=254`），`compat_gate.c` 把 Linux x86_64 288 映射到它；`socket64_accept4()` 校验 flags（仅允许 `SOCK_NONBLOCK|SOCK_CLOEXEC`），在 loopback 与真实 TCP 两条 accept 路径都给新 fd 设置标志。
3. **非阻塞监听 accept**：修复 `sys_accept`/`sys_accept4` 在监听 fd 非阻塞时仍协作重试的问题；现在返回 `EAGAIN` 给用户。
4. **非阻塞 connect（真实 TCP/v6）**：`s->nonblock` 时 `connect` 发 SYN 后立即返回 `-EINPROGRESS(-115)`，第二次 connect 在进行中返回 `-EALREADY(-114)`、完成后返回 `-EISCONN(-106)`；新增 `sock64_connect_progress()` 在 poll/epoll/select/getsockopt 中推进握手。
   - 握手成功：poll/epoll 报可写，`SO_ERROR=0`；
   - 握手失败：驱动栈槽位释放，poll 报 `POLLOUT|POLLERR|POLLHUP`，`SO_ERROR` 返回 Linux errno（RST → `ECONNREFUSED=111`），读取后清零。
   - `epoll64.c` 与 poll/pselect 路径补上 bit8（`POLLERR/EPOLLERR`）转换。
5. **fcntl FD_CLOEXEC**：socket fd 的 `F_GETFD/F_SETFD` 读写 `cloexec`；`F_SETFD` 只接受 bit0，其余 `EINVAL`。
6. **setsockopt/getsockopt**：
   - `SO_RCVTIMEO/SO_SNDTIMEO` 按 x86_64 `struct timeval`（16 字节）校验，短于 16 字节返回 `EINVAL`，非法 tv_usec 返回 `EINVAL`；loopback 阻塞 recv 现在真正按 `rcvtimeo_ms` 返回 `EAGAIN`；
   - `SO_LINGER` 8 字节校验并回读；`SO_REUSEPORT` 回读与 `SO_REUSEADDR` 同源；
   - `SO_ERROR` 的 `setsockopt` 按 Linux 返回 `ENOPROTOOPT(-92)`；`getsockopt SO_ERROR` 优先返回并清零非阻塞 connect 失败 errno；
   - 参数错误不再一律吞成 `EINVAL`：空指针/坏用户指针返回 `EFAULT`；`getsockopt` 按用户 `*optlen` 截断拷贝并把真实长度写回（`sock64_put_opt`）。
7. **地址输出**：`write_addr/write_addr6` 按用户 `*addrlen` 截断拷贝并写回 `16/28`，避免小缓冲区越界；`connect` 到 127/8 时 `local_ip` 设为 `127.0.0.1`，`getsockname` 不再回 `0.0.0.0`。
8. **探针**：
   - `user/apps/sockopt_test64.c`（80 项检查，接入 `gate64.py` 的 shell 序列，UP/SMP2 都跑）；
   - `user/apps/nbconn_test64.c` + `tools/regress/nbconn_qemu.py`（QEMU `-nic user,model=e1000`，宿主机临时服务 127.0.0.1:18082；验证成功连接与拒连两条非阻塞路径）。

## 验收结果

- `sockopt_test64`：UP/SMP2 均 `[SOCKOPT] RESULT: PASS`。
- `nbconn_qemu.py`：`[NBCONN] RESULT: PASS`（EINPROGRESS → poll POLLOUT → SO_ERROR=0 → getpeername 10.0.2.2:18082；拒连路径 POLLOUT|POLLERR → SO_ERROR=111）。
- 全量 `bash tools/gate64.sh`：`GATE64: PASS`（shell UP / shell SMP2 / desktop SMP2）。

## 仍未做 / 边界

- `SO_REUSEPORT` 仅复用 `reuseaddr` 标志，未做独立负载均衡语义；`SO_SNDBUF/SO_RCVBUF` 仅保存/回读，不改变内核缓冲大小。
- `SO_KEEPALIVE` 仅保存选项，协议栈未发 keepalive 探测；`SO_LINGER` 仅保存，未实现 close 时的 linger 等待。
- `shutdown(SHUT_RD)` 在 loopback 有未读数据时会先读完缓冲再 EOF，未做立即丢弃语义。
- 之前列出的技术债保留：`sys_dup2` 不接受 ≥256 socket fd、`find_sock` 纯 fd 匹配跨进程风险、UDP/AF_INET6 bind 端口查重未做。
